// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
#pragma once

// A camera of the game's own rules that the running game does not own: a second CameraRig fed a subject of the
// caller's (a place and a heading) instead of the player, stepped by the caller's clock. The modding tools show
// what the game's camera would show for a character standing somewhere, without a game frame. It reads the map as
// the game's camera does (the zones in force, the ground, the walls, the map rules) and writes nothing the game
// reads: not the game's rig, not the view system, not the projection.

#include <cstdint>

#include "engine/camera/camera_rig.h"

namespace sh::camera {

struct PreviewSubject {
    Vec3 position{};              // Q12, his feet
    std::int16_t yaw = 0;         // the way he faces, angle units (4096 a turn)
    std::int32_t move_speed = 0;  // Q12 metres a second along `heading`
    std::int32_t heading = 0;
    std::int16_t turn_speed = 0;
};

class PreviewCamera {
public:
    // The camera behind him at once, as after a door or a map start; the zone there takes over on the next step.
    void place(const PreviewSubject& who);
    // One camera frame of `delta_time` (Q12 seconds).
    void step(const PreviewSubject& who, std::int32_t delta_time);

    const CameraState& state() const { return rig_.state(); }
    // The zone in force: an index of the map's list in force, negative for the engine's follow camera.
    RoadRef zone() const { return rig_.state().current_road.road; }

private:
    void start();

    CameraRig rig_;
    bool started_ = false;
    bool zone_projection_ = false;
};

}  // namespace sh::camera
