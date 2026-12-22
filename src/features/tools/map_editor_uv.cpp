// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The picture on the selected faces (docs/modding/map-editor.md, "Moving the picture by hand"): stretching, fitting,
// mirroring and repeating it, and the view of the Textures panel where the faces' outline is dragged on the picture.
// The math is engine/devtools/mesh_edit.h's.
//
// Places on the picture are kept here in texels as they are seen, 0 the picture's left or top edge. The coordinates
// of a material taken from the game's geometry are texel centres, half a texel further (Page::half).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include "features/tools/editor_style.h"
#include "features/tools/asset_views.h"
#include "features/tools/flow.h"
#include "features/tools/map_editor_internal.h"
#include "features/tools/tools_internal.h"
#include "render/scene/scene.h"

namespace sh::tools::mapedit {

namespace {

using mesh::Uv;

struct Page {
    int w = 256, h = 256;
    double half = 0.0;
    mesh::Material material;
    double size(std::size_t k) const { return k == 0 ? w : h; }
    Uv uv(const Uv& texels) const { return {(texels[0] + half) / w, (texels[1] + half) / h}; }
    Uv texels(const Uv& uv) const { return {uv[0] * w - half, uv[1] * h - half}; }
};

// The game's own pictures alone can be shown a part at a time, each triangle kept to its own texels
// (mesh::write_glb).
bool can_show_part(const mesh::Material& m) { return m.texture.starts_with("convert/"); }
bool shows_part(const mesh::Material& m) { return m.texel_center && can_show_part(m); }

Page page_of(const mesh::Mesh& m, int face) {
    Page page;
    picture_size_of(m, face, &page.w, &page.h);
    const int material = m.faces[static_cast<std::size_t>(face)].material;
    if (material >= 0 && material < static_cast<int>(m.materials.size()))
        page.material = m.materials[static_cast<std::size_t>(material)];
    page.half = shows_part(page.material) ? 0.5 : 0.0;
    return page;
}

bool same_picture(const mesh::Material& a, const mesh::Material& b) {
    return a.texture == b.texture && a.palette == b.palette;
}

// The face whose picture and orientation count: the one touched last.
int active_of(const std::vector<int>& faces) {
    const int touched = uv_shared().active;
    return std::find(faces.begin(), faces.end(), touched) != faces.end() ? touched : faces.front();
}

// The face's material as one that shows a part of the picture, or one that repeats the whole of it; the picture stays
// where it lies.
void set_repeating(mesh::Mesh& m, int face, bool repeating) {
    const Page page = page_of(m, face);
    if (page.material.texture.empty() || shows_part(page.material) != repeating) return;
    if (!repeating && !can_show_part(page.material)) return;
    mesh::Material other = page.material;
    other.texel_center = !repeating;
    const double by = repeating ? -0.5 : 0.5;
    mesh::Face& f = m.faces[static_cast<std::size_t>(face)];
    for (Uv& uv : f.uv) uv = {uv[0] + by / page.w, uv[1] + by / page.h};
    f.material = mesh::material_index(m, other);
}

std::string plural(std::size_t n, const char* word) { return std::to_string(n) + " " + word + (n == 1 ? "" : "s"); }

struct Work {
    MeshSession* session = nullptr;
    std::vector<int> faces;
    int active = -1;
    Page page;
    std::size_t other_pictures = 0;  // faces that show another picture than the active one
};

Result<Work> work_on(const std::string& key, std::vector<int> faces) {
    using R = Result<Work>;
    Work w;
    w.session = session_of(key.empty() ? state().edit_key : key);
    if (w.session == nullptr) return R::fail("no editable mesh is named or open");
    const mesh::Mesh& m = w.session->history.mesh();
    if (faces.empty()) faces.assign(state().faces.begin(), state().faces.end());
    std::erase_if(faces, [&m](int f) { return f < 0 || f >= static_cast<int>(m.faces.size()); });
    if (faces.empty()) return R::fail("select faces first (Faces, 7)");
    w.active = active_of(faces);
    w.page = page_of(m, w.active);
    for (const int f : faces)
        if (!same_picture(page_of(m, f).material, w.page.material)) ++w.other_pictures;
    w.faces = std::move(faces);
    return R::ok(std::move(w));
}

std::string note_of(const Work& w) {
    if (w.other_pictures == 0) return {};
    return "; " + plural(w.other_pictures, "face") + " with another picture: counted in the texels of " +
           w.page.material.texture;
}

// --- the chosen part ---

struct ChosenPart {
    bool on = false;
    mesh::Material of;
    UvRect rect;
};
ChosenPart s_part;

// The brush's part in texels as they are seen: a part the eyedropper took is made of texel centres.
UvRect brush_part() {
    const Brush& b = state().brush;
    UvRect r{{b.lo[0] * b.width, b.lo[1] * b.height}, {b.hi[0] * b.width, b.hi[1] * b.height}};
    const double part = r.lo[0] - std::floor(r.lo[0]);
    if (shows_part(b.material) && std::abs(part - 0.5) < 0.02)
        for (std::size_t k = 0; k < 2; ++k) r.lo[k] -= 0.5, r.hi[k] -= 0.5;
    return r;
}

const UvRect* chosen_part(const Page& page) {
    return s_part.on && same_picture(s_part.of, page.material) ? &s_part.rect : nullptr;
}

UvRect box_texels(const mesh::Mesh& m, const std::vector<int>& faces, const Page& page) {
    Uv lo, hi;
    mesh::uv_box(m, faces, &lo, &hi);
    return {page.texels(lo), page.texels(hi)};
}

// What "fit" and "align" go to: the part named, the one chosen on the view, else the brush's.
Result<UvRect> target_part(const Page& page, const std::optional<UvRect>& named) {
    using R = Result<UvRect>;
    const Brush& b = state().brush;
    UvRect r;
    if (named) {
        r = *named;
    } else if (const UvRect* chosen = chosen_part(page)) {
        r = *chosen;
    } else if (b.taken && same_picture(b.material, page.material)) {
        r = brush_part();
    } else {
        return R::fail("choose the part of the picture first: \"choose the part\" over the view, then drag on it");
    }
    if (r.hi[0] - r.lo[0] < 1e-3 || r.hi[1] - r.lo[1] < 1e-3) return R::fail("the part of the picture has no size");
    return R::ok(r);
}

// To a hundredth: the files keep the coordinates to five places, which leaves a texel a tail of digits.
double shown(double texels) { return std::round(texels * 100.0) / 100.0 + 0.0; }

std::string rect_words(const UvRect& r) {
    char text[160];
    std::snprintf(text, sizeof(text), "%.7g,%.7g to %.7g,%.7g (%.7g x %.7g texels)", shown(r.lo[0]), shown(r.lo[1]),
                  shown(r.hi[0]), shown(r.hi[1]), shown(r.hi[0] - r.lo[0]), shown(r.hi[1] - r.lo[1]));
    return text;
}

// --- repeating ---

struct RepeatPlan {
    mesh::Mesh result;
    mesh::UvRepeated made;
    std::size_t faces_before = 0;
    bool whole = false;     // the whole picture, repeated by its material without cuts
    bool replaces = false;  // the last repeat of these faces is taken back first
    bool other_pictures = false;
    UvRect part;
};

// The last repeat, while its faces are still selected and the mesh is as it left it: another count is laid in its
// place and not on top of its cuts.
struct LastRepeat {
    std::string file;
    std::uint32_t revision = 0;
    mesh::Mesh before;
    std::vector<int> faces;
    int active = -1;
    std::set<int> made;
};
LastRepeat s_last;

bool last_repeat_holds(const MeshSession& session) {
    return !s_last.made.empty() && session.file == s_last.file && session.history.revision() == s_last.revision &&
           state().faces == s_last.made && session.history.can_undo();
}

Result<RepeatPlan> plan_repeat(const Work& w, bool selection, const UvRepeatAsk& ask) {
    using R = Result<RepeatPlan>;
    RepeatPlan plan;
    plan.replaces = selection && last_repeat_holds(*w.session);
    plan.result = plan.replaces ? s_last.before : w.session->history.mesh();
    mesh::Mesh& m = plan.result;
    const std::vector<int> faces = plan.replaces ? s_last.faces : w.faces;
    const int active = plan.replaces ? s_last.active : w.active;
    const Page page = page_of(m, active);
    if (page.material.texture.empty()) return R::fail("the faces have no picture: lay one on them first");
    plan.faces_before = faces.size();
    if (ask.part) {
        plan.part = *ask.part;
    } else if (const UvRect* chosen = chosen_part(page)) {
        plan.part = *chosen;
    } else {
        plan.part = box_texels(m, faces, page);
    }
    const UvRect& p = plan.part;
    if (p.hi[0] - p.lo[0] < 0.01 || p.hi[1] - p.lo[1] < 0.01)
        return R::fail("the faces have no area on the picture: choose the part to repeat");
    const bool covers = std::abs(p.lo[0]) < 0.01 && std::abs(p.lo[1]) < 0.01 && std::abs(p.hi[0] - page.w) < 0.01 &&
                        std::abs(p.hi[1] - page.h) < 0.01;
    plan.whole = covers && !ask.mirror_u && !ask.mirror_v;
    mesh::Material material = page.material;
    material.texel_center = !plan.whole && can_show_part(material);
    const int index = mesh::material_index(m, material);
    for (const int f : faces) {
        plan.other_pictures = plan.other_pictures || !same_picture(page_of(m, f).material, material);
        m.faces[static_cast<std::size_t>(f)].material = index;
    }
    const double half = material.texel_center ? 0.5 : 0.0;
    mesh::UvRepeat how;
    for (std::size_t k = 0; k < 2; ++k) {
        how.lo[k] = (p.lo[k] + half) / page.size(k);
        how.hi[k] = (p.hi[k] + half) / page.size(k);
    }
    how.count = ask.count;
    how.density = ask.density;
    how.mirror_u = ask.mirror_u;
    how.mirror_v = ask.mirror_v;
    how.cut = !plan.whole;
    Result<mesh::UvRepeated> made = mesh::uv_repeat(m, faces, active, how, page.w, page.h);
    if (!made) return R::fail(made.error());
    plan.made = std::move(made.value());
    return R::ok(std::move(plan));
}

}  // namespace

UvShared& uv_shared() {
    static UvShared shared;
    return shared;
}

std::size_t uv_settle(mesh::Mesh& m, const std::vector<int>& faces) {
    std::size_t changed = 0;
    for (const int f : faces) {
        const Page page = page_of(m, f);
        if (page.half == 0.0) continue;
        const UvRect box = box_texels(m, {f}, page);
        if (box.lo[0] > -1.0 && box.lo[1] > -1.0 && box.hi[0] < page.w + 1.0 && box.hi[1] < page.h + 1.0) continue;
        set_repeating(m, f, true);
        ++changed;
    }
    return changed;
}

void uv_brush_part(mesh::Uv* lo, mesh::Uv* hi) {
    const Brush& b = state().brush;
    const UvRect part = brush_part();
    const double half = shows_part(b.material) ? 0.5 : 0.0;
    *lo = {(part.lo[0] + half) / b.width, (part.lo[1] + half) / b.height};
    *hi = {(part.hi[0] + half) / b.width, (part.hi[1] + half) / b.height};
}

Result<std::string> uv_choose_part(const std::string& key, std::vector<int> faces, const std::optional<UvRect>& part) {
    using R = Result<std::string>;
    if (!part) {
        s_part.on = false;
        return R::ok("no part is chosen");
    }
    const Result<Work> work = work_on(key, std::move(faces));
    if (!work) return R::fail(work.error());
    if (part->hi[0] - part->lo[0] < 1e-3 || part->hi[1] - part->lo[1] < 1e-3)
        return R::fail("the part of the picture has no size");
    s_part = {true, work.value().page.material, *part};
    return R::ok("the part: " + rect_words(*part));
}

Result<std::string> uv_stretch_by(const std::string& key, std::vector<int> faces, const Uv& times,
                                  const std::optional<Uv>& about) {
    using R = Result<std::string>;
    const Result<Work> work = work_on(key, std::move(faces));
    if (!work) return R::fail(work.error());
    const Work& w = work.value();
    if (!(times[0] >= 1e-3) || !(times[1] >= 1e-3) || times[0] > 1e3 || times[1] > 1e3)
        return R::fail("the stretch is a number from 0.001 to 1000 (mirror has its own buttons)");
    if (times[0] == 1.0 && times[1] == 1.0) return R::ok("the picture stays as it is");
    mesh::Mesh& m = w.session->history.edit("stretch the picture");
    const UvRect box = box_texels(m, w.faces, w.page);
    const Uv at = about.value_or(Uv{(box.lo[0] + box.hi[0]) * 0.5, (box.lo[1] + box.hi[1]) * 0.5});
    mesh::uv_stretch(m, w.faces, {1.0 / times[0], 1.0 / times[1]}, w.page.uv(at));
    const std::size_t repeats = uv_settle(m, w.faces);
    char text[160];
    std::snprintf(text, sizeof(text), "picture stretched %.4g times along u, %.4g along v on ", times[0], times[1]);
    return R::ok(text + plural(w.faces.size(), "face") + note_of(w) +
                 (repeats != 0 ? "; past its edge the picture repeats" : ""));
}

Result<std::string> uv_set_box(const std::string& key, std::vector<int> faces, const UvRect& to) {
    using R = Result<std::string>;
    const Result<Work> work = work_on(key, std::move(faces));
    if (!work) return R::fail(work.error());
    const Work& w = work.value();
    if (!(to.hi[0] - to.lo[0] >= 0.01) || !(to.hi[1] - to.lo[1] >= 0.01))
        return R::fail("the width and the height are above zero, in texels");
    for (const double edge : {to.lo[0], to.lo[1], to.hi[0], to.hi[1]})
        if (!(std::abs(edge) <= kMostTexels)) return R::fail("the picture is within a million texels");
    mesh::Mesh& m = w.session->history.edit("place the picture");
    Uv lo, hi;
    mesh::uv_box(m, w.faces, &lo, &hi);
    mesh::uv_box_to(m, w.faces, lo, hi, w.page.uv(to.lo), w.page.uv(to.hi));
    const std::size_t repeats = uv_settle(m, w.faces);
    return R::ok(plural(w.faces.size(), "face") + " on " + rect_words(to) + note_of(w) +
                 (repeats != 0 ? "; past its edge the picture repeats" : ""));
}

Result<std::string> uv_move_points(const std::string& key, const std::vector<std::pair<int, int>>& corners,
                                   const Uv& texels, int gesture) {
    using R = Result<std::string>;
    std::vector<int> faces;
    for (const auto& [face, corner] : corners) faces.push_back(face);
    if (faces.empty()) return R::fail("no points of the outline are selected");
    if (!(std::abs(texels[0]) <= kMostTexels && std::abs(texels[1]) <= kMostTexels))
        return R::fail("the points are moved by a million texels at most");
    std::sort(faces.begin(), faces.end());
    faces.erase(std::unique(faces.begin(), faces.end()), faces.end());
    const Result<Work> work = work_on(key, faces);
    if (!work) return R::fail(work.error());
    const Work& w = work.value();
    const mesh::Mesh& now = w.session->history.mesh();
    for (const auto& [face, corner] : corners)
        if (face < 0 || face >= static_cast<int>(now.faces.size()) || corner < 0 ||
            corner >= static_cast<int>(now.faces[static_cast<std::size_t>(face)].uv.size()))
            return R::fail("no corner " + std::to_string(corner) + " of face " + std::to_string(face));
    mesh::Mesh& m = w.session->history.edit("move points of the picture", gesture);
    for (const auto& [face, corner] : corners) {
        Uv& uv = m.faces[static_cast<std::size_t>(face)].uv[static_cast<std::size_t>(corner)];
        uv = {uv[0] + texels[0] / w.page.w, uv[1] + texels[1] / w.page.h};
    }
    (void)uv_settle(m, w.faces);
    char text[120];
    std::snprintf(text, sizeof(text), "moved %.2f, %.2f texels: ", texels[0], texels[1]);
    return R::ok(text + plural(corners.size(), "corner") + " of the outline");
}

Result<std::string> uv_piece(const std::string& key, std::vector<int> faces, const std::string& what,
                             const std::optional<UvRect>& part) {
    using R = Result<std::string>;
    const Result<Work> work = work_on(key, std::move(faces));
    if (!work) return R::fail(work.error());
    const Work& w = work.value();
    const Brush& brush = state().brush;
    static const std::map<std::string, const char*> kSaid = {
        {"uv_wider", "the picture is twice as wide"},
        {"uv_narrower", "the picture is half as wide"},
        {"uv_taller", "the picture is twice as tall"},
        {"uv_lower", "the picture is half as tall"},
        {"uv_square", "the stretching is taken out"},
        {"uv_density", "the picture has the brush's texels a metre"},
        {"uv_turn", "the picture is turned to the right"},
        {"uv_turn_back", "the picture is turned to the left"},
        {"uv_mirror_u", "the picture is mirrored left-right"},
        {"uv_mirror_v", "the picture is mirrored up-down"},
        {"uv_fit_piece", "the part fills the faces"},
        {"uv_fit_u", "the part fills the faces along u"},
        {"uv_fit_v", "the part fills the faces along v"},
        {"uv_align_left", "at the left side of the part"},
        {"uv_align_right", "at the right side of the part"},
        {"uv_align_top", "at the top of the part"},
        {"uv_align_bottom", "at the bottom of the part"},
        {"uv_align_middle", "in the middle of the part"},
    };
    const auto said = kSaid.find(what);
    if (said == kSaid.end()) return R::fail("no picture action '" + what + "'");
    const bool fit = what == "uv_fit_piece" || what == "uv_fit_u" || what == "uv_fit_v";
    UvRect to;
    if (fit || what.starts_with("uv_align_")) {
        const Result<UvRect> target = target_part(w.page, part);
        if (!target) return R::fail(target.error());
        to = target.value();
    }
    if (fit && w.page.material.texture.empty()) return R::fail("the faces have no picture: lay one on them first");
    if (what == "uv_density" && !brush.taken && brush.density <= 0.0) return R::fail("take a picture first (I)");
    mesh::Mesh& m = w.session->history.edit(fit ? "fit the picture" : said->second);
    Page page = w.page;
    if (fit) {
        // The part is the active face's picture's, so all the faces show that; an atlas part is kept to its texels.
        for (const int f : w.faces) {
            mesh::Face& face = m.faces[static_cast<std::size_t>(f)];
            if (!same_picture(page_of(m, f).material, page.material))
                face.material = m.faces[static_cast<std::size_t>(w.active)].material;
        }
        const UvRect box = box_texels(m, w.faces, page);
        const bool inside = (what != "uv_fit_u" || (box.lo[1] > -1.0 && box.hi[1] < page.h + 1.0)) &&
                            (what != "uv_fit_v" || (box.lo[0] > -1.0 && box.hi[0] < page.w + 1.0));
        if (inside)
            for (const int f : w.faces) set_repeating(m, f, false);
        page = page_of(m, w.active);
    }
    const Uv lo = page.uv(to.lo), hi = page.uv(to.hi);
    const std::vector<std::vector<int>> pieces = mesh::uv_pieces(m, w.faces);
    std::size_t flat = 0;
    for (const std::vector<int>& piece : pieces) {
        if (fit) (void)mesh::uv_join(m, piece, w.active, page.w, page.h);
        Uv a, b;
        mesh::uv_box(m, piece, &a, &b);
        const Uv middle{(a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5};
        // On the faces a larger picture is a smaller step of its coordinates.
        if (what == "uv_wider") {
            mesh::uv_stretch(m, piece, {0.5, 1.0}, middle);
        } else if (what == "uv_narrower") {
            mesh::uv_stretch(m, piece, {2.0, 1.0}, middle);
        } else if (what == "uv_taller") {
            mesh::uv_stretch(m, piece, {1.0, 0.5}, middle);
        } else if (what == "uv_lower") {
            mesh::uv_stretch(m, piece, {1.0, 2.0}, middle);
        } else if (what == "uv_square" || what == "uv_density") {
            flat += mesh::uv_square(m, piece, page.w, page.h, what == "uv_density" ? brush.density : 0.0) ? 0 : 1;
        } else if (what == "uv_turn" || what == "uv_turn_back") {
            // The outline turned one way on the picture is the picture turned the other way on the faces.
            mesh::uv_affine(m, piece, {0, 0}, what == "uv_turn" ? -90.0 : 90.0, 1.0, middle, page.w, page.h);
        } else if (what == "uv_mirror_u" || what == "uv_mirror_v") {
            mesh::uv_mirror(m, piece, what == "uv_mirror_u", what == "uv_mirror_v");
        } else if (fit) {
            const bool u = what != "uv_fit_v", v = what != "uv_fit_u";
            mesh::uv_box_to(m, piece, a, b, {u ? lo[0] : a[0], v ? lo[1] : a[1]}, {u ? hi[0] : b[0], v ? hi[1] : b[1]});
        } else {
            Uv by{0, 0};
            if (what == "uv_align_left") by[0] = lo[0] - a[0];
            if (what == "uv_align_right") by[0] = hi[0] - b[0];
            if (what == "uv_align_top") by[1] = lo[1] - a[1];
            if (what == "uv_align_bottom") by[1] = hi[1] - b[1];
            if (what == "uv_align_middle") by = {(lo[0] + hi[0]) * 0.5 - middle[0], (lo[1] + hi[1]) * 0.5 - middle[1]};
            mesh::uv_box_to(m, piece, a, b, {a[0] + by[0], a[1] + by[1]}, {b[0] + by[0], b[1] + by[1]});
        }
    }
    if (flat == pieces.size()) {
        w.session->history.cancel();
        return R::fail("the faces have no area on the picture: \"lay flat\" or \"fit\" gives them one");
    }
    const std::size_t repeats = uv_settle(m, w.faces);
    std::string text = std::string(said->second) + ": " + plural(w.faces.size(), "face");
    if (pieces.size() > 1) text += " in " + plural(pieces.size(), "piece") + ", each by itself";
    if (fit && w.other_pictures != 0) {
        text += "; " + plural(w.other_pictures, "face") + " took the picture " + w.page.material.texture;
    } else {
        text += note_of(w);
    }
    if (repeats != 0) text += "; past its edge the picture repeats";
    return R::ok(std::move(text));
}

Result<std::string> uv_repeat_faces(const std::string& key, std::vector<int> faces, const UvRepeatAsk& ask,
                                    bool preview, std::vector<int>* made) {
    using R = Result<std::string>;
    const std::string where = key.empty() ? state().edit_key : key;
    const bool selection = faces.empty() && where == state().edit_key;
    const Result<Work> work = work_on(where, std::move(faces));
    if (!work) return R::fail(work.error());
    const Work& w = work.value();
    Result<RepeatPlan> planned = plan_repeat(w, selection, ask);
    if (!planned) return R::fail(planned.error());
    RepeatPlan& plan = planned.value();
    const std::size_t count = plan.made.faces.size();
    std::string text = plan.whole ? "the whole picture repeats by itself: " + plural(count, "face") + ", no cuts"
                                  : plural(plan.faces_before, "face") + (preview ? " will be " : " became ") +
                                        plural(count, "face") + ", cut where the part begins anew";
    if (plan.made.neighbours != 0)
        text += "; " + plural(static_cast<std::size_t>(plan.made.neighbours), "neighbour") +
                (preview ? " will get" : " got") + " the points on the shared edges";
    if (plan.other_pictures) text += "; all of them show " + w.page.material.texture;
    if (plan.replaces) text += preview ? "; in place of the last repeat" : ", in place of the last repeat";
    if (preview) return R::ok(std::move(text));
    State& s = state();
    LastRepeat last;
    last.file = w.session->file;
    last.faces = plan.replaces ? s_last.faces : w.faces;
    last.active = plan.replaces ? s_last.active : w.active;
    mesh::History& history = w.session->history;
    if (plan.replaces) (void)history.undo();
    last.before = history.mesh();
    history.edit("repeat the picture") = std::move(plan.result);
    last.revision = history.revision();
    last.made = {plan.made.faces.begin(), plan.made.faces.end()};
    if (where == s.edit_key) {
        s.points.clear();
        s.edges.clear();
        s.faces = last.made;
        s.element = Element::Face;
    }
    s_last = std::move(last);
    uv_shared().active = plan.made.faces.front();
    // The next count is of the same part, not of the piece of it a face shows now.
    s_part = {true, w.page.material, plan.part};
    if (made != nullptr) *made = plan.made.faces;
    return R::ok(std::move(text));
}

void uv_repeat_undone(MeshSession& session, bool before) {
    static bool stood = false;
    const bool stands =
        !s_last.made.empty() && session.file == s_last.file && session.history.revision() == s_last.revision;
    if (before) {
        stood = stands;
    } else if (stood != stands && state().element == Element::Face) {
        // The repeat numbers the faces anew: the selection is the same faces of the wall, not the same numbers.
        state().faces = stands ? s_last.made : std::set<int>(s_last.faces.begin(), s_last.faces.end());
        uv_shared().active = stands ? *s_last.made.begin() : s_last.active;
    }
}

// --- the view ---

namespace {

enum class ViewMode : int { Piece, Points, Part };

struct View {
    ViewMode mode = ViewMode::Piece;
    double zoom = 0.0;    // screen pixels a texel, 0: to be fitted
    Uv centre{0, 0};      // the texel in the middle of the view
    float height = 0.0f;  // set by hand, at ui scale 1; 0: by the panel's width
    mesh::Material shown;
    int fit = 1;  // to be done at the next draw: 1 the picture, 2 the selection
    ImVec2 at{}, size{};
};
View s_view;
std::set<std::pair<int, int>> s_points;  // chosen corners of the outline: face, corner

struct ViewDrag {
    enum Kind { None, Move, Turn, Size, Handle, Points, Rectangle, Part, Pan } kind = None;
    int gesture = 0;
    int hx = 0, hy = 0;  // of a handle: -1 the low side, 1 the high side, 0 not that axis
    ImVec2 mouse{};
    Uv texel{};  // under the pointer when it began
    UvRect box;
    Page page;
    bool moved = false, add = false;
    std::string key;
    std::map<int, mesh::Face> before;
};
ViewDrag s_drag;

UvRepeatAsk s_repeat;
double s_repeat_density = 64.0;
bool s_repeat_link = false, s_stretch_link = false;
Uv s_stretch{1.0, 1.0};
double s_move[3] = {0.0, 0.0, 0.0};  // texels along u and v, degrees
double s_box[4] = {0, 0, 0, 0};
bool s_box_typed = false;

ImVec2 to_screen(const Uv& t) {
    return ImVec2(s_view.at.x + s_view.size.x * 0.5f + static_cast<float>((t[0] - s_view.centre[0]) * s_view.zoom),
                  s_view.at.y + s_view.size.y * 0.5f + static_cast<float>((t[1] - s_view.centre[1]) * s_view.zoom));
}
Uv from_screen(const ImVec2& p) {
    return {s_view.centre[0] + (p.x - s_view.at.x - s_view.size.x * 0.5f) / s_view.zoom,
            s_view.centre[1] + (p.y - s_view.at.y - s_view.size.y * 0.5f) / s_view.zoom};
}

void view_rect(const UvRect& r, float room) {
    const double w = std::max(1.0, r.hi[0] - r.lo[0]), h = std::max(1.0, r.hi[1] - r.lo[1]);
    s_view.zoom = std::clamp(std::min(s_view.size.x * room / w, s_view.size.y * room / h), 0.02, 128.0);
    s_view.centre = {(r.lo[0] + r.hi[0]) * 0.5, (r.lo[1] + r.hi[1]) * 0.5};
}

// The rectangle the eight handles stand on: round the box, and never so small that they lie on each other.
struct HandleFrame {
    ImVec2 lo, hi;
    ImVec2 place(int hx, int hy) const {
        return ImVec2(hx < 0   ? lo.x
                      : hx > 0 ? hi.x
                               : (lo.x + hi.x) * 0.5f,
                      hy < 0   ? lo.y
                      : hy > 0 ? hi.y
                               : (lo.y + hi.y) * 0.5f);
    }
};
HandleFrame frame_round(const UvRect& box) {
    const float least = 24.0f * ui_scale(), gap = 7.0f * ui_scale();
    const ImVec2 a = to_screen(box.lo), b = to_screen(box.hi);
    const float x = (a.x + b.x) * 0.5f, y = (a.y + b.y) * 0.5f;
    const float w = std::max((b.x - a.x) * 0.5f, least) + gap, h = std::max((b.y - a.y) * 0.5f, least) + gap;
    return {ImVec2(x - w, y - h), ImVec2(x + w, y + h)};
}

bool handle_under(const HandleFrame& frame, const ImVec2& mouse, int* hx, int* hy) {
    float best = 9.0f * ui_scale();
    bool found = false;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) continue;
            const ImVec2 at = frame.place(x, y);
            const float far = std::max(std::abs(at.x - mouse.x), std::abs(at.y - mouse.y));
            if (far >= best) continue;
            best = far, *hx = x, *hy = y, found = true;
        }
    return found;
}

// A corner and those of the other faces that lie in it, on the mesh and on the picture.
std::vector<std::pair<int, int>> corners_with(const mesh::Mesh& m, const std::vector<int>& faces, int face,
                                              int corner) {
    const mesh::Face& of = m.faces[static_cast<std::size_t>(face)];
    const Uv uv = of.uv[static_cast<std::size_t>(corner)];
    const mesh::Vec3 at = m.points[static_cast<std::size_t>(of.v[static_cast<std::size_t>(corner)])];
    std::vector<std::pair<int, int>> out;
    for (const int f : faces) {
        const mesh::Face& other = m.faces[static_cast<std::size_t>(f)];
        for (std::size_t i = 0; i < other.uv.size(); ++i) {
            const mesh::Vec3& p = m.points[static_cast<std::size_t>(other.v[i])];
            if (std::abs(other.uv[i][0] - uv[0]) < 1e-4 && std::abs(other.uv[i][1] - uv[1]) < 1e-4 &&
                std::abs(p[0] - at[0]) + std::abs(p[1] - at[1]) + std::abs(p[2] - at[2]) < 1e-5)
                out.emplace_back(f, static_cast<int>(i));
        }
    }
    return out;
}

// The new place of a dragged side or corner: the side across stays (`middle`: the middle does), whole steps, never
// without a size; past the side across the picture is mirrored.
UvRect dragged_box(const UvRect& box, int hx, int hy, Uv by, bool proportions, bool middle, double step) {
    UvRect out = box;
    const std::array<int, 2> side{hx, hy};
    std::array<double, 2> times{1.0, 1.0};
    for (std::size_t k = 0; k < 2; ++k) {
        const double size = box.hi[k] - box.lo[k];
        if (side[k] == 0 || size < 1e-6) continue;
        double at = (side[k] > 0 ? box.hi[k] : box.lo[k]) + by[k];
        if (step > 0.0) at = std::round(at / step) * step;
        const double anchor = middle ? (box.lo[k] + box.hi[k]) * 0.5 : side[k] > 0 ? box.lo[k] : box.hi[k];
        double now = (at - anchor) * side[k] * (middle ? 2.0 : 1.0);
        const double least = std::min(1.0, size);
        if (std::abs(now) < least) now = now < 0.0 ? -least : least;
        times[k] = now / size;
    }
    if (proportions && hx != 0 && hy != 0) {
        const double k = std::max(std::abs(times[0]), std::abs(times[1]));
        times = {times[0] < 0.0 ? -k : k, times[1] < 0.0 ? -k : k};
    }
    for (std::size_t k = 0; k < 2; ++k) {
        const double anchor = middle || side[k] == 0 ? (box.lo[k] + box.hi[k]) * 0.5
                              : side[k] > 0          ? box.lo[k]
                                                     : box.hi[k];
        out.lo[k] = anchor + (box.lo[k] - anchor) * times[k];
        out.hi[k] = anchor + (box.hi[k] - anchor) * times[k];
    }
    return out;
}

void begin_drag(ViewDrag::Kind kind, const mesh::Mesh& m, const std::vector<int>& faces, const Page& page) {
    s_drag = ViewDrag{};
    s_drag.kind = kind;
    s_drag.gesture = next_mesh_gesture();
    s_drag.mouse = ImGui::GetIO().MousePos;
    s_drag.texel = from_screen(s_drag.mouse);
    s_drag.box = box_texels(m, faces, page);
    s_drag.page = page;
    s_drag.key = state().edit_key;
    for (const int f : faces) s_drag.before[f] = m.faces[static_cast<std::size_t>(f)];
}

// One step of a drag that changes the coordinates: the faces are put back as it found them and changed by the whole
// of it, so a drag is one step of the undo list however long it lasts.
void drag_apply(MeshSession& session) {
    State& s = state();
    const ImGuiIO& io = ImGui::GetIO();
    const Page& page = s_drag.page;
    if (!s_drag.moved && std::hypot(io.MousePos.x - s_drag.mouse.x, io.MousePos.y - s_drag.mouse.y) < 2.0f) return;
    s_drag.moved = true;
    const Uv now = from_screen(io.MousePos);
    Uv by{now[0] - s_drag.texel[0], now[1] - s_drag.texel[1]};
    const double step = uv_snaps() ? std::max(1, uv_shared().step) : 0.0;
    const double dx = static_cast<double>(io.MousePos.x - s_drag.mouse.x) / ui_scale();
    static const std::map<ViewDrag::Kind, const char*> kLabels = {{ViewDrag::Move, "slide the picture"},
                                                                  {ViewDrag::Turn, "turn the picture"},
                                                                  {ViewDrag::Size, "size the picture"},
                                                                  {ViewDrag::Handle, "stretch the picture"},
                                                                  {ViewDrag::Points, "move points of the picture"}};
    mesh::Mesh& m = session.history.edit(kLabels.at(s_drag.kind), s_drag.gesture);
    std::vector<int> faces;
    for (const auto& [f, face] : s_drag.before) {
        if (f >= static_cast<int>(m.faces.size())) continue;
        m.faces[static_cast<std::size_t>(f)] = face;
        faces.push_back(f);
    }
    if (step > 0.0) by = {std::round(by[0] / step) * step, std::round(by[1] / step) * step};
    char said[200];
    switch (s_drag.kind) {
        case ViewDrag::Turn: {
            const double degrees = step > 0.0 ? me::snapped(dx * 0.5, s.angle_step) : dx * 0.5;
            mesh::uv_affine(m, faces, {0, 0}, degrees, 1.0, page.uv(s_drag.texel), page.w, page.h);
            std::snprintf(said, sizeof(said), "outline turned %.1f degrees", degrees);
            break;
        }
        case ViewDrag::Size: {
            double scale = std::exp(dx / 200.0);
            if (step > 0.0) scale = std::max(0.05, me::snapped(scale, 0.05));
            mesh::uv_affine(m, faces, {0, 0}, 0.0, 1.0 / scale, page.uv(s_drag.texel), page.w, page.h);
            std::snprintf(said, sizeof(said), "picture sized %.2f times", scale);
            break;
        }
        case ViewDrag::Handle: {
            const Uv raw{now[0] - s_drag.texel[0], now[1] - s_drag.texel[1]};
            const UvRect to = dragged_box(s_drag.box, s_drag.hx, s_drag.hy, raw, io.KeyShift, io.KeyCtrl, step);
            mesh::uv_box_to(m, faces, page.uv(s_drag.box.lo), page.uv(s_drag.box.hi), page.uv(to.lo), page.uv(to.hi));
            const bool turned_u = to.hi[0] < to.lo[0], turned_v = to.hi[1] < to.lo[1];
            std::snprintf(said, sizeof(said), "outline %.7g x %.7g texels%s", shown(std::abs(to.hi[0] - to.lo[0])),
                          shown(std::abs(to.hi[1] - to.lo[1])),
                          turned_u && turned_v ? ", mirrored both ways"
                          : turned_u           ? ", mirrored left-right"
                          : turned_v           ? ", mirrored up-down"
                                               : "");
            break;
        }
        case ViewDrag::Points:
            for (const auto& [f, corner] : s_points) {
                if (s_drag.before.count(f) == 0 || f >= static_cast<int>(m.faces.size())) continue;
                Uv& uv = m.faces[static_cast<std::size_t>(f)].uv[static_cast<std::size_t>(corner)];
                uv = {uv[0] + by[0] / page.w, uv[1] + by[1] / page.h};
            }
            std::snprintf(said, sizeof(said), "points moved %.2f, %.2f texels", by[0], by[1]);
            break;
        default:
            mesh::uv_affine(m, faces, {by[0] / page.w, by[1] / page.h}, 0.0, 1.0, {0, 0}, page.w, page.h);
            std::snprintf(said, sizeof(said), "outline moved %.2f, %.2f texels", by[0], by[1]);
            break;
    }
    s.status = said;
    if (uv_settle(m, faces) != 0) s.status += "; past its edge the picture repeats";
}

UvRect part_dragged(const Page& page) {
    const double step = uv_snaps() ? std::max(1, uv_shared().step) : 1.0;
    const Uv a = s_drag.texel, b = from_screen(ImGui::GetIO().MousePos);
    UvRect r;
    for (std::size_t k = 0; k < 2; ++k) {
        // Every cell the drag touches: a drag inside the outline of a small part takes all of it.
        r.lo[k] = std::clamp(std::floor(std::min(a[k], b[k]) / step + 0.25) * step, 0.0, page.size(k));
        r.hi[k] = std::clamp(std::ceil(std::max(a[k], b[k]) / step - 0.25) * step, 0.0, page.size(k));
    }
    return r;
}

void view_input(MeshSession& session, const std::vector<int>& faces, const Page& page, bool hovered,
                const HandleFrame& frame) {
    State& s = state();
    const ImGuiIO& io = ImGui::GetIO();
    const mesh::Mesh& now = session.history.mesh();
    if (hovered && io.MouseWheel != 0.0f && s_drag.kind == ViewDrag::None) {
        // The texel under the pointer stays under it.
        const Uv under = from_screen(io.MousePos);
        const double least = 24.0 * ui_scale() / std::max(page.w, page.h);
        s_view.zoom = std::clamp(s_view.zoom * std::pow(1.2, static_cast<double>(io.MouseWheel)), least, 128.0);
        const Uv after = from_screen(io.MousePos);
        for (std::size_t k = 0; k < 2; ++k) s_view.centre[k] += under[k] - after[k];
    }
    int hx = 0, hy = 0;
    const bool on_handle = s_view.mode == ViewMode::Piece && hovered && handle_under(frame, io.MousePos, &hx, &hy);
    if (hovered && s_drag.kind == ViewDrag::None) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
            begin_drag(ViewDrag::Pan, now, {}, page);
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (s_view.mode == ViewMode::Part) {
                begin_drag(ViewDrag::Part, now, {}, page);
            } else if (s_view.mode == ViewMode::Points) {
                float best = 9.0f * ui_scale();
                std::vector<std::pair<int, int>> found;
                for (const int f : faces)
                    for (std::size_t i = 0; i < now.faces[static_cast<std::size_t>(f)].uv.size(); ++i) {
                        const ImVec2 at = to_screen(page.texels(now.faces[static_cast<std::size_t>(f)].uv[i]));
                        const float far = std::hypot(at.x - io.MousePos.x, at.y - io.MousePos.y);
                        // Of points on one spot a chosen one is taken, so a second drag goes on with the first's.
                        const bool chosen = s_points.count({f, static_cast<int>(i)}) != 0;
                        if (far > best || (far > best - 0.01f && !found.empty() && !chosen)) continue;
                        best = far;
                        found = {{f, static_cast<int>(i)}};
                    }
                if (found.empty()) {
                    begin_drag(ViewDrag::Rectangle, now, {}, page);
                    s_drag.add = io.KeyShift;
                } else {
                    const auto group = corners_with(now, faces, found[0].first, found[0].second);
                    const bool chosen = s_points.count(found[0]) != 0;
                    if (!io.KeyShift && !chosen) s_points.clear();
                    for (const auto& corner : group) {
                        if (io.KeyShift && chosen) {
                            s_points.erase(corner);
                        } else {
                            s_points.insert(corner);
                        }
                    }
                    if (!s_points.empty()) begin_drag(ViewDrag::Points, now, faces, page);
                }
            } else if (on_handle) {
                begin_drag(ViewDrag::Handle, now, faces, page);
                s_drag.hx = hx, s_drag.hy = hy;
            } else {
                begin_drag(io.KeyShift  ? ViewDrag::Turn
                           : io.KeyCtrl ? ViewDrag::Size
                                        : ViewDrag::Move,
                           now, faces, page);
            }
        }
    }
    const bool dragging = s_drag.kind != ViewDrag::None;
    if (dragging && s_drag.key != s.edit_key) s_drag = ViewDrag{};
    if (s_drag.kind == ViewDrag::Pan) {
        const Uv under = from_screen(io.MousePos);
        for (std::size_t k = 0; k < 2; ++k) s_view.centre[k] += s_drag.texel[k] - under[k];
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle)) s_drag = ViewDrag{};
    } else if (s_drag.kind != ViewDrag::None && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (s_drag.kind == ViewDrag::Part) {
            const UvRect r = part_dragged(page);
            const Result<std::string> done = uv_choose_part(s.edit_key, faces, r);
            s.status = done ? done.value() : "drag over the part of the picture to choose it";
            if (done) s_view.mode = ViewMode::Piece;
        } else if (s_drag.kind == ViewDrag::Rectangle) {
            const Uv a = s_drag.texel, b = from_screen(io.MousePos);
            if (!s_drag.add) s_points.clear();
            for (const int f : faces)
                for (std::size_t i = 0; i < now.faces[static_cast<std::size_t>(f)].uv.size(); ++i) {
                    const Uv t = page.texels(now.faces[static_cast<std::size_t>(f)].uv[i]);
                    if (t[0] >= std::min(a[0], b[0]) && t[0] <= std::max(a[0], b[0]) && t[1] >= std::min(a[1], b[1]) &&
                        t[1] <= std::max(a[1], b[1]))
                        s_points.emplace(f, static_cast<int>(i));
                }
        }
        s_drag = ViewDrag{};
    } else if (s_drag.kind != ViewDrag::None && s_drag.kind != ViewDrag::Part && s_drag.kind != ViewDrag::Rectangle) {
        drag_apply(session);
    }
    // The pointer says what a press takes.
    if (s_drag.kind == ViewDrag::Handle) hx = s_drag.hx, hy = s_drag.hy;
    if (on_handle || s_drag.kind == ViewDrag::Handle) {
        ImGui::SetMouseCursor(hy == 0       ? ImGuiMouseCursor_ResizeEW
                              : hx == 0     ? ImGuiMouseCursor_ResizeNS
                              : hx * hy > 0 ? ImGuiMouseCursor_ResizeNWSE
                                            : ImGuiMouseCursor_ResizeNESW);
    } else if (s_drag.kind == ViewDrag::Pan || (hovered && s_view.mode == ViewMode::Piece)) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
}

