# Achievements

The game keeps its own achievements: no account and no network. The player sees them on the Achievements page, opened from the pause menu and from *Options*; a notice with the badge slides in at the top right of the screen when one is earned (the same notices as the game's other messages, such as a debug option switched on), and one with the counter and its bar when a counter passes a quarter, a half and three quarters of its target; several follow one another (*Options > Interface > Achievement Popups* turns the notices off). *Options > Gameplay > Achievements* hides achievements (config `achievements_enabled = 0`): no notice shows and the page is gone from the pause menu and from *Options*, but they are still earned and counted, and show again once it is turned back on. *Options > Gameplay > Reset Achievements*, and the Reset button of the page, take back everything earned and every counter after a question. The page opens with the whole count ("Unlocked 12 / 67"), the points, the percent and a bar across. Within each set the earned ones come first, the latest on top, then the counters under way, the nearest to done first, then the rest in their `order`. A counter shows on the page as a thin bar under its title with how far it is beside it ("12 / 50"). The base game's set follows the RetroAchievements set of Silent Hill ([retroachievements.org, game 11252](https://retroachievements.org/game/11252)); a mod adds its own, and they appear on the same page under the mod's name, after the base game's.

What the player has earned is kept by name in `achievements.json` beside `config.cfg`, never in a save: it stays when saves are deleted, and an achievement whose mod is switched off keeps its state for when it comes back. A replay (`--replay`) neither reads nor writes the file.

## An achievement in data

An achievement is a file `achievements/<Name>.json`; in a mod its name is `<mod id>:<Name>`. A mod's file whose name the base game has changes the base game's achievement instead (only the keys it gives).

```json
{
  "description": "Earned when the mod's lighthouse is reached (scripts/main.lua).",
  "points": 10,
  "order": 10
}
```

| Key | Meaning |
| --- | --- |
| `points` | 0..1000, summed on the page |
| `title`, `text` | text keys (or plain text). Default: `achievements.<Name>.title` and `.text` for the base game, `<mod id>.achievements.<Name>.title` and `.text` for a mod, in the mod's `text/<lang>/*.json` |
| `badge` | a picture (PNG, square, 64 pixels is enough). Default: `achievements/badges/<Name>.png` when the file exists, else a plain badge of the game |
| `target` | a number above 0 makes the achievement a counter: the page shows a bar, and it is earned when the counter reaches the target. Counters are kept from one run of the game to the next |
| `hidden` | `true`: the title and the text stay secret until it is earned |
| `order` | the place on the page within its owner among the ones not yet earned (smaller first, then by name) |

The badge is drawn in grey while the achievement is not earned; draw it in colour.

## Earning it from Lua

A data file only says what the achievement is; a script earns it. Nothing in the engine knows any one achievement: the base game's rules are `gamedata/scripts/achievements.lua`, which listens to the game's events ([events.md](events.md)). A mod earns its own from `scripts/main.lua` (`"scripts": true` in `mod.json`). The whole table, `sh.achievement`, is in the [Lua API reference](lua-api.md):

| Function | What it does |
| --- | --- |
| `define{ name, points, title?, text?, badge?, target?, hidden?, order? }` | declares an achievement from a script (the keys of the data file) |
| `unlock(name)` | earns it; true when it was earned just now |
| `is_unlocked(name)` | whether it is earned |
| `progress(name)`, `set_progress(name, n)`, `add_progress(name[, delta])` | a counter and its target |
| `get(name)`, `list([owner])`, `totals()` | what there is and how much of it is earned |
| `lock(name)` | takes it back (for testing) |

A short name means the mod's own achievement first, then the base game's. Earning one sends the event `achievement.unlock` (`achievement`, `owner`, `points`), which any script may listen to.

## An example mod

`mods/lighthouse/mod.json`:

```json
{ "id": "lighthouse", "name": "The Lighthouse", "version": "1.0.0", "scripts": true }
```

`mods/lighthouse/achievements/Keeper.json`:

```json
{ "description": "Earned on the third visit to the lighthouse (scripts/main.lua).", "points": 10, "target": 3 }
```

`mods/lighthouse/text/en/lighthouse.json`:

```json
{
  "format": "sh-text",
  "version": 1,
  "lang": "en",
  "strings": {
    "lighthouse.achievements.Keeper.title": "Keeper of the Light",
    "lighthouse.achievements.Keeper.text": "Visit the lighthouse three times."
  }
}
```

`mods/lighthouse/scripts/main.lua`:

```lua
sh.hooks.on("map.load", function(ev)
    if ev.map == "map5_s01" then
        sh.achievement.add_progress("Keeper")
    end
end)

sh.hooks.on("achievement.unlock", function(ev)
    sh.log("earned " .. ev.achievement .. " for " .. ev.points .. " points")
end)
```

A badge for it would be `mods/lighthouse/achievements/badges/Keeper.png`.

## The console

`achievements` lists them all with their state; `achievements list <part>` only those whose name has the part. `achievements unlock <name>`, `achievements lock <name>` and `achievements progress <name> <n>` change one, and `achievements reset` forgets everything earned.

## The base game's set

`tools/scripts/import_ra_set.py` brings the titles, descriptions, points and badges of the RetroAchievements set into `gamedata/achievements/` from the game page saved from a browser or from the answer of the site's API; what earns each one stays in `gamedata/scripts/achievements.lua`. The achievements' authors are named in the credits.
