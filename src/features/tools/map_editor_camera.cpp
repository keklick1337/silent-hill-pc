// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The camera zones of a mod in the map editor (docs/modding/map-editor.md, "Cameras"): a zone drawn by two clicks
// and named, the presets of its behaviour, the rows of every key of its record, the handles of the camera's box,
// place and direction, the copy of one of the game's zones, the zones handed to the game as the document has them,
// and the look through the game's camera for a character standing at a point.

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <optional>
#include <string>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <vector>

#include <imgui.h>

#include "engine/camera/camera_path.h"
#include "engine/camera/game_camera.h"
#include "engine/devtools/tool_mode.h"
#include "engine/game_state/game_state.h"
#include "engine/log/sh_log.h"
#include "engine/maps/map_runtime.h"
#include "engine/world/game/character_world.h"
#include "features/tools/editor_style.h"
#include "features/tools/combo_row.h"
#include "features/tools/flow.h"
#include "features/tools/map_editor_internal.h"
#include "features/tools/tools_internal.h"
#include "formats/common/json.h"
#include "formats/convert/mapdata/mapdata.h"
#include "input/camera_style.h"

namespace sh::tools::mapedit {

namespace {

namespace cam = sh::camera;
using json::Value;

constexpr double kPi = std::numbers::pi;
constexpr Color kRoadColor{1.0f, 0.75f, 0.15f, 0.95f};
constexpr Color kShotColor{1.0f, 0.35f, 0.75f, 1.0f};
constexpr Color kOverlapColor{1.0f, 0.3f, 0.2f, 0.9f};
// The game frames a look through the camera lasts at most, and the still frames that end it sooner.
constexpr int kPreviewStill = 12;

Vec3 v3(const me::Vec3& a) { return {a[0], a[1], a[2]}; }
me::Vec3 a3(const Vec3& a) { return {a.x, a.y, a.z}; }

constexpr const char* kPresetIds[] = {"street", "room", "rail", "shot"};
constexpr const char* kPresetWords[] = {"Street: follows behind", "Room: from a corner", "Corridor: along a rail",
                                        "Fixed shot"};
constexpr const char* kPresetTips[] = {
    "The camera walks behind the character, anywhere inside the zone, as on the streets of the game.",
    "The camera stands in the corner of the zone nearest to the view and turns to the character, lower when he is far "
    "and higher when he is near.",
    "The camera rides a line along the middle of the zone a step and a half behind the character, always as high and "
    "turned the same way: along the line the way the view looks now.",
    "The camera stands where the view is now and keeps the view's direction: the picture does not move."};

constexpr const char* kMoves[] = {"Follows behind the character (0)", "Turns to him from its box (1)",
                                  "Keeps one direction (2)", "Over the shoulder (3)", "Through a door (4)"};
constexpr const char* kMoveY[] = {"The character's head (0)", "Low when he is far (1)", "High when he is far (2)",
                                  "Between the two heights (3)"};
constexpr const char* kSizes[] = {"Tiny, 1.8 m (0)", "Small, 2 m (1)", "Wide, 2.5 m (2)", "Outdoor, 2.5 m (3)"};
constexpr const char* kTypes[] = {"Road, the lowest (0)", "Effect, before roads (1)", "Event, first of all (2)",
                                  "Road, low (3)",        "Road, high (4)",           "Self view only (5)"};
constexpr const char* kTypeShort[] = {"road", "effect", "event", "road", "road", "road"};

struct FlagRow {
    int bit;
    const char* label;
    const char* tip;
};
constexpr FlagRow kFlags[] = {
    {2, "Cut in", "The camera jumps to its place when the zone engages, instead of gliding there."},
    {4, "Cut out", "The camera jumps away when the zone is left."},
    {8, "Never in front", "A follow camera does not swing round to face the character."},
    {16, "Limit the look up", "The aim does not rise over the zone's top while the character looks far."},
    {32, "No enemy near", "The zone engages only while no enemy is near."},
    {64, "An enemy near", "The zone engages only while an enemy is near."},
    {128, "Joins its neighbours", "Zones of one kind with this switch on work as one road between them."}};

// The keys of a zone's behaviour: a preset replaces them all.
constexpr const char* kBehaviourKeys[] = {"road_area",      "flags",       "area_size",   "road_type",
                                          "move_y",         "camera_move", "road_max_y",  "road_min_y",
                                          "watch_offset_y", "lens_flare",  "fix_angle_x", "fix_angle_y"};

void put(char* to, std::size_t cap, const std::string& text) { std::snprintf(to, cap, "%s", text.c_str()); }

Value real(double v) { return Value::from_real(std::round(v * 10000.0) / 10000.0 + 0.0); }

Value area_value(const std::array<double, 4>& box) {
    Value list = Value::empty_array();
    for (const double v : box) list.array_mut().push_back(real(v));
    return list;
}

// Degrees to the record's angle (256 a turn, -128..127) and back.
int angle_units(double degrees) {
    int units = static_cast<int>(std::lround(degrees * 256.0 / 360.0)) % 256;
    if (units > 127) units -= 256;
    if (units < -128) units += 256;
    return units;
}
double angle_degrees(int units) { return units * 360.0 / 256.0; }

double number_of(const me::Item& it, std::string_view key, double fallback) {
    for (const auto& [name, value] : it.numbers)
        if (name == key) return value;
    return fallback;
}

// The zone as the game has it now (the document's zones are handed over on every change).
const sh::maps::ModCameraInfo* live(const std::string& id) {
    for (const sh::maps::ModCameraInfo& c : sh::maps::map_runtime().mod_cameras())
        if (c.id == id && !c.removed) return &c;
    return nullptr;
}

// Every number of a zone's behaviour, as the game reads the record (a key left out has the engine's value).
struct Shape {
    std::array<double, 4> road{};
    int flags = 0, area_size = 2, road_type = 0, move_y = 0, camera_move = 0, lens_flare = 0, angle_x = 0, angle_y = 0;
    double max_y = 6.0, min_y = -6.0, watch = -0.6875;
};

Shape shape_of(const cam::CameraRoad& r) {
    Shape s;
    s.road = {r.road_area.min_x / 16.0, r.road_area.max_x / 16.0, r.road_area.min_z / 16.0, r.road_area.max_z / 16.0};
    s.flags = r.flags;
    s.area_size = static_cast<int>(r.area_size);
    s.road_type = static_cast<int>(r.road_type);
    s.move_y = r.move_y_type;
    s.camera_move = static_cast<int>(r.camera_move);
    s.lens_flare = r.lens_flare;
    s.angle_x = r.fix_angle_x;
    s.angle_y = r.fix_angle_y;
    s.max_y = r.road_max_y / 16.0;
    s.min_y = r.road_min_y / 16.0;
    s.watch = r.watch_offset_y / 16.0;
    return s;
}

Shape shape_of(const me::Item& it) {
    if (const sh::maps::ModCameraInfo* c = live(it.id)) return shape_of(c->road);
    Shape s;
    const bool fixed = it.detail == "fixed";
    if (it.points.size() == 2) s.road = {it.points[0][0], it.points[1][0], it.points[0][1], it.points[1][1]};
    if (it.road) s.road = *it.road;
    s.flags = static_cast<int>(number_of(it, "flags", 0));
    s.area_size = static_cast<int>(number_of(it, "area_size", fixed ? 1 : 2));
    s.road_type = static_cast<int>(number_of(it, "road_type", fixed ? 2 : 0));
    s.move_y = static_cast<int>(number_of(it, "move_y", 0));
    s.camera_move = static_cast<int>(number_of(it, "camera_move", 0));
    s.lens_flare = static_cast<int>(number_of(it, "lens_flare", 0));
    s.angle_x = static_cast<int>(number_of(it, "fix_angle_x", 0));
    s.angle_y = static_cast<int>(number_of(it, "fix_angle_y", 0));
    s.max_y = number_of(it, "road_max_y", 6.0);
    s.min_y = number_of(it, "road_min_y", -6.0);
    s.watch = number_of(it, "watch_offset_y", fixed ? -1.0 : -0.6875);
    return s;
}

int priority_of(int road_type) { return road_type == 2 ? 2 : road_type == 1 ? 1 : 0; }

// A mod's own "priority" number: of the zones the character stands on the largest wins, before the kind.
int rank_of(const me::Item& it) { return static_cast<int>(number_of(it, "priority", 0)); }

// Who has the ground two zones share: 1 the first, -1 the second, 0 neither (the nearer ground, the one in force).
int winner(int rank_a, int type_a, int rank_b, int type_b) {
    if (rank_a != rank_b) return rank_a > rank_b ? 1 : -1;
    const int a = priority_of(type_a), b = priority_of(type_b);
    return a == b ? 0 : a > b ? 1 : -1;
}

std::int32_t q12_of(double metres) { return static_cast<std::int32_t>(metres * 4096.0); }

// A path as the game has it: the same whole numbers, so the line drawn is the line the camera goes by.
cam::PathShot path_shot(const me::Item& it) {
    std::vector<cam::Vec3> points;
    for (const me::Vec3& p : it.outline) points.push_back({q12_of(p[0]), q12_of(p[1]), q12_of(p[2])});
    cam::PathShot shot;
    shot.line = cam::path_line(points, number_of(it, "smooth", 1) != 0);
    shot.behind = q12_of(number_of(it, "behind", 0));
    shot.look_along = number_of(it, "look_along", 0) != 0;
    return shot;
}

me::Vec3 metres_of(const cam::Vec3& v) { return {v.x / 4096.0, v.y / 4096.0, v.z / 4096.0}; }

std::string behaviour_words(const me::Item& it, const Shape& s) {
    if (it.detail == "fixed") return it.look_at ? "stands still, keeps a point in the picture" : "stands still";
    if (it.detail == "off") return "switches a zone of the map off";
    if (it.detail == "path") return "on a path of " + std::to_string(it.outline.size()) + " points";
    const bool point = s.road[0] == s.road[1] && s.road[2] == s.road[3];
    const bool line = !point && (s.road[0] == s.road[1] || s.road[2] == s.road[3]);
    switch (s.camera_move) {
        case 0:
            return "follows behind";
        case 1:
            return point ? "from one place, turns to the character" : "inside its box, turns to the character";
        case 2:
            return point ? "a still shot" : line ? "along a rail" : "one direction, inside its box";
        case 3:
            return "over the shoulder";
        case 4:
            return "through a door";
        default:
            return "move " + std::to_string(s.camera_move);
    }
}

// --- presets ---

struct Shot {
    me::Vec3 eye{};
    double yaw = 0.0, pitch = 0.0;  // degrees; pitch + looks down, as the editor's view
};

Shot view_shot() {
    Shot s;
    s.eye = a3(camera_position());
    camera_angles(&s.yaw, &s.pitch);
    return s;
}

// The record of a preset over the rectangle (min x, max x, min z, max z), on ground at the height `ground`.
Value preset_record(int preset, const std::array<double, 4>& zone, double ground, const Shot& shot) {
    Value r = Value::empty_object();
    r.set("kind", Value::from_string("zone"));
    r.set("switch_area", area_value(zone));
    const auto whole = [&r](const char* key, int v) { r.set(key, Value::from_integer(v)); };
    const double mid_x = (zone[0] + zone[1]) * 0.5, mid_z = (zone[2] + zone[3]) * 0.5;
    switch (preset) {
        case 1: {
            // The corner nearest to the view, a little inside the zone.
            const double x = std::abs(shot.eye[0] - zone[0]) < std::abs(shot.eye[0] - zone[1]) ? zone[0] : zone[1];
            const double z = std::abs(shot.eye[2] - zone[2]) < std::abs(shot.eye[2] - zone[3]) ? zone[2] : zone[3];
            const double in_x = x + (mid_x > x ? 1.2 : -1.2), in_z = z + (mid_z > z ? 1.2 : -1.2);
            const double across = std::atan2(mid_x - in_x, mid_z - in_z) * 180.0 / kPi;
            r.set("road_area", area_value({in_x, in_x, in_z, in_z}));
            whole("camera_move", 1);
            whole("move_y", 1);
            whole("area_size", 0);
            whole("flags", 6);
            r.set("road_max_y", real(ground - 1.4));
            r.set("road_min_y", real(ground - 2.4));
            r.set("watch_offset_y", real(-1.0));
            whole("fix_angle_x", angle_units(across - 60.0));
            whole("fix_angle_y", angle_units(across + 60.0));
            break;
        }
        case 2: {
            // As on the rails of the game's corridors: one height, one turn and one tilt, only the place moves. A
            // camera that turns to the character here (camera_move 1, move_y 1) tilts and sinks with his every step.
            const bool along_x = zone[1] - zone[0] >= zone[3] - zone[2];
            r.set("road_area", area_value(along_x ? std::array<double, 4>{zone[0], zone[1], mid_z, mid_z}
                                                  : std::array<double, 4>{mid_x, mid_x, zone[2], zone[3]}));
            whole("camera_move", 2);
            whole("move_y", 3);
            whole("area_size", 1);
            whole("road_type", 2);
            whole("flags", 6);
            r.set("road_max_y", real(ground - 2.4));
            r.set("road_min_y", real(ground - 2.4));
            r.set("watch_offset_y", real(-1.0));
            const double view = shot.yaw * kPi / 180.0;
            const bool forward = (along_x ? std::sin(view) : std::cos(view)) >= 0.0;
            whole("fix_angle_x", angle_units(-30.0));
            whole("fix_angle_y", angle_units(along_x ? (forward ? 90.0 : -90.0) : (forward ? 0.0 : 180.0)));
            break;
        }
        case 3:
            r.set("road_area", area_value({shot.eye[0], shot.eye[0], shot.eye[2], shot.eye[2]}));
            whole("camera_move", 2);
            whole("move_y", 3);
            whole("area_size", 1);
            whole("road_type", 2);
            whole("flags", 6);
            r.set("road_max_y", real(shot.eye[1]));
            r.set("road_min_y", real(shot.eye[1]));
            r.set("watch_offset_y", real(-1.0));
            whole("fix_angle_x", angle_units(-shot.pitch));
            whole("fix_angle_y", angle_units(shot.yaw));
            break;
        default:
            whole("camera_move", 0);
            whole("move_y", 0);
            whole("area_size", 2);
            whole("flags", 16);
            r.set("road_max_y", real(ground + 6.0));
            r.set("road_min_y", real(ground - 6.0));
            r.set("watch_offset_y", real(0.5));
            break;
    }
    return r;
}

int preset_index(const std::string& id) {
    for (int i = 0; i < 4; ++i)
        if (id == kPresetIds[i]) return i;
    return -1;
}

double ground_near(double x, double z) {
    if (const std::optional<double> y = ground_height(x, z)) return *y;
    return last_pick().hit ? last_pick().point.y : 0.0;
}

// Gives a zone that is there the behaviour of a preset; its name, its place and its conditions stay.
Result<void> apply_preset(const me::Item& it, int preset) {
    if (it.points.size() != 2) return Result<void>::fail("the zone has no box of its own");
    me::Document& d = *doc();
    const std::array<double, 4> zone{it.points[0][0], it.points[1][0], it.points[0][1], it.points[1][1]};
    const Value record =
        preset_record(preset, zone, ground_near((zone[0] + zone[1]) * 0.5, (zone[2] + zone[3]) * 0.5), view_shot());
    const std::string key = it.key;
    d.begin_group(std::string("preset ") + kPresetIds[preset]);
    Result<void> done = d.set_camera_kind(key, "zone", {});
    for (const char* gone : kBehaviourKeys)
        if (done) done = d.erase_field(key, gone);
    for (const auto& [name, value] : record.members()) {
        if (!done || name == "kind" || name == "switch_area") continue;
        if (name == "road_area") {
            const std::vector<Value>& a = value.array();
            done = d.set_area(key, "road_area", {a[0].number(), a[1].number(), a[2].number(), a[3].number()});
        } else {
            done = d.set_number(key, name, value.number());
        }
    }
    d.end_group();
    return done;
}

// --- the game's own zones ---

std::string base_words(int index, const cam::CameraRoad& r) {
    const Shape s = shape_of(r);
    const sh::maps::MapRuntime& map = sh::maps::map_runtime();
    const double x = (r.switch_area.min_x + r.switch_area.max_x) / 32.0;
    const double z = (r.switch_area.min_z + r.switch_area.max_z) / 32.0;
    const int room = map.has_rooms() ? map.room_at(static_cast<int>(x * 4096.0), static_cast<int>(z * 4096.0)) : 0;
    me::Item none;
    none.detail = "zone";
    char text[200];
    std::snprintf(text, sizeof text, "%d: %s, %s; room %d, at %.0f, %.0f", index, behaviour_words(none, s).c_str(),
                  kTypeShort[std::clamp(s.road_type, 0, 5)], room, x, z);
    return text;
}

Value base_record(const cam::CameraRoad& r, const me::Point& shift, double lift) {
    const Shape s = shape_of(r);
    Value v = Value::empty_object();
    v.set("kind", Value::from_string("zone"));
    v.set("switch_area", area_value({r.switch_area.min_x / 16.0 + shift[0], r.switch_area.max_x / 16.0 + shift[0],
                                     r.switch_area.min_z / 16.0 + shift[1], r.switch_area.max_z / 16.0 + shift[1]}));
    v.set("road_area",
          area_value({s.road[0] + shift[0], s.road[1] + shift[0], s.road[2] + shift[1], s.road[3] + shift[1]}));
    // Bit 0 ends the map's own list; a mod's zone does not carry it.
    v.set("flags", Value::from_integer(s.flags & ~1));
    v.set("area_size", Value::from_integer(s.area_size));
    v.set("road_type", Value::from_integer(s.road_type));
    v.set("move_y", Value::from_integer(s.move_y));
    v.set("camera_move", Value::from_integer(s.camera_move));
    v.set("road_max_y", real(s.max_y + lift));
    v.set("road_min_y", real(s.min_y + lift));
    v.set("watch_offset_y", real(s.watch));
    v.set("lens_flare", Value::from_integer(s.lens_flare));
    v.set("fix_angle_x", Value::from_integer(s.angle_x));
    v.set("fix_angle_y", Value::from_integer(s.angle_y));
    return v;
}

// --- the window of a new zone ---

struct Asking {
    bool open = false;
    std::array<double, 4> zone{};
    double ground = 0.0;
    char name[96] = "";
    int preset = 0;
    std::string error;
};
Asking s_ask;
bool s_armed = false;
char s_rename[96] = "";
std::string s_rename_of;
int s_copy_choice = -1;

std::string free_name(const char* base) {
    for (int n = 1;; ++n) {
        const std::string name = std::string(base) + "_" + std::to_string(n);
        if (doc()->find("camera:" + state().mod_id + ":" + name) == nullptr) return name;
    }
}

void test_zone(const me::Item& it);

void added(const Result<std::string>& made, const char* what) {
    if (made) {
        set_tool(Tool::Move);
        select({made.value()});
        state().layers.cameras = true;
        show_panel("mapedit.cameras");
        // The new zone is tried at once: the player stands in it and the Camera view shows its picture.
        if (const me::Item* it = doc()->find(made.value())) test_zone(*it);
        state().status = std::string(what) + " " + made.value() +
                         ": the Camera view shows it with the player in its middle; its rows are in the Cameras tab";
    } else {
        tell_failed(made.error());
    }
}

void draw_asking() {
    if (!s_ask.open) return;
    if (doc() == nullptr) {
        s_ask.open = false;
        return;
    }
    style::centre_next_dialog();
    bool open = true;
    if (ImGui::Begin("New camera zone###mapedit_ask_camera", &open,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        // The width the rows share.
        ImGui::Dummy(ImVec2(style::px(340), 0.0f));
        style::row("Name", ("\"" + state().mod_id + ":<name>\": small Latin letters, digits and _").c_str());
        ImGui::InputText("##name", s_ask.name, sizeof(s_ask.name));
        style::row("Behaviour");
        ImGui::Combo("##behaviour", &s_ask.preset, kPresetWords, 4);
        style::note("%s", kPresetTips[s_ask.preset]);
        style::note("Every number of it is in the Cameras tab afterwards.");
        if (!s_ask.error.empty()) style::problem("%s", s_ask.error.c_str());
        const style::Answer answer = style::dialog_buttons("Create");
        if (answer == style::Answer::Accept || ImGui::IsKeyPressed(ImGuiKey_Enter, false)) {
            const auto made =
                add_camera_preset(kPresetIds[s_ask.preset], s_ask.zone, s_ask.ground, s_ask.name, std::nullopt);
            if (made) {
                added(made, "added");
                s_ask.open = false;
            } else {
                s_ask.error = made.error();
            }
        }
        if (answer == style::Answer::Cancel) s_ask.open = false;
    }
    ImGui::End();
    if (!open) s_ask.open = false;
}

// --- rows ---

int s_row_gesture = 0;

// Written out under every row, or (the Cameras tab's short rows) only shown over it.
bool s_hints = false;
void explain(const char* text) {
    if (s_hints && text != nullptr && text[0] != '\0') style::note("%s", text);
}

// Rows with an explanation. The steps of one drag of a number fold into one of the undo list.
bool drag_row(const char* label, double* v, float speed, const char* format, const char* tip) {
    const bool changed = style::number_row(label, v, speed, format, tip);
    if (ImGui::IsItemActivated()) s_row_gesture = next_gesture();
    explain(tip);
    return changed;
}
bool tick_row(const char* label, bool* v, const char* tip) {
    const bool changed = style::check_row(label, v, tip);
    explain(tip);
    return changed;
}
bool pick_row(const char* label, int* v, const char* const* items, int count, const char* tip) {
    style::row(label, tip);
    ImGui::PushID(label);
    const bool changed = ImGui::Combo("##value", v, items, count);
    ImGui::PopID();
    style::item_tip(items[std::clamp(*v, 0, count - 1)]);
    explain(tip);
    return changed;
}
// A button as wide as the panel.
bool wide_button(const char* label, style::ButtonLook look) {
    look.width = -1.0f;
    const bool pressed = style::button(label, look);
    explain(look.tip);
    return pressed;
}

void report(const Result<void>& done) {
    if (!done) tell_failed(done.error());
}

void set_number(const me::Item& it, const char* key, double value, bool dragged = false) {
    me::Document& d = *doc();
    d.begin("set", dragged ? s_row_gesture : 0);
    report(d.set_number(it.key, key, value));
    d.commit();
}

void set_box(const me::Item& it, const char* key, const std::array<double, 4>& box) {
    me::Document& d = *doc();
    d.begin("set", s_row_gesture);
    report(d.set_area(it.key, key, box));
    d.commit();
}

void name_row(const me::Item& it) {
    if (s_rename_of != it.key) {
        s_rename_of = it.key;
        put(s_rename, sizeof(s_rename), it.id);
    }
    const std::string tip =
        "\"" + state().mod_id + ":<name>\": small Latin letters, digits and _; Enter in the field does the same.";
    style::row("Name", tip.c_str());
    const bool entered = ImGui::InputText("##name", s_rename, sizeof(s_rename), ImGuiInputTextFlags_EnterReturnsTrue);
    bool go = entered;
    if (it.id != s_rename) {
        style::row("##rename");
        go = style::button("Rename", {.key = "Enter", .tip = tip.c_str(), .width = -1.0f}) || go;
    }
    if (go && it.id != s_rename) {
        const Result<std::string> done = doc()->rename(it.key, s_rename);
        if (done) {
            s_rename_of = done.value();
            select({done.value()});
            state().status = "renamed to " + std::string(s_rename);
        } else {
            tell_failed(done.error());
        }
    }
}

bool box_rows(const char* id, std::array<double, 4>* box, const char* tip) {
    bool changed = false;
    static constexpr const char* kEnds[2] = {"lo", "hi"};
    static constexpr const char* kNames[2] = {"From", "To"};
    ImGui::PushID(id);
    for (std::size_t end = 0; end < 2; ++end) {
        double p[2] = {(*box)[end], (*box)[2 + end]};
        ImGui::PushID(kEnds[end]);
        style::row(kNames[end], tip);
        if (style::axis_fields("##end", p, 2, static_cast<float>(state().step * 0.2), "%.3f", true, 0,
                               ImGui::GetContentRegionAvail().x)) {
            (*box)[end] = p[0], (*box)[2 + end] = p[1];
            changed = true;
        }
        if (ImGui::IsItemActivated()) s_row_gesture = next_gesture();
        ImGui::PopID();
    }
    ImGui::PopID();
    explain(tip);
    return changed && (*box)[0] <= (*box)[1] && (*box)[2] <= (*box)[3];
}

struct Overlap {
    std::string name;
    int priority = 0;
    int rank = 0;
};

bool boxes_meet(const std::array<double, 4>& a, const std::array<double, 4>& b) {
    return a[0] < b[1] && b[0] < a[1] && a[2] < b[3] && b[2] < a[3];
}

std::array<double, 4> switch_box(const me::Item& it) {
    return {it.points[0][0], it.points[1][0], it.points[0][1], it.points[1][1]};
}

std::vector<Overlap> overlaps_of(const me::Item& it) {
    std::vector<Overlap> out;
    if (it.points.size() != 2) return out;
    const std::array<double, 4> mine = switch_box(it);
    for (const me::Item& other : doc()->items()) {
        if (other.kind != me::Kind::Camera || other.key == it.key || other.points.size() != 2) continue;
        if (boxes_meet(mine, switch_box(other)))
            out.push_back({other.id, priority_of(shape_of(other).road_type), rank_of(other)});
    }
    const std::vector<cam::CameraRoad>& base = sh::maps::map_runtime().camera_zones();
    for (std::size_t i = 0; i < base.size(); ++i) {
        const cam::Area& a = base[i].switch_area;
        if ((base[i].flags & 1) != 0) break;
        if (boxes_meet(mine, {a.min_x / 16.0, a.max_x / 16.0, a.min_z / 16.0, a.max_z / 16.0}))
            out.push_back({"the map's zone " + std::to_string(i), priority_of(static_cast<int>(base[i].road_type)), 0});
    }
    return out;
}

void overlap_rows(const me::Item& it, const Shape& s) {
    const std::vector<Overlap> over = overlaps_of(it);
    if (over.empty()) {
        style::note("No other zone covers its ground: inside it this camera is the one.");
        return;
    }
    for (const Overlap& o : over) {
        const int won = winner(o.rank, o.priority, rank_of(it), s.road_type);
        const char* who = won > 0   ? "wins where both are"
                          : won < 0 ? "gives way to this one"
                                    : "same priority: the nearer ground, the one entered first stays";
        ImGui::BulletText("%s (%s, priority %d): %s", o.name.c_str(), kTypeShort[o.priority], o.rank, who);
    }
}

// --- the look through the game's camera ---

// The picture and the camera come from the Camera view's preview (map_editor_camview.cpp): this only puts the
// player's marker and notes when the preview's camera has come to rest. The editor's own view is
// never moved by it: only the button that says so does that, at once.
struct Preview {
    bool on = false;
    int phase = 0;  // 0 waits for the preview to show the player there, 1 its camera travels, 2 holds
    int still = 0;
    double since = 0.0;  // when the preview was asked for its shot, seconds
    me::Vec3 at{};
    double facing = 0.0;
    me::Vec3 eye{}, last_eye{};
    double yaw = 0.0, pitch = 0.0;
    std::string zone, problem;
};
Preview s_preview;

std::string zone_in_force() {
    std::string zone;
    return camview_report(nullptr, &zone, nullptr) ? zone : std::string("the Camera view is not running");
}

bool read_game_camera() {
    CameraShotView shot;
    if (!camview_report(&shot, &s_preview.zone, nullptr)) return false;
    s_preview.eye = shot.eye;
    s_preview.yaw = shot.yaw;
    s_preview.pitch = shot.pitch;
    return true;
}

void end_preview() { s_preview.on = false; }

void preview_rows(const me::Item& it) {
    if (sh::input::is_alternate_camera(sh::input::camera_styles().style()))
        style::warning(
            "The game is set to the %s camera (config control_style): it turns with the mouse and does not use camera "
            "zones. Zones work in the classic style.",
            sh::input::camera_style_id(sh::input::camera_styles().style()));
    static double facing = 0.0;
    if (wide_button(
            "Show its shot in the Camera view",
            {.icon = Icon::Camera,
             .tip = "Puts the player's marker in the zone (at the last clicked point of it, else in its middle) "
                    "and opens the Camera view, which shows what the game's camera shows for him there. Your "
                    "own view stays where it is."})) {
        me::Vec3 at{(it.points[0][0] + it.points[1][0]) * 0.5, 0.0, (it.points[0][1] + it.points[1][1]) * 0.5};
        const Pick& pick = last_pick();
        if (pick.hit && pick.point.x >= it.points[0][0] && pick.point.x <= it.points[1][0] &&
            pick.point.z >= it.points[0][1] && pick.point.z <= it.points[1][1])
            at = a3(pick.point);
        report(camera_preview(at, facing));
    }
    if (style::number_row("He faces", &facing, 1.0f, "%.0f\xC2\xB0",
                          "0 is +z, 90 is +x. A follow camera goes behind his back.") &&
        s_preview.on)
        report(camera_preview(s_preview.at, facing));
    if (s_preview.on) {
        char at[64];
        std::snprintf(at, sizeof(at), "%.2f, %.2f", s_preview.at[0], s_preview.at[2]);
        style::value_row("Character at", at);
        style::value_row("Camera", s_preview.phase < 2 ? "travelling..." : s_preview.zone);
        if (wide_button("Play from here##preview",
                        {.icon = Icon::Play,
                         .tip = "Starts the game at this place, facing the same way: the game shows this picture."}))
            play_from(s_preview.at, true);
        play_switches(true);
    }
    CameraShotView now;
    const bool runs = camview_report(&now, nullptr, nullptr);
    if (wide_button("Move my view to the game's camera",
                    {.tip = "Puts the editor's view where the Camera view's camera stands now, at once. Nothing else "
                            "moves your view.",
                     .blocked = runs ? nullptr : "The Camera view is not running."}))
        place_camera(v3(now.eye), now.yaw, now.pitch);
}

// --- handles ---

struct Grab {
    int what = 0;  // 1 a corner of the road box, 2 an edge, 3 the whole box, 4 the camera, 5 its look point, 6 the shot
    int index = 0;
    std::string key;
    std::array<double, 4> road{};
    me::Vec3 from{}, was{};
    int gesture = 0;
};
Grab s_grab;

// Where a zone is drawn, dragged and clicked: the floor under its middle (asked again twice a second).
double level_at(const std::string& key, double x, double z) {
    struct Kept {
        int frame = -1000;
        double y = 0.0;
    };
    static std::unordered_map<std::string, Kept> kept;
    Kept& k = kept[key];
    if (const int now = ImGui::GetFrameCount(); now - k.frame > 30) {
        k.frame = now;
        const std::optional<double> ground = ground_height(x, z);
        k.y = ground ? *ground : 0.0;
    }
    return k.y;
}

double zone_level(const me::Item& it) {
    if (it.points.size() != 2) return 0.0;
    return level_at(it.key, (it.points[0][0] + it.points[1][0]) * 0.5, (it.points[0][1] + it.points[1][1]) * 0.5);
}

me::Vec3 shot_direction(const Shape& s) {
    const double yaw = angle_degrees(s.angle_y) * kPi / 180.0, pitch = angle_degrees(s.angle_x) * kPi / 180.0;
    return {std::sin(yaw) * std::cos(pitch), -std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
}

// The middle of the camera's box at the height the camera keeps there.
me::Vec3 camera_middle(const Shape& s) {
    return {(s.road[0] + s.road[1]) * 0.5, (s.max_y + s.min_y) * 0.5, (s.road[2] + s.road[3]) * 0.5};
}

// The point of a path last touched: the one the rows delete.
std::string s_path_of;
int s_path_point = -1;

// The far frame of a camera's picture, drawn kFrameReach from it: its middle, the way to its right side and up, and
// its half sizes (the picture is 320 by 240 at the projection distance).
constexpr double kFrameReach = 2.0;
struct ViewFrame {
    me::Vec3 centre{}, right{}, up{};
    double half_width = 0.0, half_height = 0.0;
};

std::optional<ViewFrame> view_frame(const me::Vec3& eye, const me::Vec3& aim, double projection) {
    const me::Vec3 dir{aim[0] - eye[0], aim[1] - eye[1], aim[2] - eye[2]};
    const double flat = std::hypot(dir[0], dir[2]), far = std::hypot(flat, dir[1]);
    if (far < 1e-6 || projection < 1.0) return std::nullopt;
    const me::Vec3 f{dir[0] / far, dir[1] / far, dir[2] / far};
    ViewFrame out;
    out.right = flat < 1e-6 ? me::Vec3{1, 0, 0} : me::Vec3{dir[2] / flat, 0.0, -dir[0] / flat};
    out.up = {f[1] * out.right[2] - f[2] * out.right[1], f[2] * out.right[0] - f[0] * out.right[2],
              f[0] * out.right[1] - f[1] * out.right[0]};
    out.centre = {eye[0] + f[0] * kFrameReach, eye[1] + f[1] * kFrameReach, eye[2] + f[2] * kFrameReach};
    out.half_width = kFrameReach * 160.0 / projection;
    out.half_height = kFrameReach * 120.0 / projection;
    return out;
}

// Where a fixed camera looks in the editor's picture: its own point, else a character in the middle of its ground.
me::Vec3 fixed_aim(const me::Item& it) {
    if (it.look_at) return *it.look_at;
    if (it.points.size() != 2) return {it.position[0], it.position[1], it.position[2] + 1.0};
    return {(it.points[0][0] + it.points[1][0]) * 0.5, zone_level(it) - 1.0, (it.points[0][1] + it.points[1][1]) * 0.5};
}

double fixed_lens(const me::Item& it) { return number_of(it, "projection", 224); }

bool handles(Draw3D& d, const me::Item& it) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse && !io.KeyAlt;
    const Shape s = shape_of(it);
    bool taken = false;
    const auto grab = [&](int what, int index, const me::Vec3& at) {
        s_grab = Grab{what, index, it.key, s.road, at, at, next_gesture()};
        taken = true;
    };
    if (it.detail == "fixed" && it.has_place) {
        d.knob(v3(it.position), 9.0f, kShotColor);
        if (click && near_pointer(v3(it.position), 11.0f)) grab(4, 0, it.position);
        if (it.look_at) {
            d.knob(v3(*it.look_at), 8.0f, kRoadColor);
            if (click && !taken && near_pointer(v3(*it.look_at), 11.0f)) grab(5, 0, *it.look_at);
        }
        // The lens: the knob on the side of the picture's frame; pulled out it widens the view.
        if (const std::optional<ViewFrame> frame = view_frame(it.position, fixed_aim(it), fixed_lens(it))) {
            const me::Vec3 side{frame->centre[0] + frame->right[0] * frame->half_width,
                                frame->centre[1] + frame->right[1] * frame->half_width,
                                frame->centre[2] + frame->right[2] * frame->half_width};
            d.knob(v3(side), 7.0f, kShotColor);
            if (click && !taken && near_pointer(v3(side), 10.0f)) grab(9, 0, side);
        }
        return taken;
    }
    if (it.detail == "path") {
        const std::vector<me::Vec3>& points = it.outline;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const bool chosen = s_path_of == it.key && s_path_point == static_cast<int>(i);
            d.knob(v3(points[i]), chosen ? 11.0f : 9.0f, chosen ? selected_color() : kShotColor);
            if (click && !taken && near_pointer(v3(points[i]), 11.0f)) {
                grab(10, static_cast<int>(i), points[i]);
                s_path_of = it.key, s_path_point = static_cast<int>(i);
            }
        }
        // A small knob in the middle of each span: a click puts a point there and holds it.
        for (std::size_t i = 0; i + 1 < points.size() && !taken; ++i) {
            const me::Vec3 mid{(points[i][0] + points[i + 1][0]) * 0.5, (points[i][1] + points[i + 1][1]) * 0.5,
                               (points[i][2] + points[i + 1][2]) * 0.5};
            d.knob(v3(mid), 5.0f, kRoadColor);
            if (!click || !near_pointer(v3(mid), 9.0f) || points.size() >= 64) continue;
            std::vector<me::Vec3> more = points;
            more.insert(more.begin() + static_cast<std::ptrdiff_t>(i) + 1, mid);
            grab(10, static_cast<int>(i) + 1, mid);
            doc()->begin("path point", s_grab.gesture);
            report(doc()->set_path(it.key, more));
            doc()->commit();
            s_path_of = it.key, s_path_point = static_cast<int>(i) + 1;
        }
        return taken;
    }
    if (it.detail != "zone" || !it.road) return false;
    const double y = zone_level(it);
    const double x0 = s.road[0], x1 = s.road[1], z0 = s.road[2], z1 = s.road[3];
    const me::Vec3 mid{(x0 + x1) * 0.5, y, (z0 + z1) * 0.5};
    // A box that is a point or a line is moved whole by its middle; its ends are the edges.
    d.knob(v3(mid), 9.0f, kRoadColor);
    if (click && near_pointer(v3(mid), 11.0f)) grab(3, 0, mid);
    const me::Vec3 edges[4] = {{x0, y, mid[2]}, {x1, y, mid[2]}, {mid[0], y, z0}, {mid[0], y, z1}};
    for (int i = 0; i < 4; ++i) {
        const bool flat = i < 2 ? z0 == z1 && x0 == x1 : x0 == x1 && z0 == z1;
        if (flat) continue;
        d.knob(v3(edges[i]), 6.0f, kRoadColor);
        if (click && !taken && near_pointer(v3(edges[i]), 10.0f)) grab(2, i, edges[i]);
    }
    if (x0 != x1 && z0 != z1) {
        const me::Vec3 corners[4] = {{x0, y, z0}, {x1, y, z0}, {x1, y, z1}, {x0, y, z1}};
        for (int i = 0; i < 4; ++i) {
            d.knob(v3(corners[i]), 7.0f, kRoadColor);
            if (click && !taken && near_pointer(v3(corners[i]), 10.0f)) grab(1, i, corners[i]);
        }
    }
    if (s.camera_move == 2) {
        const me::Vec3 from = camera_middle(s);
        const me::Vec3 dir = shot_direction(s);
        const me::Vec3 tip{from[0] + dir[0] * 2.5, from[1] + dir[1] * 2.5, from[2] + dir[2] * 2.5};
        d.knob(v3(tip), 8.0f, kShotColor);
        if (click && !taken && near_pointer(v3(tip), 11.0f)) grab(6, 0, tip);
    }
    // The two heights the camera keeps between, where its rule names them: dragged up and down.
    if ((s.move_y != 0 || s.camera_move == 2) && std::abs(s.max_y) < 60.0 && std::abs(s.min_y) < 60.0) {
        const me::Vec3 low{x0, s.max_y, z0}, high{x1, s.min_y, z1};
        // One height on one point (a still shot): the two knobs are one, and it carries both numbers.
        const bool one = x0 == x1 && z0 == z1 && s.min_y == s.max_y;
        d.knob(v3(high), 7.0f, kRoadColor);
        d.label(v3(high), one ? "height" : "road_min_y", kRoadColor, kChosenLabel);
        if (click && !taken && near_pointer(v3(high), 10.0f)) grab(7, one ? 1 : 0, high);
        if (!one) {
            d.knob(v3(low), 7.0f, kRoadColor);
            d.label(v3(low), "road_max_y", kRoadColor, kChosenLabel);
            if (click && !taken && near_pointer(v3(low), 10.0f)) grab(8, 0, low);
        }
    }
    return taken;
}

void drag_grab() {
    const me::Item* it = doc()->find(s_grab.key);
    if (it == nullptr) {
        s_grab = {};
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    me::Document& d = *doc();
    const auto level = [](double y) { return pointer_on_level(y); };
    if (s_grab.what <= 3) {
        const std::optional<me::Vec3> at = level(s_grab.from[1]);
        if (!at) return;
        std::array<double, 4> box = s_grab.road;
        const double x = snap_length((*at)[0]), z = snap_length((*at)[2]);
        if (s_grab.what == 1) {
            box[s_grab.index == 0 || s_grab.index == 3 ? 0 : 1] = x;
            box[s_grab.index < 2 ? 2 : 3] = z;
        } else if (s_grab.what == 2) {
            box[static_cast<std::size_t>(s_grab.index)] = s_grab.index < 2 ? x : z;
        } else {
            const double by_x = snap_length((*at)[0] - s_grab.from[0]), by_z = snap_length((*at)[2] - s_grab.from[2]);
            box = {box[0] + by_x, box[1] + by_x, box[2] + by_z, box[3] + by_z};
        }
        d.begin("camera box", s_grab.gesture);
        report(d.set_area(s_grab.key, "road_area", box));
        d.commit();
        return;
    }
    if (s_grab.what == 4 || s_grab.what == 5) {
        me::Vec3 to = s_grab.was;
        if (io.KeyCtrl) {
            // Ctrl: up and down only.
            if (const std::optional<double> along = pointer_on_axis(s_grab.from, {0, -1, 0}))
                to[1] = s_grab.from[1] - snap_length(*along);
        } else if (const std::optional<me::Vec3> at = level(s_grab.was[1])) {
            to = {snap_length((*at)[0]), s_grab.was[1], snap_length((*at)[2])};
        }
        s_grab.was = to;
        d.begin(s_grab.what == 4 ? "camera place" : "camera look", s_grab.gesture);
        report(d.set_triple(s_grab.key, s_grab.what == 4 ? "position" : "look_at", to));
        d.commit();
        return;
    }
    if (s_grab.what == 7 || s_grab.what == 8) {
        const std::optional<double> along = pointer_on_axis(s_grab.from, {0, -1, 0});
        if (!along) return;
        const double height = s_grab.from[1] - snap_length(*along);
        d.begin("camera height", s_grab.gesture);
        if (s_grab.what == 8 || s_grab.index == 1) report(d.set_number(s_grab.key, "road_max_y", height));
        if (s_grab.what == 7) report(d.set_number(s_grab.key, "road_min_y", height));
        d.commit();
        return;
    }
    if (s_grab.what == 9) {
        const std::optional<ViewFrame> frame = view_frame(it->position, fixed_aim(*it), fixed_lens(*it));
        if (!frame) return;
        const std::optional<double> along = pointer_on_axis(frame->centre, frame->right);
        if (!along || std::abs(*along) < 0.02) return;
        const double lens = std::clamp(std::round(kFrameReach * 160.0 / std::abs(*along)), 64.0, 4096.0);
        d.begin("camera lens", s_grab.gesture);
        report(d.set_number(s_grab.key, "projection", lens));
        d.commit();
        return;
    }
    if (s_grab.what == 10) {
        std::vector<me::Vec3> points = it->outline;
        if (s_grab.index < 0 || s_grab.index >= static_cast<int>(points.size())) return;
        me::Vec3 to = s_grab.was;
        if (io.KeyCtrl) {
            if (const std::optional<double> along = pointer_on_axis(s_grab.from, {0, -1, 0}))
                to[1] = s_grab.from[1] - snap_length(*along);
        } else if (const std::optional<me::Vec3> at = level(s_grab.was[1])) {
            to = {snap_length((*at)[0]), s_grab.was[1], snap_length((*at)[2])};
        }
        s_grab.was = to;
        points[static_cast<std::size_t>(s_grab.index)] = to;
        d.begin("path point", s_grab.gesture);
        report(d.set_path(s_grab.key, points));
        d.commit();
        return;
    }
    // The shot's direction: toward the pointer on the camera's own level; Ctrl tilts it.
    const Shape s = shape_of(*it);
    const me::Vec3 from = camera_middle(s);
    if (io.KeyCtrl) {
        if (const std::optional<double> along = pointer_on_axis(s_grab.from, {0, -1, 0})) {
            const double rise = (s_grab.from[1] - *along) - from[1];
            const double tilt = -std::atan2(rise, 2.5) * 180.0 / kPi;
            d.begin("camera tilt", s_grab.gesture);
            report(d.set_number(s_grab.key, "fix_angle_x", angle_units(std::clamp(tilt, -89.0, 89.0))));
            d.commit();
        }
        return;
    }
    const std::optional<me::Vec3> at = level(from[1]);
    if (!at || std::hypot((*at)[0] - from[0], (*at)[2] - from[2]) < 0.05) return;
    const double yaw = snap_angle(std::atan2((*at)[0] - from[0], (*at)[2] - from[2]) * 180.0 / kPi);
    d.begin("camera direction", s_grab.gesture);
    report(d.set_number(s_grab.key, "fix_angle_y", angle_units(yaw)));
    d.commit();
}

void rectangle(Draw3D& d, const std::array<double, 4>& b, double y, const Color& color, float width) {
    const double xs[4] = {b[0], b[1], b[1], b[0]}, zs[4] = {b[2], b[2], b[3], b[3]};
    for (int i = 0; i < 4; ++i) {
        const int n = (i + 1) % 4;
        d.line({xs[i], y, zs[i]}, {xs[n], y, zs[n]}, color, width);
    }
}

void arrow(Draw3D& d, const me::Vec3& from, const me::Vec3& to, const Color& color, float width) {
    const me::Vec3 way{to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    const double far = std::max(std::hypot(way[0], way[1], way[2]), 1e-6);
    const me::Vec3 unit{way[0] / far, way[1] / far, way[2] / far};
    const double side_far = std::max(std::hypot(unit[0], unit[2]), 1e-6);
    const me::Vec3 side{unit[2] / side_far * 0.2, 0.0, -unit[0] / side_far * 0.2};
    const double back = std::min(0.5, far * 0.5);
    const me::Vec3 neck{to[0] - unit[0] * back, to[1] - unit[1] * back, to[2] - unit[2] * back};
    d.line(v3(from), v3(to), color, width);
    d.line(v3(to), {neck[0] + side[0], neck[1], neck[2] + side[2]}, color, width);
    d.line(v3(to), {neck[0] - side[0], neck[1], neck[2] - side[2]}, color, width);
}

// --- the Cameras tab ---

namespace gs = sh::game_state;

int s_tab_frame = -100;
bool s_sort_priority = false;
char s_game_filter[48] = "";
bool s_game_near = true;
std::string s_inline_rename;
bool s_inline_focus = false;
ImVec2 s_cycle_at{-1e9f, -1e9f};
std::string s_hover;
int s_box_armed = 0;  // 1, 2: the corners of the camera's box are being clicked
std::string s_box_of;
me::Vec3 s_box_first{};

bool has_words(const std::string& text, const char* filter) {
    if (filter[0] == 0) return true;
    const auto lower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    return lower(text).find(lower(filter)) != std::string::npos;
}

bool tab_in_use() { return ImGui::GetFrameCount() - s_tab_frame <= 2; }

// The "Select:" bar asks for camera zones and zones are drawn: a click on a zone's ground takes the zone, whatever
// stands on it. A hidden layer takes no click.
bool zones_take_clicks() {
    return state().pick_filter == kPickCameraZones && (state().layers.cameras || overlay_enabled("map.cameras"));
}

struct ZoneUnder {
    std::string key, name;
    std::array<double, 4> box{};
    double level = 0.0;
};

// Every zone that can be clicked now: the mod's whose layer shows, and the game's while their layer is drawn.
std::vector<ZoneUnder> clickable_zones() {
    std::vector<ZoneUnder> out;
    if (doc() == nullptr) return out;
    for (const me::Item& it : doc()->items())
        if (it.kind == me::Kind::Camera && it.points.size() == 2 && layer_shows(it))
            out.push_back({it.key, it.id, switch_box(it), zone_level(it)});
    if (overlay_enabled("map.cameras"))
        for (const GameCameraRow& r : game_camera_rows()) {
            const std::string key = "map:camera:" + std::to_string(r.index);
            out.push_back({key, "the game's " + r.words, r.zone,
                           level_at(key, (r.zone[0] + r.zone[1]) * 0.5, (r.zone[2] + r.zone[3]) * 0.5)});
        }
    return out;
}

// Those of them whose ground the ray meets, the smallest first.
std::vector<ZoneUnder> zones_under(const me::Vec3& o, const me::Vec3& d) {
    std::vector<ZoneUnder> out;
    if (std::abs(d[1]) < 1e-9) return out;
    for (ZoneUnder& z : clickable_zones()) {
        const double t = (z.level - o[1]) / d[1];
        if (t <= 0.0) continue;
        const double x = o[0] + d[0] * t, zz = o[2] + d[2] * t;
        // A zone a few pixels large is not what a click from this far means.
        const double far = t * std::hypot(d[0], d[1], d[2]);
        if (std::max(z.box[1] - z.box[0], z.box[3] - z.box[2]) < far * 0.015) continue;
        if (x >= z.box[0] && x <= z.box[1] && zz >= z.box[2] && zz <= z.box[3]) out.push_back(std::move(z));
    }
    std::sort(out.begin(), out.end(), [](const ZoneUnder& a, const ZoneUnder& b) {
        return (a.box[1] - a.box[0]) * (a.box[3] - a.box[2]) < (b.box[1] - b.box[0]) * (b.box[3] - b.box[2]);
    });
    return out;
}

// The zone a click means: the smallest under it, and at the same spot again the next one.
std::string cycle_zone(const Pick& pick) {
    const std::vector<ZoneUnder> under = zones_under(a3(pick.ray_origin), a3(pick.ray_dir));
    if (under.empty()) return {};
    State& s = state();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    std::size_t at = 0;
    if (std::hypot(mouse.x - s_cycle_at.x, mouse.y - s_cycle_at.y) < 6.0f && !s.selection.empty())
        for (std::size_t i = 0; i < under.size(); ++i)
            if (under[i].key == s.selection.back()) at = (i + 1) % under.size();
    s_cycle_at = mouse;
    s.status =
        under[at].name + (under.size() > 1 ? "  (" + std::to_string(at + 1) + " of " + std::to_string(under.size()) +
                                                 " zones here: click again for the next)"
                                           : std::string());
    return under[at].key;
}

std::string hovered_zone(ZoneUnder* out) {
    if (ImGui::GetIO().WantCaptureMouse || view_flies()) return {};
    std::string best;
    double best_area = 1e30;
    for (const ZoneUnder& z : clickable_zones()) {
        const std::optional<me::Vec3> at = pointer_on_level(z.level);
        if (!at || (*at)[0] < z.box[0] || (*at)[0] > z.box[1] || (*at)[2] < z.box[2] || (*at)[2] > z.box[3]) continue;
        const double area = (z.box[1] - z.box[0]) * (z.box[3] - z.box[2]);
        if (area < best_area) best_area = area, best = z.key, *out = z;
    }
    return best;
}

const me::Item* selected_camera() {
    State& s = state();
    if (doc() == nullptr || s.selection.empty()) return nullptr;
    const me::Item* it = doc()->find(s.selection.back());
    return it != nullptr && it->kind == me::Kind::Camera ? it : nullptr;
}

// A readable name for a zone made at a place: after the mod's room it stands in.
std::string name_for(const std::array<double, 4>& zone) {
    const double x = (zone[0] + zone[1]) * 0.5, z = (zone[2] + zone[3]) * 0.5;
    for (const me::Item& it : doc()->items()) {
        if (it.kind != me::Kind::Room || it.points.size() != 2) continue;
        if (x < it.points[0][0] || x > it.points[1][0] || z < it.points[0][1] || z > it.points[1][1]) continue;
        const std::size_t colon = it.id.find(':');
        return free_name(("camera_" + (colon == std::string::npos ? it.id : it.id.substr(colon + 1))).c_str());
    }
    return free_name("camera");
}

// Where the mod's Lua still spells a name: "<file> (<times>)", for the author to change by hand.
std::string lua_uses(const std::string& id) {
    namespace fs = std::filesystem;
    std::string said;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(state().mod_root, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || it->path().extension() != ".lua") continue;
        std::ifstream in(it->path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        int times = 0;
        for (std::size_t at = text.find(id); at != std::string::npos; at = text.find(id, at + 1)) ++times;
        if (times > 0)
            said += (said.empty() ? "" : ", ") + fs::relative(it->path(), state().mod_root, ec).generic_string() +
                    " (" + std::to_string(times) + ")";
    }
    return said;
}

void rename_zone(const me::Item& it, const std::string& name) {
    const std::string old = it.id;
    const Result<std::string> done = doc()->rename(it.key, name);
    if (!done) {
        tell_failed(done.error());
        return;
    }
    s_rename_of.clear();
    select({done.value()});
    const std::string uses = lua_uses(old);
    state().status =
        "renamed to " + name +
        (uses.empty() ? std::string() : "; the old name " + old + " is still written in the mod's Lua: " + uses);
}

// --- the camera's box fitted to the walls round a point ---

constexpr double kHeadUp = 1.6;
// The engine keeps the camera a metre inside its box (camera_rig: keep_inside_road).
constexpr double kRoadMargin = 1.0;
constexpr double kFromWall = 0.3;

std::optional<double> wall_distance(const me::Vec3& from, const me::Vec3& way, double reach) {
    const auto q = [](double m) { return static_cast<std::int32_t>(std::lround(m * 4096.0)); };
    const std::int32_t hit =
        sh::world::game::peek_wall(sh::world::Vec3{q(from[0]), q(from[1]), q(from[2])},
                                   sh::world::Vec3{q(way[0] * reach), q(way[1] * reach), q(way[2] * reach)});
    if (hit < 0) return std::nullopt;
    return hit / 4096.0;
}

void fit_box(const me::Item& it) {
    const std::array<double, 4> zone = switch_box(it);
    me::Vec3 mid{(zone[0] + zone[1]) * 0.5, 0.0, (zone[2] + zone[3]) * 0.5};
    const Pick& pick = last_pick();
    if (pick.hit && pick.point.x > zone[0] && pick.point.x < zone[1] && pick.point.z > zone[2] &&
        pick.point.z < zone[3])
        mid = {pick.point.x, 0.0, pick.point.z};
    mid[1] = zone_level(it) - kHeadUp;
    const double ways[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
    double far[4];
    int walls = 0;
    for (int i = 0; i < 4; ++i) {
        const double reach = i < 2 ? (i == 0 ? mid[0] - zone[0] : zone[1] - mid[0]) + 3.0
                                   : (i == 2 ? mid[2] - zone[2] : zone[3] - mid[2]) + 3.0;
        const std::optional<double> hit = wall_distance(mid, {ways[i][0], 0.0, ways[i][1]}, std::min(reach, 19.0));
        walls += hit ? 1 : 0;
        // No wall on that side: the ground's own edge.
        far[i] = hit ? *hit - kFromWall + kRoadMargin : reach - 3.0;
    }
    if (walls == 0) {
        state().status =
            "no collision wall within reach of the zone's middle: the box is left as it is (walls "
            "are the mod's collision and the map's; draw them first)";
        return;
    }
    std::array<double, 4> box{mid[0] - far[0], mid[0] + far[1], mid[2] - far[2], mid[2] + far[3]};
    if (box[1] - box[0] < 0.05) box[0] = box[1] = mid[0];
    if (box[3] - box[2] < 0.05) box[2] = box[3] = mid[2];
    set_box(it, "road_area", box);
    char text[240];
    std::snprintf(text, sizeof text,
                  "the camera's box of %s reaches %d wall(s) seen from %.1f, %.1f: the camera stays %.1f m or more "
                  "from them (the engine keeps it %.0f m inside its box, so the box goes %.1f m past a wall)",
                  it.id.c_str(), walls, mid[0], mid[2], kFromWall, kRoadMargin, kRoadMargin - kFromWall);
    state().status = text;
}

// --- where the camera would be behind a wall ---

struct Check {
    bool shown = false;
    std::uint32_t of = 0;
    int points = 0, bad = 0, held = 0;
    struct Dot {
        me::Vec3 at;
        int state = 0;  // 0 clear, 1 behind a wall, 2 would be, but the zone's rule holds it before the wall
    };
    std::vector<Dot> dots;
    struct Glide {
        me::Vec3 a, b;
        std::string words;
    };
    std::vector<Glide> glides;
    std::vector<std::string> zones;  // a line a zone that has such places: how many, and where
};
Check s_check;

bool walls_rule_on() {
    for (const me::Item& it : doc()->items())
        if (it.kind == me::Kind::Camera && it.detail == "walls" && number_of(it, "enabled", 1) != 0) return true;
    return false;
}

// Where the camera of a zone stands for a character at `at` (feet): the fixed place; the point of its box nearest
// to him, the engine's metre inside it; or, for a camera that follows, `behind` him.
me::Vec3 eye_for(const me::Item& it, const Shape& s, const me::Vec3& at, const me::Vec3& behind) {
    if (it.detail == "fixed" && it.has_place) return it.position;
    if (it.detail == "path") return metres_of(cam::path_place(path_shot(it), q12_of(at[0]), q12_of(at[2])).at);
    const double reach = s.area_size == 0 ? 1.8 : s.area_size == 1 ? 2.0 : 2.5;
    me::Vec3 eye{at[0] + behind[0] * reach, at[1] - kHeadUp - 0.5, at[2] + behind[2] * reach};
    const auto inside = [](double v, double lo, double hi) {
        return hi - lo < 2.0 * kRoadMargin ? (lo + hi) * 0.5 : std::clamp(v, lo + kRoadMargin, hi - kRoadMargin);
    };
    if (it.road || s.camera_move != 0) {
        eye[0] = inside(s.camera_move == 0 ? eye[0] : at[0], s.road[0], s.road[1]);
        eye[2] = inside(s.camera_move == 0 ? eye[2] : at[2], s.road[2], s.road[3]);
    }
    if (s.move_y != 0) eye[1] = (s.min_y + s.max_y) * 0.5;
    return eye;
}

void run_glides(const std::vector<const me::Item*>& zones);

void run_check() {
    s_check.dots.clear();
    s_check.glides.clear();
    s_check.zones.clear();
    s_check.points = s_check.bad = s_check.held = 0;
    s_check.of = doc()->revision();
    const bool everywhere = walls_rule_on();
    std::vector<const me::Item*> zones;
    for (const me::Item& it : doc()->items())
        if (it.kind == me::Kind::Camera && it.points.size() == 2 && it.detail != "off") zones.push_back(&it);
    for (const me::Item* it : zones) {
        const Shape s = shape_of(*it);
        const std::array<double, 4> zone = switch_box(*it);
        const bool rule = everywhere || number_of(*it, "before_walls", 0) != 0;
        const double step = std::max(1.0, std::sqrt((zone[1] - zone[0]) * (zone[3] - zone[2]) / 400.0));
        int tried = 0, behind = 0;
        std::array<double, 4> where{1e9, -1e9, 1e9, -1e9};
        for (double x = zone[0] + step * 0.5; x < zone[1]; x += step)
            for (double z = zone[2] + step * 0.5; z < zone[3]; z += step) {
                const std::optional<double> ground = ground_height(x, z);
                if (!ground) continue;
                const me::Vec3 at{x, *ground, z}, head{x, *ground - kHeadUp, z};
                bool blocked = false;
                // A camera that follows stands behind the character whichever way he faces: eight ways are tried.
                const int ways = it->detail == "fixed" || it->detail == "path" || s.camera_move != 0 ? 1 : 8;
                for (int w = 0; w < ways && !blocked; ++w) {
                    const double turn = w * kPi / 4.0;
                    const me::Vec3 eye = eye_for(*it, s, at, {std::sin(turn), 0.0, std::cos(turn)});
                    const me::Vec3 way{eye[0] - head[0], eye[1] - head[1], eye[2] - head[2]};
                    const double far = std::hypot(way[0], way[2]);
                    if (far < 0.05 || far > 19.0) continue;
                    blocked = wall_distance(head, way, 1.0).has_value();
                }
                ++tried;
                if (blocked)
                    ++behind, where = {std::min(where[0], x), std::max(where[1], x), std::min(where[2], z),
                                       std::max(where[3], z)};
                ++s_check.points;
                s_check.bad += blocked && !rule ? 1 : 0;
                s_check.held += blocked && rule ? 1 : 0;
                s_check.dots.push_back({at, blocked ? (rule ? 2 : 1) : 0});
            }
        if (behind > 0) {
            char text[240];
            std::snprintf(text, sizeof text, "%s: %d of %d places%s, x %.1f..%.1f, z %.1f..%.1f", it->id.c_str(),
                          behind, tried, rule ? " (held by the rule)" : "", where[0], where[1], where[2], where[3]);
            s_check.zones.emplace_back(text);
            SH_LOG("[MAPEDIT] camera check: %s", text);
        }
    }
    run_glides(zones);
    for (const Check::Glide& g : s_check.glides) SH_LOG("[MAPEDIT] camera check: %s", g.words.c_str());
}

void run_glides(const std::vector<const me::Item*>& zones) {
    // A glide between two zones that touch: the straight way between where their cameras stand.
    for (std::size_t i = 0; i < zones.size(); ++i)
        for (std::size_t j = i + 1; j < zones.size(); ++j) {
            const std::array<double, 4> a = switch_box(*zones[i]), b = switch_box(*zones[j]);
            if (a[0] > b[1] + 0.3 || b[0] > a[1] + 0.3 || a[2] > b[3] + 0.3 || b[2] > a[3] + 0.3) continue;
            const Shape sa = shape_of(*zones[i]), sb = shape_of(*zones[j]);
            // The camera cuts when the zone entered has "cut in" or the zone left has "cut out": a pair glides only
            // in a direction where neither is so.
            const bool there = (sb.flags & 2) == 0 && (sa.flags & 4) == 0;
            const bool back = (sa.flags & 2) == 0 && (sb.flags & 4) == 0;
            if (!there && !back) continue;
            // The character on the border between them.
            const me::Vec3 border{(std::max(a[0], b[0]) + std::min(a[1], b[1])) * 0.5, zone_level(*zones[i]),
                                  (std::max(a[2], b[2]) + std::min(a[3], b[3])) * 0.5};
            const me::Vec3 ea = eye_for(*zones[i], sa, border, {0, 0, -1}),
                           eb = eye_for(*zones[j], sb, border, {0, 0, -1});
            const me::Vec3 way{eb[0] - ea[0], eb[1] - ea[1], eb[2] - ea[2]};
            const double far = std::hypot(way[0], way[2]);
            if (far < 0.3 || far > 19.0 || !wall_distance(ea, way, 1.0)) continue;
            s_check.glides.push_back(
                {ea, eb,
                 zones[i]->id + " <-> " + zones[j]->id +
                     ": the glide crosses a wall; tick \"cut in\" and \"cut out\" on one of them"});
        }
}

void draw_check(Draw3D& d) {
    if (!s_check.shown || doc() == nullptr) return;
    for (const Check::Dot& dot : s_check.dots) {
        if (dot.state == 0) continue;
        const Color c = dot.state == 1 ? Color{1.0f, 0.15f, 0.1f, 0.95f} : Color{0.3f, 0.9f, 0.4f, 0.9f};
        d.cross({dot.at[0], dot.at[1] - 0.03, dot.at[2]}, 0.18, c, 2.5f);
    }
    for (const Check::Glide& g : s_check.glides) {
        d.line(v3(g.a), v3(g.b), kOverlapColor, 3.0f);
        d.label({(g.a[0] + g.b[0]) * 0.5, (g.a[1] + g.b[1]) * 0.5, (g.a[2] + g.b[2]) * 0.5}, g.words, kOverlapColor,
                {std::hypot(g.b[0] - g.a[0], g.b[2] - g.a[2]), false, false});
    }
}

// --- the walk along a line: the camera's real travel, recorded and scrubbed ---

struct Walk {
    int armed = 0;  // 1, 2: the ends of the line are being clicked
    int phase = 0;  // 0 nothing, 1 the character is put at the start, 2 he walks and the camera is recorded, 3 kept
    me::Vec3 a{}, b{};
    double done = 0.0;
    struct Frame {
        me::Vec3 at, eye;
        double yaw = 0.0, pitch = 0.0;
        std::string zone;
    };
    std::vector<Frame> frames;
    int shown = 0;
    bool playing = false;
    double played_from = 0.0;
    std::uint32_t seen = 0;  // the preview's frame the last step was recorded with
};
Walk s_walk;
constexpr double kWalkStep = 0.05;  // metres a game frame: a walk of 1.5 m/s

// The moment is shown in the Camera view (its tab of the recorded walk); the editor's view stays.
void show_walk_frame(int index) {
    if (s_walk.frames.empty()) return;
    s_walk.shown = std::clamp(index, 0, static_cast<int>(s_walk.frames.size()) - 1);
    camview_show_walk(s_walk.shown);
}

void walk_update() {
    if (s_walk.phase == 1) {
        // The look through the camera puts him at the start; the walk begins once that view is still.
        if (!s_preview.on) {
            s_walk.phase = 0;
        } else if (s_preview.phase == 2) {
            s_walk.phase = 2;
            s_walk.done = 0.0;
            s_walk.frames.clear();
        }
        return;
    }
    if (s_walk.phase == 2) {
        // One step for every frame the preview's camera has made.
        CameraShotView shot;
        std::string zone;
        std::uint32_t frame = 0;
        if (!camview_shown()) {
            s_walk.phase = s_walk.frames.empty() ? 0 : 3;
            state().status = "the walk stopped: the Camera view window was closed";
            return;
        }
        if (!camview_report(&shot, &zone, &frame) || frame == s_walk.seen) return;
        s_walk.seen = frame;
        const me::Vec3 way{s_walk.b[0] - s_walk.a[0], 0.0, s_walk.b[2] - s_walk.a[2]};
        const double far = std::max(std::hypot(way[0], way[2]), 1e-6);
        const double facing = std::atan2(way[0], way[2]) * 180.0 / kPi;
        if (s_walk.done > 0.0) {
            const double x = s_walk.a[0] + way[0] / far * s_walk.done, z = s_walk.a[2] + way[2] / far * s_walk.done;
            s_walk.frames.push_back({{x, s_walk.a[1], z}, shot.eye, shot.yaw, shot.pitch, zone});
        }
        if (s_walk.done >= far || s_walk.frames.size() > 3000) {
            s_walk.phase = 3;
            s_walk.shown = static_cast<int>(s_walk.frames.size()) - 1;
            s_preview.at = s_walk.b;
            state().status = "the walk is recorded: " + std::to_string(s_walk.frames.size()) +
                             " frames; drag \"moment\" in Cameras to see any of them";
            return;
        }
        s_walk.done = std::min(s_walk.done + kWalkStep, far);
        camview_walk(s_walk.a[0] + way[0] / far * s_walk.done, s_walk.a[2] + way[2] / far * s_walk.done, facing);
        return;
    }
    if (s_walk.phase == 3 && s_walk.playing) {
        const int at = static_cast<int>((ImGui::GetTime() - s_walk.played_from) * 30.0);
        if (at >= static_cast<int>(s_walk.frames.size())) s_walk.playing = false;
        show_walk_frame(at);
    }
}

void start_walk() {
    const double facing = std::atan2(s_walk.b[0] - s_walk.a[0], s_walk.b[2] - s_walk.a[2]) * 180.0 / kPi;
    s_walk.phase = 1;
    s_walk.playing = false;
    report(camera_preview(s_walk.a, facing));
}

void walk_rows() {
    if (wide_button(s_walk.armed != 0 ? "Click the two ends... (Esc)###walk" : "Draw the line of the walk###walk",
                    {.icon = Icon::WalkHere,
                     .tip = "The character walks the line in the running game and the camera's own travel is recorded: "
                            "the glides and the switches between zones are then seen at any moment without starting "
                            "the game.",
                     .on = s_walk.armed != 0})) {
        const bool was = s_walk.armed != 0;
        if (!was) put_tool_away();
        s_walk.armed = was ? 0 : 1;
        if (s_walk.armed != 0) state().status = "the walk: click where the character starts, then where he stops";
    }
    if (s_walk.phase == 1 || s_walk.phase == 2) {
        ImGui::TextDisabled(s_walk.phase == 1 ? "The character goes to the start..." : "Walking: %d frames",
                            static_cast<int>(s_walk.frames.size()));
        return;
    }
    if (s_walk.phase != 3 || s_walk.frames.empty()) return;
    int shown = s_walk.shown;
    style::row("Moment");
    if (ImGui::SliderInt("##moment", &shown, 0, static_cast<int>(s_walk.frames.size()) - 1)) {
        s_walk.playing = false;
        show_walk_frame(shown);
    }
    if (style::flow(s_walk.playing ? "Stop###play_walk" : "Play the walk###play_walk", {.icon = Icon::Play}, true)) {
        s_walk.playing = !s_walk.playing;
        s_walk.played_from = ImGui::GetTime();
    }
    if (style::flow("Record again")) {
        start_walk();
        return;
    }
    const Walk::Frame& f = s_walk.frames[static_cast<std::size_t>(s_walk.shown)];
    char at[64];
    std::snprintf(at, sizeof(at), "%.1f, %.1f", f.at[0], f.at[2]);
    style::value_row("Character at", at);
    style::value_row("Camera", f.zone);
    // Where the zone changes along the walk.
    std::string changes;
    for (std::size_t i = 1; i < s_walk.frames.size(); ++i)
        if (s_walk.frames[i].zone != s_walk.frames[i - 1].zone)
            changes += (changes.empty() ? "" : "; ") + std::to_string(i) + ": " + s_walk.frames[i].zone;
    if (!changes.empty()) style::note("Switches at moment %s", changes.c_str());
}

// --- script cameras ---

struct LuaShot {
    bool set = false;
    Shot shot;
};
LuaShot s_shot_a, s_shot_b;
float s_move_seconds = 3.0f;
double s_move_from = -1.0;

me::Vec3 aim_of(const Shot& s) {
    const double yaw = s.yaw * kPi / 180.0, pitch = s.pitch * kPi / 180.0;
    return {s.eye[0] + std::sin(yaw) * std::cos(pitch) * 4.0, s.eye[1] + std::sin(pitch) * 4.0,
            s.eye[2] + std::cos(yaw) * std::cos(pitch) * 4.0};
}

std::string lua_shot(const Shot& s, bool warp) {
    const me::Vec3 aim = aim_of(s);
    char text[320];
    std::snprintf(text, sizeof text,
                  "sh.camera.position(nil, %.2f, %.2f, %.2f, 0, 0, 0, 0, %s)\n"
                  "sh.camera.look_at(nil, %.2f, %.2f, %.2f, 0, 0, 0, 0, %s)\n",
                  s.eye[0], s.eye[1], s.eye[2], warp ? "true" : "false", aim[0], aim[1], aim[2],
                  warp ? "true" : "false");
    return text;
}

void copy_line(const char* label, const char* line, const char* tip) {
    const bool pressed = ImGui::Selectable(label);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
        style::tooltip(label, nullptr, (std::string(tip) + "\n\n" + line).c_str());
    if (!pressed) return;
    copy_to_clipboard(line);
    state().status = std::string("copied: ") + line;
}

void script_rows() {
    style::note(
        "A cutscene's camera is moved by the mod's Lua, not by a file of the map. Fly to a picture and "
        "take it as a shot: the lines are copied, ready for a handler.");
    const auto shot_row = [](const char* name, LuaShot& shot) {
        ImGui::PushID(name);
        style::row((std::string("Shot ") + name).c_str(),
                   "A picture of the editor's view, kept here; taking it also copies it as Lua (camera position and "
                   "look-at).");
        if (style::flow("Take this view", {}, true)) {
            shot.set = true;
            shot.shot = view_shot();
            copy_to_clipboard(lua_shot(shot.shot, true));
            state().status = std::string("shot ") + name + " taken and copied as Lua (camera position and look-at)";
        }
        if (shot.set) {
            ImGui::SameLine(0.0f, style::px(4));
            if (style::icon_button("##fly", Icon::Focus, false, "Fly my view there"))
                place_camera(v3(shot.shot.eye), shot.shot.yaw, shot.shot.pitch);
            ImGui::SameLine(0.0f, 0.0f);
            if (style::icon_button("##copy", Icon::Copy, false, "Copy as Lua"))
                copy_to_clipboard(lua_shot(shot.shot, true));
        }
        ImGui::PopID();
    };
    shot_row("A", s_shot_a);
    shot_row("B", s_shot_b);
    style::row("Seconds", "How long the move from A to B takes.");
    ImGui::SliderFloat("##seconds", &s_move_seconds, 0.5f, 15.0f, "%.1f");
    const char* const blocked = s_shot_a.set && s_shot_b.set ? nullptr : "Take shot A and shot B first.";
    if (style::flow("Play A to B",
                    {.icon = Icon::Play,
                     .tip = "In your view. The preview eases between the two views in the editor; in the game the "
                            "script camera travels with its own acceleration and the speed limit written into the "
                            "copied lines.",
                     .blocked = blocked},
                    true))
        s_move_from = ImGui::GetTime();
    if (style::flow("Copy the move as Lua", {.icon = Icon::Copy, .blocked = blocked})) {
        // The script camera's speed limits are metres a second in Q12: the way over the time.
        const me::Vec3& a = s_shot_a.shot.eye;
        const me::Vec3& b = s_shot_b.shot.eye;
        const double speed = std::hypot(b[0] - a[0], b[1] - a[1], b[2] - a[2]) / s_move_seconds;
        const me::Vec3 aim = aim_of(s_shot_b.shot);
        char text[640];
        std::snprintf(text, sizeof text,
                      "-- shot A at once, then the camera travels to shot B in about %.1f s\n%s"
                      "sh.camera.position(nil, %.2f, %.2f, %.2f, 0, 0, %d, %d, false)\n"
                      "sh.camera.look_at(nil, %.2f, %.2f, %.2f, 0, 0, 0, 0, false)\n"
                      "-- and back to the game's camera: sh.camera.auto_return(false)\n",
                      s_move_seconds, lua_shot(s_shot_a.shot, true).c_str(), b[0], b[1], b[2],
                      static_cast<int>(speed * 4096.0), static_cast<int>(speed * 4096.0), aim[0], aim[1], aim[2]);
        copy_to_clipboard(text);
        state().status = "the move A -> B is copied as Lua";
    }
    if (!style::quiet_section("What else a script can do")) return;
    style::note("A click copies the line.");
    copy_line("Back to the game's camera", "sh.camera.auto_return(false)",
              "Ends the script's position and aim; true jumps, false glides.");
    copy_line("Zoom", "sh.camera.projection(320)", "The lens: the game's is 224, larger zooms in.");
    copy_line("Black bars", "sh.cutscene.border_show()",
              "The cutscene's bars; sh.cutscene.border_reset() removes them.");
    copy_line("Switch a zone", "sh.camera.zone_enable(\"<mod>:<name>\", false)",
              "A zone of this tab on or off while the map runs.");
    copy_line("A zone from a script",
              "sh.camera.zone_add(\"<mod>:<name>\", {kind = \"fixed\", switch_area = {x0, x1, z0, z1}, position = "
              "{x, y, z}})",
              "A zone that lives until the map changes or sh.camera.zone_remove.");
    copy_line("Look from the head", "sh.camera.look_at_point_update()",
              "For the next step the view is taken from the character's head bone.");
    copy_line("The speed of the script camera", "sh.camera.set_user_max_speed_xz(q12)",
              "The largest horizontal speed of the script's camera; _y for the vertical.");
    text_disabled_wrapped(
        "Not in data, set by the game itself: the camera through a door, the view button's\n"
        "self view, the far look at an enemy. Shakes are not a camera call of the Lua API.");
}

void script_move_update() {
    if (s_move_from < 0.0) return;
    const double t = std::clamp((ImGui::GetTime() - s_move_from) / s_move_seconds, 0.0, 1.0);
    const double e = t * t * (3.0 - 2.0 * t);
    const Shot& a = s_shot_a.shot;
    const Shot& b = s_shot_b.shot;
    double turn = std::fmod(b.yaw - a.yaw + 540.0, 360.0) - 180.0;
    place_camera({a.eye[0] + (b.eye[0] - a.eye[0]) * e, a.eye[1] + (b.eye[1] - a.eye[1]) * e,
                  a.eye[2] + (b.eye[2] - a.eye[2]) * e},
                 a.yaw + turn * e, a.pitch + (b.pitch - a.pitch) * e);
    if (t >= 1.0) s_move_from = -1.0;
}

// --- the list of the mod's zones ---

// --- a path ---

bool s_path_armed = false;
std::vector<me::Vec3> s_path_new;
// How high over the clicked ground a new path's points stand.
constexpr double kPathUp = 2.2;

void finish_path() {
    s_path_armed = false;
    const std::vector<me::Vec3> points = std::exchange(s_path_new, {});
    if (points.size() < 2) {
        state().status = "a path needs two points or more: nothing was made";
        return;
    }
    // The ground it is for: three metres round the line, to be changed by its white handles.
    std::array<double, 4> zone{points[0][0], points[0][0], points[0][2], points[0][2]};
    Value list = Value::empty_array();
    for (const me::Vec3& p : points) {
        zone = {std::min(zone[0], p[0]), std::max(zone[1], p[0]), std::min(zone[2], p[2]), std::max(zone[3], p[2])};
        Value triple = Value::empty_array();
        for (const double v : p) triple.array_mut().push_back(real(v));
        list.array_mut().push_back(std::move(triple));
    }
    zone = {zone[0] - 3.0, zone[1] + 3.0, zone[2] - 3.0, zone[3] + 3.0};
    Value record = Value::empty_object();
    record.set("kind", Value::from_string("path"));
    record.set("switch_area", area_value(zone));
    record.set("points", std::move(list));
    std::string name = name_for(zone);
    if (name.rfind("camera_", 0) == 0) name = free_name(("path_" + name.substr(7, name.rfind('_') - 7)).c_str());
    added(doc()->add_camera_record(record, name), "added the path");
}

void path_rows(const me::Item& it) {
    me::Document& d = *doc();
    if (style::section("Path")) {
        bool smooth = number_of(it, "smooth", 1) != 0;
        if (tick_row("Curve", &smooth,
                     "On: the camera goes by a curve that passes through every point. Off: by the straight spans "
                     "between them. The orange line in the picture is the line it really goes by (smooth)."))
            report(d.set_switch(it.key, "smooth", smooth));
        double behind = number_of(it, "behind", 0);
        if (drag_row("Behind him", &behind, 0.05f, "%.2f m",
                     "0: the camera stands at the point of the line nearest to the character. More: that far back "
                     "along the line from there, toward its first point, so it follows behind him as he walks from "
                     "the first point on (behind)."))
            set_number(it, "behind", std::clamp(behind, 0.0, 20.0), true);
        bool along = number_of(it, "look_along", 0) != 0;
        if (tick_row("Looks along it", &along,
                     "Off: it looks at the character. On: at the line four metres ahead of where it stands, at his "
                     "height (look_along)."))
            report(d.set_switch(it.key, "look_along", along));
        double speed = number_of(it, "speed", 0);
        if (drag_row("Speed", &speed, 0.05f, speed < 0.1 ? "As the follow camera" : "%.2f m/s",
                     "The largest speed of the camera's travel along its way; a small number makes it lag behind and "
                     "glide. Left of 0.1: the follow camera's own speed (speed).")) {
            if (speed < 0.1) {
                report(d.erase_field(it.key, "speed"));
            } else {
                set_number(it, "speed", std::min(speed, 30.0), true);
            }
        }
        bool cut = number_of(it, "cut", 0) != 0;
        if (tick_row("Cut", &cut,
                     "The camera jumps onto the path and off it instead of gliding (a glide may pass through a wall)."))
            report(d.set_switch(it.key, "cut", cut));
    }
    constexpr const char* kPointsTip =
        "In the picture: drag a pink knob to move a point (Ctrl: up and down), click a small orange knob in the middle "
        "of a span to put a point there. The row of the point last touched is marked.";
    if (!style::section("Points of the path", true, Icon::Nothing, Icon::Help, kPointsTip)) return;
    explain(kPointsTip);
    std::vector<me::Vec3> points = it.outline;
    int remove = -1;
    for (std::size_t i = 0; i < points.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const bool chosen = s_path_of == it.key && s_path_point == static_cast<int>(i);
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, chosen ? style::kAccentHover : style::kSecondary);
        ImGui::Text("%zu", i + 1);
        ImGui::PopStyleColor();
        ImGui::SameLine(style::px(30));
        const float side = ImGui::GetFrameHeight();
        const bool moved = style::axis_fields("##p", points[i].data(), 3, 0.05f, "%.2f", false, 0,
                                              ImGui::GetContentRegionAvail().x - side - style::px(2));
        if (ImGui::IsItemActivated()) {
            s_row_gesture = next_gesture();
            s_path_of = it.key, s_path_point = static_cast<int>(i);
        }
        if (moved) {
            d.begin("path point", s_row_gesture);
            report(d.set_path(it.key, points));
            d.commit();
        }
        ImGui::SameLine(0.0f, style::px(2));
        if (style::icon_button("##gone", Icon::Close, false, "Delete this point", nullptr, nullptr,
                               points.size() <= 2 ? "A path keeps two points." : nullptr))
            remove = static_cast<int>(i);
        ImGui::PopID();
    }
    if (remove >= 0) {
        points.erase(points.begin() + remove);
        report(d.set_path(it.key, points));
        s_path_point = -1;
    }
}

void zone_list() {
    me::Document& d = *doc();
    State& s = state();
    std::vector<const me::Item*> rows;
    for (const me::Item& it : d.items())
        if (it.kind == me::Kind::Camera) rows.push_back(&it);
    if (s_sort_priority)
        std::stable_sort(rows.begin(), rows.end(), [](const me::Item* a, const me::Item* b) {
            return winner(rank_of(*a), shape_of(*a).road_type, rank_of(*b), shape_of(*b).road_type) > 0;
        });
    const float row = ImGui::GetFrameHeightWithSpacing();
    const float shown_rows = std::clamp(static_cast<float>(rows.size()) + 0.5f, 3.0f, 9.0f);
    if (ImGui::BeginChild("zones", ImVec2(0, row * shown_rows), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY)) {
        std::string chosen, renamed_key, renamed_to;
        list_begin();
        const float tick = ImGui::GetFrameHeight(), rank_width = style::px(34), kind_width = style::px(68);
        const bool table = ImGui::BeginTable("##zones", 4, ImGuiTableFlags_NoPadOuterX);
        if (table) {
            ImGui::TableSetupColumn("on", ImGuiTableColumnFlags_WidthFixed, tick);
            ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("priority", ImGuiTableColumnFlags_WidthFixed, rank_width);
            ImGui::TableSetupColumn("kind", ImGuiTableColumnFlags_WidthFixed, kind_width);
        }
        for (const me::Item* it : rows) {
            if (!table) break;
            ImGui::PushID(it->key.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const Shape shape = shape_of(*it);
            const bool selected = std::find(s.selection.begin(), s.selection.end(), it->key) != s.selection.end();
            bool on = number_of(*it, "enabled", 1) != 0;
            if (style::checkbox("##on", &on)) report(d.set_switch(it->key, "enabled", on));
            style::item_tip("On when the map loads (enabled).");
            ImGui::TableNextColumn();
            if (s_inline_rename == it->key) {
                ImGui::SetNextItemWidth(-1);
                if (s_inline_focus) ImGui::SetKeyboardFocusHere(), s_inline_focus = false;
                if (ImGui::InputText("##rename", s_rename, sizeof(s_rename), ImGuiInputTextFlags_EnterReturnsTrue)) {
                    renamed_key = it->key, renamed_to = s_rename;
                    s_inline_rename.clear();
                } else if (ImGui::IsItemDeactivated()) {
                    s_inline_rename.clear();
                }
            } else {
                const std::string name = it->id.substr(it->id.find(':') + 1);
                const std::string words =
                    it->detail == "walls" ? "rule: before walls everywhere" : behaviour_words(*it, shape);
                const std::string label = style::shortened(name, ImGui::GetContentRegionAvail().x, true) + "###name";
                ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
                const bool pressed = ImGui::Selectable(label.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick,
                                                       ImVec2(0.0f, ImGui::GetFrameHeight()));
                ImGui::PopStyleVar();
                if (pressed) {
                    chosen = it->key;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        s_inline_rename = it->key, s_inline_focus = true;
                        put(s_rename, sizeof(s_rename), it->id);
                    }
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                    style::tooltip(it->id.c_str(), nullptr, (words + ". Double click or F2: rename.").c_str());
                if (list_row(selected && it->key == s.selection.back())) chosen = it->key;
            }
            ImGui::TableNextColumn();
            if (it->detail != "off" && it->detail != "walls") {
                int rank = rank_of(*it);
                ImGui::SetNextItemWidth(-FLT_MIN);
                {
                    const style::Font mono(style::Face::Mono);
                    if (ImGui::DragInt("##rank", &rank, 0.1f, -100, 100)) {
                        if (ImGui::IsItemActivated()) s_row_gesture = next_gesture();
                        set_number(*it, "priority", rank, true);
                    }
                }
                if (ImGui::IsItemActivated()) s_row_gesture = next_gesture();
                style::item_tip(
                    "Priority, a number only mods have: of the zones the character stands on the largest wins, before "
                    "the kind on its right and before the nearest ground. Drag it, or double click to type. 0: as the "
                    "game chooses.");
                ImGui::TableNextColumn();
                int level = priority_of(shape.road_type);
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::Combo("##priority", &level, "Road\0Effect\0Event\0")) set_number(*it, "road_type", level);
                style::item_tip(
                    "road_type, the kind of the zone where zones overlap: Event wins as soon as the character is "
                    "inside, then Effect, then Road. Among equals the zone whose ground is nearer wins, and the one "
                    "in force keeps a small advantage.");
            }
            ImGui::PopID();
        }
        if (table) ImGui::EndTable();
        if (list_end()) focus_on(s.selection);
        if (!chosen.empty()) select({chosen}), s.reveal.clear();
        if (!renamed_key.empty())
            if (const me::Item* it = d.find(renamed_key); it != nullptr && it->id != renamed_to)
                rename_zone(*it, renamed_to);
        if (rows.empty()) style::note("The mod has no camera on this map yet: \"New zone\" makes one.");
    }
    ImGui::EndChild();
    const me::Item* it = selected_camera();
    const bool here = it != nullptr && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (here) keep_f2_this_frame();
    if (here && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F2, false)) {
        s_inline_rename = it->key, s_inline_focus = true;
        put(s_rename, sizeof(s_rename), it->id);
    }
    const char* const none = it == nullptr ? "Select a camera of the mod first." : nullptr;
    if (style::icon_button("##rename", Icon::Vertex, false, "Rename", "F2", nullptr, none) && it != nullptr) {
        s_inline_rename = it->key, s_inline_focus = true;
        put(s_rename, sizeof(s_rename), it->id);
    }
    ImGui::SameLine(0.0f, 0.0f);
    if (style::icon_button("##duplicate", Icon::Duplicate, false, "Duplicate", nullptr, nullptr, none) &&
        it != nullptr) {
        const auto made = duplicate_keys({it->key}, {1.0, 0.0, 1.0});
        if (made && !made.value().empty())
            select(made.value());
        else if (!made)
            tell_failed(made.error());
    }
    ImGui::SameLine(0.0f, 0.0f);
    if (style::icon_button("##fly", Icon::Focus, false, "Fly to it", nullptr, nullptr, none) && it != nullptr)
        focus_on({it->key});
    ImGui::SameLine(0.0f, 0.0f);
    if (style::icon_button("##delete", Icon::Delete, false, "Delete", nullptr, nullptr, none) && it != nullptr)
        report(remove_keys({it->key}));
    same_line_if_fits(checkbox_width("By priority"));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         std::max(0.0f, ImGui::GetContentRegionAvail().x - checkbox_width("By priority")));
    style::checkbox("By priority", &s_sort_priority);
    style::item_tip("The list with the highest priority first.");
}

void game_zone_rows() {
    State& s = state();
    bool shown = overlay_enabled("map.cameras");
    (void)style::search("##gamefilter", "Search: room 37, fixed...", s_game_filter, sizeof(s_game_filter));
    if (style::checkbox("Draw them", &shown)) set_overlay_enabled("map.cameras", shown);
    style::item_tip("In the picture; a click on one selects it.");
    flow_checkbox("Within 40 m");
    style::checkbox("Within 40 m", &s_game_near);
    style::item_tip("Only the zones within 40 m of the view.");
    if (!s.selection.empty() && is_marker(s.selection.back()))
        if (const std::optional<MapMarker> m = marker_of(s.selection.back()); m && m->kind == "camera")
            s_copy_choice = m->index;
    const std::vector<GameCameraRow> rows = game_camera_rows();
    const me::Vec3 eye = a3(camera_position());
    const float row = ImGui::GetTextLineHeightWithSpacing();
    bool has_choice = false;
    if (ImGui::BeginChild("gamezones", ImVec2(0, row * 7.5f), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY)) {
        list_begin();
        int listed = 0;
        for (const GameCameraRow& r : rows) {
            has_choice = has_choice || r.index == s_copy_choice;
            if (!has_words(r.words, s_game_filter)) continue;
            const double mx = (r.zone[0] + r.zone[1]) * 0.5, mz = (r.zone[2] + r.zone[3]) * 0.5;
            if (s_game_near && r.index != s_copy_choice && std::hypot(mx - eye[0], mz - eye[2]) > 40.0) continue;
            ++listed;
            const bool selected = r.index == s_copy_choice;
            const bool clicked = ImGui::Selectable((r.words + "##" + std::to_string(r.index)).c_str(), selected);
            style::item_tip(r.words.c_str());
            if (list_row(selected) || clicked) {
                s_copy_choice = r.index;
                select({"map:camera:" + std::to_string(r.index)});
                s.reveal.clear();
                set_overlay_enabled("map.cameras", true);
            }
        }
        (void)list_end();
        if (listed == 0) style::note("None here: untick \"Within 40 m\" or fly to a place of the game.");
    }
    ImGui::EndChild();
    const char* const none = has_choice ? nullptr : "Choose a zone of the list first.";
    if (style::flow("Copy to the point",
                    {.icon = Icon::Copy,
                     .tip = "A zone of the mod with every number of the chosen one, its middle at the last clicked "
                            "point of the map and its heights moved with the ground.",
                     .blocked = has_choice && !last_pick().hit ? "Click a point of the map first." : none},
                    true))
        added(copy_game_camera(s_copy_choice, me::Point{last_pick().point.x, last_pick().point.z}, {}), "copied as");
    if (style::flow("Copy in place", {.blocked = none}))
        added(copy_game_camera(s_copy_choice, std::nullopt, {}), "copied as");
    if (style::flow("Fly to it##game", {.icon = Icon::Focus, .blocked = none}))
        focus_on({"map:camera:" + std::to_string(s_copy_choice)});
}

void arm_with(int preset) {
    s_ask.preset = preset;
    arm_camera_zone();
}

// What a camera at `eye` looking at `aim` has in its picture: the four edges of the view and its far frame, as wide
// as the lens.
void view_pyramid(Draw3D& d, const me::Vec3& eye, const me::Vec3& aim, double projection, const Color& color) {
    const std::optional<ViewFrame> frame = view_frame(eye, aim, projection);
    if (!frame) return;
    Vec3 corner[4];
    for (int i = 0; i < 4; ++i) {
        const double sx = i == 0 || i == 3 ? -frame->half_width : frame->half_width,
                     sy = i < 2 ? -frame->half_height : frame->half_height;
        corner[i] = {frame->centre[0] + frame->right[0] * sx + frame->up[0] * sy,
                     frame->centre[1] + frame->right[1] * sx + frame->up[1] * sy,
                     frame->centre[2] + frame->right[2] * sx + frame->up[2] * sy};
        d.line(v3(eye), corner[i], color, 1.5f);
    }
    for (int i = 0; i < 4; ++i) d.line(corner[i], corner[(i + 1) % 4], color, 1.5f);
}

}  // namespace

std::optional<CameraPose> camera_pose(const me::Item& it) {
    CameraPose p;
    if (it.detail == "fixed") {
        if (!it.has_place) return std::nullopt;
        p.eye = it.position;
        p.places = p.turns = true;
        p.aims = it.look_at.has_value();
        p.lens = fixed_lens(it);
        camera_pose_look(&p, fixed_aim(it));
    } else if (it.detail == "path") {
        if (it.outline.empty()) return std::nullopt;
        p.line = it.outline;
        p.point = s_path_of == it.key && s_path_point < static_cast<int>(p.line.size()) ? s_path_point : -1;
        if (p.point >= 0) {
            p.eye = p.line[static_cast<std::size_t>(p.point)];
        } else {
            for (const me::Vec3& q : p.line)
                for (std::size_t k = 0; k < 3; ++k) p.eye[k] += q[k] / static_cast<double>(p.line.size());
        }
        p.places = true;
    } else if (it.detail == "zone" && it.road) {
        // The game takes an edit a frame later: what the record says itself comes first.
        Shape s = shape_of(it);
        s.road = *it.road;
        s.camera_move = static_cast<int>(number_of(it, "camera_move", s.camera_move));
        s.angle_x = static_cast<int>(number_of(it, "fix_angle_x", s.angle_x));
        s.angle_y = static_cast<int>(number_of(it, "fix_angle_y", s.angle_y));
        s.max_y = number_of(it, "road_max_y", s.max_y);
        s.min_y = number_of(it, "road_min_y", s.min_y);
        p.eye = camera_middle(s);
        p.box = s.road;
        p.high = s.min_y, p.low = s.max_y;
        p.places = true;
        if (s.camera_move == 2) {
            p.turns = p.coarse = true;
            p.turn = angle_degrees(s.angle_y);
            p.tilt = angle_degrees(s.angle_x);
        }
    } else {
        return std::nullopt;
    }
    p.from = p.eye;
    return p;
}

void camera_pose_look(CameraPose* pose, const me::Vec3& at) {
    const double x = at[0] - pose->eye[0], y = at[1] - pose->eye[1], z = at[2] - pose->eye[2];
    pose->aim = at;
    if (std::hypot(x, y, z) < 1e-6) return;
    if (std::hypot(x, z) > 1e-6) pose->turn = std::atan2(x, z) * 180.0 / kPi;
    pose->tilt = std::clamp(std::atan2(-y, std::hypot(x, z)) * 180.0 / kPi, -89.0, 89.0);
}

Result<void> camera_pose_put(const std::string& key, const CameraPose& pose, const char* label, int gesture) {
    const me::Item* it = doc() != nullptr ? doc()->find(key) : nullptr;
    const std::optional<CameraPose> now = it != nullptr ? camera_pose(*it) : std::nullopt;
    if (!now) return Result<void>::fail("no camera to move: " + key);
    me::Document& d = *doc();
    Result<void> done = Result<void>::ok();
    const auto step = [&done](const Result<void>& r) {
        if (done && !r) done = r;
    };
    const me::Vec3 by{pose.eye[0] - pose.from[0], pose.eye[1] - pose.from[1], pose.eye[2] - pose.from[2]};
    const std::string kind = it->detail;
    // The item is the document's own and is gone with the first edit.
    const bool follows = kind == "fixed" && number_of(*it, "follow", -1.0) != 0.0;
    d.begin(label, gesture);
    if (kind == "fixed") {
        step(d.set_triple(key, "position", pose.eye));
        if (pose.turned || pose.aims) {
            const double far = std::max(1.0, std::hypot(pose.aim[0] - pose.eye[0], pose.aim[1] - pose.eye[1],
                                                        pose.aim[2] - pose.eye[2]));
            const double turn = pose.turn * kPi / 180.0, tilt = pose.tilt * kPi / 180.0;
            step(d.set_triple(key, "look_at",
                              {pose.eye[0] + std::sin(turn) * std::cos(tilt) * far, pose.eye[1] - std::sin(tilt) * far,
                               pose.eye[2] + std::cos(turn) * std::cos(tilt) * far}));
            // A direction given by hand is held: the share of the character in it goes.
            if (pose.turned && follows) step(d.set_number(key, "follow", 0.0));
        }
        if (pose.lens > 0.0 && pose.lens != now->lens) step(d.set_number(key, "projection", pose.lens));
    } else if (kind == "path") {
        std::vector<me::Vec3> line = pose.line;
        for (std::size_t i = 0; i < line.size(); ++i)
            if (pose.point < 0 || static_cast<int>(i) == pose.point)
                for (std::size_t k = 0; k < 3; ++k) line[i][k] += by[k];
        step(d.set_path(key, line));
    } else {
        std::array<double, 4> box = *pose.box;
        box = {box[0] + by[0], box[1] + by[0], box[2] + by[2], box[3] + by[2]};
        step(d.set_area(key, "road_area", box));
        if (by[1] != 0.0 || pose.high != now->high || pose.low != now->low) {
            // The record holds a height in one byte of sixteenths of a metre.
            step(d.set_number(key, "road_min_y", std::clamp(pose.high + by[1], -8.0, 7.9375)));
            step(d.set_number(key, "road_max_y", std::clamp(pose.low + by[1], -8.0, 7.9375)));
        }
        if (pose.turned && pose.turns) {
            step(d.set_number(key, "fix_angle_y", angle_units(pose.turn)));
            step(d.set_number(key, "fix_angle_x", angle_units(pose.tilt)));
        }
    }
    d.commit();
    return done;
}

Result<void> camera_make_exact(const me::Item& it) {
    const std::optional<CameraPose> pose = camera_pose(it);
    if (!pose || !pose->turns || !pose->coarse) return Result<void>::fail("this camera is not a still shot");
    const std::string key = it.key;
    CameraPose to = *pose;
    const double turn = to.turn * kPi / 180.0, tilt = to.tilt * kPi / 180.0;
    me::Document& d = *doc();
    d.begin_group("exact camera");
    Result<void> done = d.set_camera_kind(key, "fixed", to.eye);
    if (done)
        done = d.set_triple(key, "look_at",
                            {to.eye[0] + std::sin(turn) * std::cos(tilt) * 6.0, to.eye[1] - std::sin(tilt) * 6.0,
                             to.eye[2] + std::cos(turn) * std::cos(tilt) * 6.0});
    if (done) done = d.set_number(key, "follow", 0.0);
    d.end_group();
    return done;
}

void camera_path_choose(const std::string& key, int point) { s_path_of = key, s_path_point = point; }

Result<std::string> add_camera_preset(const std::string& preset, const std::array<double, 4>& zone, double ground,
                                      const std::string& name, const std::optional<CameraShot>& shot) {
    using R = Result<std::string>;
    if (doc() == nullptr) return R::fail("no document is open");
    const int index = preset_index(preset);
    if (index < 0) return R::fail("a preset is street, room, rail or shot");
    if (zone[1] - zone[0] < 0.2 || zone[3] - zone[2] < 0.2) return R::fail("the zone is narrower than 0.2 m");
    Shot from = view_shot();
    if (shot) from = Shot{shot->eye, shot->yaw, shot->pitch};
    return doc()->add_camera_record(preset_record(index, zone, ground, from),
                                    name.empty() ? free_name(preset.c_str()) : name);
}

std::vector<GameCameraRow> game_camera_rows() {
    std::vector<GameCameraRow> out;
    const std::vector<cam::CameraRoad>& base = sh::maps::map_runtime().camera_zones();
    for (std::size_t i = 0; i < base.size(); ++i) {
        if ((base[i].flags & 1) != 0) break;
        const cam::Area& a = base[i].switch_area;
        GameCameraRow row;
        row.index = static_cast<int>(i);
        row.zone = {a.min_x / 16.0, a.max_x / 16.0, a.min_z / 16.0, a.max_z / 16.0};
        row.words = base_words(row.index, base[i]);
        out.push_back(std::move(row));
    }
    return out;
}

Result<std::string> copy_game_camera(int index, const std::optional<me::Point>& to, const std::string& name) {
    using R = Result<std::string>;
    if (doc() == nullptr) return R::fail("no document is open");
    const std::vector<cam::CameraRoad>& base = sh::maps::map_runtime().camera_zones();
    if (index < 0 || index >= static_cast<int>(base.size()))
        return R::fail("the map has no camera zone of that number");
    const cam::CameraRoad& r = base[static_cast<std::size_t>(index)];
    const me::Point from{(r.switch_area.min_x + r.switch_area.max_x) / 32.0,
                         (r.switch_area.min_z + r.switch_area.max_z) / 32.0};
    me::Point shift{0, 0};
    double lift = 0.0;
    if (to) {
        shift = {snap_length((*to)[0] - from[0]), snap_length((*to)[1] - from[1])};
        // Its heights are the world's: they go with the ground, where the ground of both places is known.
        const std::optional<double> there = ground_height(from[0], from[1]), here = ground_height((*to)[0], (*to)[1]);
        if (there && here) lift = *here - *there;
    }
    return doc()->add_camera_record(base_record(r, shift, lift),
                                    name.empty() ? free_name(("game_" + std::to_string(index)).c_str()) : name);
}


void camera_disarm() {
    s_armed = s_path_armed = false;
    s_box_armed = s_walk.armed = 0;
    s_path_new.clear();
}

void arm_camera_zone() {
    put_tool_away();
    s_armed = true;
    state().status = "camera zone: click one corner of the ground the character stands on, then the opposite corner";
}

ImVec2 s_corner_press{-1.0f, -1.0f};
double s_corner_time = 0.0;
bool zone_corner(const me::Vec3& at);

// A click on a wall or on a table means the ground at its place, and the outline drawn from the first corner to the
// pointer shows exactly what the second click takes.
std::optional<me::Vec3> zone_corner_point(const std::vector<me::Vec3>& corners) {
    Vec3 origin, dir, hit;
    if (!pointer_ray(&origin, &dir)) return std::nullopt;
    const double level = !corners.empty() ? corners[0][1] : last_pick().hit ? last_pick().point.y : 0.0;
    std::optional<me::Vec3> at;
    if (ray_surface(origin, dir, &hit)) at = a3(hit);
    // Past an edge of the map's ground, or where the ray meets the first corner's level before anything else.
    if (const std::optional<me::Vec3> flat = pointer_on_level(level)) {
        const auto far = [&origin](const me::Vec3& p) {
            return std::hypot(p[0] - origin.x, p[1] - origin.y, p[2] - origin.z);
        };
        if (!at || (!corners.empty() && far(*flat) < far(*at))) at = flat;
    }
    if (!at) return std::nullopt;
    (*at)[0] = snap_length((*at)[0]);
    (*at)[2] = snap_length((*at)[2]);
    if (const std::optional<double> ground = ground_height((*at)[0], (*at)[2])) (*at)[1] = *ground;
    return at;
}

bool zone_too_thin(std::vector<me::Vec3>& corners, const char* what) {
    const double wide = std::abs(corners[0][0] - corners[1][0]), deep = std::abs(corners[0][2] - corners[1][2]);
    if (wide >= 0.2 && deep >= 0.2) return false;
    corners.pop_back();
    char text[200];
    std::snprintf(text, sizeof(text),
                  "%s: %.1f by %.1f m is too thin; the first corner stays, click the opposite one across the ground",
                  what, wide, deep);
    state().status = text;
    return true;
}

bool camera_zone_armed() { return s_armed; }

bool camera_drawing() {
    return s_ask.open || s_armed || s_path_armed || s_box_armed != 0 || s_walk.armed != 0;
}

bool camera_pick(const Pick& pick) {
    if (s_ask.open) return true;
    if (doc() == nullptr) return false;
    State& s = state();
    if (s_path_armed) {
        me::Vec3 at = a3(pick.point);
        if (!pick.hit) {
            const double level = s_path_new.empty() ? 0.0 : s_path_new.back()[1] + kPathUp;
            if (std::abs(pick.ray_dir.y) < 1e-6) return true;
            const double far = (level - pick.ray_origin.y) / pick.ray_dir.y;
            if (far <= 0.0) return true;
            at = {pick.ray_origin.x + pick.ray_dir.x * far, level, pick.ray_origin.z + pick.ray_dir.z * far};
        }
        // Over the ground a character stands on there, not over the roof or the table the click happened to meet.
        if (const std::optional<double> ground = ground_height(at[0], at[2])) at[1] = *ground;
        if (s_path_new.size() < 64) s_path_new.push_back({at[0], at[1] - kPathUp, at[2]});
        s.status = "camera path: " + std::to_string(s_path_new.size()) + " point(s); Enter ends, Esc cancels";
        return true;
    }
    if (!s_armed) {
        if (s_box_armed != 0 || s_walk.armed != 0) {
            // Where nothing of the map is under the pointer the click is on the level of the first one.
            const double level = s_box_armed == 2 ? s_box_first[1] : s_walk.armed == 2 ? s_walk.a[1] : 0.0;
            me::Vec3 at = a3(pick.point);
            if (!pick.hit) {
                if (std::abs(pick.ray_dir.y) < 1e-6) return true;
                const double far = (level - pick.ray_origin.y) / pick.ray_dir.y;
                if (far <= 0.0) return true;
                at = {pick.ray_origin.x + pick.ray_dir.x * far, level, pick.ray_origin.z + pick.ray_dir.z * far};
            }
            if (s_box_armed == 1) {
                s_box_first = at, s_box_armed = 2;
                s.status = "the camera's box: now the opposite corner";
            } else if (s_box_armed == 2) {
                s_box_armed = 0;
                if (const me::Item* it = doc()->find(s_box_of))
                    set_box(*it, "road_area",
                            {std::min(s_box_first[0], at[0]), std::max(s_box_first[0], at[0]),
                             std::min(s_box_first[2], at[2]), std::max(s_box_first[2], at[2])});
                s.status = "the camera's box is drawn";
            } else if (s_walk.armed == 1) {
                s_walk.a = at, s_walk.armed = 2;
                s.status = "the walk: now where the character stops";
            } else {
                s_walk.b = at, s_walk.armed = 0;
                if (std::hypot(s_walk.b[0] - s_walk.a[0], s_walk.b[2] - s_walk.a[2]) < 0.3)
                    s.status = "the walk: the two ends are one place";
                else
                    start_walk();
            }
            return true;
        }
        if (s_walk.phase == 1 || s_walk.phase == 2) return true;
        const ImGuiIO& io = ImGui::GetIO();
        if (!zones_take_clicks() || io.KeyShift || io.KeyCtrl) return false;
        // The tab's own picking: the zone whose ground is under the pointer, whatever stands on it. Where no zone
        // is, the click is the editor's usual one.
        const std::string key = cycle_zone(pick);
        if (key.empty()) return false;
        select({key});
        return true;
    }
    const std::optional<me::Vec3> at = zone_corner_point(s.pending);
    if (!at) {
        s.status = "camera zone: nothing under the pointer, click the ground";
        return true;
    }
    s_corner_press = ImGui::GetIO().MousePos;
    s_corner_time = ImGui::GetTime();
    return zone_corner(*at);
}

// A corner of the zone being drawn: the first waits for the second, which comes by a second click or where a drag
// from the first lets go.
bool zone_corner(const me::Vec3& at) {
    State& s = state();
    s.pending.push_back(at);
    if (s.pending.size() < 2) {
        s.status = "camera zone: now the opposite corner (a click, or let go of the drag there)";
        return true;
    }
    if (zone_too_thin(s.pending, "camera zone")) return true;
    const std::vector<me::Vec3> p = std::exchange(s.pending, {});
    s_armed = false;
    const int preset = s_ask.preset;
    s_ask = {};
    s_ask.open = true;
    s_ask.preset = preset;
    s_ask.zone = {std::min(p[0][0], p[1][0]), std::max(p[0][0], p[1][0]), std::min(p[0][2], p[1][2]),
                  std::max(p[0][2], p[1][2])};
    s_ask.ground = std::max(p[0][1], p[1][1]);
    put(s_ask.name, sizeof(s_ask.name), name_for(s_ask.zone));
    return true;
}

bool camera_overlay(Draw3D& d) {
    draw_asking();
    State& s = state();
    if (doc() == nullptr) return false;
    camera_flight_update();
    // A drag from the first corner: where it lets go is the opposite one.
    if (s_armed && s.pending.size() == 1 && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        const ImVec2 now = ImGui::GetIO().MousePos;
        // A quick click whose hand slipped is no drag.
        if (std::hypot(now.x - s_corner_press.x, now.y - s_corner_press.y) > 8.0f * ui_scale() &&
            ImGui::GetTime() - s_corner_time > 0.2 && !ImGui::GetIO().WantCaptureMouse)
            if (const std::optional<me::Vec3> at = zone_corner_point(s.pending)) (void)zone_corner(*at);
    }
    if ((s_armed || s_box_armed != 0 || s_walk.armed != 0) && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        s_armed = false;
        s_box_armed = s_walk.armed = 0;
        s.pending.clear();
        s.status = "cancelled";
    }
    draw_check(d);
    if (s_path_armed) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            s_path_armed = false;
            s_path_new.clear();
            s.status = "cancelled";
        } else if (!ImGui::GetIO().WantTextInput &&
                   (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) {
            finish_path();
        }
        for (std::size_t i = 0; i < s_path_new.size(); ++i) {
            d.knob(v3(s_path_new[i]), 8.0f, kShotColor);
            if (i > 0) d.line(v3(s_path_new[i - 1]), v3(s_path_new[i]), kRoadColor, 2.5f);
        }
        if (!s_path_new.empty())
            if (const std::optional<me::Vec3> at = pointer_on_level(s_path_new.back()[1] + kPathUp))
                d.line(v3(s_path_new.back()), {(*at)[0], s_path_new.back()[1], (*at)[2]}, kRoadColor, 1.5f);
    }
    if (s_box_armed == 2)
        if (const std::optional<me::Vec3> at = pointer_on_level(s_box_first[1]))
            rectangle(d, {s_box_first[0], (*at)[0], s_box_first[2], (*at)[2]}, s_box_first[1], kRoadColor, 2.0f);
    if (s_walk.armed == 2 || s_walk.phase != 0) {
        me::Vec3 to = s_walk.b;
        if (s_walk.armed == 2)
            if (const std::optional<me::Vec3> at = pointer_on_level(s_walk.a[1])) to = *at;
        arrow(d, s_walk.a, to, kShotColor, 2.5f);
        if (s_walk.phase == 3 && !s_walk.frames.empty())
            d.circle_xz(v3(s_walk.frames[static_cast<std::size_t>(s_walk.shown)].at), 0.3, kShotColor, 16, 2.0f);
    }
    // The zone a click would take, said before the click.
    s_hover.clear();
    if (zones_take_clicks() && !s_armed && !s_path_armed && s_box_armed == 0 && s_walk.armed == 0 &&
        !s_preview.on && s_grab.what == 0) {
        ZoneUnder z;
        s_hover = hovered_zone(&z);
        if (!s_hover.empty()) {
            fill_polygon({{z.box[0], z.level, z.box[2]},
                          {z.box[1], z.level, z.box[2]},
                          {z.box[1], z.level, z.box[3]},
                          {z.box[0], z.level, z.box[3]}},
                         Color{kCameraColor.r, kCameraColor.g, kCameraColor.b, 0.22f});
            rectangle(d, z.box, z.level, selected_color(), 2.5f);
            ImGui::SetTooltip("%s", z.name.c_str());
        }
    }
    if (s_armed) {
        for (const me::Vec3& p : s.pending) d.knob(v3(p), 8.0f, kCameraColor);
        if (s.pending.size() == 1)
            if (const std::optional<me::Vec3> at = zone_corner_point(s.pending)) {
                const me::Vec3& a = s.pending[0];
                rectangle(d, {a[0], (*at)[0], a[2], (*at)[2]}, a[1], kCameraColor, 2.0f);
            }
    }
    if (s_ask.open) rectangle(d, s_ask.zone, s_ask.ground, kCameraColor, 2.5f);
    if (s_preview.on) {
        const me::Vec3& at = s_preview.at;
        const double yaw = s_preview.facing * kPi / 180.0;
        d.circle_xz(v3(at), 0.35, kShotColor, 20, 2.0f);
        arrow(d, at, {at[0] + std::sin(yaw) * 0.9, at[1], at[2] + std::cos(yaw) * 0.9}, kShotColor, 2.0f);
    }
    if (s_grab.what == 0 && camview_overlay(d)) return true;
    bool taken = false;
    if (s_grab.what != 0) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            drag_grab();
            taken = true;
        } else {
            s_grab = {};
        }
    } else if (s.element == Element::Object && s.tool <= Tool::Scale && !s_armed && !s_path_armed) {
        const std::vector<std::string> keys = selected_things();
        if (keys.size() == 1)
            if (const me::Item* it = doc()->find(keys[0]); it != nullptr && it->kind == me::Kind::Camera)
                taken = !camera_flying() && (camera_gizmo(d) || handles(d, *it));
    }
    return taken;
}

