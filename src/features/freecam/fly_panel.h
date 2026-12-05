// SPDX-License-Identifier: GPL-3.0-or-later
//
// The free camera's card in the top right corner while it flies: the speed ladder and the speed it moves at, the
// precise mode and the fog, where the camera is and where it looks, and the developer keys that steer it, in the
// language in force. Its own key (devkey_freecam_panel, F1) or the pad's Select folds it away.
#pragma once

namespace sh::freecam {

// Queues the card on the overlay. Called after the frame has been captured, so the card is never in a picture.
void draw_fly_panel();

}  // namespace sh::freecam
