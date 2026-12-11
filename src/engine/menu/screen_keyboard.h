// SPDX-License-Identifier: GPL-3.0-or-later
// The on-screen keyboard of the menus: a line of text typed with a gamepad alone (a Text row, the multiplayer chat).
// The keys are data, gamedata/menus/keyboard.json: layouts of rows of keys (Latin, Cyrillic, digits and symbols),
// and for each language the layouts it offers, its own first. A mod or a language adds a layout by patching the file.
// Renderer-free: the menus' view draws it (ui/menu/menu_view.h, draw_screen_keyboard), the hosts feed it the pad.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "formats/common/status.h"

namespace sh::menu {

// One layout: its name (a text key or a literal) and its rows of keys, as typed and with Shift. A key is the text it
// types (one character or more); the row of actions under them (Shift, the next layout, Space, Backspace, Done) is
// the keyboard's own.
struct KeyboardLayout {
    std::string id;
    std::string label;
    std::vector<std::vector<std::string>> rows;
    std::vector<std::vector<std::string>> shifted;  // empty: the same keys in upper case where they have one
};

// The layouts `language` offers (its code, "ru"), in order, from the text of keyboard.json; a language the file does
// not name takes "default". An error names what is wrong in the file.
Result<std::vector<KeyboardLayout>> parse_keyboards(std::string_view json, std::string_view language);

// Upper case of the Latin, Greek and Cyrillic letters of a UTF-8 text (what a layout without "shifted" shows).
std::string keyboard_upper(std::string_view text);

// The actions of the last row.
enum class KeyAction { None, Type, Shift, Layout, Space, Erase, Done };

// One frame of the keyboard's input: the cursor's moves and the buttons, each a press (the host repeats moves).
struct KeyboardInput {
    bool up = false, down = false, left = false, right = false;
    bool press = false;   // the key under the cursor (A)
    bool erase = false;   // Backspace (X)
    bool space = false;   // Space (Y)
    bool shift = false;   // Shift on or off (the left shoulder)
    bool layout = false;  // the next layout (the right shoulder)
    bool accept = false;  // keep the line (Start)
    bool cancel = false;  // drop it (B)
};

// What a frame did to the line: text to add, characters to take back, and whether the line is kept or dropped.
struct KeyboardResult {
    std::string typed;
    int erase = 0;
    bool accept = false, cancel = false;
    bool changed = false;  // anything at all moved, typed or switched (a sound)
};

class ScreenKeyboard {
public:
    explicit ScreenKeyboard(std::vector<KeyboardLayout> layouts);

    KeyboardResult update(const KeyboardInput& in);

    // The keys shown now (Shift applied), the action row last; the label a key shows and what it does.
    std::vector<std::vector<std::string>> keys() const;
    static KeyAction action_of(const std::string& key);
    int row() const { return row_; }
    int column() const { return column_; }
    bool shifted() const { return shift_; }
    const KeyboardLayout& layout() const { return layouts_[layout_]; }
    std::size_t layout_count() const { return layouts_.size(); }
    // The cursor on a key (a pointer over it).
    void place(int row, int column);

private:
    void move(int dx, int dy);
    std::vector<KeyboardLayout> layouts_;
    std::size_t layout_ = 0;
    bool shift_ = false;
    int row_ = 0, column_ = 0;
};

}  // namespace sh::menu
