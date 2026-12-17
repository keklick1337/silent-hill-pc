// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/coop/inventory_union.h"

#include <algorithm>

namespace sh::coop {

namespace {

SavedPartner::Item* find(ItemList& list, const std::string& item) {
    const auto it = std::find_if(list.begin(), list.end(), [&](const SavedPartner::Item& i) { return i.item == item; });
    return it != list.end() ? &*it : nullptr;
}

std::int32_t count_of(const ItemList& list, const std::string& item) {
    std::int32_t n = 0;
    for (const SavedPartner::Item& i : list) {
        if (i.item == item && i.count > 0) n += i.count;
    }
    return n;
}

}  // namespace

ItemList union_of(const std::vector<ItemList>& lists, const ItemAddsUp& adds_up) {
    ItemList out;
    for (const ItemList& list : lists) {
        for (const SavedPartner::Item& i : list) {
            if (i.item.empty() || i.count <= 0) continue;
            SavedPartner::Item* have = find(out, i.item);
            if (have == nullptr) {
                out.push_back(i);
            } else if (adds_up(i.item)) {
                have->count += i.count;
            } else {
                have->count = std::max(have->count, i.count);
            }
        }
    }
    return out;
}

ItemList beyond(const ItemList& a, const ItemList& b, const ItemAddsUp& adds_up) {
    ItemList out;
    for (const SavedPartner::Item& i : union_of({a}, adds_up)) {
        const std::int32_t other = count_of(b, i.item);
        if (adds_up(i.item)) {
            if (i.count > other) out.push_back({i.item, i.count - other});
        } else if (other == 0) {
            out.push_back(i);
        }
    }
    return out;
}

}  // namespace sh::coop
