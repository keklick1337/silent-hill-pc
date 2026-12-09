import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "master"))

from fastapi.testclient import TestClient  # noqa: E402

from agent import Agent  # noqa: E402
from shmaster.app import create_app  # noqa: E402
from shmaster.settings import Settings  # noqa: E402


def test_agent_against_master(tmp_path):
    s = Settings()
    s.database = str(tmp_path / "m.sqlite3")
    s.admin_token = "adm"
    s.enroll_key = "enr"
    s.http_per_minute = 1000
    app = create_app(s)
    with TestClient(app) as c:
        def post(url, body, token=""):
            headers = {"Authorization": "Bearer " + token} if token else {}
            r = c.post(url.replace("http://master", ""), json=body, headers=headers)
            return r.status_code, r.json()

        agent = Agent("http://master", tmp_path / "state.json", tmp_path / "secret", post_fn=post, load_fn=lambda: 7)
        assert agent.register("enr", "one", "eu-west", "Europe", "turn:relay.example.org:3478")
        assert (tmp_path / "state.json").stat().st_mode & 0o077 == 0
        assert agent.report() == 30
        assert not (tmp_path / "secret").exists() or (tmp_path / "secret").read_text() == ""
        rid = agent.state["id"]
        c.post(f"/api/v1/admin/relays/{rid}/approve", headers={"Authorization": "Bearer adm"})
        agent.report()
        secret = (tmp_path / "secret").read_text()
        assert len(secret) > 20
        relays = c.get("/api/v1/admin/relays", headers={"Authorization": "Bearer adm"}).json()["relays"]
        assert relays[0]["load"] == 7 and relays[0]["online"]
        c.post(f"/api/v1/admin/relays/{rid}/revoke", headers={"Authorization": "Bearer adm"})
        assert agent.report() == 60
        assert (tmp_path / "secret").read_text() == ""
        # A second start reuses the saved token instead of registering again.
        again = Agent("http://master", tmp_path / "state.json", tmp_path / "secret", post_fn=post)
        assert again.register("wrong", "x", "x", "", "") and again.state["id"] == rid
    app.state.store.close()


def test_registration_refused(tmp_path):
    agent = Agent("http://m", tmp_path / "s.json", tmp_path / "secret", post_fn=lambda *a, **k: (403, {"detail": "no"}))
    assert not agent.register("k", "n", "r", "", "turn:x.example:3478")


def test_master_unreachable_is_waited_for(tmp_path):
    # A master that is down or restarting neither stops the agent nor clears coturn's secret.
    from agent import post

    code, body = post("http://127.0.0.1:9/api/v1/relays/heartbeat", {})
    assert (code, body) == (0, {})
    (tmp_path / "secret").write_text("kept")
    agent = Agent("http://m", tmp_path / "s.json", tmp_path / "secret", post_fn=lambda *a, **k: (0, {}))
    agent.state = {"id": "r-1", "token": "t"}
    assert agent.report() == 15
    assert (tmp_path / "secret").read_text() == "kept"


def make_master(tmp_path, db="m.sqlite3"):
    s = Settings()
    s.database = str(tmp_path / db)
    s.admin_token = "adm"
    s.enroll_key = "enr"
    s.relay_tokens = ["own"]
    s.http_per_minute = 1000
    return create_app(s)


def poster(c):
    def post(url, body, token=""):
        headers = {"Authorization": "Bearer " + token} if token else {}
        r = c.post(url.replace("http://master", ""), json=body, headers=headers)
        return r.status_code, r.json()
    return post


def test_pre_approved_and_registers_again_after_the_master_forgot_it(tmp_path):
    app = make_master(tmp_path)
    with TestClient(app) as c:
        agent = Agent("http://master", tmp_path / "state.json", tmp_path / "secret", post_fn=poster(c),
                      load_fn=lambda: 0)
        assert agent.register("own", "US New York", turn_url="turn:9.9.9.9:3478")
        secret = (tmp_path / "secret").read_text()
        assert len(secret) > 20  # approved at once: coturn starts before the first report
        assert agent.report() == 30
        first = agent.state["id"]
    app.state.store.close()
    # The master restarts with its database: the same token goes on working.
    app = make_master(tmp_path)
    with TestClient(app) as c:
        agent.post = poster(c)
        assert agent.report() == 30 and agent.state["id"] == first
    app.state.store.close()
    # The master lost its database: 401, the agent forgets its token and registers again; coturn keeps its secret
    # until the new one arrives.
    app = make_master(tmp_path, "new.sqlite3")
    with TestClient(app) as c:
        agent.post = poster(c)
        assert agent.report() == 1 and agent.state == {} and not (tmp_path / "state.json").exists()
        assert (tmp_path / "secret").read_text() == secret
        assert agent.register("own", "US New York", turn_url="turn:9.9.9.9:3478")
        assert agent.state["id"] != first
        assert (tmp_path / "secret").read_text() not in ("", secret)
        relays = c.get("/api/v1/relays").json()["relays"]
        assert [r["name"] for r in relays] == ["US New York"] and relays[0]["stun"] == "9.9.9.9:3478"
    app.state.store.close()


