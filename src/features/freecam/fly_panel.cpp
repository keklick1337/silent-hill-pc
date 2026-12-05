// SPDX-License-Identifier: GPL-3.0-or-later
#include "features/freecam/fly_panel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "engine/devtools/free_camera_api.h"
#include "engine/devtools/tool_mode.h"
#include "engine/game_state/game_state.h"
#include "features/hud/overlay_text.h"
#include "i18n/localization.h"
#include "input/dev_bindings.h"
#include "render/overlay/overlay.h"

extern int g_PcDebugMenuActive;
extern int g_consoleTyping;

namespace sh::freecam {

namespace {

namespace ov = sh::overlay;
using sh::input::DevAction;

constexpr ov::Color kCard{0.04f, 0.05f, 0.07f, 0.80f};
constexpr ov::Color kEdge{0.38f, 0.78f, 0.72f, 0.95f};
constexpr ov::Color kTitle{0.86f, 0.97f, 0.94f, 1.0f};
constexpr ov::Color kLabel{0.60f, 0.65f, 0.69f, 1.0f};
constexpr ov::Color kValue{0.96f, 0.96f, 0.96f, 1.0f};
constexpr ov::Color kStepOn{0.38f, 0.78f, 0.72f, 1.0f};
constexpr ov::Color kStepOff{0.26f, 0.29f, 0.32f, 1.0f};
constexpr ov::Color kBadge{0.95f, 0.74f, 0.30f, 1.0f};
constexpr ov::Color kRule{1.0f, 1.0f, 1.0f, 0.12f};

bool card_wanted() {
    return sh::devtools::free_camera_on() && !sh::devtools::free_camera().panel_hidden() &&
           !sh::devtools::tool_mode().active && sh::game_state::game_state() == sh::game_state::GameState::InGame &&
           g_PcDebugMenuActive == 0 && g_consoleTyping == 0;
}

std::string text(const char* key) { return sh::i18n::ui_text(key); }

// The text of a key with "{name}" filled in.
std::string filled(const char* key, const char* name, const std::string& value) {
    std::string out = text(key);
    const std::string mark = std::string("{") + name + "}";
    if (const std::size_t at = out.find(mark); at != std::string::npos) out.replace(at, mark.size(), value);
    return out;
}

std::string key_of(DevAction action) {
    const std::string& name = sh::input::dev_bindings().key_name(action);
    return name == "NONE" ? text("ui.freecam.unbound") : name;
}

std::string speed_text(float value) {
    char number[32];
    std::snprintf(number, sizeof number, "%.1f", static_cast<double>(value));
    return filled("ui.freecam.metres_per_second", "speed", number);
}

struct Row {
    std::string label;
    std::string value;
};

}  // namespace

void draw_fly_panel() {
    if (!card_wanted()) return;
    ov::Overlay& overlay = ov::overlay();
    if (!overlay.frame().valid()) return;
    const sh::devtools::FlyCamera& cam = sh::devtools::free_camera();
    hud::OverlayText& out = hud::overlay_text();

    const float h = overlay.height();
    const float px = std::max(13.0f, 0.025f * h);
    const float small = std::max(11.0f, 0.020f * h);
    const float pad = 0.7f * px;
    const float line = 1.30f * px;
    const float small_line = 1.30f * small;
    const float gap = 1.2f * px;

    const std::string title = text("ui.freecam.title");
    const std::string badge = cam.precise()    ? text("ui.freecam.precise")
                              : cam.boosting() ? text("ui.freecam.boost")
                                               : std::string();
    const std::string level = speed_text(cam.level_speed());

    std::vector<Row> live;
    live.push_back({text("ui.freecam.moving"), speed_text(cam.moving_speed())});
    live.push_back({text("ui.freecam.fog"),
                    text(sh::devtools::free_camera_fog() ? "ui.freecam.fog_shown" : "ui.freecam.fog_hidden")});
    const std::array<double, 3> at = cam.exact_position();
    char where[64];
    std::snprintf(where, sizeof where, "%.2f  %.2f  %.2f", at[0] / 4096.0, at[1] / 4096.0, at[2] / 4096.0);
    live.push_back({text("ui.freecam.position"), where});
    char view[64];
    // Heading 0..360 clockwise from +Z; the pitch positive above the horizon (the camera's own sign is down).
    const double tilt = -cam.exact_pitch() * 360.0 / 4096.0;
    std::snprintf(view, sizeof view, "%.0f\xC2\xB0  %+.0f\xC2\xB0", cam.exact_yaw() * 360.0 / 4096.0,
                  std::abs(tilt) < 0.5 ? 0.0 : tilt);
    live.push_back({text("ui.freecam.view"), view});

    const std::vector<Row> keys = {
        {text("ui.freecam.key_move"), key_of(DevAction::FreeCameraForward) + " " + key_of(DevAction::FreeCameraLeft) +
                                          " " + key_of(DevAction::FreeCameraBack) + " " +
                                          key_of(DevAction::FreeCameraRight)},
        {text("ui.freecam.key_rise"), key_of(DevAction::FreeCameraUp) + " / " + key_of(DevAction::FreeCameraDown)},
        {text("ui.freecam.key_boost"), key_of(DevAction::FreeCameraBoost)},
        {text("ui.freecam.key_precise"), key_of(DevAction::FreeCameraPrecise)},
        {text("ui.freecam.key_speed"),
         filled("ui.freecam.speed_keys", "keys",
                key_of(DevAction::FreeCameraFaster) + " / " + key_of(DevAction::FreeCameraSlower))},
        {text("ui.freecam.key_panel"), key_of(DevAction::FreeCameraPanel)},
    };

    // The card is as wide as its widest block: the title line, the speed ladder, the live rows or the key rows.
    float label_w = 0.0f, value_w = 0.0f, key_label_w = 0.0f, key_w = 0.0f;
    for (const Row& r : live) {
        label_w = std::max(label_w, out.measure(r.label, px).width);
        value_w = std::max(value_w, out.measure(r.value, px).width);
    }
    for (const Row& r : keys) {
        key_label_w = std::max(key_label_w, out.measure(r.label, small).width);
        key_w = std::max(key_w, out.measure(r.value, small).width);
    }
    const float step_w = 0.55f * px;
    const float ladder_w = sh::devtools::FlyCamera::kSpeedLevels * step_w * 1.5f;
    const float title_w = out.measure(title, px).width + (badge.empty() ? 0.0f : gap + out.measure(badge, small).width);
    const float inner = std::max(
        {title_w, ladder_w + gap + out.measure(level, px).width, label_w + gap + value_w, key_label_w + gap + key_w});
    const float card_w = inner + 2.0f * pad;
    const float card_h = pad + line * 2.0f + 0.4f * line + line * static_cast<float>(live.size()) + 0.5f * line +
                         small_line * static_cast<float>(keys.size()) + pad;
    const float margin = 0.03f * h;
    const float left = overlay.width() - margin - card_w;
    const float top = margin;

    overlay.rect(ov::Space::Picture, {left, top, card_w, card_h}, kCard);
    overlay.rect(ov::Space::Picture, {left, top, 0.18f * px, card_h}, kEdge);

    const float x = left + pad;
    const float right = left + card_w - pad;
    float y = top + pad;
    out.draw(title, px, x, y, kTitle);
    if (!badge.empty()) out.draw(badge, small, right, y + 0.5f * (px - small), kBadge, hud::TextAlign::Right);
    y += line;

    // The ladder: one block a speed level, the levels up to the current one lit.
    const float block_h = 0.6f * px;
    for (int i = 0; i < sh::devtools::FlyCamera::kSpeedLevels; ++i) {
        const float grow = 0.45f + 0.55f * static_cast<float>(i) / (sh::devtools::FlyCamera::kSpeedLevels - 1);
        const float bh = block_h * grow;
        overlay.rect(ov::Space::Picture,
                     {x + static_cast<float>(i) * step_w * 1.5f, y + 0.25f * px + (block_h - bh), step_w, bh},
                     i <= cam.speed_level() ? kStepOn : kStepOff);
    }
    out.draw(level, px, right, y, kValue, hud::TextAlign::Right);
    y += line + 0.4f * line;
    overlay.rect(ov::Space::Picture, {x, y - 0.25f * line, inner, 1.0f}, kRule);

    for (const Row& r : live) {
        out.draw(r.label, px, x, y, kLabel);
        out.draw(r.value, px, right, y, kValue, hud::TextAlign::Right);
        y += line;
    }
    y += 0.5f * line;
    overlay.rect(ov::Space::Picture, {x, y - 0.3f * line, inner, 1.0f}, kRule);
    for (const Row& r : keys) {
        out.draw(r.label, small, x, y, kLabel);
        out.draw(r.value, small, right, y, kValue, hud::TextAlign::Right);
        y += small_line;
    }
}

}  // namespace sh::freecam
