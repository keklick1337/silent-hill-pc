// SPDX-License-Identifier: GPL-3.0-or-later
//
// The free camera on the session (engine/devtools/free_camera_api.h): the developer keys (input/dev_bindings.h),
// the mouse and the first pad become the fly camera's input, and its view goes to the game's view system.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>

#include "engine/app/game_view.h"
#include "engine/camera/precise_view.h"
#include "engine/camera/view_space.h"
#include "engine/config/pc_config.h"
#include "engine/devtools/free_camera_api.h"
#include "engine/devtools/tool_mode.h"
#include "engine/game_state/game_state.h"
#include "engine/game_state/session.h"
#include "engine/log/sh_log.h"
#include "engine/loop/frame_view.h"
#include "features/hud/text_panel.h"
#include "input/dev_bindings.h"
#include "input/pad.h"
#include "platform/sh_platform.h"

extern int g_freeCameraOn;
extern int g_freeCameraFogHidden;

namespace sh::devtools {

namespace {

using sh::input::DevAction;

// The pad bits as the session's pad words hold them (held, active high).
constexpr std::uint32_t kPadSelect = 0x0001, kPadL3 = 0x0002, kPadUp = 0x0010, kPadDown = 0x0040;
constexpr std::uint32_t kPadL2 = 0x0100, kPadR2 = 0x0200, kPadL1 = 0x0400, kPadR1 = 0x0800;

FlyCamera s_camera;
bool s_fog_shown = false;
std::uint64_t s_last_flight_ns = 0;
std::array<bool, sh::input::kDevActionCount> s_keys_before{};
std::uint32_t s_pad_before = 0;

// The editor holds the game, whose frame step is then 0: the camera flies on the wall clock instead.
float wall_clock_seconds() {
    const std::uint64_t now = SDL_GetTicksNS();
    const std::uint64_t last = s_last_flight_ns;
    s_last_flight_ns = now;
    if (last == 0 || now <= last) return 0.0f;
    return static_cast<float>(std::min(static_cast<double>(now - last) / 1e9, 0.1));
}

bool held(DevAction action) { return sh::input::dev_bindings().held(action); }

// A developer key's press this frame (the key was up the frame before).
bool pressed(DevAction action) {
    const auto i = static_cast<std::size_t>(action);
    const bool down = held(action);
    const bool press = down && !s_keys_before[i];
    s_keys_before[i] = down;
    return press;
}

float axis(DevAction plus, DevAction minus) {
    return static_cast<float>(static_cast<int>(held(plus)) - static_cast<int>(held(minus)));
}

float stick(std::uint8_t raw) { return (static_cast<float>(raw) - 128.0f) / 127.0f; }

FlyInput read_input() {
    FlyInput in;
    in.seconds = static_cast<float>(sh::loop::frame_delta()) / 4096.0f;
    const float wall = wall_clock_seconds();
    const ToolMode& tool = tool_mode();
    if (tool.active) in.seconds = wall;

    const bool keyboard = !(tool.active && tool.keyboard_captured);
    if (keyboard) {
        in.forward = axis(DevAction::FreeCameraForward, DevAction::FreeCameraBack);
        in.right = axis(DevAction::FreeCameraRight, DevAction::FreeCameraLeft);
        in.up = axis(DevAction::FreeCameraUp, DevAction::FreeCameraDown);
        in.boost = held(DevAction::FreeCameraBoost);
        in.precise_toggle = pressed(DevAction::FreeCameraPrecise);
        in.speed_steps =
            (pressed(DevAction::FreeCameraFaster) ? 1 : 0) - (pressed(DevAction::FreeCameraSlower) ? 1 : 0);
        in.panel_toggle = pressed(DevAction::FreeCameraPanel) && !tool.active;
        if (pressed(DevAction::FreeCameraFog)) set_free_camera_fog(!s_fog_shown);
    } else {
        s_keys_before = {};
    }

    int wheel = sh::input::wheel().notches;
    sh::input::wheel().notches = 0;
    if (tool.active && tool.wheel_captured) wheel = 0;
    in.speed_steps += wheel;

    int dx = 0, dy = 0;
    Sh_RelativeMouseState(&dx, &dy);
    if (!tool.active || tool.mouse_look) {
        in.mouse_x = static_cast<float>(dx);
        in.mouse_y = static_cast<float>(dy);
    }
    in.mouse_scale = sh::config::settings().mouseSensitivity;
    in.invert_mouse_y = sh::config::settings().invertMouseY != 0;

    const sh::game::PadState& pad = sh::game::session().game.pads[0];
    const std::uint32_t now = pad.held;
    const std::uint32_t press = now & ~s_pad_before;
    s_pad_before = now;
    // The left stick's own dead zone; the right one gets the camera's curve.
    const auto settled = [](float v) { return std::abs(v) < 0.15f ? 0.0f : v; };
    in.forward -= settled(stick(pad.raw.left_y));
    in.right += settled(stick(pad.raw.left_x));
    in.forward = std::clamp(in.forward, -1.0f, 1.0f);
    in.right = std::clamp(in.right, -1.0f, 1.0f);
    in.up = std::clamp(in.up + ((now & kPadR1) ? 1.0f : 0.0f) - ((now & kPadL1) ? 1.0f : 0.0f), -1.0f, 1.0f);
    in.stick_x = stick(pad.raw.right_x);
    in.stick_y = stick(pad.raw.right_y);
    in.stick_scale = sh::config::settings().controllerSensitivity;
    in.invert_stick_y = sh::config::settings().invertControllerY != 0;
    in.boost = in.boost || (now & kPadR2) != 0;
    in.precise_hold = (now & kPadL2) != 0;
    in.precise_toggle = in.precise_toggle || (press & kPadL3) != 0;
    in.speed_steps += ((press & kPadUp) ? 1 : 0) - ((press & kPadDown) ? 1 : 0);
    in.panel_toggle = in.panel_toggle || ((press & kPadSelect) != 0 && !tool.active);
    return in;
}

}  // namespace

bool free_camera_on() { return g_freeCameraOn != 0; }

void set_free_camera(bool on) {
    if (on == free_camera_on()) return;
    g_freeCameraOn = on ? 1 : 0;
    if (on) {
        std::int32_t pos[3];
        sh::game_state::camera_position(pos);
        s_camera.start({pos[0], pos[1], pos[2]}, sh::game::session().system.camera_angle_y);
        sh::input::wheel().notches = 0;
        // The keys held as the camera starts (the one that started it) do not act until they are let go.
        for (int i = 0; i < sh::input::kDevActionCount; ++i) {
            s_keys_before[static_cast<std::size_t>(i)] = held(static_cast<DevAction>(i));
        }
        s_pad_before = sh::game::session().game.pads[0].held;
        sh::hud::load_shared_font();
        Sh_RelativeMouseState(nullptr, nullptr);  // the travel from before the capture is not a look
        g_freeCameraFogHidden = s_fog_shown ? 0 : 1;
        const std::array<std::int32_t, 3> at = s_camera.position();
        SH_LOG_INFO(CONSOLE, "free camera takes off at %.2f %.2f %.2f m, %.1f m/s, fog %s", at[0] / 4096.0,
                    at[1] / 4096.0, at[2] / 4096.0, static_cast<double>(s_camera.level_speed()),
                    s_fog_shown ? "shown" : "hidden");
    } else {
        sh::camera::clear_free_camera_view();
        sh::app::view::player_show();
        SH_LOG_INFO(CONSOLE, "free camera lands; the view is the game's again");
    }
}

bool free_camera_fog() { return s_fog_shown; }

void set_free_camera_fog(bool shown) {
    s_fog_shown = shown;
    if (free_camera_on()) g_freeCameraFogHidden = shown ? 0 : 1;
    SH_LOG_INFO(CONSOLE, "free camera: fog %s", shown ? "shown" : "hidden");
}

void free_camera_apply() {
    const std::array<std::int32_t, 3> at = s_camera.look_at();
    const std::array<std::int32_t, 3> eye = s_camera.position();
    // The renderer's unrounded camera is told first: the view system publishes the frame's camera while it takes
    // the look-at, and must find this frame's eye, not the last one.
    const std::array<double, 3> exact = s_camera.exact_position();
    sh::camera::set_free_camera_view(sh::camera::look_at_matrix({eye[0], eye[1], eye[2]}, {at[0], at[1], at[2]}),
                                     s_camera.exact_yaw(), s_camera.exact_pitch(), exact.data());
    sh::app::view::view_look_at(eye.data(), at.data());
}

void free_camera_fly() {
    if (SDL_GetKeyboardState(nullptr) == nullptr) return;
    s_camera.update(read_input());
}

void free_camera_place(const std::int32_t* position, std::int32_t yaw) {
    const int level = s_camera.speed_level();
    s_camera.start({position[0], position[1], position[2]}, yaw);
    s_camera.set_speed_level(level);
}

void free_camera_aim(double yaw, double pitch) { s_camera.aim(yaw, pitch); }

void free_camera_angles(std::int32_t* yaw, std::int32_t* pitch) {
    *yaw = s_camera.yaw();
    *pitch = s_camera.pitch();
}

void free_camera_exact_angles(double* yaw, double* pitch) {
    *yaw = s_camera.exact_yaw();
    *pitch = s_camera.exact_pitch();
}

void free_camera_position(std::int32_t* out) {
    const std::array<std::int32_t, 3> at = s_camera.position();
    out[0] = at[0];
    out[1] = at[1];
    out[2] = at[2];
}

void set_free_camera_speed(int level) { s_camera.set_speed_level(level); }

const FlyCamera& free_camera() { return s_camera; }

}  // namespace sh::devtools
