"""Token buckets and lock-outs by key (a client address, a socket): small, in memory, enough for one master process."""

from __future__ import annotations

import ipaddress
import time
from collections import deque
from dataclasses import dataclass


def address_key(ip: str) -> str:
    """The key an address is limited by. An IPv6 host usually owns a whole /64, so the /64 is one key."""
    try:
        a = ipaddress.ip_address(ip)
    except ValueError:
        return ip
    if a.version == 6:
        if a.ipv4_mapped is not None:
            return str(a.ipv4_mapped)
        return str(ipaddress.ip_network(f"{a}/64", strict=False))
    return str(a)


@dataclass
class _Bucket:
    tokens: float
    stamp: float


class RateLimiter:
    def __init__(self, per_period: int, period_s: float, burst: int | None = None, clock=time.monotonic):
        self.rate = per_period / period_s
        self.burst = float(burst if burst is not None else per_period)
        self.clock = clock
        self._buckets: dict[str, _Bucket] = {}

    def allow(self, key: str, cost: float = 1.0) -> bool:
        now = self.clock()
        b = self._buckets.get(key)
        if b is None:
            b = _Bucket(self.burst, now)
            self._buckets[key] = b
        b.tokens = min(self.burst, b.tokens + (now - b.stamp) * self.rate)
        b.stamp = now
        if b.tokens < cost:
            return False
        b.tokens -= cost
        if len(self._buckets) > 50000:
            self._prune(now)
        return True

    def available(self, key: str, cost: float = 1.0) -> bool:
        """Whether allow() would pass now, without taking anything."""
        b = self._buckets.get(key)
        if b is None:
            return self.burst >= cost
        return min(self.burst, b.tokens + (self.clock() - b.stamp) * self.rate) >= cost

    def _prune(self, now: float) -> None:
        full = [k for k, b in self._buckets.items() if b.tokens + (now - b.stamp) * self.rate >= self.burst]
        for k in full:
            del self._buckets[k]


class Lockout:
    """Failures counted per key in a sliding window; `limit` of them lock the key out for `lockout_s`. A success does
    not reset the count: a guesser who also knows one good code must not be able to clear his failures with it."""

    def __init__(self, limit: int, window_s: float, lockout_s: float, clock=time.monotonic):
        self.limit = max(1, limit)
        self.window_s = window_s
        self.lockout_s = lockout_s
        self.clock = clock
        self._fails: dict[str, deque] = {}
        self._until: dict[str, float] = {}

    def locked(self, key: str) -> float:
        """Seconds the key stays locked out, 0 when it is not."""
        until = self._until.get(key)
        if until is None:
            return 0.0
        left = until - self.clock()
        if left <= 0:
            del self._until[key]
            return 0.0
        return left

    def fail(self, key: str) -> bool:
        """Counts a failure; True when the key is locked out now."""
        now = self.clock()
        q = self._fails.setdefault(key, deque())
        q.append(now)
        while q and now - q[0] > self.window_s:
            q.popleft()
        if len(q) >= self.limit:
            self._until[key] = now + self.lockout_s
            q.clear()
        if len(self._fails) > 50000:
            self._prune(now)
        return self.locked(key) > 0

    def left(self, key: str) -> int:
        """Failures the key may still make before the lock-out."""
        if self.locked(key) > 0:
            return 0
        now = self.clock()
        q = self._fails.get(key, ())
        return max(0, self.limit - sum(1 for t in q if now - t <= self.window_s))

    def _prune(self, now: float) -> None:
        for k in [k for k, q in self._fails.items() if not q or now - q[-1] > self.window_s]:
            del self._fails[k]
        for k in [k for k, t in self._until.items() if t <= now]:
            del self._until[k]
