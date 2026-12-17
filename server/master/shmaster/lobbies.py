"""Rooms (lobbies) in memory: who hosts, who joined, the lookup value of the invitation code, what the room browser
shows of a public room.

A room lives as long as its host's WebSocket, and its code with it. The master keeps the lookup value of a private
room's code, never the code (docs/coop/security.md); a public room's code is kept so who joins from the list can be
handed it, after the password check when the room has one. Of a password the master holds only a verifier.
"""

from __future__ import annotations

import hashlib
import hmac
import re
import secrets
import unicodedata
from dataclasses import dataclass, field

LOOKUP = re.compile(r"^[0-9a-f]{64}$")
# A public room's code: 8 symbols like any invitation code; up to 32 for hosts of older versions, which drew 20.
CODE = re.compile(r"^[0-9A-Z]{8,32}$")
SALT = re.compile(r"^[0-9a-f]{32}$")
VERIFIER = re.compile(r"^[0-9a-f]{64}$")
SEAT = re.compile(r"^[0-9a-f]{32}$")
# Names of things in the game's data (a map, a story, a character): readable, optionally namespaced.
DATA_NAME = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_.:-]{0,95}$")
MOD_ID = re.compile(r"^[A-Za-z0-9_-][A-Za-z0-9_.-]{0,63}$")
HASH = re.compile(r"^[0-9a-f]{8,64}$")
RELAY_ID = re.compile(r"^r-[0-9a-f]{12}$")
DIFFICULTIES = {-1: "easy", 0: "normal", 1: "hard"}
MAX_MODS = 64
MAX_PING_MS = 9999
NAME_LEN = 32


class RoomError(ValueError):
    """An error code of the protocol (docs/coop/protocol.md, section 5) and what was wrong."""

    def __init__(self, code: str, detail: str = ""):
        super().__init__(code)
        self.code = code
        self.detail = detail


def clean_text(value, limit: int = NAME_LEN) -> str:
    """A name as people see it: no control, format (bidirectional) or unassigned characters, spaces collapsed, at most
    `limit` characters."""
    if not isinstance(value, str):
        return ""
    out = []
    for ch in unicodedata.normalize("NFC", value):
        cat = unicodedata.category(ch)
        if ch.isspace() or cat[0] == "Z":
            out.append(" ")
        elif cat[0] != "C":
            out.append(ch)
    return " ".join("".join(out).split())[:limit]


def _data_name(value, what: str) -> str:
    if value is None or value == "":
        return ""
    if not isinstance(value, str) or not DATA_NAME.match(value):
        raise RoomError("bad_room", f"{what} is not a data name")
    return value


def _difficulty(value) -> str:
    if value is None or value == "":
        return ""
    if isinstance(value, bool):
        raise RoomError("bad_room", "difficulty")
    if isinstance(value, int) and value in DIFFICULTIES:
        return DIFFICULTIES[value]
    if isinstance(value, str) and value in DIFFICULTIES.values():
        return value
    raise RoomError("bad_room", "difficulty is easy, normal, hard or -1..1")


def _mods(value) -> list[dict]:
    if value is None:
        return []
    if not isinstance(value, list) or len(value) > MAX_MODS:
        raise RoomError("bad_room", f"mods is a list of at most {MAX_MODS}")
    out = []
    for m in value:
        if not isinstance(m, dict):
            raise RoomError("bad_room", "a mod is {id, version, hash}")
        mod_id, version, digest = m.get("id"), m.get("version", ""), m.get("hash", "")
        if not isinstance(mod_id, str) or not MOD_ID.match(mod_id):
            raise RoomError("bad_room", "a mod id is a plain folder name")
        if not isinstance(digest, str) or (digest and not HASH.match(digest)):
            raise RoomError("bad_room", "a mod hash is lower-case hex")
        out.append({"id": mod_id, "version": clean_text(version, 32), "hash": digest})
    return out


def _roster(value, limit: int) -> list[dict]:
    if not isinstance(value, list) or len(value) > limit:
        raise RoomError("bad_room", f"roster is a list of at most {limit} players")
    out = []
    for p in value:
        if not isinstance(p, dict):
            raise RoomError("bad_room", "a roster entry is {name, character}")
        out.append({"name": clean_text(p.get("name")) or "Player", "character": _data_name(p.get("character"),
                                                                                            "character")})
    return out


