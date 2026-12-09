#!/usr/bin/env python3
"""The relay agent: runs beside coturn, registers the relay with the master server and reports every few seconds.

The master answers each report with the relay's state; once the relay is approved (at once with the owner's relay
token, else by an admin) the answer carries coturn's shared secret (static-auth-secret), which the agent writes to the
secret file for coturn. A revoked or blocked relay gets no secret: the agent empties the file, and coturn then accepts
no new credentials. A master that forgot the relay (a new database) answers 401: the agent registers again. Python
standard library only; it sleeps between reports and needs a few megabytes.

Settings, by priority: the command line, the environment, a config file (relay.conf beside this file, or --config),
lines KEY=VALUE with the environment's names:
  SH_RELAY_MASTER       --master       the master's base URL, https://master.example.org (required)
  SH_RELAY_KEY          --key          the master's relay token (pre-approved) or its enrollment key (pending)
  SH_RELAY_NAME         --name         what players see, "US New York"; empty: "Country, City" by GeoIP, else the IP
  SH_RELAY_REGION       --region       a region id shared by several relays of one place (optional)
  SH_RELAY_TURN_URL     --turn-url     turn:host:port players reach coturn at; empty: the address the master sees
  SH_RELAY_TURN_PORT    --turn-port    coturn's listening port when the master fills in the address (3478)
  SH_RELAY_STUN         --stun         host:port the game pings; empty: the TURN address
  SH_RELAY_GEOIP_URL    --geoip-url    lookup services, space-separated, {ip} replaced; "off" disables the lookup
  SH_RELAY_STATE        --state        the agent's id and token (relay-state.json, mode 0600)
  SH_RELAY_SECRET_FILE  --secret-file  coturn's secret (turn-secret)
"""

from __future__ import annotations

import argparse
import ipaddress
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

TIMEOUT_S = 10
GEOIP_TIMEOUT_S = 5
# Free services without a key. ip-api.com gives country names but only over plain HTTP; ipinfo.io gives a country code
# over HTTPS. Only the relay's own public address is sent.
GEOIP_DEFAULT = "http://ip-api.com/json/{ip}?fields=status,country,city,query https://ipinfo.io/{ip}/json"
GEOIP_CACHE_S = 30 * 24 * 3600
GEOIP_RETRY_S = 1800
OPTIONS = {
    "master": "SH_RELAY_MASTER",
    "key": "SH_RELAY_KEY",
    "name": "SH_RELAY_NAME",
    "region": "SH_RELAY_REGION",
    "turn_url": "SH_RELAY_TURN_URL",
    "turn_port": "SH_RELAY_TURN_PORT",
    "stun": "SH_RELAY_STUN",
    "geoip_url": "SH_RELAY_GEOIP_URL",
    "state": "SH_RELAY_STATE",
    "secret_file": "SH_RELAY_SECRET_FILE",
}
DEFAULTS = {"turn_port": "3478", "geoip_url": GEOIP_DEFAULT, "state": "relay-state.json",
            "secret_file": "turn-secret"}


def log(text: str) -> None:
    print(f"relay agent: {text}", file=sys.stderr, flush=True)


def request(url: str, body: dict | None = None, token: str = "", timeout: float = TIMEOUT_S) -> tuple[int, dict]:
    """A JSON request; (0, {}) when nothing answered."""
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(url, data=data, method="POST" if body is not None else "GET",
                                 headers={"Content-Type": "application/json", "User-Agent": "shpc-relay-agent"})
    if token:
        req.add_header("Authorization", "Bearer " + token)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, json.loads(r.read(65536) or b"{}")
    except urllib.error.HTTPError as e:
        try:
            return e.code, json.loads(e.read(65536) or b"{}")
        except ValueError:
            return e.code, {}
    except (OSError, ValueError):
        # Down, restarting or unreachable (URLError is an OSError): the caller waits and tries again.
        return 0, {}


def post(url: str, body: dict, token: str = "") -> tuple[int, dict]:
    return request(url, body, token)


def write_private(path: Path, text: str) -> None:
    tmp = path.with_suffix(path.suffix + ".tmp")
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        f.write(text)
    os.replace(tmp, path)


