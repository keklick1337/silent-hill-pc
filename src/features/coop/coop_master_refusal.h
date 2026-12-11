// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the player is told when the master server refuses (docs/coop/protocol.md section 5.2): its error code and
// numbers to a text key of gamedata/text/<lang>/coop_menu.json and the detail the text shows. coop_session.cpp shows
// it; tests/coop/master_refusal_test.cpp checks it.
#pragma once

#include <string>

namespace sh::features::coop {

struct MasterRefusal {
    std::string key;     // ui.coop.error.*
    std::string detail;  // the text's {error}
};

// `code` the master's error code ("disconnected" when the connection itself broke), `error` its message for the log,
// `left` the tries left (-1 not given), `retry_s` the seconds until it may be tried again (0 not given).
MasterRefusal master_refusal(const std::string& code, const std::string& error, int left, int retry_s);

}  // namespace sh::features::coop
