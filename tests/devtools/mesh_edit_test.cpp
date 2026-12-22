// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The map editor's editable mesh (engine/devtools/mesh_edit.h): its operations, its source file and the glb the
// game reads back.

#include "engine/devtools/mesh_edit.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <span>

#include "framework/sh_test.h"
#include "render/scene/area_cells.h"

namespace me = sh::devtools::meshedit;

namespace {
bool near(double a, double b, double eps = 1e-6) { return std::abs(a - b) < eps; }
}  // namespace

SH_TEST(mesh_edit_primitives_face_outward) {
    me::Mesh m;
    const int quad = me::add_quad(m, {1, 0, 2}, 2, 4);
    SH_CHECK(m.points.size() == 4 && m.faces.size() == 1);
    SH_CHECK(near(me::face_normal(m, quad)[1], -1.0));  // up is -y
    SH_CHECK(near(me::face_area(m, quad), 8.0));
    const std::vector<int> box = me::add_box(m, {10, 0, 10}, 2, 3, 2);
    SH_CHECK(box.size() == 6);
    for (const int f : box) {
        const me::Vec3 n = me::face_normal(m, f), c = me::face_centre(m, f);
        SH_CHECK(n[0] * (c[0] - 10) + n[1] * (c[1] + 1.5) + n[2] * (c[2] - 10) > 0.9);
    }
    const std::vector<int> stairs = me::add_stairs(m, {20, 0, 0}, 1, 0.3, 0.2, 4);
    SH_CHECK(stairs.size() == 8);
    const std::vector<int> strip = me::add_wall_strip(m, {{0, 0, 0}, {2, 0, 0}, {2, 0, 2}}, 2.5);
    SH_CHECK(strip.size() == 2);
    SH_CHECK(!me::add_polygon(m, {{0, 0, 0}, {1, 0, 0}}));
    SH_CHECK(!me::add_polygon(m, {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}}));
}

SH_TEST(mesh_edit_extrude_split_merge) {
    me::Mesh m;
    const int quad = me::add_quad(m, {0, 0, 0}, 2, 2);
    const std::vector<int> sides = me::extrude_faces(m, {quad}, {0, -1, 0});
    SH_CHECK(sides.size() == 4 && m.points.size() == 8 && m.faces.size() == 5);
    SH_CHECK(near(me::face_centre(m, quad)[1], -1.0));
    for (const int f : sides) SH_CHECK(std::abs(me::face_normal(m, f)[1]) < 1e-9 && near(me::face_area(m, f), 2.0));

    // An edge split puts the point into both faces that share it.
    const me::Edge e = me::edge_of(m.faces[quad].v[0], m.faces[quad].v[1]);
    SH_CHECK(me::faces_of_edge(m, e).size() == 2);
    const auto point = me::split_edge(m, e, 0.5);
    SH_CHECK(point && m.faces[quad].v.size() == 5);
    // A cut between two points of the face makes two faces of the same area in sum.
    const auto cut = me::split_face(m, quad, point.value(), m.faces[quad].v[3]);
    SH_CHECK(cut);
    SH_CHECK(near(me::face_area(m, quad) + me::face_area(m, cut.value()), 4.0));
    SH_CHECK(!me::split_face(m, quad, m.faces[quad].v[0], m.faces[quad].v[1]));

    // Edges extrude into new faces.
    me::Mesh strip;
    const int base = me::add_quad(strip, {0, 0, 0}, 2, 2);
    std::vector<me::Edge> moved;
    const std::vector<int> made =
        me::extrude_edges(strip, {me::edge_of(strip.faces[base].v[0], strip.faces[base].v[1])}, {0, -2, 0}, &moved);
    SH_CHECK(made.size() == 1 && moved.size() == 1 && strip.points.size() == 6);
    SH_CHECK(near(me::face_area(strip, made[0]), 4.0));

    // Merging two points of a quad leaves a triangle; merging three kills it.
    me::Mesh tri;
    const int q = me::add_quad(tri, {0, 0, 0}, 2, 2);
    SH_CHECK(me::merge_points(tri, {tri.faces[q].v[0], tri.faces[q].v[1]}));
    SH_CHECK(tri.faces.size() == 1 && tri.faces[0].v.size() == 3);
    me::Mesh two;
    me::add_quad(two, {0, 0, 0}, 2, 2);
    me::add_quad(two, {2, 0, 0}, 2, 2);
    SH_CHECK(two.points.size() == 8);
    SH_CHECK(me::weld(two, 1e-3) == 2 && two.points.size() == 6 && two.faces.size() == 2);
    SH_CHECK(me::linked_faces(two, {0}).size() == 2);
    me::remove_faces(two, {0});
    SH_CHECK(two.faces.size() == 1);
    me::compact(two);
    SH_CHECK(two.points.size() == 4);
}

SH_TEST(mesh_edit_knife_cuts_every_face_between_two_points) {
    // Three quads in a row along x (a strip 6 x 2 at y = 0); a cut from a point on the first's outer edge to one on
    // the last's, seen from above, crosses both inner edges.
    me::Mesh m;
    m.points = {{0, 0, 0}, {2, 0, 0}, {4, 0, 0}, {6, 0, 0}, {0, 0, 2}, {2, 0, 2}, {4, 0, 2}, {6, 0, 2}};
    for (int i = 0; i < 3; ++i) {
        me::Face f;
        f.v = {i, i + 1, i + 5, i + 4};
        f.uv = {{i * 0.25, 0.0}, {(i + 1) * 0.25, 0.0}, {(i + 1) * 0.25, 1.0}, {i * 0.25, 1.0}};
        m.faces.push_back(f);
    }
    const double area = me::face_area(m, 0) + me::face_area(m, 1) + me::face_area(m, 2);
    const int a = me::split_edge(m, me::edge_of(0, 4), 0.5).value();
    const int b = me::split_edge(m, me::edge_of(3, 7), 0.5).value();
    SH_CHECK(me::knife(m, a, b, {3, -10, 1}) == 3);
    SH_CHECK(m.faces.size() == 6 && m.points.size() == 12);
    double sum = 0.0;
    for (int f = 0; f < 6; ++f) sum += me::face_area(m, f);
    SH_CHECK(near(sum, area));
    // The new points stand on the line, with the picture's coordinates between their neighbours'.
    for (std::size_t i = 10; i < 12; ++i) SH_CHECK(near(m.points[i][2], 1.0) && near(m.points[i][1], 0.0));
    for (const me::Face& f : m.faces)
        for (std::size_t k = 0; k < f.v.size(); ++k)
            if (f.v[k] >= 8) SH_CHECK(near(f.uv[k][1], 0.5));
    // Points with nothing between them but air: nothing is cut.
    me::Mesh two;
    (void)me::add_quad(two, {0, 0, 0}, 1, 1);
    (void)me::add_quad(two, {10, 0, 0}, 1, 1);
    SH_CHECK(me::knife(two, 0, 5, {5, -10, 0}) == 0 && two.faces.size() == 2);
}

