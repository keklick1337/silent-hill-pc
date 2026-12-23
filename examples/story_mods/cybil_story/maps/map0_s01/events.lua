-- Cybil's story (the mod's story, mod.json "stories"; the game's own stays Harry's): after her prologue in the
-- street (maps/map2_s00/events.lua) the game's café scene plays until she has gone out of the door and the screen is
-- black.
-- There the scene ends for her: the street loads at once, so Harry is never seen again.

local function her_story()
    return sh.story.active() == "cybil_story:main" and not sh.flag.get("cybil_story:as_cybil")
end

-- Step 45 of the game's scene: her last line ("You'd do best to stay nearby...") is closed and she turns to go; the
-- skip button jumps to 52. From there the screen goes black at once and the street loads; the rest of the scene (Harry
-- watching her go, her gun handed over to him) is Harry's.
local SCENE_LEFT, SCENE_SKIPPED = 45, 52
local FADE_TICKS = 40  -- a fade that is already black never reports done
local SYSFLAGS_SCENE = 8 | 0x220  -- SysFlag_CutsceneActive, and SysFlag_5 | SysFlag_9 (cleared by the fight Harry skips)

local function to_the_street()
    sh.map.set("cutscene_timer", -1)
    sh.flag.set("M0S01_CafeCutsceneDone", true)
    sh.flag.set("cybil_story:as_cybil", true)
    sh.sys_flags_set(sh.sys_flags_get() & ~SYSFLAGS_SCENE)
    sh.cutscene_border(0)  -- the letterbox goes
    sh.camera_auto_return(true)
    sh.sd_call("bgm_fade_2")
    sh.player_freeze(false)
    -- The scene took the weapon out of the player's hand and she has none: her service pistol is the gun the game's
    -- scene hands to Harry. Her spare is on her bike (scripts/main.lua bike_scene). The scene's weapon hide put the
    -- game's handgun model in the player's hand, hidden, for Harry's gun; the hand takes her own weapon again (none,
    -- so it is empty) before a later scene shows the hand.
    sh.held_item_prev()
    sh.held_item_show()
    -- A map change asked for inside a running event replaces it (sh.map_event_set); the event state hands over to
    -- the map loading state now, so no frame of play comes between.
    load_map(10, 7)  -- map2_s00; map0_s01 point 7: the street in front of the café door
    sh.state_set(5)  -- SysState_LoadMap
end

local fading = nil  -- ticks of her fade to black, nil before it

-- Her night in the café, before the game's scene (once, after her prologue in the dark street): she comes in with her
-- flashlight and finds the man she followed lying out cold on the seat of the booth where the game's scene wakes him,
-- says she will wait, and goes over to the chair where the game's scene has her sitting when he wakes. Harry, the
-- player, lies out cold on his back along the seat, his feet towards the door as the game's movie before its scene
-- shows him (the flag harry_lying: chara/Harry/cutscene.lua plays his lying loop, the mod's own animation, and
-- chara/Harry/behavior.lua keeps the height the event gives him); she is the scene's character, walked by her own walk
-- (the script only steers her), a beam of her own on her chest (sh.light.carry). The fade ends the night: in the black
-- Harry goes back to the scene's track and the café's day comes back, and the game's scene starts from its first step
-- as it does without the mod.
local CAFE_DMS = 11  -- the file buffer of the game's scene (maps/map0_s01/events.lua of the game)
local HER = 1        -- the slot of the scene's Cybil
local LIGHT = "cybil_night_flashlight"
-- Her flashlight: the player's own on her (beam, shadows and flare by the player's settings), aimed by the scene.
local HER_LIGHT = { slot = HER, flashlight = true, bone = 1, position = { -0.08, -0.28, 0.12 },
                    direction = { 0, 0.25, 1.0 } }
