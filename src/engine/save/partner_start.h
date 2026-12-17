// SPDX-License-Identifier: GPL-3.0-or-later
//
// A shared game begun from the host's save (docs/coop/architecture.md, section 5): every joiner plays in the host's
// world (map, flags, story, difficulty, the monsters' state) with his own body and his own things.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "engine/coop/coop_link.h"
#include "engine/save/save_game.h"

namespace sh::save {

inline constexpr std::int32_t kPartnerFullHealth = 100 << 12;  // Q12, a new game's health

struct PartnerStart {
    SaveGame game;                            // the save the joiner's game loads
    std::optional<coop::SavedPartner> saved;  // his entry in the host's save, by his name: what he carried
};

// The joiner `name`'s start from the host's save `host`. His health is his saved one (else full) and his inventory
// is empty: the caller hands him what he carried or the starting kit. He stands where the host stands, facing as he
// does (the session draws the players placed together as ghosts until they step apart). The host's options and
// partners stay out. He is found by his game's id `id` first (when both have one), then by his name; the entry of
// the host's own share never.
PartnerStart partner_start(const SaveGame& host, std::string_view name, std::string_view id = {});

}  // namespace sh::save
