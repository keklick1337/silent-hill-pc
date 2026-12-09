import base64
import hashlib
import hmac
import json

import pytest

from shmaster.ratelimit import RateLimiter
from shmaster.store import check_turn_url, turn_credentials

ADMIN = {"Authorization": "Bearer admin-secret"}
LOOKUP_A = "a" * 64
LOOKUP_B = "b" * 64


def ws_send(ws, **m):
    ws.send_text(json.dumps(m))


def ws_recv(ws):
    return json.loads(ws.receive_text())


def hello(ws, version="1.0.0"):
    ws_send(ws, op="hello", version=version, protocol=1)
    m = ws_recv(ws)
    assert m["op"] == "welcome"
    return m


def register(client, turn="turn:9.9.9.9:3478", region="eu-west"):
    r = client.post("/api/v1/relays/register", json={"enroll_key": "enroll-secret", "name": "relay one",
                                                       "region": region, "region_name": "Europe (West)",
                                                       "turn_url": turn})
    assert r.status_code == 200, r.text
    return r.json()


def test_health_and_openapi(client):
    assert client.get("/api/v1/health").json()["ok"] is True
    spec = client.get("/openapi.json").json()
    for path in ("/api/v1/lobbies", "/api/v1/relays/register", "/api/v1/relays/heartbeat", "/api/v1/admin/relays"):
        assert path in spec["paths"]


def test_private_lobby_find_join_signal(client):
    with client.websocket_connect("/api/v1/ws") as host, client.websocket_connect("/api/v1/ws") as joiner:
        hello(host)
        ws_send(host, op="create", lookup=LOOKUP_A, listed=False, name="Harry", max_players=4)
        created = ws_recv(host)
        assert created["op"] == "created" and created["lobby"].startswith("l-")
        assert created["ice"]["stun"] == ["stun:stun.example.org:3478"]
        hello(joiner)
        ws_send(joiner, op="find", lookup=LOOKUP_A)
        found = ws_recv(joiner)
        assert found["op"] == "found" and found["lobby"] == created["lobby"]
        assert found["room"]["name"] == "Harry" and found["room"]["locked"] is False
        ws_send(joiner, op="join", lobby=found["lobby"])
        joined = ws_recv(joiner)
        assert joined["op"] == "joined" and "code" not in joined  # a private lobby's code never leaves the host
        peer = ws_recv(host)
        assert peer["op"] == "peer"
        ws_send(joiner, op="signal", to="host", data="offer-sdp")
        assert ws_recv(host) == {"op": "signal", "from": peer["peer"], "data": "offer-sdp"}
        ws_send(host, op="signal", to=peer["peer"], data="answer-sdp")
        assert ws_recv(joiner) == {"op": "signal", "from": "host", "data": "answer-sdp"}
    # The private lobby is not listed, and the master never saw its code.
    assert client.get("/api/v1/lobbies").json()["items"] == []


def test_mesh_signal_between_joiners(client):
    """The mesh of a master session: a joiner learns the others, signals them directly, and hears who leaves."""
    with client.websocket_connect("/api/v1/ws") as host, client.websocket_connect("/api/v1/ws") as a, \
            client.websocket_connect("/api/v1/ws") as b:
        hello(host)
        ws_send(host, op="create", lookup=LOOKUP_A, listed=False, name="Harry", max_players=4)
        lobby = ws_recv(host)["lobby"]
        hello(a)
        ws_send(a, op="join", lobby=lobby)
        joined_a = ws_recv(a)
        assert joined_a["peers"] == []
        a_id = ws_recv(host)["peer"]
        hello(b)
        ws_send(b, op="join", lobby=lobby)
        joined_b = ws_recv(b)
        assert joined_b["peers"] == [a_id]
        b_id = ws_recv(host)["peer"]
        ws_send(b, op="signal", to=a_id, data="mesh-offer")
        assert ws_recv(a) == {"op": "signal", "from": b_id, "data": "mesh-offer"}
        ws_send(a, op="signal", to=b_id, data="mesh-answer")
        assert ws_recv(b) == {"op": "signal", "from": a_id, "data": "mesh-answer"}
        ws_send(b, op="leave")
        assert ws_recv(host) == {"op": "peer_left", "peer": b_id}
        assert ws_recv(a) == {"op": "peer_left", "peer": b_id}
        # A member who left is no longer routed to.
        ws_send(a, op="signal", to=b_id, data="late")
        assert ws_recv(a)["code"] == "no_route"


def test_wrong_lookup_and_no_route(client):
    with client.websocket_connect("/api/v1/ws") as ws:
        hello(ws)
        ws_send(ws, op="find", lookup=LOOKUP_B)
        assert ws_recv(ws)["code"] == "not_found"
        ws_send(ws, op="signal", to="host", data="x")
        assert ws_recv(ws)["code"] == "no_route"
        ws_send(ws, op="create", lookup="not-hex", listed=False)
        assert ws_recv(ws)["code"] == "bad_lookup"