local DOWN_AT_HIM = { 0, 0.38, 1.0 }  -- her beam lowered onto him across the table
local DAY_EFFECTS = { 1, 1 }  -- the café's own environment presets (effects/map_lighting.json, light mode 1)
local DOOR = { x = 1.3, z = 269.5 }    -- inside the door, where she comes in
-- Her way round the furniture (the floor between Harry's booth, its table and chairs and the counter's stools): along
-- the front past the foot of his booth, up the aisle between the tables and the stools, to a stop at the aisle's side
-- of his table, across it from him; later back down the aisle to the chair by the counter where the game's scene has
-- her sitting when he wakes (its track: (4.4, 269.85)). She passes a point within PASS and stops at the last one.
local WAY_IN = { { x = 1.75, z = 270.15 }, { x = 3.55, z = 270.25 }, { x = 3.6, z = 271.45 }, { x = 3.45, z = 271.85 } }
local WAY_TO_CHAIR = { { x = 3.7, z = 270.75 }, { x = 4.1, z = 270.12 } }
local PASS = 0.3
-- Harry on the seat: upright at his hips on the seat's top (his lying animation lays the body down from there),
-- facing the door's end, so his feet are towards the door and his head at the far end (y grows downwards).
local LIE = { x = 1.65, y = -0.45, z = 272.2, pitch = 0, heading = 2048 }
-- Where she turns to look at him: across the table her beam, lowered, falls a little short of where she faces, so
-- she faces his head end and the beam lands on his chest.
local AT_HIM = { x = 1.65, z = 272.75 }
local ARRIVE = 0.06    -- metres: she is at a point
local STEER = 0.6      -- turns a second (Q12 angle * 4096 per second): her heading on the way, in soft curves
local LINE_AFTER = 0.8 -- seconds she looks at him before her line
local HOLD = 1.0       -- seconds on her by him after the line, before she goes to her chair
local SETTLE = 1.0     -- seconds on her at the chair, turned to him, before the fade

local night = nil  -- the scene's state while it runs

local function to_q(v) return v >= 0 and math.floor(v * 4096) or math.ceil(v * 4096) end
local function heading_to(fx, fz, tx, tz)
    return math.floor(math.atan(tx - fx, tz - fz) / (2 * math.pi) * 4096) % 4096
end
local function camera(px, py, pz, lx, ly, lz)
    sh.camera_pos(px, py, pz, 0, 0, 0, 0, 0, 0, 0, true)
    sh.camera_look(lx, ly, lz, 0, 0, 0, 0, 0, 0, 0, true)
end
local function her_pos()
    return sh.npc.pos_x(HER) / 4096, sh.npc.pos_z(HER) / 4096
end
local function short_turn(from, to) return (to - from + 2048) % 4096 - 2048 end
-- Her character's control (chara/Cybil/behavior.lua of the game: "walk", "walk_turn_right", "stand", ...).
local function control(name)
    if night.control ~= name then
        night.control = name
        sh.event_chara_anim(0, HER, name, false)
    end
