// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The built-in modding tools: the editor mode (F2, console `editor`) with its Dear ImGui UI,
// and the extension API other tool modules build on. A module adds
//   - panels: ImGui windows listed in the editor's Layout menu (register_panel);
//   - overlays: world-space marks drawn over the frozen world while the editor is open (register_overlay), through
//     Draw3D (lines, boxes, circles, labels at world positions);
//   - selection handlers: what a click on the world means (register_selection_handler), in priority order.
// Everything is called on the main thread from the overlay draw of the frame, with an ImGui frame open. Work that
// must reach the game (warps, teleports, file reads) goes through defer(): it runs in the next frame's update,
// before the game's frame, not from the draw hook.
//
// Units: world positions are metres with the game's axes (x right, y down, z forward). q12() / metres() convert to
// the Q12 integers the Lua API takes.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

struct ImVec2;

namespace sh::tools {

struct Vec3 {
    double x = 0, y = 0, z = 0;
};

// Straight RGBA, 0..1.
struct Color {
    float r = 1, g = 1, b = 1, a = 1;
};

// Metres -> Q12 as the engine's readers do it ((s32)(m * 4096.0f)); Q12 -> metres.
std::int32_t q12(double metres);
double metres(std::int32_t q12);

// How a label is weighed against the others of the frame (Draw3D::label). A label is not drawn at once: at the end
// of the frame the chosen ones are placed first, then the others nearest first, and one that would cover a label
// already placed is left out, so the texts never pile up.
struct LabelRule {
    double size = 0.0;    // metres across of the thing it names; 0: a point. Not named when smaller than its name
    bool chosen = false;  // of the selected or hovered thing, or of the tool in hand: shown before the others
    bool note = false;    // a remark beside a name: only for a chosen thing or from near
};
inline constexpr LabelRule kChosenLabel{0.0, true, false};
// Layers > labels: which are shown (0 all that are near enough to read, 1 only the chosen, 2 none) and the distance
// in metres beyond which no label is shown, the chosen ones included.
struct LabelSettings {
    int mode = 0;
    float range = 40.0f;
};
LabelSettings& label_settings();

// Draws over the world picture of this frame, in the frozen camera's projection. Points behind the camera are
// clipped; a label is skipped when its point is not in view.
class Draw3D {
public:
    void line(const Vec3& a, const Vec3& b, const Color& color, float width = 1.5f);
    // Axis-aligned box between two corners.
    void box(const Vec3& lo, const Vec3& hi, const Color& color, float width = 1.5f);
    // A circle on the horizontal plane through `centre` (spawn and trigger radii).
    void circle_xz(const Vec3& centre, double radius, const Color& color, int segments = 32, float width = 1.5f);
    // Three short axis lines through `p` (`size` metres each way).
    void cross(const Vec3& p, double size, const Color& color, float width = 1.5f);
    // A circle about `centre` in the plane of the unit vectors `u` and `v` (a rotation ring about their normal).
    void ring(const Vec3& centre, const Vec3& u, const Vec3& v, double radius, const Color& color, int segments = 48,
              float width = 1.5f);
    // A filled dot of `pixels` radius at the point (a handle to drag), the same size at any distance.
    void knob(const Vec3& p, float pixels, const Color& color);
    void label(const Vec3& p, const std::string& text, const Color& color, const LabelRule& rule = {});
    // How many pixels a length of `metres` standing at `p` takes on the screen; 0 behind the camera.
    float pixels(const Vec3& p, double metres) const;
    // The point on the overlay (ImGui screen pixels); false behind the camera.
    bool project(const Vec3& p, float* x, float* y) const;
};

struct Panel {
    std::string id;        // unique, "<module>.<name>" ("tools.viewer")
    std::string title;     // window title
    std::string menu;      // group in the Layout menu ("View", "World", "Data")
    // Draws the window body; the host has opened the window with `title`. Empty: the tool draws it by itself and the
    // host keeps only whether it is shown (a bar of the editor).
    std::function<void()> draw;
    bool open = true;      // shown when the editor first opens
    bool auto_size = true; // the window follows its contents (false: the user sizes it; for lists and editors)
};
// False when the id is taken.
bool register_panel(Panel panel);

struct Overlay {
    std::string id;     // unique
    std::string label;  // its tick in View > Overlays
    std::function<void(Draw3D&)> draw;
    bool enabled = false;
};
bool register_overlay(Overlay overlay);

// A click on the world (outside the UI).
struct Pick {
    bool hit = false;            // the ray met drawn geometry
    Vec3 point;                  // metres; meaningful when hit
    Vec3 normal;                 // unit, toward the camera
    Vec3 ray_origin, ray_dir;    // the camera ray in metres (dir is unit)
    int button = 0;              // 0 left, 1 right, 2 middle
};
// true: the handler took the click and the ones after it are not asked. Lower priority runs first; the built-in
// coordinates handler is priority 1000.
using SelectFn = std::function<bool(const Pick&)>;
bool register_selection_handler(std::string id, int priority, SelectFn fn);

// The editor is open (the game is held, the free camera flies).
bool active();
// Runs `fn` at the next frame's update, before the game's frame (warps, teleports, console commands, file reads).
void defer(std::function<void()> fn);
// Runs a console line (as typed in the console) at the next update.
void run_command(const std::string& line);
void copy_to_clipboard(const std::string& text);
// What a tool adds to the menu bar and round the picture (the map editor's whole frame of bars).
struct EditorBars {
    std::function<void()> editor_items;  // the first items of the menu "Editor"
    std::function<void()> menus;         // menus of its own after "Editor"; it begins and ends them
    std::function<void()> view_items;    // the first items of "View"
    std::function<void()> help_items;    // the first items of "Help"
    // The name at the right end of the menu bar (the mod), marked when something is not saved; a click on it opens
    // the panel `title_panel`. Empty: the camera's place stands there.
    std::function<std::string(bool* unsaved)> title;
    std::string title_panel;
    std::function<bool()> takes_page_keys;  // PageUp and PageDown are its own now, not the maps'
    std::function<void()> bars;  // bars docked under the menu bar, made every frame after it and before the panels
};
void set_editor_bars(EditorBars bars);
// Asked when F2 is pressed in the editor: true keeps the key for the panel (a rename there), false leaves the editor.
void set_f2_keeper(std::function<bool()> fn);
// Whether the cross at the last clicked point is drawn (on by default; a tool with a cursor of its own draws that).
void set_pick_marker(bool shown);
// The camera ray through the pointer of this frame (metres, `dir` unit) and the pointer in overlay pixels; false
// when there is no view yet. Whether the pointer is over a panel is ImGui's WantCaptureMouse.
bool pointer_ray(Vec3* origin, Vec3* dir);
// The first solid point of the drawn geometry along a ray, within `reach` metres.
bool ray_surface(const Vec3& origin, const Vec3& dir, Vec3* point, double reach = 400.0);
// A world point on the overlay (ImGui screen pixels); false behind the camera.
bool project(const Vec3& p, float* x, float* y);
// The depth picture: a tool that wants its lines hidden behind the world draws the world's triangles into it
// (depth_clear, then depth_add for each mesh: points as x y z in metres, triangles as three point numbers) whenever
// the view or the world changed; the picture stays until cleared again or forgotten. set_depth_mode says what
// Draw3D does with it from then on: 0 draws everything (the default), 1 leaves out what a surface hides, 2 draws
// the hidden parts faint. point_hidden asks it about one point.
void depth_clear();
void depth_forget();
void depth_add(const double* points, std::size_t point_count, const int* triangles, std::size_t triangle_count);
void set_depth_mode(int mode);
bool point_hidden(const Vec3& p);
// Where world triangles are seen, cell by cell of the depth picture: `seen` gets a byte a cell, row by row (255: a
// triangle covers the cell's middle and no surface of the picture stands before it there), `rect` the overlay
// pixels the cells cover. A fill drawn through it ends at the edge of what hides it, not at the borders of its own
// triangles. false: there is no depth picture.
struct DepthCells {
    int w = 0, h = 0;
    float rect[4] = {0, 0, 0, 0};  // x0, y0, x1, y1
    std::vector<unsigned char> seen;
};
bool depth_cells(const double* points, std::size_t point_count, const int* triangles, std::size_t triangle_count,
                 DepthCells* out);
// The interface scale (1 at 720 lines): sizes in pixels are multiplied by it.
float ui_scale();
// The last world pick of the left button (hit false when none yet).
const Pick& last_pick();
// Where the free camera stands and looks (metres; yaw and pitch in degrees).
Vec3 camera_position();
void camera_angles(double* yaw_deg, double* pitch_deg);
// Moves the free camera (yaw in degrees, level).
void place_camera(const Vec3& position, double yaw_deg, double pitch_deg = 0.0);  // pitch + looks down

}  // namespace sh::tools