MAX_PINGS = 32  # relays a host reports its round trips to


def _relay(value) -> str:
    if value is None or value in ("", "auto", "all"):
        return value or ""
    if not isinstance(value, str) or not RELAY_ID.match(value):
        raise RoomError("bad_room", "relay is '', 'all', 'auto' or a relay id")
    return value


def _pings(value) -> dict[str, int]:
    """The host's round trip to each relay: {relay id: ms}. Each joiner adds his own and takes the relay with the
    shortest way (docs/coop/protocol.md, section 5.1)."""
    if not isinstance(value, dict) or len(value) > MAX_PINGS:
        raise RoomError("bad_room", f"pings is {{relay id: ms}} of at most {MAX_PINGS} relays")
    out = {}
    for k, v in value.items():
        if not isinstance(k, str) or not RELAY_ID.match(k):
            raise RoomError("bad_room", "pings: a key is a relay id")
        if isinstance(v, bool) or not isinstance(v, int) or not 0 <= v <= MAX_PING_MS:
            raise RoomError("bad_room", f"pings: a value is 0..{MAX_PING_MS} ms")
        out[k] = v
    return out


def _ping(value) -> int:
    if isinstance(value, bool) or not isinstance(value, int) or not -1 <= value <= MAX_PING_MS:
        raise RoomError("bad_room", f"ping is -1 (unknown) or 0..{MAX_PING_MS} ms")
    return value


def verifier_hash(verifier: str) -> bytes:
    return hashlib.sha256(verifier.encode()).digest()


@dataclass
class Peer:
    id: str
    ip: str
    key: str = ""  # what the address is limited by (ratelimit.address_key)
    version: str = ""
    protocol: int = 0
    lobby: str | None = None
    hosting: bool = False


@dataclass
class Lobby:
    id: str
    host: str  # peer id
    lookup: str
    listed: bool
    name: str
    max_players: int
    version: str
    code: str = ""
    password_salt: str = ""
    password_hash: bytes = b""  # SHA-256 of the verifier the host registered
    players: int = 1
    started: bool = False
    closed: bool = False  # the host closed it from the game's pause menu: off the list, nobody joins
    map: str = ""
    story: str = ""
    difficulty: str = ""
    mods: list[dict] = field(default_factory=list)
    relay: str = ""
    ping: int = -1  # the host's round trip to its relay in ms, as it measured it; -1 unknown
    pings: dict[str, int] = field(default_factory=dict)  # the host's round trip to each relay ("all" rooms)
    roster: list[dict] = field(default_factory=list)
    members: list[str] = field(default_factory=list)  # joiners' peer ids
    # Each joiner's seat: a secret handed to him with `joined`. A join that shows it takes his place at once, so a
    # player whose old socket the master has not seen die yet (up to a ping timeout) is not refused as `full`.
    seats: dict[str, str] = field(default_factory=dict)  # peer id -> seat

    @property
    def locked(self) -> bool:
        return bool(self.password_hash)

    def password_ok(self, verifier) -> bool:
        if not self.locked:
            return True
        if not isinstance(verifier, str) or not VERIFIER.match(verifier):
            return False
        return hmac.compare_digest(verifier_hash(verifier), self.password_hash)

    def item(self, relay_names: dict[str, str] | None = None) -> dict:
        out = {
            "lobby": self.id,
            "name": self.name,
            "players": self.players,
            "max_players": self.max_players,
            "full": self.players >= self.max_players,
            "version": self.version,
            "started": self.started,
            "state": "in_game" if self.started else "waiting",
            "locked": self.locked,
            "map": self.map,
            "story": self.story,
            "difficulty": self.difficulty,
            "mods": self.mods,
            "relay": self.relay,
            "relay_name": (relay_names or {}).get(self.relay, ""),
            "ping": self.ping,
            "pings": self.pings,
            "roster": self.roster,
        }
        if self.locked:
            out["password_salt"] = self.password_salt
        return out

    def apply(self, m: dict, max_cap: int) -> None:
        """The room's description from a create or update message; a key left out keeps its value. Everything is
        checked before anything changes, so a bad update changes nothing."""
        changes: dict = {}
        if "name" in m:
            # The host renames the room; a name that cleans to nothing keeps the one it has.
            name = clean_text(m["name"])
            if name:
                changes["name"] = name
        if "map" in m:
            changes["map"] = _data_name(m["map"], "map")
        if "story" in m:
            changes["story"] = _data_name(m["story"], "story")
        if "difficulty" in m:
            changes["difficulty"] = _difficulty(m["difficulty"])
        if "mods" in m:
            changes["mods"] = _mods(m["mods"])
        if "relay" in m:
            changes["relay"] = _relay(m["relay"])
        if "roster" in m:
            changes["roster"] = _roster(m["roster"], max_cap)
        if "ping" in m:
            changes["ping"] = _ping(m["ping"])
        if "pings" in m:
            changes["pings"] = _pings(m["pings"])
        for k, v in changes.items():
            setattr(self, k, v)
        if "roster" in changes:
            self.players = max(1, min(len(self.roster), self.max_players))
        elif isinstance(m.get("players"), int) and not isinstance(m.get("players"), bool):
            self.players = max(1, min(m["players"], self.max_players))
        if "started" in m:
            self.started = bool(m["started"])
        if "closed" in m:
            self.closed = bool(m["closed"])


