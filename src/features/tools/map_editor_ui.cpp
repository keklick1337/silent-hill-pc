// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The Layers panel with what each colour over the picture means, the help, and the kinds of things a click takes
// (docs/modding/map-editor.md). The bars round the picture are in map_editor_bars.cpp.

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>
#include <string_view>

#include "engine/log/sh_log.h"
#include "features/tools/editor_style.h"
#include "features/tools/map_editor_internal.h"
#include "features/tools/flow.h"
#include "features/tools/tools_internal.h"

namespace sh::tools::mapedit {

namespace {

void legend_mark(const Color& c) {
    const float side = ImGui::GetFontSize() * 0.8f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(side, side));
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, at.y + side * 0.2f), ImVec2(at.x + side, at.y + side * 1.1f),
                                              ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, 1.0f)), 2.0f);
    ImGui::SameLine();
}

// A row of the layers: the eye that shows or hides it, the colour of its marks (if any) and its name. A click anywhere
// on the row switches it.
bool eye_row(const char* label, bool on, const Color* c, const char* what) {
    const float height = ImGui::GetFrameHeight(), side = std::round(ImGui::GetFontSize() * 1.15f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool pressed =
        ImGui::InvisibleButton(label, ImVec2(std::max(1.0f, ImGui::GetContentRegionAvail().x), height));
    const ImVec2 end = ImGui::GetItemRectMax();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) list->AddRectFilled(at, end, style::kHeader, ImGui::GetStyle().FrameRounding);
    draw_icon(list, ImVec2(at.x + style::px(3), at.y + std::floor((height - side) * 0.5f)), side,
              on ? Icon::View : Icon::Hidden, on ? style::kText : style::kDisabled);
    float x = at.x + style::px(9) + side;
    if (c != nullptr) {
        const float mark = std::round(ImGui::GetFontSize() * 0.7f), y = at.y + std::floor((height - mark) * 0.5f);
        list->AddRectFilled(ImVec2(x, y), ImVec2(x + mark, y + mark),
                            ImGui::ColorConvertFloat4ToU32(ImVec4(c->r, c->g, c->b, on ? 1.0f : 0.35f)), 2.0f);
        x += mark + style::px(7);
    }
    const std::string shown = style::shortened(label, end.x - x - style::px(4));
    list->AddText(ImVec2(x, at.y + std::floor((height - ImGui::GetFontSize()) * 0.5f)),
                  on ? style::kText : style::kDisabled, shown.c_str());
    if (hovered && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) style::tooltip(label, nullptr, what);
    return pressed;
}

void layer(const char* label, bool* on, const Color& c, const char* what) {
    if (eye_row(label, *on, &c, what)) *on = !*on;
}

void overlay_switch(const char* label, const char* id, const char* what, const Color* c = nullptr) {
    const bool on = overlay_enabled(id);
    if (eye_row(label, on, c, what)) set_overlay_enabled(id, !on);
}

}  // namespace

namespace {

struct PickKind {
    const char* id;
    const char* name;
    const char* hint;
};
// Every kind of thing a click of the editor can select. kPickCameraZones is the index of "camera_zones".
constexpr PickKind kPickKinds[] = {
    {"all", "All", "whatever is shown under the pointer, the nearest"},
    {"models", "Placed models", "the mod's placed models"},
    {"pieces", "Map pieces", "the game's own models of the map's cells (even with \"pieces can be selected\" off)"},
    {"floors", "Floors and ramps", "the mod's collision floors and ramps"},
    {"walls", "Walls", "the mod's collision walls"},
    {"foliage", "Foliage", "the mod's leaves"},
    {"camera_zones", "Camera zones", "the cameras of the mod and of the map: a click on a zone's ground takes it"},
    {"camera_paths", "Camera paths", "the mod's cameras of the kind path"},
    {"rooms", "Rooms", "the mod's rooms (a click on one's box) and the map's rooms (the selection rectangle)"},
    {"weather", "Weather zones", "the mod's weather zones: a click on one's box, or the selection rectangle"},
    {"events", "Events and doors", "the mod's events and the map's events and doors"},
    {"points", "Map points and spawns", "the map's points, arrivals and spawn points"},
    {"marks", "Script marks and pickups", "what the scripts put on the map: pickups, marks, characters"},
    {"triggers", "Collision triggers", "the map's collision triggers"},
    {"map_objects", "World objects of the map", "the map's own world objects"},
    {"hidden", "Hidden pieces", "the pieces of the map the mod hides (by the selection rectangle)"},
    {"player", "Player marker", "the Camera view's player"},
};
static_assert(std::string_view(kPickKinds[kPickCameraZones].id) == "camera_zones");
constexpr int kPickKindCount = static_cast<int>(std::size(kPickKinds));

}  // namespace

