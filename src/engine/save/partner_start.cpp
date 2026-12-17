// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/save/partner_start.h"

namespace sh::save {

PartnerStart partner_start(const SaveGame& host, std::string_view name, std::string_view id) {
    PartnerStart out;
    // His game's id first (a nickname may have changed), then his name; the host's own share is never a joiner's.
    for (const bool by_id : {true, false}) {
        if (by_id && id.empty()) continue;
        for (const coop::SavedPartner& p : host.partners) {
            if (!p.host && (by_id ? p.id == id : p.name == name)) {
                out.saved = p;
                break;
            }
        }
        if (out.saved) break;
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
