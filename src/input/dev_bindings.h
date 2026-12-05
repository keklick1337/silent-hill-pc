// SPDX-License-Identifier: GPL-3.0-or-later
//
// The keys of the developer actions (engine/input/dev_actions.h) while the game runs: the defaults, what config.cfg
// moved (devkey_<name> lines) and what the console's devbind changes, as SDL scancodes.
#pragma once

#include <array>
#include <string>
#include <string_view>

#include "engine/input/dev_actions.h"

namespace sh::input {

class DevBindings {
public:
    DevBindings();

    // A config.cfg line; false when the key is not a devkey_ key of a known action.
    bool load_config_line(std::string_view key, std::string_view value);
    // The key's name as config.cfg spells it; "NONE" when unbound.
    const std::string& key_name(DevAction action) const;
    // Moves the action to `key` (an SDL key name or NONE); false and no change for a name SDL does not know.
    bool rebind(DevAction action, std::string_view key, bool save);
    // Back to the default key.
    void reset(DevAction action, bool save);
    // Whether the action's key is down now (false while unbound or before the keyboard exists).
    bool held(DevAction action) const;
    // The scancode, -1 while unbound.
    int scancode(DevAction action) const;
    // Counts up on every change, so a cache of the keys knows to look again.
    unsigned generation() const { return generation_; }

private:
    std::array<std::string, kDevActionCount> names_;
    std::array<int, kDevActionCount> codes_{};
    unsigned generation_ = 0;
};

DevBindings& dev_bindings();

}  // namespace sh::input
