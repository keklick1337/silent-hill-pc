// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/devtools/fly_camera.h"

#include <algorithm>
#include <cmath>

namespace sh::devtools {

namespace {

constexpr double kUnitsPerMetre = 4096.0;
constexpr double kUnitsPerDegree = 4096.0 / 360.0;
constexpr double kRadiansPerDegree = 3.14159265358979323846 / 180.0;

// Metres a second of each step of the ladder; the middle of it is a brisk walk through a room.
constexpr float kLadder[FlyCamera::kSpeedLevels] = {0.5f, 1.0f, 2.0f, 3.0f, 5.0f, 8.0f, 12.0f, 20.0f, 32.0f};
constexpr float kBoost = 3.0f;
constexpr float kPreciseSpeed = 0.2f;
constexpr float kPreciseTurn = 0.3f;
// Seconds to reach full speed from rest, and to stop from full speed: a steady rate, the same at any speed level.
constexpr double kRampUp = 0.35;
constexpr double kRampUpPrecise = 0.6;
constexpr double kRampDown = 0.2;
// The view in precise mode closes this share of the gap to the hand's aim every hundredth of a second.
constexpr double kGlidePerCentisecond = 0.09;
constexpr double kMouseDegrees = 0.15;   // a mouse count, at a sensitivity of 1
constexpr double kStickHeading = 140.0;  // degrees a second at full push
constexpr double kStickTilt = 100.0;
constexpr double kStickDeadZone = 0.12;
constexpr double kTiltLimit = 85.0;
constexpr double kLookAhead = 5.0;  // metres

double wrap_degrees(double d) {
    d = std::fmod(d, 360.0);
    return d < 0.0 ? d + 360.0 : d;
}

// The stick past its dead zone, eased so a small push turns slowly and a full one fast.
double stick_curve(double v) {
    const double past = std::max(0.0, std::abs(v) - kStickDeadZone) / (1.0 - kStickDeadZone);
    return std::copysign(past * past, v);
}

// The heading's shortest way from `from` to `to`, in degrees.
double heading_gap(double from, double to) {
    double gap = std::fmod(to - from, 360.0);
    if (gap > 180.0) gap -= 360.0;
    if (gap < -180.0) gap += 360.0;
    return gap;
}

}  // namespace

void FlyCamera::start(const std::array<std::int32_t, 3>& position, std::int32_t yaw) {
    for (int i = 0; i < 3; ++i) metres_[i] = position[i] / kUnitsPerMetre;
    velocity_ = {};
    heading_ = aim_heading_ = wrap_degrees((yaw & 0xFFF) / kUnitsPerDegree);
    tilt_ = aim_tilt_ = 0.0;
    precise_ = false;
    precise_hold_ = false;
    boost_ = false;
}

void FlyCamera::aim(double yaw_units, double pitch_units) {
    heading_ = aim_heading_ = wrap_degrees(yaw_units / kUnitsPerDegree);
    tilt_ = aim_tilt_ = std::clamp(pitch_units / kUnitsPerDegree, -kTiltLimit, kTiltLimit);
}

void FlyCamera::set_speed_level(int level) { level_ = std::clamp(level, 0, kSpeedLevels - 1); }

float FlyCamera::level_speed() const { return kLadder[level_]; }

float FlyCamera::moving_speed() const {
    return static_cast<float>(
        std::sqrt(velocity_[0] * velocity_[0] + velocity_[1] * velocity_[1] + velocity_[2] * velocity_[2]));
}

void FlyCamera::update(const FlyInput& in) {
    const double dt = std::clamp(static_cast<double>(in.seconds), 0.0, 0.1);
    if (in.panel_toggle) panel_hidden_ = !panel_hidden_;
    if (in.precise_toggle) precise_ = !precise_;
    precise_hold_ = in.precise_hold;
    boost_ = in.boost;
    set_speed_level(level_ + in.speed_steps);

    // Look: the hand moves the aim; outside precise mode the view is the aim.
    const double turn = precise() ? kPreciseTurn : 1.0;
    const double mouse = kMouseDegrees * in.mouse_scale * turn;
    aim_heading_ += in.mouse_x * mouse + stick_curve(in.stick_x) * kStickHeading * in.stick_scale * turn * dt;
    aim_tilt_ += (in.invert_mouse_y ? -1.0 : 1.0) * in.mouse_y * mouse +
                 (in.invert_stick_y ? -1.0 : 1.0) * stick_curve(in.stick_y) * kStickTilt * in.stick_scale * turn * dt;
    aim_heading_ = wrap_degrees(aim_heading_);
    aim_tilt_ = std::clamp(aim_tilt_, -kTiltLimit, kTiltLimit);
    if (precise()) {
        const double keep = std::pow(1.0 - kGlidePerCentisecond, dt * 100.0);
        heading_ = wrap_degrees(heading_ + heading_gap(heading_, aim_heading_) * (1.0 - keep));
        tilt_ += (aim_tilt_ - tilt_) * (1.0 - keep);
    } else {
        heading_ = aim_heading_;
        tilt_ = aim_tilt_;
    }

    // Travel: the wanted velocity from the view, then the velocity moves toward it at a bounded rate.
    const double h = heading_ * kRadiansPerDegree;
    const double t = tilt_ * kRadiansPerDegree;
    const double ahead[3] = {std::sin(h) * std::cos(t), std::sin(t), std::cos(h) * std::cos(t)};
    const double side[3] = {std::cos(h), 0.0, -std::sin(h)};
    double speed = kLadder[level_];
    if (boost_) speed *= kBoost;
    if (precise()) speed *= kPreciseSpeed;
    double wanted[3];
    for (int i = 0; i < 3; ++i) wanted[i] = (ahead[i] * in.forward + side[i] * in.right) * speed;
    wanted[1] -= in.up * speed;  // up is -Y

    const bool steering = in.forward != 0.0f || in.right != 0.0f || in.up != 0.0f;
    const double ramp = steering ? (precise() ? kRampUpPrecise : kRampUp) : kRampDown;
    // The rate follows the faster of where it is and where it goes, so leaving a boost for precise takes no longer
    // than a stop would.
    const double step = std::max(speed, static_cast<double>(moving_speed())) / ramp * dt;
    double gap[3], gap_length = 0.0;
    for (int i = 0; i < 3; ++i) {
        gap[i] = wanted[i] - velocity_[i];
        gap_length += gap[i] * gap[i];
    }
    gap_length = std::sqrt(gap_length);
    const double share = gap_length > step ? step / gap_length : 1.0;
    for (int i = 0; i < 3; ++i) {
        velocity_[i] += gap[i] * share;
        metres_[i] += velocity_[i] * dt;
    }
}

std::array<std::int32_t, 3> FlyCamera::position() const {
    std::array<std::int32_t, 3> out{};
    for (int i = 0; i < 3; ++i) out[i] = static_cast<std::int32_t>(std::floor(metres_[i] * kUnitsPerMetre));
    return out;
}

std::array<double, 3> FlyCamera::exact_position() const {
    return {metres_[0] * kUnitsPerMetre, metres_[1] * kUnitsPerMetre, metres_[2] * kUnitsPerMetre};
}

std::int32_t FlyCamera::yaw() const { return static_cast<std::int32_t>(heading_ * kUnitsPerDegree) & 0xFFF; }

std::int32_t FlyCamera::pitch() const { return static_cast<std::int32_t>(tilt_ * kUnitsPerDegree); }

double FlyCamera::exact_yaw() const { return heading_ * kUnitsPerDegree; }

double FlyCamera::exact_pitch() const { return tilt_ * kUnitsPerDegree; }

std::array<std::int32_t, 3> FlyCamera::look_at() const {
    const double h = heading_ * kRadiansPerDegree;
    const double t = tilt_ * kRadiansPerDegree;
    const std::array<double, 3> at = {metres_[0] + std::sin(h) * std::cos(t) * kLookAhead,
                                      metres_[1] + std::sin(t) * kLookAhead,
                                      metres_[2] + std::cos(h) * std::cos(t) * kLookAhead};
    std::array<std::int32_t, 3> out{};
    for (int i = 0; i < 3; ++i) out[i] = static_cast<std::int32_t>(std::floor(at[i] * kUnitsPerMetre));
    return out;
}

}  // namespace sh::devtools