void draw_view_picture(const assets::Picture* picture, const Page& page) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 end(s_view.at.x + s_view.size.x, s_view.at.y + s_view.size.y);
    dl->AddRectFilled(s_view.at, end, IM_COL32(28, 28, 32, 255));
    const Uv lo = from_screen(s_view.at), hi = from_screen(end);
    const int x0 = static_cast<int>(std::floor(lo[0] / page.w)), x1 = static_cast<int>(std::floor(hi[0] / page.w));
    const int y0 = static_cast<int>(std::floor(lo[1] / page.h)), y1 = static_cast<int>(std::floor(hi[1] / page.h));
    const ImVec2 a = to_screen({0, 0}), b = to_screen({static_cast<double>(page.w), static_cast<double>(page.h)});
    if (picture != nullptr && picture->valid()) {
        if ((x1 - x0 + 1) * (y1 - y0 + 1) <= 1600)
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    if (x != 0 || y != 0)
                        dl->AddImage(ImTextureRef(picture->id()),
                                     to_screen({static_cast<double>(x) * page.w, static_cast<double>(y) * page.h}),
                                     to_screen({(x + 1.0) * page.w, (y + 1.0) * page.h}), ImVec2(0, 0), ImVec2(1, 1),
                                     IM_COL32(255, 255, 255, 70));
        assets::checkerboard(dl, a, b, 8.0f);
        dl->AddImage(ImTextureRef(picture->id()), a, b);
    }
    dl->AddRect(a, b, IM_COL32(255, 255, 255, 130));
}

