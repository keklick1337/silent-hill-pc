-- Cybil's story: Cybil aiming her pistol in a scene (OWN_AIM of scripts/main.lua), stood in for the player while she
-- aims: her own aim of the finale (her clip table "cybil", ANIM/SBL2.ANM). The scene places and turns her and sets aim_cue;
-- the behaviour steps the clip by hand, so the same keyframes play forward to raise the gun and backward to lower it:
-- cue 0 holds the first keyframe of the raise (the pistol up before her chest, at the ready), 1 raises it
-- (ending_walk_up, keyframes 279 to 295, at the game's 10 a second: her arms go out, the pistol on the target) and
-- holds the aim (ending_hold, 356 to 371, a slow loop at the game's 2 a second, her breath), 2 lowers it (the raise
-- backwards), 3 shows aim_at as it is (a test pose). Her right hand holds the pistol (aim_hand 2), by the game's table
-- of her hands (part_variants.json). Nothing is drawn until the scene swaps her in (aim_shown).

local E = sh.entity
local RAISE = { status = 53, first = 279, last = 295, rate = 10 }  -- ending_walk_up playing
local HOLD = { status = 63, first = 356, last = 371, rate = 2 }    -- ending_hold playing, a loop
local LOWER_RATE = 12
local SELF = sh.chara_id("cybil_story:CybilSceneAim") or sh.chara_id("CybilSceneAim")
local Q = 4096
local VISIBLE = 2  -- the animation flag a character is drawn by

local function pose(c, status, at)
    c.aim_at = at
    c.anim_status = status
    c.anim_keyframe = at >> 12
    c.anim_time = at
end

function update(slot)
    local c = record(slot)
    if c.control_state == 0 then  -- its first tick (the engine clears the variables while the state is 0)
        c.control_state = 1
        E.props_clear(slot)
        E.clip_table_attach(slot, 0)
        E.set_collision_state(slot, 0)
        c.flags = (c.flags & ~0x2) | 0x100
        c.aim_at = RAISE.first * Q
    end
    c.move_speed = 0
    local dt = sh.game.delta_time()
    local at = c.aim_at
    local cue = c.aim_cue
    if cue == 1 then
        if at < RAISE.last * Q then
            at = math.min(at + RAISE.rate * dt, RAISE.last * Q)
            pose(c, RAISE.status, at)
        else
            -- the held aim follows on from the raise's last keyframe (keyframe 356 is 295 again)
            if at < HOLD.first * Q then at = HOLD.first * Q end
            at = at + HOLD.rate * dt
            if at >= HOLD.last * Q then at = HOLD.first * Q + (at - HOLD.last * Q) end
            pose(c, HOLD.status, at)
        end
    elseif cue == 2 then
        if at > RAISE.last * Q then at = RAISE.last * Q end  -- from the held aim: its keyframes are the raise's last
        at = math.max(at - LOWER_RATE * dt, RAISE.first * Q)
        pose(c, RAISE.status, at)
    elseif cue == 3 then
        pose(c, at >= HOLD.first * Q and HOLD.status or RAISE.status, at)
    else
        pose(c, RAISE.status, RAISE.first * Q)
    end
    if SELF and c.aim_hand ~= 0 then sh.held_item_attach(SELF, c.aim_hand | (1 << 4)) end
    -- placed for the scene, not swapped in yet: hidden (the visible bit), since a slot that held a posed character
    -- before (her stand-in of an earlier scene, then a load) keeps its bones, and she was drawn beside the player
    if c.aim_shown == 0 then
        c.anim_flags = c.anim_flags & ~VISIBLE
        return
    end
    c.anim_flags = c.anim_flags | VISIBLE
    -- the keyframe set here is shown as it is: the clip does not run on by itself, and the skeleton is posed every
    -- tick (without anim_play the actor has no pose and is not drawn at all)
    E.clip_duration_set(slot, c.anim_status, 0)
    anim_play(c)
end
