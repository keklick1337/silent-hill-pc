// SPDX-License-Identifier: GPL-3.0-or-later
//
// The map editor's "Camera view" window: the picture of the game's camera beside the editor's own view, in the
// editor's own process and of the editor's own scene. The camera is a second rig of the game's camera rules
// (engine/camera/preview_camera.h) fed the player's marker instead of a player, stepped thirty times a second by a
// clock of its own; the picture is the frame the editor has just drawn, drawn once more from that camera by the
// off-screen scene renderer after the present, with the character posed as the model viewer poses one. Nothing of
// the game is run, moved or drawn for it, and the editor's view, its pacing and its frames are not touched. What the
// editor shows is what the picture shows: an edit, saved or not, is in the next picture. The same window plays a
// sequence of script shots frame by frame and shows the recorded walk of the Cameras tab.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <deque>
#include <fstream>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include "engine/camera/preview_camera.h"
#include "engine/chara/chara_library.h"
#include "engine/chara/runtime/chara_data.h"
#include "engine/chara/runtime/chara_models.h"
#include "engine/devtools/free_camera_api.h"
#include "engine/game_state/game_state.h"
#include "engine/log/sh_log.h"
#include "engine/maps/map_runtime.h"
#include "features/tools/editor_style.h"
#include "features/tools/asset_views.h"
#include "features/tools/flow.h"
#include "features/tools/map_editor_internal.h"
#include "features/tools/tools_internal.h"
#include "formats/common/json.h"
#include "render/gpu/offscreen_scene.h"
#include "render/scene/area_cells.h"
#include "render/scene/scene.h"

namespace sh::tools::mapedit {

namespace {

namespace gs = sh::game_state;
namespace cam = sh::camera;
namespace json = sh::json;

constexpr double kPi = std::numbers::pi;
constexpr double kGameFrame = 1.0 / 30.0;
constexpr std::int32_t kGameFrameQ12 = 136;  // a thirtieth of a second, as the game counts it
constexpr double kCellMetres = 40.0;
// How far from the preview's camera a cell or an object is still drawn: past the fog of every map, and as far as
// the game's own window of cells reaches around the player.
constexpr double kSeenMetres = 45.0;
constexpr int kMinSide = 64, kMaxWidth = 1920, kMaxHeight = 1080;
constexpr double kWalkSpeed = 1.5, kRunSpeed = 3.6, kTurnSpeed = 150.0;  // metres and degrees a second
constexpr Color kGameCamera{0.3f, 0.9f, 1.0f, 1.0f};
constexpr Color kTrail{0.3f, 0.9f, 1.0f, 0.55f};
constexpr Color kFigure{1.0f, 0.35f, 0.75f, 1.0f};
constexpr Color kZoneInForce{0.4f, 1.0f, 0.5f, 1.0f};
constexpr Color kAxisX{1.0f, 0.3f, 0.3f, 1.0f}, kAxisZ{0.35f, 0.5f, 1.0f, 1.0f}, kLevelKnob{1.0f, 0.9f, 0.2f, 1.0f};
// The player's name among the selection: not a thing of the document, never saved and never a step of the undo list.
constexpr const char* kPlayerKey = "player:preview";
constexpr double kMarkerHalf = 0.2, kMarkerTall = 1.8;

// A shot of the sequence and how the camera comes to it from the one before.
struct Step {
    CameraShotView shot;
    float seconds = 2.0f;
    int ease = 2;  // 0 cut, 1 even, 2 smooth, 3 slow start, 4 slow end
};

// The shapes of the picture offered, as a width over a height; 0: the window's own shape.
struct Aspect {
    const char* name;
    double ratio;
};
constexpr Aspect kAspects[] = {{"The window's shape", 0.0},
                               {"4:3 (the original)", 4.0 / 3.0},
                               {"16:9", 16.0 / 9.0},
                               {"16:10", 16.0 / 10.0},
                               {"21:9", 21.0 / 9.0},
                               {"3:2", 3.0 / 2.0},
                               {"20:9 (phone)", 20.0 / 9.0},
                               {"19.5:9 (phone)", 19.5 / 9.0},
                               {"custom", -1.0}};
constexpr int kAspectCount = static_cast<int>(sizeof(kAspects) / sizeof(kAspects[0]));
struct View {
    int drawn_at = -10;  // the UI frame the window was drawn in last
    double drawn_time = -100.0;
    bool focused = false;
    int source = 0;  // 0 the figure and the game's camera, 1 the sequence of shots, 2 the recorded walk
    int ask_source = -1;

    bool has_figure = false;
    // A put asked while the window was not yet up (the Cameras tab's "Test this zone"): where he starts.
    std::optional<std::pair<me::Vec3, double>> early_put;
    me::Vec3 at{}, put{};  // where the figure is, and where he was put last
    double facing = 0.0;
    bool moved = false, jumped = false;
    int grab = 0;  // 1 the yellow knob (over the ground), 2 and 3 the x and z arrows, 4 the ring, 5 a click's drag
    me::Vec3 grab_at{}, grab_from{};
    double grab_start = 0.0, grab_facing = 0.0;
    bool marker = true;        // the pink box that stands for the player in the editor's view
    bool click_puts = false;   // a left click on the ground puts the player there
    bool face_travel = false;  // a click turns him the way he came from his last place
    std::string said;          // what the status line was told about his place

    // The preview: its camera, its clock, and what the window asks of it.
    cam::PreviewCamera* camera = nullptr;
    bool placed = false;    // the camera stands for this player
    double clock = 0.0;     // seconds not yet stepped
    me::Vec3 stepped_at{};  // where he was at the last camera frame
    double stepped_facing = 0.0;
    double speed = 0.0;        // metres a second, of the last camera frame
    double pose_time = 0.0;    // seconds of the clip he is posed in
    std::uint32_t frames = 0;  // camera frames stepped
    int lens = 0;              // the camera's projection distance
    bool paused = false;
    std::uint32_t steps = 0;  // single camera frames asked for
    int aspect = 1;           // an index of kAspects
    float custom_w = 16.0f, custom_h = 9.0f;
    int size_mode = 0;   // 0 up to 640x480, 1 as large as it is shown, 2 half of that
    bool clear = false;  // flat light: no darkness
    bool safe = false;   // the 4:3 frame and the title-safe frame over the picture
    bool stats = false;
    int ask_w = 0, ask_h = 0;  // the picture's size as the window wants it

    CameraShotView shot;  // what the picture is taken from
    std::string zone;
    std::deque<me::Vec3> trail;
    sh::tools::assets::Picture picture;
    int picture_w = 0, picture_h = 0;
    bool want = false, listening = false;
    std::string pose_problem;  // why the character is not in the picture
    std::string save_path;
    // The picture is shown from the device. Its pixels are read (a wait for the device) only for a scripted run's
    // hash and for a saved picture.
    bool read_back = false;
    std::uint64_t shown_serial = 0, await_serial = 0;
    // What the last picture was asked for, to ask again only when something differs.
    std::uint32_t asked_revision = ~0u;
    const me::Document* asked_of = nullptr;
    std::uint32_t asked_frames = ~0u;
    int asked_w = 0, asked_h = 0;
    bool asked_clear = false;
    scene::Camera asked_camera;
    // How long a change takes to show: when it was made, and the delay to the next picture that differs.
    double changed_at = -1.0, latency_ms = 0.0;
    double cost_ms = 0.0;  // the last picture's frame copied and cut down to what its camera sees
    double show_ms = 0.0;  // the last picture taken and handed to the overlay
    // A scripted run's proof: pictures shown, how many differed from the one before, pictures a second.
    int pictures = 0, picture_changes = 0;
    std::uint64_t picture_hash = 0;
    double rate_from = 0.0, picture_fps = 0.0;
    int rate_pictures = 0;

