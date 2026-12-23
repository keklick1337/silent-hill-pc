-- Cybil's story: an actor of the ending in the sewer to the park (ending of scripts/main.lua). The game's character
-- as it is (its model and clips), with no will of its own: the scene says which clip plays, between which
-- keyframes, how fast (backwards when negative) and whether it loops, and places it itself (pup_free) or lets it
-- stand on the ground. Its steps sound on the two keyframes the scene names. Values Q12 (4096 = 1 m, 1 s, a turn).
-- The mod's own animations over its clip (cybil_anim.npc.play of scripts/main.lua):
-- uses: cybil_npc_anim

local E = sh.entity

local function start(c)
    E.props_clear(c.slot)
    c.move_speed = 0
    c.fall_speed = 0
    c.rot_x = 0
    c.rot_z = 0
    c.heading_angle = c.rot_y
    c.health = 100 * 4096
    c.flags = (c.flags | 0x100) & ~0x2  -- no radio noise of the game's, not a target
    E.clip_table_attach(c.slot, 0)
    E.set_collision_state(c.slot, 0)
    c.control_state = 1
end

local function crossed(from, to, k)
    if k < 0 then return false end
    if from <= to then return from < k and k <= to end
    return from < k or k <= to  -- wrapped round the loop
end

function update(slot)
    local c = record(slot)
    if c.control_state == 0 then start(c) end
    local dt = sh.game.delta_time()
    local k0, k1 = c.pup_k0 << 12, c.pup_k1 << 12
    local kf = c.pup_kf
    local before = kf >> 12
    if c.pup_set ~= 0 then
        c.pup_set = 0
        before = -1
    elseif dt ~= 0 then
        kf = kf + q12_mul(dt, c.pup_rate)
    end
    local span = k1 - k0 + 4096
    if c.pup_loop ~= 0 and span > 0 then
        kf = k0 + (kf - k0) % span
    else
        kf = math.max(math.min(kf, k1), math.min(k0, k1))
    end
    c.pup_kf = kf
    local status = c.pup_clip * 2 + 1
    E.clip_duration_set(slot, status, 0)
    c.anim_status = status
    c.anim_time = kf
    c.anim_keyframe = kf >> 12
    local now = kf >> 12
    if dt ~= 0 and before >= 0 and before ~= now
            and (crossed(before, now, c.pup_step_a) or crossed(before, now, c.pup_step_b)) then
        local step = sound(c, "footstep", 0)
        if step > 0 then E.sfx_3d(slot, step, c.pup_step_volume > 0 and c.pup_step_volume or 96, 0) end
    end
    if c.pup_held ~= 0 then sh.held_item_attach(c.chara_id, c.pup_held) end  -- Monster Cybil: her gun
    if c.pup_free == 0 and dt ~= 0 then
        c.fall_speed = c.fall_speed + sh.game.gravity_speed()
        E.move(slot, 0, 0)
    end
    anim_play(c)
    if c.pup_sy ~= 0 then  -- the scene squashes or stretches it (a creature gathering itself for a leap)
        E.bone_scale_xyz(slot, 0, c.pup_sx, c.pup_sy, c.pup_sz)
    end
    local own = sh.mods.get(mod.id)  -- chara/cybil_npc_anim.lua's apply, exported in this state
    if own and own.api and own.api.apply then own.api.apply(slot) end
end
