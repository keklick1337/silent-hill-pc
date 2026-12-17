// SPDX-License-Identifier: GPL-3.0-or-later
//
// The host's save of a shared game holds every player's inventory together (src/engine/coop/inventory_union.h).
#include "engine/coop/inventory_union.h"
#include "framework/sh_test.h"

namespace {

// Ammunition, drinks and keys add up; the guns are one each.
bool adds_up(const std::string& item) { return item != "Handgun" && item != "Shotgun"; }

}  // namespace

SH_TEST(coop_inventory_union_sums_what_adds_up_and_keeps_one_weapon) {
    const sh::coop::ItemList host = {{"Handgun", 15}, {"HandgunBullets", 20}, {"HealthDrink", 1}};
    const sh::coop::ItemList cybil = {{"Handgun", 7}, {"HandgunBullets", 5}, {"Shotgun", 6}, {"ClassroomKey", 1}};
    const sh::coop::ItemList all = sh::coop::union_of({host, cybil}, adds_up);
    // In order of first appearance: the host's, then what only Cybil has.
    SH_CHECK(all ==
             sh::coop::ItemList(
                 {{"Handgun", 15}, {"HandgunBullets", 25}, {"HealthDrink", 1}, {"Shotgun", 6}, {"ClassroomKey", 1}}));
    // Nothing with no count, nothing nameless.
    SH_CHECK(sh::coop::union_of({{{"HealthDrink", 0}, {"", 3}}}, adds_up).empty());
}

SH_TEST(coop_inventory_beyond_is_what_one_player_added) {
    const sh::coop::ItemList host = {{"Handgun", 15}, {"HandgunBullets", 20}};
    const sh::coop::ItemList cybil = {{"Handgun", 7}, {"HandgunBullets", 5}, {"Shotgun", 6}, {"ClassroomKey", 1}};
    const sh::coop::ItemList all = sh::coop::union_of({host, cybil}, adds_up);
    // Cybil's share of the whole: her bullets, her shotgun and her key; the host has a handgun of his own.
    SH_CHECK(sh::coop::beyond(all, host, adds_up) ==
             sh::coop::ItemList({{"HandgunBullets", 5}, {"Shotgun", 6}, {"ClassroomKey", 1}}));
    // Taken out of the whole it leaves the host's own.
    SH_CHECK(sh::coop::beyond(host, all, adds_up).empty());
    SH_CHECK(sh::coop::beyond(all, all, adds_up).empty());
}