    std::vector<Step> steps_list;
    double time = 0.0;
    bool playing = false, loop = false;
    int moment = 0, moment_put = -1;
};

View& view() {
    static View* v = new View;  // its texture goes with the device, not at static destruction
    return *v;
}

bool active() { return ImGui::GetFrameCount() - view().drawn_at <= 1; }

// World (metres; x right, y down, z forward) to the scene's view space (256 a metre) for a shot.
scene::Camera scene_camera(const CameraShotView& shot) {
    const double yaw = shot.yaw * kPi / 180.0, pitch = shot.pitch * kPi / 180.0;
    const std::array<double, 3> f{std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    const std::array<double, 3> r{std::cos(yaw), 0.0, -std::sin(yaw)};
    const std::array<double, 3> d{f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0]};
    scene::Camera c;
    c.rot = {r[0], r[1], r[2], d[0], d[1], d[2], f[0], f[1], f[2]};
    for (int i = 0; i < 3; ++i) {
        const std::size_t row = static_cast<std::size_t>(i) * 3;
        c.trans[static_cast<std::size_t>(i)] =
            -(c.rot[row] * shot.eye[0] + c.rot[row + 1] * shot.eye[1] + c.rot[row + 2] * shot.eye[2]) * 256.0;
    }
    return c;
}

double eased(int ease, double u) {
    switch (ease) {
        case 0:
            return 1.0;
        case 2:
            return u * u * (3.0 - 2.0 * u);
        case 3:
            return u * u;
        case 4:
            return 1.0 - (1.0 - u) * (1.0 - u);
        default:
            return u;
    }
}

double sequence_length() {
    double total = 0.0;
    const std::vector<Step>& steps = view().steps_list;
    for (std::size_t i = 1; i < steps.size(); ++i) total += steps[i].seconds;
    return total;
}

CameraShotView sequence_at(double time, int* step_out = nullptr) {
    const std::vector<Step>& steps = view().steps_list;
    if (steps.empty()) return view().shot;
    double from = 0.0;
    for (std::size_t i = 1; i < steps.size(); ++i) {
        const double span = std::max(0.01, static_cast<double>(steps[i].seconds));
        if (time < from + span || i + 1 == steps.size()) {
            const double e = eased(steps[i].ease, std::clamp((time - from) / span, 0.0, 1.0));
            const CameraShotView& a = steps[i - 1].shot;
            const CameraShotView& b = steps[i].shot;
            const double turn = std::fmod(b.yaw - a.yaw + 540.0, 360.0) - 180.0;
            if (step_out) *step_out = static_cast<int>(i);
            return {{a.eye[0] + (b.eye[0] - a.eye[0]) * e, a.eye[1] + (b.eye[1] - a.eye[1]) * e,
                     a.eye[2] + (b.eye[2] - a.eye[2]) * e},
                    a.yaw + turn * e,
                    a.pitch + (b.pitch - a.pitch) * e};
        }
        from += span;
    }
    if (step_out) *step_out = 0;
    return steps[0].shot;
}

std::string sequence_lua() {
    const std::vector<Step>& steps = view().steps_list;
    std::string out = "-- a sequence of " + std::to_string(steps.size()) + " shots from the map editor\n";
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const Step& step = steps[i];
        char line[512];
        if (i == 0 || step.ease == 0) {
            std::snprintf(line, sizeof line, "-- shot %zu, at once\n%s", i + 1,
                          camera_shot_lua(step.shot, true).c_str());
        } else {
            const me::Vec3& a = steps[i - 1].shot.eye;
            const me::Vec3& b = step.shot.eye;
            const double seconds = std::max(0.01, static_cast<double>(step.seconds));
            const int speed = static_cast<int>(std::hypot(b[0] - a[0], b[1] - a[1], b[2] - a[2]) / seconds * 4096.0);
            const double yaw = step.shot.yaw * kPi / 180.0, pitch = step.shot.pitch * kPi / 180.0;
            std::snprintf(line, sizeof line,
                          "-- shot %zu: the camera travels to it in about %.1f s (wait that long before the next)\n"
                          "sh.camera.position(nil, %.2f, %.2f, %.2f, 0, 0, %d, %d, false)\n"
                          "sh.camera.look_at(nil, %.2f, %.2f, %.2f, 0, 0, 0, 0, false)\n",
                          i + 1, seconds, b[0], b[1], b[2], speed, speed, b[0] + std::sin(yaw) * std::cos(pitch) * 4.0,
                          b[1] + std::sin(pitch) * 4.0, b[2] + std::cos(yaw) * std::cos(pitch) * 4.0);
        }
        out += line;
    }
    out += "-- and back to the game's camera: sh.camera.auto_return(false)\n";
    return out;
}

CameraShotView editor_shot() {
    CameraShotView shot;
    const Vec3 eye = camera_position();
    shot.eye = {eye.x, eye.y, eye.z};
    camera_angles(&shot.yaw, &shot.pitch);
    return shot;
}

void step_frames(int frames) {
    View& s = view();
    s.playing = false;
    const double total = sequence_length();
    s.time = std::clamp((std::round(s.time * 30.0) + frames) / 30.0, 0.0, total);
}

void figure_rows() {
    View& s = view();
    char text[128];
    std::snprintf(text, sizeof(text), "Player %.2f, %.2f, facing %.0f\xC2\xB0;  camera %.2f %.2f %.2f", s.at[0],
                  s.at[2], s.facing, s.shot.eye[0], s.shot.eye[1], s.shot.eye[2]);
    {
        const style::Font mono(style::Face::Mono);
        style::note("%s", text);
    }
    style::checkbox("Player marker", &s.marker);
    style::item_tip(
        "The pink box in the picture of the map: click it and drag it with Move; the middle button puts the "
        "player where it clicks.");
    flow_checkbox("Click moves him");
    style::checkbox("Click moves him", &s.click_puts);
    style::item_tip("F7. A left click on the ground puts the player there at once and a drag turns him.");
    flow_checkbox("Faces the way he came");
    style::checkbox("Faces the way he came", &s.face_travel);
}

void sequence_rows() {
    View& s = view();
    if (style::flow("Add this view", {.icon = Icon::Add, .tip = "The editor's view as the next shot."}, true))
        s.steps_list.push_back({editor_shot(), 2.0f, 2});
    CameraShotView a, b;
    const bool both = camera_script_shot(0, &a) && camera_script_shot(1, &b);
    if (style::flow("Shots A and B",
                    {.tip = "The two shots of the Cameras panel, in place of the list.",
                     .blocked = both ? nullptr : "Take shot A and shot B in the Cameras panel first."})) {
        s.steps_list = {{a, 0.0f, 0}, {b, 3.0f, 2}};
        s.time = 0.0;
    }
    if (style::flow("Copy as Lua", {.icon = Icon::Copy,
                                    .tip = "The whole sequence, ready for a handler.",
                                    .blocked = s.steps_list.empty() ? "Add a shot first." : nullptr})) {
        copy_to_clipboard(sequence_lua());
        state().status = "the sequence of " + std::to_string(s.steps_list.size()) + " shots is copied as Lua";
    }
    int shown = 0;
    (void)sequence_at(s.time, &shown);
    for (std::size_t i = 0; i < s.steps_list.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        Step& step = s.steps_list[i];
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(style::vec(static_cast<int>(i) == shown ? style::kAccentHover : style::kSecondary), "%zu",
                           i + 1);
        ImGui::SameLine(style::px(30));
        if (style::icon_button("##fly", Icon::Focus, false, "Fly my view there"))
            place_camera({step.shot.eye[0], step.shot.eye[1], step.shot.eye[2]}, step.shot.yaw, step.shot.pitch);
        ImGui::SameLine(0.0f, 0.0f);
        if (style::icon_button("##take", Icon::Camera, false, "Take this view for the shot")) step.shot = editor_shot();
        if (i > 0) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(style::px(64));
            ImGui::DragFloat("##seconds", &step.seconds, 0.05f, 0.1f, 60.0f, "%.1f s");
            style::item_tip("How long the way to this shot takes.");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(style::px(100));
            ImGui::Combo("##ease", &step.ease, "Cut\0Even\0Smooth\0Slow start\0Slow end\0");
        }
        ImGui::SameLine();
        const bool gone = style::icon_button("##gone", Icon::Close, false, "Delete the shot");
        ImGui::PopID();
        if (gone) {
            s.steps_list.erase(s.steps_list.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    }
    const double total = sequence_length();
    if (style::flow(s.playing ? "Pause###seq" : "Play###seq", {.icon = Icon::Play}, true)) {
        s.playing = !s.playing;
        if (s.playing && s.time >= total) s.time = 0.0;
    }
    if (style::flow("Start", {.tip = "Back to the first frame."})) step_frames(-1000000);
    same_line_if_fits(ImGui::GetFrameHeight());
    if (style::icon_button("##back", Icon::Left, false, "A frame back")) step_frames(-1);
    ImGui::SameLine(0.0f, 0.0f);
    if (style::icon_button("##on", Icon::Right, false, "A frame on")) step_frames(1);
    flow_checkbox("Loop");
    style::checkbox("Loop", &s.loop);
    int frame = static_cast<int>(std::lround(s.time * 30.0));
    const int frames = static_cast<int>(std::lround(total * 30.0));
    char words[64];
    std::snprintf(words, sizeof(words), "Frame %%d of %d, %.2f of %.2f s", frames, s.time, total);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderInt("##scrub", &frame, 0, std::max(frames, 1), words)) {
        s.playing = false;
        s.time = frame / 30.0;
    }
    style::item_tip("Thirty game frames a second.");
}

void walk_rows() {
    View& s = view();
    const int size = camera_walk_size();
    if (size == 0) {
        if (style::empty_state("No walk is recorded. Draw the line of the walk in the Cameras panel, then come back.",
                               "Open Cameras", Icon::Camera))
            show_panel("mapedit.cameras");
        return;
    }
    s.moment = std::clamp(s.moment, 0, size - 1);
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::SliderInt("##walkmoment", &s.moment, 0, size - 1, "Moment %d");
    // Where the zone in force changes along the walk: a mark on the slider.
    const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    me::Vec3 at{};
    CameraShotView shot;
    std::string zone, last;
    for (int i = 0; i < size; ++i) {
        (void)camera_walk_frame(i, &at, &shot, &zone);
        if (i > 0 && zone != last) {
            const float x = lo.x + (hi.x - lo.x) * static_cast<float>(i) / static_cast<float>(std::max(size - 1, 1));
            ImGui::GetWindowDrawList()->AddLine(ImVec2(x, lo.y), ImVec2(x, hi.y), style::kDanger, style::px(2));
        }
        last = zone;
    }
    style::note("Red marks: the zone in force changes there.");
}

void window_keys() {
    View& s = view();
    const ImGuiIO& io = ImGui::GetIO();
    if (!s.focused || s.source != 0 || io.WantTextInput) return;
    const double dt = std::min(static_cast<double>(io.DeltaTime), 0.1);
    const double turn =
        (ImGui::IsKeyDown(ImGuiKey_RightArrow) ? 1.0 : 0.0) - (ImGui::IsKeyDown(ImGuiKey_LeftArrow) ? 1.0 : 0.0);
    const double go =
        (ImGui::IsKeyDown(ImGuiKey_UpArrow) ? 1.0 : 0.0) - (ImGui::IsKeyDown(ImGuiKey_DownArrow) ? 0.6 : 0.0);
    if (turn == 0.0 && go == 0.0) return;
    s.facing = std::fmod(s.facing + turn * kTurnSpeed * dt + 360.0, 360.0);
    const double far = go * (io.KeyShift ? kRunSpeed : kWalkSpeed) * dt, yaw = s.facing * kPi / 180.0;
    s.at[0] += std::sin(yaw) * far;
    s.at[2] += std::cos(yaw) * far;
    s.moved = true;
}

bool player_selected() {
    const std::vector<std::string>& sel = state().selection;
    return std::find(sel.begin(), sel.end(), std::string(kPlayerKey)) != sel.end();
}

// The marker's box about the player: wider and taller from far, so that it can always be found and clicked.
struct MarkerBox {
    double half = kMarkerHalf, tall = kMarkerTall, y = 0.0;
};

MarkerBox marker_box() {
    const View& s = view();
    MarkerBox box;
    box.y = ground_height(s.at[0], s.at[2]).value_or(s.at[1]);
    const Vec3 eye = camera_position();
    const double far = std::hypot(eye.x - s.at[0], eye.y - box.y, eye.z - s.at[2]);
    const double grow = std::max(1.0, far / 30.0);
    box.half *= grow;
    box.tall *= grow;
    return box;
}

// How far along the ray it meets the pink box; below 0: it does not.
double ray_meets_marker(const Pick& pick) {
    const View& s = view();
    const MarkerBox box = marker_box();
    const double lo[3] = {s.at[0] - box.half, box.y - box.tall, s.at[2] - box.half};
    const double hi[3] = {s.at[0] + box.half, box.y, s.at[2] + box.half};
    const double o[3] = {pick.ray_origin.x, pick.ray_origin.y, pick.ray_origin.z};
    const double dir[3] = {pick.ray_dir.x, pick.ray_dir.y, pick.ray_dir.z};
    double near = 0.0, far = 1e9;
    for (int i = 0; i < 3; ++i) {
        if (std::abs(dir[i]) < 1e-9) {
            if (o[i] < lo[i] || o[i] > hi[i]) return -1.0;
            continue;
        }
        double a = (lo[i] - o[i]) / dir[i], b = (hi[i] - o[i]) / dir[i];
        if (a > b) std::swap(a, b);
        near = std::max(near, a);
        far = std::min(far, b);
    }
    return near <= far ? near : -1.0;
}

// The pink box, and with it selected the handles of the tool in hand: Move's two level arrows and its yellow knob
// (the player stays on the floor, so there is no upright arrow), Rotate's level ring for the way he faces.
bool marker_and_gizmo(Draw3D& d) {
    View& s = view();
    const State& st = state();
    const MarkerBox box = marker_box();
    const bool chosen = player_selected();
    const double x = s.at[0], z = s.at[2], top = box.y - box.tall;
    Color fill = kFigure;
    fill.g = 0.35f + 0.5f * pulse();
    fill.a = chosen ? 0.75f : 0.55f;
    const double xs[4] = {x - box.half, x + box.half, x + box.half, x - box.half};
    const double zs[4] = {z - box.half, z - box.half, z + box.half, z + box.half};
    for (int i = 0; i < 4; ++i) {
        const int n = (i + 1) % 4;
        fill_polygon({{xs[i], box.y, zs[i]}, {xs[n], box.y, zs[n]}, {xs[n], top, zs[n]}, {xs[i], top, zs[i]}}, fill);
        d.line({xs[i], box.y, zs[i]}, {xs[i], top, zs[i]}, chosen ? selected_color() : kFigure, chosen ? 2.5f : 1.5f);
        d.line({xs[i], top, zs[i]}, {xs[n], top, zs[n]}, chosen ? selected_color() : kFigure, chosen ? 2.5f : 1.5f);
    }
    const double yaw = s.facing * kPi / 180.0, tick = box.half * 3.5;
    d.line({x, box.y, z}, {x + std::sin(yaw) * tick, box.y, z + std::cos(yaw) * tick}, kFigure, 3.0f);
    d.label({x, top, z}, "player (camera preview)", kFigure, {0.0, chosen, false});

    const ImGuiIO& io = ImGui::GetIO();
    if (s.grab != 0) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            s.grab = 0;
            return true;
        }
        if (s.grab == 1 || s.grab == 5) {
            if (const std::optional<me::Vec3> p = pointer_on_level(s.grab_at[1])) {
                if (s.grab == 1) {
                    s.at[0] = s.grab_from[0] + snap_length((*p)[0] - s.grab_at[0]);
                    s.at[2] = s.grab_from[2] + snap_length((*p)[2] - s.grab_at[2]);
                    s.moved = true;
                } else if (std::hypot((*p)[0] - s.at[0], (*p)[2] - s.at[2]) > 0.3) {
                    // A click that became a drag: he faces where the pointer went.
                    s.facing = std::fmod(std::atan2((*p)[0] - s.at[0], (*p)[2] - s.at[2]) * 180.0 / kPi + 360.0, 360.0);
                    s.moved = true;
                }
            }
        } else if (s.grab == 2 || s.grab == 3) {
            const me::Vec3 axis = s.grab == 2 ? me::Vec3{1, 0, 0} : me::Vec3{0, 0, 1};
            if (const std::optional<double> t = pointer_on_axis(s.grab_from, axis)) {
                const double by = snap_length(*t - s.grab_start);
                s.at[0] = s.grab_from[0] + axis[0] * by;
                s.at[2] = s.grab_from[2] + axis[2] * by;
                s.moved = true;
            }
        } else if (s.grab == 4) {
            if (const std::optional<me::Vec3> p = pointer_on_level(s.grab_at[1])) {
                const double now = std::atan2((*p)[0] - s.at[0], (*p)[2] - s.at[2]) * 180.0 / kPi;
                s.facing =
                    std::fmod(s.grab_facing + snap_angle(std::remainder(now - s.grab_start, 360.0)) + 720.0, 360.0);
                s.moved = true;
            }
        }
        return true;
    }
    if (!chosen || st.element != Element::Object) return false;
    const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse && !io.KeyAlt;
    const me::Vec3 pivot{x, box.y, z};
    const Vec3 eye = camera_position();
    const double reach = std::max(0.4, std::hypot(eye.x - x, eye.y - box.y, eye.z - z) * 0.16);
    const auto take = [&](int grab) {
        s.grab = grab;
        s.grab_from = pivot;
        s.grab_at = pointer_on_level(box.y).value_or(pivot);
        s.grab_facing = s.facing;
    };
    if (st.tool == Tool::Rotate) {
        d.ring({x, box.y, z}, {1, 0, 0}, {0, 0, 1}, reach, kLevelKnob, 48, 2.5f);
        const std::optional<me::Vec3> p = pointer_on_level(box.y);
        if (click && p && std::abs(std::hypot((*p)[0] - x, (*p)[2] - z) - reach) < reach * 0.15) {
            take(4);
            s.grab_start = std::atan2((*p)[0] - x, (*p)[2] - z) * 180.0 / kPi;
            return true;
        }
        return false;
    }
    const Vec3 end_x{x + reach, box.y, z}, end_z{x, box.y, z + reach}, mid{x, box.y, z};
    d.line(mid, end_x, kAxisX, 3.0f);
    d.knob(end_x, 7.0f, kAxisX);
    d.line(mid, end_z, kAxisZ, 3.0f);
    d.knob(end_z, 7.0f, kAxisZ);
    d.knob(mid, 8.0f, kLevelKnob);
    if (!click) return false;
    if (near_pointer(mid, 11.0f)) {
        take(1);
    } else if (near_pointer(end_x, 11.0f) || near_pointer_line({x + reach * 0.25, box.y, z}, end_x, 6.0f)) {
        take(2);
        s.grab_start = pointer_on_axis(pivot, {1, 0, 0}).value_or(reach);
    } else if (near_pointer(end_z, 11.0f) || near_pointer_line({x, box.y, z + reach * 0.25}, end_z, 6.0f)) {
        take(3);
        s.grab_start = pointer_on_axis(pivot, {0, 0, 1}).value_or(reach);
    }
    return s.grab != 0;
}

