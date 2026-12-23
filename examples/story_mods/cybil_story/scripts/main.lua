-- Cybil: The Other Side. The story branch played as Cybil Bennett (SCENARIO.md, beat by beat).
--
-- One director: the game host lives for the whole session, so the handlers below see every map. Where Cybil is in
-- her story is the mod's flags (flags.json), saved by name; each map load looks at them and stages what comes next.
-- Positions are metres (x, z) of the map; m() turns them into Q12 (4096 = 1 m).
--
-- The first part of the file is the story as data (README.md says how to change each kind of thing); the second
-- part is the machinery that plays it; the third the scenes that need more than a line.

local Q = 4096

local function m(metres)
    local v = metres * Q
    return v >= 0 and math.floor(v) or math.ceil(v)
end

-- Her own animations for the scenes (chara/Harry/cutscene.lua holds them and poses her; this is the way to it from
-- here, the event "cybil_story:anim"). The player must be frozen while one plays (a scene of sh.event.run, or
-- sh.player.freeze). play(name[, opts]): opts.speed (1), opts.blend_in / opts.blend_out (seconds, 0.3: from and back
-- to the pose her clip holds), opts.hold (true: stays on the last frame until stop()), opts.loop (true: plays over
-- and over until stop()). stop([blend_out]) blends back to the clip's pose; playing() is true until the blend back is
-- over. The animations: look_around (standing), saddlebag (kneeling, from the pickup crouch).
local cybil_anim = {
    play = function(name, opts)
        opts = opts or {}
        local ev = sh.hooks.emit("cybil_story:anim", { op = "play", anim = name, speed = opts.speed,
                                                       blend_in = opts.blend_in, blend_out = opts.blend_out,
                                                       hold = opts.hold == true, loop = opts.loop == true,
                                                       ok = false })
        return ev.ok == true
    end,
    stop = function(blend_out)
        sh.hooks.emit("cybil_story:anim", { op = "stop", blend_out = blend_out })
    end,
    playing = function()
        return sh.hooks.emit("cybil_story:anim", { op = "query", playing = false }).playing == true
    end,
}

-- The same for an actor of a scene (a character chara/CybilScene* whose behaviour runs chara/cybil_npc_anim.lua):
-- cybil_anim.npc.play(slot, name[, opts]) with the opts of cybil_anim (a loop animation loops unless opts.loop is
-- false), cybil_anim.npc.stop(slot[, blend_out]), cybil_anim.npc.playing(slot) (a field, not a local: main.lua is at
-- Lua's limit of locals). Where the actor stands and faces stays the caller's.
-- The animations: alessa_run (the girl, a loop of 0.6 s at 2.2 m/s).
cybil_anim.npc = {
    play = function(slot, name, opts)
        opts = opts or {}
        local loop = nil
        if opts.loop ~= nil then loop = opts.loop == true end
        local ev = sh.hooks.emit("cybil_story:npc_anim", { op = "play", slot = slot, anim = name, speed = opts.speed,
                                                           blend_in = opts.blend_in, blend_out = opts.blend_out,
                                                           hold = opts.hold == true, loop = loop, ok = false })
        return ev.ok == true
    end,
    stop = function(slot, blend_out)
        sh.hooks.emit("cybil_story:npc_anim", { op = "stop", slot = slot, blend_out = blend_out })
    end,
    playing = function(slot)
        return sh.hooks.emit("cybil_story:npc_anim", { op = "query", slot = slot, playing = false }).playing == true
    end,
}

-- Her own aim (a test): where she aims her pistol in a scene (the dog on Bachman Road, Kaufmann on the road in the
-- Resort Area) she draws it as she does in the finale, on a stand-in of her own skeleton (OWN_AIM below,
-- chara/CybilSceneAim); the dog's shots are the game's aim and shots on her player model after a cut. false: the
-- game's aim on her player model throughout.
OWN_AIM = { CYBIL_AIM_CLIP = true }

-- =================================================================================================================
-- THE STORY AS DATA
-- =================================================================================================================

-- Map numbers are the places in game.json's "maps" list; load_map takes them.
local MAP = {
    map0_s01 = 1, map2_s00 = 10, map2_s02 = 12, map2_s04 = 14, map3_s01 = 16, map4_s01 = 23,
    map5_s00 = 29, map5_s01 = 30, map6_s00 = 33, map6_s01 = 34, map6_s03 = 36,
}

-- The beats in the order she lives them. Each is a flag "beat_<name>" (flags.json); reaching one sets it and every
-- one before it, so a save made anywhere continues from there.
local BEATS = {
    "intro", "bike", "road", "girl", "note", "gate_key", "c1_done",         -- 1 Old Silent Hill
    "central", "station", "drain_key", "case", "saw_harry", "wall", "c2_done",  -- 2 Central, the station, Green Lion
    "blocked", "down", "sewer", "fence",                                     -- 3 the first descent
    "resort", "stash", "boat", "c4_done",                                    -- 4 the stash and the pier
    "otherworld", "c5_down", "lure", "ending",                               -- 5 the second descent
}

-- Her map marks (flags.json "kind": "paper_map_mark", drawn by menu/map_screen.json): one for the current objective,
-- and the hospital's for her side story (the memo pad's lead), beside it.
local MARKS = { "mark_bike", "mark_road", "mark_key", "mark_alley", "mark_police", "mark_antique",
                "mark_manhole_lake", "mark_storm_drain", "mark_stash", "mark_pier", "mark_manhole_park",
                "mark_hospital" }

