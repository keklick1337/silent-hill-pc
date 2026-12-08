// SPDX-License-Identifier: GPL-3.0-or-later
// One HTTPS GET for the update check (engine/update/update_check.h), with what each system already has: WinHTTP on
// Windows, Java's HttpURLConnection on Android, the system's curl program on Linux and macOS (macOS always ships
// it; a Linux without it has no check). Nothing is linked or bundled for it, and no system library is required.
#pragma once

#include <memory>

#include "engine/update/update_check.h"

namespace sh::platform {

std::unique_ptr<sh::update::Fetcher> make_http_fetcher();

}  // namespace sh::platform
