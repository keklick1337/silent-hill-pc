"""The room browser, passwords, the guessing protection of short invitation codes, client addresses behind a proxy,
pre-approved relays and generated secrets."""

import hashlib
import json
import os

import pytest
from fastapi.testclient import TestClient

from shmaster.app import create_app
from shmaster.lobbies import clean_text
from shmaster.ratelimit import Lockout, address_key
from shmaster.settings import Settings

LOOKUP_A = "a" * 64
LOOKUP_B = "b" * 64
SALT = "00112233445566778899aabbccddeeff"
ROOM_KEY_INFO = b"silent-hill-pc multiplayer room key v1"
LOOKUP_SALT = b"silent-hill-pc multiplayer lobby lookup v1"
ALPHABET = "23456789ABCDEFGHJKMNPQRSTUVWXYZ"


def password_verifier(password: str, salt_hex: str) -> str:
    """What the game sends: docs/coop/protocol.md, section 6."""
    return hashlib.pbkdf2_hmac("sha256", password.strip().encode(),
                               b"silent-hill-pc room password verifier v1:" + salt_hex.encode(), 100_000).hex()


def password_key(password: str, salt_hex: str) -> bytes:
    return hashlib.pbkdf2_hmac("sha256", password.strip().encode(),
                               b"silent-hill-pc room password key v1:" + salt_hex.encode(), 100_000)


def hkdf(ikm: bytes, salt: bytes, info: bytes) -> bytes:
    import hmac
    prk = hmac.new(salt, ikm, hashlib.sha256).digest()
    return hmac.new(prk, info + b"\x01", hashlib.sha256).digest()


def ws_send(ws, **m):
    ws.send_text(json.dumps(m))


def ws_recv(ws):
    return json.loads(ws.receive_text())


def hello(ws, version="1.0.0"):
    ws_send(ws, op="hello", version=version, protocol=1)
    m = ws_recv(ws)
    assert m["op"] == "welcome"
    return m


def sync(ws):
    ws_send(ws, op="ping")
    assert ws_recv(ws)["op"] == "pong"


ROOM = {
    "lookup": LOOKUP_A, "listed": True, "code": "ABCDEFGH", "name": "  Toluca‮ Lake\x07 ", "max_players": 6,
    "map": "silenthill:Cafe", "story": "silenthill:MainStory", "difficulty": 0,
    "mods": [{"id": "cybil_story", "version": "1.2", "hash": "ab" * 32}],
    "relay": "auto", "roster": [{"name": "Harry 1", "character": "Harry"}],
}


def test_room_fields_listed_and_updated(client):
    with client.websocket_connect("/api/v1/ws") as host:
        hello(host)
        ws_send(host, op="create", **ROOM)
        created = ws_recv(host)
        assert created["op"] == "created"
        room = created["room"]
        assert room["name"] == "Toluca Lake"  # bidirectional and control characters removed
        assert room["max_players"] == 6 and room["players"] == 1 and room["state"] == "waiting"
        assert room["difficulty"] == "normal" and room["map"] == "silenthill:Cafe"
        assert room["mods"] == [{"id": "cybil_story", "version": "1.2", "hash": "ab" * 32}]
        assert room["roster"] == [{"name": "Harry 1", "character": "Harry"}] and room["locked"] is False
        assert room["ping"] == -1  # not measured yet
        assert "code" not in json.dumps(client.get("/api/v1/lobbies").json())  # never in the list
        ws_send(host, op="update", started=True, map="silenthill:School", ping=38,
                roster=[{"name": "Harry 1", "character": "Harry"}, {"name": "Cybil", "character": "Cybil"}])
        sync(host)
        item = client.get("/api/v1/lobbies").json()["items"][0]
        assert item["state"] == "in_game" and item["players"] == 2 and item["map"] == "silenthill:School"
        assert item["ping"] == 38 and item["pings"] == {}
        # A room on every relay: the host's round trip to each, for the joiners' own sums.
        ws_send(host, op="update", relay="all", pings={"r-0123456789ab": 31, "r-ba9876543210": 120})
        sync(host)
        item = client.get("/api/v1/lobbies").json()["items"][0]
        assert item["relay"] == "all" and item["pings"] == {"r-0123456789ab": 31, "r-ba9876543210": 120}
        # A bad update changes nothing and says why.
        ws_send(host, op="update", map="../etc", started=False)
        assert ws_recv(host)["code"] == "bad_room"
        assert client.get("/api/v1/lobbies").json()["items"][0]["state"] == "in_game"
        # The host renames the room; an empty name keeps the old one.
        ws_send(host, op="update", name="  Brookhaven\x07 ")
        sync(host)
        assert client.get("/api/v1/lobbies").json()["items"][0]["name"] == "Brookhaven"
        ws_send(host, op="update", name=" ")
        sync(host)
        assert client.get("/api/v1/lobbies").json()["items"][0]["name"] == "Brookhaven"
        assert client.get("/api/v1/lobbies", params={"q": "brook"}).json()["items"]


