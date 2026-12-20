-- What earns the base game's achievements (gamedata/achievements/<Name>.json say what they are called and how they
-- look). The engine runs this file in the game's script host right after game.lua; a mod may layer over it like any
-- script (docs/modding/scripting.md, "Script layers") or earn its own achievements from its scripts/main.lua.
--
-- The set follows the RetroAchievements set of Silent Hill (retroachievements.org, game 11252) by its authors;
-- each rule here reads the moment from the game's own flags and events, never from the console's memory.
-- Only the game's own story earns them: a mod's story (sh.story.active()) has its own.

local A = sh.achievement

local function own_story()
    return sh.story.active() == nil
end

-- A mod may leave out an achievement of the base game (or a test run has none): its rule then does nothing.
local function known(name)
    return A.get(name) ~= nil
end

local function earn(name)
    if own_story() and known(name) then
        A.unlock(name)
    end
end

local function hard()
    return sh.game.difficulty() == "hard"
end

-- A counter that only grows: the value a rule worked out, when it is more than the counter holds.
local function raise(name, value)
    if own_story() and known(name) and not A.is_unlocked(name) and value > A.progress(name) then
        A.set_progress(name, value)
    end
end

-- A story flag the game sets once, at the moment the achievement describes.
local ON_FLAG = {
    M0S01_CafeCutsceneDone = "WhatANightmare",
    M0S02_PickupChannelingStone = "ThatLight",
    M1S01_PickupGoldMedallion = "OldMansHand",
    M1S01_PianoPuzzleSolved = "BrokenNotes",
    M1S05_SplitHeadKilled = "WhosAfraidOfAReptile",
    M2S00_DoorOfEclypseOpen = "KeysForEclipse",
    M3S01_PickupUnknownLiquid = "OurLittleSecret",
    M3S03_PlateDoorCheckDone = "HarryInWonderland",
    M3S03_LisaVideoTapeWatched = "WhatIsKeepingThatChildAlive",
    M3S04_LisaCutsceneDone = "Loneliness",
    M4S03_TwinfeelerDefeated = "SandCastles",
    M4S05_FloatstingerKilled = "IllKillYou",
    M5S00_ExitLadderClimbedUp = "EwwEwwEww",
    M5S02_KaufmannBarFightCutsceneDone = "PagingDrKaufmann",
    M6S04_CybilSaved = "PourSomeSugarOnMeBaby",
    M6S04_CybilBossKilled = "MerryGoDown",
    M7S01_KeypadDoorUnlocked = "GrimReapersList",
    M7S01_PickupStoneOfTime = "TheStoneOfTime",
    M7S01_LisaDiaryAppeared = "WoundsThatWontHeal",
    M7S03_IncubusKilled = "MyHeaven",
    M7S03_IncubatorKilled = "Awakening",
}

-- The same bosses on the hard difficulty.
local ON_FLAG_HARD = {
    M1S05_SplitHeadKilled = "TheArcherAndTheBeast",
    M4S03_TwinfeelerDefeated = "ThePitOfCalamity",
    M4S05_FloatstingerKilled = "Erratic",
    M7S03_IncubusKilled = "Sifod",
    M7S03_IncubatorKilled = "ThankYou",
}

-- Through a part of the game without its map: the flag that ends the part, and the map pickups that must be clear.
local WITHOUT_MAP = {
    M1S05_SplitHeadKilled = { "LikeTheBackOfMyHandI", { "M1S00_PickupMap" } },
    M4S05_CybilStairsCutsceneDone = { "LikeTheBackOfMyHandII", { "M3S00_PickupMap", "M3S01_PickupMap" } },
    M5S00_ExitLadderClimbedUp = { "LikeTheBackOfMyHandIII", { "M5S00_PickupMap" } },
    M6S03_HatchDescendCutsceneDone = { "LikeTheBackOfMyHandIV", { "M5S01_PickupMap" } },
    M6S03_HatchClimbUpCutsceneDone = { "LikeTheBackOfMyHandV", { "M6S03_PickupMap" } },
}

