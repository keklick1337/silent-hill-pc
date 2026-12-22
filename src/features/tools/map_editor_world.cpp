// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The map editor's view of what the map and its scripts react to (docs/modding/map-editor.md, "What scripts react
// to"): the map overlays' markers (events, doors, spawns, camera zones, the scripts' marks, map points) as things of
// the Scene panel that can be selected, the rooms list, the pulse of the selection, and where a save goes: the
// folder, a second folder kept in step, and the warning for files a generator of the mod writes.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <numbers>
#include <sstream>
#include <utility>

#include "engine/effects/named_effects_host.h"
#include "engine/game_state/game_state.h"
#include "engine/game_state/game_state_world.h"
#include "engine/log/log.h"
#include "engine/maps/map_runtime.h"
#include "engine/mods/stories.h"
#include "engine/devtools/map_editor_start.h"
#include "engine/mods/registry.h"
#include "engine/mods/manifest.h"
#include "engine/devtools/mod_authoring.h"
#include "engine/version/engine_version.h"
#include "features/tools/editor_style.h"
#include "features/tools/combo_row.h"
#include "features/tools/flow.h"
#include "features/tools/map_editor_internal.h"
#include "formats/common/json.h"
#include "imgui.h"

namespace sh::tools::mapedit {

namespace {

namespace fs = std::filesystem;

constexpr const char* kKinds[] = {"door", "event", "point", "spawn", "live", "camera", "collision", "room", "object"};
constexpr const char* kKindTitles[] = {
    "Doors and warps",    "Event triggers",     "Map points, arrivals", "Spawn points", "Script marks, pickups",
    "Cameras of the map", "Collision triggers", "Rooms seen",           "World objects"};

Vec3 v3(const me::Vec3& a) { return {a[0], a[1], a[2]}; }

std::string marker_key(const MapMarker& m) { return "map:" + m.kind + ":" + std::to_string(m.index); }

bool split_key(const std::string& key, std::string* kind, int* index) {
    if (!key.starts_with("map:")) return false;
    const std::size_t colon = key.rfind(':');
    if (colon <= 4) return false;
    *kind = key.substr(4, colon - 4);
    *index = std::atoi(key.c_str() + colon + 1);
    return true;
}

fs::path settings_path() { return fs::path(effects::named::gamedata_dir()).parent_path() / "map_editor.json"; }

json::Value read_settings() {
    std::ifstream in(settings_path(), std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    Result<json::Value> parsed = json::parse(text.str());
    return parsed && parsed.value().is_object() ? std::move(parsed.value()) : json::Value::empty_object();
}

// The rooms of places asked about while a room is isolated: the map's rule may run a script, so the answers are
// fetched in the frame's update and a place not answered yet is shown.
struct RoomCache {
    std::string map;
    std::map<std::pair<int, int>, int> rooms;  // by half metres
    std::vector<std::pair<int, int>> asked;
};
RoomCache s_rooms;

// The interface settings as they were last written, to write again only what changed.
std::string s_interface_written;
double s_interface_checked = 0.0;

std::string sidecar_script(const fs::path& file) {
    std::ifstream in(file.string() + ".generated_by");
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    return line;
}

}  // namespace

float pulse() {
    const Layers& layers = state().layers;
    const double t = ImGui::GetTime() * layers.pulse_speed * 2.0 * std::numbers::pi;
    return static_cast<float>(0.5 + 0.5 * std::sin(t));
}

unsigned pulse_fill() {
    const Layers& layers = state().layers;
    const float beat = pulse();
    if (layers.pulse_mode == 1) return IM_COL32(255, 220, 60, static_cast<int>(12.0f + 58.0f * beat));
    return IM_COL32(255, 255, 255, static_cast<int>(6.0f + 58.0f * beat));
}

void draw_pulse_options() {
    Layers& l = state().layers;
    style::row(
        "Selection pulses",
        "The selected model, and the selected faces of an open mesh, lighten and dim with their own picture: tinted "
        "yellow or only brightened. Off: a box around the model instead.");
    ImGui::Combo("##pulse_mode", &l.pulse_mode, "Off\0Tint\0Brightness\0");
    style::check_row("Outlines pulse", &l.pulse, "Floors, walls, zones and marks, in the picture and in the lists.");
    style::row("Pulses a second");
    ImGui::SliderFloat("##pulse_speed", &l.pulse_speed, 0.2f, 4.0f, "%.1f");
}

Color selected_color() {
    Color c = kSelected;
    c.a = state().layers.pulse ? 0.45f + 0.55f * pulse() : 1.0f;
    return c;
}

void fill_polygon(const std::vector<Vec3>& points, const Color& color) {
    std::vector<ImVec2> flat;
    for (const Vec3& p : points) {
        float x = 0, y = 0;
        if (!project(p, &x, &y)) return;
        flat.push_back(ImVec2(x, y));
    }
    if (flat.size() < 3) return;
    ImGui::GetBackgroundDrawList()->AddConvexPolyFilled(
        flat.data(), static_cast<int>(flat.size()),
        ImGui::ColorConvertFloat4ToU32(ImVec4(color.r, color.g, color.b, color.a)));
}

bool is_marker(const std::string& key) { return key.starts_with("map:"); }

std::optional<MapMarker> marker_of(const std::string& key) {
    std::string kind;
    int index = 0;
    if (!split_key(key, &kind, &index)) return std::nullopt;
    for (const MapMarker& m : map_markers())
        if (m.kind == kind && m.index == index) return m;
    return std::nullopt;
}

void draw_marker_tree(const char* filter) {
    State& s = state();
    const std::vector<MapMarker> all = map_markers();
    const std::string wanted = filter != nullptr ? filter : "";
    const auto matches = [&wanted](const std::string& label) {
        if (wanted.empty()) return true;
        const auto it = std::search(label.begin(), label.end(), wanted.begin(), wanted.end(), [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
        });
        return it != label.end();
    };
    for (std::size_t k = 0; k < std::size(kKinds); ++k) {
        int count = 0;
        for (const MapMarker& m : all) count += m.kind == kKinds[k] ? 1 : 0;
        if (count == 0) continue;
        const char* overlay = map_marker_overlay(kKinds[k]);
        ImGui::PushID(static_cast<int>(k) + 100);
        bool on = overlay_enabled(overlay);
        if (style::checkbox("##on", &on)) set_overlay_enabled(overlay, on);
        style::item_tip("Draw these over the map.");
        ImGui::SameLine(0.0f, style::px(4));
        ImGui::AlignTextToFramePadding();
        const bool open = style::tree_node("kind", std::string(kKindTitles[k]) + " (" + std::to_string(count) + ")");
        ImGui::PopID();
        if (!open) continue;
        for (const MapMarker& m : all) {
            if (m.kind != kKinds[k] || !matches(m.label) || !room_shows(m.pos.x, m.pos.z)) continue;
            const std::string key = marker_key(m);
            const bool selected = std::find(s.selection.begin(), s.selection.end(), key) != s.selection.end();
            const bool clicked = ImGui::Selectable((m.label + "##" + key).c_str(), selected);
            if (list_row(selected && key == s.selection.back()) || clicked) {
                select({key});
                set_overlay_enabled(overlay, true);
            }
            if (selected && s.selection.size() == 1 && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY();
        }
        ImGui::TreePop();
    }
}

void draw_marker_properties(const std::string& key) {
    State& s = state();
    const std::optional<MapMarker> m = marker_of(key);
    if (!m) {
        style::note("This thing is not on the map now.");
        return;
    }
    {
        const style::Font strong(style::Face::Strong);
        ImGui::TextWrapped("%s", m->label.c_str());
    }
    style::note(m->script ? "%s, made by a script while the map runs: read only here."
                          : "%s of the map's data: read only here (a mod changes it with a patch).",
                m->kind.c_str());
    if (style::section("Details")) draw_map_marker_details();
    const me::Vec3 at{m->pos.x, m->pos.y, m->pos.z};
    if (style::section("Copy")) {
        const float whole = ImGui::GetContentRegionAvail().x;
        const float half = std::floor((whole - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
        if (style::button("{ x, y, z }", {.icon = Icon::Copy, .tip = "The point as Lua writes it.", .width = half}))
            copy_to_clipboard(me::point_lua(at));
        ImGui::SameLine();
        if (style::button("[x, y, z]", {.icon = Icon::Copy, .tip = "The point as JSON writes it.", .width = half}))
            copy_to_clipboard(me::point_json(at));
        if (m->area) {
            char text[160];
            std::snprintf(text, sizeof(text), "[%s, %s, %s, %s]", me::plain_number(m->min_x).c_str(),
                          me::plain_number(m->max_x).c_str(), me::plain_number(m->min_z).c_str(),
                          me::plain_number(m->max_z).c_str());
            if (style::button("Area", {.icon = Icon::Copy, .tip = "[min x, max x, min z, max z]", .width = whole}))
                copy_to_clipboard(text);
        }
    }
    if (m->script && style::section("Move it in the script")) {
        // A mark's place is numbers in a script: the drag only shows where it would stand.
        const bool moved = s.mark_preview && s.mark_preview_key == key;
        const me::Vec3 to = moved ? *s.mark_preview : at;
        style::note(
            "With the Move tool drag its knob: the mark is shown where it would stand. The script is not rewritten; "
            "copy the new numbers into it.");
        char text[200];
        std::snprintf(text, sizeof(text), "x %.4f  z %.4f m", to[0], to[2]);
        style::value_row("New place", text);
        const float half = std::floor((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
        std::snprintf(text, sizeof(text), "x = %s, z = %s", me::plain_number(to[0]).c_str(),
                      me::plain_number(to[2]).c_str());
        if (style::button("Lua, metres", {.icon = Icon::Copy, .width = half})) copy_to_clipboard(text);
        ImGui::SameLine();
        std::snprintf(text, sizeof(text), "x = %d, z = %d", me::to_q12(to[0]), me::to_q12(to[2]));
        if (style::button("Lua, Q12", {.icon = Icon::Copy, .width = half})) copy_to_clipboard(text);
        if (moved && style::button("Put back", {.icon = Icon::Undo})) s.mark_preview.reset();
    }
}

bool marker_pick(const Pick& pick) {
    State& s = state();
    if (pick.button != 0 || s.tool > Tool::Scale || s.element != Element::Object) return false;
    const double reach = pick.hit ? std::hypot(pick.point.x - pick.ray_origin.x, pick.point.y - pick.ray_origin.y,
                                               pick.point.z - pick.ray_origin.z)
                                  : 1e9;
    std::optional<MapMarker> best;
    double best_off = 1e9;
    for (const MapMarker& m : map_markers()) {
        if (m.area || !overlay_enabled(map_marker_overlay(m.kind)) || !room_shows(m.pos.x, m.pos.z) ||
            !pick_allows(marker_key(m)))
            continue;
        const double vx = m.pos.x - pick.ray_origin.x, vy = m.pos.y - pick.ray_origin.y,
                     vz = m.pos.z - pick.ray_origin.z;
        const double t = vx * pick.ray_dir.x + vy * pick.ray_dir.y + vz * pick.ray_dir.z;
        if (t <= 0 || t > reach + 3.0 || t > s.layers.marker_distance) continue;
        const double off = std::hypot(vx - t * pick.ray_dir.x, vy - t * pick.ray_dir.y, vz - t * pick.ray_dir.z);
        if (off < std::max(0.5, 0.03 * t) && off < best_off) {
            best_off = off;
            best = m;
        }
    }
    if (!best) return false;
    select({marker_key(*best)});
    return true;
}

bool marker_overlay(Draw3D& d) {
    State& s = state();
    set_map_selection_colour(selected_color());
    if (s.selection.size() != 1 || !is_marker(s.selection[0])) {
        s.mark_preview.reset();
        return false;
    }
    const std::optional<MapMarker> m = marker_of(s.selection[0]);
    if (!m) return false;
    Color tint = kSelected;
    tint.a = 0.10f + 0.25f * (state().layers.pulse ? pulse() : 1.0f);
    if (m->area) {
        fill_polygon({{m->min_x, m->pos.y, m->min_z},
                      {m->max_x, m->pos.y, m->min_z},
                      {m->max_x, m->pos.y, m->max_z},
                      {m->min_x, m->pos.y, m->max_z}},
                     tint);
    } else {
        const double r = m->radius > 0.05 ? m->radius : 0.6;
        std::vector<Vec3> disc;
        for (int i = 0; i < 24; ++i) {
            const double a = i * 2.0 * std::numbers::pi / 24.0;
            disc.push_back({m->pos.x + std::sin(a) * r, m->pos.y, m->pos.z + std::cos(a) * r});
        }
        fill_polygon(disc, tint);
        d.line(m->pos, {m->pos.x, m->pos.y - 2.0, m->pos.z}, selected_color(), 2.0f);
    }
    if (!m->script || s.tool != Tool::Move) return false;
    // The drag preview of a script's mark.
    static bool dragging = false;
    if (s.mark_preview_key != s.selection[0]) {
        s.mark_preview.reset();
        s.mark_preview_key = s.selection[0];
    }
    const me::Vec3 at = s.mark_preview ? *s.mark_preview : me::Vec3{m->pos.x, m->pos.y, m->pos.z};
    const bool over = near_pointer(v3(at), 12.0f * ui_scale());
    d.knob(v3(at), 7.0f * ui_scale(), over || dragging ? Color{1, 1, 1, 1} : kSelected);
    if (s.mark_preview) {
        d.line(m->pos, v3(at), kSelected, 1.5f);
        d.circle_xz(v3(at), m->radius > 0.05 ? m->radius : 0.6, kSelected, 28, 2.0f);
        d.label(v3(at), "would stand here (copy as Lua)", kSelected, kChosenLabel);
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse) dragging = true;
    if (dragging) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            dragging = false;
        } else if (const std::optional<me::Vec3> p = pointer_on_level(m->pos.y)) {
            s.mark_preview = me::Vec3{snap_length((*p)[0]), m->pos.y, snap_length((*p)[2])};
        }
    }
    return over || dragging;
}

void marker_update() {
    State& s = state();
    float far = s.layers.marker_distance, labels = std::min(far, 25.0f);
    map_marker_reach(&far, &labels, nullptr);
    std::string kind;
    int index = 0;
    if (s.selection.size() == 1 && split_key(s.selection[0], &kind, &index)) {
        select_map_marker(kind, index);
        set_overlay_enabled(map_marker_overlay(kind), true);
    } else {
        select_map_marker("", 0);
    }
    // The rooms asked about while one is isolated.
    const sh::maps::MapRuntime& map = sh::maps::map_runtime();
    if (s_rooms.map != map.name()) {
        s_rooms = {};
        s_rooms.map = map.name();
        s.isolate_room = 0;
    }
    for (const std::pair<int, int>& cell : s_rooms.asked)
        s_rooms.rooms[cell] =
            map.loaded() && map.has_rooms() ? map.room_at(q12(cell.first * 0.5), q12(cell.second * 0.5)) : 0;
    s_rooms.asked.clear();
}

bool room_shows(double x, double z) {
    const int room = state().isolate_room;
    if (room == 0) return true;
    const std::pair<int, int> cell{static_cast<int>(std::floor(x * 2.0)), static_cast<int>(std::floor(z * 2.0))};
    const auto known = s_rooms.rooms.find(cell);
    if (known == s_rooms.rooms.end()) {
        if (s_rooms.asked.size() < 4096) s_rooms.asked.push_back(cell);
        return true;
    }
    return known->second == room;
}

namespace {

void fly_to_stop(const RoomStop& stop) {
    // The floor under the stop, looked for from above the roofs.
    Vec3 ground{stop.x, 0.0, stop.z};
    (void)ray_surface({stop.x, -30.0, stop.z}, {0, 1, 0}, &ground, 80.0);
    double yaw = 0, pitch = 0;
    camera_angles(&yaw, &pitch);
    const double r = yaw * std::numbers::pi / 180.0;
    place_camera({stop.x - 5.0 * std::sin(r), ground.y - 3.0, stop.z - 5.0 * std::cos(r)}, yaw, 25.0);
}

int s_room_at = -1;  // the row of the rooms list last flown to

}  // namespace

void show_all_rooms(bool all) {
    State& s = state();
    if (all) {
        s.isolate_room = 0;
        s.status = "every room of the map is shown";
        return;
    }
    const std::vector<RoomStop> stops = room_stops();
    s.isolate_room = s_room_at >= 0 && s_room_at < static_cast<int>(stops.size())
                         ? stops[static_cast<std::size_t>(s_room_at)].room
                         : 0;
    s.status = s.isolate_room != 0 ? "only room " + std::to_string(s.isolate_room) + " is shown"
                                   : "only this room: fly to a numbered room first (the Rooms panel)";
}

void step_room(int by) {
    const std::vector<RoomStop> stops = room_stops();
    if (stops.empty()) return;
    const int count = static_cast<int>(stops.size());
    s_room_at = ((s_room_at < 0 ? (by > 0 ? -1 : 0) : s_room_at) + by + count) % count;
    const RoomStop& stop = stops[static_cast<std::size_t>(s_room_at)];
    fly_to_stop(stop);
    if (state().isolate_room != 0) state().isolate_room = stop.room;
    state().status = stop.room != 0 ? "room " + std::to_string(stop.room) : "map point " + std::to_string(stop.point);
}

void draw_rooms_panel() {
    State& s = state();
    const std::vector<RoomStop> stops = room_stops();
    if (stops.empty()) {
        style::empty_state("This map has no rooms and no map points.");
        return;
    }
    if (style::icon_button("##previous", Icon::Left, false, "Previous room", "PageUp")) step_room(-1);
    ImGui::SameLine(0.0f, 0.0f);
    if (style::icon_button("##next", Icon::Right, false, "Next room", "PageDown")) step_room(1);
    static constexpr style::Segment kShown[] = {
        {"All rooms", Icon::Nothing, nullptr,
         "Every room of the map is drawn at once, the streets and the insides of the houses, wherever the camera "
         "flies."},
        {"Only this", Icon::Nothing, nullptr,
         "Hides the mod's things, the marks and the lists' rows of every other room, and the game draws its cells as "
         "in "
         "play: the room the player was put into (the room list of the top bar)."}};
    same_line_if_fits(style::segmented_width(kShown));
    if (const int choice = style::segmented("##shown", kShown, s.isolate_room != 0 ? 1 : 0); choice >= 0)
        show_all_rooms(choice == 0);
    // The name on the left, where it is on the right.
    const auto row = [](const std::string& name, const std::string& at, bool selected) {
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        const bool clicked = ImGui::Selectable(name.c_str(), selected);
        const style::Font mono(style::Face::Mono);
        const char* const shown_end = ImGui::FindRenderedTextEnd(name.c_str());
        const float wide = ImGui::CalcTextSize(at.c_str()).x;
        const ImVec2 lo = ImGui::GetItemRectMin();
        if (lo.x + ImGui::CalcTextSize(name.c_str(), shown_end).x + style::px(12) + wide < right)
            ImGui::GetWindowDrawList()->AddText(ImVec2(right - wide - style::px(4), lo.y), style::kSecondary,
                                                at.c_str());
        return clicked;
    };
    if (ImGui::BeginChild("rooms", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
        list_begin();
        for (std::size_t i = 0; i < stops.size(); ++i) {
            const RoomStop& stop = stops[i];
            const std::string name =
                (stop.room != 0 ? "Room " + std::to_string(stop.room) : "Point " + std::to_string(stop.point)) + "##" +
                std::to_string(i);
            char at[64];
            std::snprintf(at, sizeof(at), "%.1f, %.1f", stop.x, stop.z);
            const bool clicked = row(name, at, static_cast<int>(i) == s_room_at);
            if (stop.room != 0) style::item_tip(("Map point " + std::to_string(stop.point)).c_str());
            if (list_row(static_cast<int>(i) == s_room_at) || clicked) {
                s_room_at = static_cast<int>(i);
                fly_to_stop(stop);
                if (s.isolate_room != 0) s.isolate_room = stop.room;
            }
        }
        if (doc() != nullptr) {
            for (const me::Item& it : doc()->items()) {
                if (it.kind != me::Kind::Room) continue;
                const std::string name = "Room " + std::to_string(it.number) + "##" + it.key;
                const bool own_selected = !s.selection.empty() && s.selection.back() == it.key && s_room_at < 0;
                const bool clicked = row(name, it.id.substr(it.id.find(':') + 1), own_selected);
                style::item_tip(("The mod's " + it.id).c_str());
                if (list_row(own_selected) || clicked) {
                    s_room_at = -1;
                    select({it.key});
                    fly_to_stop({-1, it.number, it.position[0], it.position[2]});
                    if (s.isolate_room != 0) s.isolate_room = it.number;
                }
            }
        }
    }
    ImGui::EndChild();
}

void dock_default(bool rebuild) {
    DockPlan plan;
    plan.left = {"mapedit.scene", "mapedit.models", "mapedit.rooms",    "mapedit.layers",    "mapedit.workspace",
                 "mapedit.main",  "tools.viewer",   "tools.navigation", "tools.coordinates", "tools.placement"};
    plan.right = {"mapedit.inspector", "mapedit.mesh",  "mapedit.textures", "mapedit.collision",
                  "mapedit.cameras",   "map.inspector", "tools.edit"};
    plan.bottom = {"tools.lua_editor", "tools.models", "tools.textures", "tools.flags", "tools.inspector", "tools.mod"};
    plan.right_low = {"mapedit.camview"};
    plan.open = {"mapedit.scene",    "mapedit.models",    "mapedit.inspector", "mapedit.mesh",
                 "mapedit.textures", "mapedit.collision", "mapedit.cameras",   kMeshBar};
    dock_panels(std::move(plan), rebuild);
}

void open_default_panels() {
    // On a small screen, or a large interface on it, the lists of the left side wait behind their button.
    const bool wide = ImGui::GetIO().DisplaySize.x / ui_scale() >= 1200.0f;
    set_panel_open("all", false);
    for (const char* id :
         {"mapedit.inspector", "mapedit.mesh", "mapedit.textures", "mapedit.collision", "mapedit.cameras", kMeshBar})
        set_panel_open(id, true);
    for (const char* id : {"mapedit.scene", "mapedit.models"}) set_panel_open(id, wide);
}

namespace {

// Bool and number settings of the interface by name.
struct Setting {
    const char* name;
    bool* flag;
    float* real;
    double* wide;
};

std::vector<Setting> interface_settings() {
    State& s = state();
    Layers& l = s.layers;
    return {{"compact", &s.compact, nullptr, nullptr},
            {"grid", &l.grid, nullptr, nullptr},
            {"walls", &l.walls, nullptr, nullptr},
            {"floors", &l.floors, nullptr, nullptr},
            {"ceilings", &l.ceilings, nullptr, nullptr},
            {"rooms", &l.rooms, nullptr, nullptr},
            {"weather_zones", &l.weather_zones, nullptr, nullptr},
            {"models", &l.models, nullptr, nullptr},
            {"cameras", &l.cameras, nullptr, nullptr},
            {"bounds", &l.bounds, nullptr, nullptr},
            {"mesh_wire", &l.mesh_wire, nullptr, nullptr},
            {"weather", &l.weather, nullptr, nullptr},
            {"figure", &l.figure, nullptr, nullptr},
            {"opacity", nullptr, &l.opacity, nullptr},
            {"pulse", &l.pulse, nullptr, nullptr},
            {"pulse_speed", nullptr, &l.pulse_speed, nullptr},
            {"marker_distance", nullptr, &l.marker_distance, nullptr},
            {"snap", &s.snap, nullptr, nullptr},
            {"snap_vertex", &s.snap_vertex, nullptr, nullptr},
            {"snap_edge", &s.snap_edge, nullptr, nullptr},
            {"snap_face", &s.snap_face, nullptr, nullptr},
            {"snap_weld", &s.snap_weld, nullptr, nullptr},
            {"keep_texture", &s.keep_texture, nullptr, nullptr},
            {"ask_names", &s.ask_names, nullptr, nullptr},
            {"ground_probe", &s.ground_probe, nullptr, nullptr},
            {"leaves_follow", &s.leaves_follow, nullptr, nullptr},
            {"show_seams", &s.show_seams, nullptr, nullptr},
            {"seam_tolerance", nullptr, nullptr, &s.seam_tolerance},
            {"through_walls", &l.through_walls, nullptr, nullptr},
            {"xray", &l.xray, nullptr, nullptr},
            {"show_cursor", &l.show_cursor, nullptr, nullptr},
            {"mesh_through", &l.mesh_through, nullptr, nullptr},
            {"grid_follows", &l.grid_follows, nullptr, nullptr},
            {"grid_y", nullptr, nullptr, &l.grid_y},
            {"step", nullptr, nullptr, &s.step},
            {"angle_step", nullptr, nullptr, &s.angle_step},
            {"select_pieces", &s.pick_game, nullptr, nullptr},
            {"play_holds_events", &s.play_holds_events, nullptr, nullptr},
            {"play_health", &s.play_health, nullptr, nullptr},
            {"play_unseen", &s.play_unseen, nullptr, nullptr},
            {"camera_play_health", &s.camera_play_health, nullptr, nullptr},
            {"camera_play_unseen", &s.camera_play_unseen, nullptr, nullptr}};
}

json::Value interface_now() {
    json::Value out = json::Value::empty_object();
    for (const Setting& t : interface_settings()) {
        if (t.flag != nullptr) out.set(t.name, json::Value::from_bool(*t.flag));
        if (t.real != nullptr) out.set(t.name, json::Value::from_real(std::round(*t.real * 1000.0) / 1000.0));
        if (t.wide != nullptr) out.set(t.name, json::Value::from_real(*t.wide));
    }
    out.set("pulse_mode", json::Value::from_integer(state().layers.pulse_mode));
    out.set("handles_at", json::Value::from_integer(state().layers.handles_at));
    out.set("shared_mesh_choice", json::Value::from_integer(state().shared_mesh_choice));
    out.set("back_faces", json::Value::from_integer(state().layers.back_faces));
    out.set("pick_filter", json::Value::from_string(pick_kind_id(state().pick_filter)));
    out.set("camera_view", camview_settings());
    json::Value panels = json::Value::empty_object();
    for (const auto& [id, open] : panel_states()) panels.set(id, json::Value::from_bool(open));
    out.set("panels", std::move(panels));
    out.set("sections", style::folded_sections());
    return out;
}

}  // namespace

void apply_saved_panels() {
    const json::Value root = read_settings();
    const json::Value* ui = root.find("interface");
    const json::Value* panels = ui != nullptr && ui->is_object() ? ui->find("panels") : nullptr;
    // Which panels were open belongs to the layout they stood in: with that one gone the default ones are.
    if (layout_restored() && panels != nullptr && panels->is_object())
        for (const auto& [id, open] : panels->members())
            if (open.is_bool()) set_panel_open(id, open.boolean());
    front_tabs_again();
    // The first run with docking, or a layout thrown away: the panels go to their default sides.
    const json::Value* docked = root.find("docked");
    dock_default(!layout_restored() || docked == nullptr);
    s_interface_written = me::write_pretty(interface_now());
    if (docked == nullptr) s_interface_written.clear();
}

void keep_interface_settings() {
    if (ImGui::GetTime() - s_interface_checked < 1.0 || ImGui::IsAnyMouseDown()) return;
    s_interface_checked = ImGui::GetTime();
    if (me::write_pretty(interface_now()) != s_interface_written) save_editor_settings();
}

// --- the story the map is held in ---

namespace {

// 0 nothing to do, 1 the story is to be set, 2 its warp is under way, 3 the commands are to run, 4 they ran.
int s_story_stage = 0;
int s_story_frames = 0;
bool s_story_left = false;

// `chosen`: the story kept for the mod in the editor's settings (empty: the mod's own).
std::string story_for(const std::string& mod, const std::string& chosen) {
    const std::string& asked = sh::devtools::map_editor_start().story;
    std::string wanted = !asked.empty() ? asked : chosen;
    if (wanted == "main") return {};
    if (wanted.empty()) {
        // The mod's own story when it has exactly one; with several or none, the game's.
        std::string only;
        int count = 0;
        for (const sh::mods::Story& story : sh::mods::active_stories())
            if (story.mod == mod) only = story.decl.id, ++count;
        return count == 1 ? only : std::string();
    }
    return sh::mods::find_story(wanted) != nullptr ? wanted : std::string();
}

std::string wanted_story() { return story_for(state().mod_id, state().story); }

std::vector<std::string> split_commands(const std::string& text) {
    std::vector<std::string> out;
    std::string rest = text;
    while (!rest.empty()) {
        const std::size_t cut = rest.find(';');
        std::string line = rest.substr(0, cut);
        rest = cut == std::string::npos ? std::string() : rest.substr(cut + 1);
        while (!line.empty() && line.front() == ' ') line.erase(0, 1);
        while (!line.empty() && line.back() == ' ') line.pop_back();
        if (!line.empty()) out.push_back(line);
    }
    return out;
}

// The editor's own commands for the mod, else the ones the story's declaration names (mod.json "editor_start").
std::vector<std::string> commands_for(const std::string& story, const std::vector<std::string>& own) {
    if (!own.empty()) return own;
    const sh::mods::Story* found = story.empty() ? nullptr : sh::mods::find_story(story);
    // A story that describes its view as flags (editor_flags) needs none of its commands.
    if (found == nullptr || !found->decl.editor_flags.empty()) return {};
    return split_commands(found->decl.editor_start);
}

std::vector<std::string> wanted_commands(const std::string& story) {
    return commands_for(story, state().start_commands);
}

// The start with --mapeditor: the story and its commands are known before the editor opens, from the command line
// and the editor's settings, so the map is loaded in the story at once and the commands run before the first frame
// of the editor; the editor does not open, close for a warp and open again.
struct Start {
    int stage = 0;  // 0 not begun, 1 the game is awaited, 2 the commands ran and their load is awaited, 3 over
    int frames = 0;
    bool left = false;
    bool commands_ran = false;
    std::string story;
    std::vector<std::string> commands;
    std::vector<std::string> flags;
};
Start s_start;

void plan_start() {
    const std::string& mod = sh::devtools::map_editor_start().mod;
    const json::Value root = read_settings();
    const json::Value* mods = root.find("mods");
    const json::Value* kept = mods != nullptr && mods->is_object() && !mod.empty() ? mods->find(mod) : nullptr;
    std::string chosen;
    std::vector<std::string> own;
    if (kept != nullptr && kept->is_object()) {
        if (const json::Value* story = kept->find("story"); story != nullptr && story->is_string())
            chosen = story->string();
        if (const json::Value* list = kept->find("start_commands"); list != nullptr && list->is_array())
            for (const json::Value& line : list->array())
                if (line.is_string() && !line.string().empty()) own.push_back(line.string());
    }
    s_start.story = story_for(mod, chosen);
    const sh::mods::Story* found = s_start.story.empty() ? nullptr : sh::mods::find_story(s_start.story);
    s_start.flags = found != nullptr ? found->decl.editor_flags : std::vector<std::string>{};
    s_start.commands = commands_for(s_start.story, own);
}

}  // namespace

void apply_story() { s_story_stage = 1; }

bool apply_story_flags(const std::string& story) {
    const sh::mods::Story* found = story.empty() ? nullptr : sh::mods::find_story(story);
    if (found == nullptr || found->decl.editor_flags.empty()) return false;
    for (const std::string& name : found->decl.editor_flags)
        if (const int flag = sh::game_state::flag_number(name.c_str()); flag > 0)
            sh::game_state::set_event_flag(flag, true);
    return true;
}

void start_update() {
    sh::devtools::MapEditorStart& start = sh::devtools::map_editor_start();
    if (!start.requested || s_start.stage == 3) return;
    const auto over = [] {
        hold_reopen(false);
        s_start.stage = 3;
    };
    switch (s_start.stage) {
        case 0:
            plan_start();
            // The start's game is begun from the boot by the game flow (title_host.cpp), in this story.
            start.game_story = s_start.story;
            start.game_flags = s_start.flags;
            start.planned = true;
            hold_reopen(true);
            s_start.stage = 1;
            break;
        case 1:
            s_start.frames = game_holdable() ? s_start.frames + 1 : 0;
            if (s_start.frames < 3) break;
            // A game of another story after all (the start was not the title's): the editor's own warp sets it.
            if (s_start.commands.empty() || game_story() != s_start.story) {
                over();
                break;
            }
            for (const std::string& line : s_start.commands) run_command(line);
            s_start.commands_ran = true;
            s_start.stage = 2;
            s_start.frames = 0;
            break;
        case 2:
            // A command that loads a map (a mod's chapter command): the editor opens over what it loaded.
            s_start.left = s_start.left || !game_holdable();
            if ((s_start.left && game_holdable()) || ++s_start.frames > 90) over();
            break;
        default:
            break;
    }
}

bool story_settling() { return s_story_stage != 0; }

void story_update(bool is_active) {
    State& s = state();
    if (s_story_stage == 0 || !is_active) {
        s_story_left = s_story_left || (s_story_stage == 4 && !is_active);
        return;
    }
    const std::string wanted = wanted_story();
    switch (s_story_stage) {
        case 1:
            set_view_story(wanted.empty() ? "main" : wanted);
            if (game_story() != wanted && !s.map.empty()) {
                // The warp starts a game of the story on this map, and the editor opens over it again.
                warp_to_map(s.map);
                s_story_stage = 2;
            } else {
                s_story_stage = 3;
            }
            break;
        case 2:
            if (game_story() == wanted) s_story_stage = 3;
            break;
        case 3:
            s_story_stage = 0;
            if (std::exchange(s_start.commands_ran, false) && wanted == s_start.story) {
                // The start ran them before the editor opened.
            } else if (apply_story_flags(wanted)) {
                // The warp of a story whose view is flags: they are set as the start sets them.
            } else if (const std::vector<std::string> commands = wanted_commands(wanted); !commands.empty()) {
                for (const std::string& line : commands) run_command(line);
                // A command that loads a map (a mod's chapter command) takes the editor down: it comes back.
                reopen_after_load();
                s_story_stage = 4;
                s_story_frames = 0;
                s_story_left = false;
            }
            s.status =
                "the map is held in " + (wanted.empty() ? std::string("the game's own story") : "the story " + wanted);
            break;
        case 4:
            if (s_story_left) {
                s_story_stage = 0;
            } else if (++s_story_frames > 90) {
                cancel_reopen();
                s_story_stage = 0;
            }
            break;
        default:
            break;
    }
}

void draw_story_rows() {
    State& s = state();
    const std::string now = game_story();
    const std::string shown =
        s.story.empty() ? "The mod's own (" + (wanted_story().empty() ? std::string("main") : wanted_story()) + ")"
                        : s.story;
    const std::string tip =
        "The story the map is loaded and played in: its scripts' hooks run as in its own game, so the places they mark "
        "show. The running game is: " +
        (now.empty() ? std::string("main") : now) + ".";
    style::row("Story", tip.c_str());
    if (ImGui::BeginCombo("##story", shown.c_str())) {
        if (sh::tools::combo_row("The mod's own, when it has one", s.story.empty())) s.story.clear();
        if (sh::tools::combo_row("main (the game's story)", s.story == "main")) s.story = "main";
        for (const sh::mods::Story& story : sh::mods::active_stories())
            if (sh::tools::combo_row(story.decl.id.c_str(), s.story == story.decl.id)) s.story = story.decl.id;
        ImGui::EndCombo();
    }
    static char commands[512];
    static std::string commands_of;
    if (commands_of != s.mod_id) {
        commands_of = s.mod_id;
        std::string joined;
        for (const std::string& line : s.start_commands) joined += (joined.empty() ? "" : "; ") + line;
        std::snprintf(commands, sizeof(commands), "%s", joined.c_str());
    }
    constexpr const char* kCommandsTip =
        "Console commands run once the map stands in the story, separated by ';' (empty: the mod's own): what puts the "
        "mod's game into the state its rooms belong to, such as a chapter command of the mod that sets its flags. Kept "
        "by mod in the editor's settings, not in the mod.";
    style::row("Start with", kCommandsTip);
    const bool entered = ImGui::InputTextWithHint("##start_commands", "The mod's own", commands, sizeof(commands),
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
    style::row("##apply");
    if (style::button("Apply the story",
                      {.tip = "Takes the story and the commands: the map is read again.", .width = -1.0f}) ||
        entered) {
        s.start_commands = split_commands(commands);
        save_editor_settings();
        apply_story();
    }
    style::check_row(
        "Hold map events", &s.play_holds_events,
        "The map's own events stay off: Play from here runs the game without the map's event table, so no "
        "entry scene starts, and the map's own doors and pickups do not act. A mod's scripts run as ever.");
    play_switches(false);
}

// --- the mod edited: switched on for the run, made when there is none, renamed ---

namespace {

fs::path mods_folder() {
    const std::vector<fs::path>& dirs = sh::mods::registry().config().dirs;
    return dirs.empty() ? fs::path() : dirs.front();
}

// Switches the mod on for this run (nothing is written about it) and has the game read the mods again.
void run_with_mod(const std::string& id, const fs::path& root) {
    sh::mods::Registry& reg = sh::mods::registry();
    sh::mods::RegistryConfig config = reg.config();
    std::error_code ec;
    const fs::path parent = fs::weakly_canonical(root, ec).parent_path();
    const bool known = std::any_of(config.dirs.begin(), config.dirs.end(), [&parent](const fs::path& d) {
        std::error_code same;
        return fs::weakly_canonical(d, same) == parent;
    });
    if (!known && !parent.empty()) config.dirs.push_back(parent);
    config.run_enabled = {id};
    reg.configure(std::move(config));
    if (active()) {
        keep_camera_over_reload();
        run_command("mods reload");
        reopen_after_load();
    }
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
        text.replace(at, from.size(), to);
    return text;
}

}  // namespace

std::vector<ModRow> mod_rows() {
    std::vector<ModRow> rows;
    const State& s = state();
    for (const sh::mods::ResolvedMod& m : sh::mods::registry().plan().mods) {
        ModRow row;
        row.id = m.candidate.manifest.id;
        row.name = m.candidate.manifest.name;
        row.root = m.candidate.root;
        row.on = m.state == sh::mods::ModState::Active;
        row.stories = static_cast<int>(m.candidate.manifest.stories.size());
        std::error_code ec;
        row.has_map = !s.map.empty() && fs::is_directory(m.candidate.root / "maps" / s.map, ec);
        rows.push_back(std::move(row));
    }
    return rows;
}

Result<void> switch_mod_on(const std::string& id) {
    for (const sh::mods::ResolvedMod& m : sh::mods::registry().plan().mods) {
        if (m.candidate.manifest.id != id) continue;
        if (m.state == sh::mods::ModState::Active) return Result<void>::ok();
        if (!m.problems.empty()) return Result<void>::fail("mod " + id + " cannot run: " + m.problems.front());
        run_with_mod(id, m.candidate.root);
        return Result<void>::ok();
    }
    return Result<void>::fail("no mod " + id + " in the mods folders");
}

void plan_new_mod() {
    State& s = state();
    const fs::path dir = mods_folder();
    if (dir.empty()) {
        s.status = "no mods folder is configured: the editor has nowhere to save";
        return;
    }
    std::string id;
    std::error_code ec;
    for (int n = 1;; ++n) {
        id = n == 1 ? std::string("new_mod") : "new_mod_" + std::to_string(n);
        if (!fs::exists(dir / id, ec) && sh::mods::registry().plan().find(id) == nullptr) break;
    }
    leave_mesh();
    forget_meshes();
    s.docs.clear();
    s.selection.clear();
    s.mod_id = id;
    s.mod_root = dir / id;
    s.new_mod = NewMod::Planned;
    s.new_mod_name = "New mod";
    load_editor_settings();
    apply_story();
    (void)reopen_document();
    s.status = "no mod is chosen: the first edit makes the new mod " + id + " in " + dir.string();
}

void new_mod_update() {
    State& s = state();
    if (s.new_mod != NewMod::Planned) return;
    bool edited = meshes_dirty();
    for (const auto& [map, document] : s.docs) edited = edited || document.dirty();
    if (!edited) return;
    Result<json::Value> manifest =
        json::parse(sh::devtools::new_manifest(s.mod_id, s.new_mod_name, sh::version::kText));
    if (!manifest) return;
    manifest.value().set("description", json::Value::from_string("Made with the map editor."));
    manifest.value().set("scripts", json::Value::from_bool(false));
    std::error_code ec;
    fs::create_directories(s.mod_root, ec);
    std::ofstream out(s.mod_root / "mod.json", std::ios::binary | std::ios::trunc);
    out << json::write(manifest.value(), true) << "\n";
    if (!out) {
        s.status = "cannot write " + (s.mod_root / "mod.json").string();
        return;
    }
    s.new_mod = NewMod::Made;
    s.status = "made the new mod " + s.mod_id + " (" + s.mod_root.string() +
               "): everything is saved there; its id and name can be changed in the Mod panel";
    SH_LOG("[MAPEDIT] %s", s.status.c_str());
}

void new_mod_before_reload() {
    State& s = state();
    if (s.new_mod != NewMod::Made) return;
    // The game learns of the mod with the reload its first save makes.
    sh::mods::Registry& reg = sh::mods::registry();
    sh::mods::RegistryConfig config = reg.config();
    config.run_enabled = {s.mod_id};
    reg.configure(std::move(config));
    s.new_mod = NewMod::None;
}

Result<void> rename_mod(const std::string& new_id, const std::string& new_name) {
    State& s = state();
    if (s.mod_id.empty()) return Result<void>::fail("no mod is chosen");
    const std::string old_id = s.mod_id;
    if (s.new_mod == NewMod::Planned) {
        // Nothing is on disk yet: only the plan changes.
        if (!sh::mods::valid_mod_id(new_id) || new_id == "silenthill")
            return Result<void>::fail("bad mod id '" + new_id + "' (letters, digits, _ - .)");
        std::error_code exists;
        const fs::path root = s.mod_root.parent_path() / new_id;
        if (sh::mods::registry().plan().find(new_id) != nullptr || fs::exists(root, exists))
            return Result<void>::fail("a mod " + new_id + " exists already");
        const std::string name = new_name.empty() ? s.new_mod_name : new_name;
        s.docs.clear();
        s.selection.clear();
        s.mod_id = new_id;
        s.mod_root = root;
        s.new_mod_name = name;
        (void)reopen_document();
        s.status = "the new mod will be " + new_id + " \"" + name + "\"";
        return Result<void>::ok();
    }
    if (s.new_mod == NewMod::Made) return Result<void>::fail("save first: the new id is written into the saved files");
    const sh::mods::ResolvedMod* m = sh::mods::registry().plan().find(old_id);
    if (m == nullptr) return Result<void>::fail("no mod " + old_id);
    if (new_id != old_id) {
        if (!sh::mods::valid_mod_id(new_id) || new_id == "silenthill")
            return Result<void>::fail("bad mod id '" + new_id + "' (letters, digits, _ - .)");
        if (sh::mods::registry().plan().find(new_id) != nullptr)
            return Result<void>::fail("a mod " + new_id + " exists already");
        if (m->candidate.manifest.scripts)
            return Result<void>::fail("mod " + old_id +
                                      " has scripts, which name its things by its id: its id is not "
                                      "changed here (the name can be)");
        bool dirty = meshes_dirty();
        for (const auto& [map, document] : s.docs) dirty = dirty || document.dirty();
        if (dirty) return Result<void>::fail("save first: the new id is written into the saved files");
    }
    const fs::path old_root = s.mod_root;
    const fs::path new_root = new_id == old_id ? old_root : old_root.parent_path() / new_id;
    std::error_code ec;
    if (new_id != old_id && fs::exists(new_root, ec)) return Result<void>::fail(new_root.string() + " exists already");
    // The manifest.
    {
        std::ifstream in(old_root / "mod.json", std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        Result<json::Value> manifest = json::parse(text.str());
        if (!manifest || !manifest.value().is_object())
            return Result<void>::fail("mod.json of " + old_id + " cannot be read");
        manifest.value().set("id", json::Value::from_string(new_id));
        if (!new_name.empty()) manifest.value().set("name", json::Value::from_string(new_name));
        std::ofstream out(old_root / "mod.json", std::ios::binary | std::ios::trunc);
        out << json::write(manifest.value(), true) << "\n";
        if (!out) return Result<void>::fail("cannot write mod.json");
    }
    int files = 0;
    if (new_id != old_id) {
        // What the editor wrote names things "<id>:name" and model files "<id>/name.glb".
        for (const fs::directory_entry& e : fs::recursive_directory_iterator(old_root, ec)) {
            if (!e.is_regular_file() || e.path().filename() == "mod.json") continue;
            const std::string name = e.path().filename().string();
            if (!name.ends_with(".json")) continue;
            std::ifstream in(e.path(), std::ios::binary);
            std::stringstream text;
            text << in.rdbuf();
            const std::string before = text.str();
            const std::string after = replaced(replaced(before, "\"" + old_id + ":", "\"" + new_id + ":"),
                                               "\"" + old_id + "/", "\"" + new_id + "/");
            if (after == before) continue;
            in.close();
            std::ofstream out(e.path(), std::ios::binary | std::ios::trunc);
            out << after;
            ++files;
        }
        fs::rename(old_root / "convert" / "models" / old_id, old_root / "convert" / "models" / new_id, ec);
        ec.clear();
        fs::rename(old_root, new_root, ec);
        if (ec) return Result<void>::fail("the folder could not be renamed: " + ec.message());
        forget_meshes();
        s.docs.clear();
        s.selection.clear();
        s.mod_id.clear();
        run_with_mod(new_id, new_root);
        if (const Result<void> chosen = choose_mod(new_id); !chosen) return chosen;
    } else {
        sh::mods::registry().rescan_pending();
    }
    s.status = "the mod is " + new_id + (new_name.empty() ? std::string() : " \"" + new_name + "\"") +
               (new_id != old_id ? " now, in " + new_root.string() + "; " + std::to_string(files) + " file" +
                                       (files == 1 ? "" : "s") + " rewritten"
                                 : std::string());
    save_editor_settings();
    return Result<void>::ok();
}

void draw_mod_rename() {
    State& s = state();
    if (s.mod_id.empty()) return;
    static char id[64], name[96];
    static std::string of;
    if (of != s.mod_id) {
        of = s.mod_id;
        const sh::mods::ResolvedMod* m = sh::mods::registry().plan().find(s.mod_id);
        std::snprintf(id, sizeof(id), "%s", s.mod_id.c_str());
        std::snprintf(name, sizeof(name), "%s",
                      m != nullptr ? m->candidate.manifest.name.c_str() : s.new_mod_name.c_str());
    }
    if (!style::section("Id and name", false)) return;
    constexpr const char* kTip =
        "Changes mod.json, the mod's folder and the ids the editor wrote into the mod's files (\"<id>:name\", the "
        "model "
        "files \"<id>/name.glb\"). Save first. A mod with scripts keeps its id.";
    (void)style::text_row("Id", id, sizeof(id), "", "The id is the mod's folder too.");
    (void)style::text_row("Name", name, sizeof(name), "", "What the mods menu shows.");
    style::row("##rename");
    if (style::button("Rename the mod", {.tip = kTip, .width = -1.0f})) {
        const std::string new_id = id, new_name = name;
        defer([new_id, new_name] {
            if (const Result<void> done = rename_mod(new_id, new_name); !done) tell_failed(done.error());
        });
    }
}

// --- where a save goes ---

void load_editor_settings() {
    State& s = state();
    const json::Value root = read_settings();
    if (const json::Value* ui = root.find("interface"); ui != nullptr && ui->is_object()) {
        for (const Setting& t : interface_settings()) {
            const json::Value* v = ui->find(t.name);
            if (v == nullptr) continue;
            if (t.flag != nullptr && v->is_bool()) *t.flag = v->boolean();
            if (t.real != nullptr && v->is_number()) *t.real = static_cast<float>(v->number());
            if (t.wide != nullptr && v->is_number()) *t.wide = v->number();
        }
        if (const json::Value* mode = ui->find("pulse_mode"); mode != nullptr && mode->is_number())
            s.layers.pulse_mode = std::clamp(static_cast<int>(mode->number()), 0, 2);
        if (const json::Value* at = ui->find("shared_mesh_choice"); at != nullptr && at->is_number())
            s.shared_mesh_choice = std::clamp(static_cast<int>(at->number()), 0, 2);
        if (const json::Value* at = ui->find("handles_at"); at != nullptr && at->is_number())
            s.layers.handles_at = std::clamp(static_cast<int>(at->number()), 0, 2);
        if (const json::Value* at = ui->find("back_faces"); at != nullptr && at->is_number())
            s.layers.back_faces = std::clamp(static_cast<int>(at->number()), 0, 2);
        // Kept between runs: the toolbar and the status line show it whenever it is not All.
        if (const json::Value* at = ui->find("pick_filter"); at != nullptr && at->is_string())
            s.pick_filter = pick_kind_of_id(at->string());
        camview_apply_settings(ui->find("camera_view"));
        style::set_folded_sections(ui->find("sections"));
        s.layers.pulse_speed = std::clamp(s.layers.pulse_speed, 0.2f, 4.0f);
        s.layers.opacity = std::clamp(s.layers.opacity, 0.05f, 1.0f);
        s.step = std::clamp(s.step, 0.001, 100.0);
        s.angle_step = std::clamp(s.angle_step, 0.1, 180.0);
    }
    s.sync_to.clear();
    const json::Value* mods = root.find("mods");
    const json::Value* mod = mods != nullptr && mods->is_object() ? mods->find(s.mod_id) : nullptr;
    const json::Value* sync = mod != nullptr && mod->is_object() ? mod->find("sync_to") : nullptr;
    if (sync != nullptr && sync->is_string()) s.sync_to = sync->string();
    s.story.clear();
    s.start_commands.clear();
    if (const json::Value* story = mod != nullptr && mod->is_object() ? mod->find("story") : nullptr;
        story != nullptr && story->is_string())
        s.story = story->string();
    if (const json::Value* list = mod != nullptr && mod->is_object() ? mod->find("start_commands") : nullptr;
        list != nullptr && list->is_array())
        for (const json::Value& line : list->array())
            if (line.is_string() && !line.string().empty()) s.start_commands.push_back(line.string());
}

void save_editor_settings() {
    // The camera preview's copy of the game opens the editor only to load the map as it does: it keeps nothing.
    const State& s = state();
    json::Value root = read_settings();
    root.set("description",
             json::Value::from_string("The map editor's own settings (docs/modding/map-editor.md): how its window "
                                      "stands and, by mod, the second folder its saves are copied to."));
    for (const char* old : {"compact", "pulse", "pulse_speed", "windows"}) root.erase(old);
    json::Value ui = interface_now();
    s_interface_written = me::write_pretty(ui);
    root.set("interface", std::move(ui));
    root.set("docked", json::Value::from_bool(true));
    const bool on_disk = s.new_mod != NewMod::Planned;
    if (!s.mod_id.empty() && on_disk) root.set("last_mod", json::Value::from_string(s.mod_id));
    if (!s.mod_root.empty() && on_disk) {
        std::error_code ec;
        const fs::path full = fs::weakly_canonical(s.mod_root, ec);
        root.set("last_mod_root", json::Value::from_string((ec ? s.mod_root : full).string()));
    }
    if (!s.map.empty()) root.set("last_map", json::Value::from_string(s.map));
    if (!s.mod_id.empty()) {
        if (root.find("mods") == nullptr || !root.find("mods")->is_object())
            root.set("mods", json::Value::empty_object());
        json::Value* mods = root.find_mut("mods");
        json::Value entry = json::Value::empty_object();
        entry.set("sync_to", json::Value::from_string(s.sync_to));
        entry.set("story", json::Value::from_string(s.story));
        json::Value commands = json::Value::empty_array();
        for (const std::string& line : s.start_commands) commands.array_mut().push_back(json::Value::from_string(line));
        entry.set("start_commands", std::move(commands));
        mods->set(s.mod_id, std::move(entry));
    }
    std::ofstream out(settings_path(), std::ios::binary | std::ios::trunc);
    out << me::write_pretty(root);
    if (!out) SH_WARN("[MAPEDIT] %s: not written", settings_path().string().c_str());
}

std::string sync_saved(const std::vector<std::string>& written) {
    const State& s = state();
    if (s.sync_to.empty() || written.empty()) return {};
    std::error_code ec;
    const fs::path target = fs::path(s.sync_to);
    if (!fs::is_directory(target, ec)) return "; NOT copied to " + s.sync_to + " (no such folder)";
    if (fs::equivalent(target, s.mod_root, ec)) return {};
    std::vector<std::string> existing;
    for (const std::string& file : written)
        if (fs::is_regular_file(target / file, ec)) existing.push_back(file);
    if (const Result<std::string> kept = me::backup_files(target, existing, s.keep_backups); !kept)
        return "; NOT copied to " + s.sync_to + ": " + kept.error();
    int copied = 0;
    for (const std::string& file : written) {
        fs::create_directories((target / file).parent_path(), ec);
        fs::copy_file(s.mod_root / file, target / file, fs::copy_options::overwrite_existing, ec);
        if (ec) return "; copying " + file + " to " + s.sync_to + " failed: " + ec.message();
        ++copied;
    }
    return "; " + std::to_string(copied) + " file" + (copied == 1 ? "" : "s") + " copied to " + s.sync_to;
}

std::vector<std::pair<std::string, std::string>> generated_files() {
    std::vector<std::pair<std::string, std::string>> out;
    const State& s = state();
    const me::Document* d = doc();
    if (d == nullptr) return out;
    for (int i = 0; i < me::Document::kFiles; ++i)
        if (const std::string script = d->generated_by(i); !script.empty()) out.emplace_back(d->relative(i), script);
    std::set<std::string> seen;
    for (const me::Item& it : d->items()) {
        if (it.kind != me::Kind::Model || it.source.file.empty() || !seen.insert(it.source.file).second) continue;
        const std::string relative = "convert/models/" + it.source.file;
        if (const std::string script = sidecar_script(s.mod_root / relative); !script.empty())
            out.emplace_back(relative, script);
    }
    return out;
}

void draw_save_target() {
    State& s = state();
    std::error_code ec;
    const fs::path full = fs::weakly_canonical(s.mod_root, ec);
    style::path_row("Saves to", (ec ? s.mod_root : full).string());
    static char buffer[512];
    static std::string shown_for;
    if (shown_for != s.mod_id + "\n" + s.sync_to) {
        shown_for = s.mod_id + "\n" + s.sync_to;
        std::snprintf(buffer, sizeof(buffer), "%s", s.sync_to.c_str());
    }
    constexpr const char* kSyncTip =
        "A second folder of the mod (optional). After each save the files written are also copied there (what they "
        "replace is backed up there first): the mod's working copy, when the editor runs on an installed copy of it. "
        "Remembered by mod in map_editor.json beside the game, not in the mod.";
    style::row("Copy to", kSyncTip);
    if (ImGui::InputTextWithHint("##sync", "No second folder", buffer, sizeof(buffer),
                                 ImGuiInputTextFlags_EnterReturnsTrue) ||
        ImGui::IsItemDeactivatedAfterEdit()) {
        s.sync_to = buffer;
        save_editor_settings();
    }
    style::item_tip(s.sync_to.empty() ? kSyncTip : s.sync_to.c_str());
    if (!s.sync_to.empty() && !fs::is_directory(fs::path(s.sync_to), ec))
        style::problem("No such folder: nothing will be copied.");
    for (const auto& [file, script] : generated_files()) {
        ImGui::PushID(file.c_str());
        style::warning("%s is generated by %s; regenerating will overwrite your edits.", file.c_str(), script.c_str());
        if (style::button(
                "Detach",
                {.tip = "Takes the mark out, so the file is the editor's from now on. The generator itself is "
                        "not changed: do not run it over this file again."})) {
            defer([file] {
                State& st = state();
                me::Document* d = doc();
                if (d == nullptr) return;
                for (int i = 0; i < me::Document::kFiles; ++i)
                    if (d->relative(i) == file) {
                        d->detach_generated(i);
                        st.status = file + ": the generator's mark goes with the next save";
                        return;
                    }
                // A model's mark is a file beside it.
                (void)me::backup_files(st.mod_root, {file + ".generated_by"}, st.keep_backups);
                std::error_code gone;
                fs::remove(st.mod_root / (file + ".generated_by"), gone);
                st.status = file + ": detached from its generator";
            });
        }
        ImGui::PopID();
    }
}

// --- pieces of the game, collision of a mesh, cameras ---

Result<void> hide_piece(const std::string& piece_key) {
    if (doc() == nullptr) return Result<void>::fail("no mod chosen");
    if (!piece_key.starts_with("game:")) return Result<void>::fail("select a piece of the game's cells");
    const Result<std::string> added = doc()->add_hidden(piece_key.substr(5));
    if (!added) return Result<void>::fail(added.error());
    state().status = "hidden " + piece_key.substr(5) + ": gone from the picture after the next save";
    return Result<void>::ok();
}

Result<std::string> collision_from_faces(int what) {
    State& s = state();
    MeshSession* session = edit_session();
    Frame frame;
    if (doc() == nullptr || session == nullptr || !item_frame(s.edit_key, &frame))
        return Result<std::string>::fail("open a mesh and select its faces");
    if (s.faces.empty()) return Result<std::string>::fail("select the faces to make collision of");
    const mesh::Mesh& m = session->history.mesh();
    int floors = 0, walls = 0;
    std::vector<std::string> made;
    doc()->begin("collision from faces");
    for (const int f : s.faces) {
        if (f < 0 || static_cast<std::size_t>(f) >= m.faces.size()) continue;
        const me::Vec3 normal = frame_turn(frame, mesh::face_normal(m, f));
        std::vector<me::Vec3> points;
        for (const int v : m.faces[static_cast<std::size_t>(f)].v)
            points.push_back(frame_to_world(frame, m.points[static_cast<std::size_t>(v)]));
        me::Vec3 lo = points[0], hi = points[0];
        for (const me::Vec3& p : points)
            for (int a = 0; a < 3; ++a) {
                lo[a] = std::min(lo[a], p[a]);
                hi[a] = std::max(hi[a], p[a]);
            }
        Result<std::string> added = Result<std::string>::fail("skipped");
        if (std::abs(normal[1]) > 0.9 && what != 2) {
            // A level face: a floor over its box (a floor of the game's collision is a rectangle).
            if (hi[0] - lo[0] < 0.05 || hi[2] - lo[2] < 0.05) continue;
            added = doc()->add_floor({lo[0], lo[2]}, {hi[0], hi[2]}, (lo[1] + hi[1]) * 0.5);
            if (added) give_ground_material(added.value());
            floors += added ? 1 : 0;
        } else if (std::abs(normal[1]) < 0.3 && what != 1) {
            // An upright face: a wall along its lowest edge, as tall as the face.
            me::Point a{points[0][0], points[0][2]}, b = a;
            double far = 0.0;
            for (const me::Vec3& p : points)
                for (const me::Vec3& q : points)
                    if (const double span = std::hypot(p[0] - q[0], p[2] - q[2]); span > far) {
                        far = span;
                        a = {p[0], p[2]};
                        b = {q[0], q[2]};
                    }
            if (far < 0.05) continue;
            added = doc()->add_wall({a, b}, lo[1]);
            walls += added ? 1 : 0;
        }
        if (added) made.push_back(added.value());
    }
    doc()->commit();
    if (made.empty()) return Result<std::string>::fail("no level or upright face in the selection");
    s.status = std::to_string(floors) + " floor" + (floors == 1 ? "" : "s") + " and " + std::to_string(walls) +
               " wall" + (walls == 1 ? "" : "s") + " from the selected faces";
    return Result<std::string>::ok(s.status);
}

Result<void> look_through(const std::string& key) {
    const me::Item* it = doc() != nullptr ? doc()->find(key) : nullptr;
    if (it == nullptr || it->kind != me::Kind::Camera || !it->has_place)
        return Result<void>::fail("select a fixed camera of the mod");
    // Without a point to keep in the picture the camera aims at the character: the middle of its zone stands in.
    me::Vec3 to = it->look_at ? *it->look_at : me::Vec3{it->position[0], it->position[1] + 1.0, it->position[2] + 1.0};
    if (!it->look_at && it->points.size() == 2)
        to = {(it->points[0][0] + it->points[1][0]) * 0.5, -1.0, (it->points[0][1] + it->points[1][1]) * 0.5};
    const double dx = to[0] - it->position[0], dy = to[1] - it->position[1], dz = to[2] - it->position[2];
    const double yaw = std::atan2(dx, dz) * 180.0 / std::numbers::pi;
    const double pitch = std::atan2(dy, std::hypot(dx, dz)) * 180.0 / std::numbers::pi;
    place_camera({it->position[0], it->position[1], it->position[2]}, yaw, pitch);
    state().status = "looking through " + it->id;
    return Result<void>::ok();
}

}  // namespace sh::tools::mapedit
