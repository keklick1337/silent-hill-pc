// SPDX-License-Identifier: GPL-3.0-or-later
#include "features/coop/coop_marks.h"

#include <algorithm>
#include <cstddef>

namespace sh::features::coop {

namespace {

bool overlap(const MarkLabel& a, const MarkLabel& b) {
    return a.x - a.width * 0.5f < b.x + b.width * 0.5f && b.x - b.width * 0.5f < a.x + a.width * 0.5f &&
           a.top < b.top + b.height && b.top < a.top + a.height;
}

}  // namespace

void stack_marks(std::vector<MarkLabel>& labels, float gap) {
    std::stable_sort(labels.begin(), labels.end(),
                     [](const MarkLabel& a, const MarkLabel& b) { return a.player < b.player; });
    for (std::size_t i = 1; i < labels.size(); ++i) {
        MarkLabel& l = labels[i];
        // Each pass that moves it puts it above a label it covered; it never moves down.
        for (std::size_t pass = 0; pass <= i; ++pass) {
            bool moved = false;
            for (std::size_t j = 0; j < i; ++j) {
                if (!overlap(l, labels[j])) continue;
                l.top = labels[j].top - gap - l.height;
                moved = true;
            }
            if (!moved) break;
        }
    }
}

}  // namespace sh::features::coop
