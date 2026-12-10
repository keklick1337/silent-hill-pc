// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "render/draw2d/draw2d_clip.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace sh::draw2d {

namespace {

std::optional<ClipBand>& active_band() {
    static std::optional<ClipBand> band;
    return band;
}

struct Vert {
    float x = 0, y = 0, u = 0, v = 0, r = 0, g = 0, b = 0;
};

Vert lerp(const Vert& a, const Vert& b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.u + (b.u - a.u) * t, a.v + (b.v - a.v) * t,
            a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

std::int16_t px(float v) { return static_cast<std::int16_t>(std::lround(v)); }
std::uint8_t byte(float v) { return static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L)); }

Vert vert_of(const Polygon& p, int i) {
    const Rgb c = p.gouraud ? p.color[i] : p.color[0];
    return {static_cast<float>(p.xy[i].x), static_cast<float>(p.xy[i].y), static_cast<float>(p.uv[i].u),
            static_cast<float>(p.uv[i].v), static_cast<float>(c.r),       static_cast<float>(c.g),
            static_cast<float>(c.b)};
}

void put(Polygon& p, int i, const Vert& v) {
    p.xy[i] = {px(v.x), px(v.y)};
    p.uv[i] = {byte(v.u), byte(v.v)};
    if (p.gouraud) p.color[i] = {byte(v.r), byte(v.g), byte(v.b)};
}

// One side of the band: keeps the part of the convex polygon with y >= edge (keep_below) or y <= edge.
std::vector<Vert> cut(const std::vector<Vert>& in, float edge, bool keep_below) {
    std::vector<Vert> out;
    const auto inside = [&](const Vert& v) { return keep_below ? v.y >= edge : v.y <= edge; };
    for (std::size_t i = 0; i < in.size(); ++i) {
        const Vert& a = in[i];
        const Vert& b = in[(i + 1) % in.size()];
        if (inside(a)) out.push_back(a);
        if (inside(a) != inside(b)) out.push_back(lerp(a, b, (edge - a.y) / (b.y - a.y)));
    }
    return out;
}

void clip_polygon(const Polygon& p, const ClipBand& band, std::vector<Command>& out) {
    const float y0 = static_cast<float>(band.y0), y1 = static_cast<float>(band.y1);
    float top = p.xy[0].y, bottom = p.xy[0].y;
    for (int i = 1; i < p.count; ++i) {
        top = std::min<float>(top, p.xy[i].y);
        bottom = std::max<float>(bottom, p.xy[i].y);
    }
    if (bottom <= y0 || top >= y1) return;
    if (top >= y0 && bottom <= y1) {
        out.emplace_back(p);
        return;
    }
    // A quad whose corners sit on two rows (a glyph, a band, a box): each corner slides along the edge to its
    // partner on the other row, so it stays one quad with no seam. Edges of the hardware order: 0-1, 0-2, 1-3, 2-3.
    if (p.count == 4) {
        static constexpr std::array<std::array<int, 2>, 4> kEdges = {{{1, 2}, {0, 3}, {0, 3}, {1, 2}}};
        bool rows = true;
        std::array<int, 4> partner{};
        for (int i = 0; i < 4 && rows; ++i) {
            const int a = kEdges[i][0], b = kEdges[i][1];
            const bool top_i = p.xy[i].y == top;
            if (!top_i && p.xy[i].y != bottom) rows = false;
            const int other = (p.xy[a].y == top) != top_i ? a : ((p.xy[b].y == top) != top_i ? b : -1);
            if (other < 0) rows = false;
            partner[i] = other;
        }
        if (rows && bottom > top) {
            Polygon q = p;
            for (int i = 0; i < 4; ++i) {
                const Vert v = vert_of(p, i);
                const Vert w = vert_of(p, partner[i]);
                const float want = v.y == top ? std::max(top, y0) : std::min(bottom, y1);
                put(q, i, lerp(v, w, (want - v.y) / (w.y - v.y)));
            }
            if (!p.gouraud) q.color[0] = p.color[0];
            out.emplace_back(q);
            return;
        }
    }
    // Anything else: each triangle cut on its own and fanned out again.
    const int tris = p.count == 4 ? 2 : 1;
    for (int t = 0; t < tris; ++t) {
        std::vector<Vert> poly = {vert_of(p, t), vert_of(p, t + 1), vert_of(p, t + 2)};
        poly = cut(cut(poly, y0, true), y1, false);
        for (std::size_t i = 1; i + 1 < poly.size(); ++i) {
            Polygon q = p;
            q.count = 3;
            q.gouraud = p.gouraud;
            put(q, 0, poly[0]);
            put(q, 1, poly[i]);
            put(q, 2, poly[i + 1]);
            out.emplace_back(q);
        }
    }
}

