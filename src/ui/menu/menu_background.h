// SPDX-License-Identifier: GPL-3.0-or-later
// The picture under a menu (sh::menu::Background): a picture file of gamedata/ or a mod, or a frame of a disc movie,
// read once when a page asks for it and drawn over the menu's black as a replacement sheet (no video memory is used),
// placed and faded at its sides as the page says.
#pragma once

#include "engine/menu/menu_model.h"

namespace sh::ui {

// Draws `bg` under the menu this frame; `span_left` .. `span_right` is the menu space's x range on the window (320
// wide at 4:3). The picture is darkened left of `text_right` (the menu's text column) and brightens over the next
// units, and the same under `text_below` (the help line), so text never lies on it. Nothing is drawn while the picture
// cannot be read (the menu stays on black; the log says why once).
void draw_menu_background(const sh::menu::Background& bg, int span_left, int span_right, int text_right,
                          int text_below);

}  // namespace sh::ui