// --- the preview: the game's camera rules on the editor's data, and the editor's frame drawn once more ---

std::int16_t angle_units(double degrees) {
    return static_cast<std::int16_t>(std::lround(degrees / 360.0 * 4096.0) & 0xFFF);
}

cam::PreviewSubject subject_now() {
    const View& s = view();
    cam::PreviewSubject who;
    const double y = ground_height(s.at[0], s.at[2]).value_or(s.at[1]);
    who.position = {q12(s.at[0]), q12(y), q12(s.at[2])};
    who.yaw = angle_units(s.facing);
    return who;
}

std::string zone_name(int road) {
    if (road < 0) return "no zone: the engine's follow camera";
    if (const sh::maps::ModCameraInfo* mod = sh::maps::map_runtime().mod_camera_at(road)) return mod->id;
    return "the map's zone " + std::to_string(road);
}

// One frame of the camera: the player as he is now, with the speed and the turn of his way since the last one.
void step_camera() {
    View& s = view();
    cam::PreviewSubject who = subject_now();
    const double dx = s.at[0] - s.stepped_at[0], dz = s.at[2] - s.stepped_at[2];
    s.speed = std::hypot(dx, dz) / kGameFrame;
    if (s.speed > 0.01) {
        who.move_speed = q12(std::min(s.speed, 8.0));
        who.heading = angle_units(std::atan2(dx, dz) * 180.0 / kPi);
    }
    const double turned = std::fmod(s.facing - s.stepped_facing + 540.0, 360.0) - 180.0;
    who.turn_speed = static_cast<std::int16_t>(std::clamp(turned / kGameFrame / 360.0 * 4096.0, -32000.0, 32000.0));
    s.stepped_at = s.at;
    s.stepped_facing = s.facing;
    s.camera->step(who, kGameFrameQ12);
    ++s.frames;
    s.pose_time += kGameFrame;
}

