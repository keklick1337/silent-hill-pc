// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The tools of the selected camera: arrows and rings on the camera itself (not on its ground), its turn, tilt and
// lens in degrees, the level horizon, the look at a thing, the flight as the camera, and the shapes of rails and paths.
// Every kind of zone answers through one CameraPose (map_editor_camera.cpp), so a tool is written once.

#include <algorithm>
#include <cmath>
#include <numbers>

#include <imgui.h>

#include "features/tools/editor_style.h"
#include "features/tools/map_editor_internal.h"

namespace sh::tools::mapedit {

namespace {

constexpr double kDegree = std::numbers::pi / 180.0;
constexpr double kGameLens = 224.0;
constexpr Color kAim{1.0f, 0.35f, 0.75f, 1.0f};
constexpr Color kAxisColor[3] = {{0.92f, 0.33f, 0.33f, 1.0f}, {0.42f, 0.80f, 0.36f, 1.0f}, {0.33f, 0.55f, 0.98f, 1.0f}};

Vec3 v3(const me::Vec3& a) { return {a[0], a[1], a[2]}; }
me::Vec3 a3(const Vec3& a) { return {a.x, a.y, a.z}; }

struct Settings {
    bool whole = false;       // the arrows and rings take the zone with its ground, as for any other thing
    bool keep_angle = true;   // a fixed camera that is moved takes the point it looks at along
};
Settings s_tools;

struct Hold {
    enum What { None, Axis, Level, Forward, Turn, Tilt } what = None;
    int axis = 0;
    std::string key;
    CameraPose from;
    double start = 0.0;
    me::Vec3 hit{};
    int gesture = 0;
};
Hold s_hold;

struct Flight {
    std::string key;  // empty: none
    CameraPose from;
    bool moved = false;
    CameraShotView seen;
    std::uint32_t revision = 0;
    int gesture = 0;
};
Flight s_flight;

std::optional<CameraPose> s_copied;
int s_row_gesture = 0;

double lens_degrees(double projection) { return 2.0 * std::atan(160.0 / std::max(projection, 1.0)) / kDegree; }
double lens_projection(double degrees) {
    return std::clamp(std::round(160.0 / std::tan(std::clamp(degrees, 4.5, 136.0) * 0.5 * kDegree)), 64.0, 4096.0);
}

me::Vec3 way_of(double turn, double tilt) {
    return {std::sin(turn * kDegree) * std::cos(tilt * kDegree), -std::sin(tilt * kDegree),
            std::cos(turn * kDegree) * std::cos(tilt * kDegree)};
}

double wrapped(double degrees) { return std::remainder(degrees, 360.0); }

const me::Item* camera_of(const std::string& key) {
    const me::Item* it = doc() != nullptr ? doc()->find(key) : nullptr;
    return it != nullptr && it->kind == me::Kind::Camera ? it : nullptr;
}

// The one camera that is selected, when it is the camera and not its ground the handles hold.
const me::Item* held_camera() {
    const State& s = state();
    if (s_tools.whole || s.element != Element::Object || s.selection.size() != 1 || camera_drawing() || camera_flying())
        return nullptr;
    return camera_of(s.selection.front());
}

void put(const std::string& key, const CameraPose& pose, const char* label, int gesture = 0) {
    const Result<void> done = camera_pose_put(key, pose, label, gesture);
    if (!done) tell_failed(done.error());
}

CameraPose moved(CameraPose pose, const me::Vec3& to) {
    for (std::size_t k = 0; k < 3; ++k) {
        if (s_tools.keep_angle || !pose.aims) pose.aim[k] += to[k] - pose.eye[k];
        pose.eye[k] = to[k];
    }
    if (pose.aims && !s_tools.keep_angle) camera_pose_look(&pose, pose.aim);
    return pose;
}

void turned(CameraPose* pose, double turn, double tilt) {
    pose->turned = true;
    pose->turn = wrapped(turn);
    pose->tilt = std::clamp(tilt, -89.0, 89.0);
}

// The angle of the pointer about `centre` on the plane of u and v, degrees from u toward v, and how far from it.
std::optional<double> angle_on(const me::Vec3& centre, const me::Vec3& u, const me::Vec3& v, double* far) {
    Vec3 o, dir;
    if (!pointer_ray(&o, &dir)) return std::nullopt;
    const me::Vec3 n{u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
    const double down = n[0] * dir.x + n[1] * dir.y + n[2] * dir.z;
    if (std::abs(down) < 1e-4) return std::nullopt;
    const double t = (n[0] * (centre[0] - o.x) + n[1] * (centre[1] - o.y) + n[2] * (centre[2] - o.z)) / down;
    if (t <= 0.0) return std::nullopt;
    const me::Vec3 p{o.x + dir.x * t - centre[0], o.y + dir.y * t - centre[1], o.z + dir.z * t - centre[2]};
    const double x = p[0] * u[0] + p[1] * u[1] + p[2] * u[2], y = p[0] * v[0] + p[1] * v[1] + p[2] * v[2];
    *far = std::hypot(x, y);
    return std::atan2(y, x) / kDegree;
}

void drag(const CameraPose& now) {
    const CameraPose& from = s_hold.from;
    constexpr me::Vec3 kAxes[3] = {{1, 0, 0}, {0, -1, 0}, {0, 0, 1}};
    switch (s_hold.what) {
        case Hold::Axis: {
            const std::optional<double> t = pointer_on_axis(from.eye, kAxes[s_hold.axis]);
            if (!t) return;
            const double by = snap_length(*t - s_hold.start);
            me::Vec3 to = from.eye;
            for (std::size_t k = 0; k < 3; ++k) to[k] += kAxes[s_hold.axis][k] * by;
            if (to != now.eye) put(s_hold.key, moved(from, to), "move camera", s_hold.gesture);
            return;
        }
        case Hold::Forward: {
            const me::Vec3 way = way_of(from.turn, from.tilt);
            const std::optional<double> t = pointer_on_axis(from.eye, way);
            if (!t) return;
            const double by = snap_length(*t - s_hold.start);
            me::Vec3 to = from.eye;
            for (std::size_t k = 0; k < 3; ++k) to[k] += way[k] * by;
            put(s_hold.key, moved(from, to), "dolly camera", s_hold.gesture);
            return;
        }
        case Hold::Level: {
            const std::optional<me::Vec3> at = pointer_on_level(from.eye[1]);
            if (!at) return;
            put(s_hold.key,
                moved(from, {from.eye[0] + snap_length((*at)[0] - s_hold.hit[0]), from.eye[1],
                             from.eye[2] + snap_length((*at)[2] - s_hold.hit[2])}),
                "move camera", s_hold.gesture);
            return;
        }
        case Hold::Turn:
        case Hold::Tilt: {
            const bool turn = s_hold.what == Hold::Turn;
            double far = 0.0;
            const std::optional<double> angle =
                turn ? angle_on(from.eye, {0, 0, 1}, {1, 0, 0}, &far)
                     : angle_on(from.eye, way_of(from.turn, 0.0), {0, -1, 0}, &far);
            if (!angle) return;
            const double by = snap_angle(wrapped(*angle - s_hold.start));
            CameraPose to = from;
            turned(&to, from.turn + (turn ? by : 0.0), from.tilt + (turn ? 0.0 : by));
            put(s_hold.key, to, turn ? "turn camera" : "tilt camera", s_hold.gesture);
            char text[96];
            std::snprintf(text, sizeof(text), "turn %.1f\xC2\xB0, tilt %.1f\xC2\xB0", to.turn, to.tilt);
            state().status = text;
            return;
        }
        case Hold::None:
            return;
    }
}

// The frame of the camera's picture in the editor's own while it flies: what is inside is in the shot.
void draw_flight(const CameraPose& pose) {
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    const me::Vec3 way = way_of(pose.turn, pose.tilt);
    const me::Vec3 right = way_of(pose.turn + 90.0, 0.0), up = way_of(pose.turn, pose.tilt + 90.0);
    const double lens = pose.lens > 0.0 ? pose.lens : kGameLens;
    ImVec2 corner[4];
    for (int i = 0; i < 4; ++i) {
        const double x = (i == 0 || i == 3 ? -160.0 : 160.0) / lens, y = (i < 2 ? 120.0 : -120.0) / lens;
        me::Vec3 p = pose.eye;
        for (std::size_t k = 0; k < 3; ++k) p[k] += (way[k] + right[k] * x + up[k] * y) * 4.0;
        if (!project(v3(p), &corner[i].x, &corner[i].y)) return;
    }
    const ImU32 ink = IM_COL32(255, 90, 190, 255), faint = IM_COL32(255, 255, 255, 70);
    list->AddQuad(corner[0], corner[1], corner[2], corner[3], ink, 2.0f * ui_scale());
    const auto between = [](ImVec2 a, ImVec2 b, float t) { return ImVec2(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t); };
    for (const float t : {1.0f / 3.0f, 2.0f / 3.0f}) {
        list->AddLine(between(corner[0], corner[1], t), between(corner[3], corner[2], t), faint);
        list->AddLine(between(corner[0], corner[3], t), between(corner[1], corner[2], t), faint);
    }
    list->AddText(ImVec2(corner[0].x + 8.0f, corner[0].y + 6.0f), ink, "FLYING THE CAMERA: Enter keeps it, Esc puts it back");
}

bool same_view(const CameraShotView& a, const CameraShotView& b) {
    return std::hypot(a.eye[0] - b.eye[0], a.eye[1] - b.eye[1], a.eye[2] - b.eye[2]) < 1e-4 &&
           std::abs(wrapped(a.yaw - b.yaw)) < 1e-3 && std::abs(a.pitch - b.pitch) < 1e-3;
}

CameraShotView editor_view() {
    CameraShotView view;
    view.eye = a3(camera_position());
    camera_angles(&view.yaw, &view.pitch);
    return view;
}

CameraPose at_view(CameraPose pose, const CameraShotView& view) {
    if (pose.turns) {
        pose = moved(pose, view.eye);
        turned(&pose, view.yaw, -view.pitch);
    } else {
        pose = moved(pose, view.eye);
    }
    return pose;
}

// --- the shapes of a path and of a rail ---

using Line = std::vector<me::Vec3>;

double span(const me::Vec3& a, const me::Vec3& b) { return std::hypot(b[0] - a[0], b[1] - a[1], b[2] - a[2]); }

Result<void> shape_path(const me::Item& it, const std::string& name) {
    Line line = it.outline;
    const me::Vec3 a = line.front(), b = line.back();
    double all = 0.0;
    std::vector<double> at{0.0};
    for (std::size_t i = 1; i < line.size(); ++i) at.push_back(all += span(line[i - 1], line[i]));
    if (name == "straighten") {
        for (std::size_t i = 1; i + 1 < line.size(); ++i) {
            const double t = all > 0.0 ? at[i] / all : 0.0;
            for (std::size_t k = 0; k < 3; ++k) line[i][k] = a[k] + (b[k] - a[k]) * t;
        }
    } else if (name == "level_heights") {
        double mean = 0.0;
        for (const me::Vec3& p : line) mean += p[1] / static_cast<double>(line.size());
        for (me::Vec3& p : line) p[1] = mean;
    } else if (name == "even_spacing") {
        const Line old = line;
        std::size_t from = 0;
        for (std::size_t i = 1; i + 1 < line.size(); ++i) {
            const double want = all * static_cast<double>(i) / static_cast<double>(line.size() - 1);
            while (from + 2 < old.size() && at[from + 1] < want) ++from;
            const double part = at[from + 1] - at[from], t = part > 0.0 ? (want - at[from]) / part : 0.0;
            for (std::size_t k = 0; k < 3; ++k) line[i][k] = old[from][k] + (old[from + 1][k] - old[from][k]) * t;
        }
    } else if (name == "reverse") {
        std::reverse(line.begin(), line.end());
    } else if (name == "extend") {
        if (line.size() >= 64) return Result<void>::fail("a path has 64 points at most");
        const me::Vec3& before = line[line.size() - 2];
        const double far = std::max(span(before, b), 1e-6);
        line.push_back({b[0] + (b[0] - before[0]) / far * 2.0, b[1], b[2] + (b[2] - before[2]) / far * 2.0});
        camera_path_choose(it.key, static_cast<int>(line.size()) - 1);
    } else {
        return Result<void>::fail("no shape of a path '" + name + "'");
    }
    return doc()->set_path(it.key, line);
}

Result<void> shape_rail(const me::Item& it, const std::string& name) {
    const std::optional<CameraPose> pose = camera_pose(it);
    if (!pose || !pose->box) return Result<void>::fail("this camera has no box to make a rail of");
    std::array<double, 4> box = *pose->box;
    const double mid_x = (box[0] + box[1]) * 0.5, mid_z = (box[2] + box[3]) * 0.5;
    double half = std::max(box[1] - box[0], box[3] - box[2]) * 0.5;
    if (half < 0.25 && it.points.size() == 2)
        half = std::max(std::abs(it.points[1][0] - it.points[0][0]), std::abs(it.points[1][1] - it.points[0][1])) * 0.5;
    half = std::max(half, 0.5);
    if (name == "rail_x") {
        box = {mid_x - half, mid_x + half, mid_z, mid_z};
    } else if (name == "rail_z") {
        box = {mid_x, mid_x, mid_z - half, mid_z + half};
    } else {
        box = {mid_x, mid_x, mid_z, mid_z};
    }
    return doc()->set_area(it.key, "road_area", box);
}

struct LensChoice {
    const char* name;
    double degrees;
};
constexpr LensChoice kLenses[] = {{"Wide", 90.0}, {"Game", 71.08}, {"Close", 50.0}, {"Far", 30.0}};

}  // namespace

bool camera_gizmo_holds() {
    const me::Item* it = held_camera();
    if (it == nullptr) return false;
    const std::optional<CameraPose> pose = camera_pose(*it);
    const Tool tool = state().tool;
    return pose && ((tool == Tool::Move && pose->places) || (tool == Tool::Rotate && pose->turns));
}

bool camera_gizmo(Draw3D& d) {
    const me::Item* it = held_camera();
    if (it == nullptr || !camera_gizmo_holds()) {
        s_hold = {};
        return false;
    }
    const CameraPose now = *camera_pose(*it);
    if (s_hold.what != Hold::None) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && s_hold.key == it->key) {
            drag(now);
        } else {
            s_hold = {};
        }
    }
    const ImGuiIO& io = ImGui::GetIO();
    const bool click = s_hold.what == Hold::None && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                       !io.WantCaptureMouse && !io.KeyAlt;
    const me::Vec3 eye = now.eye;
    const Vec3 from = camera_position();
    const double reach = std::max(0.35, std::hypot(eye[0] - from.x, eye[1] - from.y, eye[2] - from.z) * 0.14);
    const auto hold = [&](Hold::What what, int axis, double start) {
        s_hold = Hold{what, axis, it->key, now, start, eye, next_gesture()};
    };
    if (state().tool == Tool::Move) {
        constexpr me::Vec3 kAxes[3] = {{1, 0, 0}, {0, -1, 0}, {0, 0, 1}};
        const auto arrow = [&](const me::Vec3& way, double far, const Color& color, Hold::What what, int axis) {
            me::Vec3 end = eye, near = eye;
            for (std::size_t k = 0; k < 3; ++k) end[k] += way[k] * far, near[k] += way[k] * far * 0.3;
            d.line(v3(eye), v3(end), color, 3.0f);
            d.knob(v3(end), 7.0f, color);
            if (click && s_hold.what == Hold::None &&
                (near_pointer(v3(end), 11.0f) || near_pointer_line(v3(near), v3(end), 6.0f)))
                hold(what, axis, pointer_on_axis(eye, way).value_or(far));
        };
        for (int a = 0; a < 3; ++a) arrow(kAxes[a], reach, kAxisColor[a], Hold::Axis, a);
        if (now.turns) arrow(way_of(now.turn, now.tilt), reach * 1.5, kAim, Hold::Forward, 0);
        d.knob(v3(eye), 9.0f, kAim);
        if (click && s_hold.what == Hold::None && near_pointer(v3(eye), 11.0f)) {
            hold(Hold::Level, 0, 0.0);
            s_hold.hit = pointer_on_level(eye[1]).value_or(eye);
        }
    } else {
        const me::Vec3 flat = way_of(now.turn, 0.0), way = way_of(now.turn, now.tilt);
        d.line(v3(eye), {eye[0] + way[0] * reach, eye[1] + way[1] * reach, eye[2] + way[2] * reach}, kAim, 3.0f);
        struct Ring {
            Hold::What what;
            me::Vec3 u, v;
            Color color;
        };
        const Ring rings[] = {{Hold::Turn, {0, 0, 1}, {1, 0, 0}, kAxisColor[1]},
                              {Hold::Tilt, flat, {0, -1, 0}, kAxisColor[0]}};
        double best = 1e30, start = 0.0;
        const Ring* taken = nullptr;
        for (const Ring& ring : rings) {
            if (s_hold.what != Hold::None && s_hold.what != ring.what) continue;
            d.ring(v3(eye), v3(ring.u), v3(ring.v), reach, ring.color, 48, s_hold.what == ring.what ? 4.5f : 3.0f);
            double far = 0.0;
            const std::optional<double> angle = angle_on(eye, ring.u, ring.v, &far);
            if (angle && std::abs(far - reach) < reach * 0.15 && std::abs(far - reach) < best)
                best = std::abs(far - reach), taken = &ring, start = *angle;
        }
        if (click && taken != nullptr) hold(taken->what, 0, start);
    }
    return s_hold.what != Hold::None;
}

