// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// A horizontal band the 2D commands are cut to: what lies above or below it is left out, a command across its edge
// is cut there (texture coordinates and colours follow the cut). A scrolling list sets it to its viewport so rows
// slide out of it partly visible, as a scissor does, while everything else is drawn whole.

#pragma once

#include "render/draw2d/draw2d.h"

#include <optional>
#include <vector>

namespace sh::draw2d {

struct ClipBand {
    int y0 = 0, y1 = 0;  // draw-offset pixels, y0 <= y < y1
};

// The pieces of `command` inside `band` appended to `out` (none when it lies outside; the command itself when it
// lies inside or is no drawing). A cut quad stays one quad when its edges run up and down; other shapes become
// triangles.
void clip_to_band(const Command& command, const ClipBand& band, std::vector<Command>& out);

// The band submit() cuts to while set; set() nests nothing: the last call wins, clear() ends it.
void set_clip_band(const ClipBand& band);
void clear_clip_band();
const std::optional<ClipBand>& clip_band();

}  // namespace sh::draw2d
