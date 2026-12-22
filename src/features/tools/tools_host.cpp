// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The editor mode of the built-in modding tools: the Dear ImGui context on the SDL3 window,
// its draw lists handed to the engine's overlay (so the UI renders the same under GL and Vulkan, and never lands in
// the frame captures the overlay stays out of), the editor's enter and leave, the registries of tools.h and the
// console commands `editor` and `editorshot`.

#include "audio/game/game_sound_driver.h"
#include "engine/desktop/clipboard.h"
#include "engine/devtools/free_camera_api.h"
#include "engine/devtools/map_editor_start.h"
#include "engine/runtime/world_object_runtime.h"
#include "features/tools/editor_style.h"
#include "features/tools/flow.h"
#include "features/tools/tools.h"
#include "features/tools/tools_internal.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_internal.h>

#include <algorithm>
#include <deque>
#include <fstream>
#include <iterator>
#include <optional>
#include <cmath>
#include <numbers>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "engine/app/pc_paths.h"
#include "formats/common/json.h"
#include "engine/config/pc_config.h"
#include "engine/mods/extra_config.h"
#include "engine/console/instance.h"
#include "engine/console/registry.h"
#include "engine/debug/commands/game_switches.h"
#include "engine/devtools/tool_mode.h"
#include "engine/game_state/game_state.h"
#include "engine/game_state/session.h"
#include "engine/coop/coop_link.h"
#include "engine/log/sh_log.h"
#include "engine/mods/stories.h"
#include "i18n/localization.h"
#include "i18n/text_bridge.h"
#include "engine/platform/window.h"
#include "render/gpu/frame_driver.h"
#include "render/gpu/render_queries.h"
#include "render/gpu/render_state.h"
#include "render/overlay/overlay.h"
#include "render/scene/scene.h"
#include "render/scene/surface_query.h"
#include "render/world/world_scene_source.h"

extern SDL_Window* g_window;
extern int g_freeCameraOn;
extern "C" {
void Pc_MapWarp_SetStory(const char* story);
extern int g_consoleTyping;
extern int g_PcDebugMenuActive;
}

namespace sh::tools {

namespace gs = sh::game_state;

namespace {

constexpr double kGeomPerMetre = 256.0;
constexpr double kNearView = 16.0;  // geometry units in front of the eye: closer points are clipped
constexpr double kPickReach = 400.0 * kGeomPerMetre;

struct PanelEntry {
    Panel panel;
    bool open = true;
    int front_frames = 0;  // counts down to the frame its tab is brought to the front of its dock
    int settle = -1;       // a panel new to the kept layout: frames it still has to stay docked (-1 not looked at)
};

struct OverlayEntry {
    Overlay overlay;
};

struct HandlerEntry {
    std::string id;
    int priority = 0;
    SelectFn fn;
};

struct Host {
    bool imgui_ready = false;
    float ui_scale = 0.0f;  // the style's scale, set at the first draw
    float ui_scale_edit = 0.0f;  // the View menu's slider while it is dragged (applied on release)
    // Docking: the panels a tool wants along the sides (ids), built when asked for; the layout itself is ImGui's
    // settings file beside the executable.
    std::string layout_path;
    bool layout_restored = false;
    // Each dock's front tab as the kept layout has it: every window that appears takes the front from the one before.
    std::vector<std::pair<ImGuiID, ImGuiID>> front_tabs;
    bool read_front_tabs = false;
    int front_tabs_frames = 0;
    DockPlan plan;
    std::vector<std::string> closed_side[2];  // what toggle_side closed at the left (0) and the right (1)
    bool dock_build = false;
    int dock_focus_frames = 0;
    bool fit_view = false;      // the view keeps to the free middle of the dock area
    float free_area[4] = {};    // that middle: x, y, w, h in overlay pixels (w 0: not known yet)
    std::vector<PanelEntry> panels;
    std::vector<OverlayEntry> overlays;
    std::vector<HandlerEntry> handlers;
    std::vector<std::function<void()>> deferred;
    Pick pick;
    bool toggle_requested = false;
    // A shot of the next presented frame: with the tool UI or without it.
    std::string shot_path;
    bool shot_with_ui = false;
    int shot_frames = 0;
    bool shot_window = false;  // the window form (shotwin)  // frames until the capture (the UI must be drawn, or left out, in a whole frame first)
    bool hide_ui_this_frame = false;
    EditorBars bars;
    std::function<bool()> keeps_f2;     // true: F2 renames in a panel now instead of leaving the editor
    bool pick_marker = true;
    bool scripted_pick = false;
    // A scripted turn (`editorturn`): angle units added to the camera's aim at each of the next updates.
    int turn_frames = 0;
    double turn_yaw = 0.0, turn_pitch = 0.0;
    float scripted_pick_at[2] = {0.5f, 0.5f};  // picture fractions
    // A scripted pointer (`editormouse`): one step a frame, each a place and the left button's state. While it is
    // in force the real pointer is not read, so a run without a window can click and drag.
    struct MouseStep {
        bool world = false;  // `at` is a world point (metres), projected when the step runs; else picture fractions
        Vec3 at;
        bool down = false;
        int mods = 0;  // 1 Ctrl, 2 Shift held with the step (a click in a list), -1: the keyboard's own
        float wheel = 0.0f;  // notches the wheel turns with the step (+ scrolls up)
        bool right = false;  // the right button is down with the step (a context menu)
    };
    std::deque<MouseStep> mouse_steps;
    // Keys of scripted runs: each is held for one frame (with its modifiers) and let go the next.
    struct KeyStep {
        int key = 0;
        bool ctrl = false, shift = false, down = false;
    };
    std::deque<KeyStep> key_steps;
    bool mouse_scripted = false;
    bool mouse_down = false, mouse_right_down = false;
    float mouse_at[2] = {0.f, 0.f};  // overlay pixels
    // The console's own `shot` and `shotwin`, wrapped so the editor's UI stays out of them.
    std::function<Result<void>(sh::console::Context&, const sh::console::Args&)> shot_run, shotwin_run;
};

Host& host() {
    static Host h;
    return h;
}

// --- the editor's view of the frame ---

struct ViewCamera {
    double m[3][3] = {};
    double t[3] = {};
    double h = 1.0, ofs_x = 0.0, ofs_y = 0.0;
    float rect[4] = {-160.f, 160.f, -120.f, 120.f};  // the world pass's prim rectangle (left, right, top, bottom)
    overlay::Rect picture;                           // where the picture sits on the overlay target
    bool valid = false;
};

ViewCamera s_view;

void capture_view() {
    const world_scene::source::Camera c = world_scene::source::camera();
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k) s_view.m[r][k] = c.m[r][k];
        s_view.t[r] = c.t[r];
    }
    s_view.h = c.h > 0.0f ? c.h : 1.0;
    s_view.ofs_x = c.ofs_x;
    s_view.ofs_y = c.ofs_y;
    for (int i = 0; i < 4; ++i) s_view.rect[i] = render::published().world_ortho_rect[static_cast<std::size_t>(i)];
    s_view.picture = overlay::overlay().frame().picture;
    s_view.valid = s_view.picture.w > 0.f && s_view.picture.h > 0.f && s_view.rect[1] != s_view.rect[0] &&
                   s_view.rect[3] != s_view.rect[2];
}

// World metres -> view space (geometry units).
void to_view(const Vec3& p, double v[3]) {
    const double g[3] = {p.x * kGeomPerMetre, p.y * kGeomPerMetre, p.z * kGeomPerMetre};
    for (int r = 0; r < 3; ++r) v[r] = s_view.m[r][0] * g[0] + s_view.m[r][1] * g[1] + s_view.m[r][2] * g[2] + s_view.t[r];
}

// View space -> overlay pixels; the point must be in front of the eye.
void view_to_screen(const double v[3], float* x, float* y) {
    const double sx = s_view.h * v[0] / v[2] + s_view.ofs_x;
    const double sy = s_view.h * v[1] / v[2] + s_view.ofs_y;
    const double fx = (sx - s_view.rect[0]) / (s_view.rect[1] - s_view.rect[0]);
    const double fy = (sy - s_view.rect[2]) / (s_view.rect[3] - s_view.rect[2]);
    *x = static_cast<float>(s_view.picture.x + fx * s_view.picture.w);
    *y = static_cast<float>(s_view.picture.y + fy * s_view.picture.h);
}

// The camera ray through an overlay pixel, in metres.
bool screen_ray(float x, float y, Vec3* origin, Vec3* dir) {
    if (!s_view.valid) return false;
    const double fx = (x - s_view.picture.x) / s_view.picture.w;
    const double fy = (y - s_view.picture.y) / s_view.picture.h;
    const double sx = s_view.rect[0] + fx * (s_view.rect[1] - s_view.rect[0]);
    const double sy = s_view.rect[2] + fy * (s_view.rect[3] - s_view.rect[2]);
    const double dv[3] = {(sx - s_view.ofs_x) / s_view.h, (sy - s_view.ofs_y) / s_view.h, 1.0};
    double eye[3] = {}, dw[3] = {};
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) {
            eye[c] -= s_view.m[r][c] * s_view.t[r];
            dw[c] += s_view.m[r][c] * dv[r];
        }
    }
    const double len = std::sqrt(dw[0] * dw[0] + dw[1] * dw[1] + dw[2] * dw[2]);
    if (len <= 0.0) return false;
    *origin = {eye[0] / kGeomPerMetre, eye[1] / kGeomPerMetre, eye[2] / kGeomPerMetre};
    *dir = {dw[0] / len, dw[1] / len, dw[2] / len};
    return true;
}

ImU32 im_color(const Color& c) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, c.a));
}

// --- ImGui on the engine overlay ---

void upload_textures(ImDrawData* data) {
    if (data->Textures == nullptr) return;
    overlay::TextureStore& store = overlay::overlay().textures();
    for (ImTextureData* tex : *data->Textures) {
        if (tex->Status == ImTextureStatus_OK) continue;
        const overlay::Format format = tex->Format == ImTextureFormat_Alpha8 ? overlay::Format::Alpha8
                                                                             : overlay::Format::Rgba8;
        if (tex->Status == ImTextureStatus_WantCreate) {
            const overlay::TextureId id =
                store.create(tex->Width, tex->Height, format, overlay::Filter::Linear,
                             static_cast<const std::uint8_t*>(tex->GetPixels()));
            tex->SetTexID(static_cast<ImTextureID>(id));
            tex->SetStatus(ImTextureStatus_OK);
        } else if (tex->Status == ImTextureStatus_WantUpdates) {
            // The whole texture again: the atlas only grows on new glyphs, which is rare.
            store.update(static_cast<overlay::TextureId>(tex->GetTexID()), tex->Width, tex->Height,
                         static_cast<const std::uint8_t*>(tex->GetPixels()));
            tex->SetStatus(ImTextureStatus_OK);
        } else if (tex->Status == ImTextureStatus_WantDestroy && tex->UnusedFrames > 0) {
            store.destroy(static_cast<overlay::TextureId>(tex->GetTexID()));
            tex->SetTexID(ImTextureID_Invalid);
            tex->SetStatus(ImTextureStatus_Destroyed);
        }
    }
}

void submit_draw_data(ImDrawData* data) {
    upload_textures(data);
    overlay::DrawList& list = overlay::overlay().list();
    std::vector<overlay::Vertex> tris;
    for (const ImDrawList* cl : data->CmdLists) {
        for (const ImDrawCmd& cmd : cl->CmdBuffer) {
            if (cmd.UserCallback != nullptr || cmd.ElemCount == 0) continue;
            const ImVec4 clip = cmd.ClipRect;
            if (clip.z <= clip.x || clip.w <= clip.y) continue;
            list.set_scissor(overlay::Space::Target, {clip.x, clip.y, clip.z - clip.x, clip.w - clip.y});
            tris.clear();
            tris.reserve(cmd.ElemCount);
            for (unsigned int i = 0; i < cmd.ElemCount; ++i) {
                const ImDrawVert& v = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + i]];
                overlay::Vertex o;
                o.x = v.pos.x;
                o.y = v.pos.y;
                o.u = v.uv.x;
                o.v = v.uv.y;
                // ImU32 colours keep red in the low byte.
                o.rgba[0] = static_cast<std::uint8_t>(v.col & 0xFF);
                o.rgba[1] = static_cast<std::uint8_t>((v.col >> 8) & 0xFF);
                o.rgba[2] = static_cast<std::uint8_t>((v.col >> 16) & 0xFF);
                o.rgba[3] = static_cast<std::uint8_t>((v.col >> 24) & 0xFF);
                tris.push_back(o);
            }
            list.triangles(overlay::Space::Target, tris, static_cast<overlay::TextureId>(cmd.GetTexID()));
        }
    }
    list.clear_scissor();
}

bool keep_old_layout(bool found);

void init_imgui() {
    Host& h = host();
    if (h.imgui_ready || g_window == nullptr) return;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    // The layout of the panels (docked, floating, tab order, sizes) is kept between runs beside the executable.
    h.layout_path = std::string(PcPaths_ExeDir()) + "/editor_layout.ini";
    h.layout_restored = h.read_front_tabs = keep_old_layout(SDL_GetPathInfo(h.layout_path.c_str(), nullptr));
    io.IniFilename = h.layout_path.c_str();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    // The drawer below reads ImDrawCmd::VtxOffset: a list of more than 65535 corners (a large mesh's lines) is then
    // split instead of its numbers wrapping round into wild shapes.
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;  // the engine owns the OS pointer (hidden)
    io.MouseDrawCursor = true;                               // the pointer is drawn with the UI
    ImGui_ImplSDL3_InitForOther(g_window);
    // The text fields copy and paste through the same cleaning as the tools' own copies.
    ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
    platform.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) {
        (void)sh::desktop::clipboard_put(text != nullptr ? text : "");
    };
    platform.Platform_GetClipboardTextFn = [](ImGuiContext*) -> const char* {
        static std::string held;
        held = sh::desktop::clipboard_get();
        return held.c_str();
    };
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, nullptr, 0);
    io.BackendRendererName = "sh_overlay";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    style::load_fonts();
    h.imgui_ready = true;
}

// --- editor state ---

struct Saved {
    int fog_disabled = 0;
    bool fog_enabled = true;
    int free_camera = 0;
    std::int32_t camera_pos[3] = {};
    std::int32_t camera_yaw = 0;
    int draw_distance_pct = 100;
    int whole_map = 2;
    float brightness = 1.0f;
    float contrast = 1.0f;
    bool collision_view = false;
};
Saved s_saved;

bool s_play_health = false;  // the played game got unlimited health from the editor: taken back on return
bool s_play_unseen = false;  // the same for the enemies that leave the player alone
bool s_hold_open = false;  // the editor's opening waits (hold_reopen)
bool s_fog_wanted = false;  // keep_world_fog was asked since the viewer was last applied
bool s_hold_play = false;   // the game runs from the editor with the map's own events held
bool s_reenter = false;     // a warp left the editor: open it again when the new map is in play
int s_reenter_frames = 0;   // frames waited for it

std::string s_view_story;
bool s_keep_view_story = false;  // the editor opens again after its own warp: the choice stays

const std::string& played_story() { return sh::game::session().game.save.story; }

// An interface text with its {story} filled in.
std::string story_text(const char* key, const std::string& story) {
    const char* text = Pc_TextGet(key);
    std::string s = text != nullptr ? text : key;
    if (const std::size_t at = s.find("{story}"); at != std::string::npos) s.replace(at, 7, story);
    return s;
}

int s_play_frames = 0;      // frames in a row the editor could hold the game

// The editor holds the game, so it opens in play and also over a script scene or a message (their next step waits
// until it is closed, and a map whose scene never ends, like map1_s04, stays editable). Not over a menu, a movie, a
// load, the save screen or the game over: those own the screen and the session state.
bool can_hold_game() {
    if (gs::game_state() != gs::GameState::InGame) return false;
    if (sh::game::session().music_status(sh::game::music_status::kPause)) return false;
    switch (gs::sys_state()) {
        case gs::SysState::Gameplay:
        case gs::SysState::ReadMessage:
        case gs::SysState::EventCallback:
        case gs::SysState::EventSetFlag:
        case gs::SysState::EventPlaySound:
            return true;
        default:
            return false;
    }
}

}  // namespace

