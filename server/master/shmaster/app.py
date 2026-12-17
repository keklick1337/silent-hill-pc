"""The master server's HTTP and WebSocket API (docs/coop/api.md, docs/coop/protocol.md section 5)."""

from __future__ import annotations

import asyncio
import hmac
import ipaddress
import json
import logging
import sys
import time
from typing import Annotated

from fastapi import Depends, FastAPI, Header, HTTPException, Request, WebSocket, WebSocketDisconnect
from fastapi.responses import HTMLResponse
from pydantic import BaseModel, Field

from . import __version__, admin_cli
from .lobbies import Lobbies, Peer, RoomError, clean_text
from .page import FRONT_PAGE
from .ratelimit import Lockout, RateLimiter, address_key
from .settings import DEFAULT_PORT, Settings
from .store import Store, check_stun, check_turn_url, stun_of, turn_credentials

log = logging.getLogger("shmaster")

MAX_MESSAGE = 32 * 1024  # a WebSocket text: SDP offers with their candidates fit easily
MAX_SIGNAL = 16 * 1024
PROTOCOL = 1  # the master's WebSocket protocol (kMasterProtocol in src/features/coop/coop_master.cpp)


class RelayRegistration(BaseModel):
    enroll_key: str = Field(default="", max_length=256, description="the master's relay token (approved at once), "
                            "its enrollment key or nothing (pending until an admin approves)")
    name: str = Field(default="", max_length=64, description="what players see, e.g. 'US, New York'; empty: the host")
    region: str = Field(default="", max_length=32, description="lowercase id shared by relays of one place; empty: "
                        "the relay is a region of its own")
    region_name: str = Field(default="", max_length=64, description="what players see of the region; empty: the name")
    turn_url: str = Field(default="", max_length=300, description="turn:host:port players reach the relay at; empty: "
                          "turn:<the address the master sees>:<turn_port>")
    turn_port: int = Field(default=3478, ge=1, le=65535)
    stun: str = Field(default="", max_length=300, description="host:port the game pings; empty: from turn_url")


class RelayRegistered(BaseModel):
    id: str
    name: str
    turn_url: str
    stun: str
    public_ip: str = Field(description="the address the master saw the registration come from")
    token: str = Field(description="the agent's token for its heartbeats; shown once")
    turn_secret: str = Field(description="coturn's static-auth-secret")
    state: str


class Heartbeat(BaseModel):
    load: int = Field(default=0, ge=0, description="allocations or another measure of load; lower is preferred")
    sessions: int = Field(default=0, ge=0)
    name: str = Field(default="", max_length=64, description="a new display name; empty keeps the current one")


class HeartbeatAnswer(BaseModel):
    id: str
    name: str
    state: str
    turn_secret: str | None = None
    every_s: int


class BlockRequest(BaseModel):
    ip: str = Field(max_length=64)
    why: str = Field(default="", max_length=200)


PROBE_TIMEOUT_S = 3.0


def client_address(host: str | None, headers, proxies, header: str) -> str:
    """The client's address: the peer's, or a proxy's header when the peer is a trusted proxy. Cloudflare's
    CF-Connecting-IP wins (the nginx in front sets it from Cloudflare's own, docs/coop/deployment.md); without it the
    configured header (X-Real-IP, or the last entry of X-Forwarded-For), and without either the peer itself."""
    ip = host or "?"
    try:
        peer = ipaddress.ip_address(ip)
    except ValueError:
        return ip
    if not any(peer in n for n in proxies):
        return ip
    for name in ("cf-connecting-ip", header):
        value = headers.get(name) or ""
        if name == "x-forwarded-for":
            value = value.split(",")[-1]
        try:
            return str(ipaddress.ip_address(value.strip()))
        except ValueError:
            continue
    return ip


async def tcp_probe(ip: str, port: int, timeout: float = PROBE_TIMEOUT_S) -> bool:
    """Whether something accepts a TCP connection at ip:port (the host's direct port): connected, then closed at
    once without a byte sent."""
    try:
        _, writer = await asyncio.wait_for(asyncio.open_connection(ip, port), timeout)
    except (OSError, asyncio.TimeoutError):
        return False
    writer.close()
    try:
        await writer.wait_closed()
    except OSError:
        pass
    return True


def joinable_address(ip: str, port: int) -> str:
    return f"[{ip}]:{port}" if ":" in ip else f"{ip}:{port}"


