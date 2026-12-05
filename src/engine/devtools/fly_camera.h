// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The fly camera of the developer tools: a camera that leaves Harry and flies through the map, for screenshots,
// map work and finding where things are. It moves in metres a second picked from a ladder of speeds, speeds up and
// slows down at a steady rate (a pan starts and ends softly instead of jumping), and has a precise mode: a fifth of
// the speed, a third of the turn rate and a look that glides after the hand, for lining up a shot.
//
// Positions are the world's Q12 units (4096 a metre), angles the game's units (4096 a turn); +Y is down and a
// positive pitch looks down. The host turns the keys, the mouse and the pad into FlyInput and hands the view on.

#include <array>
#include <cstdint>

namespace sh::devtools {

struct FlyInput {
    float seconds = 0.0f;  // this frame's time step
    // Wanted travel, -1..1 each: along the view (pitch included), to the side, and straight up.
    float forward = 0.0f, right = 0.0f, up = 0.0f;
    // Mouse travel this frame in counts, and the right stick as -1..1 (the camera applies its dead zone).
    float mouse_x = 0.0f, mouse_y = 0.0f;
    float stick_x = 0.0f, stick_y = 0.0f;
    float mouse_scale = 1.0f, stick_scale = 1.0f;
    bool invert_mouse_y = false, invert_stick_y = false;
    bool boost = false;           // held
    bool precise_hold = false;    // held: precise while down
    bool precise_toggle = false;  // pressed this frame
    int speed_steps = 0;          // ladder steps this frame, + faster
    bool panel_toggle = false;    // pressed this frame
};

class FlyCamera {
public:
    static constexpr int kSpeedLevels = 9;

    // Starts at a point facing `yaw`, level and still, at the speed level it last had.
    void start(const std::array<std::int32_t, 3>& position, std::int32_t yaw);
    void update(const FlyInput& in);
    // Turns the view to a heading and pitch in angle units, fractions kept (the editor's placement).
    void aim(double yaw_units, double pitch_units);

    std::array<std::int32_t, 3> position() const;
    // The position with the fraction of a unit the whole-unit position drops (the renderer's unrounded camera).
    std::array<double, 3> exact_position() const;
    std::int32_t yaw() const;
    std::int32_t pitch() const;
    double exact_yaw() const;
    double exact_pitch() const;
    // A point five metres ahead along the view.
    std::array<std::int32_t, 3> look_at() const;

    int speed_level() const { return level_; }
    void set_speed_level(int level);
    // Metres a second of the speed level, and of the camera as it moves now.
    float level_speed() const;
    float moving_speed() const;
    bool precise() const { return precise_ || precise_hold_; }
    bool boosting() const { return boost_; }
    bool panel_hidden() const { return panel_hidden_; }
    void set_panel_hidden(bool hidden) { panel_hidden_ = hidden; }

private:
    std::array<double, 3> metres_{};  // +Y down, as the world
    std::array<double, 3> velocity_{};
    double heading_ = 0.0;  // degrees, the view as drawn
    double tilt_ = 0.0;
    double aim_heading_ = 0.0;  // degrees, where the hand points (the view glides to it in precise mode)
    double aim_tilt_ = 0.0;
    int level_ = 5;
    bool precise_ = false;
    bool precise_hold_ = false;
    bool boost_ = false;
    bool panel_hidden_ = false;
};

}  // namespace sh::devtools