void draw_camera_item(Draw3D& d, const me::Item& it, bool selected) {
    if (selected && camera_flying()) return;  // its marks would stand in its own picture
    const Shape s = shape_of(it);
    Color color = selected ? selected_color() : kCameraColor;
    if (!selected) color.a *= state().layers.opacity;
    const float width = selected ? 3.0f : 1.5f;
    const double y = zone_level(it);
    if (it.points.size() == 2) {
        const std::array<double, 4> zone = switch_box(it);
        if (selected) {
            Color tint = kSelected;
            tint.a = 0.08f + 0.22f * (state().layers.pulse ? pulse() : 1.0f);
            fill_polygon({{zone[0], y, zone[2]}, {zone[1], y, zone[2]}, {zone[1], y, zone[3]}, {zone[0], y, zone[3]}},
                         tint);
        }
        // From far a zone is its outline: no name under 80 pixels, and under 14 nothing else of it either.
        const Vec3 middle{(zone[0] + zone[1]) * 0.5, y, (zone[2] + zone[3]) * 0.5};
        const double across = std::max(zone[1] - zone[0], zone[3] - zone[2]);
        const bool chosen = selected || it.key == s_hover;
        if (!chosen && d.pixels(middle, across) < 14.0f) {
            color.a *= 0.6f;
            rectangle(d, zone, y, color, 1.0f);
            return;
        }
        rectangle(d, zone, y, color, width);
        d.label({(zone[0] + zone[1]) * 0.5, y, zone[2] - 0.35},
                it.id + ": " + behaviour_words(it, s) + ", " + kTypeShort[std::clamp(s.road_type, 0, 5)] + " (" +
                    std::to_string(priority_of(s.road_type)) + ")",
                color, {across, chosen, false});
        // Where two zones of the mod cover one ground: the border of what they share, with who has it.
        for (const me::Item& other : doc()->items()) {
            if (other.kind != me::Kind::Camera || other.points.size() != 2 || other.key <= it.key) continue;
            const std::array<double, 4> b = switch_box(other);
            if (!boxes_meet(zone, b)) continue;
            const std::array<double, 4> both{std::max(zone[0], b[0]), std::min(zone[1], b[1]), std::max(zone[2], b[2]),
                                             std::min(zone[3], b[3])};
            const int won = winner(rank_of(it), s.road_type, rank_of(other), shape_of(other).road_type);
            // Who has the shared ground is a remark: for the selected zone of the two, or from near.
            const std::vector<std::string>& chosen_keys = state().selection;
            const bool mine =
                selected || std::find(chosen_keys.begin(), chosen_keys.end(), other.key) != chosen_keys.end();
            const double shared = std::max(both[1] - both[0], both[3] - both[2]);
            rectangle(d, both, y - 0.02, kOverlapColor, mine ? 2.0f : 1.0f);
            d.label({(both[0] + both[1]) * 0.5, y - 0.02, (both[2] + both[3]) * 0.5},
                    won == 0 ? "both: the one entered first" : (won > 0 ? it.id : other.id) + " wins here",
                    kOverlapColor, {shared, mine, true});
        }
    }
    if (it.detail == "fixed") {
        if (!it.has_place) return;
        d.cross(v3(it.position), 0.35, color, width);
        if (it.look_at) arrow(d, it.position, *it.look_at, color, selected ? 2.0f : 1.0f);
        // Without a point to keep it looks at the character: shown for one in the middle of its ground.
        if (selected && it.points.size() == 2) view_pyramid(d, it.position, fixed_aim(it), fixed_lens(it), kShotColor);
        return;
    }
    if (it.detail == "path") {
        // The line as the camera goes by it, and (thin) the straight spans between the points it is made of.
        const std::vector<cam::Vec3> line = path_shot(it).line;
        Color road = kRoadColor;
        if (!selected) road.a *= 0.7f * state().layers.opacity;
        for (std::size_t i = 0; i + 1 < line.size(); ++i)
            d.line(v3(metres_of(line[i])), v3(metres_of(line[i + 1])), road, selected ? 3.0f : 1.8f);
        for (std::size_t i = 0; i < it.outline.size(); ++i) {
            if (selected && i + 1 < it.outline.size())
                d.line(v3(it.outline[i]), v3(it.outline[i + 1]), Color{road.r, road.g, road.b, 0.35f}, 1.0f);
            // Each point stands over the ground: its height is seen by the post under it.
            if (selected) d.line(v3(it.outline[i]), {it.outline[i][0], y, it.outline[i][2]}, road, 1.0f);
            if (!selected) d.cross(v3(it.outline[i]), 0.12, road, 1.5f);
        }
        return;
    }
    if (it.detail != "zone" || (!selected && !it.road)) return;
    // The camera's box: on the zone's ground, and at the heights the camera keeps when its rule names them.
    Color road = kRoadColor;
    if (!selected) road.a *= 0.55f * state().layers.opacity;
    rectangle(d, s.road, y, road, selected ? 2.5f : 1.2f);
    const bool heights = s.move_y != 0 || s.camera_move == 2;
    if (heights && std::abs(s.max_y) < 60.0 && std::abs(s.min_y) < 60.0) {
        rectangle(d, s.road, s.max_y, road, selected ? 2.0f : 1.0f);
        if (s.min_y != s.max_y) rectangle(d, s.road, s.min_y, road, selected ? 2.0f : 1.0f);
        const double xs[4] = {s.road[0], s.road[1], s.road[1], s.road[0]},
                     zs[4] = {s.road[2], s.road[2], s.road[3], s.road[3]};
        for (int i = 0; i < 4; ++i) d.line({xs[i], y, zs[i]}, {xs[i], std::min(s.min_y, s.max_y), zs[i]}, road, 1.0f);
    }
    const me::Vec3 from = camera_middle(s);
    if (s.camera_move == 2) {
        const me::Vec3 dir = shot_direction(s);
        arrow(d, from, {from[0] + dir[0] * 2.5, from[1] + dir[1] * 2.5, from[2] + dir[2] * 2.5}, kShotColor,
              selected ? 2.5f : 1.2f);
        if (selected) view_pyramid(d, from, {from[0] + dir[0], from[1] + dir[1], from[2] + dir[2]}, 224, kShotColor);
    } else if (s.camera_move == 1 && selected) {
        // The two ends of the turn the camera keeps to.
        for (const int units : {s.angle_x, s.angle_y}) {
            const double yaw = angle_degrees(units) * kPi / 180.0;
            d.line(v3(from), {from[0] + std::sin(yaw) * 2.5, from[1], from[2] + std::cos(yaw) * 2.5}, kShotColor, 1.5f);
        }
    }
}