def udp_sockets() -> int:
    """A rough load: the UDP sockets open on this host (coturn opens one per relayed allocation)."""
    n = 0
    for name in ("/proc/net/udp", "/proc/net/udp6"):
        try:
            with open(name, "rb") as f:
                n += max(0, f.read().count(b"\n") - 1)
        except OSError:
            pass
    return n


def _clean(value, limit: int = 40) -> str:
    """A field of a GeoIP answer, which is untrusted: printable, short."""
    if not isinstance(value, str):
        return ""
    return " ".join("".join(ch for ch in value if ch.isprintable()).split())[:limit]


def turn_host_ip(turn_url: str) -> str:
    """The address in a TURN URL, when it names one rather than a host name."""
    m = re.match(r"^turns?:(?:\[([0-9A-Fa-f:.]+)\]|([0-9.]+)):\d+", turn_url or "")
    if not m:
        return ""
    try:
        return str(ipaddress.ip_address(m.group(1) or m.group(2)))
    except ValueError:
        return ""


def geoip_lookup(services: str, ip: str = "", fetch=request) -> dict | None:
    """{"ip", "country", "city"} of `ip` (the caller's own address when empty) from the first service that answers."""
    for template in services.split():
        url = template.replace("{ip}/", f"{ip}/" if ip else "").replace("{ip}", ip)
        code, body = fetch(url, None, "", GEOIP_TIMEOUT_S)
        if code != 200 or not isinstance(body, dict) or body.get("status") == "fail":
            continue
        country, city = _clean(body.get("country")), _clean(body.get("city"))
        if country or city:
            return {"ip": _clean(body.get("query") or body.get("ip") or ip, 64), "country": country, "city": city}
    return None


def geoip_name(cache: Path, services: str, ip: str = "", fetch=request, now: float | None = None) -> str:
    """'Country, City' of this relay, from the cache when it is fresh and of the same address; empty when unknown."""
    now = time.time() if now is None else now
    try:
        kept = json.loads(cache.read_text())
        if now - kept.get("when", 0) < GEOIP_CACHE_S and (not ip or kept.get("ip") == ip) and kept.get("name"):
            return kept["name"]
    except (OSError, ValueError, AttributeError):
        pass
    if services.strip().lower() == "off":
        return ""
    found = geoip_lookup(services, ip, fetch)
    if not found:
        return ""
    name = ", ".join(p for p in (found["country"], found["city"]) if p)
    try:
        write_private(cache, json.dumps({**found, "name": name, "when": now}))
    except OSError:
        pass
    return name


class Agent:
    def __init__(self, master: str, state_file: Path, secret_file: Path, post_fn=post, load_fn=udp_sockets):
        self.master = master.rstrip("/")
        self.state_file = state_file
        self.secret_file = secret_file
        self.post = post_fn
        self.load = load_fn
        try:
            self.state: dict = json.loads(state_file.read_text()) if state_file.exists() else {}
        except ValueError:
            self.state = {}
        self.name = ""  # a display name to send with the next report

    def register(self, key: str, name: str, region: str = "", region_name: str = "", turn_url: str = "",
                 turn_port: int = 3478, stun: str = "") -> bool:
        if self.state.get("token"):
            return True
        code, body = self.post(self.master + "/api/v1/relays/register", {
            "enroll_key": key, "name": name, "region": region, "region_name": region_name, "turn_url": turn_url,
            "turn_port": turn_port, "stun": stun})
        if code != 200:
            log(f"registration refused ({code}): {body.get('detail', body) if code else 'master unreachable'}")
            return False
        self.state = {"id": body["id"], "token": body["token"], "public_ip": body.get("public_ip", "")}
        write_private(self.state_file, json.dumps(self.state))
        log(f"registered as {body['id']} ({body.get('name', '')}, {body.get('turn_url', '')}): {body.get('state')}")
        if body.get("turn_secret"):
            self._secret(body["turn_secret"], body.get("state", ""))
        return True

    def _secret(self, secret: str, state: str) -> None:
        current = self.secret_file.read_text() if self.secret_file.exists() else ""
        if secret != current:
            write_private(self.secret_file, secret)
            log(f"{state}: secret {'set' if secret else 'cleared'}")

    def forget(self) -> None:
        """The master no longer knows this relay: register again from scratch."""
        self.state = {}
        try:
            self.state_file.unlink()
        except FileNotFoundError:
            pass

    def report(self) -> int:
        """One heartbeat; the seconds until the next."""
        body_out = {"load": self.load(), "sessions": 0}
        if self.name:
            body_out["name"] = self.name
        code, body = self.post(self.master + "/api/v1/relays/heartbeat", body_out, self.state.get("token", ""))
        if code == 200:
            if self.name and body.get("name") == self.name:
                self.name = ""
            self._secret(body.get("turn_secret") or "", body.get("state", ""))
            return max(5, min(int(body.get("every_s", 30)), 300))
        if code == 401:
            # Forgotten (the master's database is new): coturn keeps its secret until the new registration answers.
            log("the master does not know this relay any more: registering again")
            self.forget()
            return 1
        if code == 403:
            # Revoked or blocked: coturn stops accepting new credentials.
            if self.secret_file.exists() and self.secret_file.read_text():
                write_private(self.secret_file, "")
            log(f"the master refuses this relay ({body.get('detail', '')})")
            return 60
        log(f"master unreachable or failing ({code})")
        return 15


