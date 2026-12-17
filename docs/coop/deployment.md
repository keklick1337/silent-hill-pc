# Multiplayer: running the master server

Nobody needs a server to play: direct addresses and the LAN list work without one. A master server adds the room browser (public rooms), private rooms joined by an invitation code, the signaling between players who cannot reach each other's addresses, and the list of relays. Relays are separate small hosts: [relay.md](relay.md). Everything here is in `server/` ([../../server/README.md](../../server/README.md)), Linux only (x86_64 and ARM64).

The master is FastAPI with uvicorn, one process. The relay registry and blocked addresses live in SQLite in a volume; rooms live in memory and vanish with the process (the hosts' games then show the master as unreachable and they host again). It needs about 40 MB of memory and almost no CPU.

## 1. Installing it

### 1.1 Docker (recommended)

On the VPS, with Docker Engine and its compose plugin:

```sh
git clone <this repository> shpc && cd shpc/server/master
cp .env.example .env        # optional: every setting has a secure default
docker compose up -d --build
docker compose exec master python -m shmaster secrets
```

- It serves plain HTTP on **127.0.0.1:22898** only (the WebSocket on the same port), on the host's network: nothing is reachable from outside until nginx passes it on (section 2).
- The database and the generated secrets live in the volume `shpc-master_master-data`. Secrets left empty in `.env` are generated on the first start; the last command shows them. Keep `SH_MASTER_RELAY_TOKEN` for your own relays and `SH_MASTER_ADMIN_TOKEN` for the admin calls ([relay.md](relay.md), section 6).
- Health: `curl http://127.0.0.1:22898/api/v1/health` (no Docker health check: its exec runs leave files in the host's /run; watch this URL from outside instead).
- Logs: `docker compose logs -f`. Update: `git pull && docker compose up -d --build`. Stop: `docker compose down` (the volume stays; `down -v` deletes it, and with it the relay registry: relays then register again by themselves, section 3).

### 1.2 Settings (`.env`)

| Variable | Default | What |
| --- | --- | --- |
| `SH_MASTER_HOST`, `SH_MASTER_PORT` | `127.0.0.1`, `22898` | where it listens |
| `SH_MASTER_ADMIN_TOKEN` | generated | bearer token of `/api/v1/admin/*` |
| `SH_MASTER_RELAY_TOKEN` | generated | relays that show it are approved at once (your own); several separated by commas |
| `SH_MASTER_ENROLL_KEY` | generated | relays that show it wait for your approval (other people's) |
| `SH_MASTER_OPEN_ENROLL` | `1` | relays with no key (or a wrong one) may register too and wait for your approval; `0` refuses them |
| `SH_MASTER_MAX_PENDING` | 100 | relays waiting for approval at most; more registrations are refused (429) until you approve, revoke or delete some |
| `SH_MASTER_STUN` | none | STUN URLs handed to the players, comma-separated (the example has Google's and Cloudflare's) |
| `SH_MASTER_CLIENT_IP_HEADER` | `X-Real-IP` | the header that names the client when `CF-Connecting-IP` is absent (`X-Forwarded-For`: its last entry); `CF-Connecting-IP` from a trusted proxy always wins |
| `SH_MASTER_TRUSTED_PROXIES` | `127.0.0.1,::1` | addresses or networks whose header is believed; from anyone else it is ignored |
| `SH_MASTER_MAX_LOBBIES` | 2000 | rooms at once |
| `SH_MASTER_MAX_PLAYERS` | 16 | the most players a room may have (2–16) |
| `SH_MASTER_FAIL_LIMIT`, `SH_MASTER_FAIL_WINDOW`, `SH_MASTER_LOCKOUT` | 10, 900, 3600 | failed code lookups and wrong passwords an address may make in the window (seconds) before it is locked out of both for the lock-out time |
| `SH_MASTER_GLOBAL_FAILS_PER_MIN` | 600 | failed code lookups of everyone together a minute; above it every lookup answers `busy` for a while |
| `SH_MASTER_FINDS_PER_MIN` | 20 | code lookups an address may make a minute |
| `SH_MASTER_MAX_CONN_PER_IP`, `SH_MASTER_CONNECTS_PER_MIN`, `SH_MASTER_MSG_PER_S`, `SH_MASTER_CREATES_PER_MIN`, `SH_MASTER_HTTP_PER_MIN` | 8, 30, 40, 6, 120 | other limits per address |
| `SH_MASTER_TURN_TTL` | 21600 | seconds TURN credentials stay valid |
| `SH_MASTER_RELAY_OFFLINE` | 90 | seconds without a heartbeat before a relay is offline |
| `SH_MASTER_PROBES_PER_MIN` | 4 | reachability probes of a host's direct port (op `probe`, [protocol.md](protocol.md) section 4) an address may ask for a minute; a probe is one TCP connect with a 3 s limit, only to the asking client's own address |
| `SH_MASTER_ALLOW_PRIVATE` | off | `1` accepts relays with private addresses and probes of private addresses (tests, a LAN) |

Every limit "per address" counts an IPv6 /64 as one address. After editing `.env`: `docker compose up -d`.

### 1.3 Without Docker (systemd)

```sh
sudo useradd --system --home /var/lib/shmaster shmaster
sudo mkdir -p /opt/shpc-master /etc/shpc
sudo python3 -m venv /opt/shpc-master/venv
sudo /opt/shpc-master/venv/bin/pip install -r server/master/requirements.txt
sudo cp -r server/master/shmaster /opt/shpc-master/
sudo cp server/master/.env.example /etc/shpc/master.env      # edit; empty secrets are generated
sudo cp server/deploy/systemd/shpc-master.service /etc/systemd/system/
sudo systemctl daemon-reload && sudo systemctl enable --now shpc-master
sudo -u shmaster env SH_MASTER_SECRETS_FILE=/var/lib/shmaster/secrets.env /opt/shpc-master/venv/bin/python -m shmaster secrets
```

## 2. nginx and Cloudflare

The master speaks plain HTTP to nginx on the same host; nginx holds the TLS certificate and passes the client's real address. `server/deploy/nginx-master.conf` is a complete site:

```sh
sudo cp server/deploy/nginx-master.conf /etc/nginx/sites-available/shpc-master
sudo sed -i 's/master.example.org/master.yourdomain.org/g' /etc/nginx/sites-available/shpc-master
sudo ln -s /etc/nginx/sites-available/shpc-master /etc/nginx/sites-enabled/
sudo nginx -t && sudo systemctl reload nginx
curl https://master.yourdomain.org/api/v1/whoami     # must show your own address, not Cloudflare's
```

What it does:

- `set_real_ip_from` with Cloudflare's address ranges and `real_ip_header CF-Connecting-IP`: only a connection from Cloudflare may name the client; anyone reaching the server directly is taken by his own address. Cloudflare's list changes rarely; compare it with <https://www.cloudflare.com/ips/> now and then.
- passes `CF-Connecting-IP $remote_addr` and `X-Real-IP $remote_addr` (the real address after the step above) to the master, which believes them only from 127.0.0.1 (`SH_MASTER_TRUSTED_PROXIES`), `CF-Connecting-IP` first. It overwrites both and `X-Forwarded-For`, so nothing the client sent reaches the master. The master takes the client's address from these headers only behind a trusted proxy; reached directly it takes the peer's address. That address is what the host's reachability probe connects to (the lobby's "Internet" address).
- `/api/v1/ws`: HTTP/1.1 with `Upgrade` and `Connection: upgrade`, `proxy_read_timeout 3600s` and no buffering. The master pings every socket every 20 s, so a quiet signaling connection stays open through Cloudflare's 100-second idle limit and nginx.
- everything else with `Cache-Control: no-store`; request bodies at most 64 KB.
- the certificate: a Cloudflare Origin CA certificate (Cloudflare dashboard, SSL/TLS > Origin Server; 15 years, trusted only by Cloudflare) or Let's Encrypt.

In **Cloudflare** for the master's host name:

- DNS: an `A` (and `AAAA`) record to the VPS, **proxied** (orange cloud).
- SSL/TLS: encryption mode **Full (strict)**; Edge Certificates: Always Use HTTPS on, minimum TLS 1.2.
- Network: **WebSockets on** (it is on by default on every plan).
- Caching: a Cache Rule for the host name, or for the path `/api/*`, with **Bypass cache**. Cloudflare does not cache JSON by default; the rule and the `no-store` header make sure of it. No Rocket Loader, no "Always Online" for this host name.
- Security: Bot Fight Mode off for this host name, or a WAF skip rule for `/api/*`: the game is not a browser and must not get a challenge page.
- Optional: allow ports 80/443 on the VPS only from Cloudflare's ranges (the firewall), so nobody bypasses Cloudflare; the master itself is reachable only from 127.0.0.1 anyway.

Players get the master's URL from the build's default (the project's own unless the build sets `-DSH_COOP_MASTER_URL=https://master.yourdomain.org`) or `coop_master_url = https://master.yourdomain.org` in `config.cfg` (Multiplayer > Settings > Master Server).

## 3. Relays

[relay.md](relay.md): on each relay host the static `shpc-relay` binary under systemd (or coturn and a small agent, `docker compose up -d --build`) with the master's URL and your relay token; it registers, is approved at once and shows up in the game's relay list with its name.

### 3.1 Approving relays from the command line

Anyone may run a relay from the project's releases (`shpc-relay-linux-x86_64.tar.gz`, [relay.md](relay.md)); it registers with no key and waits for you. On the master's host, the master's own command line lists and approves them (it works on the master's database, so a running master sees the change at the relay's next heartbeat, within about 30 s):

```sh
docker compose exec master python -m shmaster pending                # the relays waiting: id, address, country and city by GeoIP, its own name, TURN address, when
docker compose exec master python -m shmaster relays                 # every relay (or: relays approved / revoked / blocked)
docker compose exec master python -m shmaster show <id>              # everything: address, country, city, provider, organisation, AS, data centre or not
docker compose exec master python -m shmaster approve <id> [<id>...] # offer it to players
docker compose exec master python -m shmaster revoke <id>            # stop offering it; it cannot register again
docker compose exec master python -m shmaster block <id> [--ip]      # refuse it for good; --ip also refuses its address everywhere on the master
docker compose exec master python -m shmaster delete <id>            # forget it; it may register again (and wait again)
```

Without Docker the same commands run as `python -m shmaster ...` in the master's directory with its environment (`SH_MASTER_DB`). The country, city and provider come from ip-api.com, asked by the command only (the master itself never makes a request); `--no-geo` before the command skips it.

## 4. Checks

| Call | Answer |
| --- | --- |
| `GET /api/v1/health` | `{"ok": true, "version", "protocol", "lobbies", "relays"}` |
| `GET /api/v1/whoami` | `{"ip"}`: the address the master takes you for |
| `GET /` | the front page for people: the public rooms and their state, the relays, and a chart of the different players a day (UTC) who hosted or joined a room, with links to the port's repository and its latest release. A player is counted by a keyed hash of his address; the address itself is not stored. The generated API pages (`/docs`, `/openapi.json`) are not served |
| `GET /api/v1/lobbies?version=&q=` | the public rooms and the relays (the room browser's data, [protocol.md](protocol.md) section 5) |
| `GET /api/v1/relays` | the online relays with their STUN endpoints |

Tests: `python3 -m pytest server` with `server/master/requirements-test.txt` installed in a virtual environment (CI: `.github/workflows/servers.yml`, which also builds the relay binary and the relay agent's image and checks the compose files, publishing nothing). The master server is never built by CI nor packaged in a release: its image is built only on the master host (section 1); `tools/ci/check_package.py` refuses a game package with a server inside, and the release workflow refuses to publish an archive that holds the master server.
