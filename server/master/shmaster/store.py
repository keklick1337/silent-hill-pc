"""The relay registry in SQLite: relays with their state, the hash of each agent's token and the TURN secret."""

from __future__ import annotations

import base64
import hashlib
import hmac
import ipaddress
import re
import secrets
import sqlite3
import threading
import time
from dataclasses import dataclass

STATES = ("pending", "approved", "revoked", "blocked")
_ID = re.compile(r"^[a-z0-9][a-z0-9-]{0,31}$")
_HOST = re.compile(r"^[A-Za-z0-9.-]{1,253}$")


def token_hash(token: str) -> str:
    return hashlib.sha256(token.encode()).hexdigest()


def turn_credentials(secret: str, ttl_s: int, now: float | None = None, user: str = "shpc") -> tuple[str, str]:
    """coturn's REST credentials (use-auth-secret): the user name is the expiry time and a user, the password its
    HMAC-SHA1. coturn counts its per-user quota by the part after the colon, so each player gets a user of his own."""
    expiry = int((now if now is not None else time.time()) + ttl_s)
    username = f"{expiry}:{user}"
    digest = hmac.new(secret.encode(), username.encode(), hashlib.sha1).digest()
    return username, base64.b64encode(digest).decode()


def _split_host_port(rest: str) -> tuple[str, str] | None:
    m = re.match(r"^(\[[0-9A-Fa-f:.]+\]|[^:?/\[\]]+):(\d{1,5})$", rest)
    return (m.group(1), m.group(2)) if m else None


def _check_host(host: str, allow_private: bool) -> str | None:
    if host.startswith("["):
        host = host[1:-1]
        try:
            ip = ipaddress.IPv6Address(host)
        except ValueError:
            return "the host name is not valid"
    else:
        if not _HOST.match(host):
            return "the host name is not valid"
        try:
            ip = ipaddress.ip_address(host)
        except ValueError:
            ip = None
            if host.lower() == "localhost" or host.lower().endswith(".localhost") or "." not in host:
                if not allow_private:
                    return "a local host name is not a public relay"
    if ip is not None and not allow_private and (
        ip.is_private or ip.is_loopback or ip.is_link_local or ip.is_multicast or ip.is_reserved or ip.is_unspecified
    ):
        return "a private address is not a public relay"
    return None


def check_turn_url(url: str, allow_private: bool) -> str | None:
    """A relay's public TURN address, 'turn:host:port[?transport=udp|tcp]' or 'turns:...' (an IPv6 address in
    brackets). The master never connects to it (no request is ever made to an address a relay names); it is only
    handed to players. None when acceptable, else why not."""
    m = re.match(r"^(turns?):([^?]+?)(\?transport=(udp|tcp))?$", url)
    hp = _split_host_port(m.group(2)) if m else None
    if not hp:
        return "the TURN address must be turn:host:port or turns:host:port"
    if not 0 < int(hp[1]) < 65536:
        return "the port is out of range"
    return _check_host(hp[0], allow_private)


def check_stun(endpoint: str, allow_private: bool) -> str | None:
    """A relay's STUN endpoint 'host:port' (coturn answers STUN binding requests on its listening port), which the game
    pings to measure the round trip."""
    hp = _split_host_port(endpoint)
    if not hp:
        return "the STUN endpoint must be host:port"
    if not 0 < int(hp[1]) < 65536:
        return "the port is out of range"
    return _check_host(hp[0], allow_private)


def stun_of(turn_url: str) -> str:
    """The STUN endpoint of a plain TURN URL: the same host and port. A TLS-only relay (turns:) is pinged on 3478."""
    m = re.match(r"^(turns?):([^?]+?)(\?transport=(udp|tcp))?$", turn_url)
    hp = _split_host_port(m.group(2)) if m else None
    if not hp:
        return ""
    return f"{hp[0]}:{hp[1]}" if m.group(1) == "turn" else f"{hp[0]}:3478"


@dataclass
class Relay:
    id: str
    name: str
    region: str
    region_name: str
    turn_url: str
    secret: str
    state: str
    created: float
    last_seen: float
    load: int
    sessions: int
    stun: str = ""
    ip: str = ""  # the address the registration came from (an admin's view only, never the players')
    via: str = ""  # what it showed: "token" (approved at once), "key" (the enrollment key) or "open" (nothing)

    def online(self, now: float, offline_s: int) -> bool:
        return self.state == "approved" and now - self.last_seen <= offline_s

    def public(self, now: float, offline_s: int) -> dict:
        return {
            "id": self.id,
            "name": self.name,
            "region": self.region,
            "region_name": self.region_name,
            "turn_url": self.turn_url,
            "stun": self.stun,
            "state": self.state,
            "online": self.online(now, offline_s),
            "last_seen": int(self.last_seen),
            "load": self.load,
            "sessions": self.sessions,
        }

    def admin(self, now: float, offline_s: int) -> dict:
        """What an admin sees: the public view, where the registration came from and what it showed."""
        return {**self.public(now, offline_s), "ip": self.ip, "via": self.via, "created": int(self.created),
                "seen": now - self.last_seen <= offline_s}