@pytest.mark.parametrize("field,value", [
    ("mods", [{"id": "../x", "hash": ""}]), ("mods", [{"id": "a"}] * 65), ("difficulty", 5),
    ("roster", [{"name": "x"}] * 17), ("relay", "somewhere"), ("story", "a b"), ("ping", 10000), ("ping", "5"),
    ("ping", True), ("pings", {"r-0123456789ab": 10000}), ("pings", {"../x": 5}), ("pings", [5]),
    ("pings", {f"r-{i:012x}": 1 for i in range(33)}), ("pings", {"r-0123456789ab": True}),
])
def test_bad_room_fields(client, field, value):
    with client.websocket_connect("/api/v1/ws") as host:
        hello(host)
        ws_send(host, op="create", **{**ROOM, field: value})
        assert ws_recv(host)["code"] == "bad_room"


def test_name_players_and_listing_order(client):
    with client.websocket_connect("/api/v1/ws") as a, client.websocket_connect("/api/v1/ws") as b, \
            client.websocket_connect("/api/v1/ws") as c:
        for ws, lookup, name, mx in ((a, "1" * 64, "x" * 40, 99), (b, "2" * 64, "Full room", 2),
                                     (c, "3" * 64, "", 1)):
            hello(ws)
            ws_send(ws, op="create", lookup=lookup, listed=True, code="ABCDEFGHJK", name=name, max_players=mx)
            assert ws_recv(ws)["op"] == "created"
        ws_send(b, op="update", players=2)
        sync(b)
        items = client.get("/api/v1/lobbies").json()["items"]
        assert [i["name"] for i in items] == ["Silent Hill", "x" * 32, "Full room"]  # full rooms last
        assert items[1]["max_players"] == 16 and items[0]["max_players"] == 2 and items[2]["full"] is True
        assert [i["name"] for i in client.get("/api/v1/lobbies", params={"q": "FULL"}).json()["items"]] == \
            ["Full room"]
        ws_send(a, op="list", q="xxx")
        assert len(ws_recv(a)["items"]) == 1


def test_clean_text():
    assert clean_text("a​b‮c\n d\te") == "abc d e"
    assert clean_text(5) == ""
    assert len(clean_text("é" * 50)) == 32


def test_public_room_password(client):
    good = password_verifier("hunter2", SALT)
    with client.websocket_connect("/api/v1/ws") as host, client.websocket_connect("/api/v1/ws") as joiner:
        hello(host)
        ws_send(host, op="create", **{**ROOM, "password_salt": SALT, "password_verifier": good})
        lobby = ws_recv(host)["lobby"]
        item = client.get("/api/v1/lobbies").json()["items"][0]
        assert item["locked"] is True and item["password_salt"] == SALT
        assert good not in json.dumps(item)
        hello(joiner)
        ws_send(joiner, op="join", lobby=lobby)
        assert ws_recv(joiner) == {"op": "error", "code": "password_required", "message": "", "password_salt": SALT}
        ws_send(joiner, op="join", lobby=lobby, password_verifier=password_verifier("hunter3", SALT))
        wrong = ws_recv(joiner)
        assert wrong["code"] == "bad_password" and wrong["left"] == 9
        ws_send(joiner, op="join", lobby=lobby, password_verifier="zz")
        assert ws_recv(joiner)["code"] == "bad_password"
        ws_send(joiner, op="join", lobby=lobby, password_verifier=good)
        joined = ws_recv(joiner)
        assert joined["op"] == "joined" and joined["code"] == "ABCDEFGH"