bool camera_flying() { return !s_flight.key.empty(); }

bool camera_flight_end(bool keep) {
    if (s_flight.key.empty()) return false;
    const Flight flight = std::exchange(s_flight, {});
    // The whole flight is one step.
    if (!keep && flight.moved) (void)editor_undo(false);
    state().status = keep ? "the camera stays where you flew it" : "the camera is back where it was";
    return true;
}

void camera_flight_start(const std::string& key) {
    const me::Item* it = camera_of(key);
    const std::optional<CameraPose> pose = it != nullptr ? camera_pose(*it) : std::nullopt;
    if (!pose || !pose->places) return;
    put_tool_away();
    double yaw = 0.0, pitch = 0.0;
    camera_angles(&yaw, &pitch);
    place_camera(v3(pose->eye), pose->turns ? pose->turn : yaw, pose->turns ? -pose->tilt : pitch);
    s_flight = Flight{key, *pose, false, editor_view(), doc()->revision(), next_gesture()};
    state().status = "you are the camera: fly and look as always; Enter keeps it, Esc puts it back";
}

void camera_flight_update() {
    if (s_flight.key.empty()) return;
    const me::Item* it = camera_of(s_flight.key);
    const State& s = state();
    // An undo, another selection or an edit from elsewhere ends it with the camera as it is then.
    if (it == nullptr || doc()->revision() != s_flight.revision || s.selection != std::vector<std::string>{it->key}) {
        s_flight = {};
        return;
    }
    const std::optional<CameraPose> pose = camera_pose(*it);
    if (!pose) {
        s_flight = {};
        return;
    }
    const CameraShotView view = editor_view();
    CameraPose shown = at_view(s_flight.from, view);
    if (!same_view(view, s_flight.seen)) {
        put(s_flight.key, shown, "fly camera", s_flight.gesture);
        s_flight.seen = view;
        s_flight.moved = true;
        s_flight.revision = doc()->revision();
    }
    draw_flight(shown);
}

