// SPDX-License-Identifier: GPL-3.0-or-later
//
// An earned achievement (engine/achievements) and a counter's step shown as the notification toasts of the corner
// (engine/debug/overlay/toast_queue.h) with the badge at their left: "Achievement unlocked", the title and the points,
// or a counter's "12 / 50" and its bar. Several earned at once follow one another, each after the last has gone.
// config achievement_popups = 0 shows none (they are still earned).
#pragma once

namespace sh::hud {

// Registers the feeding of the toasts on the overlay; once at start.
void install_achievement_popups();

}  // namespace sh::hud
