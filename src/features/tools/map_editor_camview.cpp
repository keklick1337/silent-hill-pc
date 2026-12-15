// SPDX-License-Identifier: GPL-3.0-or-later
//
// The map editor's "Camera view" window: the picture of the game's camera beside the editor's own view. The player's
// figure is dragged over the map (or walked with the arrow keys); the game's camera code runs for it every game
// frame with the zones as the document has them, and the scene of the frame is drawn a second time from that camera
// into a small target (render/gpu/offscreen_scene.h). The same window plays a sequence of script shots frame by
// frame and shows the recorded walk of the Cameras tab. Nothing is drawn or run while the window is not shown.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <fstream>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>

#include <imgui.h>

#include "engine/camera/game_camera.h"
#include "engine/devtools/free_camera_api.h"
#include "engine/devtools/tool_mode.h"
#include "engine/game_state/game_state.h"
#include "features/tools/asset_views.h"
#include "features/tools/map_editor_internal.h"
#include "features/tools/tools_internal.h"
#include "render/gpu/offscreen_scene.h"
#include "render/scene/scene.h"

namespace sh::tools::mapedit {

namespace {

namespace cam = sh::camera;
namespace gs = sh::game_state;

constexpr double kPi = std::numbers::pi;
constexpr double kGameFrame = 1.0 / 30.0;
constexpr double kWalkSpeed = 1.5, kRunSpeed = 3.6, kTurnSpeed = 150.0;  // metres and degrees a second
constexpr Color kGameCamera{0.3f, 0.9f, 1.0f, 1.0f};
constexpr Color kTrail{0.3f, 0.9f, 1.0f, 0.55f};
constexpr Color kFigure{1.0f, 0.35f, 0.75f, 1.0f};
constexpr Color kZoneInForce{0.4f, 1.0f, 0.5f, 1.0f};

// A shot of the sequence and how the camera comes to it from the one before.
struct Step {
    CameraShotView shot;
    float seconds = 2.0f;
    int ease = 2;  // 0 cut, 1 even, 2 smooth, 3 slow start, 4 slow end
};

struct View {
    int drawn_at = -10;  // the UI frame the window was drawn in last
    bool focused = false;
    bool paused = false;
    int source = 0;  // 0 the figure and the game's camera, 1 the sequence of shots, 2 the recorded walk
    int ask_source = -1;

    bool has_figure = false, took_figure = false, figure_was = false;
    me::Vec3 at{}, put{};  // where the figure is, and where the player was put last
    double facing = 0.0;
    bool moved = false;
    int grab = 0;  // 1 the figure, 2 its facing
    double clock = 0.0;

    CameraShotView shot;  // what the picture is taken from
    CameraShotView keep;  // the editor's view held through a teleport
    int keep_frames = 0;
    std::string zone;
    std::deque<me::Vec3> trail;

    float scale = 0.5f;
    bool wide = false, bright = false;
    sh::tools::assets::Picture picture;
    int want_w = 0, want_h = 0;
    bool want = false, listening = false;
    double cost_ms = 0.0;  // the second pass of the last frame: the copy, the draw and the read back
    std::string save_path;