SH_TEST(mesh_edit_welds_groups_of_close_points) {
    // Two quads side by side share an edge in place but not in points; a third lies exactly on the first.
    me::Mesh m;
    me::add_quad(m, {0, 0, 0}, 2, 2);
    me::add_quad(m, {2, 0, 0}, 2, 2);
    m.points[4][0] += 0.0004;  // one of the second quad's points on the seam, a little off
    const int first_copy = static_cast<int>(m.points.size());
    me::add_quad(m, {0, 0, 0}, 2, 2);
    const std::vector<me::Uv> uv_before = m.faces[1].uv;
    SH_CHECK(m.points.size() == 12 && m.faces.size() == 3);
    // Exactly coincident points only: the copy's four pairs, and the seam point that was not moved.
    SH_CHECK(me::close_points(m, 0.0).size() == 4);
    const auto groups = me::close_points(m, 0.001);
    SH_CHECK(groups.size() == 4);
    std::size_t in_groups = 0;
    for (const auto& g : groups) in_groups += g.size();
    SH_CHECK(in_groups == 10);  // two groups of three (seam and copy), two of two
    // Only among chosen points: the copy's points alone have nothing near among themselves.
    std::set<int> copy_only;
    for (int p = first_copy; p < first_copy + 4; ++p) copy_only.insert(p);
    SH_CHECK(me::close_points(m, 0.001, copy_only).empty());
    // One group welded: two points fewer where three stood, no face lost yet.
    me::Mesh one = m;
    const auto three = std::find_if(groups.begin(), groups.end(), [](const auto& g) { return g.size() == 3; });
    SH_CHECK(three != groups.end());
    SH_CHECK(me::weld_groups(one, {*three}) == 2 && one.faces.size() == 3);
    // All of them: 6 points stay, the copy of the first quad goes as a face drawn twice, the pictures stay.
    SH_CHECK(me::weld_groups(m, groups, me::WeldAt::First) == 6);
    SH_CHECK(m.points.size() == 6 && m.faces.size() == 2);
    SH_CHECK(m.faces[1].uv == uv_before);
    SH_CHECK(me::close_points(m, 0.001).empty());
    // No edge is left with one face only along the seam: the two quads are linked.
    SH_CHECK(me::linked_faces(m, {0}).size() == 2);
    // The middle: two points 0.002 apart meet halfway.
    me::Mesh mid;
    me::add_quad(mid, {0, 0, 0}, 2, 2);
    me::add_quad(mid, {2.002, 0, 0}, 2, 2);
    const auto pairs = me::close_points(mid, 0.01);
    SH_CHECK(pairs.size() == 2);
    SH_CHECK(me::weld_groups(mid, pairs, me::WeldAt::Middle) == 2);
    bool halfway = false;
    for (const me::Vec3& p : mid.points) halfway = halfway || near(p[0], 1.001);
    SH_CHECK(halfway);
}

SH_TEST(mesh_edit_weld_onto_sews_new_points_to_old_ones_only) {
    me::Mesh m;
    (void)me::add_quad(m, {0, 0, 0}, 2, 2);
    me::Mesh other;
    (void)me::add_quad(other, {2.004, 0, 0}, 2, 2);
    const int first = static_cast<int>(m.points.size());
    const std::vector<int> made = me::append(m, other);
    const std::vector<me::Uv> uv = m.faces[static_cast<std::size_t>(made[0])].uv;
    SH_CHECK(m.points.size() == 8);
    SH_CHECK(me::weld_onto(m, first, 0.01) == 2);
    SH_CHECK(m.points.size() == 6 && m.faces.size() == 2);
    SH_CHECK(m.faces[1].uv == uv);
    SH_CHECK(me::weld_onto(m, static_cast<int>(m.points.size()), 0.01) == 0);
}

SH_TEST(mesh_edit_subdivide_poke_loop_keep_the_picture) {
    // Two quads side by side; the first is cut 2 x 2 times: 9 quads, and the neighbour takes the two new points.
    me::Mesh m;
    m.points = {{0, 0, 0}, {3, 0, 0}, {3, 0, 3}, {0, 0, 3}, {6, 0, 0}, {6, 0, 3}};
    me::Face a, b;
    a.v = {0, 1, 2, 3};
    a.uv = {{0, 0}, {0.5, 0}, {0.5, 1}, {0, 1}};
    b.v = {1, 4, 5, 2};
    b.uv = {{0.5, 0}, {1, 0}, {1, 1}, {0.5, 1}};
    m.faces = {a, b};
    // The picture's place by the point: u = x / 6, v = z / 3 everywhere, before and after.
    const auto picture_kept = [](const me::Mesh& mesh) {
        for (const me::Face& f : mesh.faces)
            for (std::size_t i = 0; i < f.v.size(); ++i) {
                const me::Vec3& p = mesh.points[static_cast<std::size_t>(f.v[i])];
                if (!near(f.uv[i][0], p[0] / 6.0) || !near(f.uv[i][1], p[2] / 3.0)) return false;
            }
        return true;
    };
    const double area = me::face_area(m, 0) + me::face_area(m, 1);
    const std::vector<int> made = me::subdivide_faces(m, {0}, 2);
    SH_CHECK(made.size() == 9 && m.faces.size() == 10);
    SH_CHECK(m.faces[1].v.size() == 6);
    SH_CHECK(picture_kept(m));
    double sum = 0.0;
    for (std::size_t f = 0; f < m.faces.size(); ++f) sum += me::face_area(m, static_cast<int>(f));
    SH_CHECK(near(sum, area));
    // A triangle into four, a point into a face.
    me::Mesh t;
    t.points = {{0, 0, 0}, {6, 0, 0}, {0, 0, 3}};
    me::Face tri;
    tri.v = {0, 1, 2};
    tri.uv = {{0, 0}, {1, 0}, {0, 1}};
    t.faces = {tri};
    SH_CHECK(me::subdivide_faces(t, {0}, 1).size() == 4 && picture_kept(t));
    const auto poked = me::poke_face(t, 0, {1.0, 0.5, 0.5});
    SH_CHECK(poked && near(t.points[static_cast<std::size_t>(poked.value())][1], 0.0) && picture_kept(t));
    // A loop cut across a strip of three quads: four new points, six faces.
    me::Mesh strip;
    for (int i = 0; i < 4; ++i) {
        strip.points.push_back({i * 2.0, 0, 0});
        strip.points.push_back({i * 2.0, 0, 3});
    }
    for (int i = 0; i < 3; ++i) {
        me::Face q;
        q.v = {i * 2, i * 2 + 2, i * 2 + 3, i * 2 + 1};
        for (const int p : q.v)
            q.uv.push_back({strip.points[static_cast<std::size_t>(p)][0] / 6.0,
                            strip.points[static_cast<std::size_t>(p)][2] / 3.0});
        strip.faces.push_back(q);
    }
    const auto cut = me::loop_cut(strip, me::edge_of(0, 1), 0.25);
    SH_CHECK(cut && cut.value().size() == 4 && strip.faces.size() == 6 && picture_kept(strip));
    for (const int p : cut.value()) SH_CHECK(near(strip.points[static_cast<std::size_t>(p)][2], 0.75));
    // A corner dragged: the picture keeps its place, the corner takes the coordinates of where it now is.
    me::Mesh q;
    q.points = {{0, 0, 0}, {6, 0, 0}, {6, 0, 3}, {0, 0, 3}};
    me::Face whole;
    whole.v = {0, 1, 2, 3};
    whole.uv = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    q.faces = {whole};
    const me::UvKeep kept = me::uv_keep(q, {2});
    me::translate(q, {2}, {3, 0, 1.5});
    me::uv_keep_apply(q, kept, {2});
    SH_CHECK(picture_kept(q));
    SH_CHECK(me::uv_keep(q, {0, 1, 2, 3}).faces.empty());
}

SH_TEST(mesh_edit_transforms_and_flip) {
    me::Mesh m;
    const int quad = me::add_quad(m, {0, 0, 0}, 2, 2);
    me::translate(m, me::points_of_faces(m, {quad}), {1, -2, 3});
    SH_CHECK(near(me::face_centre(m, quad)[0], 1.0) && near(me::face_centre(m, quad)[1], -2.0));
    me::transform(m, me::points_of_faces(m, {quad}), me::rotation_about(1, 90), me::face_centre(m, quad));
    SH_CHECK(near(me::face_area(m, quad), 4.0) && near(me::face_normal(m, quad)[1], -1.0));
    me::transform(m, me::points_of_faces(m, {quad}), {2, 0, 0, 0, 1, 0, 0, 0, 1}, me::face_centre(m, quad));
    SH_CHECK(near(me::face_area(m, quad), 8.0));
    me::flip(m, {quad});
    SH_CHECK(near(me::face_normal(m, quad)[1], 1.0));
    const auto hit = me::ray_faces(m, {1, -10, 3}, {0, 1, 0});
    SH_CHECK(hit && hit->face == quad && near(hit->t, 8.0));
    SH_CHECK(!me::ray_faces(m, {50, -10, 3}, {0, 1, 0}));
}

