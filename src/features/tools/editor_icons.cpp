// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The editor's icons (editor_style.h): one set on a grid of 16 with a margin of about 2, one line width, one colour.
// What an icon is about is in full ink, what it stands on (the rest of the face, the mirror line) in a faint one. The
// editor ships no picture files.

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>

#include <imgui.h>

#include "features/tools/editor_style.h"

namespace sh::tools {

namespace {

struct Pt {
    float x, y;
};

// Draws in the units of the grid. Ends of lines are put on the middle of a pixel, so level and upright lines are as
// sharp at 16 pixels as at 28.
class Pen {
public:
    Pen(ImDrawList* list, ImVec2 at, float side, ImU32 ink)
        : list_(list),
          at_(std::floor(at.x), std::floor(at.y)),
          unit_(side / 16.0f),
          width_(side < 22.0f ? 1.5f : std::max(2.0f, std::round(side * 0.08f))),
          ink_(ink),
          faint_((ink & 0x00FFFFFFu) | (static_cast<ImU32>((ink >> 24) * 0.42f) << 24)) {}

    ImU32 ink() const { return ink_; }
    ImU32 faint() const { return faint_; }
    ImVec2 on(Pt p) const { return {std::floor(at_.x + p.x * unit_) + 0.5f, std::floor(at_.y + p.y * unit_) + 0.5f}; }
    ImVec2 exact(Pt p) const { return {at_.x + p.x * unit_, at_.y + p.y * unit_}; }

    void line(Pt a, Pt b, ImU32 c, float times = 1.0f) { list_->AddLine(on(a), on(b), c, width_ * times); }
    void line(Pt a, Pt b) { line(a, b, ink_); }
    void path(std::initializer_list<Pt> points, bool closed, ImU32 c, float times = 1.0f) {
        ImVec2 p[24];
        const int n = put(points, p);
        list_->AddPolyline(p, n, c, closed ? ImDrawFlags_Closed : 0, width_ * times);
    }
    void path(std::initializer_list<Pt> points, bool closed = false) { path(points, closed, ink_); }
    void fill(std::initializer_list<Pt> points, ImU32 c) {
        ImVec2 p[24];
        const int n = put(points, p);
        list_->AddConcavePolyFilled(p, n, c);
    }
    void rect(Pt a, Pt b, ImU32 c, float round = 0.8f) { list_->AddRect(on(a), on(b), c, round * unit_, 0, width_); }
    void box(Pt a, Pt b, ImU32 c, float round = 0.6f) {
        const ImVec2 lo = on(a), hi = on(b);
        list_->AddRectFilled({lo.x - 0.5f, lo.y - 0.5f}, {hi.x + 0.5f, hi.y + 0.5f}, c, round * unit_);
    }
    void dot(Pt p, float r, ImU32 c) { list_->AddCircleFilled(on(p), r * unit_, c, 16); }
    void dot(Pt p, float r = 1.7f) { dot(p, r, ink_); }
    void ring(Pt p, float r, ImU32 c) { list_->AddCircle(on(p), r * unit_, c, 24, width_); }
    // Angles in turns of a clock's hand: 0 is right, 0.25 down.
    void arc(Pt p, float r, float from, float to, ImU32 c) {
        list_->PathArcTo(exact(p), r * unit_, from * 6.2831853f, to * 6.2831853f, 24);
        list_->PathStroke(c, 0, width_);
    }
    void curve(Pt a, Pt b, Pt c, Pt d, ImU32 colour) {
        list_->AddBezierCubic(exact(a), exact(b), exact(c), exact(d), colour, width_, 20);
    }
    // The two strokes of an arrow's head at `tip`, pointing along (dx, dy).
    void head(Pt tip, float dx, float dy, ImU32 c, float size = 2.7f) {
        const float len = std::max(1e-3f, std::hypot(dx, dy));
        dx /= len, dy /= len;
        const ImVec2 t = on(tip);
        const float h = size * unit_;
        const ImVec2 p[3] = {{t.x - (dx + dy) * h, t.y - (dy - dx) * h}, t, {t.x - (dx - dy) * h, t.y - (dy + dx) * h}};
        list_->AddPolyline(p, 3, c, 0, width_);
    }
    void arrow(Pt a, Pt b, ImU32 c, float size = 2.7f) {
        line(a, b, c);
        head(b, b.x - a.x, b.y - a.y, c, size);
    }
    void arrow(Pt a, Pt b) { arrow(a, b, ink_); }
    void dashes(Pt a, Pt b, ImU32 c, int count = 3) {
        const float n = static_cast<float>(count * 2 - 1);
        for (int i = 0; i < count; ++i) {
            const float t0 = static_cast<float>(i * 2) / n, t1 = static_cast<float>(i * 2 + 1) / n;
            line({a.x + (b.x - a.x) * t0, a.y + (b.y - a.y) * t0}, {a.x + (b.x - a.x) * t1, a.y + (b.y - a.y) * t1}, c);
        }
    }

private:
    int put(std::initializer_list<Pt> points, ImVec2* out) const {
        int n = 0;
        for (const Pt& p : points) out[n++] = on(p);
        return n;
    }

