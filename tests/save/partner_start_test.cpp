// SPDX-License-Identifier: GPL-3.0-or-later
//
// partner_start (src/engine/save/partner_start.h): a joiner's start from the host's save keeps the host's world,
// takes the joiner's own health and things by his name, leaves out the host's and stands him beside the host.
#include "framework/sh_test.h"
#include "engine/save/partner_start.h"

namespace {

using sh::save::PartnerStart;
using sh::save::Ref;
using sh::save::SaveGame;

constexpr std::int32_t kMetre = 1 << 12;

SaveGame host_save() {
    SaveGame g;
    g.map = Ref::of_name("map1_s01");
    g.difficulty = 1;
    g.story = "some_mod:main";
    g.health = 40 << 12;
    g.health_saturation = 300;
    g.position_x = 10 * kMetre;
    g.position_z = -3 * kMetre;
    g.rotation_y = 0;
    g.equipped = Ref::of_name("Handgun");
    sh::save::InventoryEntry knife;
    knife.slot = 0;
    knife.item = Ref::of_name("KitchenKnife");
    knife.count = 1;
    g.items.push_back(knife);
    g.flags = {"M1S00_GoldMedallionPlaced"};
    g.options.emplace();
    sh::coop::SavedPartner p;
    p.name = "Ann";
    p.character = "Cybil";
    p.health = 60 << 12;
    p.items = {{"Ampoule", 2}, {"Handgun", 1}};
    g.partners.push_back(p);
    return g;
}

SH_TEST(partner_start_keeps_the_world_and_drops_the_hosts_own) {
    const SaveGame host = host_save();
    const PartnerStart s = sh::save::partner_start(host, "Bob", 1, 2 * kMetre);
    SH_CHECK(s.game.map == host.map);
    SH_CHECK(s.game.flags == host.flags);
    SH_CHECK(s.game.difficulty == 1);
    SH_CHECK(s.game.story == "some_mod:main");
    SH_CHECK(s.game.items.empty());
    SH_CHECK(s.game.equipped == Ref::of_number(0));
    SH_CHECK(s.game.partners.empty());
    SH_CHECK(!s.game.options.has_value());
    SH_CHECK(s.game.health_saturation == 0);
}

SH_TEST(partner_start_finds_the_joiner_by_name) {
    const SaveGame host = host_save();
    const PartnerStart ann = sh::save::partner_start(host, "Ann", 1, kMetre);
    SH_CHECK(ann.saved.has_value());
    SH_CHECK(ann.saved->items.size() == 2);
    SH_CHECK(ann.game.health == 60 << 12);

    const PartnerStart bob = sh::save::partner_start(host, "Bob", 1, kMetre);
    SH_CHECK(!bob.saved.has_value());
    SH_CHECK(bob.game.health == sh::save::kPartnerFullHealth);  // a new player starts whole
}

SH_TEST(partner_start_places_joiners_on_both_sides_of_the_host) {
    SaveGame host = host_save();
    const PartnerStart first = sh::save::partner_start(host, "A", 1, 2 * kMetre);
    SH_CHECK(first.game.position_x == host.position_x + 2 * kMetre);
    SH_CHECK(first.game.position_z == host.position_z);
    const PartnerStart second = sh::save::partner_start(host, "B", 2, 2 * kMetre);
    SH_CHECK(second.game.position_x == host.position_x - 2 * kMetre);
    const PartnerStart third = sh::save::partner_start(host, "C", 3, 2 * kMetre);
    SH_CHECK(third.game.position_x == host.position_x + 4 * kMetre);

    host.rotation_y = 1024;  // a quarter turn: the side is along z
    const PartnerStart turned = sh::save::partner_start(host, "A", 1, 2 * kMetre);
    SH_CHECK(turned.game.position_x == host.position_x);
    SH_CHECK(turned.game.position_z == host.position_z - 2 * kMetre);
}

}  // namespace
