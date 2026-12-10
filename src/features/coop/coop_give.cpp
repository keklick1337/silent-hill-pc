// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Give window of a multiplayer session (docs/coop/rules.md): the inventory's Give row opens it over the
// inventory screen, a box in the middle like the Look window, where the player picks the partner and the count and
// confirms. The window is the menu "multiplayer.give" of gamedata/menus/multiplayer.lua (sh.coop.give_offer,
// give_to); this file only hosts it over the screen: its own controller and view, the pad, the mouse and the touch
// screen taken while it is open (Comms::take_window_input), the inventory standing still under it
// (Link::give_open). The world goes on.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "engine/coop/comms_link.h"
#include "engine/game_state/game_state.h"
#include "engine/log/sh_log.h"
#include "engine/menu/menu_model.h"
#include "features/coop/coop_comms.h"
#include "features/coop/coop_session.h"
#include "input/mouse_pointer.h"
#include "input/pc_actions.h"
#include "ui/menu/menu_view.h"
#include "ui/menu/nm_draw.h"

namespace sh::features::coop {

namespace {

namespace gs = sh::game_state;
namespace sm = sh::menu;

constexpr const char* kGiveMenu = "multiplayer.give";

struct State {
    bool open = false;
    bool opening = false;   // the frame that opened it: its press and pointer act on nothing in it
    bool updating = false;  // inside the controller's update: the page in use is not closed under it
    // Left or Right held on the count (-1, +1; 0 none): since when, and when it steps next.
    int held_dir = 0;
    std::uint64_t held_since_ms = 0;
    std::uint64_t next_step_ms = 0;
};

State& st() {
    static State s;
    return s;
}

// The count held down steps once, again after kRepeatDelayMs, then ever faster: each repeat comes sooner, down to
// one a frame, and after a while several steps a frame.
constexpr std::uint64_t kRepeatDelayMs = 350;
constexpr std::uint64_t kRepeatFirstMs = 120;
constexpr std::uint64_t kRepeatFastestMs = 16;
constexpr std::uint64_t kRepeatBurstMs = 2000;  // held this long: several steps a frame
constexpr int kBigStep = 10;                    // Q / E and the shoulder buttons: ten at once

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

bool on_count(const sm::Controller& c) {
    const std::vector<sm::RowView> rows = c.rows();
    const int sel = c.selection();
    return c.button_selection() < 0 && sel >= 0 && sel < static_cast<int>(rows.size()) &&
           rows[static_cast<std::size_t>(sel)].def != nullptr && rows[static_cast<std::size_t>(sel)].def->id == "count";
}

// How many steps Left / Right held on the count makes this frame (negative: fewer; Right always adds, as the menu's
// own step does in a mirrored layout too); the first press is the menu's own.
int held_steps() {
    State& s = st();
    std::uint32_t held = 0;
    gs::pad_held(&held);
    const bool left = (held & (gs::pad::kDpadLeft | gs::pad::kStickLeft)) != 0;
    const bool right = (held & (gs::pad::kDpadRight | gs::pad::kStickRight)) != 0;
    const int dir = left == right ? 0 : left ? -1 : 1;
    const std::uint64_t now = now_ms();
    if (dir != s.held_dir) {
        s.held_dir = dir;
        s.held_since_ms = now;
        s.next_step_ms = now + kRepeatDelayMs;
        return 0;
    }
    if (dir == 0 || now < s.next_step_ms) return 0;
    const std::uint64_t held_ms = now - s.held_since_ms;
    // Each repeat a little sooner than the last.
    const std::uint64_t since_first = held_ms - kRepeatDelayMs;
    const std::uint64_t gap = std::max<std::uint64_t>(kRepeatFastestMs, kRepeatFirstMs - std::min<std::uint64_t>(
                                                                            kRepeatFirstMs, since_first / 12));
    s.next_step_ms = now + gap;
    int steps = 1;
    if (held_ms > kRepeatBurstMs) steps = static_cast<int>(std::min<std::uint64_t>(5, 1 + (held_ms - kRepeatBurstMs) / 700));
    return dir * steps;
}

sm::Controller& controller() {
    static sm::Controller c(sm::registry());
    return c;
}

sm::MenuView& view() {
    static sm::MenuView v = [] {
        sm::MenuView m(sm::nm_canvas());
        m.set_style(sm::Style::Options);
        m.set_veil(true);
        return m;
    }();
    return v;
}

void sound_for(sm::Event e) {
    switch (e) {
        case sm::Event::Moved:
        case sm::Event::Changed:
            gs::sfx_play(gs::sfx::kMenuMove, 64);
            break;
        case sm::Event::Activated:
        case sm::Event::Entered:
            gs::sfx_play(gs::sfx::kMenuConfirm, 64);
            break;
        case sm::Event::Back:
        case sm::Event::Closed:
        case sm::Event::Refused:
            gs::sfx_play(gs::sfx::kMenuCancel, 64);
            break;
        case sm::Event::None:
            break;
    }
}

void close_window() {
    State& s = st();
    if (!s.open) return;
    s.open = false;
    s.held_dir = 0;
    if (!s.updating && controller().is_open()) controller().close();
    sh::ui::nm::keep_text_unfiltered(false);
    sh::coop::comms().holds_screen = chat_typing() || pause_open();
    sh::coop::comms().take_window_input = nullptr;
    session().close_give();
}

bool take_input() {
    State& s = st();
    if (!s.open) return false;
    sm::Controller& c = controller();
    if (gs::game_state() != gs::GameState::InventoryScreen || !session().playing() || !c.is_open()) {
        close_window();
        return false;
    }
    sh::input::mouse_pointer().show();
    view().fit(c);
    const sh::ui::nm::Input in = sh::ui::nm::read_input();
    sm::MenuInput mi;
    mi.up = in.up;
    mi.down = in.down;
    mi.left = in.left;
    mi.right = in.right;
    mi.mirrored = in.mirrored;
    mi.confirm = in.confirm;
    mi.cancel = in.cancel;
    if (PcActions_TakePauseFromBack() != 0) {
        mi.cancel = true;
        mi.confirm = false;
    }
    // Held on the count: the game's own repeat gives way to the faster and faster one below.
    const bool count = on_count(c) && !c.dropdown_open() && !c.confirm_open();
    const int held = count ? held_steps() : 0;
    if (count && s.held_dir != 0 && now_ms() - s.held_since_ms >= kRepeatDelayMs / 2) mi.left = mi.right = false;
    int extra = held;
    if (count && (in.tab_prev || in.tab_next)) extra += (in.tab_next ? kBigStep : -kBigStep);
    mi.wheel = in.wheel;
    mi.pointer_moved = in.pointer_moved;
    mi.click = in.click;
    mi.right_click = in.right_click;
    view().pointer_input(c, in.pointer, in.pointer_x, in.pointer_y, mi);
    if (s.opening) {
        s.opening = false;
        mi = sm::MenuInput{};
    }
    s.updating = true;
    sm::Event ev = c.update(mi);
    // The extra steps of a held key or a big step, as so many presses of Left or Right.
    for (int k = 0; k < std::abs(extra) && c.is_open() && session().giving(); ++k) {
        sm::MenuInput step;
        step.mirrored = mi.mirrored;
        (extra < 0) != mi.mirrored ? step.left = true : step.right = true;
        if (c.update(step) == sm::Event::Changed && ev == sm::Event::None) ev = sm::Event::Changed;
    }
    s.updating = false;
    sound_for(ev);
    // Cancel closed the window, or its Give handed the item over (sh.coop.close_give).
    if (!c.is_open() || !session().giving()) close_window();
    return true;
}

}  // namespace

void give_window_open() {
    State& s = st();
    if (s.open) return;
    if (!controller().open(kGiveMenu)) {
        SH_LOG_WARN(GAME, "[COOP] no menu \"%s\" (gamedata/menus/multiplayer.lua)", kGiveMenu);
        session().close_give();
        return;
    }
    s.open = true;
    s.opening = true;
    view().fit(controller());
    sh::coop::comms().holds_screen = true;
    sh::coop::comms().take_window_input = &take_input;
}

void give_window_close() { close_window(); }

bool give_window_shown() { return st().open; }

void give_window_draw() {
    if (!st().open || !controller().is_open() || gs::game_state() != gs::GameState::InventoryScreen) return;
    sh::ui::nm::keep_text_unfiltered(true);
    view().draw(controller());
}

}  // namespace sh::features::coop
