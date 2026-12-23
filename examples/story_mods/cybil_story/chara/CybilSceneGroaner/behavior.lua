-- Cybil's story: the Groaner of the scene on Bachman Road (dog_scene of scripts/main.lua). The game's Groaner with a
-- hunt of its own: told to (dog_cue 1) it runs at its prey, the grey child in dog_prey, steering to it all the way at
-- the game's Groaner's full run, its run clip stepped by its speed; within leaping reach it gathers and leaps as the
-- game's Groaner leaps at Harry (the same clips, speeds and arc), and when its jaws reach the child (the bite's
-- keyframe of the leap) it sets the child's cue. Landed on it, it mauls it: the crouch of its leap, the head driven
-- down and forward, again and again where it stands, square on to the child (the leap's own bite keyframes are in the
-- air), each bite counted on the child (child_bites: the child reels and cries, and the FATAL-th brings it down), and
-- a few more at the body. The child falls away to one side of where it stood, so once it goes down the dog follows
-- the body itself (the child's chest, from its bones): it turns to it, walks the few steps up to it and bites down
-- onto it. Every bite bursts the child's blood where the jaws close on it (bleed). Then it stands over the body and,
-- told to (dog_cue 2), turns to Cybil. Her shots: each one jerks it (dog_cue 3), the last brings it down (dog_cue 4):
-- it falls on its side as the game's Groaner dies and lies in its blood. Cue 5 lays it down dead at once (its body on
-- a later load of the map, or the scene skipped).
-- Values Q12.

local E = sh.entity

-- The Groaner's clips (chara/Groaner/character.json "anims"; its clip table "groaner").
local STAND, LEAP, GATHER, RUN = 9, 10, 15, 16
local RECOIL = 6             -- stand_recoil_right: a shot jerks it
local DYING, DEAD = 5, 19    -- stun_from_stand_right_death_start, then _end: it falls on its side and lies
local BLOOD = 6              -- its blood (effects/blood.json "Groaner")
local POOL = 6               -- the pool under a body that died on its right side (the game's Groaner)
local RUN_SPEED = 16384      -- 4.0 m a second: the game's Groaner at its fastest run (Hard) and a little more
local GAME_RUN = 14745       -- the run speed the run clip's pace is made for (20 keyframes a second)
local ACCEL = 38912          -- how fast it gets up to speed (the game's)
local TURN = 4096 * 3 // 4   -- three quarters of a turn a second while running, as the game's turns three times a tick
local LEAP_REACH = 10650     -- 2.6 m: it gathers for the leap here, if it is heading at the child
local LEAP_AIM = 341         -- 30 degrees
local BITE_KF = 222          -- the leap's keyframe where its jaws close (the game's bite window, 222-223)
local BITE_AT = 2867         -- Q12: how far into the crouch its jaws close (0.7)
local BITES = 9              -- bites of the mauling: 4 on the child on its feet (its FATAL), the rest at the body
local WALK = 17              -- walk_forward: its steps up to the body
local WALK_SPEED = 4096      -- 1 m a second
local REACH = 1802           -- 0.44 m: how far ahead of it its jaws close on a body lying (the crouch, the neck down)
local SLACK = 410            -- 0.1 m further and it steps up again
local SQUARE = 228           -- 20 degrees off the body and it turns to it again
local JAW = 5                -- its bone at the jaws
local NECK = 3               -- its bone at the shoulders, which carries the neck and the head
local NECK_DOWN = -400       -- the neck bent down by 35 degrees more than the crouch has it: its jaws at a body lying
local NECK_RATE = 2731       -- and how fast it bends, a turn a second: down in 0.15 s
local HIPS, HEAD = 1, 3      -- the Grey Child's bones its chest lies between
local FALLING = 4            -- the child's phase from which it is going down or lies (child_phase)
local CHILD_BLOOD = 3        -- the child's blood (effects/blood.json "LarvalStalker")

local STANDS, RUNS, GATHERS, LEAPS, OVER, TURNS, SHOT, FALLS, LIES, MAULS, CLOSES = 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11

local function turn_to(c, heading, rate, dt)
    local d = angle_signed(heading - c.rot_y)
    local step = q12_mul(dt, rate)
    if abs(d) <= step then
        c.rot_y = heading
    elseif d > 0 then
        c.rot_y = c.rot_y + step
    else
        c.rot_y = c.rot_y - step
    end
    c.rot_y = angle_signed(c.rot_y)
end

local function start(c)
    E.props_clear(c.slot)
    c.move_speed = 0
    c.fall_speed = 0
    c.heading_angle = c.rot_y
    c.health = 100 * 4096
    c.flags = c.flags | 0x100  -- the game's radio noise is not for it (her walkie hears the scene's actors)
    E.clip_table_attach(c.slot)
    E.set_collision_state(c.slot, 0)
    E.play(c.slot, STAND, 0)
    c.dog_phase, c.dog_timer, c.dog_jumped = STANDS, 0, 0
    c.dog_neck = 0
    c.control_state = 1
