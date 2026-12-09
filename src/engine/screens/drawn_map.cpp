// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/screens/drawn_map.h"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <deque>
#include <unordered_set>
#include <initializer_list>
#include <map>
#include <queue>
#include <stdexcept>

#include "formats/common/json.h"

namespace sh::screens {

namespace {

using json::Value;
using sh::game::DrawnMapDoor;
using sh::game::DrawnMapRoom;
using sh::game::DrawnMapSheet;
using sh::game::DrawnMapStairs;

constexpr float kPi = 3.14159265358979f;
constexpr float kQ12 = 4096.0f;
// A grid of more cells than this is drawn coarser: a map of the size of the town at a quarter metre would be 8 MB.
constexpr std::int64_t kMaxCells = 4'000'000;

[[noreturn]] void fail(const std::string& message) { throw std::runtime_error(message); }

std::string at(const Value& v, std::string_view what) {
    return "line " + std::to_string(v.line()) + ", column " + std::to_string(v.column()) + ": " + std::string(what);
}

void reject_unknown(const Value& object, std::initializer_list<std::string_view> known) {
    if (!object.is_object()) {
        fail(at(object, "must be an object"));
    }
    for (const auto& [key, value] : object.members()) {
        bool found = key.rfind("_", 0) == 0 || key == "description" || key == "format" || key == "version";
        for (std::string_view k : known) {
            found = found || key == k;
        }
        if (!found) {
            fail(at(value, "unknown key \"" + key + "\""));
        }
    }
}

void read_real(const Value& parent, std::string_view key, float lo, float hi, float& out) {
    const Value* v = parent.find(key);
    if (v == nullptr) {
        return;
    }
    if (!v->is_number() || v->number() < lo || v->number() > hi) {
        fail(at(*v, "\"" + std::string(key) + "\" must be a number in " + json::format_number(lo) + ".." +
                        json::format_number(hi)));
    }
    out = static_cast<float>(v->number());
}

void read_optional(const Value& parent, std::string_view key, float lo, float hi, std::optional<float>& out) {
    if (parent.find(key) != nullptr) {
        float v = 0.0f;
        read_real(parent, key, lo, hi, v);
        out = v;
    }
}

void read_string(const Value& parent, std::string_view key, std::string& out) {
    if (const Value* v = parent.find(key); v != nullptr) {
        if (!v->is_string()) {
            fail(at(*v, "\"" + std::string(key) + "\" must be a string"));
        }
        out = v->string();
    }
}

void read_int(const Value& parent, std::string_view key, int lo, int hi, int& out) {
    if (const Value* v = parent.find(key); v != nullptr) {
        if (!v->is_integer() || v->integer() < lo || v->integer() > hi) {
            fail(at(*v, "\"" + std::string(key) + "\" must be a whole number in " + std::to_string(lo) + ".." +
                            std::to_string(hi)));
        }
        out = static_cast<int>(v->integer());
    }
}

void read_color(const Value& parent, std::string_view key, DrawnMapColor& out) {
    const Value* v = parent.find(key);
    if (v == nullptr) {
        return;
    }
    if (!v->is_array() || (v->array().size() != 3 && v->array().size() != 4)) {
        fail(at(*v, "\"" + std::string(key) + "\" is [r, g, b] or [r, g, b, a]"));
    }
    std::uint8_t c[4] = {0, 0, 0, 255};
    for (std::size_t i = 0; i < v->array().size(); i++) {
        const Value& e = v->array()[i];
        if (!e.is_integer() || e.integer() < 0 || e.integer() > 255) {
            fail(at(e, "colour components are 0..255"));
        }
        c[i] = static_cast<std::uint8_t>(e.integer());
    }
    out = {c[0], c[1], c[2], c[3]};
}

template <std::size_t N>
void read_reals(const Value& parent, std::string_view key, std::array<float, N>& out) {
    const Value* v = parent.find(key);
    if (v == nullptr) {
        return;
    }
    if (!v->is_array() || v->array().size() != N) {
        fail(at(*v, "\"" + std::string(key) + "\" must be a list of " + std::to_string(N) + " numbers"));
    }
    for (std::size_t i = 0; i < N; i++) {
        if (!v->array()[i].is_number()) {
            fail(at(v->array()[i], "a number"));
        }
        out[i] = static_cast<float>(v->array()[i].number());
    }
}

DrawnMapPoint point_of(const Value& v) {
    if (!v.is_array() || v.array().size() != 2 || !v.array()[0].is_number() || !v.array()[1].is_number()) {
        fail(at(v, "a point is [x, z] in metres"));
    }
    return {static_cast<float>(v.array()[0].number()), static_cast<float>(v.array()[1].number())};
}

std::vector<DrawnMapPoint> points_of(const Value& parent, std::string_view key) {
    std::vector<DrawnMapPoint> out;
    if (const Value* v = parent.find(key); v != nullptr) {
        if (!v->is_array()) {
            fail(at(*v, "\"" + std::string(key) + "\" must be a list of points [x, z]"));
        }
        for (const Value& p : v->array()) {
            out.push_back(point_of(p));
        }
    }
    return out;
}

DrawnMapMark mark_of(const Value& v) {
    if (v.is_string()) {
        if (v.string() == "door") return DrawnMapMark::Door;
        if (v.string() == "jammed") return DrawnMapMark::Jammed;
        if (v.string() == "locked") return DrawnMapMark::Locked;
    }
    fail(at(v, "a mark is \"door\", \"jammed\" or \"locked\""));
}

std::optional<DrawnMapSign> sign_of(const Value& v) {
    if (v.is_string()) {
        if (v.string() == "stairs_up") return DrawnMapSign::StairsUp;
        if (v.string() == "stairs_down") return DrawnMapSign::StairsDown;
        if (v.string() == "lift") return DrawnMapSign::Lift;
        if (v.string() == "power") return DrawnMapSign::Power;
    }
    return std::nullopt;
}

// A "turn" in degrees, a quarter turn or several.
float quarter_turn(const Value& parent) {
    float turn = 0.0f;
    read_real(parent, "turn", -360.0f, 360.0f, turn);
    if (std::fmod(std::fabs(turn), 90.0f) != 0.0f) {
        fail(at(*parent.find("turn"), "\"turn\" is in quarter turns: 0, 90, 180 or 270 degrees"));
    }
    return turn;
}

float length(float x, float z) { return std::sqrt(x * x + z * z); }

bool is_stairs(DrawnMapSign s) { return s == DrawnMapSign::StairsUp || s == DrawnMapSign::StairsDown; }

std::uint32_t mix(std::uint32_t h) {
    h ^= h >> 16;
    h *= 0x7feb352dU;
    h ^= h >> 15;
    h *= 0x846ca68bU;
    h ^= h >> 16;
    return h;
}

std::int32_t q12(float metres) { return static_cast<std::int32_t>(std::lround(metres * kQ12)); }

bool cross_segments(float ax, float az, float bx, float bz, float cx, float cz, float dx, float dz) {
    const float rx = bx - ax, rz = bz - az, sx = dx - cx, sz = dz - cz;
    const float den = rx * sz - rz * sx;
    if (std::fabs(den) < 1e-9f) {
        return false;
    }
    const float t = ((cx - ax) * sz - (cz - az) * sx) / den;
    const float u = ((cx - ax) * rz - (cz - az) * rx) / den;
    return t > 1e-4f && t < 1.0f - 1e-4f && u >= 0.0f && u <= 1.0f;
}

bool near_any(const std::vector<DrawnMapPoint>& points, DrawnMapPoint p, float reach) {
    return std::any_of(points.begin(), points.end(),
                       [&](const DrawnMapPoint& q) { return length(q.x - p.x, q.z - p.z) <= reach; });
}

bool seen(const DrawnMapSheet& sheet, std::int32_t key) {
    return std::binary_search(sheet.seen.begin(), sheet.seen.end(), key);
}

// The foot of a point on a wall and the wall's direction.
DrawnMapPoint wall_point(const DrawnWall& w, float along) {
    const float len = length(w.bx - w.ax, w.bz - w.az);
    const float t = len > 0.0f ? along / len : 0.0f;
    return {w.ax + (w.bx - w.ax) * t, w.az + (w.bz - w.az) * t};
}

DrawnMapPoint wall_dir(const DrawnWall& w) {
    const float len = length(w.bx - w.ax, w.bz - w.az);
    return len > 0.0f ? DrawnMapPoint{(w.bx - w.ax) / len, (w.bz - w.az) / len} : DrawnMapPoint{1.0f, 0.0f};
}

DrawnMapRoom room_record(DrawnMapPoint seed, float angle, DrawnMapPoint offset) {
    DrawnMapRoom r;
    r.seed_x = q12(seed.x);
    r.seed_z = q12(seed.z);
    float turns = angle / (2.0f * kPi);
    turns -= std::floor(turns);
    r.turn = static_cast<std::int32_t>(std::lround(turns * kQ12)) & 4095;
    r.offset_x = q12(offset.x);
    r.offset_z = q12(offset.z);
    return r;
}

// The fixed place the map's file gives the room, if any.
std::optional<DrawnMapRoom> fixed_room(const DrawnMapContext& ctx, int room, DrawnMapPoint seed) {
    if (ctx.plan == nullptr) {
        return std::nullopt;
    }
    for (const DrawnMapRoomFix& fix : ctx.plan->rooms) {
        if (!fix.place || ctx.geometry->room_at(fix.at.x, fix.at.z) != room) {
            continue;
        }
        // Within its island, then the island on the sheet.
        float turn = fix.turn;
        DrawnMapPoint offset = fix.offset;
        int island = 0;
        for (std::size_t i = 0; i < ctx.plan->islands.size(); i++) {
            const DrawnMapIsland& is = ctx.plan->islands[i];
            if (is.name != fix.island) {
                continue;
            }
            const float a = is.turn * kPi / 180.0f;
            const float c = std::round(std::cos(a)), s = std::round(std::sin(a));
            offset = {c * fix.offset.x - s * fix.offset.z + is.offset.x,
                      s * fix.offset.x + c * fix.offset.z + is.offset.z};
            turn += is.turn;
            island = static_cast<int>(i) + 1;
        }
        DrawnMapRoom r = room_record(seed, turn * kPi / 180.0f, offset);
        r.island = -island;  // the islands of the file count down from -1, the sheet's own up from 0
        return r;
    }
    return std::nullopt;
}

// The room behind a way with no door to line up: turned as the old one, so where he stood on the sheet is where he
// goes on from.
DrawnMapRoom continued_room(const DrawnMapRoom& old, DrawnMapPoint from, DrawnMapPoint to) {
    const DrawnMapPlace pa = drawn_map_place(old);
    const DrawnMapPoint at = pa.apply(from);
    const DrawnMapPoint turned = pa.turn(to);
    DrawnMapRoom r = room_record(to, 0.0f, {at.x - turned.x, at.z - turned.z});
    r.turn = old.turn;
    r.island = old.island;
    return r;
}

// `went`: 1 Harry went out of the door's room through it, 2 into it. A door he went through is no locked door.
void keep_door(DrawnMapSheet& sheet, DrawnMapPoint p, DrawnMapMark mark, float reach, int went = 0) {
    DrawnMapDoor* door = nullptr;
    for (DrawnMapDoor& d : sheet.doors) {
        if (length(d.x / kQ12 - p.x, d.z / kQ12 - p.z) <= reach) {
            door = &d;
            break;
        }
    }
    if (door == nullptr) {
        sheet.doors.push_back({q12(p.x), q12(p.z), mark});
        door = &sheet.doors.back();
    }
    door->went_out = door->went_out || (went & 1) != 0;
    door->went_in = door->went_in || (went & 2) != 0;
    door->mark = door->went_out || door->went_in ? DrawnMapMark::Door : mark;
}

}  // namespace

// ---- Rules ------------------------------------------------------------------------------------------------------

DrawnMapRules DrawnMapRules::builtin() {
    DrawnMapRules r;
    r.door_handlers = {{"MapEvent_DoorJammed", DrawnMapMark::Jammed},
                       {"MapEvent_DoorLocked", DrawnMapMark::Locked},
                       {"MapEvent_DoorUnlocked", DrawnMapMark::Door}};
    return r;
}

Result<DrawnMapRules> DrawnMapRules::parse(std::string_view text) try {
    const Result<Value> parsed = json::parse(text);
    if (!parsed) {
        return Result<DrawnMapRules>::fail(parsed.error());
    }
    const Value& root = parsed.value();
    reject_unknown(root, {"reveal", "rooms", "doors", "style"});
    DrawnMapRules r = builtin();
    if (const Value* v = root.find("reveal"); v != nullptr) {
        reject_unknown(*v, {"radius", "step", "sample", "whole_room"});
        read_real(*v, "radius", 1.0f, 100.0f, r.reveal_radius);
        read_real(*v, "whole_room", 0.0f, 1000.0f, r.whole_room);
        read_real(*v, "step", 0.05f, 10.0f, r.reveal_step);
        read_real(*v, "sample", 0.1f, 4.0f, r.sample_step);
    }
    if (const Value* v = root.find("rooms"); v != nullptr) {
        reject_unknown(*v, {"grid", "notch", "furniture_height", "drop_height", "floor_height", "turn_snap", "margin",
                            "step", "island_gap", "corridor_length", "corridor_aspect"});
        read_real(*v, "island_gap", 0.0f, 100.0f, r.island_gap);
        read_real(*v, "corridor_length", 0.0f, 1000.0f, r.corridor_length);
        read_real(*v, "corridor_aspect", 1.0f, 100.0f, r.corridor_aspect);
        read_real(*v, "drop_height", 0.1f, 50.0f, r.drop_height);
        read_real(*v, "floor_height", 0.5f, 50.0f, r.floor_height);
        read_real(*v, "grid", 0.1f, 2.0f, r.grid_cell);
        read_real(*v, "margin", 0.0f, 20.0f, r.room_margin);
        read_real(*v, "step", 0.1f, 20.0f, r.room_step);
        read_real(*v, "furniture_height", 0.0f, 10.0f, r.furniture_height);
        read_real(*v, "notch", 0.0f, 10.0f, r.notch);
        read_real(*v, "turn_snap", 0.0f, 45.0f, r.turn_snap);
    }
    if (const Value* v = root.find("doors"); v != nullptr) {
        reject_unknown(*v, {"teleport", "snap", "width", "handlers"});
        read_real(*v, "teleport", 0.5f, 100.0f, r.teleport_distance);
        read_real(*v, "snap", 0.1f, 10.0f, r.door_snap);
        read_real(*v, "width", 0.2f, 10.0f, r.door_width);
        if (const Value* h = v->find("handlers"); h != nullptr) {
            if (!h->is_object()) {
                fail(at(*h, "\"handlers\" maps the start of a handler's name to its mark"));
            }
            r.door_handlers.clear();
            for (const auto& [prefix, mark] : h->members()) {
                if (prefix.rfind("_", 0) == 0) {
                    continue;
                }
                r.door_handlers.push_back({prefix, mark_of(mark)});
            }
        }
    }
    if (const Value* v = root.find("style"); v != nullptr) {
        DrawnMapStyle& s = r.style;
        reject_unknown(*v, {"paper",
                            "paper_size",
                            "area",
                            "min_scale",
                            "max_scale",
                            "pencil",
                            "furniture",
                            "mark",
                            "text",
                            "line_width",
                            "furniture_width",
                            "mark_width",
                            "wobble",
                            "overshoot",
                            "passes",
                            "label_size",
                            "door_bar",
                            "door_hatch",
                            "door_hatch_width",
                            "link_width",
                            "link_dash",
                            "edge_width",
                            "edge_zigzag",
                            "edge_hatch",
                            "edge_hatch_length",
                            "stairs_size",
                            "sign_width",
                            "door_arrow",
                            "door_arrow_width",
                            "flight_tread",
                            "floor_label_size",
                            "floor_above",
                            "floor_below"});
        read_string(*v, "paper", s.paper);
        read_reals(*v, "paper_size", s.paper_size);
        read_reals(*v, "area", s.area);
        read_real(*v, "min_scale", 0.1f, 200.0f, s.min_scale);
        read_real(*v, "max_scale", 0.1f, 200.0f, s.max_scale);
        read_color(*v, "pencil", s.pencil);
        read_color(*v, "furniture", s.furniture);
        read_color(*v, "mark", s.mark);
        read_color(*v, "text", s.text);
        read_real(*v, "line_width", 0.1f, 20.0f, s.line_width);
        read_real(*v, "furniture_width", 0.0f, 20.0f, s.furniture_width);
        read_real(*v, "mark_width", 0.1f, 20.0f, s.mark_width);
        read_real(*v, "wobble", 0.0f, 20.0f, s.wobble);
        read_real(*v, "overshoot", 0.0f, 20.0f, s.overshoot);
        read_int(*v, "passes", 1, 4, s.passes);
        read_real(*v, "door_bar", 0.0f, 40.0f, s.door_bar);
        read_real(*v, "door_hatch", 0.5f, 40.0f, s.door_hatch);
        read_real(*v, "door_hatch_width", 0.0f, 20.0f, s.door_hatch_width);
        read_real(*v, "link_width", 0.0f, 20.0f, s.link_width);
        read_reals(*v, "link_dash", s.link_dash);
        read_real(*v, "edge_width", 0.0f, 20.0f, s.edge_width);
        read_reals(*v, "edge_zigzag", s.edge_zigzag);
        read_real(*v, "edge_hatch", 0.5f, 40.0f, s.edge_hatch);
        read_real(*v, "edge_hatch_length", 0.0f, 40.0f, s.edge_hatch_length);
        read_real(*v, "stairs_size", 0.0f, 100.0f, s.stairs_size);
        read_real(*v, "sign_width", 0.0f, 20.0f, s.sign_width);
        read_real(*v, "door_arrow", 0.0f, 60.0f, s.door_arrow);
        read_real(*v, "door_arrow_width", 0.0f, 20.0f, s.door_arrow_width);
        read_real(*v, "flight_tread", 0.5f, 60.0f, s.flight_tread);
        read_real(*v, "floor_label_size", 0.0f, 200.0f, s.floor_label_size);
        read_string(*v, "floor_above", s.floor_above);
        read_string(*v, "floor_below", s.floor_below);
        read_real(*v, "label_size", 1.0f, 200.0f, s.label_size);
        if (s.paper_size[0] < 1.0f || s.paper_size[1] < 1.0f || s.area[2] <= s.area[0] || s.area[3] <= s.area[1]) {
            fail(at(*v, "\"paper_size\" must be positive and \"area\" a box [left, top, right, bottom]"));
        }
        if (s.max_scale < s.min_scale) {
            fail(at(*v, "\"max_scale\" is below \"min_scale\""));
        }
    }
    return Result<DrawnMapRules>::ok(std::move(r));
} catch (const std::exception& e) {
    return Result<DrawnMapRules>::fail(e.what());
}

std::optional<DrawnMapMark> DrawnMapPlan::message_mark(std::string_view key) const {
    for (const auto& [message, mark] : messages) {
        if (message == key) {
            return mark;
        }
    }
    return std::nullopt;
}

std::optional<DrawnMapMark> DrawnMapRules::handler_mark(std::string_view handler) const {
    for (const DrawnMapHandlerMark& h : door_handlers) {
        if (!h.prefix.empty() && handler.starts_with(h.prefix)) {
            return h.mark;
        }
    }
    return std::nullopt;
}

Result<DrawnMapPlan> DrawnMapPlan::parse(std::string_view text, std::string_view map) try {
    const Result<Value> parsed = json::parse(text);
    if (!parsed) {
        return Result<DrawnMapPlan>::fail(parsed.error());
    }
    const Value& root = parsed.value();
    reject_unknown(root, {"enabled",      "straight",   "sheet",   "reveal_radius", "min_scale", "max_scale",
                          "doors",        "hide_doors", "no_link", "ignore",        "furniture", "rooms",
                          "labels",       "marks",      "walls",   "islands",       "links",     "hidden_rooms",
                          "hidden_areas", "messages",   "pencil",  "description"});
    DrawnMapPlan p;
    p.sheet = std::string(map);
    if (const Value* v = root.find("straight"); v != nullptr) {
        if (!v->is_bool()) {
            fail(at(*v, "\"straight\" must be true or false"));
        }
        p.straight = v->boolean();
    }
    if (const Value* v = root.find("enabled"); v != nullptr) {
        if (!v->is_bool()) {
            fail(at(*v, "\"enabled\" must be true or false"));
        }
        p.enabled = v->boolean();
    }
    read_string(root, "sheet", p.sheet);
    if (p.sheet.empty()) {
        p.sheet = std::string(map);
    }
    read_optional(root, "reveal_radius", 1.0f, 100.0f, p.reveal_radius);
    read_optional(root, "min_scale", 0.1f, 200.0f, p.min_scale);
    read_optional(root, "max_scale", 0.1f, 200.0f, p.max_scale);
    p.doors = points_of(root, "doors");
    p.hide_doors = points_of(root, "hide_doors");
    p.no_link = points_of(root, "no_link");
    for (const char* key : {"ignore", "furniture"}) {
        const Value* v = root.find(key);
        if (v == nullptr) {
            continue;
        }
        if (!v->is_array()) {
            fail(at(*v, "\"" + std::string(key) + "\" must be a list of boxes [min_x, min_z, max_x, max_z]"));
        }
        std::vector<DrawnMapBox>& boxes = std::string_view(key) == "ignore" ? p.ignore : p.furniture;
        for (const Value& b : v->array()) {
            if (!b.is_array() || b.array().size() != 4) {
                fail(at(b, "a box is [min_x, min_z, max_x, max_z] in metres"));
            }
            float c[4];
            for (std::size_t i = 0; i < 4; i++) {
                if (!b.array()[i].is_number()) {
                    fail(at(b.array()[i], "a number"));
                }
                c[i] = static_cast<float>(b.array()[i].number());
            }
            boxes.push_back({std::min(c[0], c[2]), std::min(c[1], c[3]), std::max(c[0], c[2]), std::max(c[1], c[3])});
        }
    }
    if (const Value* v = root.find("rooms"); v != nullptr) {
        if (!v->is_array()) {
            fail(at(*v, "\"rooms\" must be a list of {at, offset, turn, floor, floors}"));
        }
        for (const Value& r : v->array()) {
            reject_unknown(r, {"at", "island", "offset", "turn", "floor", "floors", "label", "description"});
            DrawnMapRoomFix fix;
            const Value* where = r.find("at");
            if (where == nullptr) {
                fail(at(r, "a room needs \"at\", a point inside it"));
            }
            fix.at = point_of(*where);
            if (const Value* o = r.find("offset"); o != nullptr) {
                fix.offset = point_of(*o);
                fix.place = true;
            }
            if (r.find("turn") != nullptr) {
                fix.turn = quarter_turn(r);
                fix.place = true;
            }
            if (r.find("island") != nullptr) {
                read_string(r, "island", fix.island);
                fix.place = true;
            }
            read_string(r, "label", fix.label);
            if (!fix.label.empty()) {
                p.labels.push_back({fix.at, fix.label});
            }
            if (r.find("floor") != nullptr) {
                int f = 0;
                read_int(r, "floor", -100, 100, f);
                fix.floors = std::array<int, 2>{f, f};
            }
            if (const Value* f = r.find("floors"); f != nullptr) {
                if (!f->is_array() || f->array().size() != 2 || !f->array()[0].is_integer() ||
                    !f->array()[1].is_integer() || f->array()[1].integer() < f->array()[0].integer()) {
                    fail(at(*f, "\"floors\" is [lowest, highest]"));
                }
                fix.floors = std::array<int, 2>{static_cast<int>(f->array()[0].integer()),
                                                static_cast<int>(f->array()[1].integer())};
            }
            p.rooms.push_back(fix);
        }
    }
    if (const Value* v = root.find("labels"); v != nullptr) {
        if (!v->is_array()) {
            fail(at(*v, "\"labels\" must be a list of {at, text}"));
        }
        for (const Value& l : v->array()) {
            reject_unknown(l, {"at", "text"});
            DrawnMapLabel label;
            const Value* where = l.find("at");
            if (where == nullptr) {
                fail(at(l, "a label needs \"at\""));
            }
            label.at = point_of(*where);
            read_string(l, "text", label.text);
            p.labels.push_back(std::move(label));
        }
    }
    if (const Value* v = root.find("marks"); v != nullptr) {
        if (!v->is_array()) {
            fail(at(*v, "\"marks\" must be a list of {at, mark}"));
        }
        for (const Value& m : v->array()) {
            reject_unknown(m, {"at", "mark", "floor", "description"});
            const Value* where = m.find("at");
            const Value* mark = m.find("mark");
            if (where == nullptr || mark == nullptr) {
                fail(at(m, "a mark needs \"at\" and \"mark\""));
            }
            if (const std::optional<DrawnMapSign> sign = sign_of(*mark)) {
                DrawnMapSignFix fix{point_of(*where), *sign, 0};
                read_int(m, "floor", -100, 100, fix.floor);
                p.signs.push_back(fix);
                continue;
            }
            if (m.find("floor") != nullptr) {
                fail(
                    at(m, "\"floor\" belongs to a sign (stairs_up, stairs_down, lift, power); a door's mark has none"));
            }
            p.marks.push_back({point_of(*where), mark_of(*mark)});
        }
    }
    if (const Value* v = root.find("pencil"); v != nullptr) {
        if (!v->is_array()) {
            fail(at(*v, "\"pencil\" must be a list of {at, line}"));
        }
        for (const Value& w : v->array()) {
            reject_unknown(w, {"at", "line", "description"});
            const Value* where = w.find("at");
            const Value* line = w.find("line");
            if (where == nullptr || line == nullptr || !line->is_array() || line->array().size() < 2) {
                fail(at(w, "a pencil line needs \"at\", a point of its room, and \"line\", two points or more"));
            }
            DrawnMapDataWall drawn;
            drawn.at = point_of(*where);
            for (const Value& q : line->array()) {
                drawn.line.push_back(point_of(q));
            }
            p.pencil.push_back(std::move(drawn));
        }
    }
    if (const Value* v = root.find("walls"); v != nullptr) {
        if (!v->is_array()) {
            fail(at(*v, "\"walls\" must be a list of {at, line, doors}"));
        }
        for (const Value& w : v->array()) {
            reject_unknown(w, {"at", "line", "doors", "description"});
            const Value* where = w.find("at");
            const Value* line = w.find("line");
            if (where == nullptr || line == nullptr || !line->is_array() || line->array().size() < 2) {
                fail(at(w, "a wall needs \"at\", a point of its room, and \"line\", two points or more"));
            }
            DrawnMapDataWall wall;
            wall.at = point_of(*where);
            for (const Value& q : line->array()) {
                wall.line.push_back(point_of(q));
            }
            wall.doors = points_of(w, "doors");
            p.walls.push_back(std::move(wall));
        }
    }
    if (const Value* v = root.find("islands"); v != nullptr) {
        if (!v->is_array()) {
            fail(at(*v, "\"islands\" must be a list of {name, offset, turn}"));
        }
        for (const Value& i : v->array()) {
            reject_unknown(i, {"name", "offset", "turn", "description"});
            DrawnMapIsland island;
            read_string(i, "name", island.name);
            if (island.name.empty()) {
                fail(at(i, "an island needs a \"name\""));
            }
            for (const DrawnMapIsland& other : p.islands) {
                if (other.name == island.name) {
                    fail(at(i, "island \"" + island.name + "\" is named twice"));
                }
            }
            if (const Value* o = i.find("offset"); o != nullptr) {
                island.offset = point_of(*o);
            }
            if (i.find("turn") != nullptr) {
                island.turn = quarter_turn(i);
            }
            p.islands.push_back(std::move(island));
        }
    }
    if (const Value* v = root.find("links"); v != nullptr) {
        if (!v->is_array()) {
            fail(at(*v, "\"links\" must be a list of {from, to, draw}"));
        }
        for (const Value& l : v->array()) {
            reject_unknown(l, {"from", "to", "draw", "description"});
            const Value* a = l.find("from");
            const Value* b = l.find("to");
            if (a == nullptr || b == nullptr) {
                fail(at(l, "a link needs \"from\" and \"to\", a point at each door"));
            }
            DrawnMapLinkFix link{point_of(*a), point_of(*b), DrawnMapLinkDraw::Joined};
            std::string draw = "joined";
            read_string(l, "draw", draw);
            if (draw == "dashed") {
                link.draw = DrawnMapLinkDraw::Dashed;
            } else if (draw == "arrow") {
                link.draw = DrawnMapLinkDraw::Arrow;
            } else if (draw != "joined") {
                fail(at(l, "\"draw\" is \"joined\", \"dashed\" or \"arrow\""));
            }
            p.links.push_back(link);
        }
    }
    if (const Value* v = root.find("messages"); v != nullptr) {
        if (!v->is_object()) {
            fail(at(*v, "\"messages\" maps a message's text key to the mark its event's door gets"));
        }
        for (const auto& [key, mark] : v->members()) {
            p.messages.push_back({key, mark_of(mark)});
        }
    }
    p.hidden_rooms = points_of(root, "hidden_rooms");
    if (const Value* v = root.find("hidden_areas"); v != nullptr) {
        if (!v->is_array()) {
            fail(at(*v, "\"hidden_areas\" must be a list of boxes [min_x, min_z, max_x, max_z] or polygons"));
        }
        for (const Value& a : v->array()) {
            if (!a.is_array()) {
                fail(at(a, "an area is a box [min_x, min_z, max_x, max_z] or a polygon [[x, z], ...]"));
            }
            std::vector<DrawnMapPoint> area;
            if (a.array().size() == 4 && a.array()[0].is_number()) {
                float c[4];
                for (std::size_t i = 0; i < 4; i++) {
                    if (!a.array()[i].is_number()) {
                        fail(at(a.array()[i], "a number"));
                    }
                    c[i] = static_cast<float>(a.array()[i].number());
                }
                const float x0 = std::min(c[0], c[2]), x1 = std::max(c[0], c[2]);
                const float z0 = std::min(c[1], c[3]), z1 = std::max(c[1], c[3]);
                area = {{x0, z0}, {x1, z0}, {x1, z1}, {x0, z1}};
            } else {
                for (const Value& q : a.array()) {
                    area.push_back(point_of(q));
                }
                if (area.size() < 3) {
                    fail(at(a, "a polygon has three corners or more"));
                }
            }
            p.hidden_areas.push_back(std::move(area));
        }
    }
    return Result<DrawnMapPlan>::ok(std::move(p));
} catch (const std::exception& e) {
    return Result<DrawnMapPlan>::fail(e.what());
}

// ---- Geometry ---------------------------------------------------------------------------------------------------

namespace {

// How far beyond a border the floor beyond is looked for, and the piece a border is judged by.
constexpr float kBeyond = 0.15f;
constexpr float kBorderPiece = 0.25f;
constexpr float kSameFloor = 0.1f;  // floors closer in height than this are one level

}  // namespace

std::vector<DrawnWall> drawn_map_walls(const std::vector<DrawnEdge>& edges, const DrawnGround& ground,
                                       const DrawnMapRules& rules) {
    std::vector<DrawnWall> out;
    // -1: left out, kEdge / kEdgeBeyond: the floor's broken edge (its floor on the normal's side, or beyond), 0: wall,
    // else the furniture's height.
    constexpr float kEdge = -2.0f, kEdgeBeyond = -3.0f;
    float edge_floor = 0.0f;  // the higher floor of the piece last judged an edge
    const auto judge = [&](const DrawnEdge& e, float mx, float mz) {
        const std::optional<float> beyond = ground(mx - e.nx * kBeyond, mz - e.nz * kBeyond);
        const std::optional<float> own = ground(mx + e.nx * kBeyond, mz + e.nz * kBeyond);
        // Floors on both sides, one far over the other, and the border rising little over the higher: its rim, a
        // drop from there (from the lower floor it is the wall the higher one stands on). A border over nothing is a
        // wall: the collision outlines the outer walls of its maps that way.
        if (own && beyond) {
            const float high = std::max(*own, *beyond), low = std::min(*own, *beyond);
            if (high - low >= std::max(rules.drop_height, rules.furniture_height) &&
                e.y - high < rules.furniture_height) {
                edge_floor = high;
                return *own >= *beyond ? kEdge : kEdgeBeyond;
            }
        }
        if (!beyond) {
            return 0.0f;
        }
        const float dh = e.y - *beyond;
        if (std::fabs(dh) < kSameFloor || std::fabs(dh) >= rules.furniture_height) {
            return 0.0f;
        }
        return dh > 0.0f ? dh : -1.0f;
    };
    for (const DrawnEdge& e : edges) {
        const float len = length(e.bx - e.ax, e.bz - e.az);
        if (len < 1e-3f) {
            continue;
        }
        const int n = std::max(1, static_cast<int>(std::ceil(len / kBorderPiece)));
        const auto piece = [&](int k) {
            const float t = (static_cast<float>(k) + 0.5f) / static_cast<float>(n);
            return judge(e, e.ax + (e.bx - e.ax) * t, e.az + (e.bz - e.az) * t);
        };
        // Runs of pieces judged alike become one wall.
        int start = 0;
        float kind = piece(0);
        float floor_y = edge_floor;
        for (int k = 1; k <= n; k++) {
            float next = kind;
            const float run_floor = floor_y;
            if (k < n) {
                next = piece(k);
                floor_y = edge_floor;
                const bool alike = (next <= 0.0f || kind <= 0.0f) ? next == kind : std::fabs(next - kind) < kSameFloor;
                if (alike) {
                    continue;
                }
            }
            if (kind >= 0.0f || kind == kEdge || kind == kEdgeBeyond) {
                const float t0 = static_cast<float>(start) / static_cast<float>(n);
                const float t1 = static_cast<float>(k) / static_cast<float>(n);
                const float sign = kind == kEdgeBeyond ? -1.0f : 1.0f;  // the edge's normal toward its floor
                out.push_back({e.ax + (e.bx - e.ax) * t0, e.az + (e.bz - e.az) * t0, e.ax + (e.bx - e.ax) * t1,
                               e.az + (e.bz - e.az) * t1, e.nx * sign, e.nz * sign, kind > 0.0f ? kind : kDrawnFullWall,
                               kind == kEdge || kind == kEdgeBeyond, run_floor});
            }
            start = k;
            kind = next;
        }
    }
    return out;
}

void DrawnMapGeometry::build(std::vector<DrawnWall> walls, std::vector<DrawnPillar> pillars, const DrawnMapRules& rules,
                             const std::vector<DrawnMapBox>& ignore, const std::vector<DrawnMapDataWall>& data_walls,
                             const std::vector<DrawnMapBox>& furniture, bool straight,
                             const std::vector<DrawnMapDataWall>& pencil) {
    const auto ignored = [&](float x, float z) {
        return std::any_of(ignore.begin(), ignore.end(), [&](const DrawnMapBox& b) { return b.contains(x, z); });
    };
    walls_.clear();
    pillars_.clear();
    furniture_height_ = rules.furniture_height;
    notch_ = rules.notch;
    straight_ = straight;
    pencil_ = pencil;
    room_lines_.clear();
    for (DrawnWall& w : walls) {
        const float mx = (w.ax + w.bx) * 0.5f, mz = (w.az + w.bz) * 0.5f;
        if (length(w.bx - w.ax, w.bz - w.az) < 1e-3f || ignored(mx, mz)) {
            continue;
        }
        // What the map's file calls furniture stands in its room like a bench, tall as it may be: a locker's top is
        // no floor of the room.
        if (std::any_of(furniture.begin(), furniture.end(), [&](const DrawnMapBox& b) { return b.contains(mx, mz); })) {
            w.height = std::min(w.height, furniture_height_ * 0.5f);
            w.edge = false;
        }
        walls_.push_back(w);
        // The collision nests outlines (the floor's border, the wall's thickness, the room behind), so the side a
        // wall keeps its floor on does not say which room it bounds: every wall is seen and drawn from both sides,
        // each side the wall of the room there.
        // A floor's edge is a drop only from its floor; from below it is the wall the floor stands on.
        walls_.push_back({w.bx, w.bz, w.ax, w.az, -w.nx, -w.nz, w.height, false});
    }
    const std::size_t collision_walls = walls_.size();
    collision_walls_ = collision_walls;
    for (const DrawnMapDataWall& d : data_walls) {
        for (std::size_t i = 0; i + 1 < d.line.size(); i++) {
            const DrawnMapPoint a = d.line[i], b = d.line[i + 1];
            const float len = length(b.x - a.x, b.z - a.z);
            if (len < 1e-3f) {
                continue;
            }
            // The normal looks at the room's side.
            float nx = -(b.z - a.z) / len, nz = (b.x - a.x) / len;
            if ((d.at.x - (a.x + b.x) * 0.5f) * nx + (d.at.z - (a.z + b.z) * 0.5f) * nz < 0.0f) {
                nx = -nx;
                nz = -nz;
            }
            walls_.push_back({a.x, a.z, b.x, b.z, nx, nz, kDrawnFullWall});
            walls_.push_back({b.x, b.z, a.x, a.z, -nx, -nz, kDrawnFullWall});
        }
    }
    owner_.assign(walls_.size(), -1);
    for (const DrawnPillar& p : pillars) {
        if (!ignored(p.x, p.z)) {
            pillars_.push_back(p);
        }
    }
    rooms_.clear();
    room_cells_.clear();
    buckets_.clear();
    cols_ = rows_ = bucket_cols_ = bucket_rows_ = 0;
    if (walls_.empty()) {
        return;
    }
    float max_x = walls_[0].ax, max_z = walls_[0].az;
    min_x_ = max_x;
    min_z_ = max_z;
    for (const DrawnWall& w : walls_) {
        min_x_ = std::min({min_x_, w.ax, w.bx});
        min_z_ = std::min({min_z_, w.az, w.bz});
        max_x = std::max({max_x, w.ax, w.bx});
        max_z = std::max({max_z, w.az, w.bz});
    }
    min_x_ -= 2.0f;
    min_z_ -= 2.0f;
    max_x += 2.0f;
    max_z += 2.0f;
    cell_ = rules.grid_cell;
    while (static_cast<std::int64_t>((max_x - min_x_) / cell_ + 1) *
               static_cast<std::int64_t>((max_z - min_z_) / cell_ + 1) >
           kMaxCells) {
        cell_ *= 2.0f;
    }
    cols_ = static_cast<int>((max_x - min_x_) / cell_) + 1;
    rows_ = static_cast<int>((max_z - min_z_) / cell_) + 1;

    // The walls and pillars as barriers: samples closer than a cell give a line of cells no four-way fill crosses.
    constexpr std::int32_t kBarrier = -1, kOpen = -2;
    rooms_.assign(static_cast<std::size_t>(cols_) * rows_, kOpen);
    const auto block = [&](float x, float z) {
        const int cx = static_cast<int>((x - min_x_) / cell_), cz = static_cast<int>((z - min_z_) / cell_);
        if (cx >= 0 && cx < cols_ && cz >= 0 && cz < rows_) {
            rooms_[static_cast<std::size_t>(cz) * cols_ + cx] = kBarrier;
        }
    };
    // Furniture and pillars (benches, bins, posts) stand in a room and do not cut it.
    for (std::size_t wi = 0; wi < collision_walls; wi++) {
        const DrawnWall& w = walls_[wi];
        if (w.height < furniture_height_) {
            continue;
        }
        const float len = length(w.bx - w.ax, w.bz - w.az);
        const int steps = static_cast<int>(len / (cell_ * 0.4f)) + 1;
        for (int i = 0; i <= steps; i++) {
            const float t = static_cast<float>(i) / static_cast<float>(steps);
            block(w.ax + (w.bx - w.ax) * t, w.az + (w.bz - w.az) * t);
        }
    }
    std::int32_t next = 0;
    std::deque<std::int32_t> queue;
    for (std::int32_t start = 0; start < static_cast<std::int32_t>(rooms_.size()); start++) {
        if (rooms_[static_cast<std::size_t>(start)] != kOpen) {
            continue;
        }
        const std::int32_t id = next++;
        rooms_[static_cast<std::size_t>(start)] = id;
        queue.push_back(start);
        while (!queue.empty()) {
            const std::int32_t c = queue.front();
            queue.pop_front();
            const int cx = c % cols_, cz = c / cols_;
            const int nx[4] = {cx - 1, cx + 1, cx, cx};
            const int nz[4] = {cz, cz, cz - 1, cz + 1};
            for (int k = 0; k < 4; k++) {
                if (nx[k] < 0 || nx[k] >= cols_ || nz[k] < 0 || nz[k] >= rows_) {
                    continue;
                }
                const std::int32_t n = nz[k] * cols_ + nx[k];
                if (rooms_[static_cast<std::size_t>(n)] == kOpen) {
                    rooms_[static_cast<std::size_t>(n)] = id;
                    queue.push_back(n);
                }
            }
        }
    }

    // A map's own walls cut no room: they belong to the room around their `at`.
    std::size_t wi = collision_walls;
    for (const DrawnMapDataWall& d : data_walls) {
        const int owner = room_at(d.at.x, d.at.z);
        for (std::size_t i = 0; i + 1 < d.line.size(); i++) {
            if (length(d.line[i + 1].x - d.line[i].x, d.line[i + 1].z - d.line[i].z) < 1e-3f) {
                continue;
            }
            owner_[wi++] = owner;
            owner_[wi++] = owner;
        }
    }

    bucket_cols_ = static_cast<int>((max_x - min_x_) / kBucket) + 1;
    bucket_rows_ = static_cast<int>((max_z - min_z_) / kBucket) + 1;
    buckets_.assign(static_cast<std::size_t>(bucket_cols_) * bucket_rows_, {});
    for (int i = 0; i < static_cast<int>(walls_.size()); i++) {
        const DrawnWall& w = walls_[static_cast<std::size_t>(i)];
        const int x0 = std::max(0, static_cast<int>((std::min(w.ax, w.bx) - min_x_) / kBucket));
        const int x1 = std::min(bucket_cols_ - 1, static_cast<int>((std::max(w.ax, w.bx) - min_x_) / kBucket));
        const int z0 = std::max(0, static_cast<int>((std::min(w.az, w.bz) - min_z_) / kBucket));
        const int z1 = std::min(bucket_rows_ - 1, static_cast<int>((std::max(w.az, w.bz) - min_z_) / kBucket));
        for (int bz = z0; bz <= z1; bz++) {
            for (int bx = x0; bx <= x1; bx++) {
                buckets_[static_cast<std::size_t>(bz) * bucket_cols_ + bx].push_back(i);
            }
        }
    }

    room_boxes_.clear();
    room_cells_.clear();
    for (int cz = 0; cz < rows_; cz++) {
        for (int cx = 0; cx < cols_; cx++) {
            const std::int32_t r = rooms_[static_cast<std::size_t>(cz) * cols_ + cx];
            if (r < 0) {
                continue;
            }
            const float x = min_x_ + static_cast<float>(cx) * cell_, z = min_z_ + static_cast<float>(cz) * cell_;
            if (static_cast<std::size_t>(r) >= room_boxes_.size()) {
                room_boxes_.resize(static_cast<std::size_t>(r) + 1, {1e9f, 1e9f, -1e9f, -1e9f});
                room_cells_.resize(static_cast<std::size_t>(r) + 1);
            }
            room_cells_[static_cast<std::size_t>(r)].push_back(
                {min_x_ + (static_cast<float>(cx) + 0.5f) * cell_, min_z_ + (static_cast<float>(cz) + 0.5f) * cell_});
            DrawnMapBox& b = room_boxes_[static_cast<std::size_t>(r)];
            b.min_x = std::min(b.min_x, x);
            b.min_z = std::min(b.min_z, z);
            b.max_x = std::max(b.max_x, x + cell_);
            b.max_z = std::max(b.max_z, z + cell_);
        }
    }
}

DrawnMapBox DrawnMapGeometry::room_box(int room) const {
    return room >= 0 && static_cast<std::size_t>(room) < room_boxes_.size()
               ? room_boxes_[static_cast<std::size_t>(room)]
               : DrawnMapBox{};
}

void DrawnMapGeometry::measure_ground(const DrawnGround& ground, float rise) {
    std::vector<std::vector<float>> heights(room_boxes_.size());
    const int stride = std::max(1, static_cast<int>(std::lround(1.0f / cell_)));
    for (int cz = stride / 2; cz < rows_; cz += stride) {
        for (int cx = stride / 2; cx < cols_; cx += stride) {
            const std::int32_t r = rooms_[static_cast<std::size_t>(cz) * cols_ + cx];
            if (r < 0 || static_cast<std::size_t>(r) >= heights.size()) {
                continue;
            }
            const float x = min_x_ + (static_cast<float>(cx) + 0.5f) * cell_;
            const float z = min_z_ + (static_cast<float>(cz) + 0.5f) * cell_;
            if (const std::optional<float> y = ground(x, z)) {
                heights[static_cast<std::size_t>(r)].push_back(*y);
            }
        }
    }
    room_lines_.clear();
    room_ground_.assign(room_boxes_.size(), std::nullopt);
    for (std::size_t r = 0; r < heights.size(); r++) {
        std::vector<float>& h = heights[r];
        if (h.empty()) {
            continue;
        }
        std::sort(h.begin(), h.end());
        const std::size_t cut = h.size() / 10;
        room_ground_[r] = std::array<float, 2>{h[cut], h[h.size() - 1 - cut]};
    }

    // Flights of stairs: where the ground of a room slopes. A step of furniture is a jump, a floor is level; a
    // flight rises a little every half metre, the same way all along, by `rise` or more in all. The side of a bed
    // or a chest rises once and is level again: only ground that rises on both sides of a sample makes a flight.
    struct Slope {
        float min_x = 1e9f, min_z = 1e9f, max_x = -1e9f, max_z = -1e9f;
        float low = 1e9f, high = -1e9f;
        float along_x = 0.0f, along_z = 0.0f;  // the rise per sample towards +x, +z, summed
        int steady = 0;                        // samples the ground rises the same way before and after
    };
    constexpr float kHalf = 0.5f;
    constexpr float kLeast = 0.12f, kMost = 0.7f;  // a slope's rise over half a metre
    constexpr float kLeastArea = 1.5f;             // square metres of slope that make a flight
    std::vector<Slope> slopes(room_boxes_.size());
    const int fine = std::max(1, static_cast<int>(std::lround(kHalf / cell_)));
    for (int cz = 0; cz < rows_; cz++) {
        for (int cx = 0; cx < cols_; cx++) {
            const std::int32_t r = cell_room(cx, cz);
            if (r < 0 || static_cast<std::size_t>(r) >= slopes.size() || !room_ground_[static_cast<std::size_t>(r)]) {
                continue;
            }
            const std::array<float, 2>& span = *room_ground_[static_cast<std::size_t>(r)];
            if (span[1] - span[0] < rise) {
                continue;
            }
            const float x = min_x_ + (static_cast<float>(cx) + 0.5f) * cell_;
            const float z = min_z_ + (static_cast<float>(cz) + 0.5f) * cell_;
            const float reach = static_cast<float>(fine) * cell_ * 0.5f;  // the slope is between the two samples
            const std::optional<float> h = ground(x, z);
            if (!h) {
                continue;
            }
            const auto rise_to = [&](int dx, int dz) -> float {
                if (cell_room(cx + dx * fine, cz + dz * fine) != r) {
                    return 0.0f;
                }
                const std::optional<float> n =
                    ground(x + static_cast<float>(dx * fine) * cell_, z + static_cast<float>(dz * fine) * cell_);
                const float d = n ? *n - *h : 0.0f;
                return std::fabs(d) >= kLeast && std::fabs(d) <= kMost ? d : 0.0f;
            };
            const float gx = rise_to(1, 0), gz = rise_to(0, 1);
            if (gx == 0.0f && gz == 0.0f) {
                continue;
            }
            Slope& s = slopes[static_cast<std::size_t>(r)];
            if (gx * rise_to(-1, 0) < 0.0f || gz * rise_to(0, -1) < 0.0f) {
                s.steady++;
            }
            s.min_x = std::min(s.min_x, x + (gx != 0.0f ? reach : 0.0f));
            s.max_x = std::max(s.max_x, x + (gx != 0.0f ? reach : 0.0f));
            s.min_z = std::min(s.min_z, z + (gz != 0.0f ? reach : 0.0f));
            s.max_z = std::max(s.max_z, z + (gz != 0.0f ? reach : 0.0f));
            s.low = std::min(s.low, *h);
            s.high = std::max(s.high, *h + std::max(std::fabs(gx), std::fabs(gz)));
            s.along_x += gx;
            s.along_z += gz;
        }
    }
    flights_.clear();
    for (std::size_t r = 0; r < slopes.size(); r++) {
        const Slope& s = slopes[r];
        if (static_cast<float>(s.steady) * cell_ * cell_ < kLeastArea || s.high - s.low < rise) {
            continue;
        }
        // The samples are points: the flight reaches half a cell past the outer ones.
        const float x0 = s.min_x - cell_ * 0.5f, x1 = s.max_x + cell_ * 0.5f;
        const float z0 = s.min_z - cell_ * 0.5f, z1 = s.max_z + cell_ * 0.5f;
        DrawnFlight f;
        f.room = static_cast<int>(r);
        if (std::fabs(s.along_x) >= std::fabs(s.along_z)) {
            const float mid = (z0 + z1) * 0.5f;
            f.low = {s.along_x > 0.0f ? x0 : x1, mid};
            f.high = {s.along_x > 0.0f ? x1 : x0, mid};
            f.width = z1 - z0;
        } else {
            const float mid = (x0 + x1) * 0.5f;
            f.low = {mid, s.along_z > 0.0f ? z0 : z1};
            f.high = {mid, s.along_z > 0.0f ? z1 : z0};
            f.width = x1 - x0;
        }
        flights_.push_back(f);
    }
}

std::optional<std::array<float, 2>> DrawnMapGeometry::room_ground(int room) const {
    return room >= 0 && static_cast<std::size_t>(room) < room_ground_.size()
               ? room_ground_[static_cast<std::size_t>(room)]
               : std::nullopt;
}

const std::vector<DrawnRoomLine>& DrawnMapGeometry::room_lines(int room) const {
    static const std::vector<DrawnRoomLine> kNone;
    if (room < 0 || static_cast<std::size_t>(room) >= room_boxes_.size()) {
        return kNone;
    }
    if (room_lines_.size() != room_boxes_.size()) {
        room_lines_.assign(room_boxes_.size(), std::nullopt);
    }
    std::optional<std::vector<DrawnRoomLine>>& slot = room_lines_[static_cast<std::size_t>(room)];
    if (slot) {
        return *slot;
    }
    slot.emplace();
    std::vector<DrawnRoomLine>& out = *slot;
    // The furniture lines the map's file gives the room.
    const auto add_pencil = [&]() {
        for (const DrawnMapDataWall& d : pencil_) {
            if (room_at(d.at.x, d.at.z) != room) {
                continue;
            }
            for (std::size_t i = 0; i + 1 < d.line.size(); i++) {
                const DrawnMapPoint a = d.line[i], b = d.line[i + 1];
                const float len = length(b.x - a.x, b.z - a.z);
                if (len >= 1e-3f) {
                    out.push_back({a, b, -(b.z - a.z) / len, (b.x - a.x) / len, DrawnRoomLineKind::Inside});
                }
            }
        }
    };

    const DrawnMapBox box = room_boxes_[static_cast<std::size_t>(room)];
    if (!straight_) {
        // As the collision has them: every wall on the room's side, in runs of the pieces that look into the room.
        const std::optional<std::array<float, 2>> ground = room_ground(room);
        for (const int i : walls_near(box.min_x - 1.0f, box.min_z - 1.0f, box.max_x + 1.0f, box.max_z + 1.0f)) {
            const DrawnWall& w = walls_[static_cast<std::size_t>(i)];
            const float len = length(w.bx - w.ax, w.bz - w.az);
            if (len < 0.05f) {
                continue;
            }
            DrawnRoomLineKind kind = w.height < furniture_height_ ? DrawnRoomLineKind::Inside : DrawnRoomLineKind::Wall;
            if (w.edge) {
                if (ground && (w.floor_y < (*ground)[0] - 0.5f || w.floor_y > (*ground)[1] + 0.5f)) {
                    continue;
                }
                kind = drop_inside(i, len * 0.5f) ? DrawnRoomLineKind::Edge : DrawnRoomLineKind::Wall;
            }
            const int pieces = std::max(1, static_cast<int>(std::ceil(len / (cell_ * 2.0f))));
            const float piece = len / static_cast<float>(pieces);
            int start = -1;
            for (int k = 0; k <= pieces; k++) {
                bool mine = false;
                if (k < pieces) {
                    const float t = (static_cast<float>(k) + 0.5f) * piece;
                    // Where both sides of a wall look into the room its first side draws it.
                    mine = wall_room(i, t) == room && !((i & 1) != 0 && wall_room(i ^ 1, len - t) == room);
                }
                if (mine && start < 0) {
                    start = k;
                } else if (!mine && start >= 0) {
                    out.push_back({wall_point(w, static_cast<float>(start) * piece),
                                   wall_point(w, static_cast<float>(k) * piece), w.nx, w.nz, kind});
                    start = -1;
                }
            }
        }
        for (DrawnRoomLine& l : out) {
            if (l.kind == DrawnRoomLineKind::Edge && -(l.b.z - l.a.z) * l.nx + (l.b.x - l.a.x) * l.nz > 0.0f) {
                std::swap(l.a, l.b);
            }
        }
        add_pencil();
        return out;
    }
    // The room's cells in a window of the raster, a cell of margin around.
    const int cx0 = static_cast<int>(std::lround((box.min_x - min_x_) / cell_)) - 1;
    const int cz0 = static_cast<int>(std::lround((box.min_z - min_z_) / cell_)) - 1;
    const int cols = static_cast<int>(std::lround((box.max_x - box.min_x) / cell_)) + 2;
    const int rows = static_cast<int>(std::lround((box.max_z - box.min_z) / cell_)) + 2;
    if (cols <= 2 || rows <= 2) {
        return out;
    }
    constexpr float kLevel = 0.5f;       // ground this far over or under the room's is not its floor
    constexpr float kOnOutline = 0.45f;  // collision this close to the outline is the wall itself
    constexpr float kFloorSlack = 0.5f;
    const std::optional<std::array<float, 2>> mine = room_ground(room);
    // kOwn: the room's cell. kSolid: taken into the outline, a wall's own cell or the top of something standing
    // there. kVoid: taken, no floor (a pit).
    enum : char { kOut = 0, kOwn = 1, kSolid = 2, kVoid = 3 };
    std::vector<char> grid(static_cast<std::size_t>(cols) * rows, kOut);
    const auto at = [&](int lx, int lz) -> char& { return grid[static_cast<std::size_t>(lz) * cols + lx]; };
    // What a cell is when the outline takes it; kOut where it may not: the floor of another room.
    const auto claim = [&](int lx, int lz) -> char {
        const int other = cell_room(cx0 + lx, cz0 + lz);
        if (other == room) {
            return kOwn;
        }
        if (lx <= 0 || lz <= 0 || lx >= cols - 1 || lz >= rows - 1) {
            return kOut;
        }
        if (other < 0) {
            return kSolid;
        }
        if (room_ground_.empty() || !mine) {
            return kOut;
        }
        const std::optional<std::array<float, 2>> theirs = room_ground(other);
        if (!theirs || (*theirs)[1] < (*mine)[0] - kLevel) {
            return kVoid;
        }
        return (*theirs)[0] > (*mine)[1] + kLevel ? kSolid : kOut;
    };
    for (int lz = 0; lz < rows; lz++) {
        for (int lx = 0; lx < cols; lx++) {
            if (cell_room(cx0 + lx, cz0 + lz) == room) {
                at(lx, lz) = kOwn;
            }
        }
    }
    // Squaring off, along the columns and then the rows, twice: a gap in a line of cells is filled, and a line that
    // ends up to a notch short of its neighbour is drawn out to it.
    const int reach = static_cast<int>(std::lround(notch_ / cell_));
    for (int round = 0; round < 2; round++) {
        for (int axis = 0; axis < 2; axis++) {
            const int lines = axis == 0 ? cols : rows, run = axis == 0 ? rows : cols;
            const auto cell = [&](int line, int k) -> char& { return axis == 0 ? at(line, k) : at(k, line); };
            const auto want = [&](int line, int k) { return axis == 0 ? claim(line, k) : claim(k, line); };
            const auto take = [&](int line, int from, int to) {
                for (int k = from; k < to; k++) {
                    if (cell(line, k) == kOut && want(line, k) == kOut) {
                        return false;
                    }
                }
                for (int k = from; k < to; k++) {
                    if (cell(line, k) == kOut) {
                        cell(line, k) = want(line, k);
                    }
                }
                return true;
            };
            std::vector<int> lo(static_cast<std::size_t>(lines), -1), hi(static_cast<std::size_t>(lines), -1);
            for (int line = 0; line < lines; line++) {
                int last = -1;
                for (int k = 0; k < run; k++) {
                    if (cell(line, k) == kOut) {
                        continue;
                    }
                    if (lo[static_cast<std::size_t>(line)] < 0) {
                        lo[static_cast<std::size_t>(line)] = k;
                    }
                    if (last >= 0 && k - last > 1) {
                        take(line, last + 1, k);
                    }
                    last = k;
                }
                hi[static_cast<std::size_t>(line)] = last;
            }
            for (bool changed = reach > 0; changed;) {
                changed = false;
                for (int line = 0; line < lines; line++) {
                    for (const int next : {line - 1, line + 1}) {
                        if (next < 0 || next >= lines || lo[static_cast<std::size_t>(line)] < 0 ||
                            lo[static_cast<std::size_t>(next)] < 0) {
                            continue;
                        }
                        int& l = lo[static_cast<std::size_t>(line)];
                        int& h = hi[static_cast<std::size_t>(line)];
                        const int nl = lo[static_cast<std::size_t>(next)], nh = hi[static_cast<std::size_t>(next)];
                        if (l > nl && l - nl <= reach && take(line, nl, l)) {
                            l = nl;
                            changed = true;
                        }
                        if (h < nh && nh - h <= reach && take(line, h + 1, nh + 1)) {
                            h = nh;
                            changed = true;
                        }
                    }
                }
            }
        }
    }

    // The outline: runs of cell sides between a cell of the room and one outside it.
    struct Run {
        bool across = false;             // along x, at a grid line of z
        int line = 0, from = 0, to = 0;  // grid lines of the window
        float inward = 1.0f;
        float coord = 0.0f, e0 = 0.0f, e1 = 0.0f;
    };
    const auto grid_x = [&](int g) { return min_x_ + static_cast<float>(cx0 + g) * cell_; };
    const auto grid_z = [&](int g) { return min_z_ + static_cast<float>(cz0 + g) * cell_; };
    std::vector<Run> runs;
    for (int axis = 0; axis < 2; axis++) {
        const int lines = axis == 0 ? rows : cols, run = axis == 0 ? cols : rows;
        const auto in = [&](int line, int k) {
            return line >= 0 && line < lines && (axis == 0 ? at(k, line) : at(line, k)) != kOut;
        };
        for (int line = 0; line < lines; line++) {
            for (const int side : {-1, 1}) {
                int start = -1;
                for (int k = 0; k <= run; k++) {
                    const bool border = k < run && in(line, k) && !in(line + side, k);
                    if (border && start < 0) {
                        start = k;
                    } else if (!border && start >= 0) {
                        runs.push_back({axis == 0, side < 0 ? line : line + 1, start, k, static_cast<float>(-side)});
                        start = -1;
                    }
                }
            }
        }
    }
    // Each run on the line of the collision's wall there: the wall most of it stands on.
    struct Near {
        float coord, from, to;
        bool edge;
    };
    std::vector<std::vector<Near>> near(runs.size());
    for (std::size_t ri = 0; ri < runs.size(); ri++) {
        Run& r = runs[ri];
        const float s0 = r.across ? grid_x(r.from) : grid_z(r.from), s1 = r.across ? grid_x(r.to) : grid_z(r.to);
        const float c = r.across ? grid_z(r.line) : grid_x(r.line);
        r.coord = c;
        r.e0 = s0;
        r.e1 = s1;
        const DrawnMapBox by =
            r.across ? DrawnMapBox{s0, c - 1.0f, s1, c + 1.0f} : DrawnMapBox{c - 1.0f, s0, c + 1.0f, s1};
        std::map<int, float> weight;
        for (const int i : walls_near(by.min_x, by.min_z, by.max_x, by.max_z)) {
            const DrawnWall& w = walls_[static_cast<std::size_t>(i)];
            if ((i & 1) != 0 || static_cast<std::size_t>(i) >= collision_walls_ ||
                (w.height < furniture_height_ && !w.edge)) {
                continue;
            }
            const float a_along = r.across ? w.ax : w.az, b_along = r.across ? w.bx : w.bz;
            const float a_off = r.across ? w.az : w.ax, b_off = r.across ? w.bz : w.bx;
            if (std::fabs(b_off - a_off) > 0.27f * std::fabs(b_along - a_along)) {
                continue;
            }
            const float from = std::max(std::min(a_along, b_along), s0), to = std::min(std::max(a_along, b_along), s1);
            const float mid = (a_off + b_off) * 0.5f;
            // The wall stands in the cells just outside the run.
            const float outward = (c - mid) * r.inward;
            if (to - from < 0.05f || outward < -0.6f * cell_ || outward > 1.6f * cell_) {
                continue;
            }
            // A drop where the room's floor ends in one and the room goes on past it; a floor that just stops short
            // of its walls ends in a plain wall.
            const bool edge =
                w.edge && (!mine || (w.floor_y >= (*mine)[0] - kFloorSlack && w.floor_y <= (*mine)[1] + kFloorSlack)) &&
                drop_inside(i, length(w.bx - w.ax, w.bz - w.az) * 0.5f);
            near[ri].push_back({mid, from, to, edge});
            weight[static_cast<int>(std::lround(mid / 0.05f))] += to - from;
        }
        // Of walls that hold it alike (the nested outlines of the collision) the one nearest the room.
        float best = 0.0f, best_out = 0.0f;
        int best_bin = 0;
        for (const auto& [bin, sum] : weight) {
            const float outward = (c - static_cast<float>(bin) * 0.05f) * r.inward;
            if (sum > best * 1.1f || (sum > best * 0.9f && outward < best_out)) {
                best = sum;
                best_out = outward;
                best_bin = bin;
            }
        }
        if (best > 0.0f) {
            float sum = 0.0f, total = 0.0f;
            for (const Near& n : near[ri]) {
                if (static_cast<int>(std::lround(n.coord / 0.05f)) == best_bin) {
                    sum += n.coord * (n.to - n.from);
                    total += n.to - n.from;
                }
            }
            r.coord = sum / total;
        }
    }
    // The corners: a run ends on the line of the run it meets.
    std::map<std::pair<int, int>, std::vector<std::size_t>> corners;
    for (std::size_t ri = 0; ri < runs.size(); ri++) {
        const Run& r = runs[ri];
        for (const int end : {r.from, r.to}) {
            corners[r.across ? std::pair<int, int>{end, r.line} : std::pair<int, int>{r.line, end}].push_back(ri);
        }
    }
    for (Run& r : runs) {
        for (const bool first : {true, false}) {
            const int end = first ? r.from : r.to;
            const auto it =
                corners.find(r.across ? std::pair<int, int>{end, r.line} : std::pair<int, int>{r.line, end});
            if (it == corners.end()) {
                continue;
            }
            for (const std::size_t other : it->second) {
                if (runs[other].across != r.across) {
                    (first ? r.e0 : r.e1) = runs[other].coord;
                    break;
                }
            }
        }
    }
    for (std::size_t ri = 0; ri < runs.size(); ri++) {
        const Run& r = runs[ri];
        const float len = r.e1 - r.e0;
        if (len < 0.05f) {
            continue;
        }
        // Piece by piece: a drop where the collision has the floor's edge there; nothing where it has nothing and
        // the outline only crossed a pit.
        const int pieces = std::max(1, static_cast<int>(std::lround(len / cell_)));
        const float piece = len / static_cast<float>(pieces);
        int start = 0, kind = -2;
        for (int k = 0; k <= pieces; k++) {
            int now = -2;
            if (k < pieces) {
                const float t = r.e0 + (static_cast<float>(k) + 0.5f) * piece;
                bool held = false, edge = false;
                for (const Near& n : near[ri]) {
                    if (t >= n.from - 0.01f && t <= n.to + 0.01f && std::fabs(n.coord - r.coord) <= kOnOutline) {
                        held = true;
                        edge = edge || n.edge;
                    }
                }
                const float along0 = r.across ? grid_x(0) : grid_z(0);
                const int k_along =
                    std::clamp(static_cast<int>(std::floor((t - along0) / cell_)), 0, (r.across ? cols : rows) - 1);
                const int k_line = r.inward > 0.0f ? r.line : r.line - 1;
                const char inside = r.across ? at(k_along, std::clamp(k_line, 0, rows - 1))
                                             : at(std::clamp(k_line, 0, cols - 1), k_along);
                now = !held && inside == kVoid ? -1 : edge ? 1 : 0;
            }
            if (now == kind) {
                continue;
            }
            if (kind >= 0) {
                const float t0 = r.e0 + static_cast<float>(start) * piece, t1 = r.e0 + static_cast<float>(k) * piece;
                DrawnRoomLine l;
                l.a = r.across ? DrawnMapPoint{t0, r.coord} : DrawnMapPoint{r.coord, t0};
                l.b = r.across ? DrawnMapPoint{t1, r.coord} : DrawnMapPoint{r.coord, t1};
                l.nx = r.across ? 0.0f : r.inward;
                l.nz = r.across ? r.inward : 0.0f;
                l.kind = kind == 1 ? DrawnRoomLineKind::Edge : DrawnRoomLineKind::Wall;
                out.push_back(l);
            }
            start = k;
            kind = now;
        }
    }
    const std::size_t outline = out.size();

    // What stands inside the outline and is not the outline's own wall.
    const auto inside = [&](float x, float z) {
        const int lx = static_cast<int>(std::floor((x - min_x_) / cell_)) - cx0;
        const int lz = static_cast<int>(std::floor((z - min_z_) / cell_)) - cz0;
        return lx >= 0 && lz >= 0 && lx < cols && lz < rows && at(lx, lz) != kOut;
    };
    const auto on_outline = [&](float x, float z) {
        for (std::size_t i = 0; i < outline; i++) {
            const DrawnRoomLine& l = out[i];
            const float dx = l.b.x - l.a.x, dz = l.b.z - l.a.z;
            const float len2 = dx * dx + dz * dz;
            const float t = len2 > 0.0f ? std::clamp(((x - l.a.x) * dx + (z - l.a.z) * dz) / len2, 0.0f, 1.0f) : 0.0f;
            if (length(x - (l.a.x + dx * t), z - (l.a.z + dz * t)) <= kOnOutline) {
                return true;
            }
        }
        return false;
    };
    for (const int i : walls_near(box.min_x, box.min_z, box.max_x, box.max_z)) {
        const DrawnWall& w = walls_[static_cast<std::size_t>(i)];
        const float len = length(w.bx - w.ax, w.bz - w.az);
        if ((i & 1) != 0 || static_cast<std::size_t>(i) >= collision_walls_ || len < 0.05f) {
            continue;
        }
        DrawnRoomLineKind kind = DrawnRoomLineKind::Inside;
        // The top of something as tall as a wall is a floor of the collision too, a storey over the room: from the
        // room it is what stands there, shelves along a wall or a niche the straight outline closed.
        const bool above = w.edge && mine && w.floor_y > (*mine)[1] + kFloorSlack;
        if (w.edge && !above) {
            if (mine && w.floor_y < (*mine)[0] - kFloorSlack) {
                continue;
            }
            // A hole in the room's floor: the floor goes on past it, or the outline took the pit in.
            const float bx = (w.ax + w.bx) * 0.5f - w.nx * 0.3f, bz = (w.az + w.bz) * 0.5f - w.nz * 0.3f;
            const int lx = static_cast<int>(std::floor((bx - min_x_) / cell_)) - cx0;
            const int lz = static_cast<int>(std::floor((bz - min_z_) / cell_)) - cz0;
            const bool pit = lx >= 0 && lz >= 0 && lx < cols && lz < rows && at(lx, lz) == kVoid;
            if (pit || drop_inside(i, len * 0.5f)) {
                kind = DrawnRoomLineKind::InsideEdge;
            }
        }
        // Only what of it lies inside the outline.
        const int pieces = std::max(1, static_cast<int>(std::ceil(len / (cell_ * 0.5f))));
        const auto point = [&](int k) {
            const float f = static_cast<float>(k) / static_cast<float>(pieces);
            return DrawnMapPoint{w.ax + (w.bx - w.ax) * f, w.az + (w.bz - w.az) * f};
        };
        int start = -1;
        for (int k = 0; k <= pieces; k++) {
            bool in = false;
            if (k < pieces) {
                const DrawnMapPoint a = point(k), b = point(k + 1);
                const float mx = (a.x + b.x) * 0.5f, mz = (a.z + b.z) * 0.5f;
                in = inside(mx + w.nx * 0.3f, mz + w.nz * 0.3f) || inside(mx - w.nx * 0.3f, mz - w.nz * 0.3f);
            }
            if (in && start < 0) {
                start = k;
            } else if (!in && start >= 0) {
                const DrawnMapPoint a = point(start), b = point(k);
                // The outline's own wall lies on it all along; what only ends on it goes across the room.
                if (!(on_outline(a.x, a.z) && on_outline(b.x, b.z) &&
                      on_outline((a.x + b.x) * 0.5f, (a.z + b.z) * 0.5f))) {
                    out.push_back({a, b, w.nx, w.nz, kind});
                }
                start = -1;
            }
        }
    }
    // The walls the map's file gives the room.
    for (std::size_t i = collision_walls_; i < walls_.size(); i += 2) {
        if (owner_[i] == room) {
            const DrawnWall& w = walls_[i];
            out.push_back({{w.ax, w.az}, {w.bx, w.bz}, w.nx, w.nz, DrawnRoomLineKind::Wall});
        }
    }
    add_pencil();
    // A drop lies on the left of its line: the floor, the normal's side, on the right.
    for (DrawnRoomLine& l : out) {
        const bool drop = l.kind == DrawnRoomLineKind::Edge || l.kind == DrawnRoomLineKind::InsideEdge;
        if (drop && -(l.b.z - l.a.z) * l.nx + (l.b.x - l.a.x) * l.nz > 0.0f) {
            std::swap(l.a, l.b);
        }
    }
    return out;
}

int DrawnMapGeometry::cell_room(int cx, int cz) const {
    if (cx < 0 || cx >= cols_ || cz < 0 || cz >= rows_) {
        return -1;
    }
    return rooms_[static_cast<std::size_t>(cz) * cols_ + cx];
}

int DrawnMapGeometry::room_at(float x, float z) const {
    if (rooms_.empty()) {
        return -1;
    }
    const int cx = static_cast<int>(std::floor((x - min_x_) / cell_));
    const int cz = static_cast<int>(std::floor((z - min_z_) / cell_));
    for (int r = 0; r <= 1; r++) {
        for (int dz = -r; dz <= r; dz++) {
            for (int dx = -r; dx <= r; dx++) {
                const int room = cell_room(cx + dx, cz + dz);
                if (room >= 0) {
                    return room;
                }
            }
        }
    }
    return -1;
}

DrawnMapPoint DrawnMapGeometry::wall_front(int wall, float along) const {
    const DrawnWall& w = walls_[static_cast<std::size_t>(wall)];
    const DrawnMapPoint p = wall_point(w, along);
    const float off = cell_ * 1.5f;
    return {p.x + w.nx * off, p.z + w.nz * off};
}

int DrawnMapGeometry::wall_room(int wall, float along) const {
    if (static_cast<std::size_t>(wall) < owner_.size() && owner_[static_cast<std::size_t>(wall)] >= 0) {
        return owner_[static_cast<std::size_t>(wall)];
    }
    const DrawnWall& w = walls_[static_cast<std::size_t>(wall)];
    const DrawnMapPoint foot = wall_point(w, along);
    const DrawnMapPoint p = wall_front(wall, along);
    // Another wall closer than the raster can tell (the nested outlines of the collision): this side faces only
    // that wall, no room.
    if (!sight(foot.x + w.nx * 0.02f, foot.z + w.nz * 0.02f, p.x, p.z, 0.0f, wall)) {
        return -1;
    }
    const int cx = static_cast<int>(std::floor((p.x - min_x_) / cell_));
    const int cz = static_cast<int>(std::floor((p.z - min_z_) / cell_));
    if (const int room = cell_room(cx, cz); room >= 0) {
        return room;
    }
    // On a wall's own cells: the nearest cell of a room, but never one behind another wall (the strip between two
    // nested outlines has no cells of its own, and the room past it is not this side's).
    for (int dz = -1; dz <= 1; dz++) {
        for (int dx = -1; dx <= 1; dx++) {
            const int room = cell_room(cx + dx, cz + dz);
            if (room >= 0 && sight(p.x, p.z, min_x_ + (static_cast<float>(cx + dx) + 0.5f) * cell_,
                                   min_z_ + (static_cast<float>(cz + dz) + 0.5f) * cell_, 0.0f, wall)) {
                return room;
            }
        }
    }
    return -1;
}

bool DrawnMapGeometry::drop_inside(int wall, float along) const {
    const DrawnWall& w = walls_[static_cast<std::size_t>(wall)];
    const int room = wall_room(wall, along);
    if (room < 0) {
        return false;
    }
    const DrawnMapPoint foot = wall_point(w, along);
    // Across the drop and a little to either side (a hole beside a wall is closed by the floor at its ends), as far
    // as the first wall.
    constexpr float kReach = 30.0f;
    constexpr float kClear = 0.4f;  // past the edge's own cells
    constexpr float kRim = 1.2f;    // a wall this close past the edge is the wall the floor stops short of
    const float step = cell_ * 0.5f;
    for (const float turn : {0.0f, 0.5236f, -0.5236f, 1.0472f, -1.0472f}) {
        const float c = std::cos(turn), s = std::sin(turn);
        const float dx = -(w.nx * c - w.nz * s), dz = -(w.nx * s + w.nz * c);
        const float ex = foot.x + dx * kReach, ez = foot.z + dz * kReach;
        float hit = kReach;
        bool own_wall = false, any_wall = false;
        for (const int i :
             walls_near(std::min(foot.x, ex), std::min(foot.z, ez), std::max(foot.x, ex), std::max(foot.z, ez))) {
            const DrawnWall& o = walls_[static_cast<std::size_t>(i)];
            // Other edges are no walls, from either side: the far rim of a hole is the floor going on.
            if ((i | 1) == (wall | 1) || o.height < furniture_height_ || o.edge ||
                walls_[static_cast<std::size_t>(i ^ 1)].edge) {
                continue;
            }
            const float sx = o.bx - o.ax, sz = o.bz - o.az;
            const float den = dx * sz - dz * sx;
            if (std::fabs(den) < 1e-9f) {
                continue;
            }
            const float t = ((o.ax - foot.x) * sz - (o.az - foot.z) * sx) / den;
            const float u = ((o.ax - foot.x) * dz - (o.az - foot.z) * dx) / den;
            if (t <= 0.0f || t >= hit || u < 0.0f || u > 1.0f) {
                continue;
            }
            hit = t;
            any_wall = true;
            own_wall = owner_[static_cast<std::size_t>(i)] == room;
        }
        for (float t = kClear; t <= hit; t += step) {
            const int cx = static_cast<int>(std::floor((foot.x + dx * t - min_x_) / cell_));
            const int cz = static_cast<int>(std::floor((foot.z + dz * t - min_z_) / cell_));
            if (cell_room(cx, cz) == room) {
                return true;
            }
        }
        // A wall the map's file gives the room (its real walls, past a floor the collision cuts short), or straight
        // across a pit its far wall.
        if (any_wall && (own_wall || (turn == 0.0f && hit > kRim))) {
            return true;
        }
    }
    return false;
}

std::vector<int> DrawnMapGeometry::walls_near(float min_x, float min_z, float max_x, float max_z) const {
    std::vector<int> out;
    if (buckets_.empty()) {
        return out;
    }
    const int x0 = std::max(0, static_cast<int>(std::floor((min_x - min_x_) / kBucket)));
    const int x1 = std::min(bucket_cols_ - 1, static_cast<int>(std::floor((max_x - min_x_) / kBucket)));
    const int z0 = std::max(0, static_cast<int>(std::floor((min_z - min_z_) / kBucket)));
    const int z1 = std::min(bucket_rows_ - 1, static_cast<int>(std::floor((max_z - min_z_) / kBucket)));
    for (int bz = z0; bz <= z1; bz++) {
        for (int bx = x0; bx <= x1; bx++) {
            const std::vector<int>& b = buckets_[static_cast<std::size_t>(bz) * bucket_cols_ + bx];
            out.insert(out.end(), b.begin(), b.end());
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

namespace {
// A door's point may lie this deep in its wall (the events put it on the door's leaf).
constexpr float kDoorInWall = 0.5f;
}  // namespace

int DrawnMapGeometry::nearest_wall(float x, float z, float reach, float* along) const {
    return nearest_wall_of(room_at(x, z), x, z, reach, along);
}

int DrawnMapGeometry::nearest_wall_of(int room, float x, float z, float reach, float* along) const {
    int best = -1;
    float best_d = reach;
    for (const int i : walls_near(x - reach, z - reach, x + reach, z + reach)) {
        const DrawnWall& w = walls_[static_cast<std::size_t>(i)];
        if (w.height < furniture_height_ || w.edge) {
            continue;  // doors are in walls
        }
        const float len = length(w.bx - w.ax, w.bz - w.az);
        const DrawnMapPoint d = wall_dir(w);
        const float t = std::clamp((x - w.ax) * d.x + (z - w.az) * d.z, 0.0f, len);
        const float fx = w.ax + d.x * t, fz = w.az + d.z * t;
        // Only the side of a wall that the point's room has: not the back of the next room's wall. A door point
        // often lies on the wall's line itself or in the wall's thickness, where only the room tells the sides
        // apart.
        const float behind = room >= 0 ? kDoorInWall : 0.05f;
        if ((x - fx) * w.nx + (z - fz) * w.nz < -behind || (room >= 0 && wall_room(i, t) != room)) {
            continue;
        }
        const float dist = length(x - fx, z - fz);
        if (dist < best_d) {
            best_d = dist;
            best = i;
            if (along != nullptr) {
                *along = t;
            }
        }
    }
    return best;
}

int DrawnMapGeometry::wall_ahead(float x, float z, float heading, float reach, float* along) const {
    const float dx = std::sin(heading) * reach, dz = std::cos(heading) * reach;
    const int room = room_at(x, z);
    int best = -1;
    float best_t = 2.0f;
    for (const int i : walls_near(std::min(x, x + dx), std::min(z, z + dz), std::max(x, x + dx), std::max(z, z + dz))) {
        const DrawnWall& w = walls_[static_cast<std::size_t>(i)];
        // The side that looks back at him, of a wall (doors are in walls).
        if (w.nx * dx + w.nz * dz >= 0.0f || w.height < furniture_height_ || w.edge) {
            continue;
        }
        const float sx = w.bx - w.ax, sz = w.bz - w.az;
        const float den = dx * sz - dz * sx;
        if (std::fabs(den) < 1e-9f) {
            continue;
        }
        const float t = ((w.ax - x) * sz - (w.az - z) * sx) / den;
        const float u = ((w.ax - x) * dz - (w.az - z) * dx) / den;
        if (t < 0.0f || t > 1.0f || u < 0.0f || u > 1.0f || t >= best_t) {
            continue;
        }
        const float a = u * length(sx, sz);
        if (room >= 0 && wall_room(i, a) != room) {
            continue;
        }
        best_t = t;
        best = i;
        if (along != nullptr) {
            *along = a;
        }
    }
    return best;
}

bool DrawnMapGeometry::sight(float ax, float az, float bx, float bz, float min_height, int skip) const {
    for (const int i : walls_near(std::min(ax, bx), std::min(az, bz), std::max(ax, bx), std::max(az, bz))) {
        const DrawnWall& w = walls_[static_cast<std::size_t>(i)];
        if (i == skip || w.height < min_height || w.height < furniture_height_) {
            continue;
        }
        // A floor's broken edge hides nothing from its own floor (it does part the nested outlines of the collision
        // as walls do, the test with no height).
        const DrawnWall& rim = w.edge ? w : walls_[static_cast<std::size_t>(i ^ 1)];
        if (min_height > 0.0f && rim.edge && (ax - rim.ax) * rim.nx + (az - rim.az) * rim.nz > 0.0f) {
            continue;
        }
        if (cross_segments(ax, az, bx, bz, w.ax, w.az, w.bx, w.bz)) {
            return false;
        }
    }
    return true;
}

// ---- The sheet --------------------------------------------------------------------------------------------------

std::int32_t drawn_map_sample_key(float x, float z, float step) {
    const auto kx = static_cast<std::int32_t>(std::floor(x / step));
    const auto kz = static_cast<std::int32_t>(std::floor(z / step));
    return static_cast<std::int32_t>((static_cast<std::uint32_t>(kz) << 16) |
                                     (static_cast<std::uint32_t>(kx) & 0xFFFFu));
}

int drawn_map_wall_samples(const DrawnWall& wall, float step) {
    return std::max(1, static_cast<int>(std::ceil(length(wall.bx - wall.ax, wall.bz - wall.az) / step - 0.01f)));
}

DrawnMapPlace drawn_map_place(const DrawnMapRoom& room) {
    DrawnMapPlace p;
    const std::int32_t turn = room.turn & 4095;
    // Quarter turns exactly, so rooms placed square stay square.
    switch (turn) {
        case 0:
            p.c = 1.0f;
            p.s = 0.0f;
            break;
        case 1024:
            p.c = 0.0f;
            p.s = 1.0f;
            break;
        case 2048:
            p.c = -1.0f;
            p.s = 0.0f;
            break;
        case 3072:
            p.c = 0.0f;
            p.s = -1.0f;
            break;
        default: {
            const float a = static_cast<float>(turn) / kQ12 * 2.0f * kPi;
            p.c = std::cos(a);
            p.s = std::sin(a);
        }
    }
    p.tx = static_cast<float>(room.offset_x) / kQ12;
    p.tz = static_cast<float>(room.offset_z) / kQ12;
    return p;
}

DrawnMapSheet& drawn_map_sheet(std::vector<DrawnMapSheet>& sheets, std::string_view name) {
    for (DrawnMapSheet& s : sheets) {
        if (s.name == name) {
            return s;
        }
    }
    sheets.push_back({});
    sheets.back().name = std::string(name);
    return sheets.back();
}

float DrawnMapContext::reveal_radius() const {
    return plan != nullptr && plan->reveal_radius ? *plan->reveal_radius : rules->reveal_radius;
}

bool DrawnMapContext::in_hidden_room(float x, float z) const {
    if (plan == nullptr || plan->hidden_rooms.empty()) {
        return false;
    }
    const int room = geometry->room_at(x, z);
    for (const DrawnMapPoint& p : plan->hidden_rooms) {
        if (room >= 0 && geometry->room_at(p.x, p.z) == room) {
            return true;
        }
    }
    return false;
}

bool DrawnMapContext::hidden(float x, float z) const {
    if (plan == nullptr) {
        return false;
    }
    if (in_hidden_room(x, z)) {
        return true;
    }
    for (const std::vector<DrawnMapPoint>& area : plan->hidden_areas) {
        bool inside = false;
        for (std::size_t i = 0, j = area.size() - 1; i < area.size(); j = i++) {
            const DrawnMapPoint& a = area[i];
            const DrawnMapPoint& b = area[j];
            if ((a.z > z) != (b.z > z) && x < (b.x - a.x) * (z - a.z) / (b.z - a.z) + a.x) {
                inside = !inside;
            }
        }
        if (inside) {
            return true;
        }
    }
    return false;
}

const DrawnMapRoom* drawn_map_room(const DrawnMapSheet& sheet, const DrawnMapGeometry& geometry, int room) {
    if (room < 0) {
        return nullptr;
    }
    for (const DrawnMapRoom& r : sheet.rooms) {
        if (geometry.room_at(static_cast<float>(r.seed_x) / kQ12, static_cast<float>(r.seed_z) / kQ12) == room) {
            return &r;
        }
    }
    return nullptr;
}

int drawn_map_enter(DrawnMapSheet& sheet, const DrawnMapContext& ctx, float x, float z) {
    const int room = ctx.geometry->room_at(x, z);
    if (room < 0 || drawn_map_room(sheet, *ctx.geometry, room) != nullptr) {
        return room;
    }
    if (ctx.hidden(x, z)) {
        return -1;
    }
    const std::optional<DrawnMapRoom> fixed = fixed_room(ctx, room, {x, z});
    sheet.rooms.push_back(fixed ? *fixed : room_record({x, z}, 0.0f, {0.0f, 0.0f}));
    return room;
}

namespace {

// A room's line is seen in pieces of `step`.
int line_samples(const DrawnRoomLine& l, float step) {
    return std::max(1, static_cast<int>(std::ceil(length(l.b.x - l.a.x, l.b.z - l.a.z) / step - 0.01f)));
}
DrawnMapPoint line_point(const DrawnRoomLine& l, float f) {
    return {l.a.x + (l.b.x - l.a.x) * f, l.a.z + (l.b.z - l.a.z) * f};
}

// Where a door stands: on a wall of its room's outline, `along` metres from that line's start.
struct DoorSpot {
    int room = -1;
    int line = -1;
    float along = 0.0f;
    DrawnMapPoint at;
    DrawnMapPoint in;  // the unit normal into the room
};
// The door at point `p` (an event's point on the door's leaf, or a point kept just inside the room). `room`: the
// room it is a door of, when that is known.
std::optional<DoorSpot> door_spot(const DrawnMapGeometry& geo, const DrawnMapRules& rules, DrawnMapPoint p,
                                  std::optional<int> room = std::nullopt) {
    // The door on the outline of one room, and how far the point lies from it.
    const auto on_room = [&](int of, float* dist) -> std::optional<DoorSpot> {
        // The collision's wall there tells which way the door looks.
        float t = 0.0f;
        const int wall = geo.nearest_wall_of(of, p.x, p.z, rules.door_snap, &t);
        const std::vector<DrawnRoomLine>& lines = geo.room_lines(of);
        DoorSpot spot;
        spot.room = of;
        float best = rules.door_snap + 1.0f;
        for (int i = 0; i < static_cast<int>(lines.size()); i++) {
            const DrawnRoomLine& l = lines[static_cast<std::size_t>(i)];
            if (l.kind != DrawnRoomLineKind::Wall) {
                continue;
            }
            const float dx = l.b.x - l.a.x, dz = l.b.z - l.a.z;
            const float len = length(dx, dz);
            if (len < 1e-3f) {
                continue;
            }
            float along = ((p.x - l.a.x) * dx + (p.z - l.a.z) * dz) / len;
            // The whole door stands in the wall.
            const float half = std::min(rules.door_width, len) * 0.5f;
            along = std::clamp(along, half, len - half);
            const DrawnMapPoint q{l.a.x + dx / len * along, l.a.z + dz / len * along};
            float d = length(p.x - q.x, p.z - q.z);
            if (wall >= 0) {
                const DrawnWall& w = geo.walls()[static_cast<std::size_t>(wall)];
                if (w.nx * l.nx + w.nz * l.nz < 0.7f) {
                    d += 1.0f;  // by a corner: the wall that looks the way the collision's does
                }
            }
            if (d < best) {
                best = d;
                spot.line = i;
                spot.along = along;
                spot.at = q;
                spot.in = {l.nx, l.nz};
            }
        }
        if (spot.line < 0) {
            return std::nullopt;
        }
        *dist = best;
        return spot;
    };
    float dist = 0.0f;
    if (room) {
        return on_room(*room, &dist);
    }
    // An event's point lies on the door's leaf, in the wall: the raster there may answer with the strip of the
    // wall's own thickness. Of the rooms around the point the door is the one of the room whose floor is the
    // lowest (the top of a wall is a floor of the collision too), the nearest of those.
    float t = 0.0f;
    const int wall = geo.nearest_wall(p.x, p.z, rules.door_snap, &t);
    std::vector<int> rooms{wall >= 0 ? geo.wall_room(wall, t) : geo.room_at(p.x, p.z)};
    constexpr float kAround = 0.6f;
    for (int k = 0; k < 8; k++) {
        const float a = static_cast<float>(k) * kPi * 0.25f;
        rooms.push_back(geo.room_at(p.x + std::cos(a) * kAround, p.z + std::sin(a) * kAround));
    }
    // The room the collision's wall answers with stays, unless a room around lies a storey lower or is the only one
    // with ground of its own (the strip of a wall's top may be too thin to have been measured): then the nearest of
    // those. A room the first one drops to over a broken edge is its pit, not the room behind a door: but only
    // where that edge lies off the door. A door's leaf stands on the rim of its wall's top, and the room under that
    // rim is the door's room. A door by a pit stands back from the pit's rim, by the ledge it is reached over.
    constexpr float kOnRim = 0.25f;
    constexpr float kStorey = 1.0f;
    const auto pit_of = [&](int low, int high) {
        const float reach = rules.door_snap + 1.0f;
        bool pit = false;
        for (const int i : geo.walls_near(p.x - reach, p.z - reach, p.x + reach, p.z + reach)) {
            const DrawnWall& w = geo.walls()[static_cast<std::size_t>(i)];
            if (!w.edge) {
                continue;
            }
            const float len = length(w.bx - w.ax, w.bz - w.az);
            const int a = geo.wall_room(i, len * 0.5f), b = geo.wall_room(i ^ 1, len * 0.5f);
            if (!((a == low && b == high) || (a == high && b == low))) {
                continue;
            }
            const DrawnMapPoint d = wall_dir(w);
            const float t = std::clamp((p.x - w.ax) * d.x + (p.z - w.az) * d.z, 0.0f, len);
            if (length(p.x - (w.ax + d.x * t), p.z - (w.az + d.z * t)) <= kOnRim) {
                return false;
            }
            pit = true;
        }
        return pit;
    };
    std::optional<DoorSpot> first, best;
    float first_ground = 0.0f, best_dist = 0.0f;
    bool first_known = false;
    for (std::size_t i = 0; i < rooms.size(); i++) {
        if (rooms[i] < 0 || std::find(rooms.begin(), rooms.begin() + static_cast<std::ptrdiff_t>(i), rooms[i]) !=
                                rooms.begin() + static_cast<std::ptrdiff_t>(i)) {
            continue;
        }
        const std::optional<std::array<float, 2>> ground = geo.room_ground(rooms[i]);
        const float low = ground ? (*ground)[0] : 0.0f;
        const std::optional<DoorSpot> spot = on_room(rooms[i], &dist);
        if (i == 0) {
            first = spot;
            first_ground = low;
            first_known = ground.has_value();
            continue;
        }
        const bool lower = rooms[0] < 0 || !first || (ground && (!first_known || low < first_ground - kStorey));
        if (spot && lower && (!best || dist < best_dist) && !(rooms[0] >= 0 && first && pit_of(rooms[i], rooms[0]))) {
            best = spot;
            best_dist = dist;
        }
    }
    return best ? best : first;
}

}  // namespace

bool drawn_map_reveal(DrawnMapSheet& sheet, const DrawnMapContext& ctx, float x, float z) {
    const DrawnMapGeometry& geo = *ctx.geometry;
    const DrawnMapRules& rules = *ctx.rules;
    const int room = geo.room_at(x, z);
    if (room < 0 || ctx.hidden(x, z)) {
        return false;
    }
    // A room is taken in at a glance: all of it, whatever stands in the way. Only of a very long one he sees no
    // more than what lies within the radius.
    const DrawnMapBox box = geo.room_box(room);
    const bool whole = rules.whole_room > 0.0f && box.max_x - box.min_x <= rules.whole_room &&
                       box.max_z - box.min_z <= rules.whole_room;
    const float radius = ctx.reveal_radius();
    const DrawnMapBox near = whole ? DrawnMapBox{box.min_x - 1.0f, box.min_z - 1.0f, box.max_x + 1.0f, box.max_z + 1.0f}
                                   : DrawnMapBox{x - radius, z - radius, x + radius, z + radius};
    std::vector<std::int32_t> found;
    for (const DrawnRoomLine& l : geo.room_lines(room)) {
        const int n = line_samples(l, rules.sample_step);
        for (int k = 0; k < n; k++) {
            const DrawnMapPoint p = line_point(l, (static_cast<float>(k) + 0.5f) / static_cast<float>(n));
            if (!whole && length(p.x - x, p.z - z) > radius) {
                continue;
            }
            const std::int32_t key = drawn_map_sample_key(p.x, p.z, rules.sample_step);
            if (!seen(sheet, key) && !ctx.hidden(p.x, p.z)) {
                found.push_back(key);
            }
        }
    }
    for (const DrawnPillar& p : geo.pillars()) {
        const float dx = p.x - x, dz = p.z - z;
        const float d = length(dx, dz);
        if ((!whole && d > radius) || d <= p.radius || !near.contains(p.x, p.z)) {
            continue;
        }
        const float ex = p.x - dx / d * (p.radius + 0.05f), ez = p.z - dz / d * (p.radius + 0.05f);
        if (geo.room_at(ex, ez) == room) {
            found.push_back(drawn_map_sample_key(p.x, p.z, rules.sample_step));
        }
    }
    if (found.empty()) {
        return false;
    }
    std::vector<std::int32_t> merged;
    std::sort(found.begin(), found.end());
    std::set_union(sheet.seen.begin(), sheet.seen.end(), found.begin(), found.end(), std::back_inserter(merged));
    const bool grew = merged.size() != sheet.seen.size();
    sheet.seen = std::move(merged);
    return grew;
}

namespace {

// Sheet cells of `step` metres, packed.
std::int64_t sheet_cell(float x, float z, float step) {
    return (static_cast<std::int64_t>(std::floor(z / step)) << 32) ^
           static_cast<std::int64_t>(static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(x / step))));
}

// The box around a set of sheet cells (by their keys): a room whose cells all lie outside it meets none of them, so
// a search for a free place skips the cell by cell test there.
struct CellBox {
    std::int64_t x0 = INT64_MAX, z0 = INT64_MAX, x1 = INT64_MIN, z1 = INT64_MIN;
    void add(std::int64_t key) {
        const std::int64_t z = key >> 32;
        const std::int64_t x = static_cast<std::int32_t>(static_cast<std::uint32_t>(key & 0xFFFFFFFF));
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        z0 = std::min(z0, z);
        z1 = std::max(z1, z);
    }
    // The cells of the box [min, max] of points (metres), each cut into cells `step` wide, miss this box.
    bool misses(DrawnMapPoint min, DrawnMapPoint max, float step) const {
        return static_cast<std::int64_t>(std::floor(max.x / step)) < x0 ||
               static_cast<std::int64_t>(std::floor(min.x / step)) > x1 ||
               static_cast<std::int64_t>(std::floor(max.z / step)) < z0 ||
               static_cast<std::int64_t>(std::floor(min.z / step)) > z1;
    }
};

// The points in an order that spreads them over the room: a place that is not free is found out after a few tests.
// Whether a place is free does not depend on the order.
std::vector<DrawnMapPoint> spread(const std::vector<DrawnMapPoint>& points) {
    constexpr std::size_t kStride = 16;
    std::vector<DrawnMapPoint> out;
    out.reserve(points.size());
    for (std::size_t phase = 0; phase < kStride; phase++) {
        for (std::size_t i = phase; i < points.size(); i += kStride) {
            out.push_back(points[i]);
        }
    }
    return out;
}

// The box around points.
std::array<DrawnMapPoint, 2> point_box(const std::vector<DrawnMapPoint>& points) {
    std::array<DrawnMapPoint, 2> b{DrawnMapPoint{1e9f, 1e9f}, DrawnMapPoint{-1e9f, -1e9f}};
    for (const DrawnMapPoint& p : points) {
        b[0] = {std::min(b[0].x, p.x), std::min(b[0].z, p.z)};
        b[1] = {std::max(b[1].x, p.x), std::max(b[1].z, p.z)};
    }
    return b;
}

// A search for a free place stops after this many cell tests (a frame's worth): the room then stays where the search
// started. Far more than any map of the game needs.
constexpr std::size_t kSearchBudget = 4'000'000;

// How far room `room` (turned and moved as `place`, then by `shift`) must move off its door: (0, 0) when it lies
// clear of the rooms on the sheet as it is, else the first clear shift out along `out_dir` in rules.room_step steps,
// then the same steps aside, nearest first ((1, 0) without `search`). The room it came from (`parent`) may touch
// it; the others keep `margin` metres.
// The floors a room lies on, as far as they are known before Harry stands in it: those the map's file gives it, else
// those of its ground.
std::optional<std::array<int, 2>> room_floors(const DrawnMapContext& ctx, int room) {
    if (ctx.plan != nullptr) {
        for (const DrawnMapRoomFix& f : ctx.plan->rooms) {
            if (f.floors && ctx.geometry->room_at(f.at.x, f.at.z) == room) {
                return f.floors;
            }
        }
    }
    const std::optional<std::array<float, 2>> g = ctx.geometry->room_ground(room);
    if (!g) {
        return std::nullopt;
    }
    const float storey = ctx.rules->floor_height;
    return std::array<int, 2>{static_cast<int>(std::lround((*g)[0] / storey)),
                              static_cast<int>(std::lround((*g)[1] / storey))};
}

// Two rooms that share no floor never show on one sheet: they may lie over each other.
bool floors_apart(const DrawnMapContext& ctx, int a, int b) {
    const std::optional<std::array<int, 2>> fa = room_floors(ctx, a), fb = room_floors(ctx, b);
    return fa && fb && ((*fa)[1] < (*fb)[0] || (*fb)[1] < (*fa)[0]);
}

// A corridor by the rules: long, and much longer than wide.
bool is_corridor(const DrawnMapGeometry& geo, const DrawnMapRules& rules, int room) {
    if (rules.corridor_length <= 0.0f || room < 0) {
        return false;
    }
    const DrawnMapBox b = geo.room_box(room);
    const float w = b.max_x - b.min_x, h = b.max_z - b.min_z;
    const float longer = std::max(w, h), shorter = std::max(std::min(w, h), 0.01f);
    return longer >= rules.corridor_length && longer >= shorter * rules.corridor_aspect;
}

DrawnMapPoint clear_place(const DrawnMapSheet& sheet, const DrawnMapContext& ctx, int parent, int room,
                          const DrawnMapPlace& place, DrawnMapPoint flush, DrawnMapPoint out_dir, float margin_m,
                          bool search) {
    const DrawnMapGeometry& geo = *ctx.geometry;
    const DrawnMapRules& rules = *ctx.rules;
    const std::vector<std::vector<DrawnMapPoint>>& cells = geo.room_cells();
    if (room < 0 || static_cast<std::size_t>(room) >= cells.size() || cells[static_cast<std::size_t>(room)].empty()) {
        return {0.0f, 0.0f};
    }
    const float step = std::max(geo.cell(), 0.25f);
    const int margin = static_cast<int>(std::ceil(margin_m / step));
    // What the sheet holds: the parent's own cells, the other rooms' cells widened by the margin.
    std::unordered_set<std::int64_t> parent_cells, taken;
    std::vector<int> done;
    for (const DrawnMapRoom& placed : sheet.rooms) {
        const int id = geo.room_at(static_cast<float>(placed.seed_x) / kQ12, static_cast<float>(placed.seed_z) / kQ12);
        if (id < 0 || id == room || static_cast<std::size_t>(id) >= cells.size() ||
            std::find(done.begin(), done.end(), id) != done.end() || floors_apart(ctx, id, room)) {
            continue;
        }
        done.push_back(id);
        const DrawnMapPlace p = drawn_map_place(placed);
        for (const DrawnMapPoint& c : cells[static_cast<std::size_t>(id)]) {
            const DrawnMapPoint s = p.apply(c);
            if (id == parent) {
                parent_cells.insert(sheet_cell(s.x, s.z, step));
                continue;
            }
            for (int dz = -margin; dz <= margin; dz++) {
                for (int dx = -margin; dx <= margin; dx++) {
                    taken.insert(
                        sheet_cell(s.x + static_cast<float>(dx) * step, s.z + static_cast<float>(dz) * step, step));
                }
            }
        }
    }
    const std::vector<DrawnMapPoint>& mine = cells[static_cast<std::size_t>(room)];
    std::vector<DrawnMapPoint> turned;
    turned.reserve(mine.size());
    for (const DrawnMapPoint& c : mine) {
        turned.push_back(place.turn(c));
    }
    turned = spread(turned);
    std::array<DrawnMapPoint, 2> own = point_box(turned);
    own[0] = {own[0].x + flush.x, own[0].z + flush.z};
    own[1] = {own[1].x + flush.x, own[1].z + flush.z};
    CellBox held;
    for (const std::int64_t key : taken) {
        held.add(key);
    }
    for (const std::int64_t key : parent_cells) {
        held.add(key);
    }
    std::size_t tests = 0;
    // Rooms meeting at a door share a cell or two along the wall between them; more is an overlap. Without a margin
    // a room is only kept off the others' floors: one that touches them along a wall still fits.
    const std::size_t allowed = std::max<std::size_t>(4, mine.size() / 50);
    const auto clear = [&](DrawnMapPoint shift) {
        if (held.misses({own[0].x + shift.x, own[0].z + shift.z}, {own[1].x + shift.x, own[1].z + shift.z}, step)) {
            return true;
        }
        std::size_t parent_hits = 0, hits = 0;
        for (const DrawnMapPoint& c : turned) {
            tests++;
            const std::int64_t key = sheet_cell(c.x + flush.x + shift.x, c.z + flush.z + shift.z, step);
            if (taken.count(key) != 0 && (margin > 0 || ++hits > allowed)) {
                return false;
            }
            if (parent_cells.count(key) != 0 && ++parent_hits > allowed) {
                return false;
            }
        }
        return true;
    };
    if (clear({0.0f, 0.0f})) {
        return {0.0f, 0.0f};
    }
    if (!search) {
        return {1.0f, 0.0f};
    }
    const float len = length(out_dir.x, out_dir.z);
    const DrawnMapPoint out = len > 1e-6f ? DrawnMapPoint{out_dir.x / len, out_dir.z / len} : DrawnMapPoint{1, 0};
    const DrawnMapPoint aside{-out.z, out.x};
    constexpr int kOutSteps = 80;
    constexpr int kAsideSteps = 40;
    const float st = rules.room_step;
    for (int d = 1; d <= kOutSteps && tests < kSearchBudget; d++) {
        const DrawnMapPoint s{out.x * st * static_cast<float>(d), out.z * st * static_cast<float>(d)};
        if (clear(s)) {
            return s;
        }
    }
    for (int d = 0; d <= kOutSteps && tests < kSearchBudget; d++) {
        for (int a = 1; a <= kAsideSteps; a++) {
            for (const int sign : {1, -1}) {
                const float o = st * static_cast<float>(d), q = st * static_cast<float>(a * sign);
                const DrawnMapPoint s{out.x * o + aside.x * q, out.z * o + aside.z * q};
                if (clear(s)) {
                    return s;
                }
            }
        }
    }
    return {0.0f, 0.0f};  // nowhere clear within reach: it stays at its door
}

// The sheet cells of the placed rooms but `except` and the box around them.
struct Occupied {
    std::unordered_set<std::int64_t> cells;
    DrawnMapBox bounds{1e9f, 1e9f, -1e9f, -1e9f};
    float step = 0.25f;
    void add(DrawnMapPoint s) {
        cells.insert(sheet_cell(s.x, s.z, step));
        bounds.min_x = std::min(bounds.min_x, s.x);
        bounds.min_z = std::min(bounds.min_z, s.z);
        bounds.max_x = std::max(bounds.max_x, s.x);
        bounds.max_z = std::max(bounds.max_z, s.z);
    }
    bool holds(DrawnMapPoint s) const { return cells.count(sheet_cell(s.x, s.z, step)) != 0; }
};

// `except`: the room being placed; rooms that share no floor with it are left out.
Occupied occupied(const DrawnMapSheet& sheet, const DrawnMapContext& ctx,
                  const std::vector<std::vector<DrawnMapPoint>>& cells, int except) {
    const DrawnMapGeometry& geo = *ctx.geometry;
    Occupied o;
    o.step = std::max(geo.cell(), 0.25f);
    std::vector<int> done;
    for (const DrawnMapRoom& placed : sheet.rooms) {
        const int id = geo.room_at(static_cast<float>(placed.seed_x) / kQ12, static_cast<float>(placed.seed_z) / kQ12);
        if (id < 0 || id == except || static_cast<std::size_t>(id) >= cells.size() ||
            std::find(done.begin(), done.end(), id) != done.end() || floors_apart(ctx, id, except)) {
            continue;
        }
        done.push_back(id);
        const DrawnMapPlace p = drawn_map_place(placed);
        for (const DrawnMapPoint& c : cells[static_cast<std::size_t>(id)]) {
            o.add(p.apply(c));
        }
    }
    return o;
}

// Where a room that starts an island of its own goes: the nearest place to the door it was reached from where it
// keeps rules.island_gap from everything on the sheet, its door first level with that door. `turned`: its cells
// turned; returns the move after the turn.
DrawnMapPoint island_place(const Occupied& occ, const std::vector<DrawnMapPoint>& turned, DrawnMapPoint door_a,
                           DrawnMapPoint door_b, const DrawnMapRules& rules) {
    const DrawnMapPoint level{door_a.x - door_b.x, door_a.z - door_b.z};
    // A coarse grid a metre a cell, the sheet's cells widened by the gap.
    constexpr float kCoarse = 1.0f;
    const auto coarse = [](float v) { return static_cast<std::int32_t>(std::floor(v / kCoarse)); };
    const auto key = [](std::int32_t x, std::int32_t z) {
        return (static_cast<std::int64_t>(z) << 32) ^ static_cast<std::int64_t>(static_cast<std::uint32_t>(x));
    };
    std::unordered_set<std::int64_t> own;
    for (const std::int64_t c : occ.cells) {
        const std::int32_t cz = static_cast<std::int32_t>(c >> 32);
        const std::int32_t cx = static_cast<std::int32_t>(static_cast<std::uint32_t>(c & 0xFFFFFFFF));
        own.insert(key(coarse((static_cast<float>(cx) + 0.5f) * occ.step),
                       coarse((static_cast<float>(cz) + 0.5f) * occ.step)));
    }
    const int gap = static_cast<int>(std::ceil(rules.island_gap / kCoarse));
    std::unordered_set<std::int64_t> taken;
    for (const std::int64_t c : own) {
        const std::int32_t cz = static_cast<std::int32_t>(c >> 32);
        const std::int32_t cx = static_cast<std::int32_t>(static_cast<std::uint32_t>(c & 0xFFFFFFFF));
        for (int dz = -gap; dz <= gap; dz++) {
            for (int dx = -gap; dx <= gap; dx++) {
                taken.insert(key(cx + dx, cz + dz));
            }
        }
    }
    std::vector<DrawnMapPoint> mine;
    std::unordered_set<std::int64_t> seen;
    for (const DrawnMapPoint& c : turned) {
        const DrawnMapPoint p{c.x + level.x, c.z + level.z};
        if (seen.insert(key(coarse(p.x), coarse(p.z))).second) {
            mine.push_back(p);
        }
    }
    mine = spread(mine);
    const std::array<DrawnMapPoint, 2> span = point_box(mine);
    CellBox held;
    for (const std::int64_t c : taken) {
        held.add(c);
    }
    std::size_t tests = 0;
    const auto clear = [&](float dx, float dz) {
        if (held.misses({span[0].x + dx, span[0].z + dz}, {span[1].x + dx, span[1].z + dz}, kCoarse)) {
            return true;
        }
        for (const DrawnMapPoint& p : mine) {
            tests++;
            if (taken.count(key(coarse(p.x + dx), coarse(p.z + dz))) != 0) {
                return false;
            }
        }
        return true;
    };
    // Rings of growing size around the level place; on each the nearest point first.
    constexpr int kReach = 400;
    for (int ring = 0; ring <= kReach; ring++) {
        if (tests >= kSearchBudget && !mine.empty()) {
            // Past the budget: beside everything on the sheet, where nothing can be in the way.
            const float dx = static_cast<float>(held.x1 + 1) * kCoarse + 0.5f - span[0].x;
            return {level.x + dx, level.z};
        }
        std::vector<std::pair<int, int>> points;
        for (int i = -ring; i <= ring; i++) {
            points.emplace_back(i, -ring);
            points.emplace_back(i, ring);
            if (i != -ring && i != ring) {
                points.emplace_back(-ring, i);
                points.emplace_back(ring, i);
            }
        }
        std::sort(points.begin(), points.end(), [](const auto& a, const auto& b) {
            const int da = a.first * a.first + a.second * a.second, db = b.first * b.first + b.second * b.second;
            return da != db ? da < db : a < b;
        });
        for (const auto& [ix, iz] : points) {
            const float dx = static_cast<float>(ix) * kCoarse, dz = static_cast<float>(iz) * kCoarse;
            if (clear(dx, dz)) {
                return {level.x + dx, level.z + dz};
            }
        }
    }
    return level;
}

int next_island(const DrawnMapSheet& sheet) {
    int top = 0;
    for (const DrawnMapRoom& r : sheet.rooms) {
        top = std::max(top, static_cast<int>(r.island));
    }
    return top + 1;
}

}  // namespace

void drawn_map_pass(DrawnMapSheet& sheet, const DrawnMapContext& ctx, DrawnMapPoint from, DrawnMapPoint to,
                    DrawnMapCrossing crossing, std::optional<float> from_heading,
                    std::optional<DrawnMapPoint> to_door) {
    const DrawnMapGeometry& geo = *ctx.geometry;
    const DrawnMapRules& rules = *ctx.rules;
    const int ra = geo.room_at(from.x, from.z);
    const int rb = geo.room_at(to.x, to.z);
    const DrawnMapRoom* placed_a = drawn_map_room(sheet, geo, ra);
    if (rb >= 0 && ctx.hidden(to.x, to.z)) {
        return;
    }
    if (crossing == DrawnMapCrossing::Passage) {
        if (rb < 0 || drawn_map_room(sheet, geo, rb) != nullptr) {
            return;
        }
        if (const std::optional<DrawnMapRoom> fixed = fixed_room(ctx, rb, to)) {
            sheet.rooms.push_back(*fixed);
        } else if (placed_a == nullptr) {
            drawn_map_enter(sheet, ctx, to.x, to.z);
        } else {
            // The way goes on where he stood; a room already drawn there pushes the new one on along his way, a
            // dashed line from where he left.
            DrawnMapRoom r = continued_room(*placed_a, from, to);
            const DrawnMapPlace pa = drawn_map_place(*placed_a);
            const DrawnMapPoint flush{static_cast<float>(r.offset_x) / kQ12, static_cast<float>(r.offset_z) / kQ12};
            DrawnMapRoom bare = r;
            bare.offset_x = bare.offset_z = 0;
            const float h = from_heading.value_or(kPi * 0.5f);
            const DrawnMapPoint way = pa.turn({std::sin(h), std::cos(h)});
            const DrawnMapPoint shift =
                clear_place(sheet, ctx, ra, rb, drawn_map_place(bare), flush, way, rules.room_margin, true);
            if (shift.x != 0.0f || shift.z != 0.0f) {
                const DrawnMapPoint at = pa.apply(from);
                r.offset_x = q12(flush.x + shift.x);
                r.offset_z = q12(flush.z + shift.z);
                r.linked = true;
                r.link_ax = q12(at.x);
                r.link_az = q12(at.z);
                r.link_bx = q12(at.x + shift.x);
                r.link_bz = q12(at.z + shift.z);
            }
            sheet.rooms.push_back(r);
        }
        return;
    }
    if (crossing == DrawnMapCrossing::Foot) {
        // On foot into another room (or put there by a scene): it lies where it lies in the world, next to the one
        // he left.
        if (rb >= 0 && rb != ra && placed_a != nullptr && drawn_map_room(sheet, geo, rb) == nullptr) {
            if (const std::optional<DrawnMapRoom> fixed = fixed_room(ctx, rb, to)) {
                sheet.rooms.push_back(*fixed);
                return;
            }
            DrawnMapRoom r = *placed_a;
            r.seed_x = q12(to.x);
            r.seed_z = q12(to.z);
            r.linked = r.has_doors = false;
            sheet.rooms.push_back(r);
        }
        return;
    }
    float ta = 0.0f, tb = 0.0f;
    // The door he went out by is the wall he faced, else the nearest one.
    int wa = from_heading ? geo.wall_ahead(from.x, from.z, *from_heading, rules.door_snap, &ta) : -1;
    if (wa < 0) {
        wa = geo.nearest_wall(from.x, from.z, rules.door_snap, &ta);
    }
    int wb = geo.nearest_wall(to.x, to.z, rules.door_snap, &tb);
    if (to_door && rb >= 0) {
        float t = 0.0f;
        if (const int w = geo.nearest_wall_of(rb, to_door->x, to_door->z, rules.door_snap, &t); w >= 0) {
            wb = w;
            tb = t;
        }
    }
    // A door the events show by where he stood is the door he went through, whatever part of the wall he faced: the
    // two rooms meet at the doors' middles.
    const auto snap = [&](int& wall, float& along, int room) {
        if (wall < 0 || ctx.doors == nullptr) {
            return;
        }
        const DrawnMapPoint stood = wall_point(geo.walls()[static_cast<std::size_t>(wall)], along);
        float best = rules.door_snap;
        for (const DrawnMapPoint& p : *ctx.doors) {
            const float d = length(p.x - stood.x, p.z - stood.z);
            float t = 0.0f;
            if (d >= best) {
                continue;
            }
            // The door's own wall may be another piece of the room's wall (a door set back in a niche).
            if (const int w = geo.nearest_wall(p.x, p.z, rules.door_snap, &t); w >= 0 && geo.wall_room(w, t) == room) {
                best = d;
                wall = w;
                along = t;
            }
        }
    };
    snap(wa, ta, ra);
    snap(wb, tb, rb);
    const float reach = rules.door_width * 0.5f;
    // The doors stand on the rooms' outlines, which are straight: the rooms meet square.
    DrawnMapPoint qa{}, qb{}, na{}, nb{};
    if (wa >= 0) {
        const DrawnWall& w = geo.walls()[static_cast<std::size_t>(wa)];
        const DrawnMapPoint front = geo.wall_front(wa, ta);
        const std::optional<DoorSpot> spot = door_spot(geo, rules, front, ra);
        qa = spot ? spot->at : wall_point(w, ta);
        na = spot ? spot->in : DrawnMapPoint{w.nx, w.nz};
        keep_door(sheet, front, DrawnMapMark::Door, reach, 1);
    }
    if (wb >= 0) {
        const DrawnWall& w = geo.walls()[static_cast<std::size_t>(wb)];
        const DrawnMapPoint front = geo.wall_front(wb, tb);
        const std::optional<DoorSpot> spot = door_spot(geo, rules, front, rb);
        qb = spot ? spot->at : wall_point(w, tb);
        nb = spot ? spot->in : DrawnMapPoint{w.nx, w.nz};
        keep_door(sheet, front, DrawnMapMark::Door, reach, 2);
    }
    if (rb < 0 || drawn_map_room(sheet, geo, rb) != nullptr) {
        return;
    }
    if (const std::optional<DrawnMapRoom> fixed = fixed_room(ctx, rb, to)) {
        sheet.rooms.push_back(*fixed);
        return;
    }
    if (placed_a == nullptr) {
        drawn_map_enter(sheet, ctx, to.x, to.z);
        return;
    }
    const DrawnMapPlace pa = drawn_map_place(*placed_a);
    const bool linked = wa >= 0 && wb >= 0 &&
                        !(ctx.plan != nullptr && (near_any(ctx.plan->no_link, qa, rules.door_width) ||
                                                  near_any(ctx.plan->no_link, qb, rules.door_width)));
    if (!linked) {
        sheet.rooms.push_back(continued_room(*placed_a, from, to));
        return;
    }
    // The two doors meet: the new room's way out through its door points back against the old room's.
    // b's floor side must look the way out of a's door, so b's room lies behind a's wall.
    const DrawnMapPoint inward_a = pa.turn(na);
    float angle = std::atan2(-inward_a.z, -inward_a.x) - std::atan2(nb.z, nb.x);
    angle = std::remainder(angle, 2.0f * kPi);
    const float quarter = kPi * 0.5f;
    const float snapped = std::round(angle / quarter) * quarter;
    if (std::fabs(angle - snapped) <= rules.turn_snap * kPi / 180.0f) {
        angle = snapped;
    }
    DrawnMapRoom r = room_record(to, angle, {0.0f, 0.0f});
    const DrawnMapPlace pb = drawn_map_place(r);
    const DrawnMapPoint qa_sheet = pa.apply(qa);
    const DrawnMapPoint qb_turned = pb.turn(qb);
    const DrawnMapPoint flush{qa_sheet.x - qb_turned.x, qa_sheet.z - qb_turned.z};
    r.island = placed_a->island;
    r.has_doors = true;
    const DrawnMapPoint fa = geo.wall_front(wa, ta), fb = geo.wall_front(wb, tb);
    r.door_ax = q12(fa.x);
    r.door_az = q12(fa.z);
    r.door_bx = q12(fb.x);
    r.door_bz = q12(fb.z);
    // The room goes on from the door, bar to bar. Rooms far apart in the world (Nowhere) may meet door to door over a
    // room already drawn: only such a room is not forced in, it starts an island of its own in the nearest free space
    // by its door, and its door is paired with the other by a dashed line.
    // A corridor behind a corridor's door is set apart too: chained end to end they would run off the sheet.
    const DrawnMapPoint out_dir{-inward_a.x, -inward_a.z};
    const bool chain = is_corridor(geo, rules, ra) && is_corridor(geo, rules, rb);
    if (const DrawnMapPoint shift = clear_place(sheet, ctx, ra, rb, pb, flush, out_dir, 0.0f, false);
        !chain && shift.x == 0.0f && shift.z == 0.0f) {
        r.offset_x = q12(flush.x);
        r.offset_z = q12(flush.z);
        sheet.rooms.push_back(r);
        return;
    }
    const std::vector<std::vector<DrawnMapPoint>>& cells = geo.room_cells();
    Occupied occ = occupied(sheet, ctx, cells, rb);
    std::vector<DrawnMapPoint> turned;
    if (static_cast<std::size_t>(rb) < cells.size()) {
        for (const DrawnMapPoint& c : cells[static_cast<std::size_t>(rb)]) {
            turned.push_back(pb.turn(c));
        }
    }
    const DrawnMapPoint t = island_place(occ, turned, qa_sheet, qb_turned, rules);
    for (const DrawnMapPoint& c : turned) {
        occ.add({c.x + t.x, c.z + t.z});
    }
    const DrawnMapPoint qb_sheet{qb_turned.x + t.x, qb_turned.z + t.z};
    r.offset_x = q12(t.x);
    r.offset_z = q12(t.z);
    r.island = next_island(sheet);
    r.linked = true;
    r.link_ax = q12(qa_sheet.x);
    r.link_az = q12(qa_sheet.z);
    r.link_bx = q12(qb_sheet.x);
    r.link_bz = q12(qb_sheet.z);
    sheet.rooms.push_back(r);
}

void drawn_map_mark(DrawnMapSheet& sheet, const DrawnMapContext& ctx, DrawnMapPoint at, DrawnMapMark mark,
                    std::optional<DrawnMapPoint> from) {
    float t = 0.0f;
    int w = -1;
    if (const int room = from ? ctx.geometry->room_at(from->x, from->z) : -1; room >= 0) {
        w = ctx.geometry->nearest_wall_of(room, at.x, at.z, ctx.rules->door_snap, &t);
    }
    if (w < 0) {
        w = ctx.geometry->nearest_wall(at.x, at.z, ctx.rules->door_snap, &t);
    }
    const DrawnMapPoint p = w >= 0 ? ctx.geometry->wall_front(w, t) : at;
    keep_door(sheet, p, mark, ctx.rules->door_width * 0.5f);
}

int drawn_map_climb(DrawnMapSheet& sheet, const DrawnMapContext& ctx, DrawnMapPoint at, float y, int level,
                    bool walked) {
    const DrawnMapGeometry& geo = *ctx.geometry;
    const int room = geo.room_at(at.x, at.z);
    auto* r = const_cast<DrawnMapRoom*>(drawn_map_room(sheet, geo, room));
    if (r == nullptr) {
        return level;
    }
    const float storey = ctx.rules->floor_height;
    std::optional<std::array<int, 2>> fix;
    if (ctx.plan != nullptr) {
        for (const DrawnMapRoomFix& f : ctx.plan->rooms) {
            if (f.floors && geo.room_at(f.at.x, f.at.z) == room) {
                fix = f.floors;
            }
        }
    }
    const bool first = !r->has_height;
    int now = 0;
    if (fix) {
        // The map's file says where the room lies. A room on several floors (a lift, stairs) is first on the floor
        // he came from; its height is that of its lowest floor, so a storey up or down from there is the next floor.
        if (first) {
            const int start = std::clamp(level, (*fix)[0], (*fix)[1]);
            r->has_height = true;
            r->height = q12(y - static_cast<float>(start - (*fix)[0]) * storey);
        }
        r->floor = (*fix)[0];
        r->floor_top = (*fix)[1];
        now = std::clamp((*fix)[0] + static_cast<int>(std::lround((y - static_cast<float>(r->height) / kQ12) / storey)),
                         (*fix)[0], (*fix)[1]);
        // A room on several floors whose ground is level (a lift: the collision has it once, at one height) is on
        // the floor he came in from, every time he comes.
        const std::optional<std::array<float, 2>> ground = geo.room_ground(room);
        if ((*fix)[1] > (*fix)[0] && ground && (*ground)[1] - (*ground)[0] < storey * 0.5f) {
            now = std::clamp(level, (*fix)[0], (*fix)[1]);
        }
    } else {
        // The floor is the height of the ground itself, a storey a floor, whatever way he came.
        now = std::clamp(static_cast<int>(std::lround(y / storey)), -sh::game::kDrawnMapFloorLimit,
                         sh::game::kDrawnMapFloorLimit);
        if (first) {
            r->has_height = true;
            r->height = q12(static_cast<float>(now) * storey);
            r->floor = r->floor_top = now;
        }
        r->floor = std::min<std::int32_t>(r->floor, now);
        r->floor_top = std::max<std::int32_t>(r->floor_top, now);
    }
    // Stairs are where he walked from one floor to another, not where a door or a scene put him.
    if (now != level && walked && !first) {
        const int lower = std::min(now, level);
        const bool known = std::any_of(sheet.stairs.begin(), sheet.stairs.end(), [&](const DrawnMapStairs& st) {
            return st.floor == lower && length(static_cast<float>(st.x) / kQ12 - at.x,
                                               static_cast<float>(st.z) / kQ12 - at.z) <= ctx.rules->door_width * 2.0f;
        });
        if (!known) {
            sheet.stairs.push_back({q12(at.x), q12(at.z), lower});
        }
    }
    return now;
}

std::string drawn_map_floor_name(const DrawnMapStyle& style, int floor) {
    std::string name = floor >= 0 ? style.floor_above : style.floor_below;
    const std::int64_t f = floor;  // -INT_MIN overflows an int
    const std::string n = std::to_string(f >= 0 ? f + 1 : -f);
    if (const std::size_t at = name.find("{n}"); at != std::string::npos) {
        name.replace(at, 3, n);
    }
    return name;
}

std::pair<int, int> drawn_map_floors(const DrawnMapSheet& sheet) {
    if (sheet.rooms.empty()) {
        return {0, 0};
    }
    int lo = sheet.rooms[0].floor, hi = sheet.rooms[0].floor_top;
    for (const DrawnMapRoom& r : sheet.rooms) {
        lo = std::min(lo, r.floor);
        hi = std::max(hi, r.floor_top);
    }
    return {lo, hi};
}

std::vector<DrawnMapPoint> drawn_map_event_doors(const std::vector<DrawnMapPoint>& events, const DrawnMapPlan* plan,
                                                 const DrawnMapRules& rules) {
    std::vector<DrawnMapPoint> out;
    for (const DrawnMapPoint& p : events) {
        if ((plan != nullptr && near_any(plan->hide_doors, p, rules.door_width * 0.5f)) ||
            near_any(out, p, rules.door_width * 0.5f)) {
            continue;
        }
        out.push_back(p);
    }
    return out;
}

DrawnMapPoint drawn_map_door_of(const std::vector<DrawnMapPoint>& doors, DrawnMapPoint at, const DrawnMapRules& rules) {
    DrawnMapPoint best = at;
    float reach = rules.door_snap;
    for (const DrawnMapPoint& d : doors) {
        if (const float l = length(d.x - at.x, d.z - at.z); l <= reach) {
            reach = l;
            best = d;
        }
    }
    return best;
}

// ---- The drawing ------------------------------------------------------------------------------------------------

namespace {

struct Gap {
    float from = 0.0f, to = 0.0f;
};

struct DoorAt {
    int room = -1;
    int line = -1;  // of the room's lines
    float along = 0.0f;
    DrawnMapPoint at, in;
    DrawnMapMark mark = DrawnMapMark::Door;
    bool went_out = false, went_in = false;
};

int mark_rank(DrawnMapMark m) { return m == DrawnMapMark::Door ? 0 : 1; }

// An edge's floor this close to the heights of a room's ground is that room's floor.
constexpr float kEdgeFloorSlack = 0.5f;

}  // namespace

DrawnMapDrawing drawn_map_drawing(const DrawnMapSheet& sheet, const DrawnMapContext& ctx,
                                  const std::vector<DrawnMapPoint>& event_doors, std::optional<DrawnMapPose> harry,
                                  std::optional<int> floor) {
    const DrawnMapGeometry& geo = *ctx.geometry;
    const DrawnMapRules& rules = *ctx.rules;
    const DrawnMapPlan* plan = ctx.plan;
    DrawnMapDrawing out;
    const auto on_floor = [&](const DrawnMapRoom& r) { return !floor || (*floor >= r.floor && *floor <= r.floor_top); };

    // The rooms' places by room number, worked out once.
    std::vector<std::optional<DrawnMapPlace>> places;
    const auto place_of_room = [&](int room) -> std::optional<DrawnMapPlace> {
        if (room < 0) {
            return std::nullopt;
        }
        if (static_cast<std::size_t>(room) >= places.size()) {
            places.resize(static_cast<std::size_t>(room) + 1);
        }
        std::optional<DrawnMapPlace>& p = places[static_cast<std::size_t>(room)];
        if (!p) {
            const DrawnMapRoom* r = drawn_map_room(sheet, geo, room);
            bool hidden = false;
            if (plan != nullptr) {
                for (const DrawnMapPoint& h : plan->hidden_rooms) {
                    hidden = hidden || geo.room_at(h.x, h.z) == room;
                }
            }
            // An unplaced room (or one on another floor) is remembered as a place with a NaN, so it is looked up
            // once.
            p = r != nullptr && on_floor(*r) && !hidden ? drawn_map_place(*r)
                                                        : DrawnMapPlace{std::nanf(""), 0.0f, 0.0f, 0.0f};
        }
        if (std::isnan(p->c)) {
            return std::nullopt;
        }
        return p;
    };
    const bool areas = plan != nullptr && !plan->hidden_areas.empty();
    // The piece of a room's line a point `along` it is seen with.
    const auto piece_seen = [&](const DrawnRoomLine& l, float along) {
        const int n = line_samples(l, rules.sample_step);
        const float len = length(l.b.x - l.a.x, l.b.z - l.a.z);
        // A line of no length (a degenerate outline) is one piece: the division would give NaN.
        const float f = len > 1e-6f ? along / (len / static_cast<float>(n)) : 0.0f;
        const int k = static_cast<int>(std::clamp(f, 0.0f, static_cast<float>(n - 1)));
        const DrawnMapPoint p = line_point(l, (static_cast<float>(k) + 0.5f) / static_cast<float>(n));
        return seen(sheet, drawn_map_sample_key(p.x, p.z, rules.sample_step)) && !(areas && ctx.hidden(p.x, p.z));
    };

    // The doors: kept by the sheet, shown by the events, added by the map's file; one per door opening.
    std::vector<DoorAt> doors;
    const float half = rules.door_width * 0.5f;
    const auto add_door = [&](DrawnMapPoint p, DrawnMapMark mark, bool needs_seen, bool went_out = false,
                              bool went_in = false, std::optional<int> of_room = std::nullopt) {
        if (plan != nullptr && near_any(plan->hide_doors, p, rules.door_width)) {
            return;
        }
        if (plan != nullptr) {
            for (const DrawnMapMarkFix& m : plan->marks) {
                if (length(m.at.x - p.x, m.at.z - p.z) <= rules.door_width) {
                    mark = m.mark;
                }
            }
        }
        const std::optional<DoorSpot> spot = door_spot(geo, rules, p, of_room);
        if (!spot || !place_of_room(spot->room)) {
            return;
        }
        if (needs_seen && !piece_seen(geo.room_lines(spot->room)[static_cast<std::size_t>(spot->line)], spot->along)) {
            return;
        }
        for (DoorAt& d : doors) {
            // Two doors of a room closer than a door is wide are one door, where the first was found.
            if (d.room == spot->room && length(d.at.x - spot->at.x, d.at.z - spot->at.z) < rules.door_width) {
                d.went_out = d.went_out || went_out;
                d.went_in = d.went_in || went_in;
                if (mark_rank(mark) > mark_rank(d.mark)) {
                    d.mark = mark;
                }
                if (d.went_out || d.went_in) {
                    d.mark = DrawnMapMark::Door;  // he went through it: it is open
                }
                return;
            }
        }
        doors.push_back({spot->room, spot->line, spot->along, spot->at, spot->in,
                         went_out || went_in ? DrawnMapMark::Door : mark, went_out, went_in});
    };
    // The events' doors first: they say where a door stands, Harry's own tell only where he went through it.
    for (const DrawnMapPoint& p : event_doors) {
        add_door(p, DrawnMapMark::Door, true);
    }
    for (const sh::game::DrawnMapDoor& d : sheet.doors) {
        add_door({static_cast<float>(d.x) / kQ12, static_cast<float>(d.z) / kQ12}, d.mark, false, d.went_out,
                 d.went_in);
    }
    if (plan != nullptr) {
        for (const DrawnMapPoint& p : plan->doors) {
            add_door(p, DrawnMapMark::Door, true);
        }
        for (const DrawnMapDataWall& w : plan->walls) {
            for (const DrawnMapPoint& p : w.doors) {
                add_door(p, DrawnMapMark::Door, true, false, false, geo.room_at(w.at.x, w.at.z));
            }
        }
    }

    const auto emit = [&](DrawnMapPoint a, DrawnMapPoint b, DrawnStroke kind, std::uint32_t seed) {
        out.lines.push_back({a, b, kind, seed});
    };

    // The rooms, each once: its lines where they are seen, less the door openings.
    std::vector<int> drawn;
    for (const DrawnMapRoom& record : sheet.rooms) {
        const int room =
            geo.room_at(static_cast<float>(record.seed_x) / kQ12, static_cast<float>(record.seed_z) / kQ12);
        if (room < 0 || std::find(drawn.begin(), drawn.end(), room) != drawn.end()) {
            continue;
        }
        drawn.push_back(room);
        const std::optional<DrawnMapPlace> place = place_of_room(room);
        if (!place) {
            continue;
        }
        const std::vector<DrawnRoomLine>& lines = geo.room_lines(room);
        for (int li = 0; li < static_cast<int>(lines.size()); li++) {
            const DrawnRoomLine& l = lines[static_cast<std::size_t>(li)];
            const float len = length(l.b.x - l.a.x, l.b.z - l.a.z);
            const int n = line_samples(l, rules.sample_step);
            const float piece = len / static_cast<float>(n);
            std::vector<Gap> gaps;
            for (const DoorAt& d : doors) {
                if (d.room == room && d.line == li) {
                    gaps.push_back({d.along - half, d.along + half});
                }
            }
            const DrawnStroke kind = l.kind == DrawnRoomLineKind::Wall     ? DrawnStroke::Wall
                                     : l.kind == DrawnRoomLineKind::Inside ? DrawnStroke::Furniture
                                                                           : DrawnStroke::Edge;
            int k = 0;
            while (k < n) {
                if (!piece_seen(l, (static_cast<float>(k) + 0.5f) * piece)) {
                    k++;
                    continue;
                }
                int end = k + 1;
                while (end < n && piece_seen(l, (static_cast<float>(end) + 0.5f) * piece)) {
                    end++;
                }
                // The run [k, end) less the door openings on it.
                std::vector<Gap> parts{{static_cast<float>(k) * piece, static_cast<float>(end) * piece}};
                for (const Gap& g : gaps) {
                    std::vector<Gap> next;
                    for (const Gap& part : parts) {
                        if (g.to <= part.from || g.from >= part.to) {
                            next.push_back(part);
                            continue;
                        }
                        if (g.from > part.from) next.push_back({part.from, g.from});
                        if (g.to < part.to) next.push_back({g.to, part.to});
                    }
                    parts = std::move(next);
                }
                for (const Gap& part : parts) {
                    if (part.to - part.from < 0.05f) {
                        continue;
                    }
                    emit(place->apply(line_point(l, part.from / len)), place->apply(line_point(l, part.to / len)), kind,
                         mix(static_cast<std::uint32_t>(room) * 7919u + static_cast<std::uint32_t>(li) * 131u +
                             static_cast<std::uint32_t>(k)));
                }
                k = end;
            }
        }
    }

    for (const DoorAt& d : doors) {
        const std::optional<DrawnMapPlace> place = place_of_room(d.room);
        const DrawnRoomLine& l = geo.room_lines(d.room)[static_cast<std::size_t>(d.line)];
        const float len = length(l.b.x - l.a.x, l.b.z - l.a.z);
        const DrawnMapPoint dir{(l.b.x - l.a.x) / len, (l.b.z - l.a.z) / len};
        const std::uint32_t seed =
            mix(static_cast<std::uint32_t>(q12(d.at.x)) * 104729u + static_cast<std::uint32_t>(q12(d.at.z)));
        const auto at = [&](float along, float across) {
            return place->apply({d.at.x + dir.x * along + d.in.x * across, d.at.z + dir.z * along + d.in.z * across});
        };
        if (d.mark == DrawnMapMark::Jammed) {
            emit(at(-half * 0.8f, -0.45f), at(half * 0.8f, 0.45f), DrawnStroke::Jammed, seed + 2);
            emit(at(-half * 0.8f, 0.45f), at(half * 0.8f, -0.45f), DrawnStroke::Jammed, seed + 3);
        }
        // The opening: a hatched bar across the gap in the wall; the way Harry went through it. Where two rooms meet
        // at their doors it is one door: one bar, one arrow.
        const DrawnMapPoint a = at(-half, 0.0f), b = at(half, 0.0f);
        const DrawnMapPoint mid{(a.x + b.x) * 0.5f, (a.z + b.z) * 0.5f};
        const bool went = d.went_out || d.went_in;
        bool met = false;
        for (DrawnMapDoorBar& o : out.doors) {
            if (length((o.a.x + o.b.x) * 0.5f - mid.x, (o.a.z + o.b.z) * 0.5f - mid.z) < rules.door_width) {
                o.locked = (o.locked || d.mark == DrawnMapMark::Locked) && !went && !o.went_out && !o.went_in;
                o.went_out = o.went_out || went;
                met = true;
                break;
            }
        }
        if (met) {
            continue;
        }
        out.doors.push_back({a, b, seed, place->turn({-d.in.x, -d.in.z}), d.went_out, d.went_in});
        out.doors.back().locked = d.mark == DrawnMapMark::Locked;
    }

    // The flights of stairs of the rooms drawn on this floor.
    for (const DrawnFlight& f : geo.flights()) {
        if (const std::optional<DrawnMapPlace> place = place_of_room(f.room)) {
            const DrawnMapPoint mid{(f.low.x + f.high.x) * 0.5f, (f.low.z + f.high.z) * 0.5f};
            if (areas && ctx.hidden(mid.x, mid.z)) {
                continue;
            }
            // The end an open way of the room is nearest to is where the flight leads.
            bool down = false;
            float nearest = 1e9f;
            if (ctx.ways != nullptr) {
                for (const DrawnMapPoint& p : *ctx.ways) {
                    if (geo.room_at(p.x, p.z) != f.room) {
                        continue;
                    }
                    const float lo = length(p.x - f.low.x, p.z - f.low.z);
                    const float hi = length(p.x - f.high.x, p.z - f.high.z);
                    if (std::min(lo, hi) < nearest) {
                        nearest = std::min(lo, hi);
                        down = lo < hi;
                    }
                }
            }
            out.flights.push_back({place->apply(f.low), place->apply(f.high), f.width, down,
                                   mix(static_cast<std::uint32_t>(f.room) * 15485863u + 77u)});
        }
    }

    // Doors paired across the sheet: a dashed curve from one to the other. The map's file pairs its doors, and the
    // rooms set apart as islands of their own pair theirs.
    // A door point's place on the sheet and the way into its room.
    const auto door_on_sheet = [&](DrawnMapPoint p, DrawnMapPoint* at, DrawnMapPoint* in) {
        const std::optional<DoorSpot> spot = door_spot(geo, rules, p);
        const std::optional<DrawnMapPlace> place = spot ? place_of_room(spot->room) : std::nullopt;
        if (!place) {
            return false;
        }
        *at = place->apply(spot->at);
        *in = place->turn(spot->in);
        return true;
    };
    // The way from door to door goes round the rooms drawn on this floor: the shortest way over a raster of half a
    // metre that keeps off their walls and doors, pulled straight where nothing stands in it, its corners rounded.
    // It leaves both doors straight out of their rooms.
    constexpr float kRouteCell = 0.5f;
    constexpr float kRouteMargin = 6.0f;
    constexpr float kOutOfDoor = 1.25f;
    struct RouteGrid {
        float min_x = 0.0f, min_z = 0.0f;
        int cols = 0, rows = 0;
        std::vector<std::uint8_t> cells;  // 2: a wall, 1: beside one
    };
    std::optional<RouteGrid> route_grid;
    const auto build_grid = [&]() {
        RouteGrid g;
        float max_x = -1e9f, max_z = -1e9f;
        g.min_x = g.min_z = 1e9f;
        const auto grow = [&](DrawnMapPoint p) {
            g.min_x = std::min(g.min_x, p.x);
            g.min_z = std::min(g.min_z, p.z);
            max_x = std::max(max_x, p.x);
            max_z = std::max(max_z, p.z);
        };
        for (const DrawnMapLine& l : out.lines) {
            grow(l.a);
            grow(l.b);
        }
        g.min_x -= kRouteMargin;
        g.min_z -= kRouteMargin;
        g.cols = std::clamp(static_cast<int>((max_x + kRouteMargin - g.min_x) / kRouteCell) + 1, 1, 2000);
        g.rows = std::clamp(static_cast<int>((max_z + kRouteMargin - g.min_z) / kRouteCell) + 1, 1, 2000);
        g.cells.assign(static_cast<std::size_t>(g.cols) * g.rows, 0);
        const auto block = [&](DrawnMapPoint a, DrawnMapPoint b) {
            const float len = length(b.x - a.x, b.z - a.z);
            for (float t = 0.0f; t <= len; t += kRouteCell * 0.4f) {
                const float f = len > 0.0f ? t / len : 0.0f;
                const int cx = static_cast<int>((a.x + (b.x - a.x) * f - g.min_x) / kRouteCell);
                const int cz = static_cast<int>((a.z + (b.z - a.z) * f - g.min_z) / kRouteCell);
                for (int dz = -1; dz <= 1; dz++) {
                    for (int dx = -1; dx <= 1; dx++) {
                        if (cx + dx < 0 || cz + dz < 0 || cx + dx >= g.cols || cz + dz >= g.rows) {
                            continue;
                        }
                        std::uint8_t& c = g.cells[static_cast<std::size_t>(cz + dz) * g.cols + cx + dx];
                        c = std::max<std::uint8_t>(c, dx == 0 && dz == 0 ? 2 : 1);
                    }
                }
            }
        };
        for (const DrawnMapLine& l : out.lines) {
            if (l.kind == DrawnStroke::Wall || l.kind == DrawnStroke::Edge) {
                block(l.a, l.b);
            }
        }
        for (const DrawnMapDoorBar& d : out.doors) {
            block(d.a, d.b);
        }
        return g;
    };
    const auto route = [&](DrawnMapPoint sa, DrawnMapPoint ia, DrawnMapPoint sb, DrawnMapPoint ib) {
        if (!route_grid) {
            route_grid = build_grid();
        }
        const RouteGrid& g = *route_grid;
        const DrawnMapPoint a{sa.x - ia.x * kOutOfDoor, sa.z - ia.z * kOutOfDoor};
        const DrawnMapPoint b{sb.x - ib.x * kOutOfDoor, sb.z - ib.z * kOutOfDoor};
        const auto cell_of = [&](DrawnMapPoint p) {
            const int cx = std::clamp(static_cast<int>((p.x - g.min_x) / kRouteCell), 0, g.cols - 1);
            const int cz = std::clamp(static_cast<int>((p.z - g.min_z) / kRouteCell), 0, g.rows - 1);
            return cz * g.cols + cx;
        };
        const auto centre = [&](int c) {
            return DrawnMapPoint{g.min_x + (static_cast<float>(c % g.cols) + 0.5f) * kRouteCell,
                                 g.min_z + (static_cast<float>(c / g.cols) + 0.5f) * kRouteCell};
        };
        const int from = cell_of(a), to = cell_of(b);
        // Just out of a door its own wall is beside the way: those cells are free.
        const auto wall = [&](int c) { return g.cells[static_cast<std::size_t>(c)] == 2 && c != from && c != to; };
        std::vector<float> cost(g.cells.size(), 1e30f);
        std::vector<int> came(g.cells.size(), -1);
        using Node = std::pair<float, int>;
        std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
        const DrawnMapPoint goal = centre(to);
        cost[static_cast<std::size_t>(from)] = 0.0f;
        open.push({0.0f, from});
        bool found = false;
        while (!open.empty()) {
            const auto [estimate, c] = open.top();
            open.pop();
            if (c == to) {
                found = true;
                break;
            }
            const DrawnMapPoint here = centre(c);
            if (estimate > cost[static_cast<std::size_t>(c)] + length(goal.x - here.x, goal.z - here.z) + 1e-3f) {
                continue;
            }
            const int cx = c % g.cols, cz = c / g.cols;
            for (int dz = -1; dz <= 1; dz++) {
                for (int dx = -1; dx <= 1; dx++) {
                    const int nx = cx + dx, nz = cz + dz;
                    if ((dx == 0 && dz == 0) || nx < 0 || nz < 0 || nx >= g.cols || nz >= g.rows) {
                        continue;
                    }
                    const int n = nz * g.cols + nx;
                    // No way between two walls that touch at a corner.
                    if (wall(n) || (dx != 0 && dz != 0 && (wall(cz * g.cols + nx) || wall(nz * g.cols + cx)))) {
                        continue;
                    }
                    const float step = (dx != 0 && dz != 0 ? 1.4142f : 1.0f) * kRouteCell *
                                       (g.cells[static_cast<std::size_t>(n)] != 0 ? 4.0f : 1.0f);
                    const float next = cost[static_cast<std::size_t>(c)] + step;
                    if (next < cost[static_cast<std::size_t>(n)]) {
                        cost[static_cast<std::size_t>(n)] = next;
                        came[static_cast<std::size_t>(n)] = c;
                        const DrawnMapPoint p = centre(n);
                        open.push({next + length(goal.x - p.x, goal.z - p.z), n});
                    }
                }
            }
        }
        std::vector<DrawnMapPoint> way{sa, a};
        if (found) {
            std::vector<DrawnMapPoint> cells;
            for (int c = came[static_cast<std::size_t>(to)]; c >= 0 && c != from;
                 c = came[static_cast<std::size_t>(c)]) {
                cells.push_back(centre(c));
            }
            std::reverse(cells.begin(), cells.end());
            cells.push_back(b);
            // Pulled straight: from each point on to the farthest one it sees clear of the walls.
            const auto clear = [&](DrawnMapPoint p, DrawnMapPoint q) {
                const float len = length(q.x - p.x, q.z - p.z);
                for (float t = 0.0f; t <= len; t += kRouteCell * 0.4f) {
                    const float f = len > 0.0f ? t / len : 0.0f;
                    const int c = cell_of({p.x + (q.x - p.x) * f, p.z + (q.z - p.z) * f});
                    if (g.cells[static_cast<std::size_t>(c)] != 0 && c != from && c != to) {
                        return false;
                    }
                }
                return true;
            };
            std::size_t at = 0;
            DrawnMapPoint last = a;
            while (at < cells.size()) {
                std::size_t far = at;
                for (std::size_t k = cells.size(); k-- > at + 1;) {
                    if (clear(last, cells[k])) {
                        far = k;
                        break;
                    }
                }
                last = cells[far];
                way.push_back(last);
                at = far + 1;
            }
        } else {
            way.push_back(b);
        }
        way.push_back(sb);
        // The corners rounded: each cut twice over, the ends kept.
        for (int pass = 0; pass < 3; pass++) {
            std::vector<DrawnMapPoint> smooth{way.front()};
            for (std::size_t i = 0; i + 1 < way.size(); i++) {
                const DrawnMapPoint p = way[i], q = way[i + 1];
                if (i > 0) {
                    smooth.push_back({p.x * 0.75f + q.x * 0.25f, p.z * 0.75f + q.z * 0.25f});
                }
                if (i + 2 < way.size()) {
                    smooth.push_back({p.x * 0.25f + q.x * 0.75f, p.z * 0.25f + q.z * 0.75f});
                }
            }
            smooth.push_back(way.back());
            way = std::move(smooth);
        }
        return way;
    };
    // The room record behind a door point, whatever floor is shown; none for a room not drawn or hidden.
    const auto door_room = [&](DrawnMapPoint p) -> const DrawnMapRoom* {
        const std::optional<DoorSpot> spot = door_spot(geo, rules, p);
        const int room = spot ? spot->room : geo.room_at(p.x, p.z);
        if (plan != nullptr) {
            for (const DrawnMapPoint& h : plan->hidden_rooms) {
                if (room >= 0 && geo.room_at(h.x, h.z) == room) {
                    return nullptr;
                }
            }
        }
        return drawn_map_room(sheet, geo, room);
    };
    const auto pair = [&](DrawnMapPoint a, DrawnMapPoint b, std::uint32_t seed, bool arrow = false) {
        const DrawnMapRoom* ra = door_room(a);
        const DrawnMapRoom* rb = door_room(b);
        // Doors of rooms that share no floor never show on one sheet: no line.
        if (ra == nullptr || rb == nullptr || ra->floor_top < rb->floor || rb->floor_top < ra->floor) {
            return;
        }
        DrawnMapPoint sa, sb, ia, ib;
        if (door_on_sheet(a, &sa, &ia) && door_on_sheet(b, &sb, &ib)) {
            out.links.push_back({route(sa, ia, sb, ib), seed, arrow});
            for (DrawnMapDoorBar& d : out.doors) {
                const DrawnMapPoint mid{(d.a.x + d.b.x) * 0.5f, (d.a.z + d.b.z) * 0.5f};
                d.paired = d.paired || (arrow && (length(mid.x - sa.x, mid.z - sa.z) < rules.door_width ||
                                                  length(mid.x - sb.x, mid.z - sb.z) < rules.door_width));
            }
        }
    };
    if (plan != nullptr) {
        for (const DrawnMapLinkFix& l : plan->links) {
            if (l.draw != DrawnMapLinkDraw::Joined) {
                pair(l.a, l.b,
                     mix(static_cast<std::uint32_t>(q12(l.a.x)) * 31u + static_cast<std::uint32_t>(q12(l.a.z))),
                     l.draw == DrawnMapLinkDraw::Arrow);
            }
        }
    }
    for (const DrawnMapRoom& r : sheet.rooms) {
        const std::uint32_t seed =
            mix(static_cast<std::uint32_t>(r.link_ax) * 31u + static_cast<std::uint32_t>(r.link_az));
        if (!r.linked) {
            continue;
        }
        if (r.has_doors) {
            pair({static_cast<float>(r.door_ax) / kQ12, static_cast<float>(r.door_az) / kQ12},
                 {static_cast<float>(r.door_bx) / kQ12, static_cast<float>(r.door_bz) / kQ12}, seed);
        } else if (on_floor(r)) {
            out.links.push_back({{{static_cast<float>(r.link_ax) / kQ12, static_cast<float>(r.link_az) / kQ12},
                                  {static_cast<float>(r.link_bx) / kQ12, static_cast<float>(r.link_bz) / kQ12}},
                                 seed});
        }
    }

    for (const DrawnPillar& p : geo.pillars()) {
        if (!seen(sheet, drawn_map_sample_key(p.x, p.z, rules.sample_step))) {
            continue;
        }
        // The pillar stands in the room most of its sides look into.
        int rooms_around[8], best = -1, best_count = 0;
        for (int k = 0; k < 8; k++) {
            const float a = static_cast<float>(k) * kPi * 0.25f;
            rooms_around[k] = geo.room_at(p.x + std::cos(a) * (p.radius + 0.3f), p.z + std::sin(a) * (p.radius + 0.3f));
            const int count = static_cast<int>(std::count(rooms_around, rooms_around + k + 1, rooms_around[k]));
            if (rooms_around[k] >= 0 && count > best_count) {
                best = rooms_around[k];
                best_count = count;
            }
        }
        const std::optional<DrawnMapPlace> place = place_of_room(best);
        if (place) {
            out.circles.push_back({place->apply({p.x, p.z}), p.radius,
                                   mix(static_cast<std::uint32_t>(drawn_map_sample_key(p.x, p.z, 1.0f)))});
        }
    }

    if (plan != nullptr) {
        for (const DrawnMapLabel& l : plan->labels) {
            const int room = geo.room_at(l.at.x, l.at.z);
            if (const std::optional<DrawnMapPlace> place = place_of_room(room)) {
                out.labels.push_back({place->apply(l.at), l.text});
            }
        }
    }

    // Stairs where Harry went a floor up or down: up on the floor below, down on the floor above. Then the signs of
    // the map's file, on their floor.
    for (const sh::game::DrawnMapStairs& st : sheet.stairs) {
        const DrawnMapPoint p{static_cast<float>(st.x) / kQ12, static_cast<float>(st.z) / kQ12};
        if (floor && *floor != st.floor && *floor != st.floor + 1) {
            continue;
        }
        // A room whose flight of stairs is drawn needs no sign for it.
        const int stairs_room = geo.room_at(p.x, p.z);
        if (std::any_of(geo.flights().begin(), geo.flights().end(),
                        [&](const DrawnFlight& f) { return f.room == stairs_room; })) {
            continue;
        }
        if (const std::optional<DrawnMapPlace> place = place_of_room(stairs_room)) {
            const bool up = !floor || *floor == st.floor;
            out.signs.push_back({place->apply(p), up ? DrawnMapSign::StairsUp : DrawnMapSign::StairsDown});
        }
    }
    if (plan != nullptr) {
        for (const DrawnMapSignFix& sign : plan->signs) {
            if (floor && *floor != sign.floor) {
                continue;
            }
            if (const std::optional<DrawnMapPlace> place = place_of_room(geo.room_at(sign.at.x, sign.at.z))) {
                // A sign of the file stands for stairs Harry found there himself.
                const DrawnMapPoint q = place->apply(sign.at);
                std::erase_if(out.signs, [&](const DrawnMapSymbol& o) {
                    return is_stairs(sign.sign) && length(o.at.x - q.x, o.at.z - q.z) <= 4.0f;
                });
                out.signs.push_back({q, sign.sign});
            }
        }
    }

    if (harry) {
        if (const std::optional<DrawnMapPlace> place = place_of_room(geo.room_at(harry->x, harry->z))) {
            out.harry = true;
            out.harry_at = place->apply({harry->x, harry->z});
            const DrawnMapPoint face = place->turn({std::sin(harry->heading), std::cos(harry->heading)});
            out.harry_angle = std::atan2(face.x, face.z);
        }
    }

    const auto grow = [&](DrawnMapPoint p) {
        if (!out.any) {
            out.bounds = {p.x, p.z, p.x, p.z};
            out.any = true;
            return;
        }
        out.bounds.min_x = std::min(out.bounds.min_x, p.x);
        out.bounds.min_z = std::min(out.bounds.min_z, p.z);
        out.bounds.max_x = std::max(out.bounds.max_x, p.x);
        out.bounds.max_z = std::max(out.bounds.max_z, p.z);
    };
    for (const DrawnMapLine& l : out.lines) {
        grow(l.a);
        grow(l.b);
    }
    for (const DrawnMapLink& l : out.links) {
        for (const DrawnMapPoint& p : l.path) {
            grow(p);
        }
    }
    for (const DrawnMapCircle& c : out.circles) {
        grow({c.centre.x - c.radius, c.centre.z - c.radius});
        grow({c.centre.x + c.radius, c.centre.z + c.radius});
    }
    for (const DrawnMapSymbol& a : out.signs) {
        grow(a.at);
    }
    if (out.harry) {
        grow(out.harry_at);
    }
    return out;
}

std::optional<DrawnMapPose> drawn_map_sheet_pose(const DrawnMapSheet& sheet, const DrawnMapContext& ctx,
                                                 const DrawnMapPose& pose, std::optional<int> floor) {
    const DrawnMapGeometry& geo = *ctx.geometry;
    const int room = geo.room_at(pose.x, pose.z);
    if (room < 0) {
        return std::nullopt;
    }
    const DrawnMapRoom* r = drawn_map_room(sheet, geo, room);
    if (r == nullptr || (floor && (*floor < r->floor || *floor > r->floor_top))) {
        return std::nullopt;
    }
    if (ctx.plan != nullptr) {
        for (const DrawnMapPoint& h : ctx.plan->hidden_rooms) {
            if (geo.room_at(h.x, h.z) == room) {
                return std::nullopt;
            }
        }
    }
    const DrawnMapPlace place = drawn_map_place(*r);
    const DrawnMapPoint at = place.apply({pose.x, pose.z});
    const DrawnMapPoint face = place.turn({std::sin(pose.heading), std::cos(pose.heading)});
    return DrawnMapPose{at.x, at.z, std::atan2(face.x, face.z)};
}

// ---- The layout tools -------------------------------------------------------------------------------------------

namespace {

std::string where(DrawnMapPoint p) {
    char text[64];
    std::snprintf(text, sizeof(text), "(%.2f, %.2f)", static_cast<double>(p.x), static_cast<double>(p.z));
    return text;
}

double tidy(float v) {
    const double r = std::round(static_cast<double>(v) * 100.0) / 100.0;
    return r == 0.0 ? 0.0 : r;  // never -0
}

void write_point(json::Writer& w, std::string_view key, DrawnMapPoint p) {
    w.key(key).inline_next().begin_array().value_shortest(tidy(p.x)).value_shortest(tidy(p.z)).end_array();
}

const char* mark_name(DrawnMapMark m) {
    return m == DrawnMapMark::Jammed ? "jammed" : m == DrawnMapMark::Locked ? "locked" : "door";
}

const char* sign_name(DrawnMapSign s) {
    return s == DrawnMapSign::StairsUp     ? "stairs_up"
           : s == DrawnMapSign::StairsDown ? "stairs_down"
           : s == DrawnMapSign::Power      ? "power"
                                           : "lift";
}

}  // namespace

std::vector<std::string> drawn_map_check(const DrawnMapContext& ctx, const std::vector<DrawnMapPoint>& event_doors) {
    std::vector<std::string> out;
    if (ctx.plan == nullptr || ctx.geometry == nullptr || ctx.geometry->empty()) {
        return out;
    }
    const DrawnMapPlan& plan = *ctx.plan;
    const DrawnMapGeometry& geo = *ctx.geometry;
    const DrawnMapRules& rules = *ctx.rules;
    std::vector<int> ids;
    for (std::size_t i = 0; i < plan.rooms.size(); i++) {
        const DrawnMapRoomFix& fix = plan.rooms[i];
        const std::string name = "rooms[" + std::to_string(i) + "]";
        const int id = geo.room_at(fix.at.x, fix.at.z);
        ids.push_back(id);
        if (id < 0) {
            out.push_back(name + ": no room at " + where(fix.at));
            continue;
        }
        if (!fix.island.empty() && std::none_of(plan.islands.begin(), plan.islands.end(),
                                                [&](const DrawnMapIsland& is) { return is.name == fix.island; })) {
            out.push_back(name + ": no island \"" + fix.island + "\"");
        }
        for (std::size_t j = 0; j < i; j++) {
            if (ids[j] == id && plan.rooms[j].place && fix.place) {
                out.push_back("rooms[" + std::to_string(j) + "] and " + name + " are one room");
            }
        }
    }
    std::vector<DrawnMapPoint> doors = event_doors;
    doors.insert(doors.end(), plan.doors.begin(), plan.doors.end());
    for (const DrawnMapDataWall& w : plan.walls) {
        doors.insert(doors.end(), w.doors.begin(), w.doors.end());
    }
    for (std::size_t i = 0; i < plan.links.size(); i++) {
        for (const DrawnMapPoint& end : {plan.links[i].a, plan.links[i].b}) {
            const std::string name = "links[" + std::to_string(i) + "]";
            if (geo.room_at(end.x, end.z) < 0) {
                out.push_back(name + ": no room at " + where(end));
            } else if (float along = 0.0f; !near_any(doors, end, rules.door_snap) &&
                                           geo.nearest_wall(end.x, end.z, rules.door_snap, &along) < 0) {
                // Where Harry comes out of a door is an end too: the line starts at the wall nearest to it.
                out.push_back(name + ": no door at " + where(end));
            }
        }
    }
    for (std::size_t i = 0; i < plan.hidden_rooms.size(); i++) {
        if (geo.room_at(plan.hidden_rooms[i].x, plan.hidden_rooms[i].z) < 0) {
            out.push_back("hidden_rooms[" + std::to_string(i) + "]: no room at " + where(plan.hidden_rooms[i]));
        }
    }
    // The rooms the file places, where they lie on the sheet: two of one floor may not cover each other.
    const std::vector<std::vector<DrawnMapPoint>>& cells = geo.room_cells();
    const float kStep = std::max(geo.cell(), 0.25f);  // the cells a room is placed by
    struct Laid {
        std::size_t fix;
        std::unordered_set<std::int64_t> cells;
    };
    std::vector<Laid> laid;
    for (std::size_t i = 0; i < plan.rooms.size(); i++) {
        const int id = ids[i];
        if (id < 0 || !plan.rooms[i].place || static_cast<std::size_t>(id) >= cells.size()) {
            continue;
        }
        const std::optional<DrawnMapRoom> r = fixed_room(ctx, id, plan.rooms[i].at);
        if (!r || std::any_of(laid.begin(), laid.end(), [&](const Laid& l) { return ids[l.fix] == id; })) {
            continue;
        }
        const DrawnMapPlace place = drawn_map_place(*r);
        Laid l{i, {}};
        for (const DrawnMapPoint& c : cells[static_cast<std::size_t>(id)]) {
            const DrawnMapPoint q = place.apply(c);
            l.cells.insert(sheet_cell(q.x, q.z, kStep));
        }
        laid.push_back(std::move(l));
    }
    // The floors the file gives a room, else those of its ground.
    const auto floors_of = [&](std::size_t fix) -> std::optional<std::array<int, 2>> {
        if (plan.rooms[fix].floors) {
            return plan.rooms[fix].floors;
        }
        const std::optional<std::array<float, 2>> g = geo.room_ground(ids[fix]);
        if (!g) {
            return std::nullopt;
        }
        const float storey = rules.floor_height;
        return std::array<int, 2>{static_cast<int>(std::lround((*g)[0] / storey)),
                                  static_cast<int>(std::lround((*g)[1] / storey))};
    };
    for (std::size_t a = 0; a < laid.size(); a++) {
        for (std::size_t b = a + 1; b < laid.size(); b++) {
            const DrawnMapRoomFix& fa = plan.rooms[laid[a].fix];
            const DrawnMapRoomFix& fb = plan.rooms[laid[b].fix];
            const std::optional<std::array<int, 2>> la = floors_of(laid[a].fix), lb = floors_of(laid[b].fix);
            if (la && lb && ((*la)[1] < (*lb)[0] || (*lb)[1] < (*la)[0])) {
                continue;  // on other floors
            }
            std::size_t common = 0;
            for (const std::int64_t c : laid[a].cells) {
                common += laid[b].cells.count(c);
            }
            // Rooms that meet at a door share cells along their wall: as many as a room placed through its door may.
            const std::size_t allowed =
                std::max<std::size_t>(4, std::min(laid[a].cells.size(), laid[b].cells.size()) / 50);
            if (common <= allowed) {
                continue;
            }
            std::string line = "rooms[" + std::to_string(laid[a].fix) + "] and rooms[" + std::to_string(laid[b].fix) +
                               "] lie over each other on the sheet";
            if (fa.island != fb.island && !fa.island.empty() && !fb.island.empty()) {
                line += " (islands \"" + fa.island + "\" and \"" + fb.island + "\" overlap)";
            }
            out.push_back(line);
        }
    }
    // The two doors of a link drawn "joined" lie at one place on the sheet.
    for (std::size_t i = 0; i < plan.links.size(); i++) {
        if (plan.links[i].draw != DrawnMapLinkDraw::Joined) {
            continue;
        }
        const std::optional<DoorSpot> a = door_spot(geo, rules, plan.links[i].a),
                                      b = door_spot(geo, rules, plan.links[i].b);
        if (!a || !b) {
            continue;
        }
        const auto fix_of = [&](int room) {
            for (std::size_t j = 0; j < ids.size(); j++) {
                if (ids[j] == room && plan.rooms[j].place) {
                    return static_cast<int>(j);
                }
            }
            return -1;
        };
        const int ja = fix_of(a->room), jb = fix_of(b->room);
        if (ja < 0 || jb < 0) {
            continue;
        }
        const std::optional<std::array<int, 2>> la = floors_of(static_cast<std::size_t>(ja)),
                                                lb = floors_of(static_cast<std::size_t>(jb));
        const std::optional<DrawnMapRoom> ra = fixed_room(ctx, a->room, plan.rooms[static_cast<std::size_t>(ja)].at);
        const std::optional<DrawnMapRoom> rb = fixed_room(ctx, b->room, plan.rooms[static_cast<std::size_t>(jb)].at);
        if (!ra || !rb || (la && lb && ((*la)[1] < (*lb)[0] || (*lb)[1] < (*la)[0]))) {
            continue;
        }
        const DrawnMapPoint pa = drawn_map_place(*ra).apply(a->at), pb = drawn_map_place(*rb).apply(b->at);
        if (length(pa.x - pb.x, pa.z - pb.z) > 0.1f) {
            char text[160];
            std::snprintf(text, sizeof text, "links[%zu]: joined, but its doors lie %.2f apart: rooms[%d] by %.2f %.2f",
                          i, length(pa.x - pb.x, pa.z - pb.z), jb, pa.x - pb.x, pa.z - pb.z);
            out.push_back(text);
        }
    }
    return out;
}

std::string drawn_map_export(const DrawnMapSheet& sheet, const DrawnMapContext& ctx) {
    const DrawnMapGeometry& geo = *ctx.geometry;
    const DrawnMapPlan empty;
    const DrawnMapPlan& plan = ctx.plan != nullptr ? *ctx.plan : empty;
    json::Writer w(true);
    w.begin_object();
    w.member("description",
             "Written by drawn_map_export from the sheet as drawn: the rooms Harry has been in, their islands and the "
             "doors that pair them. Edit the places, then ship it as maps/<map>/drawn_map.json.");
    w.member("enabled", true);
    if (!plan.straight) {
        w.member("straight", false);
    }
    if (plan.sheet != "") {
        w.member("sheet", plan.sheet);
    }
    if (plan.reveal_radius) {
        w.key("reveal_radius").value_shortest(tidy(*plan.reveal_radius));
    }
    if (plan.min_scale) {
        w.key("min_scale").value_shortest(tidy(*plan.min_scale));
    }
    if (plan.max_scale) {
        w.key("max_scale").value_shortest(tidy(*plan.max_scale));
    }
    const auto island_name = [&](int island) -> std::string {
        if (island < 0 && static_cast<std::size_t>(-island) <= plan.islands.size()) {
            return plan.islands[static_cast<std::size_t>(-island - 1)].name;
        }
        return island <= 0 ? "main" : "island" + std::to_string(island);
    };
    // The rooms of this map's geometry, one each.
    std::vector<const DrawnMapRoom*> rooms;
    std::vector<int> ids;
    for (const DrawnMapRoom& r : sheet.rooms) {
        const int id = geo.room_at(static_cast<float>(r.seed_x) / kQ12, static_cast<float>(r.seed_z) / kQ12);
        if (id >= 0 && std::find(ids.begin(), ids.end(), id) == ids.end()) {
            ids.push_back(id);
            rooms.push_back(&r);
        }
    }
    std::vector<std::string> islands;
    for (const DrawnMapIsland& is : plan.islands) {
        islands.push_back(is.name);
    }
    for (const DrawnMapRoom* r : rooms) {
        const std::string name = island_name(r->island);
        if (std::find(islands.begin(), islands.end(), name) == islands.end()) {
            islands.push_back(name);
        }
    }
    w.key("islands").begin_array();
    for (const std::string& name : islands) {
        DrawnMapIsland is{name, {}, 0.0f};
        for (const DrawnMapIsland& own : plan.islands) {
            if (own.name == name) {
                is = own;
            }
        }
        w.inline_next().begin_object();
        w.member("name", is.name);
        write_point(w, "offset", is.offset);
        w.member("turn", static_cast<int>(is.turn));
        w.end_object();
    }
    w.end_array();
    // Where the room lies in the world, for whoever edits the file.
    // One decimal; a value that rounds to zero is 0.0, never -0.0.
    const auto decimal = [](float v) {
        char text[32];
        std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(v));
        return std::string_view(text) == "-0.0" ? std::string("0.0") : std::string(text);
    };
    const auto describe = [&](int id) {
        const DrawnMapBox box = geo.room_box(id);
        std::string extent = "x " + decimal(box.min_x) + " .. " + decimal(box.max_x) + ", z " + decimal(box.min_z) +
                             " .. " + decimal(box.max_z);
        if (const std::optional<std::array<float, 2>> g = geo.room_ground(id)) {
            extent += ", ground " + decimal((*g)[0]) + " .. " + decimal((*g)[1]);
        }
        w.member("description", extent);
    };
    const auto write_floors = [&](const DrawnMapRoomFix* fix, int id, std::optional<std::array<int, 2>> drawn) {
        std::optional<std::array<int, 2>> floors = drawn;
        if (fix != nullptr && fix->floors) {
            floors = fix->floors;
        } else if (const std::optional<std::array<float, 2>> g = geo.room_ground(id); g && !drawn) {
            // A room he has not stood in: its ground with every collision group on (a map that switches groups may
            // put him elsewhere).
            const float storey = ctx.rules->floor_height;
            floors = {static_cast<int>(std::lround((*g)[0] / storey)), static_cast<int>(std::lround((*g)[1] / storey))};
        }
        if (!floors) {
            return;
        }
        if ((*floors)[0] == (*floors)[1]) {
            w.member("floor", (*floors)[0]);
        } else {
            w.key("floors").inline_next().begin_array().value((*floors)[0]).value((*floors)[1]).end_array();
        }
    };
    w.key("rooms").begin_array();
    std::vector<bool> fix_written(plan.rooms.size(), false);
    for (std::size_t k = 0; k < rooms.size(); k++) {
        const DrawnMapRoom& r = *rooms[k];
        const DrawnMapRoomFix* fix = nullptr;
        for (std::size_t i = 0; i < plan.rooms.size(); i++) {
            if (geo.room_at(plan.rooms[i].at.x, plan.rooms[i].at.z) == ids[k]) {
                fix = &plan.rooms[i];
                fix_written[i] = true;
                break;
            }
        }
        w.inline_next().begin_object();
        describe(ids[k]);
        write_point(w, "at",
                    fix != nullptr
                        ? fix->at
                        : DrawnMapPoint{static_cast<float>(r.seed_x) / kQ12, static_cast<float>(r.seed_z) / kQ12});
        if (fix != nullptr && fix->place) {
            if (!fix->island.empty()) {
                w.member("island", fix->island);
            }
            write_point(w, "offset", fix->offset);
            w.member("turn", static_cast<int>(fix->turn));
        } else {
            w.member("island", island_name(r.island));
            write_point(w, "offset", {static_cast<float>(r.offset_x) / kQ12, static_cast<float>(r.offset_z) / kQ12});
            const int quarters = static_cast<int>(std::lround(static_cast<float>(r.turn & 4095) / 1024.0f)) % 4;
            w.member("turn", quarters * 90);
        }
        write_floors(fix, ids[k], std::array<int, 2>{r.floor, r.floor_top});
        if (fix != nullptr && !fix->label.empty()) {
            w.member("label", fix->label);
        }
        w.end_object();
    }
    // Rooms of the file Harry has not been in yet.
    for (std::size_t i = 0; i < plan.rooms.size(); i++) {
        if (fix_written[i]) {
            continue;
        }
        const DrawnMapRoomFix& fix = plan.rooms[i];
        const int id = geo.room_at(fix.at.x, fix.at.z);
        w.inline_next().begin_object();
        if (id >= 0) {
            describe(id);
        }
        write_point(w, "at", fix.at);
        if (fix.place) {
            if (!fix.island.empty()) {
                w.member("island", fix.island);
            }
            write_point(w, "offset", fix.offset);
            w.member("turn", static_cast<int>(fix.turn));
        }
        write_floors(&fix, id, std::nullopt);
        if (!fix.label.empty()) {
            w.member("label", fix.label);
        }
        w.end_object();
    }
    w.end_array();
    w.key("links").begin_array();
    const auto draw_name = [](DrawnMapLinkDraw d) {
        return d == DrawnMapLinkDraw::Dashed ? "dashed" : d == DrawnMapLinkDraw::Arrow ? "arrow" : "joined";
    };
    for (const DrawnMapLinkFix& l : plan.links) {
        w.inline_next().begin_object();
        write_point(w, "from", l.a);
        write_point(w, "to", l.b);
        w.member("draw", draw_name(l.draw));
        w.end_object();
    }
    for (const DrawnMapRoom* r : rooms) {
        if (!r->has_doors) {
            continue;
        }
        const DrawnMapPoint a{static_cast<float>(r->door_ax) / kQ12, static_cast<float>(r->door_az) / kQ12};
        const DrawnMapPoint b{static_cast<float>(r->door_bx) / kQ12, static_cast<float>(r->door_bz) / kQ12};
        if (std::any_of(plan.links.begin(), plan.links.end(), [&](const DrawnMapLinkFix& l) {
                return length(l.a.x - a.x, l.a.z - a.z) < 1.0f && length(l.b.x - b.x, l.b.z - b.z) < 1.0f;
            })) {
            continue;
        }
        w.inline_next().begin_object();
        write_point(w, "from", a);
        write_point(w, "to", b);
        w.member("draw", r->linked ? "dashed" : "joined");
        w.end_object();
    }
    w.end_array();
    w.key("marks").begin_array();
    for (const DrawnMapMarkFix& m : plan.marks) {
        w.inline_next().begin_object();
        write_point(w, "at", m.at);
        w.member("mark", mark_name(m.mark));
        w.end_object();
    }
    for (const DrawnMapSignFix& sign : plan.signs) {
        w.inline_next().begin_object();
        write_point(w, "at", sign.at);
        w.member("mark", sign_name(sign.sign));
        w.member("floor", sign.floor);
        w.end_object();
    }
    for (const sh::game::DrawnMapStairs& st : sheet.stairs) {
        const DrawnMapPoint p{static_cast<float>(st.x) / kQ12, static_cast<float>(st.z) / kQ12};
        if (geo.room_at(p.x, p.z) < 0 ||
            std::any_of(plan.signs.begin(), plan.signs.end(), [&](const DrawnMapSignFix& f) {
                return is_stairs(f.sign) && length(f.at.x - p.x, f.at.z - p.z) <= 4.0f;
            })) {
            continue;
        }
        for (const auto& [sign, floor] :
             {std::pair{DrawnMapSign::StairsUp, st.floor}, std::pair{DrawnMapSign::StairsDown, st.floor + 1}}) {
            w.inline_next().begin_object();
            write_point(w, "at", p);
            w.member("mark", sign_name(sign));
            w.member("floor", floor);
            w.end_object();
        }
    }
    w.end_array();
    w.key("hidden_rooms").begin_array();
    for (const DrawnMapPoint& p : plan.hidden_rooms) {
        w.inline_next().begin_array().value_shortest(tidy(p.x)).value_shortest(tidy(p.z)).end_array();
    }
    w.end_array();
    w.key("hidden_areas").begin_array();
    for (const std::vector<DrawnMapPoint>& area : plan.hidden_areas) {
        w.inline_next().begin_array();
        for (const DrawnMapPoint& p : area) {
            w.begin_array().value_shortest(tidy(p.x)).value_shortest(tidy(p.z)).end_array();
        }
        w.end_array();
    }
    w.end_array();
    if (!plan.messages.empty()) {
        w.key("messages").begin_object();
        for (const auto& [key, mark] : plan.messages) {
            w.member(key, mark_name(mark));
        }
        w.end_object();
    }
    // The rest of the map's own file, as it is.
    const auto points = [&](std::string_view key, const std::vector<DrawnMapPoint>& list) {
        if (list.empty()) {
            return;
        }
        w.key(key).begin_array();
        for (const DrawnMapPoint& p : list) {
            w.inline_next().begin_array().value_shortest(tidy(p.x)).value_shortest(tidy(p.z)).end_array();
        }
        w.end_array();
    };
    points("doors", plan.doors);
    points("hide_doors", plan.hide_doors);
    points("no_link", plan.no_link);
    for (const auto& [key, boxes] : {std::pair<const char*, const std::vector<DrawnMapBox>*>{"ignore", &plan.ignore},
                                     {"furniture", &plan.furniture}}) {
        if (boxes->empty()) {
            continue;
        }
        w.key(key).begin_array();
        for (const DrawnMapBox& b : *boxes) {
            w.inline_next()
                .begin_array()
                .value_shortest(tidy(b.min_x))
                .value_shortest(tidy(b.min_z))
                .value_shortest(tidy(b.max_x))
                .value_shortest(tidy(b.max_z))
                .end_array();
        }
        w.end_array();
    }
    std::vector<const DrawnMapLabel*> labels;
    for (const DrawnMapLabel& l : plan.labels) {
        if (std::none_of(plan.rooms.begin(), plan.rooms.end(), [&](const DrawnMapRoomFix& f) {
                return f.label == l.text && f.at.x == l.at.x && f.at.z == l.at.z;
            })) {
            labels.push_back(&l);
        }
    }
    if (!labels.empty()) {
        w.key("labels").begin_array();
        for (const DrawnMapLabel* l : labels) {
            w.inline_next().begin_object();
            write_point(w, "at", l->at);
            w.member("text", l->text);
            w.end_object();
        }
        w.end_array();
    }
    if (!plan.walls.empty()) {
        w.key("walls").begin_array();
        for (const DrawnMapDataWall& d : plan.walls) {
            w.inline_next().begin_object();
            write_point(w, "at", d.at);
            w.key("line").begin_array();
            for (const DrawnMapPoint& p : d.line) {
                w.begin_array().value_shortest(tidy(p.x)).value_shortest(tidy(p.z)).end_array();
            }
            w.end_array();
            w.key("doors").begin_array();
            for (const DrawnMapPoint& p : d.doors) {
                w.begin_array().value_shortest(tidy(p.x)).value_shortest(tidy(p.z)).end_array();
            }
            w.end_array();
            w.end_object();
        }
        w.end_array();
    }
    if (!plan.pencil.empty()) {
        w.key("pencil").begin_array();
        for (const DrawnMapDataWall& d : plan.pencil) {
            w.inline_next().begin_object();
            write_point(w, "at", d.at);
            w.key("line").begin_array();
            for (const DrawnMapPoint& p : d.line) {
                w.begin_array().value_shortest(tidy(p.x)).value_shortest(tidy(p.z)).end_array();
            }
            w.end_array();
            w.end_object();
        }
        w.end_array();
    }
    w.end_object();
    std::string text = w.take();
    text += '\n';
    return text;
}

}  // namespace sh::screens