int pick_kind_count() { return kPickKindCount; }
const char* pick_kind_id(int kind) { return kPickKinds[std::clamp(kind, 0, kPickKindCount - 1)].id; }
const char* pick_kind_name(int kind) { return kPickKinds[std::clamp(kind, 0, kPickKindCount - 1)].name; }
const char* pick_kind_hint(int kind) { return kPickKinds[std::clamp(kind, 0, kPickKindCount - 1)].hint; }

int pick_kind_of_id(const std::string& id) {
    for (int i = 0; i < kPickKindCount; ++i)
        if (id == kPickKinds[i].id) return i;
    return 0;
}

int pick_kind_of_key(const std::string& key) {
    const auto kind = [](const char* id) { return pick_kind_of_id(id); };
    if (key.starts_with("model:")) return kind("models");
    if (key.starts_with("game:")) return kind("pieces");
    if (key.starts_with("floor:")) return kind("floors");
    if (key.starts_with("wall:")) return kind("walls");
    if (key.starts_with("foliage:")) return kind("foliage");
    if (key.starts_with("camera:")) {
        const me::Item* it = doc() != nullptr ? doc()->find(key) : nullptr;
        return kind(it != nullptr && it->detail == "path" ? "camera_paths" : "camera_zones");
    }
    if (key.starts_with("room:") || key.starts_with("map:room:")) return kind("rooms");
    if (key.starts_with("weather:")) return kind("weather");
    if (key.starts_with("event:") || key.starts_with("map:event:") || key.starts_with("map:door:"))
        return kind("events");
    if (key.starts_with("map:point:") || key.starts_with("map:spawn:")) return kind("points");
    if (key.starts_with("map:live:")) return kind("marks");
    if (key.starts_with("map:collision:")) return kind("triggers");
    if (key.starts_with("map:object:")) return kind("map_objects");
    if (key.starts_with("map:camera:")) return kind("camera_zones");
    if (key.starts_with("hidden:")) return kind("hidden");
    if (key.starts_with("player:")) return kind("player");
    return -1;
}

bool drag_axes(const char* label, double* values, int count, float speed, const char* format, bool plan,
               unsigned mixed) {
    const bool changed = style::axis_fields(label, values, count, speed, format, plan, mixed, ImGui::CalcItemWidth());
    if (const char* end = ImGui::FindRenderedTextEnd(label); end != label) {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::TextUnformatted(label, end);
    }
    return changed;
}

namespace {
int s_f2_frame = -10, s_f2_picture_frame = -10;
}  // namespace

void keep_f2_this_frame() { s_f2_frame = ImGui::GetFrameCount(); }

void keep_f2_for_picture() { s_f2_picture_frame = ImGui::GetFrameCount(); }

bool f2_kept_by_panel() { return s_f2_frame >= ImGui::GetFrameCount() - 1; }

bool f2_kept() { return std::max(s_f2_frame, s_f2_picture_frame) >= ImGui::GetFrameCount() - 1; }

bool pick_allows(const std::string& key) {
    if (item_locked(key)) return false;
    const int filter = state().pick_filter;
    return filter == 0 || pick_kind_of_key(key) == filter;
}

void set_pick_filter(int kind) {
    State& s = state();
    s.pick_filter = std::clamp(kind, 0, kPickKindCount - 1);
    s.status = s.pick_filter == 0
                   ? "clicks take everything shown again"
                   : std::string("clicks take ") + pick_kind_name(s.pick_filter) +
                         " only; Esc with nothing selected, or the filter set to All, takes everything again";
}