-- The places where the Channeling Stone calls the UFO; UFOSighting<n> counts them in the game being played.
local UFO_PLACES = { "M1S03_ChannelingStoneUsed", "M4S05_ChannelingStoneUsed", "M5S01_ChannelingStoneUsed",
    "M6S01_ChannelingStoneUsed", "M6S02_ChannelingStoneUsed" }
local UFO_SIGHTINGS = { "UFOSightingI", "UFOSightingII", "UFOSightingIII", "UFOSightingIV", "UFOSightingV" }
local UFO_PLACE = {}
for _, flag in ipairs(UFO_PLACES) do
    UFO_PLACE[flag] = true
end

local function count_sightings()
    local seen = 0
    for _, flag in ipairs(UFO_PLACES) do
        if sh.flag.get(flag) then
            seen = seen + 1
        end
    end
    for _, name in ipairs(UFO_SIGHTINGS) do
        raise(name, seen)
    end
end

-- The refrigerator of Nowhere's kitchen: the Dagger of Melchior taken while the Ring of Contract is not, and the
-- kitchen left with it.
local dagger_without_ring = false

local function none_set(flags)
    for _, flag in ipairs(flags) do
        if sh.flag.get(flag) then
            return false
        end
    end
    return true
end

sh.hooks.on("flag.set", function(ev)
    if not ev.value then
        return
    end
    local flag = ev.flag
    if ON_FLAG[flag] then
        earn(ON_FLAG[flag])
    end
    if ON_FLAG_HARD[flag] and hard() then
        earn(ON_FLAG_HARD[flag])
    end
    local without = WITHOUT_MAP[flag]
    if without and none_set(without[2]) then
        earn(without[1])
    end
    if (flag == "M7S01_Door3x3AUnlocked" or flag == "M7S01_Door3x3BUnlocked")
        and sh.flag.get("M7S01_Door3x3AUnlocked") and sh.flag.get("M7S01_Door3x3BUnlocked") then
        earn("IlluminatingTheDarkness")
    end
    if UFO_PLACE[flag] then
        count_sightings()
    end
    if flag == "M7S02_PickupDaggerOfMelchior" and not sh.flag.get("M7S01_PickupRingOfContract") then
        dagger_without_ring = true
    end
end, { id = "achievements" })

sh.hooks.on("map.room_enter", function(ev)
    if dagger_without_ring and ev.prev_room ~= -1 then
        dagger_without_ring = false
        earn("WhatsGoingOnWithThatRefrigerator")
    end
end, { id = "achievements" })

-- Kills: what Harry had equipped when a monster fell. Every counter is kept across games and sessions.
local FIREARMS = { Handgun = true, Shotgun = true, HuntingRifle = true, HyperBlaster = true }
local MELEE = { KitchenKnife = true, SteelPipe = true, Hammer = true, Axe = true, Katana = true, Chainsaw = true,
    RockDrill = true }
local FIREARM_KILLS = { "TargetPractice", "Triggered", "GunControlAlessasNewNightmare" }
local MELEE_KILLS = { "KnifeToMeetYou", "FaFaFaBetter", "HammerinHarry" }
local WEAPON_KILLS = {
    Katana = "HarryTheWeeb",
    Chainsaw = "SilentHillChainsawMassacre",
    RockDrill = "DrillinLikeAVillain",
    HyperBlaster = "AGiftFromOuterSpace",
}
-- The characters that are not monsters Harry fights.
local NOT_MONSTERS = { Cat = true, Chicken = true, Cheryl = true, Cybil = true, Dahlia = true, Kaufmann = true,
    Lisa = true, Alessa = true, GhostChildAlessa = true, EndingCybil = true, EndingDahlia = true,
    EndingKaufmann = true, LockerDeadBody = true, DummyDoctor = true, DummyNurse = true, Padlock = true }

