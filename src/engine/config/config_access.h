// SPDX-License-Identifier: GPL-3.0-or-later
//
// One setting of config.cfg by its key, while the game runs: what the console's `set` and `get` read and change.
// A value is taken by the same rules as a line of the file (clamping, words, hooks); the running game then takes
// the new values through the live-apply function the start registers (the renderer's copies, the window, volumes).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "engine/config/config_keys.h"

namespace sh::config {

// The table entry of a key; null for a key the table does not name.
const Setting* find_setting(std::string_view key);

// Stores `value` as if the file held "key = value" (the key's own rules and hook).
void store_setting(const Setting& setting, const char* value);

// The value as the file would hold it; the built-in default when `of_defaults`.
std::string setting_text(const Setting& setting, bool of_defaults = false);

// What `set` may write: false for the keys the game only writes itself or another part reads.
bool setting_is_writable(const Setting& setting);

// The keys whose name holds `part` (all of them for an empty part), in table order.
std::vector<const Setting*> settings_matching(std::string_view part);

// The start registers how the running game takes a changed key; `apply_live` calls it (and does nothing before).
using LiveApply = void (*)(std::string_view key);
void set_live_apply(LiveApply apply);
void apply_live(std::string_view key);

}  // namespace sh::config
