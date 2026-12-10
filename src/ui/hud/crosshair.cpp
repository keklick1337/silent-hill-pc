// SPDX-License-Identifier: GPL-3.0-or-later
// The crosshair on the running game (crosshair.h).
#include "ui/hud/crosshair.h"

#include "engine/config/pc_config.h"
#include "engine/coop/coop_link.h"
#include "engine/game_state/game_state.h"
#include "input/camera_style.h"
#include "input/touch/touch_controls.h"

namespace sh::ui {

namespace {

namespace gs = sh::game_state;

static_assert(CrosshairShape::kMaxQuads <= gs::kOverlayQuadsMax, "the overlay holds every shape");

// In third person a shot leaves Harry's hand, below the camera, and meets the middle of the view only at the
// distance the aim is traced to: nearer shots land on the mark, farther ones a little under it. The mark is drawn
// this many lines low to split that error. It is only where the mark is drawn; where a bullet goes does not change.
constexpr int kThirdPersonDrop = 4;

}  // namespace

void draw_crosshair() {
    int style = static_cast<int>(sh::input::camera_styles().style());
    bool aiming = gs::player_aiming();
    bool gun = gs::player_weapon_attack() >= gs::kFirstGunAttack;
    // A multiplayer player who is out sees the mark of the partner he watches, as that partner's screen shows it.
    if (const auto watched = sh::coop::link().watched_aim) (void)watched(&style, &aiming, &gun);
    const bool third_person = style == static_cast<int>(sh::input::CameraStyle::ThirdPerson);
    const bool first_person = style == static_cast<int>(sh::input::CameraStyle::FirstPerson);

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

    // First person aims down the view itself: no drop.
    // On a touch screen the mark grows with the on-screen controls (touch_scale).
    const float size =
        sh::config::settings().crosshairSize * (ShTouch_Active() != 0 ? sh::config::settings().touchScale : 1.0f);
    const CrosshairShape shape(sh::config::settings().crosshairStyle, size, third_person ? kThirdPersonDrop : 0);
    gs::OverlayQuad quads[CrosshairShape::kMaxQuads];
    for (int i = 0; i < shape.count(); i++) {
        for (int corner = 0; corner < 4; corner++) {
            quads[i].x[corner] = shape.quad(i).x[corner];
            quads[i].y[corner] = shape.quad(i).y[corner];
        }
    }
    gs::overlay_translucent_quads(quads, shape.count(), 255, 255, 255);
}

}  // namespace sh::ui
