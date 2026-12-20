// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The Crosshair page (Options > Gameplay > Crosshair Settings): the crosshair_* rows of config.cfg, the page's live
// preview (the native panel "crosshair.preview") and its Reset (options.crosshair_reset).

namespace sh::menu {
class Registry;
}

namespace sh::ui {

void register_crosshair_rows(sh::menu::Registry& reg);
// Every crosshair_* key back to its default (`crosshair` itself stays as it is).
void reset_crosshair();

}  // namespace sh::ui
