// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/save/partner_start.h"

namespace sh::save {

PartnerStart partner_start(const SaveGame& host, std::string_view name) {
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
    return out;
}

}  // namespace sh::save