class Lobbies:
    def __init__(self, max_lobbies: int, max_players: int = 16):
        self.max_lobbies = max_lobbies
        self.max_players = max_players
        self.by_id: dict[str, Lobby] = {}
        self.by_lookup: dict[str, str] = {}
        self.peers: dict[str, Peer] = {}

    def new_peer(self, ip: str, key: str = "") -> Peer:
        p = Peer(id="p-" + secrets.token_hex(8), ip=ip, key=key or ip)
        self.peers[p.id] = p
        return p

    def create(self, host: Peer, m: dict) -> Lobby:
        if host.lobby is not None:
            raise RoomError("already_in_lobby")
        lookup = m.get("lookup", "")
        if not isinstance(lookup, str) or not LOOKUP.match(lookup):
            raise RoomError("bad_lookup", "64 lower-case hex digits")
        if lookup in self.by_lookup:
            raise RoomError("lookup_taken")
        listed = bool(m.get("listed", False))
        code = m.get("code", "")
        if listed and (not isinstance(code, str) or not CODE.match(code)):
            raise RoomError("bad_code", "a public room's code is 8 to 32 of 0-9 A-Z")
        salt, verifier = m.get("password_salt", ""), m.get("password_verifier", "")
        if verifier or salt:
            if not listed:
                raise RoomError("bad_password", "a private room has no password: its code is the secret")
            if not isinstance(salt, str) or not SALT.match(salt) or not isinstance(verifier, str) or \
                    not VERIFIER.match(verifier):
                raise RoomError("bad_password", "password_salt is 32 and password_verifier 64 lower-case hex digits")
        if len(self.by_id) >= self.max_lobbies:
            raise RoomError("server_full")
        max_players = m.get("max_players", 4)
        if not isinstance(max_players, int) or isinstance(max_players, bool):
            max_players = 4
        lobby = Lobby(
            id="l-" + secrets.token_hex(8),
            host=host.id,
            lookup=lookup,
            listed=listed,
            name=clean_text(m.get("name")) or "Silent Hill",
            max_players=max(2, min(max_players, self.max_players)),
            version=host.version[:32],
            code=code if listed else "",
            password_salt=salt if verifier else "",
            password_hash=verifier_hash(verifier) if verifier else b"",
        )
        lobby.apply(m, self.max_players)
        self.by_id[lobby.id] = lobby
        self.by_lookup[lookup] = lobby.id
        host.lobby = lobby.id
        host.hosting = True
        return lobby

    def find(self, lookup: str) -> Lobby | None:
        lid = self.by_lookup.get(lookup) if isinstance(lookup, str) and LOOKUP.match(lookup) else None
        return self.by_id.get(lid) if lid else None

    def join(self, peer: Peer, lobby_id: str, seat: str = "") -> tuple[Lobby, list[tuple[str, dict]]]:
        """Checks everything but the password and adds the peer, in the place of the member whose seat he shows; the
        lobby and the messages to send because of the member he replaces."""
        lobby = self.joinable(peer, lobby_id, seat)
        out: list[tuple[str, dict]] = []
        old = self.seat_holder(lobby, seat)
        if old is not None:
            out = self.leave(self.peers[old]) if old in self.peers else []
            if old in lobby.members:
                lobby.members.remove(old)
            lobby.seats.pop(old, None)
        lobby.members.append(peer.id)
        lobby.seats[peer.id] = secrets.token_hex(16)
        peer.lobby = lobby.id
        return lobby, out

    @staticmethod
    def seat_holder(lobby: Lobby, seat) -> str | None:
        """The member whose seat this is, if any."""
        if not isinstance(seat, str) or not SEAT.match(seat):
            return None
        for member, held in lobby.seats.items():
            if hmac.compare_digest(held, seat):
                return member
        return None

    def joinable(self, peer: Peer, lobby_id: str, seat: str = "") -> Lobby:
        if peer.lobby is not None:
            raise RoomError("already_in_lobby")
        lobby = self.by_id.get(lobby_id)
        if lobby is None:
            raise RoomError("not_found")
        # A game in progress takes players too (they arrive beside the host); a closed one takes nobody.
        if lobby.closed:
            raise RoomError("closed")
        taken = len(lobby.members) - (1 if self.seat_holder(lobby, seat) is not None else 0)
        if taken + 1 >= lobby.max_players:
            raise RoomError("full")
        if peer.version and lobby.version and peer.version != lobby.version:
            raise RoomError("version")
        return lobby

    def listed(self, version: str, query: str = "", relay_names: dict[str, str] | None = None,
               limit: int = 500) -> list[dict]:
        q = clean_text(query).casefold()
        rooms = [
            l for l in self.by_id.values()
            if l.listed and not l.closed and (not version or l.version == version) and (not q or q in l.name.casefold())
        ]
        # Rooms with a free place first, then the fuller ones, as a server browser sorts by default.
        rooms.sort(key=lambda l: (l.players >= l.max_players, -l.players, l.name.casefold(), l.id))
        return [l.item(relay_names) for l in rooms[:limit]]

    def leave(self, peer: Peer) -> list[tuple[str, dict]]:
        """Takes the peer out of its lobby; the messages to send because of it (peer id, message)."""
        out: list[tuple[str, dict]] = []
        lobby = self.by_id.get(peer.lobby) if peer.lobby else None
        if lobby is not None:
            if lobby.host == peer.id:
                for m in lobby.members:
                    out.append((m, {"op": "peer_left", "peer": "host"}))
                    if m in self.peers:
                        self.peers[m].lobby = None
                del self.by_id[lobby.id]
                self.by_lookup.pop(lobby.lookup, None)
            elif peer.id in lobby.members:
                lobby.members.remove(peer.id)
                lobby.seats.pop(peer.id, None)
                out.append((lobby.host, {"op": "peer_left", "peer": peer.id}))
                # The mesh of a master session: every other joiner hears of it too.
                for m in lobby.members:
                    out.append((m, {"op": "peer_left", "peer": peer.id}))
        peer.lobby = None
        peer.hosting = False
        return out

    def drop(self, peer: Peer) -> list[tuple[str, dict]]:
        out = self.leave(peer)
        self.peers.pop(peer.id, None)
        return out

    def route(self, sender: Peer, to: str) -> str | None:
        """The peer id a signal of `sender` to `to` goes to, when both are in one lobby. "host" names the host."""
        lobby = self.by_id.get(sender.lobby) if sender.lobby else None
        if lobby is None:
            return None
        target = lobby.host if to == "host" else to
        if target == sender.id:
            return None
        if target == lobby.host or target in lobby.members:
            return target
        return None

    def name_of(self, sender: Peer, receiver: str) -> str:
        """How `receiver` knows `sender`: a joiner knows its host as "host"."""
        lobby = self.by_id.get(sender.lobby) if sender.lobby else None
        if lobby is not None and lobby.host == sender.id:
            return "host"
        return sender.id