SH_TEST(mesh_edit_mirror_part_leaves_the_neighbours) {
    // Two quads side by side sharing an edge, the first a trapezium with a picture of its own.
    me::Mesh start;
    start.points = {{0, 0, 0}, {2, 0, 0}, {2, 0, 2}, {0.5, -1, 2}, {4, 0, 0}, {4, 0, 2}};
    start.faces = {{{0, 1, 2, 3}, {{0, 0}, {1, 0}, {1, 1}, {0.25, 1}}, -1, false},
                   {{1, 4, 5, 2}, {{0, 0}, {1, 0}, {1, 1}, {0, 1}}, -1, false}};
    const me::Vec3 normal = me::face_normal(start, 0);
    me::History h(start);
    const auto doubled = me::mirror_part(h.edit("mirror"), {0}, {}, {1, 0, 0}, {1, 0, 1});
    const me::Mesh once = h.mesh();
    SH_CHECK(doubled.size() == 2 && once.points.size() == 8);
    // The neighbour and its points are as they were.
    SH_CHECK(once.faces[1] == start.faces[1]);
    for (const int p : {1, 2, 4, 5}) SH_CHECK(once.points[p] == start.points[p]);
    // Every corner mirrored, with its own coordinates of the picture.
    for (std::size_t c = 0; c < 4; ++c) {
        const me::Vec3& was = start.points[start.faces[0].v[c]];
        const std::size_t to = (4 - c) % 4;
        const me::Vec3& is = once.points[once.faces[0].v[to]];
        SH_CHECK(near(is[0], 2.0 - was[0]) && near(is[1], was[1]) && near(is[2], was[2]));
        SH_CHECK(once.faces[0].uv[to] == start.faces[0].uv[c]);
    }
    // The front is the mirror image of the front, not its back.
    const me::Vec3 turned = me::face_normal(once, 0);
    SH_CHECK(near(turned[0], -normal[0]) && near(turned[1], normal[1]) && near(turned[2], normal[2]));

    // Again: the shape it had, and nothing more to double.
    SH_CHECK(me::mirror_part(h.edit("mirror"), {0}, {}, {1, 0, 0}, {1, 0, 1}).empty());
    for (std::size_t c = 0; c < 4; ++c) {
        const me::Vec3 &was = start.points[start.faces[0].v[c]], &is = h.mesh().points[h.mesh().faces[0].v[c]];
        for (std::size_t k = 0; k < 3; ++k) SH_CHECK(near(is[k], was[k]));
    }
    SH_CHECK(h.mesh().faces[0].uv == start.faces[0].uv);
    SH_CHECK(!h.undo().empty() && h.mesh() == once);
    SH_CHECK(!h.undo().empty() && h.mesh() == start && !h.can_undo());

    // A turned mesh: a slanting plane. Points that make up no whole face only move, in the faces they have.
    me::Mesh lone = start;
    const double d = std::sqrt(0.5);
    SH_CHECK(me::mirror_part(lone, {}, {3}, {d, 0, d}, {0, 0, 0}).empty());
    SH_CHECK(near(lone.points[3][0], -2.0) && near(lone.points[3][1], -1.0) && near(lone.points[3][2], -0.5));
    SH_CHECK(lone.faces == start.faces && lone.points.size() == start.points.size());
}

namespace {
// A level sheet of n x n quads of a metre, point (x, z) at x + z * (n + 1), each quad with a picture of its own.
me::Mesh sheet(int n) {
    me::Mesh m;
    for (int z = 0; z <= n; ++z)
        for (int x = 0; x <= n; ++x) m.points.push_back({double(x), 0, double(z)});
    const auto at = [n](int x, int z) { return x + z * (n + 1); };
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) {
            const double u = x / 8.0, v = z / 8.0;
            m.faces.push_back({{at(x, z), at(x, z + 1), at(x + 1, z + 1), at(x + 1, z)},
                               {{u, v}, {u, v + 0.1}, {u + 0.1, v + 0.1}, {u + 0.1, v}},
                               -1,
                               false});
        }
    return m;
}
// Every corner of every face stands where it stood and has the coordinates it had.
bool same_shape(const me::Mesh& a, const me::Mesh& b) {
    if (a.faces.size() != b.faces.size()) return false;
    for (std::size_t f = 0; f < a.faces.size(); ++f) {
        if (a.faces[f].uv != b.faces[f].uv || a.faces[f].v.size() != b.faces[f].v.size()) return false;
        for (std::size_t c = 0; c < a.faces[f].v.size(); ++c)
            if (a.points[static_cast<std::size_t>(a.faces[f].v[c])] !=
                b.points[static_cast<std::size_t>(b.faces[f].v[c])])
                return false;
    }
    return true;
}
}  // namespace

SH_TEST(mesh_edit_split_points) {
    const me::Mesh start = sheet(2);
    me::History h(start);
    const auto split = me::split_points(h.edit("split"), {4, 1, 0});
    // The middle has four corners, the middle of a border two, a corner of the sheet one: nothing to split there.
    SH_CHECK(split.size() == 2 && split.at(4).size() == 4 && split.at(1).size() == 2);
    SH_CHECK(split.at(4).front() == 4 && h.mesh().points.size() == 9 + 3 + 1);
    SH_CHECK(same_shape(h.mesh(), start));
    std::set<int> used;
    for (const me::Face& f : h.mesh().faces)
        for (const int p : f.v)
            if (h.mesh().points[static_cast<std::size_t>(p)] == start.points[4]) used.insert(p);
    SH_CHECK(used.size() == 4);
    me::Mesh back = h.mesh();
    SH_CHECK(me::weld(back, 0.0) == 4 && back == start);
    SH_CHECK(!h.undo().empty() && h.mesh() == start && !h.can_undo());
}

SH_TEST(mesh_edit_split_edges_across) {
    // From border to border: two pieces, the smaller side first.
    const me::Mesh start = sheet(3);
    me::History h(start);
    const me::EdgeSplit cut = me::split_edges(h.edit("split"), {{1, 5}, {5, 9}, {9, 13}});
    const me::Mesh& m = h.mesh();
    SH_CHECK(cut.points_made == 4 && cut.ends_joined == 0 && cut.sides.size() == 2);
    SH_CHECK(cut.sides[0].size() == 3 && cut.sides[1].size() == 3 && same_shape(m, start));
    SH_CHECK(me::linked_faces(m, {0}).size() == 3 && me::linked_faces(m, {1}).size() == 6);
    // One side moves alone: the faces of the other keep their places.
    me::Mesh moved = m;
    me::translate(moved, me::points_of_edges(cut.sides[0]), {-0.5, 0, 0});
    for (const int f : {1, 2, 4, 5, 7, 8})
        for (const int p : m.faces[static_cast<std::size_t>(f)].v)
            SH_CHECK(moved.points[static_cast<std::size_t>(p)] == m.points[static_cast<std::size_t>(p)]);
    SH_CHECK(near(moved.points[static_cast<std::size_t>(cut.sides[0][0].first)][0], 0.5));
    me::Mesh back = m;
    SH_CHECK(me::weld(back, 0.0) == 4 && back == start);
    // Split again: nothing to do, and both sides are known.
    me::Mesh again = m;
    const me::EdgeSplit second = me::split_edges(again, {cut.sides[1].begin(), cut.sides[1].end()});
    SH_CHECK(second.points_made == 0 && again == m && second.sides == cut.sides);
    SH_CHECK(!h.undo().empty() && h.mesh() == start && !h.can_undo());
}

