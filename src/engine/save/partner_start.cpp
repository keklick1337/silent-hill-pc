// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/save/partner_start.h"

#include <cmath>

namespace sh::save {

PartnerStart partner_start(const SaveGame& host, std::string_view name, int place, std::int32_t distance) {
    PartnerStart out;
    for (const coop::SavedPartner& p : host.partners) {
        if (p.name == name) {
            out.saved = p;
            break;
        }
    }
    SaveGame& g = out.game;
    g = host;
    g.items.clear();
    g.equipped = Ref::of_number(0);
    g.health = out.saved && out.saved->health > 0 ? out.saved->health : kPartnerFullHealth;
    g.health_saturation = 0;
    g.partners.clear();
    g.options.reset();

    const int row = place < 1 ? 1 : (place + 1) / 2;
    const double side = place % 2 == 0 ? -1.0 : 1.0;
    const double a = host.rotation_y * (2.0 * 3.14159265358979 / 4096.0);
    const double d = static_cast<double>(distance) * row * side;
    // To the host's right as a late joiner arrives (Session::give_kit), so the two do not start inside each other.
    g.position_x = host.position_x + static_cast<std::int32_t>(std::lround(std::cos(a) * d));
    g.position_z = host.position_z - static_cast<std::int32_t>(std::lround(std::sin(a) * d));
    return out;
}

}  // namespace sh::save
