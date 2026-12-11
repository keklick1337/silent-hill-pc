"""The front page and its numbers: players a day, counted by a keyed hash of the address."""

import json

from test_rooms import ROOM, hello, ws_recv, ws_send


def test_front_page_links_the_port_and_its_releases(client):
    page = client.get("/")
    assert page.status_code == 200 and "text/html" in page.headers["content-type"]
    assert "github.com/keklick1337/silent-hill-pc" in page.text and "/releases/latest" in page.text
    assert client.get("/api/v1/stats").status_code == 404 and client.get("/docs").status_code == 404


def numbers(client) -> dict:
    """The numbers the front page carries."""
    text = client.get("/").text
    start = text.index('id="data">') + len('id="data">')
    return json.loads(text[start:text.index("</script>", start)])


def test_players_are_counted_once_a_day(client, clock):
    empty = numbers(client)
    assert empty["total_players"] == 0 and empty["days"] == [] and empty["now"]["players"] == 0

    def play():
        with client.websocket_connect("/api/v1/ws") as host:
            hello(host)
            ws_send(host, op="create", **ROOM)
            lobby = ws_recv(host)["lobby"]
            with client.websocket_connect("/api/v1/ws") as joiner:
                hello(joiner)
                ws_send(joiner, op="join", lobby=lobby)
                assert ws_recv(joiner)["op"] == "joined"
                page = numbers(client)
                assert page["now"] == {"rooms": 1, "players": 2}
                room = page["rooms"][0]
                assert room["name"] == "Toluca Lake" and room["max_players"] == 6 and room["state"] == "waiting"
                assert room["mods"] == 1 and "lobby" not in room and "roster" not in room

    play()
    play()
    s = numbers(client)
    # The test client is one address: one player, however often he plays in a day.
    assert s["total_players"] == 1 and len(s["days"]) == 1
    assert s["days"][0] == {"day": s["today"], "players": 1, "peak": 2, "rooms": 2}

    clock.now += 86400
    play()
    s = numbers(client)
    assert s["total_players"] == 1 and [d["players"] for d in s["days"]] == [1, 1]
    assert s["days"][1]["day"] == s["today"] and s["now"]["rooms"] == 0


def test_no_address_is_stored(client, settings):
    with client.websocket_connect("/api/v1/ws") as host:
        hello(host)
        ws_send(host, op="create", **ROOM)
        ws_recv(host)
    rows = client.app.state.store._db.execute("SELECT who FROM stats_players").fetchall()
    assert len(rows) == 1 and len(rows[0][0]) == 20 and "testclient" not in rows[0][0]


def test_a_room_name_cannot_leave_the_data_block(client):
    with client.websocket_connect("/api/v1/ws") as host:
        hello(host)
        ws_send(host, op="create", **(ROOM | {"name": "</script><b>x"}))
        assert ws_recv(host)["op"] == "created"
        text = client.get("/").text
        assert "</script><b>" not in text and numbers(client)["rooms"][0]["name"] == "</script><b>x"
