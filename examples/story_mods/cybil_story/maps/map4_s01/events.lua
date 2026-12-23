-- Cybil's story in Green Lion Antiques: the game's scene of Harry and Cybil (AQSH1) from her side. She is the player,
-- so the two tracks of the scene change hands: she follows the track of the one who comes in by the door, and Harry
-- (the scene's other character, drawn as Harry: scripts/main.lua look) the track of the one at the cabinet. The
-- scene begins at the sound of the door (Harry's "What's this?" over the passage is his own and is left out), the
-- lines, their voices, the cameras and the timing are the game's. A save of Harry's game keeps the game's scene.

local function her_story()
    return sh.flag.get("cybil_story:as_cybil")
end

local BUF = 11                 -- the file buffer the scene's tracks are read into, as in the game's scene
local HER_TRACK, HIS_TRACK = "SIBYL", "HERO"
local HARRY = 1                -- the slot of the scene's other character
local LAST = 165 * 4096        -- the scene's last frame
-- Harry's flashlight: a light of his own on his chest, where the player's sits on hers (effects/map_lighting.json
-- "flashlight"), so two beams cross the shop for the whole scene: the same flashlight as hers, by the player's
-- settings.
local HIS_LIGHT = { slot = HARRY, flashlight = true, bone = 1, position = { -0.08, -0.28, 0.12 },
                    direction = { 0, 0.1, 1.0 } }

local function MsgAudio(msg)
    sh.msg.show_with_audio(msg, "msg_audio_idx", "msg_audio_cmds")
end

local function Timer(rate, first, last, auto)
    sh.cutscene.timer_advance("cutscene_timer0", rate * 4096, first * 4096, last * 4096, true, auto)
end

local function TimerSet(frame)
    sh.map.set("cutscene_timer0", frame * 4096)
end

-- Walking or standing by what the track does: each of the two walks while the scene moves it and stands otherwise.
-- The tracks' keys come a frame of the scene at a time, so from one tick to the next a track may stand still for a
-- tick and then jump: read tick by tick, the clip would switch between walk and stand every few ticks and the figure
-- twitch. So the motion is read over the next frames of the scene (LOOK_AHEAD), and a walk has to hold for SETTLE
-- ticks before the clip changes to it. Only while the scene's timer runs: while it stands (a line is read, or the
-- lines are pressed through quickly) the two stand at once, so the player's walk never carries her on by itself.
local walking = {}
local want_for = {}
local last_t = {}
local LOOK_AHEAD = 3 * 4096    -- three frames of the scene
local MOVES = 205              -- Q12 metres over LOOK_AHEAD: about 0.05 m, slower than any walk of the scene
local CUT = 2048               -- Q12 metres over LOOK_AHEAD: farther than a walk, a cut
local SETTLE = 3               -- ticks
local function pose(who, track, t, walk, stand)
    local runs = last_t[who] ~= nil and t > last_t[who]
    last_t[who] = t
    local moves = false
    if runs then
        local x0, _, z0 = sh.cutscene.transform(track, t, BUF)
        local x1, _, z1 = sh.cutscene.transform(track, math.min(t + LOOK_AHEAD, LAST), BUF)
        local dx, dz = x1 - x0, z1 - z0
        local step = math.sqrt(dx * dx + dz * dz)
        moves = step > MOVES and step < CUT
    end
    if walking[who] == nil then
        walking[who] = false
        want_for[who] = 0
        sh.event_chara_anim(0, who, stand, false)
    end
    if moves == walking[who] then
        want_for[who] = 0
        return
    end
    if moves then
        want_for[who] = (want_for[who] or 0) + 1
        if want_for[who] < SETTLE then return end
    end
    walking[who] = moves
    want_for[who] = 0
    sh.event_chara_anim(0, who, moves and walk or stand, false)
end

local steps = {}

steps[0] = function()
    -- the game's scene comes after Harry has pushed the cabinet: that event holds the player and loads the
    -- scene's other character, which she has to do here
    sh.player_freeze(true)
    sh.npc.load(0, "Cybil", "npc_bone:0", 255, nil, nil)
    sh.map.set("msg_audio_idx", 1)  -- the first voice of the scene is the line left out
    sh.map.set("update_sibyl", 0)
    sh.load.file("ANIM/AQSH1.DMS", BUF)
    sh.load.wait()
    sh.cutscene.prepare(BUF)
    TimerSet(0)
    walking, want_for, last_t = {}, {}, {}
    sh.event_chara_anim(0, 0, "cutscene_stand", false)
    sh.cutscene.border_show()
    sh.cutscene_flag(true)
    sh.water_effect_enable()
    sh.event_step_increment(0)
    return steps[1]()
end

steps[1] = function()
    sh.event_fade_cmd(2, false, 0, 0, false)
end

steps[2] = function()
    sh.npc.process_loads()
    sh.npc.spawn("Cybil", 0, 178 * 4096, 62 * 4096, 0, 3)
    sh.map.set("update_sibyl", 1)
    sh.event_chara_anim(0, HARRY, "stand_talk", false)
    sh.light.carry("harry_flashlight", HIS_LIGHT)
    sh.event_step_increment(0)
    return steps[3]()
end

steps[3] = function()
    sh.event_wait_timer(4096, false)
end

steps[4] = function()
    sh.sfx_flags_play("door_open_0", 745472, -4915, 241254, 128, 0)  -- at the shop's door (182.0, -1.2, 58.9)
    sh.event_step_increment(0)
    return steps[5]()
end

steps[5] = function()
    sh.event_wait_timer(2048, false)
end

steps[6] = function()
    sh.sfx_flags_play("door_close_0", 745472, -4915, 241254, 128, 0)
    sh.event_step_increment(0)
    return steps[7]()
end

steps[7] = function()
    sh.event_wait_timer(4096, false)
end

steps[8] = function()
    MsgAudio("map4_s01.harry")
    Timer(10, 0, 28, false)
end

steps[9] = function()
    Timer(10, 0, 28, true)
end

steps[10] = function()
    sh.flag_set("M4S01_CybilWalksToHarry", true)
    sh.event_step_increment(0)
    return steps[11]()
end

steps[11] = function()
    MsgAudio("map4_s01.im_glad_youre_ok")
    Timer(16, 29, 56, true)
end

steps[12] = function()
    TimerSet(57)
    sh.event_step_increment(0)
    return steps[13]()
end

steps[13] = function() MsgAudio("map4_s01.im_glad_youre_ok") end
steps[14] = function() MsgAudio("map4_s01.what_are_you_doing_here") end
steps[15] = function() MsgAudio("map4_s01.what_about_my_daughter_did") end

steps[16] = function()
    TimerSet(58)
    MsgAudio("map4_s01.and_you_just_let_her")
end

steps[17] = function() MsgAudio("map4_s01.what_so_then_cheryl") end
steps[18] = function() sh.event_wait_timer(6144, false) end
steps[19] = function() MsgAudio("map4_s01.what_about_you_anything") end

steps[20] = function()
    TimerSet(59)
    MsgAudio("map4_s01.she_said_something_about_the")
end

steps[21] = function() MsgAudio("map4_s01.darkness_devouring_the_town") end
steps[22] = function() sh.event_wait_timer(6144, false) end
steps[23] = function() Timer(10, 59, 64, true) end
steps[24] = function() Timer(16, 65, 83, true) end

steps[25] = function()
    TimerSet(87)
    sh.event_step_increment(0)
    return steps[26]()
end

steps[26] = function() MsgAudio("map4_s01.whats_this_2") end

steps[27] = function()
    TimerSet(88)
    MsgAudio("map4_s01.okay")
end

steps[28] = function() sh.event_wait_timer(3276, false) end

steps[29] = function()
    MsgAudio("map4_s01.cybil_2")
    Timer(10, 88, 121, false)
end

steps[30] = function() Timer(10, 88, 121, true) end

steps[31] = function()
    TimerSet(122)
    sh.map.set("cube_model_variant", 1)
    sh.event_step_increment(0)
    return steps[32]()
end

steps[32] = function() MsgAudio("map4_s01.do_you_know_anything_about") end
steps[33] = function() MsgAudio("map4_s01.oh") end

steps[34] = function()
    sh.map.set("cube_model_variant", 0)
    sh.event_step_increment(0)
    return steps[35]()
end

steps[35] = function()
    MsgAudio("map4_s01.yeah_maybe")
    Timer(10, 123, 139, false)
end

-- Harry goes into the passage.
steps[36] = function()
    sh.flag_set("M4S01_CutsceneWallShown", true)
    Timer(10, 140, 165, true)
end

local FADE_OUT = 37  -- the skip button comes here too

steps[FADE_OUT] = function()
    sh.event_fade_cmd(2, true, 0, 0, false)
end

-- The end: she stands where the scene leaves her, at the cabinet, turned to the passage Harry went into; the play
-- camera is back, her flashlight is the only one, and scripts/main.lua fades the picture in.
steps.default = function()
    sh.cutscene.chara(0, HER_TRACK, LAST, BUF)
    sh.event_chara_anim(0, 0, "cutscene_stand", false)
    sh.player_freeze(false, false)
    TimerSet(-1)
    sh.state_set(0)
    sh.map.set("cube_model_variant", 0)
    sh.npc.clear(1, 0, 0)
    sh.load.wait()
    sh.light.drop("harry_flashlight")
    sh.sd_call("stop_xa_audio")
    sh.flag_set("M4S01_AntiqueShopCybilCutsceneDone", true)
    sh.water_effect_disable()
    sh.flag_set("M4S01_CutsceneWallShown", false)
    sh.cutscene.border_reset()
    sh.camera_auto_return(true)
end

extend("Cutscene_AntiqueShopCybil", function(base, ...)
    if not her_story() then return base(...) end
    local s = sh.event_step_get(0)
    if sh.input_action("skip", 1) and s >= 3 and s < FADE_OUT then
        sh.event.step_set(0, FADE_OUT)
        s = FADE_OUT
    end
    local step = steps[s] or steps.default
    step()
    local t = sh.map.get("cutscene_timer0")
    if t >= 0 then
        pose(0, HER_TRACK, t, "walk_forward", "cutscene_stand")
        sh.cutscene.chara(0, HER_TRACK, t, BUF)
        if sh.map.get("update_sibyl") ~= 0 then
            pose(HARRY, HIS_TRACK, t, "walk", "stand_talk")
            sh.cutscene.chara(HARRY, HIS_TRACK, t, BUF)
        end
        sh.cutscene.camera(t, BUF, "camera_pos", "camera_look")
    end
end)
