// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/menu/screen_keyboard_host.h"

#include <SDL3/SDL.h>

#include <optional>
#include <string>

#include "engine/log/sh_log.h"
#include "engine/vfs/vfs_data_json.h"
#include "i18n/localization.h"
#include "input/pad.h"
#include "platform/sh_platform.h"

namespace sh::menu {

const std::vector<KeyboardLayout>& keyboard_layouts() {
    static std::vector<KeyboardLayout> layouts;
    static std::optional<std::string> read_for;
    const std::string& code = sh::i18n::language().code;
    if (read_for == code) return layouts;
    read_for = code;
    layouts.clear();
    const std::optional<std::string> text = ShVfs_ReadDataJsonText("menus/keyboard.json");
    if (!text) {
        SH_WARN("[MENU] menus/keyboard.json is missing: no on-screen keyboard");
        return layouts;
    }
    Result<std::vector<KeyboardLayout>> parsed = parse_keyboards(*text, code);
    if (!parsed) {
        SH_WARN("[MENU] menus/keyboard.json: %s", parsed.error().c_str());
        return layouts;
    }
    layouts = std::move(parsed.value());
    return layouts;
}

// Off by the owner's decision for now: a Text row and the chat line take only the system keyboard.
constexpr bool kPadKeyboard = false;

bool pad_wants_keyboard() { return kPadKeyboard && sh::input::pad_pressed_last() && Sh_IsMobile() == 0; }

PadKeys PadKeyReader::read() {
    // The buttons by their place on the pad (A south, B east, X west, Y north), whatever the game's binds are: the
    // keyboard's own controls, named so in its hint.
    static constexpr int kButtons[7] = {SDL_GAMEPAD_BUTTON_SOUTH,         SDL_GAMEPAD_BUTTON_EAST,
                                        SDL_GAMEPAD_BUTTON_WEST,          SDL_GAMEPAD_BUTTON_NORTH,
                                        SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
                                        SDL_GAMEPAD_BUTTON_START};
    bool pressed[7] = {};
    for (int i = 0; i < 7; ++i) {
        const bool held = sh::input::controller_bind_held(kButtons[i]);
        pressed[i] = held && !held_[i];
        held_[i] = held;
    }
    PadKeys k;
    k.press = pressed[0];
    k.cancel = pressed[1];
    k.erase = pressed[2];
    k.space = pressed[3];
    k.shift = pressed[4];
    k.layout = pressed[5];
    k.accept = pressed[6];
    return k;
}

}  // namespace sh::menu
