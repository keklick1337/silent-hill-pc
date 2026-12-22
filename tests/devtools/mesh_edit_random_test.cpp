// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// Random sequences of the map editor's mesh operations (engine/devtools/mesh_edit.h) with fixed seeds. After every
// step the mesh has to be a sound one, and at the end the source file, the glb and the undo list give it back.

#include "engine/devtools/mesh_edit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <span>
#include <string>

#include "framework/sh_test.h"
#include "render/scene/area_cells.h"

namespace me = sh::devtools::meshedit;

namespace {

// A generator of its own: the standard distributions differ between libraries.
struct Random {
    std::uint64_t state;
    std::uint32_t next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<std::uint32_t>(state >> 33);
    }
    int below(int n) { return n > 0 ? static_cast<int>(next() % static_cast<std::uint32_t>(n)) : 0; }
    double real(double lo, double hi) { return lo + (hi - lo) * (next() % 10001) / 10000.0; }
    bool chance(int percent) { return below(100) < percent; }
};

// Empty: the mesh is sound. Else the first thing wrong with it.
std::string trouble(const me::Mesh& m) {
    for (const me::Vec3& p : m.points)
        for (const double c : p)
            if (!std::isfinite(c)) return "a point is not finite";
    for (std::size_t i = 0; i < m.faces.size(); ++i) {
        const me::Face& f = m.faces[i];
        const std::string of = " in face " + std::to_string(i);
        if (f.v.size() < 3) return "fewer than three corners" + of;
        if (f.uv.size() != f.v.size()) return "corners and coordinates differ in number" + of;
        if (f.material < -1 || f.material >= static_cast<int>(m.materials.size())) return "no such material" + of;
        for (const int p : f.v)
            if (p < 0 || p >= static_cast<int>(m.points.size())) return "no such point" + of;
        if (std::set<int>(f.v.begin(), f.v.end()).size() != f.v.size()) return "a point twice" + of;
        for (const me::Uv& uv : f.uv)
            if (!std::isfinite(uv[0]) || !std::isfinite(uv[1])) return "a coordinate is not finite" + of;
    }
    return {};
}

std::vector<int> some_faces(Random& r, const me::Mesh& m, int most) {
    std::set<int> out;
    if (m.faces.empty()) return {};
    for (int i = 1 + r.below(most); i > 0; --i) out.insert(r.below(static_cast<int>(m.faces.size())));
    return {out.begin(), out.end()};
}

std::set<int> some_points(Random& r, const me::Mesh& m, int most) {
    std::set<int> out;
    if (m.points.empty()) return out;
    for (int i = 1 + r.below(most); i > 0; --i) out.insert(r.below(static_cast<int>(m.points.size())));
    return out;
}

std::set<me::Edge> some_edges(Random& r, const me::Mesh& m, int most) {
    std::set<me::Edge> out;
    const std::vector<me::Edge> all = me::edges(m);
    if (all.empty()) return out;
    for (int i = 1 + r.below(most); i > 0; --i)
        out.insert(all[static_cast<std::size_t>(r.below(static_cast<int>(all.size())))]);
    return out;
}

me::Vec3 somewhere(Random& r, double reach) {
    return {r.real(-reach, reach), r.real(-reach, reach), r.real(-reach, reach)};
}

constexpr int kKinds = 34;
constexpr std::size_t kLargest = 260;  // faces: the steps stay quick