end

local function prey(c)
    local slot = c.dog_prey
    if slot > 0 and E.exists(slot) == 1 then return record(slot) end
    return nil
end

-- The child's chest, Q12 (its bones are in geometry units, 256 a metre): where it stands, or where its body lies.
local function chest(p)
    local ax, ay, az = E.bone(p.slot, HIPS)
    local bx, by, bz = E.bone(p.slot, HEAD)
    return (ax + bx) << 3, (ay + by) << 3, (az + bz) << 3
end

-- A bite draws the child's blood where the jaws close: on its chest, on the side the jaws come from (at most 0.2 m
-- from the middle of it, so the burst is on the body whatever the reach of the bite was).
local function bleed(c, p, strength)
    local jx, jy, jz = E.bone(c.slot, JAW)
    local cx, cy, cz = chest(p)
    local dx, dy, dz = (jx << 4) - cx, (jy << 4) - cy, (jz << 4) - cz
    local d = distance_2d(dx, dz)
    if d > 819 then dx, dz = dx * 819 // d, dz * 819 // d end
    dy = max(min(dy, 819), -819)
    E.effect_spawn(p.slot, cx + dx, cy + dy, cz + dz, strength, CHILD_BLOOD)
end

local function hunt(c, dt)
    local p = prey(c)
    if not p then
        c.move_speed = max(c.move_speed - q12_mul(dt, ACCEL), 0)
        return
    end
    local dist = distance_2d(p.pos_x - c.pos_x, p.pos_z - c.pos_z)
    local heading = heading_to(c.pos_x, c.pos_z, p.pos_x, p.pos_z)
    local phase = c.dog_phase
    if phase == STANDS then
        E.play(c.slot, RUN, 1)
        E.sfx_3d(c.slot, sound(c, "run", 1410), 96, 0)
        c.dog_phase, phase = RUNS, RUNS
    end
    if phase == RUNS then
        turn_to(c, heading, TURN, dt)
        c.heading_angle = c.rot_y
        c.move_speed = min(c.move_speed + q12_mul(dt, ACCEL), RUN_SPEED)
        E.clip_duration_set(c.slot, RUN * 2 + 1, idiv(s32(s32(max(c.move_speed, 4096) * 20) << 12), GAME_RUN))
        if dist < LEAP_REACH and abs(angle_signed(heading - c.rot_y)) < LEAP_AIM then
            c.anim_status = GATHER * 2
            c.dog_phase, c.dog_timer = GATHERS, 0
        end
    elseif phase == GATHERS or phase == LEAPS then
        -- the gather turns it square on to the child; in the air it keeps its line
        local clip = c.anim_status >> 1
        if clip == GATHER then
            turn_to(c, heading, 4096, dt)
            c.heading_angle = c.rot_y
            c.move_speed = max(c.move_speed - q12_mul(dt, ACCEL), 0)
        elseif clip == LEAP then
            if c.dog_jumped == 0 then
                c.dog_jumped = 1
                c.dog_phase = LEAPS
                c.rot_y, c.heading_angle = heading, heading
                -- the game's leap: forward by twice the gap left, at most 4.5 m a second; up at 2.1 m a second,
                -- lower than at Harry: its prey is a child
                c.move_speed = min(s32((dist - 1229) << 1), 18432)
                c.fall_speed = q12_mul(s32(p.pos_y - c.pos_y) - 3686, 9625)
                E.sfx_3d(c.slot, sound(c, "attack", 1411), 128, 0)
            end
            local k = asr(c.anim_time, 12)
            if k >= 207 and k <= 225 then E.clip_duration_set(c.slot, LEAP * 2 + 1, 98304) end
            if k >= 226 and k <= 243 then E.clip_duration_set(c.slot, LEAP * 2 + 1, 122880) end
            if c.anim_status == LEAP * 2 + 1 and k >= BITE_KF and c.dog_jumped == 1 then
                c.dog_jumped = 2
                p.child_cue = 1
                p.child_bites = p.child_bites + 1
                c.dog_bites = 1
                bleed(c, p, 3)
            end
            if k >= BITE_KF and k < BITE_KF + 14 then speed_toward(c, 1228, 0) end
            if dist < 2048 and k >= BITE_KF then c.move_speed = 0 end  -- on the child: it bears it down
            if k >= 236 then speed_toward(c, 4915, 0) end
        else
            -- the leap is over (its clip links on): it mauls the child where it landed
            c.move_speed = 0
            c.dog_phase, c.dog_timer = MAULS, 0
            if c.dog_jumped == 1 then
                p.child_cue = 1
                p.child_bites = p.child_bites + 1
                c.dog_bites = 1
                bleed(c, p, 3)
            end
            c.anim_status = GATHER * 2
            c.dog_jumped = 1
        end
    elseif phase == MAULS or phase == CLOSES then
        -- on its feet the child is bitten where it stands; going down and lying, where its body is
        local down = p.child_phase >= FALLING
        if down then
            local tx, _, tz = chest(p)
            dist = distance_2d(tx - c.pos_x, tz - c.pos_z)
            heading = heading_to(c.pos_x, c.pos_z, tx, tz)
        end
        local off = abs(angle_signed(heading - c.rot_y))
        if phase == CLOSES then
            -- up to the body: it turns to it and walks until its jaws reach it
            turn_to(c, heading, 2048, dt)
            c.heading_angle = c.rot_y
            c.move_speed = (dist > REACH and off < 512) and WALK_SPEED or 0
            if dist <= REACH and off < SQUARE // 2 then
                c.move_speed = 0
                c.anim_status = GATHER * 2
                c.dog_phase, c.dog_jumped = MAULS, 1
            end
            return
        end
        turn_to(c, heading, 4096, dt)
        c.heading_angle = c.rot_y
        c.move_speed = 0
        local status = GATHER * 2 + 1
        local first, last = E.clip_start(c.slot, status), E.clip_end(c.slot, status)
        E.clip_duration_set(c.slot, status, 61440)  -- 15 keyframes a second: a quick, savage snap
        local k = asr(c.anim_time, 12)
        if down and c.dog_jumped == 1 and (dist > REACH + SLACK or off > SQUARE) then
            -- the body is not under its jaws (it fell away, or slides on): no snap at the air, the head comes up and
            -- it steps up to the body
            E.play(c.slot, WALK, 1)
            c.dog_phase, c.dog_timer = CLOSES, 0
            return
        end
        if c.anim_status == status and k >= first + asr((last - first) * BITE_AT, 12) and c.dog_jumped == 1 then
            c.dog_jumped = 2
            c.dog_bites = c.dog_bites + 1
            p.child_bites = p.child_bites + 1
            E.sfx_3d(c.slot, sound(c, "attack", 1411), 112, 0)
            bleed(c, p, down and 4 or 3)  -- at the body more of it, and it spatters the road
        end
        -- the crouch is cut short of its end (where it would spring into a leap): the head comes up, the next bite
        if (c.anim_status == status and k >= last - 1) or (c.anim_status >> 1 ~= GATHER) then
            if c.dog_bites >= BITES then
                E.play(c.slot, STAND, 1)
                c.dog_phase, c.dog_timer = OVER, 0
            else
                c.anim_status = status
                c.anim_time = first << 12
                c.dog_jumped = 1
            end
        end
    end
