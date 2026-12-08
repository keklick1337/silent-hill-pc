// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// Console commands of the cheats and the developer views: god, noclip, notarget, endless-ammo, freecam, turbo, anim,
// collision and sky_color, and drawn_map_export. A switch without a word flips; on/off, 1/0, yes/no set it.

#include "engine/debug/collision_view.h"
#include "engine/debug/commands/command_groups.h"
#include "engine/debug/commands/command_kit.h"
#include "engine/debug/commands/game_switches.h"
#include "engine/app/pc_paths.h"
#include "engine/devtools/free_camera_api.h"
#include "engine/screens/drawn_map_view.h"
#include "render/gpu/render_state.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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

Result<void> run_sky_color(Context& ctx, const Args& args) {
    const std::vector<std::string> words = spaced_words(args);
    if (words.empty() || lower(words[0]) == "off") {
        if (!words.empty()) {
            sh::render::debug_state().sky_color = -1;
        }
        if (sh::render::debug_state().sky_color < 0) {
            say_text(ctx, "sky colour: the game's own");
        } else {
            say(ctx, "sky colour: %d %d %d", (sh::render::debug_state().sky_color >> 16) & 255,
                (sh::render::debug_state().sky_color >> 8) & 255, sh::render::debug_state().sky_color & 255);
        }
        return done();
    }
    if (words.size() != 3) {
        say_text(ctx, "sky_color takes r g b (0-255 each) or off");
        return done();
    }
    int rgb = 0;
    for (const std::string& w : words) {
        char* end = nullptr;
        const long v = std::strtol(w.c_str(), &end, 10);
        if (end == w.c_str() || *end != '\0' || v < 0 || v > 255) {
            say_text(ctx, "a colour part is a whole number from 0 to 255");
            return done();
        }
        rgb = (rgb << 8) | static_cast<int>(v);
    }
    sh::render::debug_state().sky_color = rgb;
    say(ctx, "sky colour: %d %d %d", (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
    return done();
}

Result<void> run_drawn_map_export(Context& ctx, const Args& args) {
    std::string map;
    const std::optional<std::string> text = sh::screens::drawn_map_export_text(&map);
    if (!text) {
        say_text(ctx, "this map has no drawn map (config drawn_map off, or no maps/<map>/drawn_map.json enabled)");
        return done();
    }
    const std::vector<std::string> words = spaced_words(args);
    std::string path = words.empty() ? "drawn_map_" + map + ".json" : words[0];
    if (!std::filesystem::path(path).is_absolute()) {
        char full[1024];
        PcPaths_ExeFile(full, sizeof(full), path.c_str());
        path = full;
    }
    std::ofstream file(path, std::ios::binary);
    file << *text;
    if (!file.flush()) {
        say(ctx, "drawn_map_export: cannot write %s", path.c_str());
        return done();
    }
    say(ctx, "drawn_map_export: %s", path.c_str());
    // Pictures of the sheet beside it, to check the layout without the map screen.
    const std::string stem = path.size() > 5 && path.ends_with(".json") ? path.substr(0, path.size() - 5) : path;
    for (const std::string& picture : sh::screens::drawn_map_export_pictures(stem)) {
        say(ctx, "drawn_map_export: %s", picture.c_str());
    }
    return done();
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
    if (first == "at") {
        // A fixed view for screenshots: the point in metres as pos and tp print it, the heading and the tilt in
        // degrees.
        if (words.size() < 4) {
            say_text(ctx, "freecam at takes x y z [heading tilt] (metres, degrees)");
            return done();
        }
        const std::int32_t at[3] = {static_cast<std::int32_t>(real(words[1]) * 4096.0),
                                    static_cast<std::int32_t>(real(words[2]) * 4096.0),
                                    static_cast<std::int32_t>(real(words[3]) * 4096.0)};
        const double heading = words.size() > 4 ? real(words[4]) : 0.0;
        const double tilt = words.size() > 5 ? real(words[5]) : 0.0;
        if (!sh::devtools::free_camera_on()) {
            sh::devtools::set_free_camera(true);
        }
        sh::devtools::free_camera_place(at, static_cast<std::int32_t>(heading * 4096.0 / 360.0));
        sh::devtools::free_camera_aim(heading * 4096.0 / 360.0, tilt * 4096.0 / 360.0);
        say(ctx, "free camera at %.2f %.2f %.2f, heading %.1f, tilt %.1f", real(words[1]), real(words[2]),
            real(words[3]), heading, tilt);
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
        {arg("what", ArgType::String, true, "on, off, fog [on|off], speed [step] or at x y z [heading tilt]",
             {"on", "off", "fog", "speed", "at"}),
         arg("value", ArgType::Rest, true, "fog: on or off; speed: a step of 1..9; at: the point and the angles")},
        run_freecam, {},
        "freecam              flip it\n"
        "freecam fog [on|off] draw the fog while flying (hidden at first)\n"
        "freecam speed [n]    the speed step, 1 slowest .. 9 fastest\n"
        "freecam at x y z [heading tilt]  put it there (metres as pos prints them, degrees)");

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

    add(registry, "sky_color", "debug", "paint the background behind the world in a colour, for screenshots",
        {arg("color", ArgType::Rest, true, "r g b (0-255 each), or off for the game's own")}, run_sky_color, {},
        "Holes in the floor, drops and the room's open sides stand out against it. Only the picture changes: the game, "
        "its saves and replays do not see it, and it is never kept.");

    add(registry, "drawn_map_reveal", "debug", "draw every wall of the room Harry stands in on the drawn map", {},
        [](Context& ctx, const Args&) {
            say_text(ctx, sh::screens::drawn_map_reveal_room() ? "drawn_map_reveal: the room is drawn whole"
                                                               : "this map has no drawn map");
            return done();
        },
        {}, "To check a layout without walking every corner: the sheet keeps what it shows, as if Harry had seen it.");

    add(registry, "drawn_map_export", "debug", "write the drawn map's layout of this map as a drawn_map.json to edit",
        {arg("file", ArgType::String, true, "where to write it; default <exe dir>/drawn_map_<map>.json")},
        run_drawn_map_export, {},
        "The islands, rooms, links and stairs as the sheet has them now, with the rest of the map's own file. Copy it "
        "to maps/<map>/drawn_map.json of a mod (or the game's data) and correct the places.");
}

}  // namespace sh::debug::commands
