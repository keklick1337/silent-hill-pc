// SPDX-License-Identifier: GPL-3.0-or-later
// The crosshair of the aimed cameras (config.cfg `crosshair` and the `crosshair_*` keys): Counter-Strike's classic
// crosshair, four lines around the aim point with an optional dot and a black outline, drawn in whole pixels of the
// window after the picture is scaled to it, so it stays sharp whatever the render resolution. Its sizes are in units
// of 1/480 of the picture's height, as Counter-Strike counts them, so it looks the same on every screen.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sh::ui {

// The values of `crosshair_style`.
enum class CrosshairStyle { Static = 0, Dynamic = 1 };

// The values of `crosshair_color`; Custom takes crosshair_color_r, _g and _b.
enum class CrosshairColor { Green = 0, Yellow = 1, Blue = 2, Cyan = 3, White = 4, Red = 5, Custom = 6 };
inline constexpr int kCrosshairColors = 7;

struct CrosshairRgb {
    std::uint8_t r = 0, g = 0, b = 0;
};

constexpr CrosshairRgb crosshair_preset(CrosshairColor c) {
    switch (c) {
        case CrosshairColor::Green:
            return {50, 250, 50};
        case CrosshairColor::Yellow:
            return {250, 250, 50};
        case CrosshairColor::Blue:
            return {50, 120, 250};
        case CrosshairColor::Cyan:
            return {50, 250, 250};
        case CrosshairColor::White:
            return {255, 255, 255};
        case CrosshairColor::Red:
            return {250, 50, 50};
        case CrosshairColor::Custom:
            break;
    }
    return {255, 255, 255};
}

// What the crosshair looks like.
struct CrosshairLook {
    bool dynamic = false;            // the gap opens while the player moves and fires
    float size = 5.0f;               // the length of a line, in units of 1/480 of the picture's height
    float thickness = 1.0f;          // in the same units, at least one pixel
    float gap = 0.0f;                // in the same units: 0 a small opening, -4 the lines meet in the middle
    bool outline = true;             // a black border around every piece
    float outline_thickness = 1.0f;  // pixels at 1080 lines
    bool dot = false;                // a square in the middle, as thick as the lines
    bool t_style = false;            // no line above the middle
};

// The largest the gap of a dynamic crosshair opens, in units.
inline constexpr float kCrosshairMaxSpread = 6.0f;

// A rectangle of whole target pixels: the outline (black) or the crosshair's colour.
struct CrosshairRect {
    int x = 0, y = 0, w = 0, h = 0;
    bool outline = false;
    friend bool operator==(const CrosshairRect&, const CrosshairRect&) = default;
};

// The pixels of the pieces before the outline, in whole numbers.
struct CrosshairPixels {
    int thickness = 1, length = 0, gap = 0, outline = 0;
};

inline int crosshair_round(float v) { return static_cast<int>(std::lround(v)); }

// The look in pixels on a picture `lines` tall, the gap opened by `spread` units.
inline CrosshairPixels crosshair_pixels(const CrosshairLook& look, float lines, float spread) {
    const float unit = lines / 480.0f;
    CrosshairPixels p;
    p.thickness = std::max(1, crosshair_round(look.thickness * unit));
    p.length = std::max(0, crosshair_round(look.size * unit));
    p.outline = look.outline ? std::max(1, crosshair_round(look.outline_thickness * lines / 1080.0f)) : 0;
    // The gap counts from the middle as Counter-Strike's does (four units in at gap 0, half a unit a step), less half
    // a line's thickness, so that a thicker line keeps the opening the gap names; it closes at most to the middle.
    const float opened = look.dynamic ? std::clamp(spread, 0.0f, kCrosshairMaxSpread) : 0.0f;
    const float from_middle = (look.gap + opened + 4.0f) * unit * 0.5f;
    p.gap = std::max(-p.thickness, crosshair_round(from_middle - static_cast<float>(p.thickness) * 0.5f));
    return p;
}