// --- tools_internal.h ---

ViewerSettings& viewer() {
    static ViewerSettings v;
    return v;
}

void apply_viewer() {
    ViewerSettings& v = viewer();
    scene::ViewerOverrides& o = scene::viewer_overrides();
    o.active = true;
    o.wireframe = v.wireframe;
    o.full_bright = v.full_bright;
    o.light_scale = v.light_scale;
    o.fog_off = v.fog_off;
    o.flashlight_off = v.flashlight_off;
    // The world fog and its far drop: the free camera's own fog switch, the draw distance at its widest and every
    // exterior cell drawn.
    const bool fog_kept = std::exchange(s_fog_wanted, false);
    set_fog_debug_disabled(v.fog_off && !fog_kept ? 1 : 0);
    if (!v.fog_off || fog_kept) set_world_fog_enabled(s_saved.fog_enabled);
    // The Camera view's picture is of the place its player stands, wherever the editor's view is: the whole map
    // stays drawn for it too (the editor's own fog hides the far cells of the main view as before).
    const bool whole = v.fog_off || fog_kept;
    set_draw_distance(whole ? 200 : s_saved.draw_distance_pct, whole ? 1 : s_saved.whole_map);
    render::graphics().brightness = s_saved.brightness * v.brightness;
    render::graphics().contrast = s_saved.contrast * v.contrast;
    set_collision_view(v.collision_view);
}

void enter_editor() {
    if (tool_mode_active()) return;
    // The start's hold ends where the editor stands: from here the game makes sound only when it is played.
    if (sh::audio::game_sound_driver().sounds_held()) sh::audio::game_sound_driver().hold_sounds(false);
    s_hold_play = false;
    play_cheats(false, false);
    if (const auto blocked = sh::coop::link().cheats_blocked; blocked != nullptr && blocked()) {
        SH_ECHO("%s", sh::i18n::ui_text("ui.coop.cheats_off"));
        return;
    }
    if (!tools_enabled()) {
        SH_ECHO("[EDITOR] off: Options > Interface > Modding Tools (F2), or modding_tools = 1 in config.cfg");
        return;
    }
    if (!can_hold_game() || g_consoleTyping || g_PcDebugMenuActive) {
        SH_ECHO("[EDITOR] opens in play only (not over a menu, a movie, a load or the game over)");
        return;
    }
    init_imgui();
    // Opened from play: the story shown is the one played. After the editor's own warp it is still the user's choice
    // (and the warp's game is of it).
    if (!s_keep_view_story || (!s_view_story.empty() && sh::mods::find_story(s_view_story) == nullptr)) {
        s_view_story = sh::mods::find_story(played_story()) != nullptr ? played_story() : std::string();
    }
    s_keep_view_story = false;
    s_saved.fog_disabled = fog_debug_disabled();
    s_saved.fog_enabled = world_fog_enabled();
    s_saved.free_camera = g_freeCameraOn;
    if (g_freeCameraOn) {
        sh::devtools::free_camera_position(s_saved.camera_pos);
        std::int32_t pitch = 0;
        sh::devtools::free_camera_angles(&s_saved.camera_yaw, &pitch);
    }
    draw_distance(&s_saved.draw_distance_pct, &s_saved.whole_map);
    s_saved.brightness = render::graphics().brightness;
    s_saved.contrast = render::graphics().contrast;
    s_saved.collision_view = collision_view_enabled();

    sh::devtools::ToolMode& mode = sh::devtools::tool_mode();
    mode.active = true;
    mode.mouse_look = mode.keyboard_captured = mode.wheel_captured = false;
    if (!g_freeCameraOn) {
        sh::devtools::set_free_camera(true);
        // From the game camera's place, turned toward the player: the view the player was looking at.
        std::int32_t cam[3] = {};
        sh::devtools::free_camera_position(cam);
        const sh::entities::Vec3 p = gs::chara_position(0);
        const double dx = p.x - cam[0], dz = p.z - cam[2];
        if (dx != 0.0 || dz != 0.0) {
            const auto yaw = static_cast<std::int32_t>(std::lround(std::atan2(dx, dz) * 4096.0 / (2.0 * std::numbers::pi))) & 4095;
            sh::devtools::free_camera_place(cam, yaw);
        }
    }
    apply_viewer();
    // The first run: the panels go to their places instead of lying over the picture.
    if (static bool s_first = true; std::exchange(s_first, false) && !host().layout_restored) host().dock_build = true;
    if (ImGui::GetCurrentContext() != nullptr) ImGui::GetIO().ClearInputKeys();
    SH_LOG("[EDITOR] on -- F2 or `editor off` leaves; right mouse button looks, WASD/QE fly");
}

void leave_editor() {
    if (!tool_mode_active()) return;
    sh::devtools::ToolMode& mode = sh::devtools::tool_mode();
    mode.active = false;
    sh::devtools::set_free_camera_window(0, 0, 1.0f);
    mode.run_frames = 0;
    mode.mouse_look = mode.keyboard_captured = mode.wheel_captured = false;
    scene::viewer_overrides() = scene::ViewerOverrides{};
    set_draw_distance(s_saved.draw_distance_pct, s_saved.whole_map);
    render::graphics().brightness = s_saved.brightness;
    render::graphics().contrast = s_saved.contrast;
    set_collision_view(s_saved.collision_view);
    if (s_saved.free_camera) {
        sh::devtools::free_camera_place(s_saved.camera_pos, s_saved.camera_yaw);
    } else if (g_freeCameraOn) {
        sh::devtools::set_free_camera(false);
    }
    set_fog_debug_disabled(s_saved.fog_disabled);
    set_world_fog_enabled(s_saved.fog_enabled);
    SH_LOG("[EDITOR] off");
}

bool tool_mode_active() { return sh::devtools::tool_mode().active; }

// --- the story shown ---

const std::string& view_story() { return s_view_story; }

bool story_filter_shown() { return !sh::mods::active_stories().empty(); }

std::string story_label(const std::string& id) {
    if (id.empty()) {
        const char* main_story = Pc_TextGet("ui.title.main_story");
        return main_story != nullptr ? main_story : "MAIN STORY";
    }
    const sh::mods::Story* story = sh::mods::find_story(id);
    const char* title =
        story != nullptr && !story->decl.title.empty() ? Pc_TextGet(story->decl.title.c_str()) : nullptr;
    return title != nullptr ? title : id;
}

bool set_view_story(const std::string& id) {
    std::string full = id == "main" || id == sh::convert::mapdata::kMainStory ? std::string() : id;
    if (!full.empty() && sh::mods::find_story(full) == nullptr) return false;
    if (full != s_view_story) {
        s_view_story = std::move(full);
        SH_LOG("[EDITOR] story shown: %s (%s)%s", s_view_story.empty() ? "silenthill:main" : s_view_story.c_str(),
               story_label(s_view_story).c_str(),
               s_view_story == played_story() ? "" : "; view only until a map warp, the running game is another story");
    }
    return true;
}

sh::maps::MapRuntime::StoryView story_view(const sh::convert::mapdata::StoryCondition& when) {
    return sh::maps::MapRuntime::condition_view(when, s_view_story);
}

std::string story_view_suffix(const sh::convert::mapdata::StoryCondition& when) {
    switch (story_view(when)) {
        case sh::maps::MapRuntime::StoryView::On:
            return {};
        case sh::maps::MapRuntime::StoryView::Off:
            return "  (off)";
        default:
            return "  (story " + story_label(when.story) + ")";
    }
}

void warp_to_map(const std::string& map) {
    defer([map] {
        const bool was = tool_mode_active();
        leave_editor();
        // The new game of the warp is of the story shown; without stories the warp keeps the game's, as ever.
        if (story_filter_shown()) {
            Pc_MapWarp_SetStory(s_view_story.c_str());
            s_keep_view_story = was;
        }
        s_reenter = was;
        sh::devtools::tool_mode().hold_events = was;
        s_reenter_frames = 0;
        s_play_frames = 0;
        run_command_now("map " + map);
    });
}

std::vector<std::pair<std::string, bool>> panel_states() {
    std::vector<std::pair<std::string, bool>> out;
    for (const PanelEntry& e : host().panels) out.emplace_back(e.panel.id, e.open);
    return out;
}

void dock_panels(DockPlan plan, bool rebuild) {
    host().plan = std::move(plan);
    if (rebuild) host().dock_build = true;
}

bool free_area(float out[4]) {
    const Host& h = host();
    std::copy(std::begin(h.free_area), std::end(h.free_area), out);
    return out[2] > 0.0f && out[3] > 0.0f;
}

namespace {

// Where a panel stands now: 0 docked at the left of the picture, 1 at the right, -1 neither.
int side_of(const PanelEntry& e) {
    const Host& h = host();
    const ImGuiWindow* w = ImGui::FindWindowByName(e.panel.title.c_str());
    if (w == nullptr || w->DockNode == nullptr || h.free_area[2] <= 0.0f) return -1;
    ImGuiDockNode* node = w->DockNode;
    if (ImGui::DockNodeGetRootNode(node)->CentralNode == nullptr) return -1;  // a group that floats
    if (node->Pos.x + node->Size.x <= h.free_area[0] + 1.0f) return 0;
    return node->Pos.x >= h.free_area[0] + h.free_area[2] - 1.0f ? 1 : -1;
}

}  // namespace

bool side_open(bool left) {
    for (const PanelEntry& e : host().panels)
        if (e.open && e.panel.draw && side_of(e) == (left ? 0 : 1)) return true;
    return false;
}

void toggle_side(bool left) {
    Host& h = host();
    std::vector<std::string>& closed = h.closed_side[left ? 0 : 1];
    if (side_open(left)) {
        closed.clear();
        for (PanelEntry& e : h.panels)
            if (e.open && e.panel.draw && side_of(e) == (left ? 0 : 1)) e.open = false, closed.push_back(e.panel.id);
        return;
    }
    std::vector<std::string> wanted = closed;
    if (wanted.empty())
        for (const std::string& id : left ? h.plan.left : h.plan.right)
            if (std::find(h.plan.open.begin(), h.plan.open.end(), id) != h.plan.open.end()) wanted.push_back(id);
    // The left side can be one the default opens nothing of.
    if (wanted.empty()) wanted = left ? h.plan.left : h.plan.right;
    for (const std::string& id : wanted) (void)set_panel_open(id, true);
}

bool layout_restored() { return host().layout_restored; }

void front_tabs_again() { host().front_tabs_frames = 6; }

void fit_view_to_free_area(bool fit) { host().fit_view = fit; }

void show_panel(const std::string& id) {
    for (PanelEntry& e : host().panels) {
        if (e.panel.id != id) continue;
        e.open = true;
        e.front_frames = 2;  // a window just opened joins its dock in its first frame
    }
}

bool set_panel_open(const std::string& id, bool open) {
    bool found = false;
    for (PanelEntry& e : host().panels) {
        if (id == "all" || e.panel.id == id) {
            e.open = open;
            found = true;
        }
    }
    return found;
}

void cancel_reopen() { s_reenter = false; }

void hold_events_in_play(bool hold) { s_hold_play = hold; }

void hold_reopen(bool hold) { s_hold_open = hold; }
void keep_world_fog() { s_fog_wanted = true; }

bool game_holdable() { return can_hold_game(); }

void play_cheats(bool health, bool unseen) {
    // Only what the editor switched on is switched off: a cheat the user typed himself stays his.
    if (health && g_cheatGodMode == 0) s_play_health = true;
    if (unseen && g_cheatUnseen == 0) s_play_unseen = true;
    if (health) g_cheatGodMode = 1;
    if (unseen) g_cheatUnseen = 1;
    if (!health && s_play_health) g_cheatGodMode = 0, s_play_health = false;
    if (!unseen && s_play_unseen) g_cheatUnseen = 0, s_play_unseen = false;
}

const std::string& game_story() { return played_story(); }

void reopen_after_load() {
    s_reenter = true;
    s_keep_view_story = true;
    s_reenter_frames = 0;
    s_play_frames = 0;
    sh::devtools::tool_mode().hold_events = true;
}

namespace {

std::vector<void (*)()>& world_draws() {
    static std::vector<void (*)()> list;
    return list;
}

std::vector<void (*)()>& frame_updates() {
    static std::vector<void (*)()> list;
    return list;
}

}  // namespace

void add_world_draw(void (*fn)()) {
    world_draws().push_back(fn);
    sh::world::WorldObjectRuntime::set_tool_draw([] {
        for (void (*draw)() : world_draws()) draw();
    });
}

void add_frame_update(void (*fn)()) { frame_updates().push_back(fn); }

bool shot_pending() { return host().shot_frames > 0; }

void request_shot(const std::string& path, bool with_ui) {
    Host& h = host();
    h.shot_path = path;
    h.shot_with_ui = with_ui;
    h.shot_frames = 2;
}

// --- tools.h ---

std::int32_t q12(double metres) {
    volatile float scaled = static_cast<float>(metres) * 4096.0f;
    return static_cast<std::int32_t>(scaled);
}

double metres(std::int32_t q12) { return static_cast<double>(q12) / 4096.0; }

bool register_panel(Panel panel) {
    Host& h = host();
    for (const PanelEntry& e : h.panels)
        if (e.panel.id == panel.id) return false;
    PanelEntry e;
    e.open = panel.open;
    e.panel = std::move(panel);
    h.panels.push_back(std::move(e));
    return true;
}

bool register_overlay(Overlay overlay) {
    Host& h = host();
    for (const OverlayEntry& e : h.overlays)
        if (e.overlay.id == overlay.id) return false;
    h.overlays.push_back({std::move(overlay)});
    return true;
}

bool set_overlay_enabled(const std::string& id, bool on) {
    for (OverlayEntry& e : host().overlays) {
        if (e.overlay.id == id) {
            e.overlay.enabled = on;
            return true;
        }
    }
    return false;
}

bool overlay_enabled(const std::string& id) {
    for (const OverlayEntry& e : host().overlays)
        if (e.overlay.id == id) return e.overlay.enabled;
    return false;
}

bool register_selection_handler(std::string id, int priority, SelectFn fn) {
    Host& h = host();
    for (const HandlerEntry& e : h.handlers)
        if (e.id == id) return false;
    h.handlers.push_back({std::move(id), priority, std::move(fn)});
    std::stable_sort(h.handlers.begin(), h.handlers.end(),
                     [](const HandlerEntry& a, const HandlerEntry& b) { return a.priority < b.priority; });
    return true;
}

bool active() { return tool_mode_active(); }

void defer(std::function<void()> fn) { host().deferred.push_back(std::move(fn)); }

void run_command(const std::string& line) {
    defer([line] { run_command_now(line); });
}

void set_editor_bars(EditorBars bars) { host().bars = std::move(bars); }
void set_f2_keeper(std::function<bool()> fn) { host().keeps_f2 = std::move(fn); }
void set_pick_marker(bool shown) { host().pick_marker = shown; }

void copy_to_clipboard(const std::string& text) {
    if (sh::desktop::clipboard_put(text)) {
        SH_LOG("[EDITOR] copied: %s", text.c_str());
    } else {
        SH_LOG("[EDITOR] NOT copied (the clipboard did not take it): %s", text.c_str());
    }
}

const Pick& last_pick() { return host().pick; }

bool pointer_ray(Vec3* origin, Vec3* dir) {
    const ImVec2 m = ImGui::GetIO().MousePos;
    if (m.x <= -FLT_MAX * 0.5f) return false;
    return screen_ray(m.x, m.y, origin, dir);
}

bool ray_surface(const Vec3& origin, const Vec3& dir, Vec3* point, double reach) {
    const scene::SurfaceVec from = {origin.x * kGeomPerMetre, origin.y * kGeomPerMetre, origin.z * kGeomPerMetre};
    const double r = reach * kGeomPerMetre;
    const scene::SurfaceVec to = {from[0] + dir.x * r, from[1] + dir.y * r, from[2] + dir.z * r};
    const auto hit = scene::solid_surface_on_segment(from, to, 0.0);
    if (!hit) return false;
    *point = {hit->point[0] / kGeomPerMetre, hit->point[1] / kGeomPerMetre, hit->point[2] / kGeomPerMetre};
    return true;
}