void dashed_rect(ImDrawList* dl, const ImVec2& a, const ImVec2& b, ImU32 colour, float width) {
    const float dash = 6.0f * ui_scale();
    const auto line = [&](ImVec2 p, ImVec2 q) {
        const float len = std::hypot(q.x - p.x, q.y - p.y);
        if (len < 1.0f || len > 20000.0f) return;
        const ImVec2 d((q.x - p.x) / len, (q.y - p.y) / len);
        for (float t = 0.0f; t < len; t += dash * 2.0f) {
            const float e = std::min(len, t + dash);
            dl->AddLine(ImVec2(p.x + d.x * t, p.y + d.y * t), ImVec2(p.x + d.x * e, p.y + d.y * e), colour, width);
        }
    };
    line(a, ImVec2(b.x, a.y));
    line(ImVec2(b.x, a.y), b);
    line(b, ImVec2(a.x, b.y));
    line(ImVec2(a.x, b.y), a);
}

void draw_view_overlay(const mesh::Mesh& m, const std::vector<int>& faces, int active, const Page& page,
                       const HandleFrame& frame, bool hovered) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImGuiIO& io = ImGui::GetIO();
    const float unit = ui_scale();
    for (const int pass : {0, 1})
        for (const int f : faces) {
            if ((f == active) != (pass == 1)) continue;
            const mesh::Face& face = m.faces[static_cast<std::size_t>(f)];
            if (face.uv.size() < 3) continue;
            const Page own = page_of(m, f);
            const bool other = !same_picture(own.material, page.material);
            std::vector<ImVec2> line;
            for (const Uv& uv : face.uv)
                line.push_back(to_screen({own.texels(uv)[0] * page.w / own.w, own.texels(uv)[1] * page.h / own.h}));
            const int n = static_cast<int>(line.size());
            dl->AddPolyline(line.data(), n, IM_COL32(0, 0, 0, 200), ImDrawFlags_Closed, 3.0f * unit);
            dl->AddPolyline(line.data(), n,
                            f == active ? IM_COL32(255, 230, 50, 255)
                            : other     ? IM_COL32(170, 170, 170, 200)
                                        : IM_COL32(120, 220, 255, 255),
                            ImDrawFlags_Closed, 1.5f * unit);
        }
    if (s_drag.kind == ViewDrag::Part) {
        const UvRect r = part_dragged(page);
        dl->AddRect(to_screen(r.lo), to_screen(r.hi), IM_COL32(90, 255, 120, 255), 0, 0, 2.0f * unit);
    } else if (const UvRect* part = chosen_part(page)) {
        dashed_rect(dl, to_screen(part->lo), to_screen(part->hi), IM_COL32(90, 255, 120, 255), 2.0f * unit);
    }
    if (s_view.mode == ViewMode::Points) {
        for (const int f : faces) {
            const mesh::Face& face = m.faces[static_cast<std::size_t>(f)];
            for (std::size_t i = 0; i < face.uv.size(); ++i) {
                const bool chosen = s_points.count({f, static_cast<int>(i)}) != 0;
                const ImVec2 at = to_screen(page.texels(face.uv[i]));
                const float r = (chosen ? 5.0f : 3.5f) * unit;
                dl->AddCircleFilled(at, r + unit, IM_COL32(0, 0, 0, 220));
                dl->AddCircleFilled(at, r, chosen ? IM_COL32(255, 140, 40, 255) : IM_COL32(255, 255, 255, 255));
            }
        }
        if (s_drag.kind == ViewDrag::Rectangle)
            dl->AddRect(s_drag.mouse, io.MousePos, IM_COL32(255, 140, 40, 255), 0, 0, 1.5f * unit);
    } else if (s_view.mode == ViewMode::Piece) {
        int hx = 0, hy = 0;
        bool lit = hovered && s_drag.kind == ViewDrag::None && handle_under(frame, io.MousePos, &hx, &hy);
        if (s_drag.kind == ViewDrag::Handle) hx = s_drag.hx, hy = s_drag.hy, lit = true;
        dl->AddRect(frame.lo, frame.hi, IM_COL32(255, 255, 255, 110), 0, 0, 1.0f * unit);
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                if (x == 0 && y == 0) continue;
                const ImVec2 at = frame.place(x, y);
                const bool on = lit && x == hx && y == hy;
                const float r = (on ? 6.0f : 4.5f) * unit;
                dl->AddRectFilled(ImVec2(at.x - r, at.y - r), ImVec2(at.x + r, at.y + r), IM_COL32(0, 0, 0, 230));
                dl->AddRectFilled(ImVec2(at.x - r + unit, at.y - r + unit), ImVec2(at.x + r - unit, at.y + r - unit),
                                  on ? IM_COL32(255, 230, 50, 255) : IM_COL32(255, 255, 255, 255));
            }
    }
}

