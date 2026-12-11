// SPDX-License-Identifier: GPL-3.0-or-later
#include "features/coop/coop_master_refusal.h"

#include <algorithm>

namespace sh::features::coop {

MasterRefusal master_refusal(const std::string& code, const std::string& error, int left, int retry_s) {
    const std::string tries = left >= 0 ? std::to_string(left) : std::string();
    if (code == "not_found") return {"ui.coop.error.not_found", tries};
    if (code == "locked") return {"ui.coop.error.locked", std::to_string(std::max(1, (retry_s + 59) / 60))};
    if (code == "busy" || code == "rate_limited") return {"ui.coop.error.busy", std::to_string(std::max(1, retry_s))};
    if (code == "too_many_connections") return {"ui.coop.error.too_many_connections", ""};
    if (code == "bad_password") return {"ui.coop.error.bad_password", tries};
    if (code == "password_required") return {"ui.coop.error.password_required", ""};
    if (code == "full") return {"ui.coop.error.full", ""};
    if (code == "closed") return {"ui.coop.error.closed", ""};
    // The socket itself went away (no TLS roots, no network): not the room's "closed" refusal.
    if (code == "disconnected") return {"ui.coop.error.master_unreachable", error};
    if (code == "version") return {"ui.coop.error.version", ""};
    return {"ui.coop.error.master", error};
}

}  // namespace sh::features::coop
