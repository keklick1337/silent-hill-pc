// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/menu/pc_debug_menu.h"
#include "ui/menu/pc_spawn_turntable.h"
#include "ui/screens/pc_controls_ref.h"

#include <SDL3/SDL.h>

#include <string>
#include <string_view>

#include "engine/audio/sound_api.h"
#include "engine/coop/comms_link.h"
#include "engine/coop/coop_link.h"
#include "engine/game_state/game_state.h"
#include "engine/log/sh_log.h"
#include "engine/menu/menu_model.h"
#include "i18n/localization.h"
#include "input/mouse_pointer.h"
#include "input/pad.h"
#include "ui/menu/menu_view.h"
#include "ui/menu/nm_draw.h"
#include "ui/menu/screen_keyboard_host.h"
#include "ui/pause/pause_menu.h"

namespace gs = sh::game_state;
namespace nm = sh::ui::nm;

extern const unsigned char* g_sdlKeyboardState;
extern SDL_Window* g_window;

// Registered by other modules (cheats / options); absent in a build that does not have them.
extern "C" void Pc_DebugBinds_Register(void) __attribute__((weak));
extern "C" void Pc_OptionsBinds_Register(void) __attribute__((weak));

int g_PcDebugMenuActive = 0;

namespace {

sh::menu::Controller& controller() {
    static sh::menu::Controller c(sh::menu::registry());
    return c;
}

// The Options screen's look over the game (or the title); the debug pages have no veil: unlike the pause menu, the
// game stays in full view behind them.
sh::menu::MenuView& view() {
    static sh::menu::MenuView v = [] {
        sh::menu::MenuView m(sh::menu::nm_canvas());
        m.set_style(sh::menu::Style::Options);
        m.set_veil(false);
        return m;
    }();
    return v;
}

bool s_initialised = false;
bool s_opening = false;       // the first update after open ignores pointer motion and clicks
bool s_close_request = false;  // F10 pressed while open
bool s_back_request = false;   // a script asked to go back one page
std::string s_enter_request;   // a script asked to open this page over the open one
bool s_resume_on_close = false;
std::string s_pending_id;
bool s_prev_pgup = false;
bool s_prev_pgdn = false;

// A Text row being typed into: the keyboard is the line's (the phone shows its own), the keys drive nothing else.
struct Typing {
    bool on = false;
    std::string typed;
    int backspaces = 0;
    std::uint32_t enter = 0, escape = 0;  // key_presses when typing began or was last read
    sh::input::TextInputHandler previous = nullptr;
};
Typing s_typing;

void on_typed(const char* text) {
    if (text == nullptr) {
        ++s_typing.backspaces;
    } else {
        s_typing.typed += text;
    }
}

std::uint32_t enter_presses() {
    return sh::input::key_presses(SDL_SCANCODE_RETURN) + sh::input::key_presses(SDL_SCANCODE_KP_ENTER);
}
std::uint32_t escape_presses() {
    return sh::input::key_presses(SDL_SCANCODE_ESCAPE) + sh::input::key_presses(SDL_SCANCODE_AC_BACK);
}

// Enter or Escape that ended the typing is still down: it is no confirm or cancel of the menu until let go.
bool s_keys_held = false;

void typing(bool on) {
    if (on == s_typing.on) return;
    s_typing.on = on;
    if (!on) s_keys_held = true;
    s_typing.typed.clear();
    s_typing.backspaces = 0;
    if (on) {
        s_typing.enter = enter_presses();
        s_typing.escape = escape_presses();
        s_typing.previous = sh::input::text_input_handler();
        sh::input::set_text_input_handler(&on_typed);
        sh::input::set_keyboard_taken(true);
        if (g_window != nullptr) SDL_StartTextInput(g_window);
    } else {
        sh::input::set_text_input_handler(s_typing.previous);
        s_typing.previous = nullptr;
        sh::input::set_keyboard_taken(false);
        if (g_window != nullptr) SDL_StopTextInput(g_window);
    }
}

sh::menu::PadKeyReader s_pad_keys;

// What was typed since the last frame; Enter keeps the line, Escape (or the phone's Back) drops it.
void typed_input(sh::menu::MenuInput& mi, const sh::menu::PadKeys& keys) {
    // A pad's confirm and cancel buttons keep and drop the line too (the keyboard's own keys are taken). With the
    // on-screen keyboard up the pad types instead: its directions move over the keys, its buttons are the keyboard's
    // (the game's binds would make Start a confirm and X, Y cancels).
    const bool osk = controller().keyboard() != nullptr;
    const bool pad_confirm = mi.confirm, pad_cancel = mi.cancel;
    if (!osk) mi.up = mi.down = mi.left = mi.right = false;
    mi.confirm = mi.page_up = mi.page_down = false;
    mi.typed = std::move(s_typing.typed);
    s_typing.typed.clear();
    mi.backspaces = s_typing.backspaces;
    s_typing.backspaces = 0;
    const std::uint32_t enter = enter_presses(), escape = escape_presses();
    mi.enter = enter != s_typing.enter || (!osk && pad_confirm);
    mi.cancel = escape != s_typing.escape || (osk ? keys.cancel : pad_cancel);
    if (osk) {
        mi.confirm = keys.press;
        mi.key_erase = keys.erase;
        mi.key_space = keys.space;
        mi.key_shift = keys.shift;
        mi.key_layout = keys.layout;
        mi.key_accept = keys.accept;
    }
    s_typing.enter = enter;
    s_typing.escape = escape;
    // A click elsewhere keeps the line; a click on the row being typed into goes on typing.
    if (mi.click && mi.hover_row >= 0 && mi.hover_row == controller().selection()) mi.click = false;
}

// The pause menu's cues key on outside the pause's master mute so they still sound.
void play(int sfx) {
    ShSound_SetMainExempt(1);
    gs::sound_command(sfx);
    ShSound_SetMainExempt(0);
}

void sound_for(sh::menu::Event e) {
    using sh::menu::Event;
    switch (e) {
    case Event::Moved:
    case Event::Changed: play(gs::sfx::kMenuMove); break;
    case Event::Activated:
    case Event::Entered: play(gs::sfx::kMenuConfirm); break;
    case Event::Back:
    case Event::Closed:
    case Event::Refused: play(gs::sfx::kMenuCancel); break;
    case Event::None: break;
    }
}

bool open_now(const std::string& id) {
    sh::menu::Controller& c = controller();
    if (!c.open(id)) {
        SH_WARN("[MENU] cannot open menu \"%s\"", id.c_str());
        return false;
    }
    view().fit(c);
    s_opening = true;
    s_close_request = false;
    g_PcDebugMenuActive = 1;
    return true;
}

sh::menu::MenuInput build_input() {
    sh::menu::MenuInput mi;
    const nm::Input in = nm::read_input();
    mi.up = in.up != 0;
    mi.down = in.down != 0;
    mi.left = in.left != 0;
    mi.right = in.right != 0;
    mi.mirrored = in.mirrored;
    mi.confirm = in.confirm != 0;
    mi.cancel = in.cancel != 0;
    mi.wheel = in.wheel;
    mi.pointer_moved = in.pointer_moved != 0;
    mi.click = in.click != 0;
    mi.right_click = in.right_click != 0;
    mi.tab_prev = in.tab_prev;
    mi.tab_next = in.tab_next;
    view().pointer_input(controller(), in.pointer, in.pointer_x, in.pointer_y, mi);

    // A Pause bind that is not also a confirm button closes the menu like Cancel (as in the pause menu).
    std::uint16_t binds[gs::kPadBindCount] = {};
    std::uint32_t clicked = 0;
    gs::pad_binds(binds);
    gs::pad_clicked(&clicked);
    if (in.pointer) clicked &= ~sh::input::mouse_pointer().bound_pad_bits();
    if (clicked & binds[gs::kPadPause] & ~binds[gs::kPadEnter]) mi.cancel = true;

    // Pages: PgUp / PgDn, and the shoulder buttons (the sidestep binds: Q / E on the keyboard, L1 / R1).
    const bool pgup = g_sdlKeyboardState != nullptr && g_sdlKeyboardState[SDL_SCANCODE_PAGEUP] != 0;
    const bool pgdn = g_sdlKeyboardState != nullptr && g_sdlKeyboardState[SDL_SCANCODE_PAGEDOWN] != 0;
    mi.page_up = (pgup && !s_prev_pgup) || (clicked & binds[gs::kPadStepLeft]) != 0;
    mi.page_down = (pgdn && !s_prev_pgdn) || (clicked & binds[gs::kPadStepRight]) != 0;
    s_prev_pgup = pgup;
    s_prev_pgdn = pgdn;
    return mi;
}

}  // namespace

