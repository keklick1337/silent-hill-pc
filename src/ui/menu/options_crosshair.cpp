// SPDX-License-Identifier: GPL-3.0-or-later
// The Crosshair page's rows (options_crosshair.h): every change is live, so the page's preview and the game show it
// at once, and is written to config.cfg.

#include "ui/menu/options_crosshair.h"

#include "engine/config/config_keys.h"
#include "engine/config/pc_config.h"
#include "engine/menu/menu_model.h"
#include "ui/hud/crosshair.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace sh::ui {

namespace {

std::string value(const char* name) { return std::string("ui.options.value.") + name; }
std::string on_off(bool on) { return on ? "ui.menu.on" : "ui.menu.off"; }

void save_int(const char* key, int v) { sh::config::save_value(key, std::to_string(v).c_str()); }

// Half steps read "2.5", whole ones "3".
std::string number(float v) {
    char text[16];
    if (std::fabs(v - std::round(v)) < 0.01f) {
        std::snprintf(text, sizeof text, "%d", static_cast<int>(std::lround(v)));
    } else {
        std::snprintf(text, sizeof text, "%.1f", static_cast<double>(v));
    }
    return text;
}

void flag_row(sh::menu::Registry& reg, const char* key, int* field) {
    sh::menu::NativeSetting n;
    n.step = [key, field](int) {
        *field = *field != 0 ? 0 : 1;
        save_int(key, *field);
    };
    n.text = [field]() { return on_off(*field != 0); };
    n.texts = []() { return std::vector<std::string>{on_off(true), on_off(false)}; };
    reg.native_setting(std::string("setting.") + key, std::move(n));
}

// A bar from `lo` to `hi` in steps of `step`; a value config.cfg set between the steps moves to the nearest one.
void real_row(sh::menu::Registry& reg, const char* key, float* field, float lo, float hi, float step) {
    sh::menu::NativeSetting n;
    n.step = [key, field, lo, hi, step](int dir) {
        *field = std::clamp(std::round(*field / step) * step + (dir < 0 ? -step : step), lo, hi);
        sh::config::save_value(key, number(*field).c_str());
    };
    n.text = [field]() { return number(*field); };
    n.fraction = [field, lo, hi]() { return std::clamp((*field - lo) / (hi - lo), 0.0f, 1.0f); };
    n.texts = [lo, hi]() { return std::vector<std::string>{number(lo), number(hi), "-0.5"}; };
    reg.native_setting(std::string("setting.") + key, std::move(n));
}

void whole_row(sh::menu::Registry& reg, const char* key, int* field, int lo, int hi, int step) {
    sh::menu::NativeSetting n;
    n.step = [key, field, lo, hi, step](int dir) {
        // From 255 the first step down lands on a step's multiple (250), as from 0 the first step up does.
        const int base = (*field + (dir < 0 ? step - 1 : 0)) / step * step;
        *field = std::clamp(base + (dir < 0 ? -step : step), lo, hi);
        save_int(key, *field);
    };
    n.text = [field]() { return std::to_string(*field); };
    n.fraction = [field, lo, hi]() { return std::clamp((*field - lo) / static_cast<double>(hi - lo), 0.0, 1.0); };
    n.texts = [lo, hi]() { return std::vector<std::string>{std::to_string(lo), std::to_string(hi)}; };
    reg.native_setting(std::string("setting.") + key, std::move(n));
}

// The words config.cfg stores for `crosshair_color` and the value labels the row shows.
constexpr const char* kColorNames[kCrosshairColors] = {"green", "yellow", "blue", "cyan", "white", "red", "custom"};

std::string color_label(int c) {
    return value((std::string("crosshair_") + kColorNames[std::clamp(c, 0, kCrosshairColors - 1)]).c_str());
}

}  // namespace