// One operation on `m`; its name.
const char* step(Random& r, me::Mesh& m, int kind) {
    const bool room = m.faces.size() < kLargest;
    const std::vector<int> faces = some_faces(r, m, 6);
    const std::set<int> points = some_points(r, m, 5);
    const std::set<me::Edge> edges = some_edges(r, m, 4);
    const int face = faces.empty() ? -1 : faces.front();
    const int material = m.materials.empty() ? -1 : r.below(static_cast<int>(m.materials.size()));
    switch (kind) {
        case 0:
            if (room) (void)me::add_box(m, somewhere(r, 3), r.real(0.2, 3), r.real(0.2, 3), r.real(0.2, 3), material);
            return "box";
        case 1:
            if (room) (void)me::add_quad(m, somewhere(r, 3), r.real(0.2, 3), r.real(0.2, 3), material);
            return "quad";
        case 2:
            if (room) (void)me::add_stairs(m, somewhere(r, 3), 1.0, 0.3, 0.2, 1 + r.below(4), material);
            return "stairs";
        case 3:
            if (room) (void)me::add_wall_strip(m, {somewhere(r, 3), somewhere(r, 3), somewhere(r, 3)}, 2.5, material);
            return "wall strip";
        case 4:
            if (room) (void)me::add_polygon(m, {somewhere(r, 3), somewhere(r, 3), somewhere(r, 3)}, material, 0.005);
            return "polygon";
        case 5: {
            const me::UvKeep kept = me::uv_keep(m, points);
            me::translate(m, points, somewhere(r, 0.5));
            if (r.chance(50)) me::uv_keep_apply(m, kept, points);
            return "translate";
        }
        case 6:
            me::transform(m, points, me::rotation_about(r.below(3), r.real(-180, 180)), somewhere(r, 2));
            return "rotate";
        case 7:
            if (room) (void)me::extrude_faces(m, faces, r.chance(20) ? me::Vec3{0, 0, 0} : somewhere(r, 1));
            return "extrude faces";
        case 8:
            if (room) (void)me::extrude_edges(m, {edges.begin(), edges.end()}, somewhere(r, 1));
            return "extrude edges";
        case 9:
            if (!edges.empty()) (void)me::split_edge(m, *edges.begin(), r.real(0, 1));
            return "split edge";
        case 10:
            if (face >= 0) {
                const std::vector<int>& v = m.faces[static_cast<std::size_t>(face)].v;
                const int n = static_cast<int>(v.size());
                const int a = v[static_cast<std::size_t>(r.below(n))], b = v[static_cast<std::size_t>(r.below(n))];
                (void)me::split_face(m, face, a, b);
            }
            return "split face";
        case 11:
            if (points.size() > 1) (void)me::knife(m, *points.begin(), *points.rbegin(), somewhere(r, 8));
            return "knife";
        case 12:
            (void)me::merge_points(m, points);
            return "merge";
        case 13:
            (void)me::weld(m, r.chance(50) ? 1e-3 : r.real(0, 0.6));
            return "weld";
        case 14:
            (void)me::weld_groups(m, me::close_points(m, r.real(0, 0.5), points));
            return "weld groups";
        case 15:
            me::flip(m, faces);
            return "flip";
        case 16:
            (void)me::split_points(m, points);
            return "split points";
        case 17:
            (void)me::split_edges(m, edges);
            return "split edges";
        case 18:
            (void)me::detach_faces(m, {faces.begin(), faces.end()});
            return "detach";
        case 19:
            (void)me::mirror_part(m, {faces.begin(), faces.end()}, points, somewhere(r, 1), somewhere(r, 1));
            return "mirror";
        case 20:
            me::remove_faces(m, {face});
            if (r.chance(50)) me::compact(m);
            return "remove faces";
        case 21:
            if (r.chance(30)) me::remove_points(m, {points.empty() ? -1 : *points.begin()});
            return "remove points";
        case 22: {
            const me::Mesh part = me::extract_faces(m, faces);
            const int first = static_cast<int>(m.points.size());
            if (room) (void)me::append(m, part);
            if (r.chance(50)) (void)me::weld_onto(m, first, 0.001);
            return "extract and append";
        }
        case 23:
            (void)me::clip_plane(m, somewhere(r, 3), somewhere(r, 1));
            return "clip plane";
        case 24:
            if (r.chance(30)) (void)me::clip_box(m, {-4, -4, -4}, {4, 4, 4});
            return "clip box";
        case 25:
            if (room) (void)me::subdivide_faces(m, faces, 1 + r.below(2));
            return "subdivide";
        case 26:
            if (room && face >= 0) (void)me::poke_face(m, face, me::face_centre(m, face));
            return "poke";
        case 27:
            if (room && !edges.empty())
                (void)me::loop_cut(m, *edges.begin(), r.real(0.1, 0.9),
                                   edges.size() > 1 && r.chance(50) ? &edges : nullptr);
            return "loop cut";
        case 28:
            me::set_material(m, faces,
                             me::material_index(m, {"convert/textures/BG/" + std::to_string(r.below(4)) + ".png",
                                                    r.below(3) - 1, r.chance(50), r.chance(20), -1}));
            me::set_double_sided(m, faces, r.chance(50));
            return "material";
        case 29:
            me::uv_planar(m, faces, r.real(16, 128), 256, 128);
            return "uv planar";
        case 30:
            me::uv_affine(m, faces, {r.real(-1, 1), r.real(-1, 1)}, r.real(-180, 180), r.real(0.2, 3), {0.5, 0.5}, 256,
                          128);
            me::uv_mirror(m, faces, r.chance(50), r.chance(50));
            return "uv affine and mirror";
        case 31:
            (void)me::uv_continue(m, face, faces);
            (void)me::uv_square(m, faces, 256, 128);
            return "uv continue and square";
        case 32:
            for (const std::vector<int>& piece : me::uv_pieces(m, faces)) (void)me::uv_join(m, piece, face, 256, 128);
            me::uv_box_to(m, faces, {0, 0}, {1, 1}, {0.25, 0.5}, {0.5, 1});
            return "uv join and box";
        default: {
            me::UvRepeat how;
            how.lo = {0.25, 0.25};
            how.hi = {0.75, 0.5};
            how.count = {r.real(0.5, 3), r.real(0.5, 3)};
            how.mirror_u = r.chance(50);
            how.mirror_v = r.chance(50);
            how.cut = r.chance(80);
            how.limit = 200;
            if (room) (void)me::uv_repeat(m, faces, face, how, 256, 128);
            return "uv repeat";
        }
    }
}