def create_app(settings: Settings | None = None, clock=time.time, probe=tcp_probe) -> FastAPI:
    cfg = settings or Settings()
    store = Store(cfg.database)
    lobbies = Lobbies(cfg.max_lobbies, cfg.max_players)
    sockets: dict[str, WebSocket] = {}
    per_ip: dict[str, int] = {}
    proxies = cfg.proxy_networks()
    connect_limit = RateLimiter(cfg.connects_per_minute, 60.0)
    create_limit = RateLimiter(cfg.creates_per_minute, 60.0)
    find_limit = RateLimiter(cfg.finds_per_minute, 60.0)
    http_limit = RateLimiter(cfg.http_per_minute, 60.0)
    # Failed code lookups and wrong passwords: per address, and lookups of everyone together.
    lockout = Lockout(cfg.fail_limit, cfg.fail_window_s, cfg.lockout_s, clock=clock)
    global_fails = RateLimiter(cfg.global_fails_per_minute, 60.0, clock=clock)

    app = FastAPI(
        title="Silent Hill PC master server",
        version=__version__,
        # The generated API pages are not served: the protocol is described in docs/coop/.
        docs_url=None, redoc_url=None, openapi_url=None,
        description="Rooms, the room browser, invitation codes, WebRTC signaling and the relay registry of the game's "
        "multiplayer. Game traffic never passes through it. The WebSocket protocol is in docs/coop/protocol.md.",
    )
    app.state.store = store
    app.state.lobbies = lobbies
    app.state.settings = cfg
    app.state.lockout = lockout

    probe_limit = RateLimiter(cfg.probes_per_minute, 60.0, clock=clock)
    probing: set = set()  # the probes running, kept until they finish

    def client_ip(host: str | None, headers) -> str:
        return client_address(host, headers, proxies, cfg.client_ip_header)

    def probe_target(ip: str) -> bool:
        """Only the asker's own public address is probed: the master never knocks on anyone else's door."""
        try:
            a = ipaddress.ip_address(ip)
        except ValueError:
            return False
        if cfg.allow_private_relays:
            return True
        return a.is_global

    def http_guard(request: Request) -> str:
        ip = client_ip(request.client.host if request.client else None, request.headers)
        if store.ip_blocked(ip):
            raise HTTPException(403, "blocked")
        if not http_limit.allow(address_key(ip)):
            raise HTTPException(429, "too many requests")
        return ip

    def admin(authorization: Annotated[str | None, Header()] = None) -> None:
        if not cfg.admin_token or not hmac.compare_digest(authorization or "", f"Bearer {cfg.admin_token}"):
            raise HTTPException(401, "admin token required")

    def online_relays() -> list:
        now = clock()
        relays = [r for r in store.all() if r.online(now, cfg.relay_offline_s)]
        relays.sort(key=lambda r: (r.load, r.sessions, r.id))
        return relays

    def relay_list() -> list[dict]:
        """What the game shows and pings: the online relays, least loaded first."""
        return [{"id": r.id, "name": r.name, "region": r.region, "stun": r.stun or stun_of(r.turn_url),
                 "load": r.load} for r in online_relays()]

    def relay_names() -> dict[str, str]:
        return {r.id: r.name for r in store.all()}

    def ice(peer: Peer) -> dict:
        turn = []
        for r in online_relays():
            username, credential = turn_credentials(r.secret, cfg.turn_ttl_s, clock(), peer.id)
            turn.append({"url": r.turn_url, "username": username, "credential": credential, "region": r.region,
                         "relay": r.id})
        return {"stun": list(cfg.stun), "turn": turn}

    def regions() -> list[dict]:
        now = clock()
        seen: dict[str, dict] = {}
        for r in store.all():
            if r.state != "approved":
                continue
            entry = seen.setdefault(r.region, {"id": r.region, "name": r.region_name or r.region, "online": False})
            entry["online"] = entry["online"] or r.online(now, cfg.relay_offline_s)
        return list(seen.values())

    def in_rooms() -> int:
        return sum(1 + len(lobby.members) for lobby in lobbies.by_id.values())

    # ---- HTTP ----------------------------------------------------------------------------------------------------

    @app.get("/", include_in_schema=False, response_class=HTMLResponse, dependencies=[Depends(http_guard)])
    def front_page() -> str:
        """The page for people: the public rooms and their state, the relays, and the players a day (UTC) who hosted
        or joined a room; a player is counted by a keyed hash of his address. Its numbers are written into the page:
        there is no endpoint for them."""
        now = clock()
        data = store.stats()
        data["today"] = Store.day_of(now)
        data["now"] = {"rooms": len(lobbies.by_id), "players": in_rooms()}
        data["rooms"] = [
            {k: room[k] for k in ("name", "players", "max_players", "state", "locked", "map", "difficulty", "version",
                                  "relay_name")} | {"mods": len(room["mods"])}
            for room in lobbies.listed("", "", relay_names(), limit=100)
        ]
        data["relays"] = [{"name": r.name, "online": r.online(now, cfg.relay_offline_s)}
                          for r in store.all() if r.state == "approved"]
        # "<" is escaped so a room's name cannot close the script element the numbers stand in.
        return FRONT_PAGE.replace("__DATA__", json.dumps(data, ensure_ascii=False).replace("<", "\\u003c"))

    @app.get("/api/v1/health", tags=["status"])
    def health() -> dict:
        return {"ok": True, "version": __version__, "protocol": PROTOCOL, "lobbies": len(lobbies.by_id),
                "relays": len(online_relays())}

    @app.get("/api/v1/whoami", tags=["status"])
    def whoami(ip: str = Depends(http_guard)) -> dict:
        """The address the master takes the caller for: behind Cloudflare and nginx it must be the caller's own."""
        return {"ip": ip}

    @app.get("/api/v1/lobbies", tags=["lobbies"])
    def list_lobbies(version: str = "", q: str = "", _ip: str = Depends(http_guard)) -> dict:
        """The public rooms of a game version ('' any), whose name contains q."""
        return {"items": lobbies.listed(version[:32], q[:64], relay_names()), "relays": relay_list(),
                "regions": regions()}

    @app.get("/api/v1/relays", tags=["relays"])
    def list_relays(_ip: str = Depends(http_guard)) -> dict:
        """The online relays with the STUN endpoint the game pings to measure each one's round trip."""
        return {"relays": relay_list()}

    @app.get("/api/v1/regions", tags=["relays"])
    def list_regions(_ip: str = Depends(http_guard)) -> dict:
        return {"regions": regions()}

    @app.post("/api/v1/relays/register", tags=["relays"], response_model=RelayRegistered)
    def register_relay(body: RelayRegistration, ip: str = Depends(http_guard)) -> RelayRegistered:
        """A relay agent's registration: approved at once with a relay token, else pending until an admin approves.
        Registering again (a lost token, a master that lost its database) takes over the entry of the same TURN
        address."""
        approved = bool(body.enroll_key) and any(hmac.compare_digest(body.enroll_key, t) for t in cfg.relay_tokens)
        enrolled = bool(body.enroll_key) and bool(cfg.enroll_key) and hmac.compare_digest(body.enroll_key,
                                                                                            cfg.enroll_key)
        if not approved and not enrolled and not cfg.open_enroll:
            raise HTTPException(403, "wrong enrollment key")
        via = "token" if approved else "key" if enrolled else "open"
        turn_url = body.turn_url
        if not turn_url:
            host = f"[{ip}]" if ":" in ip else ip
            turn_url = f"turn:{host}:{body.turn_port}"
        why = check_turn_url(turn_url, cfg.allow_private_relays)
        stun = body.stun or stun_of(turn_url)
        why = why or check_stun(stun, cfg.allow_private_relays)
        if why:
            raise HTTPException(422, why)
        name = clean_text(body.name, 64) or stun.rsplit(":", 1)[0].strip("[]")
        try:
            relay, token = store.register(name, body.region, clean_text(body.region_name, 64), turn_url, stun,
                                          approved, ip=ip, via=via, max_pending=cfg.max_pending)
        except OverflowError as e:
            raise HTTPException(429, str(e)) from None
        except PermissionError as e:
            raise HTTPException(403, str(e)) from None
        except FileExistsError as e:
            raise HTTPException(409, str(e)) from None
        except ValueError as e:
            raise HTTPException(422, str(e)) from None
        log.info("relay %s registered (%s, %s, from %s by %s): %s", relay.id, relay.name, relay.turn_url, ip, via,
                 relay.state)
        return RelayRegistered(id=relay.id, name=relay.name, turn_url=relay.turn_url, stun=relay.stun, public_ip=ip,
                               token=token, turn_secret=relay.secret if relay.state == "approved" else "",
                               state=relay.state)

    @app.post("/api/v1/relays/heartbeat", tags=["relays"], response_model=HeartbeatAnswer)
    def relay_heartbeat(
        body: Heartbeat, authorization: Annotated[str | None, Header()] = None, _ip: str = Depends(http_guard)
    ) -> HeartbeatAnswer:
        token = (authorization or "").removeprefix("Bearer ").strip()
        relay = store.by_token(token) if token else None
        if relay is None:
            raise HTTPException(401, "unknown relay token")
        if relay.state in ("revoked", "blocked"):
            raise HTTPException(403, relay.state)
        name = clean_text(body.name, 64)
        if name and name != relay.name:
            store.rename(relay.id, name)
            relay.name = name
        store.heartbeat(relay.id, body.load, body.sessions, clock())
        return HeartbeatAnswer(
            id=relay.id,
            name=relay.name,
            state=relay.state,
            turn_secret=relay.secret if relay.state == "approved" else None,
            every_s=max(5, cfg.relay_offline_s // 3),
        )

    @app.get("/api/v1/admin/relays", tags=["admin"], dependencies=[Depends(admin)])
    def admin_relays() -> dict:
        now = clock()
        return {"relays": [r.admin(now, cfg.relay_offline_s) for r in store.all()]}

    def set_state(relay_id: str, state: str) -> dict:
        if not store.set_state(relay_id, state):
            raise HTTPException(404, "no such relay")
        log.info("relay %s: %s", relay_id, state)
        return {"id": relay_id, "state": state}

    @app.post("/api/v1/admin/relays/{relay_id}/approve", tags=["admin"], dependencies=[Depends(admin)])
    def approve(relay_id: str) -> dict:
        return set_state(relay_id, "approved")

    @app.post("/api/v1/admin/relays/{relay_id}/revoke", tags=["admin"], dependencies=[Depends(admin)])
    def revoke(relay_id: str) -> dict:
        return set_state(relay_id, "revoked")

    @app.post("/api/v1/admin/relays/{relay_id}/block", tags=["admin"], dependencies=[Depends(admin)])
    def block(relay_id: str) -> dict:
        return set_state(relay_id, "blocked")

    @app.delete("/api/v1/admin/relays/{relay_id}", tags=["admin"], dependencies=[Depends(admin)])
    def delete_relay(relay_id: str) -> dict:
        if not store.delete(relay_id):
            raise HTTPException(404, "no such relay")
        return {"id": relay_id, "deleted": True}

    @app.get("/api/v1/admin/blocked", tags=["admin"], dependencies=[Depends(admin)])
    def admin_blocked() -> dict:
        return {"blocked": store.blocked_ips()}

    @app.post("/api/v1/admin/blocked", tags=["admin"], dependencies=[Depends(admin)])
    def admin_block(body: BlockRequest) -> dict:
        store.block_ip(body.ip, body.why)
        return {"ip": body.ip, "blocked": True}

    @app.delete("/api/v1/admin/blocked/{ip}", tags=["admin"], dependencies=[Depends(admin)])
    def admin_unblock(ip: str) -> dict:
        return {"ip": ip, "blocked": not store.unblock_ip(ip)}

    # ---- WebSocket -----------------------------------------------------------------------------------------------

    def dump(message: dict) -> str:
        return json.dumps(message, separators=(",", ":"), ensure_ascii=False)

    async def send(peer_id: str, message: dict) -> None:
        ws = sockets.get(peer_id)
        if ws is None:
            return
        try:
            await ws.send_text(dump(message))
        except Exception:  # a socket that just closed: its own task cleans up
            pass

    async def error(ws: WebSocket, code: str, message: str = "", **extra) -> None:
        await ws.send_text(dump({"op": "error", "code": code, "message": message, **extra}))

    async def locked_out(ws: WebSocket, peer: Peer) -> bool:
        left = lockout.locked(peer.key)
        if left > 0:
            await error(ws, "locked", "too many wrong codes or passwords", retry_s=int(left) + 1)
            return True
        return False

    async def failed(peer: Peer) -> None:
        if lockout.fail(peer.key):
            log.warning("address %s locked out for %d s after failed codes or passwords", peer.key, cfg.lockout_s)

    async def handle(peer: Peer, ws: WebSocket, m: dict) -> None:
        op = m.get("op")
        if op == "hello":
            peer.version = str(m.get("version", ""))[:32]
            peer.protocol = int(m.get("protocol", 0)) if isinstance(m.get("protocol"), int) else 0
            if peer.protocol != PROTOCOL:
                await error(ws, "protocol", f"this master speaks protocol {PROTOCOL}")
                return
            await ws.send_text(dump({"op": "welcome", "regions": regions(), "relays": relay_list(),
                                     "ice": {"stun": list(cfg.stun)}, "max_players": cfg.max_players}))
            return
        if peer.protocol != PROTOCOL:
            await error(ws, "hello_first")
            return
        if op == "create":
            if not create_limit.allow(peer.key):
                await error(ws, "rate_limited")
                return
            try:
                lobby = lobbies.create(peer, m)
            except RoomError as e:
                await error(ws, e.code, e.detail)
                return
            store.count_player(peer.key or peer.ip, clock(), in_rooms(), new_room=True)
            await ws.send_text(dump({"op": "created", "lobby": lobby.id, "ice": ice(peer), "regions": regions(),
                                     "relays": relay_list(), "room": lobby.item(relay_names())}))
        elif op == "update":
            lobby = lobbies.by_id.get(peer.lobby or "")
            if lobby is not None and lobby.host == peer.id:
                try:
                    lobby.apply(m, cfg.max_players)
                except RoomError as e:
                    await error(ws, e.code, e.detail)
        elif op == "find":
            if await locked_out(ws, peer):
                return
            if not find_limit.allow(peer.key):
                await error(ws, "rate_limited")
                return
            # Under a guessing storm from many addresses every lookup waits: answering the good ones only would tell
            # the guessers which codes exist.
            if not global_fails.available("*"):
                await error(ws, "busy", "too many wrong codes on this server; try again in a minute", retry_s=60)
                return
            lobby = lobbies.find(m.get("lookup", ""))
            if lobby is None:
                global_fails.allow("*")
                await failed(peer)
                await error(ws, "not_found", "no game with this code", left=lockout.left(peer.key))
                return
            await ws.send_text(dump({"op": "found", "lobby": lobby.id, "room": lobby.item(relay_names())}))
        elif op == "join":
            seat = m.get("seat", "")
            try:
                lobby = lobbies.joinable(peer, str(m.get("lobby", "")), seat)
            except RoomError as e:
                await error(ws, e.code, e.detail)
                return
            if lobby.locked:
                verifier = m.get("password_verifier")
                if not verifier:
                    await error(ws, "password_required", "", password_salt=lobby.password_salt)
                    return
                if await locked_out(ws, peer):
                    return
                if not lobby.password_ok(verifier):
                    await failed(peer)
                    await error(ws, "bad_password", "wrong password", left=lockout.left(peer.key))
                    return
            replaced = Lobbies.seat_holder(lobby, seat)
            _, gone = lobbies.join(peer, lobby.id, seat)
            for target, msg in gone:
                await send(target, msg)
            if replaced is not None:
                # His old socket, which the master had not yet seen die: its place is his new one's now.
                log.info("lobby %s: a member came back on his seat (%s replaces %s)", lobby.id, peer.id, replaced)
                old_ws = sockets.get(replaced)
                if old_ws is not None:
                    try:
                        await old_ws.close(code=1000)
                    except Exception:  # already closing
                        pass
            store.count_player(peer.key or peer.ip, clock(), in_rooms())
            answer = {"op": "joined", "lobby": lobby.id, "ice": ice(peer), "regions": regions(),
                      "relays": relay_list(), "peers": [p for p in lobby.members if p != peer.id],
                      "room": lobby.item(relay_names()), "seat": lobby.seats[peer.id]}
            if lobby.listed:
                answer["code"] = lobby.code
            await ws.send_text(dump(answer))
            await send(lobby.host, {"op": "peer", "peer": peer.id})
        elif op == "signal":
            data = m.get("data")
            if not isinstance(data, str) or len(data) > MAX_SIGNAL:
                await error(ws, "bad_signal")
                return
            target = lobbies.route(peer, str(m.get("to", "")))
            if target is None:
                await error(ws, "no_route")
                return
            await send(target, {"op": "signal", "from": lobbies.name_of(peer, target), "data": data})
        elif op == "list":
            q = m.get("q", "")
            await ws.send_text(dump({"op": "lobbies",
                                     "items": lobbies.listed(str(m.get("version", ""))[:32],
                                                             q[:64] if isinstance(q, str) else "", relay_names()),
                                     "regions": regions(), "relays": relay_list()}))
        elif op == "relays":
            await ws.send_text(dump({"op": "relays", "relays": relay_list()}))
        elif op == "leave":
            for target, msg in lobbies.leave(peer):
                await send(target, msg)
        elif op == "probe":
            # The host's direct port seen from the internet: the address the master sees and whether a connection
            # to it there goes through (docs/coop/protocol.md, section 5.1).
            # A refused probe is a "probed" too, never an "error": the room it is asked for goes on as it is.
            port = m.get("port")
            ip = peer.ip
            if not isinstance(port, int) or isinstance(port, bool) or not 1 <= port <= 65535:
                await ws.send_text(dump({"op": "probed", "ip": ip, "port": 0, "open": False, "error": "bad_port"}))
                return
            if not probe_limit.allow(peer.key):
                await ws.send_text(dump({"op": "probed", "ip": ip, "port": port, "open": False,
                                         "error": "rate_limited"}))
                return

            async def run() -> None:
                ok = probe_target(ip) and await probe(ip, port)
                answer = {"op": "probed", "ip": ip, "port": port, "open": ok}
                if ok:
                    answer["address"] = joinable_address(ip, port)
                await send(peer.id, answer)

            task = asyncio.create_task(run())
            probing.add(task)
            task.add_done_callback(probing.discard)
        elif op == "ping":
            await ws.send_text('{"op":"pong"}')
        else:
            await error(ws, "unknown_op")

    @app.websocket("/api/v1/ws")
    async def websocket(ws: WebSocket) -> None:
        ip = client_ip(ws.client.host if ws.client else None, ws.headers)
        key = address_key(ip)
        if store.ip_blocked(ip):
            await ws.close(code=1008)
            return
        # Over a limit of the address the socket is taken just long enough to say which one, so the game can tell
        # the player instead of showing a bare lost connection.
        refusal = None
        if not connect_limit.allow(key):
            refusal = ("rate_limited", "too many connections a minute from your address",
                       {"retry_s": max(1, -(-60 // max(1, cfg.connects_per_minute)))})
        elif per_ip.get(key, 0) >= cfg.max_connections_per_ip:
            refusal = ("too_many_connections", "too many connections from your address",
                       {"limit": cfg.max_connections_per_ip})
        if refusal is not None:
            await ws.accept()
            try:
                await error(ws, refusal[0], refusal[1], **refusal[2])
                await ws.close(code=1008)
            except Exception:  # the client already went away
                pass
            return
        await ws.accept()
        per_ip[key] = per_ip.get(key, 0) + 1
        peer = lobbies.new_peer(ip, key)
        sockets[peer.id] = ws
        messages = RateLimiter(cfg.messages_per_second, 1.0, burst=cfg.messages_per_second * 2)
        try:
            while True:
                text = await ws.receive_text()
                if len(text) > MAX_MESSAGE:
                    await ws.close(code=1009)
                    break
                if not messages.allow(peer.id):
                    await error(ws, "rate_limited")
                    continue
                try:
                    m = json.loads(text)
                except ValueError:
                    await error(ws, "bad_json")
                    continue
                if not isinstance(m, dict):
                    await error(ws, "bad_json")
                    continue
                await handle(peer, ws, m)
        except WebSocketDisconnect:
            pass
        finally:
            sockets.pop(peer.id, None)
            per_ip[key] = max(0, per_ip.get(key, 1) - 1)
            if per_ip[key] == 0:
                del per_ip[key]
            for target, msg in lobbies.drop(peer):
                await send(target, msg)

    return app


def main() -> None:  # pragma: no cover - the uvicorn entry for `python -m shmaster`
    import os

    import uvicorn

    if sys.argv[1:2] and sys.argv[1] in admin_cli.COMMANDS + ("--no-geo",):
        sys.exit(admin_cli.run(sys.argv[1:]))
    if sys.argv[1:] == ["secrets"]:
        # The generated secrets of a Docker setup: docker compose exec master python -m shmaster secrets
        cfg = Settings()
        print(f"SH_MASTER_ADMIN_TOKEN={cfg.admin_token}\nSH_MASTER_ENROLL_KEY={cfg.enroll_key}\n"
              f"SH_MASTER_RELAY_TOKEN={','.join(cfg.relay_tokens)}")
        return
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(name)s %(message)s")
    uvicorn.run(
        create_app(),
        host=os.environ.get("SH_MASTER_HOST", "127.0.0.1"),
        port=int(os.environ.get("SH_MASTER_PORT", str(DEFAULT_PORT))),
        proxy_headers=False,
        ws_max_size=MAX_MESSAGE,
        # The server's own pings keep a quiet signaling socket alive through Cloudflare (100 s idle limit) and nginx.
        ws_ping_interval=20.0,
        ws_ping_timeout=20.0,
    )
