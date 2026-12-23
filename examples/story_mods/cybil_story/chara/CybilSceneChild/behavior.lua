-- Cybil's story: the grey child of the scene on Bachman Road (dog_scene of scripts/main.lua). The game's Grey Child
-- with a behaviour of its own: it walks up the road towards its goal at a child's pace, its walk clip stepped by the
-- ground it covers so its feet do not slide; the scene's Groaner sets child_cue to 1 when its leap reaches it and
-- counts its bites up in child_bites: each bite the child reels and cries out (its two hit clips in turn; the Groaner
-- bursts its blood where its jaws close), struggling on its feet, until the FATAL-th brings it down: it falls and lies
-- dead. Cue 2 lays it down dead at once (its body on a later load of the map, or the scene skipped). It never
-- notices Cybil and attacks nobody.
-- Values Q12 (4096 = 1 m, 1 s, a full turn).

local E = sh.entity

-- The Stalker's clips (chara/Stalker/clips.json, the Grey Child's table); a status is clip * 2 + 1 while it plays,
-- clip * 2 while it blends into it.
local WALK = 30        -- its step (the chase walk), keyframes 477-506, a loop; its pace is set here
local IDLE = 28        -- its stance, keyframes 443-460
local HIT = 22         -- reeling from a blow, keyframes 362-377
local HIT_B = 23       -- reeling the other way, keyframes 378-393
local HIT_END = { [HIT] = 376, [HIT_B] = 392 }
local FATAL = 4        -- the bite that brings it down
local FALL = 14        -- the scripted death: it sinks to its knees and topples, keyframes 176-263
local DOWN = 15        -- and lies flat, keyframes 264-294
local BODY = 47        -- the last pose of the fall held, keyframe 294
local BODY_KF = 294
local WALK_SPEED = 2662  -- 0.65 m a second: a small child walking
local STRIDE = 125624    -- the walk clip's keyframes a second for 1 m a second (the Stalker's own rate)
local TURN = 2048        -- half a turn a second at most
local FALL_FROM = 222    -- where its fall starts in the scripted death: the stagger before is the alley's

local WALKS, STANDS, HIT_PHASE, FALLS, DEAD = 1, 2, 3, 4, 5

local function play(c, clip, keyframe)
    c.anim_status = clip * 2 + 1
    c.anim_time = keyframe << 12
    c.anim_keyframe = keyframe
end

local BLOOD = 3        -- its blood (effects/blood.json "LarvalStalker")
local POOL = 1         -- the shape of the pool under a body lying on its back (the Stalker's)

local function lie_dead(c)
    play(c, BODY, BODY_KF)
    c.child_phase = DEAD
    c.move_speed = 0
    c.health = 0
    c.flags = c.flags & ~0x2  -- not a target
    E.anim_status_set(c.slot, POOL, BLOOD)  -- the pool of blood spreading under the body
end

local function start(c)
    E.props_clear(c.slot)
    c.move_speed = 0
    c.fall_speed = 0
    c.rot_x = 0
    c.rot_z = 0
    c.heading_angle = c.rot_y
    c.health = 100 * 4096
    c.flags = c.flags | 0x100  -- the game's radio noise is not for it (her walkie hears the scene's actors)
    E.clip_table_attach(c.slot, 0)
    E.set_collision_state(c.slot, 0)
    c.child_timer = 0
    c.control_state = 1
    if c.child_cue == 2 then
        lie_dead(c)
    elseif c.child_cue == 3 then
        play(c, IDLE, 443)
        c.child_phase = STANDS
    else
        play(c, WALK, 477)
        c.child_phase = WALKS
    end
end

