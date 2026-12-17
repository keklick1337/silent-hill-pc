// SPDX-License-Identifier: GPL-3.0-or-later
//
// The host's save of a shared game holds what every player carries (docs/coop/rules.md, section 4, Saving): its own
// inventory is the union of all of them, and each player's own share is kept under his name. These are the sums and
// differences of such inventories, by item name.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "engine/coop/coop_link.h"

namespace sh::coop {

using ItemList = std::vector<SavedPartner::Item>;

// Whether two of an item add up (ammunition, a drink, a key: their counts sum) or are the same one (a weapon or a
// tool: one each, the larger count kept, a gun's rounds).
using ItemAddsUp = std::function<bool(const std::string& item)>;

// What `lists` carry together: the counts of an item that adds up summed, any other once with its largest count. In
// order of first appearance; nothing with a count below 1.
ItemList union_of(const std::vector<ItemList>& lists, const ItemAddsUp& adds_up);

// What `a` holds beyond `b`: of an item that adds up the count `a` has more, any other whole when `b` lacks it.
ItemList beyond(const ItemList& a, const ItemList& b, const ItemAddsUp& adds_up);

}  // namespace sh::coop