// --- a zone tried, a zone's behaviour switched as a whole ---

namespace {

// The player is put in the middle of the zone's ground and the Camera view shows what the game's camera does for him
// there; the editor's own view stays where it is.
void test_zone(const me::Item& it) {
    std::array<double, 4> box{};
    if (it.points.size() == 2) {
        box = switch_box(it);
    } else if (it.has_place) {
        box = {it.position[0], it.position[0], it.position[2], it.position[2]};
    } else {
        state().status = "the zone has no ground of its own to stand on";
        return;
    }
    const double x = (box[0] + box[1]) * 0.5, z = (box[2] + box[3]) * 0.5;
    report(camera_preview({x, ground_near(x, z), z}, s_preview.on ? s_preview.facing : 0.0));
    state().status = "testing " + it.id + ": the player stands in its middle, the Camera view shows its picture";
}

constexpr const char* kBehaviourNames[] = {
    "Follows the character",   "From a corner of the room", "On a straight rail",  "Fixed shot from this view",
    "Stands still at a point", "On a line you draw",        "On a curve you draw", "Along a path, looking along it"};
constexpr const char* kBehaviourTips[] = {
    "Street: the camera walks behind the character anywhere inside the zone (a zone of the game).",
    "Room: the camera stands in the corner of the zone nearest to your view and turns to him (a zone of the game).",
    "Corridor: the camera rides a straight line along the middle of the zone, a step behind him, looking at him "
    "(a zone of the game: the line is its road_area, drawn yellow).",
    "The camera stands where your view is now and looks the same way (a zone of the game).",
    "A fixed camera of the mod at your view's place, turning to the character (kind fixed).",
    "The mod's path: the camera stands on a line of points you place and drag, at the point nearest to him; the "
    "line goes straight from point to point (kind path, smooth off).",
    "The same on a curve through the points (kind path, smooth on).",
    "On the path, behind him along the line and looking along it, as a dolly does (kind path, look_along)."};
constexpr int kBehaviours = static_cast<int>(std::size(kBehaviourNames));

// Which of the eight it is; -1: a zone of the game's kind whose numbers are its own (no preset says which).
int behaviour_of(const me::Item& it) {
    if (it.detail == "fixed") return 4;
    if (it.detail != "path") return -1;
    if (number_of(it, "look_along", 0) != 0) return 7;
    return number_of(it, "smooth", 1) != 0 ? 6 : 5;
}

// The keys a zone keeps through a change of behaviour: what it is for, not how its camera moves.
constexpr const char* kKeptKeys[] = {"story", "priority", "required_flags", "forbidden_flags", "description"};

// The record replaced by a new one of the same name in one step of the undo list.
Result<std::string> rebuild_zone(const me::Item& it, Value record, const char* label) {
    me::Document& d = *doc();
    if (Result<Value> old = sh::json::parse(d.record_text(it.key)); old && old.value().is_object())
        for (const char* key : kKeptKeys)
            if (const Value* v = old.value().find(key)) record.set(key, *v);
    const std::string prefix = state().mod_id + ":";
    const std::string name = it.id.starts_with(prefix) ? it.id.substr(prefix.size()) : it.id;
    d.begin_group(label);
    Result<std::string> made = Result<std::string>::fail("");
    if (const Result<void> gone = d.remove(it.key); !gone) {
        made = Result<std::string>::fail(gone.error());
    } else {
        made = d.add_camera_record(record, name);
    }
    d.end_group();
    return made;
}

void switch_behaviour(const me::Item& it, int behaviour) {
    me::Document& d = *doc();
    const std::array<double, 4> zone = switch_box(it);
    const double mid_x = (zone[0] + zone[1]) * 0.5, mid_z = (zone[2] + zone[3]) * 0.5;
    const double ground = ground_near(mid_x, mid_z);
    const bool path = it.detail == "path";
    std::string key = it.key;
    Result<void> done = Result<void>::ok();
    if (behaviour <= 3) {
        if (path) {
            const Result<std::string> made =
                rebuild_zone(it, preset_record(behaviour, zone, ground, view_shot()), kBehaviourNames[behaviour]);
            done = made ? Result<void>::ok() : Result<void>::fail(made.error());
            if (made) key = made.value();
        } else {
            done = apply_preset(it, behaviour);
        }
    } else if (behaviour == 4) {
        if (path) {
            const Result<std::string> made = rebuild_zone(it, preset_record(3, zone, ground, view_shot()), "fixed");
            done = made ? Result<void>::ok() : Result<void>::fail(made.error());
            if (made) key = made.value();
        }
        if (done) done = d.set_camera_kind(key, "fixed", view_shot().eye);
    } else if (!path) {
        // A line along the longer side of the ground, two and a half metres over it: beside the ground on the side
        // of the editor's view (the camera looks across at the character), or for the dolly along its middle. A
        // curve bends a metre and a half toward the ground in its middle. Its points are dragged afterwards.
        const bool along_x = zone[1] - zone[0] >= zone[3] - zone[2];
        const me::Vec3 eye = view_shot().eye;
        const double inset = 0.5, y = ground - 2.5;
        double line = along_x ? mid_z : mid_x, bend = 0.0;
        if (behaviour != 7) {
            const bool low = along_x ? eye[2] < mid_z : eye[0] < mid_x;
            line = along_x ? (low ? zone[2] - 1.0 : zone[3] + 1.0) : (low ? zone[0] - 1.0 : zone[1] + 1.0);
            bend = low ? 1.5 : -1.5;
        }
        std::vector<me::Vec3> points;
        if (along_x) {
            points = {{zone[0] + inset, y, line}, {zone[1] - inset, y, line}};
        } else {
            points = {{line, y, zone[2] + inset}, {line, y, zone[3] - inset}};
        }
        if (behaviour >= 6) {
            const me::Vec3 middle = along_x ? me::Vec3{mid_x, y, line + bend} : me::Vec3{line + bend, y, mid_z};
            points.insert(points.begin() + 1, middle);
        }
        Value list = Value::empty_array();
        for (const me::Vec3& p : points) {
            Value triple = Value::empty_array();
            for (const double v : p) triple.array_mut().push_back(real(v));
            list.array_mut().push_back(std::move(triple));
        }
        Value record = Value::empty_object();
        record.set("kind", Value::from_string("path"));
        record.set("switch_area", area_value(zone));
        record.set("points", std::move(list));
        record.set("smooth", Value::from_bool(behaviour >= 6));
        if (behaviour == 7) record.set("look_along", Value::from_bool(true));
        const Result<std::string> made = rebuild_zone(it, std::move(record), kBehaviourNames[behaviour]);
        done = made ? Result<void>::ok() : Result<void>::fail(made.error());
        if (made) key = made.value();
    } else if (behaviour == 6 && it.outline.size() == 2) {
        // A curve of two points is still straight: a third one goes in its middle, a metre and a half toward the
        // middle of the ground.
        const me::Vec3 a = it.outline[0], b = it.outline[1];
        me::Vec3 middle{(a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5, (a[2] + b[2]) * 0.5};
        const double to_x = mid_x - middle[0], to_z = mid_z - middle[2], far = std::hypot(to_x, to_z);
        if (far > 1e-3) middle[0] += to_x / far * 1.5, middle[2] += to_z / far * 1.5;
        Value record = Value::empty_object();
        if (Result<Value> old = sh::json::parse(d.record_text(it.key)); old && old.value().is_object())
            record = old.value();
        record.erase("id");
        Value list = Value::empty_array();
        for (const me::Vec3& p : {a, middle, b}) {
            Value triple = Value::empty_array();
            for (const double v : p) triple.array_mut().push_back(real(v));
            list.array_mut().push_back(std::move(triple));
        }
        record.set("points", std::move(list));
        record.set("smooth", Value::from_bool(true));
        record.set("look_along", Value::from_bool(false));
        const Result<std::string> made = rebuild_zone(it, std::move(record), kBehaviourNames[behaviour]);
        done = made ? Result<void>::ok() : Result<void>::fail(made.error());
        if (made) key = made.value();
    } else {
        d.begin_group(kBehaviourNames[behaviour]);
        done = d.set_switch(key, "smooth", behaviour >= 6);
        if (done) done = d.set_switch(key, "look_along", behaviour == 7);
        d.end_group();
    }
    if (!done) {
        tell_failed(done.error());
        return;
    }
    select({key});
    state().status = it.id + " now: " + kBehaviourNames[behaviour] + " (the Camera view shows it)";
    if (const me::Item* now = doc()->find(key)) test_zone(*now);
}

}  // namespace

bool set_camera_behaviour(const std::string& key, const std::string& name) {
    static constexpr const char* kIds[] = {"follows", "corner", "rail", "shot", "still", "line", "curve", "along"};
    static_assert(std::size(kIds) == std::size(kBehaviourNames));
    const me::Item* it = doc() != nullptr ? doc()->find(key) : nullptr;
    if (it == nullptr || it->kind != me::Kind::Camera) return false;
    for (std::size_t i = 0; i < std::size(kIds); ++i)
        if (name == kIds[i]) {
            const me::Item copy = *it;
            switch_behaviour(copy, static_cast<int>(i));
            return true;
        }
    return false;
}

void camera_rows(const me::Item& it) {
    me::Document& d = *doc();
    const std::string chosen_key = it.key;
    const Shape s = shape_of(it);
    const bool zone = it.detail == "zone", path = it.detail == "path";
    name_row(it);
    if (it.detail == "off") {
        style::value_row("Behaviour", behaviour_words(it, s),
                         "Switches the map's zone named by \"replaces\" off while its condition holds; it has nothing "
                         "else.");
        return;
    }
    const int now = behaviour_of(it);
    const std::string words = now >= 0 ? std::string(kBehaviourNames[now]) : behaviour_words(it, s);
    constexpr const char* kSwitchTip =
        "The camera's behaviour, switched as a whole: the numbers of the old one go, the name, the ground, the story "
        "and the conditions stay. One step of the undo list.";
    style::row("Behaviour", kSwitchTip);
    if (ImGui::BeginCombo("##behaviour", words.c_str())) {
        for (int i = 0; i < kBehaviours; ++i) {
            if (ImGui::Selectable(kBehaviourNames[i], i == now)) switch_behaviour(it, i);
            style::item_tip(kBehaviourTips[i]);
        }
        ImGui::EndCombo();
    }
    style::item_tip(words.c_str());
    explain(kSwitchTip);
    if (live(it.id) == nullptr) style::problem("The game does not take this record: see the status line.");
    if (wide_button("Test this zone",
                    {.icon = Icon::Play,
                     .tip = "Puts the player in the middle of the zone's ground and shows the Camera view: the game's "
                            "camera for him there. Your own view does not move."}))
        test_zone(it);
    camera_tool_rows(it);
    if (doc()->find(chosen_key) == nullptr) return;

    constexpr const char* kGroundTip =
        "Where the character stands: the zone engages while he is on this ground; its corners are the white handles "
        "(switch_area).";
    if (it.points.size() == 2 && style::section("Ground", true, Icon::Nothing, Icon::Help, kGroundTip)) {
        std::array<double, 4> box = switch_box(it);
        if (box_rows("switch", &box, kGroundTip) && box[0] < box[1] && box[2] < box[3]) set_box(it, "switch_area", box);
    }

    if (zone) {
        if (style::section("The camera's box")) {
            bool own = it.road.has_value();
            if (tick_row("Its own box", &own,
                         "Where the camera may go (road_area). Without one it may go wherever the character stands.")) {
                if (own) {
                    set_box(it, "road_area", s.road);
                } else {
                    report(d.erase_field(it.key, "road_area"));
                }
            }
            if (it.road) {
                std::array<double, 4> box = s.road;
                if (box_rows("road", &box,
                             "The camera is kept inside this box (orange handles; the middle moves it whole). A box "
                             "that is a line is a rail, one that is a point is a place the camera stands at."))
                    set_box(it, "road_area", box);
            }
            const bool drawing = s_box_armed != 0 && s_box_of == it.key;
            if (style::flow(drawing ? "Click two corners... (Esc)###draw_box" : "Draw the box###draw_box",
                            {.tip = "Two clicks: one corner, then the opposite one.", .on = drawing}, true)) {
                const bool was = s_box_armed != 0;
                if (!was) put_tool_away();
                s_box_armed = was ? 0 : 1;
                s_box_of = it.key;
                if (s_box_armed != 0) state().status = "the camera's box: click one corner, then the opposite one";
            }
            constexpr const char* kFitTip =
                "The box becomes the ground shrunk to the collision walls seen from the zone's middle (or from the "
                "last "
                "clicked point inside it). The engine keeps the camera a metre inside its box, so the box is put 0.7 m "
                "past each wall: the camera then stays 0.3 m before it. A side without a wall keeps the ground's edge.";
            if (style::flow("Fit to the walls", {.tip = kFitTip})) fit_box(it);
            explain(kFitTip);
            if (it.road && s.camera_move != 0) {
                const double wide = std::min(s.road[1] - s.road[0], s.road[3] - s.road[2]);
                if (wide > 0.0 && wide < 2.0)
                    style::note("Narrower than 2 m: the camera stays on the middle line of the box.");
            }
            if (wide_button(
                    "Take the shot from the view",
                    {.icon = Icon::Camera,
                     .tip = "Fly to the picture you want, then press: the camera stands where the view is (and, "
                            "unless it turns to the character, looks the way the view looks)."})) {
                const Shot view = view_shot();
                d.begin_group("camera from the view");
                report(d.set_area(it.key, "road_area", {view.eye[0], view.eye[0], view.eye[2], view.eye[2]}));
                report(d.set_number(it.key, "road_max_y", view.eye[1]));
                report(d.set_number(it.key, "road_min_y", view.eye[1]));
                if (s.camera_move == 0 || s.camera_move == 2) {
                    report(d.set_number(it.key, "camera_move", 2));
                    report(d.set_number(it.key, "move_y", 3));
                    report(d.set_number(it.key, "fix_angle_x", angle_units(-view.pitch)));
                    report(d.set_number(it.key, "fix_angle_y", angle_units(view.yaw)));
                }
                d.end_group();
            }
        }
        if (style::section("Travel and height")) {
            int move = std::clamp(s.camera_move, 0, 4);
            if (pick_row(
                    "Travel", &move, kMoves, 5,
                    "camera_move: how the camera travels: behind the character, from its box turning to him, or in "
                    "one direction (a rail or a still shot)."))
                set_number(it, "camera_move", move);
            int size = std::clamp(s.area_size, 0, 3);
            if (pick_row("Distance", &size, kSizes, 4,
                         "area_size: how far behind the character a follow camera keeps."))
                set_number(it, "area_size", size);
            int rule = std::clamp(s.move_y, 0, 3);
            if (pick_row(
                    "Height", &rule, kMoveY, 4,
                    "move_y: the rule of the camera's height; the two heights below are its limits (y of the world: "
                    "up is minus)."))
                set_number(it, "move_y", rule);
            constexpr const char* kHeights =
                "The highest (road_min_y) and the lowest (road_max_y) the camera goes; when the height goes by the "
                "distance: when the character is near and when he is far.";
            double min_y = s.min_y, max_y = s.max_y;
            if (drag_row("Highest", &min_y, 0.02f, "%.2f", kHeights)) set_number(it, "road_min_y", min_y, true);
            if (drag_row("Lowest", &max_y, 0.02f, "%.2f", nullptr)) set_number(it, "road_max_y", max_y, true);
            if (it.points.size() == 2) {
                const std::array<double, 4> box = switch_box(it);
                if (const auto ground = ground_height((box[0] + box[1]) * 0.5, (box[2] + box[3]) * 0.5)) {
                    char text[64];
                    std::snprintf(text, sizeof(text), "%.2f to %.2f m", *ground - std::max(min_y, max_y),
                                  *ground - std::min(min_y, max_y));
                    style::value_row("Over the ground", text, "Above the ground in the middle of the zone.");
                }
            }
            const char* const turn_tip =
                s.camera_move == 1 ? "A camera that turns to the character keeps its turn between the two (0 looks to "
                                     "+z, 90 to +x); the same number twice holds one direction (fix_angle_x, "
                                     "fix_angle_y)."
                : s.camera_move == 2 ? "The way the camera looks: the turn (0 looks to +z, 90 to +x; the pink handle) "
                                       "and the tilt (minus looks down; Ctrl with the handle). Steps of 1.4 degrees "
                                       "(fix_angle_x, fix_angle_y)."
                                     : "Used only by a camera that turns to him or keeps one direction (fix_angle_x, "
                                       "fix_angle_y).";
            double yaw = angle_degrees(s.angle_y), tilt = angle_degrees(s.angle_x);
            if (drag_row(s.camera_move == 1 ? "Turns from" : "Tilt", &tilt, 1.4f, "%.0f\xC2\xB0", turn_tip))
                set_number(it, "fix_angle_x", angle_units(tilt), true);
            if (drag_row(s.camera_move == 1 ? "Turns to" : "Turn", &yaw, 1.4f, "%.0f\xC2\xB0",
                         s_hints ? nullptr : turn_tip))
                set_number(it, "fix_angle_y", angle_units(yaw), true);
        }
    } else if (path) {
        path_rows(it);
    } else if (style::section("Camera")) {
        const auto triple_row = [&](const char* label, const char* field, me::Vec3 v, const char* tip) {
            const bool changed =
                style::vector_row(label, v.data(), 3, static_cast<float>(state().step * 0.2), "%.3f", false, 0, tip);
            if (ImGui::IsItemActivated()) s_row_gesture = next_gesture();
            if (changed) {
                d.begin("set", s_row_gesture);
                report(d.set_triple(it.key, field, v));
                d.commit();
            }
            explain(tip);
        };
        triple_row("Position", "position", it.position,
                   "Where the camera stands (pink handle; Ctrl drags it up and down).");
        bool keeps = it.look_at.has_value();
        if (tick_row("Keeps a point", &keeps,
                     "It keeps a point in the picture (look_at). Without one the camera aims at the character.")) {
            if (keeps) {
                const me::Vec3 mid{(it.points[0][0] + it.points[1][0]) * 0.5, it.position[1] + 1.5,
                                   (it.points[0][1] + it.points[1][1]) * 0.5};
                report(d.set_triple(it.key, "look_at", mid));
            } else {
                d.begin_group("no look_at");
                report(d.erase_field(it.key, "follow"));
                report(d.erase_field(it.key, "look_at"));
                d.end_group();
            }
        }
        if (it.look_at) {
            triple_row("The point", "look_at", *it.look_at, "The point it keeps in the picture (look_at).");
            double follow = number_of(it, "follow", 0.5);
            if (drag_row("Follows him", &follow, 0.01f, "%.2f",
                         "The camera aims between the point and the character: 0 the point, 1 the character (follow)."))
                set_number(it, "follow", std::clamp(follow, 0.0, 1.0), true);
        }
        if (wide_button("Stand it at the view", {.icon = Icon::Camera})) {
            const Shot view = view_shot();
            const double yaw = view.yaw * kPi / 180.0, pitch = view.pitch * kPi / 180.0;
            d.begin_group("camera from the view");
            report(d.set_triple(it.key, "position", view.eye));
            if (it.look_at)
                report(d.set_triple(
                    it.key, "look_at",
                    {view.eye[0] + std::sin(yaw) * std::cos(pitch) * 6.0, view.eye[1] + std::sin(pitch) * 6.0,
                     view.eye[2] + std::cos(yaw) * std::cos(pitch) * 6.0}));
            d.end_group();
        }
        double projection = number_of(it, "projection", 224);
        if (drag_row("Lens", &projection, 1.0f, "%.0f",
                     "The lens in the zone: the game's is 224, a larger number zooms in (projection)."))
            set_number(it, "projection", std::clamp(projection, 64.0, 4096.0), true);
        bool cut = number_of(it, "cut", 0) != 0;
        if (tick_row("Cut", &cut,
                     "The camera jumps to its place and back instead of gliding (a glide may pass through a wall)."))
            report(d.set_switch(it.key, "cut", cut));
    }

    if (style::section("Priority")) {
        int rank = rank_of(it);
        constexpr const char* kRankTip =
            "A number only mods have: of the zones the character stands on, the one with the largest wins at once, "
            "before the kind below and before the nearest ground. 0 (no key): as the game chooses. The zones of the "
            "game itself all count as 0.";
        const bool changed = style::integer_row("Priority", &rank, -100, 100, kRankTip);
        if (ImGui::IsItemActivated()) s_row_gesture = next_gesture();
        explain(kRankTip);
        if (changed) {
            if (rank == 0)
                report(d.erase_field(it.key, "priority"));
            else
                set_number(it, "priority", std::clamp(rank, -100, 100), true);
        }
        int type = std::clamp(s.road_type, 0, 5);
        if (pick_row(
                "Kind", &type, kTypes, 6,
                "road_type: who wins where zones overlap: an event zone as soon as the character is inside it, then "
                "effects, then roads; among equals the nearer zone, and the one in force keeps a small advantage. "
                "3 and 4 count as 0; 5 is for the self view only."))
            set_number(it, "road_type", type);
        style::note("Other zones on its ground:");
        overlap_rows(it, s);
    }
    if (style::section("Aim and switches", false)) {
        double watch = s.watch;
        if (drag_row("Aim height", &watch, 0.02f, "%.2f",
                     "The height of the point of the character the camera aims at, from his feet; minus is up "
                     "(watch_offset_y)."))
            set_number(it, "watch_offset_y", watch, true);
        if (zone) {
            for (const FlagRow& f : kFlags) {
                bool on = (s.flags & f.bit) != 0;
                const std::string tip = std::string(f.tip) + " (flags, " + std::to_string(f.bit) + ")";
                if (tick_row(f.label, &on, tip.c_str()))
                    set_number(it, "flags", on ? s.flags | f.bit : s.flags & ~f.bit);
            }
            int flare = s.lens_flare;
            constexpr const char* kFlareTip = "The lens flare of the map's light in the zone; 0: none (lens_flare).";
            const bool changed = style::integer_row("Lens flare", &flare, 0, 15, kFlareTip);
            if (ImGui::IsItemActivated()) s_row_gesture = next_gesture();
            explain(kFlareTip);
            if (changed) set_number(it, "lens_flare", std::clamp(flare, 0, 15), true);
        }
        bool enabled = number_of(it, "enabled", 1) != 0;
        if (tick_row("On at the start", &enabled,
                     "On when the map loads (enabled). Off: the zone waits for a script's sh.camera.zone_enable."))
            report(d.set_switch(it.key, "enabled", enabled));
        bool before = number_of(it, "before_walls", 0) != 0;
        if (tick_row(
                "Before walls", &before,
                "Never behind a collision wall (before_walls). A rule of mods, not of the original game: in this "
                "zone the picture is taken from before the nearest collision wall between the character's head and "
                "the camera. For every zone and outside them: \"Rule of the map\"."))
            report(d.set_switch(it.key, "before_walls", before));
        static char story[96];
        static std::string story_of;
        if (story_of != it.key + it.story) {
            story_of = it.key + it.story;
            put(story, sizeof(story), it.story);
        }
        constexpr const char* kStoryTip =
            "The zone is on only in this story (its id in full, Enter sets it); empty: in every story. Flags it "
            "follows "
            "(required_flags, forbidden_flags) are written in the file.";
        style::row("Story", kStoryTip);
        if (ImGui::InputTextWithHint("##story", "Every story", story, sizeof(story),
                                     ImGuiInputTextFlags_EnterReturnsTrue))
            report(d.set_text(it.key, "story", story));
        explain(kStoryTip);
    }
    if (style::section("Its shot")) preview_rows(it);
}

void camera_panel_rows() {
    if (style::button("Camera zones...",
                      {.icon = Icon::Camera,
                       .key = "F4",
                       .tip = "Zones, fixed cameras, rails and their checks are in the Cameras panel.",
                       .width = -1.0f}))
        show_panel("mapedit.cameras");
}

std::vector<std::pair<std::string, std::string>> camera_zones_under(const Pick& pick) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const ZoneUnder& z : zones_under(a3(pick.ray_origin), a3(pick.ray_dir))) out.emplace_back(z.key, z.name);
    return out;
}

