-- Cybil's run after Harry on map2_s02 (scripts/main.lua C2.run_after, at the end of her first sight of him): the
-- player's cutscene states of that map get the run of a scripted walk, as map0_s00 has it for Harry's own run
-- (Harry/map_states.lua of the game). The other states of the map stay as they are.
harry_map_states.map2_s02 = harry_map_states.map2_s02 or {}
harry_map_states.map2_s02.run_forward = harry_map_states.map2_s02.run_forward or {}
-- The same run for her chase after the girl in the sewer to the park (map6_s03, the ending of scripts/main.lua).
harry_map_states.map6_s03 = harry_map_states.map6_s03 or {}
harry_map_states.map6_s03.run_forward = harry_map_states.map6_s03.run_forward or {}
-- Her walk to Kaufmann's whiteboard on her first time in the hospital's conference room (map3_s01, scripts/main.lua
-- HOSP.walk_to_board): the walk and the turns of a scripted walk.
harry_map_states.map3_s01 = harry_map_states.map3_s01 or {}
for _, name in ipairs({ "walk_forward", "turn_right", "turn_left", "cutscene_stand" }) do
    harry_map_states.map3_s01[name] = harry_map_states.map3_s01[name] or {}
end