def test_name_sent_with_a_report(tmp_path):
    app = make_master(tmp_path)
    with TestClient(app) as c:
        agent = Agent("http://master", tmp_path / "state.json", tmp_path / "secret", post_fn=poster(c),
                      load_fn=lambda: 0)
        assert agent.register("own", "", turn_url="turn:9.9.9.9:3478")
        assert c.get("/api/v1/relays").json()["relays"][0]["name"] == "9.9.9.9"  # no name: the address
        agent.name = "Germany, Frankfurt am Main"
        agent.report()
        assert agent.name == ""
        assert c.get("/api/v1/relays").json()["relays"][0]["name"] == "Germany, Frankfurt am Main"
    app.state.store.close()


def fake_fetch(answers):
    calls = []

    def fetch(url, body=None, token="", timeout=0):
        calls.append(url)
        for prefix, answer in answers.items():
            if url.startswith(prefix):
                return answer
        return 0, {}
    fetch.calls = calls
    return fetch


def test_geoip_name_and_cache(tmp_path):
    from agent import GEOIP_DEFAULT, geoip_name

    fetch = fake_fetch({"http://ip-api.com/": (200, {"status": "success", "country": "United States",
                                                     "city": "New York", "query": "9.9.9.9"})})
    cache = tmp_path / "geoip.json"
    assert geoip_name(cache, GEOIP_DEFAULT, "", fetch, now=1000) == "United States, New York"
    assert fetch.calls == ["http://ip-api.com/json/?fields=status,country,city,query"]
    assert cache.stat().st_mode & 0o077 == 0
    # From the cache: no request.
    assert geoip_name(cache, GEOIP_DEFAULT, "9.9.9.9", fetch, now=2000) == "United States, New York"
    assert len(fetch.calls) == 1
    # Another address or an old cache asks again.
    geoip_name(cache, GEOIP_DEFAULT, "1.1.1.1", fetch, now=2000)
    assert fetch.calls[-1] == "http://ip-api.com/json/1.1.1.1?fields=status,country,city,query"


def test_geoip_falls_back_to_the_second_service(tmp_path):
    from agent import GEOIP_DEFAULT, geoip_name

    fetch = fake_fetch({"http://ip-api.com/": (200, {"status": "fail", "message": "quota"}),
                        "https://ipinfo.io/": (200, {"ip": "9.9.9.9", "country": "DE", "city": "Frankfurt\x1b[31m"})})
    assert geoip_name(tmp_path / "g.json", GEOIP_DEFAULT, "9.9.9.9", fetch) == "DE, Frankfurt[31m"
    assert fetch.calls[-1] == "https://ipinfo.io/9.9.9.9/json"


def test_geoip_without_network(tmp_path, monkeypatch):
    """No network at all (urlopen fails as an unreachable host does): no name, nothing cached, no exception."""
    import urllib.request

    import agent as agent_module

    def unreachable(*a, **k):
        raise OSError("network is unreachable")

    monkeypatch.setattr(urllib.request, "urlopen", unreachable)
    cache = tmp_path / "g.json"
    assert agent_module.geoip_name(cache, agent_module.GEOIP_DEFAULT) == ""
    assert not cache.exists()
    assert agent_module.geoip_name(cache, "off") == ""


def test_settings_priority(tmp_path):
    from agent import settings

    conf = tmp_path / "relay.conf"
    conf.write_text("# a comment\nSH_RELAY_MASTER=http://from-file\nSH_RELAY_NAME='US New York'\n"
                    "SH_RELAY_ENROLL_KEY=file-key\n")
    s = settings(["--config", str(conf)], environ={})
    assert (s["master"], s["name"], s["key"], s["turn_port"]) == ("http://from-file", "US New York", "file-key",
                                                                  "3478")
    s = settings(["--config", str(conf)], environ={"SH_RELAY_MASTER": "http://from-env"})
    assert s["master"] == "http://from-env"
    s = settings(["http://from-arg", "--config", str(conf), "--name", "EU"], environ={"SH_RELAY_MASTER": "x"})
    assert (s["master"], s["name"]) == ("http://from-arg", "EU")


def test_turn_host_ip():
    from agent import turn_host_ip

    assert turn_host_ip("turn:9.9.9.9:3478") == "9.9.9.9"
    assert turn_host_ip("turn:[2001:db8::1]:3478") == "2001:db8::1"
    assert turn_host_ip("turn:relay.example.org:3478") == ""
    assert turn_host_ip("") == ""
