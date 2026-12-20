// SPDX-License-Identifier: GPL-3.0-or-later
// The crosshair on the running game and on the Options page's preview (crosshair.h).
#include "ui/hud/crosshair.h"

#include <chrono>
#include <cmath>

#include "engine/config/pc_config.h"
#include "engine/coop/coop_link.h"
#include "engine/debug/console_host.h"
#include "engine/debug/overlay/debug_overlay.h"
#include "engine/game_state/game_state.h"
#include "engine/game_state/session.h"
#include "engine/loop/frame_view.h"
#include "input/camera_style.h"
#include "render/overlay/overlay.h"

namespace sh::ui {

namespace {

namespace gs = sh::game_state;

// In third person a shot leaves Harry's hand, below the camera, and meets the middle of the view only at the
// distance the aim is traced to: nearer shots land on the mark, farther ones a little under it. The mark is drawn
// this many of the game's 224 lines low to split that error. It is only where the mark is drawn; where a bullet goes
// does not change.
constexpr float kThirdPersonDrop = 4.0f;
constexpr float kGameLines = 224.0f;

// What the last update of the game decided: an update draws the world and asks for the mark; the frames presented
// between two updates show what it decided.
struct Wanted {
    bool shown = false;
    bool third_person = false;
    float speed = 0.0f;  // metres a second
    bool fired = false;
};
Wanted g_asked;  // by this update's world frame
Wanted g_shown;  // what is drawn until the next update
CrosshairSpread g_spread;
int g_last_ammo = -1;
int g_last_attack = -1;

float seconds_since_last_call(std::chrono::steady_clock::time_point& last) {
    const auto now = std::chrono::steady_clock::now();
    const float s = last.time_since_epoch().count() == 0 ? 0.0f : std::chrono::duration<float>(now - last).count();
    last = now;
    return std::clamp(s, 0.0f, 0.25f);
}

sh::overlay::Color color_of(const std::uint8_t rgba[4], bool outline) {
    const float a = static_cast<float>(rgba[3]) / 255.0f;
    if (outline) return {0.0f, 0.0f, 0.0f, a};
    return {static_cast<float>(rgba[0]) / 255.0f, static_cast<float>(rgba[1]) / 255.0f,
            static_cast<float>(rgba[2]) / 255.0f, a};
}

void draw_rects(sh::overlay::Overlay& o, const std::vector<CrosshairRect>& rects) {
    std::uint8_t rgba[4];
    crosshair_rgba(rgba);
    if (rgba[3] == 0) return;
    for (const CrosshairRect& r : rects) {
        o.rect(sh::overlay::Space::Target,
               {static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.w), static_cast<float>(r.h)},
               color_of(rgba, r.outline));
    }
}

// The overlays' drawer: the mark of play over the window, in its own pixels.
void draw_in_window() {
    static std::chrono::steady_clock::time_point last;
    const float seconds = seconds_since_last_call(last);
    if (sh::loop::frame_timing().render_only == 0) {
        g_shown = g_asked;
        g_asked = Wanted{};
    }
    if (!g_shown.shown) {
        g_spread = CrosshairSpread{};
        return;
    }
    const float spread = g_spread.update(g_shown.speed, g_shown.fired, seconds);
    g_shown.fired = false;
    if (ShConsole_IsOpen() != 0) return;
    sh::overlay::Overlay& o = sh::overlay::window_overlay();
    const sh::overlay::Frame& f = o.frame();
    if (!f.valid()) return;
    const float lines = f.picture.h;
    const float drop = g_shown.third_person ? std::round(kThirdPersonDrop / kGameLines * lines) : 0.0f;
    draw_rects(o, crosshair_rects(crosshair_look(), f.picture.x + f.picture.w * 0.5f,
                                  f.picture.y + f.picture.h * 0.5f + drop, lines, spread));
}

}  // namespace

CrosshairLook crosshair_look() {
    const sh::config::Settings& c = sh::config::settings();
    CrosshairLook look;
    look.dynamic = c.crosshairStyle == static_cast<int>(CrosshairStyle::Dynamic);
    look.size = c.crosshairSize;
    look.thickness = c.crosshairThickness;
    look.gap = c.crosshairGap;
    look.outline = c.crosshairOutline != 0;
    look.outline_thickness = c.crosshairOutlineThickness;
    look.dot = c.crosshairDot != 0;
    look.t_style = c.crosshairT != 0;
    return look;
}