extern "C" void Pc_DebugMenu_Init(void) {
    if (s_initialised) return;
    s_initialised = true;
    sh::menu::HostHooks& h = sh::menu::host();
    h.open = [](std::string_view id) { return Pc_DebugMenu_OpenById(std::string(id).c_str()) != 0; };
    h.close = [] { Pc_DebugMenu_Close(); };
    h.is_open = [] { return Pc_DebugMenu_IsOpen() != 0; };
    h.enter = [](std::string_view id) {
        if (!controller().is_open() || sh::menu::registry().find(id) == nullptr) return false;
        s_enter_request = std::string(id);
        return true;
    };
    // From a row's own action: the page goes after the update that ran it (the row's frame is still in use).
    h.back = [] { s_back_request = true; };
    if (Pc_DebugBinds_Register) Pc_DebugBinds_Register();
    if (Pc_OptionsBinds_Register) Pc_OptionsBinds_Register();
}

extern "C" int Pc_DebugMenu_IsOpen(void) { return controller().is_open() ? 1 : 0; }

extern "C" int Pc_DebugMenu_HasBackground(void) {
    if (!controller().is_open()) return 0;
    const sh::menu::Background::Kind kind = controller().background().kind;
    return kind != sh::menu::Background::Kind::Inherit && kind != sh::menu::Background::Kind::None ? 1 : 0;
}

