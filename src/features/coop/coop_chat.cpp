// SPDX-License-Identifier: GPL-3.0-or-later
//
// The text chat of a multiplayer session (docs/coop/api.md, section 4): the chat key opens a
// line over the running game (the system's keyboard on a phone), Enter sends it, Escape lets it go. The lines of
// everyone show a few seconds in the lower left corner, each with its sender's name in his character's colour, and
// the last ones again while typing. The lobby has the same line and lines over the Multiplayer screen (its Chat
// button or the chat key), with the whole history above the line while it is open. A line is plain text: what a partner sends is cleaned of control characters and
// drawn as it is.
#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <optional>

#include "engine/config/pc_config.h"
#include "engine/coop/comms_link.h"
#include "engine/debug/console_host.h"
#include "engine/game_state/game_state.h"
#include "engine/input/input_actions.h"
#include "engine/log/sh_log.h"
#include "engine/menu/screen_keyboard.h"
#include "engine/platform/host_state.h"
#include "features/coop/coop_comms.h"
#include "features/coop/coop_comms_parts.h"
#include "features/coop/coop_session.h"
#include "features/hud/overlay_text.h"
#include "i18n/localization.h"
#include "input/pad.h"
#include "input/pc_actions.h"
#include "input/touch/touch_controls.h"
#include "net/protocol/messages.h"
#include "net/session/net_session.h"
#include "platform/sh_platform.h"
#include "render/overlay/overlay.h"
#include "ui/menu/menu_view.h"
#include "ui/menu/nm_draw.h"
#include "ui/menu/pc_debug_menu.h"
#include "ui/menu/screen_keyboard_host.h"

