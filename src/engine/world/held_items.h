// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// What the player character holds in a hand (a weapon, a cutscene object): per item the model
// file, the texture file and the material name the model's texture binds to, and the hand.
// Data: gamedata/config/held_items.json (a mod replaces the file whole); the game loads and draws
// it.

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "formats/common/status.h"

namespace sh::world {

// Where an item texture goes in video memory.
struct HeldItemImage {
    std::uint8_t tpage[2] = {0, 0};
    std::uint8_t u = 0;
    std::uint8_t v = 0;
    std::int16_t clut_x = 0;
    std::int16_t clut_y = 0;
};

struct HeldItemDef {
    std::string item;                          // item name (gamedata/items); "none" for an empty hand
    std::optional<std::string> texture_name;   // material name; absent keeps the previous one
    std::string texture;                       // game file of the texture; empty: none to read
    std::string model;                         // game file of the model or a mod's .glb; empty: nothing drawn
    bool left_hand = false;
    // How the model sits in the hand, in the model file's own axes (metres, degrees): turned about x, then y, then z,
    // scaled, then moved. The default leaves it as the file has it (the game's models are made for the hand).
    std::array<double, 3> offset{0.0, 0.0, 0.0};
    std::array<double, 3> rotation{0.0, 0.0, 0.0};
    double scale = 1.0;
    bool placed() const {
        return scale != 1.0 || offset != std::array<double, 3>{} || rotation != std::array<double, 3>{};
    }

    // A mod's own model (a .glb of its convert/models/): drawn as it is, no game file is read for it.
    bool own_model() const { return model.ends_with(".glb"); }
};

struct HeldItems {
    HeldItemImage image_shared;    // an item without its own texture (the character's sheet)
    HeldItemImage image_own;       // an item that reads its own texture file
    std::vector<HeldItemDef> items;

    static Result<HeldItems> parse(std::string_view json);

    // nullptr: the item has no entry (nothing to read, the material name stays).
    const HeldItemDef* find(std::string_view item) const;
    const HeldItemImage& image_for(const HeldItemDef* def) const {
        return def != nullptr && !def->texture.empty() ? image_own : image_shared;
    }
};

}  // namespace sh::world