extern "C" void Pc_DebugMenu_Close(void) {
    typing(false);
    controller().close();
    Pc_SpawnTurntable_Hide();
    Pc_SpawnTurntable_SetPage(0);
    g_PcDebugMenuActive = 0;
    s_pending_id.clear();
    if (gs::game_state() == gs::GameState::MainMenu) nm::keep_text_unfiltered(false);
}

extern "C" int Pc_DebugMenu_OpenById(const char* id) {
    if (id == nullptr || *id == '\0') return 0;
    Pc_DebugMenu_Init();
    if (sh::menu::registry().find(id) == nullptr) {
        SH_WARN("[MENU] no menu \"%s\" (gamedata/menus)", id);
        return 0;
    }
    if (Pc_DebugMenu_IsOpen()) {
        // A menu open over the pause or the title: the new one replaces it.
        return open_now(id) ? 1 : 0;
    }
    if (gs::demo_active()) return 0;
    const gs::GameState state = gs::game_state();
    if (state == gs::GameState::MainMenu) {
        s_resume_on_close = false;
        return open_now(id) ? 1 : 0;
    }
    if (state != gs::GameState::InGame) return 0;
    if (gs::sys_state() == gs::SysState::GamePaused) {
        if (!sh::ui::pause_menu().is_shown()) return 0;
        s_resume_on_close = false;  // opened from the pause menu: closing goes back to it
        return open_now(id) ? 1 : 0;
    }
    if (gs::sys_state() != gs::SysState::Gameplay) return 0;
    // Over the running game: through the pause state, which freezes and captures the world.
    s_pending_id = id;
    sh::ui::pause_menu().enter_for_debug();
    return 1;
}

extern "C" int Pc_DebugMenu_Enter(const char* id) {
    if (id == nullptr || !controller().is_open()) return 0;
    return controller().enter(id) ? 1 : 0;
}

extern "C" void Pc_DebugMenu_Request(void) {
    Pc_DebugMenu_Init();
    if (Pc_DebugMenu_IsOpen()) {
        s_close_request = true;
        return;
    }
    if (!s_pending_id.empty()) return;
    if (const auto blocked = sh::coop::link().cheats_blocked; blocked != nullptr && blocked()) {
        SH_ECHO("%s", sh::i18n::ui_text("ui.coop.cheats_off"));
        return;
    }
    Pc_DebugMenu_OpenById("debug");
}