bool project(const Vec3& p, float* x, float* y) { return Draw3D().project(p, x, y); }

float ui_scale() { return std::max(1.0f, host().ui_scale); }

Vec3 camera_position() {
    std::int32_t p[3] = {};
    if (g_freeCameraOn) {
        sh::devtools::free_camera_position(p);
    } else {
        gs::camera_position(p);
    }
    return {metres(p[0]), metres(p[1]), metres(p[2])};
}

void camera_angles(double* yaw_deg, double* pitch_deg) {
    std::int32_t yaw = 0, pitch = 0;
    sh::devtools::free_camera_angles(&yaw, &pitch);
    if (yaw_deg) *yaw_deg = yaw * 360.0 / 4096.0;
    if (pitch_deg) *pitch_deg = pitch * 360.0 / 4096.0;
}

void place_camera(const Vec3& position, double yaw_deg, double pitch_deg) {
    const std::int32_t p[3] = {q12(position.x), q12(position.y), q12(position.z)};
    const auto yaw = static_cast<std::int32_t>(std::lround(yaw_deg * 4096.0 / 360.0)) & 4095;
    if (!g_freeCameraOn) return;
    sh::devtools::free_camera_place(p, yaw);
    sh::devtools::free_camera_aim(yaw_deg * 4096.0 / 360.0, pitch_deg * 4096.0 / 360.0);
}

// --- Draw3D ---

// --- the depth picture: what hides the lines ---

namespace {

// A coarse picture of how far the world's surfaces are, drawn by a tool from triangles it gives; lines and dots of
// Draw3D are then left out (or drawn faint) where a surface stands before them.
struct DepthPicture {
    int w = 0, h = 0;
    float x0 = 0, y0 = 0, cell = 4.0f;  // overlay pixels of its corner and of one of its cells
    std::vector<float> far;             // view depth by cell; a large number where nothing is
    bool filled = false;
    int mode = 0;  // 0 everything is drawn, 1 hidden parts are left out, 2 hidden parts are drawn faint
};
DepthPicture s_depth;

// true: a surface stands before the point (view space).
bool depth_hides(const double v[3]) {
    if (!s_depth.filled) return false;
    float x, y;
    view_to_screen(v, &x, &y);
    const int cx = static_cast<int>((x - s_depth.x0) / s_depth.cell);
    const int cy = static_cast<int>((y - s_depth.y0) / s_depth.cell);
    if (cx < 0 || cy < 0 || cx >= s_depth.w || cy >= s_depth.h) return false;
    // The nearest of the cell and its neighbours would eat lines lying on a surface: the farthest is asked, so a
    // line is hidden only where the surface covers its whole surroundings.
    float surface = 0.0f;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            const int nx = std::clamp(cx + dx, 0, s_depth.w - 1), ny = std::clamp(cy + dy, 0, s_depth.h - 1);
            surface = std::max(surface, s_depth.far[static_cast<std::size_t>(ny * s_depth.w + nx)]);
        }
    return v[2] > surface * 1.01 + 0.04 * kGeomPerMetre;
}

// A line cut to the screen (and a margin) before it is handed over: one clipped at the eye's plane ends very far
// off the screen, where the drawer's arithmetic no longer holds a width.
void add_line(ImDrawList* list, ImVec2 a, ImVec2 b, ImU32 color, float thick) {
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    const float lo_x = -64.0f, lo_y = -64.0f, hi_x = size.x + 64.0f, hi_y = size.y + 64.0f;
    float t0 = 0.0f, t1 = 1.0f;
    const float dx = b.x - a.x, dy = b.y - a.y;
    const auto cut = [&t0, &t1](float p, float q) {
        if (p == 0.0f) return q >= 0.0f;
        const float r = q / p;
        if (p < 0.0f) {
            if (r > t1) return false;
            t0 = std::max(t0, r);
        } else {
            if (r < t0) return false;
            t1 = std::min(t1, r);
        }
        return true;
    };
    if (!cut(-dx, a.x - lo_x) || !cut(dx, hi_x - a.x) || !cut(-dy, a.y - lo_y) || !cut(dy, hi_y - a.y)) return;
    list->AddLine(ImVec2(a.x + dx * t0, a.y + dy * t0), ImVec2(a.x + dx * t1, a.y + dy * t1), color, thick);
}

Color fainter(Color c) {
    c.a *= 0.22f;
    return c;
}

}  // namespace

void depth_clear() {
    if (!s_view.valid) {
        s_depth.filled = false;
        return;
    }
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    s_depth.cell = 2.0f;
    s_depth.x0 = 0.0f;
    s_depth.y0 = 0.0f;
    s_depth.w = std::max(1, static_cast<int>(size.x / s_depth.cell) + 1);
    s_depth.h = std::max(1, static_cast<int>(size.y / s_depth.cell) + 1);
    s_depth.far.assign(static_cast<std::size_t>(s_depth.w * s_depth.h), 1e30f);
    s_depth.filled = true;
}

void depth_forget() { s_depth.filled = false; }

void depth_add(const double* points, std::size_t point_count, const int* triangles, std::size_t triangle_count) {
    if (!s_depth.filled || !s_view.valid) return;
    struct Seen {
        float x, y, z;
        bool ok;
    };
    std::vector<Seen> seen(point_count);
    for (std::size_t i = 0; i < point_count; ++i) {
        double v[3];
        to_view({points[i * 3], points[i * 3 + 1], points[i * 3 + 2]}, v);
        seen[i].ok = v[2] >= kNearView;
        if (!seen[i].ok) continue;
        float x, y;
        view_to_screen(v, &x, &y);
        seen[i] = {(x - s_depth.x0) / s_depth.cell, (y - s_depth.y0) / s_depth.cell, static_cast<float>(v[2]), true};
    }
    const float w = static_cast<float>(s_depth.w), h = static_cast<float>(s_depth.h);
    for (std::size_t t = 0; t < triangle_count; ++t) {
        const int ia = triangles[t * 3], ib = triangles[t * 3 + 1], ic = triangles[t * 3 + 2];
        if (ia < 0 || ib < 0 || ic < 0 || static_cast<std::size_t>(ia) >= point_count ||
            static_cast<std::size_t>(ib) >= point_count || static_cast<std::size_t>(ic) >= point_count)
            continue;
        const Seen &a = seen[static_cast<std::size_t>(ia)], &b = seen[static_cast<std::size_t>(ib)],
                   &c = seen[static_cast<std::size_t>(ic)];
        // A triangle that passes the eye is left out: the picture is a little open at the viewer's feet.
        if (!a.ok || !b.ok || !c.ok) continue;
        const float lo_x = std::min({a.x, b.x, c.x}), hi_x = std::max({a.x, b.x, c.x});
        const float lo_y = std::min({a.y, b.y, c.y}), hi_y = std::max({a.y, b.y, c.y});
        if (hi_x < 0.0f || hi_y < 0.0f || lo_x >= w || lo_y >= h) continue;
        const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::abs(area) < 1e-6f) continue;
        const int x_from = std::max(0, static_cast<int>(std::floor(lo_x)));
        const int x_to = std::min(s_depth.w - 1, static_cast<int>(hi_x));
        const int y_from = std::max(0, static_cast<int>(std::floor(lo_y)));
        const int y_to = std::min(s_depth.h - 1, static_cast<int>(hi_y));
        for (int y = y_from; y <= y_to; ++y)
            for (int x = x_from; x <= x_to; ++x) {
                const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                const float wa = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area;
                const float wb = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area;
                const float wc = 1.0f - wa - wb;
                if (wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
                const float z = wa * a.z + wb * b.z + wc * c.z;
                float& at = s_depth.far[static_cast<std::size_t>(y * s_depth.w + x)];
                if (z < at) at = z;
            }
    }
}

bool depth_cells(const double* points, std::size_t point_count, const int* triangles, std::size_t triangle_count,
                 DepthCells* out) {
    if (!s_depth.filled || !s_view.valid || out == nullptr) return false;
    out->w = s_depth.w;
    out->h = s_depth.h;
    out->rect[0] = s_depth.x0;
    out->rect[1] = s_depth.y0;
    out->rect[2] = s_depth.x0 + static_cast<float>(s_depth.w) * s_depth.cell;
    out->rect[3] = s_depth.y0 + static_cast<float>(s_depth.h) * s_depth.cell;
    out->seen.assign(static_cast<std::size_t>(s_depth.w * s_depth.h), 0);
    struct View {
        double v[3];
    };
    struct Seen {
        float x, y, z;
    };
    std::vector<View> view(point_count);
    for (std::size_t i = 0; i < point_count; ++i)
        to_view({points[i * 3], points[i * 3 + 1], points[i * 3 + 2]}, view[i].v);
    const auto seen_of = [](const double* v) {
        float x, y;
        view_to_screen(v, &x, &y);
        return Seen{(x - s_depth.x0) / s_depth.cell, (y - s_depth.y0) / s_depth.cell, static_cast<float>(v[2])};
    };
    const float w = static_cast<float>(s_depth.w), h = static_cast<float>(s_depth.h);
    const auto fill = [&](const Seen& a, const Seen& b, const Seen& c) {
        const float lo_x = std::min({a.x, b.x, c.x}), hi_x = std::max({a.x, b.x, c.x});
        const float lo_y = std::min({a.y, b.y, c.y}), hi_y = std::max({a.y, b.y, c.y});
        if (hi_x < 0.0f || hi_y < 0.0f || lo_x >= w || lo_y >= h) return;
        const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::abs(area) < 1e-6f) return;
        const int x_from = std::max(0, static_cast<int>(std::floor(lo_x)));
        const int x_to = std::min(s_depth.w - 1, static_cast<int>(hi_x));
        const int y_from = std::max(0, static_cast<int>(std::floor(lo_y)));
        const int y_to = std::min(s_depth.h - 1, static_cast<int>(hi_y));
        for (int y = y_from; y <= y_to; ++y)
            for (int x = x_from; x <= x_to; ++x) {
                // The same middles and the same sums as depth_add: a triangle that is in the picture itself meets
                // its own depth there, and the small allowance keeps it from hiding itself.
                const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                const float wa = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area;
                const float wb = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area;
                const float wc = 1.0f - wa - wb;
                if (wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
                const float z = wa * a.z + wb * b.z + wc * c.z;
                const std::size_t at = static_cast<std::size_t>(y * s_depth.w + x);
                if (z <= s_depth.far[at] + 0.02f + 0.004f * z) out->seen[at] = 255;
            }
    };
    for (std::size_t t = 0; t < triangle_count; ++t) {
        const int index[3] = {triangles[t * 3], triangles[t * 3 + 1], triangles[t * 3 + 2]};
        if (index[0] < 0 || index[1] < 0 || index[2] < 0 || static_cast<std::size_t>(index[0]) >= point_count ||
            static_cast<std::size_t>(index[1]) >= point_count || static_cast<std::size_t>(index[2]) >= point_count)
            continue;
        // Cut at the near plane: a floor that passes under the eye keeps the part before it.
        View cut[4];
        int count = 0;
        for (int i = 0; i < 3; ++i) {
            const View& from = view[static_cast<std::size_t>(index[i])];
            const View& to = view[static_cast<std::size_t>(index[(i + 1) % 3])];
            const bool from_in = from.v[2] >= kNearView, to_in = to.v[2] >= kNearView;
            if (from_in) cut[count++] = from;
            if (from_in != to_in) {
                const double k = (kNearView - from.v[2]) / (to.v[2] - from.v[2]);
                View& made = cut[count++];
                for (int a = 0; a < 3; ++a) made.v[a] = from.v[a] + (to.v[a] - from.v[a]) * k;
            }
        }
        if (count < 3) continue;
        const Seen first = seen_of(cut[0].v);
        for (int i = 1; i + 1 < count; ++i) fill(first, seen_of(cut[i].v), seen_of(cut[i + 1].v));
    }
    return true;
}

void set_depth_mode(int mode) { s_depth.mode = mode; }

bool point_hidden(const Vec3& p) {
    if (!s_view.valid || !s_depth.filled) return false;
    double v[3];
    to_view(p, v);
    return v[2] >= kNearView && depth_hides(v);
}

void Draw3D::line(const Vec3& a, const Vec3& b, const Color& color, float width) {
    if (!s_view.valid) return;
    double va[3], vb[3];
    to_view(a, va);
    to_view(b, vb);
    if (va[2] < kNearView && vb[2] < kNearView) return;
    // Clipped at the near plane: the far part of a line that passes the eye stays.
    auto clip = [](double* p, const double* q) {
        const double t = (kNearView - p[2]) / (q[2] - p[2]);
        for (int i = 0; i < 3; ++i) p[i] += (q[i] - p[i]) * t;
    };
    if (va[2] < kNearView) clip(va, vb);
    if (vb[2] < kNearView) clip(vb, va);
    float x0, y0, x1, y1;
    view_to_screen(va, &x0, &y0);
    view_to_screen(vb, &x1, &y1);
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    const float thick = width * std::max(1.0f, host().ui_scale);
    if (s_depth.mode == 0 || !s_depth.filled) {
        add_line(list, ImVec2(x0, y0), ImVec2(x1, y1), im_color(color), thick);
        return;
    }
    // In pieces of a few cells, each drawn or not by what stands before its middle; pieces alike are one line.
    const float span = std::hypot(x1 - x0, y1 - y0);
    const int pieces = std::clamp(static_cast<int>(span / (s_depth.cell * 1.5f)), 1, 400);
    const ImU32 shown = im_color(color), faint = im_color(fainter(color));
    ImVec2 from(x0, y0), run_from(x0, y0);
    int run_state = -1;
    for (int i = 0; i < pieces; ++i) {
        const double t0 = static_cast<double>(i) / pieces, t1 = static_cast<double>(i + 1) / pieces;
        const double tm = (t0 + t1) * 0.5;
        double mid[3], end[3];
        for (int k = 0; k < 3; ++k) {
            mid[k] = va[k] + (vb[k] - va[k]) * tm;
            end[k] = va[k] + (vb[k] - va[k]) * t1;
        }
        float ex, ey;
        view_to_screen(end, &ex, &ey);
        const int state = depth_hides(mid) ? 1 : 0;
        if (state != run_state && run_state >= 0) {
            if (run_state == 0 || s_depth.mode == 2)
                add_line(list, run_from, from, run_state == 0 ? shown : faint, thick);
            run_from = from;
        }
        run_state = state;
        from = ImVec2(ex, ey);
    }
    if (run_state == 0 || s_depth.mode == 2) add_line(list, run_from, from, run_state == 0 ? shown : faint, thick);
}

void Draw3D::box(const Vec3& lo, const Vec3& hi, const Color& color, float width) {
    const Vec3 c[8] = {{lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, lo.y, hi.z}, {lo.x, lo.y, hi.z},
                       {lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}};
    for (int i = 0; i < 4; ++i) {
        line(c[i], c[(i + 1) % 4], color, width);
        line(c[4 + i], c[4 + (i + 1) % 4], color, width);
        line(c[i], c[4 + i], color, width);
    }
}

void Draw3D::circle_xz(const Vec3& centre, double radius, const Color& color, int segments, float width) {
    segments = std::max(segments, 3);
    for (int i = 0; i < segments; ++i) {
        const double a0 = 2.0 * std::numbers::pi * i / segments, a1 = 2.0 * std::numbers::pi * (i + 1) / segments;
        line({centre.x + radius * std::cos(a0), centre.y, centre.z + radius * std::sin(a0)},
             {centre.x + radius * std::cos(a1), centre.y, centre.z + radius * std::sin(a1)}, color, width);
    }
}

