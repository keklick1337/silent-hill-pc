# shpc-relay: the relay as one static binary

A TURN server for Silent Hill PC's multiplayer that registers itself with the master server: one static Linux program (Go, [pion/turn](https://github.com/pion/turn), `CGO_ENABLED=0`) with no coturn, Python or Docker on the host. The full description, every setting and the other way to run a relay (coturn and `agent.py`): [docs/coop/relay.md](../../docs/coop/relay.md).

## Build

```sh
server/relay/build.sh            # or: server/relay/build.sh x86_64
```

The pinned Go toolchain is fetched into `third_party/deps/go/` (SHA-256 checked) and the modules pinned by `go/go.sum` into the same ignored directory; `go vet` and the unit tests run, then `dist/shpc-relay-linux-x86_64` and `dist/shpc-relay-linux-arm64` (about 7 MB each), the archives `dist/shpc-relay-linux-x86_64.tar.gz` and `dist/shpc-relay-linux-arm64.tar.gz` (the binary as `shpc-relay`, `relay.conf.example`, `shpc-relay.service`, this README and `licenses/`), `dist/SHA256SUMS` and `dist/licenses/` are written. The binaries register with the project's master server unless told otherwise; `SH_RELAY_DEFAULT_MASTER=https://master.example.org server/relay/build.sh` builds them with another. CI builds the archives on every change of `server/` (the workflow's artifacts) and attaches them to every release. The build is reproducible: the same sources give the same bytes.

## Run

Download `shpc-relay-linux-x86_64.tar.gz` (or `-arm64` for an ARM server) from the project's releases and unpack it:

```sh
tar -xzf shpc-relay-linux-x86_64.tar.gz && cd shpc-relay-linux-x86_64
./shpc-relay                                          # registers with the project's master and waits for its admin's approval
./shpc-relay --key <the master's relay token>         # your own master's relay token: approved at once
./shpc-relay https://master.example.org --key <key>   # another master than the built-in one
```

or put the settings into `relay.conf` beside the binary (or `--config <file>`; `relay.conf.example`). The relay names itself "Country, City" by GeoIP unless `--name` is given, registers, and starts TURN on 3478 (UDP and TCP) with relay ports 49160–49360/udp. Firewall: **3478/udp, 3478/tcp, 49160–49360/udp**. `shpc-relay -h` lists every option; the important ones:

| Option | Variable | Default | What |
| --- | --- | --- | --- |
| first argument, `--master` | `SH_RELAY_MASTER` | the project's master (`https://shpcmasterserver.trustcrypt.com`) | the master's URL |
| `--key` | `SH_RELAY_KEY` | | the relay token (approved at once); empty or the enrollment key: waits for the admin's approval |
| `--name` | `SH_RELAY_NAME` | GeoIP | what players see |
| `--turn-url` | `SH_RELAY_TURN_URL` | the address the master sees | `turn:host:port` players reach the relay at |
| `--turn-port` | `SH_RELAY_TURN_PORT` | 3478 | the TURN and STUN port |
| `--external-ip` | `SH_RELAY_EXTERNAL_IP` | | behind NAT: the public IPv4 address announced |
| `--min-port`, `--max-port` | `SH_RELAY_MIN_PORT`, `SH_RELAY_MAX_PORT` | 49160, 49360 | relay ports |
| `--state` | `SH_RELAY_STATE` | `relay-state.json` | id, token and secret (mode 0600), `geoip.json` beside it |

## systemd

```sh
# in the unpacked archive (from the repository: dist/shpc-relay-linux-x86_64 and ../deploy/systemd/)
sudo install -m 0755 shpc-relay /usr/local/bin/shpc-relay
sudo mkdir -p /etc/shpc && sudo cp relay.conf.example /etc/shpc/relay.conf && sudo chmod 0600 /etc/shpc/relay.conf
sudo editor /etc/shpc/relay.conf                       # optional: SH_RELAY_NAME, SH_RELAY_KEY, SH_RELAY_MASTER
sudo cp shpc-relay.service /etc/systemd/system/
sudo systemctl daemon-reload && sudo systemctl enable --now shpc-relay
journalctl -u shpc-relay -f
```

Updating: copy the new binary over `/usr/local/bin/shpc-relay` and `sudo systemctl restart shpc-relay`; the relay keeps its id, token and secret in `/var/lib/shpc-relay/`.
