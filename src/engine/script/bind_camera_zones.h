// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#pragma once

struct lua_State;

namespace sh::script {

class Host;

// Puts sh.camera.zone_add / zone_remove / zone_enable / zones into the sh table on top of the stack: the camera
// zones mods give the running map (engine/maps/map_runtime.h, maps/<map>/mod_cameras.json).
void install_camera_zone_family(lua_State* L, Host* host);

}  // namespace sh::script