namespace {

void grid_rows() {
    Layers& l = state().layers;
    style::check_row(
        "Under the selection", &l.grid_follows,
        "The grid stands at the lowest point of what is selected, or at the last point clicked when nothing "
        "is. Off: at the height below, wherever the selection is.");
    if (style::number_row("Height", &l.grid_y, 0.01f, "%.4f m",
                          "Y of the grid's plane; up is negative (a floor 1.1 m up is -1.1)."))
        l.grid_follows = false;
    if (style::flow("At the clicked point", {.blocked = last_pick().hit ? nullptr : "Click a point first."}, true)) {
        l.grid_y = last_pick().point.y;
        l.grid_follows = false;
    }
    if (style::flow("At the selection's floor",
                    {.blocked = state().selection.empty() ? "Select something first." : nullptr})) {
        bool known = false;
        for (const std::string& key : state().selection) {
            const Box box = world_box(key);
            if (!box.known) continue;
            l.grid_y = known ? std::max(l.grid_y, box.hi[1]) : box.hi[1];
            known = true;
        }
        if (known) l.grid_follows = false;
    }
    style::row("Strong line every", "Every so many lines of the grid one is stronger.");
    ImGui::SliderInt("##major", &l.grid_major, 2, 16);
}

void drawing_rows() {
    Layers& l = state().layers;
    style::check_row(
        "Through walls", &l.through_walls,
        "Off: the grid, the collision, the rooms, the zones and the marks are hidden where a surface of the "
        "world stands before them, as in any 3D editor. On: everything is drawn over the picture.");
    style::check_row("Selected through", &l.xray, "What is selected is drawn faintly where something hides it.");
    style::check_row("Mesh through itself", &l.mesh_through,
                     "Off: the lines, points and faces of the mesh being edited that a surface hides are not drawn and "
                     "not picked. On: all of them, as an x-ray.");
    style::row(
        "Back faces",
        "Only here in the editor: polygons are drawn from behind too and can be clicked there. Nothing is saved. "
        "What the game shows is set per face: Two sides and One side of an open mesh.");
    ImGui::Combo("##back_faces", &l.back_faces, "Hidden\0Of the open mesh\0Of every model\0");
    style::row("Opacity", "How strongly the lines of the layers are drawn over the picture.");
    ImGui::SliderFloat("##opacity", &l.opacity, 0.1f, 1.0f, "%.2f");
    style::row(
        "Labels",
        "F6. The names drawn in the picture. A name is shown while its thing is large enough on the screen to read "
        "it by, never over another name (the nearer one stays), and always for what is selected.");
    ImGui::Combo("##labels", &label_settings().mode, "All near enough\0The selected only\0Off\0");
    style::row(
        "Labels up to",
        "Beyond this distance the name of a point (a pickup, a door, a mark) is not shown; a zone's name goes by "
        "its size on the screen instead.");
    ImGui::DragFloat("##range", &label_settings().range, 1.0f, 5.0f, 500.0f, "%.0f m");
    draw_pulse_options();
    style::row("Handles at",
               "Where the arrows, the rings and the size handle of a selection stand, and the point a turn or a sizing "
               "goes about. A model's origin can lie away from what it draws.");
    ImGui::Combo("##handles", &l.handles_at, "The middle of the box\0The model's origin\0The foot\0");
    style::check_row("3D cursor", &l.show_cursor,
                     "A point put on purpose (Shift and the right mouse button on a surface): Mirror can go about it. "
                     "Ordinary clicks and drags do not move it.");
    if (camview_shown())
        style::check_row("Player marker", &camview_marker(), "The pink box of the Camera view's player.");
}

}  // namespace

