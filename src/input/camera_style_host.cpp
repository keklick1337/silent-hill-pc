// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "input/camera_style.h"

#include "engine/config/pc_config.h"
#include "engine/coop/comms_link.h"
#include "engine/debug/console_host.h"
#include "engine/devtools/tool_mode.h"
#include "engine/game_state/game_state.h"
#include "engine/log/sh_log.h"
#include "engine/platform/host_state.h"
#include "engine/platform/window.h"
#include "input/mouse_pointer.h"
#include "input/pad.h"
#include "engine/app/control_scheme.h"
#include "platform/sh_platform.h"
#include "ui/menu/pc_debug_menu.h"

#include <SDL3/SDL.h>

#include <span>


// An alternate camera, not the game's, frames the picture (read all over the engine); the free camera flies.
extern int g_thirdPersonCameraOn;
extern int g_freeCameraOn;

namespace sh::input {
namespace {

namespace gs = sh::game_state;

std::span<const bool> keyboard() {
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    if (sh::input::keyboard_taken()) return {};
    return keys != nullptr ? std::span<const bool>(keys, static_cast<std::size_t>(count)) : std::span<const bool>();
}

bool key_down(std::span<const bool> keys, int scancode) {
    return scancode != SDL_SCANCODE_UNKNOWN && static_cast<std::size_t>(scancode) < keys.size() && keys[scancode];
}

int pad_bind(const char* name) {
    return name[0] != '\0' ? lookup_controller_bind(name, SDL_GAMEPAD_BUTTON_INVALID) : SDL_GAMEPAD_BUTTON_INVALID;
}

bool free_movement() {
    return gs::game_state() == gs::GameState::InGame && gs::sys_state() == gs::SysState::Gameplay &&
           ShConsole_IsOpen() == 0 && g_PcDebugMenuActive == 0 && !sh::coop::comms().holds_screen;
}

}  // namespace

void CameraStyles::adopt(CameraStyle style) {
    style_ = style;
    g_thirdPersonCameraOn = is_alternate_camera(style) ? 1 : 0;
    // The binds follow the camera; the input layer has them from the next frame.
    sh::app::apply_camera_control_scheme();
}

void CameraStyles::init() {
    adopt(camera_style_from(sh::config::settings().controlStyle));
    sh::config::save_value("control_styles", camera_style_list().c_str());
    SH_LOG_DEBUG(INPUT, "camera %s of %d", camera_style_id(style_), kCameraStyles);
}

void CameraStyles::set(CameraStyle style) {
    const bool was_alternate = g_thirdPersonCameraOn != 0;
    adopt(camera_style_from(static_cast<int>(style)));
    // Coming from the original camera the alternate one starts behind the player; between two alternate cameras
    // the view carries over.
    if (!was_alternate && is_alternate_camera(style_)) {
        camera_reset_ = true;
    }
    sh::config::save_value("control_style", camera_style_id(style_));
}

bool CameraStyles::take_camera_reset() {
    const bool wanted = camera_reset_;
    camera_reset_ = false;
    return wanted;
}

void CameraStyles::reapply_binds() {
    if (menu_binds_) {
        sh::app::apply_classic_control_scheme();
    } else {
        sh::app::apply_camera_control_scheme();
    }
}

void CameraStyles::frame_update() {
    if (resolved_at_ != g_bindsGeneration) {
        resolved_at_ = g_bindsGeneration;
        const ControlScheme* schemes[2] = {&sh::config::settings().classic, &sh::config::settings().altcam};
        for (int i = 0; i < 2; ++i) {
            change_key_[i] = SDL_GetScancodeFromName(schemes[i]->keyChangeCam);
            change_pad_[i] = pad_bind(schemes[i]->padChangeCam);
        }
        swap_mouse_ = mouse_button_of_bind(sh::config::settings().keySwapShoulder);
        swap_key_ =
            swap_mouse_ == 0 ? SDL_GetScancodeFromName(sh::config::settings().keySwapShoulder) : SDL_SCANCODE_UNKNOWN;
        swap_pad_ = pad_bind(sh::config::settings().padSwapShoulder);
    }

    const bool playing = free_movement();
    const auto keys = keyboard();

    // Change Camera. The controller's bind is read from the controller itself, not from the pad buttons the
    // keyboard also presses: a key bound to the same pad button must not switch the camera.
    {
        const int binds = g_thirdPersonCameraOn != 0 ? 1 : 0;
        const bool key = key_down(keys, change_key_[binds]);
        const bool pad = controller_bind_held(change_pad_[binds]);
        if (playing && ((key && !change_key_was_down_) || (pad && !change_pad_was_down_))) {
            const CameraStyle next = next_camera_style(style_, 1);
            set(next);
            SH_ECHO("Camera: %s", camera_style_id(next));
        }
        change_key_was_down_ = key;
        change_pad_was_down_ = pad;
    }

    // A new game and a loaded one begin with the view at the player, looking where he looks.
    if (gs::game_state() == gs::GameState::MainMenu || gs::game_state() == gs::GameState::MainLoadScreen) {
        camera_reset_ = true;
    }

    // Menus, the pause and the inventory are driven with the original camera's binds: an alternate camera's set
    // (mouse look, other confirm and cancel) is for moving about. Reading a message about something in the world
    // is not a menu - the world only stands still - so the player's own confirm and cancel dismiss it.
    {
        const bool reading = gs::sys_state() == gs::SysState::ReadMessage;
        const bool menu_binds = !playing && !reading && g_thirdPersonCameraOn != 0;
        if (menu_binds != menu_binds_) {
            menu_binds_ = menu_binds;
            reapply_binds();
        }
    }

    // Swap Shoulder: third person rests over a shoulder (tps_rest_x).
    {
        bool held = false;
        if (swap_mouse_ != 0) {
            held = (SDL_GetMouseState(nullptr, nullptr) & mouse_button_bit(swap_mouse_)) != 0;
        } else {
            held = key_down(keys, swap_key_);
        }
        held = held || controller_bind_held(swap_pad_);
        const bool sided = style_ == CameraStyle::ThirdPerson;
        if (playing && held && !swap_was_down_ && sided) {
            shoulder_side_ = -shoulder_side_;
            SH_LOG_DEBUG(INPUT, "camera over the %s shoulder", shoulder_side_ > 0 ? "right" : "left");
        }
        swap_was_down_ = held;
    }

    // The mouse is captured only while the player moves about with an alternate camera or the free camera flies.
    // Menus, the pause and the console get the pointer, and so does a puzzle with a free cursor whatever the
    // camera: there the mouse moves the puzzle's cursor.
    bool capture = (g_thirdPersonCameraOn != 0 || g_freeCameraOn != 0) && playing && !mouse_pointer().puzzle_active();
    // The editor keeps the pointer for its own windows and captures it only while its look button is held.
    if (sh::devtools::tool_mode().active) {
        capture = sh::devtools::tool_mode().mouse_look;
    }
    if (g_window != nullptr && SDL_GetWindowRelativeMouseMode(g_window) != capture) {
        // What the mouse travelled before the switch must not turn the camera on its first frame. A video driver
        // that cannot capture (a run without a window) refuses every frame, and must not swallow the motion.
        if (SDL_SetWindowRelativeMouseMode(g_window, capture)) {
            Sh_RelativeMouseState(nullptr, nullptr);
        }
        // A released pointer is confined to the window again if the window confines it.
        sh::platform::update_mouse_confinement();
    }
}

CameraStyles& camera_styles() {
    static CameraStyles styles;
    return styles;
}

}  // namespace sh::input
