-- Cybil's story on map2_s00. The game's scene of leaving the café (MapEvent_CutsceneExitCafe, event 47: it runs once
-- on any arrival in the street until M2S00_CafeExitCutsceneSeen) is hers:
--   * a New Game of her story starts here: the prologue, her own words over her walk down the pavement to the café
--     while the camera travels ahead of her on the road side and swings round her to the café's side at the door;
--     there the café loads and the game's café scene plays;
--   * Harry's game keeps the game's scene.
-- Fixed point: 4096 = 1.0 (metres); angles 4096 = 360 degrees; y grows downwards.

local Q = 4096
local PROLOGUE = { "cybil_story:p_1", "cybil_story:p_2", "cybil_story:p_3", "cybil_story:p_4", "cybil_story:p_5",
                   "cybil_story:p_6" }
-- Each line stays for its own {wait N} of text/en/messages.json (SHOWN, in seconds).
local SHOWN = { 6.0, 6.0, 5.0, 6.5, 5.0, 5.5 }
local LEAD_IN = 1.0  -- seconds of her walk before the first line, while the picture fades in
-- Her walk: from the corner of Finney Street straight down the pavement of the café's side, clear of the lamp posts
-- and trees along the kerb (x 16.4 and 17.4), to a stop by the café, facing its door: about 33.8 s. The six lines
-- are spread over it (SHOWN, LEAD_IN); they take 35 s, so the last ends a moment after she stops.
local START = { x = 18.971, y = -0.14844, z = 103.95 }
local STOP = { x = 19.009033, z = 56.9561, heading = 1117 }
local DOOR = { x = 22.2, z = 56.5 }  -- the café's door from the street (CAFE_DOOR of scripts/main.lua)
local WALK_SPEED = 1.392  -- metres a second: her walk clip's own pace, which the lines are spread over
local CAFE_MAP = 1  -- game.json: map0_s01
local CAFE_ARRIVAL = 0  -- map2_s00 point 0: inside the café, by its door
local NO_ENEMY_SPAWN = 16
local CUTSCENE = 8
-- The camera by the seconds of her walk: where it stands from her (metres east and north of her: x grows towards
-- the café, z towards where she comes from), its height, and how far its aim leads her (metres south, ahead of her, and
-- the share of the way to the café door). On the road it travels ahead of her, clear of the lamp posts and trees along
-- the kerb (x 16.5 and 17.5): low and almost in front at first, turning to see her more from the side as she walks,
-- then in front again. Near the café it swings round her: over the kerb in the gap between the last two trees before
-- the café (z 67.5 and 59.5), across the pavement ahead of her, to the café's side, where it ends on her turning to
-- the door: she on the left, the door on the right. A smooth curve through the keys.
local CAMERA = {
    { t = 0.0, dx = -3.8, dz = -4.2, height = 1.35, lead = 1.2, door = 0 },
    { t = 8.0, dx = -4.0, dz = -3.2, height = 1.45, lead = 1.5, door = 0 },
    { t = 16.0, dx = -4.0, dz = -2.2, height = 1.55, lead = 1.6, door = 0 },
    { t = 23.0, dx = -4.0, dz = -2.9, height = 1.55, lead = 1.4, door = 0 },
    { t = 26.0, dx = -4.5, dz = -4.3, height = 1.6, lead = 1.1, door = 0 },
    { t = 28.0, dx = -2.2, dz = -3.3, height = 1.6, lead = 0.6, door = 0 },
    { t = 29.5, dx = 0.0, dz = -2.7, height = 1.6, lead = 0.3, door = 0.05 },
    { t = 31.0, dx = 0.9, dz = -3.0, height = 1.55, lead = 0.15, door = 0.15 },
    { t = 32.5, dx = 1.4, dz = -3.1, height = 1.55, lead = 0.05, door = 0.25 },
    { t = 34.0, dx = 1.9, dz = -3.3, height = 1.5, lead = 0.0, door = 0.34 },
    { t = 35.0, dx = 1.95, dz = -3.3, height = 1.5, lead = 0.0, door = 0.35 },
}
local CAMERA_KEYS = { "dx", "dz", "height", "lead", "door" }
local FOLLOW_TIME = 0.5  -- seconds the camera's anchor takes to catch up with her: her first step and her stop ease
local LOOK_HEIGHT = 0.85  -- she sits above the subtitles
local HOLD = 1.0  -- seconds on her facing the door before the fade

local P = {}  -- the prologue's state while it runs

