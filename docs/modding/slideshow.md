# Scenes in pictures, music from a point, credits

A mod can tell a scene in still pictures — a cutscene, a memory, a dream, an ending — with its own drawings over the game, play the game's music or a sound of its own from any point inside it with a soft fade-in, and roll credits of its own afterwards. All of it is general Lua: it works on any map, at any moment of the game, from any script (a map event, a spot the player walks into, an item's use, an ending), and it is the same for every renderer.

| Function | What it does |
| --- | --- |
| `sh.slideshow.start{slides, fade_out, smooth}` | shows the pictures, one after another |
| `sh.slideshow.running()`, `progress()`, `time()`, `slide()` | whether it runs, how far, which picture |
| `sh.slideshow.stop()` | ends it at once (a skip) |
| `sh.sound.play_from(sound, seconds[, {fade_in}])` | plays a sound from a point inside it, fading in |
| `sh.sound.fade(sound, level[, seconds[, stop]])` | turns a playing sound down or up evenly, and may end it at silence |
| `sh.credits.start(file)` | rolls a credits file of the mod ([data.md](data.md), "Credits of a mod") |

The full descriptions are in the [Lua API reference](lua-api.md#shslideshow).

## The pictures

Pictures are PNG files of the mod, at any path under its folder; keep them under a folder named after the mod so that no other mod's file of the same path takes their place: `pictures/<mod id>/<scene>/scene_001.png`. A path is written as in the game data, without the mod's folder: `"pictures/mymod/dream/scene_001.png"`. A file of the game data at that path is found too.

Any size works. Each picture is fitted into the game's picture area with its own proportions, as large as it fits, black around it; 4:3 pictures fill it exactly. Small pictures (320×240, the game's own resolution) look like the game; they are scaled with a soft filter, or to the nearest pixel with `smooth = false`. Pictures are read while the slideshow runs, the next one a whole picture ahead, so a long sequence costs little memory.

Number the files in the order they are shown (`scene_001.png`, `scene_002.png`, …): the order is the list's, not the folder's, but a numbered folder is easy to check.

## sh.slideshow.start

```lua
local ok, err = sh.slideshow.start {
    slides = {
        { image = "pictures/mymod/dream/scene_001.png", duration = 4, transition = "fade_black", transition_time = 2 },
        { image = "pictures/mymod/dream/scene_002.png", duration = 3, transition = "crossfade", transition_time = 1 },
    },
    fade_out = 2,
}
```

Keys of the table:

| Key | Default | What it is |
| --- | --- | --- |
| `slides` | — | the pictures in order, at least one |
| `fade_out` | `0` | seconds at the end in which the last picture goes to black; not longer than the whole sequence |
| `smooth` | `true` | `false`: pictures are scaled to the nearest pixel (sharp blocks) instead of being filtered |

Keys of a picture:

| Key | Default | What it is |
| --- | --- | --- |
| `image` | — | the PNG's path in the mod (see above) |
| `duration` | `3` | seconds from this picture's change to the next one's; more than 0 |
| `transition` | `"cut"` | how this picture replaces the one before it |
| `transition_time` | `0` | seconds of that change |

The transitions:

| Name | What is seen |
| --- | --- |
| `"cut"` | the new picture at once |
| `"crossfade"` | the new picture fades in over the old one |
| `"flash_white"` | the old picture burns out to white, the new one comes out of the white (a flash, a glare) |
| `"fade_black"` | the old picture goes down to black, the new one comes up from it |

A change is centred on the moment its picture's time starts: with `transition_time = 1` the first half second still belongs to the picture before. So the durations alone decide when each picture is there, and the whole sequence lasts the sum of the durations. A change longer than half of either picture's time is shortened to fit. The first picture has nothing before it: it comes in from black (from white with `"flash_white"`) over its `transition_time`.

The result is `true`, or `false` and the reason (a missing file, no pictures, a duration of 0, a fade out longer than the sequence); a slideshow that is already running stays then. A transition name the engine does not know, or a time that is not a number, is an error of the script. A new good start replaces a running slideshow.

## Waiting for the end, skipping

The game goes on under the pictures: they cover the screen, but the world, its monsters and its sounds still run. A script that shows pictures runs as a scene: it freezes the player, quiets the world if it wants, starts the slideshow and waits for it in a coroutine (`sh.spawn` with `wait_frames`, or the scene machinery of the mod) until `sh.slideshow.running()` is false. The time is the wall clock's, as the music's, so pictures and music stay together.

A skip is the script's own: watch an input action while waiting and call `sh.slideshow.stop()` (and stop the music: `sh.sd_call("stop_xa_audio")` for a streamed recording). Ignore the first second or two, or the button that started the scene skips it at once.

`sh.slideshow.time()` (seconds since the start) and `sh.slideshow.slide()` (the picture shown, 1 for the first) let the script play a sound at a picture or change something in the world while the pictures run.

## Music from a point: sh.sound.play_from

