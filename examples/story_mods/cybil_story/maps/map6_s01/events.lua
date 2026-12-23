-- Cybil's story on the boat: the game's scene of Harry, Cybil and Dahlia (SIP) plays as it is, Harry the player, up
-- to where Cybil leaves the cabin. In the game she goes out onto the deck after "Cybil... Thanks." and Dahlia tells
-- Harry about the Flauros without her; in her story the scene ends there. She walks to the door to the deck (her
-- walk clip while the scene's track moves her, as maps/map4_s01/events.lua walks its two), and as she is through it
-- the picture cuts to her in the passage outside: scripts/main.lua (after_meeting) puts her there and gives her the
-- pad. The game's fade back in on Harry never comes. A save of Harry's game keeps the game's scene.

local function her_story()
    return sh.flag.get("cybil_story:as_cybil")
end

local BUF = 15            -- the file buffer of the scene's tracks (SIP.DMS)
local SHE = 1             -- the scene's Cybil
local HER_WALK = 33       -- the game's steps: Harry's thanks, then she walks to the door to the deck
local HER_EXIT = 35       -- the game's step: she is gone through the door, it opens
local HER_END = 60        -- her step, after the game's last
local WALKS = 1024        -- Q12 metres a second: a track that moves faster than this is walking

-- Walking or standing by what her track does (as maps/map4_s01/events.lua).
local walking, last_at = false, nil
local function pose(t)
    local x, _, z = sh.cutscene.transform("SIBYL", t, BUF)
    local was = last_at
    last_at = { x, z }
    local dt = sh.delta_time_get()
    local moves = false
    if was and dt > 0 then
        local dx, dz = x - was[1], z - was[2]
        -- a cut puts a character somewhere else at once: that is no walk
        local step = math.sqrt(dx * dx + dz * dz)
        moves = step * 4096 // dt > WALKS and step < 2048
    end
    if walking ~= moves then
        walking = moves
        sh.event_chara_anim(0, SHE, moves and "walk" or "stand_talk", false)
    end
end

-- The game's end of the scene without its fade back in and without Harry's mark of the lighthouse; the screen stays
-- black for the one tick until scripts/main.lua has put her in the passage.
local function her_end()
    sh.screen_fade_status_set(5)
    sh.npc.clear(1, 0, 0)
    sh.npc.clear(2, 0, 0)
    sh.map.set("cutscene_timer", -1)
    sh.map.set("lighthouse_door_hidden", 0)
    sh.player_freeze(false, true)
    sh.state_set(0)
    sh.light.flashlight_on()
    sh.world.effects_update(7, 4)
    sh.water_effect_disable()
    sh.light.flashlight_fix()
    sh.light.set_intensity(4096)
    sh.camera.auto_return(true)
    sh.sd_call("stop_xa_audio")
    sh.flag_set("M6S01_CybilDahliaCutsceneDone", true)
    sh.held_item_show()
    sh.player.weapon_restore()
    sh.npc.anim_flags_set(0, 2)
    sh.cutscene_flag(false)
    sh.cutscene.border_reset()
end

extend("Cutscene_LighthouseCybilDahlia", function(base, ...)
    if not her_story() then return base(...) end
    local s = sh.event_step_get(0)
    if s == 0 then walking, last_at = false, nil end
    if sh.input_action("skip", 1) and s >= 3 and s < HER_EXIT then
        sh.event.step_set(0, HER_END)
        s = HER_END
    end
    if s >= HER_END then
        her_end()
        return
    end
    base(...)
    if s >= HER_WALK and s < HER_EXIT then
        local t = sh.map.get("cutscene_timer")
        if t >= 0 then pose(t) end
    elseif s == HER_EXIT then
        -- she is through the door: the cut to the passage, before the game's next shot of Harry and Dahlia
        sh.screen_fade_status_set(5)
        sh.event.step_set(0, HER_END)
    end
end)