end
-- One of her lines over the scene (the message box of the event, as the prologue's captions): true once it closed.
local function said(key)
    local state = sh.msg_draw(key)
    if not night.line_up then
        night.line_up = true
        return false
    end
    if state ~= 0 then
        night.line_up = false
        return true
    end
    return false
end
-- She walks to (x, z) with her own walk (its clip and its pace, 1.25 m a second), the script turning her heading
-- towards it; at it she stops with the stand clip. True once she stands there.
local function walk_to(to, dt, pass)
    local x, z = her_pos()
    local d = math.sqrt((to.x - x) ^ 2 + (to.z - z) ^ 2)
    if pass and d <= pass then
        night.left = nil
        return true
    end
    if d <= ARRIVE or (night.left and d > night.left and d < 0.4) then
        night.left = nil
        control("stand")
        return true
    end
    night.left = d
    control("walk")
    local now = sh.npc.rot_y(HER) % 4096
    local turn = short_turn(now, heading_to(x, z, to.x, to.z))
    local most = math.floor(STEER * 4096 * dt)
    sh.npc.set_rot_y(HER, (now + math.max(-most, math.min(most, turn))) % 4096)
    return false
end
-- She walks a way of points: true once she stands at the last one.
local function walk_way(way, dt)
    night.leg = night.leg or 1
    local last = night.leg == #way
    if walk_to(way[night.leg], dt, not last and PASS or nil) then
        if last then
            night.leg = nil
            return true
        end
        night.leg = night.leg + 1
    end
    return false
end
-- She turns on the spot to (x, z) with her turning clips, which turn her themselves; true when she faces it. Her
-- character keeps the turn's speed until it starts over, so it starts over (control state 0) once she faces it.
local function turn_to(to)
    local x, z = her_pos()
    local want = heading_to(x, z, to.x, to.z)
    local turn = short_turn(sh.npc.rot_y(HER) % 4096, want)
    if math.abs(turn) <= 40 then
        if night.control ~= "stand" then
            sh.npc.set_rot_y(HER, want)
            sh.npc.set_control_state(HER, 0)
            control("stand")
        end
        return true
    end
    control(turn > 0 and "walk_turn_right" or "walk_turn_left")
    return false
end

-- One long take from the far end of the aisle, by the counter, off her way: she comes in at the door, walks round the
-- front and up the aisle towards it and stops across the table from him; the view turns over her shoulder onto him
-- lying in her beam; then it follows her down the aisle to her chair, where she turns back to him, seen from the front
-- with her beam going over to his booth.
local function eased_look(lx, lz, dt)
    local k = 1 - math.exp(-dt / 0.45)
    if not night.look then night.look = { x = lx, z = lz } end
    night.look.x = night.look.x + (lx - night.look.x) * k
    night.look.z = night.look.z + (lz - night.look.z) * k
    return night.look.x, night.look.z
end
local SHOT = { x = 4.0, y = 1.6, z = 273.7 }
local function night_shots(dt)
    local x, z = her_pos()
    local hy = night.y / 4096
    local p = night.phase
    -- on her; between her and him while she looks at him; a little towards him once she watches him from her chair
    local w = (p >= 2 and p <= 4) and 0.3 or (p >= 8 and 0.15 or 0)
    local lx, lz = eased_look(x + (AT_HIM.x - x) * w, z + (AT_HIM.z - z) * w, dt)
    camera(SHOT.x, hy - SHOT.y, SHOT.z, lx, hy - ((p >= 2 and p <= 4) and 0.75 or 1.0), lz)
end

-- Harry out cold on the seat, held there every tick of the night.
local function lay_harry()
    sh.player.set_pos(to_q(LIE.x), to_q(LIE.y), to_q(LIE.z))
    sh.entity.set_rotation(0, LIE.pitch, LIE.heading, 0)
end

-- Harry as the game's scene has him at its start: on its track at the first frame, upright, his flashlight off.
local function harry_to_scene()
    sh.cutscene.chara(0, "HERO", 0, CAFE_DMS)
    sh.entity.set_rotation(0, 0, sh.player_rot_y_get(), 0)
end

local function night_in_the_cafe()
    local dt = math.min(sh.delta_time_get() / 4096, 0.1)
    if not night then
        night = { phase = 0, t = 0, line_up = false }
        sh.player_freeze(true)
        sh.cutscene_border(18)
        sh.sys_flags_set(sh.sys_flags_get() | 8 | 0x220)  -- the game's scene sets the same (SYSFLAGS_SCENE above)
        sh.load.file("ANIM/CAFE.DMS", CAFE_DMS)
        sh.load.wait()
        sh.cutscene.prepare(CAFE_DMS)
        -- Harry, the player, out cold on the seat; his own flashlight is not his yet
        sh.player.flashlight(false)
        sh.map.player_weapon_hide()
        sh.flag.set("cybil_story:harry_lying", true)
        lay_harry()
        sh.chara_load(0, "Cybil", 255)
        sh.chara_process_loads()
        sh.chara_spawn("Cybil", 0, to_q(DOOR.x), to_q(DOOR.z), heading_to(DOOR.x, DOOR.z, WAY_IN[1].x, WAY_IN[1].z), 2)
        night.y = sh.npc.pos_y(HER)
        sh.npc.anim_flags_set(HER, 2)  -- Visible
        sh.light.carry(LIGHT, HER_LIGHT)
        sh.sfx_flags_play("door_close_0", 3276, -4915, 1103872, 128, 0)  -- the café's door behind her (0.8, 269.5)
        sh.fade(true)
        night.phase = 1
        return  -- her character starts on its first tick; she walks from the next one
    end
    if night.phase < 9 and sh.input_action("skip", 1) then
        night.line_up = false
        night.phase = 9
        night.t = 0
    end
    night.t = night.t + dt
    local p = night.phase
    if p == 1 then      -- in at the door, round the furniture to his table
        if walk_way(WAY_IN, dt) then night.phase, night.t = 2, 0 end
    elseif p == 2 then  -- she turns to him, her beam on him
        if turn_to(AT_HIM) then
            sh.light.drop(LIGHT)
            local aimed = {}
            for k, v in pairs(HER_LIGHT) do aimed[k] = v end
            aimed.direction = DOWN_AT_HIM
            sh.light.carry(LIGHT, aimed)
            night.phase, night.t = 3, 0
        end
    elseif p == 3 then  -- a moment on him, then her one line, said looking at him
        if night.t > LINE_AFTER and said("cybil_story:c0_wait") then night.phase, night.t = 4, 0 end
    elseif p == 4 then
        if night.t > HOLD then
            sh.light.drop(LIGHT)
            sh.light.carry(LIGHT, HER_LIGHT)
            night.phase, night.t = 5, 0
        end
    elseif p == 5 then  -- she turns to the aisle
        if turn_to(WAY_TO_CHAIR[1]) then night.phase, night.t = 6, 0 end
    elseif p == 6 then  -- down the aisle to her chair
        if walk_way(WAY_TO_CHAIR, dt) then night.phase, night.t = 7, 0 end
    elseif p == 7 then  -- she turns to him, to watch over him from there
        if turn_to(AT_HIM) then night.phase, night.t = 8, 0 end
    elseif p == 8 then
        if night.t > SETTLE then night.phase, night.t = 9, 0 end
    elseif p == 9 then  -- the night ends in a fade
        sh.fade(false)
        night.phase, night.t = 10, 0
    elseif p == 10 then
        if night.t > 0.1 and (sh.fade_done() or night.t > 1.5) then
            sh.light.drop(LIGHT)
            -- her character goes, so the game's scene spawns its own Cybil in this slot and drives her by its track
            sh.npc.clear(HER, 0, 0)
            sh.load.wait()
            sh.flag.set("cybil_story:harry_lying", false)
            harry_to_scene()
            -- morning: the café's day and the street's, as the game's scene and her play after it have them
            sh.flag.set("M2S00_DarknessFell", false)
            sh.flag.set("cybil_story:night", false)
            sh.world.effects_update(DAY_EFFECTS[1], DAY_EFFECTS[2])
            sh.flag.set("cybil_story:cafe_night_seen", true)
            sh.cutscene_border(0)
            night = nil
            sh.event_step_set(0, 0)  -- the game's scene from its first step, on the next tick
            return
        end
    end
    if night.phase < 10 then
        lay_harry()
        night_shots(dt)
    end
end

extend("MapEvent_CafeCutscene", function(base, ...)
    if her_story() and sh.flag.get("cybil_story:night") and not sh.flag.get("cybil_story:cafe_night_seen") then
        return night_in_the_cafe()
    end
    local step = sh.event_step_get(0)
    if her_story() and (fading or step == SCENE_LEFT or step >= SCENE_SKIPPED) then
        if not fading then
            fading = 0
            sh.fade(false)
        end
        fading = fading + 1
        if fading > 2 and (sh.fade_done() or fading >= FADE_TICKS) then
            fading = nil
            to_the_street()
        end
        return
    end
    return base(...)
end)
