import sys
from pathlib import Path

import pytest
from fastapi.testclient import TestClient

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from shmaster.app import create_app  # noqa: E402
from shmaster.settings import Settings  # noqa: E402


class Clock:
    def __init__(self):
        self.now = 1_800_000_000.0

    def __call__(self):
        return self.now


@pytest.fixture
def clock():
    return Clock()


@pytest.fixture
def settings(tmp_path):
    s = Settings()
    s.database = str(tmp_path / "master.sqlite3")
    s.admin_token = "admin-secret"
    s.enroll_key = "enroll-secret"
    s.stun = ["stun:stun.example.org:3478"]
    s.allow_private_relays = False
    s.connects_per_minute = 1000
    s.http_per_minute = 1000
    s.max_connections_per_ip = 100
    return s


@pytest.fixture
def client(settings, clock):
    app = create_app(settings, clock=clock)
    with TestClient(app) as c:
        yield c
    app.state.store.close()
