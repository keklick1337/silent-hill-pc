// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the running game asks a multiplayer session's voice, chat and pause menu (features/coop/coop_voice.cpp,
// coop_chat.cpp, coop_pause.cpp). Everything here is off until a session is played and off again after it, so a
// single-player game sees none of it.
#pragma once

namespace sh::coop {

struct Comms {
    bool chat_button = false;  // the touch screen shows the chat button
    bool talk_button = false;  // and the push-to-talk button (the microphone is on push to talk)
    // The player is out and watches another: the touch screen shows only the map and the inventory.
    bool watching = false;
    // The session's pause menu or the chat line is open over the running game: the touch screen is a pointer, the
    // mouse is free, and the player's pad belongs to what is open.
    bool holds_screen = false;
    // The frame's input step, after the pad is built: what is open reads the pad (and a pause press opens the menu);
    // true takes the pad away from the game for this frame.
    bool (*take_input)() = nullptr;
    // A window of the session over a screen of the game (the inventory's Give window) reads the input first while
    // it is open, the same way.
    bool (*take_window_input)() = nullptr;
    // The Multiplayer screen over the title while a session waits in its lobby: the chat line open over it reads the
    // input first (true: the screen's menu gets none this frame); its lines are drawn in the frame's overlay, and a
    // line typed on the on-screen keyboard over the menu's own drawing (menu_canvas).
    bool (*menu_take_input)() = nullptr;
    void (*menu_overlay)() = nullptr;
    void (*menu_canvas)() = nullptr;
    // The chat line is open over the menu: the menu leaves out its description line, which the line takes.
    bool (*menu_typing)() = nullptr;
};

Comms& comms();

}  // namespace sh::coop