// Where a cell's geometry lies from its place on the grid, metres (a room's cell need not fill its square).
struct CellSpan {
    bool known = false;
    const void* mesh = nullptr;
    double x0 = 0, x1 = 0, z0 = 0, z1 = 0;
};

const CellSpan& cell_span(const std::string& stem) {
    static std::unordered_map<std::string, CellSpan> spans;
    CellSpan& span = spans[stem];
    const std::shared_ptr<const scene::CellMesh> mesh = scene::find_cell(stem);
    if (mesh.get() == span.mesh) return span;
    span = {};
    span.mesh = mesh.get();
    if (!mesh || mesh->vertices.empty()) return span;
    span.x0 = span.z0 = 1e30, span.x1 = span.z1 = -1e30;
    for (const scene::CellVertex& v : mesh->vertices) {
        span.x0 = std::min(span.x0, v.x / 256.0), span.x1 = std::max(span.x1, v.x / 256.0);
        span.z0 = std::min(span.z0, v.z / 256.0), span.z1 = std::max(span.z1, v.z / 256.0);
    }
    span.known = true;
    return span;
}

// The frame the editor has just drawn, seen from the preview's camera: its cells, objects and lights as they are,
// its posed meshes (kept in the view space of the editor's camera) carried over to the new one, and the character.
void second_pass(const scene::Frame& drawn) {
    View& s = view();
    if (!s.want) return;
    s.want = false;
    if (!drawn.world || s.ask_w < 16 || s.ask_h < 16) return;
    const auto began = std::chrono::steady_clock::now();
    gpu::OffscreenScene job;
    job.frame = drawn;
    scene::Frame& f = job.frame;
    const scene::Camera to = scene_camera(s.shot);
    const scene::Camera& from = drawn.camera;
    // m = to.rot * from.rot^T, t = to.trans - m * from.trans
    std::array<double, 9> m{};
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t k = 0; k < 3; ++k) m[i * 3 + j] += to.rot[i * 3 + k] * from.rot[j * 3 + k];
    std::array<double, 3> t{};
    for (std::size_t i = 0; i < 3; ++i)
        t[i] = to.trans[i] - (m[i * 3] * from.trans[0] + m[i * 3 + 1] * from.trans[1] + m[i * 3 + 2] * from.trans[2]);
    // The game's own player in the editor's frame is its figure for scale (the Layers panel), wherever he stands:
    // the preview has its own figure.
    std::erase_if(f.prelit,
                  [](const scene::PrelitMesh& mesh) { return mesh.isolated || mesh.chara == sh::chara::kPlayerChara; });
    // The editor draws the whole map; the game's camera sees what is near it. What is far from this camera is left
    // out before the draw: the cells whose geometry is farther than the game ever draws one, the objects past that
    // distance.
    const double ex = s.shot.eye[0], ez = s.shot.eye[2];
    std::erase_if(f.cells, [&](const scene::CellRef& c) {
        const CellSpan& span = cell_span(c.stem);
        if (!span.known) return false;
        const double x = c.cell_x * kCellMetres, z = c.cell_z * kCellMetres;
        const double dx = std::max({x + span.x0 - ex, 0.0, ex - (x + span.x1)});
        const double dz = std::max({z + span.z0 - ez, 0.0, ez - (z + span.z1)});
        return std::hypot(dx, dz) > kSeenMetres;
    });
    std::erase_if(f.objects, [&](const scene::ObjectRef& o) {
        return std::hypot(o.trans[0] / 256.0 - ex, o.trans[2] / 256.0 - ez) > kSeenMetres + 10.0;
    });
    for (scene::PrelitMesh& mesh : f.prelit) {
        mesh.see_through = 0;
        for (scene::PrelitVertex& v : mesh.vertices) {
            const double x = v.x, y = v.y, z = v.z;
            v.x = static_cast<float>(m[0] * x + m[1] * y + m[2] * z + t[0]);
            v.y = static_cast<float>(m[3] * x + m[4] * y + m[5] * z + t[1]);
            v.z = static_cast<float>(m[6] * x + m[7] * y + m[8] * z + t[2]);
        }
        for (std::array<float, 4>& n : mesh.patch_normals) {
            const double x = n[0], y = n[1], z = n[2];
            n[0] = static_cast<float>(m[0] * x + m[1] * y + m[2] * z);
            n[1] = static_cast<float>(m[3] * x + m[4] * y + m[5] * z);
            n[2] = static_cast<float>(m[6] * x + m[7] * y + m[8] * z);
        }
    }
    if (s.source != 1) {
        // The character where the marker stands, turned as it is: his model's own axes to the camera's view.
        const double turn = s.facing * kPi / 180.0, c = std::cos(turn), sn = std::sin(turn);
        const std::array<double, 9> stand{c, 0, sn, 0, 1, 0, -sn, 0, c};
        std::array<double, 9> rot{};
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t j = 0; j < 3; ++j)
                for (std::size_t k = 0; k < 3; ++k) rot[i * 3 + j] += to.rot[i * 3 + k] * stand[k * 3 + j];
        const double y = ground_height(s.at[0], s.at[2]).value_or(s.at[1]);
        const std::array<double, 3> feet{s.at[0] * 256.0, y * 256.0, s.at[2] * 256.0};
        std::array<double, 3> origin{};
        for (std::size_t i = 0; i < 3; ++i)
            origin[i] =
                to.rot[i * 3] * feet[0] + to.rot[i * 3 + 1] * feet[1] + to.rot[i * 3 + 2] * feet[2] + to.trans[i];
        const sh::chara::CharaLibrary* lib = Pc_CharaData_Library();
        const sh::chara::CharacterDef* def = lib != nullptr ? lib->find(sh::chara::kPlayerChara) : nullptr;
        s.pose_problem.clear();
        if (def == nullptr) {
            s.pose_problem = "the game data has no player character";
        } else {
            // The model he wears in the story shown (its scripts chose it when the map loaded); else the one the
            // edited mod brings for the player (the game stopped under the editor may be in a scene that has taken it
            // off him); else his own.
            std::vector<std::string> worn;
            if (const std::string& now = sh::chara::CharaModels::model_override(sh::chara::kPlayerChara); !now.empty())
                worn.push_back("models/" + now);
            for (const sh::chara::CharacterDef& other : lib->characters())
                if (other.player_model.starts_with("models/" + state().mod_id + "/"))
                    worn.push_back(other.player_model);
            worn.emplace_back();
            const char* clip = s.speed > 0.2 ? "walk_forward" : "idle";
            for (const std::string& model : worn) {
                const std::size_t before = f.prelit.size();
                std::string why;
                const bool posed = sh::tools::assets::character_meshes(
                    def->id, model, clip, static_cast<float>(s.pose_time * 30.0), rot, origin, &f.prelit, &why);
                if (posed && f.prelit.size() > before) {
                    s.pose_problem.clear();
                    static std::string said = "?";
                    if (said != model)
                        SH_LOG("[MAPEDIT] camera view: the player is drawn with %s",
                               model.empty() ? "his own model" : model.c_str());
                    said = model;
                    break;
                }
                if (s.pose_problem.empty()) s.pose_problem = why.empty() ? model + " has nothing to draw" : why;
                static std::string failed;
                if (failed != model + why) SH_LOG("[MAPEDIT] camera view: not %s: %s", model.c_str(), why.c_str());
                failed = model + why;
                // Still being read: the next picture has it.
                if (!posed && why.starts_with("reading")) break;
            }
        }
    }
    if (f.light.mode == 1 && s.source != 1) {
        // The point light is the player's flashlight: held at the chest of the one who stands here, along his way.
        const double turn = s.facing * kPi / 180.0;
        const double y = ground_height(s.at[0], s.at[2]).value_or(s.at[1]);
        const double power = std::hypot(f.light.light_vec[0], f.light.light_vec[1], f.light.light_vec[2]);
        f.light.light_pos = {(s.at[0] + std::sin(turn) * 0.3) * 256.0, (y - 1.2) * 256.0,
                             (s.at[2] + std::cos(turn) * 0.3) * 256.0};
        f.light.light_vec = {std::sin(turn) * power, 0.0, std::cos(turn) * power};
    }
    f.camera = to;
    // The camera's own lens on a picture 240 lines high, whatever window the editor's view is drawn into.
    f.h = static_cast<float>(s.lens > 0 ? s.lens : sh::devtools::free_camera_game_distance()) *
          static_cast<float>(s.ask_h) / 240.0f;
    f.geom_ofs_x = static_cast<float>(s.ask_w) * 0.5f;
    f.geom_ofs_y = static_cast<float>(s.ask_h) * 0.5f;
    f.flakes.clear();
    f.water_depth = 0;
    job.width = s.ask_w;
    job.height = s.ask_h;
    job.clear = {0.0f, 0.0f, 0.0f, 1.0f};
    job.full_bright = s.clear;
    job.world_look = true;
    job.read_back = s.read_back || !s.save_path.empty();
    gpu::request_offscreen_scene(std::move(job));
    s.cost_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
}