-- Her monsters, per map: few, for a handgun ({kind, x, z}; from = "normal" leaves one out on Easy, from = "hard" on
-- Easy and Normal; after = a flag keeps one away until it is set; state = the first step of its behaviour, as a row of
-- the map's own spawn table gives it: an Air Screamer or a Night Flutter is in the air as the game's are, gliding
-- (6, the commonest start of the game's rows on these maps) instead of the type's default for a spawn outside the
-- rows, which stands it idle on the ground until she is a few steps away; leash = metres: a kind the game does not
-- let go by itself is taken out when she is further than this from it, and waits at its place again). A killed one
-- sets "killed_<map>_<n>"
-- (flags.json) and stays dead, also after a load. Each comes when she is within 22 m of its place. Every place is the
-- middle of a road or a tunnel with ground under it (checked against the map's ground).
local MONSTERS = {
    map2_s00 = { { "Groaner", 5.0, 10.0 }, { "Groaner", 70.0, 0.0 }, { "AirScreamer", 40.0, 0.0, state = 6 },
                 { "AirScreamer", 14.812744, 152.96411, state = 6, after = "dog_scene" },
                 { "Groaner", 119.412, 113.3018 }, { "Groaner", 122.4, 116.2, from = "normal" },
                 -- Levin Street: they come for her as she turns from the mailbox with the gate key
                 { "Groaner", -137.98853, 53.2283, after = "gatekey_taken" },
                 { "Groaner", -129.816, 52.0833, after = "gatekey_taken", from = "normal" },
                 { "Groaner", -126.95361, 42.04004, after = "gatekey_taken", from = "hard" },
                 -- a pack in room 22 of the map (the placement editor's numbering, F2): 11 on Hard, 7 on Normal,
                 -- 4 on Easy
                 { "Groaner", -90.91, 241.9944 }, { "Groaner", -91.18555, 237.904, from = "hard" },
                 { "Groaner", -91.29321, 235.78271, from = "normal" }, { "Groaner", -91.756, 233.306, from = "hard" },
                 { "Groaner", -91.7852, 231.25122 }, { "Groaner", -92.10425, 228.97803, from = "hard" },
                 { "Groaner", -97.93872, 228.7454, from = "normal" }, { "Groaner", -101.00342, 228.2124 },
                 { "Groaner", -102.5564, 226.8987, from = "hard" },
                 { "Groaner", -106.2996, 227.31763, from = "normal" }, { "Groaner", -108.85962, 227.195 },
                 -- the back yard of her passage (PASSAGE): Groaners, none on Easy, 2 on Normal, 4 on Hard (with
                 -- the Air Screamers of the yard below)
                 { "Groaner", 28.3823, -266.0476, from = "normal" }, { "Groaner", 26.5857, -257.025, from = "normal" },
                 { "Groaner", 30.2605, -279.886, from = "hard" }, { "Groaner", 26.9016, -272.356, from = "hard" },
                 -- the back yard: Air Screamers, 2 on Easy, 3 on Normal, 4 on Hard; hovering by their places (3,
                 -- the commonest start of the game's rows here; a gliding start places one on the map's grid, and the
                 -- yard is south of it; one standing on the ground takes off only once it sees her close)
                 { "AirScreamer", 27.9412, -277.9087, state = 3 }, { "AirScreamer", 19.517, -260.0935, state = 3 },
                 { "AirScreamer", 31.393, -279.15625, from = "normal", state = 3 },
                 { "AirScreamer", 20.9253, -271.725, from = "hard", state = 3 },
                 -- the street east of the gate (two groups): Air Screamers and Groaners, 1 of each on Easy, 2 on
                 -- Normal, 3 on Hard
                 { "Groaner", 120.45752, -77.443 }, { "AirScreamer", 123.766, -82.4065, state = 6, from = "normal" },
                 { "Groaner", 125.9512, -71.187744, from = "hard" },
                 { "AirScreamer", 166.41333, -86.2305, state = 6 }, { "Groaner", 178.91064, -81.69873, from = "normal" },
                 { "AirScreamer", 171.9734, -73.8567, state = 6, from = "hard" },
                 -- two Air Screamers on every difficulty
                 { "AirScreamer", 18.651611, -82.8523, state = 6 }, { "AirScreamer", 13.25, -74.5271, state = 6 },
                 -- a pack by the four boxes of shotgun shells: 4 on Easy, 5 on Normal, 6 on Hard
                 { "Groaner", -76.72754, -193.7122 }, { "Groaner", -71.41333, -195.65771 },
                 { "Groaner", -67.89404, -192.95142 }, { "Groaner", -61.1226, -190.13013 },
                 { "Groaner", -72.752, -197.82764, from = "normal" }, { "Groaner", -66.753, -198.92114, from = "hard" } },
    -- the Groaner of Simmons Street comes after Harry has gone into Green Lion Antiques (her scenes on the street)
    map2_s02 = { { "Groaner", -117.0, 1.0 }, { "AirScreamer", -150.0, 2.0, state = 6 },
                 { "Groaner", 0.0, 70.0, after = "harry_into_shop" },
                 -- Groaners where the game's rows of this map put its Rompers (4 on Easy, 5 on Normal and Hard)
                 { "Groaner", -104.0, 9.0 }, { "Groaner", -95.0, 8.0 }, { "Groaner", -112.0, 7.0, from = "normal" },
                 { "Groaner", -14.0, -71.0 }, { "Groaner", -9.0, -66.0 },
                 -- cockroaches in the yard of the hospital entrance (her side story there): 2 on Easy, 3 on Normal,
                 -- 4 on Hard (her own type of the game's Creeper, chara/CybilCreeper: this map loads no Creeper)
                 { "CybilCreeper", 143.7703, -15.3191 }, { "CybilCreeper", 141.9851, -13.233 },
                 { "CybilCreeper", 146.5386, -12.1453, from = "normal" },
                 { "CybilCreeper", 144.8257, -22.0105, from = "hard" } },
    -- the police station's second hall (STATION below): Mumblers, 2 on Easy, 3 on Normal, 4 on Hard (her own type
    -- of the game's Mumbler, chara/CybilMumbler: the map has none of the game's)
    map2_s04 = { { "CybilMumbler", -55.4082, -16.5972 }, { "CybilMumbler", -56.1821, -20.0576, from = "normal" },
                 { "CybilMumbler", -54.3821, -22.4627, from = "hard" }, { "CybilMumbler", -50.1086, -22.2896 } },
    -- Alchemilla Hospital, her side story (HOSP below): two nurses in the entrance corridor (room 5 of the map), on
    -- Normal and Hard a doctor too, in the office she goes into next (room 8). The game's own types: no map of her
    -- route loads them into a model slot of its own
    map3_s01 = { { "PuppetNurse", 18.6, 21.0 }, { "PuppetNurse", 18.9, 24.6 },
                 { "PuppetDoctor", 60.2, 61.0, from = "normal" } },
    -- the sewers: cockroaches, on the floor along her whole way (the lower level from the ladder to the ladder
    -- up, the upper level's long tunnel and the tunnel to the last room) and in the side tunnels; none in the room of
    -- the dead dog (x -95.5 to -88.5, z -77 to -95)
    map5_s00 = { { "Creeper", 20.0, 30.0 }, { "Creeper", 20.0, 5.0 }, { "Creeper", 5.0, -10.0 },
                 { "Creeper", -15.0, -10.0 }, { "Creeper", 50.0, 0.0 }, { "Creeper", -60.5, -20.0 },
                 { "Creeper", -60.5, -45.0 }, { "Creeper", -60.5, -68.0 }, { "Creeper", -60.5, -84.0 },
                 { "Creeper", 50.0, -18.0 },
                 -- Mumblers in room 6 of the map (the placement editor's numbering, F2): 2 on Easy, 3 on Normal, 4 on
                 -- Hard (her own type of the game's Mumbler, chara/CybilMumbler: the map has none of the game's)
                 { "CybilMumbler", -28.79, -7.0977, leash = 40 }, { "CybilMumbler", -24.236, -10.335, leash = 40 },
                 { "CybilMumbler", -25.39624, -16.83765, from = "normal", leash = 40 },
                 { "CybilMumbler", -17.79712, -14.865234, from = "hard", leash = 40 },
                 -- a few more at places of the game's own rows: Hanged Scratchers in the first tunnels (1 on Easy,
                 -- 2 on Normal, 3 on Hard) and cockroaches (1 / 2 / 3)
                 { "HangedScratcher", 15.599854, -9.599854 }, { "HangedScratcher", 48.399902, -5.399902, from = "normal" },
                 { "HangedScratcher", 24.5, -9.599854, from = "hard" },
                 { "Creeper", 18.399902, 15.199951 }, { "Creeper", 21.799805, 15.199951, from = "normal" },
                 { "Creeper", -90.5, -53.5, from = "hard" } },
    -- the Resort: Groaners where the game's rows of the map put its Rompers (her first two stand for the rows at
    -- (-18.8, -57.2) and (10.4, -150.8)); with them 6 Groaners on Easy, 8 on Normal, 9 on Hard
    map5_s01 = { { "Groaner", -24.0, -57.2 }, { "Groaner", 14.0, -150.8 }, { "AirScreamer", -47.0, -100.0, state = 6 },
                 { "Groaner", -20.299805, -64.599854 }, { "Groaner", 43.799805, -55.399902 },
                 { "Groaner", 47.399902, -64.099854, from = "normal" }, { "Groaner", 28.299805, -152.699951 },
                 { "Groaner", -36.399902, -127.399902, from = "normal" }, { "Groaner", -45.799805, -131.5, from = "hard" },
                 { "Groaner", -51.399902, -120.699951 } },
    map6_s00 = { { "NightFlutter", -50.0, 130.0, state = 6 }, { "Romper", -133.8, 72.0 },
                 { "Wormhead", -159.3772, 80.7776 }, { "Wormhead", -157.8772, 80.7776, from = "normal" },
                 { "Wormhead", -160.8772, 80.7776, from = "hard" },
                 { "Romper", -178.751, 122.461 }, { "Romper", -177.251, 122.461, from = "normal" },
                 { "NightFlutter", -159.80664, 112.0762, state = 6 }, { "NightFlutter", -82.2864, 122.7051, state = 6 },
                 -- Groaners where the game's rows of the map put its other Rompers (the rows at (-50, 130) and
                 -- (-133.8, 72) have her Night Flutter and her Romper): 7 on Easy, 8 on Normal and Hard. Her own type
                 -- of the game's Groaner (chara/CybilGroaner): the map has the Wormhead, none of the game's Groaners.
                 -- On the leash: the streets end in open drops here, and one left far behind is put back at its place
                 { "CybilGroaner", -59.0, 107.699951, leash = 40 }, { "CybilGroaner", -99.0, 103.699951, leash = 40 },
                 { "CybilGroaner", -128.599854, 73.699951, leash = 40 },
                 { "CybilGroaner", -162.299805, 6.0, leash = 40 }, { "CybilGroaner", -162.599854, -14.0, leash = 40 },
                 { "CybilGroaner", -160.399902, -41.599854, leash = 40 },
                 { "CybilGroaner", -163.199951, -46.899902, from = "normal", leash = 40 },
                 { "CybilGroaner", -161.599854, -67.599854, leash = 40 } },
    -- the sewer to the park: cockroaches on the floor of her way after the girl (the low tunnel east, the tunnel
    -- south, the long tunnel east to the gate), once the girl has run off; 4 on Easy, 6 on Normal, 8 on Hard
    -- (her own type of the game's Creeper, chara/CybilCreeper: after the sewer under the Resort the game's type was
    -- drawn as this map's Mumbler)
    map6_s03 = { { "CybilCreeper", -2.0, 60.2, after = "beat_lure" },
                 { "CybilCreeper", 9.0, 60.2, after = "beat_lure", from = "hard" },
                 { "CybilCreeper", 20.0, 48.0, after = "beat_lure" },
                 { "CybilCreeper", 20.0, 36.0, after = "beat_lure", from = "normal" },
                 { "CybilCreeper", 20.0, 27.0, after = "beat_lure", from = "hard" },
                 { "CybilCreeper", 38.0, 20.0, after = "beat_lure" },
                 { "CybilCreeper", 52.0, 20.0, after = "beat_lure", from = "normal" },
                 { "CybilCreeper", 63.0, 20.0, after = "beat_lure" },
                 -- Mumblers in the tunnel south (the game's own type: the map's rows have it), once the girl has run
                 -- off: 4 on Easy, 6 on Normal, 9 on Hard
                 { "Mumbler", 18.69141, 23.9302, after = "beat_lure", leash = 40 },
                 { "Mumbler", 22.0, 26.1531, after = "beat_lure", from = "hard", leash = 40 },
                 { "Mumbler", 18.105225, 28.0425, after = "beat_lure", from = "normal", leash = 40 },
                 { "Mumbler", 20.94751, 28.502441, after = "beat_lure", leash = 40 },
                 { "Mumbler", 21.625732, 32.1375, after = "beat_lure", from = "hard", leash = 40 },
                 { "Mumbler", 18.673, 37.40601, after = "beat_lure", leash = 40 },
                 { "Mumbler", 22.0457, 43.3716, after = "beat_lure", from = "normal", leash = 40 },
                 { "Mumbler", 18.3833, 47.3416, after = "beat_lure", leash = 40 },
                 { "Mumbler", 21.8765, 50.78345, after = "beat_lure", from = "hard", leash = 40 } },
}

-- Her pickups: {map, item, x, z, y, rot = turn}; the n-th sets flag "pickup_<n>" when taken (flags.json). y is the height
-- of the ground there when it is not 0; rot is its turn as a Q12 angle (4096 a full turn), 0 when left out. model =
-- false: a world object of the map draws it (its flags_clear names the pickup's flag); message, count: the prompt and
-- the count of an item without the game's common pickup prompt (a weapon); counted = false: left out of the results
-- sheet's Items total (an item the game tallies as a special item, not as a picked-up one).
local PICKUPS = {
    { "map2_s00", "HandgunBullets", 22.27, 51.45, -0.61 },
    { "map2_s04", "HealthDrink", -18.427, 21.018 },
    { "map2_s04", "HandgunBullets", -60.94, 21.27, -0.766 },
    { "map5_s00", "FirstAidKit", -89.5, -72.0 },
    { "map5_s01", "HandgunBullets", -61.67, 7.06 },
    { "map6_s00", "HealthDrink", -44.56, 143.3 },
    { "map2_s00", "HealthDrink", 22.35, 50.95, -0.61 },
    { "map2_s00", "HealthDrink", 77.6541, 141.5664, -0.8477 },
    { "map2_s00", "HandgunBullets", 98.2598, 76.4341, -1.0586 },
    { "map2_s00", "HandgunBullets", 98.2598, 76.9224, -1.0586 },
    { "map2_s02", "HandgunBullets", -116.248, 105.6426, 1.5, rot = 700 },     -- room 14
    { "map2_s02", "FirstAidKit", -116.2498, 105.21362, 1.5, rot = 3100 },    -- room 14
    { "map2_s02", "HealthDrink", -14.6453, -69.69922, -1.0586 },             -- room 2
    -- on the ground by Kowalski's evidence case at the drain outlet (STASH)
    { "map5_s01", "HandgunBullets", -60.55, 13.75, -0.15, rot = 500 },
    { "map5_s01", "HandgunBullets", -60.35, 13.45, -0.15, rot = 3300 },
    { "map5_s01", "Ampoule", -60.75, 13.4, -0.15 },
    -- the passage behind the service gate (PASSAGE): in the halls' corners of the gate house and the blue-door house
    { "map2_s00", "HandgunBullets", 99.607, -271.256, -0.994, rot = 300 },
    { "map2_s00", "HealthDrink", -24.0, -275.9, 0.0 },
    -- the passage's back yard
    { "map2_s00", "HealthDrink", 21.634, -283.047, -0.875 },
    { "map2_s00", "HandgunBullets", 20.78, -277.551, -0.715, rot = 512 },
    -- the gate house: by the dining table and in the kitchen
    { "map2_s00", "FirstAidKit", 96.4031, -275.645, -1.0 },
    { "map2_s00", "HealthDrink", 92.854, -274.1868, -1.0 },
    -- the police station: the evidence table's shotgun (drawn by its world object CybilTableShotgun at x -60.57,
    -- which goes with this flag; the game's prompt and count of the shotgun on this map), and a box of shells. It lies
    -- across the memo pad: taking it reads the memo (MEMO_PAD below)
    { "map2_s04", "Shotgun", -60.57, 18.313, -0.8486, model = false, count = 6,
      message = "map2_s04.there_is_a_shotgun_take" },
    { "map2_s04", "ShotgunShells", -18.935, 20.855, -1.39844 },
    -- four boxes of shotgun shells by the Groaners' pack west of the town
    { "map2_s00", "ShotgunShells", -70.452, -188.6116, -0.60962, rot = 300 },
    { "map2_s00", "ShotgunShells", -70.93213, -188.6233, -0.60962, rot = 1500 },
    { "map2_s00", "ShotgunShells", -76.4688, -188.6377, -0.60962, rot = 2700 },
    { "map2_s00", "ShotgunShells", -77.6072, -188.6355, -0.60962, rot = 3700 },
    -- the Channeling Stone in the convenience store of Old Silent Hill (map0_s02), where the game puts it in a next
    -- game; its use after the sign by the park's manhole starts her UFO ending (UFO below)
    { "map0_s02", "ChannelingStone", -145.464, 18.518, -0.92, rot = 3470, model = "COSMO_HI",
      message = "map0_s02.there_is_a_channeling_stone", counted = false },
    -- Alchemilla Hospital: on the conference table of room 9 (HOSP), by Kaufmann's whiteboard
    { "map3_s01", "Ampoule", 98.62402, 59.4043, -0.801 },
    { "map3_s01", "HandgunBullets", 99.2146, 58.233643, -0.801, rot = 600 },
    -- the police station's second hall (STATION): two boxes on the filing cabinets, a bottle on the bench
    { "map2_s04", "ShotgunShells", -55.216, -25.6963, -0.797, rot = 300 },
    { "map2_s04", "HandgunBullets", -56.20923, -25.7632, -0.797, rot = 3700 },
    { "map2_s04", "HealthDrink", -56.729, -17.45654, -0.4336 },
}

-- Her own weapons (weapons/ and items/ of the mod): the pistol from her bike, the nightstick from the start.
local PISTOL = "cybil_story:PolicePistol"
local NIGHTSTICK = "cybil_story:Nightstick"

-- Things of her story she takes up with the game's prompt (the script opens it at the end of a scene, or the player
-- takes it up there): id, map, item, x, z, the "taken" flag and the prompt (a message of text/*/messages.json).
local STORY_ITEMS = {
    radio = { map = "map2_s00", item = "WalkieTalkie", x = -13.895, z = 200.824, flag = "radio_taken", message = "c1_radio_take" },
    pistol = { map = "map2_s00", item = PISTOL, x = -13.895, z = 200.824, flag = "pistol_taken", message = "c1_pistol_take" },
    gate_key = { map = "map2_s00", item = "ServiceGateKey", x = -137.6826, z = 42.4651, flag = "gatekey_taken", message = "c1_key_take" },
    cutters = { map = "map2_s04", item = "BoltCutters", x = -52.4927, z = -20.8345, flag = "cutters_taken", message = "c2_cutters_take" },
    evidence = { map = "map5_s01", item = "EvidenceBag", x = -61.064, z = 13.874, flag = "evidence_taken", message = "c4_evidence_take" },
}

-- Her save points: {map, x, z}; menu/save_screen.json appends their names after the game's 25 save points, in this
-- order. The game's own save points on her route are shut for her in maps/*/map.json (they need harrys_game), the
-- café's notebook too: a save keeps the number of the point it was made at, and the list shows that point's name,
-- so a save of hers is always named as hers ("Cybil: Cafe"). `as = n`: a second place that saves as the n-th entry
-- (its name and number).
local SAVE_BASE = 25
local SAVE_POINTS = {
    -- each is the game's own save point there (its points of maps/<map>/points.json: x_q12, z_q12, heading_q8,
    -- half_width_q4), shut for her in maps/<map>/map.json, answered through the game's door trigger (door_faces)
    { "map0_s01", { 20070, 1089126, 192, 4 } },     -- 25 the notebook in Café 5to2 (event 17, point 10)
    { "map2_s04", { -249036, 82329, 64, 3 }, { -250265, 81510, 128, 4 } },  -- 26 the police station (events 7, 8)
    { "map4_s01", { 751206, 248627, 128, 4 }, { 750182, 250265, 192, 6 } }, -- 27 Green Lion Antiques (events 2, 3)
    { "map5_s00", { 165888, -200704, 128, 4 } },    -- 28 the sewers: by the sewer map (event 8, point 34)
    { "map6_s01", { -79462, 247808, 192, 4 } },     -- 29 the boat at the pier (event 10, point 8)
    { "map6_s00", x = -186.121, z = 136.185 },       -- 30 by the manhole to the park (MANHOLE_PARK): none of the game's
    { "map5_s00", { -353525, -423157, 254, 5 }, { -355082, -424632, 198, 5 }, as = 4 },  -- 28 again: by the exit
                                                                                          -- ladder (events 9, 10)
    { "map2_s00", x = 98.12964, z = -269.86255, as = 7 },  -- 31 the gate house of her passage (its notebook Ed_PAD_NEAR_1)
    { "map2_s00", { -180838, 1414758, 0, 4 }, as = 8 },    -- 32 the cabin by the drawbridge (event 36, point 111)
    { "map0_s02", { -599654, 86425, 128, 7 }, { -599654, 88473, 0, 7 }, as = 9 },  -- 33 the convenience store
                                                                                     -- (events 13, 14; points 21, 22)
}

-- Doors off her route, shut for her in maps/*/map.json: each is the door's own point of the game's map data (x_q12,
-- z_q12, heading_q8, half_width_q4 of maps/<map>/points.json) and answers through the game's door trigger
-- (door_faces): one of her lines, or the game's jammed door. The game's own locked doors on her maps answer her by
-- themselves (their MapEvent_DoorLocked events: the katana room of map2_s00, three doors of map5_s01). The dial-lock
-- door of the Indian Runner on map5_s01 (event 7, point 9) is open for her: Harry opened it before her (HARRY_DID).
local OFF_ROUTE = {
    map2_s00 = {
        { -1175552, -734003, 64, 8, jammed = true },          -- the school, events 113 and 116 (points 45 and 46)
        { -1175552, -740556, 64, 8, jammed = true },
        { 607027, 1542144, 192, 8, jammed = true },           -- back into the house of Harry's passage, event 70
                                                              -- (point 25): she may not go back the way he came
        { 147456, -380313, 0, 16, says = "refuse_time" },     -- the church, event 182 (point 105)
        { 337182, -397598, 222, 8, says = "refuse_way" },     -- a bonus area, events 183 and 184 (points 112 and 113)
        { 339066, -398540, 28, 4, says = "refuse_way" },
        { -1013760, -847462, 192, 6, says = "refuse_way" },   -- a bonus area, event 180 (point 101)
    },
    -- the hospital's front door, event 19 (point 17): before the memo has sent her to the hospital she has no time
    -- for it (`before`: a flag and her line until it is set)
    map2_s02 = { { 572620, -53248, 64, 16, jammed = true, before = { "mark_hospital", "refuse_time" } } },
    -- Alchemilla Hospital (HOSP): every door of the entrance corridor but the one to the office (room 8) is jammed
    -- for her: the medicine room (event 49, point 3), the kitchen (event 56, point 8), the director's office (event
    -- 58, point 9) and the stairs (events 42 to 46, point 10); shut in maps/map3_s01/map.json
    map3_s01 = {
        { 69632, 58572, 128, 9, jammed = true },
        { 88473, 65536, 192, 12, jammed = true },
        { 88473, 84377, 192, 9, jammed = true },
        { 88473, 100761, 192, 9, jammed = true },
    },
    map5_s01 = {
        { -55296, -247398, 192, 8, says = "refuse_way" },     -- Annie's Bar, events 5 and 6 (point 7)
    },
    map6_s00 = { { -438272, -241664, 192, 8, says = "refuse_way" } },  -- the lighthouse pier, event 8 (point 7)
}

-- Weapons she leaves where they lie: all of the game's but the shotgun (the evidence table's, PICKUPS). Hers are the
-- mod's own, the nightstick (from the start) and the police pistol (from her bike), so Harry's handgun stays the game's
-- in his saves.
local WEAPONS = {
    Axe = true, Chainsaw = true, Hammer = true, Handgun = true, HuntingRifle = true, HyperBlaster = true,
    Katana = true, KitchenKnife = true, RockDrill = true, SteelPipe = true,
}

-- Map handlers of Harry's story that do not run for her (false: silently; a line name: she says it instead).
local HARRY_ONLY = {
    MapEvent_ShotgunTake = false,
    MapEvent_AxeTake = "weapon_refuse",
    MapEvent_KitchenKnifeItemTake = "weapon_refuse",
    MapEvent_PaperMapTake = false,
    Cutscene_HoleRoomDescent = "c2_hole",
    Cutscene_CybilFindsHarry = "c2_hole",
    Cutscene_SqsuScene = false,
    MapEvent_PushCabinet = "c2_hole",
    Cutscene_LighthouseCybilLeaves = false,
    MapEvent_PaperMapTake1 = false,  -- the hospital's floor plan on the office desk: she has no map of the inside
    -- MapEvent_PoliceChalkboardInspect and MapEvent_PoliceMemoInspect: the chalkboard and the memo she reads
    -- (reading below)
}

-- The game's pickups of her maps, taken as gone (their "taken" flags; set in her story only).
local GAME_PICKUPS = {
    "M1S02_PickupShotgun", "M2S00_FirstAidKit0", "M2S00_FirstAidKit1", "M2S00_FirstAidKit2",
    "M2S00_HandgunBullets0", "M2S00_HandgunBullets1", "M2S00_HandgunBullets10", "M2S00_HandgunBullets11",
    "M2S00_HandgunBullets12", "M2S00_HandgunBullets13", "M2S00_HandgunBullets14", "M2S00_HandgunBullets2",
    "M2S00_HandgunBullets3", "M2S00_HandgunBullets4", "M2S00_HandgunBullets5", "M2S00_HandgunBullets6",
    "M2S00_HandgunBullets7", "M2S00_HandgunBullets8", "M2S00_HandgunBullets9", "M2S00_HealthDrink0",
    "M2S00_HealthDrink1", "M2S00_HealthDrink10", "M2S00_HealthDrink11", "M2S00_HealthDrink2",
    "M2S00_HealthDrink3", "M2S00_HealthDrink4", "M2S00_HealthDrink5", "M2S00_HealthDrink6",
    "M2S00_HealthDrink7", "M2S00_HealthDrink8", "M2S00_HealthDrink9", "M2S00_PickupChainsaw",
    "M2S00_PickupDogHouseKey", "M2S00_PickupKeyOfLion", "M2S00_PickupKeyOfScarecrow", "M2S00_PickupKeyOfWoodman",
    "M2S00_PickupMap", "M2S00_PickupRockDrill", "M2S00_PickupSteelPipe", "M2S00_ShotgunShells0",
    "M2S00_ShotgunShells1", "M2S02_HandgunBullets0", "M2S02_HandgunBullets1", "M2S02_HealthDrink0",
    "M2S02_HealthDrink1", "M2S02_HealthDrink2", "M2S04_HandgunBullets0", "M2S04_HandgunBullets1",
    "M2S04_HandgunBullets2", "M2S04_HandgunBullets3", "M2S04_RifleShells", "M2S04_ShotgunShells0",
    "M2S04_ShotgunShells1", "M4S01_PickupAxe", "M5S00_FirstAidKit0", "M5S00_FirstAidKit1",
    "M5S00_HandgunBullets0", "M5S00_HandgunBullets1", "M5S00_HealthDrink0", "M5S00_HealthDrink1",
    "M5S00_PickupMap", "M5S00_PickupSewerKey", "M5S00_RifleShells", "M5S00_ShotgunShells",
    "M5S01_FirstAidKit", "M5S01_HandgunBullets", "M5S01_HealthDrink", "M5S01_PickupMap",
    "M5S01_RifleShells0", "M5S01_RifleShells1", "M6S00_FirstAidKit", "M6S00_HealthDrink",
    "M6S00_ShotgunShells", "M6S01_HandgunBullets", "M6S01_HealthDrink", "M6S01_RifleShells",
    "M6S03_HandgunBullets", "M6S03_HealthDrink0", "M6S03_HealthDrink1", "M6S03_PickupMap",
    "M5S02_HealthDrink0", "M5S02_HealthDrink1", "M5S02_HealthDrink2", "M5S02_RifleShells",
    -- HARRY_DID: what Harry did before her on her way, set as these are: the Indian Runner's dial lock opened
    -- (map5_s01, its door to map5_s02 open, the lock gone), the box pushed and the safe key taken and used (its safe
    -- stands open with the drugs in it, maps/map5_s02/world_objects.lua)
    "M5S01_DialLockOpened", "M5S02_BoxPushed", "M5S02_PickupSafeKey", "M5S02_SafeOpened", "M5S02_UsedSafeKey",
    -- Alchemilla Hospital (map3_s01): Harry's things there, his basement key on the conference table among them
    "M3S01_HealthDrink", "M3S00_FirstAidKit", "M3S01_PickupPlasticBottle", "M3S01_PickupBasementKey",
}

-- Harry's notes, keys, puzzles and examine points (button events) on her maps: they do nothing for her.
local GAME_EXAMINES = {
    map2_s00 = { "InspectCherylsSketchbookPage", "InspectWornLock", "MapEvent_ChainsawTake", "MapEvent_CherylsSketchbook", "MapEvent_CommonItemTake", "MapEvent_DoghouseKeyTake", "MapEvent_DoghouseNote", "MapEvent_DoorOfEclipseLocks", "MapEvent_HealthDrinkInspect", "MapEvent_HouseKeyUse", "MapEvent_KGordonKeyUse", "MapEvent_KeyMapInspect", "MapEvent_KeyOfLionTake", "MapEvent_KeyOfScarecrowTake", "MapEvent_KeyOfWoodmanTake", "MapEvent_NothingSpecial", "MapEvent_PaperMapTake", "MapEvent_RockDrillTake", "MapEvent_SteelPipeTake", "UseBridgeSwitchAgain", "UseBridgeSwitchFirst" },
    map2_s02 = { "MapEvent_AntiqueShopKeyUse", "MapEvent_CommonItemTake" },
    map2_s04 = { "MapEvent_CommonItemTake", "MapEvent_PaperMapTake", "MapEvent_PoliceChalkboardInspect", "MapEvent_PoliceMemoInspect", "MapEvent_ShotgunTake" },
    map3_s01 = { "MapEvent_BasementKeyTake", "MapEvent_BasementKeyUse", "MapEvent_BgPictureMsgShow", "MapEvent_CommonItemTake", "MapEvent_FirstAidKitTake", "MapEvent_Generator0", "MapEvent_GeneratorRunningMessage", "MapEvent_PaperMapTake0", "MapEvent_PaperMapTake1", "MapEvent_PlasticBottleTake", "MapEvent_UnknownLiquidInteract", "MapEvent_UseBottleOnLiquid", "ElevatorPanel" },
    map4_s01 = { "Cutscene_CybilFindsHarry", "MapEvent_AxeTake", "MapEvent_PushCabinet", "MapEvent_WallClockInspect" },
    map5_s00 = { "Cutscene_DrainKeyAmbush", "MapEvent_CommonItemTake", "MapEvent_PaperMapTake", "MapEvent_SewerKeyTake", "MapEvent_SewerKeyUse" },
    map5_s01 = { "MapEvent_CommonItemTake", "MapEvent_KaufmannKeyUse", "MapEvent_PaperMapTake", "Puzzle_DialCode", "Puzzle_DoorCodePanel" },
    -- the Indian Runner (its open safe answers her instead: C4.safe) and Annie's Bar behind its shut door
    map5_s02 = { "KaufmannReceipt", "MapEvent_CommonItemTake", "MapEvent_DiaryInspect", "MapEvent_KaufmannBarFightCutscene", "MapEvent_MemoInspect", "MapEvent_PictureInspect", "MapEvent_SafeKeyTake", "PushBox", "SafeReopen", "UseSafeKey" },
    map6_s00 = { "MapEvent_CommonItemTake" },
    map6_s01 = { "MapEvent_CommonItemTake" },
    map6_s03 = { "MapEvent_CommonItemTake", "MapEvent_PaperMapTake" },
}
-- The kinds the maps of her route spawn on their own: removed as they appear.
local GAME_ENEMIES = {
    AirScreamer = true, Groaner = true, Romper = true, HangedScratcher = true, Creeper = true, Wormhead = true,
    NightFlutter = true, Mumbler = true,
}

-- Her walkie-talkie's static: the mod's own sound (sounds/cybil_story.json "walkie_static", a looped file) played by
-- the script below instead of the pocket radio's noise. It hears her monsters (MONSTERS) on every map of her route,
-- the sewers included.
local WALKIE = {
    sound = "walkie_static",
    range = 32.0,    -- metres: a living monster of hers nearer than this is heard
    full = 3.0,      -- metres: at this distance and nearer the static is at its loudest
    fade_in = 1.2,   -- seconds from silence to the loudest, at most this fast (a monster that appears near her)
    fade_out = 1.8,  -- seconds from the loudest to silence, at most this fast (it died, or she switched it off)
}

-- =================================================================================================================
-- THE MACHINERY
-- =================================================================================================================

local function key(name) return "cybil_story:" .. name end
local function is(name) return sh.flag.get(name) end
-- Her story is the mod's story of mod.json ("stories"): the game's new game asks which story, and only a game begun
-- as hers is hers (sh.story.active() names it, every save keeps it). The game's own New Game stays Harry's, the
-- mod changing nothing of it.
local STORY = "cybil_story:main"
local function hers() return sh.story.active() == STORY end
local function set(name, value)
    if value == nil then value = true end
    sh.flag.set(name, value)
end

local BEAT_OF = {}
for i, name in ipairs(BEATS) do BEAT_OF[name] = i end
local function reached(name) return is("beat_" .. name) end
local function advance(name)
    for i = 1, BEAT_OF[name] do set("beat_" .. BEATS[i]) end
end

-- The look: the player's skeleton wears Cybil's imported model and Cybil's skeleton wears Harry's
-- (convert/models/cybil_story/*.model.json). In the original scenes both are themselves again.
local HARRY_LOOK = "cybil_story/HARRY_NPC.glb"
-- Her holster is empty while her pistol is not in it: not carried (she gave hers to Harry) or in her hand. The same
-- model of the import with the gun's grip pulled into the holster's mouth (CYBIL_PLAYER_EMPTY.model.json).
local holster = {
    full = "cybil_story/CYBIL_PLAYER.glb",
    empty = "cybil_story/CYBIL_PLAYER_EMPTY.glb",
    shown = nil,
    held = false,  -- a scene put another body on the player (the ending's NOBODY): left alone
}
local swapped = nil
function holster.update()
    if swapped ~= true or holster.held then return end
    -- Before the mod's items are registered the lookup raises; the next tick tries again.
    local known, carried = pcall(sh.item.has, PISTOL)
    if not known then return end
    local in_hand = carried and sh.entity.harry("weapon_attack") == sh.entity.weapon_number(PISTOL)
    local want = (carried and not in_hand) and holster.full or holster.empty
    if want == holster.shown then return end
    holster.shown = want
    sh.chara.model_override("Harry", want)
end
local function look(as_cybil)
    if swapped == as_cybil then return end
    swapped = as_cybil
    holster.shown = nil
    holster.held = false
    sh.player.set_character(as_cybil and "Cybil" or nil)  -- chara/Cybil/character.json "as_player"
    sh.chara.model_override("Cybil", as_cybil and HARRY_LOOK or nil)
    holster.update()
end
sh.hooks.on("game.tick", holster.update, { id = "her_holster" })

-- Switched on as the pocket radio is when Harry picks it up (map0_s01's pickup); the café scene switched it off.
local RADIO_ON = 1  -- the bit of the save's item switches the radio item turns on and off in the inventory
local function radio_on()
    sh.savegame_set("item_toggle_flags", sh.savegame_get("item_toggle_flags") | RADIO_ON)
end

-- Scenes: one at a time, in a coroutine; the player waits while one runs.
-- A scene asked for with `queued` while another runs waits for it to end, in the order asked (the same one asked twice
-- runs once), and the line showing closes at once, so a press of the action button at an examine point is not lost.
-- A queue, not the last one asked: with the buttons pressed fast a later examine dropped the reading that the shotgun
-- had queued, and the memo pad stayed waiting for it.
local busy = false
local quiet = 0
local pending = nil
-- A save loaded while a scene runs does not end the scene's coroutine: it would go on in the loaded world with the
-- slots of the old one's actors (empty now, or another character's) and set its flags there. Its next wait ends it
-- instead (game.load counts the loads; SCENE.reset_load gives back what it held).
-- (globals: the main chunk is at Lua's limit of 200 locals)
SCENE = { loads = 0, at = 0, GONE = {}, wait = SCENE and SCENE.wait or wait,
          wait_frames = SCENE and SCENE.wait_frames or wait_frames }
function SCENE.gone() return busy and SCENE.at ~= SCENE.loads end
function SCENE.after_load()
    SCENE.loads = SCENE.loads + 1
    pending = nil  -- asked for in the old world
end
function wait(...)
    SCENE.wait(...)
    if SCENE.gone() then error(SCENE.GONE) end
end
function wait_frames(...)
    SCENE.wait_frames(...)
    if SCENE.gone() then error(SCENE.GONE) end
end
local function scene(fn, queued)
    if busy then
        -- a scene of the loaded world asked for before the one of the old world has ended runs after it
        if queued or SCENE.gone() then
            pending = pending or {}
            for _, f in ipairs(pending) do
                if f == fn then return end
            end
            pending[#pending + 1] = fn
        end
        return
    end
    busy = true
    SCENE.at = SCENE.loads
    sh.spawn(function()
        local ok, err = pcall(fn)
        if err == SCENE.GONE then
            busy = false
            if pending then
                local next_fn = table.remove(pending, 1)
                if #pending == 0 then pending = nil end
                scene(next_fn)
            end
            return
        end
        if not ok then
            sh.log(1, "cybil_story: " .. tostring(err))
            -- what it held is given back (its actors may have gone with a load: their slots are empty)
            sh.chara_slot_anim_flags_set(0, 2)
            sh.cutscene_border(0)
            sh.camera_auto_return(true)
        end
        -- "held": the scene ended on another map, where an event of the game already holds the player
        if not (ok and err == "held") then sh.player.freeze(false) end
        busy = false
        quiet = 20  -- the press that closed the last line must not open the next one
        if pending then
            local next_fn = table.remove(pending, 1)
            if #pending == 0 then pending = nil end
            scene(next_fn)
        end
    end)
end

-- A scene takes her over standing, whatever is held on the pad. Held as a map loads (a scene that starts at a door
-- she ran through with the run button still down) she is in no state of a scene, and the clip of her legs, the run,
-- would loop on the spot for the whole scene: such a clip (a walk, a run, a step aside, a turn: clips 4 to 31) gives
-- way to her standing pose, as the game stands the player up between its own events. A walk the scene itself asks
-- for is a state of a scene and stays.
sh.hooks.on("game.tick", function()
    if not busy or not is("as_cybil") then return end
    if sh.entity.harry("control_disabled") == 0 or sh.entity.harry("state") ~= 0 then return end
    local clip = sh.chara_field_get(0, "anim_status")
    if clip < 4 or clip > 31 then return end
    sh.player_freeze(false, true)
    sh.player.freeze(true)
end, { id = "scene_stands" })

-- A line of Cybil's: a message of no map (text/<lang>/messages.json) shown over play (sh.world.say); the
-- coroutine waits until it closes by itself or the action button skips it. True when the skip button ended it: the
-- lines after it are skipped too.
local function line(name)
    if not sh.world.say(key(name)) then return end
    for i = 1, 30 * 30 do
        wait_frames(1)
        if not sh.world.saying() then return end
        if pending then  -- a queued scene waits: the line and the ones after it give way
            sh.world.hush()
            return true
        end
        local skipped = i > 8 and sh.input_action("skip", 1)
        if skipped or (i > 8 and (sh.input_action("action", 1) or sh.input_action("enter", 1))) then
            sh.world.hush()
            quiet = 12
            return skipped
        end
    end
end
local function lines(...)
    for _, name in ipairs({ ... }) do
        if line(name) then return true end
    end
end

-- She turns on the spot towards (x, z), as quickly as turn_back turns her. The player frozen.
local FACE_STEP = 96  -- Q12 angle a tick: half a turn in about two thirds of a second
local function face(x, z)
    local px, _, pz = sh.player.pos()
    local heading = math.floor(math.atan(m(x) - px, m(z) - pz) / (2 * math.pi) * 4096) % 4096
    for _ = 1, 30 do
        local turn = (heading - sh.player.facing() + 2048) % 4096 - 2048
        if math.abs(turn) <= FACE_STEP then break end
        sh.entity.set_rotation(0, 0, (sh.player.facing() + (turn > 0 and FACE_STEP or -FACE_STEP)) % 4096, 0)
        wait_frames(1)
    end
    sh.entity.set_rotation(0, 0, heading, 0)
end

-- Lines that tell the story (her scenes, what she finds, a chapter's turn): she stops and stands, turned to `at`
-- ({x, z}) when it has one, while they show, each closing on its wait or with the action button; the skip button ends
-- the rest. Her small remarks stay lines over play (lines). In a scene: scene() gives control back when it ends.
-- True when skipped.
local function talk(at, ...)
    sh.player.freeze(true)
    if at then face(at.x, at.z) end
    return lines(...)
end

-- A fade that is already where it should be never reports done: wait at most about a second and a half.
local function fade(to_in)
    sh.fade(to_in)
    wait_frames(2)
    for _ = 1, 45 do
        if sh.fade_done() then return end
        wait_frames(1)
    end
end
local function fade_out() fade(false) end
local function fade_in() fade(true) end

local function player_at(x, z, facing)
    local wx, wz, wy = sh.world.nearest_walkable(m(x), m(z), m(3))
    if wx then sh.player.set_pos(wx, wy, wz) else sh.player.set_pos(m(x), 0, m(z)) end
    if facing then sh.entity.set_rotation(0, 0, facing, 0) end
end

local function distance_to(x, z)
    local px, _, pz = sh.player.pos()
    local dx, dz = (px - m(x)) / Q, (pz - m(z)) / Q
    return math.sqrt(dx * dx + dz * dz)
end

-- Where each of her marks is on its page (menu/map_screen.json): the page, its number and the mark's place.
local MARK_AT = {
    mark_bike = { "OldTown", 1, 1, -108 }, mark_bridge = { "OldTown", 1, 57, 19 },
    mark_police = { "FogCentralTown", 2, -14, -19 }, mark_antique = { "FogCentralTown", 2, 43, -111 },
    mark_manhole_lake = { "FogCentralTown", 2, 41, -107 }, mark_storm_drain = { "OldTown", 1, -60, 45 },
    mark_pier = { "ResortTown", 4, -42, 37 }, mark_manhole_park = { "ResortTown", 4, -51, -19 },
    mark_stash = { "ResortTown", 4, 11, -99 }, mark_way_back = { "FogCentralTown", 2, -70, -9 },
    mark_hospital = { "FogCentralTown", 2, -16, 91 },
}
local PAGE_IMAGE = { OldTown = "TIM/MP_0TOWN.TIM", FogCentralTown = "TIM/MP_BSTLN.TIM", ResortTown = "TIM/MP_RSORT.TIM" }

-- Her map shown as the game shows Harry his on leaving the café, as one screen: for each mark in turn its sheet fades
-- in whole, closes in to twice the size on the mark while the mark is drawn on, holds and fades out; the next sheet
-- comes from that black, and play is back only after the last. It runs as an event of the script (sh.event.run): the
-- world stands still behind it and the screen around the sheet is black, as in the game's own map scenes. The action
-- button ends a sheet's hold, the skip button the whole screen. In a scene.
local MAP_ZOOM = 2048        -- half the page's size on the screen: twice as close
local MAP_HOLD = 6144        -- Q12 seconds a finished sheet stays (1.5 s)
local TS30 = 136             -- 1/30 s, Q12

-- A jump of a script event to another step. The game's own increment starts the levels under step 0 over; a bare
-- step_set does not, so a jump out of a fade or a message left their sub-steps behind, and a fade step reached that way
-- waited forever for a fade that had never been started (the hang of a reading skipped as its picture faded in).
function event_jump(step)
    sh.event_step_set(0, step)
    sh.event_step_set(1, 0)
    sh.event_step_set(2, 0)
    sh.state_timer_set(0)
end

local function present_marks(marks)
    local shows = {}
    for _, mark in ipairs(marks) do
        if MARK_AT[mark] then shows[#shows + 1] = mark end
    end
    if #shows == 0 then return end
    local i, zoom, alpha, held, skipped, started = 1, 0, 0, 0, false, false
    local function draw(t, shade)
        local at = MARK_AT[shows[i]]
        local number, mx, my = at[2], at[3], at[4]
        -- the closed-in view stays on the sheet: a mark near an edge is shown off-centre
        local left = math.max(0, math.min(160, 2 * (mx + 4) + 160 - (160 * MAP_ZOOM) // 4096))
        local top = math.max(0, math.min(120, my + 16 + 120 - (120 * MAP_ZOOM) // 4096))
        local x, y = (left * t) // 4096, (top * t) // 4096
        local scale = 4096 - ((4096 - MAP_ZOOM) * t) // 4096
        sh.map_screen_vertex_draw(x, y, scale)
        sh.map_screen_marking_draw(1, number, 0, 0, x, y, scale)
        if shade > 0 then sh.map_screen_marking_draw(2, number, key(shows[i]), shade, x, y, scale) end
    end
    local function open_sheet()
        local page = MARK_AT[shows[i]][1]
        sh.fs_seek(sh.file_number(PAGE_IMAGE[page]) + sh.map.get("paper_map_tex_offset"))
        sh.paper_map_state(0, page)
        zoom, alpha, held = 0, 0, 0
    end
    local function event()
        if not started then
            started = true
            sh.event_step_set(0, 0)
        end
        local step = sh.event_step_get(0)
        local dt = sh.delta_time_get()
        if sh.input_action("skip", 1) then skipped = true end
        if step == 0 then
            sh.player_freeze(true)
            sh.event_step_increment(0)
        elseif step == 1 then  -- play fades to black
            sh.event_step_increment_after_fade(2, true, 0, 0, false)
        elseif step == 2 then
            open_sheet()
            sh.event_step_increment(0)
        elseif step == 3 then  -- the whole sheet fades in
            draw(0, 0)
            sh.event_step_increment_after_fade(2, false, 0, 0, false)
        elseif step == 4 then  -- closes in on the mark
            zoom = skipped and 4096 or math.min(zoom + (0x40 * dt) // TS30, 4096)
            draw(zoom, 0)
            if zoom == 4096 then sh.event_step_increment(0) end
        elseif step == 5 then  -- the mark is drawn on; the sheet holds
            alpha = skipped and 128 or math.min(alpha + (4 * dt) // TS30, 128)
            if alpha == 128 then held = held + dt end
            draw(4096, alpha)
            if skipped or held > MAP_HOLD or (alpha == 128 and (sh.input_action("action", 1)
                    or sh.input_action("enter", 1) or sh.input_action("cancel", 1))) then
                sh.event_step_increment(0)
            end
        elseif step == 6 then  -- the sheet fades to black
            draw(4096, 128)
            sh.event_step_increment_after_fade(2, true, 0, 0, false)
        elseif step == 7 then
            set(shows[i])
            sh.paper_map_state(2, "OtherPlaces")
            if i < #shows and not skipped then
                -- the next sheet out of the same black: play is not shown between them
                i = i + 1
                open_sheet()
                event_jump(3)
            else
                for _, mark in ipairs(shows) do set(mark) end
                sh.event_step_increment(0)
            end
        elseif step == 8 then  -- back to play
            sh.event_step_increment_after_fade(2, false, 0, 0, false)
        else
            sh.player_freeze(false)
            return true
        end
        return false
    end
    sh.player.freeze(false)  -- an event starts only while the player is free
    if not sh.event.run(event) then
        for _, mark in ipairs(shows) do set(mark) end
        return
    end
    for _ = 1, 30 * 120 do
        wait_frames(1)
        if not sh.event.running() then break end
    end
    sh.player.freeze(true)
    quiet = 12
end

-- The objective on Cybil's paper map: a circle on each place she was sent to; a reached one gets a check mark drawn
-- over its circle (<mark>_done, the second half of the mark in menu/map_screen.json): it is a paper map, nothing on
-- it is ever rubbed out. A mark of UNTICKED gets its check only once its flag is set (the stash she may pass by keeps
-- a bare circle). A new one is shown on her map (in a scene); `before` is a mark of the way there shown first on the
-- same screen (the bridge's arrow before the station's circle).
local function tick_marks(except)
    local UNTICKED = { mark_stash = "evidence_taken", mark_hospital = "hospital_studied" }
    for _, other in ipairs(MARKS) do
        if other ~= except and is(other) and not is(other .. "_done")
            and (UNTICKED[other] == nil or is(UNTICKED[other])) then
            set(other .. "_done")
        end
    end
end
local function objective(mark, before)
    tick_marks(mark)
    local shows = {}
    if before and not is(before) then shows[#shows + 1] = before end
    if mark and not is(mark) then shows[#shows + 1] = mark end
    present_marks(shows)
end

-- Takes up one of STORY_ITEMS with the game's prompt (its pickup lies there only for the prompt, drawn by nobody:
-- the mod's world object shows the thing) and waits for the answer; true when she took it.
local function take(id)
    local it = STORY_ITEMS[id]
    if is(it.flag) then return true end
    sh.world.pickup_create { item = it.item, x = m(it.x), z = m(it.z), rot = 0, id = id, flag = it.flag,
                             message = key(it.message), count = 1, model = false }
    sh.player.freeze(false)  -- the prompt starts only while the player is free
    wait_frames(2)           -- a new pickup lies down on the ground on the next frame
    if not sh.world.pickup_take(id) then
        sh.world.pickup_remove(id)
        return false
    end
    for _ = 1, 60 do
        if sh.event.sys_state() ~= 0 then break end
        wait_frames(1)
    end
    while sh.event.sys_state() ~= 0 or sh.game.screen() ~= "InGame" do wait_frames(1) end
    wait_frames(2)
    sh.world.pickup_remove(id)  -- declined: it is offered again at the next look
    return is(it.flag)
end

-- Places that do something when Cybil gets there (walk = on arrival, look = the action button within reach).
local spots = {}  -- [map] = list of {x, z, r, look?, when(), run()}
local function spot(map, def)
    spots[map] = spots[map] or {}
    table.insert(spots[map], def)
end

-- A place that answers only while she faces it (`facing`: the heading she must look along, Q12 angle, 0 towards +z
-- and 1024 towards +x; `cone`: degrees either side), as the game's doors answer.
local function facing_within(heading, cone)
    local off = (sh.player.facing() - heading + 2048) % 4096 - 2048
    return math.abs(off) <= cone * 4096 / 360
end

-- A door as the game's door events take it: a map point (x, z in Q12), the direction its front faces (heading_q8, 256
-- a turn, 0 towards +z) and its half width (half_width_q4, 1/16 m). It answers while her facing ray, half a metre
-- from her, crosses that segment from the front: the game's facing-segment trigger (event shape 3), the same
-- integer test, so she has to stand at the door and face it.
local function door_faces(d)
    local px, _, pz = sh.player.pos()
    local heading = sh.player.facing()
    local ray_x, ray_z = sh.math.sin(heading) // 2, sh.math.cos(heading) // 2
    local angle = d.heading_q8 * 16
    local half_x = (-sh.math.cos(angle) * d.half_width_q4) // 16
    local half_z = (sh.math.sin(angle) * d.half_width_q4) // 16
    local ax, bx = d.x - px - half_x, d.x - px + half_x
    local az, bz = d.z - pz - half_z, d.z - pz + half_z
    local function overlaps(r, a, b) return math.max(r, 0) >= math.min(a, b) and math.min(r, 0) <= math.max(a, b) end
    if not overlaps(ray_x, ax, bx) or not overlaps(ray_z, az, bz) then return false end
    if ax * ray_z - ray_x * az > 0 or bx * ray_z - ray_x * bz < 0 then return false end
    local sx, sz = bx - ax, bz - az
    if sx * az - ax * sz < 0 then return false end
    return (ray_x - ax) * sz - sx * (ray_z - az) < 1
end

-- A thing to look at as the game's examine and pickup events take it (event shape 2): a point (x, z in Q12) within
-- `reach` (Q12, the game's 0.8 m by default) of a probe an eighth of a metre behind her, and she faces it to within
-- 30 degrees (the same integer test, its one-sided wrap of the turn included).
local function point_faces(p, reach)
    reach = reach or 3276
    local px, _, pz = sh.player.pos()
    local heading = sh.player.facing()
    local dx = p.x - (px - sh.math.sin(heading) // 8)
    local dz = p.z - (pz - sh.math.cos(heading) // 8)
    if math.abs(dx) > reach or math.abs(dz) > reach or dx * dx + dz * dz > reach * reach then return false end
    local turn = heading - sh.math.atan2(dx, dz)
    if turn >= 2048 then turn = turn - 4096 end
    return math.abs(turn) <= 341
end

-- A door of hers (spot with the action button and the door's trigger); the overlay marks its point.
local function door(map, d, def)
    def.door, def.look = d, true
    def.x, def.z, def.r = d.x / Q, d.z / Q, 0
    spot(map, def)
end

-- A message of the game's own (a key of text/<lang>/common.json or of the map) in its message box, the world
-- stopped, as the map's message events show it; the coroutine waits until it is closed.
local function game_message(key)
    if not sh.world.message(key) then return end
    for _ = 1, 60 do
        wait_frames(1)
        if sh.event.sys_state() ~= 0 then break end
    end
    while sh.event.sys_state() ~= 0 do wait_frames(1) end
end

-- The game's answer of a door (its MapEvent_DoorLocked, DoorUnlocked, DoorJammed): the sound at the door, a fifth of a
-- second with her held, then the message.
local function door_answer(d, sound, key)
    local _, py = sh.player.pos()
    sh.player.freeze(true)
    sh.sfx_3d_at(sound, d.x, py - m(1.0), d.z)
    wait_frames(6)
    sh.player.freeze(false)
    game_message(key)
end

-- Her refusal at a door or a way shown as the game shows "It's locked.": an event of the script (sh.event.run), the
-- world stopped (the frame's time held at 0, as the game's door message holds it while a monster lives), each page
-- closed with the button, play back after the last. `at_door` ({d, sound}) first plays the game's door sound at the
-- door and holds a fifth of a second, as MapEvent_DoorLocked does. Message keys, not line names: the game's own
-- (common.locked) and hers (key()) in one sequence. In a scene.
function refuse(keys, at_door)
    local started = false
    local function event()
        if not started then
            started = true
            sh.event_step_set(0, 0)
        end
        local step = sh.event_step_get(0)
        sh.delta_time_set(0)
        if step == 0 then
            sh.player_freeze(true)
            if at_door then
                local _, py = sh.player.pos()
                sh.sfx_3d_at(at_door[2], at_door[1].x, py - m(1.0), at_door[1].z)
            end
            sh.event_step_increment(0)
        elseif step == 1 then
            if at_door then sh.event_step_increment_delayed(819, false) else sh.event_step_increment(0) end
        elseif step - 1 <= #keys then
            sh.event_msg(false, keys[step - 1])
        else
            sh.player_freeze(false)
            return true
        end
        return false
    end
    sh.player.freeze(false)  -- an event starts only while the player is free
    if not sh.event.run(event) then
        for _, k in ipairs(keys) do game_message(k) end
        return
    end
    for _ = 1, 30 * 300 do
        wait_frames(1)
        if not sh.event.running() then break end
    end
    quiet = 12
end

sh.hooks.on("game.tick", function()
    if quiet > 0 then quiet = quiet - 1 return end
    if busy or not is("as_cybil") or sh.game.cutscene() then return end
    local list = spots[sh.map.name()]
    if not list then return end
    local pressed = sh.input_action("action", 1)
    for _, s in ipairs(list) do
        local inside
        if s.anywhere then
            inside = true
        elseif s.door then
            inside = door_faces(s.door)
        elseif s.point then
            inside = point_faces(s.point, s.reach)
        elseif s.box then  -- {x0, x1, z0, z1}: a box across a way, as the game's own walk-in boxes
            local px, _, pz = sh.player.pos()
            px, pz = px / Q, pz / Q
            inside = px >= s.box[1] and px <= s.box[2] and pz >= s.box[3] and pz <= s.box[4]
        else
            inside = distance_to(s.x, s.z) <= s.r
        end
        if (not s.look or pressed) and inside and (not s.when or s.when())
                and (not s.facing or facing_within(s.facing, s.cone or 45)) then
            scene(s.run)
            return
        end
    end
end, { id = "spots" })

for map, doors in pairs(OFF_ROUTE) do
    for _, at in ipairs(doors) do
        local d = { x = at[1], z = at[2], heading_q8 = at[3], half_width_q4 = at[4] }
        local run = function() refuse({ key(at.says) }) end
        if at.jammed then
            run = function() door_answer(d, "door_jammed", "common.lock_jammed") end
        end
        if at.before then
            local after = run
            run = function()
                if is(at.before[1]) then after() else refuse({ key(at.before[2]) }) end
            end
        end
        door(map, d, { label = "door off her route", run = run })
    end
end

for i, p in ipairs(SAVE_POINTS) do
    local number = SAVE_BASE + (p.as or i) - 1
    local run = function() sh.map_event_set(9, number, 0) end
    for k = 2, #p do
        local at = p[k]
        door(p[1], { x = at[1], z = at[2], heading_q8 = at[3], half_width_q4 = at[4] },
            { label = "save point " .. number, run = run })
    end
    if p.x then  -- a place of hers the game has no point for: looked at the game's way (point_faces)
        spot(p[1], { x = p.x, z = p.z, r = 0, look = true, label = "save point " .. number, run = run,
                     point = { x = m(p.x), z = m(p.z) }, reach = m(1.0) })
    end
end

-- Her weaker body: every hit costs her more than it would cost Harry, before the game's own scaling by difficulty
-- (Easy 0.75, Hard 1.5): 1.0 times on Easy, 1.35 on Normal, 1.75 on Hard.
local HURT = { easy = { 1, 1 }, normal = { 27, 20 }, hard = { 7, 4 } }
sh.hooks.on("player.damage", function(ev)
    if not is("as_cybil") then return end
    local f = HURT[sh.game.difficulty()]
    if f and ev.amount > 0 then ev.amount = ev.amount * f[1] // f[2] end
end, { id = "weaker_body" })

-- Her nightstick's swing sound: one of four whooshes, a new one at random for each swing. The weapon's rig names the
-- sound baton_whoosh; it is pointed at one of the files as a swing starts (the whoosh plays later in the swing).
local ATTACK_STATE = 25  -- Harry's upper body attacking (chara/Harry/combat.lua U_ATTACK)
local swinging = false
sh.hooks.on("game.tick", function()
    local attacking = sh.entity.harry("upper_body") == ATTACK_STATE and
        sh.entity.harry("weapon_attack") == sh.entity.weapon_number(NIGHTSTICK)
    if attacking and not swinging then
        local n = math.random(4)
        sh.sound.swap("baton_whoosh", "sounds/cybil_story/baton_whoosh_" .. n .. ".opus",
            { volume = 0.8, loop = false })
        sh.log("cybil_story: nightstick swing, whoosh " .. n)
    end
    swinging = attacking
end, { id = "baton_whoosh" })

-- The rules of her route: her own weapons only, Harry's own scenes and pickups left out.
sh.hooks.on("item.pickup", function(ev)
    if is("as_cybil") and WEAPONS[ev.item] then
        ev:cancel()
        scene(function() refuse({ key("weapon_refuse") }) end)
    end
end, { id = "only_the_handgun" })

sh.hooks.on("item.given", function(ev)
    if is("as_cybil") and WEAPONS[ev.item] then ev:cancel() end
end, { id = "only_the_handgun_given" })

local BLOCKED = {}
for map, names in pairs(GAME_EXAMINES) do
    for _, name in ipairs(names) do BLOCKED[map .. "/" .. name] = true end
end

sh.hooks.on("map.event", function(ev)
    if not is("as_cybil") then return end
    local instead = HARRY_ONLY[ev.handler]
    if instead == nil then return end
    ev:cancel()
    if type(instead) == "function" then
        scene(instead, true)
    elseif instead == "weapon_refuse" then  -- a pickup she declines answers as the game's messages do, paused
        scene(function() refuse({ key(instead) }) end)
    elseif instead then
        scene(function() lines(instead) end)
    end
end, { id = "harrys_scenes", priority = 10 })

sh.hooks.on("map.event", function(ev)
    if is("as_cybil") and BLOCKED[tostring(ev.map) .. "/" .. tostring(ev.handler)] and HARRY_ONLY[ev.handler] == nil then
        ev:cancel()
    end
end, { id = "her_world_examines", priority = 5 })

-- Whose game it is, for the map patches (maps/*/map.json): the game's events that are shut on Cybil's route require
-- harrys_game, and the café door cafe_door_open. A save of Harry's loaded with the mod on keeps every door, save
-- point and note of the game; in her story the flag is clear and they stay shut.
-- The police station's way out (maps/map2_s04/map.json, the door to the street): hers only with the bolt cutters
-- from the second hall in her inventory (a save of hers from before the cutters, with the drain key, may go too);
-- once past the station it stays open. Checked on every map load and every tick in the station.
function station_door()
    local function has(item)  -- before the mod's items are registered the lookup raises
        local ok, n = pcall(sh.item.count, item)
        return ok and n > 0
    end
    local open = not hers() or reached("saw_harry") or has("BoltCutters") or has("StormDrainKey")
    if is("station_door_open") ~= open then set("station_door_open", open) end
end
-- Green Lion Antiques' door to the street (maps/map4_s01/map.json, event 0): hers once she has followed Harry as far
-- as the altar room.
function shop_door()
    local open = not hers() or reached("wall")
    if is("shop_door_open") ~= open then set("shop_door_open", open) end
end
-- Night over Central after the siren in Green Lion (central_night): the streets' dark environment presets of the
-- game (6 with the flashlight off, 3 with it on, as Old Silent Hill's night). Set once after each map load and each
-- change of room (where the map's own code may put the day back), never every tick: the presets themselves follow
-- the flashlight, which stays the player's to switch (the night does not switch it on).
night_set = false
function central_night()
    if night_set then return end
    night_set = true
    sh.world.effects_update(6, 3)
end
sh.hooks.on("map.load", function() night_set = false end, { id = "night_reset_load" })
sh.hooks.on("map.room_enter", function() night_set = false end, { id = "night_reset_room" })
sh.hooks.on("game.tick", function()
    if not is("as_cybil") then return end
    local map = sh.map.name()
    if map == "map2_s04" then station_door()
    elseif map == "map4_s01" then shop_door()
    elseif map == "map2_s02" and is("central_night") then central_night() end
end, { id = "station_door" })

local function whose_game()
    -- a save loaded on the map it was made on comes without a map change: the look follows the flags here too
    -- Before she is the player the look is hers only for her prologue in the street, in her story.
    if not is("as_cybil") then
        look(hers() and not is("M0S01_CafeCutsceneDone") and not is("prologue_seen") and sh.map.name() == "map2_s00")
    end
    local harrys = not hers()
    if is("harrys_game") ~= harrys then set("harrys_game", harrys) end
    -- The two gunshots near the hospital (the game's map2_s02 update, Kaufmann's) are Harry's: in her story they
    -- count as heard, so they never play.
    if not harrys and not is("M2S02_KaufmannShotsHeard") then set("M2S02_KaufmannShotsHeard") end
    -- The game shows Harry's thought about his notes at the first save point used and remembers it in this flag; in
    -- her story it counts as shown, so her save points open the save screen at once.
    if not harrys and not is("SeenSaveScreen") then set("SeenSaveScreen") end
    -- Harry's arrival in the Resort turned Otherworld (map6_s00 event 4: after the game's scene there it moves him to
    -- point 2, by the amusement park) is not hers: she comes off the boat onto the pier. Her kit marks it done at her
    -- new game; a save of hers from before it did may lack it, and the warp took her from the boat's door.
    if not harrys and not is("M6S00_AfterOtherworldWarpDone") then set("M6S00_AfterOtherworldWarpDone") end
    local cafe = harrys or is("radio_taken")
    if is("cafe_door_open") ~= cafe then set("cafe_door_open", cafe) end
    local boat = harrys or is("harry_gone_c4")
    if is("boat_exit_open") ~= boat then set("boat_exit_open", boat) end
    -- Old Silent Hill's door from the yard back into the house of Harry's passage (event 70): the game's own way in
    -- his game (after the darkness), shut for her
    local house = harrys and is("M2S00_DarknessFell")
    if is("house_back_open") ~= house then set("house_back_open", house) end
    station_door()
    shop_door()
    -- the night of her prologue ends in the café; a save never holds it
    if not harrys and is("night") and is("M0S01_CafeCutsceneDone") then
        set("night", false)
        set("M2S00_DarknessFell", false)
    end
end
sh.hooks.on("game.tick", whose_game, { id = "whose_game" })

-- Her own world: the game's enemies and pickups gone, hers placed.
local NO_GROUND = 8 * Q  -- the height sh.world.walkable gives where there is no ground
local mine = {}     -- slot -> kill flag of her monster ("scene": an actor of one of her scenes)
local casting = false  -- a scene places its actors: the game's own enemies are not taken out of her world
local out = {}      -- slot -> her monster out in the world now (its entry of pending)
local pending = {}  -- her monsters not out yet

-- Her pickup i of PICKUPS on the loaded map.
function pickup_place(i)
    local p = PICKUPS[i]
    return sh.world.pickup_create { item = p[2], x = m(p[3]), y = p[5] and m(p[5]) or nil, z = m(p[4]),
                                    rot = p.rot or 0, id = "pickup_" .. i, flag = "pickup_" .. i, model = p.model,
                                    message = p.message, count = p.count }
end

local function populate(map)
    for _, flag in ipairs(GAME_PICKUPS) do
        if not is(flag) then set(flag) end
    end
    mine = {}
    out = {}
    pending = {}
    for i, mon in ipairs(MONSTERS[map] or {}) do
        local flag = "killed_" .. map .. "_" .. i
        if not is(flag) then pending[#pending + 1] = { flag = flag, mon = mon, rot = (i * 1024) % 4096 } end
    end
    for i, p in ipairs(PICKUPS) do
        if p[1] == map then pickup_place(i) end
    end
end

local LEVEL = { easy = 1, normal = 2, hard = 3 }  -- MONSTERS' "from"

local function mark_waiting(p)
    sh.world.mark(p.flag, { x = p.mon[2], z = p.mon[3], r = 22, label = p.mon[1] .. " (comes within 22 m)",
                            kind = "monster" })
end

sh.hooks.on("game.tick", function()
    if not is("as_cybil") or sh.game.cutscene() then return end
    -- A monster of hers the game let go (she went too far from it, the game frees a monster 40 m away) is not dead:
    -- it waits at its place again.
    for slot, p in pairs(out) do
        if p.mon.leash and sh.entity.exists(slot) == 1 and sh.entity.chara(slot) == sh.chara_id(p.mon[1])
                and not is(p.flag) then
            local x, _, z = sh.entity.position(slot)
            if distance_to(x / Q, z / Q) > p.mon.leash then sh.entity.remove(slot) end
        end
        if sh.entity.exists(slot) ~= 1 or sh.entity.chara(slot) ~= sh.chara_id(p.mon[1]) then
            out[slot] = nil
            if mine[slot] == p.flag then mine[slot] = nil end
            if not is(p.flag) then
                pending[#pending + 1] = p
                mark_waiting(p)
            end
        end
    end
    for i = #pending, 1, -1 do
        local p = pending[i]
        -- the difficulty is asked when she comes near (a map can load before the game knows it); one that waits for a
        -- flag comes once the scene that set it is over (the pickup prompt sets its flag before it is answered)
        if distance_to(p.mon[2], p.mon[3]) < 22 and (not p.mon.after or (is(p.mon.after) and not busy))
                and (LEVEL[sh.game.difficulty()] or 3) >= (LEVEL[p.mon.from] or 1) then
            -- a place with nothing under it is a mistake in MONSTERS: say so in the log
            local x, z = m(p.mon[2]), m(p.mon[3])
            local _, ground = sh.world.walkable(x, z)
            if not ground or ground >= NO_GROUND then
                sh.log(1, "cybil_story: " .. p.flag .. " stands over nothing (no ground at its place)")
            end
            local slot = sh.entity.spawn { chara = p.mon[1], x = x, z = z, rot = p.rot, ai = "full", state = p.mon.state }
            if slot then
                mine[slot] = p.flag
                out[slot] = p
            end
            sh.world.unmark(p.flag)
            table.remove(pending, i)
        end
    end
end, { id = "her_world_monsters" })

sh.hooks.on("entity.spawn", function(ev)
    if not is("as_cybil") or casting or mine[ev.slot] or not GAME_ENEMIES[ev.chara] then return end
    -- a body the game puts back where it fell (the persistent_remains setting) has no health and does nothing: it
    -- stays (taken out, it would be put back at once, again and again)
    if sh.entity.health(ev.slot) < 0 then return end
    if MONSTERS[sh.map.name()] ~= nil or GAME_EXAMINES[sh.map.name()] ~= nil then
        sh.entity.remove(ev.slot)
    end
end, { id = "her_world_enemies" })

sh.hooks.on("entity.death", function(ev)
    local flag = mine[ev.slot]
    if flag and flag ~= "scene" then set(flag) end
end, { id = "her_world_kills" })

-- Her walkie-talkie. The radio's own noise is hers to make: while she is the player the game's static stays silent
-- (the hook radio.static, cancelled) and this plays the mod's loop instead. Every tick: the nearest living monster of
-- hers gives the level it should have, 0 at WALKIE.range and beyond, rising evenly to 1 at WALKIE.full; the level
-- heard moves towards it no faster than the fades allow, so it comes in softly when a monster appears and dies away
-- softly when it is killed, goes out of reach or she switches the walkie off. sh.sound.fade moves the mix there
-- within the tick, so there is no step in the sound.
local walkie = { level = 0, playing = false }
local TICK = 1 / 30
local crackle = {}  -- slots of a scene's actors it hears as well, while they live (the dog and the grey child)

function walkie_reset()  -- a map load stops every sound
    if walkie.playing then sh.sound.stop(WALKIE.sound) end
    walkie.level, walkie.playing = 0, false
end

local function walkie_wanted()
    if not is("as_cybil") or sh.item.count("WalkieTalkie") == 0 then return 0 end
    if sh.savegame_get("item_toggle_flags") & RADIO_ON == 0 or (sh.game.cutscene() and #crackle == 0) then return 0 end
    local nearest = nil
    local px, _, pz = sh.player.pos()
    local function hear(slot)
        if sh.entity.exists(slot) == 1 and sh.entity.health(slot) > 0 then
            local x, _, z = sh.entity.position(slot)
            local d = math.sqrt((x - px) ^ 2 + (z - pz) ^ 2) / Q
            if not nearest or d < nearest then nearest = d end
        end
    end
    for slot, p in pairs(out) do
        if not is(p.flag) then hear(slot) end
    end
    for _, slot in ipairs(crackle) do hear(slot) end
    if not nearest or nearest >= WALKIE.range then return 0 end
    return math.min(1, (WALKIE.range - nearest) / (WALKIE.range - WALKIE.full))
end

sh.hooks.on("game.tick", function()
    local want = walkie_wanted()
    local level = walkie.level
    -- the time this tick stands for (the hook runs once a frame of the game, whatever the frame rate)
    local dt = math.min(sh.delta_time_get() / Q, 0.1)
    if dt <= 0 then dt = TICK end
    if want > level then
        level = math.min(want, level + dt / WALKIE.fade_in)
    elseif want < level then
        level = math.max(want, level - dt / WALKIE.fade_out)
    end
    if level > 0 and not walkie.playing then
        sh.sound.fade(WALKIE.sound, 0)    -- its next play starts silent
        sh.sound.play(WALKIE.sound, 0, 0)
        walkie.playing = true
    end
    if walkie.playing then
        if level > 0 then
            sh.sound.fade(WALKIE.sound, level, dt)
        else
            sh.sound.stop(WALKIE.sound)
            walkie.playing = false
        end
    end
    walkie.level = level
end, { id = "walkie" })

sh.hooks.on("radio.static", function(ev)
    if is("as_cybil") then ev:cancel() end
end, { id = "walkie_instead_of_the_radio" })

-- =================================================================================================================
-- THE SCENES
-- =================================================================================================================

local CAFE_DOOR = { x = 22.2, z = 56.5 }       -- map2_s00, the café's door from the street
local BIKE = { x = -14.42, z = 201.55 }        -- map2_s00, north on Bachman Road, beside Harry's wrecked jeep
local ROAD_END = { x = 4.34, z = -26.5 }       -- map2_s00, where Bachman Road ends in nothing
local NOTE = { x = 0.0142, z = -18.304 }       -- map2_s00, the work order lying at the drop on Bachman Road
-- map2_s00, the service gate off Ellroy Street: a door at the top of three steps, its front to the east (the yard with
-- the mailbox), as wide as the 1.5 m landing; a door point of the game's kind (door_faces)
local GATE = { x = m(98.1), z = m(-35.0), heading_q8 = 64, half_width_q4 = 12 }
local GATE_SOUND = "door_open_0"  -- the game's door sound of the town's houses (config/door_sounds.json set 1)
local PATROL_CAR = { x = 185.29, z = 116.25 }  -- map2_s00, the empty patrol car at the east end of Finney Street: its near end
local PATROL_CAR_BODY = { x = 187.6, z = 116.7 }  -- the middle of the car

-- The spare pistol from her bike's saddlebag (bike_scene): a full magazine of 15 (the count of a gun is the rounds in
-- it), taken in hand as the inventory's Equip takes it (the game's equip: the gun's rounds and her rounds carried
-- counted for the gun). Her rounds stay in the inventory. The equip waits for play (not inside a scene's event).
local equip_pending, equip_wait = false, 0
local function her_pistol()
    if sh.item.count(PISTOL) == 0 then sh.item.give(PISTOL, 15) end
    set("pistol_taken")
    equip_pending = true
end

sh.hooks.on("game.tick", function()
    if not equip_pending then return end
    local handgun = sh.entity.weapon_number(PISTOL)
    if sh.item.count(PISTOL) == 0 or sh.entity.harry("weapon_attack") == handgun then
        equip_pending = false
    elseif sh.game.screen() == "InGame" and sh.event.sys_state() == 0 and not sh.game.cutscene() then
        equip_wait = equip_wait - 1
        if equip_wait <= 0 then
            equip_wait = 15
            sh.console.exec("equip " .. PISTOL)
        end
    end
end, { id = "her_pistol_in_hand" })

local function give_her_kit()
    -- A police officer on duty: the area maps of her route, a flashlight and her nightstick. No gun: she gave her
    -- service pistol to Harry in the café (the game's scene hands him the gun); her spare and her walkie-talkie are on
    -- her bike.
    -- (not the sewers': Harry took that map off the wall, chapter 3)
    for _, page in ipairs({ "OldTown", "FogCentralTown", "AltCentralTown", "ResortTown" }) do
        sh.paper_map_grant(page)
    end
    if sh.item.count("Flashlight") == 0 then sh.item.give("Flashlight") end
    if sh.item.count(NIGHTSTICK) == 0 then sh.item.give(NIGHTSTICK) end
    -- a save of hers from before her own pistol: the game's handgun she carried becomes it, with its rounds
    local old = sh.item.count("Handgun")
    if old > 0 and is("pistol_taken") and sh.item.count(PISTOL) == 0 then sh.item.give(PISTOL, old) end
    -- removed with their slots, so no empty entry stays in her inventory
    if sh.item.count("PocketRadio") > 0 then sh.player.item_remove("PocketRadio", sh.item.count("PocketRadio")) end
    sh.player.flashlight(true)
    -- no radio before her bike: the pocket radio's switch is off until she has her walkie-talkie
    if not is("radio_taken") and sh.item.count("WalkieTalkie") == 0 then
        sh.savegame_set("item_toggle_flags", sh.savegame_get("item_toggle_flags") & ~1)
    end
    for weapon in pairs(WEAPONS) do
        local n = sh.item.count(weapon)
        if n > 0 then sh.player.item_remove(weapon, n) end
    end
    -- Harry's own pickups and scenes on her way are taken as done, so they stay out of her story.
    -- The café is left as Harry left it: his things taken, the Air Screamer dead, so it is empty when she comes back.
    for _, flag in ipairs({ "M2S00_PickupMap", "M5S00_PickupMap", "M5S01_PickupMap",
                            "M6S03_PickupMap", "M0S01_PickupPocketRadio", "M6S00_OtherworldSpreadsCutsceneDone",
                            "M6S00_AfterOtherworldWarpDone",
                            "M0S01_CafeCutsceneStarted", "M0S01_PickupKitchenKnife", "M0S01_PickupFlashlight",
                            "M0S01_PickupMap",
                            "M0S01_PickedUpKnifeAndMap", "M0S01_HealthDrink0", "M0S01_HealthDrink1",
                            "M0S01_AirScreamerIntroCutsceneStarted", "M0S01_AirScreamerFightStarted",
                            "M0S01_AirScreamerDied", "M0S01_AirScreamerDeathPlayed" }) do
        set(flag)
    end
end

sh.hooks.on("game.new_game", function()
    -- The game's own new game is Harry's: his doors and events are open from its first map on.
    if not hers() then
        set("harrys_game")
        return
    end
    -- The alley and its movie are Harry's: her story starts in the street (mod.json "start_map"), with her prologue,
    -- and the café scene needs no movie first.
    set("M0S01_FmvStarted")
end, { id = "new_game" })
-- A save of her story from before the mod declared it (mod.json "stories") has no story of its own but the flag
-- new_story, which her new game used to set: it is her story again, and the next save keeps it as such.
sh.hooks.on("game.load", function()
    if sh.story.active() == nil and is("new_story") then sh.story.set(STORY) end
end, { id = "old_story_save" })

-- The café scene's end is maps/map0_s01/events.lua's: when Cybil has gone out of the door it sets as_cybil and
-- loads the street; chapter_1 below takes over there.

-- A way that is shut for her: she stops, turns round, walks back to (x, z) by the game's scripted walk (an event of
-- the script, as the prologue's walk is an event of the map) and says where she has to go now. Every such place of
-- her route uses it; `said` is the line she says, the one of her current goal when it is nil. In a scene.
local TURN_STEP = 96  -- Q12 angle a tick: half a turn in about two thirds of a second
local function turn_line()
    if reached("c4_done") then return "c4_way_back" end
    if reached("c2_done") then return "turn_lake" end
    if reached("saw_harry") then return "turn_shop" end
    -- past the station: the hospital of the memo pad while its trash can is not seen, else this part of town, where
    -- Harry is met
    if reached("case") and is("mark_hospital") and not is("hospital_studied") then
        return "turn_hospital_1", "turn_hospital_2"
    end
    if reached("case") then return "turn_search_1", "turn_search_2" end
    return "turn_station"
end
function turn_back(x, z, said)
    local px, _, pz = sh.player.pos()
    local heading = math.floor(math.atan(m(x) - px, m(z) - pz) / (2 * math.pi) * 4096) % 4096
    local started, ticks = false, 0
    sh.player.freeze(false)  -- an event starts only while the player is free
    local ok = sh.event.run(function()
        if not started then
            started = true
            sh.event_step_set(0, 0)
            sh.player_freeze(true)
        end
        local step = sh.event_step_get(0)
        ticks = ticks + 1
        if ticks > 30 * 8 then step = 3 end  -- never left waiting: a walk that cannot be made ends where she is
        if step == 0 then
            sh.event_wait_player_stop()
        elseif step == 1 then
            local turn = (heading - sh.player.facing() + 2048) % 4096 - 2048
            if math.abs(turn) <= TURN_STEP then
                sh.entity.set_rotation(0, 0, heading, 0)
                sh.event_waypoint_set(true, 0, 0, heading, m(x), m(z))
                sh.event_step_increment(0)
            else
                sh.entity.set_rotation(0, 0, (sh.player.facing() + (turn > 0 and TURN_STEP or -TURN_STEP)) % 4096, 0)
            end
        elseif step == 2 then
            sh.event_waypoint_player("walk_forward", 1, false)  -- the next step when she is there
        else
            sh.player_freeze(false)
            return true
        end
        return false
    end)
    if ok then
        for _ = 1, 30 * 20 do
            wait_frames(1)
            if not sh.event.running() then break end
        end
    else
        player_at(x, z, heading)
    end
    if said then lines(said) else lines(turn_line()) end
end

-- The bridge back to Old Silent Hill (map2_s02) is shut for her: the game's way over it (event 14, the box round
-- point 24 at x -212) needs harrys_game in maps/map2_s02/map.json, and this line east of it turns her back. The line
-- runs through the two points across the road and on past both pavements (the ground ends there).
local BRIDGE = { map = "map2_s02", ax = -208.22852, az = -10.488, bx = -208.8262, bz = 10.258, margin = 4.0,
                 back = 3.0 }
do
    local dx, dz = BRIDGE.bx - BRIDGE.ax, BRIDGE.bz - BRIDGE.az
    local length = math.sqrt(dx * dx + dz * dz)
    BRIDGE.ux, BRIDGE.uz, BRIDGE.length = dx / length, dz / length, length
    BRIDGE.nx, BRIDGE.nz = BRIDGE.uz, -BRIDGE.ux  -- across the line, towards the town (east)
end
-- Where she is against the line: along it from its first point, and across it (negative: on the bridge's side).
local function bridge_side()
    local px, _, pz = sh.player.pos()
    local rx, rz = px / Q - BRIDGE.ax, pz / Q - BRIDGE.az
    return rx * BRIDGE.ux + rz * BRIDGE.uz, rx * BRIDGE.nx + rz * BRIDGE.nz
end
local function bridge_point(along, across)
    return BRIDGE.ax + BRIDGE.ux * along + BRIDGE.nx * across, BRIDGE.az + BRIDGE.uz * along + BRIDGE.nz * across
end
sh.hooks.on("game.tick", function()
    if not is("as_cybil") or sh.map.name() ~= BRIDGE.map or sh.game.cutscene() then return end
    local along, across = bridge_side()
    if along < -BRIDGE.margin or along > BRIDGE.length + BRIDGE.margin or across > 0.3 or across < -30 then return end
    -- while something else runs she is only held at the line; the turn comes when she is free
    if across < 0 then
        local x, z = bridge_point(along, 0)
        local _, py = sh.player.pos()
        sh.player.set_pos(m(x), py, m(z))
    end
    if not busy and quiet == 0 then
        scene(function() turn_back(bridge_point(along, BRIDGE.back)) end)
    end
end, { id = "bridge_shut" })

-- Before her walkie-talkie she has one way: up Bachman Road from the café to her bike. Each line runs across a way off
-- it (metres, from a to b, across the whole width of the street with its pavements, measured with the ground of the
-- map); stepping over one turns her back with her line. The side of WAY_INSIDE is hers. Gone once she has the walkie.
local WAY_INSIDE = { x = 10.0, z = 90.0 }  -- map2_s00, on Bachman Road north of the café
local WAY_SHUT = {
    { -16.0, 44.0, 32.0, 44.0 },     -- Bachman Road south of the café, towards Matheson Street
    { -16.0, 104.0, -16.0, 142.0 },  -- Finney Street to the west
    { 41.0, 104.0, 41.0, 142.0 },    -- Finney Street to the east
    { -6.0, 221.0, 16.0, 221.0 },    -- the narrow way north past the jeep
}
local WAY_BACK = 3.0  -- metres: where she walks back to, inside the line
for _, w in ipairs(WAY_SHUT) do
    local dx, dz = w[3] - w[1], w[4] - w[2]
    local length = math.sqrt(dx * dx + dz * dz)
    w.ux, w.uz, w.length = dx / length, dz / length, length
    w.nx, w.nz = w.uz, -w.ux
    if (WAY_INSIDE.x - w[1]) * w.nx + (WAY_INSIDE.z - w[2]) * w.nz < 0 then w.nx, w.nz = -w.nx, -w.nz end
end
sh.hooks.on("game.tick", function()
    if not is("as_cybil") or is("radio_taken") or not reached("intro") or sh.map.name() ~= "map2_s00"
            or sh.game.cutscene() then
        return
    end
    local px, _, pz = sh.player.pos()
    for _, w in ipairs(WAY_SHUT) do
        local rx, rz = px / Q - w[1], pz / Q - w[2]
        local along, across = rx * w.ux + rz * w.uz, rx * w.nx + rz * w.nz
        if along >= -1 and along <= w.length + 1 and across < 0 and across > -6 then
            -- while something else runs she is only held at the line; the turn comes when she is free
            local _, py = sh.player.pos()
            sh.player.set_pos(m(w[1] + w.ux * along), py, m(w[2] + w.uz * along))
            if not busy and quiet == 0 then
                local bx, bz = w[1] + w.ux * along + w.nx * WAY_BACK, w[2] + w.uz * along + w.nz * WAY_BACK
                scene(function() turn_back(bx, bz, "c1_turn_bike") end)
            end
            return
        end
    end
end, { id = "way_to_the_bike" })

-- ---------------------------------------------------------------------------------------------------------------
-- Chapter 1: Old Silent Hill. The bike and her walkie-talkie, the road gone, the work order, the gate key.

-- The café door (event 40 needs cafe_door_open in maps/map2_s00/map.json: hers once she has her walkie-talkie): before
-- the bike she will not go back in; after it she may, once with a line at the door. The door answers only while she
-- faces it from the street (east, +x): the door's own point and the game's door trigger (door_faces).
door("map2_s00", { x = 90931, z = 231424, heading_q8 = 192, half_width_q4 = 8 }, { label = "café door",  -- point 1
    when = function() return not is("radio_taken") end,
    run = function() refuse({ key("c1_cafe_door") }) end })
-- after the bike, once: as she comes up the pavement to the door (a box of the pavement in front of it)
spot("map2_s00", { x = CAFE_DOOR.x, z = CAFE_DOOR.z, r = 0, box = { 19.2, 22.2, 54.5, 58.5 }, label = "café door, after the bike",
    when = function() return is("radio_taken") and not is("cafe_door_line") end,
    run = function()
        set("cafe_door_line")
        lines("c1_cafe_door_2")
    end })

-- Her bike and her walkie-talkie, a small scene as she comes up to the bike: an event of the script (sh.event.run), so
-- the world stands still and the skip button ends it, as the radio call at the station. The cinematic bars come in,
-- a wide shot from down the road holds her, the fallen bike and Harry's jeep beyond it, moving slowly closer; she
-- kneels by the bike (the pickup crouch, held) for her lines; a close shot from across the bike, the walkie on its
-- pannier in front, her face behind it, for her line about the walkie and the game's prompt (an event's own pickup
-- step, as the game's crouching pickups: the item's model and Yes or No). It is hers: on No she says so and the prompt
-- comes again. Then the spare pistol in the saddlebag (her service pistol is Harry's now) with the same prompt and the
-- same loop: unarmed she will not go on. Taken, the pistol is in her hand with a full magazine (her_pistol). She
-- stands up (a nearer shot from down the road) for her last lines, the bars go and the play camera comes back; her
-- map follows. The skip button ends it with both taken. She kneels at BIKE_KNEEL, facing the walkie (shots: metres,
-- y down).
local BARS_IN, BARS_OUT = 18, 22  -- sh.cutscene_border: the bars fade in (with the view's slight zoom), fade out
local BIKE_KNEEL = { x = -13.34, z = 200.56 }
-- The saddlebag shot: the camera at her left, the side away from the bike, a little ahead of her, looking at her
-- hands over the bag.
local BAG_CAM = { x = -14.37, z = 199.34 }
local BAG_LOOK = { x = -13.45, z = 200.62 }
local WALKIE_AT = { x = STORY_ITEMS.radio.x, z = STORY_ITEMS.radio.z }
-- Steps of the scene: the walkie's prompt and its answers, the pistol's, her standing up (the skip button jumps there)
-- and the bars going.
local BIKE_ASK, BIKE_TAKE, BIKE_NO = 9, 10, 11
local GUN_ASK, GUN_TAKE, GUN_NO = 16, 17, 18
local BIKE_UP, BIKE_OUTRO = 20, 23

local function bike_scene()
    local x, z = BIKE_KNEEL.x, BIKE_KNEEL.z
    local facing = math.floor(math.atan(WALKIE_AT.x - x, WALKIE_AT.z - z) / (2 * math.pi) * 4096) % 4096
    local item = STORY_ITEMS.radio.item
    local started, shot, shot_time, knelt, skipped, checked = false, nil, 0, false, false, false
    local asked = 31  -- ticks since a prompt of the scene was open
    local function cam(cx, cy, cz, lx, ly, lz)
        sh.camera_pos(cx, cy, cz, 0, 0, 0, 0, 0, 0, 0, true)
        sh.camera_look(lx, ly, lz, 0, 0, 0, 0, 0, 0, 0, true)
    end
    -- k runs from 0 to 1 over the first seconds of the shot
    local function wide_shot(k)  -- from down the road: she, the bike and the jeep, closing in
        cam(-10.0 - 1.6 * k, -1.7 + 0.2 * k, 196.6 + 1.0 * k, -13.6 - 0.1 * k, -0.8 + 0.1 * k, 201.0)
    end
    local function close_shot(k)  -- from across the bike: the walkie on the pannier, her face behind it
        cam(-14.65 + 0.15 * k, -1.4 + 0.05 * k, 199.45 + 0.15 * k, -13.6, -0.55, 200.7)
    end
    local function bag_shot(k)  -- from her left, low: her hands in the saddlebag, the pistol, her face over it
        cam(BAG_CAM.x + 0.1 * k, -1.2 - 0.05 * k, BAG_CAM.z + 0.05 * k, BAG_LOOK.x, -0.72, BAG_LOOK.z)
    end
    local function standing_shot(k)  -- from down the road again, nearer: she stands up beside the bike
        cam(-11.2 - 0.2 * k, -1.6, 198.2 + 0.2 * k, -13.4, -1.0, 200.6)
    end
    local function taken()
        if not is("radio_taken") then
            if sh.item.count(item) == 0 then sh.item.give(item) end
            set("radio_taken")
        end
        if not is("pistol_taken") then her_pistol() end
    end
    local function event()
        if not started then
            started = true
            sh.event_step_set(0, 0)
        end
        local step = sh.event_step_get(0)
        -- A prompt's answer must not count as the skip button: where one key is both (cancel answers No, and on some
        -- layouts it skips too) the press that said No would end the scene with both things taken. So the skip
        -- button does nothing while a prompt is open, nor in the second after it, and her No line is not skippable.
        if step == BIKE_ASK or step == GUN_ASK then asked = 0 else asked = asked + 1 end
        if asked > 30 and sh.input_action("skip", 1) and ((step >= 1 and step < BIKE_ASK)
                or (step > BIKE_TAKE + 2 and step < GUN_ASK)
                or (step > BIKE_UP and step < BIKE_OUTRO)) then
            skipped = true
            cybil_anim.stop(0.2)
            taken()
            step = knelt and BIKE_UP or BIKE_OUTRO
            event_jump(step)
        end
        shot_time = shot_time + sh.delta_time_get() / Q
        if shot and step < BIKE_OUTRO then shot(math.min(1, shot_time / 7)) end
        if step == 0 then
            sh.player_freeze(true)
            local _, py = sh.player.pos()
            sh.player.set_pos(m(x), py, m(z))
            sh.entity.set_rotation(0, 0, facing, 0)
            sh.cutscene_border(BARS_IN)
            sh.event_inv_item_cmd(0, item, 0, false)  -- the prompt's model, read meanwhile
            shot, shot_time = wide_shot, 0
            shot(0)
            sh.event_step_increment(0)
        elseif step == 1 then  -- the bars come in
            sh.event_wait_timer(4096, false)
        elseif step == 2 then  -- she kneels by the bike and stays down
            sh.event_chara_anim(0, 0, "pickup_crouch", false)
            knelt = true
            sh.event_step_increment(0)
        elseif step == 3 then
            sh.event_msg(false, key("c1_bike_1"), 0, 0, 0, false)
        elseif step == 4 then
            sh.event_msg(false, key("c1_bike_2"), 0, 0, 0, false)
        elseif step == 5 then
            sh.event_msg(false, key("c1_bike_jeep"), 0, 0, 0, false)
        elseif step == 6 then  -- the close shot: the walkie
            shot, shot_time = close_shot, 0
            shot(0)
            sh.event_step_increment(0)
        elseif step == 7 then
            sh.event_msg(false, key("c1_radio_1"), 0, 0, 0, false)
        elseif step == 8 then
            sh.event_inv_item_cmd(1, item, 0, false)  -- once the model is there
        elseif step == BIKE_ASK then  -- the prompt: Yes to BIKE_TAKE, No to BIKE_NO
            if sh.pickup_animate(item) then
                sh.event_msg(true, key(STORY_ITEMS.radio.message), BIKE_TAKE, BIKE_NO, 0, false)
            end
        elseif step == BIKE_TAKE then
            sh.event_inv_item_cmd(3, item, 1, false)
            set("radio_taken")
            event_jump(BIKE_TAKE + 3)
        elseif step == BIKE_NO then  -- it is hers: the prompt comes again
            sh.event_msg(false, key("c1_radio_again"), 0, 0, 0, false)
        elseif step == BIKE_NO + 1 then
            event_jump(BIKE_ASK)
        elseif step == BIKE_TAKE + 3 then  -- the spare pistol in the saddlebag: she rummages in it, hands empty
            sh.event_inv_item_cmd(0, PISTOL, 0, false)  -- the prompt's model, read meanwhile
            shot, shot_time = bag_shot, 0
            shot(0)
            cybil_anim.play("saddlebag")
            sh.event_step_increment(0)
        elseif step == BIKE_TAKE + 4 then
            sh.event_msg(false, key("c1_pistol_1"), 0, 0, 0, false)
        elseif step == BIKE_TAKE + 5 then
            sh.event_inv_item_cmd(1, PISTOL, 0, false)
        elseif step == GUN_ASK then  -- the prompt once her hand has found it: Yes to GUN_TAKE, No to GUN_NO
            if not cybil_anim.playing() and sh.pickup_animate(PISTOL) then
                sh.event_msg(true, key("c1_pistol_take"), GUN_TAKE, GUN_NO, 0, false)
            end
        elseif step == GUN_TAKE then  -- a full magazine of 15 (a gun's count is the rounds in it), in her hand
            if not checked then  -- she takes it out, pulls the slide and looks it over (in her hand from then on)
                checked = true
                sh.event_inv_item_cmd(3, PISTOL, 15, false)
                her_pistol()
                cybil_anim.play("pistol_check", { blend_in = 0.2 })
                event_jump(GUN_TAKE)
            elseif not cybil_anim.playing() then
                event_jump(BIKE_UP)
            end
        elseif step == GUN_NO then  -- into the fog with the nightstick only: no; the prompt comes again
            sh.event_msg(false, key("c1_pistol_again"), 0, 0, 0, false)
        elseif step == GUN_NO + 1 then
            event_jump(GUN_ASK)
        elseif step == BIKE_UP then
            if shot ~= standing_shot then
                shot, shot_time = standing_shot, 0
                shot(0)
            end
            sh.chara_anim_play_to_end(0, "pickup_stand_up")
        elseif step == BIKE_UP + 1 then
            if skipped then event_jump(BIKE_OUTRO) else sh.event_msg(false, key("c1_bike_after"), 0, 0, 0, false) end
        elseif step == BIKE_UP + 2 then
            sh.event_msg(false, key("c1_station"), 0, 0, 0, false)
        elseif step == BIKE_OUTRO then  -- the bars go, the play camera comes back
            sh.cutscene_border(BARS_OUT)
            sh.camera_auto_return(true)
            sh.event_step_increment(0)
        elseif step == BIKE_OUTRO + 1 then
            sh.event_wait_timer(4096, false)
        else
            sh.player_freeze(false)
            return true
        end
        return false
    end
    sh.player.freeze(false)  -- an event starts only while the player is free
    if sh.event.run(event) then
        for _ = 1, 30 * 300 do
            wait_frames(1)
            if not sh.event.running() then break end
        end
        quiet = 12
    else  -- no event of the script now: the lines over play and the pickup's own prompt, until she takes it
        sh.player.freeze(true)
        lines("c1_bike_1", "c1_bike_2", "c1_bike_jeep", "c1_radio_1")
        while not take("radio") do
            sh.player.freeze(true)
            lines("c1_radio_again")
        end
        sh.player.freeze(true)
        lines("c1_pistol_1")
        while not take("pistol") do
            sh.player.freeze(true)
            lines("c1_pistol_again")
        end
        her_pistol()
        sh.player.freeze(true)
        lines("c1_bike_after", "c1_station")
    end
end

-- looked at the game's way (point_faces): facing the bike's middle (its saddle and tank) within reach of it
spot("map2_s00", { x = BIKE.x, z = BIKE.z, r = 0, look = true, label = "bike and walkie-talkie",
    point = { x = m(-13.95), z = m(201.45) }, reach = m(1.5),
    run = function()
        if is("radio_taken") and not is("pistol_taken") then  -- a save of hers from before the spare was there
            sh.player.freeze(true)
            lines("c1_pistol_1")
            while not take("pistol") do
                sh.player.freeze(true)
                lines("c1_pistol_again")
            end
            her_pistol()
            return
        end
        if is("radio_taken") then
            lines("c1_bike_look")
            return
        end
        bike_scene()
        if not is("radio_taken") then return end
        radio_on()
        advance("bike")
        -- her first destination: the police station, marked on the sheet of Central Silent Hill (the bike's circle
        -- becomes a check mark); the way there (the road, the note, the gate) she finds by herself
        objective("mark_police", "mark_bridge")
    end })

-- The dog and the grey child, as she sets off down Bachman Road from her bike: a cutscene with the cinematic bars,
-- played over the running world (the player held, the play camera replaced shot by shot), so that its two actors run
-- their own behaviours: a grey child (chara/CybilSceneChild) comes walking up the road out of the fog towards her, a
-- Groaner (chara/CybilSceneGroaner) runs out of the fog behind it, steers to it and leaps on it; she shouts to the
-- child and the dog brings it down. On her: she draws the pistol from her bike (her own aim, OWN_AIM) and swears at
-- the dog; a cut to the dog, close, turning its head to her; a cut back to her, aimed (the game's own aim and shots,
-- chara/Harry/behavior.lua: scene_gun, scene_shot), and three shots: the dog lies dead in its blood beside the
-- child's body. She says what she thinks of it, the bars go and she walks on.
-- Her walkie-talkie crackles while they are near (the scene's actors count for it as her monsters do) and dies away
-- when the dog is dead. The skip button ends it with both dead and her three rounds spent. Both bodies and their blood
-- stay on the road: they are placed again, dead, on every load of the map once dog_scene is set.
local DOG_SPOT = { x = 2.0, z = 180.0 }      -- map2_s00: where she stands, on the road a few steps down from the bike
local CHILD_FROM = { x = 3.0, z = 172.0 }    -- the grey child, walking up the road out of the fog
local CHILD_GOAL = { x = 2.6, z = 177.6 }    -- towards her (it never gets there)
local DOG_FROM = { x = 4.0, z = 157.5 }      -- the dog, behind it in the fog
local CHILD_BODY = { x = 2.69, z = 176.2 }   -- where the child lies, where the dog brings it down
local DOG_BODY = { x = 3.20, z = 176.16 }    -- where the dog lies: at the child's body, which fell to the east of it
-- The scene's timings and numbers (one table: main.lua is at Lua's limit of top-level locals).
local DOG = {
    RUN_AFTER = 1.6,                         -- seconds of the child walking before the dog comes
    SHOUT_AT = 6.0,                          -- metres between the dog and the child when she shouts
    SHOTS = 3,
    SHOT_GAP = 0.3,                          -- seconds she holds her aim between shots
    LOOK = 1.6,                              -- seconds on the dog as it turns its head to her
    BEFORE_FIRE = 0.5,                       -- seconds on her, aimed, before the first shot
    PAUSED = 14,                             -- the system state of the game's pause (SysState_GamePaused)
    SCHOOL_TRACK = 11, STREET_TRACK = 6,     -- its music, and the street's (see scene_music)
    LINE = { z = 184.0, x0 = -33.0, x1 = 41.0 },  -- where it starts (see dog_scene_line); walkable: x -31.5 to 39.5
}
local CLIP_LOG = false                       -- every tick of the scene: both actors' clips in the log
-- Its music: the Otherworld school's track instead of the street's, every layer (maps/map2_s00/hooks.lua mixes it
-- while scene_music is set); the street's track comes back once its layers have died away at the end.
local function scene_music(on)
    if on then
        set("scene_music")  -- the street's layers are cut at once
        sh.spawn(function()
            wait_frames(2)
            sh.sound.bgm_play_new(DOG.SCHOOL_TRACK)
        end)
    else
        set("scene_music", false)  -- the school's layers fade out over a second
        sh.spawn(function()
            SCENE.wait(1.2)
            if not is("scene_music") and sh.game.bgm_idx() == DOG.SCHOOL_TRACK then
                sh.sound.bgm_play_new(DOG.STREET_TRACK)
            end
        end)
    end
end
local actors = {}                            -- slots of the scene's actors on this map: child, dog

local function heading(fx, fz, tx, tz)
    return math.floor(math.atan(tx - fx, tz - fz) / (2 * math.pi) * 4096) % 4096
end

local function actor(chara, x, z, facing)
    local slot = sh.entity.spawn { chara = chara, x = m(x), z = m(z), rot = facing, ai = "full" }
    if slot then mine[slot] = "scene" end
    return slot
end

local function alive(slot) return slot and sh.entity.exists(slot) == 1 end

-- Her own aim (OWN_AIM.CYBIL_AIM_CLIP): her player model is Harry's skeleton and plays his clips, so for the moments
-- she aims a stand-in takes her place: chara/CybilSceneAim, her own model, skeleton and clips (the aim of the finale),
-- put where she stands and turned as she is every tick while the player is hidden (the game's own hiding of the player
-- model in its scenes). The player stays under it, so the game's aim can come up on it unseen before a cut back to
-- her player model for the shots (the dog's death, her rounds). OWN_AIM.ready() places the stand-in, not yet drawn
-- (it takes two ticks), true when it stands;
-- OWN_AIM.show([x, z]) turns her to (x, z) and swaps it in on the same tick: at a cut. OWN_AIM.raise() raises the
-- pistol with the click of the gun's handling (gun_raise, sounds/cybil_story.json: never a sound like a shot, she
-- does not fire) and holds the aim; OWN_AIM.raised() is true once it is up; OWN_AIM.lower() lowers it (gun_lower);
-- OWN_AIM.lowered() is true once it is down (at the ready); OWN_AIM.stop() swaps her back.
OWN_AIM.STAND_IN = "CybilSceneAim"
OWN_AIM.RAISED = 295 * Q   -- the last keyframe of her raise (chara/CybilSceneAim/behavior.lua)
OWN_AIM.DOWN = 279 * Q     -- its first: the pistol held up before her chest, at the ready
function OWN_AIM.ready()
    if not OWN_AIM.CYBIL_AIM_CLIP then return false end
    if alive(OWN_AIM.slot) then return true end
    local px, _, pz = sh.player.pos()
    local slot = sh.entity.spawn { chara = OWN_AIM.STAND_IN, x = px, z = pz, rot = sh.player.facing(), ai = "full" }
    if not slot then return false end
    mine[slot] = "scene"
    wait_frames(2)  -- a spawned actor starts on its next tick, clearing its variables
    if not alive(slot) then return false end
    OWN_AIM.slot = slot
    sh.entity.set(slot, "aim_hand", 2)  -- the pistol in her right hand
    return true
end
function OWN_AIM.show(x, z)
    local slot = OWN_AIM.slot
    if not alive(slot) then return end
    if x then
        local px, _, pz = sh.player.pos()
        sh.entity.set_rotation(0, 0, heading(px / Q, pz / Q, x, z), 0)
    end
    OWN_AIM.place()
    sh.entity.set(slot, "aim_shown", 1)
    sh.spawn(function()
        while OWN_AIM.slot == slot and alive(slot) do
            OWN_AIM.place()
            SCENE.wait_frames(1)  -- not ended by a load (SCENE.gone): it ends when the stand-in goes
        end
    end)
    return true
end
function OWN_AIM.place()
    local x, y, z = sh.player.pos()
    sh.entity.set_position(OWN_AIM.slot, x, y, z)
    sh.entity.set_rotation(OWN_AIM.slot, 0, sh.player.facing(), 0)
    if sh.entity.get(OWN_AIM.slot, "aim_shown") == 1 then
        sh.chara_slot_anim_flags_clear(0, 2)  -- the player hidden under her, every tick (a scene of the game shows it)
    end
end
function OWN_AIM.raise()
    if not alive(OWN_AIM.slot) then return end
    sh.entity.set(OWN_AIM.slot, "aim_cue", 1)
    sh.sound.play("gun_raise", 0, 0)
end
function OWN_AIM.lower()
    if not alive(OWN_AIM.slot) then return end
    sh.entity.set(OWN_AIM.slot, "aim_cue", 2)
    sh.sound.play("gun_lower", 0, 0)
end
function OWN_AIM.raised()
    return not alive(OWN_AIM.slot) or sh.entity.get(OWN_AIM.slot, "aim_at") >= OWN_AIM.RAISED
end
function OWN_AIM.lowered()
    return not alive(OWN_AIM.slot) or sh.entity.get(OWN_AIM.slot, "aim_at") <= OWN_AIM.DOWN
end
function OWN_AIM.stop()
    local slot = OWN_AIM.slot
    OWN_AIM.slot = nil
    sh.chara_slot_anim_flags_set(0, 2)
    if alive(slot) then sh.entity.remove(slot) end
end

local function bodies()  -- the child and the dog as the scene left them, lying dead on the road
    if not alive(actors.child) then
        actors.child = actor("CybilSceneChild", CHILD_BODY.x, CHILD_BODY.z, heading(CHILD_BODY.x, CHILD_BODY.z,
                                                                                    DOG_SPOT.x, DOG_SPOT.z))
    end
    if not alive(actors.dog) then
        actors.dog = actor("CybilSceneGroaner", DOG_BODY.x, DOG_BODY.z, heading(DOG_BODY.x, DOG_BODY.z, DOG_SPOT.x,
                                                                                  DOG_SPOT.z))
    end
    -- dead, every tick (an actor's first tick clears what it was told)
    if alive(actors.child) then sh.entity.set(actors.child, "child_cue", 2) end
    if alive(actors.dog) then sh.entity.set(actors.dog, "dog_cue", 5) end
    crackle = {}
end

local function distance_between(a, b)
    local ax, _, az = sh.entity.position(a)
    local bx, _, bz = sh.entity.position(b)
    return math.sqrt((ax - bx) ^ 2 + (az - bz) ^ 2) / Q
end

local function dog_scene()
    local sx, sz = DOG_SPOT.x, DOG_SPOT.z
    sh.player.freeze(true)
    local _, py = sh.player.pos()
    sh.player.set_pos(m(sx), py, m(sz))
    sh.entity.set_rotation(0, 0, heading(sx, sz, CHILD_FROM.x, CHILD_FROM.z), 0)
    local child = actor("CybilSceneChild", CHILD_FROM.x, CHILD_FROM.z, heading(CHILD_FROM.x, CHILD_FROM.z,
                                                                               CHILD_GOAL.x, CHILD_GOAL.z))
    local dog = actor("CybilSceneGroaner", DOG_FROM.x, DOG_FROM.z, heading(DOG_FROM.x, DOG_FROM.z, CHILD_FROM.x,
                                                                            CHILD_FROM.z))
    actors.child, actors.dog = child, dog
    if not child or not dog then
        sh.log(1, "cybil_story: the actors of the scene with the dog could not be placed")
        if child then sh.entity.remove(child) end
        if dog then sh.entity.remove(dog) end
        actors.child, actors.dog = nil, nil
        set("dog_scene")
        bodies()
        return
    end
    crackle = { child, dog }
    wait_frames(2)  -- a spawned actor starts on its next tick, clearing its variables
    sh.entity.set(child, "child_goal_x", m(CHILD_GOAL.x))
    sh.entity.set(child, "child_goal_z", m(CHILD_GOAL.z))
    sh.entity.set(dog, "dog_prey", child)
    local own_aim = OWN_AIM.ready()  -- her stand-in for the shots, not drawn until then
    local rounds = sh.entity.harry("ammo")
    sh.cutscene_border(BARS_IN)
    scene_music(true)

    -- Shots: the camera every tick (the play camera takes over otherwise); k counts seconds into the shot.
    local shot, shot_time, ticks = nil, 0, 0
    local function cam(x, y, z, lx, ly, lz)
        sh.camera_pos(x, y, z, 0, 0, 0, 0, 0, 0, 0, true)
        sh.camera_look(lx, ly, lz, 0, 0, 0, 0, 0, 0, 0, true)
    end
    local function where(slot)
        local x, y, z = sh.entity.position(slot)
        return x / Q, y / Q, z / Q
    end
    local function over_shoulder(k)  -- behind her and to her left, the child coming up the road towards her
        local _, _, cz = where(child)
        cam(sx - 1.5, -1.8, sz + 2.2 - 0.2 * k, CHILD_FROM.x, -0.8, cz)
    end
    local function side_on()  -- across the road from the west: the child walking, the dog running up behind it
        local _, _, cz = where(child)
        cam(-1.8, -1.15, cz + 0.8, 3.0, -0.65, cz - 2.4)
    end
    local function her_face(k)  -- before her as she shouts
        cam(sx + 0.45, -1.52, sz - 1.25 + 0.1 * k, sx, -1.5, sz)
    end
    local function the_kill()  -- close, from the side of the road: the leap and the child going down
        local cx, _, cz = where(child)
        cam(cx - 3.3, -1.05, cz + 0.9, cx + 0.2, -0.45, cz)
    end
    -- The dog at the body: the child falls away to one side and the dog steps up to it, so the shot is set when the
    -- body lies, side-on to the two of them (from the side the_kill looked from), close and low: its jaws on the body.
    local maul = nil
    local function the_maul()
        if not maul then
            local dx, _, dz = where(dog)
            local hx, _, hz = sh.entity.bone(child, 1)  -- the body's hips and head (geometry units, 256 a metre)
            local tx, _, tz = sh.entity.bone(child, 3)
            local bx, bz = (hx + tx) / 512, (hz + tz) / 512
            local ax, az = bx - dx, bz - dz
            local n = math.max(math.sqrt(ax * ax + az * az), 0.01)
            local nx, nz = -az / n, ax / n
            if nx > 0 then nx, nz = -nx, -nz end  -- from the west of the road, as the shot before
            local mx, mz = bx - ax / n * 0.35, bz - az / n * 0.35
            maul = { mx + nx * 2.3 + ax / n * 0.5, -0.8, mz + nz * 2.3 + az / n * 0.5, mx, -0.3, mz }
        end
        cam(maul[1], maul[2], maul[3], maul[4], maul[5], maul[6])
    end
    local function her_aim()  -- on her, from ahead and to her left, closer: she draws on the dog
        cam(sx + 0.95, -1.4, sz - 1.45, sx + 0.05, -1.3, sz)
    end
    -- Close on the dog over the body, low, from between it and her and a little to the side: it turns its head to her
    -- (set at the cut, from where it stands then).
    local look = nil
    local function dog_looks()
        if not look then
            local dx, _, dz = where(dog)
            local ax, az = sx - dx, sz - dz
            local n = math.max(math.sqrt(ax * ax + az * az), 0.01)
            ax, az = ax / n, az / n
            look = { dx + ax * 1.5 + az * 0.6, -0.6, dz + az * 1.5 - ax * 0.6, dx, -0.4, dz }
        end
        cam(look[1], look[2], look[3], look[4], look[5], look[6])
    end
    local function her_gun()  -- on her, from ahead and to her right: she fires
        cam(sx - 1.35, -1.3, sz - 1.7, sx, -1.2, sz)
    end
    local function the_dead(k)  -- low beside the bodies: the dog dead in its blood, the child beyond it
        local dx, _, dz = where(dog)
        cam(dx - 1.6 + 0.1 * k, -1.25, dz + 1.6, dx + 0.2, 0.0, dz - 0.6)
    end
    local function her_words(k)  -- her face, the bodies behind the camera
        cam(sx + 0.4, -1.5, sz - 1.15 + 0.05 * k, sx, -1.48, sz)
    end
    local function show(fn)
        shot, shot_time = fn, 0
        fn(0)
    end
    local function get(slot, field)
        local ok, v = pcall(sh.entity.get, slot, field)
        return ok and v or -1
    end
    local skipped = false
    -- One tick of the scene; true when the skip button ends it.
    local function frame()
        wait_frames(1)
        ticks = ticks + 1
        local dt = math.min(sh.delta_time_get() / Q, 0.1)
        shot_time = shot_time + dt
        if shot then shot(shot_time) end
        if CLIP_LOG then
            sh.log(string.format("cybil_story dog_scene %d child %d/%d phase %d | dog %d/%d phase %d | her %d/%d %d"
                .. " | walkie %.2f", ticks, get(child, "anim_status"), get(child, "anim_keyframe"),
                get(child, "child_phase"), get(dog, "anim_status"), get(dog, "anim_keyframe"), get(dog, "dog_phase"),
                sh.entity.harry("lower_body"), sh.entity.harry("upper_body"), sh.entity.harry("ammo"), walkie.level)
                .. string.format(" | music %d", sh.game.bgm_idx()))
        end
        if ticks > 8 and sh.input_action("skip", 1) then skipped = true end
        return skipped
    end
    local function hold(seconds)
        local t = 0
        while t < seconds do
            if frame() then return true end
            t = t + math.max(sh.delta_time_get() / Q, 1 / 60)
        end
    end
    local function until_(cond, limit)
        local t = 0
        while not cond() and t < limit do
            if frame() then return true end
            t = t + math.max(sh.delta_time_get() / Q, 1 / 60)
        end
    end

    local function play()
        show(over_shoulder)
        if hold(DOG.RUN_AFTER) then return end
        sh.entity.set(dog, "dog_cue", 1)
        show(side_on)
        if until_(function() return distance_between(dog, child) < DOG.SHOUT_AT end, 8) then return end
        show(her_face)
        sh.world.say(key("c1_dog_shout"))
        if hold(1.4) then return end
        show(the_kill)
        -- the leap, the mauling and the child down; the last bites at the body, where it fell; then the dog stands
        -- over it
        if until_(function() return get(child, "child_phase") == 5 or get(dog, "dog_phase") == 5 end, 12) then
            return
        end
        if get(dog, "dog_phase") ~= 5 then show(the_maul) end
        if until_(function() return get(dog, "dog_phase") == 5 end, 16) then return end
        if hold(0.6) then return end
        -- the pad is hers again (held still) while her stand-in is shown: she is up from the scene's hold before the
        -- game's aim is hers
        set("scene_hold")
        sh.player.freeze(false)
        sh.cutscene_border(20)  -- the bars stay while the pad is hers
        -- shot A, on her: her own aim (OWN_AIM.CYBIL_AIM_CLIP), the stand-in swapped in at the cut and turned to the
        -- dog; she draws and says what she thinks of it
        local dx, _, dz = where(dog)
        show(her_aim)
        OWN_AIM.show(dx, dz)
        if own_aim then
            OWN_AIM.raise()
            if until_(OWN_AIM.raised, 2) then return end
        else
            set("scene_gun")
            set("scene_hold", false)
            if hold(0.9) then return end
        end
        sh.world.say(key("c1_dog_aim"))
        if CLIP_LOG then sh.log("cybil_story dog_scene: c1_dog_aim on") end
        if until_(function() return not sh.world.saying() end, 6) then return end
        if CLIP_LOG then sh.log("cybil_story dog_scene: c1_dog_aim off") end
        -- shot B, close on the dog over the body: it turns its head to her. Meanwhile the game's aim comes up on her
        -- player model, hidden under the stand-in.
        show(dog_looks)
        sh.entity.set(dog, "dog_cue", 2)
        set("scene_gun")
        set("scene_hold", false)
        local AIM = 19  -- her upper body with the gun up, ready (Harry's state of the aim)
        if hold(DOG.LOOK) then return end
        if until_(function() return sh.entity.harry("upper_body") == AIM end, 1.5) then return end
        -- shot C, on her again: herself, the player with the game's aim and shots from here on
        show(her_gun)
        OWN_AIM.stop()
        if hold(DOG.BEFORE_FIRE) then return end
        for n = 1, DOG.SHOTS do
            -- the trigger is held until the round is gone, then let go until the gun is level again
            local before = sh.entity.harry("ammo")
            for _ = 1, 4 do  -- a press that comes while the gun is still kicking is not a shot: again
                set("scene_shot")
                if until_(function() return sh.entity.harry("ammo") < before end, 0.5) then return end
                set("scene_shot", false)
                if sh.entity.harry("ammo") < before then break end
                if hold(0.15) then return end
            end
            if CLIP_LOG then sh.log("cybil_story dog_scene: shot " .. n .. ", rounds " .. sh.entity.harry("ammo")) end
            sh.entity.set(dog, "dog_cue", n < DOG.SHOTS and 3 or 4)
            if until_(function() return sh.entity.harry("upper_body") == AIM end, 1.2) then return end
            if hold(DOG.SHOT_GAP) then return end
        end
        crackle = {}
        set("scene_gun", false)
        -- the gun comes down while the dog falls (the scene has her again once it is down); the cut is to the dog
        -- lying in its blood
        if until_(function() return sh.entity.harry("lower_body") == 0 end, 2) then return end
        sh.player.freeze(true)
        if until_(function() return get(dog, "dog_phase") == 9 end, 5) then return end
        show(the_dead)
        if hold(2.8) then return end
        show(her_words)
        sh.world.say(key("c1_dog_after"))
        until_(function() return not sh.world.saying() end, 8)
    end
    play()
    OWN_AIM.stop()
    if CLIP_LOG and alive(child) and alive(dog) then
        local cx, _, cz = where(child)
        local dx, _, dz = where(dog)
        sh.log(string.format("cybil_story dog_scene end: child at %.2f %.2f, dog at %.2f %.2f", cx, cz, dx, dz))
    end

    set("scene_shot", false)
    set("scene_gun", false)
    set("scene_hold", false)
    if sh.world.saying() then sh.world.hush() end
    if skipped then
        -- the scene runs in play, where the skip button is also the pause button: the pause it opened is closed
        for _ = 1, 3 do
            wait_frames(1)
            if sh.event.sys_state() == DOG.PAUSED then sh.state_set(0) end
        end
        -- both dead where the scene would have left them, her rounds spent
        for _ = 1, DOG.SHOTS - (rounds - sh.entity.harry("ammo")) do
            local slot = sh.entity.harry("weapon_slot")
            if sh.entity.harry("ammo") <= 0 or slot < 0 then break end
            sh.entity.set_harry("ammo", sh.entity.harry("ammo") - 1)
            sh.entity.inventory_slot_count_set(slot, sh.entity.inventory_slot_count(slot) - 1)
        end
        if alive(child) then
            sh.entity.set_position(child, m(CHILD_BODY.x), select(2, sh.entity.position(child)), m(CHILD_BODY.z))
            sh.entity.set(child, "child_cue", 2)
        end
        if alive(dog) then
            sh.entity.set_position(dog, m(DOG_BODY.x), select(2, sh.entity.position(dog)), m(DOG_BODY.z))
            sh.entity.set(dog, "dog_cue", 5)
        end
    end
    crackle = {}
    set("dog_scene")
    sh.player.freeze(true)
    sh.cutscene_border(BARS_OUT)
    scene_music(false)
    sh.camera_auto_return(true)
    wait(0.7)
    -- what she makes of it, to herself: the fog, and the drug of the case she came about
    if not skipped then talk(nil, "c1_dog_think") end
    quiet = 12
end

-- It starts where she crosses DOG.LINE on her way from the bike: the line runs across all of Bachman Road there, the
-- pavements and the verges to the buildings on both sides (the map's walkable ground ends at DOG.LINE.x0 and x1), and
-- the bike's end of the road has no other way out, so it cannot be walked round.
sh.hooks.on("game.tick", function()
    if busy or quiet > 0 or not is("as_cybil") or sh.map.name() ~= "map2_s00" or sh.game.cutscene() then return end
    if is("dog_scene") or not reached("bike") or not is("pistol_taken") then return end
    local x, _, z = sh.player.pos()
    if z < m(DOG.LINE.z) and x > m(DOG.LINE.x0) and x < m(DOG.LINE.x1) and z > m(DOG.LINE.z - 20) then
        scene(dog_scene)
    end
end, { id = "dog_scene_line" })

-- The bodies on the road, on every load of the map after the scene.
sh.hooks.on("game.tick", function()
    if not is("as_cybil") or sh.map.name() ~= "map2_s00" or not is("dog_scene") or busy then return end
    if distance_to(CHILD_BODY.x, CHILD_BODY.z) < 30 then bodies() end
end, { id = "dog_and_child" })

-- A load (or a new game) from the middle of a scene: the scene ends at its next wait (SCENE.gone); what it held is
-- given back here, before the loaded map comes up. The slots of the stand-in and the actors are the old world's:
-- kept, a slot taken by another character reads as alive (her stand-in drawn beside her, no bodies on the road).
function SCENE.reset_load()
    SCENE.after_load()
    if busy then
        sh.chara_slot_anim_flags_set(0, 2)
        sh.cutscene_border(0)
        sh.camera_auto_return(true)
        sh.player.freeze(false)
    end
    OWN_AIM.slot = nil
    actors = {}
    crackle = {}
end
sh.hooks.on("game.load", SCENE.reset_load, { id = "scene_reset_load" })
sh.hooks.on("game.new_game", SCENE.reset_load, { id = "scene_reset_new_game" })

-- The two bodies looked at afterwards, the game's way (point_faces): what she makes of the child and of the dog, a
-- shorter line at every later look.
local BODIES_AT = { x = 3.301514, z = 176.0664 }
spot("map2_s00", { x = BODIES_AT.x, z = BODIES_AT.z, r = 0, look = true, label = "the dead child and the dog",
    point = { x = m(BODIES_AT.x), z = m(BODIES_AT.z) }, reach = m(1.5),
    when = function() return is("dog_scene") and alive(actors.child) and alive(actors.dog) end,
    run = function()
        if is("bodies_looked") then
            talk(BODIES_AT, "c1_bodies_again")
            return
        end
        talk(BODIES_AT, "c1_bodies_1", "c1_bodies_2", "c1_bodies_3")
        set("bodies_looked")
    end })

-- The road gone (the first sight of it, up the road from the drop).
spot("map2_s00", { x = ROAD_END.x, z = ROAD_END.z, r = 19.8, label = "the road gone",
    when = function() return reached("bike") and not reached("road") end,
    run = function()
        talk(NOTE, "c1_road_1", "c1_road_3", "c1_road_2")  -- she looks down the road to the drop and the paper
        advance("road")
    end })

-- The girl over the gap, as she comes up to the sheet of paper at the drop: in daylight a little girl (the game's
-- ghost child) runs from the edge of the cut out over the drop, on nothing, away into the fog towards the lake (what
-- Cybil tells Harry at Green Lion Antiques). She fades in at the edge and fades out far out over the drop.
local GIRL_FROM = { x = -0.2371, z = -19.877441 }  -- map2_s00, the tip of the road at the drop
local GIRL_TO = { x = 1.4146, z = -55.2461 }       -- out over the drop, in the fog
local GIRL_SPEED = 0.8                             -- metres a second: a small child running
local GIRL_TIME = 9.0                              -- seconds she is seen: gone into the fog a few metres past the edge
local GIRL_FADE_IN, GIRL_FADE_OUT = 36, 90         -- frames (30 a second)
-- Her running clip: the ghost child's quicker step ("walk_alt": status 5 of her clip table, keyframes 28..49). Her
-- own behaviour only plays a clip on the maps of her scenes, so the scene steps the keyframes itself, by the ground
-- she covers: one turn of the clip carries her `stride` metres (measured on her feet), so they do not slide.
local GIRL_RUN = { status = 5, first = 28, count = 22, stride = 0.66 }
local FADED = 4096                                 -- a character's draw fade: 0 as it is, 4096 gone
local GIRL_CAMERA = { x = 6.5, y = -2.0, z = -21.5 }  -- out over the drop to the east of the road's tip

local function girl_over_the_gap()
    sh.player.freeze(true)
    local px, py, pz = sh.player.pos()
    local x, y, z = px / Q, py / Q, pz / Q
    local dx, dz = GIRL_TO.x - GIRL_FROM.x, GIRL_TO.z - GIRL_FROM.z
    local length = math.sqrt(dx * dx + dz * dz)
    -- she runs towards GIRL_TO and is gone long before it
    local frames = math.floor(GIRL_TIME * 30)
    dx, dz = dx / length * GIRL_SPEED * GIRL_TIME, dz / length * GIRL_SPEED * GIRL_TIME
    local heading = math.floor(math.atan(dx, dz) / (2 * math.pi) * 4096) % 4096
    local kind = sh.chara_id("GhostChildAlessa")
    -- "full": her record is posed from its clip every tick (a character without a behaviour is held still)
    local girl = sh.entity.spawn { chara = "GhostChildAlessa", x = m(GIRL_FROM.x), z = m(GIRL_FROM.z), rot = heading,
                                   ai = "full" }
    local function girl_at(f)
        local t = math.min(1, f / frames)
        local gx, gz = GIRL_FROM.x + dx * t, GIRL_FROM.z + dz * t
        if girl then
            -- soft at both ends: drawn as the game draws its ghosts (every texel added to what is behind her), she
            -- shows less and less as her draw fade grows; the fog takes her long before the end as well
            local fade = 0
            if f < GIRL_FADE_IN then fade = FADED - FADED * f // GIRL_FADE_IN end
            if f > frames - GIRL_FADE_OUT then fade = FADED * (f - (frames - GIRL_FADE_OUT)) // GIRL_FADE_OUT end
            sh.npc.set_aux_timer(girl, math.max(0, math.min(FADED, fade)))
            local turns = f / 30 * GIRL_SPEED / GIRL_RUN.stride
            local at = GIRL_RUN.first + (turns * GIRL_RUN.count) % GIRL_RUN.count
            sh.chara_field_set(girl, "anim_status", GIRL_RUN.status)
            sh.chara_field_set(girl, "anim_keyframe", math.floor(at))
            sh.chara_field_set(girl, "anim_time", math.floor(at * Q))
            sh.entity.set_position(girl, m(gx), py, m(gz))
            sh.entity.set_rotation(girl, 0, heading, 0)
        end
        return gx, gz
    end
    if girl then
        mine[girl] = "scene"
        if kind then sh.npc.transparent_set(kind, true) end
        girl_at(0)
    end
    local function cam(cx, cy, cz, lx, ly, lz)
        sh.camera_pos(cx, cy, cz, 0, 0, 0, 0, 0, 0, 0, true)
        sh.camera_look(lx, ly, lz, 0, 0, 0, 0, 0, 0, 0, true)
    end
    sh.entity.set_rotation(0, 0, 2048, 0)  -- Cybil faces the drop
    sh.spawn(function() line("c1_girl_1") end)
    local wide = frames * 3 // 5
    for f = 1, wide do
        local gx, gz = girl_at(f)
        -- from out over the drop, beside the road's tip: the broken edge, Cybil on the road and the girl running
        -- out into the air; the look follows the girl a little
        cam(GIRL_CAMERA.x, y + GIRL_CAMERA.y, GIRL_CAMERA.z, (x + gx) / 2, y - 0.8, math.max((z + gz) / 2, -22.5))
        wait_frames(1)
    end
    sh.spawn(function() line("c1_girl_2") end)
    for f = wide + 1, frames do
        local gx, gz = girl_at(f)
        -- from behind Cybil, over her left shoulder, after the girl into the fog
        cam(x - 1.5, y - 1.7, z + 2.6, gx, y - 0.9, gz)
        wait_frames(1)
    end
    if girl then sh.entity.remove(girl) end
    if kind then sh.npc.transparent_set(kind, false) end
    fade_out()
    for _ = 1, 3 do cam(x + 1.8, y - 1.6, z - 1.8, x, y - 1.5, z); wait_frames(1) end
    fade_in()
    for _ = 1, 20 do cam(x + 1.8, y - 1.6, z - 1.8, x, y - 1.5, z); wait_frames(1) end
    line("c1_girl_3")
    sh.camera_auto_return(true)
    advance("girl")
end

spot("map2_s00", { x = NOTE.x, z = NOTE.z, r = 7.38, label = "the girl over the gap (coming up to the work order)",
    when = function() return reached("road") and not reached("girl") end,
    run = girl_over_the_gap })

-- Reading it is an event of the map (CybilWorkOrderRead, maps/map2_s00/events.lua): play fades straight to the note
-- on the whole screen, as the game's notes, and back.
local READ_WORK_ORDER = 30  -- map2_s00's handler index (maps/map2_s00/handlers.json of the mod)
spot("map2_s00", { x = NOTE.x, z = NOTE.z, r = 0, look = true, label = "work order",
    point = { x = m(NOTE.x), z = m(NOTE.z) }, reach = m(1.0), when = function() return reached("road") end,
    run = function()
        set("note_read", false)
        sh.map_event_set(10, READ_WORK_ORDER, 0, -1)
        for _ = 1, 30 * 120 do
            wait_frames(1)
            if is("note_read") then break end
        end
        if not reached("note") then
            talk(nil, "c1_note_3")
            advance("note")  -- the note's words are the hint: no mark for the way
            if is("gatekey_taken") then advance("gate_key") end  -- she had found the key before the note
        end
    end })

-- The key lies in sight on the broken mailbox (world object CybilGateKey): she may take it before she has read the
-- work order; the beat is reached once she knows what it is for.
spot("map2_s00", { x = STORY_ITEMS.gate_key.x, z = STORY_ITEMS.gate_key.z, r = 0, look = true, label = "broken mailbox: gate key",
    point = { x = m(-137.66), z = m(42.58) }, reach = m(1.0),  -- the key on the box (world object CybilGateKey)
    when = function() return not is("gatekey_taken") end,
    run = function()
        if take("gate_key") then
            if reached("note") then
                advance("gate_key")
                lines("c1_key_after")
            else
                lines("c1_key_early")
            end
        end
    end })

-- The service gate is a door of the game's kind (door_faces): she stands on the top step facing it. Locked: the game's
-- locked door, and the first time her line; with the key the game's unlocked door, her lines and through into the
-- house behind it, the first room of her passage (below). Unlocked it stays that house's front door, until the town is
-- dark and her way is the storm drain.

-- The passage: three rooms of map2_s00 in an empty part of the map south of the town, joined by doors as the game's
-- rooms are (convert/passage/gen_passage.py places them, their floors and walls in maps/map2_s00/mod_collision.json,
-- their camera zones in maps/map2_s00/mod_cameras.json, their room in maps/map2_s00/rooms.json, her arrow on the paper
-- map and, once she is out of the blue door, the way she went through menu/map_screen.json). The gate house is the game's house of Levin Street (room 37) mirrored; the yard
-- is the back yards of a block of the town made one common yard behind the backs of the three houses of Ellroy
-- Street; the blue-door house is room 37 as the game has it, laid out for other people. The doors are hers as the
-- game's doors are: the action button facing the door, the door's sound, a fade, the other side; every door also goes
-- back. The blue door comes out on Ellroy Street past the cliff, where the drawbridge, lowered by Harry before her,
-- takes her on to Central Silent Hill.
-- Each door: where it is (metres; the way its front faces in 1/256 turns) and where she comes out (metres, the way
-- she faces as a Q12 angle; `at`: an exact place in Q12 instead, height included).
-- (One table: main.lua is at Lua's limit of 200 locals.)
local PASSAGE = {}
function PASSAGE.door(x, z, heading_q8, to_x, to_z, to_facing, at)
    return { x = m(x), z = m(z), heading_q8 = heading_q8, half_width_q4 = 10, to = { to_x, to_z, to_facing },
             at = at }
end
for k, v in pairs({
    gate_in = { 106.8, -273.011, 3072 },                                           -- the gate house's hall
    -- back out through the gate: where she stands in front of it on the street
    house_1_front = PASSAGE.door(107.5, -273.011, 192, nil, nil, 1024, { 405179, -4704, -143300 }),
    -- the yard's doors stand on its east side (x about 35), she in front of them on the west, facing west on arrival
    house_1_back = PASSAGE.door(91.999, -275.534, 64, 34.0383, -259.967, 3072),  -- out onto its landing in the yard
    yard_house_1 = PASSAGE.door(34.8845, -260.0066, 192, 92.8, -275.534, 1024),   -- back in, into its back hall
    yard_cliff = PASSAGE.door(34.9297, -268.3196, 192),                           -- the white house: jammed
    yard_neighbour = PASSAGE.door(34.7766, -284.415, 192),                        -- the neighbour's: jammed
    yard_house_3 = PASSAGE.door(35.0635, -274.9788, 192, -37.2, -278.5, 1024),    -- into the blue-door house
    house_3_back = PASSAGE.door(-38.0, -278.5, 64, 33.7991, -274.512, 3072),      -- back out into the yard
    house_3_front = PASSAGE.door(-22.5, -278.0, 192, 97.161, -53.009, 1024),                   -- the blue door to Ellroy St
    street_blue = PASSAGE.door(97.15, -53.0, 64, -23.2, -278.0, 3072),                          -- the blue door from the street
}) do
    PASSAGE[k] = v
end

-- Harry has lowered the drawbridge before her (the game's own flags, so the bridge stands down and its crossing to
-- Central Silent Hill, event 130, takes her); the map's bridge is put down at once too (world_objects.lua sets it on a
-- map load only).
function PASSAGE.bridge_down()
    if not sh.flag_get("M2S00_DrawbridgeLowered") then
        sh.flag_set("M2S00_DrawbridgeOperated", true)
        sh.flag_set("M2S00_DrawbridgeLowered", true)
        sh.map.set("bridge_rot.z", 0)
    end
end

-- Through a door of the passage: its sound, a fade, the other side. In a scene.
function PASSAGE.through(d)
    sh.player.freeze(true)
    sh.sfx_3d_at(GATE_SOUND, d.x, select(2, sh.player.pos()) - m(1.0), d.z)
    fade_out()
    if d.at then
        sh.player.set_pos(d.at[1], d.at[2], d.at[3])
        sh.entity.set_rotation(0, 0, d.to[3], 0)
    else
        player_at(d.to[1], d.to[2], d.to[3])
    end
    -- the play camera jumps with her (its automatic view placed at once), or it would travel there from the old room
    sh.camera.auto_return(true)
    wait_frames(1)
    sh.camera.auto_return(true)
    wait_frames(5)
    fade_in()
end

function PASSAGE.enter()
    PASSAGE.bridge_down()
    sh.player.freeze(true)
    sh.sfx_3d_at(GATE_SOUND, GATE.x, select(2, sh.player.pos()) - m(1.0), GATE.z)
    fade_out()
    player_at(PASSAGE.gate_in[1], PASSAGE.gate_in[2], PASSAGE.gate_in[3])
    sh.camera.auto_return(true)
    wait_frames(1)
    sh.camera.auto_return(true)
    wait_frames(5)
    fade_in()
    if not is("passage_seen") then
        set("passage_seen")
        lines("c1_passage_in")
    end
end

door("map2_s00", GATE, { label = "service gate", run = function()
    if is("gate_unlocked") then
        if reached("blocked") then
            refuse({ key("refuse_way") })
            return
        end
        PASSAGE.enter()
        return
    end
    if sh.item.count("ServiceGateKey") == 0 then
        local said = { "common.locked" }
        if not is("gate_tried") then
            set("gate_tried")
            said[2] = key("c1_gate_locked")
        end
        refuse(said, { GATE, "door_locked" })
        return
    end
    door_answer(GATE, "door_unlocked", "common.unlocked")
    sh.player.item_remove("ServiceGateKey", 1)
    set("gate_unlocked")
    sh.player.freeze(true)
    line("c1_gate_open")
    PASSAGE.enter()
end })

for _, name in ipairs({ "house_1_front", "house_1_back", "yard_house_1", "yard_house_3", "house_3_back" }) do
    local d = PASSAGE[name]
    door("map2_s00", d, { label = "passage: " .. name, when = function() return is("gate_unlocked") end,
                          run = function() PASSAGE.through(d) end })
end
-- the two other houses' back doors: the game's jammed door
door("map2_s00", PASSAGE.yard_cliff, { label = "passage: the white house on the cliff", run = function()
    door_answer(PASSAGE.yard_cliff, "door_jammed", "common.lock_jammed")
end })
door("map2_s00", PASSAGE.yard_neighbour, { label = "passage: the neighbour's house", run = function()
    door_answer(PASSAGE.yard_neighbour, "door_jammed", "common.lock_jammed")
end })
-- Three inner doors of the houses lead nowhere: the game's jammed door (its MapEvent_DoorJammed). Each is a door of the
-- house's own wall (mod_collision.json) and answers from the room she can stand in only: in the gate house the
-- hall's south wall (the mod's door model, 1 m wide) and its north wall west of the altar's alcove, in the blue-door
-- house the hall's north wall.
PASSAGE.jammed = {
    { "gate house: the hall's south door", { x = m(106.01123), z = m(-273.93555), heading_q8 = 0, half_width_q4 = 8 } },
    { "gate house: the hall's north door", { x = m(102.5496), z = m(-271.97974), heading_q8 = 128, half_width_q4 = 8 } },
    { "blue-door house: the hall's north door",
      { x = m(-27.49805), z = m(-276.99634), heading_q8 = 128, half_width_q4 = 8 } },
}
for _, j in ipairs(PASSAGE.jammed) do
    door("map2_s00", j[2], { label = "passage: " .. j[1], run = function()
        door_answer(j[2], "door_jammed", "common.lock_jammed")
    end })
end
-- Out of the blue door: the first chapter ends on the street past the cliff, without a word; her way on is the
-- drawbridge (the bridge's arrow on her map) to the police station.
door("map2_s00", PASSAGE.house_3_front, { label = "passage: the blue door", run = function()
    PASSAGE.bridge_down()
    PASSAGE.through(PASSAGE.house_3_front)
    if not is("passage_out") then
        set("passage_out")
        advance("c1_done")
        objective("mark_police", "mark_bridge")
    end
end })
-- Things of the gate house she looks at (the action button, the first time a few lines, after that one): each a
-- rectangle of the map (x0..x1, z0..z1, metres) she must face, a point 0.3 to 1.2 m before her on it, from the floor
-- `around` metres wide on each side of it.
-- The dining table with the dog's head on a plate (the world object Ed_DOG_NEAR_1): its top, 0.9 m round it (past
-- the chairs). The altar against the hall's north wall (Ed_BOSS_1, the mod's cybils_house_altar.glb turned half
-- a turn: its front faces south, into the hall): its footprint, from the hall in front of it and its ends.
PASSAGE.looks = {
    { label = "gate house: the dog's head on the table", flag = "dog_head_seen",
      x0 = 95.18, x1 = 97.7771, z0 = -272.7825, z1 = -271.18555, around = 0.9,
      first = { "c1_dog_head_1", "c1_dog_head_2", "c1_dog_head_3", "c1_dog_head_4" }, again = { "c1_dog_head_again" } },
    { label = "gate house: the altar", flag = "altar_seen",
      x0 = 104.92, x1 = 107.15, z0 = -271.75, z1 = -270.43, around = 1.0,
      first = { "c1_altar_1", "c1_altar_2", "c1_altar_3", "c1_altar_4" }, again = { "c1_altar_again" } },
}
function PASSAGE.facing_rect(t)
    local px, _, pz = sh.player.pos()
    local heading = sh.player.facing() / 4096 * 2 * math.pi
    -- She must also turn to the thing: the way to the nearest point of its rectangle (to its middle when she stands
    -- over its edge) within 45 degrees of her heading, so a probe that grazes the rectangle sideways does not count.
    local fx, fz = px / Q, pz / Q
    local nx, nz = math.max(t.x0, math.min(t.x1, fx)), math.max(t.z0, math.min(t.z1, fz))
    if math.abs(nx - fx) < 0.05 and math.abs(nz - fz) < 0.05 then nx, nz = (t.x0 + t.x1) / 2, (t.z0 + t.z1) / 2 end
    local dx, dz = nx - fx, nz - fz
    local len = math.sqrt(dx * dx + dz * dz)
    if len > 0 and (dx * math.sin(heading) + dz * math.cos(heading)) / len < math.cos(math.rad(45)) then
        return false
    end
    for _, ahead in ipairs({ 0.3, 0.6, 0.9, 1.2 }) do
        local x, z = px / Q + math.sin(heading) * ahead, pz / Q + math.cos(heading) * ahead
        if x >= t.x0 - 0.1 and x <= t.x1 + 0.1 and z >= t.z0 - 0.1 and z <= t.z1 + 0.1 then return true end
    end
    return false
end
function PASSAGE.look(t)
    sh.player.freeze(true)
    if is(t.flag) then
        lines(table.unpack(t.again))
        return
    end
    set(t.flag)
    lines(table.unpack(t.first))
end
for _, t in ipairs(PASSAGE.looks) do
    spot("map2_s00", { x = (t.x0 + t.x1) / 2, z = (t.z0 + t.z1) / 2, r = 0, look = true, label = t.label,
                       box = { t.x0 - t.around, t.x1 + t.around, t.z0 - t.around, t.z1 + t.around },
                       when = function() return PASSAGE.facing_rect(t) end, run = function() PASSAGE.look(t) end })
end
-- The leftovers of the dog on the kitchen counter: looked at as the game's examine points are (point_faces, 0.8 m).
PASSAGE.meat = { x = 92.7505, z = -272.557, flag = "dog_meat_seen", first = { "c1_dog_meat_1", "c1_dog_meat_2" },
                 again = { "c1_dog_meat_again" } }
spot("map2_s00", { x = PASSAGE.meat.x, z = PASSAGE.meat.z, r = 0, look = true,
                   label = "gate house: the meat on the kitchen counter",
                   point = { x = m(PASSAGE.meat.x), z = m(PASSAGE.meat.z) },
                   run = function() PASSAGE.look(PASSAGE.meat) end })
door("map2_s00", PASSAGE.street_blue, { label = "the blue door on Ellroy Street",
    when = function() return is("passage_out") and not reached("blocked") end,
    run = function() PASSAGE.through(PASSAGE.street_blue) end })

-- The empty patrol car where Finney Street ends in nothing (the game's own car; Harry's key in its boot is not
-- there in her story): she looks it over. The first time it is a small scene of one moving shot, to show how much of
-- the street is gone: the camera leaves the play view behind her, pulls back and flies round her on an arc over the
-- street's north side, rising, until it looks back at her, the car and the broken edge from over the drop; it holds
-- there, comes back the same way and the play camera takes over where it left. The fog of the street shows a thing
-- up to about 8 m, so the arc stays that near. All of it is eased (no speed at either end of a move); the arc keeps
-- north of the street's middle, above the road, the car and the rail of the pavement, away from the houses. No bars:
-- their zoom would take the width out of the shot, and the play view it starts and ends in has none.
-- (the car's boot, the point of the game's own look there: point 17 of Harry's Key of Lion, event 59)
local CAR_SHOT = {
    to = 0.9,        -- radians: where the arc ends, seen from her (0 east, over the drop; a quarter turn north)
    radius = 6.6,    -- metres from her at the end of the arc
    height = 4.4,    -- metres above her feet there
    aim_start = 1.3, -- metres above her feet: where the play camera behind her looks
    aim = 0.35,      -- the camera ends looking at this part of the way from her to the car's middle,
    aim_height = 1.0,  -- this high above her feet
    out = 10.0, hold = 2.2, back = 4.6,  -- seconds: the flight out, the hold, the flight back
}
door("map2_s00", { x = 758702, z = 475463, heading_q8 = 185, half_width_q4 = 11 }, { label = "patrol car",
    run = function()
        if is("car_seen") then
            lines("c1_car_look")
            return
        end
        sh.player.freeze(true)
        -- a monster of hers that followed her here goes back to its place: she is held for the whole shot
        for slot, owner in pairs(mine) do
            if owner ~= "scene" and sh.entity.exists(slot) == 1 then sh.entity.remove(slot) end
        end
        local cx, cz = PATROL_CAR_BODY.x, PATROL_CAR_BODY.z
        face(cx, cz)
        wait_frames(10)  -- the play camera comes to rest behind her
        local px, py, pz = sh.player.pos()
        local x, y, z = px / Q, py / Q, pz / Q
        -- the shot starts and ends in the play camera's own view: its place, and its aim at her
        local vx, vy, vz = sh.vc_view_position()
        vx, vy, vz = vx / Q, vy / Q, vz / Q
        local a0 = math.atan(vz - z, vx - x)
        local r0 = math.sqrt((vx - x) ^ 2 + (vz - z) ^ 2)
        local turn = -((a0 - CAR_SHOT.to) % (2 * math.pi))  -- from behind her by the north to the drop
        local aim0 = { x, y - CAR_SHOT.aim_start, z }
        local aim1 = { x + (cx - x) * CAR_SHOT.aim, y - CAR_SHOT.aim_height, z + (cz - z) * CAR_SHOT.aim }
        local function view(k)
            k = k * k * k * (k * (k * 6 - 15) + 10)
            local a, r = a0 + turn * k, r0 + (CAR_SHOT.radius - r0) * k
            sh.camera_pos(x + math.cos(a) * r, vy + (y - CAR_SHOT.height - vy) * k, z + math.sin(a) * r,
                          0, 0, 0, 0, 0, 0, 0, true)
            sh.camera_look(aim0[1] + (aim1[1] - aim0[1]) * k, aim0[2] + (aim1[2] - aim0[2]) * k,
                           aim0[3] + (aim1[3] - aim0[3]) * k, 0, 0, 0, 0, 0, 0, 0, true)
        end
        local over = false
        sh.spawn(function()
            for _, name in ipairs({ "c1_car_1", "c1_car_2", "c1_car_3" }) do
                if over or line(name) then break end
            end
        end)
        local t, ticks, skipped = 0, 0, false
        local total = CAR_SHOT.out + CAR_SHOT.hold + CAR_SHOT.back
        while t < total do
            if t < CAR_SHOT.out then
                view(t / CAR_SHOT.out)
            elseif t < CAR_SHOT.out + CAR_SHOT.hold then
                view(1)
            else
                view((total - t) / CAR_SHOT.back)
            end
            wait_frames(1)
            ticks = ticks + 1
            t = t + math.max(math.min(sh.delta_time_get() / Q, 0.1), 1 / 60)
            if ticks > 8 and sh.input_action("skip", 1) then
                skipped = true
                break
            end
        end
        over = true
        if sh.world.saying() then sh.world.hush() end
        -- the shot ended in the play camera's view: it takes over from there (a cut when the scene was skipped)
        if not skipped then view(0) end
        sh.camera_auto_return(skipped)
        if skipped then
            -- in play the skip button is also the pause button: the pause it opened is closed
            for _ = 1, 3 do
                wait_frames(1)
                if sh.event.sys_state() == DOG.PAUSED then sh.state_set(0) end
            end
        end
        set("car_seen")
    end })

-- Back in the café after the bike: empty, Harry gone after his daughter (give_her_kit took his things out of it).
local function cafe_inside()
    if is("cafe_inside_seen") then return end
    scene(function()
        wait_frames(20)
        set("cafe_inside_seen")
        lines("c1_cafe_inside")
    end)
end

local chapter_3_door

local function chapter_1()
    if not reached("intro") then
        -- the first time outside: her kit (stories/main/load_boot.json gave her the nightstick, the flashlight and 60
        -- rounds at the New Game; the pistol is on her bike)
        if not is("beat_intro") and sh.item.count("HandgunBullets") == 0 then sh.item.give("HandgunBullets", 60) end
        give_her_kit()
        player_at(CAFE_DOOR.x - 0.8, CAFE_DOOR.z, 3072)  -- a step out of the door, facing the street (-X)
        -- Her first lines and her map with the bike marked are the game's scene of leaving the café, hers here
        -- (maps/map2_s00/events.lua): it sets beat_intro and mark_bike.
    end
    chapter_3_door()
end

-- ---------------------------------------------------------------------------------------------------------------
-- Chapter 2: Central Silent Hill, the police station (the radio call, the drain key), Green Lion Antiques.

local STATION_RADIO = { x = -23.2, z = 19.212 }  -- map2_s04, the front desk

-- Her small scenes of chapter 2 (C2: one table, main.lua is at Lua's limit of locals). Places are metres of the map
-- (x, z; y down from the floor at 0); the cameras were checked in the game, none inside a wall.
local C2 = {
    TRANSMITTER = { x = -23.2, z = 20.7 },  -- map2_s04, behind the dispatch window, in front of her at the desk
    DISPATCH_STATIC = "dispatch_static",    -- sounds/cybil_story.json
    CALL_OUTRO = 6,                         -- the radio call's step that takes the bars out (the skip button jumps here)
    STATION_DOOR = { x = -20.0, z = 16.0 }, -- map2_s04, the door to the street (point 4)
    LOBBY = { x = -20.0, z = 16.4 },        -- map2_s04, where the street's door leaves her, facing north
    -- map2_s02: the corner of Sagan Street (east-west, z -10 to 10) and Simmons Street (north-south, x -10 to 11), the
    -- only way north from the station to Green Lion Antiques. She stands on Sagan, Harry runs north along Simmons.
    CORNER = { line = -13.0 },              -- where the first sight starts: x > -13 on Sagan, z > -16 on Simmons
    -- his run at the corner: 3.4 m/s, 15 % slower over the ground than the run of the game's Cybil (RUN_SPEED, 4 m/s),
    -- which carried him farther than his steps look (C2.RUN); `off` metres from her at his nearest, where the fog
    -- leaves of him a shape; he comes out of the fog `lead` metres before that
    HARRY_RUN = { speed = 3.4, off = 8.0, lead = 9.0 },
    CHASE = { x = -6.0, z = 14.0 },         -- she runs after him: towards the foot of Simmons Street
    -- Simmons Street below the shop: she stops on the street, the shop's door is on its east side (point 3)
    SHOP = { line = 90.0 },                 -- where the second sight starts: z > 90 across Simmons
    SHOP_DOOR = { x = 15.1, z = 103.3 },    -- the shop's door to the street (point 3), facing west
}

-- A scene of shots over the running world (the player held): each shot sets the camera every tick. `cam` is
-- {x, y, z, lx, ly, lz} or a function(t) returning them; `to` another such camera it moves to over `move` seconds
-- (eased); `hold` its least length in seconds; `line` a line of hers shown over it (the shot lasts until it closes,
-- the action button closes it); `start` runs as the shot cuts in, `run(t)` every tick. True when the skip button
-- ended it; the pause the skip button also opens in play is closed again.
function C2.film(shots)
    local skipped, ticks = false, 0
    for _, s in ipairs(shots) do
        if s.start then s.start() end
        if s.line then sh.world.say(key(s.line)) end
        local t = 0
        while true do
            local a = type(s.cam) == "function" and { s.cam(t) } or s.cam
            local b = s.to or a
            local k = s.move and math.min(1, t / s.move) or 0
            k = k * k * (3 - 2 * k)
            sh.camera_pos(a[1] + (b[1] - a[1]) * k, a[2] + (b[2] - a[2]) * k, a[3] + (b[3] - a[3]) * k,
                          0, 0, 0, 0, 0, 0, 0, true)
            sh.camera_look(a[4] + (b[4] - a[4]) * k, a[5] + (b[5] - a[5]) * k, a[6] + (b[6] - a[6]) * k,
                           0, 0, 0, 0, 0, 0, 0, true)
            if s.run then s.run(t) end
            wait_frames(1)
            ticks = ticks + 1
            t = t + math.max(math.min(sh.delta_time_get() / Q, 0.1), 1 / 60)
            if ticks > 8 and sh.input_action("skip", 1) then
                skipped = true
                break
            end
            if s.line and ticks > 8 and sh.world.saying()
                    and (sh.input_action("action", 1) or sh.input_action("enter", 1)) then
                sh.world.hush()
            end
            if t >= (s.hold or 0) and not (s.line and sh.world.saying()) then break end
        end
        if skipped then break end
    end
    if sh.world.saying() then sh.world.hush() end
    if skipped then
        for _ = 1, 3 do
            wait_frames(1)
            if sh.event.sys_state() == DOG.PAUSED then sh.state_set(0) end
        end
    end
    return skipped
end

-- The bars in at the start of a scene, out and the play camera back (a cut: a glide could pass through a wall).
function C2.bars(on)
    sh.cutscene_border(on and BARS_IN or BARS_OUT)
    if not on then sh.camera_auto_return(true) end
end

-- Her own look round (cybil_anim, chara/Harry/cutscene.lua); without it she turns her head and shoulders slowly
-- left and right on the spot. `run` of a shot: t seconds into it, `base` her heading.
function C2.look_round(t, base)
    if C2.looking then return end
    local swing = math.sin(math.min(t, 4.5) / 4.5 * 2 * math.pi) * 290  -- about 25 degrees each way
    sh.entity.set_rotation(0, 0, (base + math.floor(swing)) % 4096, 0)
end

-- Harry: a character of the mod's own (chara/CybilSceneHarry: the game's Cybil skeleton and clips, loaded by the pool
-- from its own files, wearing his model), placed and turned by the scene every tick, his run played by its behaviour.
-- Not the game's Cybil type: on a map that had her in one of its model slots before, that type can be left pointing at
-- a slot another character now fills, and he was drawn as the map's Air Screamer. He carries his handgun in his right
-- hand (HARRY_NPC.model.json); the shotgun he has by now cannot be shown on a character of a scene (the held items are
-- the player's only), and in the fog he is a shape anyway.
-- Her scenes on the street run over the live world: a monster of hers that followed her there (the Air Screamer of
-- the bridge end, the Groaner outside the station) would fly through the shots and set on her while she is held. It
-- is let go as the game lets a far one go: back at its place, waiting for her (her_world_monsters); a dead one stays
-- dead.
function C2.clear_monsters()
    for slot, owner in pairs(mine) do
        if owner ~= "scene" and sh.entity.exists(slot) == 1 then sh.entity.remove(slot) end
    end
end

function C2.harry(x, z, facing)
    local slot = sh.entity.spawn { chara = "CybilSceneHarry", x = m(x), z = m(z), rot = facing, ai = "full" }
    if slot then mine[slot] = "scene" end
    return slot
end
-- His run: the run of the game's Cybil skeleton (her clip table's run, keyframes 0 to 21 of ANIM/SBL2.ANM, a loop),
-- stepped by the ground he covers: one turn of the loop (two steps) carries him `stride` metres, 3.74 m, so at his
-- 3.4 m/s the loop turns as fast as it did at 4 m/s over 4.4 m (0.91 turns a second): his steps keep their pace, he
-- covers 15 % less ground with each. His footsteps are his behaviour's, on the loop's two footfalls
-- (chara/CybilSceneHarry/behavior.lua).
C2.RUN = { status = 43, first = 0, count = 22, stride = 3.74 }
function C2.place(slot, x, z, facing, ran)
    if not alive(slot) then return end
    local _, y = sh.entity.position(slot)
    sh.entity.set_position(slot, m(x), y, m(z))
    sh.entity.set_rotation(slot, 0, facing, 0)
    if ran then
        local r = C2.RUN
        local at = r.first + (ran / r.stride * r.count) % r.count
        sh.chara_field_set(slot, "anim_status", r.status)
        sh.chara_field_set(slot, "anim_keyframe", math.floor(at))
        sh.chara_field_set(slot, "anim_time", math.floor(at * Q))
    end
end

-- Her run after him at the end of the first sight of him: the game's scripted run (an event of the script, the
-- player's cutscene state run_forward, which chara/Harry/map_states.lua of the mod gives map2_s02) for about a
-- second and a half towards (x, z), the camera `cam` ({x, y, z, lx, ly, lz}) held; then the pad is hers, mid-stride.
function C2.run_after(x, z, seconds, cam)
    local px, _, pz = sh.player.pos()
    local heading = math.floor(math.atan(m(x) - px, m(z) - pz) / (2 * math.pi) * 4096) % 4096
    local started, ticks = false, 0
    sh.entity.set_rotation(0, 0, heading, 0)
    sh.player.freeze(false)  -- an event starts only while the player is free
    local ok = sh.event.run(function()
        if not started then
            started = true
            sh.event_step_set(0, 0)
            sh.player_freeze(true)
            sh.event_waypoint_set(true, 0, 0, heading, m(x), m(z))
        end
        ticks = ticks + 1
        sh.camera_pos(cam[1], cam[2], cam[3], 0, 0, 0, 0, 0, 0, 0, true)
        sh.camera_look(cam[4], cam[5], cam[6], 0, 0, 0, 0, 0, 0, 0, true)
        if ticks < seconds * 30 then
            sh.event_waypoint_player("run_forward", 1, false)
            return false
        end
        sh.player_freeze(false)
        return true
    end)
    if not ok then return end
    for _ = 1, 30 * 5 do
        wait_frames(1)
        if not sh.event.running() then break end
    end
end

-- Leaving the station with the cutters: she has to find somebody alive. Then the first sight of Harry at the
-- corner of Sagan and Simmons Streets, and the second below Green Lion Antiques (game.tick hooks below).
local function chapter_2_streets()
    if reached("c2_done") then
        -- out of Green Lion: what she does next (C2.plan), once
        if not reached("blocked") and not is("drain_plan") then
            scene(function()
                wait_frames(20)
                C2.plan()
            end)
        end
        return
    end
    if reached("drain_key") and not is("left_station") then
        scene(function()
            wait_frames(15)
            set("left_station")
            lines("c2_leave")
        end)
    elseif not reached("central") then
        scene(function()
            lines("c2_central")
            advance("central")
            objective("mark_police")
        end)
    end
end

-- A camera placed from (x, z) along the unit direction (fx, fz): `fwd` metres ahead, `right` to its right, at height
-- y, looking at (lx, ly, lz).
function C2.along(x, z, fx, fz, fwd, right, y, lx, ly, lz)
    return { x + fx * fwd + fz * right, y, z + fz * fwd - fx * right, lx, ly, lz }
end
function C2.unit(dx, dz)
    local l = math.sqrt(dx * dx + dz * dz)
    return dx / l, dz / l
end
-- She turns towards (tx, tz) by at most a twelfth of a turn a second... in steps of the scene's ticks: her eyes
-- following him.
function C2.turn_to(tx, tz, step)
    local px, _, pz = sh.player.pos()
    local want = heading(px / Q, pz / Q, tx, tz)
    local turn = (want - sh.player.facing() + 2048) % 4096 - 2048
    if math.abs(turn) <= step then
        sh.entity.set_rotation(0, 0, want, 0)
    else
        sh.entity.set_rotation(0, 0, (sh.player.facing() + (turn > 0 and step or -step)) % 4096, 0)
    end
end

-- The first sight of Harry, where she comes to the corner of Sagan and Simmons Streets, by either of its two ways:
-- along Sagan from the station (from the west), or up Simmons from the south. She stops where she is (never moved).
-- Far ahead of her a man runs out of the fog and away north up Simmons, a gun in his hand: in the fog only a shape,
-- never nearer than C2.HARRY_RUN.off. Sagan Street ends in a drop east of the corner (no ground from x 19 on), so
-- he never comes from the east:
--   * from the west: he runs north up Simmons, out of the fog to the south, across Sagan far in front of her;
--   * from the south: he comes along Sagan from the west, on her left, turns north in front of her in an even
--     quarter turn (radius 2 m) and runs away up Simmons ahead of her.
-- Her eyes follow him (she turns towards him as he runs). Three shots, each placed from where she stands: over her
-- left shoulder after him, her face as she calls his name, and ahead of her as she starts to run after him; the pad is
-- hers again as she runs. Green Lion Antiques, up that street, is marked.
function C2.harry_seen()
    local r = C2.HARRY_RUN
    local px, _, pz = sh.player.pos()
    local x, z = px / Q, pz / Q
    -- on Simmons below the corner; on Sagan's south pavement west of it she came along Sagan
    local from_south = z < -10.5 and x > -11.0
    -- His run, by the ground covered (d metres): where he is and his heading.
    local hx, chase, path, ahead
    local R = 2.0
    if from_south then
        hx = math.max(-8.0, math.min(9.0, x + 1.0))
        ahead = r.off
        local zc = z + ahead
        local leg = r.lead
        local xs = hx - R - leg
        local arc = math.pi * R / 2
        path = function(d)
            if d <= leg then return xs + d, zc, 1024 end
            if d <= leg + arc then
                local a = (d - leg) / R
                return hx - R + R * math.sin(a), zc + R - R * math.cos(a), (1024 - math.floor(a / (2 * math.pi) * 4096)) % 4096
            end
            return hx, zc + R + (d - leg - arc), 0
        end
        chase = { x = hx, z = z + 14.0 }
    else
        hx = math.max(-8.5, math.min(9.0, x + r.off))
        ahead = 0
        local z0 = z - r.lead
        path = function(d) return hx, z0 + d, 0 end
        chase = { x = C2.CHASE.x, z = C2.CHASE.z }
    end
    local LONGEST = 40.0  -- metres: long gone into the fog by then
    C2.clear_monsters()
    sh.player.freeze(true)
    local sx, sz, sh0 = path(0)
    local harry = C2.harry(sx, sz, sh0)
    local function harry_where(t) return path(math.min(r.speed * t, LONGEST)) end
    local function harry_at(t)
        local hx2, hz, facing = harry_where(t)
        C2.place(harry, hx2, hz, facing, math.min(r.speed * t, LONGEST))
        C2.turn_to(hx2, hz, 40)
    end
    wait_frames(2)  -- a spawned character starts on its next tick
    C2.bars(true)
    -- the shots look from her place along the way she looks: at where he crosses in front of her
    local fx, fz = C2.unit(hx - x, ahead)
    local ran = 0
    -- over her left shoulder, the camera turning with him: its eye on him wherever he runs
    local function follow(t)
        local c = C2.along(x, z, fx, fz, -2.5, -0.7, -1.7, 0, 0, 0)
        local hx2, hz = harry_where(t)
        return c[1], c[2], c[3], hx2, -1.0, hz
    end
    local skipped = C2.film {
        -- a man comes out of the fog and runs away north
        -- (5.4 s: the 18.4 m of his path that 4.6 s showed before his run was slowed)
        { cam = follow, hold = 5.4, run = function(t) ran = t; harry_at(t) end },
        -- her face as she knows him: his name, after him into the fog
        { cam = C2.along(x, z, fx, fz, 1.15, 0.3, -1.55, x, -1.5, z), line = "c2_wall_1",
          run = function(t) harry_at(ran + t) end },
    }
    if alive(harry) then sh.entity.remove(harry) end
    set("harry_seen")
    advance("saw_harry")
    -- Green Lion Antiques is up the street he ran: her circle there (on her map, no screen: she is running)
    tick_marks("mark_antique")
    set("mark_antique")
    if skipped then
        C2.bars(false)
        return
    end
    -- ahead of her, a little to the side, looking back at her as she breaks into a run after him
    local cx, cz = C2.unit(chase.x - x, chase.z - z)
    C2.run_after(chase.x, chase.z, 2.4, C2.along(x, z, cx, cz, 6.5, 1.6, -1.45, x + cx * 1.5, -1.1, z + cz * 1.5))
    C2.bars(false)
end
sh.hooks.on("game.tick", function()
    if busy or quiet > 0 or not is("as_cybil") or sh.map.name() ~= "map2_s02" or sh.game.cutscene() then return end
    if is("harry_seen") or not reached("drain_key") or reached("c2_done") then return end
    local x, _, z = sh.player.pos()
    if x > m(C2.CORNER.line) and x < m(24) and z > m(-16) and z < m(14) then scene(C2.harry_seen) end
end, { id = "harry_seen_line" })

-- The second sight of him. Up Simmons Street, below Green Lion Antiques: ahead of her his shape runs on up the
-- street, bears right in one even curve and runs straight across the pavement into the shop's open door, which shuts
-- behind him. His path (C2.shop_run) keeps clear of the kerb, the lamp post and the door frame (each step checked
-- with sh.world.walkable against the map's walls); he runs as at the corner (3.4 m/s) and his heading is the
-- path's, so he neither slides nor snaps round. He is gone the moment he is in the doorway. Three shots: over her
-- shoulder up the street, at the shop's door as he goes in, her face. The shop is open from here, Harry inside at
-- the cabinet (the game's scene there begins after his push of it).
C2.SHOP_RUN = { x = 5.5, z0 = 97.5, turn_z = 101.3, radius = 2.0, door_x = 15.05, speed = 3.4 }
-- Where he is t seconds into his run, his heading, and whether he has reached the doorway.
function C2.shop_run(t)
    local r = C2.SHOP_RUN
    local d = t * r.speed
    local up = r.turn_z - r.z0
    local arc = math.pi * r.radius / 2
    if d <= up then return r.x, r.z0 + d, 0, false end
    d = d - up
    if d <= arc then
        local a = math.pi - d / r.radius  -- from due west of the curve's centre round to due north of it
        local cx, cz = r.x + r.radius, r.turn_z
        return cx + r.radius * math.cos(a), cz + r.radius * math.sin(a),
               math.floor((d / arc) * 1024) % 4096, false
    end
    d = d - arc
    local x = r.x + r.radius + d
    return math.min(x, r.door_x), r.turn_z + r.radius, 1024, x >= r.door_x
end
function C2.harry_into_shop()
    local s, d, r = C2.SHOP, C2.SHOP_DOOR, C2.SHOP_RUN
    C2.clear_monsters()
    sh.player.freeze(true)  -- she stops where she is (never moved), her eyes on him
    local px, _, pz = sh.player.pos()
    s = { x = px / Q, z = pz / Q }
    local harry = C2.harry(r.x, r.z0, 0)
    local inside, opened, shut_at = false, false, nil
    local function harry_at(t)
        if inside then
            if shut_at and t >= shut_at then
                shut_at = nil
                sh.sfx_flags_play("door_close_0", m(d.x), m(-1.2), m(d.z), 128, 0)
            end
            return
        end
        local x, z, facing, there = C2.shop_run(t)
        if not opened and x >= d.x - 1.2 then  -- his hand on the door as he reaches it
            opened = true
            sh.sfx_flags_play("door_open_0", m(d.x), m(-1.2), m(d.z), 128, 0)
        end
        if there then
            inside = true
            shut_at = t + 0.7
            if alive(harry) then sh.entity.remove(harry) end
            return
        end
        C2.place(harry, x, z, facing, math.min(t, 9) * r.speed)
        C2.turn_to(x, z, 40)
    end
    wait_frames(2)
    C2.bars(true)
    local fx, fz = C2.unit(r.x + 2.0 - s.x, r.turn_z + 1.0 - s.z)
    local run_t = 0
    local skipped = C2.film {
        -- over her left shoulder, up the street: his shape runs on ahead and bears right towards the shops, the
        -- camera's eye on him
        { cam = function(t)
                local c = C2.along(s.x, s.z, fx, fz, -1.5, -0.6, -1.75, 0, 0, 0)
                local hx, hz = C2.shop_run(t)
                return c[1], c[2], c[3], hx, -1.0, hz
            end, hold = 2.35, run = function(t) run_t = t; harry_at(t) end },  -- the cut where it was: 8 m into his run
        -- from up the street, across from the shops, its eye on him: he runs along the pavement to the shop's open
        -- door and in
        { cam = function(t)
                local hx, hz = C2.shop_run(run_t + t)
                return 7.2, -1.6, 107.4, hx, -1.1, hz
            end, hold = 2.8, run = function(t) harry_at(run_t + t) end },
        -- the door shuts; her face, turned to it
        { cam = C2.along(s.x, s.z, fx, fz, 1.2, 0.35, -1.55, s.x, -1.5, s.z), line = "c2_shop",
          run = function(t) harry_at(99 + t) end },
    }
    if alive(harry) then sh.entity.remove(harry) end
    if skipped or not inside then sh.sfx_flags_play("door_close_0", m(d.x), m(-1.2), m(d.z), 128, 0) end
    set("harry_into_shop")
    set("M2S02_AntiqueShopOpen")
    set("M4S01_CabinetPushed")  -- Harry is inside, at the cabinet
    C2.bars(false)
end
sh.hooks.on("game.tick", function()
    if busy or quiet > 0 or not is("as_cybil") or sh.map.name() ~= "map2_s02" or sh.game.cutscene() then return end
    if is("harry_into_shop") or not reached("saw_harry") or reached("c2_done") then return end
    local x, _, z = sh.player.pos()
    if z > m(C2.SHOP.line) and z < m(104) and x > m(-12) and x < m(12) then scene(C2.harry_into_shop) end
end, { id = "harry_into_shop_line" })

-- Into the shop after him: the game's way in is a walk-in warp at the shop's door on the street (event 6, a 2 m box
-- at point 3) to the steps down to it (the far corner of the map, point 4), and there a door of the player's (event
-- 11) into Green Lion Antiques, whose scene with Harry then begins at the sound of a door: a door twice. Hers the
-- first time, with Harry inside: as she steps up to the shop's door on the street the picture fades and she is taken
-- straight into the shop (the game's own landing of that door, point 8), where the scene begins; the only door heard
-- is the scene's. A save made on the steps before the scene goes in from there the same way. After the scene the way
-- in and out is the game's.
C2.SHOP_STEPS = { x0 = -226.0, x1 = -212.0, z0 = 103.0, z1 = 113.0 }  -- map2_s02: the steps down to the shop's door
C2.SHOP_LANDING = 8  -- map2_s02 point 8: inside Green Lion Antiques, at its door
function C2.into_shop()
    -- the game's own warp at the door got there first (a run straight into its box): it takes her to the steps, and
    -- the steps take her in
    if sh.event.sys_state() ~= 0 then return end
    sh.player.freeze(true)
    fade_out()
    -- Stopped out of a run she slides on a little, into the game's own box at the door (from x 13.5): in the dark
    -- she is put back a step before it, or the game's warp there would start together with her map change.
    local px, py, pz = sh.player.pos()
    if px > m(C2.SHOP_DOOR.x - 1.9) and px < m(C2.SHOP_DOOR.x + 2.0) then
        sh.player.set_pos(m(C2.SHOP_DOOR.x - 1.9), py, pz)
    end
    load_map(MAP.map4_s01, C2.SHOP_LANDING)
    -- The scene lasts until the shop has loaded. Ended here, its trigger below would start it again on the frames
    -- before the map changes, and that second one would end inside the shop, a second and a half into the game's
    -- scene there: letting the player go then starts the game's scene over, with a second Harry beside the first.
    -- The map change starts only while the player is free; the pad does not move her meanwhile (scene_hold,
    -- chara/Harry/behavior.lua; every map load clears it), or a step on with the run held took her into the game's
    -- own warp at the door instead.
    set("scene_hold")
    sh.player.freeze(false)
    for _ = 1, 30 * 10 do
        if sh.map.name() ~= "map2_s02" then return "held" end
        wait_frames(1)
    end
    set("scene_hold", false)
end
sh.hooks.on("game.tick", function()
    if busy or not is("as_cybil") or sh.map.name() ~= "map2_s02" or sh.game.cutscene() then return end
    if not is("harry_into_shop") or is("M4S01_AntiqueShopCybilCutsceneDone") then return end
    local x, _, z = sh.player.pos()
    local d, t = C2.SHOP_DOOR, C2.SHOP_STEPS
    -- well before the game's box (x 13.5 to 15.5, z 102 to 104), so the warp to the steps does not start even out
    -- of a run (4 m/s, and her scene holds her a tick or two after the line is crossed)
    local at_door = x > m(d.x - 3.2) and x < m(d.x + 0.6) and z > m(d.z - 1.7) and z < m(d.z + 1.1)
    local on_steps = x > m(t.x0) and x < m(t.x1) and z > m(t.z0) and z < m(t.z1)
    if at_door or on_steps then scene(C2.into_shop) end
end, { id = "into_the_shop" })

-- The station, as she comes in by the street's door: nobody. Three shots of the empty lobby, her look round it,
-- then her first thoughts.
local function chapter_2_station()
    if reached("station") then return end
    scene(function()
        local x, z = C2.LOBBY.x, C2.LOBBY.z
        sh.player.freeze(true)
        player_at(x, z, 0)
        objective(nil)  -- she is at the station: its circle becomes a check mark
        wait_frames(10)
        C2.bars(true)
        C2.looking = false
        C2.film {
            -- high in the far corner of the lobby: the empty room, she in the doorway
            { cam = { -23.15, -2.35, 19.7, x, -1.0, z }, to = { -22.95, -2.25, 19.5, x, -1.05, z + 0.2 },
              move = 3.5, hold = 3.2 },
            -- before her, her face and shoulders: she looks round the room
            { cam = { x + 0.35, -1.55, z + 1.25, x, -1.5, z }, hold = 4.6,
              start = function() C2.looking = cybil_anim.play("look_around") end,
              run = function(t) C2.look_round(t, 0) end },
            -- behind her, into the room: the desk, the dispatch window, nobody
            { cam = { x - 0.45, -1.7, z - 0.75, x + 1.2, -1.2, z + 3.2 }, line = "c2_station",
              start = function() sh.entity.set_rotation(0, 0, 0, 0) end },
            { cam = { -22.95, -2.25, 19.5, x, -1.05, z + 0.2 }, line = "c2_station_2" },
            { cam = { x + 0.35, -1.55, z + 1.25, x, -1.5, z }, line = "c2_case_intent" },
        }
        if cybil_anim.playing() then cybil_anim.stop() end
        sh.entity.set_rotation(0, 0, 0, 0)
        C2.bars(false)
        advance("station")
    end)
end

-- A camera placed from where she stands and the way she faces: `fwd` metres ahead of her, `right` to her right, at
-- height y, looking at the point `lfwd` ahead, `lright` to her right, at height ly.
function C2.rig(fwd, right, y, lfwd, lright, ly)
    local px, _, pz = sh.player.pos()
    local a = sh.player.facing() / 4096 * 2 * math.pi
    local fx, fz, rx, rz = math.sin(a), math.cos(a), math.cos(a), -math.sin(a)
    local x, z = px / Q, pz / Q
    return { x + fx * fwd + rx * right, y, z + fz * fwd + rz * right,
             x + fx * lfwd + rx * lright, ly, z + fz * lfwd + rz * lright }
end

-- Her call over the transmitter, a small scene as she steps up to the desk: an event of the script (sh.event.run),
-- so the world stands still and the skip button ends it, as in the mod's other scenes. The game's own cinematic bars
-- come in (sh.cutscene_border: 18 fades them in with their slight zoom, 22 out, about a second each), the camera
-- holds two shots of her at the desk. She takes her radio from her belt and holds it at her mouth for her call
-- (radio_raise), lowers it a little listening to the static (radio_listen) for her remark, and puts it back
-- (radio_put_back) as the bars go and the play camera comes back to her where she stands.
-- She stands at STATION_RADIO facing the dispatch window in the wall to the north, the front counter running east
-- from it; the shots are places of the room (metres, y down from the floor at 0).
local function radio_call()
    local TRANSMITTER, DISPATCH_STATIC, CALL_OUTRO = C2.TRANSMITTER, C2.DISPATCH_STATIC, C2.CALL_OUTRO
    set("radio_called")
    local x, z = STATION_RADIO.x, STATION_RADIO.z
    local facing = math.floor(math.atan(TRANSMITTER.x - x, TRANSMITTER.z - z) / (2 * math.pi) * 4096) % 4096
    local started, shot, shot_time, static_on, skipped = false, nil, 0, false, false
    local function cam(cx, cy, cz, lx, ly, lz)
        sh.camera_pos(cx, cy, cz, 0, 0, 0, 0, 0, 0, 0, true)
        sh.camera_look(lx, ly, lz, 0, 0, 0, 0, 0, 0, 0, true)
    end
    -- the shots, moving slowly: k runs from 0 to 1 over the first seconds of the shot
    local function first_shot(k)  -- from the lobby to the east: she in profile at the window, closing in
        cam(x + 1.7 - 0.35 * k, -1.45, z + 0.1, x - 0.1, -1.4, z + 0.45)
    end
    local function second_shot(k)  -- close, from beside the window: her face as the static answers
        cam(x + 0.95 - 0.15 * k, -1.5, z + 1.05 - 0.1 * k, x - 0.05, -1.5, z + 0.05)
    end
    local function static(on)
        if on == static_on then return end
        static_on = on
        if on then
            sh.sound.fade(DISPATCH_STATIC, 0)
            sh.sound.play(DISPATCH_STATIC, 0, 0)
            sh.sound.fade(DISPATCH_STATIC, 1, 0.4)
        else
            sh.sound.fade(DISPATCH_STATIC, 0, 0.6, true)
        end
    end
    local function event()
        if not started then
            started = true
            sh.event_step_set(0, 0)
        end
        local step = sh.event_step_get(0)
        if step >= 1 and step < CALL_OUTRO and sh.input_action("skip", 1) then
            event_jump(CALL_OUTRO)
            step = CALL_OUTRO
            skipped = true
        end
        -- the event camera is set again every tick while a shot lasts
        shot_time = shot_time + sh.delta_time_get() / Q
        if shot and step < CALL_OUTRO then shot(math.min(1, shot_time / 6)) end
        if step == 0 then
            sh.player_freeze(true)
            -- she steps onto her place at the counter as the first shot cuts in
            local _, py = sh.player.pos()
            sh.player.set_pos(m(x), py, m(z))
            sh.entity.set_rotation(0, 0, facing, 0)
            sh.cutscene_border(BARS_IN)
            shot, shot_time = first_shot, 0
            shot(0)
            cybil_anim.play("radio_raise", { blend_in = 0.25, hold = true })  -- at her mouth after 1.2 s
            sh.event_step_increment(0)
        elseif step == 1 then  -- the bars come in while she raises her radio
            sh.event_wait_timer(5325, false)
        elseif step == 2 then  -- her call, the radio at her mouth
            sh.event_msg(false, key("c2_transmit_1"), 0, 0, 0, false)
        elseif step == 3 then  -- the second shot: the static, the radio lowered a little
            shot, shot_time = second_shot, 0
            shot(0)
            static(true)
            cybil_anim.play("radio_listen", { blend_in = 0, hold = true })
            sh.event_step_increment(0)
        elseif step == 4 then
            sh.event_wait_timer(3277, false)  -- 0.8 s of static alone
        elseif step == 5 then
            sh.event_msg(false, key("c2_radio"), 0, 0, 0, false)
        elseif step == CALL_OUTRO then  -- the bars go, the play camera comes back, the radio goes back on her belt
            static(false)
            sh.cutscene_border(BARS_OUT)
            sh.camera_auto_return(true)  -- a cut back to the play camera: a glide would pass through her
            if skipped then  -- from anywhere in the call: back to her stand, her own hand again
                cybil_anim.stop(0.3)
                sh.held_item_prev()
            else
                cybil_anim.play("radio_put_back", { blend_in = 0 })
            end
            sh.event_step_increment(0)
        elseif step == CALL_OUTRO + 1 then
            sh.event_wait_timer(4096, false)
        elseif cybil_anim.playing() then  -- the radio back on her belt before she moves
            return false
        else
            sh.player_freeze(false)
            return true
        end
        return false
    end
    sh.player.freeze(false)  -- an event starts only while the player is free
    if not sh.event.run(event) then
        lines("c2_transmit_1", "c2_radio")
    else
        for _ = 1, 30 * 120 do
            wait_frames(1)
            if not sh.event.running() then break end
        end
    end
    quiet = 12
end
spot("map2_s04", { x = STATION_RADIO.x, z = STATION_RADIO.z, r = 0.8, label = "dispatcher's desk: the radio call",
    when = function() return reached("station") and not is("radio_called") end,
    run = radio_call })

-- The second hall (STATION below): the high counter in its middle is the evidence table: the case file, the log and
-- the bolt cutters. The bolt cutters there are hers to take at any time (the station's ways out stay shut until she
-- has them: the chained fence in the sewers is hers to cut, as Harry later finds it); the drain key of older saves did
-- the same.
-- The counter runs along z (x -52.66 to -52.34, its top at 1.4 m); she works at it from either side, `east` in the
-- aisle by the partition, `west` in the hall, facing it where the cutters lie. Cameras are places of the room (metres,
-- y down from the floor at 0).
C2.TABLE = {
    east = {
        STAND = { x = -52.03, z = -20.9 }, FACING = 3072,
        -- from the aisle, at her right: she and the counter
        SIDE = { -51.36, -1.86, -19.86, -52.12, -1.36, -20.93 },
        SIDE_TO = { -51.42, -1.83, -19.92, -52.14, -1.35, -20.93 },
        OVER = { -51.5, -2.3, -20.45, -52.49, -1.38, -20.86 },        -- over her right shoulder onto the cutters
        -- the reading, from above her head down onto her hands and the papers: it starts at ABOVE and rises RISE
        -- metres, ever slower (two thirds of the way in RISE_TIME seconds), drawing back BACK and aside SIDEWAYS
        ABOVE = { -51.8, -2.5, -20.88, -52.47, -1.4, -20.87 }, RISE = 0.7, RISE_TIME = 16, BACK = 0.25, SIDEWAYS = 0.2,
        FACE = { -53.2, -1.66, -20.6, -51.93, -1.5, -20.9 },          -- from across the counter: her face
    },
    west = {
        STAND = { x = -52.97, z = -20.9 }, FACING = 1024,
        SIDE = { -53.75, -1.86, -21.95, -52.87, -1.36, -20.87 },
        SIDE_TO = { -53.69, -1.83, -21.89, -52.85, -1.35, -20.87 },
        OVER = { -53.49, -2.3, -21.35, -52.5, -1.38, -20.84 },
        ABOVE = { -53.19, -2.5, -20.92, -52.52, -1.4, -20.87 }, RISE = 0.7, RISE_TIME = 16, BACK = -0.25, SIDEWAYS = -0.2,
        FACE = { -51.79, -1.66, -21.2, -53.06, -1.5, -20.9 },
    },
}
local function evidence_table(side)
    if is("cutters_taken") or is("drainkey_taken") then
        lines("c2_table")
        return
    end
    local T = C2.TABLE[side]
    local function at_the_table()
        sh.player.freeze(true)
        local _, py = sh.player.pos()
        sh.player.set_pos(m(T.STAND.x), py, m(T.STAND.z))
        sh.entity.set_rotation(0, 0, T.FACING, 0)
        sh.held_item_hide()  -- both her hands are on the table: her weapon is put away meanwhile
    end
    local function straighten()  -- her hands off the table, back to her stand, before she is free again
        if cybil_anim.playing() then
            cybil_anim.stop(0.35)
            for _ = 1, 30 do
                wait_frames(1)
                if not cybil_anim.playing() then break end
            end
        end
        sh.held_item_show()
    end
    -- a small scene in the bars: from beside her as she goes through what lies on the table (counter_search, her hands
    -- left resting on it), then over her shoulder onto the cutters
    at_the_table()
    C2.bars(true)
    cybil_anim.play("counter_search", { hold = true })
    local skipped = C2.film {
        { cam = T.SIDE, to = T.SIDE_TO, move = 5.0, hold = 5.2, line = "c2_table" },
        { cam = T.OVER, line = "c2_table_cutters" },
    }
    straighten()
    C2.bars(false)
    if skipped then wait(0.6) end
    if take("cutters") then
        advance("drain_key")
        -- What she reads there: the narcotics case of a colleague, never closed, the thread she follows to the
        -- resort; and under it the evidence log, whose last entry sends her to the storm drain. Her hands go back
        -- to the papers; the camera looks down on them from above her and slowly rises; then her face for what she
        -- makes of it.
        at_the_table()
        C2.bars(true)
        cybil_anim.play("counter_search", { hold = true, speed = 2.2 })
        local clock = 0
        local function above()
            clock = clock + math.max(math.min(sh.delta_time_get() / Q, 0.1), 1 / 60)
            local k = 1 - math.exp(-clock / T.RISE_TIME * 1.1)
            local a = T.ABOVE
            return a[1] + T.BACK * k, a[2] - T.RISE * k, a[3] + T.SIDEWAYS * k, a[4], a[5], a[6] + T.SIDEWAYS * k
        end
        C2.film {
            { cam = above, line = "c2_case_1" },
            { cam = above, line = "c2_case_2" },
            { cam = above, line = "c2_case_5" },
            { cam = above, line = "c2_case_3" },
            { cam = above, line = "c2_log_1" },
            { cam = above, line = "c2_log_2" },
            { cam = T.FACE, line = "c2_case_4", start = function() cybil_anim.stop(0.5) end },
            { cam = T.FACE, line = "c2_log_3" },
        }
        straighten()
        C2.bars(false)
        advance("case")
    end
end
-- The second hall of the station, a room of the mod's own on map2_s04, south of the back office (its models, walls,
-- camera zones and weather in maps/map2_s04 of the mod, its room in rooms.json, its place on the paper map in
-- menu/map_screen.json). The way in is the back office's north door (point 6, the game's jammed door, event 21, shut
-- for her in maps/map2_s04/map.json) to the south door of the hall; the glass doors on the west side are the
-- station's back way out to Central Silent Hill (map2_s02 point 32, the game's jammed door, event 34, shut for her in
-- maps/map2_s02/map.json): locked from the street until she has unlocked them from the inside, and like the front door
-- shut for her until she has the cutters. The other three doors are jammed.
-- Each door as PASSAGE.door has it: its place and front (it answers from that side only), and where she comes out.
STATION = {
    IN = { x = -244121, z = 95436, heading_q8 = 128, half_width_q4 = 9, to = { -54.24, -25.4, 0 } },
    BACK = { x = m(-54.24), z = m(-26.106), heading_q8 = 0, half_width_q4 = 9, to = { -59.6, 22.6, 2048 } },
    OUT = { x = m(-57.615), z = m(-22.83), heading_q8 = 64, half_width_q4 = 14 },
    STREET = { x = -444825, z = 86016, heading_q8 = 192, half_width_q4 = 16 },
    LANDING_OUT = 1,   -- map2_s04 point 1, unused by the map (maps/map2_s04/map.json of the mod): before the street door
    LANDING_IN = 46,   -- map2_s02: the point of the mod's own event there (maps/map2_s02/mod_events.json), inside it
    COUNTER = { east = { x = m(-52.34), z = m(-20.85), heading_q8 = 64, half_width_q4 = 8 },
                west = { x = m(-52.66), z = m(-20.85), heading_q8 = 192, half_width_q4 = 8 } },
    JAMMED = {
        { "aisle door", { x = m(-50.2), z = m(-26.106), heading_q8 = 0, half_width_q4 = 9 } },
        { "north door", { x = m(-55.446), z = m(-14.079), heading_q8 = 128, half_width_q4 = 9 } },
        { "east door", { x = m(-53.776), z = m(-17.25), heading_q8 = 192, half_width_q4 = 9 } },
    },
    CHAIRS = { x = m(-50.155), z = m(-21.2) },  -- the canisters before the two wheelchairs
}
for side, d in pairs(STATION.COUNTER) do
    door("map2_s04", d, { label = "evidence counter: bolt cutters (" .. side .. ")",
                          run = function() evidence_table(side) end })
end
door("map2_s04", STATION.IN, { label = "station: into the second hall",
    run = function() PASSAGE.through(STATION.IN) end })
door("map2_s04", STATION.BACK, { label = "station: back to the office",
    run = function() PASSAGE.through(STATION.BACK) end })
door("map2_s04", STATION.OUT, { label = "station: the back way out", run = function()
    if not is("station_door_open") then
        refuse({ key("c2_exit_table") })
        return
    end
    if not is("station_back_open") then
        door_answer(STATION.OUT, "door_unlocked", "common.unlocked")
        set("station_back_open")
        sh.player.freeze(true)
    end
    HOSP.door_sound(STATION.OUT, "map2_s02")
    load_map(MAP.map2_s02, STATION.LANDING_OUT)
end })
door("map2_s02", STATION.STREET, { label = "station: the back door from the street", run = function()
    if not is("station_back_open") then
        door_answer(STATION.STREET, "door_locked", "common.locked")
        return
    end
    HOSP.door_sound(STATION.STREET, "map2_s04")
    load_map(MAP.map2_s04, STATION.LANDING_IN)
end })
for _, j in ipairs(STATION.JAMMED) do
    door("map2_s04", j[2], { label = "second hall: " .. j[1], run = function()
        door_answer(j[2], "door_jammed", "common.lock_jammed")
    end })
end
-- The two bound figures in the wheelchairs behind the canisters: what she thinks of it, the world stopped.
spot("map2_s04", { x = STATION.CHAIRS.x / Q, z = STATION.CHAIRS.z / Q, r = 0, look = true,
    label = "second hall: the wheelchairs", point = STATION.CHAIRS, reach = m(1.3),
    run = function() refuse({ key("c2_chairs_1"), key("c2_chairs_2"), key("c2_chairs_3") }) end })

-- The station's door to the street (the game's event 15 at point 4, shut for her in maps/map2_s04/map.json until
-- station_door_open): before the cutters she turns back to look for the evidence in the second hall, where Rourke's file is too.
door("map2_s04", { x = -81920, z = 65536, heading_q8 = 0, half_width_q4 = 16 }, { label = "station door (shut before the cutters)",
    when = function() return not is("station_door_open") end,
    run = function() refuse({ key("c2_exit_table") }) end })

-- Things she reads, as she reads the work order: in the back office the chalkboard and the memo on the desk (the
-- game's examine points, with the game's own pictures and messages, her thoughts after them), the trash can and the
-- mailbox note. Play fades straight to its picture on the whole screen: the game's own `tim`, or the mod's
-- convert/textures/cybil_story/<name>.png (`picture`, the same in every language, lent in place of the game's
-- `lent`): the picture covers the view, so no camera is set on the thing. `game_msg`, a message of the game, comes
-- over it first, then her pages in her language, silent; the action button turns a page, the skip or the cancel
-- button ends the reading, and the picture fades back to play. Without the picture the pages show over play, she
-- turned to `face` when it has one.
-- An event of the script (sh.event.run): the world stands still. In a scene.
local function reading(def)
    local pictured = not def.picture or sh.assets.replace(def.lent, def.picture) == 1
    local lent = pictured and def.picture
    local shown = {}
    if def.game_msg then shown[1] = def.game_msg end
    for _, name in ipairs(def.pages) do shown[#shown + 1] = key(name) end
    local done = 4 + #shown  -- the step after the last page (the skip button jumps here)
    local started, last, ticks = false, -1, 0
    local function event()
        if not started then
            started = true
            sh.event_step_set(0, 0)
        end
        local step = sh.event_step_get(0)
        -- a fade takes half a second: one still waited for after ten has gone wrong, and the reading goes on rather
        -- than hold the world for good
        if step ~= last then last, ticks = step, 0 else ticks = ticks + 1 end
        if ticks > 300 and (step == 1 or step == 3 or step == done or step == done + 1) then
            sh.log(1, "cybil_story: a fade of the reading did not end, step " .. step)
            event_jump(step + 1)
            step = step + 1
        end
        -- the skip or the cancel button ends the reading from a page only: a fade under way runs to its end first
        if step > 3 and step < done and (sh.input_action("skip", 1) or sh.input_action("cancel", 1)) then
            event_jump(done)
            step = done
        end
        if step == 0 then
            sh.player_freeze(true)
            if pictured then sh.overlay_screen_set(0, def.tim, false) end
            sh.event_step_increment(0)
        elseif step == 1 then  -- play fades out
            if pictured then sh.event_step_increment_after_fade(2, true, 0, 0, false) else sh.event_step_increment(0) end
        elseif step == 2 then
            if pictured then sh.overlay_screen_set(1, 0, false) else sh.event_step_increment(0) end
        elseif step == 3 then  -- the picture fades in
            if pictured then
                sh.overlay_screen_set(2, 0, false)
                sh.event_step_increment_after_fade(2, false, 0, 0, false)
            else
                sh.event_step_increment(0)
            end
        elseif step < done then  -- a page; the message step turns to the next when it closes
            if pictured then sh.overlay_screen_set(2, 0, false) end
            sh.event_msg(false, shown[step - 3])
        elseif step == done then  -- the picture fades out
            if pictured then
                sh.overlay_screen_set(2, 0, false)
                sh.event_step_increment_after_fade(2, true, 0, 0, false)
            else
                sh.event_step_increment(0)
            end
        elseif step == done + 1 then  -- play fades back in
            if pictured then
                if lent then sh.assets.restore(def.lent) end
                sh.event_step_increment_after_fade(2, false, 0, 0, false)
            else
                sh.event_step_increment(0)
            end
        else
            sh.player_freeze(false)
            return true
        end
        return false
    end
    sh.player.freeze(false)  -- an event starts only while the player is free
    if not sh.event.run(event) then
        if lent then sh.assets.restore(def.lent) end
        talk(def.face, table.unpack(def.pages))
        return
    end
    for _ = 1, 30 * 120 do
        wait_frames(1)
        if not sh.event.running() then break end
    end
    if lent then sh.assets.restore(def.lent) end
    quiet = 12
end

local CHALKBOARD = {
    face = { x = -57.5, z = 19.0 },  -- map2_s04, the chalkboard on the east wall
    tim = "TIM/PLCSBORD.TIM", game_msg = "map2_s04.theres_something_on_it",
    pages = { "c2_board_1", "c2_board_2", "c2_board_3" },
}
local MEMO_PAD = {  -- map2_s04, the west end of the back office's table
    tim = "TIM/PLCSMEMO.TIM", game_msg = "map2_s04.theres_a_memo_on_the",
    pages = { "c2_memo_1", "c2_memo_2", "c2_memo_3", "c2_memo_4" },
}
HARRY_ONLY.MapEvent_PoliceChalkboardInspect = function()
    reading(CHALKBOARD)
    set("M2S04_SeenPoliceChalkboard")
end
-- The memo's lead to Alchemilla (Gucci's medical records) circles the hospital on her map: a side story, shown beside her objective, not
-- instead of it (present_marks, not objective: nothing else is ticked). It gets its check once she has looked into
-- the trash can and read the whiteboard inside (HOSP.studied).
-- The shotgun of the back office's table lies across the memo pad (the game's event 16 at x -60.4, z 18.4): the shotgun
-- comes first. While it lies there the action button there offers the shotgun (from the memo's look too) and the memo
-- is not read; taking it reads the memo at once (item.picked); later the same place reads the memo again.
for i, p in ipairs(PICKUPS) do
    if p[1] == "map2_s04" and p[2] == "Shotgun" then MEMO_PAD.shotgun = i end
end
function MEMO_PAD.read()
    reading(MEMO_PAD)
    if not is("mark_hospital") then
        present_marks({ "mark_hospital" })
        set("mark_hospital")
        HOSP.studied()
    end
end
HARRY_ONLY.MapEvent_PoliceMemoInspect = function()
    if MEMO_PAD.auto then return end  -- the reading the shotgun's taking starts is still to come
    if MEMO_PAD.shotgun and not is("pickup_" .. MEMO_PAD.shotgun) then
        -- the game's look at the memo answers the button before the pickup: it offers the shotgun instead
        sh.world.pickup_take("pickup_" .. MEMO_PAD.shotgun)
        return
    end
    MEMO_PAD.read()
end
sh.hooks.on("item.picked", function(ev)
    if not is("as_cybil") or sh.map.name() ~= "map2_s04" or ev.item ~= "Shotgun" and ev.item ~= "silenthill:Shotgun" then
        return
    end
    MEMO_PAD.auto = true
    scene(function()
        -- the pickup's prompt closes first
        while sh.event.sys_state() ~= 0 or sh.game.screen() ~= "InGame" do wait_frames(1) end
        local ok, err = pcall(MEMO_PAD.read)
        MEMO_PAD.auto = nil  -- whatever ended the reading: the memo pad reads again from its spot
        if not ok then error(err, 0) end
    end, true)
end, { id = "memo_after_shotgun" })

-- Her side story at the hospital entrance (map2_s02, the yard of room 15): bags of white powder dumped in the trash
-- can (maps/map2_s02/world_objects.json, CybilPowderBag*), seen from above in her picture of it, lent in place of the
-- doghouse note's as the mailbox note is. The look answers from any side of the can, as the game's examine points do
-- (its collision keeps her about 0.65 m from its middle). The first time the picture and what she makes of it, later
-- a short line.
local TRASH_CAN = {
    x = 145.5, z = -20.5,
    tim = "TIM/STKENNEL.TIM", lent = "convert/textures/TIM/STKENNEL.png",
    picture = "convert/textures/cybil_story/trash_can.png",
    pages = { "c2_trash_1", "c2_trash_2" },
}
spot("map2_s02", { x = TRASH_CAN.x, z = TRASH_CAN.z, r = 0, look = true, label = "hospital entrance: the trash can",
    point = { x = m(TRASH_CAN.x), z = m(TRASH_CAN.z) }, reach = m(1.1),
    run = function()
        if is("trash_read") then
            lines("c2_trash_again")
            return
        end
        reading(TRASH_CAN)
        set("trash_read")
        HOSP.studied()
        lines("c2_trash_3")
    end })

-- Her side story inside Alchemilla Hospital (map3_s01, the game's ground floor after Kaufmann). The yard's side door
-- (map2_s02 point 18, the game's jammed door, shut for her in maps/map2_s02/map.json) lets her in once the memo has
-- sent her to the hospital (mark_hospital); before that she has no time for it. It takes her into the entrance
-- corridor at the game's own door there (map3_s01 point 13, its jammed door shut for her in maps/map3_s01/map.json),
-- landing on point 1 of map2_s02 (unused by the map: the mod's copy of point 13, its paper map the town's: she has no plan of the
-- inside, and the map screen shows her at the hospital on the town's sheet, menu/map_screen.json); the same door
-- takes her back out to the yard (map3_s01 point 1, unused by the map: the mod's copy of map2_s02 point 18). In the corridor the
-- elevator has no power; every door but the office's is jammed (OFF_ROUTE); from the office (room 8) the game's door
-- takes her into the conference room (room 9), where the whiteboard on the wall is her reading: Kaufmann's dispensing
-- log. Her hospital mark gets its check once she has read it and looked into the trash can in the yard.
HOSP = {
    YARD_DOOR = { x = 606208, z = -47104, heading_q8 = 192, half_width_q4 = 8 },  -- map2_s02 point 18 (event 26)
    INSIDE = 1,                                                                    -- map2_s02: the landing inside
    ENTRANCE = { x = 75776, z = 118784, heading_q8 = 64, half_width_q4 = 9 },     -- map3_s01 point 13 (event 60)
    OUTSIDE = 1,                                                                   -- map3_s01: the landing in the yard
    -- the elevator's two fronts (points 11 and 12, the game's message events 31 and 29 shut for her)
    ELEVATOR = { { x = 95436, z = 114688, heading_q8 = 192, half_width_q4 = 19 },
                 { x = 94208, z = 108953, heading_q8 = 192, half_width_q4 = 3 } },
    -- the whiteboard on the north wall of the conference room (point 79, the game's message event 89 shut for her)
    BOARD = { x = 414105, z = 250265, heading_q8 = 128, half_width_q4 = 8 },
}
-- The door sounds of the game's own way between the street and the hospital, its front door (map2_s02 event 19 and
-- map3_s00's doors back: door_sounds.json set 2, of the base bank, loaded on every map): load_map, having no door
-- event, plays none of its own. The open plays at the door; the close where she stands half a second after the new
-- map comes up (at once it is lost under the load's silence).
-- (The set named hospital_door_open is the hospital elevator's, of map banks map3_s01 does not load.)
HOSP.OPEN, HOSP.CLOSE = "fog_door_open", "fog_door_close"
function HOSP.door_sound(d, to_map)
    sh.sfx_3d_at(HOSP.OPEN, d.x, select(2, sh.player.pos()) - m(1.0), d.z)
    HOSP.closing, HOSP.closing_time = to_map, 0
end
sh.hooks.on("game.tick", function()
    if not HOSP.closing or sh.map.name() ~= HOSP.closing or sh.game.screen() ~= "InGame" then return end
    HOSP.closing_time = HOSP.closing_time + sh.delta_time_get() / Q
    if HOSP.closing_time < 0.5 then return end
    HOSP.closing = nil
    local x, y, z = sh.player.pos()
    sh.sfx_3d_at(HOSP.CLOSE, x, y - m(1.0), z)
end, { id = "hospital_door_close" })
function HOSP.studied()
    if is("trash_read") and is("hboard_read") and not is("hospital_studied") then set("hospital_studied") end
    if is("mark_hospital") and is("hospital_studied") then set("mark_hospital_done") end
end
door("map2_s02", HOSP.YARD_DOOR, { label = "hospital: the side door from the yard", run = function()
    if not is("mark_hospital") then
        refuse({ key("refuse_time") })
        return
    end
    HOSP.door_sound(HOSP.YARD_DOOR, "map3_s01")
    load_map(MAP.map3_s01, HOSP.INSIDE)
end })
door("map3_s01", HOSP.ENTRANCE, { label = "hospital: out to the yard", run = function()
    HOSP.door_sound(HOSP.ENTRANCE, "map2_s02")
    load_map(MAP.map2_s02, HOSP.OUTSIDE)
end })
for _, d in ipairs(HOSP.ELEVATOR) do
    door("map3_s01", d, { label = "hospital: the elevator (no power)", run = function()
        refuse({ key("c2_hosp_elevator") })
    end })
end
-- The whiteboard: she turns square to the wall, the cinematic bars come in and the camera stands behind her right
-- shoulder, looking past her at the board while she reads it and thinks it over. Her monsters let go (they wait at
-- their places again: the doctor of the office next door would walk in on her held). `from` the camera the first shot
-- glides from (the walk's, below), else one behind her. A skipped reading counts as read. Later looks get a short
-- line.
function HOSP.read_board(from)
    sh.player.freeze(true)
    sh.entity.set_rotation(0, 0, (HOSP.BOARD.heading_q8 * 16 + 2048) % 4096, 0)
    C2.clear_monsters()
    C2.bars(true)
    wait_frames(2)
    local _, gy = sh.entity.position(0)
    local y = gy / Q
    local close = C2.rig(-0.9, 0.55, y - 1.7, 1.2, -0.15, y - 1.55)
    local shots = { { cam = from or C2.rig(-1.2, 0.65, y - 1.7, 1.2, -0.05, y - 1.45), to = close, move = 2.0,
                      hold = 1.0 } }
    for i = 1, 7 do shots[#shots + 1] = { cam = close, line = "c2_hboard_" .. i } end
    C2.film(shots)
    set("hboard_read")
    HOSP.studied()
    C2.bars(false)
end
door("map3_s01", HOSP.BOARD, { label = "hospital: Kaufmann's whiteboard", run = function()
    if is("hboard_read") then
        sh.player.freeze(true)
        sh.entity.set_rotation(0, 0, (HOSP.BOARD.heading_q8 * 16 + 2048) % 4096, 0)
        lines("c2_hboard_again")
        return
    end
    HOSP.read_board()
end })
-- The first time she comes into the conference room (by its one door, the game's landing at point 22) she walks by
-- herself along the north wall to the board and reads it: players passed it by. The game's scripted walk (an event
-- of the script, the world held, the skip button ends it) over these points (metres), a fixed shot from the room's
-- south-west corner on her and the board; the reading's first shot glides from it. Skipped, she stands at the board
-- and the reading counts as read, as a skipped reading does.
HOSP.WALK = { { 99.767, 60.53125 }, { 100.43, 60.50464 }, { 101.112, 60.5962 }, { 101.1011, 60.7991 } }
HOSP.ROOM_DOOR = { 98.6, 100.0, 60.2, 61.6 }  -- the box inside the door she comes in by
HOSP.WALK_CAM = { 98.3, -1.75, 57.9, 100.9, -1.15, 61.2 }  -- metres above her floor (y 0)
function HOSP.walk_to_board()
    while sh.event.sys_state() ~= 0 or sh.game.screen() ~= "InGame" do wait_frames(1) end
    wait_frames(15)
    set("hboard_walk")
    C2.clear_monsters()
    C2.bars(true)
    local _, gy = sh.entity.position(0)
    local c = HOSP.WALK_CAM
    local cam = { c[1], gy / Q + c[2], c[3], c[4], gy / Q + c[5], c[6] }
    local face = (HOSP.BOARD.heading_q8 * 16 + 2048) % 4096
    local started, ticks, skipped = false, 0, false
    sh.player.freeze(false)  -- an event starts only while the player is free
    local ok = sh.event.run(function()
        if not started then
            started = true
            sh.event_step_set(0, 0)
            sh.player_freeze(true)
        end
        ticks = ticks + 1
        sh.camera_pos(cam[1], cam[2], cam[3], 0, 0, 0, 0, 0, 0, 0, true)
        sh.camera_look(cam[4], cam[5], cam[6], 0, 0, 0, 0, 0, 0, 0, true)
        local step = sh.event_step_get(0)
        if ticks > 8 and sh.input_action("skip", 1) then skipped = true end
        if skipped or ticks > 30 * 15 then step = 3 end  -- never left waiting: a walk that cannot be made ends
        if step == 0 then
            sh.event_wait_player_stop()
        elseif step == 1 then
            for i, p in ipairs(HOSP.WALK) do sh.event_waypoint_set(true, 0, i - 1, face, m(p[1]), m(p[2])) end
            sh.event_step_increment(0)
        elseif step == 2 then
            sh.event_waypoint_player("walk_forward", #HOSP.WALK, false)
        else
            sh.player_freeze(false)
            return true
        end
        return false
    end)
    if ok then
        for _ = 1, 30 * 20 do
            wait_frames(1)
            if not sh.event.running() then break end
        end
    end
    if skipped or not ok then
        local last = HOSP.WALK[#HOSP.WALK]
        player_at(last[1], last[2], face)
        for _ = 1, 3 do
            wait_frames(1)
            if sh.event.sys_state() == DOG.PAUSED then sh.state_set(0) end
        end
    end
    if skipped then
        set("hboard_read")
        HOSP.studied()
        C2.bars(false)
        return
    end
    HOSP.read_board(cam)
end
spot("map3_s01", { x = 99.3, z = 60.9, r = 0, box = HOSP.ROOM_DOOR, label = "hospital: into the conference room",
    when = function() return not is("hboard_walk") and not is("hboard_read") end,
    run = function() HOSP.walk_to_board() end })

-- Chapter 1: the bloodied note in the mailbox by the service gate (world object CybilMailboxNote, in the mailbox of
-- the game's Key of [Scarecrow]), read as the back office's papers, over its picture in place of the doghouse note's.
-- It only tells how the gate came to be locked: no mark, no other way through. It can be read again.
local MAILBOX_NOTE = {
    x = 99.74561, z = -33.1487,
    tim = "TIM/STKENNEL.TIM", lent = "convert/textures/TIM/STKENNEL.png",
    picture = "convert/textures/cybil_story/mailbox_note.png",
    pages = { "c1_mailbox_note_1", "c1_mailbox_note_2" },
}
spot("map2_s00", { x = MAILBOX_NOTE.x, z = MAILBOX_NOTE.z, r = 0, look = true, label = "mailbox: bloodied note",
    point = { x = m(MAILBOX_NOTE.x), z = m(MAILBOX_NOTE.z) }, reach = m(1.0),
    run = function()
        if not is("mailbox_note_read") then talk(MAILBOX_NOTE, "c1_mailbox_look") end
        reading(MAILBOX_NOTE)
        set("mailbox_note_read")
    end })

-- Green Lion Antiques: the game's scene from her side (maps/map4_s01/events.lua): she is the player and comes in by
-- the door, Harry is the scene's other character. The game's warp after it (Harry into the passage) and his scene in
-- the room behind are not hers: their flags are taken as done.
local function chapter_2_antiques()
    set("M4S01_AfterCybilCutsceneWarpDone")
    set("M4S01_HoleDescentCutsceneDone")
    sh.player.flashlight(true)  -- the shop is dark: she comes in with her light on
end

-- After the meeting on the boat (maps/map6_s01/events.lua ends the game's scene as she goes out of the cabin onto
-- the deck and leaves the screen black): the picture comes back on her on the deck, at the door she came out of
-- (the game's landing of that door, map6_s01 point 3), Harry left inside with Dahlia.
local DECK_DOOR = { x = -60.0, z = 57.0 }
local SIREN = "siren"

-- The town shifts for a moment: the screen pulses dark, the siren of the game's opening wails
-- (sounds/cybil_story.json: the game's own sample as the alley plays it, looping; after_antiques fades it out).
local function shift()
    -- The fade takes its level off every colour (the console's subtractive fade), so in the dark shop a small level
    -- is already a deep dip: 0.3 of the range a second (Q12) gives 4 to 8 % in a pulse, and twice that brings it back.
    local PULSE_STEP = 1229
    sh.sound.fade(SIREN, 0)
    sh.sound.play(SIREN, 0, 0)  -- sh.sfx does not start a sound a mod names itself
    sh.sound.fade(SIREN, 1, 1.0)
    for i = 1, 6 do
        -- Her flashlight stays on: it is the shop's only light, and switching it off cut the picture to black.
        -- A dip, not a cut: sh.fade starts a fade over (a fade in from full black, a fade out from the full picture),
        -- the states 3 and 7 go on from the level the screen is at. A finished fade in clears the time step, so it
        -- is set for every pulse. Seconds, not ticks: the fade runs by the clock, so the dip is as deep at any
        -- frame rate.
        sh.screen_fade_timestep_set(PULSE_STEP)
        sh.screen_fade_status_set(3)
        wait((4 + (i % 3) * 2) / 30)
        sh.screen_fade_timestep_set(PULSE_STEP * 2)
        sh.screen_fade_status_set(7)
        wait((8 + (i % 2) * 6) / 30)
    end
    sh.screen_fade_status_set(0)  -- fully visible, the default fade speed back
    sh.player.flashlight(true)
end

function after_meeting()
    sh.player.freeze(true)
    sh.screen_fade_status_set(5)  -- black since the scene's end: it stays so until she stands on the deck
    look(true)
    -- the game's landing of that door: 0.4 m in front of its point, on the floor (the nearest ground there is the
    -- wheelhouse's roof)
    sh.player.set_pos(m(DECK_DOOR.x), 0, m(DECK_DOOR.z + 0.4))
    sh.entity.set_rotation(0, 0, 0, 0)
    sh.camera_auto_return(true)
    set("harry_gone_c4")
    set("boat_exit_open")  -- the passage's door to the pier (maps/map6_s01/map.json)
    wait_frames(3)
    sh.screen_fade_status_set(1)  -- a cut, as the game cuts between its shots: no fade
    talk(nil, "c4_after_1")
    advance("c4_done")
    objective("mark_manhole_park")
end

-- After her scene in Green Lion Antiques (maps/map4_s01/events.lua leaves the screen black, her at the cabinet and
-- Harry gone into the passage): the picture comes back with control hers; a moment later the town shifts and she
-- calls after him. Nobody answers.
-- map4_s01, the opening where the cabinet stood: on the shop's wall (x 178.0, the face the cabinet's own push event
-- answers from, point 6), 1 m wide, its front to the shop (+x)
local PASSAGE = { x = m(178.0), z = m(62.3), heading_q8 = 64, half_width_q4 = 8 }
local function after_antiques()
    fade_in()
    sh.player.freeze(false)
    wait(2.5)
    -- the town shifts: she stops where she is and calls into the passage
    sh.player.freeze(true)
    shift()
    set("central_night")  -- the siren is the night coming: the streets outside are dark from now on
    sh.spawn(function()  -- one slow wail, then it dies away
        wait(9.0)
        sh.sound.fade(SIREN, 0, 3.5, true)
    end)
    talk({ x = PASSAGE.x / Q, z = PASSAGE.z / Q }, "c2_siren", "c2_wall_1")
    set("harry_gone_c2")
end

-- The shop's door to the street before she has followed Harry: she stays (shop_door).
-- (the door's own point, map4_s01 point 10 of event 0)
door("map4_s01", { x = 745472, z = 241254, heading_q8 = 64, half_width_q4 = 6 },
    { label = "shop door (shut until the altar room)",
      when = function() return not is("shop_door_open") and is("M4S01_AntiqueShopCybilCutsceneDone") end,
      run = function() refuse({ key("c2_not_yet") }) end })
spot("map4_s01", { x = 180.0, z = 61.0, anywhere = true, label = "after the meeting with Harry",
    when = function() return is("M4S01_AntiqueShopCybilCutsceneDone") and not is("harry_gone_c2") end,
    run = after_antiques })
spot("map6_s01", { x = -40.0, z = 60.0, anywhere = true, label = "after the meeting on the boat",
    when = function() return is("M6S01_CybilDahliaCutsceneDone") and not is("harry_gone_c4") end,
    run = after_meeting })

-- The way Harry went. The game has no walk from the shop to the rooms behind the cabinet (it puts Harry there after
-- the scene): the passage's mouth takes her to the corridor behind it (the map's point 18) and the corridor's near
-- end back into the shop (point 3), as the game moves the player between the rooms of a map. The corridor's far end
-- takes her through the hole into the room with the altar the same way (point 4): the game's own warp there (event
-- 12) opens once and leaves the screen black for Harry's scene behind it, so it is his (maps/map4_s01/map.json). Each
-- of these is the game's own point there, answered the game's way (door_faces).
local CORRIDOR_END = { x = 759398, z = 407961, heading_q8 = 192, half_width_q4 = 8 }  -- the near end (point 18, event 11)
local CORRIDOR_DOOR = { x = 690585, z = 407961, heading_q8 = 64, half_width_q4 = 8 }  -- the far end (point 17, event 12)
local ALTAR_ROOM = { x = 176.4, z = 22.4, box = { 174.2, 178.6, 17.6, 25.3 } }  -- the room: its middle, its walls
local ALTAR = { x = 176.3, z = 19.9 }         -- the altar and its chalice (points 7 and 20)
local ALTAR_FRONT = { x = 722124, z = 80691, heading_q8 = 0, half_width_q4 = 11 }  -- the altar's front (point 20, event 23)
local HOLE = { x = 727040, z = 96665, heading_q8 = 192, half_width_q4 = 6 }  -- the hole she came in by (point 4, event 17)
-- The inscription on the room's east wall, "NO GOD", 1.3 m up at (177.52, 21.67): a strip along the wall in front of
-- it, 1.5 m wide, its front to the room (-x)
local NO_GOD = { x = 727120, z = 88749, heading_q8 = 192, half_width_q4 = 12 }
local ROOM_CHANGE = 6                         -- the game's change of room inside a map: to a point of the map

-- A change of room as the game makes it (its fade and its door sound), waited for. In a scene.
local function to_point(point)
    sh.player.freeze(false)  -- an event starts only while the player is free
    sh.map_event_set(ROOM_CHANGE, point, 0, -1)
    for _ = 1, 30 * 6 do
        wait_frames(1)
        if sh.event.sys_state() ~= 0 then break end
    end
    for _ = 1, 30 * 10 do
        if sh.event.sys_state() == 0 then break end
        wait_frames(1)
    end
end

door("map4_s01", PASSAGE, { label = "the passage behind the cabinet",
    when = function() return is("harry_gone_c2") end,
    run = function()
        if not reached("wall") then talk(nil, "c2_passage") end
        to_point(18)
    end })
-- Until she has seen the altar room she follows Harry: the corridor's near end only gives her a line, and the
-- modding tools' overlay leaves it unmarked (`unmarked`); after the room it is her way back out.
door("map4_s01", CORRIDOR_END, { label = "corridor: back to the shop",
    unmarked = function() return not reached("wall") end,
    run = function()
        if reached("wall") then to_point(3) else refuse({ key("c2_corridor_back") }) end
    end })
door("map4_s01", CORRIDOR_DOOR, { label = "corridor: through the hole to the altar room", run = function() to_point(4) end })

-- The room Harry went into: an altar, a chalice, one door, nobody. Here her explanations run out; then the lake.
spot("map4_s01", { x = ALTAR_ROOM.x, z = ALTAR_ROOM.z, r = 4.5, box = ALTAR_ROOM.box, label = "the altar room: Harry is gone",
    when = function() return is("harry_gone_c2") and not reached("wall") end,
    run = function()
        wait_frames(30)
        local skipped = talk(ALTAR, "c2_altar_1", "c2_altar_2")
        advance("wall")
        if not skipped then lines("c2_altar_3", "c2_after_2") end
        advance("c2_done")
        objective("mark_manhole_lake")
    end })
door("map4_s01", ALTAR_FRONT, { label = "the altar's chalice", run = function() lines("c2_chalice") end })
-- The inscription: the first time what she makes of it, later a short line.
door("map4_s01", NO_GOD, { label = "the inscription \"NO GOD\"", run = function()
    if is("nogod_read") then
        lines("c2_nogod_again")
        return
    end
    set("nogod_read")
    talk({ x = NO_GOD.x / Q, z = NO_GOD.z / Q }, "c2_nogod_1", "c2_nogod_2")
end })
-- The sign on the wall by the manhole to the park (map6_s00): circles and letters painted on the brick, the kind of
-- thing she saw at the altar. The first time what she makes of it, later a short line.
-- The wall (the map's model, maps/areas/RSU.glb) is the brick face at z 140.0 running east-west, its face to the south:
-- the trigger's front faces south (heading_q8 128, square to it), and she reads it turned straight at it, north
-- (the door's front turned round), not towards a point, which would turn her at an angle beside its middle.
local PARK_SIGN = { x = -761229, z = 572858, heading_q8 = 128, half_width_q4 = 16 }
door("map6_s00", PARK_SIGN, { label = "the sign on the wall", run = function()
    sh.player.freeze(true)
    sh.entity.set_rotation(0, 0, (PARK_SIGN.heading_q8 * 16 + 2048) % 4096, 0)
    if is("sign_read") then
        lines("c5_sign_again")
        return
    end
    set("sign_read")
    lines("c5_sign_1", "c5_sign_2")
end })
-- The room's door is jammed for her as for Harry (the game's own event 21, MapEvent_DoorJammed); she goes back out
-- through the hole she came in by, to the corridor's far end (point 17), the way the game's warp there came.
door("map4_s01", HOLE, { label = "altar room: back through the hole", when = function() return reached("wall") end,
    run = function() to_point(17) end })

-- ---------------------------------------------------------------------------------------------------------------
-- Chapter 3: the road to the lake is blocked; Harry's way down into the sewers, the sewers, the fence she cuts.

-- Out of Green Lion she knows where she is going (C2.plan, as the shop's door lets her out onto its steps, once,
-- drain_plan): the evidence the station's log left for somebody to collect, Kowalski's case at his post by the drain
-- outlet at the lake. No road gets her there; the storm drains do, and the way down into them is back in Old Silent
-- Hill: the game's own way into the sewers, Harry's, the chained door on Bloch Street (map2_s00 point 58), the room
-- behind it and the hatch in its floor (events 131 and 138-141). Her map opens: on the sheet of Central an arrow at
-- the drawbridge, pointing back west to Old Silent Hill (mark_way_back), then the Old Town sheet with the storm drain
-- circled (mark_storm_drain).
-- The way there is still a PLACEHOLDER (SCENARIO.md, STORY_PLAN.md): she does not walk back over the bridge. Where
-- Simmons Street meets Sagan Street (a box over the whole corner, x -12 to 13, z -12 to 12: whichever street she
-- comes by, from the shop, the station or the south, she is in it before she is past) the picture fades out softly
-- as she runs on, with a word from her, and she is at the storm drain, loaded straight to the door. It is night
-- there too, the town's dark state of the game (M2S00_DarknessFell, as in her prologue). Harry has been through
-- already: the padlock is broken and the door open.
C2.TO_DRAIN = { x0 = -12.0, x1 = 13.0, z0 = -12.0, z1 = 12.0 }  -- map2_s02: the corner of Simmons and Sagan
C2.SOFT_FADE = 2731  -- the fade's time step (Q12 of the whole range a second): black in a second and a half
function C2.plan()
    if is("drain_plan") then return end
    talk(nil, "c3_plan_1", "c3_plan_2", "c3_plan_3")
    set("drain_plan")
    objective("mark_storm_drain", "mark_way_back")
end
sh.hooks.on("game.tick", function()
    if busy or quiet > 0 or not is("as_cybil") or sh.map.name() ~= "map2_s02" or sh.game.cutscene() then return end
    if not reached("c2_done") or reached("blocked") then return end
    local x, _, z = sh.player.pos()
    local l = C2.TO_DRAIN
    if z < m(l.z1) and z > m(l.z0) and x > m(l.x0) and x < m(l.x1) then scene(C2.to_drain) end
end, { id = "to_the_storm_drain" })
function C2.to_drain()
    C2.plan()  -- a save made past the shop's door before she had said it
    advance("blocked")
    -- not held: she runs on while her word shows and the picture goes dark
    sh.player.freeze(false)
    sh.world.say(key("c3_back"))
    sh.screen_fade_timestep_set(C2.SOFT_FADE)
    sh.screen_fade_status_set(2)
    for _ = 1, 30 * 3 do
        wait_frames(1)
        if sh.fade_done() then break end
    end
    if sh.world.saying() then sh.world.hush() end
    set("M2S00_PadlockBroken")
    set("M2S00_ChainedDoorSwungOpen")
    set("M2S00_DarknessFell")
    load_map(MAP.map2_s00, 2)  -- map2_s02 point 2 (maps/map2_s02/map.json of the mod): on the pavement before the chained door
end

-- The chained door stands open when she comes (the blocked street sets the game's flags of the broken padlock and the
-- swung door before the map loads, so the door is ajar and its scene is over). The game's own door takes her into the
-- room behind it and its hatch down to the sewers (map5_s00), where the game's own scene of Harry climbing down the
-- ladder plays for her (MapEvent_SewerLadderDown1, his clip on her skeleton) and leaves her where it leaves him.
function chapter_3_door()
    if reached("blocked") and not reached("down") then
        sh.player.flashlight(true)
        scene(function()
            wait_frames(30)
            lines("c3_lock_smashed")
            advance("down")
            objective(nil)
        end)
    end
end
-- Old Silent Hill's night on her way down: the streets' dark environment, kept as on Central's night streets (the
-- map's own code puts the day back on a load or a room change).
sh.hooks.on("game.tick", function()
    if is("as_cybil") and sh.map.name() == "map2_s00" and reached("blocked") and not reached("sewer") then
        central_night()
    end
end, { id = "storm_drain_night" })

-- The sewers (map5_s00) are walked through as Harry walks them, from the foot of his ladder to the ladder up into the
-- Resort Area, without his keys: the door he opens with the Sewer key is open for her and the gate he opens with the
-- Sewer exit key is the fence she cuts. Harry took the sewer map off the wall: she has none.
local SEWER = {
    LADDER = { x = 67174, z = 212992, heading_q8 = 64, half_width_q4 = 6 },  -- the ladder she came down (point 22)
    FENCE = { x = -89.5, z = -96.0 },  -- the chained gate before the exit ladder (points 14 and 15)
    BEYOND = 15,                       -- the point the gate's own warp (event 34) puts one through it
    -- the dead dog with the parasite on its back: its place and floor (y), its heading, the parasite's offset
    -- from it (x, up, z)
    CARCASS = { x = -93.5, y = 0.0, z = -83.5, facing = 0, back = { 0.0, 0.3, 0.0 } },
    ROOM = { -96.0, -88.0, -95.5, -77.0 },  -- its room (x from, to, z from, to)
    -- the pages of the sewer map; the page the map screen opens on there is one she never has (AltSewer, Harry's
    -- of the Otherworld): "I don't have the map for this place."
    PAGES = { [13] = true, [14] = true },
}

local function chapter_3_sewer()
    -- the door Harry opens with the Sewer key (points 9, 10) and the one he unlocks from its far side (5, 6): open
    set("MapMark_FogSewer1F_MidArrows")
    set("MapMark_FogSewer1F_RightMidArrows")
    if not reached("sewer") then
        scene(function()
            -- the game's ladder scene first (it runs as the map loads)
            wait_until(function()
                return is("M5S00_SewerEntryLadderDone") and sh.event.sys_state() == 0 and not sh.game.cutscene()
            end)
            sh.player.flashlight(true)
            wait(0.5)
            talk(nil, "c3_sewer")
            advance("sewer")
        end)
    end
end

-- The map screen in the sewers: no page of hers (old saves of hers hold the sewer pages, given then with her kit).
sh.hooks.on("game.tick", function()
    if is("as_cybil") and sh.map.name() == "map5_s00" and SEWER.PAGES[sh.savegame_get("paper_map_idx")] then
        sh.savegame_set("paper_map_idx", "AltSewer")
    end
end, { id = "no_sewer_map" })

-- The foot of the ladder she came down: the game's line there is Harry's ("Got to find Cheryl...", event 12, shut
-- for her in maps/map5_s00/map.json). Its point answers her the game's way (door_faces), facing the ladder.
door("map5_s00", SEWER.LADDER, { label = "the ladder back up", run = function() refuse({ key("refuse_way") }) end })
-- The ladder up to the hatch in the sewer to the park (map6_s03 point 0): the game's line there is Harry's ("Gotta'
-- go find Cybil!", event 13, shut for her in maps/map6_s03/map.json); hers is her own.
door("map6_s03", { x = -81920, z = 99942, heading_q8 = 0, half_width_q4 = 4 },
    { label = "the ladder back up to the hatch", run = function() refuse({ key("c5_ladder_back") }) end })

-- In the last room before the gate: a dead dog with something on its back, still moving (the parasite of the
-- ending). The dog lies as the dog of Bachman Road lies dead (CybilSceneGroaner, cue 5), on the floor where she walks;
-- the parasite squirms on its back (its own clip, looping). Nothing else is in the room.
local carcass = nil  -- {dog, parasite}: each {slot, type} as spawned
-- Whether the carcass's actor `a` is still there: the game's change of room (its doors in the sewers are room warps,
-- the room of the carcass has one) takes the characters out without a map load, and the slot may then hold another.
local function carcass_there(a)
    return a ~= nil and sh.entity.exists(a[1]) == 1 and sh.entity.chara(a[1]) == a[2]
end
local function carcass_spawn(chara)
    local c = SEWER.CARCASS
    local slot = sh.entity.spawn { chara = chara, x = m(c.x), z = m(c.z), rot = c.facing, ai = "full" }
    if not slot then return nil end
    mine[slot] = "scene"
    return { slot, sh.entity.chara(slot) }
end
local function carcass_place()
    carcass = carcass or {}
    if not carcass_there(carcass[1]) then carcass[1] = carcass_spawn("CybilSceneGroaner") end
    if not carcass_there(carcass[2]) then carcass[2] = carcass_spawn("Parasite") end
end
sh.hooks.on("game.tick", function()
    if not carcass or sh.map.name() ~= "map5_s00" then return end
    local c = SEWER.CARCASS
    -- dead, every tick (an actor's first tick clears what it was told), on the floor where she walks (a spawn takes
    -- the highest ground at its place), its parasite on its back
    if carcass_there(carcass[1]) then
        local dog = carcass[1][1]
        sh.entity.set(dog, "dog_cue", 5)
        sh.entity.set_position(dog, m(c.x), m(c.y), m(c.z))
    end
    if carcass_there(carcass[2]) then
        local thing = carcass[2][1]
        sh.entity.set_position(thing, m(c.x + c.back[1]), m(c.y - c.back[2]), m(c.z + c.back[3]))
        -- Nothing of hers reaches it: no body for a shot, a swing or the aim to find (collision state 0), and what it
        -- has of health stays. Her walkie hears it as it hears a monster of hers (crackle; a living thing to it, so
        -- its health is kept above nothing); the game's own static is not for it, as for all in her story.
        sh.entity.set_collision_state(thing, 0)
        sh.entity.set(thing, "health", 100 * Q)
        sh.entity.set(thing, "flags", sh.entity.get(thing, "flags") | 0x100)
        crackle = { thing }
    else
        crackle = {}
    end
end, { id = "the_carcass" })
-- Nothing of hers comes into that room: a cockroach that follows her there goes back to its place in the tunnels
-- (taken out; it comes again when she is near its place).
sh.hooks.on("game.tick", function()
    if sh.map.name() ~= "map5_s00" or not is("as_cybil") then return end
    for slot, flag in pairs(mine) do
        if flag ~= "scene" and sh.entity.exists(slot) == 1 then
            local x, _, z = sh.entity.position(slot)
            x, z = x / Q, z / Q
            if x > SEWER.ROOM[1] and x < SEWER.ROOM[2] and z > SEWER.ROOM[3] and z < SEWER.ROOM[4] then
                sh.entity.remove(slot)
            end
        end
    end
end, { id = "the_carcass_room" })
-- Placed again on any free tick it is missing while she is near (a fresh arrival, a loaded save, a way back, and every
-- change of room on the way, which takes the characters out); near, so it lands on the floor of a part of the map
-- that is loaded.
sh.hooks.on("game.tick", function()
    if sh.map.name() ~= "map5_s00" or not is("as_cybil") then return end
    if carcass and carcass_there(carcass[1]) and carcass_there(carcass[2]) then return end
    if sh.game.screen() ~= "InGame" or sh.event.sys_state() ~= 0 then return end
    local px, _, pz = sh.player.pos()
    local dx, dz = px / Q - SEWER.CARCASS.x, pz / Q - SEWER.CARCASS.z
    if dx * dx + dz * dz < 40 * 40 then carcass_place() end
end, { id = "the_carcass_placed" })
-- Looked at the game's way (point_faces): at the dog and facing it, within reach of its body.
spot("map5_s00", { x = SEWER.CARCASS.x, z = SEWER.CARCASS.z, r = 0, look = true, label = "the carcass with the parasite",
    point = { x = m(SEWER.CARCASS.x), z = m(SEWER.CARCASS.z) }, reach = m(1.6),
    run = function() talk(SEWER.CARCASS, "c3_parasite_1") end })

-- The gate before the exit ladder, chained shut. The action button there (its "locked" event 38) gets the game's
-- locked door of the sewers with the chain's message. She cuts the chain by using the bolt cutters from the station
-- there, from the inventory, as the game's keys are used on its doors: the mod's own event of the gate
-- (maps/map5_s00/mod_events.json, cybil_story:fence_cut) asks for the cutters in her story, the game's events of the
-- gate stay Harry's; used anywhere else the inventory says the game's "can't use it here". Cut, it is the fence Harry
-- later finds cut ("Were you the one who cut the fence?" "Yeah.", map6_s01), and she goes through as the door's own
-- warp takes one.
local FENCE_POINT = { x = -366592, z = -393216, heading_q8 = 0, half_width_q4 = 8 }  -- the gate (point 14)

-- The sounds of the cut, by the seconds of her cut_chain animation (30 frames a second: the first bite at frame 50,
-- the second, through, at 88, the chain off at 92, her push on the gate from 136): the first bite is the game's lock
-- click, the others the mod's own names (sounds/cybil_story.json: the game's samples by file, so they sound whatever
-- bank the sewers have loaded; the game's chain_rattle by its name would play another sample of the sewers' bank).
SEWER.CUT_SOUNDS = { { 1.67, "door_unlocked", game = true }, { 2.93, "cutters_snap" }, { 3.07, "chain_fall" },
                     { 4.6, "fence_gate_open" } }
function SEWER.cut_sound(s)
    if s.game then sh.sfx(s[2]) else sh.sound.play(s[2], 0, 0) end
end

-- The cut itself: her cut_chain animation when the mod has it; else she crouches, two bites, the chain falls, she
-- stands and pushes the gate. In a scene; returns when it is over.
local function cut_chain()
    sh.player.freeze(true)
    -- her animation's cutters bite 0.68 m ahead of her at 1 m: she stands that far back from the gate's chain, facing it
    -- (the gate runs east-west at the point; she comes to it from the north)
    local _, py = sh.player.pos()
    sh.player.set_pos(FENCE_POINT.x, py, FENCE_POINT.z + m(0.68))
    sh.entity.set_rotation(0, 0, 2048, 0)
    if cybil_anim.play("cut_chain") then
        local t, next_sound = 0, 1
        for _ = 1, 30 * 20 do
            wait_frames(1)
            t = t + math.max(math.min(sh.delta_time_get() / Q, 0.1), 1 / 60)
            while SEWER.CUT_SOUNDS[next_sound] and t >= SEWER.CUT_SOUNDS[next_sound][1] do
                SEWER.cut_sound(SEWER.CUT_SOUNDS[next_sound])
                next_sound = next_sound + 1
            end
            if not cybil_anim.playing() then break end
        end
        for i = next_sound, #SEWER.CUT_SOUNDS do SEWER.cut_sound(SEWER.CUT_SOUNDS[i]) end  -- none is left out
        return
    end
    local t, step = 0, 0
    local function event()
        t = t + sh.delta_time_get() / Q
        if step == 0 then
            sh.player_freeze(true)
            sh.event_chara_anim(0, 0, "pickup_crouch", false)
            step, t = 1, 0
        elseif step == 1 and t > 0.9 then
            SEWER.cut_sound(SEWER.CUT_SOUNDS[1])  -- the cutters bite
            step, t = 2, 0
        elseif step == 2 and t > 0.6 then
            SEWER.cut_sound(SEWER.CUT_SOUNDS[2])  -- and through
            step, t = 3, 0
        elseif step == 3 and t > 0.3 then
            SEWER.cut_sound(SEWER.CUT_SOUNDS[3])  -- the chain falls
            step, t = 4, 0
        elseif step == 4 and t > 0.6 then
            step, t = 5, 0
        elseif step == 5 then
            sh.chara_anim_play_to_end(0, "pickup_stand_up")
            if t > 1.0 then
                SEWER.cut_sound(SEWER.CUT_SOUNDS[4])  -- the gate swings
                return true
            end
        end
        return false
    end
    sh.player.freeze(false)  -- an event starts only while the player is free
    if sh.event.run(event) then
        for _ = 1, 30 * 60 do
            wait_frames(1)
            if not sh.event.running() then break end
        end
    end
end

local function through_the_fence()
    set("MapMark_FogSewer2F_OuterRightArrows")  -- the gate's own way through (events 34 and 35)
    advance("fence")
    to_point(SEWER.BEYOND)
end

local function at_the_fence()
    if sh.item.count("BoltCutters") == 0 and sh.item.count("StormDrainKey") > 0 then  -- a save of hers from before
        lines("c3_fence_key")                                                         -- the cutters
        sh.player.item_remove("StormDrainKey", 1)
        through_the_fence()
        return
    end
    door_answer(FENCE_POINT, "sewers_door_locked", key("c3_fence_chained"))
    -- with the cutters on her she points at them, as the way through is not obvious from the chain alone
    if sh.item.count("BoltCutters") == 0 then lines("c3_fence_need") else lines("c3_fence_hint") end
end

sh.hooks.on("map.event", function(ev)
    if not is("as_cybil") or ev.map ~= "map5_s00" or distance_to(FENCE_POINT.x / Q, FENCE_POINT.z / Q) > 2.0 then return end
    if ev.handler == "MapEvent_DoorLocked" then
        ev:cancel()
        if not busy then scene(at_the_fence) end
    elseif ev.event == "cybil_story:fence_cut" then  -- the bolt cutters used on the gate (it has no handler)
        -- the inventory let them go to close (items/BoltCutters.json used_up_on_event), and they are spent on this
        -- chain: she leaves them at the gate. Only when no scene of hers can start now (another one runs) are they
        -- given back, for the next try.
        if busy then
            if sh.item.count("BoltCutters") == 0 then sh.item.give("BoltCutters") end
            return
        end
        scene(function()
            cut_chain()
            if sh.item.count("BoltCutters") > 0 then sh.player.item_remove("BoltCutters", 1) end
            through_the_fence()
        end)
    end
end, { id = "the_fence", priority = 20 })
-- The exit ladder beyond it (-87.5, -103.6) is the game's own (events 21 and 22): up into the Resort Area.

-- ---------------------------------------------------------------------------------------------------------------
-- Chapter 4: the Resort Area: the girl on the lake, the boat at the pier (the original scene with Harry and Dahlia).

-- map5_s01, Sandford Street where its bridge leads on to West Sandford Street, the garages and the pier: the game's own
-- walk-in box there (event 28, point 23: 8 m along the street, its whole width) takes Harry on to map6_s00, which is
-- the Otherworld in her story; she goes on to the boat instead.
local PIER = { x = -116.0, z = -160.0, box = { -120.0, -112.0, -172.0, -148.0 } }

-- map5_s01, Kowalski's evidence case behind the bins by the drain outlet (maps/map5_s01/world_objects.json,
-- CybilEvidenceCase; handgun bullets and an ampoule lie beside it, PICKUPS)
local STASH = { x = -61.064, z = 13.874 }

local function chapter_4_resort()
    if not reached("resort") then
        scene(function()
            talk(nil, "c4_resort")
            advance("resort")
            if reached("case") and not is("evidence_taken") then
                talk(nil, "c4_outlet")
                objective("mark_stash")
            else
                objective("mark_pier")
            end
        end)
    end
end

-- The drug stash of the case file, seized and left in the evidence case of the station's log: a sample as evidence,
-- then the pier.
spot("map5_s01", { x = STASH.x, z = STASH.z, r = 0, look = true, label = "the stash: a sample as evidence",
    point = { x = m(STASH.x), z = m(STASH.z) }, reach = m(1.6),  -- the case behind the bins
    run = function()
        if is("evidence_taken") then
            lines("c4_stash_look")
            return
        end
        sh.player.freeze(true)
        lines("c4_stash_1", "c4_stash_2")
        if take("evidence") then
            advance("stash")
            talk(STASH, "c4_stash_after")
            objective("mark_pier")
        end
    end })

-- The yard of the stash is seen from a fixed place, as the game's fixed cameras see a room: a camera zone of her
-- story, maps/map5_s01/mod_cameras.json (cybil_story:stash_yard), which the camera's own zone selection runs.

-- Kaufmann on Bachman Road. Between Norman's Motel and Annie's Bar (where Harry finds him later) a man with a flashlight
-- comes up the road towards her: the doctor Harry met at Alchemilla. She stops him; he gives his name and his
-- hospital, has nothing to say about its prescription pads (when she has read Rourke's file), says he is looking for
-- a phone, tells her to get off the streets and walks on north into the fog. He has no voice: his lines are text. The
-- game's meetings with Harry are untouched: he admits nothing, and nothing of his (the key, the vial, the bar, the
-- motel) is moved. A line across the road, which she crosses going south, on the far (east) street only: coming
-- down the west street (x about -42) she does not meet him, as the scene left him standing still there. He comes only
-- after she has looked into the open safe of the Indian Runner (safe_seen, C4.safe below); until then he waits.
C4 = {}
C4.KAUFMANN_LINE = { 0.0, 60.0, -101.0, -97.0 }
C4.LIGHT = { flashlight = true, bone = 1, position = { -0.08, -0.28, 0.12 }, direction = { 0, 0.15, 1.0 } }

-- The camera of the meeting: past the listener's shoulder onto the speaker (C4.view = {from, to, wide}, each "her" or
-- "him"), worked out every tick from where the two stand, so it follows him while he walks; a change of C4.view is a
-- cut. `wide`: past his shoulder onto her, his shoulder at the edge of the picture (her lamp, aimed at him, flares
-- towards the lens as the game's lamps do; turning her from him did not take the flare off). Held by a coroutine of
-- its own while C4.view is set, so the lines wait on the scene's coroutine.
function C4.where(who)
    if who == "her" then
        local x, _, z = sh.player.pos()
        return { x / Q, z / Q }
    end
    local x, _, z = sh.entity.position(C4.k)
    return { x / Q, z / Q }
end
function C4.hold_camera()
    local _, gy = sh.entity.position(0)
    local y = gy / Q
    sh.spawn(function()
        while C4.view do
            local v = C4.view
            local from, to = C4.where(v[1]), C4.where(v[2])
            local fx, fz = to[1] - from[1], to[2] - from[2]
            local d = math.max(math.sqrt(fx * fx + fz * fz), 0.5)
            fx, fz = fx / d, fz / d
            local sx, sz = fz, -fx  -- to the right of the one looked past
            local back, side = 1.3, 0.6
            if v.wide then back, side = 1.0, 0.9 end
            if v.side then  -- from the road's far side, both in the picture: he walks past her
                local mx, mz = (from[1] + to[1]) / 2, (from[2] + to[2]) / 2
                sh.camera_pos(mx - 4.2, y - 1.5, mz + 0.5, 0, 0, 0, 0, 0, 0, 0, true)
                sh.camera_look(mx, y - 1.2, mz, 0, 0, 0, 0, 0, 0, 0, true)
            elseif v.behind then  -- behind her, looking where she looks (his walk away)
                sh.camera_pos(from[1] + sx * 0.7 - fx * 1.8, y - 1.65, from[2] + sz * 0.7 - fz * 1.8, 0, 0, 0, 0, 0, 0, 0, true)
                sh.camera_look(from[1] + fx * 8.0, y - 1.45, from[2] + fz * 8.0, 0, 0, 0, 0, 0, 0, 0, true)
            else
                local cx, cz = from[1] - fx * back + sx * side, from[2] - fz * back + sz * side
                sh.camera_pos(cx, y - 1.65, cz, 0, 0, 0, 0, 0, 0, 0, true)
                sh.camera_look(to[1], y - 1.5, to[2], 0, 0, 0, 0, 0, 0, 0, true)
            end
            wait_frames(1)
        end
        sh.camera_auto_return(true)
    end)
end

-- His walk: the game's own (chara/Kaufmann/behavior.lua npc_control_state 1: the walk clip of the table "kaufmann",
-- maps/map5_s01/charas.json), 23.5 % slower over the ground than the game moves him (the mod's
-- chara/Kaufmann/behavior.lua: about 0.96 m a second, the ground his steps cover), his stand (0), and his turns, done
-- a step a tick. A coroutine of its own drives him towards C4.goal: "up" walks up to her and stops 2.6 m short,
-- turned to her; "away" turns him north and walks him off.
C4.TURN = 64  -- Q12 angle a tick: a quarter turn in half a second
-- A new control state starts its clip from the clip's first step (state_step 0: anim_status_set of
-- chara/common.lua sets the clip only then), blending from the one before as the game's scenes change his clips.
function C4.control(state)
    if C4.cs == state then return end
    C4.cs = state
    sh.entity.set(C4.k, "npc_control_state", state)
    sh.entity.set(C4.k, "state_step", 0)
end
function C4.turn_to(heading)
    local off = (heading - C4.heading + 2048) % 4096 - 2048
    if math.abs(off) <= C4.TURN then
        C4.heading = heading % 4096
    else
        C4.heading = (C4.heading + (off > 0 and C4.TURN or -C4.TURN)) % 4096
    end
    sh.entity.set_rotation(C4.k, 0, C4.heading, 0)
    return C4.heading == heading % 4096
end
function C4.drive()
    sh.spawn(function()
        while C4.goal and alive(C4.k) do
            local me, at = C4.where("her"), C4.where("him")
            local dx, dz = me[1] - at[1], me[2] - at[2]
            if C4.goal == "up" then
                if math.sqrt(dx * dx + dz * dz) > 2.6 then
                    C4.control(1)
                else
                    C4.control(0)
                    local to_her = math.floor(math.atan(dx, dz) / (2 * math.pi) * 4096) % 4096
                    if C4.turn_to(to_her) then C4.stood = true end
                end
            elseif C4.goal == "away" then
                if C4.turn_to(0) then
                    C4.control(1)
                else
                    C4.control(0)
                end
            end
            wait_frames(1)
        end
    end)
end

function C4.kaufmann()
    sh.player.freeze(true)
    set("kaufmann_met")
    C2.clear_monsters()  -- the Air Screamer over the road goes back to its place while they talk
    C2.bars(true)        -- a scene: her monsters wait until it is over
    wait_frames(2)  -- the monsters removed just now leave their slots before he takes one
    local me = C4.where("her")
    -- he comes from the south, a little to her right, along the road towards Annie's Bar
    local from = { me[1] + 1.6, me[2] - 8.0 }
    local wx, wz = sh.world.nearest_walkable(m(from[1]), m(from[2]), m(3))
    if wx then from = { wx / Q, wz / Q } end
    local k = sh.entity.spawn { chara = "Kaufmann", x = m(from[1]), z = m(from[2]), rot = 0, ai = "full" }
    if not k then
        C2.bars(false)
        return
    end
    mine[k] = "scene"
    C4.k, C4.heading, C4.stood, C4.cs = k, 0, false, nil
    local light = { slot = k }
    for name, v in pairs(C4.LIGHT) do light[name] = v end
    sh.light.carry("kaufmann_light", light)
    -- his light coming up the road, past her shoulder; she turns to it
    face(from[1], from[2])
    C4.view = { "her", "him" }
    C4.hold_camera()
    C4.goal = "up"
    C4.drive()
    line("c4_k_light")
    -- she calls out while he is still coming; he stops and turns to her on her words. With her own aim
    -- (OWN_AIM.CYBIL_AIM_CLIP) she draws her pistol on him at the cut and holds it on him until he has said who he is.
    local aimed = OWN_AIM.ready()
    C4.view = { "him", "her", wide = true }
    local at_him = C4.where("him")
    OWN_AIM.show(at_him[1], at_him[2])
    if aimed then
        OWN_AIM.raise()
        -- the aim follows him while he comes the last steps, until she lowers it
        sh.spawn(function()
            while aimed and OWN_AIM.slot do
                local me_now, him = C4.where("her"), C4.where("him")
                sh.entity.set_rotation(0, 0, heading(me_now[1], me_now[2], him[1], him[2]), 0)
                wait_frames(1)
            end
        end)
    end
    line("c4_k_halt")
    for _ = 1, 30 * 6 do  -- he stands before he speaks
        if C4.stood then break end
        wait_frames(1)
    end
    local at = C4.where("him")
    face(at[1], at[2])
    C4.view = { "her", "him" }
    line("c4_k_1")
    if aimed then
        aimed = false
        OWN_AIM.lower()
        for _ = 1, 30 * 3 do
            if OWN_AIM.lowered() then break end
            wait_frames(1)
        end
        -- the gun at the ready, she is herself again at the next cut
        C4.view = { "him", "her", wide = true }
        OWN_AIM.stop()
    end
    if reached("case") then
        C4.view = { "him", "her", wide = true }
        line("c4_k_pads")
        C4.view = { "her", "him" }
        line("c4_k_pads_2")
    end
    C4.view = { "him", "her", wide = true }
    line("c4_k_what")
    C4.view = { "her", "him" }
    lines("c4_k_2", "c4_k_3")
    -- he goes his way, north past her into the fog towards Annie's Bar; she turns to watch him go, the camera behind
    -- her and her flashlight on his back
    C4.goal = "away"
    C4.view = { "her", "him", side = true }
    for _ = 1, 30 * 6 do
        if C4.where("him")[2] > me[2] + 0.5 then break end
        wait_frames(1)
    end
    C4.view = { "her", "him", behind = true }
    face(me[1], me[2] + 10.0)
    for _ = 1, 30 * 12 do  -- the same 10 m as before his walk was slowed: 10.5 s of it
        if C4.where("him")[2] > me[2] + 10.0 then break end
        wait_frames(1)
    end
    C4.goal = nil
    sh.light.drop("kaufmann_light")
    if alive(k) then sh.entity.remove(k) end
    C4.view = nil
    OWN_AIM.stop()
    wait_frames(2)
    C2.bars(false)
    talk(nil, "c4_k_after")
end

spot("map5_s01", { x = 30.0, z = -99.0, r = 31.0, box = C4.KAUFMANN_LINE, label = "Kaufmann on the road",
    when = function()
        return reached("resort") and not reached("boat") and not is("kaufmann_met") and is("safe_seen")
    end,
    run = C4.kaufmann })

-- The Indian Runner (map5_s02, behind the dial-lock door of map5_s01 on the east street, north of his road): Harry
-- was here before her. The lock is off and the door open, and the shop's safe stands open with the drugs in it
-- (HARRY_DID). As she comes in the first time she sees the lock is gone; the safe answers her instead of Harry's
-- scene (the game's event SafeReopen there is shut for her, GAME_EXAMINES): play fades to the game's own view into
-- the safe, she says what she makes of it, and from then on Kaufmann comes up the road (safe_seen). Later a short
-- line, over play. A spot, not a handler of the game's event: the event comes again with every press of the button
-- while she faces the safe, and a scene queued that way would cut her lines short.
C4.SAFE = { x = 134.8, z = 59.5 }  -- the safe (map5_s02 point 11)
function C4.runner()
    if is("runner_seen") then return end
    scene(function()
        set("runner_seen")
        talk(nil, "c4_runner_in")
    end)
end
-- Her look into the safe is the game's own look into it (maps/map5_s02/events.lua, the safe opened again: SafeReopen),
-- step for step, as an event of the script: she kneels where the game puts Harry, play fades to the game's view into
-- the safe, the safe's door swings wide on the drugs inside, and her lines come in the game's message box instead of
-- Harry's "What is this? Drugs?"; then the door back as the game leaves it, the fade back and she stands up.
C4.SAFE_DOOR_WIDE = -1618  -- Q12 angles of the map's safe_door.rot.y, the game's own: wide open in the scene
C4.SAFE_DOOR_LEFT = -85    -- and as it stays after it (maps/map5_s02/world_objects.lua)
function C4.safe_event()
    local started = false
    return function()
        if not started then
            started = true
            sh.event_step_set(0, 0)
        end
        local step = sh.event_step_get(0)
        if step == 0 then
            sh.player_freeze(true)
            sh.event_fade_cmd(0, true, 2, 0, false)
            sh.npc.set_pos_x(0, 553164)  -- 135.05 m
            sh.npc.set_pos_z(0, 244736)  -- 59.75 m
            sh.npc.set_rot_y(0, 2048)
            sh.event_step_increment(0)
        elseif step == 1 then
            sh.event.wait_player_stop()
        elseif step == 2 then
            sh.chara_anim_play_to_end(0, "pickup_crouch")
        elseif step == 3 then
            sh.event_fade_cmd(2, true, 0, 0, false)
        elseif step == 4 then
            sh.sfx_flags_play("safe_unlock", 551731, -2048, 243712, 128, 0)
            sh.camera.position(nil, 554024, -6594, 246661, 0, 0, 0, 0, true)  -- 135.26, -1.61, 60.22 m
            sh.camera.look_at(nil, 546242, 4587, 237608, 0, 0, 0, 0, true)    -- 133.36, 1.12, 58.01 m
            sh.map.set("safe_door.rot.y", C4.SAFE_DOOR_WIDE)
            sh.event_step_increment(0)
        elseif step == 5 then
            sh.event_wait_timer(2048, false)
        elseif step == 6 then
            sh.event_fade_cmd(2, false, 0, 0, false)
        elseif step >= 7 and step <= 9 then
            sh.event_msg(false, key("c4_safe_" .. (step - 6)), 0, 0, 0, false)
        elseif step == 10 then
            set("safe_seen")
            sh.event_fade_cmd(2, true, 0, 0, false)
        elseif step == 11 then
            sh.camera_auto_return(true)
            sh.map.set("safe_door.rot.y", C4.SAFE_DOOR_LEFT)
            sh.event_step_increment(0)
        elseif step == 12 then
            sh.event_wait_timer(2048, false)
        elseif step == 13 then
            sh.event_fade_cmd(0, false, 0, 0, false)
            sh.event_step_increment(0)
        elseif step == 14 then
            sh.chara_anim_play_to_end(0, "pickup_stand_up")
        else
            sh.event_fade_cmd(0, false, 2, 0, false)
            sh.camera_auto_return(true)
            sh.player_freeze(false)
            return true
        end
        return false
    end
end
function C4.safe()
    if is("safe_seen") then
        lines("c4_safe_again")
        return
    end
    sh.player.freeze(false)  -- an event starts only while the player is free
    if not sh.event.run(C4.safe_event()) then
        talk(C4.SAFE, "c4_safe_1", "c4_safe_2", "c4_safe_3")
        set("safe_seen")
        return
    end
    for _ = 1, 30 * 120 do
        wait_frames(1)
        if not sh.event.running() then break end
    end
    if not is("safe_seen") then set("safe_seen") end
    quiet = 12
end
spot("map5_s02", { x = C4.SAFE.x, z = C4.SAFE.z, r = 0, look = true, label = "Indian Runner: the open safe",
    point = { x = m(C4.SAFE.x), z = m(C4.SAFE.z) }, reach = m(1.1), run = C4.safe })

-- The Evidence bag's Look shows her picture of it (convert/textures/cybil_story/evidence_bag.png): the item names
-- the receipt's picture of the disc (items/EvidenceBag.json, an item of Harry's never carried in her story), and her
-- picture is lent in its place while her story is played.
EVIDENCE_LOOK = { lent = "convert/textures/TIM/RECEIPT.png", picture = "convert/textures/cybil_story/evidence_bag.png" }
sh.hooks.on("game.tick", function()
    local want = hers()
    if want == EVIDENCE_LOOK.on then return end
    EVIDENCE_LOOK.on = want
    if want then
        sh.assets.replace(EVIDENCE_LOOK.lent, EVIDENCE_LOOK.picture)
    else
        sh.assets.restore(EVIDENCE_LOOK.lent)
    end
end, { id = "evidence_look" })

-- The pier: the boat.
spot("map5_s01", { x = PIER.x, z = PIER.z, r = 12.0, box = PIER.box, label = "the bridge on Sandford Street: on to the boat",
    when = function() return reached("resort") and not reached("boat") end,
    run = function()
        talk(nil, "c4_pier")
        -- a stash she left is no place she has been: its circle stays without a check (UNTICKED)
        advance("boat")
        sh.player.freeze(true)
        fade_out()
        load_map(MAP.map6_s01, 1)  -- map5_s01 point 1 (maps/map5_s01/map.json of the mod): on the boat deck
    end })

-- The boat (map6_s01). In the cabin before Harry comes: nobody aboard (once); she can save at the game's pad there
-- (her save point 29) and sits down to wait where the game's scene finds her (the seat). Every door of the boat
-- (the game's door events, each answered on its own facing segment: door_faces) keeps her aboard until then: "Better
-- wait here.", and she walks back to the seat. Sitting starts the game's scene: Harry the player, drawn as Harry.
-- After it (she is in the passage outside the cabin, after_meeting) the cabin's door says where she has to go and
-- the passage's door to the pier (the game's event 6, open for her from then on: boat_exit_open) is the way on.
-- The game's own doors there are shut for her in maps/map6_s01/map.json.
C4.SEAT = { x = -19.0, z = 58.0 }
C4.BOAT_DOORS = {  -- the game's points of the boat's doors (maps/map6_s01/points.json): x_q12, z_q12, heading, width
    { -245760, 233472, 0, 7 },     -- events 3 and 4 (point 3): from the passage into the cabin
    { -81715, 248627, 128, 7 },    -- event 5 (point 4): from the cabin out into the passage
    { -87244, 240435, 64, 8 },     -- event 7 (point 5): from the cabin out onto the pier
    { -245760, 256409, 128, 11 },  -- event 6 (point 2): from the passage out onto the pier
}
function C4.start_boat_scene()
    fade_out()
    look(false)
    set("M6S01_BoatCabinEntered")  -- the game's scene (event 8) starts and fades in by itself
end
local function chapter_4_boat()
    if is("M6S01_CybilDahliaCutsceneDone") then return end
    if is("M6S01_BoatCabinEntered") then  -- a load in the middle of the scene: the game's scene again
        look(false)
        return
    end
    if not is("boat_aboard") then
        scene(function()
            set("boat_aboard")
            lines("c4_boat")
        end)
    end
end
for i, at in ipairs(C4.BOAT_DOORS) do
    door("map6_s01", { x = at[1], z = at[2], heading_q8 = at[3], half_width_q4 = at[4] }, {
        label = "boat door: wait / not back",
        -- the way on to the pier is the game's own door once the scene is over
        when = function() return i ~= 4 or not is("boat_exit_open") end,
        run = function()
            if is("M6S01_BoatCabinEntered") then
                refuse({ key("c4_way_back") })
                return
            end
            sh.player.freeze(true)
            lines("c4_boat_door")
            turn_back(C4.SEAT.x, C4.SEAT.z, "c4_boat_wait")
            C4.start_boat_scene()
        end })
end
spot("map6_s01", { x = C4.SEAT.x, z = C4.SEAT.z, r = 1.0, label = "the seat: she waits for whoever comes for the boat",
    when = function() return reached("boat") and not is("M6S01_BoatCabinEntered") end,
    run = function()
        talk(nil, "c4_boat_wait")
        C4.start_boat_scene()
    end })

-- ---------------------------------------------------------------------------------------------------------------
-- Chapter 5: the Resort Area turned Otherworld, the second descent, the girl in the tunnel and the end.

-- map6_s00, at the west end of West Sandford Street by the amusement park's sign, where the street is cut off: the
-- manhole whose cover Harry later finds removed ("Could Cybil have gotten to the Amusement Park from here?"). Its
-- cover stays on in her story until she moves it aside (maps/map6_s00/world_objects.json, the flag manhole_moved).
local MANHOLE_PARK = { x = -189.5, z = 132.5 }

-- The boat's two doors from the pier (the game's events 5 and 7, points 3 and 5, shut for her in
-- maps/map6_s00/map.json): not back.
door("map6_s00", { x = -638566, z = 113049, heading_q8 = 0, half_width_q4 = 7 },
    { label = "the boat's passage: not back", run = function() refuse({ key("c4_way_back") }) end })
door("map6_s00", { x = -645529, z = 81920, heading_q8 = 192, half_width_q4 = 8 },
    { label = "the boat's cabin: not back", run = function() refuse({ key("c4_way_back") }) end })

local function chapter_5_otherworld()
    sh.player.flashlight(true)
    if not reached("otherworld") then
        scene(function()
            lines("c5_otherworld")
            advance("otherworld")
            objective("mark_manhole_park")
        end)
    end
end

-- The cover comes off in two steps, at the action button: what she means to do, then the game's Yes / No ("Move the
-- manhole cover?"). No leaves everything as it was, to be asked again. Yes: in the bars she kneels on the kerb at the
-- cover, her hands at it, the picture fades to black over the scrape of the iron, and comes back on the open manhole,
-- its cover lying aside (the game's own open manhole, maps/map6_s00/world_objects.json: the flag manhole_moved,
-- saved, swaps the models); she gets up. Only then is the way down open: the action button there again.
-- The manhole is a grated hatch of two halves (x -190.83 to -189.17, z 132.03 to 132.9) in a kerb 0.3 m high (x
-- -191.25 to -188.75, z 131.5 to 133.37); the game's open one has its east half open, the ladder in it, and the
-- cover lying over the west half. The map has no kneeling clip of the player's (the game's pickup crouch is in the
-- clip files of other maps): she kneels with her own saddlebag animation, held on its last frame, and gets up as it
-- blends back to her stand.
-- An event of the script (sh.event.run): the world stands still. In a scene.
MANHOLE_PARK.KNEEL = { x = -189.6, z = 131.8 }  -- on the kerb's south side at the east half, facing it (north)
MANHOLE_PARK.CAMS = {
    -- from the street to her right, a little above her: she on the kerb, her hands at the cover; closing in
    kneel = { -187.5, -1.05, 130.9, -189.7, -0.7, 131.85 }, kneel_to = { -187.8, -1.0, 131.1, -189.7, -0.7, 131.85 },
    -- from the east, above: the open half and its ladder, the cover beyond it, she at its edge; rising
    open = { -187.0, -2.9, 133.4, -189.8, -0.6, 132.05 }, open_to = { -186.85, -3.1, 133.5, -189.8, -0.6, 132.05 },
}
function MANHOLE_PARK.move_cover()
    local P = MANHOLE_PARK
    local NO, OUTRO = 20, 13
    local started, shot, shot_time, scraped, rose = false, nil, 0, false, false
    local function cut(name)
        shot, shot_time = name, 0
    end
    local function event()
        if not started then
            started = true
            sh.event_step_set(0, 0)
        end
        local step = sh.event_step_get(0)
        shot_time = shot_time + sh.delta_time_get() / Q
        if shot then  -- the event camera is set again every tick while a shot lasts, easing to its second place
            local a, b = P.CAMS[shot], P.CAMS[shot .. "_to"]
            local k = math.min(1, shot_time / 6)
            k = k * k * (3 - 2 * k)
            sh.camera_pos(a[1] + (b[1] - a[1]) * k, a[2] + (b[2] - a[2]) * k, a[3] + (b[3] - a[3]) * k,
                          0, 0, 0, 0, 0, 0, 0, true)
            sh.camera_look(a[4] + (b[4] - a[4]) * k, a[5] + (b[5] - a[5]) * k, a[6] + (b[6] - a[6]) * k,
                           0, 0, 0, 0, 0, 0, 0, true)
        end
        if step == 0 then
            sh.player_freeze(true)
            sh.event_step_increment(0)
        elseif step == 1 then
            sh.event_msg(false, key("c5_manhole_1"), 0, 0, 0, false)
        elseif step == 2 then  -- the question: Yes to 3, No to NO
            sh.event_msg(true, key("c5_manhole_ask"), 3, NO, 0, false)
        elseif step == 3 then  -- she steps onto the kerb at the cover as the bars come in
            player_at(P.KNEEL.x, P.KNEEL.z, 0)
            sh.cutscene_border(BARS_IN)
            cut("kneel")
            sh.event_step_increment(0)
        elseif step == 4 then
            sh.event_wait_timer(3277, false)  -- 0.8 s
        elseif step == 5 then  -- she kneels at it, her hands at the iron (her weapon put away), and stays down
            sh.held_item_hide()
            cybil_anim.play("saddlebag", { blend_in = 0.6, hold = true })
            sh.event_step_increment(0)
        elseif step == 6 then
            sh.event_wait_timer(11469, false)  -- 2.8 s
        elseif step == 7 then  -- to black
            sh.event_step_increment_after_fade(2, true, 0, 0, false)
        elseif step == 8 then  -- in the dark the cover scrapes aside
            if not scraped then
                scraped = true
                sh.sound.play("manhole_scrape", 0, 0)
                set("manhole_moved")
                cut("open")
            end
            sh.event_wait_timer(10240, false)  -- 2.5 s
        elseif step == 9 then  -- the open manhole
            sh.event_step_increment_after_fade(2, false, 0, 0, false)
        elseif step == 10 then  -- a look at it
            sh.event_wait_timer(4915, false)  -- 1.2 s
        elseif step == 11 then  -- she gets up
            if not rose then
                rose = true
                cybil_anim.stop(0.9)
            elseif not cybil_anim.playing() then
                sh.held_item_show()
                sh.event_step_increment(0)
            end
        elseif step == 12 then
            sh.event_msg(false, key("c5_manhole_done"), 0, 0, 0, false)
        elseif step == OUTRO then  -- the bars go, the play camera comes back
            shot = nil
            sh.cutscene_border(BARS_OUT)
            sh.camera_auto_return(true)
            sh.event_step_increment(0)
        elseif step == OUTRO + 1 then
            sh.event_wait_timer(4096, false)
        else  -- the end, and No's: nothing has changed
            sh.player_freeze(false)
            return true
        end
        return false
    end
    sh.player.freeze(false)  -- an event starts only while the player is free
    if sh.event.run(event) then
        for _ = 1, 30 * 300 do
            wait_frames(1)
            if not sh.event.running() then break end
        end
        quiet = 12
    else  -- no event of the script now: her line over play, the cover off without the question
        talk(P, "c5_manhole_1")
        set("manhole_moved")
    end
end

-- She has to look at it: within 1.1 m of its kerb (or on it) and turned to the hatch's middle to within 45 degrees,
-- from any side (it is round on the ground, no door with a front).
MANHOLE_PARK.KERB = { -191.25, -188.75, 131.5, 133.37 }  -- x0, x1, z0, z1
MANHOLE_PARK.MID = { x = -190.0, z = 132.465 }           -- the hatch's middle
function MANHOLE_PARK.faced()
    local k, c = MANHOLE_PARK.KERB, MANHOLE_PARK.MID
    local px, _, pz = sh.player.pos()
    px, pz = px / Q, pz / Q
    local nx, nz = math.max(k[1], math.min(k[2], px)), math.max(k[3], math.min(k[4], pz))
    if (nx - px) ^ 2 + (nz - pz) ^ 2 > 1.1 * 1.1 then return false end
    local dx, dz = c.x - px, c.z - pz
    if dx * dx + dz * dz < 0.09 then return true end  -- standing over its middle
    return facing_within(math.floor(math.atan(dx, dz) / (2 * math.pi) * 4096) % 4096, 45)
end
spot("map6_s00", { x = MANHOLE_PARK.x, z = MANHOLE_PARK.z, r = 3.2, look = true, label = "manhole to the park",
    when = function() return reached("c4_done") and not reached("c5_down") and MANHOLE_PARK.faced() end,
    run = function()
        if not is("manhole_moved") then
            MANHOLE_PARK.move_cover()
            return
        end
        advance("c5_down")
        objective(nil)
        sh.player.freeze(true)
        fade_out()
        load_map(MAP.map6_s03, 11)  -- map6_s00 point 11: the hatch in the sewer to the Amusement Park
    end })

-- The ending, in the sewer to the park (map6_s03): the girl runs from her down the tunnel and she runs after her;
-- cockroaches on the way (MONSTERS); at the wire gate before the room of the ladder up to the park the parasite comes
-- down the bars and leaps on her; Cybil possessed gets up and walks off into the dark towards the park, where Harry
-- meets her; the mod's credits and the title. The actors are the mod's (chara/CybilSceneAlessa, CybilSceneParasite,
-- CybilSceneMonster): the game's models and clips played by the scene (their behaviour.lua: the clip, its keyframes
-- and pace, placed by the scene or standing on the ground). One table: main.lua is at Lua's limit of locals.
local C5 = {
    NOBODY = "cybil_story/NOBODY.glb",
    -- the walk-in line across the tunnel a few steps north of the hatch's ladder (she lands facing its dead end)
    CHASE_BOX = { -23.0, -17.0, 28.0, 30.0 },  -- x0, x1, z0, z1
    GIRL = { x = -20.0, z = 36.0 },     -- where the girl stands when Cybil sees her, at the edge of her light
    -- her way off: up the tunnel, round the corner into the low tunnel east (beyond: the legs past the corner), gone
    -- in its dark
    GIRL_WAY = { { x = -20.0, z = 59.0 }, { x = -15.0, z = 60.2, beyond = true },
                 { x = -0.5, z = 60.2, beyond = true } },
    -- the girl's clips (chara/GhostChildAlessa, TAR, the table "ghost_child_alessa"): her walk (keyframes 0-27,
    -- two steps) played quick for a run, about 30 keyframes to the metre; her watching stance (112-127)
    GIRL_RUN = { clip = 1, k0 = 0, k1 = 27, per_m = 30, steps = { 6, 20 } },
    GIRL_STAND = { clip = 7, k0 = 112, k1 = 127 },
    -- her pace, m a second (Cybil runs at 4): `far` while Cybil is `from_m` or more behind her, rising to `near` as
    -- she comes within `to_m`, `beyond` round the corner; she gains at most `gain` m a second each second and, once
    -- frightened, never slows down, so Cybil never catches her
    GIRL_PACE = { far = 1.8, near = 4.9, beyond = 6.2, from_m = 8.0, to_m = 4.5, gain = 3.0 },
    -- the wire gate before the room of the ladder up to the park: a brick wall across the tunnel (x 71 to 72) with
    -- an arched way through (z 19.5 to 20.5) between two panels of wire mesh (z 18 to 19.5 and 20.5 to 22)
    GATE = { x = 71.0, z = 20.0 },
    STAND = { x = 70.3, z = 20.0 },     -- where she stands in front of the arch, facing east
    -- the walk-in box: wall to wall across the tunnel (z 18 to 22) a step before the arch, and on through the arch,
    -- so there is no way past it
    GATE_BOX = { 69.0, 73.0, 17.5, 22.5 },  -- x0, x1, z0, z1
    PARASITE_TOP = { x = 70.65, y = -2.75, z = 20.75 },  -- on the mesh left of the arch, up in the dark
    PARASITE_LOW = { x = 70.65, y = -1.95, z = 20.75 },  -- where it stops, a little above her head
    -- the parasite's own animations (parasite_crawl_down, parasite_leap of chara/cybil_npc_anim.lua); false: it
    -- squirms and the script squeezes and stretches it
    PARASITE_ANIMS = true,
    -- Monster Cybil's clips (chara/MonsterCybil, MSB, the table "monster_cybil"; a clip is a status / 2 there):
    -- her walk of the park's scenes (status 41, keyframes 0-23; status 3 is the same walk with a speed only her
    -- fight's behaviour gives it); lying on the floor (status 31, 321-343, as she lies when the parasite has left
    -- her); standing (the walk's first keyframe). The park has no rise: its clips cut from standing to lying.
    MONSTER_WALK = { clip = 20, k0 = 0, k1 = 23, per_m = 18, steps = { 5, 16 } },
    MONSTER_LIE = { clip = 15, k0 = 321, k1 = 343, rate = 5 },
    MONSTER_STAND = { clip = 20, k0 = 0, k1 = 0 },
    -- her part variants (chara/MonsterCybil/part_variants.json, as her fight sets them): the gun in its holster, one head
    HELD = 17,
    -- the music of the end: the game's Good+ credits theme, a streamed recording of 3:12 (sounds/sounds.json),
    -- from the first picture at the gate on through the credits and under the results sheet, without a restart
    MUSIC = "staff_roll_music_good_plus",
    CREDITS = "menu/credits.json",  -- the credits, a veil roll over parts of the game's movies
    ENDING = "OTHER SIDE",          -- the word beside "Ending" on the results sheet
    WORLD_FADE = 2.5,               -- seconds in which the world's sounds die away under the music
    -- what the ending's scenes play themselves: the wet sound on the mesh, her fall, the thing on her
    SCENE_SOUNDS = { "hanged_scratcher_idle", "harry_body_fall", "hanged_scratcher_damage_airborne" },
}

-- How many things her story lets her pick up: her pickups and the things of her story (the divisor of the results
-- sheet's "Items"; her starting kit is not picked up and is not counted, as Harry's is not).
function C5.items_total()
    local n = 0
    for _, p in ipairs(PICKUPS) do
        if p.counted ~= false then n = n + 1 end
    end
    for _ in pairs(STORY_ITEMS) do n = n + 1 end
    return n
end

-- Starts the music of the end, once. Everything the sewer plays gives way to it: its music (the mute bit of the
-- music's status) and, over C5.WORLD_FADE seconds, all of the world's sounds (sh.sound.world_fade: the map's loops
-- and effects, the monsters, the walkie's noise). Her steps keep their level, and so do the scene's own cues
-- (C5.SCENE_SOUNDS). The engine lifts the fade by itself at the title and on the next map.
function C5.music_start()
    if C5.music_on then return end
    C5.music_on = true
    if sh.sound.world_fade then sh.sound.world_fade(0, C5.WORLD_FADE, { keep_steps = true, keep = C5.SCENE_SOUNDS }) end
    sh.sound.set_bgm_flags(sh.sound.bgm_flags() | 2)
    sh.sd_call(C5.MUSIC)
    sh.log("cybil_story: the ending's music starts (" .. C5.MUSIC .. ")")
end

-- An actor of the ending and what it plays: p {clip, k0, k1, steps}, rate keyframes a second (backwards when
-- negative); opts.loop, opts.from (a keyframe), opts.free (placed by the scene, off the ground), opts.held.
function C5.play(slot, p, rate, opts)
    if not alive(slot) then return end
    opts = opts or {}
    local E = sh.entity
    E.set(slot, "pup_clip", p.clip)
    E.set(slot, "pup_k0", math.min(p.k0, p.k1))
    E.set(slot, "pup_k1", math.max(p.k0, p.k1))
    E.set(slot, "pup_loop", opts.loop and 1 or 0)
    E.set(slot, "pup_rate", math.floor(rate * Q))
    E.set(slot, "pup_kf", (opts.from or p.k0) * Q)
    E.set(slot, "pup_set", 1)
    E.set(slot, "pup_step_a", p.steps and p.steps[1] or -1)
    E.set(slot, "pup_step_b", p.steps and p.steps[2] or -1)
    if opts.free ~= nil then E.set(slot, "pup_free", opts.free and 1 or 0) end
    if opts.held then E.set(slot, "pup_held", opts.held) end
end
function C5.rate(slot, rate)
    if alive(slot) then sh.entity.set(slot, "pup_rate", math.floor(rate * Q)) end
end
function C5.squash(slot, sx, sy, sz)
    if not alive(slot) then return end
    sh.entity.set(slot, "pup_sx", math.floor(sx * Q))
    sh.entity.set(slot, "pup_sy", math.floor(sy * Q))
    sh.entity.set(slot, "pup_sz", math.floor(sz * Q))
end
function C5.actor(chara, x, z, facing)
    casting = true
    local slot = sh.entity.spawn { chara = chara, x = m(x), z = m(z), rot = facing, ai = "full" }
    casting = false
    if slot then
        mine[slot] = "scene"
        cybil_anim.npc.stop(slot, 0)  -- an animation of the actor that had this slot before is not this one's
        -- its behaviour's first tick clears the scene's variables (props_clear): what the scene sets before that is
        -- lost (the clip, pup_free: the parasite fell off the mesh, the body stood instead of lying)
        for _ = 1, 10 do
            if not alive(slot) or sh.entity.get(slot, "control_state") ~= 0 then break end
            wait_frames(1)
        end
    end
    return slot
end
function C5.heading(fx, fz, tx, tz)
    return math.floor(math.atan(tx - fx, tz - fz) / (2 * math.pi) * 4096) % 4096
end
-- The floor's height (metres, y down) at x, z.
function C5.floor(x, z)
    local _, g = sh.world.walkable(m(x), m(z))
    if not g or g >= NO_GROUND then return select(2, sh.player.pos()) / Q end
    return g / Q
end

-- The girl runs her way off, quicker as Cybil comes close behind and quicker still round the corner, turning smoothly
-- into each leg of it; her run's cadence follows her pace, so her feet keep to the floor. At its end, out of Cybil's
-- sight in the low tunnel, she is gone.
function C5.girl_runs(girl)
    local run, P = C5.GIRL_RUN, C5.GIRL_PACE
    local pace = P.far
    local played = cybil_anim.npc.play(girl, "alessa_run", { loop = true, blend_in = 0.15 })
    C5.play(girl, run, pace * run.per_m, { loop = true })
    for _, to in ipairs(C5.GIRL_WAY) do
        while alive(girl) do
            local x, y, z = sh.entity.position(girl)
            x, z = x / Q, z / Q
            local dx, dz = to.x - x, to.z - z
            local d = math.sqrt(dx * dx + dz * dz)
            local dt = math.min(math.max(sh.delta_time_get() / Q, 1 / 60), 0.1)
            local k = math.min(1, math.max(0, (P.from_m - distance_to(x, z)) / (P.from_m - P.to_m)))
            local want_pace = to.beyond and P.beyond or P.far + (P.near - P.far) * k
            if want_pace > pace then pace = math.min(want_pace, pace + P.gain * dt) end
            if played then
                cybil_anim.npc.play(girl, "alessa_run", { loop = true, speed = pace / 2.2 })
            end
            C5.rate(girl, pace * run.per_m)
            local step = pace * dt
            if d <= step then
                sh.entity.set_position(girl, m(to.x), y, m(to.z))
                break
            end
            sh.entity.set_position(girl, m(x + dx / d * step), y, m(z + dz / d * step))
            local want = C5.heading(x, z, to.x, to.z)
            local _, now = sh.entity.rotation(girl)
            local turn = (want - now + 2048) % 4096 - 2048
            local most = math.floor(4096 * 1.25 * dt)  -- a quarter turn in a fifth of a second
            sh.entity.set_rotation(girl, 0, (now + math.max(-most, math.min(most, turn))) % 4096, 0)
            wait_frames(1)
        end
    end
    if alive(girl) then sh.entity.remove(girl) end
end

-- 1. The girl in the tunnel: she sees Cybil and runs; "Hey! Wait!"; Cybil runs after her and the pad is hers.
function C5.chase()
    sh.player.freeze(true)
    C2.clear_monsters()
    local g = C5.GIRL
    local gy = C5.floor(g.x, g.z)
    local px, py, pz = sh.player.pos()
    local x, y, z = px / Q, py / Q, pz / Q
    local girl = C5.actor("CybilSceneAlessa", g.x, g.z, C5.heading(g.x, g.z, x, z))
    C5.play(girl, C5.GIRL_STAND, 5, { loop = true })
    C2.bars(true)
    face(g.x, g.z)
    local turned = false
    local skipped = C2.film {
        -- over her right shoulder down the tunnel: a small figure at the edge of her light, looking at her
        { cam = { x + 0.55, y - 1.6, z - 1.7, g.x, gy - 0.85, g.z }, hold = 2.6 },
        -- on the girl, low: she stares, then turns and runs
        { cam = { g.x - 0.9, gy - 0.95, g.z - 3.2, g.x, gy - 0.8, g.z }, hold = 1.4,
          run = function(t)
              if t >= 0.9 and not turned then
                  turned = true
                  sh.spawn(function() C5.girl_runs(girl) end)
              end
          end },
        -- on Cybil from her side, a little ahead, her beam well past the lens (any nearer her front and the lamp's
        -- flare covers her): "Hey! Wait!"
        { cam = { x - 1.6, y - 1.45, z + 0.25, x, y - 1.5, z + 0.1 }, line = "c5_call", hold = 0.6 },
    }
    if not turned then sh.spawn(function() C5.girl_runs(girl) end) end
    if not skipped then
        -- she runs after her, seen from behind as she goes up the tunnel; the pad is hers mid-stride
        C2.run_after(g.x, g.z + 6, 1.3, { x - 0.4, y - 1.4, z - 2.4, g.x, gy - 1.2, g.z + 4 })
    end
    C2.bars(false)
    advance("lure")
end

-- 2. The gate: the parasite comes down its bars and leaps; 3. Cybil possessed gets up and walks off into the dark;
-- 4. "To be continued", the credits, the title.
function C5.ending()
    sh.player.freeze(true)
    C5.music_start()
    C2.clear_monsters()
    sh.player.flashlight(true)
    local s, gate = C5.STAND, C5.GATE
    local fy = C5.floor(s.x, s.z)
    player_at(s.x, s.z, 1024)
    C2.bars(true)
    local top, low = C5.PARASITE_TOP, C5.PARASITE_LOW
    local thing = C5.actor("CybilSceneParasite", top.x, top.z, 0)
    C5.play(thing, { clip = 1, k0 = 0, k1 = 19 }, 10, { loop = true, free = true })  -- its squirm
    -- head down on the bars: turned to face down the gate, towards the floor
    -- where it is, set again every tick (the engine would put a character standing on the floor)
    local pin = { top.x, top.y, top.z, 3072, 3072 }
    local function place(x, y, z, pitch, yaw) pin = { x, y, z, pitch, yaw } end
    local pinned = true
    sh.spawn(function()
        while pinned and alive(thing) do
            sh.entity.set_position(thing, m(pin[1]), m(pin[2]), m(pin[3]))
            sh.entity.set_rotation(thing, pin[4], pin[5], 0)
            wait_frames(1)
        end
    end)
    crackle[#crackle + 1] = thing
    local hx, hy, hz = s.x, fy - 1.55, s.z  -- her eyes
    local skipped = C2.film {
        -- behind her as she comes up to the arch and stops in it, her beam on the dark beyond
        { cam = { s.x - 2.4, fy - 1.75, s.z + 0.5, gate.x + 2.0, fy - 1.3, gate.z }, hold = 2.0 },
        -- a wet sound close by; her face, from beside the arch, nearly side on (from nearer her front the lamp's
        -- flare sits on her face): "Hello? Is someone there?"
        { cam = { s.x + 0.3, fy - 1.45, s.z - 1.05, s.x + 0.05, fy - 1.5, s.z }, line = "c5_hello", hold = 0.4,
          start = function() sh.sfx_3d_at("hanged_scratcher_idle", m(top.x), m(top.y), m(top.z)) end },
        -- from behind her shoulder the camera tilts slowly up the mesh beside the arch, into the dark at its top
        { cam = { s.x - 1.2, fy - 1.45, s.z - 0.6, top.x, fy - 1.4, top.z },
          to = { s.x - 1.2, fy - 1.45, s.z - 0.6, top.x, top.y + 0.05, top.z }, move = 2.4, hold = 2.6,
          start = function() sh.sfx_3d_at("hanged_scratcher_idle", m(top.x), m(top.y), m(top.z)) end },
        -- it comes down the mesh head first, towards her light (the mod's parasite_crawl_down over its squirm)
        { cam = { s.x - 1.2, fy - 1.45, s.z - 0.6, top.x, top.y + 0.05, top.z },
          to = { s.x - 1.2, fy - 1.45, s.z - 0.6, low.x, low.y + 0.1, low.z }, move = 2.4, hold = 2.6,
          start = function()
              if C5.PARASITE_ANIMS then
                  cybil_anim.npc.play(thing, "parasite_crawl_down", { loop = true, blend_in = 0.2 })
              end
          end,
          run = function(t)
              local k = math.min(1, t / 2.4)
              k = k * k * (3 - 2 * k)
              place(top.x, top.y + (low.y - top.y) * k, top.z, 3072, 3072)
          end },
        -- from where her eyes are: it gathers itself on the mesh and leaps at her face (the mod's parasite_leap:
        -- coiled 0.5 s, off at 0.65 s, in the air 0.5 s; without it the body squeezes flat and stretches)
        { cam = { hx, hy, hz, low.x, low.y, low.z }, hold = 1.3,
          start = function()
              -- the lens is where her eyes are: her own head would fill the picture, so she is nobody from here on
              holster.held = true
              sh.chara.model_override("Harry", C5.NOBODY)
              cybil_anim.npc.stop(thing, 0)
              C5.leaping = C5.PARASITE_ANIMS
                  and cybil_anim.npc.play(thing, "parasite_leap", { hold = true, blend_in = 0.1 })
          end,
          run = function(t)
              local off, flight = 0.65, 0.5
              if not C5.leaping then
                  off, flight = 0.9, 0.4
                  if t < off then
                      local k = t / off
                      C5.squash(thing, 1 + 0.25 * k, 1 - 0.35 * k, 1 + 0.25 * k)
                  else
                      C5.squash(thing, 0.85, 1.35, 0.85)
                  end
              end
              if t >= off then
                  -- the leap: an arc from the mesh to just before the lens (any nearer and the lens clips it)
                  local u = math.min(1, (t - off) / flight)
                  local nx, ny, nz = low.x - hx, low.y - hy, low.z - hz
                  local nd = math.sqrt(nx * nx + ny * ny + nz * nz)
                  local ex, ey, ez = hx + nx / nd * 0.3, hy + ny / nd * 0.3, hz + nz / nd * 0.3
                  local ax = low.x + (ex - low.x) * u
                  local az = low.z + (ez - low.z) * u
                  local ay = low.y + (ey - low.y) * u - 0.05 * math.sin(u * math.pi)  -- along the lens's own line
                  place(ax, ay, az, (3072 + math.floor(1024 * u)) % 4096, 3072)
              end
          end },
    }
    -- the impact: the thing over the lens, black, her light gone, its cry, her body falling in the water
    sh.fade(false)
    sh.sfx("harry_body_fall")
    sh.sfx_3d_at("hanged_scratcher_damage_airborne", m(hx), m(hy), m(hz))
    pinned = false
    if alive(thing) then sh.entity.remove(thing) end
    crackle = {}
    sh.player.flashlight(false)
    wait(2.5)
    -- the possessed body where she fell; the player is nobody now, standing off to the side with her light on the
    -- floor so the body is seen
    holster.held = true
    sh.chara.model_override("Harry", C5.NOBODY)
    -- she lies face down a step back from the arch; the rise ends 1.6 m further on, in the arch
    local bx0 = s.x - 0.9
    local body = C5.actor("CybilSceneMonster", bx0, s.z, 1024)
    local lie, stand = C5.MONSTER_LIE, C5.MONSTER_STAND
    C5.play(body, lie, 0, { held = C5.HELD })
    player_at(bx0 - 2.4, s.z - 1.0, C5.heading(bx0 - 2.4, s.z - 1.0, bx0, s.z))
    sh.player.flashlight(true)
    local walk = C5.MONSTER_WALK
    local away = { x = 80.5, z = 19.0 }  -- into the dark room of the ladder up to the park
    local walking = false
    local low_cam = { bx0 - 1.6, fy - 0.7, s.z + 2.0, bx0 + 0.9, fy - 0.6, s.z }
    -- low across the floor: the body on the wet concrete, still (the rise's first frame held). A character just
    -- spawned has no skeleton for the first ticks (the animation refuses it and the body would stand): asked again
    -- in the black until it takes.
    local rising = false
    for _ = 1, 20 do
        wait_frames(1)
        rising = cybil_anim.npc.play(body, "monster_cybil_rise", { hold = true, speed = 0, blend_in = 0 })
        if rising then break end
    end
    wait_frames(2)
    -- (the fade in only starts here: fade_in() would wait for it before the shot's camera is set, and the picture
    -- came back on the last shot's mesh)
    C2.film { { cam = { bx0 - 1.2, fy - 0.4, s.z + 1.5, bx0 + 0.7, fy - 0.25, s.z }, hold = 3.0,
                start = function() sh.fade(true) end } }
    -- it gets up (the mod's monster_cybil_rise: lifted by the back with the head hanging, on all fours, a knee,
    -- hunched, the head snaps up; 4 s); without it a cut in the black, and she is on her feet
    if rising then rising = cybil_anim.npc.play(body, "monster_cybil_rise", { hold = true, blend_in = 0 }) end
    if rising then
        C2.film { { cam = low_cam, hold = 4.1 } }
    else
        fade_out()
    end
    C5.play(body, stand, 0, { held = C5.HELD })
    if alive(body) then
        local _, by = sh.entity.position(body)
        sh.entity.set_position(body, m(bx0 + 1.6), by, m(s.z))
    end
    if rising then cybil_anim.npc.stop(body, 0) end
    s = { x = bx0 + 1.6, z = s.z }  -- where she stands now
    local face_cam = { s.x + 1.4, fy - 1.5, s.z + 0.1, s.x, fy - 1.45, s.z }  -- through the arch, at her face
    -- her dropped light from beside the lens, not into it
    player_at(s.x + 1.7, s.z + 0.7, C5.heading(s.x + 1.7, s.z + 0.7, s.x, s.z))
    C2.film {
        -- her face in the light from beyond the arch, standing still
        { cam = face_cam, hold = 2.6, start = function() if not rising then sh.fade(true) end end },
        -- and walks off through the arch into the dark, towards the park, seen from behind
        { cam = { s.x - 2.2, fy - 1.5, s.z + 1.0, away.x, fy - 1.0, away.z }, hold = 6.0,
          start = function() player_at(s.x - 2.6, s.z - 0.4, 1024) end,  -- the light behind her, after her
          run = function(t)
              if not alive(body) then return end
              if not walking then
                  walking = true
                  C5.play(body, walk, 1.0 * walk.per_m, { loop = true, held = C5.HELD })
              end
              local dt = math.min(math.max(sh.delta_time_get() / Q, 1 / 60), 0.1)
              local bx, by, bz = sh.entity.position(body)
              bx, bz = bx / Q, bz / Q
              local dx, dz = away.x - bx, away.z - bz
              local d = math.sqrt(dx * dx + dz * dz)
              if d > 0.05 then
                  sh.entity.set_position(body, m(bx + dx / d * dt), by, m(bz + dz / d * dt))
                  sh.entity.set_rotation(body, 0, C5.heading(bx, bz, away.x, away.z), 0)
              end
          end },
    }
    fade_out()
    if alive(body) then sh.entity.remove(body) end
    sh.player.flashlight(false)
    C2.bars(false)
    advance("ending")
    objective(nil)
    C5.credits()
end

-- On black: the caption, the mod's credits, the results sheet, the title screen.
-- The game's fade is drawn over its messages, so the black under the caption is a view of nothing: the camera far
-- below the map, looking further down, her light off; the fade is lifted once the camera is there and put back at the
-- end. The credits are the engine's veil roll (sh.credits, menu/credits.json: its text over parts of the game's
-- movies, as long as those run); the skip button ends them. Then the game's results sheet for her playthrough, the
-- music still playing (sh.story.finish: no save for a next game is offered, the sheet is followed by the title,
-- where the music stops). `ending` is the word beside "Ending" (C5.ENDING by default); `caption` the line on black
-- before the roll (c5_end_caption by default, false: none).
function C5.credits(ending, caption)
    local px, py, pz = sh.player.pos()
    local vx, vy, vz = px / Q, py / Q + 300.0, pz / Q
    local held = true
    sh.player.flashlight(false)
    sh.spawn(function()
        while held do
            sh.camera_pos(vx, vy, vz, 0, 0, 0, 0, 0, 0, 0, true)
            sh.camera_look(vx, vy + 10.0, vz + 0.1, 0, 0, 0, 0, 0, 0, 0, true)
            wait_frames(1)
        end
    end)
    wait_frames(3)
    sh.screen_fade_status_set(1)
    local skipped = false
    if caption ~= false then skipped = line(caption or "c5_end_caption") end
    if not (sh.credits and sh.story.finish) then  -- an engine without the roll: the pages of text, then the title
        for _, name in ipairs({ "c5_credits_1", "c5_credits_2", "c5_credits_4" }) do
            if skipped or line(name) then break end
        end
        sh.screen_fade_status_set(5)
        wait(1.0)
        held = false
        sh.game_warm_boot()
        return
    end
    sh.screen_fade_status_set(5)
    local ok, err = sh.credits.start(C5.CREDITS)
    sh.log(ok and "cybil_story: the credits roll" or ("cybil_story: no credits: " .. tostring(err)))
    local ticks = 0
    while sh.credits.running() do
        wait_frames(1)
        ticks = ticks + 1
        if ticks > 60 and sh.input_action("skip", 1) then sh.credits.stop() end
    end
    held = false
    C5.music_on = nil
    sh.story.finish { clear_save = false, ending = ending or C5.ENDING, keep_music = true,
                      items_total = C5.items_total() }
    sh.state_set(2)  -- the status menu, which opens on the results sheet
end

-- ---------------------------------------------------------------------------------------------------------------
-- The UFO ending: once she has read the sign on the wall by the manhole to the park (sign_read), the Channeling
-- Stone from the store of Old Silent Hill (PICKUPS) used from the inventory calls them. A cartoon of the mod's own
-- pictures (pictures/cybil_story/ufo, 320x240) to the song of the game's own UFO ending, then her credits and the
-- results sheet with the ending "UFO". Before the sign the stone does what the game's does where it has no use.
C5.UFO = {
    MUSIC = "ufo_ending_voice_2",   -- the game's UFO song (XA 35_26008, file 1 channel 0, 2:53)
    FROM = 8.0,                     -- seconds into it the cartoon starts
    FADE_IN = 2.0,                  -- seconds it rises from silence
    DIR = "pictures/cybil_story/ufo/",
    ENDING = "UFO",
    FADE_OUT = 2.5,                 -- the last picture goes to black, as the song ends
    MUSIC_FADE_FROM = 60,           -- the song dies away from this picture on (the last four)
    MUSIC_SILENT_BEFORE = 0.75,     -- and is silent this many seconds before the last picture ends
    -- A trial pace (the owner's): pictures 1-5 at the written speed, the rest one and a half times as fast; 1 and 1 is the table as written.
    SPEED_FIRST = 1.0, SPEED_FIRST_LAST = 5, SPEED_REST = 1.5,
    -- {picture, seconds on screen, how it comes in, seconds of the change}: 165 s, the song from 0:08 to its end.
    -- Each part starts where the song changes (the song's own time in brackets)
    SLIDES = {
        -- (0:08) the yard by the park's manhole at night, Cybil at the painted wall; she looks up: lights
        { "ending_001", 4.5, "fade_black", 2.5 }, { "ending_002", 3.5, "crossfade", 1.2 },
        { "ending_003", 3.0, "cut", 0 }, { "ending_004", 3.0, "crossfade", 0.8 },
        -- (0:22) the saucer's beam; two of them come down, read her badge, talk; up she goes
        { "ending_005", 3.5, "flash_white", 1.0 }, { "ending_006", 3.0, "crossfade", 0.6 },
        { "ending_007", 3.0, "cut", 0 }, { "ending_008", 3.0, "cut", 0 }, { "ending_009", 3.0, "cut", 0 },
        { "ending_010", 3.5, "flash_white", 0.8 },
        -- (0:41) into the saucer and away; above the clouds she has the wheel; Harry and Cheryl in another one
        { "ending_011", 3.0, "crossfade", 1.0 }, { "ending_012", 3.5, "crossfade", 1.2 },
        { "ending_013", 3.5, "fade_black", 1.4 }, { "ending_014", 3.0, "crossfade", 0.8 },
        { "ending_015", 2.5, "cut", 0 }, { "ending_016", 3.5, "fade_black", 1.0 },
        -- (1:00) waves; Kaufmann and Lisa come alongside, closer, closer: the crash
        { "ending_017", 3.0, "crossfade", 0.6 }, { "ending_018", 3.0, "cut", 0 }, { "ending_019", 3.0, "cut", 0 },
        { "ending_020", 3.0, "fade_black", 0.8 }, { "ending_021", 2.5, "crossfade", 0.6 },
        { "ending_022", 2.0, "cut", 0 }, { "ending_023", 1.5, "flash_white", 0.5 },
        -- (1:18) dented saucers, Lisa waving, the facepalm, the ticket book
        { "ending_024", 3.0, "flash_white", 0.6 }, { "ending_025", 3.0, "cut", 0 }, { "ending_026", 2.5, "cut", 0 },
        { "ending_027", 2.5, "crossfade", 0.5 }, { "ending_028", 3.0, "cut", 0 },
        -- (1:32, the song's stops) the ticket on Kaufmann's windscreen, one for Harry too
        { "ending_029", 3.0, "cut", 0 }, { "ending_030", 3.0, "cut", 0 }, { "ending_031", 3.0, "cut", 0 },
        { "ending_032", 2.5, "cut", 0 }, { "ending_033", 3.0, "crossfade", 0.5 }, { "ending_034", 2.5, "cut", 0 },
        -- (1:49) tickets for everybody
        { "ending_035", 3.0, "cut", 0 }, { "ending_036", 3.0, "cut", 0 }, { "ending_037", 3.5, "cut", 0 },
        { "ending_038", 3.5, "cut", 0 },
        -- (2:02) a purple saucer: Alessa and Dahlia
        { "ending_039", 3.5, "fade_black", 1.2 }, { "ending_040", 3.0, "crossfade", 0.8 },
        { "ending_041", 2.5, "cut", 0 }, { "ending_042", 3.0, "cut", 0 },
        -- (2:14, the loud end) waves back; something in a cage behind her seat: the dog of Bachman Road, a biscuit,
        -- a hug
        { "ending_043", 1.75, "cut", 0 }, { "ending_044", 2.0, "cut", 0 }, { "ending_045", 2.0, "cut", 0 },
        { "ending_046", 1.5, "cut", 0 }, { "ending_047", 1.5, "crossfade", 0.4 }, { "ending_048", 2.0, "cut", 0 },
        { "ending_049", 2.0, "cut", 0 }, { "ending_050", 2.0, "cut", 0 }, { "ending_051", 2.0, "cut", 0 },
        { "ending_052", 1.75, "cut", 0 }, { "ending_053", 2.0, "crossfade", 0.5 }, { "ending_054", 1.75, "cut", 0 },
        { "ending_055", 2.0, "cut", 0 }, { "ending_056", 1.75, "flash_white", 0.6 }, { "ending_057", 1.75, "cut", 0 },
        { "ending_058", 1.75, "cut", 0 }, { "ending_059", 2.0, "cut", 0 },
        -- (2:45, the song's last bars) four saucers fly off over the clouds and are gone
        { "ending_060", 2.0, "fade_black", 1.0 }, { "ending_061", 1.5, "crossfade", 1.0 },
        { "ending_062", 1.5, "crossfade", 1.0 }, { "ending_063", 2.5, "crossfade", 1.0 },
    },
}

-- The stone's Use: taken by her story once she has read the sign (the inventory closes as after any use); the
-- ending starts when the game is back.
sh.hooks.on("item.use", function(ev)
    if ev.item ~= "ChannelingStone" and ev.item ~= "silenthill:ChannelingStone" then return end
    if not hers() or not is("as_cybil") or not is("sign_read") or C5.ufo_called or busy then return end
    ev.taken = true
    C5.ufo_called = true
    sh.log("cybil_story: the Channeling Stone is used after the sign: the UFO ending")
end, { id = "ufo_stone" })

sh.hooks.on("game.tick", function()
    if not C5.ufo_called or busy then return end
    if sh.game.screen() ~= "InGame" or sh.event.sys_state() ~= 0 then return end
    scene(C5.ufo)
end, { id = "ufo_start" })

function C5.ufo()
    local U = C5.UFO
    sh.player.freeze(true)
    C2.clear_monsters()
    if sh.sound.world_fade then sh.sound.world_fade(0, 1.5, { keep_steps = false }) end
    sh.sound.set_bgm_flags(sh.sound.bgm_flags() | 2)
    fade_out()
    sh.player.flashlight(false)
    local slides = {}
    for i, f in ipairs(U.SLIDES) do
        local k = (i <= U.SPEED_FIRST_LAST) and U.SPEED_FIRST or U.SPEED_REST
        slides[i] = { image = U.DIR .. f[1] .. ".png", duration = f[2] / k, transition = f[3], transition_time = f[4] / k }
    end
    local ok, err = sh.slideshow.start { slides = slides, fade_out = U.FADE_OUT }
    if not ok then
        sh.log("cybil_story: no UFO cartoon: " .. tostring(err))
    else
        sh.sound.play_from(U.MUSIC, U.FROM, { fade_in = U.FADE_IN })
        sh.log("cybil_story: the UFO cartoon starts (" .. #slides .. " pictures)")
        local total = 0
        for _, sl in ipairs(slides) do total = total + sl.duration end
        local ticks, fading = 0, false
        while sh.slideshow.running() do
            wait_frames(1)
            ticks = ticks + 1
            -- quieter and quieter over the last pictures, from the scaled durations, so a new pace keeps it right
            local at = sh.slideshow.slide()
            if not fading and at and at >= U.MUSIC_FADE_FROM then
                fading = true
                local left = total - sh.slideshow.time() - U.MUSIC_SILENT_BEFORE
                sh.sound.fade(U.MUSIC, 0, math.max(left, 0), true)
                sh.log(string.format("cybil_story: the UFO song dies away over %.2f s", math.max(left, 0)))
            end
            if ticks > 60 and sh.input_action("skip", 1) then
                sh.slideshow.stop()
                sh.sd_call("stop_xa_audio")
            end
        end
    end
    C5.ufo_called = false
    set("ufo_ending")
    objective(nil)
    -- her credits to the music of her other ending, then the sheet
    C5.music_start()
    C5.credits(U.ENDING, false)
end

local function chapter_5_sewer()
    -- the cover she pried off is the one Harry later finds removed (set here: on the Resort map the flag would
    -- start the game's own way down at once)
    set("M6S00_ManholeCoverRemovedSeen")
end

-- After the game's scene of her climbing down the hatch, a few steps up the tunnel: the girl.
spot("map6_s03", { x = -20.0, z = 29.0, r = 3.0, box = C5.CHASE_BOX, label = "the girl in the tunnel",
    when = function()
        return reached("c5_down") and not reached("lure") and is("M6S03_HatchDescendCutsceneDone")
            and not sh.game.cutscene()
    end,
    run = C5.chase })
-- The wire gate before the room of the ladder up to the park: she walks into it (the box across the whole tunnel in
-- front of the arch and through it, so there is no way past it).
spot("map6_s03", { x = C5.STAND.x, z = C5.STAND.z, r = 0, box = C5.GATE_BOX, label = "the gate: the parasite",
    when = function() return reached("lure") and not reached("ending") end,
    run = C5.ending })

-- =================================================================================================================
-- Every map load: the look, her walkie's noise, then what the chapter stages there.

local STAGE = {
    map0_s01 = cafe_inside,
    map2_s00 = chapter_1,
    map2_s02 = chapter_2_streets,
    map2_s04 = chapter_2_station,
    map4_s01 = chapter_2_antiques,
    map5_s00 = chapter_3_sewer,
    map5_s01 = chapter_4_resort,
    map5_s02 = C4.runner,
    map6_s01 = chapter_4_boat,
    map6_s00 = chapter_5_otherworld,
    map6_s03 = chapter_5_sewer,
}

-- A console jump to a chapter: the beats and the game's flags of the chapters before it.
local function apply_jump(c)
    local first = { "intro", "central", "blocked", "resort", "otherworld" }
    local flags = { {}, { "radio_taken", "pistol_taken", "dog_scene", "gatekey_taken" },
                    { "M2S02_AntiqueShopOpen", "M4S01_CabinetPushed", "M4S01_AntiqueShopCybilCutsceneDone", "cutters_taken",
                      "harry_gone_c2" },
                    { "M5S00_SewerEntryLadderDone", "MapMark_FogSewer2F_OuterRightArrows" },
                    { "M6S01_BoatCabinEntered", "M6S01_CybilDahliaCutsceneDone", "harry_gone_c4" } }
    for i = 1, c do
        for _, flag in ipairs(flags[i]) do set(flag) end
    end
    sh.story.set(STORY)
    set("prologue_seen")
    set("M0S01_CafeCutsceneDone")
    set("as_cybil")
    give_her_kit()
    if c >= 2 and sh.item.count("WalkieTalkie") == 0 then
        sh.item.give("WalkieTalkie")
        radio_on()
    end
    if c >= 2 and sh.item.count(PISTOL) == 0 then her_pistol() end
    if c == 3 and sh.item.count("BoltCutters") == 0 then sh.item.give("BoltCutters") end
    if c > 1 then advance(BEATS[BEAT_OF[first[c]] - 1]) end
    if sh.item.count("HandgunBullets") == 0 then sh.item.give("HandgunBullets", 60) end
end

sh.hooks.on("map.load", function(ev)
    busy = false
    carcass = nil
    actors = {}
    OWN_AIM.slot = nil  -- her stand-in went with the map
    crackle = {}
    walkie_reset()
    -- her shots of the scene with the dog are over with any map change (and never saved as on)
    if is("scene_gun") then set("scene_gun", false) end
    if is("scene_shot") then set("scene_shot", false) end
    if is("scene_hold") then set("scene_hold", false) end
    if is("scene_music") then set("scene_music", false) end
    if is("harry_lying") then set("harry_lying", false) end  -- her night in the café (maps/map0_s01/events.lua)
    if mod.storage.jump then
        apply_jump(mod.storage.jump)
        mod.storage.jump = nil
    end
    whose_game()
    if not is("as_cybil") then
        -- her prologue walks her down the street (maps/map2_s00/events.lua) before the café scene: whose_game above
        return
    end
    look(true)
    populate(ev.map)
    -- the modding tools' overlay (F2) shows her live story: each place of hers on this map and her waiting monsters
    for i, sp in ipairs(spots[ev.map] or {}) do
        if not sp.anywhere and not (sp.unmarked and sp.unmarked()) then
            local kind = sp.door and "door, facing" or sp.point and "look, facing" or sp.box and "walk-in box"
                or sp.look and "action" or "walk-in"
            local r = sp.box and 0 or sp.r
            sh.world.mark("spot" .. i, { x = sp.x, z = sp.z, r = r, label = sp.label or ("spot " .. i), kind = kind })
        end
    end
    for _, p in ipairs(pending) do mark_waiting(p) end
    local stage = STAGE[ev.map]
    if stage then stage() end
end, { id = "stage" })

-- A console command to jump to a chapter (testing, or a player who wants to see one again).
function on_boot()
    sh.console.register {
        name = "cybil_chapter", group = "mods",
        help = "Cybil story: jump to a chapter (1..5) of the branch",
        args = { { name = "chapter", type = "int" } },
        run = function(args)
            local c = math.max(1, math.min(args.chapter, 5))
            -- "map" starts a new game on the map, which clears the flags: they are set when it has loaded.
            mod.storage.jump = c
            local to = { "map2_s00", "map2_s02", "map2_s02", "map5_s01", "map6_s00" }
            sh.console.exec("map " .. to[c])
            return "Cybil story: chapter " .. c
        end,
    }
end
