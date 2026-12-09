// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/coop/coop_link.h"

namespace sh::coop {

Link& link() {
    static Link l;
    return l;
}

}  // namespace sh::coop
