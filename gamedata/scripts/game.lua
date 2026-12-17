-- Silent Hill PC - base game script.
-- The engine runs gamedata/scripts/game.lua at boot; a mod replaces this file whole
-- (the highest-priority mod wins). Everything here is optional: a hook that is not
-- defined is simply never called, and without this file nothing changes at all.
--
-- Sandbox: the base/table/string/math libraries only; load, dofile, require, os, io
-- and friends are removed; every call has an instruction budget. API version 2.
--
-- Hooks (all optional):
--   on_boot()              once, right after the script runs
--   on_new_game()          when a new game starts (after the savegame is wiped)
--   on_map_load(map)       every map load; map is the map name, e.g. "map1_s02"
--   on_update()            every frame while the game runs - keep it light
--
-- Per-map scripts: gamedata/maps/<map>/events.lua (or a mod's copy) loads when that map
-- loads and may define on_boot() and on_update() of its own, in a separate sandbox.
--
-- API:
--   sh.log(msg)            log a line (level 0); sh.log(1, msg) for a warning
--   sh.api_version()       this file documents version 2
--   sh.engine.version      the engine version, e.g. "1.0.0" (also .major, .minor, .patch, .at_least(1, 2))
--   sh.flag_get(id)        story/event/pickup flag of the savegame (returns boolean)
--   sh.flag_set(id, v)     set or clear a flag (this is how the plot remembers)
--   sh.give_item(name, n)  put n of an item ("HealthDrink", "mymod:Crowbar"; items/<Name>.json) in the inventory
--   sh.player_pos()        x, y, z of the player, world units (4096 = 1 m)
--   sh.map_name()          the active map's name, e.g. "map1_s02"

-- The base game ships no scripted behaviour of its own but the story's gates of a
-- multiplayer game (below); this file is also a starting point for mods. A minimal mod:
--
--     local seen = {}
--     function on_map_load(map)
--         if not seen[map] then
--             seen[map] = true
--             sh.log("entered " .. map)
--         end
--     end

-- Multiplayer (docs/coop/rules.md): players go through doors and change maps on their own
-- and spread out; the moments the story needs every player together wait here until every
-- living player stands near (sh.coop.gather shows the others are awaited): a boss's start, a
-- way into a room or a map the story does not let anyone leave or stay out of, a door or a scene
-- whose end moves every player on the map (a room or a map load, a warp). The keys are a
-- map and the name of its event's handler, or, for an event without a handler (a message, a
-- room's door), the flag the event sets, or, for a door to another map that has neither, the
-- map it leads to; the values the radius in metres. Alone, or in a game without a session, the
-- hook never runs.
local STORY_GATES = {
    map1_s02 = {CutsceneCourtyardIntro = 10,          -- the other school's courtyard, where the ladder comes out
                MapEvent_LiftPlatform = 10},          -- the lift up to Split Head, one way
    map1_s05 = {Cutscene_CorridorLightFlash = 10},    -- Split Head's fight (the school's boss)
    map1_s06 = {M1S06_LeftBasement = 10},             -- out of the basement: the church bell and the map
    map2_s00 = {M2S00_DoorOfEclipsePassed = 10},      -- through the Door of Eclipse by the doghouse: darkness falls
    map3_s00 = {M3S00_HospitalEntered = 4},           -- into the hospital: Kaufmann (the save point is 9 m off)
    map3_s02 = {Cutscene_AlessaStairway = 10},        -- the floor the lift's extra button leads to: Alessa, darkness
    map3_s04 = {M3S04_ExaminationRoomEntered = 10},   -- the examination room: Lisa, then the other hospital
    map3_s05 = {M3S05_AlessaRoomEntered = 10},        -- the room where Alessa waits
    map4_s01 = {MapEvent_PushCabinet = 10,            -- the cabinet in the antique shop: Cybil, then the hole
                M4S01_HoleRoomEntered = 10,           -- the room of the hole: the way down
                Cutscene_CybilFindsHarry = 10},       -- to the hospital dream
    map4_s03 = {M4S03_FenceSteppedOn = 10,            -- the fence that falls into the Twinfeeler's arena
                Cutscene_TwinfeelerAttack = 10},      -- the Twinfeeler's fight
    map4_s04 = {M4S04_LisaRoomEntered = 10},          -- Lisa in the dream, then back to the shop
    map4_s05 = {M4S05_StairwellEntered = 10},         -- into the stairwell: Cybil, then the Floatstinger
    map5_s00 = {Cutscene_DrainKeyAmbush = 10},        -- the key in the drain: three Hanged Scratchers attack
    map6_s00 = {Cutscene_OtherworldSpreads = 10,      -- out of the sewer into the resort: the other world spreads
                M6S00_ManholeCoverRemovedSeen = 10},  -- the open manhole: down to the amusement park
    map6_s01 = {M6S01_BoatCabinEntered = 10},         -- the boat's cabin: Cybil and Dahlia
    map6_s02 = {Cutscene_UfoEnding = 10},             -- the UFO ending
    map6_s03 = {Cutscene_HatchClimbUp = 10},          -- up the ladder into the amusement park
    map6_s04 = {Cutscene_CybilBossIntro = 10},        -- Cybil possessed
    map7_s00 = {Cutscene_ElevatorSummons = 10},       -- the lift that takes Harry to nowhere
    map7_s01 = {M7S01_LisaWardEntered = 10},          -- Lisa's ward
    map7_s02 = {M7S01_LisaWardEntered = 10,           -- Lisa's ward
                M7S02_GhostAlessaCorridorTriggered = 10, -- Alessa's ghost in the corridor
                M7S02_AratronDoorFirstPassed = 10,    -- through the Aratron door: Dahlia and Kaufmann
                M7S02_LastDoorFirstPassed = 10},      -- through the last door: Alessa and Dahlia
    map7_s03 = {Cutscene_FinalBossIntro = 10},        -- the last fight
}