def test_private_room_has_no_password(client):
    with client.websocket_connect("/api/v1/ws") as host:
        hello(host)
        ws_send(host, op="create", lookup=LOOKUP_A, listed=False, password_salt=SALT,
                password_verifier=password_verifier("x", SALT))
        assert ws_recv(host)["code"] == "bad_password"
        ws_send(host, op="create", lookup=LOOKUP_A, listed=True, code="ABCDEFGH", password_salt="short",
                password_verifier="00" * 32)
        assert ws_recv(host)["code"] == "bad_password"


def test_failed_lookups_lock_out_and_expire(client, settings, clock):
    with client.websocket_connect("/api/v1/ws") as host, client.websocket_connect("/api/v1/ws") as guesser:
        hello(host)
        ws_send(host, op="create", lookup=LOOKUP_A, listed=False)
        lobby = ws_recv(host)["lobby"]
        hello(guesser)
        for i in range(settings.fail_limit):
            ws_send(guesser, op="find", lookup=f"{i:064x}")
            m = ws_recv(guesser)
            assert m["code"] == "not_found" and m["left"] == settings.fail_limit - i - 1
        # Locked out: even the right code is not looked up, so the answer says nothing about it.
        ws_send(guesser, op="find", lookup=LOOKUP_A)
        m = ws_recv(guesser)
        assert m["code"] == "locked" and 0 < m["retry_s"] <= settings.lockout_s + 1
        clock.now += settings.lockout_s + 1
        ws_send(guesser, op="find", lookup=LOOKUP_A)
        assert ws_recv(guesser)["lobby"] == lobby


def test_wrong_passwords_share_the_lock_out(client, settings):
    settings.fail_limit = 3
    app = create_app(settings)
    with TestClient(app) as c, c.websocket_connect("/api/v1/ws") as host, c.websocket_connect("/api/v1/ws") as j:
        hello(host)
        ws_send(host, op="create", **{**ROOM, "password_salt": SALT,
                                      "password_verifier": password_verifier("pw", SALT)})
        lobby = ws_recv(host)["lobby"]
        hello(j)
        ws_send(j, op="find", lookup=LOOKUP_B)
        assert ws_recv(j)["code"] == "not_found"
        for _ in range(2):
            ws_send(j, op="join", lobby=lobby, password_verifier="00" * 32)
            assert ws_recv(j)["code"] == "bad_password"
        ws_send(j, op="join", lobby=lobby, password_verifier=password_verifier("pw", SALT))
        assert ws_recv(j)["code"] == "locked"
        ws_send(j, op="find", lookup=LOOKUP_A)
        assert ws_recv(j)["code"] == "locked"
    app.state.store.close()


def test_global_failed_lookups(client, settings, clock):
    settings.global_fails_per_minute = 3
    app = create_app(settings, clock=clock)
    with TestClient(app) as c, c.websocket_connect("/api/v1/ws") as host:
        hello(host)
        ws_send(host, op="create", lookup=LOOKUP_A, listed=False)
        ws_recv(host)
        # Each guesser stays under its own limit; together they exhaust the server's.
        for i in range(3):
            with c.websocket_connect("/api/v1/ws") as g:
                hello(g)
                ws_send(g, op="find", lookup=f"{i:064x}")
                assert ws_recv(g)["code"] == "not_found"
        ws_send(host, op="find", lookup=LOOKUP_A)
        assert ws_recv(host)["code"] == "busy"
        clock.now += 60
        ws_send(host, op="find", lookup=LOOKUP_A)
        assert ws_recv(host)["op"] == "found"
    app.state.store.close()


def test_find_rate_limit(client, settings):
    with client.websocket_connect("/api/v1/ws") as ws:
        hello(ws)
        ws_send(ws, op="create", lookup=LOOKUP_A, listed=False)
        ws_recv(ws)
        codes = []
        for _ in range(settings.finds_per_minute + 1):
            ws_send(ws, op="find", lookup=LOOKUP_A)
            codes.append(ws_recv(ws).get("code", "found"))
        assert codes[0] == "found" and codes[-1] == "rate_limited"


def test_lockout_unit():
    t = [0.0]
    lo = Lockout(3, 10, 100, clock=lambda: t[0])
    assert not lo.fail("k") and not lo.fail("k")
    t[0] = 11  # the first two left the window
    assert not lo.fail("k") and lo.left("k") == 2
    assert not lo.fail("k") and lo.fail("k") and lo.locked("k") == 100
    t[0] = 112
    assert lo.locked("k") == 0 and lo.left("k") == 3