Result<void> camera_tool(const std::string& key, const std::string& name, double value,
                         const std::optional<me::Vec3>& point) {
    using R = Result<void>;
    const me::Item* it = camera_of(key);
    if (it == nullptr) return R::fail("no camera zone " + key);
    if (it->detail == "path" && it->outline.size() >= 2)
        for (const char* shape : {"straighten", "level_heights", "even_spacing", "reverse", "extend"})
            if (name == shape) return shape_path(*it, name);
    if (name == "rail_x" || name == "rail_z" || name == "rail_point") return shape_rail(*it, name);
    std::optional<CameraPose> pose = camera_pose(*it);
    if (!pose) return R::fail("this camera has no place of its own: it goes where the character goes");
    if (name == "exact") return camera_make_exact(*it);
    if (name == "fly") {
        camera_flight_start(key);
        return R::ok();
    }
    if (name == "copy") {
        s_copied = pose;
        return R::ok();
    }
    if (name == "see") {
        double yaw = 0.0, pitch = 0.0;
        camera_angles(&yaw, &pitch);
        place_camera(v3(pose->eye), pose->turns ? pose->turn : yaw, pose->turns ? -pose->tilt : pitch);
        return R::ok();
    }
    const bool moves = name == "place" || name == "view" || name == "paste" || name == "raise";
    if (moves && !pose->places) return R::fail("this camera has no place of its own");
    if (name == "place") {
        if (!point) return R::fail("give the point");
        pose = moved(*pose, *point);
    } else if (name == "raise") {
        pose = moved(*pose, {pose->eye[0], pose->eye[1] - value, pose->eye[2]});
    } else if (name == "view") {
        pose = at_view(*pose, editor_view());
    } else if (name == "paste") {
        if (!s_copied) return R::fail("no camera is copied");
        pose = moved(*pose, s_copied->eye);
        if (pose->turns && s_copied->turns) turned(&*pose, s_copied->turn, s_copied->tilt);
        if (pose->lens > 0.0 && s_copied->lens > 0.0) pose->lens = s_copied->lens;
    } else if (name == "lens") {
        if (pose->lens <= 0.0) return R::fail("the lens of this camera is the game's: give it exact angles first");
        pose->lens = lens_projection(value);
    } else if (!pose->turns) {
        return R::fail("this camera turns by itself");
    } else if (name == "level") {
        turned(&*pose, pose->turn, 0.0);
    } else if (name == "turn") {
        turned(&*pose, value, pose->tilt);
    } else if (name == "turn_by") {
        turned(&*pose, pose->turn + value, pose->tilt);
    } else if (name == "tilt") {
        turned(&*pose, pose->turn, value);
    } else if (name == "square") {
        turned(&*pose, std::round(pose->turn / 90.0) * 90.0, pose->tilt);
    } else if (name == "look_at") {
        if (!point) return R::fail("give the point");
        camera_pose_look(&*pose, *point);
        pose->turned = true;
    } else {
        return R::fail("no camera tool '" + name + "'");
    }
    return camera_pose_put(key, *pose, name.c_str(), 0);
}