def test_hello_first_and_protocol(client):
    with client.websocket_connect("/api/v1/ws") as ws:
        ws_send(ws, op="list")
        assert ws_recv(ws)["code"] == "hello_first"
        ws_send(ws, op="hello", version="1", protocol=99)
        assert ws_recv(ws)["code"] == "protocol"


def test_public_lobby_listed_and_code_handed_over(client):
    with client.websocket_connect("/api/v1/ws") as host, client.websocket_connect("/api/v1/ws") as joiner:
        hello(host, "2.0")
        ws_send(host, op="create", lookup=LOOKUP_A, listed=True, name="Cybil", max_players=2,
                code="ABCDEFGHJKMNPQRSTVWX")
        lobby = ws_recv(host)["lobby"]
        items = client.get("/api/v1/lobbies", params={"version": "2.0"}).json()["items"]
        assert len(items) == 1
        assert {k: items[0][k] for k in ("lobby", "name", "players", "max_players", "version", "started", "state")} \
            == {"lobby": lobby, "name": "Cybil", "players": 1, "max_players": 2, "version": "2.0", "started": False,
                "state": "waiting"}
        assert client.get("/api/v1/lobbies", params={"version": "1.0"}).json()["items"] == []
        hello(joiner, "2.0")
        ws_send(joiner, op="list", version="2.0")
        assert ws_recv(joiner)["items"][0]["lobby"] == lobby
        ws_send(joiner, op="join", lobby=lobby)
        joined = ws_recv(joiner)
        assert joined["code"] == "ABCDEFGHJKMNPQRSTVWX"
        ws_recv(host)  # peer
        ws_send(host, op="update", players=1, started=True)
        ws_send(host, op="ping")
        assert ws_recv(host)["op"] == "pong"
        # A game in progress stays listed: a player may join it late.
        assert client.get("/api/v1/lobbies").json()["items"][0]["started"] is True


def test_closed_lobby_unlisted_and_refused(client):
    with client.websocket_connect("/api/v1/ws") as host, client.websocket_connect("/api/v1/ws") as joiner:
        hello(host)
        ws_send(host, op="create", lookup=LOOKUP_A, listed=True, name="Dahlia", max_players=4, code="ABCDEFGHJKMNPQRSTVWX")
        lobby = ws_recv(host)["lobby"]
        ws_send(host, op="update", closed=True)
        ws_send(host, op="ping")
        assert ws_recv(host)["op"] == "pong"
        assert client.get("/api/v1/lobbies").json()["items"] == []
        hello(joiner)
        ws_send(joiner, op="join", lobby=lobby)
        assert ws_recv(joiner)["code"] == "closed"
        # A later player count leaves it closed; opening it lists it again.
        ws_send(host, op="update", players=1, started=False)
        ws_send(host, op="ping")
        ws_recv(host)
        assert client.get("/api/v1/lobbies").json()["items"] == []
        ws_send(host, op="update", closed=False)
        ws_send(host, op="ping")
        ws_recv(host)
        assert client.get("/api/v1/lobbies").json()["items"][0]["lobby"] == lobby
        ws_send(joiner, op="join", lobby=lobby)
        assert ws_recv(joiner)["op"] == "joined"


def test_version_mismatch_and_full(client):
    with client.websocket_connect("/api/v1/ws") as host, client.websocket_connect("/api/v1/ws") as a, \
            client.websocket_connect("/api/v1/ws") as b:
        hello(host, "1")
        ws_send(host, op="create", lookup=LOOKUP_A, listed=False, max_players=2)
        lobby = ws_recv(host)["lobby"]
        hello(a, "2")
        ws_send(a, op="join", lobby=lobby)
        assert ws_recv(a)["code"] == "version"
        hello(b, "1")
        ws_send(b, op="join", lobby=lobby)
        assert ws_recv(b)["op"] == "joined"
        with client.websocket_connect("/api/v1/ws") as c:
            hello(c, "1")
            ws_send(c, op="join", lobby=lobby)
            assert ws_recv(c)["code"] == "full"


def test_host_leaving_tells_joiners(client):
    with client.websocket_connect("/api/v1/ws") as joiner:
        hello(joiner)
        with client.websocket_connect("/api/v1/ws") as host:
            hello(host)
            ws_send(host, op="create", lookup=LOOKUP_A, listed=False)
            lobby = ws_recv(host)["lobby"]
            ws_send(joiner, op="join", lobby=lobby)
            ws_recv(joiner)
            ws_recv(host)
        assert ws_recv(joiner) == {"op": "peer_left", "peer": "host"}
        ws_send(joiner, op="find", lookup=LOOKUP_A)
        assert ws_recv(joiner)["code"] == "not_found"