namespace sh::features::coop {

namespace {

namespace gs = sh::game_state;

constexpr std::uint64_t kShownMs = 9000;  // a line stays this long
constexpr std::uint64_t kFadeMs = 1500;   // and fades over its last part
constexpr std::size_t kKept = 100;        // lines kept to show again while typing (the lobby shows them all)
constexpr std::size_t kShown = 6;         // lines on screen at most
constexpr std::size_t kShownTyping = 10;
constexpr std::size_t kLobbyFeedRows = 3;  // the lobby's newest rows, in the band above its buttons
constexpr std::size_t kShownOverKeyboard = 5;  // rows above a phone's keyboard, which takes half the screen

struct Line {
    int player = 0;
    std::string name;
    std::string character;
    std::string text;
    std::uint64_t at_ms = 0;
};

// The keys that edit the line, each repeating while held (the system's own repeat reaches only the typed text).
constexpr std::array<SDL_Scancode, 9> kEditKeys = {SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_HOME,
                                                   SDL_SCANCODE_END,  SDL_SCANCODE_DELETE, SDL_SCANCODE_A,
                                                   SDL_SCANCODE_C,    SDL_SCANCODE_V,      SDL_SCANCODE_X};
constexpr std::uint64_t kRepeatDelayMs = 400;
constexpr std::uint64_t kRepeatEveryMs = 35;

struct KeyRepeat {
    std::uint32_t presses = 0;
    std::uint64_t next_ms = 0;
};

struct State {
    bool attached = false;
    bool typing = false;
    bool keys_held = false;  // the keys that closed the line are still down: they stay away from the game
    ChatEdit line{net::kChatMax};
    std::size_t view_from = 0;  // the first byte of the line shown: the field follows the caret along a long line
    std::array<KeyRepeat, kEditKeys.size()> edit_keys{};
    bool pointer_was_down = false;  // the mouse or a finger as the pointer (the phone's Paste button)
    float paste_x0 = 0.f, paste_y0 = 0.f, paste_x1 = 0.f, paste_y1 = 0.f;  // the Paste button drawn last
    std::deque<Line> lines;
    sh::input::TextInputHandler previous_handler = nullptr;
    bool chat_key_was = false;
    std::uint32_t chat_presses = 0;
    std::uint32_t enter_presses = 0, escape_presses = 0;
    std::uint64_t opened_ms = 0;
    std::optional<sh::menu::ScreenKeyboard> keyboard;  // a line opened from the pad is typed on the menus' keyboard
    sh::menu::PadKeyReader pad_keys;
    std::size_t scrolled = 0;  // the lobby's history: rows scrolled back from the newest (Page Up, Page Down)
    std::uint32_t page_up = 0, page_down = 0;
};

State& st() {
    static State s;
    return s;
}

std::uint64_t now_ms() { return SDL_GetTicks(); }

bool ctrl_held() { return (SDL_GetModState() & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0; }
bool shift_held() { return (SDL_GetModState() & SDL_KMOD_SHIFT) != 0; }

void on_text(const char* text) {
    State& s = st();
    if (!s.typing) return;
    if (text == nullptr) {
        s.line.erase_back(ctrl_held());
        return;
    }
    s.line.insert(text);
}

void paste() {
    State& s = st();
    if (!SDL_HasClipboardText()) return;
    char* text = SDL_GetClipboardText();
    if (text == nullptr) return;
    s.line.insert(text);
    SDL_free(text);
}

void copy_selection() {
    const State& s = st();
    if (s.line.has_selection()) SDL_SetClipboardText(s.line.selection().c_str());
}

bool key_down(SDL_Scancode sc) {
    int n = 0;
    const bool* keys = SDL_GetKeyboardState(&n);
    return keys != nullptr && sc > SDL_SCANCODE_UNKNOWN && sc < n && keys[sc];
}

// The chat key, the chat button of a controller or a tap of the touch screen's chat button: true on the press.
bool chat_pressed() {
    State& s = st();
    const sh::config::Settings& c = sh::config::settings();
    bool down = false;
    bool tapped = false;  // down and up again since the last frame
    if (!sh::input::is_unbound(c.keyCoopChat)) {
        const SDL_Scancode sc = SDL_GetScancodeFromName(c.keyCoopChat);
        down = key_down(sc);
        const std::uint32_t presses = sh::input::key_presses(sc);
        tapped = presses != s.chat_presses && !down;
        s.chat_presses = presses;
    }
    if (!sh::input::is_unbound(c.padCoopChat)) {
        const int bind = sh::input::lookup_controller_bind(c.padCoopChat, -1);
        down = down || (bind >= 0 && sh::input::controller_bind_held(bind));
    }
    down = down || (PcActions_TouchActions() >> static_cast<int>(sh::input::Action::CoopChat) & 1u) != 0;
    const bool pressed = (down && !s.chat_key_was) || tapped;
    s.chat_key_was = down;
    return pressed;
}

// The edit key `index` went down since the last frame, or is held past the repeat delay.
bool key_fires(std::size_t index, std::uint64_t now) {
    KeyRepeat& r = st().edit_keys[index];
    const SDL_Scancode sc = kEditKeys[index];
    const std::uint32_t presses = sh::input::key_presses(sc);
    if (presses != r.presses) {
        r.presses = presses;
        r.next_ms = now + kRepeatDelayMs;
        return true;
    }
    if (!key_down(sc) || now < r.next_ms) return false;
    r.next_ms = now + kRepeatEveryMs;
    return true;
}

// The line's editing keys of this frame: the caret by character (Ctrl: by word), Home, End, Delete, with Shift a
// selection; Ctrl+A, C, X and V.
void edit_frame() {
    State& s = st();
    const std::uint64_t now = now_ms();
    const bool ctrl = ctrl_held(), shift = shift_held();
    for (std::size_t i = 0; i < kEditKeys.size(); ++i) {
        if (!key_fires(i, now)) continue;
        switch (kEditKeys[i]) {
            case SDL_SCANCODE_LEFT: s.line.move(-1, ctrl, shift); break;
            case SDL_SCANCODE_RIGHT: s.line.move(1, ctrl, shift); break;
            case SDL_SCANCODE_HOME: s.line.home(shift); break;
            case SDL_SCANCODE_END: s.line.end(shift); break;
            case SDL_SCANCODE_DELETE: s.line.erase_forward(ctrl); break;
            case SDL_SCANCODE_A:
                if (ctrl) s.line.select_all();
                break;
            case SDL_SCANCODE_C:
                if (ctrl) copy_selection();
                break;
            case SDL_SCANCODE_X:
                if (ctrl && s.line.has_selection()) {
                    copy_selection();
                    s.line.erase_back(false);
                }
                break;
            case SDL_SCANCODE_V:
                if (ctrl) paste();
                break;
            default: break;
        }
    }
    // The Paste button of a touch screen's field: a tap (the finger as the pointer) on it.
    int wx = 0, wy = 0;
    const bool down = (Sh_MouseState(&wx, &wy) & SDL_BUTTON_LMASK) != 0;
    if (down && !s.pointer_was_down && s.paste_x1 > s.paste_x0 && g_window != nullptr) {
        int ww = 0, wh = 0;
        SDL_GetWindowSize(g_window, &ww, &wh);
        const sh::overlay::Overlay& o = sh::overlay::overlay();
        if (ww > 0 && wh > 0) {
            const float x = static_cast<float>(wx) * o.width() / static_cast<float>(ww);
            const float y = static_cast<float>(wy) * o.height() / static_cast<float>(wh);
            if (x >= s.paste_x0 && x <= s.paste_x1 && y >= s.paste_y0 && y <= s.paste_y1) paste();
        }
    }
    s.pointer_was_down = down;
}

bool closing_keys_down() {
    // The pad's buttons that close the on-screen keyboard's line count too: the game would take B (or A) still held
    // as its own press.
    return key_down(SDL_SCANCODE_RETURN) || key_down(SDL_SCANCODE_KP_ENTER) || key_down(SDL_SCANCODE_ESCAPE) ||
           key_down(SDL_SCANCODE_AC_BACK) || sh::input::controller_bind_held(SDL_GAMEPAD_BUTTON_SOUTH) ||
           sh::input::controller_bind_held(SDL_GAMEPAD_BUTTON_EAST) ||
           sh::input::controller_bind_held(SDL_GAMEPAD_BUTTON_START);
}

void open_line() {
    State& s = st();
    s.typing = true;
    s.line.clear();
    s.view_from = 0;
    for (std::size_t i = 0; i < kEditKeys.size(); ++i) s.edit_keys[i].presses = sh::input::key_presses(kEditKeys[i]);
    s.pointer_was_down = true;  // the tap that opened the line is not a press of its Paste button
    s.paste_x0 = s.paste_x1 = 0.f;
    s.opened_ms = now_ms();
    s.scrolled = 0;
    s.page_up = sh::input::key_presses(SDL_SCANCODE_PAGEUP);
    s.page_down = sh::input::key_presses(SDL_SCANCODE_PAGEDOWN);
    s.enter_presses = sh::input::key_presses(SDL_SCANCODE_RETURN) + sh::input::key_presses(SDL_SCANCODE_KP_ENTER);
    s.escape_presses = sh::input::key_presses(SDL_SCANCODE_ESCAPE) + sh::input::key_presses(SDL_SCANCODE_AC_BACK);
    SH_LOG_INFO(NET, "[COOP] chat: the line opened");
    s.keyboard.reset();
    if (sh::menu::pad_wants_keyboard() && !sh::menu::keyboard_layouts().empty()) {
        s.keyboard.emplace(sh::menu::keyboard_layouts());
    }
    s.previous_handler = sh::input::text_input_handler();
    sh::input::set_text_input_handler(&on_text);
    sh::input::set_keyboard_taken(true);
    if (g_window != nullptr) SDL_StartTextInput(g_window);
    sh::coop::comms().holds_screen = true;
}

void close_line() {
    State& s = st();
    if (!s.typing) return;
    s.typing = false;
    s.line.clear();
    if (s.keyboard) sh::ui::nm::keep_text_unfiltered(false);
    s.keyboard.reset();
    sh::input::set_text_input_handler(s.previous_handler);
    s.previous_handler = nullptr;
    if (g_window != nullptr) SDL_StopTextInput(g_window);
    s.keys_held = true;  // the keyboard stays taken until Enter or Escape is let go
    sh::coop::comms().holds_screen = pause_open();
}

bool can_open() {
    return gs::game_state() == gs::GameState::InGame && gs::sys_state() == gs::SysState::Gameplay && !pause_open();
}

// The lobby's chat: a session waits in its lobby, over the title (no game is played, nothing is attached).
bool lobby_chat() {
    return !st().attached && session().in_lobby() && gs::game_state() == gs::GameState::MainMenu;
}

}  // namespace

void chat_attach() {
    State& s = st();
    s.attached = true;
    s.chat_key_was = true;  // a key held as the game starts is not a press
    sh::coop::comms().chat_button = true;
}

void chat_detach() {
    State& s = st();
    if (!s.attached) return;
    close_line();
    s.keys_held = false;
    sh::input::set_keyboard_taken(false);
    s.lines.clear();
    s.attached = false;
    sh::coop::comms().chat_button = false;
}

bool chat_typing() { return st().typing; }


void chat_frame(std::uint64_t /*now*/) {
    State& s = st();
    if (!s.attached) return;
    // A screen that took the game away (a map change, a cutscene, the console) takes the line along.
    if (s.typing && (gs::game_state() != gs::GameState::InGame || ShConsole_IsOpen() != 0)) close_line();
    if (s.keys_held && !closing_keys_down()) {
        s.keys_held = false;
        if (!s.typing) sh::input::set_keyboard_taken(false);
    }
    sh::coop::comms().chat_button = gs::game_state() == gs::GameState::InGame;
}

namespace {

// The on-screen keyboard's frame: what it typed goes into the line; it keeps (`enter`) or drops (`escape`) it.
void keyboard_frame(bool& enter, bool& escape) {
    State& s = st();
    const sh::menu::PadKeys keys = s.pad_keys.read();
    if (!s.keyboard) return;
    const sh::ui::nm::Input in = sh::ui::nm::read_input();
    sh::menu::KeyboardInput k;
    k.up = in.up != 0;
    k.down = in.down != 0;
    // The keyboard is not mirrored: the keys lie as on any keyboard.
    k.left = (in.mirrored ? in.right : in.left) != 0;
    k.right = (in.mirrored ? in.left : in.right) != 0;
    k.press = keys.press;
    k.cancel = keys.cancel;
    k.erase = keys.erase;
    k.space = keys.space;
    k.shift = keys.shift;
    k.layout = keys.layout;
    k.accept = keys.accept;
    const sh::menu::KeyboardResult r = s.keyboard->update(k);
    for (int i = 0; i < r.erase; ++i) s.line.erase_back(false);
    if (!r.typed.empty()) s.line.insert(r.typed);
    enter = enter || r.accept;
    escape = escape || r.cancel;
}

}  // namespace

void chat_keyboard_draw() {
    State& s = st();
    if (!s.attached || !s.typing || !s.keyboard || gs::game_state() != gs::GameState::InGame) return;
    sh::ui::nm::keep_text_unfiltered(true);
    sh::menu::MenuCanvas& canvas = sh::menu::nm_canvas();
    canvas.veil();
    sh::menu::draw_screen_keyboard(canvas, *s.keyboard, "ui.coop.lobby.chat", s.line.text(), false,
                                   sh::menu::Span{0, 320});
    canvas.set_full_scale(4096);
}

namespace {

// The input step of an open line (or one the chat key opens when `may_open`): true while it takes the keys.
bool line_input(bool may_open) {
    State& s = st();
    if (!s.typing) {
        s.pad_keys.read();
        if (chat_pressed() && may_open) {
            open_line();
            return true;
        }
        return s.keys_held;
    }
    // Counted presses, not the keys' state: a phone's keyboard sends Enter down and up within one frame.
    const std::uint32_t enters =
        sh::input::key_presses(SDL_SCANCODE_RETURN) + sh::input::key_presses(SDL_SCANCODE_KP_ENTER);
    const std::uint32_t escapes =
        sh::input::key_presses(SDL_SCANCODE_ESCAPE) + sh::input::key_presses(SDL_SCANCODE_AC_BACK);
    bool enter = enters != s.enter_presses;
    bool escape = escapes != s.escape_presses;
    s.enter_presses = enters;
    s.escape_presses = escapes;
    keyboard_frame(enter, escape);
    if (!enter && !escape) edit_frame();
    if (enter) {
        const std::string text = s.line.text();
        close_line();
        if (!text.empty()) {
            const Result<void> r = session().say(text);
            if (!r) SH_LOG_WARN(NET, "[COOP] chat: %s", r.error().c_str());
        }
    } else if (escape) {
        close_line();
    }
    chat_pressed();  // its state follows, so the key that opened the line does not open it again
    return true;
}

}  // namespace

bool chat_take_input() {
    if (!st().attached) return false;
    return line_input(can_open());
}

bool chat_menu_take_input() {
    State& s = st();
    if (!lobby_chat()) {
        // The lobby went (the game started, the session ended) with the line open.
        if (!s.attached && s.typing) close_line();
        if (!s.attached && s.keys_held && !closing_keys_down()) {
            s.keys_held = false;
            sh::input::set_keyboard_taken(false);
        }
        return false;
    }
    if (s.keys_held && !closing_keys_down()) {
        s.keys_held = false;
        if (!s.typing) sh::input::set_keyboard_taken(false);
    }
    if (s.typing) {
        // Page Up and Page Down scroll the history back and forth.
        const std::uint32_t up = sh::input::key_presses(SDL_SCANCODE_PAGEUP);
        const std::uint32_t down = sh::input::key_presses(SDL_SCANCODE_PAGEDOWN);
        s.scrolled += 5 * (up - s.page_up);
        const std::size_t back = 5 * (down - s.page_down);
        s.scrolled = s.scrolled > back ? s.scrolled - back : 0;
        s.page_up = up;
        s.page_down = down;
    }
    return line_input(true);
}

void chat_show(int player, const std::string& text) {
    State& s = st();
    Line l;
    l.player = player;
    l.name = session().name_of(player);
    l.character = session().character_of(player);
    l.text = clean_chat_text(text, net::kChatMax);
    l.at_ms = now_ms();
    if (l.text.empty()) return;
    // GAME, not NET: what players wrote stays out of the network file and the ring written at a disconnect.
    SH_LOG_INFO(GAME, "[COOP] chat %s: %s", l.name.c_str(), l.text.c_str());
    s.lines.push_back(std::move(l));
    while (s.lines.size() > kKept) s.lines.pop_front();
}

namespace {

// The lines and the line being typed; `lobby`: over the Multiplayer screen, where an open line shows the whole
// history above it (as many rows as the screen has, scrolled back by Page Up) over a dimmed page.
void draw_lines(bool lobby) {
    State& s = st();
    sh::overlay::Overlay& o = sh::overlay::overlay();
    const float w = o.width(), h = o.height();
    if (w <= 0.f || h <= 0.f) return;
    const float px = std::max(11.f, h / 44.f);
    const float pitch = px * 1.3f;
    const float left = px * 0.8f;
    const float max_w = w * 0.46f;
    const std::uint64_t now = now_ms();
    sh::hud::OverlayText& text = sh::hud::overlay_text();
    // The boxes keep one padding on every side, measured to the capitals' ink: the text looks centred in them.
    const sh::hud::InkBand cap = text.cap_band(px);
    const float pad = std::round(px * 0.5f);

    // The lines to show, newest last, each cut into rows that fit.
    struct Row {
        std::string name;  // only the first row of a line
        std::string text;
        sh::overlay::Color colour;
        float alpha = 1.f;
    };
    std::vector<Row> rows;
    const bool keyboard = s.typing && g_window != nullptr && SDL_ScreenKeyboardShown(g_window);
    const std::size_t limit = keyboard ? kShownOverKeyboard : s.typing ? (lobby ? kKept : kShownTyping) : kShown;
    // Above the game's own messages and the partners' notices; while a phone's keyboard covers the lower half, at
    // the top under the list of partners, so the line being typed stays in sight. In the lobby the free band between
    // the menu's description line and its buttons: the newest lines there cover none of the page, and the line being
    // typed sits there under its history.
    const float lowest = !lobby ? h * 0.74f : s.typing && !keyboard ? h * 0.83f : h * 0.90f;
    // The lobby's history fills the screen from its top; the rest is scrolled to.
    std::size_t room_rows = 9999;
    if (lobby && s.typing && !keyboard) {
        room_rows = static_cast<std::size_t>(std::max(1.f, (lowest - h * 0.06f) / pitch));
    } else if (lobby && !s.typing) {
        room_rows = kLobbyFeedRows;
        s.scrolled = 0;
    }
    std::size_t taken = 0;
    for (auto it = s.lines.rbegin(); it != s.lines.rend() && taken < limit; ++it, ++taken) {
        const std::uint64_t age = now - it->at_ms;
        float alpha = 1.f;
        if (!s.typing) {
            if (age >= kShownMs) break;
            if (age > kShownMs - kFadeMs) alpha = static_cast<float>(kShownMs - age) / static_cast<float>(kFadeMs);
        }
        const std::string name = it->name + ":";
        const float name_w = text.measure(name + " ", px).width;
        std::vector<std::string> wrapped = text.wrap(it->text, px, std::max(max_w - name_w, max_w * 0.4f));
        if (wrapped.empty()) wrapped.push_back(it->text);
        std::vector<Row> line_rows;
        for (std::size_t k = 0; k < wrapped.size(); ++k) {
            line_rows.push_back(
                {k == 0 ? name : std::string(), wrapped[k], character_colour(it->character, 1.f), alpha});
        }
        rows.insert(rows.begin(), line_rows.begin(), line_rows.end());
    }
    if (rows.size() > room_rows) {
        // The newest rows that fit, `scrolled` rows back (never past the oldest).
        s.scrolled = std::min(s.scrolled, rows.size() - room_rows);
        const std::size_t end = rows.size() - s.scrolled;
        rows = std::vector<Row>(rows.begin() + static_cast<std::ptrdiff_t>(end - room_rows),
                                rows.begin() + static_cast<std::ptrdiff_t>(end));
    } else {
        s.scrolled = 0;
    }
    if (lobby && s.typing) {
        // The page under the history steps back, so the lines read as the one thing in front.
        o.rect(sh::overlay::Space::Picture, {0.f, 0.f, w, h}, {0.f, 0.f, 0.f, 0.85f});
    }

    const float bottom = keyboard ? h * 0.12f + pitch * static_cast<float>(rows.size()) : lowest;
    float y = bottom - pitch * static_cast<float>(rows.size());
    if (lobby && s.typing && !keyboard) {
        // A band the width of the screen behind the history and the line: the page's description under them is hidden.
        const float top = std::min(y, bottom) + cap.top - pad;
        o.rect(sh::overlay::Space::Picture, {0.f, top, w, h * 0.905f - top}, {0.f, 0.f, 0.f, 0.8f});
    }
    if (!rows.empty()) {
        float widest = 0.f;
        for (const Row& r : rows) {
            const float nw = r.name.empty() ? 0.f : text.measure(r.name + " ", px).width;
            widest = std::max(widest, nw + text.measure(r.text, px).width);
        }
        float alpha = 0.f;
        for (const Row& r : rows) alpha = std::max(alpha, r.alpha);
        const float ink = pitch * static_cast<float>(rows.size() - 1) + cap.height;
        o.rect(sh::overlay::Space::Picture, {left - pad, y + cap.top - pad, widest + 2.f * pad, ink + 2.f * pad},
               {0.f, 0.f, 0.f, (lobby ? 0.7f : 0.45f) * alpha});
    }
    float name_w = 0.f;
    for (const Row& r : rows) {
        float x = left;
        if (!r.name.empty()) {
            sh::overlay::Color c = r.colour;
            c.a = r.alpha;
            x += text.draw(r.name, px, x, y, c);
            name_w = x - left + text.measure(" ", px).width;
            x = left + name_w;
        } else {
            x = left + name_w;
        }
        text.draw(r.text, px, x, y, {0.92f, 0.92f, 0.92f, r.alpha});
        y += pitch;
    }

    if (!s.typing) return;
    // The line being typed, under the others, with its selection and caret.
    const float ly = bottom + px * 0.5f;
    const std::string prompt = sh::i18n::ui_text("ui.coop.chat.prompt");
    const bool caret = (now / 500) % 2 == 0;
    const float field_w = max_w + px;
    const float field_top = ly + cap.top - pad, field_h = cap.height + 2.f * pad;
    o.rect(sh::overlay::Space::Picture, {left - pad, field_top, field_w, field_h}, {0.f, 0.f, 0.f, 0.65f});
    o.rect(sh::overlay::Space::Picture, {left - pad, field_top + field_h, field_w, std::max(1.f, px * 0.08f)},
           {0.85f, 0.72f, 0.35f, 0.9f});
    float x = left + text.draw(prompt, px, left, ly, {0.85f, 0.72f, 0.35f, 1.f});
    x += text.measure(" ", px).width;
    // A touch screen's field has a Paste button at its end (a phone's keyboard may have no paste of its own).
    float right = left + field_w - px;
    s.paste_x0 = s.paste_x1 = 0.f;
    if (sh::input::touch::controls_enabled()) {
        const std::string label = sh::i18n::ui_text("ui.coop.chat.paste");
        const float lw = text.measure(label, px * 0.85f).width;
        const sh::hud::InkBand small = text.cap_band(px * 0.85f);
        const float inset = std::round(pad * 0.4f);
        const float bx1 = left - pad + field_w - inset, bx0 = bx1 - lw - 2.f * pad;
        const float by0 = field_top + inset, by1 = field_top + field_h - inset;
        o.rect(sh::overlay::Space::Picture, {bx0, by0, bx1 - bx0, by1 - by0}, {0.85f, 0.72f, 0.35f, 0.35f});
        text.draw(label, px * 0.85f, bx0 + pad, std::round((by0 + by1 - small.height) * 0.5f - small.top),
                  {1.f, 1.f, 1.f, 1.f});
        // A finger's target: the button and a margin round it.
        s.paste_x0 = bx0 - px * 0.5f;
        s.paste_x1 = bx1 + px * 0.5f;
        s.paste_y0 = by0 - px;
        s.paste_y1 = by1 + px;
        right = bx0 - px * 0.4f;
    }
    const float room = std::max(px, right - x);
    // The part of a long line shown keeps the caret in sight.
    const std::string& line = s.line.text();
    const std::size_t caret_at = s.line.caret();
    if (s.view_from > caret_at) s.view_from = caret_at;
    const auto width = [&](std::size_t from, std::size_t to) {
        return to > from ? text.measure(line.substr(from, to - from), px).width : 0.f;
    };
    const auto next = [&](std::size_t at) {
        ++at;
        while (at < line.size() && (static_cast<unsigned char>(line[at]) & 0xC0) == 0x80) ++at;
        return at;
    };
    while (s.view_from < caret_at && width(s.view_from, caret_at) > room) s.view_from = next(s.view_from);
    std::size_t shown_end = s.view_from;
    while (shown_end < line.size() && width(s.view_from, next(shown_end)) <= room) shown_end = next(shown_end);
    const std::size_t sel_a = std::clamp(std::min(caret_at, s.line.anchor()), s.view_from, shown_end);
    const std::size_t sel_b = std::clamp(std::max(caret_at, s.line.anchor()), s.view_from, shown_end);
    if (sel_b > sel_a) {
        const float sx = x + width(s.view_from, sel_a);
        o.rect(sh::overlay::Space::Picture, {sx, field_top + pad * 0.5f, width(sel_a, sel_b), field_h - pad},
               {0.35f, 0.5f, 0.85f, 0.75f});
    }
    if (shown_end > s.view_from) {
        text.draw(line.substr(s.view_from, shown_end - s.view_from), px, x, ly, {1.f, 1.f, 1.f, 1.f});
    }
    if (caret) {
        o.rect(sh::overlay::Space::Picture,
               {x + width(s.view_from, caret_at) + 1.f, field_top + pad * 0.5f, std::max(1.f, px * 0.1f), field_h - pad},
               {1.f, 1.f, 1.f, 0.9f});
    }
    const std::string hint =
        sh::i18n::ui_text(lobby && !s.lines.empty() ? "ui.coop.chat.hint_lobby" : "ui.coop.chat.hint");
    text.draw(hint, px * 0.75f, left, field_top + field_h + pad * 0.5f, {0.75f, 0.75f, 0.75f, 0.85f});
}

}  // namespace

void chat_draw() {
    // The on-screen keyboard shows the line itself, in the middle of the screen (chat_keyboard_draw).
    if (!st().attached || st().keyboard) return;
    draw_lines(false);
}

void chat_menu_overlay() {
    if (!lobby_chat() || st().keyboard || Pc_DebugMenu_IsOpen() == 0) return;
    draw_lines(true);
}

bool chat_menu_typing() { return lobby_chat() && st().typing; }

void chat_menu_canvas() {
    State& s = st();
    if (!lobby_chat()) return;
    if (s.typing && s.keyboard) {
        sh::ui::nm::keep_text_unfiltered(true);
        sh::menu::MenuCanvas& canvas = sh::menu::nm_canvas();
        canvas.veil();
        sh::menu::draw_screen_keyboard(canvas, *s.keyboard, "ui.coop.lobby.chat", s.line.text(), false,
                                       sh::menu::Span{0, 320});
        canvas.set_full_scale(4096);
    }
}

// ---- the session's side -------------------------------------------------------------------------------------------

Result<void> Session::say(const std::string& text) {
    // The waiting lobby talks too.
    if (!net_ || (phase_ != Phase::Playing && phase_ != Phase::Hosting && phase_ != Phase::Lobby)) {
        return Result<void>::fail("not in a session");
    }
    net::Chat c;
    c.player = static_cast<std::uint8_t>(local_index_);
    c.text = clean_chat_text(text, net::kChatMax);
    if (c.text.empty()) return Result<void>::fail("nothing to say");
    if (hosting_) {
        net_->broadcast(c, 0);
    } else {
        net_->send(0, c, 0);
    }
    chat_show(local_index_, c.text);
    return Result<void>::ok();
}

Result<void> Session::open_chat() {
    State& s = st();
    if (s.typing) return Result<void>::ok();
    if (s.attached ? !can_open() : !lobby_chat()) return Result<void>::fail("the chat opens in the lobby or the game");
    open_line();
    // The click or the key that opened it is no press of the line's own keys.
    s.chat_key_was = true;
    return Result<void>::ok();
}

bool Session::chat_open() const { return st().typing; }

std::vector<sh::coop::Api::ChatRow> Session::chat_lines() const {
    std::vector<ChatRow> out;
    for (const Line& l : st().lines) out.push_back({l.player, l.name, l.character, l.text});
    return out;
}

void chat_clear() { st().lines.clear(); }

void Session::take_chat(int peer, const net::Chat& c) {
    const int who = hosting_ ? peer : c.player;
    if (hosting_) {
        net::Chat relayed = c;
        relayed.player = static_cast<std::uint8_t>(peer);
        net_->broadcast(relayed, 0, peer);
    }
    if (who == local_index_ || partners_.count(who) == 0) return;
    chat_show(who, c.text);
}

}  // namespace sh::features::coop
