# Multiplayer: running a relay

A relay is a TURN server that carries the encrypted traffic of players who cannot reach each other directly, or who chose `coop_relay_only`. It sees only DTLS packets and the players' addresses; it cannot read or change the game ([security.md](security.md)). The game lists the relays the master offers with a ping it measures itself; *Automatic* takes the lowest.

## 1. What runs

There are two ways to run a relay; both speak the same master API ([protocol.md](protocol.md), section 5) and accept the same credentials, so the master does not care which one a host runs.

- **`shpc-relay`, one static binary** (section 2, recommended for small servers): TURN itself (the [pion/turn](https://github.com/pion/turn) library, MIT) and the agent's work in one Go program without dependencies: registration, heartbeats, the TURN secret, the GeoIP name. No coturn, Python or Docker on the host.
- **coturn 4.7 and the Python agent** (sections 3 and 4): `server/relay/turnserver.conf` and `server/relay/agent.py` (Python's standard library only), in Docker or under systemd. `server/relay/coturn-run.sh` starts coturn with the shared secret the agent received, restarts it when the secret changes and stops it while there is none.

Both apply the same rules: authentication always (short-lived credentials made by the master with the relay's own secret); no relaying to private, shared, loopback, link-local (the cloud metadata address 169.254.169.254 among them) or multicast addresses; at most 12 allocations per player and 1200 in all; 256 KB/s per allocation. UDP and TCP 3478 (TURN, and STUN, which the game pings), relay ports 49160–49360/udp. The relay keeps its id and token in a file of mode 0600. A master that is down or restarting changes nothing: the relay keeps its secret and tries again every 15 s. A master that no longer knows the relay (its database is new) answers 401: the relay registers again by itself. A revoked or blocked relay gets no secret and accepts no credentials.

## 2. The static binary (`shpc-relay`)

**Build** (on any Linux x86_64 or ARM64 machine with `curl`; nothing is installed into the system): `server/relay/build.sh`. It fetches the pinned Go toolchain into `third_party/deps/go/` (SHA-256 checked), downloads the modules pinned by `server/relay/go/go.sum`, runs `go vet` and the unit tests and writes `server/relay/dist/shpc-relay-linux-x86_64` and `shpc-relay-linux-arm64` (static, `CGO_ENABLED=0`, about 7 MB; the same sources give the same bytes), `SHA256SUMS` and `licenses/` (the texts of the Go runtime and the modules linked in, to ship beside the binary), and one archive per binary, `shpc-relay-linux-x86_64.tar.gz` and `shpc-relay-linux-arm64.tar.gz`: the binary as `shpc-relay`, `relay.conf.example`, `shpc-relay.service`, the README and the licenses. `server/relay/build.sh x86_64` builds one. The binaries register with the project's master server (`https://shpcmasterserver.trustcrypt.com`) when none is given; `SH_RELAY_DEFAULT_MASTER=https://master.example.org server/relay/build.sh` builds them with another, and a relay's owner names another by the first argument, `--master`, `SH_RELAY_MASTER` or `relay.conf`.

**Download**: every release of the project carries both archives (built by `.github/workflows/release.yml`), and the Servers workflow keeps them as artifacts for every change of `server/`. Unpack with `tar -xzf shpc-relay-linux-x86_64.tar.gz`.

**Install** on the relay host (any Linux with systemd; 64 MB of RAM is plenty):

```sh
sudo install -m 0755 shpc-relay /usr/local/bin/shpc-relay                    # in the unpacked archive
sudo mkdir -p /etc/shpc && sudo cp relay.conf.example /etc/shpc/relay.conf   # optional: SH_RELAY_NAME, SH_RELAY_KEY
sudo chmod 0600 /etc/shpc/relay.conf
sudo cp shpc-relay.service /etc/systemd/system/                              # server/deploy/systemd/shpc-relay.service
sudo systemctl daemon-reload && sudo systemctl enable --now shpc-relay
journalctl -u shpc-relay -f
```

Open the firewall for **3478/udp, 3478/tcp and 49160–49360/udp** (or the ports you set), for example `ufw allow 3478 && ufw allow 49160:49360/udp`. The unit runs the binary as a dynamic unprivileged user with its state in `/var/lib/shpc-relay` and caps it at 96 MB and half a core. The log of a start:

```text
shpc-relay: name by GeoIP: Germany, Frankfurt am Main
shpc-relay: registered as r-0123456789ab (Germany, Frankfurt am Main, turn:203.0.113.10:3478): approved
shpc-relay: approved: secret set
shpc-relay: TURN on 0.0.0.0 port 3478 (udp+tcp), relay ports 49160-49360 announced at 203.0.113.10
```

**By hand**: `shpc-relay https://master.yourdomain.org --key <relay token> [--name "US New York"]`. Settings come from the command line, then the environment, then the config file (`relay.conf` beside the binary, or `--config <file>`, lines `KEY=VALUE`), then the defaults; `shpc-relay -h` lists them. Besides the settings of the table in section 3 (the same names):

| Variable | Option | Default | What |
| --- | --- | --- | --- |
| `SH_RELAY_STATE` | `--state` | `relay-state.json` | the relay's id, token and TURN secret (mode 0600); `geoip.json` (the cached name) beside it |
| `SH_RELAY_EXTERNAL_IP` | `--external-ip` | | the public IPv4 address announced for relayed ports; empty: the address in `SH_RELAY_TURN_URL`, else the one the master saw |
| `SH_RELAY_LISTEN_IP` | `--listen-ip` | every IPv4 address | the addresses to listen on, comma-separated |
| `SH_RELAY_MIN_PORT`, `SH_RELAY_MAX_PORT` | `--min-port`, `--max-port` | 49160, 49360 | the relay ports (UDP); one per allocation, so they also bound the number of allocations |
| `SH_RELAY_USER_QUOTA` | `--user-quota` | 12 | allocations of one player (the part of the TURN user name after the colon) |
| `SH_RELAY_TOTAL_QUOTA` | `--total-quota` | 1200 | allocations in all |
| `SH_RELAY_MAX_BPS` | `--max-bps` | 262144 | bytes per second of one allocation (both directions together); more is dropped |
| `SH_RELAY_TOTAL_BPS` | `--total-bps` | 12500000 | bytes per second of all allocations together (100 Mbit/s); 0: no limit |
| `SH_RELAY_TCP` | `--tcp` | 1 | 0: TURN over UDP only |
| `SH_RELAY_REALM` | `--realm` | `shpc-relay` | the TURN realm |
| `SH_RELAY_MEMORY_MB` | `--memory-mb` | 48 | a soft memory limit of the Go runtime |
| `SH_RELAY_ALLOW_PEERS` | `--allow-peers` | | private networks peers may be in, for a test on a LAN only (`192.168.8.0/24`); loopback, link-local and multicast stay refused |

`SH_RELAY_TEST_DELAY_FILE=<file>` (environment only, for tests): every packet the relay sends waits the number of milliseconds written in that file (read again every half second; a missing file or 0 means none), so a test on one machine can make one relay slower than another mid-session and watch a game move its link ([architecture.md](architecture.md) section 3, Relays). Never set it on a real relay.

Two relays on one host need different ports (`--turn-port`, `--min-port`/`--max-port`) and state files. TLS (`turns:`) is not offered by the binary; use the coturn variant for that (section 5).

**Measured** (x86_64 build on a desktop Ryzen 9 9950X3D, Linux; a small VPS core is several times slower): idle, 8–9 MB of RSS and 0.03 s of CPU in 11 minutes (0.005 % of a core). 4000 allocations created and released in 3.7 s took 0.36 s of CPU; RSS rose to 14 MB and stayed there over 24 000 more (no growth), and 200 allocations left behind by clients that vanished expired after their 10-minute lifetime, which closed their sockets (207 descriptors back to 9). Relayed traffic shaped like a session with voice (each player 50 voice packets of 80 bytes and 20 state packets of 300 bytes a second, echoed back by a peer, about 10 KB/s each way): 8 players 1.0 % of a core, 40 players 3.3 %, RSS 15–16 MB, no packet lost.

## 3. coturn and the agent in Docker

Measured on this setup, idle: the agent has an RSS of 32 MB (20 MB counted in its cgroup) and used 0.06 % of one core, coturn 19 MB and 0.04 %; a VPS of 512 MB and half a core is enough.

On the relay VPS, with Docker Engine and its compose plugin:

```sh
git clone <this repository> shpc && cd shpc/server/relay
SH_RELAY_MASTER=https://master.yourdomain.org SH_RELAY_KEY=<the master's SH_MASTER_RELAY_TOKEN> docker compose up -d --build
```

or, to keep the settings, `cp .env.example .env`, fill in `SH_RELAY_MASTER` and `SH_RELAY_KEY`, then `docker compose up -d --build`. Both containers use the host's network (coturn needs its UDP port range). Open the firewall for **3478/udp+tcp and 49160–49360/udp**. `docker compose logs -f agent` shows the registration:

```text
relay agent: name by GeoIP: Germany, Frankfurt am Main
relay agent: registered as r-0123456789ab (Germany, Frankfurt am Main, turn:203.0.113.10:3478): approved
relay agent: approved: secret set
```

| Variable | Default | What |
| --- | --- | --- |
| `SH_RELAY_MASTER` | required | the master's URL; the agent's command-line argument in the compose file |
| `SH_RELAY_KEY` | | the master's `SH_MASTER_RELAY_TOKEN` (your relays: approved at once); empty or its `SH_MASTER_ENROLL_KEY` (someone else's): waits for the master's admin |
| `SH_RELAY_NAME` | GeoIP | what players see (`US New York`). Empty: "Country, City" from a GeoIP lookup of the relay's public address, cached in the state volume for 30 days; if the lookup fails, the address, and the agent tries the lookup again every 30 minutes |
| `SH_RELAY_TURN_URL` | the address the master sees | `turn:host:port` players reach coturn at. Set it when the relay's outgoing address is not the one players must use |
| `SH_RELAY_TURN_PORT` | 3478 | coturn's port |
| `SH_RELAY_STUN` | the TURN address | `host:port` the game pings |
| `SH_RELAY_REGION` | the relay's id | a region id shared by several relays of one place (`eu-central`); the older game builds choose relays by region |
| `SH_RELAY_EXTERNAL_IP` | | behind NAT (some clouds): the public address coturn announces |
| `SH_RELAY_LISTEN_IP` | every address | the addresses coturn listens on, comma-separated |
| `SH_RELAY_GEOIP_URL` | ip-api.com, then ipinfo.io | the lookup services, space-separated, `{ip}` replaced by the relay's address; `off` disables the lookup |

The GeoIP lookup sends the relay's own public address to the service (ip-api.com over plain HTTP, then ipinfo.io over HTTPS), nothing else; no key is needed. Set `SH_RELAY_NAME` to make no lookup at all.

## 4. coturn and the agent without Docker (systemd)

With the distribution's coturn (`apt install coturn`; its own service stays off) and Python 3.10 or newer:

```sh
sudo systemctl disable --now coturn
sudo useradd --system --home /var/lib/shrelay shrelay
sudo mkdir -p /opt/shpc-relay /etc/shpc
sudo cp server/relay/agent.py server/relay/coturn-run.sh server/relay/turnserver.conf /opt/shpc-relay/
sudo cp server/relay/relay.conf.example /etc/shpc/relay.conf     # SH_RELAY_KEY at least
sudo cp server/deploy/systemd/shpc-relay-agent.service server/deploy/systemd/shpc-relay-coturn.service /etc/systemd/system/
sudo systemctl daemon-reload && sudo systemctl enable --now shpc-relay-agent shpc-relay-coturn
journalctl -u shpc-relay-agent -f
```

Both units run as `shrelay` (the secret file is the agent's, mode 0600). The agent also runs by hand: `python3 agent.py https://master.yourdomain.org --key <token> [--name "US New York"]`, with `relay.conf` beside it or `--config`; the command line wins over the environment, which wins over the file.

## 5. TLS (optional, coturn)

Players use plain `turn:` over UDP: the game traffic inside is DTLS already. For `turns:` (TURN over TLS on 5349, for networks that only let HTTPS-like traffic out) give coturn a certificate (`cert`, `pkey` in `turnserver.conf`), open 5349/tcp and register `SH_RELAY_TURN_URL=turns:relay.yourdomain.org:5349`; the game then pings STUN on 3478 of the same host.

## 6. Approval (the master's admin)

All admin calls need `Authorization: Bearer $SH_MASTER_ADMIN_TOKEN` (`docker compose exec master python -m shmaster secrets` on the master shows it).

```sh
curl -H "Authorization: Bearer $T" https://master.yourdomain.org/api/v1/admin/relays             # every relay: state, name, last report, load
curl -X POST -H "Authorization: Bearer $T" https://master.yourdomain.org/api/v1/admin/relays/<id>/approve
curl -X POST -H "Authorization: Bearer $T" https://master.yourdomain.org/api/v1/admin/relays/<id>/revoke   # stop offering it
curl -X POST -H "Authorization: Bearer $T" https://master.yourdomain.org/api/v1/admin/relays/<id>/block    # and refuse its agent
curl -X DELETE -H "Authorization: Bearer $T" https://master.yourdomain.org/api/v1/admin/relays/<id>
curl -X POST -H "Authorization: Bearer $T" -H "Content-Type: application/json" \
     -d '{"ip": "198.51.100.7", "why": "abuse"}' https://master.yourdomain.org/api/v1/admin/blocked     # block an address
```

A relay registered with the enrollment key or with no key (`SH_MASTER_OPEN_ENROLL`, on by default) is `pending` and offered to nobody until approved; the master's admin approves it with `python -m shmaster approve <id>` on the master's host ([deployment.md](deployment.md), section 3.1) or with the requests above. An approved relay that has not reported for `SH_MASTER_RELAY_OFFLINE` seconds is offline and offered to nobody until it reports again. A relay registering again with the same TURN address takes over its entry (same id and secret) when it shows the relay token, or when the entry is still pending; an approved entry cannot be taken over with the enrollment key alone (409: the admin deletes the old entry), and a revoked or blocked one stays so. The master never connects to a relay: it only checks the form of the TURN address and hands out credentials made with the relay's own secret.

## 7. What players see

The game asks the master for the relays (`relays` in the master's answers, [protocol.md](protocol.md) section 5): name, STUN endpoint, load. It sends a STUN binding request to each and shows the round trip; *Automatic* takes the lowest. The TURN credentials come with the room (`ice.turn`, each entry with its `relay` id); the game takes the chosen relay and one more, so a link made again after a relay died goes through the other one ([architecture.md](architecture.md), section 6). `user-quota` in `turnserver.conf` counts the allocations of one player on that relay (the master gives each player a TURN user of his own): one per link he has, a few more while links are made again.
