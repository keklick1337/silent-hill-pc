// SPDX-License-Identifier: GPL-3.0-or-later
//
// The text chat of a multiplayer session (docs/coop/api.md, section 4): the chat key opens a
// line over the running game (the system's keyboard on a phone), Enter sends it, Escape lets it go. The lines of
// everyone show a few seconds in the lower left corner, each with its sender's name in his character's colour, and
// the last ones again while typing. A line is plain text: what a partner sends is cleaned of control characters and
// drawn as it is.
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <deque>

#include "engine/config/pc_config.h"
#include "engine/coop/comms_link.h"
#include "engine/debug/console_host.h"
#include "engine/game_state/game_state.h"
#include "engine/input/input_actions.h"
#include "engine/log/sh_log.h"
#include "engine/platform/host_state.h"
#include "features/coop/coop_comms.h"
#include "features/coop/coop_comms_parts.h"
#include "features/coop/coop_session.h"
#include "features/hud/overlay_text.h"
#include "i18n/localization.h"
#include "input/pad.h"
#include "input/pc_actions.h"
#include "net/protocol/messages.h"
#include "net/session/net_session.h"
#include "render/overlay/overlay.h"

namespace sh::features::coop {

namespace {

namespace gs = sh::game_state;

constexpr std::uint64_t kShownMs = 9000;  // a line stays this long
constexpr std::uint64_t kFadeMs = 1500;   // and fades over its last part
constexpr std::size_t kKept = 40;         // lines kept to show again while typing
constexpr std::size_t kShown = 6;         // lines on screen at most
constexpr std::size_t kShownTyping = 10;
constexpr std::size_t kShownOverKeyboard = 5;  // rows above a phone's keyboard, which takes half the screen

struct Line {
    int player = 0;
    std::string name;
    std::string character;
    std::string text;
    std::uint64_t at_ms = 0;
};

struct State {
    bool attached = false;
    bool typing = false;
    bool keys_held = false;  // the keys that closed the line are still down: they stay away from the game
    std::string line;
    std::deque<Line> lines;
    sh::input::TextInputHandler previous_handler = nullptr;
    bool chat_key_was = false;
    std::uint32_t chat_presses = 0;
    std::uint32_t enter_presses = 0, escape_presses = 0;
    std::uint64_t opened_ms = 0;
};

State& st() {
    static State s;
    return s;
}

std::uint64_t now_ms() { return SDL_GetTicks(); }

void on_text(const char* text) {
    State& s = st();
    if (!s.typing) return;
    if (text == nullptr) {
        erase_last_character(s.line);
        return;
    }
    const std::string typed = s.line + text;
    s.line = clean_chat_text(typed, net::kChatMax);
    // The cleaning drops a space at the end, which while typing is only the gap before the next word.
    const bool gap = typed.ends_with(' ') || typed.ends_with('\t') || typed.ends_with("\xE3\x80\x80");
    if (gap && !s.line.empty() && s.line.size() < net::kChatMax) s.line += ' ';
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

bool closing_keys_down() {
    return key_down(SDL_SCANCODE_RETURN) || key_down(SDL_SCANCODE_KP_ENTER) || key_down(SDL_SCANCODE_ESCAPE) ||
           key_down(SDL_SCANCODE_AC_BACK);
}

void open_line() {
    State& s = st();
    s.typing = true;
    s.line.clear();
    s.opened_ms = now_ms();
    s.enter_presses = sh::input::key_presses(SDL_SCANCODE_RETURN) + sh::input::key_presses(SDL_SCANCODE_KP_ENTER);
    s.escape_presses = sh::input::key_presses(SDL_SCANCODE_ESCAPE) + sh::input::key_presses(SDL_SCANCODE_AC_BACK);
    SH_LOG_INFO(GAME, "[COOP] chat: the line opened");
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
    sh::input::set_text_input_handler(s.previous_handler);
    s.previous_handler = nullptr;
    if (g_window != nullptr) SDL_StopTextInput(g_window);
    s.keys_held = true;  // the keyboard stays taken until Enter or Escape is let go
    sh::coop::comms().holds_screen = pause_open();
}

bool can_open() {
    return gs::game_state() == gs::GameState::InGame && gs::sys_state() == gs::SysState::Gameplay && !pause_open();
}

}  // namespace

void chat_attach() {
    State& s = st();
    s.attached = true;
    s.lines.clear();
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

bool chat_take_input() {
    State& s = st();
    if (!s.attached) return false;
    if (!s.typing) {
        if (chat_pressed() && can_open()) {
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
    const bool enter = enters != s.enter_presses;
    const bool escape = escapes != s.escape_presses;
    s.enter_presses = enters;
    s.escape_presses = escapes;
    if (enter) {
        const std::string text = s.line;
        close_line();
        if (!text.empty()) {
            const Result<void> r = session().say(text);
            if (!r) SH_LOG_WARN(GAME, "[COOP] chat: %s", r.error().c_str());
        }
    } else if (escape) {
        close_line();
    }
    chat_pressed();  // its state follows, so the key that opened the line does not open it again
    return true;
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
    SH_LOG_INFO(GAME, "[COOP] chat %s: %s", l.name.c_str(), l.text.c_str());
    s.lines.push_back(std::move(l));
    while (s.lines.size() > kKept) s.lines.pop_front();
}

void chat_draw() {
    State& s = st();
    if (!s.attached) return;
    sh::overlay::Overlay& o = sh::overlay::overlay();
    const float w = o.width(), h = o.height();
    if (w <= 0.f || h <= 0.f) return;
    const float px = std::max(11.f, h / 44.f);
    const float pitch = px * 1.3f;
    const float left = px * 0.8f;
    const float max_w = w * 0.46f;
    const std::uint64_t now = now_ms();
    sh::hud::OverlayText& text = sh::hud::overlay_text();

    // The lines to show, newest last, each cut into rows that fit.
    struct Row {
        std::string name;  // only the first row of a line
        std::string text;
        sh::overlay::Color colour;
        float alpha = 1.f;
    };
    std::vector<Row> rows;
    const bool keyboard = s.typing && g_window != nullptr && SDL_ScreenKeyboardShown(g_window);
    const std::size_t limit = keyboard ? kShownOverKeyboard : s.typing ? kShownTyping : kShown;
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

    // Above the game's own messages and the partners' notices; while a phone's keyboard covers the lower half, at
    // the top under the list of partners, so the line being typed stays in sight.
    const float bottom = keyboard ? h * 0.12f + pitch * static_cast<float>(rows.size()) : h * 0.74f;
    float y = bottom - pitch * static_cast<float>(rows.size());
    if (!rows.empty()) {
        float widest = 0.f;
        for (const Row& r : rows) {
            const float nw = r.name.empty() ? 0.f : text.measure(r.name + " ", px).width;
            widest = std::max(widest, nw + text.measure(r.text, px).width);
        }
        float alpha = 0.f;
        for (const Row& r : rows) alpha = std::max(alpha, r.alpha);
        o.rect(sh::overlay::Space::Picture,
               {left - px * 0.4f, y - px * 0.25f, widest + px * 0.8f, pitch * rows.size() + px * 0.2f},
               {0.f, 0.f, 0.f, 0.45f * alpha});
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
    // The line being typed, under the others, with its caret.
    const float ly = bottom + px * 0.5f;
    const std::string prompt = sh::i18n::ui_text("ui.coop.chat.prompt");
    const bool caret = (now / 500) % 2 == 0;
    const float field_w = max_w + px;
    o.rect(sh::overlay::Space::Picture, {left - px * 0.4f, ly - px * 0.3f, field_w, pitch + px * 0.3f},
           {0.f, 0.f, 0.f, 0.65f});
    o.rect(sh::overlay::Space::Picture, {left - px * 0.4f, ly + pitch - px * 0.05f, field_w, std::max(1.f, px * 0.08f)},
           {0.85f, 0.72f, 0.35f, 0.9f});
    float x = left + text.draw(prompt, px, left, ly, {0.85f, 0.72f, 0.35f, 1.f});
    x += text.measure(" ", px).width;
    const float room = left + field_w - x - px;
    std::string shown = s.line;
    // A long line shows its end, where the typing is.
    while (!shown.empty() && text.measure(shown, px).width > room) {
        std::size_t cut = 1;
        while (cut < shown.size() && (static_cast<unsigned char>(shown[cut]) & 0xC0) == 0x80) ++cut;
        shown.erase(0, cut);
    }
    const float typed = shown.empty() ? 0.f : text.draw(shown, px, x, ly, {1.f, 1.f, 1.f, 1.f});
    if (caret)
        o.rect(sh::overlay::Space::Picture, {x + typed + 1.f, ly + px * 0.1f, std::max(1.f, px * 0.1f), px},
               {1.f, 1.f, 1.f, 0.9f});
    const std::string hint = sh::i18n::ui_text("ui.coop.chat.hint");
    text.draw(hint, px * 0.75f, left, ly + pitch + px * 0.3f, {0.75f, 0.75f, 0.75f, 0.85f});
}

// ---- the session's side -------------------------------------------------------------------------------------------

Result<void> Session::say(const std::string& text) {
    if (!net_ || phase_ != Phase::Playing) return Result<void>::fail("not in a game");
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
