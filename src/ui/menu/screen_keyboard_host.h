// SPDX-License-Identifier: GPL-3.0-or-later
// What the hosts of a text line share for the menus' on-screen keyboard (engine/menu/screen_keyboard.h): its layouts
// for the language in force and the pad's buttons that drive it.
#pragma once

#include <vector>

#include "engine/menu/screen_keyboard.h"

namespace sh::menu {

// The layouts of gamedata/menus/keyboard.json (with the mods' patches) for the language in force, read again when the
// language changes. Empty when the file is missing or wrong: then no line gets the keyboard.
const std::vector<KeyboardLayout>& keyboard_layouts();

// Whether a text line opened now gets the on-screen keyboard: the pad was pressed after the keys and the mouse, and
// the platform shows no keyboard of its own (a phone does).
bool pad_wants_keyboard();

// The keyboard's buttons of the pad, each a press since the last read. Read every frame, so that the button that
// opened the line, still held, presses nothing.
struct PadKeys {
    bool press = false, cancel = false, erase = false, space = false, shift = false, layout = false, accept = false;
};
class PadKeyReader {
public:
    PadKeys read();

private:
    bool held_[7] = {};
};

}  // namespace sh::menu