void camera_tool_rows(const me::Item& it) {
    const std::optional<CameraPose> pose = camera_pose(it);
    const bool path = it.detail == "path", box = pose && pose->box.has_value();
    if (!pose || !style::section("Camera tools", true, Icon::Camera)) return;
    const std::string key = it.key;
    const auto act = [&key](const char* name, double value = 0.0, const std::optional<me::Vec3>& point = {}) {
        if (const Result<void> done = camera_tool(key, name, value, point); !done) tell_failed(done.error());
    };
    static constexpr style::Segment kHolds[] = {
        {"Camera", Icon::Camera, nullptr, "The arrows (2) and the rings (3) hold the camera; its ground stays."},
        {"Zone", Icon::Room, nullptr, "They hold the ground and the camera together."}};
    if (const int hit = style::choice_row("Handles", kHolds, s_tools.whole ? 1 : 0,
                                          "What the Move and Rotate tools take in the picture.");
        hit >= 0)
        s_tools.whole = hit == 1;

    const bool flying = camera_flying();
    if (pose->places) {
        if (style::button(flying ? "Keep it here###fly" : "Fly as the camera###fly",
                          {.weight = style::Weight::Primary,
                           .icon = flying ? Icon::Camera : Icon::Play,
                           .key = flying ? "Enter" : nullptr,
                           .tip = "Your view becomes the camera: fly to the picture you want. The pink frame is what the "
                                  "shot holds. Enter keeps it, Esc puts the camera back; one step of the undo list.",
                           .width = -1.0f,
                           .on = flying})) {
            if (flying)
                (void)camera_flight_end(true);
            else
                camera_flight_start(key);
        }
        if (style::flow("See through it", {.icon = Icon::View, .tip = "Puts your view where the camera is."}, true))
            act("see");
        if (style::flow("Put it at my view", {.icon = Icon::Focus, .tip = "The camera comes to your view."})) act("view");
        if (style::flow("Copy", {.icon = Icon::Copy, .tip = "The place, the angles and the lens of this camera."}))
            act("copy");
        if (style::flow("Paste", {.icon = Icon::Paste,
                                  .tip = "The copied place, angles and lens on this camera.",
                                  .blocked = s_copied ? nullptr : "Copy a camera first."}))
            act("paste");
        me::Vec3 eye = pose->eye;
        const bool changed = style::vector_row(path ? "Point" : "Place", eye.data(), 3, 0.05f, "%.2f", false, 0,
                                               "Where the camera stands, metres; y grows downwards.");
        if (ImGui::IsItemActivated()) s_row_gesture = next_gesture();
        if (changed) put(key, moved(*pose, eye), "move camera", s_row_gesture);
        if (pose->aims)
            (void)style::check_row("Move keeps the angle", &s_tools.keep_angle,
                                   "On: the camera is moved and looks the same way. Off: it keeps looking at its point.");
    }
    if (pose->turns) {
        CameraPose to = *pose;
        const float speed = pose->coarse ? 1.4f : 0.25f;
        const char* const tip = pose->coarse ? "In steps of 1.4 degrees, as the game's zones hold them; \"Exact angles "
                                               "and lens\" below takes any."
                                             : "0 looks to +z, 90 to +x; the tilt: plus looks up, 0 is the level horizon.";
        bool changed = style::number_row("Turn", &to.turn, speed, "%.1f\xC2\xB0", tip);
        if (ImGui::IsItemActivated()) s_row_gesture = next_gesture();
        changed = style::number_row("Tilt", &to.tilt, speed, "%.1f\xC2\xB0", tip) || changed;
        if (ImGui::IsItemActivated()) s_row_gesture = next_gesture();
        if (changed) {
            turned(&to, to.turn, to.tilt);
            put(key, to, "turn camera", s_row_gesture);
        }
        if (style::flow("Level horizon",
                        {.tip = "The tilt goes back to 0: the camera looks straight ahead.",
                         .blocked = std::abs(pose->tilt) < 0.05 ? "It is level." : nullptr},
                        true))
            act("level");
        if (style::flow("Square", {.tip = "The turn goes to the nearest of 0, 90, 180 and 270 degrees."})) act("square");
        if (style::flow("-15\xC2\xB0")) act("turn_by", -15.0);
        if (style::flow("+15\xC2\xB0")) act("turn_by", 15.0);
        if (style::flow("Turn back", {.tip = "Half a turn: it looks the opposite way."})) act("turn_by", 180.0);

        style::row("Look at", "The camera turns to the thing once.");
        const bool ground = it.points.size() == 2;
        if (style::button("Its ground", {.tip = "A character's height over the middle of the zone.",
                                         .blocked = ground ? nullptr : "The zone has no ground of its own."})) {
            const double x = (it.points[0][0] + it.points[1][0]) * 0.5, z = (it.points[0][1] + it.points[1][1]) * 0.5;
            act("look_at", 0.0, me::Vec3{x, ground_height(x, z).value_or(0.0) - 1.0, z});
        }
        const Pick& pick = last_pick();
        if (style::flow("Clicked point", {.blocked = pick.hit ? nullptr : "Click a point of the world first."}))
            act("look_at", 0.0, a3(pick.point));
    }
    if (pose->lens > 0.0) {
        double degrees = lens_degrees(pose->lens);
        const bool changed = style::number_row("Angle of view", &degrees, 0.25f, "%.1f\xC2\xB0",
                                               "How wide the picture is; the game's is 71. Smaller comes closer.");
        if (ImGui::IsItemActivated()) s_row_gesture = next_gesture();
        if (changed) {
            CameraPose to = *pose;
            to.lens = lens_projection(degrees);
            put(key, to, "camera lens", s_row_gesture);
        }
        bool first = true;
        for (const LensChoice& lens : kLenses) {
            if (style::flow(lens.name, {.on = std::abs(degrees - lens.degrees) < 0.6}, first)) act("lens", lens.degrees);
            first = false;
        }
    } else if (pose->turns) {
        if (style::button("Exact angles and lens",
                          {.tip = "The shot becomes a fixed camera of the mod: the same picture, but any angle and any "
                                  "lens. The game keeps the character inside its picture.",
                           .width = -1.0f}))
            act("exact");
    }
    if (box) {
        const std::array<double, 4>& b = *pose->box;
        const bool x = b[0] != b[1], z = b[2] != b[3];
        static constexpr style::Segment kRails[] = {
            {"Along X", Icon::Nothing, nullptr, "The camera rides a line from west to east."},
            {"Along Z", Icon::Nothing, nullptr, "The camera rides a line from south to north."},
            {"One place", Icon::Nothing, nullptr, "The camera stands at the middle of its box."}};
        const int now = x && !z ? 0 : z && !x ? 1 : !x && !z ? 2 : -1;
        if (const int hit = style::choice_row("Rail", kRails, now, "The line the camera may ride."); hit >= 0)
            act(hit == 0 ? "rail_x" : hit == 1 ? "rail_z" : "rail_point");
        if (now == 0 || now == 1) {
            double length = now == 0 ? b[1] - b[0] : b[3] - b[2];
            const bool changed = style::number_row("Rail length", &length, 0.05f, "%.2f m");
            if (ImGui::IsItemActivated()) s_row_gesture = next_gesture();
            if (changed) {
                CameraPose to = *pose;
                const std::size_t lo = now == 0 ? 0 : 2;
                const double middle = (b[lo] + b[lo + 1]) * 0.5, half = std::clamp(length, 0.25, 400.0) * 0.5;
                (*to.box)[lo] = middle - half, (*to.box)[lo + 1] = middle + half;
                put(key, to, "rail length", s_row_gesture);
            }
        }
    }
    if (path) {
        if (style::flow("Straighten", {.tip = "The points go onto the line between the two ends."}, true)) act("straighten");
        if (style::flow("Same height", {.tip = "Every point goes to the mean height."})) act("level_heights");
        if (style::flow("Even steps", {.tip = "The points are spread evenly along the line."})) act("even_spacing");
        if (style::flow("Reverse", {.tip = "The first point becomes the last: \"Behind him\" follows the other way."}))
            act("reverse");
        if (style::flow("Longer", {.icon = Icon::Add, .tip = "One more point, two metres past the end."})) act("extend");
    }
}

}  // namespace sh::tools::mapedit