void Draw3D::ring(const Vec3& centre, const Vec3& u, const Vec3& v, double radius, const Color& color, int segments,
                  float width) {
    segments = std::max(segments, 3);
    auto at = [&](int i) {
        const double a = 2.0 * std::numbers::pi * i / segments, c = radius * std::cos(a), s = radius * std::sin(a);
        return Vec3{centre.x + u.x * c + v.x * s, centre.y + u.y * c + v.y * s, centre.z + u.z * c + v.z * s};
    };
    for (int i = 0; i < segments; ++i) line(at(i), at(i + 1), color, width);
}

void Draw3D::knob(const Vec3& p, float pixels, const Color& color) {
    float x, y;
    if (!project(p, &x, &y)) return;
    const bool hidden = s_depth.mode != 0 && point_hidden(p);
    if (hidden && s_depth.mode == 1) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const float r = pixels * std::max(1.0f, host().ui_scale);
    if (hidden) {
        dl->AddCircleFilled(ImVec2(x, y), r, im_color(fainter(color)), 16);
        return;
    }
    dl->AddCircleFilled(ImVec2(x, y), r, im_color(color), 16);
    dl->AddCircle(ImVec2(x, y), r, IM_COL32(0, 0, 0, 220), 16, 1.5f);
}

void Draw3D::cross(const Vec3& p, double size, const Color& color, float width) {
    line({p.x - size, p.y, p.z}, {p.x + size, p.y, p.z}, color, width);
    line({p.x, p.y - size, p.z}, {p.x, p.y + size, p.z}, color, width);
    line({p.x, p.y, p.z - size}, {p.x, p.y, p.z + size}, color, width);
}

namespace {

// The labels asked this frame, placed together at its end.
struct QueuedLabel {
    float x = 0, y = 0;
    double depth = 0;
    std::string text;
    Color color;
    bool chosen = false;
};
std::vector<QueuedLabel> s_labels;

// Under this many pixels across a thing is an outline without its name; a remark needs it this large.
constexpr float kLabelPixels = 80.0f, kNotePixels = 300.0f;

void place_labels() {
    std::stable_sort(s_labels.begin(), s_labels.end(), [](const QueuedLabel& a, const QueuedLabel& b) {
        return a.chosen != b.chosen ? a.chosen : a.depth < b.depth;
    });
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    std::vector<ImVec4> placed;
    for (const QueuedLabel& l : s_labels) {
        const ImVec2 size = ImGui::CalcTextSize(l.text.c_str());
        const ImVec4 box(l.x - 2, l.y - 2, l.x + size.x + 2, l.y + size.y + 2);
        const auto meets = [&box](const ImVec4& o) { return box.x < o.z && o.x < box.z && box.y < o.w && o.y < box.w; };
        if (std::any_of(placed.begin(), placed.end(), meets)) continue;
        placed.push_back(box);
        dl->AddRectFilled(ImVec2(box.x, box.y), ImVec2(box.z, box.w), IM_COL32(0, 0, 0, 150), 2.0f);
        dl->AddText(ImVec2(l.x, l.y), im_color(l.color), l.text.c_str());
    }
    s_labels.clear();
}

}  // namespace

LabelSettings& label_settings() {
    static LabelSettings settings;
    return settings;
}

void Draw3D::label(const Vec3& p, const std::string& text, const Color& color, const LabelRule& rule) {
    const LabelSettings& set = label_settings();
    if (set.mode == 2 || (set.mode == 1 && !rule.chosen) || !s_view.valid) return;
    double v[3];
    to_view(p, v);
    if (v[2] < kNearView) return;
    float x, y;
    view_to_screen(v, &x, &y);
    // Outside the picture nothing is named: the text would hang over the panels with nothing under it.
    if (x < s_view.picture.x || y < s_view.picture.y || x > s_view.picture.x + s_view.picture.w ||
        y > s_view.picture.y + s_view.picture.h)
        return;
    // Beyond the distance of Layers nothing is named, the selected thing included (the panels name it), and
    // neither is a thing that is smaller in the picture than its own name.
    if (v[2] / kGeomPerMetre > set.range) return;
    const float across = rule.size > 0.0 ? pixels(p, rule.size) : 0.0f;
    if (rule.size > 0.0 && across < ImGui::CalcTextSize(text.c_str()).x) return;
    if (!rule.chosen) {
        if (rule.note && across < kNotePixels) return;
        if (rule.size > 0.0 && across < kLabelPixels) return;
    }
    if (s_depth.mode == 1 && point_hidden(p)) return;
    s_labels.push_back({x, y, v[2], text, color, rule.chosen});
}

float Draw3D::pixels(const Vec3& p, double metres) const {
    if (!s_view.valid) return 0.0f;
    double v[3];
    to_view(p, v);
    if (v[2] < kNearView) return 0.0f;
    double w[3] = {v[0] + metres * kGeomPerMetre, v[1], v[2]};
    float x0, y0, x1, y1;
    view_to_screen(v, &x0, &y0);
    view_to_screen(w, &x1, &y1);
    return std::abs(x1 - x0);
}

bool Draw3D::project(const Vec3& p, float* x, float* y) const {
    if (!s_view.valid) return false;
    double v[3];
    to_view(p, v);
    if (v[2] < kNearView) return false;
    view_to_screen(v, x, y);
    return true;
}

// --- per frame ---

namespace {

void run_pick(int button, ImVec2 mouse) {
    Host& h = host();
    Pick p;
    p.button = button;
    if (!screen_ray(mouse.x, mouse.y, &p.ray_origin, &p.ray_dir)) return;
    const scene::SurfaceVec from = {p.ray_origin.x * kGeomPerMetre, p.ray_origin.y * kGeomPerMetre,
                                    p.ray_origin.z * kGeomPerMetre};
    const scene::SurfaceVec to = {from[0] + p.ray_dir.x * kPickReach, from[1] + p.ray_dir.y * kPickReach,
                                  from[2] + p.ray_dir.z * kPickReach};
    if (const auto hit = scene::solid_surface_on_segment(from, to, 0.0)) {
        p.hit = true;
        p.point = {hit->point[0] / kGeomPerMetre, hit->point[1] / kGeomPerMetre, hit->point[2] / kGeomPerMetre};
        p.normal = {hit->normal[0], hit->normal[1], hit->normal[2]};
    }
    if (button == 0) h.pick = p;
    for (const HandlerEntry& e : h.handlers)
        if (e.fn && e.fn(p)) break;
}

void apply_ui_scale(float scale) {
    Host& h = host();
    h.ui_scale = std::clamp(scale, 0.5f, 3.0f);
    style::apply(h.ui_scale);
    h.ui_scale_edit = h.ui_scale;
}

void save_ui_scale() {
    char value[32];
    std::snprintf(value, sizeof(value), "%.2f", host().ui_scale);
    const char* key = "editor_ui_scale";
    const char* values[] = {value};
    sh::config::save_values(&key, values, 1);
    sh::mods::extra_config().store(key, value);
}

// The maps in the table's order, from `current` by `step`, skipping empty slots.
int neighbour_map(int current, int step) {
    const int count = gs::map_count();
    for (int i = 1; i <= count; ++i) {
        const int at = ((current + step * i) % count + count) % count;
        if (gs::map_name(at) != nullptr) return at;
    }
    return current;
}

// The map list by area (the name up to its first '_'), one submenu each, the current map ticked.
void draw_maps_items() {
    const int here = gs::current_map();
    std::string group;
    bool open = false;
    for (int i = 0; i < gs::map_count(); ++i) {
        const char* n = gs::map_name(i);
        if (n == nullptr) continue;
        const std::string name = n;
        const std::string g = name.substr(0, name.find('_'));
        if (g != group) {
            if (open) ImGui::EndMenu();
            group = g;
            const int here_in = here >= 0 && gs::map_name(here) != nullptr &&
                                std::string(gs::map_name(here)).rfind(g + "_", 0) == 0;
            open = ImGui::BeginMenu((g + (here_in ? "  \xE2\x97\x8F" : "") + "###" + g).c_str());
        }
        if (!open) continue;
        const char* d = gs::map_description(i);
        if (ImGui::MenuItem(n, d, i == here)) warp_to_map(name);
    }
    if (open) ImGui::EndMenu();
}

// The story the maps are shown and warped to in: only with a mod that declares one.
void draw_story_menu() {
    if (!story_filter_shown()) return;
    const bool view_only = s_view_story != played_story();
    const std::string label =
        story_text("ui.editor.story", story_label(s_view_story)) + (view_only ? " *" : "") + "###story";
    if (!ImGui::BeginMenu(label.c_str())) return;
    if (ImGui::MenuItem(story_label({}).c_str(), nullptr, s_view_story.empty())) set_view_story("main");
    for (const sh::mods::Story& story : sh::mods::active_stories()) {
        const std::string name = story_label(story.decl.id) + "##" + story.decl.id;
        if (ImGui::MenuItem(name.c_str(), story.decl.id.c_str(), s_view_story == story.decl.id)) {
            set_view_story(story.decl.id);
        }
    }
    ImGui::Separator();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
    ImGui::TextDisabled("%s", story_text("ui.editor.story_note", {}).c_str());
    if (view_only) {
        ImGui::TextUnformatted(story_text("ui.editor.story_view_only", story_label(played_story())).c_str());
    }
    ImGui::PopTextWrapPos();
    if (view_only) {
        const int here = gs::current_map();
        const char* name = here >= 0 ? gs::map_name(here) : nullptr;
        if (name != nullptr && ImGui::MenuItem(story_text("ui.editor.story_restart", {}).c_str())) warp_to_map(name);
    }
    ImGui::EndMenu();
}

// --- layout presets ---

// Named layouts of the user's own (editor_layouts.json beside the executable, never in gamedata or a mod): each is
// ImGui's settings text with which panels are open. "Default" is the layout the tools ask for, built afresh.
constexpr const char* kDefaultLayout = "Default";

struct LayoutPreset {
    std::string name;
    std::string ini;
    std::vector<std::pair<std::string, bool>> panels;
};

// The arrangement of the bars and docks a kept layout was made for: one of an older number is put aside once.
constexpr int kLayoutVersion = 2;
constexpr const char* kOldLayout = "Before the new look";

struct Layouts {
    bool read = false;
    int version = 0;
    std::vector<LayoutPreset> presets;
    std::string current = kDefaultLayout;
    std::optional<LayoutPreset> pending;  // applied before a frame begins (ImGui reads settings outside one)
    bool pending_default = false;
    // The menu's dialogs: opened from the menu bar, drawn outside it.
    enum class Ask { None, SaveAs, Rename, Delete } ask = Ask::None;
    std::string target;
    char name[64] = {};
    bool focus = false;
};
Layouts s_layouts;

std::string layouts_path() { return std::string(PcPaths_ExeDir()) + "/editor_layouts.json"; }

void read_layouts() {
    Layouts& l = s_layouts;
    if (l.read) return;
    l.read = true;
    std::ifstream in(layouts_path(), std::ios::binary);
    if (!in) return;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Result<json::Value> root = json::parse(text);
    if (!root || !root.value().is_object()) {
        SH_WARN("[EDITOR] %s: not read", layouts_path().c_str());
        return;
    }
    if (const json::Value* v = root.value().find("version"); v != nullptr && v->is_number())
        l.version = static_cast<int>(v->number());
    if (const json::Value* c = root.value().find("current"); c != nullptr && c->is_string()) l.current = c->string();
    if (const json::Value* list = root.value().find("presets"); list != nullptr && list->is_array()) {
        for (const json::Value& v : list->array()) {
            const json::Value* name = v.find("name");
            const json::Value* ini = v.find("ini");
            if (name == nullptr || !name->is_string() || ini == nullptr || !ini->is_string()) continue;
            if (name->string().empty() || name->string() == kDefaultLayout) continue;
            LayoutPreset p{name->string(), ini->string(), {}};
            if (const json::Value* open = v.find("panels"); open != nullptr && open->is_object())
                for (const auto& [id, on] : open->members())
                    if (on.is_bool()) p.panels.emplace_back(id, on.boolean());
            l.presets.push_back(std::move(p));
        }
    }
}

void write_layouts() {
    const Layouts& l = s_layouts;
    json::Value root = json::Value::empty_object();
    root.set("description", json::Value::from_string("The map editor's named layouts of panels (Layout menu)."));
    root.set("version", json::Value::from_integer(kLayoutVersion));
    root.set("current", json::Value::from_string(l.current));
    json::Value list = json::Value::empty_array();
    for (const LayoutPreset& p : l.presets) {
        json::Value v = json::Value::empty_object();
        v.set("name", json::Value::from_string(p.name));
        json::Value open = json::Value::empty_object();
        for (const auto& [id, on] : p.panels) open.set(id, json::Value::from_bool(on));
        v.set("panels", std::move(open));
        v.set("ini", json::Value::from_string(p.ini));
        list.array_mut().push_back(std::move(v));
    }
    root.set("presets", std::move(list));
    std::ofstream out(layouts_path(), std::ios::binary | std::ios::trunc);
    out << json::write(root, true) << '\n';
    if (!out) SH_WARN("[EDITOR] %s: not written", layouts_path().c_str());
}

LayoutPreset* find_layout(const std::string& name) {
    for (LayoutPreset& p : s_layouts.presets)
        if (p.name == name) return &p;
    return nullptr;
}

LayoutPreset current_layout(const std::string& name) {
    LayoutPreset p{name, ImGui::SaveIniSettingsToMemory(), {}};
    for (const PanelEntry& e : host().panels) p.panels.emplace_back(e.panel.id, e.open);
    return p;
}

// Saves (or overwrites) a preset with the layout on the screen; false for a name that cannot be one.
bool save_layout(const std::string& name) {
    read_layouts();
    if (name.empty() || name == kDefaultLayout) return false;
    LayoutPreset p = current_layout(name);
    if (LayoutPreset* old = find_layout(name)) {
        *old = std::move(p);
    } else {
        s_layouts.presets.push_back(std::move(p));
    }
    s_layouts.current = name;
    write_layouts();
    return true;
}

// At the start, before ImGui reads its settings file: `found` says there is one. False: the default is to be built.
bool keep_old_layout(bool found) {
    read_layouts();
    Layouts& l = s_layouts;
    if (l.version >= kLayoutVersion) return found;
    if (found) {
        std::ifstream in(host().layout_path, std::ios::binary);
        LayoutPreset p{kOldLayout, {(std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()}, {}};
        if (!p.ini.empty() && find_layout(kOldLayout) == nullptr) {
            // Which panels were open then stands in the map editor's own settings.
            std::ifstream kept(std::string(PcPaths_ExeDir()) + "/map_editor.json", std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(kept)), std::istreambuf_iterator<char>());
            if (const Result<json::Value> root = json::parse(text); root && root.value().is_object()) {
                const json::Value* ui = root.value().find("interface");
                const json::Value* open = ui != nullptr && ui->is_object() ? ui->find("panels") : nullptr;
                if (open != nullptr && open->is_object())
                    for (const auto& [id, on] : open->members())
                        if (on.is_bool()) p.panels.emplace_back(id, on.boolean());
            }
            l.presets.push_back(std::move(p));
            SH_LOG("[EDITOR] the panels stand in the new default layout; the old one is Layout > %s", kOldLayout);
        }
    }
    l.version = kLayoutVersion;
    l.current = kDefaultLayout;
    write_layouts();
    return false;
}

bool use_layout(const std::string& name) {
    read_layouts();
    Layouts& l = s_layouts;
    if (name == kDefaultLayout) {
        l.pending_default = true;
    } else if (const LayoutPreset* p = find_layout(name)) {
        l.pending = *p;
    } else {
        return false;
    }
    l.current = name;
    write_layouts();
    return true;
}

bool rename_layout(const std::string& from, const std::string& to) {
    read_layouts();
    LayoutPreset* p = find_layout(from);
    if (p == nullptr || to.empty() || to == kDefaultLayout || find_layout(to) != nullptr) return false;
    p->name = to;
    if (s_layouts.current == from) s_layouts.current = to;
    write_layouts();
    return true;
}

bool delete_layout(const std::string& name) {
    read_layouts();
    auto& list = s_layouts.presets;
    const auto at = std::find_if(list.begin(), list.end(), [&](const LayoutPreset& p) { return p.name == name; });
    if (at == list.end()) return false;
    list.erase(at);
    if (s_layouts.current == name) s_layouts.current = kDefaultLayout;
    write_layouts();
    return true;
}

// Between frames: the settings text and the panels of the chosen layout, or the tools' default built afresh.
void apply_pending_layout() {
    Host& h = host();
    Layouts& l = s_layouts;
    if (l.pending_default) {
        l.pending_default = false;
        for (PanelEntry& e : h.panels) {
            if (!e.panel.draw) {
                e.open = e.panel.open;
                continue;
            }
            e.open = std::find(h.plan.open.begin(), h.plan.open.end(), e.panel.id) != h.plan.open.end();
        }
        h.dock_build = true;
        h.front_tabs.clear();
    }
    if (!l.pending) return;
    const LayoutPreset p = std::move(*l.pending);
    l.pending.reset();
    ImGui::LoadIniSettingsFromMemory(p.ini.c_str(), p.ini.size());
    h.read_front_tabs = true;
    for (PanelEntry& e : h.panels) {
        e.settle = 0;
        for (const auto& [id, on] : p.panels)
            if (id == e.panel.id) e.open = on;
    }
}

// The panels by the tool they belong to: the first tool's own in the menu itself, the rest a step deeper.
void draw_panel_items() {
    Host& h = host();
    if (ImGui::MenuItem("Left panels", nullptr, side_open(true))) toggle_side(true);
    if (ImGui::MenuItem("Right panels", nullptr, side_open(false))) toggle_side(false);
    const auto items = [&h](const std::string& menu) {
        for (PanelEntry& e : h.panels) {
            if (e.panel.menu != menu) continue;
            const bool was = e.open;
            ImGui::MenuItem(e.panel.title.c_str(), nullptr, &e.open);
            if (!was && e.open) e.front_frames = 2;
        }
    };
    constexpr const char* kOwn = "Map editor";
    ImGui::SeparatorText(kOwn);
    items(kOwn);
    if (!ImGui::BeginMenu("Other tools")) return;
    std::vector<std::string> menus;
    for (const PanelEntry& e : h.panels)
        if (e.panel.menu != kOwn && std::find(menus.begin(), menus.end(), e.panel.menu) == menus.end())
            menus.push_back(e.panel.menu);
    for (const std::string& m : menus) {
        ImGui::SeparatorText(m.empty() ? "Other" : m.c_str());
        items(m);
    }
    ImGui::EndMenu();
}

void draw_layout_menu() {
    read_layouts();
    Layouts& l = s_layouts;
    if (!ImGui::BeginMenu("Layout")) return;
    draw_panel_items();
    ImGui::SeparatorText("Layouts");
    if (ImGui::MenuItem("Reset layout")) (void)use_layout(kDefaultLayout);
    style::item_tip("The panels where the editor puts them first (the Default layout).");
    if (ImGui::MenuItem(kDefaultLayout, nullptr, l.current == kDefaultLayout)) (void)use_layout(kDefaultLayout);
    std::string chosen;
    for (const LayoutPreset& p : l.presets)
        if (ImGui::MenuItem(p.name.c_str(), nullptr, l.current == p.name)) chosen = p.name;
    if (!chosen.empty()) (void)use_layout(chosen);
    ImGui::Separator();
    if (ImGui::MenuItem("Save current layout as...")) {
        l.ask = Layouts::Ask::SaveAs;
        l.name[0] = '\0';
        l.focus = true;
    }
    const auto own = [&](const char* menu, Layouts::Ask ask) {
        if (!ImGui::BeginMenu(menu, !l.presets.empty())) return;
        for (const LayoutPreset& p : l.presets) {
            if (!ImGui::MenuItem(p.name.c_str())) continue;
            if (ask == Layouts::Ask::None) {
                (void)save_layout(p.name);
                continue;
            }
            l.ask = ask;
            l.target = p.name;
            std::snprintf(l.name, sizeof(l.name), "%s", p.name.c_str());
            l.focus = true;
        }
        ImGui::EndMenu();
    };
    own("Overwrite with current", Layouts::Ask::None);
    own("Rename", Layouts::Ask::Rename);
    own("Delete", Layouts::Ask::Delete);
    ImGui::EndMenu();
}

// The dialogs of the Layout menu: a name to save or rename by, a delete to confirm.
void draw_layout_dialogs() {
    Layouts& l = s_layouts;
    if (l.ask == Layouts::Ask::None) return;
    const char* title = l.ask == Layouts::Ask::SaveAs   ? "Save layout as###sh.layout.ask"
                        : l.ask == Layouts::Ask::Rename ? "Rename layout###sh.layout.ask"
                                                        : "Delete layout###sh.layout.ask";
    if (!ImGui::IsPopupOpen("###sh.layout.ask")) ImGui::OpenPopup("###sh.layout.ask");
    style::centre_next_dialog();
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    bool done = false;
    if (l.ask == Layouts::Ask::Delete) {
        ImGui::Text("Delete the layout \"%s\"?", l.target.c_str());
        ImGui::Spacing();
        if (style::button("Delete", {.weight = style::Weight::Danger, .icon = Icon::Delete}))
            done = delete_layout(l.target) || true;
    } else {
        if (l.focus) ImGui::SetKeyboardFocusHere(), l.focus = false;
        ImGui::TextDisabled("Name");
        ImGui::SetNextItemWidth(style::px(280));
        const bool enter = ImGui::InputText("##name", l.name, sizeof(l.name), ImGuiInputTextFlags_EnterReturnsTrue);
        const std::string name = l.name;
        const bool taken = find_layout(name) != nullptr && !(l.ask == Layouts::Ask::Rename && name == l.target);
        const bool usable = !name.empty() && name != kDefaultLayout;
        if (!usable) ImGui::TextDisabled("Any name but \"%s\"", kDefaultLayout);
        if (usable && taken)
            style::warning("%s", l.ask == Layouts::Ask::SaveAs ? "The layout of this name is overwritten"
                                                               : "A layout of this name exists");
        ImGui::Spacing();
        ImGui::BeginDisabled(!usable || (taken && l.ask == Layouts::Ask::Rename));
        if (style::button(l.ask == Layouts::Ask::SaveAs ? "Save" : "Rename", {.weight = style::Weight::Primary}) ||
            (enter && usable)) {
            done = l.ask == Layouts::Ask::SaveAs ? save_layout(name)
                                                 : (name == l.target || rename_layout(l.target, name));
        }
        ImGui::EndDisabled();
    }
    ImGui::SameLine();
    if (style::button("Cancel", {.key = "Esc"}) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) done = true;
    if (done) {
        l.ask = Layouts::Ask::None;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// The current map and room with their neighbours one click away; the names open the lists.
void draw_place_controls() {
    const int here = gs::current_map();
    const char* here_name = here >= 0 ? gs::map_name(here) : nullptr;
    const auto warp = [here](int by) {
        if (const char* name = gs::map_name(neighbour_map(here, by)); name != nullptr) warp_to_map(name);
    };
    // The map editor steps its rooms by these keys.
    const EditorBars& bars = host().bars;
    const bool keys = !(bars.takes_page_keys && bars.takes_page_keys());
    if (style::icon_button("##prev_map", Icon::Left, false, "Previous map", keys ? "PageUp" : nullptr)) warp(-1);
    if (ImGui::BeginMenu((std::string(here_name != nullptr ? here_name : "no map") + "###map").c_str())) {
        draw_maps_items();
        ImGui::EndMenu();
    } else if (here_name != nullptr) {
        style::item_tip(gs::map_description(here));
    }
    if (style::icon_button("##next_map", Icon::Right, false, "Next map", keys ? "PageDown" : nullptr)) warp(1);
    if (keys && !ImGui::GetIO().WantTextInput && !ImGui::GetIO().KeyShift && !list_has_keys()) {
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp, false)) warp(-1);
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown, false)) warp(1);
    }

    // The rooms of the map (or its map points), stepped the same way: the player is put there.
    const std::vector<RoomStop> stops = room_stops();
    if (stops.empty()) return;
    const int at = current_room_stop(stops);
    const int n = static_cast<int>(stops.size());
    auto step = [&stops, at, n](int by) { go_to_room_stop(stops[static_cast<std::size_t>(((at + by) % n + n) % n)]); };
    ImGui::Separator();
    if (style::icon_button("##prev_room", Icon::Left, false, "Previous room", "Shift+PageUp")) step(-1);
    char label[64];
    const RoomStop& here_stop = stops[static_cast<std::size_t>(std::max(at, 0))];
    if (here_stop.room != 0)
        std::snprintf(label, sizeof(label), "Room %d  (%d/%d)###room", here_stop.room, at + 1, n);
    else
        std::snprintf(label, sizeof(label), "Point %d  (%d/%d)###room", here_stop.point, at + 1, n);
    if (ImGui::BeginMenu(label)) {
        for (int i = 0; i < n; ++i) {
            const RoomStop& s = stops[static_cast<std::size_t>(i)];
            char item[96];
            if (s.room != 0)
                std::snprintf(item, sizeof(item), "Room %d   point %d   %.1f, %.1f m", s.room, s.point, s.x, s.z);
            else
                std::snprintf(item, sizeof(item), "Point %d   %.1f, %.1f m", s.point, s.x, s.z);
            if (ImGui::MenuItem(item, nullptr, i == at)) go_to_room_stop(s);
        }
        ImGui::EndMenu();
    }
    if (style::icon_button("##next_room", Icon::Right, false, "Next room", "Shift+PageDown")) step(1);
    if (!ImGui::GetIO().WantTextInput && ImGui::GetIO().KeyShift && !list_has_keys()) {
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp, false)) step(-1);
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown, false)) step(1);
    }
}

