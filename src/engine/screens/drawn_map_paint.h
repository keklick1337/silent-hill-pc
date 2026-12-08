// SPDX-License-Identifier: GPL-3.0-or-later
//
// The drawn map's strokes as a picture: pencil lines that waver, run a little past their corners and show the grain
// of the paper and the door marks in red pencil (Harry's arrow is the host's, over it). The picture covers the whole
// paper picture of the style (paper_size) at any size, transparent where nothing is drawn; the paper goes under it.
#pragma once

#include "engine/screens/drawn_map.h"

#include <cstdint>
#include <vector>

namespace sh::screens {

// Sheet metres to pixels of a picture: x = left + x * scale, y = top - z * scale (north up).
struct DrawnMapView {
    float scale = 1.0f;
    float left = 0.0f, top = 0.0f;
    float pixels_per_paper = 1.0f;  // picture pixels per pixel of the paper picture
    DrawnMapPoint to_pixel(DrawnMapPoint p) const { return {left + p.x * scale, top - p.z * scale}; }
};

// The view that puts the drawing in the middle of the style's area at the largest scale between `min_scale` and
// `max_scale` (paper pixels a metre) that fits. A drawing too large for the area at `min_scale` is centred on Harry.
DrawnMapView drawn_map_fit(const DrawnMapDrawing& drawing, const DrawnMapStyle& style, float min_scale, float max_scale,
                           int width, int height);

// RGBA, `width` x `height`, top row first, straight alpha.
std::vector<std::uint8_t> drawn_map_paint(const DrawnMapDrawing& drawing, const DrawnMapStyle& style,
                                          const DrawnMapView& view, int width, int height);

}  // namespace sh::screens
