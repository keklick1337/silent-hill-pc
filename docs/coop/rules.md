# Multiplayer: rules in data

What a shared game does differently is data, not code: `gamedata/config/coop.json` for the whole game, `gamedata/maps/<map>/coop.json` for single events of a map, and the key `coop` of an item. A mod may replace any of them like any other data file. The reader is `src/engine/coop/coop_rules.cpp`; an unknown key or a wrong value is an error in the log, and the built-in rules apply.

## 1. `config/coop.json`

| Key | Meaning |
| --- | --- |
| `max_players` | the most players a room may allow, the host included (1–16; the base data says 16); the host picks the room's own number in *Create* (2 up to this, 4 by default) |
| `characters` | whom a player can be: `id`, `chara` (a folder of `chara/` whose `as_player` model and portrait he wears; Harry's controls, animations and sounds stay), `label` (a text key), `unique` (two players may not both pick it; off when absent, and the base data lets everyone pick any character, four Harrys too) |
| `host_character`, `joiner_character` | what the host and a new joiner start as |
| `starting_kit` | `{item, count}` every player holds when the story starts |
| `new_game` | where a shared game of the base story starts: `map` and `point` (`map2_s00` point 1, the cafe door where Harry stands when he leaves the cafe), `flags` set before the map loads (the alley and the cafe done), `paper_maps` the pages every player holds (`OldTown`, the map Harry takes in the cafe), `spacing_m` between the players placed beside the host at free places (ground at the same height, no wall between) |
| `roles_by_group`, `default_role` | what an item of each `group` of `items/<Name>.json` is in a shared game (section 2) |
| `hand_over_radius_m` | how near a partner must be for Give |
| `player_radius_m` | how wide a player is to the others: nobody walks into a partner; two who stand inside each other (placed or pushed so) can step apart but not closer |
| `friendly_fire_percent` | with friendly fire on, the share in percent of an attack's power (as an enemy takes it) that a partner loses; 10 by default |
| `events.by_shape`, `events.by_handler` | how a map event plays (section 3), by the shape of its handler (`cutscene`, `item`, `script`) or by its name |
| `events.map_door` | a map change: `{"play": "local"}` in the base data (each player goes through doors on his own; `door` with `radius_m` would make everyone gather first) |
| `events.hide_partners_in_scenes` | partners are not drawn in a gathered scene (the scene is the host's player alone, as in the original) |
| `events.wait_message` | the text key shown while a door waits for partners |
| `revive` | `question` (the text key a save point asks when a partner is dead); the revived player stands where his reviver stands |
| `network` | `pose_every_ticks` (2: 15 poses a second), `enemies_every_ticks` (3), `checksum_every_ticks` (150: every 5 s), `interpolation_ms` (100), `enemy_blend` (0.25), `enemy_snap_m` (3.0) |

## 2. Item roles

| Role | Taken from a map | Death | Give |
| --- | --- | --- | --- |
| `consumable` | once, by whoever is first | lost | yes, with a count |
| `weapon` | each player takes his own | kept | no |
| `story` | once | goes to the nearest living player in the room, else the host | yes |
| `tool` | each player has his own | kept | no |

**Give.** In a session the inventory adds a Give row under the item's commands while a partner stands within `hand_over_radius_m` and the item's role allows it. Choosing it (keys, pad, mouse or a tap) opens the Give window over the inventory, a box in the middle of the screen (`multiplayer.give` of `gamedata/menus/multiplayer.lua`): the partner, picked from the names of those within reach (the nearest first), and for a consumable the count, up to what the player carries; Give hands it over, Cancel goes back. The world goes on while it is open.

An item's own key `"coop": "<role>"` in `items/<Name>.json` wins over its group. The base data maps `ammo` and `health` to consumable, `guns` and `melee` to weapon, `keys` and `puzzle` to story, `portable` (the flashlight, the radio) to tool; anything else is story.

## 3. Events

| Play | What happens |
| --- | --- |
| `gather` | the host starts it for everyone: every player is put into it (a cutscene) |
| `door` | it starts only when every living player stands within `radius_m` of the one who triggered it; otherwise he is told to wait for his partner |
| `local` | only the one who started it plays it (picking up an item, a script of his own) |

`maps/<map>/coop.json` names single events by name: a mod's event by its id, any event by the name of its handler in the map's `handlers.json`. A number is refused, because the order of a map's table changes with mods.

```json
{
  "events": {
    "MapEvent_ClockTowerInspect": {"play": "gather"},
    "MapEvent_TowerDoorLocked": {"play": "door", "radius_m": 8.0}
  }
}
```

Lookup order: the map's file (event id, then handler name), then `by_handler`, then `by_shape`, then `map_door` for an event that loads another map, else `local`. Then the game's Lua has the last word: the event `coop.event` ([../modding/events.md](../modding/events.md)) carries the map, the handler, the kind (`door`, `scene`, `event`) and how it plays, and a handler may change `play` and `radius` or cancel it (it does not start this frame; the trigger asks again).

**The story's gates.** Players go through doors, change maps and stand at save points on their own and spread out over different puzzles; scenes are watched by the players on the same map. The moments the story needs everyone are gated in the base game's Lua, `gamedata/scripts/game.lua`: a table of map and handler names with a radius, and a `coop.event` handler that cancels the moment while `sh.coop.gather(radius)` is false (it tells the player now and then that the others are awaited). The base data gates the starts of the Twinfeeler's fight (`map4_s03`), of Cybil's (`map6_s04`) and of the last one (`map7_s03`). A mod adds its own the same way. A game alone never sends the event.

## 4. Arrows on the map, joining late, the host's save, shared play

- **Flags and the paper map.** Story and event flags, the marks drawn on the paper map (flags too) and the pages of the paper map any player found are every player's ([architecture.md](architecture.md), section 4).
- **Shots, swings, steps.** Every player sees and hears the others: a partner's gunshot, swing and footsteps sound where his body is, his gun flashes in his hand, and his bullets mark the walls (`Effects`, [protocol.md](protocol.md)).
- **Friendly fire** is the host's choice, off by default (`sh.coop.set_friendly_fire`). Aiming never takes a partner for a target; with it on, a shot or swing that passes through a partner hurts him by `friendly_fire_percent` of the power an enemy would take (10 by default: a handgun shot takes 10 of 100 health), at most once in 0.3 s (a melee swing as a whole: four times its power, as a monster that is not reeling takes it). He takes the blow as a monster's: his damage script flinches him from the side it came, he cries out, the difficulty takes its share; both games show his blood where it struck and play the impact sound of the attacker's weapon.
- **Players placed inside each other** (everyone at one point when a new game starts, a revived player where his reviver stands, a player arriving on a map at its door) pass through each other and are drawn as ghosts (half their pixels left out) until they step apart; then they are solid to each other again.
- **Pickups.** While a player's question for an item taken once (a drink, ammunition, a key) is open, the others see the item where it lay as a flickering ghost; the player himself sees the item turn as in a game alone, over the running world. A weapon or tool lying on a map is each player's own, also when a script hands it over (the steel pipe): a world object named as the item keeps its `flags_clear` flags for each player.
- **A player who comes back.** The host keeps what a joiner had when his link dropped (his inventory with the rounds in each gun, his health), by his game's id (`coop_player_id`), else by his name; when he joins the same game again he gets it back beside the host.

- Every player's arrow is on the paper map and on Harry's drawn map. Harry's is the game's own; another character's is the same arrow with its hue turned by `map_hue` (0 to 359 degrees) of his entry in `characters`. His name above his head takes the same colour.
- `late_join` says what a player who joins a game in progress gets: `weapons` (copies of the host's weapons, a gun with one full magazine and no spare ammunition), `tools` (copies of the host's tools: flashlight, radio and the like), and `distance_m`, how far beside the host he appears. Consumables are never copied; story items stay with whoever holds them. He takes the host's map and flags: the flags come with his `Start` and are set before his map loads, so its one-time scenes count as seen and nothing plays again for the others; until his game has the host's flags it starts no event. The host picks a free place beside himself for him.
- The host's save keeps every other player by name: his character, health and inventory (`partners` in the save's JSON, written only in a shared game). When the host loads that save in a session, each player of that name gets his inventory back, and so does one who joins later under that name. A session can also begin from one of the host's saves (the lobby's *Begin from*, `coop_start_save`): every joiner starts in that world beside the host, with his health and inventory from the save when it has his name, else with full health and the starting kit.
- A dead player watches a living one through his eyes: he sees exactly that player's view, whatever camera made it ([architecture.md](architecture.md) section 4.1), and his own body lying where he fell; left/right (or a click, or a tap; on a touch screen a tap on the left arrow goes back) switches to another, and a line says whom he watches and that a save point can bring him back. The touch screen then shows only the map and the inventory; the inventory shows the watched player's items (every player's inventory goes to everyone through the host), to look at only. A revive gives him his own camera, inventory and controls back.
- His name above a partner's head shows only within 50 m and only in the same room of the map: the rooms of one map lie at unrelated places, so a name from another room would float through the walls.

## 5. Characters of a mod

Every playable character comes in the same way, the base data's own included: a `chara/<Name>/character.json` with an `as_player` block (its model on the player's skeleton, optionally a portrait) and an entry in `characters` of `config/coop.json`. The engine knows no character by name. The base data dresses the player's skeleton in Cybil, Dahlia, Kaufmann, Lisa and the doctor in the white coat (`chara/GhostDoctor`, drawn solid) through the derive manifests of `gamedata/models/coop/`. A mod adds its own with a `chara/<Name>/` of its own (the type `<mod>:<Name>`) and a patch `config/coop.json` that holds only its entries: `characters` merges by `id`, so the entry is appended to the base list (or placed with `"$after"`), and another mod's characters stay ([data.md](../modding/data.md#merging-json-data)). The id is best written with the mod's namespace (`"mymod:Nurse"`) so two mods never pick the same one; `chara` names the type in full (`"mymod:Nurse"`), `label` a text key of the mod's text files. A minimal example: [data.md](../modding/data.md#co-op-characters).

- Every character, a mod's too, moves with Harry's animations on Harry's skeleton (a derive manifest carries the character's own bone lengths); its own animations are not played. Harry's controls, sounds and hit boxes stay.
- A joiner whose mods differ from the host's gets the host's mods first (architecture.md, section 5.1), so every game of a session knows the same characters.
- A game that cannot draw a partner's character draws Harry for him: when the character is unknown to it, or its model cannot be read (a manifest whose import model this game lacks, a broken glb). The same holds for the player himself (his own model gives way to Harry's), and the log has a `[MODEL]` warning.
