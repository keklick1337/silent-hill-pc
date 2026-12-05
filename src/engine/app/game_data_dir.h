// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where the running game's data is.
#pragma once

#include <string>

extern "C" const char* ShGameData_Path(void);

namespace sh::app {

// The game data directory: <exe>/gamedata, the config's gamedata_dir or --data-dir. Set by the start once the first run
// has settled it; ShGameData_Path() (the name the engine asks by) answers "./gamedata" before that.
void set_game_data_dir(const std::string& dir);

}  // namespace sh::app
