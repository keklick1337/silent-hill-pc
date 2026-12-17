// SPDX-License-Identifier: GPL-3.0-or-later
//
// The pause menu of a multiplayer session (docs/coop/api.md, section 4): the pause button opens it over the running
// game, which does not stop (the player only stands still). The menu itself is the menu "multiplayer.pause" of
// gamedata/menus/multiplayer.lua, in the single player's pause look: Continue, Controls, the host's Lobby Settings,
// Options and Leave. Options is the game's Options screen, opened as the inventory's Option opens it (the world goes
// on under it, coop_world.cpp), and the menu comes back when it closes. This file only hosts the menu over the game:
// its own controller and views, so the game's pause state (which freezes the world) is never entered.
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "engine/config/pc_config.h"
#include "engine/debug/console_host.h"
#include "engine/coop/comms_link.h"
#include "engine/version/engine_version.h"
#include "engine/game_state/game_state.h"
#include "engine/log/sh_log.h"
#include "engine/menu/menu_model.h"
#include "engine/update/update_check.h"
#include "features/coop/coop_comms.h"
#include "features/coop/coop_comms_parts.h"
#include "features/coop/coop_master.h"
#include "features/coop/coop_portrait.h"
#include "features/coop/coop_session.h"
#include "input/mouse_pointer.h"
#include "input/pc_actions.h"
#include "net/discovery/lan_discovery.h"
#include "platform/sh_platform.h"
#include "render/overlay/overlay.h"
#include "ui/menu/menu_view.h"
#include "ui/menu/nm_draw.h"
#include "ui/screens/pc_controls_ref.h"