CameraCheckReport check_cameras() {
    CameraCheckReport out;
    if (doc() == nullptr) return out;
    run_check();
    s_check.shown = true;
    out.places = s_check.points;
    out.behind = s_check.bad;
    out.held = s_check.held;
    out.zones = s_check.zones;
    for (const Check::Glide& g : s_check.glides) out.glides.push_back(g.words);
    return out;
}

void camera_selection_rows(const me::Item& it) {
    (void)it;
    style::note("Its behaviour, ground and heights are in the Cameras panel.");
    if (style::button("Edit in Cameras", {.icon = Icon::Camera, .width = -1.0f})) show_panel("mapedit.cameras");
}

namespace {

// One kind of a new zone in the menu: its name and, under it, what it does.
bool new_zone_item(const char* name, const char* words, const char* blocked = nullptr) {
    const float wide = style::px(330), pad = style::px(6);
    const ImVec2 text = ImGui::CalcTextSize(words, nullptr, false, wide - 2.0f * pad);
    const float line = ImGui::GetTextLineHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::PushID(name);
    const bool pressed = ImGui::Selectable("##kind", false, blocked != nullptr ? ImGuiSelectableFlags_Disabled : 0,
                                           ImVec2(wide, line + text.y + pad * 2.0f));
    ImGui::PopID();
    if (blocked != nullptr) style::item_tip(blocked);
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddText(style::font(style::Face::Strong), ImGui::GetFontSize(), ImVec2(at.x + pad, at.y + pad),
                  blocked != nullptr ? style::kDisabled : style::kText, name);
    list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(at.x + pad, at.y + pad + line),
                  blocked != nullptr ? style::kDisabled : style::kSecondary, words, nullptr, wide - 2.0f * pad);
    return pressed;
}