end

-- Its body: the lying clip (the end of its death) holds its own last pose.
local function lie(c)
    local status = DEAD * 2 + 1
    c.anim_status = status
    c.anim_time = E.clip_start(c.slot, status) << 12
end

local function die(c, at_once)
    c.move_speed = 0
    c.health = 0
    c.dog_phase = LIES
    if at_once then lie(c) end
    E.anim_status_set(c.slot, POOL, BLOOD)  -- the pool of blood spreading under the body
end

-- Her shots: cue 3 for each that is not the last (the script sets it again for the next), 4 for the last.
local function shot(c)
    local phase = c.dog_phase
    if c.dog_cue == 3 and phase ~= SHOT then
        E.play(c.slot, RECOIL, 1)
        E.sfx_3d(c.slot, sound(c, "damage", 1409), 128, 0)
        E.effect_spawn(c.slot, c.pos_x, c.pos_y - 2048, c.pos_z, 3, BLOOD)
        c.dog_phase, c.dog_timer = SHOT, 0
        c.dog_cue = 2  -- the next shot sets it again
    elseif c.dog_cue == 4 and phase ~= FALLS and phase ~= LIES then
        E.play(c.slot, DYING, 1)
        E.sfx_3d(c.slot, sound(c, "death", 1414), 128, 0)
        E.effect_spawn(c.slot, c.pos_x, c.pos_y - 2048, c.pos_z, 3, BLOOD)
        c.dog_phase, c.dog_timer = FALLS, 0
    elseif c.dog_cue == 5 and phase ~= LIES then
        die(c, true)
    elseif phase == FALLS then
        -- the fall plays on into the lying clip (its link), which holds; another link is sent there
        if c.anim_status >> 1 == DEAD and c.anim_status & 1 == 1 then
            die(c, false)
        elseif c.anim_status >> 1 ~= DYING and c.anim_status >> 1 ~= DEAD then
            c.anim_status = DEAD * 2
        end
    end