namespace sh::features::coop {

namespace {

namespace gs = sh::game_state;
namespace sm = sh::menu;
using sh::overlay::Color;
using sh::overlay::Space;

constexpr const char* kPauseMenu = "multiplayer.pause";

struct State {
    bool attached = false;
    bool opening = false;       // the first update after opening takes no pointer motion or click
    bool updating = false;      // inside the controller's update: a page in use is not closed under it
    bool to_options = false;    // Options was chosen: the Options screen opens once the menu is closed
    bool from_options = false;  // the Options screen is up from the menu: the menu opens again after it
    std::uint64_t blink_ms = 0;  // when the heading's blink started (wall clock)
};

State& st() {
    static State s;
    return s;
}

sm::Controller& controller() {
    static sm::Controller c(sm::registry());
    return c;
}

// The menu in the single player's pause look, and the pages it opens (Lobby Settings) in the Options look; both with
// a veil, the running game dimly in view behind them.
sm::MenuView& view() {
    static sm::MenuView v = [] {
        sm::MenuView m(sm::nm_canvas());
        m.set_style(sm::Style::Options);
        m.set_veil(true);
        return m;
    }();
    static sm::MenuView pause = [] {
        sm::MenuView m(sm::nm_canvas());
        m.set_style(sm::Style::Pause);
        m.set_veil(true);
        return m;
    }();
    const sm::MenuDef* page = controller().current();
    return page != nullptr && page->id == kPauseMenu ? pause : v;
}

// The heading is shown and hidden half a second each, as the single player's PAUSED. On the wall clock: the game's
// own time stands still in a scene, which held the heading hidden for the whole scene.
constexpr std::uint64_t kBlinkMs = 500;

void cue(int sfx) { gs::sfx_play(sfx, 64); }

void sound_for(sm::Event e) {
    switch (e) {
        case sm::Event::Moved:
        case sm::Event::Changed:
            cue(gs::sfx::kMenuMove);
            break;
        case sm::Event::Activated:
        case sm::Event::Entered:
            cue(gs::sfx::kMenuConfirm);
            break;
        case sm::Event::Back:
        case sm::Event::Closed:
        case sm::Event::Refused:
            cue(gs::sfx::kMenuCancel);
            break;
        case sm::Event::None:
            break;
    }
}

void close_menu() {
    if (controller().is_open()) {
        controller().close();
        sh::ui::nm::keep_text_unfiltered(false);
    }
    sh::coop::comms().holds_screen = chat_typing();
}

void register_rows() {
    static bool done = false;
    if (done) return;
    done = true;
    sm::Registry& reg = sm::registry();
    reg.native_action("coop.pause.controls", [] { Pc_ControlsRef_Open(); });
    reg.native_action("coop.pause.option", [] { st().to_options = true; });
    // The system's browser at the issue forms; the game goes on behind it, as it does under this menu.
    reg.native_action("coop.pause.report_bug", [] {
        if (Sh_OpenUrl(sh::update::kNewIssueUrl) == 0)
            SH_LOG_WARN(GAME, "[COOP] could not open %s in the browser", sh::update::kNewIssueUrl);
    });
}

// `sound`: off on the way back from Options, where the single player's pause is silent too.
void open_menu(bool sound = true) {
    register_rows();
    st().blink_ms = SDL_GetTicks();
    if (!controller().open(kPauseMenu)) {
        SH_LOG_WARN(GAME, "[COOP] no menu \"%s\" (gamedata/menus/multiplayer.lua)", kPauseMenu);
        return;
    }
    view().fit(controller());
    // The Back press that opened it is spent.
    PcActions_TakePauseFromBack();
    st().opening = true;
    sh::coop::comms().holds_screen = true;
    if (sound) cue(gs::sfx::kMenuConfirm);
}

// A speaker, its sound in two arcs while `loud`.
void speaker(sh::overlay::Overlay& o, float x, float y, float size, const Color& c, bool loud) {
    const float u = size / 8.f;
    o.rect(Space::Picture, {x, y + 3 * u, 2 * u, 2 * u}, c);
    for (int k = 0; k < 3; ++k) {
        const float hh = (2.f + 2.f * static_cast<float>(k + 1)) * u * 0.5f;
        o.rect(Space::Picture, {x + (2.f + static_cast<float>(k)) * u, y + 4 * u - hh, u, 2 * hh}, c);
    }
    if (!loud) return;
    const float w = std::max(1.f, u * 0.7f);
    o.line(Space::Picture, x + 6.2f * u, y + 2.6f * u, x + 6.8f * u, y + 4.f * u, w, c);
    o.line(Space::Picture, x + 6.8f * u, y + 4.f * u, x + 6.2f * u, y + 5.4f * u, w, c);
    o.line(Space::Picture, x + 7.4f * u, y + 1.4f * u, x + 8.4f * u, y + 4.f * u, w, c);
    o.line(Space::Picture, x + 8.4f * u, y + 4.f * u, x + 7.4f * u, y + 6.6f * u, w, c);
}

}  // namespace

void voice_mark(float x, float y, float size, const Color& color) {
    speaker(sh::overlay::overlay(), x, y, size, color, true);
}

void pause_attach() {
    st().attached = true;
    st().to_options = st().from_options = false;
    close_menu();
}

void pause_detach() {
    State& s = st();
    if (!s.attached) return;
    s.attached = false;
    s.to_options = s.from_options = false;
    if (!s.updating && controller().is_open()) controller().close();
}

bool pause_open() { return st().attached && controller().is_open(); }

void pause_open_menu() {
    if (st().attached && !controller().is_open()) open_menu();
}

bool pause_take_input() {
    State& s = st();
    if (!s.attached) return false;
    // Keys typed into the console are the console's: Backspace there must not open or close the pause. The world
    // runs on under the console, so this runs before the console's own gate clears the pad.
    if (g_consoleTyping != 0 || g_consoleHoldsInput != 0) return controller().is_open();
    std::uint16_t binds[gs::kPadBindCount] = {};
    std::uint32_t clicked = 0;
    gs::pad_binds(binds);
    gs::pad_clicked(&clicked);
    const bool in_play = gs::game_state() == gs::GameState::InGame;
    sm::Controller& c = controller();
    if (s.from_options && in_play && gs::sys_state() == gs::SysState::Gameplay) {
        s.from_options = false;
        open_menu(false);
        return true;
    }
    if (!c.is_open()) {
        if (!chat_typing() && in_play && gs::sys_state() == gs::SysState::Gameplay &&
            (clicked & binds[gs::kPadPause]) != 0) {
            open_menu();
            return true;
        }
        return false;
    }
    if (!in_play) {
        close_menu();
        return false;
    }
    sh::input::mouse_pointer().show();
    // The controls reference opened from the menu reads its own input and draws itself until it closes.
    if (Pc_ControlsRef_IsOpen() != 0) {
        Pc_ControlsRef_Update();
        return true;
    }
    view().fit(c);
    const sh::ui::nm::Input in = sh::ui::nm::read_input();
    sm::MenuInput mi;
    mi.up = in.up;
    mi.down = in.down;
    mi.left = in.left;
    mi.right = in.right;
    mi.mirrored = in.mirrored;
    mi.confirm = in.confirm;
    mi.cancel = in.cancel || (clicked & binds[gs::kPadPause] & ~binds[gs::kPadEnter]) != 0;
    // Over the running game Back (Esc, Backspace) arrives as the pause button, which also confirms where Start is a
    // confirm button; as in the single player's pause it goes back to the game.
    if (PcActions_TakePauseFromBack() != 0) {
        mi.cancel = true;
        mi.confirm = false;
    }
    mi.wheel = in.wheel;
    mi.pointer_moved = in.pointer_moved;
    mi.click = in.click;
    mi.right_click = in.right_click;
    mi.tab_prev = in.tab_prev;
    mi.tab_next = in.tab_next;
    view().pointer_input(c, in.pointer, in.pointer_x, in.pointer_y, mi);
    if (s.opening) {
        // That frame's pause press and pointer motion opened the menu; they act on nothing in it.
        s.opening = false;
        mi = sm::MenuInput{};
    }
    s.updating = true;
    const sm::Event ev = c.update(mi);
    s.updating = false;
    sound_for(ev);
    // Leave (in the menu) ended the session: back to the title.
    if (!s.attached || !session().playing()) {
        close_menu();
        SH_LOG_INFO(GAME, "[COOP] left the game from the pause menu");
        gs::request_warm_reset();
        return true;
    }
    if (!c.is_open()) close_menu();
    if (s.to_options) {
        s.to_options = false;
        s.from_options = true;
        close_menu();
        // The same Options screen as the title's and the pause's (gamedata/menus/options.lua).
        gs::set_sys_state_next(gs::SysState::OptionsMenu);
    }
    return true;
}

void pause_draw() {
    if (!st().attached || !controller().is_open() || gs::game_state() != gs::GameState::InGame) return;
    if (Pc_ControlsRef_IsOpen() != 0) return;
    view().set_header_visible(((SDL_GetTicks() - st().blink_ms) / kBlinkMs) % 2 == 0);
    // The menu's text stays in the layer drawn at the window's own size until the menu closes (close_menu), as the
    // single player's pause keeps it: the layer is read when the frame is drawn, after this.
    sh::ui::nm::keep_text_unfiltered(true);
    view().draw(controller());
}

// ---- the session's side -------------------------------------------------------------------------------------------

namespace {

bool take_input() {
    if (chat_take_input()) return true;
    return pause_take_input();
}

}  // namespace

void Session::attach_comms() {
    voice_attach();
    chat_attach();
    pause_attach();
    sh::coop::comms().take_input = &take_input;
}

void Session::detach_comms() {
    sh::coop::comms().take_input = nullptr;
    pause_detach();
    chat_detach();
    voice_detach();
    sh::coop::comms() = {};
    lobby_closed_ = false;
}

void Session::comms_frame(std::uint64_t now) {
    voice_frame(now);
    chat_frame(now);
    // A player who is out looks at the watched partner's inventory: with that one's portrait.
    watch_portrait(dead_ && watching_ >= 0 && watching_ != kWatchingNobody ? character_of(watching_) : std::string());
}

void Session::comms_overlay() {
    sh::overlay::Overlay& o = sh::overlay::overlay();
    const float w = o.width(), h = o.height();
    if (w > 0.f && h > 0.f && voice_transmitting() && !pause_open()) {
        // This player's microphone is on: a speaker at the lower right.
        const float size = std::max(14.f, h / 22.f);
        const float x = w - size * 2.2f, y = h - size * 2.4f;
        o.rect(Space::Picture, {x - size * 0.35f, y - size * 0.35f, size * 1.9f, size * 1.7f}, {0.f, 0.f, 0.f, 0.45f});
        speaker(o, x, y, size, character_colour(character_, 1.f), true);
    }
    chat_draw();
}

std::string Session::comms_describe() const {
    std::string out = voice_describe();
    if (hosting_) out += lobby_closed_ ? "\n  lobby closed" : "\n  lobby open";
    return out;
}

Result<void> Session::set_lobby_closed(bool closed) {
    if (!hosting_ || !net_) return Result<void>::fail("only the host opens and closes the lobby");
    if (closed == lobby_closed_) return Result<void>::ok();
    lobby_closed_ = closed;
    // An open lobby is announced on the local network and listed by the master; a closed one is neither.
    if (closed) {
        announcer_.reset();
    } else if (port_ != 0 && !announcer_) {
        announcer_ = std::make_unique<net::LanAnnouncer>();
        net::LanGame g;
        g.port = port_;
        g.name = name_;
        char version[32];
        std::snprintf(version, sizeof(version), "%d.%d.%d", sh::version::kMajor, sh::version::kMinor,
                      sh::version::kPatch);
        g.version = version;
        g.players = static_cast<int>(partners_.size()) + 1;
        g.max_players = max_players_;
        g.name = room_name_.empty() ? name_ : room_name_;
        g.lobby = lobby_id_ != "direct" && listed_ ? lobby_id_ : std::string();
        g.locked = password_key_.has_value();
        g.started = phase_ == Phase::Playing;
        announcer_->start(g);
    }
    if (master_) master_->set_closed(closed);
    notice(closed ? "ui.coop.lobby_closed_notice" : "ui.coop.lobby_open_notice");
    SH_LOG_INFO(GAME, "[COOP] lobby %s", closed ? "closed" : "open");
    return Result<void>::ok();
}

std::string Session::name_of(int index) const {
    if (hosting_) {
        const std::map<int, std::string> shown = shown_names();
        if (const auto it = shown.find(index); it != shown.end()) return it->second;
    }
    if (index == local_index_) return shown_name_.empty() ? name_ : shown_name_;
    const auto it = partners_.find(index);
    return it != partners_.end() ? it->second.name : std::string();
}

std::string Session::character_of(int index) const {
    if (index == local_index_) return character_;
    const auto it = partners_.find(index);
    return it != partners_.end() ? it->second.character : std::string();
}

std::vector<sh::coop::Api::VoiceRow> Session::voices() const {
    std::vector<VoiceRow> out;
    if (phase_ != Phase::Playing) return out;
    for (const auto& [i, p] : partners_) {
        VoiceRow row;
        row.index = i;
        row.name = name_of(i);
        row.character = p.character;
        const PartnerVoice v = partner_voice(row.name);
        row.volume = v.volume;
        row.muted = v.muted;
        row.talking = voice_talking(i) && !v.muted;
        out.push_back(std::move(row));
    }
    return out;
}

Result<void> Session::set_voice(const std::string& name, int volume, bool muted) {
    if (name.empty()) return Result<void>::fail("no player named");
    set_partner_voice(name, PartnerVoice{std::clamp(volume, 0, kMaxVoiceVolume), muted});
    return Result<void>::ok();
}

std::vector<int> Session::partner_indices() const {
    std::vector<int> out;
    for (const auto& [i, p] : partners_) out.push_back(i);
    return out;
}

}  // namespace sh::features::coop