def test_address_keys():
    assert address_key("2001:db8:1:2:3:4:5:6") == address_key("2001:db8:1:2:ffff::1") == "2001:db8:1:2::/64"
    assert address_key("::ffff:1.2.3.4") == "1.2.3.4"
    assert address_key("1.2.3.4") == "1.2.3.4"


@pytest.mark.parametrize("peer,header,value,seen", [
    ("127.0.0.1", "X-Real-IP", "203.0.113.9", "203.0.113.9"),  # from the proxy: believed
    ("198.51.100.1", "X-Real-IP", "203.0.113.9", "198.51.100.1"),  # from anyone else: ignored
    ("127.0.0.1", "X-Real-IP", "garbage", "127.0.0.1"),
    ("172.29.228.1", "X-Real-IP", "2001:db8::5", "2001:db8::5"),  # a network in the list
])
def test_client_address_behind_proxy(settings, peer, header, value, seen):
    settings.trusted_proxies = ["127.0.0.1", "172.29.228.0/24"]
    app = create_app(settings)
    with TestClient(app, client=(peer, 40000)) as c:
        assert c.get("/api/v1/whoami", headers={header: value}).json() == {"ip": seen}
    app.state.store.close()


def test_forwarded_for_takes_the_proxy_entry(settings):
    settings.trusted_proxies = ["127.0.0.1"]
    settings.client_ip_header = "x-forwarded-for"
    app = create_app(settings)
    with TestClient(app, client=("127.0.0.1", 40000)) as c:
        # The left entries come from the client and may be forged; the last is what nginx saw.
        assert c.get("/api/v1/whoami", headers={"X-Forwarded-For": "6.6.6.6, 203.0.113.9"}).json()["ip"] == \
            "203.0.113.9"
    app.state.store.close()


def relay_body(key, **kw):
    return {"enroll_key": key, "name": "US, New York", **kw}


def test_pre_approved_relay_listed_with_stun(settings):
    settings.relay_tokens = ["owner-token"]
    app = create_app(settings)
    with TestClient(app, client=("9.9.9.9", 40000)) as c:
        # No TURN address given: the master takes the address the registration came from.
        r = c.post("/api/v1/relays/register", json=relay_body("owner-token")).json()
        assert r["state"] == "approved" and r["turn_url"] == "turn:9.9.9.9:3478" and r["stun"] == "9.9.9.9:3478"
        assert r["public_ip"] == "9.9.9.9" and len(r["turn_secret"]) > 20
        c.post("/api/v1/relays/heartbeat", json={"load": 1}, headers={"Authorization": "Bearer " + r["token"]})
        relays = c.get("/api/v1/relays").json()["relays"]
        assert relays == [{"id": r["id"], "name": "US, New York", "region": r["id"], "stun": "9.9.9.9:3478",
                           "load": 1}]
        with c.websocket_connect("/api/v1/ws") as ws:
            assert hello(ws)["relays"] == relays
            ws_send(ws, op="create", lookup=LOOKUP_A, listed=True, code="ABCDEFGH", relay=r["id"])
            created = ws_recv(ws)
            assert created["ice"]["turn"][0]["relay"] == r["id"]
            assert created["room"]["relay_name"] == "US, New York"
            ws_send(ws, op="relays")
            assert ws_recv(ws)["relays"] == relays
        # The enrollment key alone gives a pending relay that is not offered.
        p = c.post("/api/v1/relays/register", json=relay_body("enroll-secret", turn_url="turn:1.1.1.1:3478",
                                                             name="")).json()
        assert p["state"] == "pending" and p["turn_secret"] == "" and p["name"] == "1.1.1.1"
        assert len(c.get("/api/v1/relays").json()["relays"]) == 1
    app.state.store.close()


