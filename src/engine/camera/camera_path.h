// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The path of a mod's camera (maps/<map>/mod_cameras.json, "kind": "path"; no zone of the game has one): a line
// through points the camera stands on, beside the character or a distance behind him along it. Whole numbers
// only (Q12 metres), so the camera is the same on every machine.
#pragma once

#include <cstdint>
#include <vector>

#include "engine/camera/camera_types.h"

namespace sh::camera {

// The line the camera goes by: the points themselves, or a curve through them (eight pieces a span).
std::vector<Vec3> path_line(const std::vector<Vec3>& points, bool smooth);

struct PathPlace {
    Vec3 at{};     // where the camera stands
    Vec3 ahead{};  // four metres further along the line (past its end: along its last piece)
};

// The camera's place for a character at x, z: the point of the line nearest to him on the ground plan, taken
// back along the line by `behind` (not past its start).
PathPlace path_place(const PathShot& path, std::int32_t x, std::int32_t z);

}  // namespace sh::camera