void said(const Result<std::string>& done) { tell(static_cast<bool>(done), done ? done.value() : done.error()); }

void act(const char* action) {
    if (const Result<void> done = mesh_action(action); !done) tell_failed(done.error());
}

// A button of a picture action with a label, on this line while it fits.
void act_button(const char* label, const char* action, const char* text, Icon icon = Icon::Nothing,
                bool first = false) {
    if (style::flow(label, {.icon = icon, .tip = text}, first)) act(action);
}

// The same as an icon alone.
void act_icon(Icon icon, const char* action, const char* name, const char* text) {
    if (style::icon_button(action, icon, false, name, nullptr, text)) act(action);
}

// Five buttons as a cross: left, right, up, down and the middle one.
struct PadButton {
    const char* action;  // empty: a hole
    Icon icon;
    const char* name;
    const char* tip;
};
void draw_pad(const char* title, const char* title_tip, const PadButton (&at)[5]) {
    const float side = ImGui::GetFrameHeight();
    ImGui::BeginGroup();
    ImGui::PushStyleColor(ImGuiCol_Text, style::kSecondary);
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    style::item_tip(title_tip);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    static constexpr int kCell[5][2] = {{0, 1}, {2, 1}, {1, 0}, {1, 2}, {1, 1}};
    ImGui::GetWindowDrawList()->AddRectFilled(from, {from.x + 3.0f * side, from.y + 3.0f * side}, style::kField,
                                              ImGui::GetStyle().FrameRounding);
    for (int i = 0; i < 5; ++i) {
        if (at[i].action == nullptr) continue;
        ImGui::SetCursorScreenPos(
            {from.x + side * static_cast<float>(kCell[i][0]), from.y + side * static_cast<float>(kCell[i][1])});
        act_icon(at[i].icon, at[i].action, at[i].name, at[i].tip);
    }
    ImGui::SetCursorScreenPos(from);
    ImGui::Dummy({3.0f * side, 3.0f * side});
    ImGui::EndGroup();
}