SH_TEST(mesh_edit_split_edges_open_ends) {
    const me::Mesh start = sheet(3);
    // One edge inside the surface: both ends stay joined, nothing opens.
    me::Mesh m = start;
    me::EdgeSplit cut = me::split_edges(m, {{5, 9}});
    SH_CHECK(cut.points_made == 0 && cut.sides.empty() && cut.ends_joined == 2 && m == start);
    // From the border inwards: a slit, open but at its inner end.
    cut = me::split_edges(m, {{1, 5}, {5, 9}});
    SH_CHECK(cut.points_made == 2 && cut.ends_joined == 1 && cut.sides.size() == 2);
    SH_CHECK(cut.sides[0].size() == 2 && cut.sides[1].size() == 2 && same_shape(m, start));
    SH_CHECK(me::linked_faces(m, {0}).size() == 9);
    // The border itself has nothing beside it.
    m = start;
    SH_CHECK(me::split_edges(m, {{0, 1}}).points_made == 0 && m == start);
    SH_CHECK(me::split_edges(m, {{0, 15}}).sides.empty() && m == start);  // no such edge
    // One end came apart before, as points: the edge still opens at the other.
    m = sheet(2);
    const auto points = me::split_points(m, {4});
    cut = me::split_edges(m, {{1, points.at(4).front()}});
    SH_CHECK(cut.points_made == 1 && cut.ends_joined == 0 && cut.sides.size() == 2 && same_shape(m, sheet(2)));
}

SH_TEST(mesh_edit_split_edges_loop_and_branch) {
    const me::Mesh start = sheet(3);
    // Round the middle quad: it comes out whole.
    me::Mesh m = start;
    me::EdgeSplit cut = me::split_edges(m, {{5, 6}, {5, 9}, {9, 10}, {6, 10}});
    SH_CHECK(cut.points_made == 4 && cut.sides.size() == 2 && cut.ends_joined == 0);
    SH_CHECK(cut.sides[0].size() == 4 && cut.sides[1].size() == 4 && same_shape(m, start));
    SH_CHECK(me::linked_faces(m, {4}).size() == 1);
    const std::set<int> inner = me::points_of_edges(cut.sides[0]);
    SH_CHECK(std::all_of(m.faces[4].v.begin(), m.faces[4].v.end(), [&](int p) { return inner.count(p) != 0; }));
    // A line with a branch, each arm to the border: three sides.
    const me::Mesh small = sheet(2);
    m = small;
    cut = me::split_edges(m, {{1, 4}, {4, 7}, {4, 5}});
    SH_CHECK(cut.sides.size() == 3 && cut.points_made == 2 + 1 + 1 + 1 && same_shape(m, small));
    std::set<std::size_t> lengths;
    for (const auto& side : cut.sides) lengths.insert(side.size());
    SH_CHECK(lengths == std::set<std::size_t>({2}));
    SH_CHECK(me::weld(m, 0.0) == cut.points_made && m == small);
}

SH_TEST(mesh_edit_detach_faces) {
    const me::Mesh start = sheet(2);
    me::History h(start);
    const auto shared = me::detach_faces(h.edit("split"), {0, 1});
    SH_CHECK(shared.size() == 3 && h.mesh().points.size() == 12 && same_shape(h.mesh(), start));
    SH_CHECK(me::linked_faces(h.mesh(), {0}).size() == 2);  // the two stay one piece
    SH_CHECK(me::detach_faces(h.edit("split"), {0, 1}).empty());
    SH_CHECK(me::weld(h.edit("weld"), 0.0) == 3 && h.mesh() == start);
}

SH_TEST(mesh_edit_texture_coordinates) {
    me::Mesh m;
    const int wall = me::add_plane(m, {0, 0, 0}, {4, 0, 0}, 2);
    // 64 texels a metre on a 256 x 256 picture: 4 m is one picture wide, 2 m half a picture high.
    me::uv_planar(m, {wall}, 64, 256, 256);
    me::Uv lo, hi;
    me::uv_bounds(m, wall, &lo, &hi);
    SH_CHECK(near(hi[0] - lo[0], 1.0) && near(hi[1] - lo[1], 0.5));
    SH_CHECK(near(me::texel_density(m, wall, 256, 256), 64.0, 1e-3));
    // The top of the wall is the top of the picture.
    for (std::size_t i = 0; i < 4; ++i) {
        const bool top = m.points[m.faces[wall].v[i]][1] < -1.0;
        SH_CHECK(near(m.faces[wall].uv[i][1], top ? lo[1] : hi[1]));
    }
    me::uv_fit(m, wall, {0.25, 0.5}, {0.5, 0.75});
    me::uv_bounds(m, wall, &lo, &hi);
    SH_CHECK(near(lo[0], 0.25) && near(hi[0], 0.5) && near(lo[1], 0.5) && near(hi[1], 0.75));
    me::uv_transform(m, {wall}, {0.25, 0}, 1, false, false);
    me::uv_bounds(m, wall, &lo, &hi);
    SH_CHECK(near(lo[0], 0.5) && near(hi[0], 0.75) && near(hi[1] - lo[1], 0.25));
}

SH_TEST(mesh_edit_uv_slide_turn_and_continue) {
    // Two squares side by side on the floor, sharing the edge x = 1.
    me::Mesh m;
    const int left = me::add_polygon(m, {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}).value();
    const int right = me::add_polygon(m, {{1, 0, 0}, {2, 0, 0}, {2, 0, 1}, {1, 0, 1}}).value();
    me::uv_fit(m, left, {0.0, 0.0}, {0.25, 0.25});
    me::uv_fit(m, right, {0.5, 0.5}, {0.75, 0.75});
    // The right one takes up the picture where the left one ends: the shared corners agree, the far ones go on.
    SH_CHECK(me::uv_continue(m, left, {right}) == 1);
    me::Uv lo, hi, left_lo, left_hi;
    me::uv_bounds(m, left, &left_lo, &left_hi);
    me::uv_bounds(m, right, &lo, &hi);
    SH_CHECK(std::abs((hi[0] - lo[0]) - 0.25) < 1e-9 && std::abs((hi[1] - lo[1]) - 0.25) < 1e-9);
    SH_CHECK(std::abs(lo[1] - left_lo[1]) < 1e-9 || std::abs(lo[0] - left_lo[0]) < 1e-9);
    for (std::size_t i = 0; i < 4; ++i)
        for (std::size_t k = 0; k < 4; ++k)
            if (m.faces[left].v[i] == m.faces[right].v[k]) {
                SH_CHECK(std::abs(m.faces[left].uv[i][0] - m.faces[right].uv[k][0]) < 1e-9);
                SH_CHECK(std::abs(m.faces[left].uv[i][1] - m.faces[right].uv[k][1]) < 1e-9);
            }
    // A slide of eight texels of a 256 x 128 picture, then a half turn about a point brings every corner across it.
    const me::Uv before = m.faces[left].uv[0];
    me::uv_affine(m, {left}, {8.0 / 256, 0}, 0.0, 1.0, {0, 0}, 256, 128);
    SH_CHECK(std::abs(m.faces[left].uv[0][0] - before[0] - 8.0 / 256) < 1e-12);
    me::uv_affine(m, {left}, {0, 0}, 180.0, 1.0, {0.5, 0.5}, 256, 128);
    SH_CHECK(std::abs(m.faces[left].uv[0][0] - (1.0 - before[0] - 8.0 / 256)) < 1e-9);
    SH_CHECK(std::abs(m.faces[left].uv[0][1] - (1.0 - before[1])) < 1e-9);
    // A quarter turn on a picture twice as wide as high keeps the face's shape in texels.
    me::uv_fit(m, right, {0.0, 0.0}, {0.25, 0.5});
    me::uv_affine(m, {right}, {0, 0}, 90.0, 1.0, {0.0, 0.0}, 256, 128);
    me::uv_bounds(m, right, &lo, &hi);
    SH_CHECK(std::abs((hi[0] - lo[0]) * 256 - 64) < 1e-6 && std::abs((hi[1] - lo[1]) * 128 - 64) < 1e-6);
}