void new_zone_menu() {
    State& s = state();
    if (new_zone_item("Follows", "Two clicks on the ground: a zone where the camera follows behind the character."))
        arm_with(0);
    if (new_zone_item("From a corner", "Two clicks: the camera stands in a corner of the room and turns to him."))
        arm_with(1);
    if (new_zone_item("Rail", "Two clicks: the camera travels a straight line along the longer side of the ground."))
        arm_with(2);
    if (new_zone_item("Path",
                      "Click the points of a line on the ground, Enter ends: the camera stands on that line "
                      "beside the character, or behind him along it, and travels it smoothly.")) {
        put_tool_away();
        s_path_armed = true;
        s.status = "camera path: click its points on the ground one after another; Enter ends, Esc cancels";
    }
    if (new_zone_item(
            "Fixed shot from this view",
            "Fly to the picture, then two clicks on the ground it is for: the camera stands where the view is "
            "and looks the same way."))
        arm_with(3);
    // The ground of a floor or a room that is selected, as it is.
    const me::Item* base = nullptr;
    if (!s.selection.empty())
        if (const me::Item* it = doc()->find(s.selection.back());
            it != nullptr && (it->kind == me::Kind::Floor || it->kind == me::Kind::Room) && it->points.size() == 2)
            base = it;
    if (!new_zone_item("Over the selected floor or room",
                       "Its ground is the selected collision floor or room; a window asks its name and behaviour.",
                       base == nullptr ? "Select a collision floor or a room first." : nullptr) ||
        base == nullptr)
        return;
    const int preset = s_ask.preset;
    s_ask = {};
    s_ask.open = true;
    s_ask.preset = preset;
    s_ask.zone = {std::min(base->points[0][0], base->points[1][0]), std::max(base->points[0][0], base->points[1][0]),
                  std::min(base->points[0][1], base->points[1][1]), std::max(base->points[0][1], base->points[1][1])};
    s_ask.ground = base->kind == me::Kind::Floor
                       ? base->y
                       : ground_near((s_ask.zone[0] + s_ask.zone[1]) * 0.5, (s_ask.zone[2] + s_ask.zone[3]) * 0.5);
    put(s_ask.name, sizeof(s_ask.name), name_for(s_ask.zone));
}