def test_message_rate_limit(client, settings):
    settings.messages_per_second = 5
    with client.websocket_connect("/api/v1/ws") as ws:
        hello(ws)
        codes = []
        for _ in range(40):
            ws_send(ws, op="ping")
            codes.append(ws_recv(ws).get("code"))
        assert "rate_limited" in codes


def test_create_rate_limit(client, settings):
    with client.websocket_connect("/api/v1/ws") as ws:
        hello(ws)
        answers = []
        for i in range(settings.creates_per_minute + 2):
            ws_send(ws, op="create", lookup=f"{i:064x}", listed=False)
            m = ws_recv(ws)
            answers.append(m.get("code", m["op"]))
            if m["op"] == "created":
                ws_send(ws, op="leave")
        assert answers[0] == "created" and answers[-1] == "rate_limited"


def test_oversized_signal_refused(client):
    with client.websocket_connect("/api/v1/ws") as ws:
        hello(ws)
        ws_send(ws, op="signal", to="host", data="x" * 20000)
        assert ws_recv(ws)["code"] == "bad_signal"


def test_turn_credentials_match_coturn():
    user, password = turn_credentials("s3cret", 3600, now=1000)
    assert user == "4600:shpc"
    expected = base64.b64encode(hmac.new(b"s3cret", b"4600:shpc", hashlib.sha1).digest()).decode()
    assert password == expected
    # coturn's user quota counts the part after the colon: every player is a user of his own.
    user, password = turn_credentials("s3cret", 3600, now=1000, user="p-0123456789abcdef")
    assert user == "4600:p-0123456789abcdef"
    expected = base64.b64encode(hmac.new(b"s3cret", user.encode(), hashlib.sha1).digest()).decode()
    assert password == expected


@pytest.mark.parametrize(
    "url,ok",
    [
        ("turn:9.9.9.9:3478", True),
        ("turns:relay.example.org:5349?transport=tcp", True),
        ("turn:10.0.0.1:3478", False),
        ("turn:127.0.0.1:3478", False),
        ("turn:localhost:3478", False),
        ("turn:169.254.169.254:80", False),
        ("http://9.9.9.9/", False),
        ("turn:9.9.9.9:99999", False),
        ("turn:203.0.113.5:3478", False),
    ],
)
def test_turn_url_checks(url, ok):
    assert (check_turn_url(url, allow_private=False) is None) == ok


def test_relay_lifecycle(client, clock):
    reg = register(client)
    assert reg["state"] == "pending"
    token = {"Authorization": "Bearer " + reg["token"]}
    # Pending: not offered to players, no secret in the heartbeat answer.
    hb = client.post("/api/v1/relays/heartbeat", json={"load": 3}, headers=token).json()
    assert hb["state"] == "pending" and hb["turn_secret"] is None
    assert client.get("/api/v1/regions").json()["regions"] == []
    assert client.post(f"/api/v1/admin/relays/{reg['id']}/approve").status_code == 401
    assert client.post(f"/api/v1/admin/relays/{reg['id']}/approve", headers=ADMIN).json()["state"] == "approved"
    assert reg["turn_secret"] == ""  # a pending relay learns its secret only once approved
    hb = client.post("/api/v1/relays/heartbeat", json={"load": 3}, headers=token).json()
    assert len(hb["turn_secret"]) > 20
    assert client.get("/api/v1/regions").json()["regions"] == [
        {"id": "eu-west", "name": "Europe (West)", "online": True}]
    with client.websocket_connect("/api/v1/ws") as ws:
        hello(ws)
        ws_send(ws, op="create", lookup=LOOKUP_A, listed=False)
        turn = ws_recv(ws)["ice"]["turn"]
        assert len(turn) == 1 and turn[0]["region"] == "eu-west" and turn[0]["url"] == "turn:9.9.9.9:3478"
        user, _ = turn[0]["username"].split(":")
        assert int(user) == int(clock.now) + 6 * 3600
    # Offline: no heartbeat for longer than the limit.
    clock.now += 120
    assert client.get("/api/v1/regions").json()["regions"][0]["online"] is False
    relays = client.get("/api/v1/admin/relays", headers=ADMIN).json()["relays"]
    assert relays[0]["online"] is False and "secret" not in json.dumps(relays)
    # Revoked and blocked relays are refused.
    client.post(f"/api/v1/admin/relays/{reg['id']}/revoke", headers=ADMIN)
    assert client.post("/api/v1/relays/heartbeat", json={}, headers=token).status_code == 403
    client.post(f"/api/v1/admin/relays/{reg['id']}/block", headers=ADMIN)
    assert client.post("/api/v1/relays/heartbeat", json={}, headers=token).status_code == 403
    assert client.delete(f"/api/v1/admin/relays/{reg['id']}", headers=ADMIN).json()["deleted"] is True