int fixed_size(RectSize size) {
    switch (size) {
        case RectSize::Px1:
            return 1;
        case RectSize::Px8:
            return 8;
        case RectSize::Px16:
            return 16;
        case RectSize::Free:
            break;
    }
    return 0;
}

// A rectangle of `at`/`w`/`h` cut to the band; false when nothing is left. Returns the rows cut off its top.
template <typename Rect>
bool clip_rect(Rect& r, const ClipBand& band, int* cut_top) {
    const int side = fixed_size(r.size);
    const int w = side > 0 ? side : r.w, h = side > 0 ? side : r.h;
    const int y = r.at.y;
    const int top = std::max(y, band.y0), bottom = std::min(y + h, band.y1);
    if (bottom <= top) return false;
    *cut_top = top - y;
    if (top == y && bottom == y + h) return true;
    r.size = RectSize::Free;
    r.w = static_cast<std::uint16_t>(w);
    r.h = static_cast<std::uint16_t>(bottom - top);
    r.at.y = static_cast<std::int16_t>(top);
    return true;
}

}  // namespace

void clip_to_band(const Command& command, const ClipBand& band, std::vector<Command>& out) {
    if (const auto* p = std::get_if<Polygon>(&command)) {
        clip_polygon(*p, band, out);
    } else if (const auto* s = std::get_if<Sprite>(&command)) {
        Sprite c = *s;
        int cut_top = 0;
        if (clip_rect(c, band, &cut_top)) {
            c.uv.v = static_cast<std::uint8_t>(c.uv.v + cut_top);
            out.emplace_back(c);
        }
    } else if (const auto* f = std::get_if<Fill>(&command)) {
        Fill c = *f;
        int cut_top = 0;
        if (clip_rect(c, band, &cut_top)) out.emplace_back(c);
    } else if (const auto* l = std::get_if<Line>(&command)) {
        // Each segment on its own: a one-pixel line cut at the band's edges.
        for (int i = 0; i + 1 < l->count; ++i) {
            Vert a{static_cast<float>(l->xy[i].x), static_cast<float>(l->xy[i].y)};
            Vert b{static_cast<float>(l->xy[i + 1].x), static_cast<float>(l->xy[i + 1].y)};
            const Rgb ca = l->color[l->gouraud ? i : 0], cb = l->color[l->gouraud ? i + 1 : 0];
            a.r = ca.r, a.g = ca.g, a.b = ca.b;
            b.r = cb.r, b.g = cb.g, b.b = cb.b;
            const float y0 = static_cast<float>(band.y0), y1 = static_cast<float>(band.y1 - 1);
            if ((a.y < y0 && b.y < y0) || (a.y > y1 && b.y > y1)) continue;
            const auto clamp_end = [&](Vert& v, const Vert& o) {
                if (v.y < y0) v = lerp(v, o, (y0 - v.y) / (o.y - v.y));
                if (v.y > y1) v = lerp(v, o, (y1 - v.y) / (o.y - v.y));
            };
            clamp_end(a, b);
            clamp_end(b, a);
            Line c = *l;
            c.count = 2;
            c.xy[0] = {px(a.x), px(a.y)};
            c.xy[1] = {px(b.x), px(b.y)};
            c.color[0] = {byte(a.r), byte(a.g), byte(a.b)};
            c.color[1] = {byte(b.r), byte(b.g), byte(b.b)};
            out.emplace_back(c);
        }
    } else {
        out.push_back(command);
    }
}

void set_clip_band(const ClipBand& band) { active_band() = band; }
void clear_clip_band() { active_band().reset(); }

const std::optional<ClipBand>& clip_band() { return active_band(); }

}  // namespace sh::draw2d