void draw_layers_panel() {
    State& s = state();
    Layers& l = s.layers;
    ViewerSettings& v = viewer();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, style::px(2)));
    if (style::section("The mod's things")) {
        if (eye_row(
                "Models", l.models, nullptr,
                "The placed models of the mod. Hidden, they are not drawn, clicked or snapped to, so the floors, "
                "walls, zones and cameras under them are worked on; the Scene list still selects them. What a layer "
                "hides is never caught by a click in the picture."))
            l.models = !l.models;
        layer(
            "Collision walls", &l.walls, kWallColor,
            "mod_collision.json walls: a line on the ground and a low band. Nobody walks through. The selected wall is "
            "drawn to its true top.");
        layer("Collision floors", &l.floors, kFloorColor,
              "mod_collision.json floors: where the player stands, and the foliage marks.");
        layer("Ceilings", &l.ceilings, kCeilingColor, "The ceiling height a floor's record gives.");
        layer("Rooms", &l.rooms, kRoomColor, "rooms.json: the rectangles the map screen and the events know as rooms.");
        layer(
            "Weather zones", &l.weather_zones, Color{0.6f, 0.85f, 1.0f, 0.9f},
            "weather_zones.json: where the mod keeps the snow and the rain out or lets them fall, with the openings.");
        layer("Camera zones", &l.cameras, kCameraColor,
              "mod_cameras.json: where a fixed camera takes over, and where it stands.");
        layer("Selection bounds", &l.bounds, kSelected, "The box of every selected model.");
        layer("Mesh lines", &l.mesh_wire, kMeshColor, "The edges of the mesh being edited.");
        layer("Grid", &l.grid, kGridColor,
              "G. The snapping step, fading with distance; every few lines a stronger one; the world's x axis red, z "
              "blue.");
    }
    if (style::section("What scripts react to")) {
        static constexpr struct {
            const char* label;
            const char* overlay;
            Color color;
            const char* tip;
        } kScript[] = {
            {"Doors and warps",
             "map.doors",
             {1.0f, 0.55f, 0.1f, 1.0f},
             "Door triggers, with a line to where one of this map leads."},
            {"Event triggers",
             "map.events",
             {1.0f, 0.9f, 0.3f, 1.0f},
             "The map's events with their shape and handler; the mod's own are marked [mod]."},
            {"Map points, arrivals",
             "map.points",
             {0.55f, 0.85f, 1.0f, 1.0f},
             "The map's points with the heading a door's arrival faces."},
            {"Spawn points", "map.spawns", {1.0f, 0.3f, 0.3f, 1.0f}, "Where the map's monsters and people start."},
            {"Script marks, pickups",
             "map.live",
             {0.85f, 0.4f, 1.0f, 1.0f},
             "Pickups a script placed, places it marked with sh.world.mark, live characters."},
            {"Cameras of the map",
             "map.cameras",
             {0.45f, 0.6f, 1.0f, 1.0f},
             "The game's own camera zones and fixed cameras, and the mod's as the game runs them."},
            {"Collision triggers",
             "map.collision",
             {0.7f, 0.7f, 0.7f, 1.0f},
             "The boxes that switch pieces of collision."},
            {"Rooms of the game",
             "map.rooms",
             {0.8f, 0.5f, 1.0f, 1.0f},
             "The game's rooms around the camera, with their numbers."},
            {"World objects", "map.objects", {0.3f, 1.0f, 0.8f, 1.0f}, "The map's own placed objects."},
        };
        for (const auto& row : kScript) overlay_switch(row.label, row.overlay, row.tip, &row.color);
        style::row("Within", "How far from the camera these marks are drawn.");
        ImGui::SliderFloat("##within", &l.marker_distance, 10.0f, 400.0f, "%.0f m");
    }
    if (style::section("Picture")) {
        if (eye_row("Fog", !v.fog_off, nullptr, "The fog of the map.")) v.fog_off = !v.fog_off;
        if (eye_row("Darkness", !v.full_bright, nullptr, "Off: everything is lit flatly."))
            v.full_bright = !v.full_bright;
        if (eye_row("Flashlight", !v.flashlight_off, nullptr, "The light the player carries."))
            v.flashlight_off = !v.flashlight_off;
        if (eye_row(
                "Snow and rain", l.weather, nullptr,
                "The weather of the map. It falls around the game's own camera, so from the free camera it looks like "
                "a clump in one place: hidden unless switched on here."))
            l.weather = !l.weather;
        if (eye_row("Wireframe", v.wireframe, nullptr, "The world as lines.")) v.wireframe = !v.wireframe;
        if (eye_row("The game's collision", v.collision_view, nullptr,
                    "The game's own floors and walls, drawn by the renderer."))
            v.collision_view = !v.collision_view;
        overlay_switch("Cell bounds", "tools.cell_bounds", "The 40 m cells the map is built of.");
        if (eye_row("The saved view", l.saved_view, nullptr,
                    "The map's own objects as the game draws the saved files, in place of the document: what is edited "
                    "and not saved does not show while this is on."))
            l.saved_view = !l.saved_view;
        if (eye_row(
                "Player figure", l.figure, nullptr,
                "The editor shows the map without its characters; this puts the player's model in, to judge the size "
                "of a door or a window by."))
            l.figure = !l.figure;
        if (l.figure &&
            style::button("Stand the figure at the clicked point",
                          {.blocked = last_pick().hit ? nullptr : "Click a point first.", .width = -1.0f})) {
            const Vec3 at = last_pick().point;
            defer([at] { teleport_player(at.x, at.z); });
        }
    }
    ImGui::PopStyleVar();
    if (style::section("Grid", false)) grid_rows();
    if (style::section("Drawing", false)) drawing_rows();
    if (style::section("Clicks and questions", false)) {
        style::check_row("Pick game pieces", &s.pick_game,
                         "A click may take a model the game's map is built of: to copy it, or to make a mesh of it.");
        style::check_row("Ask mesh names", &s.ask_names,
                         "Off: a model made editable, combined or separated takes the suggested name at once. The name "
                         "can be changed later: Rename in the Inspector or the Mesh panel.");
        style::row("Shared meshes",
                   "Entering the faces of an object whose mesh other objects draw too (copies of one thing): ask each "
                   "time, edit the shared mesh (all the copies change), or give the object a mesh of its own first.");
        ImGui::Combo("##shared", &s.shared_mesh_choice, "Ask\0Edit all the copies\0Its own mesh\0");
    }
}