-- The story's doors that take every player through together: the door waits, as a gate does,
-- until every living player stands within the radius, then every player on the map goes
-- through it (play "door"), wherever he stands. A one-way way on whose far side a scene starts
-- at once belongs here: the others would be left behind and miss it.
local STORY_DOORS = {
    map1_s00 = {map1_s02 = 10},                       -- down the clock tower's ladder: the siren, the other school
}

-- The story's scenes whose handlers are scripts rather than cutscenes by their shape: every
-- player on the map plays them, as a cutscene, so that a scene that moves the player puts
-- every one of them on the same place (docs/coop/rules.md, section 3).
local STORY_SCENES = {
    map0_s00 = {CutsceneCherylIntoFog = true},            -- Cheryl runs off into the fog
    map0_s01 = {MapEvent_AirScreamerDeath = true},        -- the cafe: the Air Screamer falls
    map1_s02 = {CutsceneCourtyardIntro = true,            -- the other school's courtyard
                CutscenePhoneCall = true,                 -- the telephone in the other school
                MapEvent_LiftPlatform = true},            -- the lift up to Split Head: every player rides it
    map1_s05 = {Cutscene_CorridorLightFlash = true,       -- Split Head appears
                Cutscene_SplitHeadDefeated = true},       -- and falls
    map1_s06 = {Cutscene_OldTownBasement = true},         -- awake after the boss
    map2_s00 = {MapEvent_CherylsSketchbook = true,        -- Cheryl's sketchbook: to school
                MapEvent_AtWaterWorks = true},            -- at the water works
    map3_s05 = {Cutscene_AlessaConfrontation = true},     -- Alessa in the other hospital
    map4_s01 = {MapEvent_PushCabinet = true},             -- the cabinet before the hidden room: Cybil comes in
    map4_s03 = {M4S03_FenceSteppedOn = true,              -- the fence falls: every player is put on it and falls
                Cutscene_TvWallAwakens = true,            -- the wall of televisions
                Cutscene_TwinfeelerTvMessage = true,      -- the message on the screens
                Cutscene_TwinfeelerAttack = true,         -- the Twinfeeler bursts out
                Cutscene_TwinfeelerDive = true},          -- and falls
    map4_s05 = {MapEvent_CybilStairsScene = true,         -- Cybil at the stairs
                MapEvent_CybilAimScene = true},           -- Cybil aims at Harry, back to town
    map6_s01 = {Cutscene_LighthouseCybilLeaves = true},   -- Cybil has not come back
    map6_s02 = {Cutscene_LighthouseAlessa = true},        -- Alessa vanishes in the lighthouse
    map6_s04 = {Cutscene_CybilBossAims = true,            -- Cybil raises her gun
                Cutscene_CybilBossPhaseChange = true},    -- and drops into the water
    map7_s01 = {Cutscene_SlidingDoorsOpen = true},        -- the hospital's doors open by themselves
    map7_s02 = {Cutscene_GhostAlessaCorridor = true},     -- Alessa's ghost in the corridor
    map7_s03 = {Cutscene_EndingGood = true},              -- the good ending
}

-- A scene every player is put into that a player's own step or button starts (not the story's flags alone) waits,
-- as a gate does, until every living player stands within this radius: nobody is pulled across the map into a boss
-- or a scene he did not walk up to. The tables above may name another radius.
local SCENE_RADIUS = 10

-- The name an event goes by in the tables: its handler, else the flag it sets (the base
-- game's without its namespace).
local function story_key(ev)
    if ev.handler ~= "" then return ev.handler end
    if ev.flag ~= "" then return (ev.flag:gsub("^silenthill:", "")) end
    return ev.to or ""
end

sh.hooks.on("coop.event", function(ev)
    local key = story_key(ev)
    if key == "" then return end
    local scenes = STORY_SCENES[ev.map]
    if scenes and scenes[key] then
        ev:set("play", "gather")
    end
    local gates = STORY_GATES[ev.map]
    local radius = gates and gates[key]
    if not radius and ev.play == "gather" and ev.trigger ~= "always" then
        radius = SCENE_RADIUS
    end
    if radius and not sh.coop.gather(radius) then
        ev:cancel()
        return
    end
    local doors = STORY_DOORS[ev.map]
    local door = doors and doors[key]
    if door then
        if not sh.coop.gather(door) then
            ev:cancel()
            return
        end
        ev:set("play", "door")
        ev:set("radius", 0)
    end
end, {id = "story_gates"})
