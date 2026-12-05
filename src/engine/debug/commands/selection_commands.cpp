// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// Console commands over the character picked with the mouse (input/object_pick.h) and over the enemies around
// Harry: select, nocol, health, heal, info, goto, bring, freeze, unfreeze, kill, killall, hurt.
// Where it makes sense a command falls back to Harry when nothing is picked.

#include "engine/chara/runtime/chara_data.h"
#include "engine/debug/commands/command_groups.h"
#include "engine/debug/commands/command_kit.h"
#include "engine/game_state/game_state.h"
#include "input/object_pick.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace sh::debug::commands {

namespace {

namespace gs = sh::game_state;

constexpr float kOne = 4096.0f;
constexpr std::int32_t kLethal = 99999 * 4096;  // damage, not health = 0: the enemy's own update runs its death
constexpr std::int32_t kNearby = 50 * 4096;     // half side of the square around Harry that "nearby" means
constexpr std::int32_t kGotoGap = 4915;         // 1.2 m short of the target, so Harry does not land inside it
constexpr std::int32_t kBringReach = 2 * 4096;

std::string picked_label() {
    return sh::input::object_pick().describe().substr(0, 63);  // the console has always cut it at 63
}

// The picked character: its slot in the game state (0 = Harry, also when nothing is picked or the picked enemy
// is gone) and what to call it. A picked prop is no character: slot -1.
struct Subject {
    int slot = 0;
    std::string label = "Harry";
};

Subject subject() {
    switch (sh::input::object_pick().kind()) {
        case sh::input::PickKind::Npc:
            if (const int npc = sh::input::object_pick().selected_npc(); npc >= 0) return {npc + 1, picked_label()};
            sh::input::object_pick().clear(false);
            return {};
        case sh::input::PickKind::Prop:
            return {-1, std::string()};
        default:
            return {};
    }
}

bool live_enemy(int npc) {
    const int type = gs::chara_id(npc + 1);
    return type != gs::chara::kNone && !sh::chara::is_player_type(type);
}

// Runs `act` on the slot of every live enemy in the square around Harry; returns how many.
template <typename Act>
int for_enemies_nearby(Act act) {
    const sh::entities::Vec3 harry = gs::chara_position(0);
    int touched = 0;
    for (int npc = 0; npc < gs::kNpcSlots; ++npc) {
        if (!live_enemy(npc) || gs::chara_health(npc + 1) <= 0) continue;
        const sh::entities::Vec3 at = gs::chara_position(npc + 1);
        if (std::abs(at.x - harry.x) > kNearby || std::abs(at.z - harry.z) > kNearby) continue;
        act(npc);
        ++touched;
    }
    return touched;
}

Result<void> run_select(Context& ctx, const Args& args) {
    const std::string& what = args.str(0);
    if (what == "none") {
        sh::input::object_pick().clear(true);
        return done();
    }
    if (what == "harry") {
        sh::input::object_pick().select_player();
    } else if (what == "nearest") {
        const int npc = sh::input::object_pick().nearest_npc();
        if (npc < 0 || !sh::input::object_pick().select_npc(npc)) {
            say_text(ctx, "select: no living enemy in this room");
            return done();
        }
    }
    if (sh::input::object_pick().kind() == sh::input::PickKind::None) {
        say_text(ctx, "no one is picked; with the console open, click a character (right click lets go)");
    } else {
        say(ctx, "picked: %s", picked_label().c_str());
    }
    return done();
}

Result<void> run_nocol(Context& ctx, const Args& args) {
    // First of all a player cheat: with nothing picked it means Harry.
    if (sh::input::object_pick().kind() == sh::input::PickKind::None) sh::input::object_pick().select_player();
    const bool on = switched(args, 0, sh::input::object_pick().no_collide_selected());
    if (!sh::input::object_pick().set_no_collide(on)) {
        say_text(ctx, "ghost: pick a character first (objects have no body to pass through)");
        return done();
    }
    say(ctx, "%s: ghost %s%s", picked_label().c_str(), on ? "on" : "off",
        on ? " (walls, characters and blows go through; the ground still carries)" : "");
    return done();
}

// `health [value]` and `heal`.
RunFn health_command(bool heal) {
    return [heal](Context& ctx, const Args& args) {
        const int picked_npc = sh::input::object_pick().slot();
        if (sh::input::object_pick().kind() == sh::input::PickKind::Prop) {
            say(ctx, "%s: an object has no health", heal ? "heal" : "health");
            return done();
        }
        const Subject who = subject();
        const bool harry = who.slot == 0;
        const bool sets = heal || args.has(0);
        if (sets && gs::chara_health(who.slot) <= 0) {
            say(ctx, "%s is dead already", who.label.c_str());
            return done();
        }
        if (heal) {
            const std::int32_t full = harry ? 100 * 4096 : sh::input::object_pick().npc_max_health(picked_npc);
            if (full <= 0) {
                say(ctx, "heal: %s has not shown its full health yet", who.label.c_str());
                return done();
            }
            gs::set_chara_health(who.slot, full);
        } else if (sets) {
            double value = real(args.str(0));
            if (value <= 0.0) {
                say_text(ctx, "health: give a value above 0 ('kill' is for 0)");
                return done();
            }
            if (harry && value > 100.0) value = 100.0;
            gs::set_chara_health(who.slot, static_cast<std::int32_t>(value * 4096.0));
        }
        if (harry) {
            say(ctx, "%s: health %.1f of 100", who.label.c_str(), gs::chara_health(who.slot) / kOne);
        } else {
            say(ctx, "%s: health %.1f of %.1f", who.label.c_str(), gs::chara_health(who.slot) / kOne,
                sh::input::object_pick().npc_max_health(picked_npc) / kOne);
        }
        return done();
    };
}

Result<void> run_info(Context& ctx, const Args&) {
    const int picked_npc = sh::input::object_pick().slot();
    if (sh::input::object_pick().kind() == sh::input::PickKind::Prop) {
        int x = 0, y = 0, z = 0;
        const std::string label = picked_label();
        sh::input::object_pick().prop_position(&x, &y, &z);
        say(ctx, "%s", label.c_str());
        say(ctx, "  at %.2f %.2f %.2f", x / kOne, y / kOne, z / kOne);
        return done();
    }
    const Subject who = subject();
    const sh::entities::Vec3 at = gs::chara_position(who.slot);
    say(ctx, "%s, character type %d", who.label.c_str(), gs::chara_id(who.slot));
    say(ctx, "  health %.1f, at %.2f %.2f %.2f, facing %d deg", gs::chara_health(who.slot) / kOne, at.x / kOne,
        at.y / kOne, at.z / kOne, ((gs::chara_rotation(who.slot).y & 0xFFF) * 360) >> 12);
    int state = 0, step = 0;
    gs::chara_control(who.slot, &state, &step);
    if (who.slot != 0) {
        say(ctx, "  state %d.%d%s", state, step, sh::input::object_pick().frozen(picked_npc) ? ", held still" : "");
    }
    return done();
}

Result<void> run_goto(Context& ctx, const Args&) {
    const sh::entities::Vec3 harry = gs::chara_position(0);
    std::string label;
    std::int32_t x = 0, z = 0;
    if (sh::input::object_pick().kind() == sh::input::PickKind::Npc) {
        const Subject who = subject();
        if (who.slot == 0) {
            say_text(ctx, "goto: the picked character is gone; pick again");
            return done();
        }
        label = who.label;
        x = gs::chara_position(who.slot).x;
        z = gs::chara_position(who.slot).z;
    } else if (sh::input::object_pick().kind() == sh::input::PickKind::Prop) {
        int prop_x = 0, prop_y = 0, prop_z = 0;
        label = picked_label();
        sh::input::object_pick().prop_position(&prop_x, &prop_y, &prop_z);
        x = prop_x;
        z = prop_z;
    } else {
        say_text(ctx, "goto: pick a character or an object first");
        return done();
    }

    // A little short of the target on Harry's side, facing it.
    const std::int32_t back_x = harry.x - x;
    const std::int32_t back_z = harry.z - z;
    const std::int32_t apart = static_cast<std::int32_t>(
        std::sqrt(static_cast<double>(back_x) * back_x + static_cast<double>(back_z) * back_z));
    if (apart > 0) {
        x += static_cast<std::int32_t>((static_cast<long long>(back_x) * kGotoGap) / apart);
        z += static_cast<std::int32_t>((static_cast<long long>(back_z) * kGotoGap) / apart);
    } else {
        z -= kGotoGap;
    }
    gs::place_player(x, z, nullptr);
    gs::set_chara_rotation_y(0, static_cast<std::int16_t>(gs::atan2_q12(-back_x, -back_z) & 0xFFF));
    say(ctx, "Harry stands by %s", label.c_str());
    return done();
}

Result<void> run_bring(Context& ctx, const Args&) {
    const sh::entities::Vec3 harry = gs::chara_position(0);
    const int heading = gs::chara_rotation(0).y;
    if (sh::input::object_pick().kind() == sh::input::PickKind::Prop) {
        say_text(ctx, "summon: objects stay where they are");
        return done();
    }
    if (sh::input::object_pick().kind() != sh::input::PickKind::Npc) {
        say_text(ctx, "summon: pick a character first");
        return done();
    }
    const Subject who = subject();
    if (who.slot == 0) {
        say_text(ctx, "summon: the picked character is gone; pick again");
        return done();
    }
    // A held enemy is not posed again, so it would keep drawing where it was.
    if (sh::input::object_pick().frozen(sh::input::object_pick().slot())) {
        say(ctx, "summon: %s is held still; 'unfreeze' it first", who.label.c_str());
        return done();
    }
    const std::int32_t x =
        harry.x + static_cast<std::int32_t>((static_cast<long long>(kBringReach) * gs::sin_q12(heading)) >> 12);
    const std::int32_t z =
        harry.z + static_cast<std::int32_t>((static_cast<long long>(kBringReach) * gs::cos_q12(heading)) >> 12);
    gs::set_chara_position(who.slot, sh::entities::Vec3{x, gs::ground_height(x, z), z});
    gs::set_chara_rotation_y(who.slot, static_cast<std::int16_t>((heading + 0x800) & 0xFFF));
    say(ctx, "%s stands in front of Harry", who.label.c_str());
    return done();
}

// `word` in capitals: ALL, NONE, something starting with 1 or 0, or anything else to flip the picked enemy.
void freeze(Context& ctx, const std::string& word) {
    if (word == "ALL" || word == "NONE") {
        const bool hold = word == "ALL";
        int changed = 0;
        for (int npc = 0; npc < gs::kNpcSlots; ++npc) {
            if (live_enemy(npc) && sh::input::object_pick().set_frozen(npc, hold)) ++changed;
        }
        say(ctx, "%d characters %s", changed, hold ? "held still" : "let go");
        return;
    }
    if (sh::input::object_pick().kind() != sh::input::PickKind::Npc) {
        say_text(ctx, "freeze: pick an enemy first, or say all or none");
        return;
    }
    const Subject who = subject();
    if (who.slot == 0) {
        say_text(ctx, "freeze: the picked character is gone; pick again");
        return;
    }
    const int npc = sh::input::object_pick().slot();
    const char first = word.empty() ? '\0' : word[0];
    const bool hold = first == '1' ? true : first == '0' ? false : !sh::input::object_pick().frozen(npc);
    sh::input::object_pick().set_frozen(npc, hold);
    say(ctx, "%s %s", who.label.c_str(), hold ? "held still" : "let go");
}

Result<void> run_kill(Context& ctx, const Args&) {
    switch (sh::input::object_pick().kind()) {
        case sh::input::PickKind::Npc: {
            const std::string label = picked_label();
            const int slot = sh::input::object_pick().slot() + 1;
            if (gs::chara_health(slot) <= 0) {
                say(ctx, "%s is dead already", label.c_str());
                break;
            }
            gs::chara_take_damage(slot, kLethal);
            // The enemy's own update applies the damage, and a held enemy skips its update.
            sh::input::object_pick().set_frozen(sh::input::object_pick().slot(), false);
            say(ctx, "%s struck down", label.c_str());
            break;
        }
        case sh::input::PickKind::Prop:
            say(ctx, "%s cannot die; pick a character, or no one for Harry", picked_label().c_str());
            break;
        default:
            gs::set_chara_health(0, -4096);
            say_text(ctx, "Harry struck down");
            break;
    }
    return done();
}

}  // namespace