    std::vector<Step> steps;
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

// The frame the game has just drawn, seen from `shot`: its cells, objects and lights as they are, its posed meshes
// (they are kept in the view space of the editor's camera) carried over to the new one.
void second_pass(const scene::Frame& drawn) {
    View& s = view();
    if (!s.want) return;
    s.want = false;
    if (!drawn.world || s.want_w < 16 || s.want_h < 16) return;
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
    std::erase_if(f.prelit, [](const scene::PrelitMesh& mesh) { return mesh.isolated; });
    for (scene::PrelitMesh& mesh : f.prelit) {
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
    f.camera = to;
    // The game's lens on a picture 240 lines high, whatever window the editor's own view is drawn into.
    f.h = static_cast<float>(sh::devtools::free_camera_game_distance()) * static_cast<float>(s.want_h) / 240.0f;
    f.geom_ofs_x = static_cast<float>(s.want_w) * 0.5f;
    f.geom_ofs_y = static_cast<float>(s.want_h) * 0.5f;
    f.flakes.clear();
    f.water_depth = 0;
    job.width = s.want_w;
    job.height = s.want_h;
    job.clear = {0.0f, 0.0f, 0.0f, 1.0f};
    job.full_bright = s.bright;
    gpu::request_offscreen_scene(std::move(job));
    s.cost_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
}

void put_figure() {
    View& s = view();
    const double x = s.at[0], z = s.at[2], facing = s.facing;
    const std::optional<double> ground = ground_height(x, z);
    defer([x, z, facing, ground] {
        sh::entities::Vec3 p = gs::chara_position(0);
        p.x = static_cast<std::int32_t>(std::lround(x * 4096.0));
        p.z = static_cast<std::int32_t>(std::lround(z * 4096.0));
        if (ground) p.y = static_cast<std::int32_t>(std::lround(*ground * 4096.0));
        gs::set_chara_position(0, p);
        gs::set_chara_rotation_y(0, static_cast<std::int16_t>(std::lround(facing / 360.0 * 4096.0) & 0xFFF));
    });
    sh::devtools::tool_mode().run_frames = std::max(sh::devtools::tool_mode().run_frames, 1);
}

void read_game_camera() {
    View& s = view();
    const cam::CameraState& st = cam::game_camera().state();
    s.shot.eye = {st.cam_pos.x / 4096.0, st.cam_pos.y / 4096.0, st.cam_pos.z / 4096.0};
    s.shot.yaw = st.cam_rotation.y * 360.0 / 4096.0;
    s.shot.pitch = -st.cam_rotation.x * 360.0 / 4096.0;
    s.zone = camera_zone_in_force();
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
    const std::vector<Step>& steps = view().steps;
    for (std::size_t i = 1; i < steps.size(); ++i) total += steps[i].seconds;
    return total;
}

CameraShotView sequence_at(double time, int* step_out = nullptr) {
    const std::vector<Step>& steps = view().steps;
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
    const std::vector<Step>& steps = view().steps;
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
    ImGui::Text("figure at %.2f, %.2f, facing %.0f; camera %.2f %.2f %.2f", s.at[0], s.at[2], s.facing, s.shot.eye[0],
                s.shot.eye[1], s.shot.eye[2]);
    ImGui::TextDisabled("drag the pink figure on the map; with this window clicked: arrows walk and turn, Shift runs");
}

void sequence_rows() {
    View& s = view();
    if (ImGui::Button("add this view")) s.steps.push_back({editor_shot(), 2.0f, 2});
    ImGui::SameLine();
    CameraShotView a, b;
    const bool both = camera_script_shot(0, &a) && camera_script_shot(1, &b);
    ImGui::BeginDisabled(!both);
    if (ImGui::Button("shots A and B of Cameras")) {
        s.steps = {{a, 0.0f, 0}, {b, 3.0f, 2}};
        s.time = 0.0;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(s.steps.empty());
    if (ImGui::Button("copy the sequence as Lua")) {
        copy_to_clipboard(sequence_lua());
        state().status = "the sequence of " + std::to_string(s.steps.size()) + " shots is copied as Lua";
    }
    ImGui::EndDisabled();
    int shown = 0;
    (void)sequence_at(s.time, &shown);
    for (std::size_t i = 0; i < s.steps.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        Step& step = s.steps[i];
        ImGui::TextColored(static_cast<int>(i) == shown ? ImVec4(1.0f, 0.9f, 0.3f, 1.0f) : ImVec4(1, 1, 1, 1), "%zu",
                           i + 1);
        ImGui::SameLine();
        if (ImGui::SmallButton("go"))
            place_camera({step.shot.eye[0], step.shot.eye[1], step.shot.eye[2]}, step.shot.yaw, step.shot.pitch);
        ImGui::SameLine();
        if (ImGui::SmallButton("= this view")) step.shot = editor_shot();
        if (i > 0) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(70.0f * ui_scale());
            ImGui::DragFloat("s", &step.seconds, 0.05f, 0.1f, 60.0f, "%.1f");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110.0f * ui_scale());
            ImGui::Combo("##ease", &step.ease, "cut\0even\0smooth\0slow start\0slow end\0");
        }
        ImGui::SameLine();
        const bool gone = ImGui::SmallButton("x");
        ImGui::PopID();
        if (gone) {
            s.steps.erase(s.steps.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    }
    const double total = sequence_length();
    if (ImGui::Button(s.playing ? "pause##seq" : "play##seq")) {
        s.playing = !s.playing;
        if (s.playing && s.time >= total) s.time = 0.0;
    }
    ImGui::SameLine();
    if (ImGui::Button("|<")) step_frames(-1000000);
    ImGui::SameLine();
    if (ImGui::Button("< frame")) step_frames(-1);
    ImGui::SameLine();
    if (ImGui::Button("frame >")) step_frames(1);
    ImGui::SameLine();
    ImGui::Checkbox("loop", &s.loop);
    int frame = static_cast<int>(std::lround(s.time * 30.0));
    const int frames = static_cast<int>(std::lround(total * 30.0));
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderInt("##scrub", &frame, 0, std::max(frames, 1), "frame %d")) {
        s.playing = false;
        s.time = frame / 30.0;
    }
    ImGui::Text("frame %d of %d, %.2f s of %.2f s (30 game frames a second)", frame, frames, s.time, total);
}

void walk_rows() {
    View& s = view();
    const int size = camera_walk_size();
    if (size == 0) {
        ImGui::TextWrapped("No walk is recorded: \"draw the line of the walk\" in the Cameras tab, then come back.");
        return;
    }
    s.moment = std::clamp(s.moment, 0, size - 1);
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::SliderInt("##walkmoment", &s.moment, 0, size - 1, "moment %d");
    // Where the zone in force changes along the walk: a mark on the slider.
    const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    me::Vec3 at{};
    CameraShotView shot;
    std::string zone, last;
    for (int i = 0; i < size; ++i) {
        (void)camera_walk_frame(i, &at, &shot, &zone);
        if (i > 0 && zone != last) {
            const float x = lo.x + (hi.x - lo.x) * static_cast<float>(i) / static_cast<float>(std::max(size - 1, 1));
            ImGui::GetWindowDrawList()->AddLine(ImVec2(x, lo.y), ImVec2(x, hi.y), IM_COL32(255, 80, 60, 255), 2.0f);
        }
        last = zone;
    }
    ImGui::TextDisabled("red marks: the zone in force changes there");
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

}  // namespace

void camview_update() {
    View& s = view();
    State& st = state();
    if (!active() || doc() == nullptr) {
        if (s.took_figure) st.layers.figure = s.figure_was;
        s.took_figure = s.has_figure = false;
        s.playing = false;
        return;
    }
    if (!s.took_figure) {
        s.figure_was = st.layers.figure;
        s.took_figure = true;
    }
    st.layers.figure = true;
    if (!s.has_figure) {
        const sh::entities::Vec3 p = gs::chara_position(0);
        s.at = {p.x / 4096.0, p.y / 4096.0, p.z / 4096.0};
        s.facing = gs::chara_rotation(0).y * 360.0 / 4096.0;
        s.put = s.at;
        s.has_figure = true;
        s.moment_put = -1;
    }
    const double dt = std::min(static_cast<double>(ImGui::GetIO().DeltaTime), 0.1);
    if (s.source == 0) {
        push_cameras();
        window_keys();
        if (s.moved) {
            // A jump takes the game's camera with it, as a door does; a step lets it follow.
            if (std::hypot(s.at[0] - s.put[0], s.at[2] - s.put[2]) > 3.0) {
                teleport_player(s.at[0], s.at[2], s.facing);
                s.keep = editor_shot();
                s.keep_frames = 3;
                s.trail.clear();
            } else {
                put_figure();
            }
            s.put = s.at;
        }
        s.moved = false;
        // The teleport flies the editor's view to the player when he has landed: this window keeps it where it was.
        if (s.keep_frames > 0) {
            if (player_settling())
                s.keep_frames = 3;
            else
                --s.keep_frames;
            place_camera({s.keep.eye[0], s.keep.eye[1], s.keep.eye[2]}, s.keep.yaw, s.keep.pitch);
        }
        if (!s.paused) {
            s.clock += dt;
            if (s.clock >= kGameFrame) {
                s.clock = std::min(s.clock - kGameFrame, kGameFrame);
                sh::devtools::tool_mode().run_frames = std::max(sh::devtools::tool_mode().run_frames, 1);
            }
        }
        read_game_camera();
        if (s.trail.empty() || std::hypot(s.trail.back()[0] - s.shot.eye[0], s.trail.back()[1] - s.shot.eye[1],
                                          s.trail.back()[2] - s.shot.eye[2]) > 0.02)
            s.trail.push_back(s.shot.eye);
        while (s.trail.size() > 120) s.trail.pop_front();
    } else if (s.source == 1) {
        const double total = sequence_length();
        if (s.playing) {
            s.time += dt;
            if (s.time >= total) {
                s.time = s.loop && total > 0.0 ? std::fmod(s.time, total) : total;
                s.playing = s.loop;
            }
        }
        if (!s.steps.empty()) s.shot = sequence_at(s.time);
        s.zone = "a script's shot";
    } else if (camera_walk_size() > 0) {
        s.moment = std::clamp(s.moment, 0, camera_walk_size() - 1);
        (void)camera_walk_frame(s.moment, &s.at, &s.shot, &s.zone);
        if (s.moment != s.moment_put) put_figure(), s.put = s.at;
        s.moment_put = s.moment;
    }
    s.want = s.want_w >= 16;
}

bool camview_overlay(Draw3D& d) {
    View& s = view();
    if (!active() || !s.has_figure) return false;
    // The game's camera: a small box, the picture's pyramid, the way it came.
    const scene::Camera c = scene_camera(s.shot);
    const double reach = 1.2,
                 half_h = reach * 120.0 / std::max(16.0, double(sh::devtools::free_camera_game_distance()));
    const double half_w = half_h * (s.wide ? 16.0 / 9.0 : 4.0 / 3.0);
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
    d.label(eye, "the game's camera: " + s.zone, kGameCamera);
    for (std::size_t i = 1; i < s.trail.size(); ++i)
        d.line({s.trail[i - 1][0], s.trail[i - 1][1], s.trail[i - 1][2]}, {s.trail[i][0], s.trail[i][1], s.trail[i][2]},
               kTrail, 1.5f);
    camera_zone_outline(d, s.zone, kZoneInForce);
    if (s.source != 0) return false;

    const double y = ground_height(s.at[0], s.at[2]).value_or(s.at[1]);
    const double yaw = s.facing * kPi / 180.0;
    const Vec3 body{s.at[0], y, s.at[2]}, tip{s.at[0] + std::sin(yaw) * 0.9, y, s.at[2] + std::cos(yaw) * 0.9};
    d.circle_xz(body, 0.35, kFigure, 20, 2.0f);
    d.line(body, tip, kFigure, 2.0f);
    d.knob(body, 9.0f, kFigure);
    d.knob(tip, 7.0f, kFigure);
    const ImGuiIO& io = ImGui::GetIO();
    if (s.grab == 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse && !io.KeyAlt) {
        if (near_pointer(tip, 10.0f))
            s.grab = 2;
        else if (near_pointer(body, 12.0f))
            s.grab = 1;
        return s.grab != 0;
    }
    if (s.grab == 0) return false;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        s.grab = 0;
        return true;
    }
    if (const std::optional<me::Vec3> p = pointer_on_level(y)) {
        if (s.grab == 1) {
            s.at = {(*p)[0], y, (*p)[2]};
        } else if (std::hypot((*p)[0] - s.at[0], (*p)[2] - s.at[2]) > 0.05) {
            s.facing = std::fmod(std::atan2((*p)[0] - s.at[0], (*p)[2] - s.at[2]) * 180.0 / kPi + 360.0, 360.0);
        }
        s.moved = true;
    }
    return true;
}

void draw_camview_panel() {
    View& s = view();
    s.drawn_at = ImGui::GetFrameCount();
    s.focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (!s.listening) {
        scene::set_frame_tap(&second_pass);
        s.listening = true;
    }
    if (doc() == nullptr) {
        ImGui::TextDisabled("open a map of a mod in the map editor");
        return;
    }
    ImGui::Text("zone in force: %s", s.zone.c_str());
    if (ImGui::BeginTabBar("##camviewsource")) {
        const char* names[3] = {"the figure", "script shots", "the recorded walk"};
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
    ImGui::Checkbox("pause", &s.paused);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f * ui_scale());
    ImGui::SliderFloat("size", &s.scale, 0.25f, 1.0f, "x%.2f");
    ImGui::SameLine();
    ImGui::Checkbox("16:9", &s.wide);
    ImGui::SameLine();
    ImGui::Checkbox("full bright", &s.bright);
    ImGui::SameLine();
    ImGui::TextDisabled("%d x %d, %.2f ms", s.want_w, s.want_h, s.cost_ms + gpu::offscreen_scene_ms());

    const float aspect = s.wide ? 16.0f / 9.0f : 4.0f / 3.0f;
    const ImVec2 room = ImGui::GetContentRegionAvail();
    const float below = ImGui::GetTextLineHeightWithSpacing() * (s.source == 1 ? 6.0f + float(s.steps.size()) : 3.0f);
    float w = std::max(64.0f, room.x), h = w / aspect;
    if (h > room.y - below && room.y - below > 48.0f) h = room.y - below, w = h * aspect;
    const ImVec2 pixels = ImGui::GetIO().DisplayFramebufferScale;
    s.want_w = std::clamp(static_cast<int>(w * pixels.x * s.scale), 16, 2048);
    s.want_h = std::clamp(static_cast<int>(h * pixels.y * s.scale), 16, 2048);
    std::vector<std::uint8_t> rgba;
    int pw = 0, ph = 0;
    if (gpu::take_offscreen_picture(&rgba, &pw, &ph)) {
        s.picture.set(pw, ph, rgba.data());
        if (!s.save_path.empty()) {
            // A plain PPM for a scripted run's comparison.
            std::ofstream out(s.save_path, std::ios::binary);
            out << "P6\n" << pw << " " << ph << "\n255\n";
            for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) out.write(reinterpret_cast<const char*>(&rgba[i]), 3);
            s.save_path.clear();
        }
    }
    if (s.picture.valid())
        ImGui::Image(ImTextureRef(s.picture.id()), ImVec2(w, h));
    else
        ImGui::Dummy(ImVec2(w, h));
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
    if (word == "figure") {
        double x = s.at[0], z = s.at[2], facing = s.facing;
        in >> x >> z >> facing;
        s.at[0] = x, s.at[2] = z, s.facing = facing;
        s.source = s.ask_source = 0;
        s.moved = true;
    } else if (word == "source") {
        in >> s.source;
        s.source = std::clamp(s.source, 0, 2);
        s.ask_source = s.source;
        s.moment_put = -1;
    } else if (word == "add") {
        s.steps.push_back({editor_shot(), 2.0f, 2});
    } else if (word == "step") {
        int frames = 1;
        in >> frames;
        step_frames(frames);
    } else if (word == "moment") {
        in >> s.moment;
    } else if (word == "save") {
        in >> s.save_path;
    } else if (word == "scale") {
        in >> s.scale;
    } else if (word == "pause") {
        int on = 1;
        in >> on;
        s.paused = on != 0;
    }
    char out[640];
    std::snprintf(out, sizeof out,
                  "{\"shown\":%s,\"source\":%d,\"figure\":[%.3f,%.3f],\"facing\":%.1f,\"eye\":[%.3f,%.3f,%.3f],"
                  "\"yaw\":%.2f,\"pitch\":%.2f,\"zone\":\"%s\",\"picture\":[%d,%d],\"pass_ms\":%.3f,\"steps\":%zu,"
                  "\"frame\":%d,\"draw_ms\":%.3f,\"fps\":%.1f}",
                  active() ? "true" : "false", s.source, s.at[0], s.at[2], s.facing, s.shot.eye[0], s.shot.eye[1],
                  s.shot.eye[2], s.shot.yaw, s.shot.pitch, s.zone.c_str(), s.want_w, s.want_h, s.cost_ms,
                  s.steps.size(), static_cast<int>(std::lround(s.time * 30.0)), gpu::offscreen_scene_ms(),
                  static_cast<double>(ImGui::GetIO().Framerate));
    return out;
}

}  // namespace sh::tools::mapedit
