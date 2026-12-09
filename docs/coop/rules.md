# Multiplayer: rules in data

What a shared game does differently is data, not code: `gamedata/config/coop.json` for the whole game, `gamedata/maps/<map>/coop.json` for single events of a map, and the key `coop` of an item. A mod may replace any of them like any other data file. The reader is `src/engine/coop/coop_rules.cpp`; an unknown key or a wrong value is an error in the log, and the built-in rules apply.

## 1. `config/coop.json`

| Key | Meaning |
| --- | --- |
| `max_players` | the most players a room may allow, the host included (1–16; the base data says 16); the host picks the room's own number in *Create* (2 up to this, 4 by default) |
| `characters` | whom a player can be: `id`, `chara` (a folder of `chara/` whose `as_player` model and portrait he wears; Harry's controls, animations and sounds stay), `label` (a text key), `unique` (two players may not both pick it) |
| `host_character`, `joiner_character` | what the host and a new joiner start as |
| `starting_kit` | `{item, count}` every player holds when the story starts |
| `base_story_map` | where the base story starts (`map0_s01`, the cafe, as after the alley) |
| `roles_by_group`, `default_role` | what an item of each `group` of `items/<Name>.json` is in a shared game (section 2) |
| `hand_over_radius_m` | how near a partner must be for Give |
| `player_radius_m` | the radius players collide with |
| `events.by_shape`, `events.by_handler` | how a map event plays (section 3), by the shape of its handler (`cutscene`, `item`, `script`) or by its name |
| `events.map_door` | a map change: `{"play": "door", "radius_m": 5.0}` |
| `events.hide_partners_in_scenes` | partners are not drawn in a gathered scene (the scene is the host's player alone, as in the original) |
| `events.wait_message` | the text key shown while a door waits for partners |
| `revive` | `question` (the text key a save point asks when a partner is dead) and `distance_m` (how far from the reviver the revived player appears) |
| `network` | `pose_every_ticks` (2: 15 poses a second), `enemies_every_ticks` (3), `checksum_every_ticks` (150: every 5 s), `interpolation_ms` (100), `enemy_blend` (0.25), `enemy_snap_m` (3.0) |

## 2. Item roles

| Role | Taken from a map | Death | Give |
| --- | --- | --- | --- |
| `consumable` | once, by whoever is first | lost | yes, with a count |
| `weapon` | each player takes his own | kept | no |
| `story` | once | goes to the nearest living player in the room, else the host | yes |
| `tool` | each player has his own | kept | no |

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

Lookup order: the map's file (event id, then handler name), then `by_handler`, then `by_shape`, then `map_door` for an event that loads another map, else `local`.

## 4. Arrows on the map, joining late, the host's save

- Every player's arrow is on the paper map and on Harry's drawn map. Harry's is the game's own; another character's is the same arrow with its hue turned by `map_hue` (0 to 359 degrees) of his entry in `characters`. His name above his head takes the same colour.
- `late_join` says what a player who joins a game in progress gets: `weapons` (copies of the host's weapons, a gun with one full magazine and no spare ammunition), `tools` (copies of the host's tools: flashlight, radio and the like), and `distance_m`, how far beside the host he appears. Consumables are never copied; story items stay with whoever holds them. He takes the host's map and flags.
- The host's save keeps every other player by name: his character, health and inventory (`partners` in the save's JSON, written only in a shared game). When the host loads that save in a session, each player of that name gets his inventory back, and so does one who joins later under that name. A session can also begin from one of the host's saves (the lobby's *Begin from*, `coop_start_save`): every joiner starts in that world beside the host, with his health and inventory from the save when it has his name, else with full health and the starting kit.
- A dead player watches a living one: the camera follows him, left/right (or a click, or a tap) switches to another, and a line says whom he watches and that a save point can bring him back.

## 5. Characters of a mod

A mod adds a character to `characters` by replacing `config/coop.json`, with a `chara/<Name>/character.json` that has an `as_player` block (its model on the player's skeleton). The base data dresses the player's skeleton in Cybil, Dahlia and Kaufmann through the derive manifests of `gamedata/models/coop/`.
