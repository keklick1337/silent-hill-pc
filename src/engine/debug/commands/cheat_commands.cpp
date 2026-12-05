// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// Console commands of the cheats and the developer views: god, noclip, notarget, endless-ammo, freecam, turbo, anim
// and collision. A switch without a word flips; on/off, 1/0, yes/no set it.

#include "engine/debug/collision_view.h"
#include "engine/debug/commands/command_groups.h"
#include "engine/debug/commands/command_kit.h"
#include "engine/debug/commands/game_switches.h"
#include "engine/devtools/free_camera_api.h"

#include <algorithm>
#include <string>
#include <vector>

namespace sh::debug::commands {

namespace {

const char* on_off(bool on) { return on ? "on" : "off"; }

// A cheat flag of the running game: "<name> [on|off]".
RunFn cheat_switch(Setting<int> flag, const char* told_on, const char* told_off) {
    return [flag, told_on, told_off](Context& ctx, const Args& args) {
        flag() = switched(args, 0, flag() != 0) ? 1 : 0;
        say_text(ctx, flag() != 0 ? told_on : told_off);
        return done();
    };
}

Result<void> run_freecam(Context& ctx, const Args& args) {
    const std::vector<std::string> words = spaced_words(args);
    const std::string first = words.empty() ? std::string() : lower(words[0]);
    if (first == "fog") {
        const bool shown = words.size() >= 2 ? Args({words[1]}).boolean(0, !sh::devtools::free_camera_fog())
                                             : !sh::devtools::free_camera_fog();
        sh::devtools::set_free_camera_fog(shown);
        say(ctx, "free camera fog: %s", shown ? "shown" : "hidden (the camera sees past the fog wall)");
        return done();
    }
    if (first == "speed") {
        if (words.size() < 2) {
            say(ctx, "free camera speed: step %d of %d, %.1f m/s", sh::devtools::free_camera().speed_level() + 1,
                sh::devtools::FlyCamera::kSpeedLevels, static_cast<double>(sh::devtools::free_camera().level_speed()));
            return done();
        }
        sh::devtools::set_free_camera_speed(whole(words[1]) - 1);
        say(ctx, "free camera speed: step %d, %.1f m/s", sh::devtools::free_camera().speed_level() + 1,
            static_cast<double>(sh::devtools::free_camera().level_speed()));
        return done();
    }
    const bool on = first.empty() ? !sh::devtools::free_camera_on() : Args({first}).boolean(0, true);
    sh::devtools::set_free_camera(on);
    if (on) {
        say_text(ctx, "free camera on: it flies with the developer keys (devbind lists them), F1 folds its card");
    } else {
        say_text(ctx, "free camera off");
    }
    return done();
}

Result<void> run_anim(Context& ctx, const Args& args) {
    const int last = g_animInspectKeyframeCount > 0 ? g_animInspectKeyframeCount - 1 : 0;
    const std::string word = lower(args.str(0));
    if (word.empty() || word == "on" || word == "off") {
        g_animInspectOn = word.empty() ? !g_animInspectOn : word == "on";
    } else {
        // A keyframe number shows that keyframe at once.
        g_animInspectKeyframe = std::max(0, whole(word));
        g_animInspectOn = 1;
    }
    if (g_animInspectOn) {
        say(ctx, "animation inspector on at keyframe %d (last %d); its keys are anim_* of devbind",
            g_animInspectKeyframe, last);
    } else {
        say_text(ctx, "animation inspector off");
    }
    return done();
}

Result<void> run_collision(Context& ctx, const Args& args) {
    CollisionView& view = collision_view();
    if (lower(args.str(0)) == "info") {
        for (const std::string& line : view.describe()) say_text(ctx, line);
        return done();
    }
    view.set_enabled(switched(args, 0, view.enabled()));
    say(ctx, "collision view %s", on_off(view.enabled()));
    return done();
}

}  // namespace

void register_cheat_commands(Registry& registry) {
    const std::string flip = "on or off; without it the switch flips";

    add(registry, "god", "cheats", "Harry takes no damage and his health stays full",
        {arg("state", ArgType::Bool, true, flip)},
        cheat_switch([]() -> int& { return g_cheatGodMode; }, "god mode on: no damage, health kept full",
                     "god mode off"));

    add(registry, "noclip", "cheats", "Harry passes through walls; the floor still carries him",
        {arg("state", ArgType::Bool, true, flip)}, [](Context& ctx, const Args& args) {
            const bool on = switched(args, 0, g_cheatNoclip != 0);
            if (args.has(0) && on == (g_cheatNoclip != 0)) {
                say(ctx, "noclip is %s already", on_off(on));
                return done();
            }
            g_cheatNoclip = on ? 1 : 0;
            say(ctx, "noclip %s", on_off(on));
            return done();
        });

    add(registry, "notarget", "cheats", "enemies do not see Harry", {arg("state", ArgType::Bool, true, flip)},
        cheat_switch([]() -> int& { return g_cheatUnseen; }, "notarget on: enemies leave Harry alone", "notarget off"));

    add(registry, "endless-ammo", "cheats", "firing spends no rounds", {arg("state", ArgType::Bool, true, flip)},
        cheat_switch([]() -> int& { return g_cheatEndlessAmmo; }, "endless ammo on: a gun Harry holds never runs dry",
                     "endless ammo off"));

    add(registry, "freecam", "camera", "fly the camera away from Harry",
        {arg("what", ArgType::String, true, "on, off, fog [on|off] or speed [step]", {"on", "off", "fog", "speed"}),
         arg("value", ArgType::String, true, "fog: on or off; speed: a step of 1..9")},
        run_freecam, {},
        "freecam              flip it\n"
        "freecam fog [on|off] draw the fog while flying (hidden at first)\n"
        "freecam speed [n]    the speed step, 1 slowest .. 9 fastest");

    add(registry, "turbo", "debug", "run the game faster until it is switched off",
        {arg("state", ArgType::Bool, true, flip)},
        cheat_switch([]() -> int& { return g_turboOn; }, "turbo on: frames are not waited for", "turbo off"));

    add(registry, "anim", "debug", "the animation inspector: hold a keyframe of Harry or a character",
        {arg("what", ArgType::String, true, "on, off, or a keyframe number to show", {"on", "off"})}, run_anim, {},
        "Its keys are the anim_* developer actions: step back and forth, the next clip, the next character and a "
        "loop of the clip shown.");

    add(registry, "collision", "debug", "draw the walls, floors and characters the movement pass meets",
        {arg("what", ArgType::String, true, "on, off, or info for the last movement pass", {"on", "off", "info"})},
        run_collision);
}

}  // namespace sh::debug::commands