def read_config(path: Path) -> dict[str, str]:
    out: dict[str, str] = {}
    try:
        lines = path.read_text().splitlines()
    except OSError:
        return out
    for line in lines:
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        key, sep, value = line.partition("=")
        if sep:
            out[key.strip()] = value.strip().strip('"').strip("'")
    return out


def settings(argv: list[str] | None = None, environ=os.environ) -> dict[str, str]:
    p = argparse.ArgumentParser(description="Silent Hill PC relay agent (docs/coop/relay.md)")
    p.add_argument("master_url", nargs="?", help="the master's URL (as --master)")
    p.add_argument("--config", help="a file of KEY=VALUE lines (default: relay.conf beside this file)")
    for opt in OPTIONS:
        p.add_argument("--" + opt.replace("_", "-"), dest=opt)
    a = p.parse_args(argv)
    config = read_config(Path(a.config) if a.config else Path(__file__).resolve().parent / "relay.conf")
    out = {}
    for opt, env_name in OPTIONS.items():
        value = getattr(a, opt)
        if opt == "master" and not value:
            value = a.master_url
        if not value:
            value = environ.get(env_name) or (environ.get("SH_RELAY_ENROLL_KEY") if opt == "key" else None)
        if not value:
            value = config.get(env_name) or (config.get("SH_RELAY_ENROLL_KEY") if opt == "key" else None)
        out[opt] = value or DEFAULTS.get(opt, "")
    return out


def main(argv: list[str] | None = None) -> int:
    s = settings(argv)
    if not s["master"]:
        log("no master: give its URL as an argument, --master, SH_RELAY_MASTER or in relay.conf")
        return 2
    state_file = Path(s["state"])
    agent = Agent(s["master"], state_file, Path(s["secret_file"]))
    cache = state_file.with_name("geoip.json")
    try:
        turn_port = int(s["turn_port"])
    except ValueError:
        turn_port = 3478
    configured = s["name"]
    name = configured or geoip_name(cache, s["geoip_url"], turn_host_ip(s["turn_url"]))
    if not configured:
        log(f"name by GeoIP: {name}" if name else "GeoIP lookup failed: the relay is named by its address for now")
    geoip_retry = 0.0 if name else time.monotonic() + GEOIP_RETRY_S
    while True:
        while not agent.register(s["key"], name, s["region"], "", s["turn_url"], turn_port, s["stun"]):
            time.sleep(30)
        wait = agent.report()
        if geoip_retry and time.monotonic() >= geoip_retry:
            name = geoip_name(cache, s["geoip_url"], turn_host_ip(s["turn_url"]) or agent.state.get("public_ip", ""))
            geoip_retry = 0.0 if name else time.monotonic() + GEOIP_RETRY_S
            if name:
                log(f"name by GeoIP: {name}")
                agent.name = name
        time.sleep(wait)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(0)