// The camera's frames due by its own clock, the picture asked for when something it shows has changed, and the
// picture that came back.
void serve_preview() {
    View& s = view();
    if (s.camera == nullptr) s.camera = new cam::PreviewCamera;
    keep_world_fog();
    if (!s.listening) {
        scene::set_frame_tap(&second_pass);
        s.listening = true;
    }
    const double now = ImGui::GetTime();
    if (s.moved || s.jumped) s.changed_at = now;
    if (s.source == 0) {
        if (s.jumped || !s.placed) {
            s.camera->place(subject_now());
            s.stepped_at = s.at;
            s.stepped_facing = s.facing;
            s.placed = true;
            s.clock = kGameFrame;  // the place shows at once
        }
        if (!s.paused) s.clock += std::min(static_cast<double>(ImGui::GetIO().DeltaTime), 0.1);
        // At most two frames in one of the editor's: a slow editor frame does not make the camera run to catch up.
        for (int i = 0; i < 2 && s.clock >= kGameFrame && !s.paused; ++i) {
            s.clock -= kGameFrame;
            step_camera();
        }
        s.clock = std::min(s.clock, kGameFrame);
        for (; s.steps > 0; --s.steps) step_camera();
        const cam::CameraState& st = s.camera->state();
        s.shot.eye = {st.cam_pos.x / 4096.0, st.cam_pos.y / 4096.0, st.cam_pos.z / 4096.0};
        s.shot.yaw = st.cam_rotation.y * 360.0 / 4096.0;
        s.shot.pitch = -st.cam_rotation.x * 360.0 / 4096.0;
        s.lens = st.geom_screen_dist;
        s.zone = zone_name(s.camera->zone());
        if (s.trail.empty() || std::hypot(s.trail.back()[0] - s.shot.eye[0], s.trail.back()[1] - s.shot.eye[1],
                                          s.trail.back()[2] - s.shot.eye[2]) > 0.02)
            s.trail.push_back(s.shot.eye);
        while (s.trail.size() > 120) s.trail.pop_front();
    } else {
        s.steps = 0;
        s.lens = 0;
        if (!s.paused) s.pose_time += std::min(static_cast<double>(ImGui::GetIO().DeltaTime), 0.1);
    }
    s.moved = s.jumped = false;

    // A new picture when what it shows may differ: a camera frame, an edit, another shot, shape or light.
    const me::Document* d = doc();
    const scene::Camera shot = scene_camera(s.shot);
    const bool edited = d != s.asked_of || (d != nullptr && d->revision() != s.asked_revision);
    if (edited && s.asked_of != nullptr) s.changed_at = now;
    const bool sized = !ImGui::IsAnyMouseDown() || s.asked_w == 0;
    const int w = sized ? s.ask_w : s.asked_w, h = sized ? s.ask_h : s.asked_h;
    if (edited || s.frames != s.asked_frames || w != s.asked_w || h != s.asked_h || s.clear != s.asked_clear ||
        shot.rot != s.asked_camera.rot || shot.trans != s.asked_camera.trans || !s.picture.valid() ||
        !s.pose_problem.empty()) {
        s.asked_of = d;
        s.asked_revision = d != nullptr ? d->revision() : 0;
        s.asked_frames = s.frames;
        s.asked_w = w;
        s.asked_h = h;
        s.asked_clear = s.clear;
        s.asked_camera = shot;
        s.want = w >= kMinSide && h >= kMinSide;
    }

    static std::vector<std::uint8_t> rgba;
    int pw = 0, ph = 0, tw = 0, th = 0;
    std::uint64_t serial = 0;
    const auto take_began = std::chrono::steady_clock::now();
    const rhi::TextureH target = gpu::offscreen_picture_target(&tw, &th, &serial);
    // The picture that shows a change is the first one drawn after it was made.
    if (s.changed_at >= 0.0 && s.await_serial == 0) s.await_serial = serial + 1;
    const bool read = gpu::take_offscreen_picture(&rgba, &pw, &ph);
    if (serial == s.shown_serial && !read) return;
    s.shown_serial = serial;
    if (target) {
        s.picture.show(tw, th, target);
        pw = tw, ph = th;
    } else if (read) {
        s.picture.set(pw, ph, rgba.data());
    } else {
        return;
    }
    s.show_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - take_began).count();
    s.picture_w = pw;
    s.picture_h = ph;
    ++s.pictures;
    const bool awaited = s.await_serial != 0 && serial >= s.await_serial;
    if (awaited && s.changed_at >= 0.0) s.latency_ms = (now - s.changed_at) * 1000.0, s.changed_at = -1.0;
    if (awaited) s.await_serial = 0;
    if (now - s.rate_from >= 1.0) {
        s.picture_fps = (s.pictures - s.rate_pictures) / (now - s.rate_from);
        s.rate_from = now;
        s.rate_pictures = s.pictures;
    }
    if (!read) return;
    std::uint64_t hash = 1469598103934665603ull;
    for (std::size_t i = 0; i < rgba.size(); i += 16) hash = (hash ^ rgba[i]) * 1099511628211ull;
    if (hash != s.picture_hash) ++s.picture_changes;
    s.picture_hash = hash;
    if (!s.save_path.empty() && pw > 0) {
        // A plain PPM for a scripted run's comparison.
        std::ofstream out(s.save_path, std::ios::binary);
        out << "P6\n" << pw << " " << ph << "\n255\n";
        for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) out.write(reinterpret_cast<const char*>(&rgba[i]), 3);
        s.save_path.clear();
    }
}

}  // namespace