// What is done most, under the view: mirror, turn, fit, and the pads that align and move.
void draw_picture_buttons() {
    act_icon(Icon::UvMirrorU, "uv_mirror_u", "Mirror the picture left - right",
             "The picture on the faces, not the mesh. Faces that touch are one piece, its place on the picture stays; "
             "pressed again: back.");
    ImGui::SameLine(0.0f, 0.0f);
    act_icon(Icon::UvMirrorV, "uv_mirror_v", "Mirror the picture up - down",
             "The picture on the faces, not the mesh; pressed again: back.");
    style::bar_divider();
    act_icon(Icon::UvTurnBack, "uv_turn_back", "Turn left", "The picture a quarter turn to the left on the faces.");
    ImGui::SameLine(0.0f, 0.0f);
    act_icon(Icon::UvTurn, "uv_turn", "Turn right", "The picture a quarter turn to the right on the faces.");
    style::bar_divider();
    act_icon(Icon::UvFit, "uv_fit_piece", "Fit both ways",
             "The part chosen below fills the selected faces. Faces that touch are ONE piece: the two triangles of a "
             "square get one part between them. The way the picture is turned stays.");
    ImGui::SameLine(0.0f, 0.0f);
    act_icon(Icon::UvFitU, "uv_fit_u", "Fit along U", "Only the picture's width is fitted to the part.");
    ImGui::SameLine(0.0f, 0.0f);
    act_icon(Icon::UvFitV, "uv_fit_v", "Fit along V", "Only the picture's height is fitted to the part.");
    ImGui::SameLine(0.0f, 0.0f);
    act_icon(Icon::UvStretch, "uv_square", "Square texels",
             "Takes the stretching out: as many texels a metre along the picture as up it. Its middle, its turn and "
             "its size on the whole stay.");
    static constexpr PadButton kAlign[5] = {
        {"uv_align_left", Icon::AlignLeft, "Align left", "The outline's left side goes to the left side of the part."},
        {"uv_align_right", Icon::AlignRight, "Align right",
         "The outline's right side goes to the right side of the part."},
        {"uv_align_top", Icon::AlignTop, "Align to the top", "The outline's top goes to the top of the part."},
        {"uv_align_bottom", Icon::AlignBottom, "Align to the bottom",
         "The outline's bottom goes to the bottom of the part."},
        {"uv_align_middle", Icon::AlignMiddle, "Align the middles",
         "The outline's middle goes to the middle of the part."}};
    static constexpr PadButton kNudge[5] = {
        {"uv_left", Icon::Left, "A texel to the left", "The outline on the picture; held: on and on."},
        {"uv_right", Icon::Right, "A texel to the right", "The outline on the picture; held: on and on."},
        {"uv_up", Icon::Up, "A texel up", "The outline on the picture; held: on and on."},
        {"uv_down", Icon::Down, "A texel down", "The outline on the picture; held: on and on."},
        {nullptr, Icon::Nothing, nullptr, nullptr}};
    draw_pad("Align", "The outline of the faces to a side of the part chosen below.", kAlign);
    ImGui::SameLine(0.0f, style::px(16));
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    draw_pad("Move", "The outline of the faces by one texel.", kNudge);
    ImGui::PopItemFlag();
}

