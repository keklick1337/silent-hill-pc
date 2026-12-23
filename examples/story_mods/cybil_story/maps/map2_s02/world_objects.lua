-- Cybil's story: the game's update switches the flashlight off every tick in the 40 m cell in front of Green Lion
-- Antiques (x -240..-200, z 80..120: the shop's steps and its stretch of street; Harry only comes there by day). In
-- her story Central is dark from the siren on, so there the flashlight stays as the player has it: on stays on.
-- The game's file calls its own sh table, which a layer cannot change, so the light is put back after the call.
-- Harry's game keeps the game's rule.
extend("update", function(base, ...)
    -- sh.light.flashlight_lit is new in the engine: an older build keeps the game's rule
    if not (sh.light.flashlight_lit and sh.flag.get("cybil_story:as_cybil") and
            sh.flag.get("cybil_story:central_night")) then
        return base(...)
    end
    local lit = sh.light.flashlight_lit()
    base(...)
    if lit and not sh.light.flashlight_lit() then
        sh.light.flashlight_on()
    end
end)