    ImDrawList* list_;
    ImVec2 at_;
    float unit_, width_;
    ImU32 ink_, faint_;
};

// The corners of a cube seen from above its front edge; all of the "parts" icons are this one cube.
constexpr Pt kTop{8, 1.5f}, kTopRight{14, 4.5f}, kTopLeft{2, 4.5f}, kNear{8, 7.5f};
constexpr Pt kLowRight{14, 11}, kLowLeft{2, 11}, kLow{8, 14};

void cube(Pen& p, ImU32 c) {
    p.path({kTop, kTopRight, kLowRight, kLow, kLowLeft, kTopLeft}, true, c);
    p.path({kTopLeft, kNear, kTopRight}, false, c);
    p.line(kNear, kLow, c);
}

// A picture: a frame with a hill in it. Every icon about textures has its frame.
void picture(Pen& p, ImU32 frame) { p.rect({2, 2}, {13, 13}, frame); }

void hill(Pen& p, ImU32 c) { p.fill({{3, 12.4f}, {6.2f, 7.2f}, {8.6f, 10.2f}, {10.2f, 8.4f}, {12.6f, 12.4f}}, c); }

void draw(Pen& p, Icon icon) {
    const ImU32 ink = p.ink(), faint = p.faint();
    switch (icon) {
        case Icon::Select:
            // Clockwise, as the filling of a hollow outline wants it.
            p.fill(
                {{3.5f, 1.5f}, {12.4f, 9}, {8.5f, 9.4f}, {10.6f, 13.6f}, {8.5f, 14.6f}, {6.4f, 10.2f}, {3.5f, 12.8f}},
                ink);
            break;
        case Icon::Move:
            p.line({8, 1.5f}, {8, 14});
            p.line({1.5f, 7.8f}, {14, 7.8f});
            p.head({8, 1.5f}, 0, -1, ink, 2.2f);
            p.head({8, 14}, 0, 1, ink, 2.2f);
            p.head({1.5f, 7.8f}, -1, 0, ink, 2.2f);
            p.head({14, 7.8f}, 1, 0, ink, 2.2f);
            break;
        case Icon::Rotate:
            p.arc({8, 8.4f}, 5.4f, -0.12f, 0.70f, ink);
            p.head({12.3f, 4.9f}, 0.35f, 1, ink, 3.0f);
            break;
        case Icon::Scale:
            p.rect({2, 8}, {7.5f, 13.5f}, ink);
            p.line({8.6f, 6.9f}, {13.5f, 2}, ink);
            p.path({{9.5f, 2}, {13.5f, 2}, {13.5f, 6}});
            p.path({{2, 5}, {2, 2}, {5, 2}}, false, faint);
            p.path({{10.5f, 13.5f}, {13.5f, 13.5f}, {13.5f, 10.5f}}, false, faint);
            break;
        case Icon::Extrude:
            // A slab with its top drawn up.
            p.path({{2, 11.5f}, {8, 14}, {14, 11.5f}}, false, faint);
            p.line({2, 8}, {2, 11.5f}, faint);
            p.line({14, 8}, {14, 11.5f}, faint);
            p.path({{2, 8}, {5, 6.8f}}, false, ink);
            p.path({{11, 6.8f}, {14, 8}, {8, 10.4f}, {2, 8}}, false, ink);
            p.arrow({8, 8}, {8, 1.5f});
            break;
        case Icon::DrawPolygon:
            p.path({{3, 11.5f}, {4, 4}, {10.5f, 2.6f}, {13, 7.5f}, {9, 13}}, true, ink);
            for (const Pt at : {Pt{3, 11.5f}, Pt{4, 4}, Pt{10.5f, 2.6f}, Pt{13, 7.5f}, Pt{9, 13}}) p.dot(at, 1.5f);
            break;
        case Icon::Cut:
            // A knife: blade and handle.
            p.fill({{13.8f, 1.6f}, {13.6f, 5.6f}, {8.4f, 11}, {5.6f, 8.4f}}, ink);
            p.line({5.8f, 10.4f}, {2.4f, 13.8f}, ink, 1.9f);
            break;
        case Icon::Paint:
            // A brush with its tip in the paint.
            p.line({13.4f, 2.4f}, {8.2f, 7.8f}, ink, 1.7f);
            p.fill({{8.6f, 9.6f}, {6.2f, 7.4f}, {4, 8.4f}, {3.6f, 11}, {1.8f, 13}, {5, 13.4f}, {7.6f, 12.2f}}, ink);
            break;
        case Icon::Eyedropper:
            p.path({{8.6f, 5.2f}, {3.2f, 10.6f}, {2.6f, 13.4f}, {5.4f, 12.8f}, {10.8f, 7.4f}}, false, ink);
            p.line({7.4f, 4}, {12, 8.6f}, ink, 1.2f);
            p.dot({11.8f, 4.2f}, 2.3f);
            break;
        case Icon::AddQuad:
            p.path({{1.5f, 11}, {5, 5}, {14.5f, 5}, {11, 11}}, true, ink);
            break;
        case Icon::AddBox:
        case Icon::Object:
            cube(p, ink);
            break;
        case Icon::AddPlane:
            p.path({{4, 13.5f}, {4, 5}, {12, 2}, {12, 10.5f}}, true, ink);
            break;
        case Icon::AddStairs:
            p.path({{2, 13.5f}, {2, 10.5f}, {6, 10.5f}, {6, 6.8f}, {10, 6.8f}, {10, 3}, {14, 3}, {14, 13.5f}}, true,
                   ink);
            break;
        case Icon::AddWallStrip:
            p.path(
                {{1.5f, 3.5f}, {5.5f, 6}, {10, 2.5f}, {14.5f, 5}, {14.5f, 12.5f}, {10, 10}, {5.5f, 13.5f}, {1.5f, 11}},
                true, ink);
            p.line({5.5f, 6}, {5.5f, 13.5f});
            p.line({10, 2.5f}, {10, 10});
            break;
        case Icon::CollisionFloor:
            // The ground under two feet: a hatched slab.
            p.path({{1.5f, 11.5f}, {5, 5}, {14.5f, 5}, {11, 11.5f}}, true, ink);
            p.line({4.4f, 11.5f}, {8, 5}, faint);
            p.line({7.7f, 11.5f}, {11.3f, 5}, faint);
            p.line({3.2f, 8.4f}, {12.7f, 8.4f}, faint);
            break;
        case Icon::CollisionWall:
            // Bricks.
            p.rect({1.8f, 3}, {13.8f, 13}, ink);
            p.line({1.8f, 6.4f}, {13.8f, 6.4f});
            p.line({1.8f, 9.8f}, {13.8f, 9.8f});
            p.line({7.8f, 3}, {7.8f, 6.4f});
            p.line({5, 6.4f}, {5, 9.8f});
            p.line({10.6f, 6.4f}, {10.6f, 9.8f});
            p.line({7.8f, 9.8f}, {7.8f, 13});
            break;
        case Icon::FloorRamp:
            p.fill({{1.5f, 13}, {14, 13}, {14, 4.5f}}, faint);
            p.path({{1.5f, 13}, {14, 13}, {14, 4.5f}}, true, ink);
            break;
        case Icon::Measure:
            p.rect({1.5f, 5}, {14, 11}, ink);
            for (const float x : {4.5f, 7.75f, 11.0f}) p.line({x, 5}, {x, x == 7.75f ? 8.6f : 7.4f});
            break;
        case Icon::Uv:
            picture(p, ink);
            hill(p, ink);
            p.dot({10, 5.2f}, 1.2f);
            break;
        case Icon::Meet:
            p.rect({1.8f, 8}, {7.8f, 14}, ink);
            p.rect({8.2f, 1.8f}, {14, 7.6f}, faint);
            p.dot({8, 7.8f}, 2.3f);
            break;
        case Icon::WalkHere: {
            // A place on the map to play from: a pin with the sign of play in it.
            p.path({{8, 14.2f},
                    {4.4f, 9.6f},
                    {3, 6.4f},
                    {4.4f, 2.9f},
                    {8, 1.4f},
                    {11.6f, 2.9f},
                    {13, 6.4f},
                    {11.6f, 9.6f}},
                   true, ink);
            p.fill({{6.6f, 4}, {10.4f, 6.3f}, {6.6f, 8.6f}}, ink);
            break;
        }
        case Icon::Weld:
            // Two points closing into one, with the lines that hang on them.
            p.line({1.5f, 13.5f}, {5.6f, 8.6f}, faint);
            p.line({14, 13.5f}, {10, 8.6f}, faint);
            p.ring({6, 6.4f}, 3.2f, ink);
            p.ring({9.6f, 6.4f}, 3.2f, ink);
            break;
        case Icon::Vertex:
            cube(p, faint);
            for (const Pt at : {kTop, kTopRight, kLowRight, kLow, kLowLeft, kTopLeft, kNear}) p.dot(at, 1.6f);
            break;
        case Icon::Edge:
            cube(p, faint);
            p.path({kTopLeft, kNear, kTopRight}, false, ink, 1.5f);
            p.line(kNear, kLow, ink, 1.5f);
            break;
        case Icon::Face:
            cube(p, faint);
            p.fill({kTopLeft, kNear, kLow, kLowLeft}, ink);
            break;
        case Icon::Delete:
            // A bin.
            p.line({2.5f, 4}, {13.3f, 4});
            p.path({{5.8f, 4}, {5.8f, 1.8f}, {10, 1.8f}, {10, 4}});
            p.path({{3.8f, 4}, {4.6f, 14}, {11.2f, 14}, {12, 4}});
            p.line({6.6f, 6.8f}, {6.6f, 11.4f}, ink, 0.8f);
            p.line({9.2f, 6.8f}, {9.2f, 11.4f}, ink, 0.8f);
            break;
        case Icon::Help:
            p.ring({7.8f, 7.8f}, 6.1f, ink);
            p.curve({5.8f, 6.4f}, {5.8f, 3.4f}, {10.4f, 3.6f}, {10.2f, 6.2f}, ink);
            p.curve({10.2f, 6.2f}, {10, 7.8f}, {8.1f, 7.6f}, {8.1f, 9.4f}, ink);
            p.dot({7.8f, 11.4f}, 1.0f);
            break;
        case Icon::Grid:
            for (const float t : {2.0f, 6.0f, 10.0f, 14.0f}) {
                const bool rim = t < 3.0f || t > 13.0f;
                p.line({t, 2}, {t, 14}, rim ? ink : faint);
                p.line({2, t}, {14, t}, rim ? ink : faint);
            }
            break;
        case Icon::Layers:
            p.path({{8, 1.8f}, {14.2f, 5}, {8, 8.2f}, {1.8f, 5}}, true, ink);
            p.path({{1.8f, 8}, {8, 11.2f}, {14.2f, 8}});
            p.path({{1.8f, 11}, {8, 14.2f}, {14.2f, 11}});
            break;
        case Icon::Camera:
            p.rect({1.5f, 4.5f}, {9.6f, 11.6f}, ink, 1.4f);
            p.path({{9.6f, 7.4f}, {14, 4.8f}, {14, 11.2f}, {9.6f, 8.8f}}, true, ink);
            break;
        case Icon::Room:
            // A plan: walls, a doorway and its leaf.
            p.path({{6, 13.6f}, {2, 13.6f}, {2, 2}, {13.6f, 2}, {13.6f, 13.6f}, {10.4f, 13.6f}});
            p.line({6, 13.6f}, {6, 9.4f});
            p.arc({6, 13.6f}, 4.3f, -0.25f, 0.0f, faint);
            break;
        case Icon::Weather:
            p.arc({5, 6.9f}, 2.9f, 0.25f, 0.70f, ink);
            p.arc({8.8f, 5.6f}, 3.5f, 0.56f, 0.97f, ink);
            p.arc({11.5f, 7.4f}, 2.4f, -0.22f, 0.25f, ink);
            p.line({5, 9.8f}, {11.5f, 9.8f});
            p.line({5.4f, 11.9f}, {4.6f, 14});
            p.line({8.6f, 11.9f}, {7.8f, 14});
            p.line({11.8f, 11.9f}, {11, 14});
            break;
        case Icon::Event:
            // A bolt: something happens here.
            p.fill({{9.6f, 1.4f}, {3.2f, 8.8f}, {7.4f, 8.8f}, {6, 14.6f}, {12.8f, 6.6f}, {8.6f, 6.6f}}, ink);
            break;
        case Icon::Model:
            // A thing from the list: a cube coming in with a plus.
            p.path({{6.5f, 5}, {11.2f, 7.4f}, {11.2f, 12.2f}, {6.5f, 14.4f}, {1.8f, 12.2f}, {1.8f, 7.4f}}, true, ink);
            p.path({{1.8f, 7.4f}, {6.5f, 9.6f}, {11.2f, 7.4f}});
            p.line({6.5f, 9.6f}, {6.5f, 14.4f});
            p.line({12.5f, 1.4f}, {12.5f, 5.8f});
            p.line({10.3f, 3.6f}, {14.7f, 3.6f});
            break;
        case Icon::Split:
            // A face torn along a line, its halves apart.
            p.path({{5.6f, 2}, {1.6f, 2}, {1.6f, 13.6f}, {4, 13.6f}}, false, ink);
            p.path({{5.6f, 2}, {4.4f, 6}, {5.8f, 9.6f}, {4, 13.6f}}, false, ink);
            p.path({{11.6f, 2}, {14, 2}, {14, 13.6f}, {10, 13.6f}}, false, ink);
            p.path({{11.6f, 2}, {10.4f, 6}, {11.8f, 9.6f}, {10, 13.6f}}, false, ink);
            break;
        case Icon::OtherSide:
            p.rect({1.6f, 5.5f}, {6, 13.6f}, faint);
            p.box({9.6f, 5.5f}, {14, 13.6f}, ink);
            p.curve({3.8f, 3.6f}, {5, 0.9f}, {10, 0.9f}, {11.8f, 3.2f}, ink);
            p.head({11.8f, 3.4f}, 0.5f, 1, ink, 2.2f);
            break;
        case Icon::WholePiece:
            // The torn face of Split with one half taken whole.
            p.path({{4.8f, 2}, {1.6f, 2}, {1.6f, 13.6f}, {3.4f, 13.6f}, {5, 9.6f}, {3.6f, 6}}, true, faint);
            p.fill({{9, 2}, {14.2f, 2}, {14.2f, 14}, {7.4f, 14}, {9.2f, 9.6f}, {7.8f, 6}}, ink);
            break;
        case Icon::Merge:
            p.arrow({1, 7.8f}, {5, 7.8f}, ink, 2.1f);
            p.arrow({15, 7.8f}, {11, 7.8f}, ink, 2.1f);
            p.arrow({8, 1}, {8, 4.8f}, ink, 2.1f);
            p.arrow({8, 15}, {8, 11}, ink, 2.1f);
            p.dot({8, 7.8f}, 1.6f);
            break;
        case Icon::Connect:
            p.rect({2.4f, 2.4f}, {13.2f, 13.2f}, faint, 0);
            p.line({2.4f, 13.2f}, {13.2f, 2.4f});
            p.dot({2.4f, 13.2f}, 1.9f);
            p.dot({13.2f, 2.4f}, 1.9f);
            break;
        case Icon::MiddlePoint:
            p.line({2, 11.5f}, {13.6f, 11.5f}, faint);
            p.dot({2, 11.5f}, 1.5f, faint);
            p.dot({13.6f, 11.5f}, 1.5f, faint);
            p.dot({7.8f, 11.5f}, 2.3f);
            p.line({7.8f, 2}, {7.8f, 6.8f});
            p.line({5.4f, 4.4f}, {10.2f, 4.4f});
            break;
        case Icon::LoopCut:
            cube(p, faint);
            p.path({{2, 7.8f}, {8, 10.8f}, {14, 7.8f}}, false, ink, 1.4f);
            break;
        case Icon::Subdivide:
            p.rect({2, 2}, {13.6f, 13.6f}, faint, 0);
            p.line({7.8f, 2}, {7.8f, 13.6f});
            p.line({2, 7.8f}, {13.6f, 7.8f});
            break;
        case Icon::Flip:
            // The arrow of a face going over to its other side.
            p.line({1.6f, 7.8f}, {14, 7.8f}, faint);
            p.arrow({4.4f, 13.6f}, {4.4f, 2}, ink, 2.6f);
            p.arrow({11, 2}, {11, 13.6f}, ink, 2.6f);
            break;
        case Icon::TwoSides:
            p.line({1.6f, 8}, {14, 8}, ink, 1.4f);
            p.arrow({7.8f, 8}, {7.8f, 1.6f}, ink, 2.4f);
            p.arrow({7.8f, 8}, {7.8f, 14.2f}, ink, 2.4f);
            break;
        case Icon::OneSide:
            p.line({1.6f, 9.6f}, {14, 9.6f}, ink, 1.4f);
            p.arrow({7.8f, 9.6f}, {7.8f, 2.4f}, ink, 2.4f);
            for (const float x : {4.4f, 8.2f, 12.0f}) p.line({x, 11.2f}, {x - 2, 13.4f}, faint);
            break;
        case Icon::MirrorX:
            p.dashes({7.8f, 1.6f}, {7.8f, 14.2f}, faint, 4);
            p.fill({{6, 4}, {6, 12.6f}, {1.4f, 12.6f}}, ink);
            p.path({{10, 4}, {10, 12.4f}, {14.2f, 12.4f}}, true, ink);
            break;
        case Icon::MirrorY:
            p.dashes({1.6f, 7.8f}, {14.2f, 7.8f}, faint, 4);
            p.fill({{4, 6}, {12.6f, 6}, {4, 1.4f}}, ink);
            p.path({{4, 10}, {12.4f, 10}, {4, 14.2f}}, true, ink);
            break;
        case Icon::MirrorZ:
            // Front to back: the line runs into the picture.
            p.dashes({1.6f, 12.4f}, {14.2f, 3.4f}, faint, 4);
            p.fill({{1.6f, 9.8f}, {1.6f, 3}, {10, 3.8f}}, ink);
            p.path({{5.8f, 12.8f}, {14, 6.8f}, {14, 13}}, true, ink);
            break;
        case Icon::UvMirrorU:
            picture(p, faint);
            p.arrow({7.6f, 7.6f}, {4, 7.6f}, ink, 2.0f);
            p.arrow({7.6f, 7.6f}, {11.2f, 7.6f}, ink, 2.0f);
            p.line({7.6f, 3.6f}, {7.6f, 11.6f}, ink);
            break;
        case Icon::UvMirrorV:
            picture(p, faint);
            p.arrow({7.6f, 7.6f}, {7.6f, 4}, ink, 2.0f);
            p.arrow({7.6f, 7.6f}, {7.6f, 11.2f}, ink, 2.0f);
            p.line({3.6f, 7.6f}, {11.6f, 7.6f}, ink);
            break;
        case Icon::UvTurn:
            picture(p, faint);
            p.arc({7.6f, 8.2f}, 3.4f, -0.45f, -0.02f, ink);
            p.head({11, 8.6f}, 0, 1, ink, 2.2f);
            break;
        case Icon::UvFit:
            picture(p, faint);
            p.arrow({6.4f, 8.8f}, {3.8f, 11.4f}, ink, 2.0f);
            p.arrow({8.8f, 6.4f}, {11.4f, 3.8f}, ink, 2.0f);
            break;
        case Icon::UvStretch:
            // Square texels.
            picture(p, faint);
            p.box({3.8f, 3.8f}, {7, 7}, ink, 0);
            p.box({8, 8}, {11.2f, 11.2f}, ink, 0);
            break;
        case Icon::UvRepeat:
            for (const Pt at : {Pt{8.6f, 1.8f}, Pt{1.8f, 8.6f}, Pt{8.6f, 8.6f}})
                p.rect(at, {at.x + 5, at.y + 5}, faint, 0.4f);
            p.box({1.8f, 1.8f}, {6.8f, 6.8f}, ink, 0.4f);
            break;
        case Icon::Duplicate:
            p.path({{4.6f, 11}, {1.8f, 11}, {1.8f, 1.8f}, {11, 1.8f}, {11, 4.6f}}, false, faint);
            p.rect({5, 5}, {14, 14}, ink);
            p.line({9.5f, 7.2f}, {9.5f, 11.8f});
            p.line({7.2f, 9.5f}, {11.8f, 9.5f});
            break;
        case Icon::Copy:
            p.path({{4.6f, 11}, {1.8f, 11}, {1.8f, 1.8f}, {11, 1.8f}, {11, 4.6f}}, false, faint);
            p.rect({5, 5}, {14, 14}, ink);
            break;
        case Icon::Paste:
            p.path({{5, 3}, {2.8f, 3}, {2.8f, 14}, {12.8f, 14}, {12.8f, 3}, {10.6f, 3}});
            p.box({5.4f, 1.6f}, {10.2f, 4.4f}, ink);
            p.line({5.4f, 7.8f}, {10.2f, 7.8f}, faint);
            p.line({5.4f, 10.8f}, {10.2f, 10.8f}, faint);
            break;
        case Icon::Separate:
            p.path({{7, 5}, {1.8f, 5}, {1.8f, 14}, {10.8f, 14}, {10.8f, 9}}, false, faint);
            p.box({10, 1.8f}, {14, 5.8f}, ink);
            p.arrow({4.6f, 11.2f}, {9.2f, 6.6f}, ink, 2.4f);
            break;
        case Icon::All:
            p.rect({1.8f, 1.8f}, {14, 14}, ink);
            p.box({4.6f, 4.6f}, {11.2f, 11.2f}, ink);
            break;
        case Icon::None:
            p.dashes({1.8f, 1.8f}, {14, 1.8f}, ink);
            p.dashes({1.8f, 14}, {14, 14}, ink);
            p.dashes({1.8f, 1.8f}, {1.8f, 14}, ink);
            p.dashes({14, 1.8f}, {14, 14}, ink);
            break;
        case Icon::Linked:
            p.rect({1.4f, 5}, {7.4f, 10.8f}, ink, 2.8f);
            p.rect({8.6f, 5}, {14.4f, 10.8f}, ink, 2.8f);
            p.line({5.4f, 7.9f}, {10.6f, 7.9f}, ink, 1.2f);
            break;
        case Icon::Grow:
            p.box({5.8f, 5.8f}, {9.8f, 9.8f}, ink);
            p.path({{1.8f, 5.2f}, {1.8f, 1.8f}, {5.2f, 1.8f}});
            p.path({{10.6f, 1.8f}, {14, 1.8f}, {14, 5.2f}});
            p.path({{14, 10.6f}, {14, 14}, {10.6f, 14}});
            p.path({{5.2f, 14}, {1.8f, 14}, {1.8f, 10.6f}});
            break;
        case Icon::Save:
            p.path({{2, 2}, {10.8f, 2}, {14, 5.2f}, {14, 14}, {2, 14}}, true, ink);
            p.path({{4.8f, 14}, {4.8f, 9}, {11, 9}, {11, 14}});
            p.path({{5, 2}, {5, 5.4f}, {9.6f, 5.4f}, {9.6f, 2}});
            break;
        case Icon::Undo:
            p.curve({2.4f, 6}, {8, 3.4f}, {14, 6.6f}, {13, 13}, ink);
            p.head({2.2f, 6.2f}, -1, 0.45f, ink, 3.2f);
            break;
        case Icon::Redo:
            p.curve({13.4f, 6}, {7.8f, 3.4f}, {1.8f, 6.6f}, {2.8f, 13}, ink);
            p.head({13.6f, 6.2f}, 1, 0.45f, ink, 3.2f);
            break;
        case Icon::Snap:
            // A magnet.
            p.arc({8, 8.4f}, 5.6f, 0.0f, 0.5f, ink);
            p.arc({8, 8.4f}, 2.2f, 0.0f, 0.5f, ink);
            p.path({{2.4f, 8.6f}, {2.4f, 2}, {5.8f, 2}, {5.8f, 8.6f}});
            p.path({{10.2f, 8.6f}, {10.2f, 2}, {13.6f, 2}, {13.6f, 8.6f}});
            p.box({2.4f, 2}, {5.8f, 4.8f}, ink, 0);
            p.box({10.2f, 2}, {13.6f, 4.8f}, ink, 0);
            break;
        case Icon::View:
        case Icon::Hidden:
            p.curve({1.2f, 8}, {4, 2.6f}, {12, 2.6f}, {14.8f, 8}, ink);
            p.curve({1.2f, 8}, {4, 13.4f}, {12, 13.4f}, {14.8f, 8}, ink);
            if (icon == Icon::View)
                p.dot({7.8f, 7.8f}, 2.2f);
            else
                p.line({3, 13.6f}, {12.8f, 2.4f}, ink, 1.1f);
            break;
        case Icon::Lock:
        case Icon::Unlock:
            p.box({3, 7}, {12.8f, 13.8f}, ink, 1.0f);
            p.arc({8, 5.4f}, 3.0f, 0.5f, icon == Icon::Lock ? 1.0f : 0.86f, ink);
            p.line({5, 5.4f}, {5, 7});
            if (icon == Icon::Lock) p.line({11, 5.4f}, {11, 7});
            break;
        case Icon::Filter:
            p.path({{1.8f, 2.6f}, {14, 2.6f}, {9.4f, 8.2f}, {9.4f, 13.4f}, {6.4f, 11.6f}, {6.4f, 8.2f}}, true, ink);
            break;
        case Icon::Play:
            p.fill({{4, 2}, {13.6f, 7.9f}, {4, 13.8f}}, ink);
            break;
        case Icon::More:
            for (const float x : {3.0f, 7.8f, 12.6f}) p.dot({x, 7.8f}, 1.4f);
            break;
        case Icon::Down:
            p.path({{4, 6}, {8, 10}, {12, 6}});
            break;
        case Icon::Right:
            p.path({{6, 4}, {10, 8}, {6, 12}});
            break;
        case Icon::Left:
            p.path({{10, 4}, {6, 8}, {10, 12}});
            break;
        case Icon::Search:
            p.ring({6.8f, 6.8f}, 4.4f, ink);
            p.line({10.2f, 10.2f}, {13.8f, 13.8f}, ink, 1.3f);
            break;
        case Icon::Close:
            p.line({4, 4}, {11.8f, 11.8f});
            p.line({11.8f, 4}, {4, 11.8f});
            break;
        case Icon::Reset:
            p.arc({8, 8.4f}, 5.2f, -0.33f, 0.47f, ink);
            p.head({4.4f, 4.4f}, -1, 0.35f, ink, 2.8f);
            p.curve({4.6f, 4.6f}, {5.6f, 3.6f}, {6.6f, 3.2f}, {8, 3.2f}, ink);
            break;
        case Icon::Add:
            p.line({7.8f, 2.6f}, {7.8f, 13});
            p.line({2.6f, 7.8f}, {13, 7.8f});
            break;
        case Icon::SideLeft:
        case Icon::SideRight:
            p.rect({1.8f, 2.6f}, {14, 13}, ink);
            if (icon == Icon::SideLeft)
                p.box({1.8f, 2.6f}, {5.8f, 13}, ink, 0);
            else
                p.box({10, 2.6f}, {14, 13}, ink, 0);
            break;
        case Icon::Warning:
            p.path({{8, 1.8f}, {14.4f, 13.4f}, {1.4f, 13.4f}}, true, ink);
            p.line({7.9f, 6}, {7.9f, 9.4f});
            p.dot({7.9f, 11.4f}, 0.9f);
            break;
        case Icon::Focus:
            p.path({{1.8f, 5}, {1.8f, 1.8f}, {5, 1.8f}});
            p.path({{10.8f, 1.8f}, {14, 1.8f}, {14, 5}});
            p.path({{14, 10.8f}, {14, 14}, {10.8f, 14}});
            p.path({{5, 14}, {1.8f, 14}, {1.8f, 10.8f}});
            p.dot({7.9f, 7.9f}, 1.8f);
            break;
        case Icon::Up:
            p.path({{4, 10}, {8, 6}, {12, 10}});
            break;
        case Icon::AlignLeft:
            p.line({2.4f, 1.8f}, {2.4f, 14});
            p.box({5, 4.6f}, {12, 11.2f}, ink);
            break;
        case Icon::AlignRight:
            p.line({13.4f, 1.8f}, {13.4f, 14});
            p.box({3.8f, 4.6f}, {10.8f, 11.2f}, ink);
            break;
        case Icon::AlignTop:
            p.line({1.8f, 2.4f}, {14, 2.4f});
            p.box({4.6f, 5}, {11.2f, 12}, ink);
            break;
        case Icon::AlignBottom:
            p.line({1.8f, 13.4f}, {14, 13.4f});
            p.box({4.6f, 3.8f}, {11.2f, 10.8f}, ink);
            break;
        case Icon::AlignMiddle:
            p.line({7.9f, 1.4f}, {7.9f, 14.4f}, faint);
            p.line({1.4f, 7.9f}, {14.4f, 7.9f}, faint);
            p.box({4.8f, 4.8f}, {11, 11}, ink);
            break;
        case Icon::UvTurnBack:
            picture(p, faint);
            p.arc({8.2f, 8.2f}, 3.4f, 0.52f, 0.95f, ink);
            p.head({4.8f, 8.6f}, 0, 1, ink, 2.2f);
            break;
        case Icon::UvFitU:
            picture(p, faint);
            p.arrow({7, 7.9f}, {3.6f, 7.9f}, ink, 2.0f);
            p.arrow({8.8f, 7.9f}, {12, 7.9f}, ink, 2.0f);
            break;
        case Icon::UvFitV:
            picture(p, faint);
            p.arrow({7.9f, 7}, {7.9f, 3.6f}, ink, 2.0f);
            p.arrow({7.9f, 8.8f}, {7.9f, 12}, ink, 2.0f);
            break;
        case Icon::Pause:
            p.box({3.6f, 2.6f}, {6.6f, 13}, ink, 0);
            p.box({9, 2.6f}, {12, 13}, ink, 0);
            break;
        case Icon::Count:
        case Icon::Nothing:
            break;
    }
}

constexpr const char* kNames[] = {
    "Select",        "Move",         "Rotate",
    "Scale",         "Extrude",      "DrawPolygon",
    "Cut",           "Paint",        "Eyedropper",
    "AddQuad",       "AddBox",       "AddPlane",
    "AddStairs",     "AddWallStrip", "CollisionFloor",
    "CollisionWall", "Measure",      "Uv",
    "FloorRamp",     "Meet",         "WalkHere",
    "Weld",          "Object",       "Vertex",
    "Edge",          "Face",         "Delete",
    "Help",          "Grid",         "Layers",
    "Camera",        "Room",         "Weather",
    "Event",         "Model",        "Split",
    "OtherSide",     "WholePiece",   "Merge",
    "Connect",       "MiddlePoint",  "LoopCut",
    "Subdivide",     "Flip",         "TwoSides",
    "OneSide",       "MirrorX",      "MirrorY",
    "MirrorZ",       "Duplicate",    "Separate",
    "Copy",          "Paste",        "All",
    "None",          "Linked",       "Grow",
    "UvMirrorU",     "UvMirrorV",    "UvTurn",
    "UvFit",         "UvRepeat",     "UvStretch",
    "Save",          "Undo",         "Redo",
    "Snap",          "View",         "Hidden",
    "Lock",          "Unlock",       "Filter",
    "Play",          "More",         "Down",
    "Right",         "Left",         "Search",
    "Close",         "Reset",        "Add",
    "SideLeft",      "SideRight",    "Warning",
    "Focus",         "Up",           "AlignLeft",
    "AlignRight",    "AlignTop",     "AlignBottom",
    "AlignMiddle",   "UvTurnBack",   "UvFitU",
    "UvFitV",        "Pause",
};
static_assert(std::size(kNames) == static_cast<std::size_t>(Icon::Count));

}  // namespace

const char* icon_name(Icon icon) {
    const auto at = static_cast<std::size_t>(icon);
    return at < std::size(kNames) ? kNames[at] : "";
}

void draw_icon(ImDrawList* list, ImVec2 at, float side, Icon icon, ImU32 ink) {
    Pen pen(list, at, side, ink);
    draw(pen, icon);
}

}  // namespace sh::tools