void draw_view(MeshSession& session, const std::vector<int>& faces, int active, const Page& page) {
    const mesh::Mesh& now = session.history.mesh();
    static constexpr const char* kWays[3] = {
        "Whole piece. A square of the outline's box stretches it (a corner with Shift: in proportion; Ctrl: about the "
        "middle; past the other side: mirrored). A drag elsewhere moves it, with Shift turns it, with Ctrl sizes it. "
        "The wheel zooms, the middle button moves the view.",
        "Points. A click takes a corner of the outline, Shift and a click adds one, a drag from an empty place takes "
        "all in a rectangle; a drag of a point moves the chosen ones. The wheel zooms, the middle button moves the "
        "view.",
        "Part. A drag over the picture marks the part that fit, align and repeat work with (dashed green); it goes by "
        "the step below. The wheel zooms, the middle button moves the view."};
    static constexpr style::Segment kModes[] = {
        {"Piece", Icon::Nothing, nullptr, "The outline as a whole: a square stretches it, a drag elsewhere moves it."},
        {"Points", Icon::Nothing, nullptr, "Single corners of the outline."},
        {"Part", Icon::Nothing, nullptr,
         "The next drag marks the part of the picture that fit, align and repeat use."}};
    if (const int mode = style::segmented("##uvmode", kModes, static_cast<int>(s_view.mode)); mode >= 0)
        s_view.mode = static_cast<ViewMode>(mode);
    const float side = ImGui::GetFrameHeight();
    same_line_if_fits(3.0f * side);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - 3.0f * side));
    if (style::icon_button("##fit_picture", Icon::All, false, "Whole picture in view")) s_view.fit = 1;
    ImGui::SameLine(0.0f, 0.0f);
    if (style::icon_button("##fit_selection", Icon::Focus, false, "Selection in view", nullptr,
                           "The outline of the faces as large as the view."))
        s_view.fit = 2;
    ImGui::SameLine(0.0f, 0.0f);
    (void)style::icon_button("##uvhelp", Icon::Help, false, nullptr, nullptr, kWays[static_cast<int>(s_view.mode)]);

    const std::shared_ptr<const scene::SceneTexture> texture =
        page.material.texture.empty() ? nullptr : scene::find_texture(page.material.texture, page.material.palette);
    const assets::Picture* picture = texture ? assets::scene_picture(texture) : nullptr;
    const float width = std::max(80.0f, ImGui::GetContentRegionAvail().x);
    const float aspect = std::clamp(static_cast<float>(page.h) / static_cast<float>(std::max(1, page.w)), 0.4f, 1.0f);
    const float by_width = std::min(width * aspect, ImGui::GetIO().DisplaySize.y * 0.45f);
    const float height = s_view.height > 0.0f ? s_view.height * ui_scale() : by_width;
    s_view.size = ImVec2(width, std::clamp(height, 100.0f * ui_scale(), 4000.0f));
    ImGui::InvisibleButton("##uvview", s_view.size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    s_view.at = ImGui::GetItemRectMin();
    const bool hovered = ImGui::IsItemHovered();
    if (!same_picture(s_view.shown, page.material)) {
        s_view.shown = page.material;
        s_view.fit = std::max(s_view.fit, 1);
    }
    const UvRect box = box_texels(now, faces, page);
    if (s_view.fit == 2) {
        view_rect(box, 0.7f);
    } else if (s_view.fit == 1 || s_view.zoom <= 0.0) {
        view_rect({{0, 0}, {static_cast<double>(page.w), static_cast<double>(page.h)}}, 0.92f);
    }
    s_view.fit = 0;
    std::erase_if(s_points, [&](const std::pair<int, int>& c) {
        return std::find(faces.begin(), faces.end(), c.first) == faces.end() ||
               c.second >= static_cast<int>(now.faces[static_cast<std::size_t>(c.first)].uv.size());
    });
    const HandleFrame before = frame_round(box);
    view_input(session, faces, page, hovered, before);
    // As the drag left it: the outline and its handles keep up with the pointer.
    const Page now_page = page_of(now, active);
    const HandleFrame frame = frame_round(box_texels(now, faces, now_page));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(s_view.at, ImVec2(s_view.at.x + s_view.size.x, s_view.at.y + s_view.size.y), true);
    draw_view_picture(picture, now_page);
    draw_view_overlay(now, faces, active, now_page, frame, hovered);
    dl->PopClipRect();
    // The strip under the view: its height.
    ImGui::InvisibleButton("##uvgrip", ImVec2(width, 8.0f * ui_scale()));
    const bool held = ImGui::IsItemActive();
    if (held || ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (held) s_view.height = std::clamp((ImGui::GetIO().MousePos.y - s_view.at.y) / ui_scale(), 100.0f, 2000.0f);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) s_view.height = 0.0f;
    style::item_tip("Drag: the height of the view. Double click: by the panel's width again.");
    const ImVec2 g0 = ImGui::GetItemRectMin(), g1 = ImGui::GetItemRectMax();
    dl->AddLine(ImVec2((g0.x + g1.x) * 0.5f - 16.0f * ui_scale(), (g0.y + g1.y) * 0.5f),
                ImVec2((g0.x + g1.x) * 0.5f + 16.0f * ui_scale(), (g0.y + g1.y) * 0.5f),
                ImGui::GetColorU32(held ? ImGuiCol_SeparatorActive : ImGuiCol_Separator), 3.0f * ui_scale());

    {
        char size[32];
        std::snprintf(size, sizeof(size), "%d x %d", page.w, page.h);
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        const float wide = ImGui::CalcTextSize(size).x;
        const std::string name = page.material.texture.empty() ? "No picture" : page.material.texture;
        ImGui::PushStyleColor(ImGuiCol_Text, style::kSecondary);
        ImGui::TextUnformatted(
            style::shortened(name, ImGui::GetContentRegionAvail().x - wide - style::px(8), true).c_str());
        style::item_tip(name.c_str());
        ImGui::SameLine(right - wide);
        ImGui::TextUnformatted(size);
        ImGui::PopStyleColor();
    }
    if (s_view.mode == ViewMode::Points) style::note("%s chosen", plural(s_points.size(), "corner").c_str());
    draw_picture_buttons();
    static const int kSteps[] = {1, 2, 4, 8, 16, 32, 64};
    int& step = uv_shared().step;
    int choice = 0;
    for (int i = 0; i < 7; ++i)
        if (kSteps[i] == step) choice = i;
    style::row("Whole steps",
               "A drag here and on the faces themselves goes by whole steps (V held turns it round): "
               "single texels, or the cells of a picture made of squares of 8, 16, 32 or 64 texels.");
    style::checkbox("##steps", &uv_shared().snap);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::Combo("##step", &choice,
                     "1 texel\0002 texels\0004 texels\0008 texels\00016 texels\00032 texels\00064 texels\000"))
        step = kSteps[choice];
    std::size_t others = 0;
    for (const int f : faces) others += same_picture(page_of(now, f).material, page.material) ? 0 : 1;
    if (others != 0)
        style::warning(
            "%zu of the selected faces show another picture (or another palette of it), drawn grey: "
            "a move or a stretch counts in this picture's texels, fit and repeat lay this picture "
            "on them.",
            others);
}