SH_TEST(mesh_edit_source_round_trip_and_history) {
    me::History h;
    me::Mesh& m = h.edit("box");
    me::add_box(m, {0, 0, 0}, 1, 2, 3, me::material_index(m, {"convert/textures/BG/X.png", 3, true, false, -1}));
    m.faces[2].double_sided = true;
    const auto read = me::read_source(me::write_source(h.mesh()));
    SH_CHECK(read);
    SH_CHECK(read.value().faces == h.mesh().faces && read.value().materials == h.mesh().materials);
    for (std::size_t i = 0; i < h.mesh().points.size(); ++i)
        for (std::size_t k = 0; k < 3; ++k) SH_CHECK(near(read.value().points[i][k], h.mesh().points[i][k], 1e-5));
    SH_CHECK(!me::read_source("{\"format\": \"other\"}"));

    SH_CHECK(h.dirty() && h.can_undo());
    h.mark_saved();
    me::translate(h.edit("move", 7), {0, 1}, {1, 0, 0});
    me::translate(h.edit("move", 7), {0, 1}, {1, 0, 0});  // the same drag: one step
    SH_CHECK(h.dirty());
    SH_CHECK(h.undo() == "move" && !h.dirty() && h.mesh().faces.size() == 6);
    SH_CHECK(h.redo() == "move" && h.dirty());
    SH_CHECK(h.undo() == "move" && h.undo() == "box" && h.mesh().faces.empty() && !h.can_undo());
}

SH_TEST(mesh_edit_glb_is_read_as_a_mods_model) {
    me::Mesh m;
    const int material = me::material_index(m, {"convert/textures/BG/X.png", 2, true, false, -1});
    me::add_box(m, {1, 0, 2}, 2, 2, 2, material);
    m.faces[0].double_sided = true;
    me::add_quad(m, {5, 0, 5}, 1, 1);  // no material
    const std::vector<std::uint8_t> glb = me::write_glb(m, "crate");
    const auto models =
        sh::scene::read_glb_models(std::span<const std::uint8_t>(glb), "convert/models/mymod/crate.glb");
    SH_CHECK(models);
    SH_CHECK(models.value().size() == 1);
    const sh::scene::LibraryModel& model = models.value()[0];
    SH_CHECK(model.name == "CRATE/#0");
    // 6 quads + one doubled + one more quad: 16 triangles.
    SH_CHECK(model.mesh.indices.size() >= 16 * 3);
    bool textured = false;
    for (const sh::scene::CellMaterial& k : model.mesh.materials)
        textured = textured || (k.texture == "convert/textures/BG/X.png" && k.palette == 2 && k.texel_center_uv);
    SH_CHECK(textured);
    // The game's units and axes come back: the box stands from y = 0 up to -2 m around x = 1, z = 2.
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (const sh::scene::CellVertex& v : model.mesh.vertices) {
        const float p[3] = {v.x, v.y, v.z};
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], p[k]);
            hi[k] = std::max(hi[k], p[k]);
        }
    }
    SH_CHECK(near(lo[0], 0.0, 0.01) && near(hi[0], 5.5 * 256, 0.01) && near(lo[1], -2.0 * 256, 0.01) &&
             near(hi[1], 0.0, 0.01));
    SH_CHECK(near(lo[2], 1.0 * 256, 0.01) && near(hi[2], 5.5 * 256, 0.01));
    // A picture that repeats is named by its image alone and keeps its palette.
    me::Mesh tiled;
    me::add_quad(tiled, {0, 0, 0}, 4, 4, me::material_index(tiled, {"convert/textures/BG/X.png", 3, false, false, -1}));
    const std::vector<std::uint8_t> tiled_glb = me::write_glb(tiled, "floor");
    const auto tiled_models =
        sh::scene::read_glb_models(std::span<const std::uint8_t>(tiled_glb), "convert/models/mymod/floor.glb");
    SH_CHECK(tiled_models && tiled_models.value().size() == 1);
    if (tiled_models && !tiled_models.value().empty()) {
        const sh::scene::CellMesh& mesh = tiled_models.value()[0].mesh;
        SH_CHECK(mesh.materials.size() == 1 && mesh.materials[0].texture == "convert/textures/BG/X.png");
        SH_CHECK(!mesh.materials.empty() && mesh.materials[0].palette == 3 && !mesh.materials[0].texel_center_uv);
    }
    // An empty mesh is still a file the reader takes.
    const std::vector<std::uint8_t> empty = me::write_glb({}, "empty");
    SH_CHECK(sh::scene::read_glb_models(std::span<const std::uint8_t>(empty), "x/empty.glb"));
}

SH_TEST(mesh_edit_extract_append_and_clip) {
    me::Mesh m;
    const int wall = me::material_index(m, {"convert/textures/BG/WALL.png", 2});
    const int floor = me::material_index(m, {"convert/textures/BG/FLOOR.png", -1});
    const std::vector<int> box = me::add_box(m, {0, 0, 0}, 2, 2, 2, wall);
    const int quad = me::add_quad(m, {5, 0, 0}, 2, 2, floor);
    me::uv_fit(m, quad, {0, 0}, {1, 1});

    // A copy of faces carries its points, its coordinates and only its own material.
    const me::Mesh part = me::extract_faces(m, {quad});
    SH_CHECK(part.points.size() == 4 && part.faces.size() == 1 && part.materials.size() == 1);
    SH_CHECK(part.materials[0].texture == "convert/textures/BG/FLOOR.png");
    SH_CHECK(part.faces[0].uv == m.faces[static_cast<std::size_t>(quad)].uv);

    // Joined to another mesh, the material is found there or added, and the points stay apart.
    me::Mesh other;
    (void)me::material_index(other, {"convert/textures/BG/OTHER.png", -1});
    const std::vector<int> made = me::append(other, part);
    SH_CHECK(made.size() == 1 && other.points.size() == 4 && other.materials.size() == 2);
    SH_CHECK(other.materials[static_cast<std::size_t>(other.faces[0].material)].texture ==
             "convert/textures/BG/FLOOR.png");
    (void)me::append(other, part);
    SH_CHECK(other.points.size() == 8 && other.materials.size() == 2);

    // A plane through the middle of the quad keeps its half in front, the coordinates cut with it.
    me::Mesh half = part;
    SH_CHECK(me::clip_plane(half, {5, 0, 0}, {1, 0, 0}) == 1);
    SH_CHECK(half.faces.size() == 1 && half.points.size() == 4);
    SH_CHECK(near(me::face_area(half, 0), 2.0));
    double lo_u = 9, hi_u = -9;
    for (const me::Vec3& p : half.points) SH_CHECK(p[0] > 5.0 - 1e-9);
    for (const me::Uv& uv : half.faces[0].uv) {
        lo_u = std::min(lo_u, uv[0]);
        hi_u = std::max(hi_u, uv[0]);
    }
    SH_CHECK(near(hi_u - lo_u, 0.5));

    // A box cut in two stays closed along the cut: the faces of an edge share the new point.
    me::Mesh cut;
    (void)me::add_box(cut, {0, 0, 0}, 2, 2, 2);
    const std::size_t points = cut.points.size();
    SH_CHECK(me::clip_plane(cut, {0, -1, 0}, {0, 1, 0}) == 5);
    SH_CHECK(cut.faces.size() == 5 && cut.points.size() == points);
    // What is wholly behind goes, what is wholly in front is not touched.
    SH_CHECK(me::clip_box(m, {-2, -3, -2}, {2, 1, 2}) == 1);
    SH_CHECK(m.faces.size() == box.size());
}

