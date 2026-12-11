// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// Pictures the game makes while it runs (a multiplayer character's inventory portrait drawn from his model) that
// stand in for a picture of the disc the next time the game reads it into video memory, over a mod's picture of it.
// Kept in memory only, never written to gamedata/ or a mod.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sh::app {

struct GeneratedPicture {
    std::vector<std::uint8_t> rgba;  // rows top first
    int width = 0;
    int height = 0;
};

// `disc_path` is the disc picture's path ("ITEM/HEROPIC2.TIM"; letter case does not matter).
void set_generated_picture(const std::string& disc_path, GeneratedPicture picture);
void clear_generated_picture(const std::string& disc_path);
// The picture that stands in for `disc_path`, nullptr when none does.
const GeneratedPicture* generated_picture(const std::string& disc_path);

}  // namespace sh::app