bool close(double a, double b, double within) { return std::abs(a - b) <= within; }

// Equal but for the five decimals the source file keeps.
bool same_but_rounded(const me::Mesh& a, const me::Mesh& b) {
    if (a.points.size() != b.points.size() || a.faces.size() != b.faces.size() || a.materials != b.materials)
        return false;
    for (std::size_t i = 0; i < a.points.size(); ++i)
        for (std::size_t k = 0; k < 3; ++k)
            if (!close(a.points[i][k], b.points[i][k], 6e-6)) return false;
    for (std::size_t i = 0; i < a.faces.size(); ++i) {
        const me::Face &fa = a.faces[i], &fb = b.faces[i];
        if (fa.v != fb.v || fa.material != fb.material || fa.double_sided != fb.double_sided) return false;
        for (std::size_t k = 0; k < fa.uv.size(); ++k)
            if (!close(fa.uv[k][0], fb.uv[k][0], 6e-6) || !close(fa.uv[k][1], fb.uv[k][1], 6e-6)) return false;
    }
    return true;
}

std::size_t triangles_drawn(const me::Mesh& m) {
    std::size_t n = 0;
    for (const me::Face& f : m.faces) n += (f.v.size() - 2) * (f.double_sided ? 2 : 1);
    return n;
}

}  // namespace