end

function update(slot)
    local c = record(slot)
    if c.control_state == 0 then start(c) end
    local dt = sh.game.delta_time()
    if dt ~= 0 then
        c.dog_timer = c.dog_timer + dt
        local phase = c.dog_phase
        if c.dog_cue >= 3 then
            shot(c)
        elseif phase == SHOT then
            if c.dog_timer > 2458 then c.dog_phase = TURNS end  -- 0.6 s: it has its feet again
        elseif c.dog_cue == 2 and phase ~= TURNS then
            if phase ~= STANDS and phase ~= OVER then E.play(slot, STAND, 1) end
            c.move_speed = 0
            c.dog_phase, c.dog_timer = TURNS, 0
        elseif phase == TURNS then
            local px, _, pz = sh.player.pos()
            turn_to(c, heading_to(c.pos_x, c.pos_z, px, pz), 2048, dt)
            c.heading_angle = c.rot_y
        elseif c.dog_cue == 1 and phase ~= OVER then  -- the hunt, the leap, the mauling
            hunt(c, dt)
        end
        if c.anim_status >> 1 == LEAP then
            c.fall_speed = c.fall_speed + asr(sh.game.gravity_speed(), 1)
        else
            c.fall_speed = c.fall_speed + sh.game.gravity_speed()
        end
        E.move(slot, 0, 0)
    end
    anim_play(c)
    -- biting at the body on the road its head goes lower than the crouch brings it (over the clip's pose)
    local p = c.dog_phase == MAULS and prey(c) or nil
    local want = (p and p.child_phase >= FALLING) and NECK_DOWN or 0
    local step = q12_mul(dt, NECK_RATE)
    c.dog_neck = want < c.dog_neck and max(c.dog_neck - step, want) or min(c.dog_neck + step, want)
    if c.dog_neck ~= 0 then E.bone_rotate(slot, NECK, 0, 0, c.dog_neck) end
end