class Store:
    def __init__(self, path: str):
        self._lock = threading.Lock()
        self._db = sqlite3.connect(path, check_same_thread=False)
        self._db.execute(
            "CREATE TABLE IF NOT EXISTS relays (id TEXT PRIMARY KEY, name TEXT, region TEXT, region_name TEXT,"
            " turn_url TEXT, secret TEXT, token_hash TEXT, state TEXT, created REAL, last_seen REAL,"
            " load INTEGER DEFAULT 0, sessions INTEGER DEFAULT 0)"
        )
        columns = {r[1] for r in self._db.execute("PRAGMA table_info(relays)")}
        for column in ("stun", "ip", "via"):
            if column not in columns:
                self._db.execute(f"ALTER TABLE relays ADD COLUMN {column} TEXT DEFAULT ''")
        self._db.execute("CREATE TABLE IF NOT EXISTS blocked_ips (ip TEXT PRIMARY KEY, why TEXT, since REAL)")
        # The front page's statistics. A player is a keyed hash of his address, never the address: the key stays in
        # this database, so the table tells nobody who played.
        self._db.execute("CREATE TABLE IF NOT EXISTS stats_players (day TEXT, who TEXT, PRIMARY KEY (day, who))")
        self._db.execute("CREATE TABLE IF NOT EXISTS stats_days (day TEXT PRIMARY KEY, peak INTEGER DEFAULT 0,"
                         " rooms INTEGER DEFAULT 0)")
        self._db.execute("CREATE TABLE IF NOT EXISTS meta (name TEXT PRIMARY KEY, value TEXT)")
        self._db.execute("INSERT OR IGNORE INTO meta VALUES ('stats_key', ?)", (secrets.token_hex(32),))
        self._db.commit()
        self._stats_key = self._db.execute("SELECT value FROM meta WHERE name = 'stats_key'").fetchone()[0].encode()

    def close(self) -> None:
        self._db.close()

    @staticmethod
    def _relay(row) -> Relay:
        return Relay(*row)

    _COLS = ("id, name, region, region_name, turn_url, secret, state, created, last_seen, load, sessions, stun, ip,"
             " via")

    def register(self, name: str, region: str, region_name: str, turn_url: str, stun: str = "",
                 approved: bool = False, ip: str = "", via: str = "", max_pending: int = 0) -> tuple[Relay, str]:
        """A new relay, or a relay that registers again (its agent lost its token, or the master lost its database):
        the entry with the same TURN address is taken over with a new token. A blocked or revoked entry stays so, and
        an approved one can be taken over only by a pre-approved registration: an enrollment key alone must not
        capture a relay players already use."""
        if region and not _ID.match(region):
            raise ValueError("the region id is lowercase letters, digits and '-'")
        token = secrets.token_urlsafe(32)
        now = time.time()
        with self._lock:
            row = self._db.execute(f"SELECT {self._COLS} FROM relays WHERE turn_url = ? ORDER BY created DESC",
                                   (turn_url,)).fetchone()
            old = self._relay(row) if row else None
            if old is not None:
                if old.state in ("blocked", "revoked"):
                    raise PermissionError(old.state)
                if old.state == "approved" and not approved:
                    raise FileExistsError("this TURN address is registered and approved: an admin must delete it")
                relay_id = old.id
                self._db.execute(
                    "UPDATE relays SET name = ?, region = ?, region_name = ?, stun = ?, token_hash = ?, state = ?,"
                    " last_seen = ?, ip = ?, via = ? WHERE id = ?",
                    (name[:64], region or relay_id, (region_name or name)[:64], stun, token_hash(token),
                     "approved" if approved else old.state, now, ip[:64], via, relay_id),
                )
            else:
                if not approved and max_pending > 0:
                    pending = self._db.execute("SELECT COUNT(*) FROM relays WHERE state = 'pending'").fetchone()[0]
                    if pending >= max_pending:
                        raise OverflowError("too many relays wait for approval; try again later")
                relay_id = "r-" + secrets.token_hex(6)
                self._db.execute(
                    "INSERT INTO relays (id, name, region, region_name, turn_url, secret, token_hash, state, created,"
                    " last_seen, stun, ip, via) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                    (relay_id, name[:64], region or relay_id, (region_name or name)[:64], turn_url,
                     secrets.token_urlsafe(32), token_hash(token), "approved" if approved else "pending", now, now,
                     stun, ip[:64], via),
                )
            self._db.commit()
        return self.get(relay_id), token

    def rename(self, relay_id: str, name: str) -> None:
        """A new display name from the agent (a GeoIP lookup that succeeded later); a relay without a region of its own
        is shown by its name."""
        with self._lock:
            self._db.execute("UPDATE relays SET name = ?, region_name = CASE WHEN region = id THEN ? ELSE region_name"
                             " END WHERE id = ?", (name[:64], name[:64], relay_id))
            self._db.commit()

    def get(self, relay_id: str) -> Relay | None:
        with self._lock:
            row = self._db.execute(f"SELECT {self._COLS} FROM relays WHERE id = ?", (relay_id,)).fetchone()
        return self._relay(row) if row else None

    def by_token(self, token: str) -> Relay | None:
        with self._lock:
            row = self._db.execute(
                f"SELECT {self._COLS} FROM relays WHERE token_hash = ?", (token_hash(token),)
            ).fetchone()
        return self._relay(row) if row else None

    def all(self) -> list[Relay]:
        with self._lock:
            rows = self._db.execute(f"SELECT {self._COLS} FROM relays ORDER BY created").fetchall()
        return [self._relay(r) for r in rows]

    def set_state(self, relay_id: str, state: str) -> bool:
        assert state in STATES
        with self._lock:
            cur = self._db.execute("UPDATE relays SET state = ? WHERE id = ?", (state, relay_id))
            self._db.commit()
        return cur.rowcount == 1

    def delete(self, relay_id: str) -> bool:
        with self._lock:
            cur = self._db.execute("DELETE FROM relays WHERE id = ?", (relay_id,))
            self._db.commit()
        return cur.rowcount == 1

    def heartbeat(self, relay_id: str, load: int, sessions: int, now: float | None = None) -> None:
        with self._lock:
            self._db.execute(
                "UPDATE relays SET last_seen = ?, load = ?, sessions = ? WHERE id = ?",
                (now if now is not None else time.time(), max(0, min(load, 1_000_000)), max(0, sessions), relay_id),
            )
            self._db.commit()

    def block_ip(self, ip: str, why: str) -> None:
        with self._lock:
            self._db.execute("INSERT OR REPLACE INTO blocked_ips VALUES (?, ?, ?)", (ip, why[:200], time.time()))
            self._db.commit()

    def unblock_ip(self, ip: str) -> bool:
        with self._lock:
            cur = self._db.execute("DELETE FROM blocked_ips WHERE ip = ?", (ip,))
            self._db.commit()
        return cur.rowcount == 1

    def ip_blocked(self, ip: str) -> bool:
        with self._lock:
            return self._db.execute("SELECT 1 FROM blocked_ips WHERE ip = ?", (ip,)).fetchone() is not None

    def blocked_ips(self) -> list[dict]:
        with self._lock:
            rows = self._db.execute("SELECT ip, why, since FROM blocked_ips ORDER BY since").fetchall()
        return [{"ip": r[0], "why": r[1], "since": int(r[2])} for r in rows]

    @staticmethod
    def day_of(now: float) -> str:
        return time.strftime("%Y-%m-%d", time.gmtime(now))

    def count_player(self, address: str, now: float, in_rooms: int, new_room: bool = False) -> None:
        """A player hosted or joined a room: he counts once for the day (UTC), and the day keeps its largest number
        of players in rooms at one time and its number of rooms."""
        day = self.day_of(now)
        who = hmac.new(self._stats_key, address.encode(), hashlib.sha256).hexdigest()[:20]
        with self._lock:
            self._db.execute("INSERT OR IGNORE INTO stats_players VALUES (?, ?)", (day, who))
            self._db.execute("INSERT OR IGNORE INTO stats_days (day) VALUES (?)", (day,))
            self._db.execute("UPDATE stats_days SET peak = MAX(peak, ?), rooms = rooms + ? WHERE day = ?",
                             (in_rooms, 1 if new_room else 0, day))
            self._db.commit()

    def stats(self) -> dict:
        """Players a day since the first one, and everyone who ever played."""
        with self._lock:
            days = self._db.execute(
                "SELECT d.day, (SELECT COUNT(*) FROM stats_players p WHERE p.day = d.day), d.peak, d.rooms"
                " FROM stats_days d ORDER BY d.day").fetchall()
            total = self._db.execute("SELECT COUNT(DISTINCT who) FROM stats_players").fetchone()[0]
        return {"total_players": total,
                "days": [{"day": d, "players": n, "peak": peak, "rooms": rooms} for d, n, peak, rooms in days]}
