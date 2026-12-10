// SPDX-License-Identifier: GPL-3.0-or-later
//
// A partner as this game draws him: the states his game sent (position, facing, the local rotation and offset of
// each bone), kept for a short while and blended at a moment a little in the past, so a late or lost state does not
// make him jump. Only the picture uses it; nothing of the simulation reads these numbers.
//
// A bone's rotation travels as a quaternion with Q14 components (16384 = 1), made from the game's Q12 matrix.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <string>

namespace sh::coop {

inline constexpr int kBodyBones = 18;

struct BoneState {
    std::array<std::int16_t, 4> rotation{0, 0, 0, 16384};  // x, y, z, w
    std::array<std::int16_t, 3> offset{};
};

struct BodyState {
    std::uint64_t at_ms = 0;  // when it arrived
    std::string map;
    std::int32_t x = 0, y = 0, z = 0;
    std::int16_t yaw = 0;
    std::int32_t health = 0;
    std::uint16_t flags = 0;
    int bone_count = 0;
    std::array<BoneState, kBodyBones> bones{};
};

std::array<std::int16_t, 4> quaternion_of(const std::int16_t m[3][3]);
void matrix_of(const std::array<std::int16_t, 4>& q, std::int16_t m[3][3]);

class RemoteBody {
public:
    void push(const BodyState& state);
    void clear() { states_.clear(); }
    bool known() const { return !states_.empty(); }
    const BodyState& newest() const { return states_.back(); }
    // The first state that arrived after `ms`, if one is still kept; null otherwise.
    const BodyState* first_after(std::uint64_t ms) const;
    // The body as it was `delay_ms` before `now_ms`, between the two states around that moment (the newest when the
    // moment is past it, the oldest before it). False when no state arrived yet.
    bool sample(std::uint64_t now_ms, int delay_ms, BodyState& out) const;

private:
    std::deque<BodyState> states_;
};

}  // namespace sh::coop
