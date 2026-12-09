// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/coop/comms_link.h"

namespace sh::coop {

Comms& comms() {
    static Comms c;
    return c;
}

}  // namespace sh::coop
