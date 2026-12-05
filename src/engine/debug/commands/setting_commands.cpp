// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The settings from the console. `set` and `get` work on the keys of config.cfg by their own names (the table of
// engine/config/config_keys.h, where each key carries its description), so one command covers every setting and
// a new key needs no command of its own. `tune` reaches the renderer's and the loader's live values that have no
// key: they last until the game quits. `orbit` and `camera` are the two camera tools of scripted runs and reports.

#include "engine/camera/game_camera.h"
#include "engine/config/config_access.h"
#include "engine/config/config_value.h"
#include "engine/config/pc_config.h"
#include "engine/debug/commands/command_groups.h"
#include "engine/debug/commands/command_kit.h"
#include "engine/debug/commands/game_switches.h"
#include "engine/log/sh_log.h"
#include "engine/world/world_atmosphere.h"
#include "render/gpu/render_state.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <type_traits>
#include <vector>

namespace sh::debug::commands {

namespace {

namespace cfg = sh::config;

// ---- set / get ----

void complete_keys(std::string_view, std::vector<Candidate>& out) {
    static std::vector<Candidate> cache;
    if (cache.empty()) {
        for (const cfg::Setting* s : cfg::settings_matching({})) {
            if (cfg::setting_is_writable(*s)) cache.push_back({std::string(s->key), std::string(s->about)});
        }
    }
    out.insert(out.end(), cache.begin(), cache.end());
}

using cfg::accepted_values;

void show_setting(Context& ctx, const cfg::Setting& s) {
    const std::string now = cfg::setting_text(s);
    const std::string initial = cfg::setting_text(s, true);
    say(ctx, "%.*s = %s%s", static_cast<int>(s.key.size()), s.key.data(), now.empty() ? "(empty)" : now.c_str(),
        now == initial ? "" : "  (changed)");
    say(ctx, "  %.*s", static_cast<int>(s.about.size()), s.about.data());
    say(ctx, "  takes %s; built in: %s", accepted_values(s).c_str(), initial.empty() ? "(empty)" : initial.c_str());
}

// Unknown key: up to eight keys that hold the typed word, so a half-remembered name still finds its key.
void suggest(Context& ctx, const std::string& typed) {
    const std::vector<const cfg::Setting*> near = cfg::settings_matching(typed);
    if (near.empty()) {
        say(ctx, "set: no setting called '%s'; 'get' lists them all", typed.c_str());
        return;
    }
    std::string list;
    for (std::size_t i = 0; i < near.size() && i < 8; ++i) list += (i == 0 ? "" : ", ") + std::string(near[i]->key);
    say(ctx, "set: no setting called '%s'; did you mean %s%s?", typed.c_str(), list.c_str(),
        near.size() > 8 ? ", ..." : "");
}

Result<void> run_set(Context& ctx, const Args& args) {
    std::vector<std::string> words = spaced_words(args);
    // "--temp" anywhere keeps config.cfg as it is: the change lasts until the game quits.
    const auto temp = std::find(words.begin(), words.end(), "--temp");
    const bool keep_file = temp != words.end();
    if (keep_file) words.erase(temp);
    if (words.empty()) {
        say(ctx, "set <key> [value|default] [--temp]; 'get [part of a key]' lists the settings");
        return done();
    }
    const std::string key = lower(words[0]);
    const cfg::Setting* setting = cfg::find_setting(key);
    if (setting == nullptr) {
        suggest(ctx, key);
        return done();
    }
    if (words.size() == 1) {
        show_setting(ctx, *setting);
        return done();
    }
    if (!cfg::setting_is_writable(*setting)) {
        say(ctx, "set: %s is written by the game itself; the console leaves it alone", key.c_str());
        return done();
    }

    std::string value = words[1];
    for (std::size_t i = 2; i < words.size(); ++i) value += " " + words[i];
    if (lower(value) == "default") value = cfg::setting_text(*setting, true);

    const std::string before = cfg::setting_text(*setting);
    if (key == "flashlight_mode") {
        // The mode also brings the brightness and size of its style along, as the Options row does.
        ShFlashlight_ApplyMode(std::clamp(whole(value), 0, 3), keep_file ? 0 : 1);
    } else {
        cfg::store_setting(*setting, value.c_str());
        const std::string stored = cfg::setting_text(*setting);
        // A key without a value of its own (an older form of another key) is written as it was typed.
        if (!keep_file) sh::config::save_value(setting->key.data(), stored.empty() ? value.c_str() : stored.c_str());
    }
    cfg::apply_live(key);

    const std::string after = cfg::setting_text(*setting);
    SH_LOG_INFO(CONFIG, "console set %s: %s -> %s%s", key.c_str(), before.c_str(), after.c_str(),
                keep_file ? " (this run only)" : "");
    if (after == before) {
        say(ctx, "%s stays %s", key.c_str(), after.empty() ? "(empty)" : after.c_str());
    } else {
        say(ctx, "%s: %s -> %s%s", key.c_str(), before.empty() ? "(empty)" : before.c_str(),
            after.empty() ? "(empty)" : after.c_str(), keep_file ? "  (this run only)" : "");
    }
    if (!after.empty() && after != value && lower(value) != lower(after) && setting->kind != cfg::Kind::Custom) {
        say(ctx, "  '%s' was taken as %s (%s)", value.c_str(), after.c_str(), accepted_values(*setting).c_str());
    }
    return done();
}

Result<void> run_get(Context& ctx, const Args& args) {
    const std::string part = lower(args.joined(0));
    if (const cfg::Setting* exact = cfg::find_setting(part); exact != nullptr) {
        show_setting(ctx, *exact);
        return done();
    }
    int shown = 0, changed = 0;
    for (const cfg::Setting* s : cfg::settings_matching(part)) {
        if (s->kind == cfg::Kind::Elsewhere) continue;
        const std::string now = cfg::setting_text(*s);
        const bool differs = now != cfg::setting_text(*s, true);
        say(ctx, "%c %-28.*s %-12s %.*s", differs ? '*' : ' ', static_cast<int>(s->key.size()), s->key.data(),
            now.empty() ? "-" : now.c_str(), static_cast<int>(s->about.size()), s->about.data());
        ++shown;
        changed += differs ? 1 : 0;
    }
    if (shown == 0) {
        say(ctx, "get: no setting name holds '%s'", part.c_str());
    } else {
        say(ctx, "%d setting(s), %d of them changed from the built-in value (*)", shown, changed);
    }
    return done();
}

// ---- tune: the live values without a key ----

struct Tunable {
    const char* name;
    const char* about;
    bool whole;
    std::function<double()> get;
    std::function<void(double)> set;
};

template <typename T>
Tunable plain(const char* name, const char* about, T& (*value)()) {
    return {name, about, std::is_integral_v<T>, [value] { return static_cast<double>(value()); },
            [value](double v) { value() = static_cast<T>(v); }};
}

template <typename T>
Tunable ranged(const char* name, const char* about, T& (*value)(), double lo, double hi) {
    return {name, about, std::is_integral_v<T>, [value] { return static_cast<double>(value()); },
            [value, lo, hi](double v) { value() = static_cast<T>(std::clamp(v, lo, hi)); }};
}

sh::render::Flashlight& light() { return sh::render::flashlight(); }
sh::render::PreciseVertices& precise() { return sh::render::precise(); }
sh::render::FeedbackControl& feedback() { return sh::render::feedback_control(); }
sh::render::PictureShape& picture() { return sh::render::picture(); }

const std::vector<Tunable>& tunables() {
    static const std::vector<Tunable> list = {
        plain(
            "shadow.bias", "depth bias of the flashlight's shadow test",
            +[]() -> float& { return light().shadow_bias; }),
        plain(
            "shadow.strength", "how dark a shadow gets, 1 = full", +[]() -> float& { return light().shadow_strength; }),
        plain(
            "shadow.fade", "view units behind an object over which its shadow fades, 0 = hard",
            +[]() -> float& { return light().shadow_fade_distance; }),
        plain(
            "shadow.normal_offset", "receiver shift towards the light against acne, 0 = none",
            +[]() -> float& { return light().shadow_normal_offset; }),
        plain(
            "shadow.fp_drop", "how far the shadow light sits below the eye in first person",
            +[]() -> float& { return light().shadow_fps_drop; }),
        ranged(
            "shadow.player", "1 = Harry casts a flashlight shadow", +[]() -> int& { return light().shadow_player; }, 0,
            1),
        plain(
            "precise.edge", "off-screen clamp of precise vertices, PS1 units",
            +[]() -> float& { return precise().edge_max; }),
        ranged(
            "precise.exact_depth", "1 = depth from unrounded vertices (seams in the distance)",
            +[]() -> int& { return precise().unquantized_depth; }, 0, 1),
        ranged(
            "precise.world_depth", "1 = the world sorts by depth, 0 = painter's order",
            +[]() -> int& { return precise().world_depth; }, 0, 1),
        ranged(
            "precise.figure_depth", "1 = characters sort by depth per vertex",
            +[]() -> int& { return precise().actor_depth; }, 0, 1),
        plain(
            "precise.far_bias", "depth push of the far world, depth units",
            +[]() -> int& { return precise().world_far_bias; }),
        ranged(
            "precise.near_clip", "1 = triangles are cut at the near plane",
            +[]() -> int& { return precise().near_clip; }, 0, 1),
        ranged(
            "precise.near_z", "depth of that near plane, at least 1", +[]() -> float& { return precise().near_z; }, 1.0,
            1.0e9),
        ranged(
            "precise.far_affine", "depth past which texturing turns affine (256 = 1 m), 0 = never",
            +[]() -> float& { return precise().far_w_clamp; }, 0.0, 1.0e9),
        plain(
            "precise.weld", "pixels within which seam vertices are welded, 0 = off",
            +[]() -> float& { return precise().weld_px; }),
        plain(
            "precise.weld_depth", "depth ratio up to which welding is allowed",
            +[]() -> float& { return precise().weld_w_ratio; }),
        ranged(
            "feedback.exact", "1 = the loading trail keeps exact pixels, 0 = filtered",
            +[]() -> int& { return feedback().exact; }, 0, 1),
        ranged(
            "feedback.full_size", "1 = screen feedback at the render size, 0 = at 320x224",
            +[]() -> int& { return feedback().screen; }, 0, 1),
        plain(
            "feedback.trail", "gain of the loading trail, 1 = the console's",
            +[]() -> float& { return feedback().damp; }),
        plain(
            "feedback.overlay", "gain of the blended dream overlays",
            +[]() -> float& { return feedback().damp_blend; }),
        {"load.pace", "the loading screen's runner steps every N vblanks, 1 = every frame", true,
         [] { return static_cast<double>(Pc_LoadScreenPaceVblanks()); },
         [](double v) { Pc_LoadScreenPaceVblanksSet(std::clamp(static_cast<int>(v), 0, 12)); }},
        {"load.hold", "frames the loading screen stays at least", true,
         [] { return static_cast<double>(Pc_LoadScreenHoldFrames()); },
         [](double v) { Pc_LoadScreenHoldFramesSet(static_cast<int>(v)); }},
        {"door.fade", "seconds of the fade out at a door", false,
         [] { return 4096.0 / static_cast<double>(g_doorFadeStep); },
         [](double v) { g_doorFadeStep = static_cast<int>(4096.0f / static_cast<float>(std::max(v, 0.05))); }},
        plain(
            "picture.cutscene_scale", "vertical scale of cutscenes, 0 = as in play",
            +[]() -> float& { return picture().cutscene_v_scale; }),
        ranged(
            "picture.crop_anchor", "where a vertical crop keeps the picture: 0 top, 0.5 middle, 1 bottom",
            +[]() -> float& { return picture().world_v_crop_anchor; }, 0.0, 1.0),
        plain(
            "picture.message_raise", "lines a message box is raised over a cropped picture",
            +[]() -> int& { return picture().message_v_shift; }),
        {"picture.letterbox", "outer edge of the cutscene bars (the inner edge follows 16 lines in)", true,
         [] { return static_cast<double>(picture().letterbox_outer); },
         [](double v) {
             picture().letterbox_outer = static_cast<int>(v);
             picture().letterbox_inner = picture().letterbox_outer - 16;
         }},
        ranged(
            "inventory.square", "1 = items shown in true proportions, 0 = as the console showed them",
            +[]() -> int& { return g_inventoryItemsSquare; }, 0, 1),
        ranged(
            "inventory.height", "item height in percent of square", +[]() -> int& { return g_inventoryItemHeightPct; },
            50, 200),
        plain(
            "inventory.ring_y", "the ring's items moved down by so many lines",
            +[]() -> int& { return g_inventoryRingShiftY; }),
        plain(
            "inventory.held_y", "the equipped item moved down by so many lines",
            +[]() -> int& { return g_inventoryHeldShiftY; }),
        ranged(
            "inventory.side_dim", "percent the items off the front of the ring are darkened",
            +[]() -> int& { return g_inventorySideDim; }, 0, 100),
        ranged(
            "draw.one_program", "1 = one shader for every texture format (fewer draw calls)",
            +[]() -> int& { return sh::render::debug_state().mixed_program; }, 0, 1),
        ranged(
            "collision.near_cells", "1 = preloaded collision only of the cells around Harry, 0 = all",
            +[]() -> int& { return g_collisionNearCellsOnly; }, 0, 1),
        {"fog.reach", "percent of the map's fog distance (indoors: how far the dark reaches)", true,
         [] { return static_cast<double>(sh::world::atmosphere().fog_distance_scale_pct()); },
         [](double v) {
             sh::world::atmosphere().set_fog_distance_scale_pct(std::clamp(static_cast<int>(v), 50, 400));
             sh::world::atmosphere().reapply_fog_distance();
         }},
    };
    return list;
}

std::string tunable_value(const Tunable& t) {
    char text[32];
    if (t.whole) {
        std::snprintf(text, sizeof text, "%d", static_cast<int>(t.get()));
    } else {
        std::snprintf(text, sizeof text, "%.4g", t.get());
    }
    return text;
}

void complete_tunables(std::string_view, std::vector<Candidate>& out) {
    for (const Tunable& t : tunables()) out.push_back({t.name, t.about});
}

Result<void> run_tune(Context& ctx, const Args& args) {
    const std::vector<std::string> words = spaced_words(args);
    const std::string name = words.empty() ? std::string() : lower(words[0]);
    const Tunable* found = nullptr;
    for (const Tunable& t : tunables()) {
        if (name == t.name) found = &t;
    }
    if (found == nullptr) {
        // No name, a group ("shadow") or part of a name: the matching values.
        int shown = 0;
        for (const Tunable& t : tunables()) {
            if (!contains_word(t.name, name)) continue;
            say(ctx, "  %-24s %-10s %s", t.name, tunable_value(t).c_str(), t.about);
            ++shown;
        }
        if (shown == 0) say(ctx, "tune: nothing called '%s'; 'tune' lists every value", name.c_str());
        return done();
    }
    if (words.size() >= 2) {
        const std::string before = tunable_value(*found);
        found->set(real(words[1]));
        say(ctx, "%s: %s -> %s (until the game quits)", found->name, before.c_str(), tunable_value(*found).c_str());
    } else {
        say(ctx, "%s = %s  - %s", found->name, tunable_value(*found).c_str(), found->about);
    }
    return done();
}

}  // namespace

void register_setting_commands(Registry& registry) {
    add(registry, "set", "settings", "show or change a setting of config.cfg by its key",
        {arg("key", ArgType::String, false, "a key of config.cfg", {}, complete_keys),
         arg("value", ArgType::Rest, true, "the new value, 'default', and --temp to leave config.cfg as it is")},
        run_set, {},
        "set <key>                 the value, what it takes and its built-in value\n"
        "set <key> <value>         change it now and write it to config.cfg\n"
        "set <key> default         back to the built-in value\n"
        "set <key> <value> --temp  change it for this run only\n"
        "A key the game reads only at start (renderer, language, msaa and the like) takes effect at the next one.");
    add(registry, "get", "settings", "list the settings whose key holds a word, with their values",
        {arg("part", ArgType::String, true, "part of a key; none lists all", {}, complete_keys)}, run_get, {},
        "A * marks a value changed from the built-in one.");
    add(registry, "tune", "settings", "the renderer's and loader's live values that config.cfg does not keep",
        {arg("name", ArgType::String, true, "a value's name, a group (shadow, precise, ...) or none", {},
             complete_tunables),
         arg("value", ArgType::Float, true, "the new value")},
        run_tune, {}, "Changes last until the game quits; for trying a value before it becomes a setting.");

    // Scripted runs have no mouse: the orbit, and with it Harry's steering, turns by degrees.
    add(registry, "orbit", "camera", "turn the third-person camera around Harry",
        {arg("degrees", ArgType::Float, false, "positive turns right")}, [](Context& ctx, const Args& args) {
            const int turn = static_cast<int>(real(args.str(0)) * 4096.0 / 360.0);
            g_TpsCamYaw = (g_TpsCamYaw + turn + 4096 * 4) & 4095;
            say(ctx, "camera heading %.1f deg", g_TpsCamYaw * 360.0 / 4096.0);
            return done();
        });
    add(registry, "camera", "camera", "print this frame's camera shot (also to the log)", {},
        [](Context& ctx, const Args&) {
            for (const std::string& line : sh::camera::describe_shot()) say_text(ctx, line);
            return done();
        });
}

}  // namespace sh::debug::commands