SH_TEST(mesh_edit_random_sequences_keep_the_mesh_sound) {
    for (std::uint64_t seed = 1; seed <= 60; ++seed) {
        Random r{seed * 7919};
        me::Mesh start;
        (void)me::material_index(start, {"convert/textures/BG/START.png", 1, true, false, -1});
        (void)me::add_box(start, {0, 0, 0}, 2, 2, 2, 0);
        me::History history(start);
        std::string done, wrong;
        int steps = 0;
        for (; steps < 60 && wrong.empty(); ++steps) {
            const int kind = r.below(kKinds);
            const char* name = step(r, history.edit(std::to_string(steps)), kind);
            done += std::string(done.empty() ? "" : ", ") + name;
            wrong = trouble(history.mesh());
        }
        if (!wrong.empty())
            std::fprintf(stderr, "seed %d: %s after: %s\n", static_cast<int>(seed), wrong.c_str(), done.c_str());
        SH_CHECK(wrong.empty());
        if (!wrong.empty()) continue;

        const me::Mesh last = history.mesh();
        const std::string text = me::write_source(last);
        const auto read = me::read_source(text);
        SH_CHECK(read);
        if (read) {
            SH_CHECK(same_but_rounded(last, read.value()));
            SH_CHECK(me::write_source(read.value()) == text);
        }
        const std::vector<std::uint8_t> glb = me::write_glb(last, "random");
        const auto models =
            sh::scene::read_glb_models(std::span<const std::uint8_t>(glb), "convert/models/m/random.glb");
        SH_CHECK(models);
        std::size_t triangles = 0;
        if (models)
            for (const auto& model : models.value()) triangles += model.mesh.indices.size() / 3;
        SH_CHECK(triangles == triangles_drawn(last));

        for (int i = 0; i < steps; ++i) SH_CHECK(!history.undo().empty());
        SH_CHECK(!history.can_undo() && history.mesh() == start && !history.dirty());
        for (int i = 0; i < steps; ++i) SH_CHECK(!history.redo().empty());
        SH_CHECK(!history.can_redo() && history.mesh() == last);
    }
}

namespace {
double area_of(const me::Mesh& m) {
    double sum = 0.0;
    for (std::size_t i = 0; i < m.faces.size(); ++i) sum += me::face_area(m, static_cast<int>(i));
    return sum;
}

// The area of the triangles that are drawn: more than the faces' own when triangles lie over each other.
double area_drawn(const me::Mesh& m) {
    double sum = 0.0;
    for (const me::Face& f : m.faces) {
        me::Mesh one;
        one.points = m.points;
        for (const std::array<int, 3>& t : me::triangulate(m, f)) {
            me::Face tri;
            tri.v = {f.v[static_cast<std::size_t>(t[0])], f.v[static_cast<std::size_t>(t[1])],
                     f.v[static_cast<std::size_t>(t[2])]};
            one.faces.push_back(std::move(tri));
        }
        sum += area_of(one);
    }
    return sum;
}
}  // namespace

// Cutting, splitting and joining flat faces again neither adds nor loses surface, and what is drawn is the faces.
SH_TEST(mesh_edit_random_cuts_keep_the_surface) {
    static constexpr int kCuts[] = {9, 10, 11, 15, 16, 17, 18, 25, 26, 27, 33, 100};
    for (std::uint64_t seed = 1; seed <= 60; ++seed) {
        Random r{seed * 104729};
        me::Mesh m;
        (void)me::add_box(m, {0, 0, 0}, 2, 2, 2);
        (void)me::add_stairs(m, {3, 0, 0}, 1, 0.3, 0.2, 3);
        const auto shape = me::add_polygon(m, {{0, 0, 5}, {4, 0, 5}, {4, 0, 9}, {3, 0, 9}, {3, 0, 6}, {0, 0, 6}});
        SH_CHECK(shape);
        const double area = area_of(m);
        std::string done;
        bool good = true;
        for (int i = 0; i < 25 && good; ++i) {
            const int kind = kCuts[r.below(static_cast<int>(std::size(kCuts)))];
            const char* name = kind == 100 ? "weld at 0" : "";
            if (kind == 100) {
                (void)me::weld(m, 0.0);
            } else {
                name = step(r, m, kind);
            }
            done += std::string(done.empty() ? "" : ", ") + name;
            good = trouble(m).empty() && std::abs(area_of(m) - area) < 1e-5 && std::abs(area_drawn(m) - area) < 1e-5;
        }
        if (!good)
            std::fprintf(stderr, "cuts, seed %d: area %f, now %f, drawn %f after: %s\n", static_cast<int>(seed), area,
                         area_of(m), area_drawn(m), done.c_str());
        SH_CHECK(good);
    }
}