void draw_scale_menu() {
    Host& h = host();
    if (!ImGui::BeginMenu("Interface scale")) return;
    const auto set = [](float scale) {
        defer([scale] {
            apply_ui_scale(scale);
            save_ui_scale();
        });
    };
    for (const float preset : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
        char label[16];
        std::snprintf(label, sizeof(label), "%.0f%%", static_cast<double>(preset * 100.0f));
        if (ImGui::MenuItem(label, nullptr, std::abs(h.ui_scale - preset) < 0.005f)) set(preset);
    }
    // Dragged freely, applied when let go: the menu itself is resized by it.
    ImGui::SetNextItemWidth(style::px(120));
    ImGui::SliderFloat("##ui_scale", &h.ui_scale_edit, 0.5f, 3.0f, "%.2f");
    const bool changed = ImGui::IsItemDeactivatedAfterEdit();
    style::item_tip("Saved to config.cfg as editor_ui_scale.");
    if (changed) set(h.ui_scale_edit);
    ImGui::EndMenu();
}

// The right end of the bar: the mod and whether it is saved (else the camera's place), and the switches of the sides.
void draw_menu_end() {
    Host& h = host();
    const float side = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x;
    const float right = ImGui::GetWindowWidth() - 2.0f * side - style::px(4);
    const float from = ImGui::GetCursorPosX() + gap;
    bool unsaved = false;
    std::string text = h.bars.title ? h.bars.title(&unsaved) : std::string();
    const bool mod = !text.empty();
    if (!mod) {
        const Vec3 cam = camera_position();
        char where[64];
        std::snprintf(where, sizeof where, "%.2f  %.2f  %.2f m", cam.x, cam.y, cam.z);
        text = where;
    }
    const float mark = unsaved ? style::px(12) : 0.0f, room = right - gap - from - mark - style::px(12);
    if (room > style::px(30)) {
        const style::Font face(mod ? style::Face::Strong : style::Face::Mono);
        const std::string shown = style::shortened(text, room);
        const float width = ImGui::CalcTextSize(shown.c_str()).x + mark + style::px(12);
        ImGui::SetCursorPosX(right - gap - width);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const bool pressed = ImGui::InvisibleButton("##title", ImVec2(width, side)) && mod;
        ImDrawList* list = ImGui::GetWindowDrawList();
        if (mod && ImGui::IsItemHovered())
            list->AddRectFilled(at, ImVec2(at.x + width, at.y + side), style::kHover, style::px(3));
        const float middle = at.y + side * 0.5f;
        if (unsaved) list->AddCircleFilled(ImVec2(at.x + style::px(9), middle), style::px(3.5f), style::kWarning, 16);
        list->AddText(ImVec2(at.x + mark + style::px(6), middle - ImGui::GetFontSize() * 0.5f),
                      mod ? style::kText : style::kSecondary, shown.c_str());
        style::item_tip(!mod      ? "Where the camera stands. Hold the right button to look, W A S D to fly, Q down, "
                                    "E up; the wheel sets the speed."
                        : unsaved ? "The mod being edited: it has changes that are not saved (Ctrl+S)."
                                  : "The mod being edited. All of it is saved.");
        if (pressed) show_panel(h.bars.title_panel);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::SetCursorPosX(right);
    if (style::icon_button("##left_side", Icon::SideLeft, false,
                           side_open(true) ? "Close the left panels" : "Open the left panels"))
        toggle_side(true);
    if (style::icon_button("##right_side", Icon::SideRight, false,
                           side_open(false) ? "Close the right panels" : "Open the right panels"))
        toggle_side(false);
    ImGui::PopStyleVar();
}

void draw_menu_bar() {
    Host& h = host();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style::px(6), style::px(4)));
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("Editor")) {
            if (h.bars.editor_items) h.bars.editor_items();
            if (ImGui::MenuItem("Screenshot with UI")) request_shot("editor_shot.png", true);
            if (ImGui::MenuItem("Screenshot without UI")) request_shot("editor_shot.png", false);
            ImGui::Separator();
            if (ImGui::MenuItem("Leave editor", "F2")) defer([] { leave_editor(); });
            ImGui::EndMenu();
        }
        if (h.bars.menus) h.bars.menus();
        if (ImGui::BeginMenu("View")) {
            if (h.bars.view_items) h.bars.view_items();
            if (ImGui::BeginMenu("Overlays")) {
                for (OverlayEntry& e : h.overlays)
                    ImGui::MenuItem(e.overlay.label.c_str(), nullptr, &e.overlay.enabled);
                ImGui::EndMenu();
            }
            draw_scale_menu();
            ImGui::EndMenu();
        }
        draw_layout_menu();
        if (ImGui::BeginMenu("Maps")) {
            draw_story_menu();
            draw_maps_items();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Help")) {
            if (h.bars.help_items) h.bars.help_items();
            ImGui::SeparatorText("Flying");
            for (const auto& [what, key] :
                 {std::pair{"Look around", "hold the right button"}, std::pair{"Fly", "W A S D"},
                  std::pair{"Down, up", "Q, E"}, std::pair{"Speed", "wheel"}})
                ImGui::MenuItem(what, key, false, false);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        draw_place_controls();
        draw_menu_end();
        ImGui::EndMainMenuBar();
    }
    ImGui::PopStyleVar();
}

// The camera draws into the free middle: its projection centre goes to the middle of that rectangle and the picture
// is scaled so what the whole picture showed fits it.
void apply_free_area() {
    Host& h = host();
    const float* f = h.free_area;
    const bool fit = h.fit_view && tool_mode_active() && s_view.valid && f[2] > 32.0f && f[3] > 32.0f;
    if (!fit) {
        sh::devtools::set_free_camera_window(0, 0, 1.0f);
        return;
    }
    const auto& p = s_view.picture;
    const double units_x = (s_view.rect[1] - s_view.rect[0]) / p.w, units_y = (s_view.rect[3] - s_view.rect[2]) / p.h;
    const double dx = (f[0] + f[2] * 0.5 - (p.x + p.w * 0.5)) * units_x;
    const double dy = (f[1] + f[3] * 0.5 - (p.y + p.h * 0.5)) * units_y;
    // By the height, as a window of that size would: a narrower one shows less to the sides.
    const float scale = f[3] / p.h;
    sh::devtools::set_free_camera_window(static_cast<int>(std::lround(dx)), static_cast<int>(std::lround(dy)),
                                         std::clamp(scale, 0.2f, 1.0f));
}