void new_zone_row() {
    State& s = state();
    if (s_path_armed) {
        style::warning("Path: %zu %s; click more on the ground.", s_path_new.size(),
                       s_path_new.size() == 1 ? "point" : "points");
        if (style::flow("Done", {.weight = style::Weight::Primary, .key = "Enter"}, true)) finish_path();
        if (style::flow("Cancel", {.key = "Esc"})) s_path_armed = false, s_path_new.clear();
        return;
    }
    if (s_armed) {
        style::warning("Click two corners of the ground.");
        if (style::button("Cancel", {.key = "Esc"})) s_armed = false, s.pending.clear();
        return;
    }
    if (style::button("New zone", {.weight = style::Weight::Primary, .icon = Icon::Add, .width = -1.0f, .arrow = true}))
        ImGui::OpenPopup("##new_zone");
    if (ImGui::BeginPopup("##new_zone")) {
        new_zone_menu();
        ImGui::EndPopup();
    }
}

void map_rule_row() {
    me::Document& d = *doc();
    bool rule = false;
    const me::Item* rule_item = nullptr;
    for (const me::Item& it : d.items())
        if (it.kind == me::Kind::Camera && it.detail == "walls") rule_item = &it, rule = true;
    if (!tick_row("Before walls", &rule,
                  "On this map the camera never goes behind a collision wall. A rule of the mod (an entry of kind "
                  "\"walls\" in mod_cameras.json), not of the original game: the picture is taken from before the "
                  "nearest collision wall between the character's head and the camera, in every zone and outside all "
                  "of them, where the game's follow camera 2.5 m behind him otherwise passes through walls. The "
                  "original camera tests no collision at all: its zones' boxes keep it in the rooms."))
        return;
    if (rule) {
        Value record = Value::empty_object();
        record.set("kind", Value::from_string("walls"));
        const Result<std::string> made = d.add_camera_record(record, "camera_walls");
        if (!made) tell_failed(made.error());
    } else if (rule_item != nullptr) {
        report(remove_keys({rule_item->key}));
    }
}

