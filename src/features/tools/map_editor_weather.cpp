// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The room areas and the weather zones of a mod in the map editor: the window that asks a new one's name, the rows
// of the selected one, the boxes drawn over the picture, and the zones handed to the game as the document has them.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include <imgui.h>

#include "engine/maps/map_runtime.h"
#include "engine/vfs/vfs_data_json.h"
#include "engine/world/weather_zones.h"
#include "features/tools/editor_style.h"
#include "features/tools/combo_row.h"
#include "features/tools/flow.h"
#include "features/tools/map_editor_internal.h"
#include "features/tools/tools_internal.h"
#include "formats/common/json.h"

extern "C" const char* ShGameData_Path(void);

namespace sh::tools::mapedit {

namespace {

namespace sw = sh::world;

Vec3 v3(const me::Vec3& a) { return {a[0], a[1], a[2]}; }

constexpr const char* kKinds[] = {"none", "snow", "rain", "weather"};
constexpr const char* kKindWords[] = {"no weather inside", "snow here", "rain here", "snow and rain here"};
constexpr Color kKindColors[] = {
    {0.55f, 0.6f, 0.7f, 0.9f}, {1.0f, 1.0f, 1.0f, 0.9f}, {0.3f, 0.55f, 1.0f, 0.9f}, {0.6f, 0.85f, 1.0f, 0.9f}};
constexpr Color kOpeningColor{1.0f, 0.85f, 0.1f, 1.0f};
// A zone without heights of its own is drawn this tall.
constexpr double kShownHeight = 3.0;

int kind_index(const std::string& kind) {
    for (int i = 0; i < 4; ++i)
        if (kind == kKinds[i]) return i;
    return 0;
}

enum class Arm { None, Zone, Opening };
Arm s_arm = Arm::None;
std::string s_opening_of;  // the zone the next two clicks give an opening to

// The window that asks the name of a new room area or weather zone.
struct Asking {
    bool open = false, room = false;
    me::Point a{}, b{};
    char name[96] = "";
    int number = 1, kind = 0;
    bool no_weather = false, limit = false;
    double top = -3.0, bottom = 0.5;
    std::string error;
};
Asking s_ask;
char s_rename[96] = "";
std::string s_rename_of;

struct RoomChoice {
    int room = 0;
    bool interior = false;
    double x = 0, z = 0;
    std::string words;
};

// The rooms the loaded map's weather is hidden in (particles.json "hidden_rooms" of the snow and the rain).
std::set<int> interior_rooms() {
    std::set<int> out;
    const std::string relative = "maps/" + state().map + "/particles.json";
    const std::optional<std::string> text = ShVfs_ReadDataJsonText(relative.c_str(), ShGameData_Path());
    const auto parsed = text ? json::parse(*text) : Result<json::Value>::fail("not read");
    if (!parsed) return out;
    for (const char* weather : {"snow", "rain"}) {
        const json::Value* part = parsed.value().find(weather);
        const json::Value* rooms = part != nullptr ? part->find("hidden_rooms") : nullptr;
        if (rooms == nullptr || !rooms->is_array()) continue;
        for (const json::Value& r : rooms->array())
            if (r.is_number()) out.insert(static_cast<int>(r.number()));
    }
    return out;
}

// The map's rooms in words: the number, where the game has it, and whether the weather is seen there.
const std::vector<RoomChoice>& room_choices() {
    static std::vector<RoomChoice> choices;
    static std::string of_map;
    if (of_map == state().map) return choices;
    of_map = state().map;
    choices.clear();
    const std::set<int> interior = interior_rooms();
    for (const RoomStop& stop : room_stops()) {
        if (stop.room <= 0) continue;
        RoomChoice c{stop.room, interior.count(stop.room) != 0, stop.x, stop.z, {}};
        char words[160];
        std::snprintf(words, sizeof(words), "%d - %s, the game's room at %.0f, %.0f", c.room,
                      c.interior ? "interior: no snow or rain" : "outdoors", c.x, c.z);
        c.words = words;
        choices.push_back(std::move(c));
    }
    std::sort(choices.begin(), choices.end(), [](const RoomChoice& l, const RoomChoice& r) { return l.room < r.room; });
    return choices;
}

std::string room_words(int room) {
    for (const RoomChoice& c : room_choices())
        if (c.room == room) return c.words;
    return std::to_string(room) + " - a number the map's own rooms do not use";
}

// true: another room was chosen.
bool room_combo(const char* label, int* room) {
    bool changed = false;
    if (ImGui::BeginCombo(label, room_words(*room).c_str())) {
        for (const RoomChoice& c : room_choices())
            if (sh::tools::combo_row(c.words.c_str(), c.room == *room)) {
                *room = c.room;
                changed = true;
            }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(
            "The room number decides the sounds and footsteps of the place, and the weather where no\n"
            "weather zone says otherwise: an interior room of the map hides the snow and the rain.");
    return changed;
}

std::string free_name(const char* base) {
    std::set<std::string> taken;
    for (const me::Item& it : doc()->items()) taken.insert(it.id);
    for (int n = 1;; ++n) {
        std::string name = state().mod_id + ":" + base + "_" + std::to_string(n);
        if (taken.count(name) == 0) return name;
    }
}

void put(char* to, std::size_t cap, const std::string& text) { std::snprintf(to, cap, "%s", text.c_str()); }

// The interior room whose place in the game is nearest, for an area over a building of the mod; 0: the map has none.
int interior_like_nearest(const me::Point& at) {
    int best = 0;
    double best_far = 1e30;
    for (const RoomChoice& c : room_choices()) {
        const double far = std::hypot(c.x - at[0], c.z - at[1]);
        if (c.interior && far < best_far) best_far = far, best = c.room;
    }
    return best;
}

bool over_a_placed_model(const me::Point& at) {
    for (const me::Item& it : doc()->items())
        if (it.kind == me::Kind::Model && std::hypot(it.position[0] - at[0], it.position[2] - at[1]) < 12.0)
            return true;
    return false;
}

std::string weather_twin(const me::Item& room) { return "weather:" + room.id + "_weather"; }

void finish_asking() {
    me::Document& d = *doc();
    const std::string name = s_ask.name;
    d.begin_group(std::string("add ") + name);
    Result<std::string> added = Result<std::string>::fail("");
    if (s_ask.room) {
        added = d.add_room(s_ask.a, s_ask.b, s_ask.number, name);
        if (added && s_ask.no_weather) (void)d.add_weather(s_ask.a, s_ask.b, name + "_weather", "none");
    } else {
        added = d.add_weather(s_ask.a, s_ask.b, name, kKinds[s_ask.kind]);
        if (added && s_ask.limit) {
            const Result<void> set = d.set_weather_height(added.value(), me::Point{s_ask.top, s_ask.bottom});
            if (!set) tell_failed(set.error());
        }
    }
    d.end_group();
    if (!added) {
        s_ask.error = added.error();
        return;
    }
    select({added.value()});
    state().status = "added " + added.value() + ": drag its corners and edges; its rows are in the Inspector";
    s_ask.open = false;
}

void draw_asking() {
    if (!s_ask.open) return;
    if (doc() == nullptr) {
        s_ask.open = false;
        return;
    }
    style::centre_next_dialog();
    bool open = true;
    if (ImGui::Begin(s_ask.room ? "New room area###mapedit_ask_area" : "New weather zone###mapedit_ask_area", &open,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        // The width the rows share.
        ImGui::Dummy(ImVec2(style::px(340), 0.0f));
        style::row("Name", ("\"" + state().mod_id + ":<name>\": small Latin letters, digits and _").c_str());
        ImGui::InputText("##name", s_ask.name, sizeof(s_ask.name));
        if (s_ask.room) {
            style::row("Room");
            room_combo("##room", &s_ask.number);
            style::check_row(
                "No weather here", &s_ask.no_weather,
                "Also makes a weather zone \"no weather inside\" over the same rectangle (<name>_weather): "
                "the zone decides the weather, the room number the sounds.");
        } else {
            style::row("Kind");
            ImGui::Combo("##kind", &s_ask.kind, kKindWords, 4);
            style::check_row("Limit the height", &s_ask.limit, "Only between two heights.");
            if (s_ask.limit) {
                style::number_row("Top", &s_ask.top, 0.05f, "%.2f", "Y of the upper limit, metres; up is -.");
                style::number_row("Bottom", &s_ask.bottom, 0.05f, "%.2f", "Y of the lower limit, metres.");
            }
        }
        if (!s_ask.error.empty()) style::problem("%s", s_ask.error.c_str());
        const style::Answer answer = style::dialog_buttons("Create");
        if (answer == style::Answer::Accept || ImGui::IsKeyPressed(ImGuiKey_Enter, false)) finish_asking();
        if (answer == style::Answer::Cancel) s_ask.open = false;
    }
    ImGui::End();
    if (!open) s_ask.open = false;
}

// The name row of a room area or a weather zone: typed, then Enter or the button.
void name_row(const me::Item& it) {
    if (s_rename_of != it.key) {
        s_rename_of = it.key;
        put(s_rename, sizeof(s_rename), it.id);
    }
    const std::string tip =
        "\"" + state().mod_id + ":<name>\": small Latin letters, digits and _; Enter in the field does the same.";
    style::row("Name", tip.c_str());
    bool go = ImGui::InputText("##name", s_rename, sizeof(s_rename), ImGuiInputTextFlags_EnterReturnsTrue);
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

// The four edges of a rectangle as numbers.
void edge_rows(const me::Item& it) {
    static constexpr const char* kNames[2] = {"Low corner", "High corner"};
    for (std::size_t i = 0; i < 2; ++i) {
        double p[2] = {it.points[i][0], it.points[i][1]};
        style::row(kNames[i], "A corner of the rectangle, metres.");
        const bool changed = style::axis_fields(kNames[i], p, 2, static_cast<float>(state().step * 0.2), "%.3f", true,
                                                0, ImGui::GetContentRegionAvail().x);
        static int gesture = 0;
        if (ImGui::IsItemActivated()) gesture = next_gesture();
        if (!changed) continue;
        std::vector<me::Point> points = {it.points[0], it.points[1]};
        points[i] = {p[0], p[1]};
        if (points[0][0] >= points[1][0] || points[0][1] >= points[1][1]) continue;
        doc()->begin("set", gesture);
        const Result<void> done = doc()->set_points(it.key, points);
        doc()->commit();
        if (!done) tell_failed(done.error());
        return;
    }
}

void opening_rows(const me::Item& it) {
    if (!style::section(
            "Openings", true, Icon::Nothing, Icon::Help,
            "Windows and doors. From inside a zone without weather the snow and the rain outside are seen only "
            "through its openings: a line along the window or the door, on the zone's wall."))
        return;
    if (it.openings.empty()) style::note("No opening: from inside no weather is seen.");
    int remove = -1;
    for (std::size_t i = 0; i < it.openings.size(); ++i) {
        const std::array<double, 4>& o = it.openings[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%zu", i + 1);
        ImGui::SameLine(style::px(26));
        char text[96];
        std::snprintf(text, sizeof(text), "%.2f, %.2f - %.2f, %.2f", o[0], o[1], o[2], o[3]);
        const float side = ImGui::GetFrameHeight();
        {
            const style::Font mono(style::Face::Mono);
            ImGui::TextUnformatted(style::shortened(text, ImGui::GetContentRegionAvail().x - side).c_str());
        }
        char tip[160];
        std::snprintf(tip, sizeof(tip), "%s: %.2f m long", text, std::hypot(o[2] - o[0], o[3] - o[1]));
        style::item_tip(tip);
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - side));
        if (style::icon_button("##gone", Icon::Delete, false, "Delete the opening")) remove = static_cast<int>(i);
        ImGui::PopID();
    }
    if (remove >= 0) {
        std::vector<std::array<double, 4>> lines = it.openings;
        lines.erase(lines.begin() + remove);
        const Result<void> done = doc()->set_openings(it.key, lines);
        if (!done) tell_failed(done.error());
        return;
    }
    const bool armed = s_arm == Arm::Opening && s_opening_of == it.key;
    if (style::button(armed ? "Click the two ends... (Esc)###opening" : "Add an opening###opening",
                      {.icon = Icon::Add,
                       .tip = "Two clicks: the ends of the window or the door.",
                       .width = -1.0f,
                       .on = armed})) {
        s_arm = armed ? Arm::None : Arm::Opening;
        s_opening_of = it.key;
        state().pending.clear();
        if (!armed) state().status = "opening: click one end of the window or door on the model, then the other";
    }
}

void box(Draw3D& d, const me::Point& a, const me::Point& b, double top, double bottom, const Color& color,
         float width) {
    const double xs[4] = {a[0], b[0], b[0], a[0]}, zs[4] = {a[1], a[1], b[1], b[1]};
    for (int i = 0; i < 4; ++i) {
        const int n = (i + 1) % 4;
        d.line({xs[i], bottom, zs[i]}, {xs[n], bottom, zs[n]}, color, width);
        d.line({xs[i], top, zs[i]}, {xs[n], top, zs[n]}, color, width);
        d.line({xs[i], bottom, zs[i]}, {xs[i], top, zs[i]}, color, width);
    }
}

void fill_box(const me::Point& a, const me::Point& b, double top, double bottom, Color color, float alpha) {
    color.a = alpha;
    const double xs[4] = {a[0], b[0], b[0], a[0]}, zs[4] = {a[1], a[1], b[1], b[1]};
    fill_polygon({{xs[0], bottom, zs[0]}, {xs[1], bottom, zs[1]}, {xs[2], bottom, zs[2]}, {xs[3], bottom, zs[3]}},
                 color);
    for (int i = 0; i < 4; ++i) {
        const int n = (i + 1) % 4;
        fill_polygon({{xs[i], bottom, zs[i]}, {xs[n], bottom, zs[n]}, {xs[n], top, zs[n]}, {xs[i], top, zs[i]}}, color);
    }
}

}  // namespace

double area_ground(const std::string& key, const me::Point& a, const me::Point& b) {
    struct Kept {
        int frame = -1000;
        me::Point a{}, b{};
        double y = 0.0;
    };
    static std::unordered_map<std::string, Kept> kept;
    Kept& k = kept[key];
    const int now = ImGui::GetFrameCount();
    if (now - k.frame < 30 && k.a == a && k.b == b) return k.y;
    k.frame = now, k.a = a, k.b = b;
    // The middle first, then toward the corners: a place without a floor leaves the level known before.
    constexpr double kAt[][2] = {{0.5, 0.5}, {0.25, 0.25}, {0.75, 0.75}, {0.25, 0.75}, {0.75, 0.25}};
    for (const auto& at : kAt)
        if (const std::optional<double> y = ground_height(a[0] + (b[0] - a[0]) * at[0], a[1] + (b[1] - a[1]) * at[1])) {
            k.y = *y;
            break;
        }
    return k.y;
}

void ask_room_area(const me::Point& at) {
    if (doc() == nullptr) return;
    s_ask = {};
    s_ask.open = s_ask.room = true;
    s_ask.a = {at[0] - 5, at[1] - 5};
    s_ask.b = {at[0] + 5, at[1] + 5};
    put(s_ask.name, sizeof(s_ask.name), free_name("room"));
    const sh::maps::MapRuntime& map = sh::maps::map_runtime();
    const int here =
        map.has_rooms() ? map.room_at(static_cast<int>(at[0] * 4096.0), static_cast<int>(at[1] * 4096.0)) : 0;
    const int inside = over_a_placed_model(at) ? interior_like_nearest(at) : 0;
    s_ask.number = inside > 0 ? inside : here > 0 ? here : 1;
}

void weather_disarm() { s_arm = Arm::None; }

void arm_weather_zone() {
    put_tool_away();
    s_arm = Arm::Zone;
    state().status = "weather zone: click one corner of the zone on the map, then the opposite corner";
}

const char* weather_waiting() {
    if (s_arm == Arm::None) return nullptr;
    const bool second = !state().pending.empty();
    if (s_arm == Arm::Zone)
        return second ? "weather zone: click the opposite corner on the map (Esc: cancel)"
                      : "weather zone: click one corner of the zone on the map, then the opposite corner (Esc: cancel)";
    return second ? "opening: click its other end (Esc: cancel)"
                  : "opening: click one end, then the other (Esc: cancel)";
}

bool weather_pick(const Pick& pick) {
    if (s_ask.open) return true;
    if (s_arm == Arm::None || doc() == nullptr) return false;
    State& s = state();
    const std::optional<me::Vec3> at = s_arm == Arm::Zone ? zone_corner_point(s.pending) : tool_click_point(pick);
    if (!at) return true;
    s.pending.push_back(*at);
    if (s.pending.size() < 2) {
        s.status = s_arm == Arm::Zone ? "weather zone: now the opposite corner" : "opening: now its other end";
        return true;
    }
    if (s_arm == Arm::Zone && zone_too_thin(s.pending, "weather zone")) return true;
    const std::vector<me::Vec3> p = std::exchange(s.pending, {});
    const Arm arm = std::exchange(s_arm, Arm::None);
    if (arm == Arm::Zone) {
        s_ask = {};
        s_ask.open = true;
        s_ask.a = {std::min(p[0][0], p[1][0]), std::min(p[0][2], p[1][2])};
        s_ask.b = {std::max(p[0][0], p[1][0]), std::max(p[0][2], p[1][2])};
        s_ask.bottom = std::max(p[0][1], p[1][1]) + 0.5;
        s_ask.top = std::min(p[0][1], p[1][1]) - 3.0;
        put(s_ask.name, sizeof(s_ask.name), free_name("zone"));
        return true;
    }
    const me::Item* zone = doc()->find(s_opening_of);
    if (zone == nullptr || zone->kind != me::Kind::Weather) return true;
    if (std::hypot(p[0][0] - p[1][0], p[0][2] - p[1][2]) < 0.05) {
        s.status = "opening: its two ends are one point; nothing was made";
        return true;
    }
    std::vector<std::array<double, 4>> lines = zone->openings;
    lines.push_back({p[0][0], p[0][2], p[1][0], p[1][2]});
    const Result<void> done = doc()->set_openings(zone->key, lines);
    tell(static_cast<bool>(done),
         done ? "an opening of " + zone->id + ": the weather outside is seen through it from inside" : done.error());
    return true;
}

void weather_overlay(Draw3D& d) {
    draw_asking();
    if (s_arm != Arm::None && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        s_arm = Arm::None;
        state().pending.clear();
        state().status = "cancelled";
    }
    if (s_arm != Arm::None)
        for (const me::Vec3& p : state().pending) d.knob(v3(p), 8.0f, kOpeningColor);
    if (s_ask.open && !s_ask.room) {
        const double ground = s_ask.limit ? s_ask.bottom : area_ground("new", s_ask.a, s_ask.b);
        box(d, s_ask.a, s_ask.b, s_ask.limit ? s_ask.top : ground - kShownHeight, ground, kKindColors[s_ask.kind],
            2.0f);
    }
}

void draw_area_item(Draw3D& d, const me::Item& it, bool selected, const Color& colour) {
    if (it.points.size() != 2) return;
    const bool zone = it.kind == me::Kind::Weather;
    const double ground = zone && it.height ? (*it.height)[1] : area_ground(it.key, it.points[0], it.points[1]);
    const double top = zone && it.height ? (*it.height)[0] : ground - kShownHeight;
    Color line = selected ? selected_color() : colour;
    if (zone && !it.enabled) line.a *= 0.45f;
    fill_box(it.points[0], it.points[1], top, ground, colour, (selected ? 0.16f : 0.07f) * state().layers.opacity);
    box(d, it.points[0], it.points[1], top, ground, line, selected ? 3.0f : 1.5f);
    std::string label = it.id;
    if (zone) {
        label += std::string(": ") + kKindWords[kind_index(it.detail)] + (it.enabled ? "" : " (listed as off)");
    } else {
        label += ": room " + std::to_string(it.number);
    }
    const double across =
        std::max(std::abs(it.points[1][0] - it.points[0][0]), std::abs(it.points[1][1] - it.points[0][1]));
    d.label({it.points[0][0], top, it.points[0][1]}, label, line, {across, selected, false});
    for (const std::array<double, 4>& o : it.openings) {
        const double sill = ground - 0.9, head = ground - 2.1;
        d.line({o[0], sill, o[1]}, {o[2], sill, o[3]}, kOpeningColor, 3.0f);
        d.line({o[0], head, o[1]}, {o[2], head, o[3]}, kOpeningColor, 3.0f);
        d.line({o[0], sill, o[1]}, {o[0], head, o[1]}, kOpeningColor, 3.0f);
        d.line({o[2], sill, o[3]}, {o[2], head, o[3]}, kOpeningColor, 3.0f);
    }
}

void draw_weather_item(Draw3D& d, const me::Item& it, bool selected) {
    draw_area_item(d, it, selected, kKindColors[kind_index(it.detail)]);
}

void area_rows(const me::Item& chosen) {
    me::Document& d = *doc();
    if (chosen.points.size() != 2) return;
    // A copy: an edit remakes the document's own.
    const me::Item it = chosen;
    name_row(it);
    if (it.kind == me::Kind::Room) {
        int room = it.number;
        style::row("Room",
                   "Its number decides the sounds and footsteps of the place, and the weather where no weather "
                   "zone says otherwise: an interior room of the map hides the snow and the rain.");
        if (room_combo("##room", &room)) {
            const Result<void> done = d.set_number(it.key, "room", room);
            if (!done) tell_failed(done.error());
        }
        edge_rows(it);
        const std::string twin = weather_twin(it);
        bool none = d.find(twin) != nullptr;
        const std::string tip = "A weather zone \"no weather inside\" over the same rectangle (" + it.id +
                                "_weather, in the list of weather zones: its openings and heights are set there). The "
                                "zone decides the weather; the room number decides the sounds and footsteps.";
        if (style::check_row("No weather", &none, tip.c_str())) {
            const Result<void> done = none ? [&]() -> Result<void> {
                const auto added = d.add_weather(it.points[0], it.points[1], it.id + "_weather", "none");
                return added ? Result<void>::ok() : Result<void>::fail(added.error());
            }()
                : d.remove(twin);
            tell(static_cast<bool>(done),
                 !done  ? done.error()
                 : none ? "the weather zone " + it.id + "_weather keeps the snow and the rain out of it"
                        : "its weather zone is gone: the room number decides the weather again");
        }
        if (none) {
            if (style::button("Select its weather zone", {.icon = Icon::Weather, .width = -1.0f})) select({twin});
        } else {
            const bool interior = [&] {
                for (const RoomChoice& c : room_choices())
                    if (c.room == it.number) return c.interior;
                return false;
            }();
            style::note(interior ? "Room %d is an interior of the map: it has no weather by itself."
                                 : "Room %d is outdoors: the map's weather falls here.",
                        it.number);
        }
        return;
    }
    int kind = kind_index(it.detail);
    style::row("Kind", "What falls inside the zone.");
    if (ImGui::Combo("##kind", &kind, kKindWords, 4)) {
        const Result<void> done = d.set_weather_kind(it.key, kKinds[kind]);
        if (!done) tell_failed(done.error());
    }
    edge_rows(it);
    static int height_gesture = 0;
    bool limit = it.height.has_value();
    const double ground = area_ground(it.key, it.points[0], it.points[1]);
    me::Point h = it.height.value_or(me::Point{ground - kShownHeight, ground + 0.5});
    bool set = style::check_row("Limit the height", &limit, "The zone works only between two heights.");
    if (set) height_gesture = next_gesture();
    if (limit) {
        set = style::number_row("Top", &h[0], 0.05f, "%.2f", "Y, metres; up is minus.") || set;
        if (ImGui::IsItemActivated()) height_gesture = next_gesture();
        set = style::number_row("Bottom", &h[1], 0.05f, "%.2f", "Y, metres; up is minus.") || set;
        if (ImGui::IsItemActivated()) height_gesture = next_gesture();
    }
    if (set && (!limit || h[0] < h[1])) {
        d.begin("set height", height_gesture);
        const Result<void> done = d.set_weather_height(it.key, limit ? std::optional<me::Point>(h) : std::nullopt);
        d.commit();
        if (!done) tell_failed(done.error());
    }
    bool enabled = it.enabled;
    const std::string enabled_tip =
        "On when the map loads. A script switches the zone with "
        "sh.weather.zone_set_enabled(\"" +
        it.id +
        "\", true or false); the state is the event "
        "flag " +
        sw::zone_flag(it.id, it.enabled ? "off" : "on") + ", saved and shared in multiplayer.";
    if (style::check_row("On at the start", &enabled, enabled_tip.c_str()))
        (void)d.set_weather_enabled(it.key, enabled);
    for (const char* field : {"enabled_when", "disabled_when"}) {
        static char text[2][192];
        static std::string of[2];
        const int n = field[0] == 'e' ? 0 : 1;
        const std::string& now = n == 0 ? it.enabled_when : it.disabled_when;
        if (of[n] != it.key + now) {
            of[n] = it.key + now;
            put(text[n], sizeof(text[n]), now);
        }
        const std::string tip =
            std::string("\"") + field + "\": event flag names in full (\"" + state().mod_id +
            ":night_fell\"), several divided by spaces; Enter sets them. The zone follows the story "
            "with no script.";
        style::row(n == 0 ? "On with flag" : "Off with flag", tip.c_str());
        if (ImGui::InputTextWithHint(n == 0 ? "##on_flag" : "##off_flag", "None", text[n], sizeof(text[n]),
                                     ImGuiInputTextFlags_EnterReturnsTrue)) {
            const Result<void> done = d.set_weather_flags(it.key, field, text[n]);
            tell(static_cast<bool>(done), done ? std::string(field) + " set" : done.error());
        }
    }
    opening_rows(it);
}

void push_weather_zones() {
    static std::uint32_t pushed = 0;
    static const me::Document* of = nullptr;
    const me::Document* d = doc();
    if (d == nullptr) {
        of = nullptr;
        return;
    }
    if (of == d && pushed == d->revision()) return;
    of = d;
    pushed = d->revision();
    const auto q = [](double metres) { return static_cast<std::int32_t>(metres * 4096.0); };
    std::vector<sw::WeatherZone> zones;
    for (const me::Item& it : d->items()) {
        if (it.kind != me::Kind::Weather || it.points.size() != 2) continue;
        sw::WeatherZone z;
        z.id = it.id;
        z.x0 = q(it.points[0][0]), z.z0 = q(it.points[0][1]), z.x1 = q(it.points[1][0]), z.z1 = q(it.points[1][1]);
        if (z.x0 >= z.x1 || z.z0 >= z.z1) continue;
        if (it.height) z.has_height = true, z.top = q((*it.height)[0]), z.bottom = q((*it.height)[1]);
        z.kind = z.listed_kind = static_cast<sw::ZoneKind>(kind_index(it.detail));
        z.enabled = z.listed_enabled = it.enabled;
        const auto names = [](const std::string& text) {
            std::vector<std::string> out;
            for (std::size_t at = 0; at < text.size();) {
                const std::size_t end = std::min(text.find(' ', at), text.size());
                if (end > at) out.push_back(text.substr(at, end - at));
                at = end + 1;
            }
            return out;
        };
        z.enabled_when = names(it.enabled_when);
        z.disabled_when = names(it.disabled_when);
        for (const std::array<double, 4>& o : it.openings) z.openings.push_back({q(o[0]), q(o[1]), q(o[2]), q(o[3])});
        zones.push_back(std::move(z));
    }
    // A document without zones leaves the map's own (another mod's) alone until it has had one.
    static bool had = false;
    if (zones.empty() && !had) return;
    had = !zones.empty();
    sw::weather_zones().set(std::move(zones));
}

}  // namespace sh::tools::mapedit