-- Up the road to its goal (none yet: it stands), 0.3 m short of it it stops.
local function walk(c, dt)
    local dx, dz = c.child_goal_x - c.pos_x, c.child_goal_z - c.pos_z
    if c.child_cue == 3 or (c.child_goal_x == 0 and c.child_goal_z == 0) or distance_2d(dx, dz) < 1229 then
        c.move_speed = 0
        c.anim_status = IDLE * 2
        c.child_phase = STANDS
        return
    end
    local d = angle_signed(heading_to(c.pos_x, c.pos_z, c.child_goal_x, c.child_goal_z) - c.rot_y)
    local step = q12_mul(dt, TURN)
    if abs(d) <= step then
        c.rot_y = c.rot_y + d
    elseif d > 0 then
        c.rot_y = c.rot_y + step
    else
        c.rot_y = c.rot_y - step
    end
    c.rot_y = angle_signed(c.rot_y)
    c.heading_angle = c.rot_y
    c.move_speed = WALK_SPEED
    E.clip_duration_set(c.slot, WALK * 2 + 1, q12_mul(WALK_SPEED, STRIDE))
end

function update(slot)
    local c = record(slot)
    if c.control_state == 0 then start(c) end
    local dt = sh.game.delta_time()
    if dt ~= 0 then
        c.child_timer = c.child_timer + dt
        local phase = c.child_phase
        if c.child_cue == 2 and phase ~= DEAD then
            lie_dead(c)
        elseif c.child_cue == 1 and (phase <= HIT_PHASE) and c.child_bites > c.child_felt then
            -- a bite: it reels one way or the other, cries out; it is knocked back a little
            c.child_felt = c.child_bites
            local clip = (c.child_felt % 2 == 1) and HIT or HIT_B
            play(c, clip, clip == HIT and 362 or 378)
            local cry = sound(c, "damage", 0)
            if cry > 0 then E.sfx_3d(c.slot, cry, 128, 0) end
            c.move_speed = 1229
            c.child_phase, c.child_timer = HIT_PHASE, 0
        elseif phase == WALKS then
            walk(c, dt)
        elseif phase == STANDS and c.child_cue == 0 and (c.child_goal_x ~= 0 or c.child_goal_z ~= 0)
                and distance_2d(c.child_goal_x - c.pos_x, c.child_goal_z - c.pos_z) > 2048 then
            c.anim_status = WALK * 2  -- told where to go: it sets off
            c.child_phase = WALKS
        elseif phase == HIT_PHASE then
            c.move_speed = max(c.move_speed - q12_mul(dt, 4096), 0)
            local clip = c.anim_status >> 1
            if c.child_felt >= FATAL and c.child_timer > 1843 then  -- 0.45 s after the last bite: it goes down
                play(c, FALL, FALL_FROM)
                c.child_phase, c.child_timer = FALLS, 0
            elseif (clip == HIT or clip == HIT_B) and c.anim_status & 1 == 1
                    and asr(c.anim_time, 12) >= HIT_END[clip] then
                c.anim_status = IDLE * 2  -- between bites it keeps its feet, hunched
            elseif c.child_timer > 12288 then  -- no bite for 3 s: it goes down anyway
                play(c, FALL, FALL_FROM)
                c.child_phase, c.child_timer = FALLS, 0
            end
        elseif phase == FALLS then
            c.move_speed = 0
            -- under the dog it goes down quicker than the alley's slow scripted death (20 keyframes a second)
            E.clip_duration_set(c.slot, FALL * 2 + 1, 81920)
            E.clip_duration_set(c.slot, DOWN * 2 + 1, 81920)
            local k = asr(c.anim_time, 12)
            -- the fall's clip links on to a hold of its last keyframe (statuses 92, 93): the flat part follows
            local status = c.anim_status
            if (status == FALL * 2 + 1 and k >= 263) or status == 92 or status == 93 then
                play(c, DOWN, 264)
            elseif (status ~= FALL * 2 + 1 and status ~= DOWN * 2 + 1) or k >= BODY_KF then
                lie_dead(c)
            end
        end
        c.fall_speed = c.fall_speed + sh.game.gravity_speed()
        E.move(slot, 0, 0)
    end
    anim_play(c)
end