extern "C" int Pc_DebugMenu_Pending(void) { return s_pending_id.empty() ? 0 : 1; }

extern "C" int Pc_DebugMenu_TakePending(void) {
    if (s_pending_id.empty()) return 0;
    const std::string id = s_pending_id;
    s_pending_id.clear();
    s_resume_on_close = true;
    if (!open_now(id)) {
        s_resume_on_close = false;
        return 0;
    }
    return 1;
}

extern "C" void Pc_DebugMenu_ClearPending(void) { s_pending_id.clear(); }

extern "C" int Pc_DebugMenu_ResumeOnClose(void) { return s_resume_on_close ? 1 : 0; }

extern "C" void Pc_DebugMenu_Draw(void) {
    if (!controller().is_open()) return;
    // The debug pages leave the game in full view; a page of the game opened here over the pause menu (the
    // Achievements page) is dimmed like the pause menu and shows the game, not its own picture of the Options.
    const sh::menu::MenuDef* page = controller().current();
    const bool over_game = gs::game_state() == gs::GameState::InGame;
    view().set_veil(over_game && page != nullptr && !std::string_view(page->id).starts_with("debug"));
    view().set_backgrounds(!over_game);
    view().draw(controller());
    if (const auto chat = sh::coop::comms().menu_canvas; chat != nullptr) chat();
    Pc_SpawnTurntable_SetPage(page != nullptr && page->id == "debug.spawn" ? 1 : 0);
    Pc_SpawnTurntable_Draw();
}

extern "C" void Pc_DebugMenu_Update(void) {
    sh::menu::Controller& c = controller();
    if (!c.is_open()) {
        g_PcDebugMenuActive = 0;
        return;
    }
    // The controls reference opened from a row owns the frame until it closes.
    if (Pc_ControlsRef_IsOpen()) {
        Pc_ControlsRef_Update();
        return;
    }
    view().fit(c);
    // A session's chat line open over the lobby takes the keys; the page stays drawn under it.
    if (const auto chat = sh::coop::comms().menu_take_input; chat != nullptr && !c.editing() && chat()) {
        Pc_DebugMenu_Draw();
        sh::input::mouse_pointer().show();
        return;
    }
    typing(c.editing());
    static std::string keyboard_language;
    if (!c.editing() && keyboard_language != sh::i18n::language().code) {
        keyboard_language = sh::i18n::language().code;
        c.set_keyboard_layouts(sh::menu::keyboard_layouts());
    }
    const sh::menu::PadKeys pad_keys = s_pad_keys.read();
    sh::menu::MenuInput mi = build_input();
    mi.pad = sh::menu::pad_wants_keyboard();
    if (c.editing()) typed_input(mi, pad_keys);
    if (s_keys_held) {
        const bool* keys = SDL_GetKeyboardState(nullptr);
        s_keys_held = keys != nullptr && (keys[SDL_SCANCODE_RETURN] || keys[SDL_SCANCODE_KP_ENTER] ||
                                          keys[SDL_SCANCODE_ESCAPE] || keys[SDL_SCANCODE_AC_BACK]);
        if (s_keys_held && !c.editing()) mi.confirm = mi.cancel = false;
    }
    if (s_opening) {
        // That tick's motion is the mouse-look release, not a hover.
        s_opening = false;
        mi.pointer_moved = false;
        mi.click = false;
    }
    sh::menu::Event ev;
    if (s_close_request) {
        s_close_request = false;
        c.close();
        ev = sh::menu::Event::Closed;
    } else {
        ev = c.update(mi);
    }
    if (s_back_request) {
        s_back_request = false;
        if (c.is_open()) ev = c.back();
    }
    if (!s_enter_request.empty()) {
        const std::string id = std::move(s_enter_request);
        s_enter_request.clear();
        if (c.is_open() && c.enter(id)) ev = sh::menu::Event::Entered;
    }
    sound_for(ev);
    typing(c.is_open() && c.editing());
    if (!c.is_open()) {
        g_PcDebugMenuActive = 0;
        if (gs::game_state() == gs::GameState::MainMenu) nm::keep_text_unfiltered(false);
        return;
    }
    Pc_DebugMenu_Draw();
    sh::input::mouse_pointer().show();
}
