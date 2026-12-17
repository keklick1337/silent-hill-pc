"""Settings from the environment (docs/coop/deployment.md lists them)."""

from __future__ import annotations

import ipaddress
import os
import secrets
from dataclasses import dataclass, field
from pathlib import Path

DEFAULT_PORT = 22898


def _list(name: str, default: str = "") -> list[str]:
    return [v.strip() for v in os.environ.get(name, default).split(",") if v.strip()]


def _int(name: str, default: int) -> int:
    try:
        return int(os.environ.get(name, default))
    except ValueError:
        return default


def _networks(values: list[str]) -> list[ipaddress.IPv4Network | ipaddress.IPv6Network]:
    out = []
    for v in values:
        try:
            out.append(ipaddress.ip_network(v, strict=False))
        except ValueError:
            pass
    return out


@dataclass
class Settings:
    database: str = field(default_factory=lambda: os.environ.get("SH_MASTER_DB", "master.sqlite3"))
    # Where generated secrets are kept when the environment leaves them empty (the Docker setup sets it).
    secrets_file: str = field(default_factory=lambda: os.environ.get("SH_MASTER_SECRETS_FILE", ""))
    # Bearer token of the admin endpoints; empty turns them off.
    admin_token: str = field(default_factory=lambda: os.environ.get("SH_MASTER_ADMIN_TOKEN", ""))
    # What a relay agent must show to register as pending; empty turns that off.
    enroll_key: str = field(default_factory=lambda: os.environ.get("SH_MASTER_ENROLL_KEY", ""))
    # A relay with no key (or a wrong one) may register too, as pending: it is offered to nobody until an admin
    # approves it (python -m shmaster approve <id>); "0" refuses relays without the enrollment key.
    open_enroll: bool = field(default_factory=lambda: os.environ.get("SH_MASTER_OPEN_ENROLL", "1") != "0")
    # Pending relays kept at most: more registrations wait until an admin approves, rejects or deletes some.
    max_pending: int = field(default_factory=lambda: _int("SH_MASTER_MAX_PENDING", 100))
    # The owner's relays show one of these instead and are approved at once.
    relay_tokens: list[str] = field(default_factory=lambda: _list("SH_MASTER_RELAY_TOKEN"))
    stun: list[str] = field(default_factory=lambda: _list("SH_MASTER_STUN"))
    # How long TURN credentials stay valid (coturn's use-auth-secret checks the time in the user name).
    turn_ttl_s: int = field(default_factory=lambda: _int("SH_MASTER_TURN_TTL", 6 * 3600))
    # A relay that has not reported for this long is offline and offered to nobody.
    relay_offline_s: int = field(default_factory=lambda: _int("SH_MASTER_RELAY_OFFLINE", 90))
    # Relays may name private addresses (a test on one machine or a LAN); off on a public server.
    allow_private_relays: bool = field(default_factory=lambda: os.environ.get("SH_MASTER_ALLOW_PRIVATE", "") == "1")
    # Behind a reverse proxy: the client's address is read from client_ip_header only when the connection comes from
    # one of these addresses or networks; from anyone else the header is ignored, so it cannot be forged.
    trusted_proxies: list[str] = field(default_factory=lambda: _list("SH_MASTER_TRUSTED_PROXIES", "127.0.0.1,::1"))
    client_ip_header: str = field(
        default_factory=lambda: os.environ.get("SH_MASTER_CLIENT_IP_HEADER", "X-Real-IP").strip().lower())
    max_lobbies: int = field(default_factory=lambda: _int("SH_MASTER_MAX_LOBBIES", 2000))
    max_players: int = field(default_factory=lambda: max(2, min(_int("SH_MASTER_MAX_PLAYERS", 16), 16)))
    max_connections_per_ip: int = field(default_factory=lambda: _int("SH_MASTER_MAX_CONN_PER_IP", 8))
    connects_per_minute: int = field(default_factory=lambda: _int("SH_MASTER_CONNECTS_PER_MIN", 30))
    messages_per_second: int = field(default_factory=lambda: _int("SH_MASTER_MSG_PER_S", 40))
    creates_per_minute: int = field(default_factory=lambda: _int("SH_MASTER_CREATES_PER_MIN", 6))
    finds_per_minute: int = field(default_factory=lambda: _int("SH_MASTER_FINDS_PER_MIN", 20))
    http_per_minute: int = field(default_factory=lambda: _int("SH_MASTER_HTTP_PER_MIN", 120))
    # Probes of a host's direct port (op "probe") an address may ask for a minute.
    probes_per_minute: int = field(default_factory=lambda: _int("SH_MASTER_PROBES_PER_MIN", 4))
    # Guessing protection of the short invitation codes and room passwords (docs/coop/security.md): an address with
    # this many failed code lookups or wrong passwords within the window is locked out of both for lockout_s.
    fail_limit: int = field(default_factory=lambda: _int("SH_MASTER_FAIL_LIMIT", 10))
    fail_window_s: int = field(default_factory=lambda: _int("SH_MASTER_FAIL_WINDOW", 900))
    lockout_s: int = field(default_factory=lambda: _int("SH_MASTER_LOCKOUT", 3600))
    # Failed code lookups of all addresses together; above it every lookup is refused for a while.
    global_fails_per_minute: int = field(default_factory=lambda: _int("SH_MASTER_GLOBAL_FAILS_PER_MIN", 600))

    def __post_init__(self) -> None:
        self.load_secrets()

    def proxy_networks(self):
        return _networks(self.trusted_proxies)

    def load_secrets(self) -> None:
        """Fills the empty admin token, enrollment key and relay token from secrets_file, generating what is missing,
        so a fresh Docker setup is secure without editing anything. Values set in the environment win."""
        if not self.secrets_file:
            return
        path = Path(self.secrets_file)
        kept: dict[str, str] = {}
        if path.exists():
            for line in path.read_text().splitlines():
                key, sep, value = line.partition("=")
                if sep and value.strip():
                    kept[key.strip()] = value.strip()
        changed = False
        for key in ("SH_MASTER_ADMIN_TOKEN", "SH_MASTER_ENROLL_KEY", "SH_MASTER_RELAY_TOKEN"):
            if key not in kept:
                kept[key] = secrets.token_urlsafe(32)
                changed = True
        if changed:
            path.parent.mkdir(parents=True, exist_ok=True)
            tmp = path.with_suffix(".tmp")
            fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
            with os.fdopen(fd, "w") as f:
                f.write("".join(f"{k}={v}\n" for k, v in kept.items()))
            os.replace(tmp, path)
        if not self.admin_token:
            self.admin_token = kept["SH_MASTER_ADMIN_TOKEN"]
        if not self.enroll_key:
            self.enroll_key = kept["SH_MASTER_ENROLL_KEY"]
        if not self.relay_tokens:
            self.relay_tokens = [kept["SH_MASTER_RELAY_TOKEN"]]
