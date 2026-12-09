# Multiplayer: Lua API, console and settings

## 1. `sh.coop`

Available to the menu scripts (`gamedata/menus/`) and the game scripts. The lobby of the title (`gamedata/menus/multiplayer.lua`) is built only from these calls, so a mod can replace it. A call that acts answers `true`, or `nil` and a text that says why not. The full list with signatures is in [../modding/lua-api.md](../modding/lua-api.md).

| Function | What |
| --- | --- |
| `sh.coop.status()` | the session: `state` (`off`, `connecting`, `lobby`, `mods`, `playing`, `failed`), `host`, `code`, `address`, `path` (`direct 192.168.1.5`, `relay <address>`), `error` (a text key, then `|` and a detail), `ping_ms`, `difficulty`, `story`, `max_players`, `public`, `cheats`, `relay`, `master` (a master server is configured), `room_name`, `locked` (the room has a password), `save` (the host's picked save, or empty), `sent`, `received`, `players` (`index`, `name`, `character`, `ready`, `local`, `alive`, `ping_ms`, `map`); for a joiner whose mods differ (`mods`) `mods` (the host's in load order: `id`, `version`, `bytes`, `have`), `mods_stage` (`""` until the list came, `offer`, `download`, `restart`, `manual`), `mods_bytes`, `mods_received`; `session_mods`: this start runs a session's mods from `multiplayer/` |
| `sh.coop.active()` | a session is open |
| `sh.coop.host([listed])` | host from the title with the defaults; `listed` puts the lobby in the master's list |
| `sh.coop.host_room{name, public, password, max_players, relay, story, difficulty, save}` | host as *Create* does: the room's name (32 characters), public (listed, an optional password of 1–64 bytes) or private (an invitation code), 2–16 players (up to `coop.json`'s `max_players`), the relay to prefer (`"auto"` the lowest ping, or a relay's id; every session gets the TURN of two relays whatever is chosen, `""` is taken as `"auto"`), and `save`, a save's number to begin from |
| `sh.coop.join(target)` | `"address[:port] code"`, `"lan:<n> code"`, `"public:<n>"`, or a code alone through the master |
| `sh.coop.join_room(target[, secret])`, `sh.coop.join_code(code)`, `sh.coop.join_address(address[, password])` | join a room of the browser by its `target` (with its password when it has one), a private room by its invitation code through the master, a host by its address directly, without a code (the password only when the room has one) |
| `sh.coop.browse(source[, query])`, `sh.coop.browser()`, `sh.coop.stop_browsing()` | the room browser: `source` `internet` (the master's list, refreshed) or `lan`, `query` a part of the name; its state: `source`, `state` (`off`, `no_master`, `connecting`, `ready`, `failed`), `error` (why the master could not be reached), `lan_ok` |
| `sh.coop.relays()`, `sh.coop.measure_relays()` | the master's relays (`id`, `name`, `region`, `load`, `ping_ms`: the STUN round trip this game measured, -1 before, `measuring`) and a new measurement |
| `sh.coop.pick_save()`, `sh.coop.picked_save()`, `sh.coop.clear_picked_save()` | open the game's own load screen to pick the save a room begins from (the menu comes back to `multiplayer.create`), the number picked (`""` none) |
| `sh.coop.nickname()` | the name the others see now (the setting, else the character's name) |
| `sh.coop.setting(key)`, `sh.coop.set_setting(key, value)` | the settings of Multiplayer > Settings: `nickname`, `master_url`, `relay_only`, `port` (and, read-only, `default_master_url`: the build's master server); a value is checked and cleaned, then saved to `config.cfg` |
| `sh.coop.leave()` | leave (a host ends the session) |
| `sh.coop.download_mods()` | state `mods`, stage `offer`: fetch the host's mods into `multiplayer/`, restart with exactly them and join again ([architecture.md](architecture.md), section 5.1) |
| `sh.coop.ready(on)`, `sh.coop.character(id)` | the lobby: ready, the character |
| `sh.coop.difficulty(-1..1)`, `sh.coop.story([id])`, `sh.coop.cheats(on)`, `sh.coop.start()` | the host's lobby choices |
| `sh.coop.saves()`, `sh.coop.start_save(slot)` | the host's saves a session can begin from (`slot`: `q1`..`q10` for a quick save, else the save's number; `location`, a text key; `minutes`, `difficulty`, `story`), and the start from one of them ([architecture.md](architecture.md), section 5) |
| `sh.coop.search()`, `sh.coop.games()` | look for games (LAN and the master's list) and read what was found (with a browser open, its rooms): `where`, `name`, `target`, `players`, `max_players`, `version`, `lobby`, `full`, `started`, `locked`, `map`, `story`, `difficulty`, `relay`, `relay_name`, `ping_ms`, `host_ping_ms`, `roster` (`name`, `character`), `mods` (`id`, `version`, `have`). `ping_ms` (-1 unknown) is the round trip to the host as far as it is known: on the LAN measured to the host itself (a small UDP ping to the port its announcement came from, every two seconds); for a public room this game's STUN ping to the room's relay (the lowest of the relays for `auto`) plus the host's own ping to it (`host_ping_ms`, which the host measures and reports to the master), the time a relayed link takes; a direct link is usually faster |
| `sh.coop.characters()` | `id`, `label`, `taken` of each character of `coop.json` |
| `sh.coop.relay([choice])`, `sh.coop.regions()` | the relay of the next session: `""` none, `"auto"`, or a region id; the regions the master offers (`id`, `name`, `online`) |
| `sh.coop.stories()` | the stories of the active mods (`id`, `title`) |
| `sh.coop.give(item[, count])`, `sh.coop.can_give(item)` | hand an item to the nearest partner within `hand_over_radius_m` |
| `sh.coop.clipboard()`, `sh.coop.copy(text)` | the system clipboard (the code and address are shared through it) |
| `sh.coop.voices()`, `sh.coop.set_voice(name, volume, muted)` | in a game of a session: every other player's voice here (`index`, `name`, `character`, `volume` in percent 0–200, `muted`, `talking`), kept by his name in `coop_voices.txt`; its change |
| `sh.coop.lobby_closed()`, `sh.coop.set_lobby_closed(closed)` | the host's running game closed to new players (off the lists, joiners refused), and its change |

In a build without multiplayer every call that acts answers `nil, "this build has no multiplayer"` and `status().state` is `off`.

## 2. Console commands

| Command | What |
| --- | --- |
| `coop_host [listed] [code]` | host; `code` fixes the room code (scripted tests) |
| `coop_join <address[:port] code \| lan:<n> code \| public:<n> \| code>` | join |
| `coop_leave` | leave |
| `coop_download` | fetch the host's mods it offered on joining, then restart with them and join again |
| `coop_status` | players, pings, the path to each player (`direct`, `relay <address>:<port>`, or `via host` for a joiner's partner without a mesh link), traffic, checksum counters; on the host the states relayed and those the mesh spared |
| `coop_ready [0\|1]`, `coop_character <id>` | the lobby |
| `coop_difficulty <easy\|normal\|hard>`, `coop_story [id]`, `coop_cheats <0\|1>` | the host's choices |
| `coop_start [map]` | start; another first map only with `coop_cheats 1` (tests) |
| `coop_start_save [slot]` | without a slot, list the saves a session can begin from; with one (`q1`, or a save's number), start from it |
| `coop_search` | look for games |
| `coop_room <public 0\|1> <max> <password\|-> [name]` | host as *Create* does |
| `coop_browse <internet\|lan> [search]` | open the room browser and list its rooms |
| `coop_join_room <target\|#row> [secret]` | join a room of the browser (its target, or `#1` for its first row) with its password or a LAN host's code |
| `coop_join_code <code>` | join a private room by its invitation code |
| `coop_join_address <address> [password]` | join a host by its address, without an invitation code |
| `coop_relays [1]` | the master's relays and their pings; `1` measures again |
| `coop_give <item> [count]` | hand an item over |
| `coop_say <text>` | send a line to the chat |
| `coop_voice_test [seconds]` | send a tone in place of the microphone (default 3 s); the others hear it and `coop_status` counts it on both sides |
| `coop_voice_volume <name> <0-200> [muted]` | a partner's voice here, kept by his name in `coop_voices.txt` beside the game |
| `coop_lobby <0\|1>` | the host closes (0) or opens (1) the lobby to new players |
| `coop_pause` | open the session's pause menu, as the pause button does |

While a session runs, the console's cheats, the debug menu and the editor work only when the host allowed cheats.

## 3. Settings (`config.cfg`)

| Key | Default | What |
| --- | --- | --- |
| `show_multiplayer` | 1 | the title's MULTIPLAYER entry (Options > Interface > Show Multiplayer) |
| `coop_player_name` | empty (the character's name) | the nickname the others see (Multiplayer > Settings, 20 characters); equal names get numbers: `Harry 1`, `Harry 2` |
| `coop_master_url` | empty | the master server (`https://master.example.org`); empty means the build's default (`SH_COOP_MASTER_URL`, the project's `https://shpcmasterserver.trustcrypt.com`), `off` means none: no public games and no joining by code alone |
| `coop_stun_server` | empty | the STUN server (`host:port`) of a session whose master names none (a master's relays all answer STUN and are used first) or that has no master; empty is `stun.cloudflare.com:3478`, `off` none |
| `coop_port` | 37017 | the TCP port a host listens on for direct and LAN joins; LAN announcements use UDP 37018 |
| `coop_relay_only` | 0 | 1 sends everything through a TURN relay, never directly (hides the players' addresses from each other) |
| `coop_debug_delay_ms`, `coop_debug_jitter_ms`, `coop_debug_loss_percent` | 0 | test only: delay, jitter and loss added to everything this game sends |

Two environment variables exist for tests of the relays on one machine and are read when a session opens: `SH_COOP_TEST_BLOCK_DIRECT=1` offers and takes only relayed ICE candidates (as `coop_relay_only`, but every candidate is still gathered: a firewall that lets nothing in directly), and `SH_COOP_TEST_BIND=<address>` makes the ICE agent send from that one local address (for example `127.0.0.11`), so that games on the machine that runs the relay do not share its address.
| `coop_voice` | `off` | the voice chat: `off` (the others are still heard), `activation` (the microphone sends while you speak), `push_to_talk`; Multiplayer > Settings |
| `coop_voice_device` | empty | the microphone by its name; empty is the system's default |
| `coop_voice_threshold` | -42 | dB of full scale that voice activation needs, -70 to -10 |
| `action_coop_chat`, `pad_coop_chat` | `T`, none | open the chat line (Enter sends, Esc cancels); Options > Controls |
| `action_coop_talk`, `pad_coop_talk` | `B`, none | push to talk (a mouse button works too) |

## 4. Voice, chat and the pause menu

Nothing of them runs outside a game of a session: no microphone, no sound of their own, no keys taken. The voice is Opus at 16 kHz mono, 20 ms frames at about 20 kbit/s, on the unreliable channel; each partner has a jitter buffer of 60 ms and losses are concealed by the decoder. The decoded voice is mixed into the game's sound after its own mix, at the volume set for that partner. While the microphone sends, a speaker shows at the lower right; a partner who is heard gets a speaker beside his name marker. On a phone, `coop_voice` other than `off` asks for the microphone once; without a microphone or the permission the voice stays off with one log line. Touch screens get a chat button and, in push to talk, a talk button.

The chat key opens a line at the lower left (on a phone the system keyboard); the game gets no keys while it is open. Lines show for nine seconds with the sender's name in his character's colour, and the last ones show again while typing.

The pause button opens the session's own menu over the running game: the menu `multiplayer.pause` of `gamedata/menus/multiplayer.lua`, in the look of the single player's pause menu (`src/features/coop/coop_pause.cpp` only hosts it over the game, so the world is never paused). Its rows: Continue, Controls (the controls reference), the host's Lobby Settings (Close / Open the game to new players, a small dialog), Options and Leave the game (asked again). Options opens the game's Options screen as the inventory's Option does, the world going on under it, and the menu comes back when it closes; while a game is played its *Voice Chat* page holds each other player's voice volume (0–200 %) and mute, and the microphone's mode (`coop_voice`). Keyboard, controller, mouse and touch all work.