// The dock area over the whole picture below the menu bar: its middle is empty and lets the view and the pointer
// through; panels dragged to an edge dock there, several at one edge are tabs.
void draw_dock_space() {
    Host& h = host();
    const ImGuiID dock = ImGui::GetID("sh.tools.dock");
    const ImGuiDockNodeFlags flags =
        ImGuiDockNodeFlags_PassthruCentralNode | ImGuiDockNodeFlags_NoDockingOverCentralNode;
    if (h.dock_build) {
        h.dock_build = false;
        const ImGuiViewport* view = ImGui::GetMainViewport();
        ImGui::DockBuilderRemoveNode(dock);
        ImGui::DockBuilderAddNode(dock, flags | ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dock, view->WorkSize);
        ImGuiID centre = dock;
        const auto put = [&](const std::vector<std::string>& ids, ImGuiID node) {
            for (const std::string& id : ids)
                for (const PanelEntry& e : h.panels)
                    if (e.panel.id == id) ImGui::DockBuilderDockWindow(e.panel.title.c_str(), node);
        };
        const auto side = [&](const std::vector<std::string>& ids, ImGuiDir dir, float share) -> ImGuiID {
            if (ids.empty()) return 0;
            const ImGuiID node = ImGui::DockBuilderSplitNode(centre, dir, share, nullptr, &centre);
            put(ids, node);
            return node;
        };
        const DockPlan& plan = h.plan;
        // Sizes in design pixels; a side never takes more than a third of a small window.
        const float whole = std::max(1.0f, view->WorkSize.x),
                    left_px = style::px(whole >= style::px(1500) ? plan.left_wide : plan.left_width),
                    left = std::min(left_px / whole, 0.33f);
        side(plan.left, ImGuiDir_Left, left);
        const float right_share = std::min(style::px(plan.right_width) / (whole * (1.0f - left)), 0.4f);
        if (const ImGuiID right = side(plan.right, ImGuiDir_Right, right_share);
            right != 0 && !plan.right_low.empty()) {
            ImGuiID upper = right;
            put(plan.right_low, ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.4f, nullptr, &upper));
        }
        side(plan.bottom, ImGuiDir_Down, 0.42f);
        ImGui::DockBuilderFinish(dock);
        h.dock_focus_frames = 4;
    }
    // Tabs stand closer than buttons: the names of a side's panels are then shown whole.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style::px(3), style::px(4)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(style::px(1), style::px(4)));
    ImGui::DockSpaceOverViewport(dock, ImGui::GetMainViewport(), flags);
    ImGui::PopStyleVar(2);
    if (const ImGuiDockNode* middle = ImGui::DockBuilderGetCentralNode(dock)) {
        h.free_area[0] = middle->Pos.x;
        h.free_area[1] = middle->Pos.y;
        h.free_area[2] = middle->Size.x;
        h.free_area[3] = middle->Size.y;
    }
    apply_free_area();
    if (h.dock_focus_frames > 0 && --h.dock_focus_frames == 0) {
        // The first tab of each side is the one in front.
        for (const std::vector<std::string>* ids : {&h.plan.left, &h.plan.right, &h.plan.bottom, &h.plan.right_low})
            for (PanelEntry& e : h.panels)
                if (!ids->empty() && e.panel.id == ids->front() && e.open) e.front_frames = 1;
    }
}

// A panel the kept layout has never seen (one added to the program since) opens as a tab beside the panels of its
// side instead of floating over the picture: the dock of the first of them that has one.
ImGuiID dock_of_new_panel(const PanelEntry& entry) {
    Host& h = host();
    for (const std::vector<std::string>* ids : {&h.plan.left, &h.plan.right, &h.plan.bottom, &h.plan.right_low}) {
        if (std::find(ids->begin(), ids->end(), entry.panel.id) == ids->end()) continue;
        for (const std::string& id : *ids)
            for (const PanelEntry& e : h.panels) {
                if (e.panel.id != id || &e == &entry) continue;
                const ImGuiWindow* w = ImGui::FindWindowByName(e.panel.title.c_str());
                if (w != nullptr && w->DockId != 0) return w->DockId;
                if (const ImGuiWindowSettings* kept = ImGui::FindWindowSettingsByID(ImHashStr(e.panel.title.c_str()));
                    kept != nullptr && kept->DockId != 0)
                    return kept->DockId;
            }
    }
    return 0;
}

// Sends such a panel home until it has stayed docked for a few frames: the editor's first frame is followed by
// frames without its windows, and a tab docked in that one frame alone comes back floating.
void settle_new_panel(PanelEntry& e) {
    const ImGuiWindow* window = ImGui::FindWindowByName(e.panel.title.c_str());
    if (e.settle < 0) {
        const bool kept = ImGui::FindWindowSettingsByID(ImHashStr(e.panel.title.c_str())) != nullptr;
        e.settle = window == nullptr && !kept ? 3 : 0;
    }
    if (e.settle == 0) return;
    if (window != nullptr && window->DockId != 0) {
        --e.settle;
        return;
    }
    e.settle = 3;
    if (const ImGuiID home = dock_of_new_panel(e); home != 0) ImGui::SetNextWindowDockID(home, ImGuiCond_Always);
}

// The menu of a docked panel's tab, called right after its Begin.
void draw_tab_menu(PanelEntry& e) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (!window->DockIsActive || window->DockNode == nullptr || window->DockNode->TabBar == nullptr) return;
    const bool over =
        ImGui::IsMouseHoveringRect(window->DC.DockTabItemRect.Min, window->DC.DockTabItemRect.Max, false) &&
        ImGui::GetCurrentContext()->HoveredWindow != nullptr &&
        ImGui::GetCurrentContext()->HoveredWindow->RootWindowDockTree == window->RootWindowDockTree;
    if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) e.open = false;
    ImGui::PushOverrideID(ImHashStr(e.panel.id.c_str()));
    if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##tab");
    if (ImGui::BeginPopup("##tab")) {
        ImGui::TextDisabled("%s", e.panel.title.c_str());
        if (ImGui::MenuItem("Close", "middle click")) e.open = false;
        if (ImGui::MenuItem("Float")) ImGui::DockContextQueueUndockWindow(ImGui::GetCurrentContext(), window);
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

void draw_ui() {
    Host& h = host();
    capture_view();
    ImGuiIO& io = ImGui::GetIO();

    Draw3D d3;
    for (OverlayEntry& e : h.overlays)
        if (e.overlay.enabled && e.overlay.draw) e.overlay.draw(d3);
    if (h.pick.hit && h.pick_marker) {
        d3.cross(h.pick.point, 0.25, {1.f, 0.85f, 0.1f, 1.f}, 2.0f);
    }
    place_labels();

    draw_menu_bar();
    draw_layout_dialogs();
    if (h.bars.bars) h.bars.bars();
    draw_dock_space();
    const float gap = style::px(8), top = ImGui::GetFrameHeight() + gap;
    for (PanelEntry& e : h.panels) {
        if (!e.open || !e.panel.draw) continue;
        // A panel without a dock of its own stands in the middle the first time.
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_FirstUseEver,
                                ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(std::min(style::px(e.panel.auto_size ? 360 : 640), io.DisplaySize.x - 2 * gap),
                                        e.panel.auto_size ? 0.0f : std::min(style::px(560), io.DisplaySize.y * 0.8f)),
                                 ImGuiCond_FirstUseEver);
        const ImGuiWindowFlags flags = e.panel.auto_size ? ImGuiWindowFlags_AlwaysAutoResize : 0;
        settle_new_panel(e);
        // A floating panel never grows past the screen nor sits partly off it, so its rows are not cut.
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(io.DisplaySize.x - 2 * gap, io.DisplaySize.y - top));
        // A docked panel has no cross: its tab would keep room for one and cut the name. The middle button on the tab,
        // its menu and the Layout menu close it.
        const ImGuiWindow* before = ImGui::FindWindowByName(e.panel.title.c_str());
        const bool docked = before != nullptr && before->DockNode != nullptr;
        const bool shown = ImGui::Begin(e.panel.title.c_str(), docked ? nullptr : &e.open, flags);
        if (docked) draw_tab_menu(e);
        if (!ImGui::IsWindowDocked() && !ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            const ImVec2 pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
            const ImVec2 fit(std::clamp(pos.x, 0.0f, std::max(0.0f, io.DisplaySize.x - size.x)),
                             std::clamp(pos.y, top - gap, std::max(top - gap, io.DisplaySize.y - size.y)));
            if (fit.x != pos.x || fit.y != pos.y) ImGui::SetWindowPos(fit);
        }
        if (shown) e.panel.draw();
        if (e.front_frames > 0 && --e.front_frames == 0) {
            ImGuiWindow* window = ImGui::GetCurrentWindow();
            // The focused window of a dock is the tab it shows; of two docks filled in one frame only the last has the
            // focus, so the tab is chosen as well.
            ImGui::FocusWindow(window);
            if (window->DockNode != nullptr && window->DockNode->TabBar != nullptr)
                window->DockNode->TabBar->NextSelectedTabId = window->TabId;
        }
        ImGui::End();
    }

    // A click on the world, outside every window; or one asked for by `editorpick`.
    if (!io.WantCaptureMouse) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) run_pick(0, io.MousePos);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) run_pick(2, io.MousePos);
    }
    if (h.scripted_pick) {
        h.scripted_pick = false;
        run_pick(0, ImVec2(s_view.picture.x + h.scripted_pick_at[0] * s_view.picture.w,
                           s_view.picture.y + h.scripted_pick_at[1] * s_view.picture.h));
    }
}

void scale_ui_once(const overlay::Frame& frame) {
    if (host().ui_scale > 0.0f) return;
    // The saved scale, else sized for the target: 1 at 720 lines, never below 1.
    const char* saved = config_value("editor_ui_scale");
    const float fit = std::max(1.0f, static_cast<float>(frame.target_h) / 720.0f);
    const float scale = saved != nullptr ? std::strtof(saved, nullptr) : 0.0f;
    apply_ui_scale(scale > 0.0f ? scale : fit);
}

// The editor is on its way (the start with --mapeditor, a warp it asked for): the game it loads over is not shown.
bool loading_shown() {
    return !sh::devtools::tool_mode().active && (sh::devtools::map_editor_start().pending || s_reenter);
}

// Right after NewFrame: the docks of a layout just read are built and no window has joined them yet.
void keep_front_tabs() {
    Host& h = host();
    if (std::exchange(h.read_front_tabs, false)) {
        h.front_tabs.clear();
        for (const ImGuiStoragePair& pair : ImGui::GetCurrentContext()->DockContext.Nodes.Data)
            if (const auto* node = static_cast<const ImGuiDockNode*>(pair.val_p); node != nullptr)
                if (node->SelectedTabId != 0) h.front_tabs.emplace_back(node->ID, node->SelectedTabId);
        front_tabs_again();
    }
    if (h.front_tabs_frames <= 0 || --h.front_tabs_frames > 0) return;
    for (const auto& [id, tab] : h.front_tabs) {
        ImGuiDockNode* node = ImGui::DockBuilderGetNode(id);
        if (node == nullptr || node->TabBar == nullptr) continue;
        node->TabBar->NextSelectedTabId = tab;
        // A dock whose window has the focus shows that one whatever tab is chosen: the focus goes to the front tab.
        const ImGuiWindow* focused = ImGui::GetCurrentContext()->NavWindow;
        if (focused == nullptr || focused->RootWindow->DockNode != node) continue;
        for (ImGuiWindow* window : node->Windows)
            if (window->TabId == tab) ImGui::FocusWindow(window);
    }
}

// One plain frame in the editor's colours with the map's name, in place of the game's loading and first frames.
void draw_loading() {
    const overlay::Frame& frame = overlay::overlay().frame();
    if (g_window == nullptr || !frame.valid()) return;
    init_imgui();
    if (!host().imgui_ready) return;
    ImGuiIO& io = ImGui::GetIO();
    scale_ui_once(frame);
    ImGui_ImplSDL3_NewFrame();
    io.DisplaySize = ImVec2(static_cast<float>(frame.target_w), static_cast<float>(frame.target_h));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    ImGui::NewFrame();
    keep_front_tabs();
    const std::string& asked = sh::devtools::map_editor_start().map;
    const int here = gs::current_map();
    const char* loaded = here >= 0 ? gs::map_name(here) : nullptr;
    const std::string text =
        "Loading " + (loaded != nullptr ? std::string(loaded) : asked.empty() ? std::string("the map") : asked) + "...";
    ImDrawList* list = ImGui::GetForegroundDrawList();
    list->AddRectFilled(ImVec2(0.0f, 0.0f), io.DisplaySize, style::kWindow);
    const float large = ImGui::GetFontSize() * 1.5f;
    const ImVec2 size = ImGui::CalcTextSize(text.c_str());
    list->AddText(ImGui::GetFont(), large,
                  ImVec2((io.DisplaySize.x - size.x * 1.5f) * 0.5f, (io.DisplaySize.y - size.y * 1.5f) * 0.5f),
                  ImGui::GetColorU32(ImGuiCol_Text), text.c_str());
    ImGui::Render();
    submit_draw_data(ImGui::GetDrawData());
    render::feedback_control().clean_overlay = 1;
}

// Esc shuts the open menu, list or popup and does nothing else that frame: the selection and the tool stay. A dialog
// (a modal window) has its own Esc.
void close_menu_by_escape() {
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    int level = g.OpenPopupStack.Size;
    while (level > 0 && !(g.OpenPopupStack[level - 1].Window != nullptr &&
                          (g.OpenPopupStack[level - 1].Window->Flags & ImGuiWindowFlags_Modal) != 0))
        --level;
    if (level == g.OpenPopupStack.Size || !ImGui::IsKeyPressed(ImGuiKey_Escape, false)) return;
    ImGui::ClosePopupToLevel(level, true);
    ImGui::SetKeyOwner(ImGuiKey_Escape, ImGui::GetID("##menu_escape"), ImGuiInputFlags_LockThisFrame);
}

void draw_hook() {
    Host& h = host();
    sh::devtools::ToolMode& mode = sh::devtools::tool_mode();
    if (loading_shown()) {
        draw_loading();
        return;
    }
    // A scripted F2 out of the editor (in play) opens it, as the keyboard's does.
    if (!mode.active && !h.key_steps.empty() && h.key_steps.front().key == ImGuiKey_F2) {
        if (h.key_steps.front().down && tools_enabled()) h.toggle_requested = true;
        h.key_steps.pop_front();
    }
    if (!mode.active || !h.imgui_ready || g_window == nullptr) return;
    const overlay::Frame& frame = overlay::overlay().frame();
    if (!frame.valid()) return;

    ImGuiIO& io = ImGui::GetIO();
    scale_ui_once(frame);
    apply_pending_layout();
    ImGui_ImplSDL3_NewFrame();
    // The overlay target, not the window: at render_scale above 1 or on a dense display it is the bigger one.
    io.DisplaySize = ImVec2(static_cast<float>(frame.target_w), static_cast<float>(frame.target_h));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    if (!h.key_steps.empty()) {
        const Host::KeyStep step = h.key_steps.front();
        h.key_steps.pop_front();
        // A scripted F2 is taken as the keyboard's: a panel that renames keeps it, else it leaves the editor.
        if (step.key == ImGuiKey_F2 && step.down && !(h.keeps_f2 && h.keeps_f2())) {
            h.toggle_requested = true;
            if (!h.key_steps.empty()) h.key_steps.pop_front();
        } else {
            io.AddKeyEvent(ImGuiMod_Ctrl, step.down && step.ctrl);
            io.AddKeyEvent(ImGuiMod_Shift, step.down && step.shift);
            io.AddKeyEvent(static_cast<ImGuiKey>(step.key), step.down);
        }
    }
    if (!h.mouse_steps.empty()) {
        const Host::MouseStep step = h.mouse_steps.front();
        h.mouse_steps.pop_front();
        h.mouse_scripted = true;
        if (step.mods >= 0) {
            io.AddKeyEvent(ImGuiMod_Ctrl, (step.mods & 1) != 0);
            io.AddKeyEvent(ImGuiMod_Shift, (step.mods & 2) != 0);
            io.AddKeyEvent(ImGuiMod_Alt, (step.mods & 4) != 0);
        }
        if (step.world) {
            // On the view of the frame before: the camera stands still while a scripted pointer works.
            float x = 0, y = 0;
            if (Draw3D().project(step.at, &x, &y)) {
                h.mouse_at[0] = x;
                h.mouse_at[1] = y;
            }
        } else {
            h.mouse_at[0] = static_cast<float>(s_view.picture.x + step.at.x * s_view.picture.w);
            h.mouse_at[1] = static_cast<float>(s_view.picture.y + step.at.y * s_view.picture.h);
        }
        io.AddMousePosEvent(h.mouse_at[0], h.mouse_at[1]);
        if (step.down != h.mouse_down) {
            h.mouse_down = step.down;
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, step.down);
        }
        if (step.right != h.mouse_right_down) {
            h.mouse_right_down = step.right;
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, step.right);
        }
        if (step.wheel != 0.0f) io.AddMouseWheelEvent(0.0f, step.wheel);
    } else if (h.mouse_scripted) {
        io.AddMousePosEvent(h.mouse_at[0], h.mouse_at[1]);
    } else if (!mode.mouse_look) {
        float mx = 0, my = 0, ox = 0, oy = 0;
        SDL_GetMouseState(&mx, &my);
        sh::gpu::window_to_overlay(static_cast<int>(mx), static_cast<int>(my), &ox, &oy);
        io.AddMousePosEvent(ox, oy);
    } else {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }
    ImGui::NewFrame();
    keep_front_tabs();
    close_menu_by_escape();
    draw_ui();
    ImGui::Render();
    // While the view is being looked around the keys fly, whichever panel was clicked last; a text field keeps them.
    mode.keyboard_captured =
        io.WantTextInput || (io.WantCaptureKeyboard && !mode.mouse_look && mode.scripted_frames <= 0);
    mode.wheel_captured = io.WantCaptureMouse;
    if (h.hide_ui_this_frame) return;  // a shot without the UI: built, not drawn
    submit_draw_data(ImGui::GetDrawData());
    // The grain and the other filters of the game's look stay under the panels.
    render::feedback_control().clean_overlay = 1;
}

