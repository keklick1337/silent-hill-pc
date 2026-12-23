// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "engine/coop/comms_link.h"
#include "engine/coop/coop_link.h"
#include "engine/debug/overlay/debug_overlay.h"

#include "engine/config/pc_config.h"
#include "engine/console/instance.h"
#include "engine/debug/command_services.h"
#include "engine/debug/console_host.h"
#include "engine/debug/dbg_trace.h"
#include "engine/debug/overlay/bitmap_text.h"
#include "engine/debug/overlay/pointer_sprite.h"
#include "engine/debug/overlay/toast_queue.h"
#include "engine/devtools/tool_mode.h"
#include "engine/game_state/game_state.h"
#include "engine/log/sh_log.h"
#include "engine/screens/drawn_map_view.h"
#include "engine/screens/screens_view.h"
#include "engine/vfs/vfs_c.h"
#include "features/dump/game_dump.h"
#include "features/freecam/fly_panel.h"
#include "features/hud/fps_counter.h"
#include "features/hud/overlay_text.h"
#include "formats/texture/picture.h"
#include "input/bind/console_binds.h"
#include "input/dev_bindings.h"
#include "input/mouse_pointer.h"
#include "input/object_pick.h"
#include "input/pad.h"
#include "input/pc_quick_actions.h"
#include "input/touch/touch_controls.h"
#include "platform/sh_platform.h"
#include "render/gpu/render_queries.h"
#include "render/gpu/render_state.h"
#include "render/overlay/overlay.h"
#include "ui/menu/pc_debug_menu.h"
#include "ui/screens/bindings_screen.h"

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

// engine/app/loop/main_loop.cpp: the animation inspector (the console's `anim`, the developer keys anim_*).
extern int g_animInspectOn;
extern int g_animInspectKeyframe;
extern int g_animInspectKeyframeCount;
extern int g_animInspectLooping;
extern int g_animInspectLoopStart;
extern int g_animInspectLoopEnd;
extern int g_animInspectSlot;

namespace sh::debug {

namespace {

namespace gs = sh::game_state;

constexpr int kPanelScale = 2;  // screen pixels per panel pixel
constexpr int kInspectorColumns = 30;
constexpr int kInspectorRows = 8;
constexpr Ink kInspectorInk{120, 220, 200, 255};  // sea green, apart from the white toast
constexpr int kPointerRetryFrames = 30;

// A key of the config that acts on its press, not while held.
class PressEdge {
public:
    bool pressed(bool down) {
        const bool edge = down && !was_down_;
        was_down_ = down;
        return edge;
    }

private:
    bool was_down_ = false;
};

// Lays panels out over the picture the way they were first measured: in a -1..1 square with y up, turned into
// picture pixels at the end.
struct PictureSquare {
    float width = 1.0f, height = 1.0f;