void crosshair_rgba(std::uint8_t out[4]) {
    const sh::config::Settings& c = sh::config::settings();
    const auto byte = [](int v) { return static_cast<std::uint8_t>(std::clamp(v, 0, 255)); };
    CrosshairRgb rgb{byte(c.crosshairColorR), byte(c.crosshairColorG), byte(c.crosshairColorB)};
    if (c.crosshairColor != static_cast<int>(CrosshairColor::Custom)) {
        rgb = crosshair_preset(static_cast<CrosshairColor>(std::clamp(c.crosshairColor, 0, kCrosshairColors - 1)));
    }
    out[0] = rgb.r;
    out[1] = rgb.g;
    out[2] = rgb.b;
    out[3] = byte(c.crosshairAlpha);
}

void draw_crosshair() {
    static const bool installed = [] {
        sh::debug::add_overlay_drawer(draw_in_window);
        return true;
    }();
    (void)installed;

    int style = static_cast<int>(sh::input::camera_styles().style());
    bool aiming = gs::player_aiming();
    bool gun = gs::player_weapon_attack() >= gs::kFirstGunAttack;
    // A multiplayer player who is out sees the mark of the partner he watches, as that partner's screen shows it.
    if (const auto watched = sh::coop::link().watched_aim) (void)watched(&style, &aiming, &gun);
    const bool third_person = style == static_cast<int>(sh::input::CameraStyle::ThirdPerson);
    const bool first_person = style == static_cast<int>(sh::input::CameraStyle::FirstPerson);

    // A shot shows as a round leaving the clip of the same gun.
    const auto& combat = sh::game::session().system.combat;
    const bool fired = combat.weapon_attack == g_last_attack && combat.ammo_loaded < g_last_ammo;
    g_last_attack = combat.weapon_attack;
    g_last_ammo = combat.ammo_loaded;

    CrosshairView view;
    view.enabled = sh::config::settings().crosshair != 0;
    view.aimed_camera = third_person || first_person;
    if (!view.enabled || !view.aimed_camera) {
        return;
    }
    view.in_play = gs::game_state() == gs::GameState::InGame && gs::sys_state() == gs::SysState::Gameplay;
    if (!view.in_play) {
        return;
    }
    view.aiming = aiming;
    view.only_while_aiming = sh::config::settings().crosshairFpsAimOnly != 0;
    view.hide_without_gun = sh::config::settings().crosshairHideMelee != 0;
    // The attacks of the guns come after those of the melee weapons and the bare hands.
    view.gun_in_hand = gun;
    if (!crosshair_visible(view)) {
        return;
    }
    std::int32_t speed = 0;
    std::int16_t heading = 0;
    gs::chara_motion(0, &speed, &heading);
    g_asked.shown = true;
    // First person aims down the view itself: no drop.
    g_asked.third_person = third_person;
    g_asked.speed = static_cast<float>(std::abs(speed)) / 4096.0f;
    g_asked.fired = g_asked.fired || fired;
}

void draw_crosshair_preview(float x, float y, float w, float h) {
    sh::overlay::Overlay& o = sh::overlay::window_overlay();
    const sh::overlay::Frame& f = o.frame();
    if (!f.valid() || w < 4.0f || h < 4.0f) return;
    // The darkness of a corridor above, the fog of the town below, a frame around both.
    const float half = std::round(h * 0.5f);
    o.list().set_scissor(sh::overlay::Space::Target, {x, y, w, h});
    o.rect(sh::overlay::Space::Target, {x, y, w, half}, {0.06f, 0.06f, 0.07f, 1.0f});
    o.rect(sh::overlay::Space::Target, {x, y + half, w, h - half}, {0.62f, 0.62f, 0.60f, 1.0f});
    // A dynamic crosshair opens and closes as if the player ran and stopped.
    CrosshairLook look = crosshair_look();
    float spread = 0.0f;
    if (look.dynamic) {
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        spread = static_cast<float>(0.5 - 0.5 * std::cos(t * 2.0)) * kCrosshairMaxSpread;
    }
    const float cx = x + w * 0.5f;
    draw_rects(o, crosshair_rects(look, cx, y + half * 0.5f, f.picture.h, spread));
    draw_rects(o, crosshair_rects(look, cx, y + half + (h - half) * 0.5f, f.picture.h, spread));
    o.list().clear_scissor();
    const sh::overlay::Color edge{0.45f, 0.45f, 0.45f, 1.0f};
    o.rect(sh::overlay::Space::Target, {x, y, w, 1.0f}, edge);
    o.rect(sh::overlay::Space::Target, {x, y + h - 1.0f, w, 1.0f}, edge);
    o.rect(sh::overlay::Space::Target, {x, y + 1.0f, 1.0f, h - 2.0f}, edge);
    o.rect(sh::overlay::Space::Target, {x + w - 1.0f, y + 1.0f, 1.0f, h - 2.0f}, edge);
}

}  // namespace sh::ui
