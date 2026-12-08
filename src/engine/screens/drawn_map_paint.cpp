// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/screens/drawn_map_paint.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace sh::screens {

namespace {

std::uint32_t hash(std::uint32_t h) {
    h ^= h >> 16;
    h *= 0x7feb352dU;
    h ^= h >> 15;
    h *= 0x846ca68bU;
    h ^= h >> 16;
    return h;
}

float unit(std::uint32_t h) { return static_cast<float>(hash(h) & 0xFFFFFFu) / static_cast<float>(0xFFFFFFu); }

// Smooth noise in -1..1 along one line: values at whole steps, eased between them.
float wave(std::uint32_t seed, float t) {
    const float f = std::floor(t);
    const auto i = static_cast<std::uint32_t>(static_cast<std::int32_t>(f));
    const float a = unit(seed ^ (i * 0x9E3779B9u)) * 2.0f - 1.0f;
    const float b = unit(seed ^ ((i + 1) * 0x9E3779B9u)) * 2.0f - 1.0f;
    const float x = t - f;
    const float s = x * x * (3.0f - 2.0f * x);
    return a + (b - a) * s;
}

// The paper's tooth: graphite catches on some pixels more than on others.
float grain(int x, int y) {
    const float fine = unit(static_cast<std::uint32_t>(x) * 73856093u ^ static_cast<std::uint32_t>(y) * 19349663u);
    const float coarse =
        unit(static_cast<std::uint32_t>(x / 3) * 83492791u ^ static_cast<std::uint32_t>(y / 3) * 2654435761u);
    return 0.5f + 0.3f * fine + 0.2f * coarse;
}

class Canvas {
public:
    Canvas(int w, int h)
        : w_(w),
          h_(h),
          rgb_(static_cast<std::size_t>(w) * h * 3, 0.0f),
          alpha_(static_cast<std::size_t>(w) * h, 0.0f),
          cover_(static_cast<std::size_t>(w) * h, 0.0f) {}