    sh::overlay::Rect rect(float left, float top, float right, float bottom) const {
        const float x = (left + 1.0f) * 0.5f * width;
        const float y = (1.0f - top) * 0.5f * height;
        return {x, y, (right + 1.0f) * 0.5f * width - x, (1.0f - bottom) * 0.5f * height - y};
    }
    float span_x(int pixels) const { return 2.0f * static_cast<float>(pixels) / width; }
    float span_y(int pixels) const { return 2.0f * static_cast<float>(pixels) / height; }
};

// ---- the toasts ---------------------------------------------------------------------------------------------------

using sh::overlay::Color;

// A filled rectangle with round corners, as a fan of triangles around its centre.
void round_rect(float x, float y, float w, float h, float r, const Color& c) {
    r = std::clamp(r, 0.0f, std::min(w, h) * 0.5f);
    constexpr int kArc = 6;  // segments per corner
    std::array<std::uint8_t, 4> rgba{};
    sh::overlay::pack(c, rgba.data());
    std::vector<sh::overlay::Vertex> ring;
    ring.reserve(4 * (kArc + 1));
    const float cx[4] = {x + w - r, x + r, x + r, x + w - r};
    const float cy[4] = {y + r, y + r, y + h - r, y + h - r};
    for (int corner = 0; corner < 4; ++corner) {
        for (int i = 0; i <= kArc; ++i) {
            const float a = (static_cast<float>(corner) + static_cast<float>(i) / kArc) * 1.5707964f;
            sh::overlay::Vertex v;
            v.x = cx[corner] + r * std::cos(a);
            v.y = cy[corner] - r * std::sin(a);
            std::copy(rgba.begin(), rgba.end(), v.rgba);
            ring.push_back(v);
        }
    }
    sh::overlay::Vertex centre;
    centre.x = x + w * 0.5f;
    centre.y = y + h * 0.5f;
    std::copy(rgba.begin(), rgba.end(), centre.rgba);
    std::vector<sh::overlay::Vertex> fan;
    fan.reserve(ring.size() * 3);
    for (std::size_t i = 0; i < ring.size(); ++i) {
        fan.push_back(centre);
        fan.push_back(ring[i]);
        fan.push_back(ring[(i + 1) % ring.size()]);
    }
    sh::overlay::overlay().list().triangles(sh::overlay::Space::Picture, fan, 0);
}

Color toast_accent(ToastKind kind) {
    switch (kind) {
        case ToastKind::Success:
            return {0.38f, 0.86f, 0.55f, 1.0f};
        case ToastKind::Error:
            return {0.95f, 0.36f, 0.32f, 1.0f};
        case ToastKind::Info:
            break;
    }
    return {0.42f, 0.70f, 1.0f, 1.0f};
}

// A toast's picture as a texture, read once per file; 0 when there is none.
sh::overlay::TextureId toast_picture(const std::string& path) {
    static std::map<std::string, sh::overlay::TextureId> cache;
    if (const auto it = cache.find(path); it != cache.end()) return it->second;
    sh::overlay::TextureId id = 0;
    char host[1024];
    std::vector<std::uint8_t> bytes;
    if (ShVfs_FindDataFile(path.c_str(), host, sizeof(host)) != 0) {
        std::ifstream in(host, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    if (!bytes.empty()) {
        Result<sh::formats::texture::RgbaImage> image = sh::formats::texture::decode_picture(bytes);
        if (image && image.value().width > 0 && image.value().height > 0) {
            id = sh::overlay::overlay().textures().create(image.value().width, image.value().height,
                                                          sh::overlay::Format::Rgba8, sh::overlay::Filter::Linear,
                                                          image.value().pixels.data());
        }
    }
    if (id == 0) SH_WARN("[TOAST] picture %s: none or unreadable", path.c_str());
    cache[path] = id;
    return id;
}

// Newest at the top, along the right edge below the tab strips and the screens' headers; each panel as wide as its
// text, the same padding on every side, the text's capitals centred between the top and the bottom. Sizes follow the
// picture's height so the panel reads the same on a monitor and on a phone.
void draw_toasts(const std::vector<Toast>& toasts, std::vector<KeepOut> keep_out, std::uint32_t now_ms) {
    sh::overlay::Overlay& o = sh::overlay::overlay();
    const float w = o.width(), h = o.height();
    if (w <= 0.0f || h <= 0.0f) return;
    sh::hud::OverlayText& text = sh::hud::overlay_text();
    const float px = std::round(std::max(14.0f, h * 0.026f));
    const float pad = std::round(px * 0.7f);  // every side, from the panel's edge to the ink (or the accent)
    const float accent_w = std::max(3.0f, std::round(px * 0.16f));
    const float accent_gap = std::round(px * 0.55f);
    const float side = pad + accent_w + accent_gap;  // left of the text, and the same right of it
    const float radius = std::round(px * 0.4f);
    const float gap = std::round(px * 0.4f);
    const float line_h = std::round(px * 1.3f);
    const float margin = std::round(std::max(px, w * 0.02f));
    const float max_text = std::max(px * 6.0f, std::min(w * 0.38f, px * 24.0f));
    const sh::hud::InkBand cap = text.cap_band(px);
    // A picture is a square as tall as the text beside it, never smaller than this; a bar takes this much under it.
    const float picture_min = std::round(px * 3.0f);
    const float bar_h = std::max(2.0f, std::round(px * 0.18f));
    const float bar_room = std::round(px * 0.55f) + bar_h;

    struct Card {
        const Toast* toast;
        std::string count;
        std::vector<std::string> lines;
        float count_w, panel_w, panel_h, in, out;
    };
    // The parts to keep off come as fractions of the window; the toasts draw in the picture's pixels.
    const sh::overlay::Frame& frame = o.frame();
    for (KeepOut& k : keep_out) {
        const float tw = static_cast<float>(frame.target_w), th = static_cast<float>(frame.target_h);
        k = {k.x0 * tw - frame.picture.x, k.y0 * th - frame.picture.y, k.x1 * tw - frame.picture.x,
             k.y1 * th - frame.picture.y, k.weight};
    }
    std::vector<Card> cards;
    float box_w = 0.0f, box_h = 0.0f;
    const auto measure = [&](float limit) {
        cards.clear();
        box_w = box_h = 0.0f;
        for (const Toast& t : toasts) {
            Card c{&t, {}, {}, 0.0f, 0.0f, 0.0f, ToastQueue::enter(t, now_ms), ToastQueue::leave(t, now_ms)};
            if (std::min(c.in, c.out) <= 0.0f) continue;
            c.count = !t.note.empty() ? t.note : t.count > 1 ? "x" + std::to_string(t.count) : std::string();
            c.count_w = c.count.empty() ? 0.0f : text.measure(c.count, px * 0.85f).width + accent_gap;
            // The note stands at the right of the first line: of the heading when there is one.
            const float heading_w = t.heading.empty() ? 0.0f : text.measure(t.heading, px).width + c.count_w;
            c.lines = text.wrap(t.text, px, limit - (t.heading.empty() ? c.count_w : 0.0f));
            if (c.lines.empty()) c.lines.push_back(t.text);
            float text_w = heading_w;
            for (const std::string& l : c.lines) text_w = std::max(text_w, text.measure(l, px).width);
            if (t.heading.empty()) text_w += c.count_w;
            const float rows = static_cast<float>(c.lines.size() - (t.heading.empty() ? 1 : 0));
            const float text_h = line_h * rows + cap.height + (t.bar >= 0.0f ? bar_room : 0.0f);
            const float lead = t.picture.empty() ? 0.0f : std::max(picture_min, text_h) - accent_w;
            c.panel_w = std::round(side * 2.0f + lead + std::max(text_w, t.bar >= 0.0f ? px * 8.0f : 0.0f));
            c.panel_h = std::round(pad * 2.0f + std::max(text_h, t.picture.empty() ? 0.0f : picture_min));
            box_w = std::max(box_w, c.panel_w);
            box_h += c.panel_h + gap;
            cards.push_back(std::move(c));
        }
        return place_toasts(box_w, box_h - gap, w, h, margin, keep_out);
    };
    ToastPlace place = measure(max_text);
    if (cards.empty()) return;
    // No free place for the wide stack: a narrower one (its texts on two lines) may fit between the parts to keep off.
    const float narrow = std::max(px * 6.0f, max_text * 0.55f);
    if (place.covered > 0.0f && narrow < box_w) {
        const ToastPlace slim = measure(narrow);
        if (slim.covered < place.covered) {
            place = slim;
        } else {
            place = measure(max_text);
        }
    }

    float y = place.y;
    for (const Card& c : cards) {
        const float alpha = std::min(c.in, c.out);
        // In: slides from its side (fades down from above in the middle); out: drifts back a little as it fades.
        const float slide = (1.0f - c.in) * (c.panel_w + margin) + (1.0f - c.out) * px;
        float x0 = 0.0f, y_shift = 0.0f;
        switch (place.side) {
            case ToastSide::Right:
                x0 = place.x + box_w - c.panel_w + slide;
                break;
            case ToastSide::Left:
                x0 = place.x - slide;
                break;
            case ToastSide::Centre:
                x0 = place.x + (box_w - c.panel_w) * 0.5f;
                y_shift = -((1.0f - c.in) + (1.0f - c.out)) * px;
                break;
        }
        x0 = std::round(x0);
        const float y0 = std::round(y + y_shift);
        const float panel_w = c.panel_w, panel_h = c.panel_h;
        // A soft shadow under the panel, then the panel, its rim, the accent and the text.
        for (int i = 3; i >= 1; --i) {
            const float s = static_cast<float>(i) * px * 0.12f;
            round_rect(x0 - s, y0 - s + px * 0.12f, panel_w + 2.0f * s, panel_h + 2.0f * s, radius + s,
                       {0.0f, 0.0f, 0.0f, 0.12f * alpha});
        }
        round_rect(x0 - 1.0f, y0 - 1.0f, panel_w + 2.0f, panel_h + 2.0f, radius + 1.0f,
                   {1.0f, 1.0f, 1.0f, 0.10f * alpha});
        round_rect(x0, y0, panel_w, panel_h, radius, {0.055f, 0.06f, 0.075f, 0.9f * alpha});
        const Toast& t = *c.toast;
        Color accent = toast_accent(t.kind);
        accent.a = alpha;
        float tx = x0 + side;
        if (t.picture.empty()) {
            round_rect(x0 + pad, y0 + pad, accent_w, panel_h - 2.0f * pad, accent_w * 0.5f, accent);
        } else {
            // The picture takes the accent's place: a square of the panel's height inside the padding, on a lighter
            // ground, the accent as a thin line under it.
            const float size = panel_h - 2.0f * pad;
            const float px0 = x0 + pad, py0 = y0 + pad;
            o.rect(sh::overlay::Space::Picture, {px0, py0, size, size}, {1.0f, 1.0f, 1.0f, 0.08f * alpha});
            if (const sh::overlay::TextureId tex = toast_picture(t.picture); tex != 0) {
                o.quad(sh::overlay::Space::Picture, {px0, py0, size, size}, {1.0f, 1.0f, 1.0f, alpha}, tex);
            }
            o.rect(sh::overlay::Space::Picture, {px0, py0 + size - accent_w * 0.5f, size, accent_w * 0.5f}, accent);
            tx = px0 + size + accent_gap;
        }
        const float rows = static_cast<float>(c.lines.size() - (t.heading.empty() ? 1 : 0));
        const float text_h = line_h * rows + cap.height + (t.bar >= 0.0f ? bar_room : 0.0f);
        float ty = std::round(y0 + (panel_h - text_h) * 0.5f - cap.top);
        const float first_y = ty;
        if (!t.heading.empty()) {
            // Bold by a second pass a pixel aside: the overlay's font has one weight.
            const float bold = std::max(1.0f, std::round(px / 18.0f));
            text.draw(t.heading, px, tx, ty, accent);
            text.draw(t.heading, px, tx + bold, ty, accent);
            ty += line_h;
        }
        for (const std::string& l : c.lines) {
            text.draw(l, px, tx, ty, {0.96f, 0.96f, 0.97f, alpha});
            ty += line_h;
        }
        if (t.bar >= 0.0f) {
            const float bx1 = x0 + panel_w - side;
            const float by = std::round(ty - line_h + cap.top + cap.height + bar_room - bar_h);
            o.rect(sh::overlay::Space::Picture, {tx, by, bx1 - tx, bar_h}, {1.0f, 1.0f, 1.0f, 0.14f * alpha});
            o.rect(sh::overlay::Space::Picture, {tx, by, std::round((bx1 - tx) * std::clamp(t.bar, 0.0f, 1.0f)), bar_h},
                   accent);
        }
        if (!c.count.empty()) {
            const sh::hud::InkBand small = text.cap_band(px * 0.85f);
            text.draw(c.count, px * 0.85f, x0 + panel_w - side,
                      std::round(first_y + cap.top + (cap.height - small.height) * 0.5f - small.top),
                      {accent.r, accent.g, accent.b, 0.9f * alpha}, sh::hud::TextAlign::Right);
        }
        y += (panel_h + gap) * alpha;
    }
}

class DebugOverlay {
public:
    void update();
    void draw();
    void notice(const char* line, ToastKind kind = ToastKind::Info);
    bool post(Toast toast);
    void flush_log();

private:
    void gather_inspector();
    void debug_menu_key(const bool* keys);
    void exit_key(const bool* keys);
    bool exit_bind_down(const bool* keys) const;
    sh::overlay::TextureId pointer_texture();
    void panel(sh::overlay::TextureId texture, const sh::overlay::Rect& rect) const;

    ToastQueue toast_;
    // The boot's own log lines are no feedback: toasts start with the first frame of the main loop.
    bool toast_armed_ = false;

    std::vector<std::string> inspector_lines_;
    TextPanel inspector_panel_{kInspectorColumns, kInspectorRows};
    sh::overlay::TextureId inspector_texture_ = 0;

    sh::overlay::TextureId pointer_texture_ = 0;
    bool pointer_is_game_art_ = false;
    int pointer_retry_ = 0;

    SDL_Scancode menu_key_ = SDL_SCANCODE_UNKNOWN;
    int menu_pad_button_ = -1;
    int menu_binds_seen_ = 0;  // g_bindsGeneration + 1 of the resolved binds; 0 = never resolved
    PressEdge menu_edge_;
    PressEdge exit_edge_;
};

std::vector<void (*)()>& overlay_drawers() {
    static std::vector<void (*)()> list;
    return list;
}

DebugOverlay& instance() {
    static DebugOverlay overlay;
    return overlay;
}

void toast_from_log(const char* line) { instance().notice(line); }

void DebugOverlay::notice(const char* line, ToastKind kind) {
    if (!toast_armed_ || ShConsole_IsOpen()) return;  // the open console already shows the line
    toast_.push(line, static_cast<std::uint32_t>(SDL_GetTicks()), kind);
}

bool DebugOverlay::post(Toast toast) {
    if (!toast_armed_) return false;
    toast_.push(std::move(toast), static_cast<std::uint32_t>(SDL_GetTicks()));
    return true;
}

void DebugOverlay::flush_log() { ConsoleHost_DrainLog(toast_from_log); }

void DebugOverlay::update() {
    sh::input::object_pick().frame_end();  // a click parked last frame has had a frame of drawing to resolve

    if (sh::devtools::tool_mode().update) sh::devtools::tool_mode().update();

    DbgTrace_Frame();
    tick_command_services();
    sh::dump::tick();
    flush_log();

    const bool* keys = SDL_GetKeyboardState(nullptr);
    if (keys == nullptr) return;
    toast_armed_ = true;

    // The console first: the binds and the keys below must see it as open on the frame it opened.
    ConsoleHost_Update();

    // Typing a command or moving in the debug menu must not fire what the letters are bound to.
    if (!ShConsole_IsOpen() && !g_PcDebugMenuActive && !sh::input::keyboard_taken()) {
        sh::input::console_binds().update(
            {reinterpret_cast<const std::uint8_t*>(keys), static_cast<std::size_t>(SDL_SCANCODE_COUNT)});
    }

    if (g_animInspectOn) gather_inspector();

    if (sh::input::keyboard_taken()) return;
    debug_menu_key(keys);
    exit_key(keys);
}

void DebugOverlay::gather_inspector() {
    std::vector<std::string>& lines = inspector_lines_;
    lines.clear();
    const auto line = [&lines](const char* format, auto... values) {
        char text[kInspectorColumns + 1];
        if constexpr (sizeof...(values) == 0) {
            std::snprintf(text, sizeof(text), "%s", format);  // a format with no arguments trips -Wformat-security
        } else {
            std::snprintf(text, sizeof(text), format, values...);
        }
        lines.emplace_back(text);
    };
    const auto key = [](sh::input::DevAction action) { return sh::input::dev_bindings().key_name(action).c_str(); };

    const gs::PlayerAnimDebug anim = gs::player_anim_debug();
    const unsigned status = static_cast<unsigned>(anim.status) & 0xFFu;  // clip index << 1 | running
    const int frame = g_animInspectKeyframe;
    const char* figure = g_animInspectSlot < 0 ? "Harry" : DbgTrace_CharaName(gs::chara_id(g_animInspectSlot + 1));

    line("ANIMATION - %s", figure != nullptr ? figure : "?");
    line("keyframe %d of %d", frame, g_animInspectKeyframeCount > 0 ? g_animInspectKeyframeCount - 1 : 0);
    // The clip whose keyframes hold the frame looked at (blend entries have no range of their own).
    int holder = -1, first = 0, last = 0;
    for (int index = 0; index < gs::kHarryBaseAnims && holder < 0; ++index) {
        if (gs::harry_anim_range(index, &first, &last) && frame >= first && frame <= last) holder = index;
    }
    if (holder >= 0) {
        line("inside clip %d: %d..%d", holder, first, last);
    } else {
        line("between clips");
    }
    if (g_animInspectLooping) {
        line("looping %d..%d", g_animInspectLoopStart, g_animInspectLoopEnd);
    } else {
        line("held still");
    }
    line("running clip %d%s", static_cast<int>(status >> 1), (status & 1u) != 0 ? "" : " (idle)");
    line("state %d.%d, flags %X, top %d", anim.control, anim.step, static_cast<unsigned>(anim.flags), anim.upper_body);
    line("%s %s step   %s clip", key(sh::input::DevAction::AnimStepBack), key(sh::input::DevAction::AnimStepForward),
         key(sh::input::DevAction::AnimNextClip));
    line("%s figure   %s loop", key(sh::input::DevAction::AnimNextFigure), key(sh::input::DevAction::AnimLoop));
}

// The debug menu key (key_debug_menu, F10 by default; pad_debug_menu is unbound by default) opens DEBUG
// OPTIONS or closes it. It is not a debug control: allow_debug_controls does not gate it.
void DebugOverlay::debug_menu_key(const bool* keys) {
    if (menu_binds_seen_ != g_bindsGeneration + 1) {  // the controls panel rebinds it
        menu_key_ = SDL_GetScancodeFromName(sh::config::settings().keyDebugMenu);
        menu_pad_button_ = sh::config::settings().padDebugMenu[0] != '\0'
                               ? sh::input::lookup_controller_bind(sh::config::settings().padDebugMenu, -1)
                               : -1;
        menu_binds_seen_ = g_bindsGeneration + 1;
    }

    // Ctrl chords belong to the console and the editors.
    const bool chord = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
    const bool key = menu_edge_.pressed(menu_key_ != SDL_SCANCODE_UNKNOWN && keys[menu_key_]) && !chord;
    // The pad query is already a click, so it is asked every frame, apart from the key's own edge.
    const bool pad = menu_pad_button_ >= 0 && PC_RawControllerButtonClicked(menu_pad_button_) != 0;
    if (!key && !pad) return;

    const gs::GameState state = gs::game_state();
    const bool reachable = state == gs::GameState::InGame || state == gs::GameState::MainMenu;
    // An attract demo plays recorded input into the same controller the menu reads.
    if (g_consoleTyping || !reachable || gs::demo_active() || sh::ui::bindings_screen().is_open()) return;

    // The player turns the debug menu on in Options > Interface; an open panel always closes.
    if (sh::config::settings().debugOptions != 0 || Pc_DebugMenu_IsOpen()) {
        Pc_DebugMenu_Request();
    } else {
        SH_ECHO("The debug menu is off; turn it on in Options > Interface > Debug Options");
    }
}

bool DebugOverlay::exit_bind_down(const bool* keys) const {
    const char* name = sh::config::settings().keyExitGame;
    if (name == nullptr || name[0] == '\0') return false;
    // An open console owns the keyboard and the wheel (the wheel scrolls its text).
    if (ShConsole_IsOpen()) return false;
    if (SDL_strcasecmp(name, "MouseWheelUp") == 0) return sh::input::wheel().upFrames != 0;
    if (SDL_strcasecmp(name, "MouseWheelDown") == 0) return sh::input::wheel().downFrames != 0;
    const SDL_Scancode key = SDL_GetScancodeFromName(name);
    return key != SDL_SCANCODE_UNKNOWN && keys[key];
}

// key_exit_game (unbound unless the player names a key): leaves whatever runs. On the title the program ends; in play
// the game goes back to the title. Over the brightness page it backs out of the page the way its own cancel does,
// since that page leaves its calibration bar on screen. Screens that read Escape themselves are left alone.
void DebugOverlay::exit_key(const bool* keys) {
    if (!exit_edge_.pressed(exit_bind_down(keys))) return;
    if (g_consoleTyping || g_PcDebugMenuActive || sh::ui::bindings_screen().is_open()) return;

    const gs::GameState state = gs::game_state();
    if (state == gs::GameState::OptionScreen && gs::options_brightness_open()) {
        sh::render::graphics().calibration_bar = 0;
        gs::sfx_play(gs::sfx::kMenuCancel, 64);
        gs::options_brightness_leave();
        return;
    }
    if (state == gs::GameState::MainMenu) {
        SH_LOG_INFO(CONSOLE, "exit key on the title: the program ends");
        std::exit(0);
    }
    gs::request_warm_reset();
    SH_ECHO("Exit key: back to the title");
}

sh::overlay::TextureId DebugOverlay::pointer_texture() {
    sh::overlay::TextureStore& textures = sh::overlay::overlay().textures();
    if (pointer_texture_ == 0) {
        const PointerImage plain = plain_pointer();
        pointer_texture_ = textures.create(kPointerSize, kPointerSize, sh::overlay::Format::Rgba8,
                                           sh::overlay::Filter::Nearest, plain.data());
    }
    if (!pointer_is_game_art_ && --pointer_retry_ < 0) {
        pointer_retry_ = kPointerRetryFrames;
        std::array<std::uint16_t, kPointerTexelWords * kPointerSize> texels{};
        std::array<std::uint16_t, 16> colours{};
        sh::gpu::read_video_memory(texels.data(), kPointerTexelsX, kPointerTexelsY, kPointerTexelWords, kPointerSize);
        sh::gpu::read_video_memory(colours.data(), kPointerColoursX, kPointerColoursY, 16, 1);
        const PointerImage image = decode_pointer(texels, colours);
        if (is_game_pointer(image)) {
            textures.update(pointer_texture_, kPointerSize, kPointerSize, image.data());
            pointer_is_game_art_ = true;
        }
    }
    return pointer_texture_;
}

void DebugOverlay::panel(sh::overlay::TextureId texture, const sh::overlay::Rect& rect) const {
    sh::overlay::overlay().quad(sh::overlay::Space::Picture, rect, {1.0f, 1.0f, 1.0f, 1.0f}, texture);
}

void DebugOverlay::draw() {
    DbgTrace_FramePresented();
    // The post-process runs right after this hook and grades only frames that draw the 3D world.
    sh::render::graphics().scene_frame =
        gs::game_state() == gs::GameState::InGame || gs::game_state() == gs::GameState::MapEvent;

    // Bottom to top: the game's own panels, the tools, the pointers, the console.
    sh::screens::draw_veil_credits();
    sh::screens::draw_slideshow();
    sh::screens::draw_drawn_map();
    if (const auto coop = sh::coop::link().draw_overlay) coop();
    for (void (*drawer)() : overlay_drawers()) drawer();
    if (const auto chat = sh::coop::comms().menu_overlay) chat();  // over the menu's portraits and bars
    if (sh::dump::overlay_hidden_for_shot()) return;
    sh::freecam::draw_fly_panel();
    sh::hud::draw_fps_counter();
    if (sh::devtools::tool_mode().draw) sh::devtools::tool_mode().draw();
    sh::input::touch::draw();
    sh::input::mouse_pointer().draw();
    ConsoleHost_Render();

    // The menus' pointer is off while the console is open: the console's own is drawn here.
    const bool pointer = ConsoleHost_PointerVisible() != 0;
    const bool inspector = g_animInspectOn != 0 && !inspector_lines_.empty();
    toast_.prune(static_cast<std::uint32_t>(SDL_GetTicks()));
    // The paper map fills the game's screen: read, not pressed, so a toast covers its edge rather than a button.
    if (gs::game_state() == gs::GameState::PaperMapScreen) {
        KeepOut map;
        map.weight = kReadWeight;
        if (sh::input::screen_to_window(0.0f, 0.0f, &map.x0, &map.y0) &&
            sh::input::screen_to_window(1.0f, 1.0f, &map.x1, &map.y1))
            keep_toasts_off(map);
    }
    // What this frame showed that can be pressed: taken every frame, so none of it stays for a later one.
    std::vector<KeepOut> keep_out = take_toast_keep_outs();
    const bool toasts = !ShConsole_IsOpen() && !toast_.toasts().empty();
    if (!pointer && !inspector && !toasts) return;

    sh::overlay::Overlay& overlay = sh::overlay::overlay();
    const sh::overlay::Frame& frame = overlay.frame();
    if (!frame.valid()) return;
    const PictureSquare square{frame.picture.w, frame.picture.h};

    if (inspector_texture_ == 0) {
        inspector_texture_ = overlay.textures().create(inspector_panel_.width(), inspector_panel_.height(),
                                                       sh::overlay::Format::Rgba8, sh::overlay::Filter::Nearest,
                                                       nullptr);
    }

    if (pointer) {
        // The same mapping as the console's hit test, so the arrow's tip is the point that gets picked.
        int window_x = 0, window_y = 0;
        float x = 0.0f, y = 0.0f;
        Sh_MouseState(&window_x, &window_y);
        sh::gpu::window_to_overlay(window_x, window_y, &x, &y);
        const float left = -1.0f + 2.0f * (x - frame.picture.x) / square.width;
        const float top = 1.0f - 2.0f * (y - frame.picture.y) / square.height;
        panel(pointer_texture(), square.rect(left, top, left + square.span_x(kPointerSize),
                                             top - square.span_y(kPointerSize)));
    }

    if (inspector) {  // bottom-left corner, clear of the console's toasts at the top
        inspector_panel_.draw(inspector_lines_, kInspectorInk);
        overlay.textures().update(inspector_texture_, inspector_panel_.width(), inspector_panel_.height(),
                                  inspector_panel_.rgba());
        const float right = -1.0f + square.span_x(inspector_panel_.width() * kPanelScale);
        const float top = -1.0f + square.span_y(inspector_panel_.height() * kPanelScale);
        panel(inspector_texture_, square.rect(-1.0f, top, right, -1.0f));
    }

    if (toasts) draw_toasts(toast_.toasts(), std::move(keep_out), static_cast<std::uint32_t>(SDL_GetTicks()));
}

}  // namespace

void overlay_update() { instance().update(); }

void overlay_draw() { instance().draw(); }

void add_overlay_drawer(void (*draw)()) {
    auto& list = overlay_drawers();
    if (std::find(list.begin(), list.end(), draw) == list.end()) list.push_back(draw);
}

void print_command_line(sh::console::Output& out, std::string_view line) {
    instance().flush_log();
    out.print(sh::console::Level::Plain, line);
}

void console_print(const char* line) {
    instance().flush_log();
    ConsoleHost_PushLine(line, 0);
}

void console_notice(const char* line) {
    instance().flush_log();
    ConsoleHost_PushLine(line, SH_LOGLV_INFO);
    instance().notice(line);
}

void show_toast(const char* text, ToastKind kind) {
    if (text != nullptr) instance().notice(text, kind);
}

bool show_toast(Toast toast) { return instance().post(std::move(toast)); }

}  // namespace sh::debug
