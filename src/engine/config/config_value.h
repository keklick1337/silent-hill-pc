// SPDX-License-Identifier: GPL-3.0-or-later
//
// One value of config.cfg by the rules of its key (config_keys.h): read from the text after "=", written back as the
// file holds it, and what the key accepts in words. Pure: the hooks of the keys and the file itself are
// pc_config.cpp's.
#pragma once

#include <string>

#include "engine/config/config_keys.h"

namespace sh::config {

// Stores `value` into `c` as a line of the file would; false for a key whose value is read by a hook or elsewhere
// (Kind::Custom, Kind::Elsewhere), which this leaves alone.
bool store_value(const Setting& s, const char* value, sh::config::Settings& c);

// The value as the file would hold it: the number, the word of a Word key, the text. Empty for a key without a
// field of its own.
std::string value_text(const Setting& s, const sh::config::Settings& c);

// What the key takes, for a person: "0 or 1", "a number 0..2", "one of off, original, smooth".
std::string accepted_values(const Setting& s);

}  // namespace sh::config