-- Her story's new game starts here (mod.json "start_map") before the café scene; Harry is never in the street before
-- it. The story is the game's from its first tick (sh.story.active()), before the New Game hook of scripts/main.lua.
local function her_prologue()
    return sh.story.active() == "cybil_story:main" and not sh.flag.get("M0S01_CafeCutsceneDone")
        and not sh.flag.get("cybil_story:prologue_seen")
end

local function left_to_walk()
    local x, _, z = sh.player_pos()
    return math.sqrt((x / Q - STOP.x) ^ 2 + (z / Q - STOP.z) ^ 2)
end

-- The lines are spread over her walk so that the last one ends as she stops: line k starts once what is left of the
-- walk is no longer than what is left to say, the gaps between the lines included.
local function line_starts()
    local walk = math.sqrt((STOP.x - START.x) ^ 2 + (STOP.z - START.z) ^ 2) / WALK_SPEED
    local said = 0
    for _, v in ipairs(SHOWN) do said = said + v end
    local gap = math.max(0, (walk - LEAD_IN - said) / (#SHOWN - 1))
    local starts, rest = {}, 0
    for k = #SHOWN, 1, -1 do
        rest = rest + SHOWN[k]
        starts[k] = rest * WALK_SPEED
        rest = rest + gap
    end
    return starts
end

local function captions()
    if P.caption > #PROLOGUE then return end
    if not P.set_up and P.step == 1 and left_to_walk() > P.starts[P.caption] then return end
    local state = sh.msg_draw(PROLOGUE[P.caption])
    -- the message box's first draw only takes the text
    if not P.set_up then
        P.set_up = true
    elseif state ~= 0 then
        P.caption = P.caption + 1
        P.set_up = false
    end
end

-- Hermite curve through the keys with slopes from the neighbouring keys (they are not evenly spaced in time), and
-- none at the ends, so the move starts and ends at rest.
local function camera_at(t)
    local k = CAMERA
    local out = {}
    if t <= k[1].t or t >= k[#k].t then
        local e = t <= k[1].t and k[1] or k[#k]
        for _, f in ipairs(CAMERA_KEYS) do out[f] = e[f] end
        return out
    end
    local i = 1
    while t > k[i + 1].t do i = i + 1 end
    local a, b = k[i], k[i + 1]
    local h = b.t - a.t
    local u = (t - a.t) / h
    local u2, u3 = u * u, u * u * u
    local function slope(j, f)
        if j == 1 or j == #k then return 0 end
        local h0, h1 = k[j].t - k[j - 1].t, k[j + 1].t - k[j].t
        return ((k[j][f] - k[j - 1][f]) / h0 * h1 + (k[j + 1][f] - k[j][f]) / h1 * h0) / (h0 + h1)
    end
    for _, f in ipairs(CAMERA_KEYS) do
        out[f] = (2 * u3 - 3 * u2 + 1) * a[f] + (u3 - 2 * u2 + u) * h * slope(i, f) + (-2 * u3 + 3 * u2) * b[f] +
                 (u3 - u2) * h * slope(i + 1, f)
    end
    return out
end

-- Follows a value with a critically damped spring (velocity kept in v), so a start or a stop never jerks.
local function damp(x, v, to, dt)
    local w = 2 / FOLLOW_TIME
    local e = math.exp(-w * dt)
    local d = x - to
    local tmp = (v + w * d) * dt
    return to + (d + tmp) * e, (v - w * tmp) * e
end

local function follow()
    local x, y, z = sh.player_pos()
    x, y, z = x / Q, y / Q, z / Q
    local dt = sh.delta_time_get() / Q
    if not P.anchor then
        P.anchor = { x = x, z = z, vx = 0, vz = 0 }
        P.t = 0
    else
        P.t = P.t + dt
        P.anchor.x, P.anchor.vx = damp(P.anchor.x, P.anchor.vx, x, dt)
        P.anchor.z, P.anchor.vz = damp(P.anchor.z, P.anchor.vz, z, dt)
    end
    local ax, az = P.anchor.x, P.anchor.z
    local c = camera_at(P.t)
    sh.camera_pos(ax + c.dx, y - c.height, az + c.dz, 0, 0, 0, 0, 0, 0, 0, true)
    local lx, lz = ax + (DOOR.x - ax) * c.door, az - c.lead + (DOOR.z - az) * c.door
    sh.camera_look(lx, y - LOOK_HEIGHT, lz, 0, 0, 0, 0, 0, 0, 0, true)
end

-- She comes in the night, as Harry did: the town's dark state of the game (M2S00_DarknessFell, which the streets'
-- effects and sun, maps/map2_s00/lights.json, and the café's effects read) and her flashlight on. The street's
-- effects are set at once too, in case the map's first tick took the day already. The café scene gives the day back
-- (maps/map0_s01/events.lua), as the morning of the original comes while Harry sleeps.
local DARK_EFFECTS = { 6, 3 }  -- the environment presets of the streets at night (flashlight off, on)
local function night_falls()
    sh.flag.set("M2S00_DarknessFell", true)
    sh.flag.set("cybil_story:night", true)
    sh.world.effects_update(DARK_EFFECTS[1], DARK_EFFECTS[2])
    sh.player.flashlight(true)
end

local function street_prologue()
    local step = sh.event_step_get(0)
    if step == 0 then
        P = { caption = 1, set_up = false, starts = line_starts(), hold = 0 }
        night_falls()
        sh.player_freeze(true)
        sh.sys_flags_set(sh.sys_flags_get() | CUTSCENE | NO_ENEMY_SPAWN)
        sh.cutscene_border(20)
        sh.player.set_pos(math.floor(START.x * Q), math.floor(START.y * Q), math.floor(START.z * Q))
        sh.entity.set_rotation(0, 0, 2048, 0)
        sh.event_waypoint_set(true, 0, 0, STOP.heading, math.floor(STOP.x * Q), math.floor(STOP.z * Q))
        sh.fade(true)
        sh.event_step_set(0, 1)
        step = 1
    end
    if step <= 2 and sh.input_action("skip", 1) then
        P.caption = #PROLOGUE + 1
        sh.event_step_set(0, 3)
        step = 3
    end
    P.step = step
    if step == 1 then
        sh.event_waypoint_player("walk_forward", 1, false)  -- step 2 once she has stopped and turned to the door
    elseif step == 2 then
        if P.caption > #PROLOGUE then
            P.hold = P.hold + sh.delta_time_get() / Q
            if P.hold >= HOLD then sh.event_step_set(0, 3) end
        end
    elseif step == 3 then
        sh.fade(false)
        P.wait = 45
        sh.event_step_set(0, 4)
    elseif step == 4 then
        P.wait = P.wait - 1
        if sh.fade_done() or P.wait <= 0 then
            -- The café's scene follows; this scene of the street is still to come when she comes out again.
            sh.flag.set("cybil_story:prologue_seen", true)
            sh.flag.set("M2S00_CafeExitCutsceneSeen", false)
            sh.sys_flags_set(sh.sys_flags_get() & ~(CUTSCENE | NO_ENEMY_SPAWN))
            sh.cutscene_border(0)
            sh.player_freeze(false)
            load_map(CAFE_MAP, CAFE_ARRIVAL)
            sh.state_set(5)  -- SysState_LoadMap: the map change takes over the running event at once
            return
        end
    end
    if step <= 2 then
        follow()
        captions()
    end
end

-- Coming out of the café as Cybil: the game's scene of leaving the café with her lines, and her map opening on the
-- page of Old Silent Hill, closing in on her bike while its circle is drawn (as the game marks Cheryl's way for Harry).
local PAGE = "OldTown"
local PAGE_NUMBER = 1  -- the page's number for the mark drawing, as the game's scene passes it
local BIKE_MARK = "cybil_story:mark_bike"
local BIKE_AT = { x = 1, y = -108 }  -- the mark's place on the page (menu/map_screen.json)
local ZOOM_SCALE = 2048  -- half the page's size on the screen: twice as close
local LINES = { "cybil_story:c1_start_1", "cybil_story:c1_start_2", "cybil_story:c1_start_3" }
local TS30 = 136  -- 1/30 s
local E = {}

local function page_view(t)  -- t 0..4096: from the whole page to the bike in the middle
    local scale = 4096 - ((4096 - ZOOM_SCALE) * t) // 4096
    -- the mark's place is in half texels from the page's centre; the view's corner is what moves
    local left = 2 * (BIKE_AT.x + 4) + 160 - (160 * ZOOM_SCALE) // 4096
    local top = math.max(0, BIKE_AT.y + 16 + 120 - (120 * ZOOM_SCALE) // 4096)
    return (left * t) // 4096, (top * t) // 4096, scale
end

local function draw_page(t, alpha)
    local x, y, scale = page_view(t)
    sh.map_screen_vertex_draw(x, y, scale)
    sh.map_screen_marking_draw(1, PAGE_NUMBER, 0, 0, x, y, scale)
    if alpha > 0 then sh.map_screen_marking_draw(2, PAGE_NUMBER, BIKE_MARK, alpha, x, y, scale) end
end

local function her_exit_cafe()
    local step = sh.event_step_get(0)
    if step == 0 then
        E = { zoom = 0, alpha = 0, hold = 0 }
        sh.player_freeze(true)
        sh.cutscene_border(20)
        sh.camera_pos(15.54, -1.5, 55.64, 0, 0, 0, 0, 0, 0, 0, true)  -- the game's scene's camera on the café door
        sh.camera_look(19.42, -1.75, 56.6, 0, 0, 0, 0, 0, 0, 0, true)
        sh.event_step_set(0, 1)
        step = 1
    end
    if step >= 1 and step <= #LINES then
        sh.event_msg(false, LINES[step])
    elseif step == #LINES + 1 then
        sh.fs_seek(sh.file_number("TIM/MP_0TOWN.TIM") + sh.map.get("paper_map_tex_offset"))
        sh.event_step_increment(0)
    elseif step == #LINES + 2 then
        sh.event_step_increment_after_fade(2, true, 0, 0, false)
    elseif step == #LINES + 3 then
        sh.paper_map_state(0, PAGE)
        sh.event_step_increment(0)
    elseif step == #LINES + 4 then
        draw_page(0, 0)
        sh.event_step_increment_after_fade(2, false, 0, 0, false)
    elseif step == #LINES + 5 then
        E.zoom = math.min(E.zoom + (0x40 * sh.delta_time_get()) // TS30, 4096)
        draw_page(E.zoom, 0)
        if E.zoom == 4096 then sh.event_step_increment(0) end
    elseif step == #LINES + 6 then
        E.alpha = math.min(E.alpha + (4 * sh.delta_time_get()) // TS30, 128)
        if E.alpha == 128 then E.hold = E.hold + sh.delta_time_get() end
        draw_page(4096, E.alpha)
        if E.hold > 6144 or (E.alpha == 128 and (sh.input_action("enter", 1) or sh.input_action("cancel", 1))) then
            sh.event_step_increment(0)
        end
    elseif step == #LINES + 7 then
        draw_page(4096, 128)
        sh.event_step_increment_after_fade(2, true, 0, 0, false)
    elseif step == #LINES + 8 then
        sh.paper_map_state(2, "OtherPlaces")
        sh.flag.set(BIKE_MARK, true)
        sh.flag.set("cybil_story:beat_intro", true)
        sh.event_step_increment(0)
    elseif step == #LINES + 9 then
        sh.event_step_increment_after_fade(2, false, 0, 0, false)
    else
        sh.player_freeze(false)
        sh.cutscene_border(0)
        sh.camera_auto_return(true)
        sh.state_set(0)
    end
end

extend("MapEvent_CutsceneExitCafe", function(base, ...)
    if her_prologue() then return street_prologue() end
    if sh.flag.get("cybil_story:as_cybil") then return her_exit_cafe() end
    return base(...)
end)

-- Handler 30 (handlers.json of the mod): she reads the road crew's work order lying at the drop on Bachman Road, as
-- Harry reads the note on the doghouse: play fades straight to the note on the whole screen (the picture is the same
-- in every language, the words come as messages) and back. The picture covers the view, so no camera is set on the
-- note and she does not crouch to it. scripts/main.lua starts it and waits for cybil_story:note_read.
local WORK_ORDER_PICTURE = "convert/textures/TIM/STKENNEL.png"  -- the doghouse note's picture, lent while she reads

function CybilWorkOrderRead()
    local step = sh.event_step_get(0)
    if step == 0 then
        sh.player_freeze(true)
        sh.assets.replace(WORK_ORDER_PICTURE, "convert/textures/cybil_story/work_order.png")
        sh.overlay_screen_set(0, "TIM/STKENNEL.TIM", false)
        sh.event_step_increment(0)
    elseif step == 1 then
        sh.event_step_increment_after_fade(2, true, 0, 0, false)
    elseif step == 2 then
        sh.overlay_screen_set(1, 0, false)
    elseif step == 3 then
        sh.overlay_screen_set(2, 0, false)
        sh.event_step_increment_after_fade(2, false, 0, 0, false)
    elseif step == 4 then
        sh.overlay_screen_set(2, 0, false)
        sh.event_msg(false, "cybil_story:c1_note_1")
    elseif step == 5 then
        sh.overlay_screen_set(2, 0, false)
        sh.event_msg(false, "cybil_story:c1_note_2")
    elseif step == 6 then
        sh.overlay_screen_set(2, 0, false)
        sh.event_step_increment_after_fade(2, true, 0, 0, false)
    elseif step == 7 then
        sh.assets.restore(WORK_ORDER_PICTURE)
        sh.event_step_increment_after_fade(2, false, 0, 0, false)
    else
        sh.player_freeze(false)
        sh.flag.set("cybil_story:note_read", true)
        sh.state_set(0)
    end
end