bool camview_shown() { return active(); }

void camview_open() { show_panel("mapedit.camview"); }

bool camview_report(CameraShotView* shot, std::string* zone, std::uint32_t* frame) {
    const View& s = view();
    if (!active() || !s.placed || s.source != 0) return false;
    if (shot != nullptr) *shot = s.shot;
    if (zone != nullptr) *zone = s.zone;
    if (frame != nullptr) *frame = s.frames;
    // A put not yet taken by the camera is not yet a view of the new place.
    return !s.jumped;
}

void camview_show_walk(int moment) {
    View& s = view();
    s.ask_source = 2;
    s.moment = moment;
    camview_open();
}

void camview_walk(double x, double z, double facing) {
    View& s = view();
    s.at[0] = x, s.at[2] = z, s.facing = facing;
    s.source = s.ask_source = 0;
    s.moved = true;
}

json::Value camview_settings() {
    const View& s = view();
    json::Value out = json::Value::empty_object();
    out.set("aspect", json::Value::from_integer(s.aspect));
    out.set("custom_w", json::Value::from_real(s.custom_w));
    out.set("custom_h", json::Value::from_real(s.custom_h));
    out.set("size", json::Value::from_integer(s.size_mode));
    out.set("clear", json::Value::from_bool(s.clear));
    out.set("safe_areas", json::Value::from_bool(s.safe));
    out.set("stats", json::Value::from_bool(s.stats));
    out.set("marker", json::Value::from_bool(s.marker));
    out.set("face_travel", json::Value::from_bool(s.face_travel));
    return out;
}

void camview_apply_settings(const json::Value* from) {
    if (from == nullptr || !from->is_object()) return;
    View& s = view();
    const auto whole = [from](const char* name, int lo, int hi, int& out) {
        if (const json::Value* v = from->find(name); v != nullptr && v->is_number())
            out = std::clamp(static_cast<int>(v->number()), lo, hi);
    };
    const auto real = [from](const char* name, float& out) {
        if (const json::Value* v = from->find(name); v != nullptr && v->is_number() && v->number() > 0.0)
            out = static_cast<float>(v->number());
    };
    const auto flag = [from](const char* name, bool& out) {
        if (const json::Value* v = from->find(name); v != nullptr && v->is_bool()) out = v->boolean();
    };
    whole("aspect", 0, kAspectCount - 1, s.aspect);
    real("custom_w", s.custom_w);
    real("custom_h", s.custom_h);
    whole("size", 0, 2, s.size_mode);
    flag("clear", s.clear);
    flag("safe_areas", s.safe);
    flag("stats", s.stats);
    flag("marker", s.marker);
    flag("face_travel", s.face_travel);
}

bool& camview_marker() { return view().marker; }
bool& camview_click_puts() { return view().click_puts; }

void camview_put(const me::Vec3& at, std::optional<double> facing) {
    View& s = view();
    if (s.face_travel && !facing && std::hypot(at[0] - s.at[0], at[2] - s.at[2]) > 0.05)
        facing = std::fmod(std::atan2(at[0] - s.at[0], at[2] - s.at[2]) * 180.0 / kPi + 360.0, 360.0);
    s.at = at;
    if (facing) s.facing = *facing;
    s.source = s.ask_source = 0;
    s.jumped = true;
    if (!s.has_figure || !active()) s.early_put = std::pair<me::Vec3, double>{at, s.facing};
}

bool camview_pick(const Pick& pick) {
    View& s = view();
    if (!active() || !s.has_figure || s.source != 0) return false;
    const ImGuiIO& io = ImGui::GetIO();
    // The middle button anywhere, or the left one while "move the player by a click" is on: he goes there.
    if (pick.button == 2 || (pick.button == 0 && s.click_puts && !io.KeyShift && !io.KeyCtrl && !io.KeyAlt)) {
        if (!pick.hit) return pick.button == 0;
        camview_put({pick.point.x, pick.point.y, pick.point.z}, std::nullopt);
        if (pick.button == 0) {
            s.grab = 5;
            s.grab_at = {pick.point.x, ground_height(pick.point.x, pick.point.z).value_or(pick.point.y), pick.point.z};
        }
        return true;
    }
    return false;
}

double camview_marker_hit(const Pick& pick) {
    const View& s = view();
    if (!active() || !s.has_figure || s.source != 0 || !s.marker || pick.button != 0) return -1.0;
    return ray_meets_marker(pick);
}

void camview_select_marker() {
    select({kPlayerKey});
    state().status =
        "the player of the camera preview: Move drags him over the floor, Rotate turns him; the middle "
        "button puts him where it clicks";
}

bool camview_selection_rows() {
    View& s = view();
    if (!player_selected()) return false;
    {
        const style::Font strong(style::Face::Strong);
        ImGui::TextUnformatted("Player (camera preview)");
    }
    style::note("Not a thing of the map: never saved, no step of the undo list.");
    if (!active()) {
        if (style::empty_state("The Camera view window is closed.", "Open it", Icon::Camera))
            show_panel("mapedit.camview");
        return true;
    }
    double place[3] = {s.at[0], ground_height(s.at[0], s.at[2]).value_or(s.at[1]), s.at[2]};
    if (style::vector_row("Position", place, 3, 0.05f, "%.2f", false, 0,
                          "Metres. The height is the floor's under him; the middle button puts him at any time.")) {
        s.at[0] = place[0], s.at[2] = place[2];
        s.moved = true;
    }
    double facing = s.facing;
    if (style::number_row("Facing", &facing, 1.0f, "%.0f\xC2\xB0")) {
        s.facing = std::fmod(facing + 720.0, 360.0);
        s.moved = true;
    }
    if (style::button("Put him at the clicked point",
                      {.key = "F8", .blocked = last_pick().hit ? nullptr : "Click the ground first.", .width = -1.0f}))
        camview_put({last_pick().point.x, last_pick().point.y, last_pick().point.z}, std::nullopt);
    checkbox_wrapped("Move the player by a click (F7)", &s.click_puts);
    style::checkbox("He faces the way he came", &s.face_travel);
    return true;
}

void camview_update() {
    View& s = view();
    State& st = state();
    if (!active() || doc() == nullptr) {
        if (s.has_figure) std::erase(st.selection, std::string(kPlayerKey));
        s.has_figure = false;
        s.playing = false;
        s.grab = 0;
        s.placed = false;
        s.want = false;
        return;
    }
    if (!s.has_figure) {
        // He starts where the editor's own game has its player: a place of the map with a floor.
        const sh::entities::Vec3 p = gs::chara_position(0);
        s.at = {p.x / 4096.0, p.y / 4096.0, p.z / 4096.0};
        s.facing = gs::chara_rotation(0).y * 360.0 / 4096.0;
        if (s.early_put) s.at = s.early_put->first, s.facing = s.early_put->second;
        s.early_put.reset();
        s.put = s.at;
        s.has_figure = true;
        s.jumped = true;
        s.moment_put = -1;
    }
    if (!ImGui::GetIO().WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_F7, false)) {
            s.click_puts = !s.click_puts;
            st.status = s.click_puts ? "a click on the ground puts the player there (F7 ends it; a drag turns him)"
                                     : "clicks select again; the middle button still puts the player";
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F8, false) && last_pick().hit)
            camview_put({last_pick().point.x, last_pick().point.y, last_pick().point.z}, std::nullopt);
    }
    const double dt = std::min(static_cast<double>(ImGui::GetIO().DeltaTime), 0.1);
    if (s.source == 0) {
        window_keys();
        if (s.moved || s.jumped) {
            // A jump takes the game's camera with it, as a door does; a step lets it follow.
            if (std::hypot(s.at[0] - s.put[0], s.at[2] - s.put[2]) > 3.0) s.jumped = true;
            if (s.jumped) s.trail.clear();
            s.put = s.at;
            const std::string said =
                ground_height(s.at[0], s.at[2])
                    ? std::string()
                    : "the player stands where there is no floor: the game would not have him here";
            if (said != s.said && !said.empty()) st.status = said;
            s.said = said;
        }
    } else if (s.source == 1) {
        const double total = sequence_length();
        if (s.playing) {
            s.time += dt;
            if (s.time >= total) {
                s.time = s.loop && total > 0.0 ? std::fmod(s.time, total) : total;
                s.playing = s.loop;
            }
        }
        if (!s.steps_list.empty()) s.shot = sequence_at(s.time);
        s.zone = "a script's shot";
    } else if (camera_walk_size() > 0) {
        s.moment = std::clamp(s.moment, 0, camera_walk_size() - 1);
        (void)camera_walk_frame(s.moment, &s.at, &s.shot, &s.zone);
        if (s.moment != s.moment_put) s.jumped = true, s.put = s.at;
        s.moment_put = s.moment;
    }
    serve_preview();
}

