-- Cybil's story: the music of the scene with the dog on Bachman Road (scripts/main.lua dog_scene). While the flag
-- scene_music is set the street's track gives way to the Otherworld school's (track 11 of the game, the track of
-- map1_s02 and map1_s03), every layer of it at once: the mix the game itself plays only at the tensest moment of the
-- dark school, the courtyard after the clue of the question mark (map_music.map1_s02, layers 0x1FE). The street's
-- layers are cut at once and the school's come in over a second; once the flag is cleared its layers fade out over a
-- second while the script waits, then the street's track comes back with the game's own mix (base).
local SCHOOL_TRACK = 11
local ALL_LAYERS = 0x1FE
local MUTE, KEEP_ALIVE = 512, 256
local FADE = 4096        -- Q12 per second: in or out over a second
local INSTANT = 983040

extend("bgm", function(base, init)
    local school = sh.game.bgm_idx() == SCHOOL_TRACK
    if sh.flag.get("cybil_story:scene_music") then
        if school then
            map_music.mix(ALL_LAYERS, FADE, map_music.FULL)
        else
            map_music.mix(MUTE, INSTANT)  -- until the school's track is loaded
        end
        return
    end
    if school then
        map_music.mix(KEEP_ALIVE, FADE, map_music.FULL)  -- its layers die away; the script brings the street back
        return
    end
    return base(init)
end)