void frame_end_hook();
void wrap_shot_commands();

void update_hook() {
    Host& h = host();
    sh::devtools::ToolMode& mode = sh::devtools::tool_mode();
    static bool s_started = false;
    if (!s_started) {
        // After the config is read and the renderer exists (static construction is before both).
        s_started = true;
        sh::gpu::add_frame_end_listener(&frame_end_hook);
        load_viewer_settings();
    }
    // The console registers its commands at its own start, after the first frames.
    if (!h.shot_run) wrap_shot_commands();

    if (h.toggle_requested) {
        h.toggle_requested = false;
        if (mode.active) {
            leave_editor();
        } else {
            enter_editor();
        }
    }

    // --mapeditor: the editor opens as soon as the start's map is in play, before any of its events.
    if (sh::devtools::MapEditorStart& start = sh::devtools::map_editor_start(); start.pending) {
        start.pending = false;
        s_reenter = true;
        s_reenter_frames = 0;
        s_play_frames = 0;
    }

    // A map load, a menu or a death takes the game where the editor cannot hold it: the editor steps aside.
    if (mode.active && !can_hold_game()) leave_editor();

    if (!mode.active && s_reenter) {
        s_play_frames = can_hold_game() ? s_play_frames + 1 : 0;
        // A few frames of play first: the map's camera and cells settle after the load.
        if (s_hold_open) {
            s_reenter_frames = 0;
        } else if (s_play_frames > 20) {
            s_reenter = false;
            enter_editor();
            // The warp puts the player on the map's first point, which on some maps only a scene uses and which has
            // no floor (the cafe of map0_s01, the unused map1_s04): the player goes to a room stop with one.
            if (mode.active) stand_on_floor();
        } else if (++s_reenter_frames > 60 * 30) {
            s_reenter = false;
        }
    }

    mode.hold_events = mode.active || s_reenter || s_hold_play;
    room_stop_tick();
    if (mode.run_frames > 0) --mode.run_frames;
    if (mode.active) apply_viewer();

    std::vector<std::function<void()>> work;
    work.swap(h.deferred);
    for (auto& fn : work) fn();
    for (void (*fn)() : frame_updates()) fn();

    if (h.turn_frames > 0) {
        --h.turn_frames;
        if (g_freeCameraOn) {
            double yaw = 0.0, pitch = 0.0;
            sh::devtools::free_camera_exact_angles(&yaw, &pitch);
            sh::devtools::free_camera_aim(yaw + h.turn_yaw, pitch + h.turn_pitch);
        }
    }
}

bool event_hook(const void* ev) {
    const SDL_Event& e = *static_cast<const SDL_Event*>(ev);
    Host& h = host();
    sh::devtools::ToolMode& mode = sh::devtools::tool_mode();
    if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_F2 && !e.key.repeat && !g_consoleTyping &&
        tools_enabled() && !(mode.active && h.keeps_f2 && h.keeps_f2())) {
        h.toggle_requested = true;
        return true;
    }
    if (!mode.active || !h.imgui_ready) return false;

    // The look button: held outside the UI, it turns the camera (relative pointer) and the UI does not see it.
    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_RIGHT &&
        !ImGui::GetIO().WantCaptureMouse) {
        mode.mouse_look = true;
        return true;
    }
    if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_RIGHT && mode.mouse_look) {
        mode.mouse_look = false;
        return true;
    }
    if (mode.mouse_look && e.type == SDL_EVENT_MOUSE_MOTION) return true;

    // The console takes its keys itself while it is open.
    if (g_consoleTyping) return false;
    // The real pointer moved: it takes over from a scripted one.
    if (e.type == SDL_EVENT_MOUSE_MOTION && h.mouse_scripted && h.mouse_steps.empty()) h.mouse_scripted = false;
    if (e.type == SDL_EVENT_MOUSE_MOTION) {
        // The UI is laid out in overlay pixels (draw_hook), the event is in window points: fed as it is, a
        // pointer move in the same frame as a wheel turn or a click placed that input at the wrong spot whenever
        // the two differ (render_scale above 1, a dense display).
        SDL_Event mapped = e;
        sh::gpu::window_to_overlay(static_cast<int>(e.motion.x), static_cast<int>(e.motion.y), &mapped.motion.x,
                                   &mapped.motion.y);
        ImGui_ImplSDL3_ProcessEvent(&mapped);
        return true;
    }
    ImGui_ImplSDL3_ProcessEvent(&e);
    const ImGuiIO& io = ImGui::GetIO();
    switch (e.type) {
    case SDL_EVENT_MOUSE_WHEEL:
        return io.WantCaptureMouse;
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        return true;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        // The console key always reaches the console.
        return (io.WantCaptureKeyboard || io.WantTextInput) && e.key.scancode != SDL_SCANCODE_GRAVE;
    case SDL_EVENT_TEXT_INPUT:
        return io.WantTextInput;
    default:
        return false;
    }
}

// The capture of `editorshot`: after the frame it asked for was presented.
void frame_end_hook() {
    Host& h = host();
    if (h.shot_frames <= 0) return;
    if (--h.shot_frames > 0) {
        h.hide_ui_this_frame = !h.shot_with_ui;
        return;
    }
    const std::string path = h.shot_path;
    h.shot_path.clear();
    if (g_freeCameraOn) {
        // Which camera the captured frame had: a scripted turn's frames are told apart by it.
        double yaw = 0.0, pitch = 0.0;
        sh::devtools::free_camera_exact_angles(&yaw, &pitch);
        SH_LOG("[TOOLS] shot %s: camera yaw %.4f pitch %.4f (angle units)", path.c_str(), yaw, pitch);
    }
    h.hide_ui_this_frame = false;
    // The console's own capture, unwrapped: the frame just presented is the one asked for.
    auto& run = h.shot_window ? h.shotwin_run : h.shot_run;
    h.shot_window = false;
    if (run) {
        sh::console::Output* out = sh::console::active_output();
        struct Log final : sh::console::Output {
            void print(sh::console::Level, std::string_view line) override {
                SH_LOG("%.*s", static_cast<int>(line.size()), line.data());
            }
        } log;
        sh::console::Context ctx{out != nullptr ? *out : log, sh::console::global_registry()};
        std::vector<std::string> words;
        if (!path.empty()) words.push_back(path);
        (void)run(ctx, sh::console::Args(words));
    }
}