namespace {

struct Box {
    me::Uv lo, hi;
};
Box box_of(const me::Mesh& m, const std::vector<int>& faces) {
    Box b;
    me::uv_box(m, faces, &b.lo, &b.hi);
    return b;
}

double area_of(const me::Mesh& m, const std::vector<int>& faces) {
    double sum = 0.0;
    for (const int f : faces) sum += me::face_area(m, f);
    return sum;
}

// A wall of two triangles, `width` x `height` metres, with a whole wall beside it on the edge x = width.
struct Pair {
    me::Mesh m;
    std::vector<int> two;
    int beside = -1;
};
Pair wall_pair(double width, double height) {
    Pair p;
    const auto a = me::add_polygon(p.m, {{0, 0, 0}, {0, -height, 0}, {width, -height, 0}});
    const auto b = me::add_polygon(p.m, {{0, 0, 0}, {width, -height, 0}, {width, 0, 0}});
    const auto c = me::add_polygon(p.m, {{width, 0, 0}, {width, -height, 0}, {width + 1, -height, 0}, {width + 1, 0, 0}});
    p.two = {a.value(), b.value()};
    p.beside = c.value();
    for (const int f : {a.value(), b.value()})
        for (std::size_t i = 0; i < 3; ++i) {
            const me::Vec3& at = p.m.points[static_cast<std::size_t>(p.m.faces[static_cast<std::size_t>(f)].v[i])];
            p.m.faces[static_cast<std::size_t>(f)].uv[i] = {0.25 + 0.25 * at[0] / width, 0.5 - 0.25 * at[1] / height};
        }
    return p;
}

// No point of the mesh lies inside an edge of a face that does not have it.
bool no_t_junction(const me::Mesh& m) {
    for (const me::Edge& e : me::edges(m)) {
        const me::Vec3 a = m.points[static_cast<std::size_t>(e.first)], b = m.points[static_cast<std::size_t>(e.second)];
        double len2 = 0.0;
        for (std::size_t k = 0; k < 3; ++k) len2 += (b[k] - a[k]) * (b[k] - a[k]);
        for (const me::Vec3& p : m.points) {
            double t = 0.0, off = 0.0;
            for (std::size_t k = 0; k < 3; ++k) t += (p[k] - a[k]) * (b[k] - a[k]) / len2;
            if (t < 1e-6 || t > 1.0 - 1e-6) continue;
            for (std::size_t k = 0; k < 3; ++k) {
                const double d = a[k] + (b[k] - a[k]) * t - p[k];
                off += d * d;
            }
            if (off < 1e-12) return false;
        }
    }
    return true;
}

// The coordinates a face gives a place of its plane, from its first three corners that are not in a line.
me::Uv uv_at(const me::Mesh& m, int face, const me::Vec3& p) {
    const me::Face& f = m.faces[static_cast<std::size_t>(face)];
    const auto xy = [&](std::size_t i) { return m.points[static_cast<std::size_t>(f.v[i])]; };
    for (std::size_t i = 1; i + 1 < f.v.size(); ++i) {
        const me::Vec3 o = xy(0), a = xy(i), b = xy(i + 1);
        const double det = (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]);
        if (std::abs(det) < 1e-9) continue;
        const double s = ((p[0] - o[0]) * (b[1] - o[1]) - (p[1] - o[1]) * (b[0] - o[0])) / det;
        const double t = ((a[0] - o[0]) * (p[1] - o[1]) - (a[1] - o[1]) * (p[0] - o[0])) / det;
        me::Uv out{};
        for (std::size_t k = 0; k < 2; ++k)
            out[k] = f.uv[0][k] + s * (f.uv[i][k] - f.uv[0][k]) + t * (f.uv[i + 1][k] - f.uv[0][k]);
        return out;
    }
    return {-1, -1};
}

}  // namespace

SH_TEST(mesh_edit_uv_stretch_box_and_mirror) {
    Pair p = wall_pair(2, 1);
    // Along u alone about the left side: the left side and v stay.
    me::uv_stretch(p.m, p.two, {2.0, 1.0}, {0.25, 0.5});
    Box b = box_of(p.m, p.two);
    SH_CHECK(near(b.lo[0], 0.25) && near(b.hi[0], 0.75) && near(b.lo[1], 0.5) && near(b.hi[1], 0.75));
    me::uv_box_to(p.m, p.two, b.lo, b.hi, {0.0, 0.0}, {0.5, 0.125});
    b = box_of(p.m, p.two);
    SH_CHECK(near(b.lo[0], 0.0) && near(b.hi[0], 0.5) && near(b.lo[1], 0.0) && near(b.hi[1], 0.125));
    SH_CHECK(me::uv_unbroken(p.m, p.two));
    // Mirrored as one piece: the box stays, the two triangles still meet, and twice is exactly nothing.
    me::uv_box_to(p.m, p.two, b.lo, b.hi, {0.1, 0.3}, {0.37, 0.77});
    b = box_of(p.m, p.two);
    const me::Mesh before = p.m;
    me::uv_mirror(p.m, p.two, true, false);
    const Box after = box_of(p.m, p.two);
    for (std::size_t k = 0; k < 2; ++k) SH_CHECK(near(after.lo[k], b.lo[k], 1e-11) && near(after.hi[k], b.hi[k], 1e-11));
    SH_CHECK(me::uv_unbroken(p.m, p.two));
    SH_CHECK(near(p.m.faces[0].uv[0][0], 0.37, 1e-9) && near(p.m.faces[0].uv[0][1], before.faces[0].uv[0][1], 1e-12));
    const me::Mesh once = p.m;
    me::uv_mirror(p.m, p.two, true, false);
    for (std::size_t f = 0; f < 2; ++f)
        for (std::size_t i = 0; i < 3; ++i) SH_CHECK(near(p.m.faces[f].uv[i][0], before.faces[f].uv[i][0], 1e-11));
    me::uv_mirror(p.m, p.two, true, false);
    SH_CHECK(p.m == once);  // to the last bit from then on
    SH_CHECK(p.m.faces[2].uv == before.faces[2].uv && p.m.points == before.points);
    // Ends the other way round mirror; an axis without size only moves.
    me::Mesh one = before;
    me::uv_box_to(one, p.two, b.lo, b.hi, {b.hi[0], b.lo[1]}, {b.lo[0], b.hi[1]});
    SH_CHECK(near(one.faces[0].uv[0][0], 0.37, 1e-9));
    for (const int f : p.two)
        for (me::Uv& uv : one.faces[static_cast<std::size_t>(f)].uv) uv[0] = 0.5;
    me::uv_box_to(one, p.two, {0.5, 0.3}, {0.5, 0.77}, {0.25, 0.3}, {0.75, 0.77});
    SH_CHECK(near(one.faces[0].uv[0][0], 0.25) && near(one.faces[1].uv[2][0], 0.25));
}

SH_TEST(mesh_edit_uv_one_piece_and_square_texels) {
    Pair p = wall_pair(4, 1);
    SH_CHECK(me::uv_pieces(p.m, p.two).size() == 1);
    SH_CHECK(me::uv_pieces(p.m, {0, 1, 2}).size() == 1);
    // Faces that share only a corner are two pieces.
    const int far = me::add_polygon(p.m, {{5, 0, 0}, {5, 1, 0}, {6, 1, 0}}).value();
    SH_CHECK(me::uv_pieces(p.m, {0, 1, 2, far}).size() == 2);
    // Each triangle fitted by itself to another part is no piece; joined, the two get one part between them.
    me::uv_fit(p.m, 0, {0, 0}, {0.25, 0.25});
    me::uv_fit(p.m, 1, {0.5, 0.5}, {0.75, 0.75});
    SH_CHECK(!me::uv_unbroken(p.m, p.two));
    SH_CHECK(me::uv_join(p.m, p.two, 0, 256, 128) && me::uv_unbroken(p.m, p.two));
    const Box b = box_of(p.m, p.two);
    me::uv_box_to(p.m, p.two, b.lo, b.hi, {0.25, 0.5}, {0.5, 1.0});
    SH_CHECK(!me::uv_join(p.m, p.two, 0, 256, 128));
    const Box fitted = box_of(p.m, p.two);
    SH_CHECK(near(fitted.lo[0], 0.25) && near(fitted.hi[0], 0.5) && near(fitted.lo[1], 0.5) && near(fitted.hi[1], 1.0));
    // 64 x 64 texels of a 256 x 128 picture over 4 x 1 m: 16 a metre along, 64 up. Square: 32 both, the middle kept.
    me::Uv d = me::uv_density(p.m, p.two, 256, 128);
    SH_CHECK(near(d[0], 16.0) && near(d[1], 64.0));
    SH_CHECK(me::uv_square(p.m, p.two, 256, 128));
    d = me::uv_density(p.m, p.two, 256, 128);
    SH_CHECK(near(d[0], 32.0) && near(d[1], 32.0));
    const Box square = box_of(p.m, p.two);
    SH_CHECK(near(square.lo[0] + square.hi[0], 0.75) && near(square.lo[1] + square.hi[1], 1.5));
    SH_CHECK(me::uv_square(p.m, p.two, 256, 128, 100.0));
    SH_CHECK(near(me::uv_density(p.m, p.two, 256, 128)[1], 100.0));
}