    // One stroke: its pieces are gathered first, so where they overlap the stroke is not darker.
    void capsule(float ax, float ay, float bx, float by, float width) {
        const float r = width * 0.5f;
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min(ax, bx) - r - 1.0f)));
        const int x1 = std::min(w_ - 1, static_cast<int>(std::ceil(std::max(ax, bx) + r + 1.0f)));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min(ay, by) - r - 1.0f)));
        const int y1 = std::min(h_ - 1, static_cast<int>(std::ceil(std::max(ay, by) + r + 1.0f)));
        const float dx = bx - ax, dy = by - ay;
        const float len2 = dx * dx + dy * dy;
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++) {
                const float px = static_cast<float>(x) + 0.5f - ax, py = static_cast<float>(y) + 0.5f - ay;
                const float t = len2 > 0.0f ? std::clamp((px * dx + py * dy) / len2, 0.0f, 1.0f) : 0.0f;
                const float ex = px - dx * t, ey = py - dy * t;
                const float c = std::clamp(r + 0.5f - std::sqrt(ex * ex + ey * ey), 0.0f, 1.0f);
                if (c > 0.0f) {
                    touch(x, y, c);
                }
            }
        }
    }

    void fill_triangle(const DrawnMapPoint (&p)[3]) {
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({p[0].x, p[1].x, p[2].x}))));
        const int x1 = std::min(w_ - 1, static_cast<int>(std::ceil(std::max({p[0].x, p[1].x, p[2].x}))));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min({p[0].z, p[1].z, p[2].z}))));
        const int y1 = std::min(h_ - 1, static_cast<int>(std::ceil(std::max({p[0].z, p[1].z, p[2].z}))));
        const auto side = [](DrawnMapPoint a, DrawnMapPoint b, float x, float y) {
            return (b.x - a.x) * (y - a.z) - (b.z - a.z) * (x - a.x);
        };
        const float orient = side(p[0], p[1], p[2].x, p[2].z) >= 0.0f ? 1.0f : -1.0f;
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++) {
                int inside = 0;
                for (int s = 0; s < 16; s++) {
                    const float sx = static_cast<float>(x) + (static_cast<float>(s % 4) + 0.5f) / 4.0f;
                    const float sy = static_cast<float>(y) + (static_cast<float>(s / 4) + 0.5f) / 4.0f;
                    if (side(p[0], p[1], sx, sy) * orient >= 0.0f && side(p[1], p[2], sx, sy) * orient >= 0.0f &&
                        side(p[2], p[0], sx, sy) * orient >= 0.0f) {
                        inside++;
                    }
                }
                if (inside > 0) {
                    touch(x, y, static_cast<float>(inside) / 16.0f);
                }
            }
        }
    }

    // Lays the gathered stroke down in `color`, through the paper's grain when `grainy`.
    void put(const DrawnMapColor& color, float strength, bool grainy) {
        const float cr = color.r / 255.0f, cg = color.g / 255.0f, cb = color.b / 255.0f;
        for (const std::size_t i : touched_) {
            const int x = static_cast<int>(i % static_cast<std::size_t>(w_)),
                      y = static_cast<int>(i / static_cast<std::size_t>(w_));
            const float a =
                std::clamp(cover_[i] * strength * (color.a / 255.0f) * (grainy ? grain(x, y) : 1.0f), 0.0f, 1.0f);
            cover_[i] = 0.0f;
            rgb_[i * 3 + 0] = cr * a + rgb_[i * 3 + 0] * (1.0f - a);
            rgb_[i * 3 + 1] = cg * a + rgb_[i * 3 + 1] * (1.0f - a);
            rgb_[i * 3 + 2] = cb * a + rgb_[i * 3 + 2] * (1.0f - a);
            alpha_[i] = a + alpha_[i] * (1.0f - a);
        }
        touched_.clear();
    }

    std::vector<std::uint8_t> rgba() const {
        std::vector<std::uint8_t> out(static_cast<std::size_t>(w_) * h_ * 4, 0);
        for (std::size_t i = 0; i < alpha_.size(); i++) {
            const float a = alpha_[i];
            if (a <= 0.0f) {
                continue;
            }
            for (int c = 0; c < 3; c++) {
                out[i * 4 + c] =
                    static_cast<std::uint8_t>(std::lround(std::clamp(rgb_[i * 3 + c] / a, 0.0f, 1.0f) * 255.0f));
            }
            out[i * 4 + 3] = static_cast<std::uint8_t>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
        }
        return out;
    }

private:
    void touch(int x, int y, float c) {
        const std::size_t i = static_cast<std::size_t>(y) * w_ + x;
        if (cover_[i] == 0.0f) {
            touched_.push_back(i);
        }
        cover_[i] = std::max(cover_[i], c);
    }

    int w_, h_;
    std::vector<float> rgb_;  // premultiplied
    std::vector<float> alpha_;
    std::vector<float> cover_;
    std::vector<std::size_t> touched_;
};

struct Pen {
    DrawnMapColor color;
    float width = 1.0f;  // paper pixels
    int passes = 1;
};

// A hand-drawn line from a to b (picture pixels): it wavers about the ruler line, its pressure changes along it and
// it runs a little past both ends.
void pencil_line(Canvas& canvas, DrawnMapPoint a, DrawnMapPoint b, const Pen& pen, const DrawnMapStyle& style, float k,
                 std::uint32_t seed) {
    const float dx = b.x - a.x, dy = b.z - a.z;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 0.25f) {
        return;
    }
    const float ux = dx / len, uy = dy / len;
    for (int pass = 0; pass < pen.passes; pass++) {
        const std::uint32_t s = hash(seed + static_cast<std::uint32_t>(pass) * 0x51ED27u);
        const float over_a = style.overshoot * k * (0.2f + 0.8f * unit(s ^ 0x11u));
        const float over_b = style.overshoot * k * (0.2f + 0.8f * unit(s ^ 0x22u));
        const float start = -over_a, end = len + over_b;
        const float wobble = style.wobble * k * (pass == 0 ? 1.0f : 1.4f);
        const float wave_len = 28.0f * k;
        const int pieces = std::max(2, static_cast<int>((end - start) / (4.0f * k)));
        DrawnMapPoint prev{};
        float prev_w = 0.0f;
        for (int j = 0; j <= pieces; j++) {
            const float t = start + (end - start) * static_cast<float>(j) / static_cast<float>(pieces);
            const float off = wobble * wave(s, t / wave_len) + (pass == 0 ? 0.0f : 0.6f * k);
            const DrawnMapPoint p{a.x + ux * t - uy * off, a.z + uy * t + ux * off};
            const float pressure = 0.8f + 0.35f * wave(s ^ 0xBEEFu, t / (wave_len * 0.6f));
            const float w = std::max(1.0f, pen.width * k * pressure * (pass == 0 ? 1.0f : 0.7f));
            if (j > 0) {
                canvas.capsule(prev.x, prev.z, p.x, p.z, (w + prev_w) * 0.5f);
            }
            prev = p;
            prev_w = w;
        }
        canvas.put(pen.color, pass == 0 ? 1.0f : 0.45f, true);
    }
}

}  // namespace