void reset_crosshair() {
    sh::config::Settings& c = sh::config::settings();
    const sh::config::Settings d = sh::config::built_in_defaults();
    c.crosshairStyle = d.crosshairStyle;
    sh::config::save_value("crosshair_style", c.crosshairStyle != 0 ? "dynamic" : "static");
    c.crosshairSize = d.crosshairSize;
    sh::config::save_value("crosshair_size", number(c.crosshairSize).c_str());
    c.crosshairThickness = d.crosshairThickness;
    sh::config::save_value("crosshair_thickness", number(c.crosshairThickness).c_str());
    c.crosshairGap = d.crosshairGap;
    sh::config::save_value("crosshair_gap", number(c.crosshairGap).c_str());
    c.crosshairColor = d.crosshairColor;
    sh::config::save_value("crosshair_color", kColorNames[std::clamp(c.crosshairColor, 0, kCrosshairColors - 1)]);
    c.crosshairColorR = d.crosshairColorR;
    save_int("crosshair_color_r", c.crosshairColorR);
    c.crosshairColorG = d.crosshairColorG;
    save_int("crosshair_color_g", c.crosshairColorG);
    c.crosshairColorB = d.crosshairColorB;
    save_int("crosshair_color_b", c.crosshairColorB);
    c.crosshairAlpha = d.crosshairAlpha;
    save_int("crosshair_alpha", c.crosshairAlpha);
    c.crosshairOutline = d.crosshairOutline;
    save_int("crosshair_outline", c.crosshairOutline);
    c.crosshairOutlineThickness = d.crosshairOutlineThickness;
    sh::config::save_value("crosshair_outline_thickness", number(c.crosshairOutlineThickness).c_str());
    c.crosshairDot = d.crosshairDot;
    save_int("crosshair_dot", c.crosshairDot);
    c.crosshairT = d.crosshairT;
    save_int("crosshair_t", c.crosshairT);
    c.crosshairFpsAimOnly = d.crosshairFpsAimOnly;
    save_int("crosshair_fps_aim_only", c.crosshairFpsAimOnly);
    c.crosshairHideMelee = d.crosshairHideMelee;
    save_int("crosshair_hide_melee", c.crosshairHideMelee);
}

void register_crosshair_rows(sh::menu::Registry& reg) {
    sh::config::Settings& c = sh::config::settings();

    sh::menu::NativeSetting style;
    style.step = [](int) {
        int& s = sh::config::settings().crosshairStyle;
        s = s != 0 ? 0 : 1;
        sh::config::save_value("crosshair_style", s != 0 ? "dynamic" : "static");
    };
    style.text = []() {
        return value(sh::config::settings().crosshairStyle != 0 ? "crosshair_dynamic" : "crosshair_static");
    };
    style.texts = []() { return std::vector<std::string>{value("crosshair_static"), value("crosshair_dynamic")}; };
    reg.native_setting("setting.crosshair_style", std::move(style));

    real_row(reg, "crosshair_size", &c.crosshairSize, 0.0f, 20.0f, 0.5f);
    real_row(reg, "crosshair_thickness", &c.crosshairThickness, 0.5f, 6.0f, 0.5f);
    real_row(reg, "crosshair_gap", &c.crosshairGap, -5.0f, 20.0f, 0.5f);

    sh::menu::NativeSetting color;
    color.step = [](int dir) {
        int& v = sh::config::settings().crosshairColor;
        v = (std::clamp(v, 0, kCrosshairColors - 1) + (dir < 0 ? kCrosshairColors - 1 : 1)) % kCrosshairColors;
        sh::config::save_value("crosshair_color", kColorNames[v]);
    };
    color.text = []() { return color_label(sh::config::settings().crosshairColor); };
    color.texts = []() {
        std::vector<std::string> all;
        for (int i = 0; i < kCrosshairColors; ++i) all.push_back(color_label(i));
        return all;
    };
    reg.native_setting("setting.crosshair_color", std::move(color));

    const auto custom = []() {
        return sh::config::settings().crosshairColor == static_cast<int>(CrosshairColor::Custom);
    };
    whole_row(reg, "crosshair_color_r", &c.crosshairColorR, 0, 255, 5);
    whole_row(reg, "crosshair_color_g", &c.crosshairColorG, 0, 255, 5);
    whole_row(reg, "crosshair_color_b", &c.crosshairColorB, 0, 255, 5);
    for (const char* key : {"setting.crosshair_color_r", "setting.crosshair_color_g", "setting.crosshair_color_b"}) {
        reg.native_visible(key, custom);
    }
    whole_row(reg, "crosshair_alpha", &c.crosshairAlpha, 0, 255, 15);

    flag_row(reg, "crosshair_outline", &c.crosshairOutline);
    real_row(reg, "crosshair_outline_thickness", &c.crosshairOutlineThickness, 1.0f, 3.0f, 0.5f);
    reg.native_visible("setting.crosshair_outline_thickness",
                       []() { return sh::config::settings().crosshairOutline != 0; });
    flag_row(reg, "crosshair_dot", &c.crosshairDot);
    flag_row(reg, "crosshair_t", &c.crosshairT);

    reg.native_action("options.crosshair_reset", reset_crosshair);
    reg.native_panel("crosshair.preview",
                     [](float x, float y, float w, float h) { draw_crosshair_preview(x, y, w, h); });
}

}  // namespace sh::ui
