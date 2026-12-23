-- Cybil's scripted walks (the prologue down the street of map2_s00, maps/map2_s00/events.lua; the turn back from a way
-- that is shut on map2_s02 and map6_s01, scripts/main.lua turn_back): the player's cutscene states of those maps get
-- the walk and the turns of a scripted walk, as the maps whose own events walk Harry have them (Harry/map_states.lua).
-- The other states of each map stay as they are.
for _, map in ipairs({ "map2_s00", "map2_s02", "map6_s01" }) do
    harry_map_states[map] = harry_map_states[map] or {}
    for _, name in ipairs({ "walk_forward", "turn_right", "turn_left", "cutscene_stand" }) do
        harry_map_states[map][name] = harry_map_states[map][name] or {}
    end
end

-- Her shots at the dog in the scene on Bachman Road (scripts/main.lua dog_scene): while the flag scene_gun is set the
-- pad does not move her (no step, turn or run) and the controller holds her pistol up, as a press of the aim button
-- does; each tick scene_shot is set she fires (the shoot of the controller, as a press of the action button). The
-- game's own aim, shot, muzzle flash, sound and rounds follow from these, as when the player fires.
local STILL = { "forward", "back", "turn_left", "turn_right", "step_left", "step_right", "step_left_tap",
                "step_right_tap", "run", "has_action" }
local aim_was = false
extend("controller", function(base, ...)
    local result = base(...)
    local gun = sh.flag_get("cybil_story:scene_gun")
    -- scene_hold: the pad does not move her either, with the gun still down (the scene has given her the pad back so
    -- she stands up from its hold before the shot on her)
    if gun or sh.flag_get("cybil_story:scene_hold") then
        for _, name in ipairs(STILL) do sh.input.set_player_flag(name, 0) end
    end
    -- The aim follows the player's Weapon Control: held, the aim is on while it is pressed; pressed, a press turns
    -- it on and the next press off.
    local hold = sh.entity.harry("option_weapon_control") ~= 0
    if gun or aim_was then
        local aim
        if hold then aim = gun and 1 or 0 else aim = (gun ~= aim_was) and 1 or 0 end
        sh.input.set_player_flag("aim", aim)
        if gun and not aim_was then sh.input.set_player_flag("has_move", 1) end
        aim_was = gun
    end
    if gun and sh.flag_get("cybil_story:scene_shot") then
        sh.input.set_player_flag("shoot", 1)
        sh.input.set_player_flag("attack", 1)
    elseif gun then
        sh.input.set_player_flag("shoot", 0)
        sh.input.set_player_flag("attack", 0)
    end
    return result
end)

-- Her night in the café (maps/map0_s01/events.lua): while the flag harry_lying is set Harry lies out cold on the
-- booth's seat, in his lying loop (chara/Harry/cutscene.lua plays it while the flag is set), does not turn and is kept
-- at the height the event gives him (a scene's move puts him on the floor). His own scene state keeps running under
-- it; the game's scene freezes him afresh when it starts.
extend("cutscene_update", function(base, ...)
    local turn = base(...)
    if sh.flag_get("cybil_story:harry_lying") then return 0 end
    return turn
end)
extend("cutscene_move", function(base, ...)
    if not sh.flag_get("cybil_story:harry_lying") then
        return base(...)
    end
    local c = record(0)
    local y = c.pos_y
    local result = base(...)
    c.pos_y = y
    sh.entity.harry_cutscene_root_set(c.pos_x, c.pos_y, c.pos_z)
    return result
end)
