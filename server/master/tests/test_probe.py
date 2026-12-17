import asyncio
import ipaddress
import json

import pytest
from fastapi.testclient import TestClient

from shmaster.app import client_address, create_app, joinable_address, tcp_probe

PROXIES = [ipaddress.ip_network("127.0.0.1/32")]


def ws_send(ws, **m):
    ws.send_text(json.dumps(m))


def ws_recv(ws):
    return json.loads(ws.receive_text())


def test_cloudflare_header_wins_from_a_trusted_proxy():
    headers = {"cf-connecting-ip": "203.0.113.7", "x-real-ip": "198.51.100.1"}
    assert client_address("127.0.0.1", headers, PROXIES, "x-real-ip") == "203.0.113.7"


def test_configured_header_without_cloudflare():
    assert client_address("127.0.0.1", {"x-real-ip": "198.51.100.1"}, PROXIES, "x-real-ip") == "198.51.100.1"
    headers = {"x-forwarded-for": "10.0.0.1, 198.51.100.2"}
    assert client_address("127.0.0.1", headers, PROXIES, "x-forwarded-for") == "198.51.100.2"


def test_headers_ignored_from_anyone_else():
    headers = {"cf-connecting-ip": "203.0.113.7", "x-real-ip": "198.51.100.1"}
    assert client_address("192.0.2.50", headers, PROXIES, "x-real-ip") == "192.0.2.50"


def test_garbage_header_falls_back():
    headers = {"cf-connecting-ip": "not an ip", "x-real-ip": "also not"}
    assert client_address("127.0.0.1", headers, PROXIES, "x-real-ip") == "127.0.0.1"


def test_joinable_address():
    assert joinable_address("203.0.113.7", 37017) == "203.0.113.7:37017"
    assert joinable_address("2001:db8::1", 37017) == "[2001:db8::1]:37017"


def test_tcp_probe_open_and_closed():
    async def run():
        server = await asyncio.start_server(lambda r, w: w.close(), "127.0.0.1", 0)
        port = server.sockets[0].getsockname()[1]
        opened = await tcp_probe("127.0.0.1", port, 2.0)
        server.close()
        await server.wait_closed()
        closed = await tcp_probe("127.0.0.1", port, 2.0)
        return opened, closed

    assert asyncio.run(run()) == (True, False)


@pytest.fixture
def probed():
    return []


@pytest.fixture
def probe_client(settings, clock, probed):
    # The test client's peer is 127.0.0.1 behind a trusted proxy that names a public address.
    async def fake_probe(ip, port):
        probed.append((ip, port))
        return port == 37017

    settings.trusted_proxies = ["testclient", "127.0.0.1"]
    app = create_app(settings, clock=clock, probe=fake_probe)
    with TestClient(app, client=("127.0.0.1", 50000)) as c:
        yield c
    app.state.store.close()


def hello(ws, headers_ip=None):
    ws_send(ws, op="hello", version="1.0.0", protocol=1)
    assert ws_recv(ws)["op"] == "welcome"


def test_probe_reports_the_address_the_master_sees(probe_client, probed):
    with probe_client.websocket_connect("/api/v1/ws", headers={"CF-Connecting-IP": "93.184.216.34"}) as ws:
        hello(ws)
        ws_send(ws, op="probe", port=37017)
        m = ws_recv(ws)
        assert m == {"op": "probed", "ip": "93.184.216.34", "port": 37017, "open": True,
                     "address": "93.184.216.34:37017"}
        ws_send(ws, op="probe", port=40000)
        m = ws_recv(ws)
        assert m["open"] is False and "address" not in m
    assert probed == [("93.184.216.34", 37017), ("93.184.216.34", 40000)]


def test_probe_never_knocks_on_a_private_address(probe_client, probed):
    with probe_client.websocket_connect("/api/v1/ws", headers={"CF-Connecting-IP": "192.168.1.5"}) as ws:
        hello(ws)
        ws_send(ws, op="probe", port=37017)
        m = ws_recv(ws)
        assert m["op"] == "probed" and m["open"] is False
    assert probed == []


def test_probe_bad_port_and_rate_limit(probe_client, probed, settings):
    with probe_client.websocket_connect("/api/v1/ws", headers={"CF-Connecting-IP": "93.184.216.35"}) as ws:
        hello(ws)
        ws_send(ws, op="probe", port=70000)
        assert ws_recv(ws)["error"] == "bad_port"
        ws_send(ws, op="probe", port="37017")
        assert ws_recv(ws)["error"] == "bad_port"
        answers = []
        for _ in range(settings.probes_per_minute + 1):
            ws_send(ws, op="probe", port=37017)
            answers.append(ws_recv(ws))
        assert answers[-1]["error"] == "rate_limited"
        assert sum(1 for a in answers if a.get("open")) == settings.probes_per_minute


def test_probe_needs_hello(probe_client):
    with probe_client.websocket_connect("/api/v1/ws") as ws:
        ws_send(ws, op="probe", port=37017)
        assert ws_recv(ws)["code"] == "hello_first"
