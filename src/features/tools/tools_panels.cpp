// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The editor's built-in panels, registered through tools.h like any later tool:
// the viewer options, the navigation (maps, warps, positions) and the coordinates of the picked world point with
// the Lua and JSON forms to copy. Also the overlays they own: the cell bounds and the player marker.

#include "features/tools/editor_style.h"
#include "features/tools/tools.h"
#include "features/tools/flow.h"
#include "features/tools/tools_internal.h"

#include <imgui.h>

#include <cmath>
#include <numbers>
#include <cstdio>
#include <cstring>
#include <string>

#include "engine/devtools/position_snippets.h"
#include "engine/game_state/game_state.h"
#include "render/scene/scene.h"

namespace sh::tools {

namespace {

namespace gs = sh::game_state;
namespace dt = sh::devtools;

constexpr double kCellMetres = 40.0;

Vec3 player_position() {
    const sh::entities::Vec3 p = gs::chara_position(0);
    return {metres(p.x), metres(p.y), metres(p.z)};
}

// --- viewer ---

void draw_viewer() {
    ViewerSettings& v = viewer();
    if (style::section("Fog and light")) {
        style::check_row("Fog off", &v.fog_off, "The whole room or map is visible.");
        style::check_row("Full bright", &v.full_bright, "Everything lit flatly.");
        style::row(v.full_bright ? "Light level" : "Map light");
        ImGui::SliderFloat("##light", &v.light_scale, 0.0f, 3.0f, "%.2f");
        style::check_row("Flashlight off", &v.flashlight_off);
        style::row("Brightness");
        ImGui::SliderFloat("##brightness", &v.brightness, 0.25f, 3.0f, "%.2f");
        style::row("Contrast");
        ImGui::SliderFloat("##contrast", &v.contrast, 0.25f, 2.0f, "%.2f");
    }
    if (style::section("Debug views")) {
        style::check_row("Wireframe", &v.wireframe);
        style::check_row("Collision", &v.collision_view, "The game's floors and walls (collvis).");
        bool cells = overlay_enabled("tools.cell_bounds");
        if (style::check_row("Cell bounds", &cells, "The 40 m grid the map is built of."))
            set_overlay_enabled("tools.cell_bounds", cells);
        bool marker = overlay_enabled("tools.player_marker");
        if (style::check_row("Player marker", &marker)) set_overlay_enabled("tools.player_marker", marker);
    }
    if (style::flow("Reset", {.icon = Icon::Reset}, true)) v = ViewerSettings{};
    if (style::flow("Save the settings", {.icon = Icon::Save})) save_viewer_settings();
    style::note("Applied only in the editor; leaving restores the game's look.");
}

// --- navigation ---

char s_map_filter[64] = "";
int s_map_chosen = -1;
float s_teleport[3] = {0.f, 0.f, 0.f};

void draw_navigation() {
    const int map = gs::current_map();
    const char* name = gs::map_name(map);
    const char* desc = gs::map_description(map);
    style::value_row("Map", name ? name : "?");
    style::value_row("Room", std::to_string(gs::save_room()));
    if (desc) style::note("%s", desc);

    const Vec3 p = player_position();
    const sh::entities::Vec3 pq = gs::chara_position(0);
    const double yaw = gs::chara_rotation(0).y * 360.0 / 4096.0;
    const Vec3 c = camera_position();
    double cy = 0, cp = 0;
    camera_angles(&cy, &cp);
    const auto numbers = [](const char* label, const char* fmt, auto... n) {
        char text[96];
        std::snprintf(text, sizeof(text), fmt, n...);
        style::path_row(label, text);
    };
    if (style::section("Player")) {
        numbers("Metres", "%.2f  %.2f  %.2f", p.x, p.y, p.z);
        numbers("Q12", "%d %d %d", pq.x, pq.y, pq.z);
        numbers("Facing", "%.1f\xC2\xB0", yaw);
        numbers("Cell", "%d, %d", static_cast<int>(std::floor(p.x / kCellMetres)),
                static_cast<int>(std::floor(p.z / kCellMetres)));
        if (style::button("Player to the camera", {.width = -1.0f})) {
            const std::int32_t x = q12(c.x), z = q12(c.z);
            defer([x, z] { gs::place_player(x, z, nullptr); });
        }
    }
    if (style::section("Camera")) {
        numbers("Metres", "%.2f  %.2f  %.2f", c.x, c.y, c.z);
        numbers("Turn, tilt", "%.1f\xC2\xB0, %.1f\xC2\xB0", cy, cp);
        if (style::button("Camera to the player", {.width = -1.0f}))
            place_camera({p.x - 2.0 * std::sin(yaw * std::numbers::pi / 180.0), p.y - 1.7,
                          p.z - 2.0 * std::cos(yaw * std::numbers::pi / 180.0)},
                         yaw);
    }
    if (style::section("Go to a place")) {
        double at[3] = {s_teleport[0], s_teleport[1], s_teleport[2]};
        if (style::vector_row("Place", at, 3, 0.05f, "%.3f", false, 0, "Metres; Y grows downward."))
            for (int i = 0; i < 3; ++i) s_teleport[i] = static_cast<float>(at[i]);
        const float each = style::share(2);
        if (style::button("Camera", {.icon = Icon::Camera, .width = each}))
            place_camera({s_teleport[0], s_teleport[1], s_teleport[2]}, cy);
        ImGui::SameLine();
        if (style::button("Player", {.icon = Icon::WalkHere, .width = each})) {
            const std::int32_t x = q12(s_teleport[0]), y = q12(s_teleport[1]), z = q12(s_teleport[2]);
            defer([x, y, z] { gs::place_player(x, z, &y); });
        }
    }

    if (!style::section("Maps", true, Icon::Nothing, Icon::Help,
                        "Double click: a new game on that map; the editor opens again there."))
        return;
    (void)style::search("##filter", "Search by name or description", s_map_filter, sizeof(s_map_filter));
    if (ImGui::BeginChild("maps", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 10), ImGuiChildFlags_Borders)) {
        for (int i = 0; i < gs::map_count(); ++i) {
            const char* n = gs::map_name(i);
            if (n == nullptr) continue;
            const char* d = gs::map_description(i);
            if (s_map_filter[0] != '\0' && std::strstr(n, s_map_filter) == nullptr &&
                (d == nullptr || std::strstr(d, s_map_filter) == nullptr))
                continue;
            ImGui::PushID(i);
            const std::string text = std::string(n) + (d != nullptr ? std::string("   ") + d : std::string());
            if (ImGui::Selectable(text.c_str(), i == map, ImGuiSelectableFlags_AllowDoubleClick) &&
                ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                s_map_chosen = -1, warp_to_map(n);
            else if (ImGui::IsItemClicked())
                s_map_chosen = i;
            if (i == s_map_chosen) ImGui::SetItemDefaultFocus();
            if (d != nullptr) style::item_tip((text + (i == map ? "\nThe map that is open." : "")).c_str());
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    const char* const chosen = s_map_chosen >= 0 ? gs::map_name(s_map_chosen) : nullptr;
    if (style::button(chosen != nullptr ? (std::string("Open ") + chosen + "###warp").c_str() : "Open the map###warp",
                      {.tip = "A new game on that map; the editor opens again there.",
                       .blocked = chosen == nullptr ? "Choose a map of the list first." : nullptr,
                       .width = -1.0f}))
        warp_to_map(chosen);
}

// --- coordinates ---

void draw_coordinates() {
    const Pick& pick = last_pick();
    if (!pick.hit) {
        style::empty_state(
            "No point yet. Click the world, outside the panels: the point on the drawn geometry is shown "
            "here.");
        return;
    }
    const dt::Q12Point q = dt::q12_from_geometry(pick.point.x * 256.0, pick.point.y * 256.0, pick.point.z * 256.0);
    {
        const style::Font mono(style::Face::Mono);
        char text[96];
        style::value_row("Metres", dt::metres_text(q.x) + "  " + dt::metres_text(q.y) + "  " + dt::metres_text(q.z));
        style::value_row("Q12", std::to_string(q.x) + "  " + std::to_string(q.y) + "  " + std::to_string(q.z));
        std::snprintf(text, sizeof(text), "%.2f %.2f %.2f", pick.normal.x, pick.normal.y, pick.normal.z);
        style::value_row("Normal", text, "Which way the surface faces.");
        std::snprintf(text, sizeof(text), "%d, %d", static_cast<int>(std::floor(pick.point.x / kCellMetres)),
                      static_cast<int>(std::floor(pick.point.z / kCellMetres)));
        style::value_row("Cell", text);
    }
    if (style::flow("Player here", {.icon = Icon::WalkHere}, true)) {
        const std::int32_t x = q.x, y = q.y, z = q.z;
        defer([x, y, z] { gs::place_player(x, z, &y); });
    }
    if (style::flow("Camera here", {.icon = Icon::Camera})) {
        double yaw = 0;
        camera_angles(&yaw, nullptr);
        place_camera({pick.point.x, pick.point.y - 1.7, pick.point.z}, yaw);
    }
    if (!style::section("Copy as")) return;
    const std::int32_t yaw = gs::chara_rotation(0).y;
    int i = 0;
    for (const dt::Snippet& s : dt::position_snippets(q, yaw)) {
        char id[16];
        std::snprintf(id, sizeof(id), "s%d", i++);
        ImGui::PushID(id);
        if (style::icon_button("##copy", Icon::Copy, false, "Copy")) copy_to_clipboard(s.text);
        ImGui::PopID();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextWrapped("%s", s.label.c_str());
        const style::Font mono(style::Face::Mono);
        style::note("%s", s.text.c_str());
    }
}

// --- overlays ---

void draw_cell_bounds(Draw3D& d) {
    const double y = player_position().y;
    const Color line{0.3f, 0.8f, 1.0f, 0.9f};
    for (const scene::CellRef& c : scene::placed_cells()) {
        const double x0 = c.cell_x * kCellMetres, z0 = c.cell_z * kCellMetres;
        const double x1 = x0 + kCellMetres, z1 = z0 + kCellMetres;
        d.line({x0, y, z0}, {x1, y, z0}, line);
        d.line({x1, y, z0}, {x1, y, z1}, line);
        d.line({x1, y, z1}, {x0, y, z1}, line);
        d.line({x0, y, z1}, {x0, y, z0}, line);
        char text[64];
        std::snprintf(text, sizeof(text), "%s (%d, %d)", c.stem.c_str(), c.cell_x, c.cell_z);
        d.label({x0 + kCellMetres * 0.5, y, z0 + kCellMetres * 0.5}, text, line);
    }
}

void draw_player_marker(Draw3D& d) {
    const Vec3 p = player_position();
    const Color c{0.2f, 1.0f, 0.3f, 1.0f};
    d.circle_xz(p, 0.4, c, 24, 2.0f);
    d.line(p, {p.x, p.y - 1.8, p.z}, c, 2.0f);
    d.label({p.x, p.y - 1.9, p.z}, "player", c);
}

}  // namespace

void register_builtin_panels() {
    register_panel({"tools.viewer", "Viewer", "View", &draw_viewer, true});
    register_panel({"tools.navigation", "Navigation", "World", &draw_navigation, true});
    register_panel({"tools.coordinates", "Coordinates", "World", &draw_coordinates, true});
    register_overlay({"tools.cell_bounds", "Cell bounds (40 m grid)", &draw_cell_bounds, false});
    register_overlay({"tools.player_marker", "Player marker", &draw_player_marker, true});
}

}  // namespace sh::tools