def test_registering_again_takes_over_the_entry(settings):
    settings.relay_tokens = ["owner-token"]
    app = create_app(settings)
    with TestClient(app) as c:
        first = c.post("/api/v1/relays/register", json=relay_body("owner-token", turn_url="turn:9.9.9.9:3478")).json()
        # An enrollment key cannot capture an approved relay.
        assert c.post("/api/v1/relays/register",
                      json=relay_body("enroll-secret", turn_url="turn:9.9.9.9:3478")).status_code == 409
        again = c.post("/api/v1/relays/register", json=relay_body("owner-token", turn_url="turn:9.9.9.9:3478",
                                                                  name="Europe Germany")).json()
        assert again["id"] == first["id"] and again["token"] != first["token"] and again["name"] == "Europe Germany"
        assert again["turn_secret"] == first["turn_secret"]  # coturn goes on with the same secret
        assert c.post("/api/v1/relays/heartbeat", json={},
                      headers={"Authorization": "Bearer " + first["token"]}).status_code == 401
        hb = c.post("/api/v1/relays/heartbeat", json={"name": "Germany, Frankfurt"},
                    headers={"Authorization": "Bearer " + again["token"]}).json()
        assert hb["name"] == "Germany, Frankfurt"
        assert c.get("/api/v1/regions").json()["regions"][0]["name"] == "Germany, Frankfurt"
        c.post(f"/api/v1/admin/relays/{first['id']}/block", headers={"Authorization": "Bearer admin-secret"})
        assert c.post("/api/v1/relays/register",
                      json=relay_body("owner-token", turn_url="turn:9.9.9.9:3478")).status_code == 403
    app.state.store.close()


def test_relays_survive_a_master_restart(settings):
    settings.relay_tokens = ["owner-token"]
    app = create_app(settings)
    with TestClient(app) as c:
        r = c.post("/api/v1/relays/register", json=relay_body("owner-token", turn_url="turn:9.9.9.9:3478")).json()
    app.state.store.close()
    app = create_app(settings)
    with TestClient(app) as c:
        hb = c.post("/api/v1/relays/heartbeat", json={}, headers={"Authorization": "Bearer " + r["token"]})
        assert hb.status_code == 200 and hb.json()["state"] == "approved"
    app.state.store.close()


def test_generated_secrets(tmp_path, monkeypatch):
    for k in ("SH_MASTER_ADMIN_TOKEN", "SH_MASTER_ENROLL_KEY", "SH_MASTER_RELAY_TOKEN"):
        monkeypatch.delenv(k, raising=False)
    monkeypatch.setenv("SH_MASTER_SECRETS_FILE", str(tmp_path / "secrets.env"))
    a = Settings()
    assert len(a.admin_token) >= 40 and len(a.enroll_key) >= 40 and len(a.relay_tokens[0]) >= 40
    assert os.stat(tmp_path / "secrets.env").st_mode & 0o077 == 0
    b = Settings()
    assert (b.admin_token, b.enroll_key, b.relay_tokens) == (a.admin_token, a.enroll_key, a.relay_tokens)
    monkeypatch.setenv("SH_MASTER_RELAY_TOKEN", "mine")
    assert Settings().relay_tokens == ["mine"]


def test_password_and_code_reference_values():
    """The values docs/coop/protocol.md gives as test vectors for the game's implementation."""
    assert password_verifier("hunter2", SALT) == REFERENCE["verifier"]
    assert password_key("hunter2", SALT).hex() == REFERENCE["password_key"]
    code = "ABCD2345"
    assert all(ch in ALPHABET for ch in code)
    assert hkdf(code.encode(), LOOKUP_SALT, b"lookup").hex() == REFERENCE["lookup"]
    assert hkdf(code.encode(), b"l-0123456789abcdef", ROOM_KEY_INFO).hex() == REFERENCE["room_key"]
    assert hkdf(code.encode() + password_key("hunter2", SALT), b"l-0123456789abcdef", ROOM_KEY_INFO).hex() == \
        REFERENCE["room_key_password"]


REFERENCE = {
    "verifier": "5a4a20951aeecd1018e769f21f27c716ec9a4b6064bcc88b93f62eb458648a84",
    "password_key": "00e36b7741d5cd39dddcacc300c9597812ad58ae6484f6a17e36b5584a0cdea1",
    "lookup": "d7e7d6967e46fd995ba124d41ab6876152aa13243d26109f03404c1aaf481e2a",
    "room_key": "54191fc39f0d9af142368b761ab1c25dab7dc7d8491bc981f047c7f89a39ab2d",
    "room_key_password": "6c9246244301db8c29d59d498e745517a3eecd3dc03ecdf79e9f686c6679c118",
}
