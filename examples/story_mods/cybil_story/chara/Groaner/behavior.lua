-- Cybil's story on Normal and Hard: her Groaners notice her sooner. The game's Groaner sees 3 m round it and 7 m
-- straight ahead by day; in the dark 6 m and 9 m with the flashlight on, 1 m and 1.6 m with it off; it hears a running
-- step from about 8 m (5 m in Old Silent Hill) and a walking one hardly at all, so in the fog she was a few steps away
-- before one ran at her. Its own sight and hearing still decide, with their reach scaled (groaner_sense_scale of the
-- game's state.json): the rule of the light stays as it is (in the dark with the flashlight off they still find her
-- last). Easy and Harry's game (a save of his with the mod on) keep the game's reach.
local SENSE_SCALE = { [0] = 7168, [1] = 9216 }  -- Q12: 1.75 on Normal, 2.25 on Hard (game_difficulty 0 and 1)

extend("update", function(base, slot)
    -- set every tick: the Groaner's start clears its block, and a map change can turn the story on or off
    local scale = sh.flag_get("cybil_story:as_cybil") and SENSE_SCALE[sh.save.game_difficulty()] or 0
    record(slot).groaner_sense_scale = scale
    return base(slot)
end)