constexpr const char* kLetters[2] = {"U", "V"};

// The end of the row of two numbers: one number for both. Reserve frame_height for it.
void link_button(const char* id, bool* linked, double* values) {
    ImGui::SameLine();
    if (!style::icon_button(id, Icon::Linked, *linked, "One number for both", nullptr,
                            "The picture keeps its proportions."))
        return;
    *linked = !*linked;
    if (*linked) values[1] = values[0];
}

// Two numbers of a row with the link after them: a change of one is the other's too while they are linked.
void linked_row(const char* label, double* values, bool* linked, float speed, const char* tip) {
    const double before[2] = {values[0], values[1]};
    if (style::fields_row(label, kLetters, values, speed, "%.4g", tip, ImGui::GetFrameHeight()) && *linked)
        values[0] != before[0] ? values[1] = values[0] : values[0] = values[1];
    ImGui::PushID(label);
    link_button("##link", linked, values);
    ImGui::PopID();
}

void draw_stretch_rows(const std::vector<int>& faces, const mesh::Mesh& m, const Page& page) {
    const float half = std::floor((ImGui::GetContentRegionAvail().x * 0.62f - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
    const auto twice = [&](const char* name, const char* more, const char* less, const char* tip, const char* more_tip,
                           const char* less_tip) {
        style::row(name, tip);
        ImGui::PushID(name);
        if (style::button("Half", {.tip = less_tip, .width = std::max(half, style::px(40))})) act(less);
        ImGui::SameLine();
        if (style::button("Double", {.tip = more_tip, .width = -1.0f})) act(more);
        ImGui::PopID();
    };
    twice("Width", "uv_wider", "uv_narrower", "How wide the picture is on the faces, about its middle.",
          "Twice as wide: the faces show half of it.", "Half as wide: the faces show twice as much of it.");
    twice("Height", "uv_taller", "uv_lower", "How tall the picture is on the faces, about its middle.",
          "Twice as tall on the faces.", "Half as tall on the faces.");
    linked_row("Times", s_stretch.data(), &s_stretch_link, 0.01f,
               "How many times wider (U) and taller (V) the picture gets on the faces, about the middle of the "
               "outline's box; 0.5 is half.");
    style::row("##stretch");
    if (style::button("Stretch", {.width = -1.0f})) said(uv_stretch_by(state().edit_key, {}, s_stretch, std::nullopt));

    const UvRect box = box_texels(m, faces, page);
    if (!s_box_typed) {
        s_box[0] = shown(box.lo[0]), s_box[1] = shown(box.lo[1]);
        s_box[2] = shown(box.hi[0] - box.lo[0]), s_box[3] = shown(box.hi[1] - box.lo[1]);
    }
    s_box_typed = false;
    bool done = false;
    const auto pair = [&](const char* label, double* at, const char* text) {
        (void)style::fields_row(label, kLetters, at, 0.25f, "%.7g", text);
        s_box_typed = s_box_typed || ImGui::IsItemActive();
        done = done || ImGui::IsItemDeactivatedAfterEdit();
    };
    pair("Place", s_box, "Where the outline's box begins on the picture, in texels from its left and top.");
    pair("Size", s_box + 2, "The size of the outline's box, in texels: how much of the picture the faces show.");
    if (done) {
        const UvRect to{{s_box[0], s_box[1]}, {s_box[0] + s_box[2], s_box[1] + s_box[3]}};
        // Leaving a field that says what the box is already is no step of the undo list.
        double off = 0.0;
        for (std::size_t k = 0; k < 2; ++k) off += std::abs(to.lo[k] - box.lo[k]) + std::abs(to.hi[k] - box.hi[k]);
        if (off > 0.025) said(uv_set_box(state().edit_key, {}, to));
        s_box_typed = false;
    }
    const Uv density = mesh::uv_density(m, faces, page.w, page.h);
    char text[64];
    std::snprintf(text, sizeof(text), "%.1f x %.1f", density[0], density[1]);
    style::value_row("Texels a metre", text, "Along U and along V, as the picture lies now.");
    style::row("##density");
    if (style::button("As the brush", {.tip = "Square texels, as many a metre as the brush says: the grain of the "
                                              "surface the eyedropper took.",
                                       .width = -1.0f}))
        act("uv_density");
}

// The part of the picture fit, align and repeat work with.
void draw_part_row(const Page& page) {
    const UvRect* chosen = chosen_part(page);
    style::row("Part",
               "The part of the picture that fit, align and repeat work with. \"Part\" over the view, then a "
               "drag, marks one. Without one fit and align take the brush's part, repeat what the faces show "
               "now.");
    if (!ImGui::BeginCombo("##part", chosen != nullptr ? rect_words(*chosen).c_str() : "Not chosen")) return;
    if (ImGui::Selectable("Not chosen", chosen == nullptr)) said(uv_choose_part({}, {}, std::nullopt));
    if (ImGui::Selectable("The whole picture"))
        said(uv_choose_part(state().edit_key, {},
                            UvRect{{0, 0}, {static_cast<double>(page.w), static_cast<double>(page.h)}}));
    if (ImGui::Selectable("What the faces show")) {
        const Result<Work> work = work_on(state().edit_key, {});
        if (work)
            said(uv_choose_part(state().edit_key, {},
                                box_texels(work.value().session->history.mesh(), work.value().faces, page)));
    }
    style::item_tip("The box of the outline as it is now.");
    const Brush& b = state().brush;
    const bool same = b.taken && same_picture(b.material, page.material);
    if (ImGui::Selectable("The brush's part", false, same ? 0 : ImGuiSelectableFlags_Disabled))
        said(uv_choose_part(state().edit_key, {}, brush_part()));
    style::item_tip(same ? "The yellow part of the brush's picture." : "The brush has another picture.");
    ImGui::EndCombo();
}

void draw_fit_rows(const Page& page) {
    draw_part_row(page);
    act_button("Fit each face", "uv_fit", "Each selected face by itself takes the brush's part of the picture.",
               Icon::Nothing, true);
    act_button("Lay flat", "uv_planar", "The faces lie on the picture at the brush's texels a metre.");
    act_button("Reset", "uv_reset",
               "Each selected face straight on its own part of the picture again: no turn, no skew.", Icon::Reset);
}

void draw_repeat_rows(const MeshSession& session, const std::vector<int>& faces) {
    linked_row("Times##repeat", s_repeat.count.data(), &s_repeat_link, 0.05f,
               "How often the part stands side by side (U) and one above the other (V) over the faces, whole or not "
               "(2.5).");
    for (double& c : s_repeat.count) c = std::clamp(c, 0.01, 1000.0);
    const char* kMirror =
        "Every second one is mirrored, so a part whose sides do not join repeats without a visible seam.";
    style::row("Mirror", kMirror);
    style::checkbox("U##mirror", &s_repeat.mirror_u);
    style::item_tip(kMirror);
    ImGui::SameLine();
    style::checkbox("V##mirror", &s_repeat.mirror_v);
    style::item_tip(kMirror);

    // What it will make, counted by doing it on a copy: again only when something has changed.
    struct Asked {
        std::uint32_t revision = 0;
        std::string file;
        std::vector<int> faces;
        UvRepeatAsk ask;
        std::optional<UvRect> part;
        int active = -1;
        bool operator==(const Asked&) const = default;
    };
    static Asked asked;
    static std::string answer;
    const Page page = page_of(session.history.mesh(), active_of(faces));
    const UvRect* chosen = chosen_part(page);
    Asked now{session.history.revision(),
              session.file,
              faces,
              s_repeat,
              chosen != nullptr ? std::optional<UvRect>(*chosen) : std::nullopt,
              active_of(faces)};
    if (s_drag.kind == ViewDrag::None && !(now == asked)) {
        asked = std::move(now);
        const Result<std::string> planned = uv_repeat_faces(state().edit_key, {}, s_repeat, true);
        answer = planned ? planned.value() : "It cannot: " + planned.error();
    }
    const bool repeat = style::button(
        "Repeat", {.weight = style::Weight::Primary,
                   .icon = Icon::UvRepeat,
                   .tip = "The part laid over the faces so many times. A part of a page cannot repeat by its "
                          "coordinates, so the faces are cut where it begins anew; the neighbours get the points of "
                          "the cuts and keep their picture. Pressed again with other numbers it takes the place of "
                          "the last repeat. One undo step.",
                   .width = -1.0f});
    style::note("%s", answer.c_str());
    if (style::number_row("Texels a metre##repeat", &s_repeat_density, 0.5f, "%.1f",
                          "For Repeat at this density: as often as the part goes into the faces at so many texels a "
                          "metre, instead of the counts above."))
        s_repeat_density = std::clamp(s_repeat_density, 1.0, 4096.0);
    if (style::flow("The brush's", {.tip = "The brush's texels a metre."}, true))
        s_repeat_density = std::clamp(state().brush.density, 1.0, 4096.0);
    const bool at_density = style::flow("Repeat at this density");
    if (repeat) said(uv_repeat_faces(state().edit_key, {}, s_repeat, false));
    if (at_density) {
        UvRepeatAsk ask = s_repeat;
        ask.density = s_repeat_density;
        said(uv_repeat_faces(state().edit_key, {}, ask, false));
    }
}

void draw_move_rows(int active) {
    State& s = state();
    (void)style::fields_row("Texels", kLetters, s_move, 0.25f, "%.2f", "How far the outline moves on the picture.");
    (void)style::number_row("Degrees", &s_move[2], 0.5f, "%.2f",
                            "How far it turns about its middle; with \"Points\" on, only the chosen points move, by "
                            "the texels.");
    style::row("##apply");
    if (style::button("Apply", {.width = -1.0f})) {
        if (s_view.mode == ViewMode::Points) {
            said(uv_move_points(s.edit_key, {s_points.begin(), s_points.end()}, {s_move[0], s_move[1]}));
        } else {
            said(uv_move(s.edit_key, {}, {s_move[0], s_move[1]}, s_move[2], 1.0, std::nullopt));
        }
    }
    if (style::button("Continue over seams",
                      {.tip = "The other selected faces take up the picture where the yellow one (the face the tool "
                              "touched last) ends, across the edges they share and on from face to face: the pattern "
                              "runs over the seam unbroken.",
                       .width = -1.0f}))
        said(uv_continue_from(s.edit_key, active, {}));
}

}  // namespace

bool uv_view_busy() { return s_drag.kind != ViewDrag::None; }

Result<UvViewPlace> uv_view(const std::string& mode, const std::string& fit, double zoom,
                            const std::optional<std::vector<std::pair<int, int>>>& points) {
    using R = Result<UvViewPlace>;
    if (!mode.empty()) {
        if (mode != "piece" && mode != "points" && mode != "part") return R::fail("mode is piece, points or part");
        s_view.mode = mode == "piece" ? ViewMode::Piece : mode == "points" ? ViewMode::Points : ViewMode::Part;
    }
    if (fit == "picture") s_view.fit = 1;
    if (fit == "selection") s_view.fit = 2;
    if (zoom > 0.0) s_view.zoom = std::clamp(zoom, 0.02, 128.0);
    if (points) s_points = {points->begin(), points->end()};
    UvViewPlace out;
    out.mode = s_view.mode == ViewMode::Piece ? "piece" : s_view.mode == ViewMode::Points ? "points" : "part";
    out.at = {s_view.at.x, s_view.at.y};
    out.size = {s_view.size.x, s_view.size.y};
    out.zoom = s_view.zoom;
    out.centre = s_view.centre;
    out.points = s_points.size();
    return R::ok(out);
}

Result<void> uv_action(const std::string& name) {
    using R = Result<void>;
    State& s = state();
    const auto answer = [&s](const Result<std::string>& done) {
        if (!done) return R::fail(done.error());
        s.status = done.value();
        return R::ok();
    };
    const std::string key = s.edit_key;
    if (name == "uv_reset") return answer(uv_reset(key, {}));
    if (name == "uv_repeat") return answer(uv_repeat_faces(key, {}, s_repeat, false));
    if (name == "uv_left" || name == "uv_right" || name == "uv_up" || name == "uv_down") {
        const Uv by = name == "uv_left"    ? Uv{-1, 0}
                      : name == "uv_right" ? Uv{1, 0}
                      : name == "uv_up"    ? Uv{0, -1}
                                           : Uv{0, 1};
        return answer(uv_move(key, {}, by, 0.0, 1.0, std::nullopt));
    }
    if (name == "uv_fit" || name == "uv_planar") {
        const Result<Work> work = work_on(key, {});
        if (!work) return R::fail(work.error());
        const Work& w = work.value();
        mesh::Mesh& m = w.session->history.edit("texture coordinates");
        if (name == "uv_fit") {
            Uv lo, hi;
            uv_brush_part(&lo, &hi);
            for (const int f : w.faces) mesh::uv_fit(m, f, lo, hi);
            s.status = "each of " + plural(w.faces.size(), "face") + " shows the brush's part";
        } else {
            mesh::uv_planar(m, w.faces, s.brush.density, w.page.w, w.page.h);
            (void)uv_settle(m, w.faces);
            s.status = plural(w.faces.size(), "face") + " laid flat at the brush's texels a metre";
        }
        return R::ok();
    }
    return answer(uv_piece(key, {}, name, std::nullopt));
}

void draw_uv_section() {
    State& s = state();
    MeshSession* session = edit_session();
    std::vector<int> faces;
    if (session != nullptr)
        for (const int f : s.faces)
            if (f >= 0 && f < static_cast<int>(session->history.mesh().faces.size())) faces.push_back(f);
    if (faces.empty()) {
        style::note(
            "Select faces of an open mesh, or a model and press U: their place on the picture is shown and "
            "changed here.");
        s_drag = ViewDrag{};
        return;
    }
    const int active = active_of(faces);
    draw_view(*session, faces, active, page_of(session->history.mesh(), active));
    // A button below may cut or renumber the faces: each part of the section starts from what is there.
    const auto still = [&] {
        const mesh::Mesh& m = session->history.mesh();
        faces.assign(s.faces.begin(), s.faces.end());
        std::erase_if(faces, [&m](int f) { return f < 0 || f >= static_cast<int>(m.faces.size()); });
        return !faces.empty();
    };
    const auto page = [&] { return page_of(session->history.mesh(), active_of(faces)); };
    if (still() && style::section("Stretch")) {
        draw_stretch_rows(faces, session->history.mesh(), page());
    }
    if (still() && style::section("Part and fit")) {
        draw_fit_rows(page());
    }
    if (still() && style::section("Repeat")) {
        draw_repeat_rows(*session, faces);
    }
    if (still() && style::section("Move by numbers", false)) {
        draw_move_rows(active_of(faces));
    }
}

}  // namespace sh::tools::mapedit
