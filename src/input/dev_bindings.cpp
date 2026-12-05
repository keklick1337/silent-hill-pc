// SPDX-License-Identifier: GPL-3.0-or-later
#include "input/dev_bindings.h"

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>

#include "engine/config/pc_config.h"
#include "engine/log/sh_log.h"

namespace sh::input {

namespace {

bool unbound_name(std::string_view name) {
    return name.empty() || SDL_strcasecmp(std::string(name).c_str(), "NONE") == 0;
}

int code_of(std::string_view name) {
    if (unbound_name(name)) return -1;
    const SDL_Scancode code = SDL_GetScancodeFromName(std::string(name).c_str());
    return code == SDL_SCANCODE_UNKNOWN ? -2 : static_cast<int>(code);
}

}  // namespace

DevBindings::DevBindings() {
    for (int i = 0; i < kDevActionCount; ++i) reset(static_cast<DevAction>(i), false);
}

bool DevBindings::load_config_line(std::string_view key, std::string_view value) {
    if (!key.starts_with(kDevKeyPrefix)) return false;
    const std::optional<DevAction> action = find_dev_action(key.substr(kDevKeyPrefix.size()));
    if (!action) {
        SH_LOG_WARN(CONFIG, "%.*s names no developer action; ignored", static_cast<int>(key.size()), key.data());
        return true;
    }
    if (!rebind(*action, value, false)) {
        SH_LOG_WARN(CONFIG, "%.*s = %.*s: no key of that name; the default stays", static_cast<int>(key.size()),
                    key.data(), static_cast<int>(value.size()), value.data());
    }
    return true;
}

const std::string& DevBindings::key_name(DevAction action) const { return names_[static_cast<std::size_t>(action)]; }

bool DevBindings::rebind(DevAction action, std::string_view key, bool save) {
    const int code = code_of(key);
    if (code == -2) return false;
    const auto i = static_cast<std::size_t>(action);
    names_[i] = code < 0 ? std::string("NONE") : std::string(SDL_GetScancodeName(static_cast<SDL_Scancode>(code)));
    codes_[i] = code;
    ++generation_;
    if (save) {
        const std::string config_key = std::string(kDevKeyPrefix) + std::string(dev_action_info(action).name);
        sh::config::save_value(config_key.c_str(), names_[i].c_str());
    }
    return true;
}

void DevBindings::reset(DevAction action, bool save) {
    (void)rebind(action, dev_action_info(action).default_key, save);
}

bool DevBindings::held(DevAction action) const {
    const int code = codes_[static_cast<std::size_t>(action)];
    if (code < 0) return false;
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    return keys != nullptr && code < count && keys[code];
}

int DevBindings::scancode(DevAction action) const { return codes_[static_cast<std::size_t>(action)]; }

DevBindings& dev_bindings() {
    static DevBindings bindings;
    return bindings;
}

}  // namespace sh::input
