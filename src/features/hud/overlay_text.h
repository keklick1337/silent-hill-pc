// SPDX-License-Identifier: GPL-3.0-or-later
//
// Lines of text in any of the game's languages on the overlay (the developer panels: the free camera's, the debug
// panel). A line is rasterised once by the fonts of gamedata/font and, for the characters they lack, the system's
// (engine/app/screen_kit/text_raster.h), kept as a coverage texture and tinted when drawn. Lines not drawn for a
// while are dropped. Coordinates are pixels of the picture (sh::overlay::Space::Picture).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "render/overlay/overlay.h"

namespace sh::hud {

struct TextExtent {
    float width = 0.0f;
    float height = 0.0f;
};

// Rows of a line's ink, measured from the top of the line as drawn.
struct InkBand {
    float top = 0.0f;
    float height = 0.0f;
};

enum class TextAlign { Left, Right, Centre };

class OverlayText {
public:
    // The size the line takes at `px` (the em height in pixels).
    TextExtent measure(std::string_view utf8, float px);
    // Draws the line with its top at y; x is its left edge, right edge or centre as `align` says. Returns its width.
    float draw(std::string_view utf8, float px, float x, float y, const sh::overlay::Color& color,
               TextAlign align = TextAlign::Left);
    // The line cut with "..." to fit `max_width`, drawn as above.
    float draw_fitted(std::string_view utf8, float px, float x, float y, float max_width,
                      const sh::overlay::Color& color, TextAlign align = TextAlign::Left);
    // Where a capital letter's ink lies in a line drawn at `px` (its top at 0): from the top of the capital to the
    // baseline. A panel centres this band to look centred whatever the line's descenders.
    InkBand cap_band(float px);
    // Splits `utf8` at spaces into lines of at most `max_width`.
    std::vector<std::string> wrap(std::string_view utf8, float px, float max_width);
};

OverlayText& overlay_text();

}  // namespace sh::hud
