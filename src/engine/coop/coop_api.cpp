// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/coop/coop_api.h"

namespace sh::coop {

namespace {
Api* g_api = nullptr;
}  // namespace

void set_api(Api* a) { g_api = a; }
Api* api() { return g_api; }

}  // namespace sh::coop