void check_rows() {
    State& s = state();
    if (wide_button(
            "Check the zones",
            {.tip = "Every metre of each zone's ground is tried: where its camera would stand for a character "
                    "there (a fixed place, the nearest point of its box, or behind him each of eight ways for a "
                    "camera that follows) and whether a collision wall of the mod or of the map lies between his "
                    "head and it. Outside every zone the game's follow camera is always able to pass a wall."})) {
        run_check();
        s_check.shown = true;
        s.status = "camera check: " + std::to_string(s_check.bad) + " of " + std::to_string(s_check.points) +
                   " places put the camera behind a wall, " + std::to_string(s_check.held) + " are held by the rule, " +
                   std::to_string(s_check.glides.size()) + " glide(s) cross a wall";
    }
    style::check_row("Show the places", &s_check.shown,
                     "Red: the camera is behind a wall. Green: the rule holds it before the wall.");
    if (s_check.points <= 0) return;
    if (s_check.of != doc()->revision()) style::warning("The zones changed since: check again.");
    style::value_row("Behind a wall", std::to_string(s_check.bad) + " of " + std::to_string(s_check.points));
    style::value_row("Held by the rule", std::to_string(s_check.held));
    style::value_row("Glides through", std::to_string(s_check.glides.size()),
                     "Glides between zones that cross a wall.");
    for (const std::string& z : s_check.zones) {
        ImGui::Bullet();
        ImGui::TextWrapped("%s", z.c_str());
    }
    for (const Check::Glide& g : s_check.glides) {
        ImGui::Bullet();
        ImGui::TextWrapped("%s", g.words.c_str());
    }
}

}  // namespace