void register_commands() {
    using sh::console::ArgSpec;
    using sh::console::ArgType;
    sh::console::Registry& r = sh::console::global_registry();
    sh::console::CommandSpec editor;
    editor.name = "editor";
    editor.group = "debug";
    editor.help = "open or close the editor (modding tools, F2): frozen game, free camera, viewer panels";
    editor.args = {ArgSpec{"state", ArgType::Bool, true, "on/off; omitted toggles", {}, {}}};
    editor.details = "Needs Modding Tools (F2) on in Options > Interface (modding_tools = 1) and free gameplay. docs/modding/tools.md.";
    editor.run = [](sh::console::Context&, const sh::console::Args& args) -> Result<void> {
        const bool want = args.has(0) ? args.boolean(0) : !tool_mode_active();
        // At the next update: the console's own frame ends first.
        defer([want] { want ? enter_editor() : leave_editor(); });
        return Result<void>::ok();
    };
    (void)r.add(std::move(editor));

    sh::console::CommandSpec shot;
    shot.name = "editorshot";
    shot.group = "debug";
    shot.help = "save the next frame as PNG with the editor's UI (ui) or without it (noui, default)";
    shot.args = {ArgSpec{"file", ArgType::String, false, "output path (.png)", {}, {}},
                 ArgSpec{"mode", ArgType::Enum, true, "ui or noui", {"ui", "noui"}, {}}};
    shot.run = [](sh::console::Context& ctx, const sh::console::Args& args) -> Result<void> {
        request_shot(args.str(0), args.has(1) && args.str(1) == "ui");
        ctx.out.info("editorshot: capturing " + args.str(0));
        return Result<void>::ok();
    };
    (void)r.add(std::move(shot));

    // The viewer panel's controls by name, for scripted runs (--console-script) and key binds.
    sh::console::CommandSpec view;
    view.name = "editorview";
    view.group = "debug";
    view.help = "set a viewer option of the editor (fog_off, full_bright, light_scale, flashlight_off, brightness, "
                "contrast, wireframe, collision_view, cells)";
    view.args = {ArgSpec{"option", ArgType::Enum, false, "the option",
                         {"fog_off", "full_bright", "light_scale", "flashlight_off", "brightness", "contrast",
                          "wireframe", "collision_view", "cells"},
                         {}},
                 ArgSpec{"value", ArgType::Float, false, "0/1 for switches, a number for levels", {}, {}}};
    view.run = [](sh::console::Context&, const sh::console::Args& args) -> Result<void> {
        ViewerSettings& v = viewer();
        const std::string& k = args.str(0);
        const double x = args.number(1);
        const bool on = x != 0.0;
        if (k == "fog_off") v.fog_off = on;
        else if (k == "full_bright") v.full_bright = on;
        else if (k == "light_scale") v.light_scale = static_cast<float>(x);
        else if (k == "flashlight_off") v.flashlight_off = on;
        else if (k == "brightness") v.brightness = static_cast<float>(x);
        else if (k == "contrast") v.contrast = static_cast<float>(x);
        else if (k == "wireframe") v.wireframe = on;
        else if (k == "collision_view") v.collision_view = on;
        else if (k == "cells") set_overlay_enabled("tools.cell_bounds", on);
        return Result<void>::ok();
    };
    (void)r.add(std::move(view));

    // A left click on the world at a point of the picture, for scripted runs (no pointer offscreen).
    sh::console::CommandSpec pick;
    pick.name = "editorpick";
    pick.group = "debug";
    pick.help = "pick the world point under a place of the picture (fractions 0..1 from the top left)";
    pick.args = {ArgSpec{"x", ArgType::Float, false, "0..1 across", {}, {}},
                 ArgSpec{"y", ArgType::Float, false, "0..1 down", {}, {}}};
    pick.run = [](sh::console::Context&, const sh::console::Args& args) -> Result<void> {
        Host& h = host();
        h.scripted_pick = true;
        h.scripted_pick_at[0] = static_cast<float>(args.number(0));
        h.scripted_pick_at[1] = static_cast<float>(args.number(1));
        return Result<void>::ok();
    };
    (void)r.add(std::move(pick));

    // The pointer for scripted runs: places are picture fractions, or world points with a trailing "w" action.
    sh::console::CommandSpec mouse;
    mouse.name = "editormouse";
    mouse.group = "debug";
    mouse.help = "the editor's pointer for scripted runs: move|down|up|click|drag|wheel at picture fractions, "
                 "clickw|dragw at world points (metres), off";
    mouse.details = "move <fx> <fy> | click <fx> <fy> | drag <fx0> <fy0> <fx1> <fy1> [frames] | down | up | "
                    "wheel <fx> <fy> <notches, + up> | "
                    "clickw <x> <y> <z> | dragw <x0> <y0> <z0> <x1> <y1> <z1> [frames] | off. A drag presses at the "
                    "first place, moves evenly and lets go at the second. docs/modding/tools.md.";
    mouse.args = {ArgSpec{"action",
                          ArgType::Enum,
                          false,
                          "what to do",
                          {"move",       "down",        "up",        "click",       "drag",       "wheel",
                           "clickw",     "dragw",       "off",       "shift+click", "ctrl+click", "ctrl+shift+click",
                           "shift+drag", "shift+dragw", "ctrl+drag", "ctrl+dragw",  "alt+click",  "alt+clickw",
                           "dblclick",   "rclick"},
                          {}},
                  ArgSpec{"a", ArgType::Float, true, "", {}, {}},
                  ArgSpec{"b", ArgType::Float, true, "", {}, {}},
                  ArgSpec{"c", ArgType::Float, true, "", {}, {}},
                  ArgSpec{"d", ArgType::Float, true, "", {}, {}},
                  ArgSpec{"e", ArgType::Float, true, "", {}, {}},
                  ArgSpec{"f", ArgType::Float, true, "", {}, {}},
                  ArgSpec{"frames", ArgType::Float, true, "frames a drag takes (default 12)", {}, {}}};
    mouse.run = [](sh::console::Context&, const sh::console::Args& args) -> Result<void> {
        Host& h = host();
        std::string action = args.str(0);
        // "shift+click", "ctrl+click": the click with the key held, as a row of a list is clicked.
        int mods = -1;
        for (bool again = true; again;) {
            again = false;
            if (action.starts_with("ctrl+")) mods = std::max(mods, 0) | 1, action.erase(0, 5), again = true;
            if (action.starts_with("shift+")) mods = std::max(mods, 0) | 2, action.erase(0, 6), again = true;
            if (action.starts_with("alt+")) mods = std::max(mods, 0) | 4, action.erase(0, 4), again = true;
        }
        auto n = [&args](int i) { return args.number(static_cast<std::size_t>(i), 0.0); };
        const bool world = action == "clickw" || action == "dragw";
        const int coords = world ? 3 : 2;
        const Vec3 a = world ? Vec3{n(1), n(2), n(3)} : Vec3{n(1), n(2), 0.0};
        auto push = [&h, world, mods](const Vec3& at, bool down, int frames) {
            for (int i = 0; i < frames; ++i) h.mouse_steps.push_back({world, at, down, mods});
        };
        if (action == "off") {
            h.mouse_steps.clear();
            h.mouse_scripted = false;
        } else if (action == "move") {
            push(a, h.mouse_down, 1);
            // For a script that has to press a button of a panel: the picture's place in overlay pixels.
            SH_LOG("[TOOLS] picture at %.0f %.0f, %.0f x %.0f", static_cast<double>(s_view.picture.x),
                   static_cast<double>(s_view.picture.y), static_cast<double>(s_view.picture.w),
                   static_cast<double>(s_view.picture.h));
        } else if (action == "wheel") {
            // The pointer arrives first: the wheel turns what is under it, a notch a frame.
            push(a, h.mouse_down, 2);
            const double notches = n(3);
            for (int i = 0; i < static_cast<int>(std::abs(notches)); ++i) {
                Host::MouseStep step{false, a, h.mouse_down, -1};
                step.wheel = notches > 0 ? 1.0f : -1.0f;
                h.mouse_steps.push_back(step);
            }
        } else if (action == "down" || action == "up") {
            // Where the pointer is: a step without a place of its own.
            if (h.mouse_scripted || !h.mouse_steps.empty()) {
                const bool down = action == "down";
                Host::MouseStep step;
                step.at = {(h.mouse_at[0] - s_view.picture.x) / std::max(1.0f, s_view.picture.w),
                           (h.mouse_at[1] - s_view.picture.y) / std::max(1.0f, s_view.picture.h), 0.0};
                step.down = down;
                h.mouse_steps.push_back(step);
            }
        } else if (action == "rclick") {
            push(a, false, 2);
            for (int i = 0; i < 2; ++i) h.mouse_steps.push_back({false, a, false, -1, 0.0f, true});
            push(a, false, 2);
        } else if (action == "dblclick") {
            push(a, false, 2);
            for (int i = 0; i < 2; ++i) push(a, true, 1), push(a, false, 1);
            push(a, false, 2);
        } else if (action == "click" || action == "clickw") {
            // The UI sees the pointer arrive, then the press, then the release, a frame or two each.
            push(a, false, 2);
            push(a, true, 2);
            push(a, false, 2);
            // The keys are let go with the click.
            if (mods > 0) h.mouse_steps.push_back({world, a, false, 0});
        } else {
            const Vec3 b = world ? Vec3{n(4), n(5), n(6)} : Vec3{n(3), n(4), 0.0};
            const double asked = n(1 + coords * 2);
            const int frames = asked > 0 ? std::clamp(static_cast<int>(asked), 2, 600) : 12;
            push(a, false, 2);
            push(a, true, 3);
            for (int i = 1; i <= frames; ++i) {
                const double t = static_cast<double>(i) / frames;
                push({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t}, true, 1);
            }
            push(b, true, 2);
            push(b, false, 2);
            if (mods > 0) h.mouse_steps.push_back({world, b, false, 0});
        }
        return Result<void>::ok();
    };
    (void)r.add(std::move(mouse));

    sh::console::CommandSpec cam;
    cam.name = "editorcam";
    cam.group = "debug";
    cam.help = "put the editor's camera at x y z (metres) facing yaw, tilted by pitch (degrees, + looks down)";
    cam.args = {ArgSpec{"x", ArgType::Float, false, "metres", {}, {}}, ArgSpec{"y", ArgType::Float, false, "metres, +down", {}, {}},
                ArgSpec{"z", ArgType::Float, false, "metres", {}, {}}, ArgSpec{"yaw", ArgType::Float, true, "degrees", {}, {}},
                ArgSpec{"pitch", ArgType::Float, true, "degrees, + looks down", {}, {}}};
    cam.run = [](sh::console::Context&, const sh::console::Args& args) -> Result<void> {
        const Vec3 p{args.number(0), args.number(1), args.number(2)};
        const double yaw = args.number(3, 0.0), pitch = args.number(4, 0.0);
        defer([p, yaw, pitch] { place_camera(p, yaw, pitch); });
        return Result<void>::ok();
    };
    (void)r.add(std::move(cam));

    sh::console::CommandSpec key;
    key.name = "editorkey";
    key.group = "debug";
    key.help = "a key press in the editor for scripted runs: a letter, a digit, tab, delete, escape or enter, with "
               "ctrl+ and shift+ before it (editorkey ctrl+c)";
    key.args = {ArgSpec{"key", ArgType::String, false, "tab, ctrl+c, shift+a, 7 ...", {}, {}}};
    key.run = [](sh::console::Context& ctx, const sh::console::Args& args) -> Result<void> {
        std::string name = args.str(0);
        Host::KeyStep step;
        step.down = true;
        for (bool again = true; again;) {
            again = false;
            if (name.starts_with("ctrl+")) step.ctrl = again = true, name.erase(0, 5);
            if (name.starts_with("shift+")) step.shift = again = true, name.erase(0, 6);
        }
        if (name.size() == 1 && name[0] >= 'a' && name[0] <= 'z') step.key = ImGuiKey_A + (name[0] - 'a');
        if (name.size() == 1 && name[0] >= '0' && name[0] <= '9') step.key = ImGuiKey_0 + (name[0] - '0');
        if (name == "tab") step.key = ImGuiKey_Tab;
        if (name == "delete") step.key = ImGuiKey_Delete;
        if (name == "escape") step.key = ImGuiKey_Escape;
        if (name == "enter") step.key = ImGuiKey_Enter;
        if (name == "left") step.key = ImGuiKey_LeftArrow;
        if (name == "right") step.key = ImGuiKey_RightArrow;
        if (name == "up") step.key = ImGuiKey_UpArrow;
        if (name == "down") step.key = ImGuiKey_DownArrow;
        if (name == "pageup") step.key = ImGuiKey_PageUp;
        if (name == "pagedown") step.key = ImGuiKey_PageDown;
        if (name == "home") step.key = ImGuiKey_Home;
        if (name == "end") step.key = ImGuiKey_End;
        if (name == "f2") step.key = ImGuiKey_F2;
        if (name == "f4") step.key = ImGuiKey_F4;
        if (name == "f7") step.key = ImGuiKey_F7;
        if (name == "f8") step.key = ImGuiKey_F8;
        if (name == "backspace") step.key = ImGuiKey_Backspace;
        if (step.key == 0) {
            ctx.out.error("editorkey: unknown key " + args.str(0));
            return Result<void>::ok();
        }
        host().key_steps.push_back(step);
        step.down = false;
        host().key_steps.push_back(step);
        return Result<void>::ok();
    };
    (void)r.add(std::move(key));

    sh::console::CommandSpec type;
    type.name = "editortype";
    type.group = "debug";
    type.help = "types text into the editor's focused field for scripted runs (editortype back_yard)";
    type.args = {ArgSpec{"text", ArgType::String, false, "the characters", {}, {}}};
    type.run = [](sh::console::Context&, const sh::console::Args& args) -> Result<void> {
        ImGui::GetIO().AddInputCharactersUTF8(args.str(0).c_str());
        return Result<void>::ok();
    };
    (void)r.add(std::move(type));

    sh::console::CommandSpec fly;
    fly.name = "editorfly";
    fly.group = "debug";
    fly.help = "holds flight keys in the editor for scripted runs: look (the right button), w a s d q e, ctrl, shift, "
               "joined by + (editorfly look+w 30)";
    fly.args = {ArgSpec{"keys", ArgType::String, false, "look+w, look+shift, ctrl+w ...", {}, {}},
                ArgSpec{"frames", ArgType::Float, true, "frames they are held (default 30)", {}, {}}};
    fly.run = [](sh::console::Context& ctx, const sh::console::Args& args) -> Result<void> {
        using sh::devtools::ToolMode;
        static const std::pair<const char*, unsigned> kNames[] = {
            {"w", ToolMode::kScriptW},       {"a", ToolMode::kScriptA},         {"s", ToolMode::kScriptS},
            {"d", ToolMode::kScriptD},       {"q", ToolMode::kScriptQ},         {"e", ToolMode::kScriptE},
            {"ctrl", ToolMode::kScriptCtrl}, {"shift", ToolMode::kScriptShift}, {"look", ToolMode::kScriptLook}};
        unsigned bits = 0;
        std::string rest = args.str(0);
        while (!rest.empty()) {
            const std::size_t plus = rest.find('+');
            const std::string name = rest.substr(0, plus);
            rest = plus == std::string::npos ? std::string() : rest.substr(plus + 1);
            bool known = false;
            for (const auto& [text, bit] : kNames)
                if (name == text) bits |= bit, known = true;
            if (!known) {
                ctx.out.error("editorfly: unknown key " + name);
                return Result<void>::ok();
            }
        }
        sh::devtools::tool_mode().scripted_keys = bits;
        sh::devtools::tool_mode().scripted_frames = static_cast<int>(args.number(1, 30.0));
        return Result<void>::ok();
    };
    (void)r.add(std::move(fly));

    sh::console::CommandSpec story;
    story.name = "editorstory";
    story.group = "debug";
    story.help =
        "the story the editor shows the maps in and warps to: main, or a story's id (mymod:main); no "
        "argument tells it";
    story.args = {ArgSpec{"story", ArgType::String, true, "main or a story's id", {}, {}}};
    story.run = [](sh::console::Context& ctx, const sh::console::Args& args) -> Result<void> {
        if (args.has(0) && !set_view_story(args.str(0))) {
            ctx.out.error("editorstory: no active mod declares the story " + args.str(0));
            return Result<void>::ok();
        }
        ctx.out.info("editorstory: " + (view_story().empty() ? std::string("silenthill:main") : view_story()) + " (" +
                     story_label(view_story()) + ")" +
                     (view_story() == played_story()
                          ? ""
                          : ", view only: the running game is " +
                                (played_story().empty() ? std::string("silenthill:main") : played_story())));
        return Result<void>::ok();
    };
    (void)r.add(std::move(story));

    sh::console::CommandSpec warp;
    warp.name = "editorwarp";
    warp.group = "debug";
    warp.help = "the editor's map warp (PageUp/PageDown): next, prev or a map name";
    warp.args = {ArgSpec{"which", ArgType::String, false, "next, prev or a map name", {}, {}}};
    warp.run = [](sh::console::Context& ctx, const sh::console::Args& args) -> Result<void> {
        const std::string& w = args.str(0);
        const int here = gs::current_map();
        const char* name = w == "next"   ? gs::map_name(neighbour_map(here, 1))
                           : w == "prev" ? gs::map_name(neighbour_map(here, -1))
                                         : (gs::map_find(w.c_str()) >= 0 ? w.c_str() : nullptr);
        if (name == nullptr) {
            ctx.out.error("editorwarp: unknown map " + w);
            return Result<void>::ok();
        }
        ctx.out.info(std::string("editorwarp: ") + name);
        warp_to_map(name);
        return Result<void>::ok();
    };
    (void)r.add(std::move(warp));

    sh::console::CommandSpec room;
    room.name = "editorroom";
    room.group = "debug";
    room.help = "step the editor through the map's rooms (or map points): next, prev or a 1-based number";
    room.args = {ArgSpec{"which", ArgType::String, false, "next, prev or a number", {}, {}}};
    room.run = [](sh::console::Context& ctx, const sh::console::Args& args) -> Result<void> {
        const std::vector<RoomStop> stops = room_stops();
        if (stops.empty()) {
            ctx.out.error("editorroom: the map has no map points");
            return Result<void>::ok();
        }
        const int n = static_cast<int>(stops.size());
        const int at = std::max(current_room_stop(stops), 0);
        const std::string& w = args.str(0);
        const int to = w == "next" ? at + 1 : w == "prev" ? at - 1 : std::atoi(w.c_str()) - 1;
        const RoomStop& s = stops[static_cast<std::size_t>((to % n + n) % n)];
        go_to_room_stop(s);
        ctx.out.info("editorroom: room " + std::to_string(s.room) + ", point " + std::to_string(s.point) + " of " +
                     std::to_string(n) + " stops");
        return Result<void>::ok();
    };
    (void)r.add(std::move(room));

    // A steady turn over the next frames, for scripted runs: every frame of it can be compared with a still camera
    // at the same angles.
    sh::console::CommandSpec turn;
    turn.name = "editorturn";
    turn.group = "debug";
    turn.help = "turn the editor's camera by yaw and pitch (degrees) at each of the next frames";
    turn.args = {ArgSpec{"yaw", ArgType::Float, false, "degrees a frame", {}, {}},
                 ArgSpec{"pitch", ArgType::Float, false, "degrees a frame, + looks down", {}, {}},
                 ArgSpec{"frames", ArgType::Float, false, "how many frames", {}, {}}};
    turn.run = [](sh::console::Context&, const sh::console::Args& args) -> Result<void> {
        Host& h = host();
        h.turn_yaw = args.number(0) * 4096.0 / 360.0;
        h.turn_pitch = args.number(1) * 4096.0 / 360.0;
        h.turn_frames = static_cast<int>(args.number(2));
        return Result<void>::ok();
    };
    (void)r.add(std::move(turn));

    sh::console::CommandSpec panel;
    panel.name = "editorpanel";
    panel.group = "debug";
    panel.help = "show (in front of its tabs) or hide an editor panel by id (tools.viewer, tools.navigation, ...; all)";
    panel.args = {ArgSpec{"id", ArgType::String, false, "panel id or all", {}, {}},
                  ArgSpec{"state", ArgType::Bool, false, "on/off", {}, {}}};
    panel.run = [](sh::console::Context& ctx, const sh::console::Args& args) -> Result<void> {
        bool found = false;
        for (PanelEntry& e : host().panels) {
            if (args.str(0) == "all" || e.panel.id == args.str(0)) {
                e.open = args.boolean(1);
                if (e.open && args.str(0) != "all") e.front_frames = 2;
                found = true;
            }
        }
        if (!found) ctx.out.error("editorpanel: no panel " + args.str(0));
        return Result<void>::ok();
    };
    (void)r.add(std::move(panel));

    sh::console::CommandSpec layout;
    layout.name = "editorlayout";
    layout.group = "debug";
    layout.help = "the Layout menu by name: list, use, save (overwrites), rename, delete; Default is the reset layout";
    layout.args = {ArgSpec{"action", ArgType::Enum, false, "what to do", {"list", "use", "save", "rename", "delete"}, {}},
                   ArgSpec{"name", ArgType::String, true, "the layout", {}, {}},
                   ArgSpec{"to", ArgType::String, true, "the new name (rename)", {}, {}}};
    layout.run = [](sh::console::Context& ctx, const sh::console::Args& args) -> Result<void> {
        read_layouts();
        const std::string action = args.str(0), name = args.has(1) ? args.str(1) : std::string();
        bool done = true;
        if (action == "use") done = use_layout(name);
        if (action == "save") done = save_layout(name);
        if (action == "rename") done = rename_layout(name, args.has(2) ? args.str(2) : std::string());
        if (action == "delete") done = delete_layout(name);
        if (!done) {
            ctx.out.error("editorlayout: " + action + " " + name + ": no such layout or not a usable name");
            return Result<void>::ok();
        }
        std::string list = std::string(kDefaultLayout);
        for (const LayoutPreset& p : s_layouts.presets) list += ", " + p.name;
        ctx.out.info("editorlayout: current " + s_layouts.current + "; layouts: " + list);
        return Result<void>::ok();
    };
    (void)r.add(std::move(layout));
}

// `shot` and `shotwin` read the presented frame, which carries the overlay: while the editor is open they capture
// the next frame drawn without its UI instead. Wrapped once the console has registered them.
void wrap_shot_commands() {
    sh::console::Registry& r = sh::console::global_registry();
    Host& h = host();
    for (const char* name : {"shot", "shotwin"}) {
        const sh::console::CommandSpec* found = r.find(name);
        if (found == nullptr || found->name != name) continue;
        sh::console::CommandSpec spec = *found;
        auto original = spec.run;
        (std::string(name) == "shot" ? h.shot_run : h.shotwin_run) = original;
        const bool window = std::string(name) == "shotwin";
        spec.run = [original, window](sh::console::Context& ctx, const sh::console::Args& args) -> Result<void> {
            if (!tool_mode_active()) return original(ctx, args);
            Host& host_ref = host();
            host_ref.shot_window = window;
            request_shot(args.str(0), false);
            ctx.out.info("shot: the editor's UI is left out; the next frame is captured");
            return Result<void>::ok();
        };
        (void)r.add(std::move(spec));
    }
}

struct Install {
    Install() {
        sh::devtools::ToolMode& mode = sh::devtools::tool_mode();
        mode.update = &update_hook;
        mode.draw = &draw_hook;
        sh::platform::set_event_filter(&event_hook);
        register_commands();
        register_builtin_panels();
    }
};

const Install s_install;

}  // namespace

}  // namespace sh::tools