SH_TEST(mesh_edit_uv_repeat_of_a_part) {
    // 3 x 2 times a part of 64 x 32 texels of a 256 x 128 picture, the picture as it is, turned and mirrored.
    for (int turned = 0; turned < 3; ++turned) {
        Pair p = wall_pair(3, 2);
        if (turned == 1) me::uv_affine(p.m, p.two, {0, 0}, 90.0, 1.0, {0.375, 0.625}, 256, 128);
        if (turned == 2) me::uv_mirror(p.m, p.two, true, false);
        const me::Mesh start = p.m;
        me::UvRepeat how;
        how.lo = {0.25, 0.5};
        how.hi = {0.5, 0.75};
        how.count = {3, 2};
        const Box whole = box_of(start, p.two);
        const auto made = me::uv_repeat(p.m, p.two, 0, how, 256, 128);
        SH_CHECK(made);
        // The diagonal is gone: six squares, and the wall beside got the point on the edge between them.
        SH_CHECK(made.value().faces.size() == 6 && made.value().neighbours == 1);
        SH_CHECK(p.m.faces.size() == 7);
        SH_CHECK(near(area_of(p.m, made.value().faces), 6.0, 1e-9));
        SH_CHECK(no_t_junction(p.m));
        for (const int f : made.value().faces) {
            const Box b = box_of(p.m, {f});
            SH_CHECK(near(b.lo[0], 0.25) && near(b.hi[0], 0.5) && near(b.lo[1], 0.5) && near(b.hi[1], 0.75));
            // The middle of every square shows what the count says of the picture that lay there.
            const me::Vec3 c = me::face_centre(p.m, f);
            SH_CHECK(me::face_normal(p.m, f)[2] * me::face_normal(start, 0)[2] > 0.99);
            me::Vec3 off = c;
            off[0] += 0.05;
            off[1] += 0.03;
            const me::Uv was = uv_at(start, 0, off), now = uv_at(p.m, f, off);
            for (std::size_t k = 0; k < 2; ++k) {
                const double at = (was[k] - whole.lo[k]) / (whole.hi[k] - whole.lo[k]) * how.count[k];
                SH_CHECK(near(now[k], how.lo[k] + (at - std::floor(at)) * (how.hi[k] - how.lo[k]), 1e-9));
            }
        }
        const int beside = static_cast<int>(p.m.faces.size()) - static_cast<int>(made.value().faces.size());
        SH_CHECK(beside == 1);
        for (std::size_t f = 0; f < p.m.faces.size(); ++f) {
            const std::vector<int>& mine = made.value().faces;
            if (std::find(mine.begin(), mine.end(), static_cast<int>(f)) != mine.end()) continue;
            SH_CHECK(near(me::face_area(p.m, static_cast<int>(f)), 2.0));
            for (std::size_t i = 0; i < p.m.faces[f].v.size(); ++i) {
                const me::Vec3& at = p.m.points[static_cast<std::size_t>(p.m.faces[f].v[i])];
                const me::Uv was = uv_at(start, 2, at);
                SH_CHECK(near(p.m.faces[f].uv[i][0], was[0]) && near(p.m.faces[f].uv[i][1], was[1]));
            }
        }
        // Laid anew with another count the old cuts are gone.
        how.count = {2, 1};
        const auto again = me::uv_repeat(p.m, made.value().faces, made.value().faces.front(), how, 256, 128);
        SH_CHECK(again && again.value().faces.size() == 2 && no_t_junction(p.m));
    }
}

SH_TEST(mesh_edit_uv_repeat_mirrored_fraction_and_limit) {
    Pair p = wall_pair(3, 2);
    const me::Mesh start = p.m;
    me::UvRepeat how;
    how.lo = {0.25, 0.5};
    how.hi = {0.5, 0.75};
    how.count = {2.5, 2};
    how.mirror_u = true;
    how.mirror_v = true;
    const auto made = me::uv_repeat(p.m, p.two, 0, how, 256, 256);
    SH_CHECK(made && made.value().faces.size() == 6 && near(area_of(p.m, made.value().faces), 6.0, 1e-9));
    // Every other one mirrored: the coordinates agree on every edge between the pieces, so no seam shows.
    SH_CHECK(me::uv_unbroken(p.m, made.value().faces));
    const Box b = box_of(p.m, made.value().faces);
    SH_CHECK(near(b.lo[0], 0.25) && near(b.hi[0], 0.5) && near(b.lo[1], 0.5) && near(b.hi[1], 0.75));
    // Only along u: the seams along v are there, those along u are not.
    p.m = start;
    how.mirror_v = false;
    const auto one = me::uv_repeat(p.m, p.two, 0, how, 256, 256);
    SH_CHECK(one && !me::uv_unbroken(p.m, one.value().faces));
    // Above the limit nothing changes.
    p.m = start;
    how.limit = 100;
    how.count = {20, 20};
    SH_CHECK(!me::uv_repeat(p.m, p.two, 0, how, 256, 256) && p.m == start);
    how.count = {0, 1};
    SH_CHECK(!me::uv_repeat(p.m, p.two, 0, how, 256, 256) && p.m == start);
    // A whole picture its material repeats needs no cuts.
    how = {};
    how.count = {4, 1.5};
    how.cut = false;
    const auto plain = me::uv_repeat(p.m, p.two, 0, how, 256, 256);
    SH_CHECK(plain && p.m.faces.size() == start.faces.size() && p.m.points == start.points);
    const Box run = box_of(p.m, p.two);
    SH_CHECK(near(run.lo[0], 0.0) && near(run.hi[0], 4.0) && near(run.hi[1], 1.5));
    // At 32 texels a metre a part of 64 x 64 goes 1.5 x 1 times into 3 x 2 m.
    const me::Uv count = me::uv_repeat_count(start, {0, 1}, {0.25, 0.5}, {0.5, 0.75}, 32.0, 256, 256);
    SH_CHECK(near(count[0], 1.5) && near(count[1], 1.0));
}

SH_TEST(mesh_edit_uv_repeat_keeps_unwelded_neighbours_and_bent_faces_closed) {
    // The neighbour has points of its own on the shared edge, and the second wall stands across the first.
    Pair p = wall_pair(2, 2);
    const int corner = me::add_polygon(p.m, {{0, 0, 0}, {0, 0, 2}, {0, -2, 2}, {0, -2, 0}}).value();
    (void)me::detach_faces(p.m, {p.beside});
    me::UvRepeat how;
    how.lo = {0, 0};
    how.hi = {0.25, 0.25};
    how.count = {4, 3};
    std::vector<int> three = p.two;
    three.push_back(corner);
    const auto made = me::uv_repeat(p.m, three, 0, how, 256, 256);
    SH_CHECK(made && made.value().neighbours == 1 && no_t_junction(p.m));
    SH_CHECK(near(area_of(p.m, made.value().faces), 8.0, 1e-9));
    const Box b = box_of(p.m, made.value().faces);
    SH_CHECK(b.lo[0] > -1e-9 && b.hi[0] < 0.25 + 1e-9 && b.lo[1] > -1e-9 && b.hi[1] < 0.25 + 1e-9);
}

