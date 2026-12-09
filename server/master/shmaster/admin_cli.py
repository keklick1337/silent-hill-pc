"""The admin's command line on the master's host (docs/coop/deployment.md): relays waiting for approval and the others,
approval, revocation, blocking. It works on the master's database directly, so a running master sees every change
at its relays' next heartbeat; in Docker: docker compose exec master python -m shmaster relays."""

from __future__ import annotations

import argparse
import json
import sys
import time
import urllib.request

from .settings import Settings
from .store import Relay, Store

COMMANDS = ("relays", "pending", "show", "approve", "revoke", "block", "delete")

# Where an address's country, city and provider are looked up; asked only by this command, never by the server.
GEOIP_URL = "http://ip-api.com/json/{ip}?fields=status,country,countryCode,regionName,city,isp,org,as,hosting"


def geoip(ip: str, cache: dict[str, dict]) -> dict:
    if not ip:
        return {}
    if ip not in cache:
        try:
            with urllib.request.urlopen(GEOIP_URL.format(ip=ip), timeout=4) as r:
                data = json.load(r)
            cache[ip] = data if data.get("status") == "success" else {}
        except (OSError, ValueError):
            cache[ip] = {}
    return cache[ip]


def ago(t: float, now: float) -> str:
    s = int(max(0, now - t))
    for unit, size in (("d", 86400), ("h", 3600), ("m", 60)):
        if s >= size:
            return f"{s // size}{unit} ago"
    return f"{s}s ago"


def place(geo: dict) -> str:
    return ", ".join(p for p in (geo.get("countryCode", ""), geo.get("city", "")) if p) or "?"


def table(rows: list[list[str]]) -> str:
    widths = [max(len(r[i]) for r in rows) for i in range(len(rows[0]))]
    return "\n".join("  ".join(c.ljust(w) for c, w in zip(r, widths)).rstrip() for r in rows)


def list_relays(store: Store, cfg: Settings, which: str, geo_on: bool) -> int:
    now = time.time()
    relays = [r for r in store.all() if which == "all" or r.state == which]
    if not relays:
        print(f"no relays ({which})")
        return 0
    cache: dict[str, dict] = {}
    rows = [["ID", "STATE", "ONLINE", "IP", "WHERE (GeoIP)", "NAME (its own)", "TURN", "REGISTERED", "SEEN", "BY",
             "LOAD"]]
    for r in relays:
        rows.append([r.id, r.state, "yes" if now - r.last_seen <= cfg.relay_offline_s else "no", r.ip or "?",
                     place(geoip(r.ip, cache)) if geo_on else "-", r.name, r.turn_url, ago(r.created, now),
                     ago(r.last_seen, now), r.via or "?", str(r.load)])
    print(table(rows))
    pending = sum(1 for r in relays if r.state == "pending")
    if pending:
        print(f"\n{pending} waiting: python -m shmaster approve <id>  (show <id> for details, block <id> to refuse)")
    return 0


def show(store: Store, cfg: Settings, relay: Relay, geo_on: bool) -> int:
    now = time.time()
    geo = geoip(relay.ip, {}) if geo_on else {}
    lines = [
        ("id", relay.id), ("state", relay.state), ("name (its own)", relay.name),
        ("region", f"{relay.region} ({relay.region_name})"), ("TURN", relay.turn_url), ("STUN", relay.stun),
        ("registered from", relay.ip or "?"), ("registered with", {"token": "the relay token (approved at once)",
                                                                    "key": "the enrollment key", "open": "no key"}
                                                                   .get(relay.via, "?")),
        ("registered", f"{time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(relay.created))} "
                       f"({ago(relay.created, now)})"),
        ("last seen", f"{ago(relay.last_seen, now)}, "
                      f"{'online' if now - relay.last_seen <= cfg.relay_offline_s else 'offline'}"),
        ("load / sessions", f"{relay.load} / {relay.sessions}"),
    ]
    if geo:
        lines += [("country", f"{geo.get('country', '')} ({geo.get('countryCode', '')})"),
                  ("region / city", f"{geo.get('regionName', '')} / {geo.get('city', '')}"),
                  ("provider", geo.get("isp", "")), ("organisation", geo.get("org", "")), ("AS", geo.get("as", "")),
                  ("data centre", "yes" if geo.get("hosting") else "no")]
    elif geo_on:
        lines.append(("GeoIP", "no answer"))
    width = max(len(k) for k, _ in lines)
    print("\n".join(f"{k.ljust(width)}  {v}" for k, v in lines))
    return 0


def run(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(prog="python -m shmaster", description="The master's relays: list and approve.")
    parser.add_argument("--no-geo", action="store_true", help="no GeoIP lookups (ip-api.com) of the addresses")
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("relays", help="list the relays")
    p.add_argument("which", nargs="?", default="all", choices=("all", "pending", "approved", "revoked", "blocked"))
    sub.add_parser("pending", help="list the relays waiting for approval")
    for name, what in (("show", "everything known of a relay"), ("approve", "offer it to players"),
                       ("revoke", "stop offering it (it may not register again)"),
                       ("block", "refuse it for good"), ("delete", "forget it (it may register again)")):
        p = sub.add_parser(name, help=what)
        p.add_argument("ids", nargs="+", metavar="id")
        if name == "block":
            p.add_argument("--ip", action="store_true",
                           help="also refuse its address everywhere on the master (rooms included)")
    args = parser.parse_args(argv)
    cfg = Settings()
    store = Store(cfg.database)
    try:
        if args.command in ("relays", "pending"):
            return list_relays(store, cfg, "pending" if args.command == "pending" else args.which, not args.no_geo)
        status = 0
        for relay_id in args.ids:
            relay = store.get(relay_id)
            if relay is None:
                print(f"{relay_id}: no such relay", file=sys.stderr)
                status = 1
                continue
            if args.command == "show":
                show(store, cfg, relay, not args.no_geo)
            elif args.command == "delete":
                store.delete(relay_id)
                print(f"{relay_id}: deleted")
            else:
                state = {"approve": "approved", "revoke": "revoked", "block": "blocked"}[args.command]
                store.set_state(relay_id, state)
                print(f"{relay_id} ({relay.name}, {relay.ip or '?'}): {state}")
                if args.command == "block" and args.ip and relay.ip:
                    store.block_ip(relay.ip, f"relay {relay_id} blocked")
                    print(f"{relay.ip}: blocked")
        return status
    finally:
        store.close()
