-- Cybil's story: Kaufmann's walk in his meeting with her on Bachman Road (C4.kaufmann of scripts/main.lua, map5_s01,
-- where the game has no Kaufmann). The game's walk carries him 1.25 m a second, which is more ground than the steps of
-- his walk clip cover: on the open road, seen from the side, his feet slide. There he covers 23.5 % less ground a tick
-- (about 0.96 m a second: 15 % less, then a further 10 %) under the same clip: the game's update moves him, and the
-- rest of the step is taken back along the way he came. His other scenes (the game's, on their own maps) keep the
-- game's walk.
local PACE = 3133  -- Q12: 0.765 (0.85 * 0.9) of the game's step

extend("update", function(base, slot)
    if sh.map_name() ~= "map5_s01" or not sh.flag_get("cybil_story:as_cybil") then return base(slot) end
    local c = record(slot)
    local x, z = c.pos_x, c.pos_z
    base(slot)
    c.pos_x = x + q12_mul(c.pos_x - x, PACE)
    c.pos_z = z + q12_mul(c.pos_z - z, PACE)
end)