local function count(name)
    if known(name) and not A.is_unlocked(name) then
        A.add_progress(name)
    end
end

-- Scary Harry: melee kills in a row in one part of the game in the dark (the flashlight off, and the radio too where
-- it says so); a pause, a menu, a kill with a gun or the light switched on starts the row again.
local SCARY = {
    map1_s02 = { "ScaryHarryI", 5, true }, map1_s03 = { "ScaryHarryI", 5, true },
    map3_s03 = { "ScaryHarryII", 5, true }, map3_s04 = { "ScaryHarryII", 5, true },
    map3_s05 = { "ScaryHarryII", 5, true },
    map5_s00 = { "ScaryHarryIII", 5, false },
    map6_s00 = { "ScaryHarryIV", 10, true },
    map6_s03 = { "ScaryHarryV", 5, false },
    map7_s00 = { "ScaryHarryVI", 10, true }, map7_s01 = { "ScaryHarryVI", 10, true },
    map7_s02 = { "ScaryHarryVI", 10, true }, map7_s03 = { "ScaryHarryVI", 10, true },
}
local scary = { name = nil, row = 0, radio = false }

local function scary_reset()
    scary.row = 0
    scary.radio = false
end

local function scary_part()
    return SCARY[sh.map.name()]
end

sh.hooks.on("map.load", function()
    local part = scary_part()
    if not part or part[1] ~= scary.name then
        scary.name = part and part[1] or nil
        scary_reset()
    end
end, { id = "achievements" })

sh.hooks.on("menu.open", scary_reset, { id = "achievements" })

sh.hooks.on("radio.static", function()
    scary.radio = true
end, { id = "achievements" })

sh.hooks.on("game.new_game", function()
    dagger_without_ring = false
    scary.name = nil
    scary_reset()
end, { id = "achievements" })

sh.hooks.on("game.load", function()
    scary_reset()
end, { id = "achievements" })

local function scary_kill(weapon)
    local part = scary_part()
    if not part or A.is_unlocked(part[1]) then
        return
    end
    if not MELEE[weapon] or sh.light.flashlight_lit() or (part[3] and scary.radio) then
        scary_reset()
        return
    end
    scary.row = scary.row + 1
    if scary.row >= part[2] then
        earn(part[1])
    end
end

sh.hooks.on("entity.death", function(ev)
    if not own_story() or NOT_MONSTERS[ev.chara] or ev.weapon == "" then
        return
    end
    if FIREARMS[ev.weapon] then
        for _, name in ipairs(FIREARM_KILLS) do
            count(name)
        end
    elseif MELEE[ev.weapon] then
        for _, name in ipairs(MELEE_KILLS) do
            count(name)
        end
    end
    if WEAPON_KILLS[ev.weapon] then
        count(WEAPON_KILLS[ev.weapon])
    end
    scary_kill(ev.weapon)
end, { id = "achievements" })

-- The results sheet of a finished game: the ending, the rank (a star for every ten points), the time and the saves.
local ENDINGS = { good_plus = "TearsOf", good = "KillingTime", bad_plus = "She", bad = "Esperandote", ufo = "Ayyy" }
local RANKS = { { 30, "HarryTheOkay" }, { 50, "HarryTheGood" }, { 80, "HarryTheGreat" }, { 100, "HarryTheBest" } }

sh.hooks.on("game.results", function(ev)
    if ev.story ~= "" then
        return
    end
    if ENDINGS[ev.ending] then
        earn(ENDINGS[ev.ending])
    end
    for _, rank in ipairs(RANKS) do
        if ev.rank >= rank[1] then
            earn(rank[2])
        end
    end
    if ev.ending ~= "ufo" and ev.ending ~= "" and ev.seconds < 90 * 60 then
        earn("HarryTheSwift")
    end
    if ev.ending ~= "" and ev.saves <= 2 then
        earn("DaringHarry")
    end
    if ev.items >= 140 then
        earn("DoomsdayPrepper")
    end
end, { id = "achievements" })