// The crosshair around the aim point (cx, cy), target pixels, on a picture `lines` tall: no two rectangles overlap,
// so a translucent crosshair has the same strength everywhere, and the outline is the pieces grown by its thickness.
inline std::vector<CrosshairRect> crosshair_rects(const CrosshairLook& look, float cx, float cy, float lines,
                                                  float spread) {
    const CrosshairPixels p = crosshair_pixels(look, lines, spread);
    const int t = p.thickness, l = p.length, g = p.gap, o = p.outline;
    // The middle square of the lines' thickness, centred on the aim point as near as whole pixels allow.
    const int sx = static_cast<int>(std::floor(cx - static_cast<float>(t) * 0.5f + 0.5f));
    const int sy = static_cast<int>(std::floor(cy - static_cast<float>(t) * 0.5f + 0.5f));
    struct Box {
        int x0, y0, x1, y1;
    };
    std::vector<Box> pieces;
    if (l > 0) {
        pieces.push_back({sx + t + g, sy, sx + t + g + l, sy + t});  // right
        pieces.push_back({sx - g - l, sy, sx - g, sy + t});          // left
        pieces.push_back({sx, sy + t + g, sx + t, sy + t + g + l});  // below
        if (!look.t_style) pieces.push_back({sx, sy - g - l, sx + t, sy - g});
    }
    if (look.dot) pieces.push_back({sx, sy, sx + t, sy + t});
    if (pieces.empty()) return {};

    Box all{pieces[0].x0, pieces[0].y0, pieces[0].x1, pieces[0].y1};
    for (const Box& b : pieces) {
        all = {std::min(all.x0, b.x0), std::min(all.y0, b.y0), std::max(all.x1, b.x1), std::max(all.y1, b.y1)};
    }
    all = {all.x0 - o, all.y0 - o, all.x1 + o, all.y1 + o};
    const int w = all.x1 - all.x0, h = all.y1 - all.y0;
    // 0 nothing, 1 outline, 2 colour.
    std::vector<std::uint8_t> grid(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
    const auto paint = [&](const Box& b, int grow, std::uint8_t kind) {
        for (int y = b.y0 - grow; y < b.y1 + grow; ++y) {
            for (int x = b.x0 - grow; x < b.x1 + grow; ++x) {
                std::uint8_t& cell = grid[static_cast<std::size_t>(y - all.y0) * static_cast<std::size_t>(w) +
                                          static_cast<std::size_t>(x - all.x0)];
                cell = std::max(cell, kind);
            }
        }
    };
    if (o > 0) {
        for (const Box& b : pieces) paint(b, o, 1);
    }
    for (const Box& b : pieces) paint(b, 0, 2);

    // Each row's runs, a run that repeats the one above it lengthening that rectangle.
    std::vector<CrosshairRect> done, open;
    for (int y = 0; y < h; ++y) {
        std::vector<CrosshairRect> row;
        for (int x = 0; x < w;) {
            const std::uint8_t kind =
                grid[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
            int end = x + 1;
            while (end < w &&
                   grid[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(end)] ==
                       kind) {
                ++end;
            }
            if (kind != 0) row.push_back({all.x0 + x, all.y0 + y, end - x, 1, kind == 1});
            x = end;
        }
        std::vector<CrosshairRect> next;
        for (CrosshairRect& r : row) {
            const auto above = std::find_if(open.begin(), open.end(), [&r](const CrosshairRect& a) {
                return a.x == r.x && a.w == r.w && a.outline == r.outline;
            });
            if (above != open.end()) {
                CrosshairRect grown = *above;
                ++grown.h;
                open.erase(above);
                next.push_back(grown);
            } else {
                next.push_back(r);
            }
        }
        done.insert(done.end(), open.begin(), open.end());
        open = std::move(next);
    }
    done.insert(done.end(), open.begin(), open.end());
    std::stable_sort(done.begin(), done.end(), [](const CrosshairRect& a, const CrosshairRect& b) {
        return a.outline != b.outline ? a.outline : (a.y != b.y ? a.y < b.y : a.x < b.x);
    });
    return done;
}

// How far a dynamic crosshair opens (units): with the player's speed (Q12 metres a second) and the kick of the shots,
// which `kick` carries from one call to the next and which decays over `seconds`.
struct CrosshairSpread {
    float kick = 0.0f;
    float shown = 0.0f;
    // A run opens it by this much, a shot by `kShot` more, up to kCrosshairMaxSpread.
    static constexpr float kRun = 3.0f;
    static constexpr float kShot = 3.0f;
    static constexpr float kRunSpeed = 4.0f;  // metres a second: Harry's run
    float update(float speed_mps, bool fired, float seconds) {
        if (fired) kick = 1.0f;
        kick = std::max(0.0f, kick - seconds * 4.0f);
        const float moving = std::clamp(speed_mps / kRunSpeed, 0.0f, 1.0f);
        const float wanted = std::min(kCrosshairMaxSpread, moving * kRun + kick * kShot);
        // Opens at once, closes over about a fifth of a second.
        shown = wanted >= shown ? wanted : std::max(wanted, shown - seconds * kCrosshairMaxSpread * 5.0f);
        return shown;
    }
};

// What decides whether the mark is on screen this frame.
struct CrosshairView {
    bool enabled = false;            // `crosshair`
    bool aimed_camera = false;       // third person or first person: the view's middle is the aim
    bool in_play = false;            // the player has control: no mark over cutscenes, menus or the map
    bool aiming = false;             // the weapon is raised
    bool only_while_aiming = false;  // `crosshair_fps_aim_only`
    bool hide_without_gun = false;   // `crosshair_hide_melee`
    bool gun_in_hand = false;
};

constexpr bool crosshair_visible(const CrosshairView& v) {
    if (!v.enabled || !v.aimed_camera || !v.in_play) {
        return false;
    }
    if (v.only_while_aiming && !v.aiming) {
        return false;
    }
    return v.gun_in_hand || !v.hide_without_gun;
}

// The look and colour config.cfg sets now.
CrosshairLook crosshair_look();
// Straight RGBA of the crosshair's colour, its alpha included.
void crosshair_rgba(std::uint8_t out[4]);

// Called by the world's frame: decides whether the mark shows; it is drawn over the window with the overlays.
void draw_crosshair();

// The Options page's preview: the crosshair as configured over a dark and a light field filling the box (window
// pixels), at the size it has in play.
void draw_crosshair_preview(float x, float y, float w, float h);

}  // namespace sh::ui