DrawnMapView drawn_map_fit(const DrawnMapDrawing& drawing, const DrawnMapStyle& style, float min_scale, float max_scale,
                           int width, int height) {
    DrawnMapView v;
    const float k =
        std::min(static_cast<float>(width) / style.paper_size[0], static_cast<float>(height) / style.paper_size[1]);
    v.pixels_per_paper = k;
    const float area_l = style.area[0] * k, area_t = style.area[1] * k;
    const float area_w = (style.area[2] - style.area[0]) * k, area_h = (style.area[3] - style.area[1]) * k;
    const float bw = drawing.any ? std::max(drawing.bounds.max_x - drawing.bounds.min_x, 0.5f) : 1.0f;
    const float bh = drawing.any ? std::max(drawing.bounds.max_z - drawing.bounds.min_z, 0.5f) : 1.0f;
    const float fit = std::min(area_w / bw, area_h / bh);
    v.scale = std::clamp(fit, min_scale * k, max_scale * k);
    DrawnMapPoint centre{0.0f, 0.0f};
    if (drawing.any) {
        centre = {(drawing.bounds.min_x + drawing.bounds.max_x) * 0.5f,
                  (drawing.bounds.min_z + drawing.bounds.max_z) * 0.5f};
        if (fit < min_scale * k && drawing.harry) {
            centre = drawing.harry_at;
        }
    }
    v.left = area_l + area_w * 0.5f - centre.x * v.scale;
    v.top = area_t + area_h * 0.5f + centre.z * v.scale;
    return v;
}