bool camview_overlay(Draw3D& d) {
    View& s = view();
    if (!active() || !s.has_figure) return false;
    // The game's camera: a small box, the picture's pyramid, the way it came.
    const scene::Camera c = scene_camera(s.shot);
    const double reach = 1.2,
                 half_h = reach * 120.0 /
                          std::max(16.0, double(s.lens > 0 ? s.lens : sh::devtools::free_camera_game_distance()));
    const double half_w = half_h * (s.picture_h > 0 ? double(s.picture_w) / s.picture_h : 4.0 / 3.0);
    const me::Vec3& e = s.shot.eye;
    Vec3 corner[4];
    for (int i = 0; i < 4; ++i) {
        const double sx = i == 0 || i == 3 ? -half_w : half_w, sy = i < 2 ? -half_h : half_h;
        corner[i] = {e[0] + c.rot[6] * reach + c.rot[0] * sx + c.rot[3] * sy,
                     e[1] + c.rot[7] * reach + c.rot[1] * sx + c.rot[4] * sy,
                     e[2] + c.rot[8] * reach + c.rot[2] * sx + c.rot[5] * sy};
    }
    const Vec3 eye{e[0], e[1], e[2]};
    for (int i = 0; i < 4; ++i) {
        d.line(eye, corner[i], kGameCamera, 1.5f);
        d.line(corner[i], corner[(i + 1) % 4], kGameCamera, 2.0f);
    }
    d.box({e[0] - 0.12, e[1] - 0.12, e[2] - 0.12}, {e[0] + 0.12, e[1] + 0.12, e[2] + 0.12}, kGameCamera, 2.0f);
    d.label(eye, "the game's camera: " + s.zone, kGameCamera, kChosenLabel);
    for (std::size_t i = 1; i < s.trail.size(); ++i)
        d.line({s.trail[i - 1][0], s.trail[i - 1][1], s.trail[i - 1][2]}, {s.trail[i][0], s.trail[i][1], s.trail[i][2]},
               kTrail, 1.5f);
    camera_zone_outline(d, s.zone, kZoneInForce);
    if (s.source != 0 || !s.marker) return false;
    return marker_and_gizmo(d);
}

namespace {

double aspect_now(const ImVec2& room) {
    const View& s = view();
    const Aspect& a = kAspects[std::clamp(s.aspect, 0, kAspectCount - 1)];
    if (a.ratio > 0.0) return a.ratio;
    if (a.ratio < 0.0) return std::clamp(static_cast<double>(s.custom_w) / std::max(1.0f, s.custom_h), 0.3, 4.0);
    return std::clamp(static_cast<double>(room.x) / std::max(1.0f, room.y), 0.3, 4.0);
}

// One row across the top: the preview's run, the picture's shape and size, how it is drawn, what is laid over it.
void toolbar() {
    View& s = view();
    if (style::flow(s.paused ? "Run###run" : "Hold###run",
                    {.icon = s.paused ? Icon::Play : Icon::Nothing,
                     .tip = "The preview's camera runs (thirty frames a second, as the game's) or is held between two "
                            "frames.",
                     .on = s.paused},
                    true))
        s.paused = !s.paused;
    if (style::flow("Step", {.tip = "One camera frame (a thirtieth of a second) while held.",
                             .blocked = s.paused ? nullptr : "Hold the camera first."}))
        ++s.steps;
    same_line_if_fits(style::px(130));
    ImGui::SetNextItemWidth(style::px(130));
    if (ImGui::BeginCombo("##aspect", kAspects[s.aspect].name)) {
        for (int i = 0; i < kAspectCount; ++i)
            if (ImGui::Selectable(kAspects[i].name, s.aspect == i)) s.aspect = i;
        ImGui::EndCombo();
    }
    style::item_tip(
        "The picture's shape. The game is drawn at this shape, never stretched: 4:3 is the original's, a "
        "wider one shows what the game shows on a wide screen.");
    if (kAspects[s.aspect].ratio < 0.0) {
        same_line_if_fits(style::px(90));
        ImGui::SetNextItemWidth(style::px(90));
        float wh[2] = {s.custom_w, s.custom_h};
        if (ImGui::DragFloat2("##custom", wh, 0.1f, 1.0f, 4096.0f, "%.4g")) s.custom_w = wh[0], s.custom_h = wh[1];
        style::item_tip("A ratio (21 : 9) or a size in pixels (1280 : 720): only the proportion counts.");
    }
    same_line_if_fits(style::px(120));
    ImGui::SetNextItemWidth(style::px(120));
    ImGui::Combo("##size", &s.size_mode, "Up to 640x480\0As shown (sharp)\0Half of shown\0");
    style::item_tip(
        "How many pixels the preview draws: a small picture is cheap, \"As shown\" is drawn at the size it "
        "has here.");
    flow_checkbox("Flat light");
    style::checkbox("Flat light", &s.clear);
    style::item_tip("To see the framing in a dark place; off: the map's own light.");
    flow_checkbox("Frames");
    style::checkbox("Frames", &s.safe);
    style::item_tip("Over the picture: the 4:3 frame inside a wider one, and the title-safe frame (90%).");
    flow_checkbox("Numbers");
    style::checkbox("Numbers", &s.stats);
    style::item_tip("The size, the speed and the camera's place over the picture.");
    same_line_if_fits(ImGui::GetFrameHeight());
    (void)style::icon_button(
        "##about", Icon::Help, false, nullptr, nullptr,
        "The game's own camera rules on the map as the editor has it, saved or not, drawn from the editor's scene with "
        "the map's fog, darkness and lights. Not drawn here: shadows, ray tracing, anti-aliasing, bloom and the other "
        "post effects, snow, and the flashlight's cone per pixel. Play from here shows the final picture.");
}

void picture_area(float below) {
    View& s = view();
    ImVec2 room = ImGui::GetContentRegionAvail();
    room.x = std::max(64.0f, room.x);
    room.y -= below;
    // A window that has no height of its own yet (its first show) takes the picture's.
    if (room.y < 120.0f * ui_scale()) room.y = room.x * 0.75f;
    const double aspect = aspect_now(room);
    float w = room.x, h = static_cast<float>(w / aspect);
    if (h > room.y) h = room.y, w = static_cast<float>(h * aspect);
    // The size asked for: what is shown, in pixels, within the size setting; even numbers.
    const ImVec2 pixels = ImGui::GetIO().DisplayFramebufferScale;
    double pw = w * pixels.x, ph = h * pixels.y;
    if (s.size_mode == 2) pw *= 0.5, ph *= 0.5;
    const double most_w = s.size_mode == 0 ? 640.0 : kMaxWidth;
    const double most_h = s.size_mode == 0 ? 480.0 : kMaxHeight;
    const double fit = std::min({1.0, most_w / pw, most_h / ph});
    s.ask_w = std::max(kMinSide, static_cast<int>(pw * fit) / 2 * 2);
    s.ask_h = std::max(kMinSide, static_cast<int>(ph * fit) / 2 * 2);

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(origin, ImVec2(origin.x + room.x, origin.y + room.y), IM_COL32(12, 12, 14, 255));
    ImVec2 p0(origin.x + (room.x - w) * 0.5f, origin.y + (room.y - h) * 0.5f), p1(p0.x + w, p0.y + h);
    if (s.picture.valid()) {
        // The last frame at its own shape inside the asked one: bars until a frame of the new shape comes.
        const double own = static_cast<double>(s.picture.width()) / std::max(1, s.picture.height());
        float iw = w, ih = static_cast<float>(w / own);
        if (ih > h) ih = h, iw = static_cast<float>(h * own);
        const ImVec2 i0(p0.x + (w - iw) * 0.5f, p0.y + (h - ih) * 0.5f);
        list->AddImage(ImTextureRef(s.picture.id()), i0, ImVec2(i0.x + iw, i0.y + ih));
    }
    if (s.safe) {
        const ImU32 line = IM_COL32(255, 255, 255, 150);
        const float safe_w = w * 0.9f, safe_h = h * 0.9f;
        list->AddRect(ImVec2(p0.x + (w - safe_w) * 0.5f, p0.y + (h - safe_h) * 0.5f),
                      ImVec2(p0.x + (w + safe_w) * 0.5f, p0.y + (h + safe_h) * 0.5f), line);
        if (aspect > 4.0 / 3.0 + 0.01) {
            const float w43 = h * 4.0f / 3.0f;
            list->AddRect(ImVec2(p0.x + (w - w43) * 0.5f, p0.y), ImVec2(p0.x + (w + w43) * 0.5f, p1.y),
                          IM_COL32(120, 220, 255, 190));
        }
    }
    if (!s.pose_problem.empty() && s.source != 1)
        list->AddText(ImVec2(p0.x + 8, p1.y - ImGui::GetTextLineHeight() - 6), IM_COL32(255, 200, 120, 255),
                      ("no character in the picture: " + s.pose_problem).c_str());
    if (s.stats) {
        char text[400];
        std::snprintf(text, sizeof text,
                      "%d x %d, %.0f pictures a second (%.1f ms each), camera frame %u\nzone: %s\neye %.2f %.2f %.2f, "
                      "turned %.1f, tilted %.1f, lens %d\nthe last change showed after %.0f ms",
                      s.picture_w, s.picture_h, s.picture_fps, s.cost_ms + gpu::offscreen_scene_ms() + s.show_ms,
                      s.frames, s.zone.c_str(), s.shot.eye[0], s.shot.eye[1], s.shot.eye[2], s.shot.yaw, s.shot.pitch,
                      s.lens, s.latency_ms);
        const ImVec2 size = ImGui::CalcTextSize(text);
        list->AddRectFilled(ImVec2(p0.x + 4, p0.y + 4), ImVec2(p0.x + 12 + size.x, p0.y + 12 + size.y),
                            IM_COL32(0, 0, 0, 170));
        list->AddText(ImVec2(p0.x + 8, p0.y + 8), IM_COL32(255, 255, 255, 255), text);
    }
    ImGui::Dummy(room);
}

}  // namespace