void draw_cameras_panel() {
    s_tab_frame = ImGui::GetFrameCount();
    State& s = state();
    if (!s.on || doc() == nullptr) {
        if (style::empty_state("Camera zones belong to a mod. Choose one first.", "Open the Mod panel"))
            show_panel("mapedit.main");
        return;
    }
    new_zone_row();
    zone_list();
    const bool only = s.pick_filter == kPickCameraZones;
    if (style::flow("Pick zones only",
                    {.icon = Icon::Filter,
                     .tip = "Sets the filter of the toolbar to camera zones: a click on a zone's ground selects that "
                            "zone (the smallest; the same spot again: the next one), whatever stands on it. Pressed "
                            "again, or Esc with nothing selected, takes everything.",
                     .on = only},
                    true))
        set_pick_filter(only ? 0 : kPickCameraZones);
    if (style::flow(
            "Camera view",
            {.icon = Icon::Camera,
             .tip = "The picture of the game's camera for the player, who stands on the map as a pink box and is "
                    "moved like any thing; the editor's own view stays where it is. It also plays script shots "
                    "frame by frame.",
             .on = camview_shown()}))
        show_panel("mapedit.camview");
    flow_checkbox("Explain");
    style::checkbox("Explain", &s_hints);
    style::item_tip("Writes every row's explanation under it; off: it shows over the row's name.");
    if (camview_shown()) {
        style::check_row("Player marker", &camview_marker(), "The pink box that stands for the player.");
        style::check_row("Click moves him", &camview_click_puts(),
                         "F7. While it is on a left click on the ground puts the player there at once and a drag turns "
                         "him; nothing is selected by the click. The middle button does it at any time.");
    }

    if (const me::Item* it = selected_camera()) {
        const me::Item chosen = *it;
        if (chosen.detail == "walls") {
            style::note("The rule of the whole map: the camera is drawn before collision walls.");
        } else {
            camera_rows(chosen);
        }
    } else {
        style::note("Select a camera in the list or in the picture: its numbers are here.");
    }
    if (style::section("Rule of the map", false)) map_rule_row();
    if (style::section("Where the camera gets behind a wall", false)) check_rows();
    if (style::section("Copy a zone of the game", false)) game_zone_rows();
    if (style::section("Walk the character", false)) walk_rows();
    if (style::section("Cutscene cameras (Lua)", false)) script_rows();
}

void push_cameras() {
    static std::uint32_t pushed = 0;
    static const me::Document* of = nullptr;
    static bool had = false;
    const me::Document* d = doc();
    if (d == nullptr) {
        of = nullptr;
        return;
    }
    if (of == d && pushed == d->revision()) return;
    of = d;
    pushed = d->revision();
    const std::string text = d->file_text(2);
    std::vector<sh::convert::mapdata::ModCamera> cameras;
    if (!text.empty()) {
        std::vector<std::string> warnings;
        auto read = sh::convert::mapdata::read_mod_cameras(text, warnings);
        if (!read) {
            // The game would take none of the file's zones: said at once, and the zones it has stay.
            tell_failed("camera zones: " + read.error());
            return;
        }
        cameras = std::move(read.value());
    }
    // A document without zones leaves the map's own (another mod's) alone until it has had one.
    if (cameras.empty() && !had) return;
    had = !cameras.empty();
    sh::maps::map_runtime().tool_set_mod_cameras(state().mod_id + ":", cameras);
}

Result<void> camera_preview(const me::Vec3& at, double facing) {
    if (doc() == nullptr) return Result<void>::fail("no document is open");
    State& s = state();
    camview_open();
    camview_put(at, facing);
    if (!s_preview.on) s_preview = {};
    s_preview.on = true;
    s_preview.phase = 0;
    s_preview.still = 0;
    s_preview.since = ImGui::GetTime();
    s_preview.at = at;
    s_preview.facing = facing;
    s_preview.problem.clear();
    s.status = "the Camera view shows the game's camera for the player there";
    return Result<void>::ok();
}

void camera_preview_end() { end_preview(); }

bool camera_preview_place(me::Vec3* at, double* facing) {
    if (!s_preview.on) return false;
    *at = s_preview.at;
    *facing = s_preview.facing;
    end_preview();
    return true;
}

CameraPreviewState camera_preview_state() {
    CameraPreviewState out;
    out.on = s_preview.on;
    out.settled = s_preview.on && s_preview.phase == 2;
    out.at = s_preview.at;
    out.facing = s_preview.facing;
    out.eye = s_preview.eye;
    out.yaw = s_preview.yaw;
    out.pitch = s_preview.pitch;
    out.zone = s_preview.zone;
    out.problem = s_preview.problem;
    out.zones_unused = sh::input::is_alternate_camera(sh::input::camera_styles().style());
    return out;
}

std::string camera_zone_in_force() { return zone_in_force(); }

bool camera_script_shot(int which, CameraShotView* out) {
    const LuaShot& shot = which == 0 ? s_shot_a : s_shot_b;
    if (shot.set) *out = {shot.shot.eye, shot.shot.yaw, shot.shot.pitch};
    return shot.set;
}

int camera_walk_size() { return s_walk.phase == 3 ? static_cast<int>(s_walk.frames.size()) : 0; }

bool camera_walk_frame(int index, me::Vec3* at, CameraShotView* shot, std::string* zone) {
    if (index < 0 || index >= camera_walk_size()) return false;
    const Walk::Frame& f = s_walk.frames[static_cast<std::size_t>(index)];
    *at = f.at;
    *shot = {f.eye, f.yaw, f.pitch};
    *zone = f.zone;
    return true;
}

std::string camera_shot_lua(const CameraShotView& shot, bool warp) {
    return lua_shot(Shot{shot.eye, shot.yaw, shot.pitch}, warp);
}

void camera_zone_outline(Draw3D& d, const std::string& id, const Color& color) {
    if (doc() == nullptr) return;
    if (const me::Item* it = doc()->find("camera:" + id); it != nullptr && it->kind == me::Kind::Camera) {
        if (it->points.size() < 2) return;
        const me::Point& p = it->points[0];
        const me::Point& q = it->points[1];
        rectangle(d, {std::min(p[0], q[0]), std::max(p[0], q[0]), std::min(p[1], q[1]), std::max(p[1], q[1])},
                  zone_level(*it), color, 4.0f);
    }
}

void camera_update() {
    script_move_update();
    walk_update();
    // A camera of the mod that becomes the selection brings its tab up.
    static std::string was;
    const std::string now = state().selection.empty() ? std::string() : state().selection.back();
    if (now != was) {
        was = now;
        if (!tab_in_use() && now.rfind("camera:", 0) == 0) show_panel("mapedit.cameras");
    }
    camview_update();
    if (!s_preview.on) return;
    State& s = state();
    if (doc() == nullptr) {
        end_preview();
        return;
    }
    // A Camera view that is closed meanwhile never answers.
    if (s_preview.phase != 2 && ImGui::GetTime() - s_preview.since > 30.0) {
        s_preview.problem = "the Camera view's preview did not answer";
        s.status = "no shot of the zone: " + s_preview.problem;
        end_preview();
        return;
    }
    if (s_preview.phase == 2) return;
    if (!read_game_camera()) return;
    if (s_preview.phase == 0) {
        s_preview.phase = 1;
        s_preview.still = 0;
        s_preview.last_eye = s_preview.eye;
        return;
    }
    const me::Vec3& e = s_preview.eye;
    const me::Vec3& l = s_preview.last_eye;
    s_preview.still = std::hypot(e[0] - l[0], e[1] - l[1], e[2] - l[2]) < 0.002 ? s_preview.still + 1 : 0;
    s_preview.last_eye = e;
    if (s_preview.still >= kPreviewStill) {
        s_preview.phase = 2;
        char text[240];
        std::snprintf(text, sizeof text,
                      "camera \"%s\" for a character at %.2f, %.2f: eye %.2f %.2f %.2f, turned %.1f, tilted %.1f",
                      s_preview.zone.c_str(), s_preview.at[0], s_preview.at[2], e[0], e[1], e[2], s_preview.yaw,
                      s_preview.pitch);
        s.status = text;
        SH_LOG("[MAPEDIT] %s", text);
    }
}

}  // namespace sh::tools::mapedit