std::vector<std::uint8_t> drawn_map_paint(const DrawnMapDrawing& drawing, const DrawnMapStyle& style,
                                          const DrawnMapView& view, int width, int height) {
    if (width <= 0 || height <= 0) {
        return {};
    }
    Canvas canvas(width, height);
    const float k = view.pixels_per_paper;
    const Pen wall{style.pencil, style.line_width, style.passes};
    const Pen furniture{style.furniture, style.furniture_width, 1};
    const Pen jamb{style.pencil, style.line_width * 0.8f, 1};
    const Pen mark{style.mark, style.mark_width, 1};
    const Pen link{style.pencil, style.link_width, 1};
    const Pen edge{style.pencil, style.edge_width, 1};

    // The doors first, so the red marks of tried doors lie over them: a bar across the gap in the wall, its outline
    // and diagonal hatching.
    if (style.door_bar > 0.0f && style.pencil.a != 0) {
        for (const DrawnMapDoorBar& d : drawing.doors) {
            const DrawnMapPoint a = view.to_pixel(d.a), b = view.to_pixel(d.b);
            const float dx = b.x - a.x, dy = b.z - a.z;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len < 1.0f) {
                continue;
            }
            const float ux = dx / len, uy = dy / len;
            const float half = style.door_bar * k * 0.5f;
            const float nx = -uy * half, ny = ux * half;
            const DrawnMapPoint c[4] = {
                {a.x + nx, a.z + ny}, {b.x + nx, b.z + ny}, {b.x - nx, b.z - ny}, {a.x - nx, a.z - ny}};
            DrawnMapStyle steady = style;
            steady.overshoot *= 0.3f;
            steady.wobble *= 0.5f;
            for (int i = 0; i < 4; i++) {
                pencil_line(canvas, c[i], c[(i + 1) % 4], jamb, steady, k, d.seed + static_cast<std::uint32_t>(i));
            }
            // The hatching: lines at 45 degrees to the bar, clipped to it.
            const float spacing = std::max(1.0f, style.door_hatch * k);
            const float across = half * 2.0f;
            for (float s = -across; s < len; s += spacing) {
                float t0 = s, t1 = s + across;
                float f0 = 0.0f, f1 = 1.0f;  // along the hatch line, from the bar's one side to the other
                if (t0 < 0.0f) f0 = -t0 / across;
                if (t1 > len) f1 = 1.0f - (t1 - len) / across;
                if (f1 <= f0) continue;
                t0 = s + across * f0;
                t1 = s + across * f1;
                const float o0 = -half + 2.0f * half * f0, o1 = -half + 2.0f * half * f1;
                canvas.capsule(a.x + ux * t0 - uy * o0, a.z + uy * t0 + ux * o0, a.x + ux * t1 - uy * o1,
                               a.z + uy * t1 + ux * o1, std::max(0.8f, style.door_hatch_width * k));
            }
            canvas.put(style.pencil, 0.85f, true);
            // A locked door: red hatching over the bar, across the pencil's.
            if (d.locked && style.mark.a != 0) {
                for (float s = -across; s < len; s += spacing) {
                    float f0 = 0.0f, f1 = 1.0f;
                    if (s < 0.0f) f0 = -s / across;
                    if (s + across > len) f1 = 1.0f - (s + across - len) / across;
                    if (f1 <= f0) continue;
                    const float t0 = s + across * f0, t1 = s + across * f1;
                    const float o0 = half - 2.0f * half * f0, o1 = half - 2.0f * half * f1;
                    canvas.capsule(a.x + ux * t0 - uy * o0, a.z + uy * t0 + ux * o0, a.x + ux * t1 - uy * o1,
                                   a.z + uy * t1 + ux * o1, std::max(0.9f, style.mark_width * 0.6f * k));
                }
                canvas.put(style.mark, 1.0f, true);
            }
        }
    }

    for (const DrawnMapLine& l : drawing.lines) {
        const Pen* pen = &wall;
        switch (l.kind) {
            case DrawnStroke::Wall:
                pen = &wall;
                break;
            case DrawnStroke::Furniture:
                pen = &furniture;
                break;
            case DrawnStroke::Link:
                pen = &link;
                break;
            case DrawnStroke::Edge:
                pen = &edge;
                break;
            case DrawnStroke::Jammed:
            case DrawnStroke::Locked:
                pen = &mark;
                break;
        }
        if (pen->width <= 0.0f || pen->color.a == 0) {
            continue;
        }
        if (l.kind == DrawnStroke::Link) {
            // Dashes along the line, each a short pencil stroke of its own.
            const DrawnMapPoint a = view.to_pixel(l.a), b = view.to_pixel(l.b);
            const float dx = b.x - a.x, dy = b.z - a.z;
            const float len = std::sqrt(dx * dx + dy * dy);
            const float dash = std::max(1.0f, style.link_dash[0] * k), gap = std::max(0.5f, style.link_dash[1] * k);
            DrawnMapStyle steady = style;
            steady.overshoot = 0.0f;
            std::uint32_t n = 0;
            for (float t = 0.0f; t < len; t += dash + gap) {
                const float e = std::min(len, t + dash);
                pencil_line(canvas, {a.x + dx * t / len, a.z + dy * t / len}, {a.x + dx * e / len, a.z + dy * e / len},
                            *pen, steady, k, l.seed + n++);
            }
            continue;
        }
        if (l.kind == DrawnStroke::Edge) {
            // A zigzag along the broken edge and short strokes down into the drop (on the left of a to b, which on
            // the picture, south down, is the right).
            const DrawnMapPoint a = view.to_pixel(l.a), b = view.to_pixel(l.b);
            const float dx = b.x - a.x, dy = b.z - a.z;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len < 1.0f) {
                continue;
            }
            const float ux = dx / len, uy = dy / len;
            const float drop_x = uy, drop_y = -ux;
            const float zig = std::max(1.0f, style.edge_zigzag[0] * k), amp = style.edge_zigzag[1] * k;
            const int zigs = std::max(1, static_cast<int>(std::round(len / zig)));
            DrawnMapStyle steady = style;
            steady.overshoot = 0.0f;
            steady.wobble *= 0.4f;
            DrawnMapPoint prev = a;
            for (int i = 1; i <= zigs; i++) {
                const float t = len * static_cast<float>(i) / static_cast<float>(zigs);
                const float off = i == zigs ? 0.0f : (i % 2 != 0 ? amp : -amp);
                const DrawnMapPoint p{a.x + ux * t + drop_x * off, a.z + uy * t + drop_y * off};
                pencil_line(canvas, prev, p, *pen, steady, k, l.seed + static_cast<std::uint32_t>(i));
                prev = p;
            }
            const float hatch = std::max(1.0f, style.edge_hatch * k), reach = style.edge_hatch_length * k;
            if (reach > 0.0f) {
                for (float t = hatch * 0.5f; t < len; t += hatch) {
                    const float x0 = a.x + ux * t + drop_x * amp, y0 = a.z + uy * t + drop_y * amp;
                    // Slanted a little along the edge, as a hand hatches.
                    canvas.capsule(x0, y0, x0 + (drop_x + ux * 0.35f) * reach, y0 + (drop_y + uy * 0.35f) * reach,
                                   std::max(0.8f, style.door_hatch_width * k));
                }
                canvas.put(style.furniture, 1.0f, true);
            }
            continue;
        }
        pencil_line(canvas, view.to_pixel(l.a), view.to_pixel(l.b), *pen, style, k, l.seed);
    }
    // Doors paired across the sheet: a red dashed line along the way between them. No heads: the doors at its ends
    // carry their own arrows. An arrow link is one long arrow instead, from inside one room to inside the other.
    const Pen route{style.mark, style.link_width, 1};
    if (route.width > 0.0f && route.color.a != 0) {
        DrawnMapStyle steady = style;
        steady.overshoot = 0.0f;
        steady.wobble *= 0.4f;
        const float dash = std::max(1.0f, style.link_dash[0] * k), gap = std::max(0.5f, style.link_dash[1] * k);
        for (const DrawnMapLink& l : drawing.links) {
            if (l.path.size() < 2) {
                continue;
            }
            std::vector<DrawnMapPoint> px;
            for (const DrawnMapPoint& p : l.path) {
                px.push_back(view.to_pixel(p));
            }
            if (l.arrow) {
                const Pen arrow{style.mark, style.door_arrow_width, 1};
                const float r = style.door_arrow * k * 0.5f, head = r * 0.5f;
                // An end: as far into the room as a door's own arrow reaches, a head on it.
                const auto end = [&](DrawnMapPoint at, DrawnMapPoint next, std::uint32_t seed) {
                    const float dx = at.x - next.x, dy = at.z - next.z;
                    const float len = std::max(1e-3f, std::sqrt(dx * dx + dy * dy));
                    const float sx = dx / len, sy = dy / len;
                    const DrawnMapPoint tip{at.x + sx * r, at.z + sy * r};
                    pencil_line(canvas, tip,
                                {tip.x - sx * head - sy * head * 0.7f, tip.z - sy * head + sx * head * 0.7f}, arrow,
                                steady, k, seed);
                    pencil_line(canvas, tip,
                                {tip.x - sx * head + sy * head * 0.7f, tip.z - sy * head - sx * head * 0.7f}, arrow,
                                steady, k, seed + 1u);
                    return tip;
                };
                px.front() = end(px.front(), px[1], l.seed + 901u);
                px.back() = end(px.back(), px[px.size() - 2], l.seed + 903u);
                for (std::size_t i = 0; i + 1 < px.size(); i++) {
                    pencil_line(canvas, px[i], px[i + 1], arrow, steady, k, l.seed + static_cast<std::uint32_t>(i));
                }
                continue;
            }
            // The dashes run on along the bends: the pattern does not start again at each point.
            float phase = 0.0f;
            std::uint32_t n = 0;
            for (std::size_t i = 0; i + 1 < px.size(); i++) {
                const DrawnMapPoint a = px[i], b = px[i + 1];
                const float dx = b.x - a.x, dy = b.z - a.z;
                const float len = std::sqrt(dx * dx + dy * dy);
                float t = 0.0f;
                while (t < len) {
                    const bool on = phase < dash;
                    const float step = std::min(len - t, on ? dash - phase : dash + gap - phase);
                    if (on && step > 0.0f) {
                        pencil_line(canvas, {a.x + dx * t / len, a.z + dy * t / len},
                                    {a.x + dx * (t + step) / len, a.z + dy * (t + step) / len}, route, steady, k,
                                    l.seed + n++);
                    }
                    t += step;
                    phase += step;
                    if (phase >= dash + gap) phase = 0.0f;
                }
            }
        }
    }

    // A flight of stairs: its steps across it, an arrow along the middle.
    if (style.flight_tread > 0.0f && style.sign_width > 0.0f && style.pencil.a != 0) {
        const Pen step{style.pencil, style.sign_width, 1};
        DrawnMapStyle steady = style;
        steady.overshoot = 0.0f;
        steady.wobble *= 0.4f;
        for (const DrawnMapFlight& f : drawing.flights) {
            const DrawnMapPoint a = view.to_pixel(f.down ? f.high : f.low), b = view.to_pixel(f.down ? f.low : f.high);
            const float dx = b.x - a.x, dy = b.z - a.z;
            const float len = std::sqrt(dx * dx + dy * dy);
            const float half = f.width * view.scale * 0.5f;
            if (len < 2.0f || half < 1.0f) {
                continue;
            }
            const float ux = dx / len, uy = dy / len;
            const int treads = std::max(2, static_cast<int>(std::round(len / std::max(1.0f, style.flight_tread * k))));
            for (int i = 0; i <= treads; i++) {
                const float t = len * static_cast<float>(i) / static_cast<float>(treads);
                const DrawnMapPoint c{a.x + ux * t, a.z + uy * t};
                pencil_line(canvas, {c.x - uy * half, c.z + ux * half}, {c.x + uy * half, c.z - ux * half}, step,
                            steady, k, f.seed + static_cast<std::uint32_t>(i));
            }
            const float head = std::min(len * 0.35f, half * 0.9f);
            const Pen up{style.pencil, style.sign_width * 1.3f, 1};
            pencil_line(canvas, a, b, up, steady, k, f.seed + 201u);
            pencil_line(canvas, b, {b.x - ux * head - uy * head * 0.6f, b.z - uy * head + ux * head * 0.6f}, up, steady,
                        k, f.seed + 202u);
            pencil_line(canvas, b, {b.x - ux * head + uy * head * 0.6f, b.z - uy * head - ux * head * 0.6f}, up, steady,
                        k, f.seed + 203u);
        }
    }

    // The way Harry went through a door: a red arrow across its bar, a head at both ends, as the game's own maps
    // mark a door. Over the walls, so it is the first thing seen.
    if (style.door_arrow > 0.0f && style.door_arrow_width > 0.0f && style.mark.a != 0) {
        const Pen arrow{style.mark, style.door_arrow_width, 1};
        DrawnMapStyle steady = style;
        steady.overshoot = 0.0f;
        steady.wobble *= 0.4f;
        for (const DrawnMapDoorBar& d : drawing.doors) {
            if ((!d.went_out && !d.went_in) || d.paired) {
                continue;
            }
            const DrawnMapPoint a = view.to_pixel(d.a), b = view.to_pixel(d.b);
            const DrawnMapPoint m{(a.x + b.x) * 0.5f, (a.z + b.z) * 0.5f};
            const float ox = d.out.x, oy = -d.out.z;  // pixels: north is up
            const float r = style.door_arrow * k * 0.5f, head = r * 0.5f;
            const DrawnMapPoint p0{m.x - ox * r, m.z - oy * r}, p1{m.x + ox * r, m.z + oy * r};
            pencil_line(canvas, p0, p1, arrow, steady, k, d.seed + 11u);
            const auto tip = [&](DrawnMapPoint at, float sx, float sy) {
                pencil_line(canvas, at, {at.x - sx * head - sy * head * 0.7f, at.z - sy * head + sx * head * 0.7f},
                            arrow, steady, k, d.seed + 12u);
                pencil_line(canvas, at, {at.x - sx * head + sy * head * 0.7f, at.z - sy * head - sx * head * 0.7f},
                            arrow, steady, k, d.seed + 13u);
            };
            tip(p1, ox, oy);
            tip(p0, -ox, -oy);
        }
    }

    // The signs: stairs as hatched steps with an arrow up or down the sheet, a lift as a box with a cross, power as
    // a bolt of lightning.
    if (style.stairs_size > 0.0f && style.sign_width > 0.0f && style.pencil.a != 0) {
        const Pen sign{style.pencil, style.sign_width, 1};
        DrawnMapStyle steady = style;
        steady.overshoot *= 0.3f;
        steady.wobble *= 0.5f;
        std::uint32_t n = 0;
        for (const DrawnMapSymbol& st : drawing.signs) {
            const DrawnMapPoint c = view.to_pixel(st.at);
            const float h = style.stairs_size * k * 0.5f;
            const auto line = [&](float x0, float y0, float x1, float y1) {
                pencil_line(canvas, {c.x + x0, c.z + y0}, {c.x + x1, c.z + y1}, sign, steady, k, 0x5A1Au + n++);
            };
            if (st.sign == DrawnMapSign::Lift) {
                line(-h, -h, h, -h);
                line(h, -h, h, h);
                line(h, h, -h, h);
                line(-h, h, -h, -h);
                line(-h, -h, h, h);
                line(-h, h, h, -h);
                continue;
            }
            if (st.sign == DrawnMapSign::Power) {
                line(h * 0.35f, -h, -h * 0.45f, h * 0.15f);
                line(-h * 0.45f, h * 0.15f, h * 0.3f, -h * 0.1f);
                line(h * 0.3f, -h * 0.1f, -h * 0.3f, h);
                line(-h * 0.3f, h, -h * 0.32f, h * 0.45f);
                line(-h * 0.3f, h, h * 0.1f, h * 0.65f);
                continue;
            }
            // The steps: a narrow box with rungs across, the arrow beside it pointing the way up or down.
            const float w = h * 0.55f;
            line(-w, -h, -w, h);
            line(w, -h, w, h);
            for (int i = 0; i <= 4; i++) {
                const float y = -h + 2.0f * h * static_cast<float>(i) / 4.0f;
                line(-w, y, w, y);
            }
            const float dir = st.sign == DrawnMapSign::StairsUp ? -1.0f : 1.0f;  // pixels: up the sheet is -y
            const float ax = w + h * 0.6f;
            line(ax, -dir * h, ax, dir * h);
            line(ax, dir * h, ax - h * 0.35f, dir * h * 0.45f);
            line(ax, dir * h, ax + h * 0.35f, dir * h * 0.45f);
        }
    }
    if (furniture.width > 0.0f && furniture.color.a != 0) {
        for (const DrawnMapCircle& c : drawing.circles) {
            constexpr int kSides = 12;
            for (int i = 0; i < kSides; i++) {
                const float a0 = 6.2831853f * static_cast<float>(i) / kSides;
                const float a1 = 6.2831853f * static_cast<float>(i + 1) / kSides;
                const DrawnMapPoint p0{c.centre.x + c.radius * std::cos(a0), c.centre.z + c.radius * std::sin(a0)};
                const DrawnMapPoint p1{c.centre.x + c.radius * std::cos(a1), c.centre.z + c.radius * std::sin(a1)};
                const DrawnMapPoint q0 = view.to_pixel(p0), q1 = view.to_pixel(p1);
                canvas.capsule(q0.x, q0.z, q1.x, q1.z, std::max(1.0f, furniture.width * k));
            }
            canvas.put(furniture.color, 1.0f, true);
        }
    }
    return canvas.rgba();
}

}  // namespace sh::screens