void draw_help_panel() {
    static char filter[64] = "";
    (void)style::search("##help", "Search the keys and tools", filter, sizeof(filter));
    const bool searching = filter[0] != '\0';
    const auto row = [&](const char* key, const char* what) {
        if (searching && !matches(key, filter) && !matches(what, filter)) return;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextWrapped("%s", key);
        ImGui::TableNextColumn();
        ImGui::PushStyleColor(ImGuiCol_Text, style::kSecondary);
        std::string text = what;
        if (!text.empty()) text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
    };
    const auto part = [&](const char* title) { return searching || style::section(title); };
    const auto table = [](const char* id) {
        if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) return false;
        // Both columns share the window's width: on a narrow panel the text wraps instead of running past its edge.
        ImGui::TableSetupColumn("key", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        return true;
    };
    if (part("View") && table("view")) {
        row("Right button held", "Look around; W A S D fly, Q down, E up (only while it is held)");
        row("Alt + left drag", "Orbit about the selection");
        row("Alt + click", "A list of everything under the pointer, to choose from");
        row("Wheel", "The flight speed");
        row("Shift", "With the right button held: the flight is fast");
        row("Ctrl, Alt", "Never move the camera: they belong to the editing keys");
        row("F", "The selection into view (a click on a row of a list only selects)");
        row("PageDown / PageUp", "The next / the previous room");
        row("F2", "A name for the selected thing; with nothing selected it leaves the editor");
        row("G", "The grid");
        row("F1", "This window");
        row("F6", "The labels in the picture: all, the selected only, off");
        ImGui::EndTable();
    }
    if (part("Tools (the strip at the left)") && table("tools")) {
        for (const ToolInfo& t : tool_infos())
            row((std::string(t.name) + (t.key[0] != '\0' ? std::string("  (") + t.key + ")" : std::string())).c_str(),
                t.hint);
        ImGui::EndTable();
    }
    if (part("An open mesh (the bar over the picture)") && table("mesh_ops")) {
        for (const MeshOp& op : mesh_ops()) row(op_title(op).c_str(), op.tip);
        ImGui::EndTable();
    }
    if (part("Selecting and editing") && table("edit")) {
        row("Click", "Select what is under the pointer; Shift adds, Ctrl takes away; a drag draws a rectangle");
        row("Tab / double click",
            "Into the faces of the selected model and back: any model, the game's own too, is "
            "made an editable copy in its place by itself");
        row("5 6 7", "Its points, edges, faces");
        row("A / L / +", "In a mesh: all, everything joined to the selection, one step wider");
        row("Delete", "The selected things or parts");
        row("M", "Mirror left-right (Shift+M front-back, Alt+M up-down); in a mesh: merge the points");
        row("N", "In a mesh: turn the selected faces to their other side");
        row("Enter / Backspace / Esc", "A tool of several clicks: finish, take the last point back, drop them");
        row("Ctrl+A",
            "Select everything of the mod on the map; in a list Shift+click takes a range, Ctrl+click one row");
        row("Ctrl+Z / Ctrl+Shift+Z", "Undo and redo: one list for the map and all the meshes");
        row("Ctrl+C / Ctrl+X / Ctrl+V / Ctrl+D",
            "Copy, cut, paste at the clicked point, duplicate; in a mesh: the "
            "selected faces (a paste outside a mesh makes a new mesh)");
        row("Mesh panel",
            "Separate (faces into their own mesh), crop to a box or by a plane; Ctrl+J: join whole models");
        row("Panels",
            "Drag a title or a tab to the left, right or bottom edge to dock it, onto another panel for "
            "tabs, out to float; the layout is kept (Layout > Reset layout, named layouts)");
        row("V held", "A drag: snapping to corners, edges and surfaces turned round (Ctrl: the grid's step)");
        row("A corner of the selection",
            "Move tool: drag it and it lands on the corner, edge or surface under the "
            "pointer, at exactly its coordinates");
        row("U", "Move the picture: drag on a face slides it, Shift+drag turns, Ctrl+drag sizes, arrows a texel");
        row("Snapping (Grid & point, Mesh)", "Drop to the floor, line up, lay an edge on an edge, seams and gaps");
        row("Layers", "The grid's height, overlays through walls, the selected showing through");
        row("Ctrl+S", "Save: backups first, then the mod's files, then the map reads them");
        ImGui::EndTable();
    }
    if (searching || !style::section("Colours")) return;
    const auto colour = [](const Color& c, const char* what) {
        legend_mark(c);
        ImGui::TextWrapped("%s", what);
    };
    colour(kWallColor,
           "Orange: a collision wall of the mod (a line on the ground with a low band; full height when selected)");
    colour(kFloorColor, "Green: a collision floor of the mod, and foliage marks");
    colour(kCeilingColor, "Teal: the ceiling over a floor");
    colour(kRoomColor, "Purple: a room rectangle");
    colour(kCameraColor, "Blue: a camera zone and its camera");
    colour(kSelected,
           "Yellow, pulsing: what is selected, and its handles; a selected model's own surface pulses "
           "(View: the selected model pulses)");
    colour(kEventColor, "Yellow: an event trigger (the mod's own has a box that can be moved)");
    colour({1.0f, 0.55f, 0.1f, 1.0f}, "Orange poles and shapes: doors and warps, with their target");
    colour({0.55f, 0.85f, 1.0f, 1.0f}, "Light blue arrows: map points and the way a door's arrival faces");
    colour({0.85f, 0.4f, 1.0f, 1.0f},
           "Purple circles: places a script marked (sh.world.mark), its pickups, characters");
    colour({1.0f, 0.3f, 0.3f, 1.0f}, "Red: spawn points");
    colour(kPieceColor, "Light blue: a selected piece of the game's own map");
    colour(kMeshColor, "White: the edges of the mesh being edited; red, green, blue arrows: x, up, z");
    style::note("Each kind is switched in the Layers panel (View > Layers and colours...).");
}

}  // namespace sh::tools::mapedit