void register_selection_commands(Registry& registry) {
    add(registry, "select", "characters", "show the picked character, or pick Harry, the nearest enemy or no one",
        {arg("who", ArgType::Enum, true, "harry, nearest or none", {"harry", "nearest", "none"})}, run_select, {},
        "With the console open a left click on a character picks it, a right click lets go. The commands of this "
        "group act on the pick, and on Harry while no one is picked.");
    add(registry, "ghost", "characters", "the pick (Harry when no one is) passes through walls and characters",
        {arg("state", ArgType::Bool, true, "on or off; without it the switch flips")}, run_nocol);

    add(registry, "heal", "characters", "the pick's health back to full (Harry when no one is picked)", {},
        health_command(true));
    add(registry, "health", "characters", "show or set the pick's health (Harry when no one is picked)",
        {arg("value", ArgType::Float, true, "the new health, above 0")}, health_command(false));
    add(registry, "info", "characters", "who is picked: type, health, place and state", {}, run_info);
    add(registry, "goto", "characters", "Harry steps next to the picked character or object", {}, run_goto);
    add(registry, "summon", "characters", "the picked character comes to stand in front of Harry", {}, run_bring);

    add(registry, "freeze", "characters", "hold the picked enemy still, or every enemy (all) or none",
        {arg("state", ArgType::String, true, "on, off, all or none", {"on", "off", "all", "none"})},
        [](Context& ctx, const Args& args) {
            std::string word = lower(args.str(0));
            if (word == "on" || word == "yes" || word == "true") word = "1";
            if (word == "off" || word == "no" || word == "false") word = "0";
            freeze(ctx, upper(word));
            return done();
        });
    add(registry, "unfreeze", "characters", "let the picked enemy go again, or every one (all)",
        {arg("what", ArgType::String, true, "all lets every enemy go", {"all"})}, [](Context& ctx, const Args& args) {
            const std::string word = upper(args.joined(0));
            freeze(ctx, word.empty() ? "0" : word == "ALL" ? "NONE" : word);
            return done();
        });

    add(registry, "kill", "characters", "strike down the pick, or Harry while no one is picked", {}, run_kill);
    add(registry, "killall", "characters", "strike down every living enemy within 50 m", {},
        [](Context& ctx, const Args&) {
            const int killed = for_enemies_nearby([](int npc) {
                gs::chara_take_damage(npc + 1, kLethal);
                sh::input::object_pick().set_frozen(npc, false);
            });
            say(ctx, "%d enemies within 50 m struck down", killed);
            return done();
        });
    // A hit that does not kill, so a scenario reaches the recoil and stagger reactions.
    add(registry, "hurt", "characters", "hit every living enemy within 50 m without killing it",
        {arg("points", ArgType::Int, true, "damage, default 50")}, [](Context& ctx, const Args& args) {
            const int typed = whole(args.str(0));
            const int points = typed > 0 ? typed : 50;
            const int hurt = for_enemies_nearby([points](int npc) { gs::chara_take_damage(npc + 1, points * 4096); });
            say(ctx, "%d enemies within 50 m lost %d health each", hurt, points);
            return done();
        });
}

}  // namespace sh::debug::commands
