// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// What the Mesh and the Textures panels (map_editor_mesh_panel.cpp) take from the mesh editing
// (map_editor_mesh.cpp).

#pragma once

#include <array>
#include <set>
#include <string>

#include "features/tools/map_editor_internal.h"

namespace sh::tools::mapedit {

// Where the open mesh stands. False without one.
bool mesh_placed();
me::Vec3 mesh_to_world(const me::Vec3& local);
me::Vec3 mesh_to_local(const me::Vec3& world);
// Points of the open mesh sized along the world's axes about a point of the world.
void mesh_scale_world(mesh::Mesh& m, const std::set<int>& points, const me::Vec3& factor, const me::Vec3& about);
// The points of whatever is selected in it: points, edges or faces.
std::set<int> mesh_selected_points(const mesh::Mesh& m);
// A new mesh with one upright-seen quad of the size of the new shapes, open for editing. Its key.
Result<std::string> new_mesh_with_quad(const me::Vec3& at, const std::string& name);
// "cybil/door.glb" -> "door".
std::string mesh_file_stem(const std::string& file);

// While it is set, the next click of the world names the mesh the selected faces go into.
bool& merge_click_waits();
void merge_selected_faces_into(const std::string& target);

// The box and the plane the open mesh is cropped by; the box is drawn in the view while `show`.
struct MeshCrop {
    me::Vec3 lo{-1, -1, -1}, hi{1, 1, 1};
    bool show = false;
    bool far_side = false;
    int axis = 0;
    std::string of;  // the edited model the box was fitted to
};
MeshCrop& mesh_crop();
void fit_mesh_crop();

void list_picture_files();
void take_picture(const std::string& path, int palette);
// The Textures panel is drawn this frame: opening a mesh then does not bring the Mesh panel in front of it.
void texture_panel_drawn();

}  // namespace sh::tools::mapedit