```lua
sh.sound.play_from("ufo_ending_voice_2", 8, { fade_in = 2 })
```

plays a sound starting `seconds` into it, rising from silence over `fade_in` seconds (0: at once) along a smooth curve. It takes:

- a streamed recording of the game's XA table: a sound of `"slot": "xa"` in `sounds/sounds.json` (the game's songs, its voices, the credits music). It plays as `sh.sd_call(name)` plays it — at the voice volume of the settings, replacing a line that plays, stopped by `sh.sd_call("stop_xa_audio")` and by the return to the title — and ends that much sooner. A mod's replacement file of the line (`XA/xa_NNNN.wav`) is started from the same point.
- a sound of the mod that plays a file (a `"file"` entry of the mod's `sounds/*.json`, or one set with `sh.sound.swap`): it starts there and fades in; `sh.sound.fade` moves or ends it later.

It returns `false`, with nothing played, for a tone of the game's sound banks (those cannot start in the middle). The log says where a line started (`[XA] 562 starts 8.00 s in, fading in over 2.00 s`, at the debug level of the `audio` category: `log audio debug` in the console).

## Music that dies away: sh.sound.fade

```lua
sh.sound.fade("ufo_ending_voice_2", 0, 6, true)
```

turns the playing song down evenly from its level now to `level` (0 silent .. 1 as it plays) over `seconds` (0 or left out: at once), with no step in what is heard; with `stop` (default `false`) it ends at silence, as `sh.sd_call("stop_xa_audio")` would end it. It works on both kinds of sound `play_from` takes:

- a streamed recording of the XA table, while it is the line that plays: the result is `true`, or `false` when another line or none plays (nothing is kept for later). The level belongs to that one line: the next line that starts, and any line stopped (a skip, the return to the title), plays again at its full level, so nothing stays silent. A line faded to 0 without `stop` plays on unheard to its end. A fade of a line that is still fading in (`play_from` with `fade_in`) works on top of it.
- a sound of the mod that plays a file: levels go up to 4, and a sound that is not playing keeps the level for its next play.

To have the music gone just before the pictures end, start the fade at a picture and give it the time left minus a margin: the time left is the sum of the durations from that picture on minus `sh.slideshow.time()` past its start, or simply the whole length minus `sh.slideshow.time()`.

## Credits after the scene

A mod's credits are a data file, `menu/credits.json` of the mod or any other path ([data.md](data.md), "Credits of a mod"): its lines rise over parts of the game's movies. Roll them with `sh.credits.start(file)` once the pictures are over and wait the same way (`sh.credits.running()`, `sh.credits.stop()` for a skip). To end the game afterwards with the results sheet, a story calls `sh.story.finish{ending = "NAME", ...}` and opens the status menu (`sh.state_set(2)`), as [lua-api.md](lua-api.md#shstory) says; a scene in the middle of the game just goes on.

## A full example

A dream in three pictures (16 seconds in all): it comes up from black, crossfades to the second picture, a flash to the third, the end to black; the game's UFO song from its eighth second under it, fading in over two seconds and dying away over the last picture; then the mod's credits. Put `scene_001.png` to `scene_003.png` in `pictures/mymod/dream/` and call `dream()` from any handler of the mod (a spot, a map event, an item's use).

```lua
function dream()
    sh.spawn(function()
        sh.player.freeze(true)
        sh.sound.world_fade(0, 1.0)                    -- the world's sounds die away
        local ok, err = sh.slideshow.start {
            slides = {
                { image = "pictures/mymod/dream/scene_001.png", duration = 5, transition = "fade_black", transition_time = 2 },
                { image = "pictures/mymod/dream/scene_002.png", duration = 5, transition = "crossfade", transition_time = 1.5 },
                { image = "pictures/mymod/dream/scene_003.png", duration = 6, transition = "flash_white", transition_time = 1 },
            },
            fade_out = 2,
        }
        if ok then
            sh.sound.play_from("ufo_ending_voice_2", 8, { fade_in = 2 })
            local ticks, fading = 0, false
            while sh.slideshow.running() do
                wait_frames(1)
                ticks = ticks + 1
                -- the song dies away over the last picture and is silent half a second before the end
                if not fading and sh.slideshow.slide() == 3 then
                    fading = true
                    sh.sound.fade("ufo_ending_voice_2", 0, math.max(16 - sh.slideshow.time() - 0.5, 0), true)
                end
                if ticks > 60 and sh.input_action("skip", 1) then sh.slideshow.stop() end
            end
            sh.sd_call("stop_xa_audio")
        else
            sh.log("no dream: " .. tostring(err))
        end
        if sh.credits.start("menu/credits.json") then
            while sh.credits.running() do wait_frames(1) end
        end
        sh.sound.world_fade(1, 1.0)
        sh.player.freeze(false)
    end)
end
```

A story may start a longer one from the Use of an item (`item.use` with `taken = true`, [events.md](events.md)) and roll its credits and the results sheet after it.
