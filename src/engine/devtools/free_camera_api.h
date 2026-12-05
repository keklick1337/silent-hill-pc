// SPDX-License-Identifier: GPL-3.0-or-later
//
// The free camera of the running game: the fly camera (fly_camera.h) on the session, switched by the console's
// `freecam`, the debug menu and the developer keys, and used by the map editor. Implemented by
// engine/app/devtools/free_camera_host.cpp.
#pragma once

#include <cstdint>

#include "engine/devtools/fly_camera.h"

namespace sh::devtools {

bool free_camera_on();
// Starts from the game's camera, or gives the view back to the game.
void set_free_camera(bool on);
// Whether the world's fog is drawn while the camera flies. Off at first: outdoors the fog wall stands a few metres
// from Harry, and a camera that leaves him would see nothing else. The choice is kept for the next flight.
bool free_camera_fog();
void set_free_camera_fog(bool shown);

// One frame: reads the keys, the mouse and the pad, and moves the camera.
void free_camera_fly();
// Hands the view to the game's view system.
void free_camera_apply();

// The editor's hold of the camera: put it at a Q12 point facing `yaw` (angle units), aim it (angle units with
// fractions), and read it back.
void free_camera_place(const std::int32_t* position, std::int32_t yaw);
void free_camera_aim(double yaw, double pitch);
void free_camera_angles(std::int32_t* yaw, std::int32_t* pitch);
void free_camera_exact_angles(double* yaw, double* pitch);
void free_camera_position(std::int32_t* out);

// The step of the speed ladder, 0 slowest (the console's `freecam speed`).
void set_free_camera_speed(int level);

// The camera itself, for its panel.
const FlyCamera& free_camera();

}  // namespace sh::devtools