// A merge of two corners of a quad that are not neighbours once left a face that used the point twice.
SH_TEST(mesh_edit_a_face_pinched_by_a_merge_falls_apart) {
    me::Mesh quad;
    (void)me::add_quad(quad, {0, 0, 0}, 2, 2);
    SH_CHECK(me::merge_points(quad, {quad.faces[0].v[0], quad.faces[0].v[2]}));
    SH_CHECK(quad.faces.empty());
    // Six corners with the first and the fourth met: two triangles, each with the picture it had.
    const auto hexagon = [] {
        me::Mesh m;
        SH_CHECK(me::add_polygon(m, {{0, 0, 0}, {1, 0, -1}, {2, 0, -1}, {3, 0, 0}, {2, 0, 1}, {1, 0, 1}}));
        return m;
    };
    me::Mesh m = hexagon();
    SH_CHECK(me::merge_points(m, {0, 3}));
    SH_CHECK(m.faces.size() == 2 && m.faces[0].v.size() == 3 && m.faces[1].v.size() == 3);
    SH_CHECK(m.faces[0].uv.size() == 3 && m.faces[1].uv.size() == 3);
    me::Mesh welded = hexagon();
    SH_CHECK(me::weld_groups(welded, {{0, 3}}) == 1 && welded.faces.size() == 2);
    // A source file an older version wrote with such a face is read as what it shows.
    const auto old = me::read_source(
        R"({"format": "sh-editable-mesh", "points": [[0,0,0],[1,0,0],[1,0,1]], "faces": [{"v": [0,1,0,2]}, {"v": [0,1,2]}]})");
    SH_CHECK(old && old.value().faces.size() == 1);
}

// An L-shaped floor: a fan of triangles from its first corner would lie outside it too.
SH_TEST(mesh_edit_a_face_that_turns_inward_is_drawn_and_cut_inside) {
    me::Mesh m;
    const auto made = me::add_polygon(m, {{0, 0, 0}, {4, 0, 0}, {4, 0, 4}, {3, 0, 4}, {3, 0, 1}, {0, 0, 1}});
    SH_CHECK(made && near(me::face_area(m, 0), 7.0));
    SH_CHECK(me::triangulate(m, m.faces[0]).size() == 4);
    // Down on the notch: nothing is there. Down on both arms: the face.
    SH_CHECK(!me::ray_faces(m, {1, -5, 3}, {0, 1, 0}));
    SH_CHECK(me::ray_faces(m, {1, -5, 0.5}, {0, 1, 0}) && me::ray_faces(m, {3.5, -5, 3}, {0, 1, 0}));
    const auto models =
        sh::scene::read_glb_models(std::span<const std::uint8_t>(me::write_glb(m, "floor")), "x/floor.glb");
    SH_CHECK(models && models.value().size() == 1);
    double drawn = 0.0;
    if (models && !models.value().empty()) {
        const sh::scene::CellMesh& mesh = models.value()[0].mesh;
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            const sh::scene::CellVertex &a = mesh.vertices[mesh.indices[i]], &b = mesh.vertices[mesh.indices[i + 1]],
                                        &c = mesh.vertices[mesh.indices[i + 2]];
            drawn += std::abs((b.x - a.x) * (c.z - a.z) - (b.z - a.z) * (c.x - a.x)) * 0.5 / (256.0 * 256.0);
        }
    }
    SH_CHECK(near(drawn, 7.0, 1e-3));
    // The line from the end of one arm to the end of the other runs outside.
    SH_CHECK(!me::split_face(m, 0, 0, 2) && m.faces.size() == 1);
    SH_CHECK(me::split_face(m, 0, 1, 4) && m.faces.size() == 2);
    const auto whole = [] {
        me::Mesh l;
        (void)me::add_polygon(l, {{0, 0, 0}, {4, 0, 0}, {4, 0, 4}, {3, 0, 4}, {3, 0, 1}, {0, 0, 1}});
        return l;
    };
    const auto area = [](const me::Mesh& of) {
        double sum = 0.0;
        for (std::size_t i = 0; i < of.faces.size(); ++i) sum += me::face_area(of, static_cast<int>(i));
        return sum;
    };
    me::Mesh fine = whole();
    (void)me::subdivide_faces(fine, {0}, 2);
    SH_CHECK(near(area(fine), 7.0));
    me::Mesh poked = whole();
    SH_CHECK(me::poke_face(poked, 0, {0.5, 0, 0.5}) && near(area(poked), 7.0));
}

SH_TEST(mesh_edit_makes_nothing_of_no_size_or_no_number) {
    const double nan = std::nan(""), inf = HUGE_VAL;
    me::Mesh m;
    SH_CHECK(me::add_quad(m, {0, 0, 0}, 0, 2) < 0 && me::add_quad(m, {nan, 0, 0}, 2, 2) < 0);
    SH_CHECK(me::add_plane(m, {1, 0, 1}, {1, 0, 1}, 2) < 0 && me::add_plane(m, {0, 0, 0}, {1, 0, 0}, 0) < 0);
    SH_CHECK(me::add_box(m, {0, 0, 0}, 1, 0, 1).empty() && me::add_box(m, {0, 0, 0}, 1, inf, 1).empty());
    SH_CHECK(!me::add_polygon(m, {{0, 0, 0}, {1, 0, 0}, {nan, 0, 1}}));
    SH_CHECK(!me::add_polygon(m, {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}}));
    SH_CHECK(m.points.empty() && m.faces.empty());
    (void)me::add_box(m, {0, 0, 0}, 2, 2, 2);
    const me::Mesh before = m;
    me::translate(m, {0, 1}, {0, inf, 0});
    me::transform(m, {0, 1}, {nan, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, 0});
    SH_CHECK(m == before);
    // What a file could not say is not written into it: the source stays readable.
    m.points[0] = {nan, inf, 1e300};
    SH_CHECK(me::read_source(me::write_source(m)));
}

SH_TEST(mesh_edit_a_size_below_nothing_keeps_the_fronts) {
    me::Mesh m;
    const std::vector<int> box = me::add_box(m, {0, 0, 0}, 2, 2, 2);
    std::set<int> all;
    for (int i = 0; i < 8; ++i) all.insert(i);
    me::transform(m, all, {-1, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, 0});
    for (const int f : box) {
        const me::Vec3 n = me::face_normal(m, f), c = me::face_centre(m, f);
        SH_CHECK(n[0] * c[0] + n[1] * (c[1] + 1.0) + n[2] * c[2] > 0.9);
    }
}

SH_TEST(mesh_edit_extrusion_takes_the_look_of_its_face) {
    me::Mesh m;
    const int one = me::material_index(m, {"one.png", -1, false, false, -1});
    const int two = me::material_index(m, {"two.png", -1, false, false, -1});
    const int a = me::add_quad(m, {0, 0, 0}, 1, 1, one), b = me::add_quad(m, {5, 0, 0}, 1, 1, two);
    m.faces[static_cast<std::size_t>(b)].double_sided = true;
    const std::vector<int> sides = me::extrude_faces(m, {a, b}, {0, -1, 0});
    SH_CHECK(sides.size() == 8);
    for (const int f : sides) {
        const me::Face& face = m.faces[static_cast<std::size_t>(f)];
        const bool right = me::face_centre(m, f)[0] > 2.5;
        SH_CHECK(face.material == (right ? two : one) && face.double_sided == right);
    }
}

SH_TEST(mesh_edit_history_a_failed_edit_keeps_the_redo) {
    me::History h;
    (void)me::add_box(h.edit("box"), {0, 0, 0}, 1, 1, 1);
    me::translate(h.edit("move"), {0}, {1, 0, 0});
    const me::Mesh moved = h.mesh();
    SH_CHECK(h.undo() == "move" && h.can_redo());
    (void)h.edit("a cut that finds nothing");
    h.cancel();
    SH_CHECK(h.redo_label() == "move" && h.undo_label() == "box");
    SH_CHECK(h.redo() == "move" && h.mesh() == moved);
    SH_CHECK(h.undo() == "move");
    // The same for one that ran and changed nothing.
    me::flip(h.edit("flip"), {});
    SH_CHECK(h.cancel_if_unchanged() && h.redo_label() == "move" && h.undo_label() == "box");
    // An edit that stands drops it as before.
    me::translate(h.edit("other"), {0}, {0, 1, 0});
    SH_CHECK(!h.cancel_if_unchanged() && !h.can_redo());
}

// The two ends of an edge may be given either way round.
SH_TEST(mesh_edit_loop_cut_takes_an_edge_either_way) {
    me::Mesh m;
    (void)me::add_box(m, {0, 0, 0}, 2, 2, 2);
    const me::Edge e = me::edges(m)[0];
    SH_CHECK(me::loop_cut(m, {e.second, e.first}));
    SH_CHECK(m.points.size() == 12 && m.faces.size() == 10);
}