void draw_camview_panel() {
    View& s = view();
    s.drawn_at = ImGui::GetFrameCount();
    s.drawn_time = ImGui::GetTime();
    s.focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (doc() == nullptr) {
        style::empty_state("The Camera view works on a map of a mod: choose a mod in the Mod panel.");
        return;
    }
    // Its first show, before the user has given it a place: large enough for the picture and the rows under it.
    static bool sized = false;
    if (!sized && ImGui::FindWindowSettingsByWindow(ImGui::GetCurrentWindow()) == nullptr)
        ImGui::SetWindowSize(ImVec2(560.0f * ui_scale(), 520.0f * ui_scale()));
    sized = true;
    toolbar();
    if (ImGui::BeginTabBar("##camviewsource")) {
        const char* names[3] = {"The player", "Script shots", "Walk"};
        for (int i = 0; i < 3; ++i) {
            // A command's choice of the tab is handed to the bar once; until it shows, the bar's own is not taken.
            const bool asked = s.ask_source == i;
            if (!ImGui::BeginTabItem(names[i], nullptr, asked ? ImGuiTabItemFlags_SetSelected : 0)) continue;
            if (s.ask_source < 0 || asked) {
                if (s.source != i) s.moment_put = -1;
                s.source = i;
                s.ask_source = -1;
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    const float below = ImGui::GetFrameHeightWithSpacing() * (s.source == 1 ? 3.2f + float(s.steps_list.size()) : 2.6f);
    picture_area(below);
    if (s.source == 0)
        figure_rows();
    else if (s.source == 1)
        sequence_rows();
    else
        walk_rows();
}

std::string camview_command(const std::string& text) {
    View& s = view();
    // Commas serve as spaces: a console argument has none.
    std::string words = text;
    std::replace(words.begin(), words.end(), ',', ' ');
    std::istringstream in(words);
    std::string word;
    in >> word;
    const auto number = [&in](int fallback) {
        int value = fallback;
        in >> value;
        return value;
    };
    if (word == "figure") {
        double x = s.at[0], z = s.at[2], facing = s.facing;
        in >> x >> z >> facing;
        s.at[0] = x, s.at[2] = z, s.facing = facing;
        s.source = s.ask_source = 0;
        s.jumped = true;
    } else if (word == "walk") {
        double x = s.at[0], z = s.at[2], facing = s.facing;
        in >> x >> z >> facing;
        camview_walk(x, z, facing);
    } else if (word == "source") {
        s.source = std::clamp(number(0), 0, 2);
        s.ask_source = s.source;
        s.moment_put = -1;
    } else if (word == "add") {
        s.steps_list.push_back({editor_shot(), 2.0f, 2});
    } else if (word == "step") {
        step_frames(number(1));
    } else if (word == "moment") {
        in >> s.moment;
    } else if (word == "save") {
        in >> s.save_path;
        s.asked_frames = ~0u;  // a picture of its own, read back
    } else if (word == "readback") {
        s.read_back = number(1) != 0;
        s.asked_frames = ~0u;
    } else if (word == "clickmode") {
        s.click_puts = number(1) != 0;
    } else if (word == "marker") {
        s.marker = number(1) != 0;
    } else if (word == "pause") {
        s.paused = number(1) != 0;
    } else if (word == "gamestep") {
        s.steps += static_cast<std::uint32_t>(std::max(1, number(1)));
    } else if (word == "aspect") {
        s.aspect = std::clamp(number(1), 0, kAspectCount - 1);
    } else if (word == "size") {
        s.size_mode = std::clamp(number(0), 0, 2);
    } else if (word == "clear") {
        s.clear = number(1) != 0;
    }
    const gpu::OffscreenCost cost = gpu::offscreen_scene_cost();
    char out[1500];
    std::snprintf(out, sizeof out,
                  "{\"shown\":%s,\"source\":%d,\"figure\":[%.3f,%.3f],\"facing\":%.1f,"
                  "\"eye\":[%.4f,%.4f,%.4f],\"yaw\":%.4f,\"pitch\":%.4f,\"zone\":\"%s\",\"asked\":[%d,%d],"
                  "\"picture\":[%d,%d],\"frame\":%u,\"picture_fps\":%.1f,\"picture_ms\":%.2f,"
                  "\"latency_ms\":%.0f,\"lens\":%d,\"steps\":%zu,\"seq_frame\":%d,"
                  "\"fps\":%.1f,\"pictures\":%d,\"picture_changes\":%d,\"hash\":\"%016llx\",\"selected\":%s,"
                  "\"paused\":%s,\"character\":\"%s\",\"cost_ms\":{\"copy\":%.2f,\"prepare\":%.2f,\"draw\":%.2f,"
                  "\"submit\":%.2f,\"readback\":%.2f,\"show\":%.2f},\"drawn\":[%d,%d,%d]}",
                  active() ? "true" : "false", s.source, s.at[0], s.at[2], s.facing, s.shot.eye[0], s.shot.eye[1],
                  s.shot.eye[2], s.shot.yaw, s.shot.pitch, s.zone.c_str(), s.ask_w, s.ask_h, s.picture_w, s.picture_h,
                  s.frames, s.picture_fps, s.cost_ms + gpu::offscreen_scene_ms() + s.show_ms, s.latency_ms, s.lens,
                  s.steps_list.size(), static_cast<int>(std::lround(s.time * 30.0)),
                  static_cast<double>(ImGui::GetIO().Framerate), s.pictures, s.picture_changes,
                  static_cast<unsigned long long>(s.picture_hash), player_selected() ? "true" : "false",
                  s.paused ? "true" : "false", s.pose_problem.c_str(), s.cost_ms, cost.prepare, cost.draw, cost.submit,
                  cost.readback, s.show_ms, cost.cells, cost.objects, cost.meshes);
    return out;
}

}  // namespace sh::tools::mapedit
