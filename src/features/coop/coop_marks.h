// SPDX-License-Identifier: GPL-3.0-or-later
//
// The partners' name marks over their heads (coop_world.cpp, overlay): names that would cover each other on the
// screen (players standing in one spot) are stacked one above another, in the order of the players, and only while
// they overlap. tests/coop/marks_test.cpp checks it.
#pragma once

#include <vector>

namespace sh::features::coop {

struct MarkLabel {
    int player = 0;
    float x = 0.f;    // centre
    float top = 0.f;  // screen y of its top (y grows downwards)
    float width = 0.f, height = 0.f;
};

// Each label in the order of `player` keeps its place unless it overlaps one placed before it; then it goes just
// above that one (`gap` between them), and again while it overlaps another. Labels only move up.
void stack_marks(std::vector<MarkLabel>& labels, float gap);

}  // namespace sh::features::coop
