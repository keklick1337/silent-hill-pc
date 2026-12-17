// SPDX-License-Identifier: GPL-3.0-or-later
//
// A multiplayer session's voice chat, text chat and pause menu (docs/coop/api.md, "Voice, chat and the pause
// menu"). The Session (coop_session.h) attaches them while the game is played; outside a session nothing of them
// runs: no microphone, no sound of their own, no keys taken.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "engine/console/registry.h"
#include "render/overlay/overlay.h"

namespace sh::features::coop {

// At start: the Options rows of the voice settings (setting.coop_voice, ...). Nothing runs.
void install_comms();
void register_comms_commands(sh::console::Registry& registry);
// The coop_* debug commands (coop_debug.cpp): gated by the room's cheats like the console's other cheats.
void register_debug_commands(sh::console::Registry& registry);

// The partner of player index `player` is heard now (his name marker shows a speaker).
bool voice_talking(int player);
// This game's microphone goes out now (the icon of the local player).
bool voice_transmitting();
// The speaker mark of a talking player, `size` high with its top left at x, y (overlay picture space).
void voice_mark(float x, float y, float size, const sh::overlay::Color& color);

// The voice (coop_voice.cpp).
void voice_attach();
void voice_detach();
void voice_frame(std::uint64_t now_ms);
void voice_receive(int speaker, std::uint16_t sequence, bool last, std::vector<std::uint8_t> opus);
void voice_forget(int speaker);
std::string voice_describe();
// coop_voice_test: a tone in place of the microphone for `seconds` (a run without a microphone hears it too).
void voice_test(double seconds);
// The microphone test of the settings: reading it keeps the microphone open for a moment (in a session or not).
struct MicMeter {
    const char* state = "off";  // "ok", "off", "waiting", "failed"
    float level_db = -96.0f;
    bool open = false;  // voice activation would send now
};
MicMeter voice_meter();
// Once a frame outside a game: the microphone the test opened closes again when nothing reads it.
void voice_idle(std::uint64_t now_ms);
// Each partner's volume here (percent) and whether he is muted, kept by his name for the next sessions.
struct PartnerVoice {
    int volume = 100;
    bool muted = false;
};
PartnerVoice partner_voice(const std::string& name);
void set_partner_voice(const std::string& name, const PartnerVoice& v);

// The chat (coop_chat.cpp).
void chat_attach();
void chat_detach();
void chat_frame(std::uint64_t now_ms);
void chat_show(int player, const std::string& text);
void chat_draw();
bool chat_typing();
// A session ends: the lines of its chat are let go (they stay from the lobby into the game).
void chat_clear();
// The frame's input step while the line is open: true keeps the pad from the game.
bool chat_take_input();
// The menus' on-screen keyboard of a line opened from the pad, in the menus' layer (draw_screens).
void chat_keyboard_draw();
// The lobby's chat over the Multiplayer screen (sh::coop::Comms' menu hooks): the input step, true while the line
// takes the keys, and the drawing of the lines and the line being typed.
bool chat_menu_take_input();
void chat_menu_overlay();
void chat_menu_canvas();
bool chat_menu_typing();

// The pause menu (coop_pause.cpp).
void pause_attach();
void pause_detach();
bool pause_open();
// coop_pause: opens it as the pause button does.
void pause_open_menu();
bool pause_take_input();
void pause_draw();

// The Give window over the inventory (coop_give.cpp): opened by the inventory's Give row, closed by its own Give or
// Cancel, or when the game leaves the screen.
void give_window_open();
void give_window_close();
bool give_window_shown();
void give_window_draw();

}  // namespace sh::features::coop
