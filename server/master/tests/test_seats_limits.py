"""A joiner's seat (his place in a full room taken again at once after his socket broke) and the refusals of the
per-address connection limits, which say why before the socket closes."""

import json

import pytest
from fastapi.testclient import TestClient
from starlette.websockets import WebSocketDisconnect

from shmaster.app import create_app

LOOKUP_A = "a" * 64


def ws_send(ws, **m):
    ws.send_text(json.dumps(m))


def ws_recv(ws):
    return json.loads(ws.receive_text())


def hello(ws, version="1.0.0"):
    ws_send(ws, op="hello", version=version, protocol=1)
    assert ws_recv(ws)["op"] == "welcome"


def refused(ws) -> dict:
    """The error the master sends before it closes a socket over a limit; the close follows (1008)."""
    m = ws_recv(ws)
    with pytest.raises(WebSocketDisconnect) as closed:
        ws.receive_text()
    assert closed.value.code == 1008
    return m


def test_too_many_connections_says_so(settings):
    settings.max_connections_per_ip = 2
    app = create_app(settings)
    with TestClient(app) as client:
        with client.websocket_connect("/api/v1/ws") as a, client.websocket_connect("/api/v1/ws") as b:
            hello(a)
            hello(b)
            with client.websocket_connect("/api/v1/ws") as c:
                m = refused(c)
            assert m["op"] == "error" and m["code"] == "too_many_connections" and m["limit"] == 2
            assert "too many connections" in m["message"]
        # The sockets closed, the address may connect again.
        with client.websocket_connect("/api/v1/ws") as d:
            hello(d)
    app.state.store.close()


def test_too_many_connects_a_minute_says_so(settings):
    settings.connects_per_minute = 2
    app = create_app(settings)
    with TestClient(app) as client:
        for _ in range(2):
            with client.websocket_connect("/api/v1/ws") as ws:
                hello(ws)
        with client.websocket_connect("/api/v1/ws") as ws:
            m = refused(ws)
        assert m["code"] == "rate_limited" and m["retry_s"] >= 1
    app.state.store.close()


def full_room(client, host, joiner):
    hello(host)
    ws_send(host, op="create", lookup=LOOKUP_A, listed=False, max_players=2)
    lobby = ws_recv(host)["lobby"]
    hello(joiner)
    ws_send(joiner, op="join", lobby=lobby)
    joined = ws_recv(joiner)
    assert joined["op"] == "joined" and len(joined["seat"]) == 32
    first = ws_recv(host)
    assert first["op"] == "peer"
    return lobby, joined["seat"], first["peer"]


def test_a_seat_takes_its_place_in_a_full_room_at_once(client):
    with client.websocket_connect("/api/v1/ws") as host, client.websocket_connect("/api/v1/ws") as old:
        lobby, seat, old_id = full_room(client, host, old)
        with client.websocket_connect("/api/v1/ws") as other:
            hello(other)
            ws_send(other, op="join", lobby=lobby)
            assert ws_recv(other)["code"] == "full"
            ws_send(other, op="join", lobby=lobby, seat="0" * 32)
            assert ws_recv(other)["code"] == "full"  # a seat nobody holds frees nothing
        # His socket broke without the master seeing it; he comes back on a new one with his seat.
        with client.websocket_connect("/api/v1/ws") as back:
            hello(back)
            ws_send(back, op="join", lobby=lobby, seat=seat)
            joined = ws_recv(back)
            assert joined["op"] == "joined" and joined["peers"] == []
            assert joined["seat"] != seat  # a new seat each time
            assert ws_recv(host) == {"op": "peer_left", "peer": old_id}
            new_id = ws_recv(host)["peer"]
            assert new_id != old_id
            # The old socket is closed by the master.
            with pytest.raises(WebSocketDisconnect):
                ws_recv(old)
            # Signals go to the new member; the old seat is spent.
            ws_send(host, op="signal", to=new_id, data="x")
            assert ws_recv(back) == {"op": "signal", "from": "host", "data": "x"}
            with client.websocket_connect("/api/v1/ws") as again:
                hello(again)
                ws_send(again, op="join", lobby=lobby, seat=seat)
                assert ws_recv(again)["code"] == "full"


def test_a_seat_left_on_purpose_is_gone(client):
    with client.websocket_connect("/api/v1/ws") as host, client.websocket_connect("/api/v1/ws") as joiner:
        lobby, seat, _ = full_room(client, host, joiner)
        ws_send(joiner, op="leave")
        assert ws_recv(host)["op"] == "peer_left"
        with client.websocket_connect("/api/v1/ws") as other:
            hello(other)
            ws_send(other, op="join", lobby=lobby)
            assert ws_recv(other)["op"] == "joined"
            ws_recv(host)
            # The seat of who left frees nothing of the new member's.
            with client.websocket_connect("/api/v1/ws") as late:
                hello(late)
                ws_send(late, op="join", lobby=lobby, seat=seat)
                assert ws_recv(late)["code"] == "full"


def test_a_seat_still_needs_the_password(client):
    import hashlib

    salt = "00112233445566778899aabbccddeeff"
    verifier = hashlib.sha256(b"right").hexdigest()
    with client.websocket_connect("/api/v1/ws") as host, client.websocket_connect("/api/v1/ws") as joiner:
        hello(host)
        ws_send(host, op="create", lookup=LOOKUP_A, listed=True, code="ABCDEFGH", max_players=2,
                password_salt=salt, password_verifier=verifier)
        lobby = ws_recv(host)["lobby"]
        hello(joiner)
        ws_send(joiner, op="join", lobby=lobby, password_verifier=verifier)
        seat = ws_recv(joiner)["seat"]
        ws_recv(host)
        with client.websocket_connect("/api/v1/ws") as back:
            hello(back)
            ws_send(back, op="join", lobby=lobby, seat=seat)
            assert ws_recv(back)["code"] == "password_required"
            ws_send(back, op="join", lobby=lobby, seat=seat, password_verifier=verifier)
            assert ws_recv(back)["op"] == "joined"
