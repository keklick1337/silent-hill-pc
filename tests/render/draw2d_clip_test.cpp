// SPDX-License-Identifier: GPL-3.0-or-later
#include "framework/sh_test.h"
#include "render/draw2d/draw2d_clip.h"

#include <variant>
#include <vector>

using namespace sh::draw2d;

namespace {

Polygon glyph_quad() {
    // A glyph's quad in the hardware order: top-left, bottom-left, top-right, bottom-right; texels 10..25 tall.
    Polygon p;
    p.textured = true;
    p.xy[0] = {0, 0};
    p.xy[1] = {0, 16};
    p.xy[2] = {8, 0};
    p.xy[3] = {8, 16};
    p.uv[0] = {0, 10};
    p.uv[1] = {0, 26};
    p.uv[2] = {8, 10};
    p.uv[3] = {8, 26};
    return p;
}

}  // namespace

SH_TEST(draw2d_clip_keeps_inside_drops_outside) {
    std::vector<Command> out;
    clip_to_band(glyph_quad(), {-10, 30}, out);
    SH_CHECK(out.size() == 1 && std::get<Polygon>(out[0]) == glyph_quad());
    out.clear();
    clip_to_band(glyph_quad(), {16, 30}, out);
    SH_CHECK(out.empty());
    out.clear();
    clip_to_band(DrawMode{}, {0, 1}, out);
    SH_CHECK(out.size() == 1);
}

SH_TEST(draw2d_clip_cuts_a_quad_with_its_texture) {
    std::vector<Command> out;
    clip_to_band(glyph_quad(), {4, 12}, out);
    SH_CHECK(out.size() == 1);
    const Polygon& q = std::get<Polygon>(out[0]);
    SH_CHECK(q.count == 4 && q.xy[0].y == 4 && q.xy[2].y == 4 && q.xy[1].y == 12 && q.xy[3].y == 12);
    SH_CHECK(q.uv[0].v == 14 && q.uv[1].v == 22 && q.xy[2].x == 8);
}

SH_TEST(draw2d_clip_cuts_sprites_fills_and_triangles) {
    std::vector<Command> out;
    Sprite s;
    s.at = {0, 0};
    s.size = RectSize::Px8;
    s.uv = {0, 40};
    clip_to_band(s, {3, 100}, out);
    SH_CHECK(out.size() == 1);
    const Sprite& c = std::get<Sprite>(out[0]);
    SH_CHECK(c.size == RectSize::Free && c.w == 8 && c.h == 5 && c.at.y == 3 && c.uv.v == 43);
    out.clear();
    Fill f;
    f.at = {0, 0};
    f.w = 10;
    f.h = 10;
    clip_to_band(f, {0, 4}, out);
    SH_CHECK(out.size() == 1 && std::get<Fill>(out[0]).h == 4);
    out.clear();
    Polygon t;
    t.count = 3;
    t.xy[0] = {0, 0};
    t.xy[1] = {10, 10};
    t.xy[2] = {0, 20};
    clip_to_band(t, {5, 15}, out);
    SH_CHECK(!out.empty());
    for (const Command& c2 : out) {
        const Polygon& p = std::get<Polygon>(c2);
        for (int i = 0; i < p.count; ++i) SH_CHECK(p.xy[i].y >= 5 && p.xy[i].y <= 15);
    }
}
