// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The inventory portrait of a multiplayer character who has none of his own (character.json "as_player" without a
// "portrait"): his head and shoulders drawn off screen from the model he wears, standing as the player stands, by
// the engine's scene renderer (render/gpu/offscreen_scene.h), once a run per character and kept in memory only. It
// stands in for the player's portrait picture (Harry's ITEM/HEROPIC2.TIM) while he wears that character; a character
// with a portrait of its own shows that one, the player's own character his own.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sh::console {
class Registry;
}
namespace sh::chara {
struct CharacterDef;
}

namespace sh::features::coop {

struct Portrait {
    std::vector<std::uint8_t> rgba;  // rows top first; the background is transparent
    int width = 0;
    int height = 0;
};

// The player wears `worn` from now on (nullptr: his own character): its drawn portrait stands in for the player's
// once it is ready, when the character has none of its own.
void wear_portrait(const sh::chara::CharacterDef* worn);
// A player who is out watches a partner who plays `character` (a coop.json id or a chara/ name): the inventory shows
// that one's portrait instead of his own; "" gives his own back. Called every frame while it may change.
void watch_portrait(const std::string& character);
// Once a frame: collects a picture drawn since the last frame.
void portrait_frame();
// The drawn portrait of the character type `type` (a chara/ folder name), nullptr while it is not drawn yet or when
// it cannot be (no model, no player animation). Starts drawing it when it was never asked for.
const Portrait* portrait_of(const std::string& type);

// The picture a menu shows beside a character (the lobby): his own portrait picture when he has one (character.json
// "portrait", or "as_player" "portrait"), else the one drawn from his model; nullptr while neither is ready.
const Portrait* menu_portrait_of(const std::string& type);

// `coop_portrait <type> <png>`: draws a character's portrait into a PNG file (to check how one looks).
void register_portrait_commands(sh::console::Registry& registry);

}  // namespace sh::features::coop
