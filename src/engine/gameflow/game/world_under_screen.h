// SPDX-License-Identifier: GPL-3.0-or-later
//
// The world of a shared game under a full-screen screen (the inventory, the paper map, the options, an examined
// picture): the partners' worlds go on, so this one must too (docs/coop/architecture.md). Only the multiplayer
// session calls it; a game alone never does.
#pragma once

namespace sh::gameflow::game {

// One update of the monsters and of the player's body as play runs them, with no input (it goes to the screen), no
// camera, no events and no room changes. What it draws is left in the frame's lists: the caller drops it.
void update_world_under_screen();

}  // namespace sh::gameflow::game