def test_relay_registration_checks(client, settings):
    settings.open_enroll = False
    bad_key = client.post("/api/v1/relays/register", json={"enroll_key": "nope", "name": "x", "region": "eu",
                                                            "turn_url": "turn:9.9.9.9:3478"})
    assert bad_key.status_code == 403
    settings.open_enroll = True
    private = client.post("/api/v1/relays/register", json={"enroll_key": "enroll-secret", "name": "x",
                                                            "region": "eu", "turn_url": "turn:192.168.1.2:3478"})
    assert private.status_code == 422
    bad_region = client.post("/api/v1/relays/register", json={"enroll_key": "enroll-secret", "name": "x",
                                                               "region": "EU West", "turn_url": "turn:9.9.9.9:3478"})
    assert bad_region.status_code == 422
    assert client.post("/api/v1/relays/heartbeat", json={}, headers={"Authorization": "Bearer nope"}).status_code == 401


def test_open_enrollment_waits_for_the_admin(client, settings, tmp_path, capsys, monkeypatch):
    # No key at all: registered, but pending, offered to nobody, with no secret; the admin sees where it came from.
    reg = client.post("/api/v1/relays/register", json={"name": "DE, Berlin", "turn_url": "turn:9.9.9.9:3478"}).json()
    assert reg["state"] == "pending" and reg["turn_secret"] == ""
    assert client.get("/api/v1/relays").json()["relays"] == []
    seen = client.get("/api/v1/admin/relays", headers=ADMIN).json()["relays"][0]
    assert seen["via"] == "open" and seen["ip"] == "testclient" and "ip" not in client.get("/api/v1/relays").text
    # The command line on the master's host approves it in the same database.
    monkeypatch.setenv("SH_MASTER_DB", settings.database)
    monkeypatch.setenv("SH_MASTER_SECRETS_FILE", "")
    from shmaster import admin_cli
    assert admin_cli.run(["--no-geo", "pending"]) == 0
    assert reg["id"] in capsys.readouterr().out
    assert admin_cli.run(["approve", reg["id"]]) == 0
    hb = client.post("/api/v1/relays/heartbeat", json={}, headers={"Authorization": "Bearer " + reg["token"]}).json()
    assert hb["state"] == "approved" and len(hb["turn_secret"]) > 20
    assert admin_cli.run(["--no-geo", "show", reg["id"]]) == 0 and "no key" in capsys.readouterr().out
    assert admin_cli.run(["approve", "r-nothing"]) == 1
    # A cap on the relays waiting, so nobody fills the list.
    settings.max_pending = 1
    client.post("/api/v1/relays/register", json={"turn_url": "turn:1.1.1.1:3478"})
    assert client.post("/api/v1/relays/register", json={"turn_url": "turn:8.8.8.8:3478"}).status_code == 429


def test_auto_relay_order_by_load(client):
    a = register(client, "turn:9.9.9.9:3478", "eu-west")
    b = register(client, "turn:1.1.1.1:3478", "us-east")
    for r, load in ((a, 50), (b, 2)):
        client.post(f"/api/v1/admin/relays/{r['id']}/approve", headers=ADMIN)
        client.post("/api/v1/relays/heartbeat", json={"load": load}, headers={"Authorization": "Bearer " + r["token"]})
    with client.websocket_connect("/api/v1/ws") as ws:
        hello(ws)
        ws_send(ws, op="create", lookup=LOOKUP_A, listed=False)
        turn = ws_recv(ws)["ice"]["turn"]
        with client.websocket_connect("/api/v1/ws") as other:
            hello(other)
            ws_send(other, op="create", lookup=LOOKUP_B, listed=False)
            other_turn = ws_recv(other)["ice"]["turn"]
    assert [t["region"] for t in turn] == ["us-east", "eu-west"]  # the client's "auto" takes the first two
    # coturn counts its user quota by the part of the user name after the colon: one user per player.
    assert turn[0]["username"].split(":")[1] != other_turn[0]["username"].split(":")[1]


def test_blocked_ip(client):
    client.post("/api/v1/admin/blocked", json={"ip": "testclient", "why": "abuse"}, headers=ADMIN)
    assert client.get("/api/v1/lobbies").status_code == 403
    client.delete("/api/v1/admin/blocked/testclient", headers=ADMIN)
    assert client.get("/api/v1/lobbies").status_code == 200


def test_rate_limiter_refills():
    t = [0.0]
    rl = RateLimiter(2, 1.0, clock=lambda: t[0])
    assert rl.allow("k") and rl.allow("k") and not rl.allow("k")
    t[0] += 1.0
    assert rl.allow("k")
