-- Cybil's story: Harry running on the streets of Central Silent Hill (C2.harry_seen, C2.harry_into_shop of
-- scripts/main.lua). The scene sets his place, heading and the keyframe of his run every tick (C2.place), as the mod's
-- girl over the drop is stepped; here he is only made a figure of the scene: not a target, unheard by the radio,
-- without collision, posed on the keyframe the scene gives him. His running footsteps are heard as the game's Cybil's
-- are: on the two footfalls of the run loop (keyframes 7 and 18, as chara/Cybil/behavior.lua steps her run), the
-- game's footstep sound of the ground under him (her footsteps table, by the ground's type) at her run's pitch, a
-- sound at his place, so the distance quiets it as it does every footstep of the game.

local E = sh.entity
local RUN = 43               -- the run loop playing (the game's Cybil clip 21), keyframes 0 to 21
local STEPS = { 7, 18 }      -- its footfalls
local CYBIL = sh.chara_id("Cybil")
-- By slot: the run loop's keyframe on the tick before, nil while he does not run (a new actor's first ticks have no
-- clip yet, which clears what the slot's last actor left).
local last = {}

-- A footfall is the loop's keyframe passing 7 or 18 since the last tick (the scene steps the keyframe by the ground
-- he covers, and the loop wraps from 21 to 0).
local function footsteps(c)
    local k = c.anim_keyframe
    local was = last[c.slot]
    last[c.slot] = c.anim_status == RUN and k or nil
    if was == nil or c.anim_status ~= RUN or k == was then return end  -- the first tick only notes where the loop is
    for _, step in ipairs(STEPS) do
        local passed
        if k > was then passed = was < step and step <= k else passed = was < step or step <= k end
        if passed then
            local _, ground_type = E.ground_at(c.pos_x, c.pos_z)
            local sfx, _, run_pitch = E.footstep_sfx(ground_type, CYBIL or c.chara_id)
            E.sfx_at(c.slot, sfx, 128, run_pitch)
        end
    end
end

function update(slot)
    local c = record(slot)
    if c.harry_started == 0 then
        c.harry_started = 1
        E.props_clear(slot)
        E.clip_table_attach(slot, 0)
        E.set_collision_state(slot, 0)
        c.flags = (c.flags & ~0x2) | 0x100
    end
    c.move_speed = 0
    -- the keyframe the scene set (C2.place) is shown as it is: the clip does not run on by itself, and the skeleton is
    -- posed every tick (without anim_play the actor has no pose and is not drawn at all)
    E.clip_duration_set(slot, c.anim_status, 0)
    footsteps(c)
    anim_play(c)
end
