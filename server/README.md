# Silent Hill PC servers

Optional servers of the multiplayer mode ([docs/coop/](../docs/coop/README.md)). The game plays without them: direct addresses and the LAN list need nothing.

| Directory | What |
| --- | --- |
| `master/` | the master server: rooms and the room browser, invitation codes with their guessing protection, room passwords, the WebRTC signaling, the relay registry, TURN credentials. Python, FastAPI, SQLite. `docker compose up -d --build` here starts it on 127.0.0.1:22898 (`compose.yaml`, settings in `.env`, see `.env.example`). `requirements.txt` is pinned; tests in `tests/`. |
| `relay/` | a relay, two ways: `shpc-relay`, one static Go binary that does TURN itself and registers with the master (`go/`; `build.sh` builds `dist/shpc-relay-linux-x86_64` and `-arm64`; `README.md`), or the agent (`agent.py`, standard library only) with coturn, its configuration and start script: `SH_RELAY_MASTER=<url> SH_RELAY_KEY=<token> docker compose up -d --build` here starts both (`compose.yaml`, `.env.example`; `relay.conf.example` without Docker); tests in `tests/` and `go/*_test.go`. |
| `deploy/` | the nginx site in front of the master (`nginx-master.conf`, behind Cloudflare) and the systemd units: `shpc-relay.service` for the binary, the others for the variants without Docker. |

- Running the master, its settings, nginx and Cloudflare: [docs/coop/deployment.md](../docs/coop/deployment.md).
- Running a relay: [docs/coop/relay.md](../docs/coop/relay.md).
- The master's API for the game (every message, field, error and limit), the invitation code and the password scheme: [docs/coop/protocol.md](../docs/coop/protocol.md), sections 5 and 6. The HTTP API is also documented by the server itself at `/docs`.
- What the servers can and cannot see, and what an 8-symbol code protects against: [docs/coop/security.md](../docs/coop/security.md).

Tests: `python3 -m pytest server` with `master/requirements-test.txt` installed in a virtual environment; `relay/build.sh` runs the binary's Go tests. Linux only (x86_64; ARM64 where the images and wheels exist). The processes run unprivileged, persistent data lives in volumes, and nothing is published by this repository's CI: `.github/workflows/servers.yml` runs the tests, builds the relay binary (its archives are CI artifacts and release files) and the relay agent's image locally, and checks the compose files. The master server is never built or packaged by CI or a release: it is built on its host only, and the release workflow and `tools/ci/check_package.py` refuse any package that holds it.

The code is GPL-3.0-or-later like the rest of the project; the third-party packages and their licenses are listed in [COPYRIGHT.md](../COPYRIGHT.md).
