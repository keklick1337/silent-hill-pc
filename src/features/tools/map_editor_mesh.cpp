// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The map editor's mesh editing (docs/modding/map-editor.md, "Meshes"): the mod's own editable meshes, each a
// placed model whose glb the editor writes from a source kept beside it (engine/devtools/mesh_edit.h). A mesh being
// edited is drawn from memory, so every change shows at once; its points, edges and faces are picked on the screen
// and changed through the mesh's own undo list. The texture tools take a picture and its scale from a face of the
// game's geometry and lay them on faces of the mod.

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <numbers>

#include "engine/log/sh_log.h"
#include "features/tools/editor_style.h"
#include "features/tools/asset_views.h"
#include "features/tools/flow.h"
#include "features/tools/map_editor_internal.h"
#include "features/tools/map_editor_mesh_internal.h"
#include "features/tools/tools_internal.h"
#include "render/scene/area_cells.h"
#include "render/scene/materials.h"
#include "render/scene/scene.h"
#include "render/world/world_scene.h"

extern "C" const char* ShGameData_Path(void);

namespace sh::tools::mapedit {

namespace {

namespace fs = std::filesystem;

constexpr double kPi = std::numbers::pi;
constexpr double kUnitsPerMetre = 256.0;  // of a library model's mesh
constexpr double kCellMetres = 40.0;
constexpr double kWallHeight = 2.5;  // of a collision wall drawn with the tool
constexpr const char* kModels = "convert/models/";
constexpr const char* kTextures = "convert/textures/";

const Color kAxis[3] = {{1.0f, 0.3f, 0.3f, 1.0f}, {0.3f, 1.0f, 0.3f, 1.0f}, {0.35f, 0.5f, 1.0f, 1.0f}};
const me::Vec3 kWorldAxes[3] = {{1, 0, 0}, {0, -1, 0}, {0, 0, 1}};  // y is drawn upward

me::Vec3 add(const me::Vec3& a, const me::Vec3& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
me::Vec3 sub(const me::Vec3& a, const me::Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
me::Vec3 mul(const me::Vec3& a, double k) { return {a[0] * k, a[1] * k, a[2] * k}; }
double dot(const me::Vec3& a, const me::Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
double length(const me::Vec3& a) { return std::sqrt(dot(a, a)); }
me::Vec3 cross(const me::Vec3& a, const me::Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
me::Vec3 unit(const me::Vec3& a) {
    const double l = length(a);
    return l > 1e-12 ? mul(a, 1.0 / l) : me::Vec3{0, 0, 0};
}
Vec3 v3(const me::Vec3& a) { return {a[0], a[1], a[2]}; }
me::Vec3 a3(const Vec3& a) { return {a.x, a.y, a.z}; }

// How the mesh of a placed model stands: world = position + rotation * (local * scale).
struct Space {
    Frame frame;
    double scale = 1.0;
};

bool space_of(const std::string& key, Space* out) {
    const me::Item* it = doc() != nullptr ? doc()->find(key) : nullptr;
    if (it == nullptr || !item_frame(key, &out->frame)) return false;
    out->scale = it->source.scale > 0.0 ? it->source.scale : 1.0;
    return true;
}
me::Vec3 to_world(const Space& s, const me::Vec3& local) { return frame_to_world(s.frame, mul(local, s.scale)); }
me::Vec3 to_local(const Space& s, const me::Vec3& world) { return mul(frame_to_local(s.frame, world), 1.0 / s.scale); }
me::Vec3 dir_to_local(const Space& s, const me::Vec3& world) {
    return mul(frame_turn_back(s.frame, world), 1.0 / s.scale);
}

struct MeshDrag {
    enum Kind { None, Axis, Plane, Ring, ScaleAll, ScaleAxis, Extrude } kind = None;
    int axis = 0;
    me::Vec3 pivot{};
    me::Vec3 direction{};
    double start = 0.0;
    me::Vec3 start_hit{};
    me::Vec3 applied{};
    double applied_turn = 0.0;
    double applied_factor = 1.0;
    float mouse_x = 0.0f, mouse_y = 0.0f;
    int gesture = 0;
    std::set<int> points;
    // Snapping to geometry: the moved point that lands on what the pointer finds, as it stood when the drag began.
    std::optional<me::Vec3> grab;
    int grab_point = -1;
    bool on_own_point = false;  // the last snap was to a point of this very mesh
};
MeshDrag s_drag;
int s_gestures = 0;
std::set<std::string> s_not_editable;
int s_cut_last = -1;

MeshNumbers s_num;

// --- files ---

std::string without_extension(const std::string& file) {
    const std::size_t dot = file.rfind('.');
    return dot == std::string::npos ? file : file.substr(0, dot);
}

std::string stem_of(const std::string& file) {
    const std::string path = without_extension(file);
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string glb_relative(const std::string& file) { return kModels + file; }
std::string source_relative(const std::string& file) {
    return kModels + without_extension(file) + std::string(mesh::kSourceSuffix);
}

std::optional<std::string> read_text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Closed before it is asked: a full disk is told of only when the last bytes go out.
Result<void> write_whole(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    return out ? Result<void>::ok() : Result<void>::fail("could not write " + path.string());
}

MeshSession* session_for_file(const std::string& file) {
    State& s = state();
    if (file.empty()) return nullptr;
    if (const auto found = s.meshes.find(file); found != s.meshes.end()) return &found->second;
    if (s_not_editable.count(file) != 0) return nullptr;
    const std::optional<std::string> text = read_text(s.mod_root / source_relative(file));
    Result<mesh::Mesh> parsed = text ? mesh::read_source(*text) : Result<mesh::Mesh>::fail("no source");
    if (!parsed) {
        if (text) SH_ERR("[MAPEDIT] %s: %s", source_relative(file).c_str(), parsed.error().c_str());
        s_not_editable.insert(file);
        return nullptr;
    }
    MeshSession& m = s.meshes[file];
    m.file = file;
    m.history = mesh::History(std::move(parsed.value()));
    m.on_disk = true;
    return &m;
}

// The model the view draws, made again when the mesh has changed.
void refresh(MeshSession& m) {
    const State& s = state();
    const MeshSession* open = s.layers.back_faces == 1 && !s.edit_key.empty() ? session_of(s.edit_key) : nullptr;
    const bool two_sided = open == &m;
    if (m.model_revision == m.history.revision() && m.model_two_sided == two_sided) return;
    m.model_revision = m.history.revision();
    m.model_two_sided = two_sided;
    m.info = MeshInfo{};
    const mesh::Mesh& now = m.history.mesh();
    if (now.faces.empty()) return;
    // Only the drawn copy gets its other sides: the file of the mod keeps what Shape set.
    mesh::Mesh shown;
    if (two_sided) {
        shown = now;
        for (mesh::Face& f : shown.faces) f.double_sided = true;
    }
    const std::vector<std::uint8_t> glb = mesh::write_glb(two_sided ? shown : now, stem_of(m.file));
    Result<std::vector<scene::LibraryModel>> models = scene::read_glb_models(glb, glb_relative(m.file));
    if (!models || models.value().empty()) {
        SH_ERR("[MAPEDIT] %s: %s", m.file.c_str(), models ? "no model" : models.error().c_str());
        return;
    }
    auto model = std::make_shared<scene::LibraryModel>(std::move(models.value().front()));
    model->mesh.from_mod = true;
    m.info.model = std::move(model);
    m.info.lo = {1e30, 1e30, 1e30};
    m.info.hi = {-1e30, -1e30, -1e30};
    for (const mesh::Vec3& p : now.points) {
        for (std::size_t k = 0; k < 3; ++k) {
            m.info.lo[k] = std::min(m.info.lo[k], p[k]);
            m.info.hi[k] = std::max(m.info.hi[k], p[k]);
        }
    }
}

// A model of an open map draws this file.
bool file_placed(const std::string& file) {
    for (const auto& [map, document] : state().docs)
        for (const me::Item& it : document.items())
            if (it.kind == me::Kind::Model && it.source.file == file) return true;
    return false;
}

// Taken: on the disk, the mesh of a placed model, or one an undo brings back. A session with neither is what an undo
// left behind.
bool file_taken(const std::string& file) {
    const State& s = state();
    std::error_code ec;
    if (fs::exists(s.mod_root / glb_relative(file), ec)) return true;
    const auto open = s.meshes.find(file);
    return open != s.meshes.end() && (open->second.history.can_undo() || file_placed(file));
}

// The name the next new mesh takes instead of one made from its hint (the name window, a tool's "name").
std::optional<std::string> s_name_wish;

Result<void> name_fits(const std::string& name) {
    if (name.empty()) return Result<void>::fail("the name is empty");
    if (name.size() > 40) return Result<void>::fail("the name is longer than 40 characters");
    for (const char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return Result<void>::fail(std::string("the name may hold small latin letters, digits and _ only, not '") +
                                      c + "'");
    return Result<void>::ok();
}

Result<std::string> file_for_name(const std::string& name) {
    if (const Result<void> fits = name_fits(name); !fits) return Result<std::string>::fail(fits.error());
    const std::string file = state().mod_id + "/" + name + ".glb";
    if (file_taken(file)) return Result<std::string>::fail("the mod has a mesh named '" + name + "' already");
    return Result<std::string>::ok(file);
}

std::string free_file(const std::string& hint) {
    State& s = state();
    std::string base;
    for (const char c : hint) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
            base += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        } else if (!base.empty() && base.back() != '_') {
            base += '_';
        }
    }
    while (!base.empty() && base.back() == '_') base.pop_back();
    if (base.empty()) base = "mesh";
    for (int n = 1;; ++n) {
        const std::string file = s.mod_id + "/" + base + (n == 1 ? std::string() : "_" + std::to_string(n)) + ".glb";
        if (!file_taken(file)) return file;
    }
}

// A new session with `first` as its only, unsaved step, and the placed model that draws it.
Result<std::string> place_session(mesh::Mesh first, const std::string& hint, const me::Vec3& at,
                                  const me::Vec3& rotation, const std::string& replaces, const char* label) {
    State& s = state();
    if (!s.on || doc() == nullptr) return Result<std::string>::fail("no mod is chosen");
    std::string file = free_file(hint);
    if (const std::optional<std::string> name = std::exchange(s_name_wish, std::nullopt)) {
        const Result<std::string> named = file_for_name(*name);
        if (!named) return named;
        file = named.value();
    }
    const UndoAction action(label);
    MeshSession& m = s.meshes[file];
    MeshSession fresh_m;
    m = std::move(fresh_m);
    m.file = file;
    m.history = mesh::History();
    if (!first.faces.empty() || !first.points.empty()) m.history.edit(label) = std::move(first);
    s_not_editable.erase(file);
    me::ModelSource source;
    source.file = file;
    me::Document& d = *doc();
    d.begin(label);
    // A placed model of the mod keeps its record (its name, its cells and flags): only what it draws changes.
    Result<std::string> added = Result<std::string>::ok(replaces);
    if (replaces.empty()) {
        added = d.add_model(source, at, rotation);
    } else if (const Result<void> set = d.set_model_file(replaces, file); !set) {
        added = Result<std::string>::fail(set.error());
    }
    d.commit();
    if (!added) {
        s.meshes.erase(file);
        return added;
    }
    return added;
}

int abr_of(scene::Blend blend) {
    switch (blend) {
        case scene::Blend::Mean:
            return 0;
        case scene::Blend::Additive:
            return 1;
        case scene::Blend::Subtractive:
            return 2;
        case scene::Blend::AddQuarter:
            return 3;
        default:
            return -1;
    }
}

mesh::Material material_of(const scene::CellMaterial& c) {
    mesh::Material m;
    m.texture = c.texture;
    m.palette = c.palette;
    m.texel_center = c.texel_center_uv;
    m.semi_transparent = c.semi_transparent;
    m.abr = c.semi_transparent ? abr_of(c.blend) : -1;
    return m;
}

// A game model's triangles as an editable mesh in metres, the placement's size and mirror put into the points.
mesh::Mesh mesh_of_model(const scene::CellMesh& c, double scale, bool mirror) {
    mesh::Mesh out;
    for (const scene::CellMaterial& material : c.materials) out.materials.push_back(material_of(material));
    std::map<std::array<long long, 3>, int> known;
    std::vector<int> point_of(c.vertices.size(), 0);
    for (std::size_t i = 0; i < c.vertices.size(); ++i) {
        const scene::CellVertex& v = c.vertices[i];
        const mesh::Vec3 p{(mirror ? -1.0 : 1.0) * v.x / kUnitsPerMetre * scale, v.y / kUnitsPerMetre * scale,
                           v.z / kUnitsPerMetre * scale};
        const std::array<long long, 3> cell{std::llround(p[0] * 4096.0), std::llround(p[1] * 4096.0),
                                            std::llround(p[2] * 4096.0)};
        const auto [slot, fresh] = known.emplace(cell, static_cast<int>(out.points.size()));
        if (fresh) out.points.push_back(p);
        point_of[i] = slot->second;
    }
    for (const scene::CellRange& range : c.ranges) {
        for (std::uint32_t i = range.first; i + 2 < range.first + range.count; i += 3) {
            mesh::Face f;
            std::uint32_t corner[3] = {c.indices[i], c.indices[i + 1], c.indices[i + 2]};
            if (mirror) std::swap(corner[1], corner[2]);
            for (const std::uint32_t index : corner) {
                f.v.push_back(point_of[index]);
                f.uv.push_back({c.vertices[index].u, c.vertices[index].v});
            }
            if (f.v[0] == f.v[1] || f.v[1] == f.v[2] || f.v[0] == f.v[2]) continue;
            f.material = range.material;
            out.faces.push_back(std::move(f));
        }
    }
    return out;
}

// --- selection ---

std::set<int> selected_points(const mesh::Mesh& m) {
    const State& s = state();
    switch (s.element) {
        case Element::Vertex:
            return s.points;
        case Element::Edge:
            return mesh::points_of_edges({s.edges.begin(), s.edges.end()});
        case Element::Face:
            return mesh::points_of_faces(m, {s.faces.begin(), s.faces.end()});
        default:
            return {};
    }
}

std::vector<int> selected_faces() { return {state().faces.begin(), state().faces.end()}; }

void clear_selection() {
    State& s = state();
    s.points.clear();
    s.faces.clear();
    s.edges.clear();
}

// After a change of the mesh's shape: what no longer exists leaves the selection.
void trim_selection(const mesh::Mesh& m) {
    State& s = state();
    const int points = static_cast<int>(m.points.size()), faces = static_cast<int>(m.faces.size());
    std::erase_if(s.points, [points](int p) { return p < 0 || p >= points; });
    std::erase_if(s.faces, [faces](int f) { return f < 0 || f >= faces; });
    const std::vector<mesh::Edge> all = mesh::edges(m);
    const std::set<mesh::Edge> present(all.begin(), all.end());
    std::erase_if(s.edges, [&present](const mesh::Edge& e) { return present.count(e) == 0; });
}

template <typename T>
void pick_into(std::set<T>& set, const std::optional<T>& what) {
    const ImGuiIO& io = ImGui::GetIO();
    if (!io.KeyShift && !io.KeyCtrl) set.clear();
    if (!what) return;
    if (io.KeyCtrl) {
        set.erase(*what);
    } else if (io.KeyShift && set.count(*what) != 0) {
        set.erase(*what);
    } else {
        set.insert(*what);
    }
}

float pointer_distance(const me::Vec3& world) {
    float x = 0, y = 0;
    if (!project(v3(world), &x, &y)) return 1e9f;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    return std::hypot(x - mouse.x, y - mouse.y);
}

float pointer_distance_to_segment(const me::Vec3& a, const me::Vec3& b) {
    float ax = 0, ay = 0, bx = 0, by = 0;
    if (!project(v3(a), &ax, &ay) || !project(v3(b), &bx, &by)) return 1e9f;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    const float t = len2 > 1e-6f ? std::clamp(((mouse.x - ax) * dx + (mouse.y - ay) * dy) / len2, 0.0f, 1.0f) : 0.0f;
    return std::hypot(ax + dx * t - mouse.x, ay + dy * t - mouse.y);
}

// What of a mesh the camera sees: the faces turned to it with their points and edges. A part of faces turned away
// is not drawn (the mesh is looked into through them), so it is not shown and not picked either; `all` (the mesh
// shows through itself) takes everything.
struct Seen {
    std::vector<char> faces, points;
    std::set<mesh::Edge> edges;
    bool all = false;
};

const Seen& seen_parts(const mesh::Mesh& m, const Space& space) {
    static Seen seen;
    static int frame = -1;
    static const mesh::Mesh* of = nullptr;
    if (frame == ImGui::GetFrameCount() && of == &m) return seen;
    frame = ImGui::GetFrameCount();
    of = &m;
    seen.all = state().layers.mesh_through;
    seen.faces.assign(m.faces.size(), 1);
    seen.points.assign(m.points.size(), 1);
    seen.edges.clear();
    if (seen.all) return seen;
    std::fill(seen.points.begin(), seen.points.end(), 0);
    const me::Vec3 eye = to_local(space, a3(camera_position()));
    const bool backs = backs_shown(state().edit_key);
    for (std::size_t f = 0; f < m.faces.size(); ++f) {
        const mesh::Face& face = m.faces[f];
        const bool front = backs || face.double_sided || face.v.empty() ||
                           dot(mesh::face_normal(m, static_cast<int>(f)),
                               sub(eye, m.points[static_cast<std::size_t>(face.v[0])])) > 0.0;
        seen.faces[f] = front ? 1 : 0;
        if (!front) continue;
        for (std::size_t i = 0; i < face.v.size(); ++i) {
            seen.points[static_cast<std::size_t>(face.v[i])] = 1;
            seen.edges.insert(mesh::edge_of(face.v[i], face.v[(i + 1) % face.v.size()]));
        }
    }
    return seen;
}

// Not behind a surface of the picture (the depth picture; nothing is hidden while the mesh shows through itself).
bool in_sight(const Seen& seen, const me::Vec3& world) { return seen.all || !point_hidden(v3(world)); }

std::optional<int> point_under_pointer(const mesh::Mesh& m, const Space& space, float pixels) {
    std::optional<int> best;
    float nearest = pixels * ui_scale();
    const Seen& seen = seen_parts(m, space);
    for (std::size_t i = 0; i < m.points.size(); ++i) {
        if (seen.points[i] == 0) continue;
        if (const float far = pointer_distance(to_world(space, m.points[i]));
            far < nearest && in_sight(seen, to_world(space, m.points[i]))) {
            nearest = far;
            best = static_cast<int>(i);
        }
    }
    return best;
}

std::optional<mesh::Edge> edge_under_pointer(const mesh::Mesh& m, const Space& space, float pixels) {
    std::optional<mesh::Edge> best;
    float nearest = pixels * ui_scale();
    const Seen& seen = seen_parts(m, space);
    for (const mesh::Edge& e : mesh::edges(m)) {
        if (!seen.all && seen.edges.count(e) == 0) continue;
        const me::Vec3 a = to_world(space, m.points[static_cast<std::size_t>(e.first)]);
        const me::Vec3 b = to_world(space, m.points[static_cast<std::size_t>(e.second)]);
        const float far = pointer_distance_to_segment(a, b);
        // Its middle or an end in sight: an edge half behind a table is still taken by its visible half.
        if (far < nearest && (in_sight(seen, mul(add(a, b), 0.5)) || in_sight(seen, add(mul(a, 0.9), mul(b, 0.1))) ||
                              in_sight(seen, add(mul(a, 0.1), mul(b, 0.9))))) {
            nearest = far;
            best = e;
        }
    }
    return best;
}

// The face of a session the ray meets, and how far along the ray (metres of the world).
std::optional<mesh::RayHit> face_on_ray(const mesh::Mesh& m, const Space& space, const me::Vec3& origin,
                                        const me::Vec3& dir) {
    std::optional<mesh::RayHit> hit = mesh::ray_faces(m, to_local(space, origin), dir_to_local(space, dir));
    return hit;
}

struct SessionHit {
    std::string key;
    int face = -1;
    double t = 1e30;
};

// The nearest face of any editable mesh placed on the map.
SessionHit sessions_on_ray(const me::Vec3& origin, const me::Vec3& dir) {
    SessionHit best;
    if (doc() == nullptr) return best;
    for (const me::Item& it : doc()->items()) {
        if (it.kind != me::Kind::Model || it.source.file.empty()) continue;
        if (!layer_shows(it) && it.key != state().edit_key) continue;
        MeshSession* m = session_for_file(it.source.file);
        Space space;
        if (m == nullptr || !space_of(it.key, &space)) continue;
        if (const auto hit = face_on_ray(m->history.mesh(), space, origin, dir); hit && hit->t < best.t)
            best = {it.key, hit->face, hit->t};
    }
    return best;
}

// --- the brush ---

void brush_size(Brush& b) {
    const std::shared_ptr<const scene::SceneTexture> t =
        b.material.texture.empty() ? nullptr : scene::find_texture(b.material.texture, b.material.palette);
    if (t && t->width > 0 && t->height > 0) {
        b.width = t->width;
        b.height = t->height;
        // An upscaled picture (the ones with a mip chain) has more pixels than the texels the coordinates count in.
        if (const auto own = t->mipmapped ? scene::picture_size(b.material.texture) : std::pair<int, int>{};
            own.first > 0 && own.second > 0) {
            b.width = own.first;
            b.height = own.second;
        }
    }
}

struct GameHit {
    double t = 1e30;
    mesh::Material material;
    mesh::Uv lo{0, 0}, hi{1, 1};
    double uv_area = 0.0, world_area = 0.0;
    bool found = false;
};

// The triangle of the game's cells the ray meets first.
GameHit game_on_ray(const me::Vec3& o, const me::Vec3& d) {
    GameHit best;
    for (const scene::CellRef& ref : scene::placed_cells()) {
        const std::shared_ptr<const scene::CellMesh> cell = scene::find_cell(ref.stem);
        if (!cell) continue;
        const me::Vec3 corner{ref.cell_x * kCellMetres, 0.0, ref.cell_z * kCellMetres};
        const me::Vec3 local = sub(o, corner);
        for (const scene::CellRange& range : cell->ranges) {
            for (std::uint32_t i = range.first; i + 2 < range.first + range.count; i += 3) {
                const scene::CellVertex* v[3] = {&cell->vertices[cell->indices[i]],
                                                 &cell->vertices[cell->indices[i + 1]],
                                                 &cell->vertices[cell->indices[i + 2]]};
                me::Vec3 p[3];
                for (int k = 0; k < 3; ++k)
                    p[k] = {v[k]->x / kUnitsPerMetre, v[k]->y / kUnitsPerMetre, v[k]->z / kUnitsPerMetre};
                const me::Vec3 e1 = sub(p[1], p[0]), e2 = sub(p[2], p[0]), h = cross(d, e2);
                const double det = dot(e1, h);
                if (std::abs(det) < 1e-12) continue;
                const me::Vec3 s = sub(local, p[0]);
                const double u = dot(s, h) / det;
                if (u < 0.0 || u > 1.0) continue;
                const me::Vec3 q = cross(s, e1);
                const double w = dot(d, q) / det;
                if (w < 0.0 || u + w > 1.0) continue;
                const double t = dot(e2, q) / det;
                if (t <= 1e-4 || t >= best.t) continue;
                best.t = t;
                best.found = true;
                best.material = material_of(cell->materials[static_cast<std::size_t>(range.material)]);
                best.lo = {1e30, 1e30};
                best.hi = {-1e30, -1e30};
                for (int k = 0; k < 3; ++k) {
                    best.lo = {std::min<double>(best.lo[0], v[k]->u), std::min<double>(best.lo[1], v[k]->v)};
                    best.hi = {std::max<double>(best.hi[0], v[k]->u), std::max<double>(best.hi[1], v[k]->v)};
                }
                best.uv_area =
                    std::abs((v[1]->u - v[0]->u) * (v[2]->v - v[0]->v) - (v[2]->u - v[0]->u) * (v[1]->v - v[0]->v)) *
                    0.5;
                best.world_area = length(cross(e1, e2)) * 0.5;
            }
        }
    }
    return best;
}

void lay_brush(mesh::Mesh& m, const std::vector<int>& faces) {
    const State& s = state();
    mesh::Material material = s.brush.material;
    // A picture laid edge to edge repeats, which the game's own pages (one part of a page a face) never do.
    if (s.paint_tiles) material.texel_center = false;
    const int index = mesh::material_index(m, material);
    mesh::set_material(m, faces, index);
    if (s.paint_tiles) {
        mesh::uv_planar(m, faces, s.brush.density, s.brush.width, s.brush.height);
    } else {
        mesh::Uv lo, hi;
        uv_brush_part(&lo, &hi);
        for (const int f : faces) mesh::uv_fit(m, f, lo, hi);
    }
}

// --- making ---

// The mesh the making tools add to: the one being edited, or a new one placed at `at`.
MeshSession* target_mesh(const me::Vec3& at, Space* space) {
    State& s = state();
    if (MeshSession* open = edit_session(); open != nullptr && space_of(s.edit_key, space)) return open;
    const Result<std::string> made = new_mesh(at, s_num.name);
    if (!made) {
        tell_failed(made.error());
        return nullptr;
    }
    (void)edit_mesh(made.value(), Element::Face);
    return space_of(s.edit_key, space) ? edit_session() : nullptr;
}

// New faces look at the camera: whoever draws a polygon sees it.
void face_camera(mesh::Mesh& m, const Space& space, const std::vector<int>& faces) {
    const me::Vec3 eye = a3(camera_position());
    std::vector<int> away;
    for (const int f : faces) {
        const me::Vec3 centre = to_world(space, mesh::face_centre(m, f));
        const me::Vec3 normal = frame_turn(space.frame, mesh::face_normal(m, f));
        if (dot(normal, sub(eye, centre)) < 0.0) away.push_back(f);
    }
    mesh::flip(m, away);
}

void select_faces(const std::vector<int>& faces) {
    State& s = state();
    clear_selection();
    s.element = Element::Face;
    s.faces.insert(faces.begin(), faces.end());
}

void texture_new_faces(mesh::Mesh& m, const std::vector<int>& faces) {
    if (state().brush.taken) lay_brush(m, faces);
}

std::vector<int> faces_from(const mesh::Mesh& m, std::size_t first) {
    std::vector<int> out;
    for (std::size_t i = first; i < m.faces.size(); ++i) out.push_back(static_cast<int>(i));
    return out;
}

// One of the tools that add a shape, at the clicked points (world).
void add_shape(Tool tool, const std::vector<me::Vec3>& world) {
    State& s = state();
    if (world.empty()) return;
    Space space;
    MeshSession* session = target_mesh(world[0], &space);
    if (session == nullptr) return;
    std::vector<mesh::Vec3> local;
    for (const me::Vec3& p : world) local.push_back(to_local(space, p));
    const char* label = tool == Tool::DrawPolygon ? "polygon"
                        : tool == Tool::AddQuad   ? "quad"
                        : tool == Tool::AddBox    ? "box"
                        : tool == Tool::AddPlane  ? "plane"
                        : tool == Tool::AddStairs ? "stairs"
                                                  : "wall strip";
    mesh::Mesh& m = session->history.edit(label);
    const std::size_t faces_before = m.faces.size(), points_before = m.points.size();
    const double* size = s.primitive_size;
    bool ok = true;
    switch (tool) {
        case Tool::DrawPolygon:
            if (const Result<int> made = mesh::add_polygon(m, local, -1, 0.005); !made) {
                tell_failed(made.error());
                ok = false;
            }
            break;
        case Tool::AddQuad:
            (void)mesh::add_quad(m, local[0], size[0], size[2]);
            break;
        case Tool::AddBox:
            (void)mesh::add_box(m, local[0], size[0], size[1], size[2]);
            break;
        case Tool::AddPlane:
            if (local.size() < 2 || length(sub(local[1], local[0])) < 1e-4) {
                ok = false;
            } else {
                (void)mesh::add_plane(m, local[0], local[1], size[1]);
            }
            break;
        case Tool::AddStairs: {
            const int steps = std::clamp(s.stairs_steps, 1, 64);
            (void)mesh::add_stairs(m, local[0], size[0], size[2] / steps, size[1] / steps, steps);
            // They rise away from the camera, along the nearer of the mesh's level axes.
            const me::Vec3 ahead = frame_turn_back(space.frame, sub(world[0], a3(camera_position())));
            const bool along_x = std::abs(ahead[0]) > std::abs(ahead[2]);
            const double dx = along_x ? (ahead[0] < 0 ? -1.0 : 1.0) : 0.0,
                         dz = along_x ? 0.0 : (ahead[2] < 0 ? -1.0 : 1.0);
            std::set<int> made;
            for (std::size_t i = points_before; i < m.points.size(); ++i) made.insert(static_cast<int>(i));
            mesh::transform(m, made, {dz, 0, dx, 0, 1, 0, -dx, 0, dz}, local[0]);
            break;
        }
        case Tool::AddWallStrip:
            if (local.size() < 2) {
                ok = false;
            } else {
                (void)mesh::add_wall_strip(m, local, size[1]);
            }
            break;
        default:
            ok = false;
            break;
    }
    if (!ok || m.faces.size() == faces_before) {
        session->history.cancel();
        return;
    }
    const std::vector<int> made = faces_from(m, faces_before);
    if (tool == Tool::DrawPolygon || tool == Tool::AddPlane || tool == Tool::AddWallStrip) face_camera(m, space, made);
    texture_new_faces(m, made);
    select_faces(made);
    s.status = std::string("added a ") + label;
}

// The point a making tool takes from a click: a point of the mesh under the pointer, else the clicked place on the
// grid.
std::optional<me::Vec3> click_point(const Pick& pick) {
    State& s = state();
    Space space;
    if (const MeshSession* m = edit_session(); m != nullptr && space_of(s.edit_key, &space)) {
        if (const auto near = point_under_pointer(m->history.mesh(), space, 10.0f))
            return to_world(space, m->history.mesh().points[static_cast<std::size_t>(*near)]);
    }
    for (const me::Vec3& p : s.pending)
        if (pointer_distance(p) < 10.0f * ui_scale()) return p;
    if (pick.hit) return me::Vec3{snap_length(pick.point.x), pick.point.y, snap_length(pick.point.z)};
    const double level = !s.pending.empty() ? s.pending.back()[1] : (last_pick().hit ? last_pick().point.y : 0.0);
    if (const std::optional<me::Vec3> at = pointer_on_level(level))
        return me::Vec3{snap_length((*at)[0]), level, snap_length((*at)[2])};
    return std::nullopt;
}

void finish_pending() {
    State& s = state();
    const std::vector<me::Vec3> points = std::exchange(s.pending, {});
    switch (s.tool) {
        case Tool::DrawPolygon:
            if (points.size() >= 3) {
                add_shape(Tool::DrawPolygon, points);
            } else {
                s.status = "a polygon needs three corners";
            }
            break;
        case Tool::AddWallStrip:
            if (points.size() >= 2) add_shape(Tool::AddWallStrip, points);
            break;
        case Tool::CollisionFloor:
            floor_finish(points);
            break;
        case Tool::CollisionWall: {
            if (wall_extend_take(points)) break;
            if (points.size() < 2 || doc() == nullptr) break;
            std::vector<me::Point> line;
            double foot = points[0][1];
            for (const me::Vec3& p : points) {
                line.push_back({p[0], p[2]});
                foot = std::min(foot, p[1]);
            }
            const Result<std::string> added = doc()->add_wall(line, foot - kWallHeight);
            if (added) select({added.value()});
            tell(static_cast<bool>(added), added ? "added " + added.value() : added.error());
            break;
        }
        default:
            break;
    }
}

// --- changing ---

struct Open {
    MeshSession* session = nullptr;
    Space space;
};

std::optional<Open> open_mesh() {
    Open o;
    o.session = edit_session();
    if (o.session == nullptr || !space_of(state().edit_key, &o.space)) return std::nullopt;
    return o;
}

me::Vec3 selection_pivot(const mesh::Mesh& m, const Space& space, const std::set<int>& points) {
    me::Vec3 sum{};
    for (const int p : points) sum = add(sum, m.points[static_cast<std::size_t>(p)]);
    return to_world(space, mul(sum, points.empty() ? 0.0 : 1.0 / static_cast<double>(points.size())));
}

// A matrix of the world, about a point of the world, as one of the mesh's own space.
void transform_world(mesh::Mesh& m, const Space& space, const std::set<int>& points, const std::array<double, 9>& world,
                     const me::Vec3& pivot) {
    const auto& r = space.frame.rotation;
    std::array<double, 9> wr{}, local{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k)
                wr[static_cast<std::size_t>(i * 3 + j)] +=
                    world[static_cast<std::size_t>(i * 3 + k)] * r[static_cast<std::size_t>(k * 3 + j)];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k)
                local[static_cast<std::size_t>(i * 3 + j)] +=
                    r[static_cast<std::size_t>(k * 3 + i)] * wr[static_cast<std::size_t>(k * 3 + j)];
    mesh::transform(m, points, local, to_local(space, pivot));
}

std::array<double, 9> turn_about(const me::Vec3& axis, double degrees) {
    const double a = degrees * kPi / 180.0, c = std::cos(a), s = std::sin(a), t = 1.0 - c;
    const double x = axis[0], y = axis[1], z = axis[2];
    return {t * x * x + c,     t * x * y - s * z, t * x * z + s * y, t * x * y + s * z, t * y * y + c,
            t * y * z - s * x, t * x * z - s * y, t * y * z + s * x, t * z * z + c};
}

std::optional<me::Vec3> pointer_on_plane(const me::Vec3& point, const me::Vec3& normal) {
    Vec3 o, dir;
    if (!pointer_ray(&o, &dir)) return std::nullopt;
    const double along = dot(a3(dir), normal);
    if (std::abs(along) < 1e-6) return std::nullopt;
    const double t = dot(sub(point, a3(o)), normal) / along;
    if (t <= 0.0) return std::nullopt;
    return add(a3(o), mul(a3(dir), t));
}

// The two directions a ring about `axis` is drawn and measured in.
void ring_basis(const me::Vec3& axis, me::Vec3* u, me::Vec3* v) {
    *u = std::abs(axis[1]) > 0.9 ? me::Vec3{1, 0, 0} : unit(cross({0, 1, 0}, axis));
    *v = cross(axis, *u);
}

// The direction faces are pushed out in: the mean of their normals, in the world; up for edges.
me::Vec3 extrude_direction(const mesh::Mesh& m, const Space& space) {
    const State& s = state();
    if (s.element != Element::Face || s.faces.empty()) return {0, -1, 0};
    me::Vec3 sum{};
    for (const int f : s.faces) sum = add(sum, mesh::face_normal(m, f));
    const me::Vec3 world = unit(frame_turn(space.frame, sum));
    return length(world) < 0.5 ? me::Vec3{0, -1, 0} : world;
}

// Pushes the selection out on new points, without moving it yet; the points to move.
std::set<int> begin_extrude(mesh::Mesh& m) {
    State& s = state();
    if (s.element == Element::Face && !s.faces.empty()) {
        (void)mesh::extrude_faces(m, selected_faces(), {0, 0, 0});
        return mesh::points_of_faces(m, selected_faces());
    }
    if (s.element == Element::Edge && !s.edges.empty()) {
        std::vector<mesh::Edge> moved;
        (void)mesh::extrude_edges(m, {s.edges.begin(), s.edges.end()}, {0, 0, 0}, &moved);
        s.edges = {moved.begin(), moved.end()};
        return mesh::points_of_edges(moved);
    }
    return {};
}

void start_drag(MeshDrag::Kind kind, const me::Vec3& pivot) {
    s_drag = MeshDrag{};
    s_drag.kind = kind;
    s_drag.pivot = pivot;
    s_drag.gesture = ++s_gestures;
    s_drag.mouse_x = ImGui::GetIO().MousePos.x;
    s_drag.mouse_y = ImGui::GetIO().MousePos.y;
}

// --- the picture moved by hand ---

struct UvDrag {
    bool on = false;
    int mode = 0;  // 0 slide, 1 turn, 2 size
    int gesture = 0;
    int face = -1;
    mesh::Uv start_uv{};
    ImVec2 mouse{};
    std::map<int, mesh::Face> before;  // the faces as the drag found them
    int width = 256, height = 256;
};
UvDrag s_uv;

}  // namespace

void picture_size_of(const mesh::Mesh& m, int face, int* width, int* height) {
    *width = *height = 256;
    if (face < 0 || face >= static_cast<int>(m.faces.size())) return;
    const int material = m.faces[static_cast<std::size_t>(face)].material;
    if (material < 0 || material >= static_cast<int>(m.materials.size())) return;
    Brush of;
    of.material = m.materials[static_cast<std::size_t>(material)];
    brush_size(of);
    *width = of.width;
    *height = of.height;
}

int next_mesh_gesture() { return ++s_gestures; }

bool uv_snaps() {
    const ImGuiIO& io = ImGui::GetIO();
    return uv_shared().snap != (ImGui::IsKeyDown(ImGuiKey_V) && !io.WantTextInput);
}

namespace {

// The picture's point under a point of the face's plane, by the coordinates `uv` of its corners.
std::optional<mesh::Uv> uv_under(const mesh::Mesh& m, const Space& space, int face, const std::vector<mesh::Uv>& uv,
                                 const me::Vec3& world) {
    const mesh::Face& f = m.faces[static_cast<std::size_t>(face)];
    if (f.v.size() < 3 || uv.size() != f.v.size()) return std::nullopt;
    const me::Vec3 p0 = to_world(space, m.points[static_cast<std::size_t>(f.v[0])]);
    for (std::size_t i = 1; i + 1 < f.v.size(); ++i) {
        const me::Vec3 e1 = sub(to_world(space, m.points[static_cast<std::size_t>(f.v[i])]), p0);
        const me::Vec3 e2 = sub(to_world(space, m.points[static_cast<std::size_t>(f.v[i + 1])]), p0);
        const double d11 = dot(e1, e1), d12 = dot(e1, e2), d22 = dot(e2, e2), det = d11 * d22 - d12 * d12;
        if (det < 1e-14) continue;
        const me::Vec3 x = sub(world, p0);
        const double a = (dot(x, e1) * d22 - dot(x, e2) * d12) / det, b = (dot(x, e2) * d11 - dot(x, e1) * d12) / det;
        return mesh::Uv{uv[0][0] + a * (uv[i][0] - uv[0][0]) + b * (uv[i + 1][0] - uv[0][0]),
                        uv[0][1] + a * (uv[i][1] - uv[0][1]) + b * (uv[i + 1][1] - uv[0][1])};
    }
    return std::nullopt;
}

std::optional<me::Vec3> pointer_on_face(const mesh::Mesh& m, const Space& space, int face) {
    const mesh::Face& f = m.faces[static_cast<std::size_t>(face)];
    const me::Vec3 p0 = to_world(space, m.points[static_cast<std::size_t>(f.v[0])]);
    const me::Vec3 normal = unit(frame_turn(space.frame, mesh::face_normal(m, face)));
    if (length(normal) < 0.5) return std::nullopt;
    return pointer_on_plane(p0, normal);
}

mesh::Uv faces_middle(const mesh::Mesh& m, const std::vector<int>& faces) {
    mesh::Uv lo, hi;
    mesh::uv_box(m, faces, &lo, &hi);
    return {(lo[0] + hi[0]) * 0.5, (lo[1] + hi[1]) * 0.5};
}

void uv_drag_begin(MeshSession& session, int face, const mesh::Uv& start_uv) {
    const State& s = state();
    const ImGuiIO& io = ImGui::GetIO();
    const mesh::Mesh& now = session.history.mesh();
    s_uv = UvDrag{};
    s_uv.on = true;
    s_uv.mode = io.KeyShift ? 1 : io.KeyCtrl ? 2 : 0;
    s_uv.gesture = ++s_gestures;
    s_uv.face = face;
    s_uv.start_uv = start_uv;
    s_uv.mouse = io.MousePos;
    for (const int f : s.faces)
        if (f >= 0 && f < static_cast<int>(now.faces.size())) s_uv.before[f] = now.faces[static_cast<std::size_t>(f)];
    picture_size_of(now, face, &s_uv.width, &s_uv.height);
    uv_shared().active = face;
}

// One step of the drag: the faces are put back as it found them and moved by the whole of it, so a drag is one
// change however long it lasts.
void uv_drag_apply(MeshSession& session, mesh::Uv shift) {
    State& s = state();
    const ImGuiIO& io = ImGui::GetIO();
    double degrees = 0.0, scale = 1.0;
    const double dx = static_cast<double>(io.MousePos.x - s_uv.mouse.x) / ui_scale();
    static const char* const kLabels[] = {"slide the picture", "turn the picture", "size the picture"};
    char said[160];
    if (s_uv.mode == 0) {
        if (uv_snaps()) {
            const double step = std::max(1, uv_shared().step);
            shift = {std::round(shift[0] * s_uv.width / step) * step / s_uv.width,
                     std::round(shift[1] * s_uv.height / step) * step / s_uv.height};
        }
        std::snprintf(said, sizeof(said), "picture moved %.2f, %.2f texels", shift[0] * s_uv.width,
                      shift[1] * s_uv.height);
    } else if (s_uv.mode == 1) {
        shift = {0, 0};
        degrees = dx * 0.5;
        if (uv_snaps()) degrees = me::snapped(degrees, s.angle_step);
        std::snprintf(said, sizeof(said), "picture turned %.1f degrees", degrees);
    } else {
        shift = {0, 0};
        scale = std::exp(dx / 200.0);
        if (uv_snaps()) scale = std::max(0.05, me::snapped(scale, 0.05));
        std::snprintf(said, sizeof(said), "picture sized %.2f times", scale);
    }
    mesh::Mesh& m = session.history.edit(kLabels[s_uv.mode], s_uv.gesture);
    std::vector<int> faces;
    for (const auto& [f, face] : s_uv.before) {
        if (f >= static_cast<int>(m.faces.size())) continue;
        m.faces[static_cast<std::size_t>(f)] = face;
        faces.push_back(f);
    }
    // On the face a larger picture is a smaller step of its coordinates.
    mesh::uv_affine(m, faces, shift, degrees, s_uv.mode == 2 ? 1.0 / scale : 1.0, s_uv.start_uv, s_uv.width,
                    s_uv.height);
    s.status = said;
    if (uv_settle(m, faces) != 0) s.status += "; past its edge the picture repeats";
}

// The Uv tool on the faces themselves; true: the pointer is its own.
bool uv_tool(Draw3D& d, const Open& open) {
    State& s = state();
    const ImGuiIO& io = ImGui::GetIO();
    const mesh::Mesh& now = open.session->history.mesh();
    if (s_uv.on && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) s_uv.on = false;
    if (uv_view_busy()) return true;
    if (!s_uv.on && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse && !io.KeyAlt) {
        Vec3 o, dir;
        if (!pointer_ray(&o, &dir)) return true;
        const auto hit = face_on_ray(now, open.space, a3(o), a3(dir));
        if (!hit) {
            s.status = "move the picture: press on a face of the open mesh";
            return true;
        }
        // A face that is not selected becomes the selection: the tool works on what it is pressed on.
        if (s.faces.count(hit->face) == 0) {
            s.element = Element::Face;
            s.points.clear();
            s.edges.clear();
            s.faces = {hit->face};
        }
        const std::optional<me::Vec3> at = pointer_on_face(now, open.space, hit->face);
        const std::optional<mesh::Uv> uv =
            at ? uv_under(now, open.space, hit->face, now.faces[static_cast<std::size_t>(hit->face)].uv, *at)
               : std::nullopt;
        if (uv) uv_drag_begin(*open.session, hit->face, *uv);
    } else if (s_uv.on) {
        const auto before = s_uv.before.find(s_uv.face);
        const std::optional<me::Vec3> at = pointer_on_face(now, open.space, s_uv.face);
        if (before != s_uv.before.end() && at) {
            // The texel that was under the pointer stays under it.
            if (const std::optional<mesh::Uv> uv = uv_under(now, open.space, s_uv.face, before->second.uv, *at))
                uv_drag_apply(*open.session, {s_uv.start_uv[0] - (*uv)[0], s_uv.start_uv[1] - (*uv)[1]});
            d.knob(v3(*at), 5.0f, kSelected);
        }
    }
    if (!io.WantTextInput && !io.KeyCtrl && !s.faces.empty() && !list_holds_keys()) {
        // The arrow keys: a texel, with Shift eight.
        const double step = io.KeyShift ? 8.0 : 1.0;
        mesh::Uv by{0, 0};
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) by[0] -= step;
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) by[0] += step;
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) by[1] -= step;
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) by[1] += step;
        if (by[0] != 0.0 || by[1] != 0.0) {
            const Result<std::string> done = uv_move(s.edit_key, {}, by, 0.0, 1.0, std::nullopt);
            tell(static_cast<bool>(done), done ? done.value() : done.error());
        }
    }
    return s_uv.on || !io.WantCaptureMouse;
}

// The moved point nearest to the pointer: the one a snap puts on its target.
void take_grab(const mesh::Mesh& m, const Space& space, const std::set<int>& points, float within) {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    float best = within;
    for (const int p : points) {
        const me::Vec3 at = to_world(space, m.points[static_cast<std::size_t>(p)]);
        float x = 0, y = 0;
        if (!project(v3(at), &x, &y)) continue;
        const float far = std::hypot(x - mouse.x, y - mouse.y);
        if (far >= best) continue;
        best = far;
        s_drag.grab = at;
        s_drag.grab_point = p;
    }
}

// What the pointer finds for the drag's grabbed point, marked; nothing: the grid's step is used.
std::optional<SnapHit> drag_snap(Draw3D& d, const std::set<int>& moved, const me::Vec3& total) {
    const State& s = state();
    s_drag.on_own_point = false;
    if (!s_drag.grab || !geometry_snap_on()) return std::nullopt;
    SnapSkip skip;
    skip.mesh_key = s.edit_key;
    skip.points = &moved;
    std::optional<SnapHit> hit = snap_under_pointer(skip);
    if (!hit && (s.snap_vertex || !(s.snap_edge || s.snap_face))) {
        // An arrow holds the pointer away from the point it moves: the point itself coming near a corner of another
        // thing (as near on the screen as the pointer has to be) goes onto it too.
        const me::Vec3 at = add(*s_drag.grab, total);
        float x = 0, y = 0, pixels = 0;
        if (project(v3(at), &x, &y)) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                me::Vec3 aside = at;
                aside[axis] += 0.1;
                float ax = 0, ay = 0;
                if (project(v3(aside), &ax, &ay)) pixels = std::max(pixels, std::hypot(ax - x, ay - y));
            }
            const float radius = static_cast<float>(s.snap_pixels) * ui_scale();
            if (pixels > 2.0f) hit = nearest_vertex(at, std::min(0.5, 0.1 / pixels * radius), skip);
            // In the picture as well: a point behind the view or far in depth is not where the eye sees it.
            float hx = 0, hy = 0;
            if (hit && (!project(v3(hit->point), &hx, &hy) || std::hypot(hx - x, hy - y) > radius)) hit.reset();
        }
    }
    if (!hit) return std::nullopt;
    draw_snap_marker(d, *hit);
    s_drag.on_own_point = hit->kind == 1 && hit->of == state().edit_key;
    return hit;
}

// The handles of the selected parts; true while one is held.
void click_through_selected(const mesh::Mesh& m, const Space& space);

bool gizmo(Draw3D& d, const Open& open) {
    State& s = state();
    const ImGuiIO& io = ImGui::GetIO();
    const mesh::Mesh& now = open.session->history.mesh();
    const std::set<int> points = selected_points(now);
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (s_drag.kind != MeshDrag::None && s_drag.on_own_point && s.snap_weld) {
            const int gone = mesh::weld(open.session->history.edit("weld"), 1e-6);
            s.points.clear();
            s.edges.clear();
            s.faces.clear();
            s.status = "welded: " + std::to_string(gone) + " point" + (gone == 1 ? "" : "s") + " fewer";
        } else if (s_drag.kind == MeshDrag::Plane && length(s_drag.applied) < 1e-9 &&
                   std::hypot(io.MousePos.x - s_drag.mouse_x, io.MousePos.y - s_drag.mouse_y) < 4.0f * ui_scale()) {
            click_through_selected(now, open.space);
        }
        s_drag = MeshDrag{};
    }
    if (points.empty() || s.tool > Tool::Extrude) return false;
    const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse && !io.KeyAlt;
    const bool held = s_drag.kind != MeshDrag::None;
    const me::Vec3 pivot = held ? s_drag.pivot : selection_pivot(now, open.space, points);
    const double reach = std::max(0.3, length(sub(pivot, a3(camera_position()))) * 0.14);
    const auto grab = [&](const me::Vec3& at) {
        return click && s_drag.kind == MeshDrag::None && near_pointer(v3(at), 11.0f);
    };

    if (s.tool == Tool::Move || s.tool == Tool::Select) {
        if (s.tool == Tool::Move) {
            for (int a = 0; a < 3; ++a) {
                const me::Vec3 end = add(pivot, mul(kWorldAxes[a], reach));
                d.line(v3(pivot), v3(end), kAxis[a], 3.0f);
                d.knob(v3(end), 7.0f, kAxis[a]);
                // The ball at the end, or the shaft away from the knob of the middle.
                const me::Vec3 shaft = add(pivot, mul(kWorldAxes[a], reach * 0.25));
                if (grab(end) || (click && s_drag.kind == MeshDrag::None && !near_pointer(v3(pivot), 11.0f) &&
                                  near_pointer_line(v3(shaft), v3(end), 6.0f))) {
                    start_drag(MeshDrag::Axis, pivot);
                    s_drag.axis = a;
                    s_drag.direction = kWorldAxes[a];
                    s_drag.start = pointer_on_axis(pivot, kWorldAxes[a]).value_or(reach);
                    take_grab(now, open.space, points, 1e9f);
                }
            }
            d.knob(v3(pivot), 8.0f, kSelected);
            if (grab(pivot)) {
                start_drag(MeshDrag::Plane, pivot);
                s_drag.start_hit = pointer_on_level(pivot[1]).value_or(pivot);
                take_grab(now, open.space, points, 1e9f);
            } else if (click && s_drag.kind == MeshDrag::None && geometry_snap_on()) {
                // A selected point taken by itself: it is the one that goes to what the pointer finds.
                MeshDrag held_by;
                std::swap(held_by, s_drag);
                take_grab(now, open.space, points, 10.0f * ui_scale());
                std::swap(held_by, s_drag);
                if (held_by.grab) {
                    start_drag(MeshDrag::Plane, *held_by.grab);
                    s_drag.start_hit = pointer_on_level((*held_by.grab)[1]).value_or(*held_by.grab);
                    s_drag.grab = held_by.grab;
                    s_drag.grab_point = held_by.grab_point;
                }
            }
        }
    } else if (s.tool == Tool::Rotate) {
        const me::Vec3 axis = kWorldAxes[s_num.turn_axis];
        me::Vec3 u, v;
        ring_basis(axis, &u, &v);
        d.ring(v3(pivot), v3(u), v3(v), reach, kAxis[s_num.turn_axis], 48, 3.0f);
        const std::optional<me::Vec3> at = pointer_on_plane(pivot, axis);
        const double from = at ? length(sub(*at, pivot)) : 0.0;
        if (click && s_drag.kind == MeshDrag::None && at && from > reach * 0.8 && from < reach * 1.2) {
            start_drag(MeshDrag::Ring, pivot);
            s_drag.direction = axis;
            s_drag.start = std::atan2(dot(sub(*at, pivot), v), dot(sub(*at, pivot), u)) * 180.0 / kPi;
        }
    } else if (s.tool == Tool::Scale) {
        for (int a = 0; a < 3; ++a) {
            const me::Vec3 end = add(pivot, mul(kWorldAxes[a], reach));
            d.line(v3(pivot), v3(end), kAxis[a], 2.0f);
            d.box(v3(sub(end, {reach * 0.04, reach * 0.04, reach * 0.04})),
                  v3(add(end, {reach * 0.04, reach * 0.04, reach * 0.04})), kAxis[a], 2.0f);
            if (grab(end)) {
                start_drag(MeshDrag::ScaleAxis, pivot);
                s_drag.axis = a;
                s_drag.start = std::max(0.05, pointer_on_axis(pivot, kWorldAxes[a]).value_or(reach));
            }
        }
        d.knob(v3(pivot), 8.0f, {1, 1, 1, 1});
        if (grab(pivot)) start_drag(MeshDrag::ScaleAll, pivot);
    } else if (s.tool == Tool::Extrude) {
        const me::Vec3 out = held ? s_drag.direction : extrude_direction(now, open.space);
        const me::Vec3 end = add(pivot, mul(out, reach));
        d.line(v3(pivot), v3(end), kSelected, 3.0f);
        d.knob(v3(end), 8.0f, kSelected);
        if (grab(end)) {
            start_drag(MeshDrag::Extrude, pivot);
            s_drag.direction = out;
            s_drag.start = pointer_on_axis(pivot, out).value_or(reach);
            s_drag.points = begin_extrude(open.session->history.edit("extrude", s_drag.gesture));
        }
    }

    if (s_drag.kind == MeshDrag::None) return false;
    mesh::History& history = open.session->history;
    // Shift as a handle is taken: the faces stay and a copy of them inside the mesh is what the drag carries, the
    // copy and the drag one step.
    if (click && io.KeyShift && s_drag.kind != MeshDrag::Extrude) {
        std::vector<int> faces = selected_faces();
        if (s.element != Element::Face)
            for (std::size_t f = 0; f < now.faces.size(); ++f) {
                const std::vector<int>& v = now.faces[f].v;
                if (std::all_of(v.begin(), v.end(), [&points](int p) { return points.count(p) != 0; }))
                    faces.push_back(static_cast<int>(f));
            }
        const mesh::Mesh part = mesh::extract_faces(now, faces);
        if (part.faces.empty()) {
            s.status = "Shift drags a copy: it needs whole faces selected";
        } else {
            const std::vector<int> made = mesh::append(history.edit("duplicate and move", s_drag.gesture), part);
            const bool grabbed = s_drag.grab.has_value();
            s.element = Element::Face;
            select_faces(made);
            if (grabbed) take_grab(history.mesh(), open.space, selected_points(history.mesh()), 1e9f);
            s.status = "Shift: a copy of the faces is dragged, the original stays (one step of the undo list)";
            return true;
        }
    }
    switch (s_drag.kind) {
        case MeshDrag::Axis:
        case MeshDrag::Extrude: {
            const std::optional<double> t = pointer_on_axis(s_drag.pivot, s_drag.direction);
            if (!t) break;
            const bool extrude = s_drag.kind == MeshDrag::Extrude;
            me::Vec3 total = mul(s_drag.direction, snap_length(*t - s_drag.start));
            // Along the axis as far as the found place is: the grabbed point comes level with it.
            if (const std::optional<SnapHit> hit = drag_snap(d, extrude ? s_drag.points : points, total))
                total = mul(s_drag.direction, dot(sub(hit->point, *s_drag.grab), s_drag.direction));
            const me::Vec3 step = sub(total, s_drag.applied);
            if (length(step) < 1e-9) break;
            mesh::Mesh& moved = history.edit(extrude ? "extrude" : "move", s_drag.gesture);
            const mesh::UvKeep kept = s.keep_texture && !extrude ? mesh::uv_keep(moved, points) : mesh::UvKeep{};
            mesh::translate(moved, extrude ? s_drag.points : points, dir_to_local(open.space, step));
            mesh::uv_keep_apply(moved, kept, points);
            s_drag.applied = total;
            break;
        }
        case MeshDrag::Plane: {
            const std::optional<me::Vec3> at = pointer_on_level(s_drag.pivot[1]);
            if (!at) break;
            me::Vec3 total{snap_length((*at)[0] - s_drag.start_hit[0]), 0.0,
                           snap_length((*at)[2] - s_drag.start_hit[2])};
            const std::optional<SnapHit> hit = drag_snap(d, points, total);
            if (hit) total = sub(hit->point, *s_drag.grab);
            const me::Vec3 step = sub(total, s_drag.applied);
            if (length(step) < 1e-9) break;
            mesh::Mesh& moved = history.edit("move", s_drag.gesture);
            const mesh::UvKeep kept = s.keep_texture ? mesh::uv_keep(moved, points) : mesh::UvKeep{};
            mesh::translate(moved, points, dir_to_local(open.space, step));
            // The grabbed point is put on the place itself, not a sum of steps away from it.
            if (hit && s_drag.grab_point >= 0)
                moved.points[static_cast<std::size_t>(s_drag.grab_point)] = to_local(open.space, hit->point);
            mesh::uv_keep_apply(moved, kept, points);
            s_drag.applied = total;
            break;
        }
        case MeshDrag::Ring: {
            me::Vec3 u, v;
            ring_basis(s_drag.direction, &u, &v);
            const std::optional<me::Vec3> at = pointer_on_plane(s_drag.pivot, s_drag.direction);
            if (!at) break;
            const double angle =
                std::atan2(dot(sub(*at, s_drag.pivot), v), dot(sub(*at, s_drag.pivot), u)) * 180.0 / kPi;
            const double total = snap_angle(std::remainder(angle - s_drag.start, 360.0));
            const double step = total - s_drag.applied_turn;
            if (std::abs(step) < 1e-9) break;
            mesh::Mesh& turned = history.edit("rotate", s_drag.gesture);
            const mesh::UvKeep kept = s.keep_texture ? mesh::uv_keep(turned, points) : mesh::UvKeep{};
            transform_world(turned, open.space, points, turn_about(s_drag.direction, step), s_drag.pivot);
            mesh::uv_keep_apply(turned, kept, points);
            s_drag.applied_turn = total;
            break;
        }
        case MeshDrag::ScaleAll:
        case MeshDrag::ScaleAxis: {
            double total = 1.0;
            if (s_drag.kind == MeshDrag::ScaleAll) {
                total =
                    std::max(0.05, 1.0 + static_cast<double>(io.MousePos.x - s_drag.mouse_x) / (120.0 * ui_scale()));
            } else {
                const std::optional<double> t = pointer_on_axis(s_drag.pivot, kWorldAxes[s_drag.axis]);
                if (!t || *t < 0.02) break;
                total = *t / s_drag.start;
            }
            if (s.snap != io.KeyCtrl) total = std::max(0.05, me::snapped(total, 0.05));
            const double step = total / s_drag.applied_factor;
            if (std::abs(step - 1.0) < 1e-9) break;
            std::array<double, 9> size{step, 0, 0, 0, step, 0, 0, 0, step};
            if (s_drag.kind == MeshDrag::ScaleAxis)
                for (int a = 0; a < 3; ++a)
                    if (a != s_drag.axis) size[static_cast<std::size_t>(a * 4)] = 1.0;
            mesh::Mesh& sized = history.edit("scale", s_drag.gesture);
            const mesh::UvKeep kept = s.keep_texture ? mesh::uv_keep(sized, points) : mesh::UvKeep{};
            transform_world(sized, open.space, points, size, s_drag.pivot);
            mesh::uv_keep_apply(sized, kept, points);
            s_drag.applied_factor = total;
            break;
        }
        default:
            break;
    }
    return true;
}

// Where a click of the knife would put its point: a point of the mesh, a place on an edge or one inside a face.
struct CutSpot {
    enum class Kind { None, Point, Edge, Face } kind = Kind::None;
    int point = -1;
    mesh::Edge edge{};
    double t = 0.5;
    int face = -1;
    me::Vec3 local{};
};

CutSpot cut_spot(const Open& open) {
    State& s = state();
    const mesh::Mesh& now = open.session->history.mesh();
    CutSpot spot;
    if (const auto corner = point_under_pointer(now, open.space, 9.0f)) {
        spot.kind = CutSpot::Kind::Point;
        spot.point = *corner;
        spot.local = now.points[static_cast<std::size_t>(*corner)];
    } else if (const auto edge = edge_under_pointer(now, open.space, 9.0f)) {
        const me::Vec3 a = to_world(open.space, now.points[static_cast<std::size_t>(edge->first)]);
        const me::Vec3 b = to_world(open.space, now.points[static_cast<std::size_t>(edge->second)]);
        const double span = length(sub(b, a));
        double t = span > 1e-9 ? pointer_on_axis(a, unit(sub(b, a))).value_or(span * 0.5) / span : 0.5;
        if (s.snap != ImGui::GetIO().KeyCtrl) t = std::round(t * 4.0) / 4.0;
        spot.kind = CutSpot::Kind::Edge;
        spot.edge = *edge;
        spot.t = std::clamp(t, 0.05, 0.95);
        const me::Vec3& la = now.points[static_cast<std::size_t>(edge->first)];
        spot.local = add(la, mul(sub(now.points[static_cast<std::size_t>(edge->second)], la), spot.t));
    } else {
        Vec3 origin, dir;
        const auto hit = pointer_ray(&origin, &dir)
                             ? mesh::ray_faces(now, to_local(open.space, a3(origin)), dir_to_local(open.space, a3(dir)),
                                               !s.layers.mesh_through && !backs_shown(s.edit_key))
                             : std::nullopt;
        if (!hit) return spot;
        spot.kind = CutSpot::Kind::Face;
        spot.face = hit->face;
        spot.local = to_local(open.space, add(a3(origin), mul(a3(dir), hit->t)));
    }
    return spot;
}

// One click of the knife: a point where the pointer is and, from the click before, a cut through every face between.
void cut_at_pointer(const Open& open) {
    State& s = state();
    const CutSpot spot = cut_spot(open);
    if (spot.kind == CutSpot::Kind::None) {
        s.status = "knife: click an edge, a point or a face of the mesh";
        return;
    }
    int point = spot.point;
    mesh::Mesh* m = nullptr;
    if (spot.kind != CutSpot::Kind::Point) {
        m = &open.session->history.edit("knife");
        const Result<int> made = spot.kind == CutSpot::Kind::Edge ? mesh::split_edge(*m, spot.edge, spot.t)
                                                                  : mesh::poke_face(*m, spot.face, spot.local);
        if (!made) {
            open.session->history.cancel();
            tell_failed(made.error());
            return;
        }
        point = made.value();
        s.status = spot.kind == CutSpot::Kind::Edge ? "a point on the edge" : "a point in the face";
    }
    if (s_cut_last >= 0 && s_cut_last != point) {
        if (m == nullptr) m = &open.session->history.edit("knife");
        const int cuts = mesh::knife(*m, s_cut_last, point, to_local(open.space, a3(camera_position())));
        if (cuts > 0) s.status = "cut " + std::to_string(cuts) + (cuts == 1 ? " face" : " faces");
    }
    if (m != nullptr) s.status += ": the next click goes on from here; Enter, Esc or a right click ends the line";
    s_cut_last = point;
    clear_selection();
    s.points.insert(point);
}

Result<void> need_faces() {
    return state().faces.empty() ? Result<void>::fail("select faces first (the Faces button, then click)")
                                 : Result<void>::ok();
}

// --- the sides of a split ---

// What the last split left on either side of its line. It holds while the faces keep the points they had then: a move
// or a new picture does not touch that, a cut, a weld or an undo of the split does.
struct SplitMemory {
    std::string key;
    std::uint64_t shape = 0;
    Element element = Element::Object;
    std::vector<std::set<mesh::Edge>> edges;
    std::vector<std::set<int>> points;
    int side = -1;  // the one selected; -1: all of them
    int count() const { return static_cast<int>(element == Element::Edge ? edges.size() : points.size()); }
};
SplitMemory s_split;

// Which points the faces use, in one number.
std::uint64_t shape_of(const mesh::Mesh& m) {
    std::uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](std::uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    mix(m.points.size());
    for (const mesh::Face& f : m.faces) {
        mix(f.v.size());
        for (const int p : f.v) mix(static_cast<std::uint64_t>(p));
    }
    return h;
}

bool split_holds() {
    if (s_split.element == Element::Object || s_split.key != state().edit_key) return false;
    const MeshSession* session = edit_session();
    if (session == nullptr) return false;
    static const MeshSession* of = nullptr;
    static std::uint32_t revision = 0;
    static std::uint64_t shape = 0;
    if (of != session || revision != session->history.revision() || shape == 0) {
        of = session;
        revision = session->history.revision();
        shape = shape_of(session->history.mesh());
    }
    return shape == s_split.shape;
}

void select_split_side(int side) {
    State& s = state();
    s_split.side = side;
    clear_selection();
    s.element = s_split.element;
    if (s.element == Element::Edge) {
        s.edges = s_split.edges[static_cast<std::size_t>(side)];
    } else {
        s.points = s_split.points[static_cast<std::size_t>(side)];
    }
}

Result<void> split_selected_points(mesh::History& history) {
    using R = Result<void>;
    State& s = state();
    if (s.points.empty()) return R::fail("split: select points first (Points, 5)");
    const auto made = mesh::split_points(history.edit("split points"), s.points);
    if (made.empty()) {
        history.cancel();
        return R::fail("split: each selected point already belongs to one corner of one face");
    }
    std::set<int> copies;
    for (const auto& [point, own] : made) {
        copies.insert(own.begin(), own.end());
    }
    const mesh::Mesh& m = history.mesh();
    s_split = {s.edit_key, shape_of(m), Element::Vertex, {}, {}, -1};
    for (const mesh::Face& f : m.faces) {
        std::set<int> corners;
        for (const int p : f.v)
            if (copies.count(p) != 0) corners.insert(p);
        if (!corners.empty()) s_split.points.push_back(std::move(corners));
    }
    s.points.insert(copies.begin(), copies.end());
    s.status = "split: " + std::to_string(made.size()) + " point" + (made.size() == 1 ? "" : "s") +
               " came apart into " + std::to_string(copies.size()) +
               ", all selected; \"other side\" goes through the corners face by face";
    return R::ok();
}

Result<void> split_selected_edges(mesh::History& history) {
    using R = Result<void>;
    State& s = state();
    if (s.edges.empty()) return R::fail("split: select the edges of the line first (Edges, 6)");
    const mesh::EdgeSplit made = mesh::split_edges(history.edit("split edges"), s.edges);
    if (made.points_made == 0) history.cancel();
    if (made.sides.empty())
        return R::fail(
            "split: the line does not open: one edge inside a surface keeps both its ends. Select a longer line, or "
            "one that reaches a border or closes a loop");
    if (made.points_made == 0 && made.sides.size() < 2)
        return R::fail("split: this is a border already, nothing lies on its other side");
    s_split = {s.edit_key, shape_of(history.mesh()), Element::Edge, {}, {}, -1};
    for (const std::vector<mesh::Edge>& side : made.sides) s_split.edges.emplace_back(side.begin(), side.end());
    select_split_side(0);
    set_tool(Tool::Move);
    s.status = (made.points_made == 0 ? std::string("the line had come apart before: ") : std::string("split: ")) +
               std::to_string(made.sides.size()) + " sides, side 1 is selected";
    if (made.ends_joined != 0)
        s.status += "; " + std::to_string(made.ends_joined) + " end" + (made.ends_joined == 1 ? "" : "s") +
                    " inside the surface stay" + (made.ends_joined == 1 ? "s" : "") + " joined";
    s.status += made.sides.size() > 1 ? "; \"other side\" takes the next" : "";
    return R::ok();
}

Result<void> split_selected_faces(mesh::History& history) {
    using R = Result<void>;
    State& s = state();
    if (s.faces.empty()) return R::fail("split: select faces first (Faces, 7)");
    const auto made = mesh::detach_faces(history.edit("split faces"), s.faces);
    if (made.empty()) {
        history.cancel();
        return R::fail("split: the selected faces share no point with the others");
    }
    s.status = "split: " + std::to_string(s.faces.size()) + " face" + (s.faces.size() == 1 ? "" : "s") +
               " came off the others at " + std::to_string(made.size()) + " point" + (made.size() == 1 ? "" : "s") +
               " (\"separate\" makes a model of its own of them)";
    return R::ok();
}

// The points that lie where `p` lies and are in sight, `p` among them, in rising order; the edges the same way.
std::vector<int> points_lying_with(const mesh::Mesh& m, const Space& space, int p) {
    std::vector<int> out;
    const Seen& seen = seen_parts(m, space);
    for (std::size_t i = 0; i < m.points.size(); ++i)
        if (seen.points[i] != 0 && length(sub(m.points[i], m.points[static_cast<std::size_t>(p)])) < 1e-5)
            out.push_back(static_cast<int>(i));
    return out;
}

std::vector<mesh::Edge> edges_lying_with(const mesh::Mesh& m, const Space& space, const mesh::Edge& e) {
    std::vector<mesh::Edge> out;
    const Seen& seen = seen_parts(m, space);
    const auto near = [&m](int a, int b) {
        return length(sub(m.points[static_cast<std::size_t>(a)], m.points[static_cast<std::size_t>(b)])) < 1e-5;
    };
    for (const mesh::Edge& other : mesh::edges(m))
        if ((seen.all || seen.edges.count(other) != 0) &&
            ((near(other.first, e.first) && near(other.second, e.second)) ||
             (near(other.first, e.second) && near(other.second, e.first))))
            out.push_back(other);
    return out;
}

// Which of several parts lying in one place a click takes: with Shift one not selected yet, with Ctrl (which takes
// away) one that is, else the one after the one selected now.
template <typename T>
T click_through(const std::vector<T>& here, const std::set<T>& chosen, const T& found, const char* what) {
    if (here.size() < 2) return found;
    const ImGuiIO& io = ImGui::GetIO();
    std::size_t take = 0;
    if (io.KeyShift || io.KeyCtrl) {
        for (std::size_t i = 0; i < here.size(); ++i)
            if ((chosen.count(here[i]) != 0) == io.KeyCtrl) {
                take = i;
                break;
            }
    } else if (chosen.size() == 1) {
        for (std::size_t i = 0; i < here.size(); ++i)
            if (chosen.count(here[i]) != 0) take = (i + 1) % here.size();
    }
    state().status = std::string(what) + " " + std::to_string(take + 1) + " of " + std::to_string(here.size()) +
                     " lying here; click again for the next";
    return here[take];
}

// A click on the handle of a selected point or edge that moved nothing: the next one lying there.
void click_through_selected(const mesh::Mesh& m, const Space& space) {
    State& s = state();
    if (s.element == Element::Vertex && s.points.size() == 1) {
        s.points = {
            click_through(points_lying_with(m, space, *s.points.begin()), s.points, *s.points.begin(), "point")};
    } else if (s.element == Element::Edge && s.edges.size() == 1) {
        s.edges = {click_through(edges_lying_with(m, space, *s.edges.begin()), s.edges, *s.edges.begin(), "edge")};
    }
}

void select_part(const Pick& pick, const Open& open) {
    State& s = state();
    const mesh::Mesh& now = open.session->history.mesh();
    switch (s.element) {
        case Element::Vertex: {
            std::optional<int> at = point_under_pointer(now, open.space, 12.0f);
            if (at) at = click_through(points_lying_with(now, open.space, *at), s.points, *at, "point");
            pick_into(s.points, at);
            break;
        }
        case Element::Edge: {
            std::optional<mesh::Edge> at = edge_under_pointer(now, open.space, 9.0f);
            if (at) at = click_through(edges_lying_with(now, open.space, *at), s.edges, *at, "edge");
            pick_into(s.edges, at);
            break;
        }
        case Element::Face: {
            // The front-most face that is drawn: one turned away is looked through.
            const bool through = s.layers.mesh_through;
            auto hit =
                mesh::ray_faces(now, to_local(open.space, a3(pick.ray_origin)),
                                dir_to_local(open.space, a3(pick.ray_dir)), !through && !backs_shown(s.edit_key));
            if (hit && !through &&
                point_hidden(v3(add(a3(pick.ray_origin), mul(a3(pick.ray_dir), hit->t * 0.999 - 0.05)))))
                hit.reset();
            pick_into(s.faces, hit ? std::optional<int>(hit->face) : std::nullopt);
            break;
        }
        default:
            break;
    }
}

// --- panels ---

void list_all_pictures() {
    s_num.all.clear();
    s_num.all_listed = true;
    std::set<std::string> names;
    for (const fs::path& root : {fs::path(ShGameData_Path()), state().mod_root}) {
        std::error_code ec;
        const fs::path base = root / kTextures;
        for (fs::recursive_directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec) || it->path().extension() != ".png") continue;
            names.insert(kTextures + it->path().lexically_relative(base).generic_string());
        }
    }
    s_num.all.assign(names.begin(), names.end());
}

void choose_picture(const std::string& path, int palette) {
    State& s = state();
    Brush b;
    b.material.texture = path;
    b.material.palette = palette;
    b.material.texel_center = true;
    b.density = s.brush.density;
    b.taken = true;
    brush_size(b);
    s.brush = b;
}

}  // namespace

std::optional<me::Vec3> tool_click_point(const Pick& pick) { return click_point(pick); }

// --- map_editor_internal.h ---

void take_brush(const me::Vec3& o, const me::Vec3& d) {
    State& s = state();
    const SessionHit own = sessions_on_ray(o, d);
    const GameHit game = game_on_ray(o, d);
    Brush b;
    if (own.face >= 0 && own.t < game.t) {
        const MeshSession* m = session_of(own.key);
        const mesh::Mesh& now = m->history.mesh();
        const mesh::Face& f = now.faces[static_cast<std::size_t>(own.face)];
        if (f.material < 0) {
            s.status = "that face has no picture";
            return;
        }
        b.material = now.materials[static_cast<std::size_t>(f.material)];
        mesh::uv_bounds(now, own.face, &b.lo, &b.hi);
        brush_size(b);
        b.density = mesh::texel_density(now, own.face, b.width, b.height);
    } else if (game.found) {
        b.material = game.material;
        b.lo = game.lo;
        b.hi = game.hi;
        brush_size(b);
        b.density = game.world_area > 1e-9 ? std::sqrt(game.uv_area * b.width * b.height / game.world_area) : 64.0;
    } else {
        s.status = "nothing there to take a picture from";
        return;
    }
    if (b.density < 1.0) b.density = 64.0;
    b.taken = true;
    s.brush = b;
    char text[200];
    std::snprintf(text, sizeof(text), "brush: %s, %.0f texels a metre",
                  b.material.texture.empty() ? "(no picture)" : b.material.texture.c_str(), b.density);
    s.status = text;
    show_panel("mapedit.textures");
}

const std::vector<std::string>& picture_files() {
    if (!s_num.all_listed) list_all_pictures();
    return s_num.all;
}

void finish_shape() { finish_pending(); }

MeshSession* session_of(const std::string& key) {
    const me::Item* it = doc() != nullptr ? doc()->find(key) : nullptr;
    if (it == nullptr || it->kind != me::Kind::Model) return nullptr;
    return session_for_file(it->source.file);
}

std::shared_ptr<const WorldMesh> session_world_mesh(const std::string& key) {
    MeshSession* session = session_of(key);
    Space space;
    if (session == nullptr || !space_of(key, &space)) return nullptr;
    const mesh::Mesh& m = session->history.mesh();
    auto out = std::make_shared<WorldMesh>();
    out->points.reserve(m.points.size());
    for (const me::Vec3& p : m.points) out->points.push_back(to_world(space, p));
    for (const mesh::Face& f : m.faces) {
        for (const std::array<int, 3>& t : mesh::triangulate(m, f)) out->triangles.push_back(t);
        for (std::size_t i = 0; i < f.v.size(); ++i) out->edges.push_back({f.v[i], f.v[(i + 1) % f.v.size()]});
    }
    return out;
}

Result<std::string> match_edge(const std::string& key, const mesh::Edge& edge, const me::Vec3& a, const me::Vec3& b) {
    using R = Result<std::string>;
    MeshSession* session = session_of(key);
    Space space;
    if (session == nullptr || !space_of(key, &space)) return R::fail(key + " is not an editable mesh");
    const mesh::Mesh& now = session->history.mesh();
    const int count = static_cast<int>(now.points.size());
    if (edge.first < 0 || edge.second < 0 || edge.first >= count || edge.second >= count || edge.first == edge.second)
        return R::fail("no such edge in the mesh");
    const me::Vec3 from = to_world(space, now.points[static_cast<std::size_t>(edge.first)]);
    const me::Vec3 along = sub(to_world(space, now.points[static_cast<std::size_t>(edge.second)]), from);
    // The end of the other edge nearer in direction is where the first point goes: the smaller turn.
    const bool turned = dot(along, sub(b, a)) < 0.0;
    const me::Vec3 start = turned ? b : a, end = turned ? a : b;
    const me::Vec3 to = sub(end, start);
    if (length(along) < 1e-9 || length(to) < 1e-9) return R::fail("an edge without length");
    std::set<int> all;
    for (int i = 0; i < count; ++i) all.insert(i);
    const me::Vec3 axis = cross(unit(along), unit(to));
    const double degrees = std::atan2(length(axis), dot(unit(along), unit(to))) * 180.0 / kPi;
    mesh::Mesh& m = session->history.edit("match edge");
    if (length(axis) > 1e-9) transform_world(m, space, all, turn_about(unit(axis), degrees), from);
    mesh::translate(m, all, dir_to_local(space, sub(start, from)));
    m.points[static_cast<std::size_t>(edge.first)] = to_local(space, start);
    const bool same_length = std::abs(length(along) - length(to)) < 1e-4;
    if (same_length) m.points[static_cast<std::size_t>(edge.second)] = to_local(space, end);
    char text[200];
    std::snprintf(text, sizeof(text), "the edge lies on the other one: turned %.3f degrees, moved %.4f m%s", degrees,
                  length(sub(start, from)),
                  same_length ? "; both ends meet" : "; the edges differ in length, the first ends meet");
    return R::ok(text);
}

namespace {

// The faces an action of the picture works on: the named ones, else the selected ones.
Result<MeshSession*> uv_faces(const std::string& key, std::vector<int>* faces) {
    using R = Result<MeshSession*>;
    MeshSession* session = session_of(key.empty() ? state().edit_key : key);
    if (session == nullptr) return R::fail("no editable mesh is named or open");
    const int count = static_cast<int>(session->history.mesh().faces.size());
    if (faces->empty()) faces->assign(state().faces.begin(), state().faces.end());
    std::erase_if(*faces, [count](int f) { return f < 0 || f >= count; });
    if (faces->empty()) return R::fail("no faces are named or selected");
    return R::ok(session);
}

}  // namespace

Result<std::string> uv_move(const std::string& key, std::vector<int> faces, const mesh::Uv& shift_texels,
                            double degrees, double scale, const std::optional<mesh::Uv>& about) {
    using R = Result<std::string>;
    const Result<MeshSession*> session = uv_faces(key, &faces);
    if (!session) return R::fail(session.error());
    if (!(scale >= 1e-6 && scale <= 1e6)) return R::fail("the size is a number above zero");
    if (!(std::abs(shift_texels[0]) <= kMostTexels && std::abs(shift_texels[1]) <= kMostTexels &&
          std::abs(degrees) <= kMostTexels))
        return R::fail("the picture is moved by a million texels at most");
    int width = 256, height = 256;
    picture_size_of(session.value()->history.mesh(), faces.front(), &width, &height);
    // Nothing asked: no step of the undo list for it.
    if (shift_texels[0] == 0.0 && shift_texels[1] == 0.0 && degrees == 0.0 && scale == 1.0)
        return R::ok("the picture stays as it is");
    mesh::Mesh& m = session.value()->history.edit("move the picture");
    mesh::uv_affine(m, faces, {shift_texels[0] / width, shift_texels[1] / height}, degrees, 1.0 / scale,
                    about.value_or(faces_middle(m, faces)), width, height);
    (void)uv_settle(m, faces);
    char text[160];
    std::snprintf(text, sizeof(text), "picture of %zu face%s: %.2f, %.2f texels, %.2f degrees, %.3f times",
                  faces.size(), faces.size() == 1 ? "" : "s", shift_texels[0], shift_texels[1], degrees, scale);
    return R::ok(text);
}

Result<std::string> uv_continue_from(const std::string& key, int from, std::vector<int> faces) {
    using R = Result<std::string>;
    const Result<MeshSession*> session = uv_faces(key, &faces);
    if (!session) return R::fail(session.error());
    if (from < 0 || from >= static_cast<int>(session.value()->history.mesh().faces.size()))
        return R::fail("no face " + std::to_string(from));
    const int reached = mesh::uv_continue(session.value()->history.edit("continue the picture"), from, faces);
    if (reached == 0) {
        session.value()->history.cancel();
        return R::fail("none of the faces shares an edge with face " + std::to_string(from));
    }
    return R::ok("the picture of face " + std::to_string(from) + " goes on over " + std::to_string(reached) + " face" +
                 (reached == 1 ? "" : "s"));
}

Result<std::string> uv_reset(const std::string& key, std::vector<int> faces) {
    using R = Result<std::string>;
    const Result<MeshSession*> session = uv_faces(key, &faces);
    if (!session) return R::fail(session.error());
    mesh::Mesh& m = session.value()->history.edit("reset the picture");
    for (const int f : faces) {
        mesh::Uv lo, hi;
        mesh::uv_bounds(m, f, &lo, &hi);
        mesh::uv_fit(m, f, lo, hi);
    }
    return R::ok("the picture lies straight on " + std::to_string(faces.size()) + " face" +
                 (faces.size() == 1 ? "" : "s"));
}

void start_uv_tool() {
    State& s = state();
    if (s.element == Element::Object || edit_session() == nullptr) {
        // A selected model: its faces, all of them, made editable in its place when it is not.
        std::string key;
        for (const std::string& chosen : s.selection)
            if (chosen.starts_with("model:") || chosen.starts_with("game:")) key = chosen;
        if (key.empty()) {
            s.status = "move the picture: select a model first";
            return;
        }
        if (session_of(key) == nullptr && makes_new_mesh(key) && s.ask_names) {
            open_mesh_named(key, Element::Face);
            return;
        }
        if (const Result<void> opened = edit_mesh(key, Element::Face); !opened) {
            tell_failed(opened.error());
            return;
        }
    }
    MeshSession* session = edit_session();
    if (session == nullptr) return;
    if (s.element != Element::Face) {
        s.element = Element::Face;
        s.points.clear();
        s.edges.clear();
    }
    if (s.faces.empty())
        for (int f = 0; f < static_cast<int>(session->history.mesh().faces.size()); ++f) s.faces.insert(f);
    set_tool(Tool::Uv);
    show_panel("mapedit.textures");
}

MeshSession* edit_session() {
    const State& s = state();
    return s.edit_key.empty() ? nullptr : session_of(s.edit_key);
}

Result<std::string> new_mesh(const me::Vec3& at, const std::string& name_hint) {
    return place_session({}, name_hint, at, {0, 0, 0}, {}, "new mesh");
}

Result<std::string> mesh_from_model(const std::string& key) {
    using R = Result<std::string>;
    State& s = state();
    if (!s.on || doc() == nullptr) return R::fail("no mod is chosen");
    me::ModelSource source;
    me::Vec3 position{}, rotation{};
    std::string replaces;
    if (const Piece* piece = find_piece(key)) {
        source = piece_source(*piece);
        position = piece->at.position;
        rotation = {0.0, piece->at.yaw, 0.0};
    } else if (const me::Item* it = doc()->find(key); it != nullptr && it->kind == me::Kind::Model) {
        if (session_of(key) != nullptr) return R::fail(key + " is an editable mesh already");
        source = it->source;
        position = it->position;
        rotation = it->rotation;
        replaces = key;
    } else {
        return R::fail("no model '" + key + "'");
    }
    const MeshInfo info = mesh_info_now(source);
    if (!info.model || info.model->mesh.indices.empty()) return R::fail("the model of " + key + " could not be read");
    mesh::Mesh made = mesh_of_model(info.model->mesh, source.scale > 0.0 ? source.scale : 1.0, source.mirror);
    if (made.faces.empty()) return R::fail("the model of " + key + " has no triangles");
    const std::string hint = !source.model.empty()   ? source.model
                             : !source.plain.empty() ? source.plain
                                                     : stem_of(source.file);
    const std::size_t faces = made.faces.size();
    const R placed = place_session(std::move(made), hint, position, rotation, replaces, "mesh from a model");
    if (placed) {
        select({placed.value()});
        s.status = "made " + placed.value() + " an editable mesh of " + std::to_string(faces) + " triangles";
    }
    return placed;
}

Result<std::string> make_editable(const std::string& key) {
    using R = Result<std::string>;
    State& s = state();
    if (!s.on || doc() == nullptr) return R::fail("no mod is chosen: choose the mod to edit first");
    if (session_of(key) != nullptr) return R::ok(key);
    me::Document& d = *doc();
    if (const Piece* piece = find_piece(key)) {
        const std::string name = piece->at.cell + "/" + piece->at.model;
        const UndoAction action("editable copy of " + name);
        const R made = mesh_from_model(key);
        const Result<void> hidden = made ? hide_piece(key) : Result<void>::fail(made.error());
        if (!made) return R::fail(name + " cannot be edited: " + made.error());
        s.status = "made an editable copy of " + name +
                   (hidden ? ": the original is hidden after the next save"
                           : "; hiding the original failed: " + hidden.error());
        return made;
    }
    const me::Item* it = d.find(key);
    if (it == nullptr) return R::fail("select a model first: nothing that has points is selected");
    if (it->kind != me::Kind::Model)
        return R::fail(std::string("a ") + me::kind_name(it->kind) +
                       " has no points, edges and faces: drag its knobs instead");
    if (!it->source.file.empty()) {
        // A glb of the mod without its editable source: the source is built from the glb, the file stays the same.
        const std::string file = it->source.file;
        const MeshInfo info = mesh_info_now(it->source);
        if (!info.model || info.model->mesh.indices.empty())
            return R::fail(file + " cannot be edited: the file could not be read as a model");
        mesh::Mesh made = mesh_of_model(info.model->mesh, 1.0, false);
        if (made.faces.empty()) return R::fail(file + " cannot be edited: it has no triangles");
        MeshSession& m = s.meshes[file];
        m.file = file;
        m.history = mesh::History(std::move(made));
        m.on_disk = false;
        s_not_editable.erase(file);
        s.status =
            "made " + file + " editable: its " + std::string(mesh::kSourceSuffix) + " is written with the next save";
        return R::ok(key);
    }
    const std::string name = !it->source.model.empty() ? it->source.model : it->source.plain;
    const R made = mesh_from_model(key);
    if (!made) return R::fail(name + " cannot be edited: " + made.error());
    s.status = "made an editable copy of " + name + " in its place (the mod's own mesh now)";
    return made;
}

// Another kind of part is chosen: what was selected becomes the selection of that kind (faces give their points or
// their edges; points and edges give the edges and the faces they hold whole), and the other kinds are left empty,
// so nothing is selected that is not drawn as selected.
void convert_selection(Element to) {
    State& s = state();
    const MeshSession* session = edit_session();
    if (session == nullptr || s.element == Element::Object) {
        clear_selection();
        return;
    }
    const mesh::Mesh& m = session->history.mesh();
    std::set<int> points = selected_points(m);
    std::set<mesh::Edge> edges;
    std::set<int> faces;
    for (auto it = points.begin(); it != points.end();)
        it = *it < 0 || *it >= static_cast<int>(m.points.size()) ? points.erase(it) : std::next(it);
    const auto face_edges = [](const mesh::Face& f) {
        std::vector<mesh::Edge> out;
        for (std::size_t i = 0; i < f.v.size(); ++i) {
            const int a = f.v[i], b = f.v[(i + 1) % f.v.size()];
            out.emplace_back(std::min(a, b), std::max(a, b));
        }
        return out;
    };
    if (s.element == Element::Face) {
        for (const int f : s.faces)
            if (f >= 0 && f < static_cast<int>(m.faces.size()))
                for (const mesh::Edge& e : face_edges(m.faces[static_cast<std::size_t>(f)])) edges.insert(e);
    } else if (s.element == Element::Edge) {
        for (const mesh::Edge& e : mesh::edges(m))
            if (s.edges.count(e) != 0) edges.insert(e);
        for (std::size_t f = 0; f < m.faces.size(); ++f) {
            const std::vector<mesh::Edge> of = face_edges(m.faces[f]);
            if (std::all_of(of.begin(), of.end(), [&](const mesh::Edge& e) { return edges.count(e) != 0; }))
                faces.insert(static_cast<int>(f));
        }
    } else {
        for (const mesh::Edge& e : mesh::edges(m))
            if (points.count(e.first) != 0 && points.count(e.second) != 0) edges.insert(e);
        for (std::size_t f = 0; f < m.faces.size(); ++f) {
            const std::vector<int>& v = m.faces[f].v;
            if (std::all_of(v.begin(), v.end(), [&](int p) { return points.count(p) != 0; }))
                faces.insert(static_cast<int>(f));
        }
    }
    const std::size_t before = s.element == Element::Face   ? s.faces.size()
                               : s.element == Element::Edge ? s.edges.size()
                                                            : s.points.size();
    static constexpr const char* kNames[] = {"", "point", "edge", "face"};
    const char* from = kNames[static_cast<int>(s.element)];
    s.points.clear();
    s.edges.clear();
    s.faces.clear();
    std::size_t now = 0;
    if (to == Element::Vertex) now = (s.points = std::move(points)).size();
    if (to == Element::Edge) now = (s.edges = std::move(edges)).size();
    if (to == Element::Face) now = (s.faces = std::move(faces)).size();
    if (before != 0)
        s.status = std::to_string(before) + " selected " + from + (before == 1 ? "" : "s") + " -> " +
                   std::to_string(now) + " " + kNames[static_cast<int>(to)] + (now == 1 ? "" : "s");
}

int s_texture_panel_frame = -10;  // the last frame the Textures panel was drawn in

bool texture_panel_in_front() { return ImGui::GetFrameCount() - s_texture_panel_frame <= 2; }

Result<void> edit_mesh(const std::string& wanted, Element element) {
    State& s = state();
    if (element == Element::Object) {
        leave_mesh();
        return Result<void>::ok();
    }
    std::string key = wanted;
    if (session_of(key) == nullptr) {
        // Whatever model it is becomes an editable mesh of the mod in its place, in one step.
        const Result<std::string> made = make_editable(key);
        if (!made) {
            tell_failed(made.error());
            return Result<void>::fail(made.error());
        }
        key = made.value();
    }
    if (s.edit_key != key) {
        clear_selection();
        s_cut_last = -1;
    }
    if (s.edit_key == key && s.element != element) convert_selection(element);
    s.edit_key = key;
    s.element = element;
    s.selection = {key};
    // The Textures panel follows the selection by itself: who works in it is not thrown out of it.
    if (!texture_panel_in_front()) show_panel("mapedit.mesh");
    return Result<void>::ok();
}

// --- faces between meshes ---

namespace {

// The copied faces in the world's own places, so they fit any mesh of any map; `anchor` is their middle on the
// ground they stand on, the point a paste puts at the picked one.
struct FaceClip {
    mesh::Mesh mesh;
    me::Vec3 anchor{};
    std::string source;  // the name of the mesh the faces were copied from
};
FaceClip s_face_clip;

MeshCrop s_crop;

int s_numbered = 0;

// The label of an action over several meshes: the number tells two of a kind apart in the undo list.
std::string numbered_label(const char* what) { return std::string(what) + " #" + std::to_string(++s_numbered); }

std::string count_of(std::size_t n, const char* what) { return std::to_string(n) + " " + what + (n == 1 ? "" : "s"); }

std::string also_drawn_note(const std::string& file) {
    const int users = mesh_users(file);
    return users > 1 ? "; " + count_of(static_cast<std::size_t>(users - 1), "other object") + " drawing it changed too"
                     : std::string();
}

// Whether the space turns a right hand into a left one (a mirrored record).
bool mirrors(const Space& s) {
    const me::Vec3 o = to_world(s, {0, 0, 0});
    const me::Vec3 x = sub(to_world(s, {1, 0, 0}), o), y = sub(to_world(s, {0, 1, 0}), o),
                   z = sub(to_world(s, {0, 0, 1}), o);
    return dot(cross(x, y), z) < 0.0;
}

// The mesh of one placed model as the points of another's, standing where it stood; its faces keep their fronts.
void move_between(mesh::Mesh& m, const Space& from, const Space& to) {
    for (me::Vec3& p : m.points) p = to_local(to, to_world(from, p));
    if (mirrors(from) != mirrors(to)) {
        std::vector<int> all(m.faces.size());
        for (std::size_t i = 0; i < all.size(); ++i) all[i] = static_cast<int>(i);
        mesh::flip(m, all);
    }
}

void to_world_points(mesh::Mesh& m, const Space& space) {
    for (me::Vec3& p : m.points) p = to_world(space, p);
}

}  // namespace

bool face_clip_filled() { return !s_face_clip.mesh.faces.empty(); }
void face_clip_clear() { s_face_clip = FaceClip{}; }

Result<std::string> faces_copy(const std::string& key, const std::vector<int>& faces, bool cut) {
    using R = Result<std::string>;
    MeshSession* session = session_of(key);
    Space space;
    if (session == nullptr || !space_of(key, &space)) return R::fail("no editable mesh '" + key + "'");
    if (faces.empty()) return R::fail("select faces first (the Faces button, 7)");
    FaceClip clip;
    clip.mesh = mesh::extract_faces(session->history.mesh(), faces);
    if (clip.mesh.faces.empty()) return R::fail("no such faces");
    to_world_points(clip.mesh, space);
    me::Vec3 lo = clip.mesh.points[0], hi = lo;
    for (const me::Vec3& p : clip.mesh.points)
        for (std::size_t i = 0; i < 3; ++i) {
            lo[i] = std::min(lo[i], p[i]);
            hi[i] = std::max(hi[i], p[i]);
        }
    // Up is -y: the largest y is the ground side.
    clip.anchor = {(lo[0] + hi[0]) * 0.5, hi[1], (lo[2] + hi[2]) * 0.5};
    clip.source = stem_of(session->file);
    const std::size_t count = clip.mesh.faces.size();
    s_face_clip = std::move(clip);
    if (cut) {
        mesh::Mesh& m = session->history.edit("cut faces");
        mesh::remove_faces(m, faces);
        mesh::compact(m);
        if (key == state().edit_key) clear_selection();
    }
    return R::ok(std::string(cut ? "cut " : "copied ") + count_of(count, "face") +
                 ": Ctrl+V puts them at the picked point, in the open mesh or as a mesh of their own");
}

Result<std::string> faces_paste(const std::string& key, const me::Vec3& at) {
    using R = Result<std::string>;
    State& s = state();
    if (!face_clip_filled()) return R::fail("no faces are copied (Ctrl+C on selected faces)");
    const me::Vec3 shift = sub(at, s_face_clip.anchor);
    mesh::Mesh part = s_face_clip.mesh;
    if (key.empty()) {
        // Outside a mesh: a mesh of its own, its origin at the picked point.
        for (me::Vec3& p : part.points) p = sub(add(p, shift), at);
        const std::size_t count = part.faces.size();
        const R placed = place_session(std::move(part), "pasted", at, {0, 0, 0}, {}, "paste faces");
        if (!placed) return placed;
        select({placed.value()});
        return R::ok("pasted " + count_of(count, "face") + " as the new mesh " + placed.value());
    }
    MeshSession* session = session_of(key);
    Space space;
    if (session == nullptr || !space_of(key, &space)) return R::fail("no editable mesh '" + key + "'");
    for (me::Vec3& p : part.points) p = to_local(space, add(p, shift));
    const std::vector<int> made = mesh::append(session->history.edit("paste faces"), part);
    if (key == s.edit_key) {
        s.element = Element::Face;
        select_faces(made);
    }
    return R::ok("pasted " + count_of(made.size(), "face") + " into " + key);
}

std::string suggest_part_name(const std::string& source) {
    const std::string base = (source.empty() ? std::string("mesh") : source) + "_part_";
    for (int n = 1;; ++n)
        if (const std::string name = base + std::to_string(n);
            name.size() > 40 || !file_taken(state().mod_id + "/" + name + ".glb"))
            return name.size() > 40 ? stem_of(free_file("part")) : name;
}

Result<std::string> faces_paste_model(const std::optional<me::Vec3>& at) {
    using R = Result<std::string>;
    if (!face_clip_filled()) return R::fail("no faces are copied (Ctrl+C on selected faces)");
    if (doc() == nullptr) return R::fail("no mod is chosen");
    mesh::Mesh part = s_face_clip.mesh;
    me::Vec3 lo = part.points[0], hi = lo;
    for (const me::Vec3& p : part.points)
        for (std::size_t i = 0; i < 3; ++i) {
            lo[i] = std::min(lo[i], p[i]);
            hi[i] = std::max(hi[i], p[i]);
        }
    // The model's own origin in the middle of its faces: the handles and a turn are about it.
    const me::Vec3 middle = mul(add(lo, hi), 0.5);
    for (me::Vec3& p : part.points) p = sub(p, middle);
    const std::size_t count = part.faces.size();
    const R placed = place_session(std::move(part), suggest_part_name(s_face_clip.source), at.value_or(middle),
                                   {0, 0, 0}, {}, "paste faces as a model");
    if (!placed) return placed;
    leave_mesh();
    select({placed.value()});
    set_tool(Tool::Move);
    const MeshSession* made = session_of(placed.value());
    return R::ok("pasted " + count_of(count, "face") + " as the new model " + placed.value() + " (mesh " +
                 (made != nullptr ? stem_of(made->file) : std::string()) +
                 (at ? "), at the 3D cursor" : "), in the place of the copied faces") +
                 ": move, turn and size it as a thing; Ctrl+J combines it with another");
}

void paste_faces_named() {
    State& s = state();
    if (!face_clip_filled()) {
        s.status = "no faces are copied (Ctrl+C on selected faces)";
        return;
    }
    const std::optional<me::Vec3> at = s.layers.show_cursor ? s.cursor : std::nullopt;
    with_mesh_name("The copied faces become a model of their own. Its name:", suggest_part_name(s_face_clip.source),
                   [at] {
                       const Result<std::string> pasted = faces_paste_model(at);
                       tell(static_cast<bool>(pasted), pasted ? pasted.value() : pasted.error());
                   });
}

Result<std::string> faces_duplicate(const std::string& key, const std::vector<int>& faces) {
    using R = Result<std::string>;
    State& s = state();
    MeshSession* session = session_of(key);
    if (session == nullptr) return R::fail("no editable mesh '" + key + "'");
    if (faces.empty()) return R::fail("select faces first (the Faces button, 7)");
    const mesh::Mesh part = mesh::extract_faces(session->history.mesh(), faces);
    if (part.faces.empty()) return R::fail("no such faces");
    const std::vector<int> made = mesh::append(session->history.edit("duplicate faces"), part);
    if (key == s.edit_key) {
        s.element = Element::Face;
        select_faces(made);
        set_tool(Tool::Move);
    }
    return R::ok("duplicated " + count_of(made.size(), "face") +
                 " in place, with their pictures: they are selected, drag them away by the arrows");
}

Result<std::string> faces_separate(const std::string& key, const std::vector<int>& faces) {
    using R = Result<std::string>;
    State& s = state();
    MeshSession* session = session_of(key);
    Space space;
    const me::Item* it = doc() != nullptr ? doc()->find(key) : nullptr;
    if (session == nullptr || it == nullptr || !space_of(key, &space)) return R::fail("no editable mesh '" + key + "'");
    if (faces.empty()) return R::fail("select faces first (the Faces button, 7)");
    mesh::Mesh part = mesh::extract_faces(session->history.mesh(), faces);
    if (part.faces.empty()) return R::fail("no such faces");
    if (part.faces.size() == session->history.mesh().faces.size())
        return R::fail("these are all the faces of the mesh");
    // The new mesh stands as this one does; a scale goes into its points.
    for (me::Vec3& p : part.points) p = mul(p, space.scale);
    const me::Vec3 position = it->position, rotation = it->rotation;
    const std::string hint = stem_of(session->file) + "_part";
    const std::size_t count = part.faces.size();
    const std::string label = numbered_label("separate faces");
    const UndoAction action(label);
    const R placed = place_session(std::move(part), hint, position, rotation, {}, label.c_str());
    if (!placed) return placed;
    // place_session may have moved the sessions about.
    session = session_of(key);
    if (session != nullptr) {
        mesh::Mesh& m = session->history.edit(label);
        mesh::remove_faces(m, faces);
        mesh::compact(m);
    }
    if (key == s.edit_key) clear_selection();
    s.selection_made = placed.value();
    return R::ok("separated " + count_of(count, "face") + " into the new model " + placed.value() +
                 ", standing where the faces stood");
}

void wish_mesh_name(const std::string& name) {
    if (name.empty()) {
        s_name_wish.reset();
    } else {
        s_name_wish = name;
    }
}

bool makes_new_mesh(const std::string& key) {
    if (find_piece(key) != nullptr) return true;
    const me::Item* it = doc() != nullptr ? doc()->find(key) : nullptr;
    return it != nullptr && it->kind == me::Kind::Model && it->source.file.empty();
}

std::string suggest_mesh_name(const std::string& key) {
    std::string hint = "mesh";
    if (const Piece* piece = find_piece(key)) {
        hint = piece->at.model;
    } else if (const me::Item* it = doc() != nullptr ? doc()->find(key) : nullptr) {
        if (const MeshSession* m = session_of(key)) return stem_of(m->file);
        // The object's own name says what it is in the mod; one the editor made says only the model.
        std::string object = it->id;
        if (const std::size_t colon = object.rfind(':'); colon != std::string::npos) object.erase(0, colon + 1);
        const auto lower = [](std::string text) {
            for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return text;
        };
        const std::string& model = !it->source.model.empty() ? it->source.model : it->source.plain;
        hint = object;
        if (object.starts_with("Ed_") && !model.empty()) {
            hint = model;
        } else if (!model.empty() && lower(object).find(lower(model)) == std::string::npos &&
                   object.size() + model.size() < 40) {
            hint = object + "_" + model;
        }
    }
    return stem_of(free_file(hint));
}

namespace {
struct NameAsk {
    bool open = false, appearing = false;
    char text[48] = "";
    std::string title, error;
    std::function<void()> act;
};
NameAsk s_ask;
// Meshes that took another name: what the mod's files call the old one is rewritten with the next save.
std::vector<std::pair<std::string, std::string>> s_renamed;
}  // namespace

void with_mesh_name(const char* title, const std::string& suggestion, std::function<void()> act, bool always) {
    if (!state().ask_names && !always) {
        defer(std::move(act));
        return;
    }
    s_ask = NameAsk{};
    s_ask.open = s_ask.appearing = true;
    s_ask.title = title;
    std::snprintf(s_ask.text, sizeof(s_ask.text), "%s", suggestion.c_str());
    s_ask.act = std::move(act);
}

void draw_join_window();

void draw_name_window() {
    draw_join_window();
    draw_unused_window();
    draw_unique_window();
    if (!s_ask.open) return;
    State& s = state();
    constexpr const char* kTitle = "Name of the new mesh";
    if (s_ask.appearing) ImGui::OpenPopup(kTitle);
    style::centre_next_dialog();
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!s_ask.appearing) s_ask.open = false;
        return;
    }
    ImGui::TextUnformatted(s_ask.title.c_str());
    if (s_ask.appearing) ImGui::SetKeyboardFocusHere();
    s_ask.appearing = false;
    ImGui::SetNextItemWidth(fit_width(320.0f * ui_scale(), "##name"));
    bool accept = ImGui::InputText("##name", s_ask.text, sizeof(s_ask.text),
                                   ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    style::note("The model's id and its files take this name: small letters, digits and _.");
    if (!s_ask.error.empty()) style::problem("%s", s_ask.error.c_str());
    bool quiet = !s.ask_names;
    if (checkbox_wrapped("Do not ask: use the suggested name", &quiet)) s.ask_names = !quiet;
    const style::Answer answer = style::dialog_buttons("Create");
    accept = accept || answer == style::Answer::Accept;
    const bool cancel = answer == style::Answer::Cancel;
    if (accept) {
        if (const Result<void> fits = name_fits(s_ask.text); !fits) {
            s_ask.error = fits.error();
        } else {
            const std::function<void()> act = std::move(s_ask.act);
            s_name_wish = std::string(s_ask.text);
            s_ask = NameAsk{};
            ImGui::CloseCurrentPopup();
            // The action after this frame's panels: it remakes what they are drawing.
            defer([act] {
                act();
                s_name_wish.reset();
            });
        }
    } else if (cancel) {
        s_ask = NameAsk{};
        s.status = "given up: nothing was changed";
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void open_mesh_named(const std::string& key, Element element) {
    const auto act = [key, element] {
        if (const Result<void> opened = edit_mesh(key, element); !opened) tell_failed(opened.error());
    };
    // A mesh other objects draw too: all of them, or this one on a mesh of its own.
    if (element != Element::Object && shared_mesh_gate(key, act)) return;
    if (element != Element::Object && session_of(key) == nullptr && makes_new_mesh(key)) {
        with_mesh_name("The model becomes an editable mesh of the mod. Its name:", suggest_mesh_name(key), act);
    } else {
        act();
    }
}

namespace {
// The window of Combine: which of the selected models is the main one the others are glued to, or a new name.
struct JoinAsk {
    bool open = false, appearing = false;
    std::vector<std::string> keys;
    int main = 0;  // the index in keys; keys.size(): a new mesh under the typed name
    char text[48] = "";
    std::string error;
};
JoinAsk s_join;

std::string join_row(const std::string& key) {
    std::string row = key;
    if (const std::size_t colon = row.find(':'); colon != std::string::npos) row.erase(0, colon + 1);
    if (const MeshSession* m = session_of(key)) {
        row += "   (mesh " + stem_of(m->file) + ")";
    } else if (find_piece(key) != nullptr) {
        row += "   (a piece of the game's map: becomes a mesh of the mod)";
    } else {
        row += "   (not editable yet: becomes a mesh of the mod)";
    }
    return row;
}
}  // namespace

Result<std::string> join_into(std::vector<std::string> keys, const std::string& main) {
    const auto at = std::find(keys.begin(), keys.end(), main);
    if (at == keys.end()) return Result<std::string>::fail("combine: '" + main + "' is not one of the models");
    std::rotate(keys.begin(), at, at + 1);
    // The main model's own name: its mesh file, model id and record stay as they are.
    if (const MeshSession* m = session_of(main)) {
        s_name_wish = stem_of(m->file);
    } else {
        s_name_wish = suggest_mesh_name(main);
    }
    Result<std::string> joined = meshes_join(keys);
    s_name_wish.reset();
    return joined;
}

void join_named(const std::vector<std::string>& keys) {
    if (keys.size() < 2) {
        state().status = "combine: select two or more models (Shift+click), then choose the main one";
        return;
    }
    s_join = JoinAsk{};
    s_join.open = s_join.appearing = true;
    s_join.keys = keys;
    // The one clicked last is the active one.
    s_join.main = static_cast<int>(keys.size()) - 1;
    std::snprintf(s_join.text, sizeof(s_join.text), "%s", stem_of(free_file("combined")).c_str());
}

void draw_join_window() {
    if (!s_join.open) return;
    State& s = state();
    constexpr const char* kTitle = "Combine the selected models";
    if (s_join.appearing) ImGui::OpenPopup(kTitle);
    style::centre_next_dialog();
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!s_join.appearing) s_join.open = false;
        return;
    }
    s_join.appearing = false;
    const int own = static_cast<int>(s_join.keys.size());
    ImGui::TextUnformatted("The main model: the others are glued to it and removed.");
    style::note("It keeps its name, mesh file, model id, record (zones, flags) and origin.");
    for (int i = 0; i < own; ++i) {
        ImGui::PushID(i);
        ImGui::RadioButton(join_row(s_join.keys[static_cast<std::size_t>(i)]).c_str(), &s_join.main, i);
        ImGui::PopID();
    }
    ImGui::Separator();
    ImGui::RadioButton("A new mesh named", &s_join.main, own);
    same_line_if_fits(260.0f * ui_scale());
    ImGui::SetNextItemWidth(fit_width(260.0f * ui_scale(), ""));
    bool accept = false;
    if (ImGui::InputText("##name", s_join.text, sizeof(s_join.text),
                         ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) {
        s_join.main = own;
        accept = true;
    }
    if (ImGui::IsItemActivated()) s_join.main = own;
    style::note("A new name: small letters, digits and _; the place and the record of the last clicked model.");
    if (!s_join.error.empty()) style::problem("%s", s_join.error.c_str());
    const style::Answer answer = style::dialog_buttons("Combine");
    accept = accept || answer == style::Answer::Accept || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
             ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
    const bool cancel = answer == style::Answer::Cancel;
    if (accept) {
        const bool named = s_join.main >= own;
        const Result<void> fits = named ? name_fits(s_join.text) : Result<void>::ok();
        if (!fits) {
            s_join.error = fits.error();
        } else {
            std::vector<std::string> keys = s_join.keys;
            const std::string name = s_join.text;
            const std::string main = named ? keys.back() : keys[static_cast<std::size_t>(s_join.main)];
            s_join = JoinAsk{};
            ImGui::CloseCurrentPopup();
            // After this frame's panels: it remakes what they are drawing.
            defer([keys, name, main, named] {
                Result<std::string> joined = Result<std::string>::fail("");
                if (named) {
                    std::vector<std::string> order = keys;
                    std::rotate(order.begin(), order.end() - 1, order.end());
                    s_name_wish = name;
                    joined = meshes_join(order);
                    s_name_wish.reset();
                } else if (shared_mesh_gate(main, [keys, main] {
                               const Result<std::string> done = join_into(keys, main);
                               tell(static_cast<bool>(done), done ? done.value() : done.error());
                           })) {
                    return;
                } else {
                    joined = join_into(keys, main);
                }
                tell(static_cast<bool>(joined), joined ? joined.value() : joined.error());
            });
        }
    } else if (cancel) {
        s_join = JoinAsk{};
        s.status = "given up: nothing was changed";
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

bool name_window_open() { return s_ask.open || s_join.open; }

Result<std::string> rename_mesh(const std::string& key, const std::string& name) {
    using R = Result<std::string>;
    State& s = state();
    const me::Item* it = doc() != nullptr ? doc()->find(key) : nullptr;
    if (it == nullptr || it->kind != me::Kind::Model) return R::fail("rename: select a model");
    if (it->source.file.empty())
        return R::fail("rename: this model is the game's own; make it editable first, the mesh of the mod has a name");
    if (const R editable = make_editable(key); !editable) return R::fail("rename: " + editable.error());
    MeshSession* m = session_of(key);
    if (m == nullptr) return R::fail("rename: no mesh '" + key + "'");
    const std::string old = m->file;
    if (stem_of(old) == name) return R::fail("rename: the mesh is named '" + name + "' already");
    const Result<std::string> file = file_for_name(name);
    if (!file) return R::fail("rename: " + file.error());
    const std::string label = numbered_label("rename the mesh");
    const UndoAction action(label);
    mesh::Mesh copy = m->history.mesh();
    MeshSession& made = s.meshes[file.value()];
    MeshSession fresh_made;
    made = std::move(fresh_made);
    made.file = file.value();
    made.history.edit(label) = std::move(copy);
    s_not_editable.erase(made.file);
    // Every model that drew the old file, on the open maps: each map's own step of its undo list.
    std::size_t models = 0;
    for (auto& [map, document] : s.docs) {
        std::vector<std::string> keys;
        for (const me::Item& other : document.items())
            if (other.kind == me::Kind::Model && other.source.file == old) keys.push_back(other.key);
        if (keys.empty()) continue;
        document.begin_group(label);
        for (const std::string& k : keys)
            if (document.set_model_file(k, made.file, true)) ++models;
        document.end_group();
    }
    s_renamed.emplace_back(old, made.file);
    const me::Item* now = doc()->find(key);
    return R::ok("renamed the mesh " + stem_of(old) + " to " + name + " (model id " +
                 (now != nullptr ? now->model_name : std::string()) + ", " + count_of(models, "placed model") +
                 "): the files and what else names them in the mod follow with the next save");
}

int mesh_users(const std::string& file) {
    int users = 0;
    if (file.empty()) return 0;
    for (const auto& [map, document] : state().docs)
        for (const me::Item& it : document.items())
            if (it.kind == me::Kind::Model && it.source.file == file) ++users;
    return users;
}

std::string suggest_unique_name(const std::string& file) { return stem_of(free_file(stem_of(file))); }

Result<std::string> make_unique(const std::vector<std::string>& keys, const std::string& name, bool each) {
    using R = Result<std::string>;
    State& s = state();
    if (!s.on || doc() == nullptr) return R::fail("no mod is chosen");
    me::Document& d = *doc();
    // The selected models by the mesh they draw, in the order they were selected.
    std::vector<std::pair<std::string, std::vector<std::string>>> groups;
    for (const std::string& key : keys) {
        const me::Item* it = d.find(key);
        if (it == nullptr || it->kind != me::Kind::Model || it->source.file.empty()) continue;
        const auto at = std::find_if(groups.begin(), groups.end(),
                                     [&](const auto& group) { return group.first == it->source.file; });
        if (at == groups.end()) {
            groups.push_back({it->source.file, {key}});
        } else {
            at->second.push_back(key);
        }
    }
    if (groups.empty())
        return R::fail(
            "own mesh: select placed models that draw a mesh of the mod (a model of the game gets a mesh "
            "of its own when it is made editable)");
    const std::string label = numbered_label("own mesh");
    const UndoAction action(label);
    std::vector<std::string> made;
    std::string error;
    int left = 0;
    d.begin_group(label);
    for (const auto& [file, group] : groups) {
        const int users = mesh_users(file);
        const bool all = users <= static_cast<int>(group.size());
        if (all && (!each || users <= 1)) continue;  // nothing else draws it
        if (const R editable = make_editable(group.front()); !editable) {
            error = editable.error();
            break;
        }
        const MeshSession* from = session_of(group.front());
        if (from == nullptr) {
            error = "no mesh '" + group.front() + "'";
            break;
        }
        const mesh::Mesh source = from->history.mesh();
        // One mesh for the group, or one for each of them; when every user is selected the first keeps the old one.
        std::vector<std::vector<std::string>> parts;
        if (each) {
            for (std::size_t i = all ? 1 : 0; i < group.size(); ++i) parts.push_back({group[i]});
        } else {
            parts.push_back(group);
        }
        for (const std::vector<std::string>& part : parts) {
            std::string fresh = free_file(stem_of(file));
            if (made.empty() && !name.empty()) {
                const Result<std::string> named = file_for_name(name);
                if (!named) {
                    error = named.error();
                    break;
                }
                fresh = named.value();
            }
            MeshSession& session = s.meshes[fresh];
            session = MeshSession{};
            session.file = fresh;
            session.history.edit(label) = source;
            s_not_editable.erase(fresh);
            for (const std::string& key : part) (void)d.set_model_file(key, fresh, true);
            made.push_back(stem_of(fresh));
        }
        if (!error.empty()) break;
        left += mesh_users(file);
    }
    d.end_group();
    if (!error.empty()) return R::fail("own mesh: " + error);
    if (made.empty()) return R::fail("own mesh: nothing else draws the selected meshes, each is its own already");
    std::string names;
    for (const std::string& stem : made) names += (names.empty() ? "" : ", ") + stem;
    return R::ok(std::to_string(made.size()) + (made.size() == 1 ? " new mesh" : " new meshes") + " (" + names +
                 ") for the selected: " + count_of(static_cast<std::size_t>(left), "other object") +
                 " keep the old one; the files are written with the next save");
}

Result<std::vector<std::string>> finish_renames() {
    using R = Result<std::vector<std::string>>;
    State& s = state();
    std::vector<std::string> written;
    std::vector<std::pair<std::string, std::string>> left;
    for (const auto& [old, now] : s_renamed) {
        // Taken back by an undo: the old name is the mesh's again.
        if (file_placed(old) || !file_placed(now)) {
            left.emplace_back(old, now);
            continue;
        }
        const std::string from = "\"" + old + "\"", to = "\"" + now + "\"";
        std::vector<std::pair<fs::path, std::string>> changed;
        std::vector<std::string> kept;
        std::error_code ec;
        for (fs::recursive_directory_iterator at(s.mod_root, ec), end; !ec && at != end; at.increment(ec)) {
            if (at->is_directory(ec) && at->path().filename().string().starts_with(".")) {
                at.disable_recursion_pending();
                continue;
            }
            if (!at->is_regular_file(ec) || at->path().extension() != ".json") continue;
            std::ifstream in(at->path(), std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (text.find(from) == std::string::npos) continue;
            for (std::size_t p = 0; (p = text.find(from, p)) != std::string::npos; p += to.size())
                text.replace(p, from.size(), to);
            kept.push_back(fs::relative(at->path(), s.mod_root, ec).generic_string());
            changed.emplace_back(at->path(), std::move(text));
        }
        for (const std::string& relative : {glb_relative(old), source_relative(old)})
            if (fs::exists(s.mod_root / relative, ec)) kept.push_back(relative);
        if (!kept.empty())
            if (const Result<std::string> backup = me::backup_files(s.mod_root, kept, s.keep_backups); !backup)
                return R::fail(backup.error());
        for (const auto& [path, text] : changed) {
            if (const Result<void> done = write_whole(path, text); !done) return R::fail(done.error());
            written.push_back(fs::relative(path, s.mod_root, ec).generic_string());
        }
        for (const std::string& relative : {glb_relative(old), source_relative(old)})
            fs::remove(s.mod_root / relative, ec);
        if (MeshSession* was = session_for_file(old)) was->on_disk = false;
    }
    s_renamed = std::move(left);
    return R::ok(std::move(written));
}

Result<std::string> faces_merge_into(const std::string& key, const std::vector<int>& faces, const std::string& target) {
    using R = Result<std::string>;
    State& s = state();
    if (target.empty()) return faces_separate(key, faces);
    MeshSession* session = session_of(key);
    Space space;
    if (session == nullptr || doc() == nullptr || !space_of(key, &space))
        return R::fail("no editable mesh '" + key + "'");
    if (faces.empty()) return R::fail("select faces first (the Faces button, 7)");
    if (target == key) return R::fail("merge: the faces are in this mesh already; choose another model");
    if (find_piece(target) != nullptr)
        return R::fail("merge: " + target + " is a piece of the game; copy it into the mod first");
    const me::Item* other = doc()->find(target);
    if (other == nullptr || other->kind != me::Kind::Model) return R::fail("merge: no model '" + target + "'");
    mesh::Mesh part = mesh::extract_faces(session->history.mesh(), faces);
    if (part.faces.empty()) return R::fail("no such faces");
    const bool whole = part.faces.size() == session->history.mesh().faces.size();
    const std::string label = numbered_label("merge faces into a mesh");
    const UndoAction action(label);
    if (const R editable = make_editable(target); !editable) return R::fail("merge: " + editable.error());
    s_name_wish.reset();
    MeshSession* into = session_of(target);
    Space there;
    if (into == nullptr || !space_of(target, &there)) return R::fail("merge: no mesh '" + target + "'");
    if (into == session_of(key)) return R::fail("merge: both models draw the same mesh");
    move_between(part, space, there);
    mesh::Mesh& t = into->history.edit(label);
    const int first_new = static_cast<int>(t.points.size());
    const std::size_t count = mesh::append(t, part).size();
    const int sewn = mesh::weld_onto(t, first_new, s_num.weld);
    session = session_of(key);
    if (!whole) {
        mesh::Mesh& m = session->history.edit(label);
        mesh::remove_faces(m, faces);
        mesh::compact(m);
    }
    if (key == s.edit_key) clear_selection();
    if (whole) {
        leave_mesh();
        if (const Result<void> removed = remove_keys({key}); !removed) return R::fail("merge: " + removed.error());
        select({target});
    }
    return R::ok("merged " + count_of(count, "face") + " into the mesh " + stem_of(into->file) + " of " + target +
                 " (" + count_of(static_cast<std::size_t>(sewn), "point") + " sewn within " +
                 std::to_string(s_num.weld).substr(0, 5) + " m)" + (whole ? "; the emptied model is removed" : "") +
                 also_drawn_note(into->file));
}

Result<void> mirror_keys(const std::vector<std::string>& keys, int axis, std::optional<me::Vec3> about) {
    State& s = state();
    if (doc() == nullptr) return Result<void>::fail("no mod chosen");
    if (axis < 0 || axis > 2) return Result<void>::fail("mirror: the axis is x, y or z");
    std::vector<std::string> own;
    for (const std::string& key : keys)
        if (!key.starts_with("game:") && doc()->find(key) != nullptr) own.push_back(key);
    if (own.empty()) return Result<void>::fail("mirror: nothing of the mod is selected");
    const std::size_t k = static_cast<std::size_t>(axis);
    double pivot = 0.0;
    if (about) {
        pivot = (*about)[k];
    } else {
        double lo = 1e30, hi = -1e30;
        for (const std::string& key : own) {
            const Box b = world_box(key);
            const me::Item* it = doc()->find(key);
            lo = std::min(lo, b.known ? b.lo[k] : it->position[k]);
            hi = std::max(hi, b.known ? b.hi[k] : it->position[k]);
        }
        pivot = (lo + hi) * 0.5;
    }
    leave_mesh();
    me::Document& d = *doc();
    // Which models turn their own mesh round: the glbs of the mod, and across y the models of a map as well.
    std::vector<std::string> meshes;
    for (const std::string& key : own) {
        const me::Item* it = d.find(key);
        if (it->kind == me::Kind::Model && (!it->source.file.empty() || (axis == 1 && it->source.plain.empty())))
            meshes.push_back(key);
    }
    const std::string label = numbered_label("mirror");
    const UndoAction action(label);
    std::string failed;
    // A mesh that things outside the selection draw too: the mirrored ones get a copy of it, the others stay.
    std::set<std::string> asked;
    for (const std::string& key : meshes) {
        const std::string file = d.find(key)->source.file;
        if (file.empty() || !asked.insert(file).second) continue;
        std::vector<std::string> drawn_by;
        for (const std::string& other : meshes)
            if (d.find(other)->source.file == file) drawn_by.push_back(other);
        if (mesh_users(file) <= static_cast<int>(drawn_by.size())) continue;
        if (const Result<std::string> own_mesh = make_unique(drawn_by, {}, false); !own_mesh)
            return Result<void>::fail("mirror: " + own_mesh.error());
    }
    d.begin_group(label);
    std::set<std::string> flipped;
    for (const std::string& key : own) {
        const bool own_mesh = std::find(meshes.begin(), meshes.end(), key) != meshes.end();
        if (own_mesh) {
            if (const Result<std::string> editable = make_editable(key); !editable) {
                failed = editable.error();
                continue;
            }
            MeshSession* session = session_of(key);
            if (session != nullptr && flipped.insert(session->file).second) {
                // The mesh's own x turned round, and every face with it: the record's turn makes that the world's
                // mirror whichever the axis.
                mesh::Mesh& m = session->history.edit(label);
                for (me::Vec3& p : m.points) p[axis == 1 ? 1 : 0] = -p[axis == 1 ? 1 : 0];
                std::vector<int> all(m.faces.size());
                for (std::size_t i = 0; i < all.size(); ++i) all[i] = static_cast<int>(i);
                mesh::flip(m, all);
            }
        }
        if (const Result<void> done = d.mirror(key, axis, pivot, own_mesh); !done) failed = done.error();
    }
    d.end_group();
    select(own);
    s.status = failed.empty() ? std::string("mirrored across ") + "xyz"[k] + " = " + std::to_string(pivot) : failed;
    return failed.empty() ? Result<void>::ok() : Result<void>::fail(failed);
}

Result<std::string> meshes_join(const std::vector<std::string>& keys) {
    using R = Result<std::string>;
    if (keys.size() < 2 || doc() == nullptr)
        return R::fail("combine: select two or more models (Shift+click); the first takes the others in");
    // One step of the undo list: the copies made editable, the faces taken in and the sources removed.
    const std::string label = numbered_label("combine models");
    const UndoAction action(label);
    const std::optional<std::string> name = std::exchange(s_name_wish, std::nullopt);
    if (name) {
        const MeshSession* first = session_of(keys.front());
        if (first == nullptr || stem_of(first->file) != *name)
            if (const Result<std::string> free = file_for_name(*name); !free)
                return R::fail("combine: " + free.error());
    }
    std::vector<std::string> editable;
    for (const std::string& key : keys) {
        if (editable.empty()) s_name_wish = name;
        const R made = make_editable(key);
        s_name_wish.reset();
        if (!made) return R::fail("combine: " + made.error());
        editable.push_back(made.value());
    }
    const std::string target = editable.front();
    Space space;
    if (!space_of(target, &space)) return R::fail("combine: no mesh '" + target + "'");
    MeshSession* into = session_of(target);
    if (into == nullptr) return R::fail("combine: no mesh '" + target + "'");
    // Under a new name the mesh is a new file: the record then draws it at scale 1, its size put into the points.
    const bool renamed = name && stem_of(into->file) != *name;
    mesh::Mesh all = into->history.mesh();
    if (renamed) {
        for (me::Vec3& p : all.points) p = mul(p, space.scale);
        space.scale = 1.0;
    }
    std::vector<mesh::Mesh> parts;
    std::vector<std::string> gone;
    for (std::size_t i = 1; i < editable.size(); ++i) {
        MeshSession* other = session_of(editable[i]);
        Space from;
        if (other == nullptr || !space_of(editable[i], &from) || editable[i] == target) continue;
        mesh::Mesh part = other->history.mesh();
        move_between(part, from, space);
        parts.push_back(std::move(part));
        gone.push_back(editable[i]);
    }
    if (parts.empty()) return R::fail("combine: nothing to join to " + target);
    std::size_t faces = 0;
    int sewn = 0;
    for (const mesh::Mesh& part : parts) {
        const int first_new = static_cast<int>(all.points.size());
        faces += mesh::append(all, part).size();
        sewn += mesh::weld_onto(all, first_new, s_num.weld);
    }
    leave_mesh();
    if (renamed) {
        const me::Item* it = doc()->find(target);
        s_name_wish = name;
        const R placed = place_session(std::move(all), {}, it->position, it->rotation, target, label.c_str());
        s_name_wish.reset();
        if (!placed) return R::fail("combine: " + placed.error());
    } else {
        into->history.edit(label) = std::move(all);
    }
    const Result<void> removed = remove_keys(gone);
    if (!removed) return R::fail("combine: " + removed.error());
    select({target});
    const MeshSession* made = session_of(target);
    return R::ok("combined " + std::to_string(gone.size() + 1) + " models into " + target + " (" +
                 count_of(faces, "face") + " taken in, " + count_of(static_cast<std::size_t>(sewn), "point") +
                 " sewn): the mesh " +
                 (made != nullptr ? stem_of(made->file) + also_drawn_note(made->file) : std::string()));
}

Result<std::string> mesh_crop_box(const std::string& key, const me::Vec3& lo, const me::Vec3& hi) {
    using R = Result<std::string>;
    MeshSession* session = session_of(key);
    Space space;
    if (session == nullptr || !space_of(key, &space)) return R::fail("no editable mesh '" + key + "'");
    mesh::Mesh& m = session->history.edit("crop to a box");
    const std::size_t before = m.faces.size();
    int changed = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        me::Vec3 n{0, 0, 0};
        n[axis] = 1.0;
        changed += mesh::clip_plane(
            m, to_local(space, {std::min(lo[0], hi[0]), std::min(lo[1], hi[1]), std::min(lo[2], hi[2])}),
            frame_turn_back(space.frame, n));
        n[axis] = -1.0;
        changed += mesh::clip_plane(
            m, to_local(space, {std::max(lo[0], hi[0]), std::max(lo[1], hi[1]), std::max(lo[2], hi[2])}),
            frame_turn_back(space.frame, n));
    }
    if (changed == 0) {
        session->history.cancel();
        return R::ok("crop: the whole mesh is inside the box, nothing was cut");
    }
    if (m.faces.empty()) {
        session->history.cancel();
        return R::fail("crop: the whole mesh is outside the box, nothing would be left");
    }
    if (key == state().edit_key) clear_selection();
    return R::ok("cropped to the box: " + count_of(before, "face") + " before, " + std::to_string(m.faces.size()) +
                 " left");
}

Result<std::string> mesh_crop_plane(const std::string& key, const me::Vec3& point, const me::Vec3& normal) {
    using R = Result<std::string>;
    MeshSession* session = session_of(key);
    Space space;
    if (session == nullptr || !space_of(key, &space)) return R::fail("no editable mesh '" + key + "'");
    mesh::Mesh& m = session->history.edit("crop by a plane");
    const std::size_t before = m.faces.size();
    if (mesh::clip_plane(m, to_local(space, point), frame_turn_back(space.frame, normal)) == 0) {
        session->history.cancel();
        return R::ok("crop: nothing of the mesh is behind the plane");
    }
    if (m.faces.empty()) {
        session->history.cancel();
        return R::fail("crop: the whole mesh is behind the plane, nothing would be left");
    }
    if (key == state().edit_key) clear_selection();
    return R::ok("cut by the plane: " + count_of(before, "face") + " before, " + std::to_string(m.faces.size()) +
                 " left");
}

void draw_crop(Draw3D& d) {
    const State& s = state();
    if (!s_crop.show || s.edit_key.empty() || session_of(s.edit_key) == nullptr) return;
    const Color color{0.3f, 0.9f, 1.0f, 0.9f};
    const me::Vec3& a = s_crop.lo;
    const me::Vec3& b = s_crop.hi;
    for (int i = 0; i < 8; ++i)
        for (const int bit : {1, 2, 4}) {
            if ((i & bit) != 0) continue;
            const int j = i | bit;
            d.line({(i & 1) ? b[0] : a[0], (i & 2) ? b[1] : a[1], (i & 4) ? b[2] : a[2]},
                   {(j & 1) ? b[0] : a[0], (j & 2) ? b[1] : a[1], (j & 4) ? b[2] : a[2]}, color, 1.5f);
        }
}

namespace {

void fit_crop(const Open& open) {
    const mesh::Mesh& now = open.session->history.mesh();
    std::set<int> points = selected_points(now);
    if (points.empty())
        for (std::size_t i = 0; i < now.points.size(); ++i) points.insert(static_cast<int>(i));
    if (points.empty()) return;
    bool first = true;
    for (const int p : points) {
        const me::Vec3 w = to_world(open.space, now.points[static_cast<std::size_t>(p)]);
        for (std::size_t i = 0; i < 3; ++i) {
            s_crop.lo[i] = first ? w[i] : std::min(s_crop.lo[i], w[i]);
            s_crop.hi[i] = first ? w[i] : std::max(s_crop.hi[i], w[i]);
        }
        first = false;
    }
    s_crop.of = state().edit_key;
}

}  // namespace

void leave_mesh() {
    State& s = state();
    s.edit_key.clear();
    s.element = Element::Object;
    clear_selection();
    s_drag = MeshDrag{};
    s_cut_last = -1;
}

bool meshes_dirty() {
    for (const auto& [file, m] : state().meshes)
        if ((m.history.dirty() || !m.on_disk) && file_placed(file)) return true;
    return false;
}

void forget_meshes() {
    state().meshes.clear();
    s_not_editable.clear();
    s_renamed.clear();
}

Result<SavedMeshes> save_meshes() {
    using R = Result<SavedMeshes>;
    State& s = state();
    std::vector<MeshSession*> changed;
    SavedMeshes saved;
    std::vector<std::string> existing;
    for (auto& [file, m] : s.meshes) {
        if ((!m.history.dirty() && m.on_disk) || !file_placed(file)) continue;
        // A glb without faces is none the game reads: this mesh waits, the rest of the work is saved.
        if (m.history.mesh().faces.empty()) {
            saved.without_faces.push_back(file);
            continue;
        }
        changed.push_back(&m);
        std::error_code ec;
        for (const std::string& relative : {glb_relative(file), source_relative(file)})
            if (fs::exists(s.mod_root / relative, ec)) existing.push_back(relative);
    }
    if (!existing.empty()) {
        if (const Result<std::string> kept = me::backup_files(s.mod_root, existing, s.keep_backups); !kept)
            return R::fail(kept.error());
    }
    for (MeshSession* m : changed) {
        const std::vector<std::uint8_t> bytes = mesh::write_glb(m->history.mesh(), stem_of(m->file));
        const std::string glb(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        if (const Result<void> done = write_whole(s.mod_root / glb_relative(m->file), glb); !done)
            return R::fail(done.error());
        if (const Result<void> done =
                write_whole(s.mod_root / source_relative(m->file), mesh::write_source(m->history.mesh()));
            !done)
            return R::fail(done.error());
        m->history.mark_saved();
        m->on_disk = true;
        saved.written.push_back(glb_relative(m->file));
        saved.written.push_back(source_relative(m->file));
    }
    return R::ok(std::move(saved));
}

std::set<std::string> draw_sessions() {
    std::set<std::string> drawn;
    const State& s = state();
    if (!s.on || doc() == nullptr) return drawn;
    for (const me::Item& it : doc()->items()) {
        if (it.kind != me::Kind::Model || it.source.file.empty()) continue;
        MeshSession* m = session_for_file(it.source.file);
        Space space;
        if (m == nullptr || !space_of(it.key, &space)) continue;
        // A hidden model that is read into memory is still this function's to draw or not: the game's copy is off.
        const bool hidden = it.key != s.edit_key &&
                            (item_hidden(it.key) || (!s.layers.models && std::find(s.selection.begin(),
                                                                                    s.selection.end(),
                                                                                    it.key) == s.selection.end()));
        if (hidden) {
            drawn.insert(it.key);
            continue;
        }
        refresh(*m);
        drawn.insert(it.key);
        if (!m->info.model) continue;
        double rot[9], trans[3];
        for (std::size_t i = 0; i < 9; ++i) rot[i] = space.frame.rotation[i] * space.scale;
        for (std::size_t i = 0; i < 3; ++i) trans[i] = space.frame.position[i] * kUnitsPerMetre;
        world_scene::draw_mesh(std::shared_ptr<const scene::CellMesh>(m->info.model, &m->info.model->mesh), rot, trans,
                               1);
    }
    return drawn;
}

UndoOrder undo_order() {
    State& s = state();
    std::vector<me::Document*> documents;
    std::vector<mesh::History*> meshes;
    if (doc() != nullptr) documents.push_back(doc());
    for (auto& [map, document] : s.docs)
        if (&document != doc() && document.is_open()) documents.push_back(&document);
    for (auto& [file, m] : s.meshes) meshes.push_back(&m.history);
    return {std::move(documents), std::move(meshes)};
}

std::string undo_label(bool redo) {
    if (doc() == nullptr) return {};
    const UndoOrder order = undo_order();
    std::string label = redo ? order.redo_label() : order.undo_label();
    if (label.empty()) return label;
    // A step made on another map is taken in its turn too: the label says where it changes something.
    if (!order.touches(*doc(), redo))
        for (const auto& [map, document] : state().docs)
            if (&document != doc() && order.touches(document, redo)) label += " (" + map + ")";
    return label;
}

std::string editor_undo(bool redo) {
    State& s = state();
    if (doc() == nullptr) return {};
    UndoOrder order = undo_order();
    const std::string label = undo_label(redo);
    MeshSession* open = s.element != Element::Object ? edit_session() : nullptr;
    const bool of_open = open != nullptr && order.touches(open->history, redo);
    if (of_open) uv_repeat_undone(*open, true);
    (void)(redo ? order.redo() : order.undo());
    if (of_open) uv_repeat_undone(*open, false);
    if (!s.edit_key.empty() && edit_session() == nullptr) {
        leave_mesh();
    } else if (of_open) {
        trim_selection(open->history.mesh());
        s_cut_last = -1;
    }
    // A thing the step took away is not selected any more.
    std::erase_if(s.selection, [](const std::string& key) {
        return !key.starts_with("game:") && !key.starts_with("player:") && !is_marker(key) &&
               doc()->find(key) == nullptr;
    });
    return label;
}

namespace {
bool s_merge_click = false;  // the next click of the world names the mesh the selected faces go into

// How far along the ray it meets the model's triangles: those that are drawn, the ones facing the eye.
std::optional<double> ray_world_mesh(const WorldMesh& m, const me::Vec3& o, const me::Vec3& d, bool backs) {
    std::optional<double> best;
    for (const std::array<int, 3>& t : m.triangles) {
        const me::Vec3& a = m.points[static_cast<std::size_t>(t[0])];
        const me::Vec3 e1 = sub(m.points[static_cast<std::size_t>(t[1])], a),
                       e2 = sub(m.points[static_cast<std::size_t>(t[2])], a);
        const me::Vec3 p = cross(d, e2);
        const double det = dot(e1, p);
        if (std::abs(det) < 1e-12 || (!backs && (det > 0.0) == m.mirrored)) continue;
        const me::Vec3 s = sub(o, a);
        const double u = dot(s, p) / det;
        const me::Vec3 q = cross(s, e1);
        const double v = dot(d, q) / det, far = dot(e2, q) / det;
        if (u < 0.0 || v < 0.0 || u + v > 1.0 || far <= 1e-6) continue;
        if (!best || far < *best) best = far;
    }
    return best;
}

void merge_selected_into(const std::string& target) {
    const State& s = state();
    const std::string key = s.edit_key;
    const std::vector<int> faces = selected_faces();
    const auto act = [key, faces, target] {
        const Result<std::string> merged = faces_merge_into(key, faces, target);
        tell(static_cast<bool>(merged), merged ? merged.value() : merged.error());
    };
    if (session_of(target) == nullptr && makes_new_mesh(target)) {
        with_mesh_name("The target becomes an editable mesh of the mod first. Its name:", suggest_mesh_name(target),
                       act);
    } else {
        defer([target, act] {
            if (!shared_mesh_gate(target, act)) act();
        });
    }
}
}  // namespace

MeshNumbers& mesh_numbers() { return s_num; }

int split_sides(int* side) {
    if (!split_holds()) return 0;
    if (side != nullptr) *side = s_split.side + 1;
    return s_split.count();
}

void merge_by_click() {
    s_merge_click = !selected_faces().empty();
    state().status = s_merge_click ? "merge: click the model the selected faces go into (Esc gives it up)"
                                   : "merge into another mesh: select faces first (the Faces button, 7)";
}

bool knife_end() {
    if (state().tool != Tool::Cut) return false;
    const bool floor = knife_floor_end();
    if (s_cut_last < 0 && !floor) return false;
    s_cut_last = -1;
    if (!floor) state().status = "knife: the line is ended; the next click starts another";
    return true;
}

namespace {

// The Weld tool: the groups of points of the open mesh that lie in each other, found again when the mesh, the
// distance or the selection changes.
struct WeldFound {
    std::string key;
    std::uint32_t revision = ~0u;
    double distance = -1.0;
    std::set<int> among;
    std::vector<std::vector<int>> groups;
    std::size_t points = 0;
    Tool tool_before = Tool::Select;
};
WeldFound s_weld;

const std::vector<std::vector<int>>& weld_found(const Open& open) {
    const State& s = state();
    const mesh::History& history = open.session->history;
    // With points selected only the places that hold one of them are taken (a point laid on another is selected, the
    // one under it is not).
    const std::set<int> among = s.element == Element::Vertex && s.points.size() > 1 ? s.points : std::set<int>{};
    if (s_weld.key != s.edit_key || s_weld.revision != history.revision() || s_weld.distance != s_num.weld ||
        s_weld.among != among) {
        s_weld.key = s.edit_key;
        s_weld.revision = history.revision();
        s_weld.distance = s_num.weld;
        s_weld.among = among;
        s_weld.groups = mesh::close_points(history.mesh(), std::max(s_num.weld, 0.0));
        if (!among.empty())
            std::erase_if(s_weld.groups, [&among](const std::vector<int>& g) {
                return std::none_of(g.begin(), g.end(), [&among](int p) { return among.count(p) != 0; });
            });
        s_weld.points = 0;
        for (const std::vector<int>& g : s_weld.groups) s_weld.points += g.size();
    }
    return s_weld.groups;
}

// One step of the undo list. The numbers of the points change, so the selection goes.
void weld_these(const Open& open, const std::vector<std::vector<int>>& groups) {
    State& s = state();
    if (groups.empty()) {
        s.status = "weld: no two points lie within " + std::to_string(s_num.weld).substr(0, 6) + " m of each other";
        return;
    }
    mesh::History& history = open.session->history;
    const std::size_t faces = history.mesh().faces.size();
    const int gone = mesh::weld_groups(history.edit("weld"), groups,
                                       s_num.weld_at == 1 ? mesh::WeldAt::First : mesh::WeldAt::Middle);
    const std::size_t lost = faces - history.mesh().faces.size();
    clear_selection();
    s.status = "welded " + std::to_string(groups.size()) + " place" + (groups.size() == 1 ? "" : "s") + ": " +
               std::to_string(gone) + " point" + (gone == 1 ? "" : "s") + " fewer" +
               (lost != 0 ? ", " + std::to_string(lost) + " face" + (lost == 1 ? "" : "s") +
                                " that became empty or a copy of another removed"
                          : "") +
               "; the pictures are untouched";
}

// The red marks of the Weld tool; true: a mark took the click.
bool weld_overlay(Draw3D& d, const Open& open) {
    State& s = state();
    const ImGuiIO& io = ImGui::GetIO();
    const mesh::Mesh& now = open.session->history.mesh();
    const std::vector<std::vector<int>> groups = weld_found(open);
    const Color red{1.0f, 0.15f, 0.1f, 1.0f};
    const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse && !io.KeyAlt;
    int clicked = -1;
    for (std::size_t g = 0; g < groups.size(); ++g) {
        me::Vec3 sum{};
        for (const int p : groups[g]) sum = add(sum, now.points[static_cast<std::size_t>(p)]);
        const Vec3 at = v3(to_world(open.space, mul(sum, 1.0 / static_cast<double>(groups[g].size()))));
        d.knob(at, 9.0f, red);
        if (groups.size() <= 400) d.label(at, std::to_string(groups[g].size()), red);
        if (click && clicked < 0 && near_pointer(at, 11.0f)) clicked = static_cast<int>(g);
    }
    if (clicked >= 0) {
        weld_these(open, {groups[static_cast<std::size_t>(clicked)]});
        return true;
    }
    if (!io.WantTextInput && !list_holds_keys() &&
        (ImGui::IsKeyPressed(ImGuiKey_LeftBracket) || ImGui::IsKeyPressed(ImGuiKey_RightBracket))) {
        // Doubling and halving: the distances that matter run from a millimetre to half a metre.
        const bool up = ImGui::IsKeyPressed(ImGuiKey_RightBracket);
        const double now = s_num.weld > 0.0 ? s_num.weld : 0.0005;
        s_num.weld = std::clamp(up ? now * 2.0 : now * 0.5, 0.0005, 1.0);
        if (!up && now <= 0.0005) s_num.weld = 0.0;
    } else if (!io.WantTextInput && !list_holds_keys() &&
               (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) {
        weld_these(open, groups);
    } else if (s.status.rfind("welded", 0) != 0) {
        char text[200];
        std::snprintf(
            text, sizeof(text),
            "weld: %zu place(s) with %zu points within %.4g m%s - click a red mark, or Enter welds all; [ ] the "
            "distance",
            groups.size(), s_weld.points, s_num.weld, s_weld.among.empty() ? "" : " at the selected points");
        s.status = text;
    }
    return false;
}

// The Weld tool was just chosen: it works on the points of one open mesh.
void weld_tool_chosen() {
    State& s = state();
    if (s.element != Element::Object && edit_session() != nullptr) {
        if (s.element != Element::Vertex) (void)edit_mesh(s.edit_key, Element::Vertex);
        return;
    }
    std::vector<std::string> models;
    if (doc() != nullptr)
        for (const std::string& key : s.selection)
            if (const me::Item* it = doc()->find(key); it != nullptr && it->kind == me::Kind::Model)
                models.push_back(key);
    if (models.size() > 1) {
        s.status =
            "weld close points works inside one mesh: combine the selected models first (Ctrl+J, the window "
            "that opened), then choose the tool again";
        join_named(models);
        set_tool(Tool::Move);
    } else if (models.size() == 1) {
        open_mesh_named(models.front(), Element::Vertex);
    } else {
        s.status = "weld close points: select a model first (several are combined into one with Ctrl+J)";
        set_tool(Tool::Move);
    }
}

}  // namespace

std::size_t weld_places() { return s_weld.groups.size(); }

bool mesh_overlay(Draw3D& d) {
    State& s = state();
    if (s.tool != Tool::Cut) s_cut_last = -1;
    if (!s.edit_key.empty() && edit_session() == nullptr) leave_mesh();  // its placed model is gone
    if (s.tool == Tool::Weld && s_weld.tool_before != Tool::Weld) weld_tool_chosen();
    s_weld.tool_before = s.tool;
    const ImGuiIO& io = ImGui::GetIO();

    // The points clicked so far by a tool of several clicks, and the line to the pointer.
    if (!s.pending.empty()) {
        const Color line = s.tool == Tool::CollisionWall    ? kWallColor
                           : s.tool == Tool::CollisionFloor ? kFloorColor
                                                            : kSelected;
        for (std::size_t i = 0; i < s.pending.size(); ++i) {
            d.knob(v3(s.pending[i]), 6.0f, line);
            if (i + 1 < s.pending.size()) d.line(v3(s.pending[i]), v3(s.pending[i + 1]), line, 2.5f);
        }
        const me::Vec3 last = s.pending.back();
        if (s.tool == Tool::Measure && s.pending.size() == 2) {
            const me::Vec3 a = s.pending[0], b = s.pending[1];
            char text[96];
            std::snprintf(text, sizeof(text), "%.3f m  (level %.3f, height %.3f)", length(sub(b, a)),
                          std::hypot(b[0] - a[0], b[2] - a[2]), std::abs(b[1] - a[1]));
            d.label(v3(mul(add(a, b), 0.5)), text, kSelected, kChosenLabel);
        } else if (const std::optional<me::Vec3> at = pointer_on_level(last[1]); at && !io.WantCaptureMouse) {
            d.line(v3(last), v3(*at), {line.r, line.g, line.b, 0.5f}, 1.5f);
            if (s.tool == Tool::Measure || s.tool == Tool::AddPlane || s.tool == Tool::CollisionFloor) {
                char text[48];
                std::snprintf(text, sizeof(text), "%.2f m", length(sub(*at, last)));
                d.label(v3(*at), text, line, kChosenLabel);
            }
            if (s.tool == Tool::CollisionFloor && s.pending.size() == 1) {
                d.line({last[0], last[1], last[2]}, {(*at)[0], last[1], last[2]}, line, 1.5f);
                d.line({(*at)[0], last[1], last[2]}, {(*at)[0], last[1], (*at)[2]}, line, 1.5f);
                d.line({(*at)[0], last[1], (*at)[2]}, {last[0], last[1], (*at)[2]}, line, 1.5f);
                d.line({last[0], last[1], (*at)[2]}, {last[0], last[1], last[2]}, line, 1.5f);
            }
        }
    }

    // A face without a picture is drawn plain white, and a white shape has no form to the eye: the meshes that have
    // such faces show their edges even while they are not being edited.
    if (s.layers.mesh_wire && doc() != nullptr) {
        for (const me::Item& it : doc()->items()) {
            if (it.kind != me::Kind::Model || it.source.file.empty() || it.key == s.edit_key || !model_drawn(it))
                continue;
            const auto found = s.meshes.find(it.source.file);
            Space space;
            if (found == s.meshes.end() || !space_of(it.key, &space)) continue;
            const mesh::Mesh& plain = found->second.history.mesh();
            if (std::none_of(plain.faces.begin(), plain.faces.end(),
                             [](const mesh::Face& f) { return f.material < 0; }))
                continue;
            for (const mesh::Edge& e : mesh::edges(plain))
                d.line(v3(to_world(space, plain.points[static_cast<std::size_t>(e.first)])),
                       v3(to_world(space, plain.points[static_cast<std::size_t>(e.second)])), {0.1f, 0.1f, 0.12f, 0.8f},
                       1.5f);
        }
    }

    const std::optional<Open> open = open_mesh();
    if (!open) return false;
    const mesh::Mesh& now = open->session->history.mesh();
    const auto world = [&](int p) { return v3(to_world(open->space, now.points[static_cast<std::size_t>(p)])); };
    // Only what is in sight: the parts of faces turned away are left out, and Draw3D leaves out what a surface of
    // the depth picture hides.
    const Seen& seen = seen_parts(now, open->space);
    set_depth_mode(seen.all || s.layers.through_walls ? 0 : 1);
    if (s.layers.mesh_wire) {
        // Dark under light: the lines show on a white face and on a dark wall alike.
        Color wire = kMeshColor;
        wire.a = s.layers.opacity;
        const std::vector<mesh::Edge> all =
            seen.all ? mesh::edges(now) : std::vector<mesh::Edge>(seen.edges.begin(), seen.edges.end());
        for (const mesh::Edge& e : all)
            d.line(world(e.first), world(e.second), {0.05f, 0.05f, 0.08f, 0.7f * s.layers.opacity}, 3.5f);
        for (const mesh::Edge& e : all) d.line(world(e.first), world(e.second), wire, 1.2f);
    }
    if (s.element == Element::Vertex || s.tool == Tool::Cut || s.tool == Tool::DrawPolygon) {
        for (std::size_t i = 0; i < now.points.size() && now.points.size() < 4000; ++i)
            if (s.points.count(static_cast<int>(i)) == 0 && seen.points[i] != 0)
                d.knob(world(static_cast<int>(i)), 4.0f, {1, 1, 1, 0.8f});
    }
    for (const int p : s.points)
        if (p < static_cast<int>(now.points.size()) && seen.points[static_cast<std::size_t>(p)] != 0)
            d.knob(world(p), 7.0f, kSelected);
    for (const mesh::Edge& e : s.edges)
        if (e.second < static_cast<int>(now.points.size()) && (seen.all || seen.edges.count(e) != 0))
            d.line(world(e.first), world(e.second), kSelected, 3.5f);
    // The faces of the side of a split that is selected: its line lies exactly on the other side's.
    if (split_holds() && s_split.side >= 0 && s.element == s_split.element &&
        (s.element == Element::Edge ? s.edges == s_split.edges[static_cast<std::size_t>(s_split.side)]
                                    : s.points == s_split.points[static_cast<std::size_t>(s_split.side)])) {
        const Color side{1.0f, 0.55f, 0.1f, 0.9f};
        for (std::size_t f = 0; f < now.faces.size(); ++f) {
            if (seen.faces[f] == 0) continue;
            const std::vector<int>& v = now.faces[f].v;
            bool of = false;
            for (std::size_t i = 0; i < v.size() && !of; ++i)
                of = s.element == Element::Edge ? s.edges.count(mesh::edge_of(v[i], v[(i + 1) % v.size()])) != 0
                                                : s.points.count(v[i]) != 0;
            for (std::size_t i = 0; of && i < v.size(); ++i) {
                const mesh::Edge e = mesh::edge_of(v[i], v[(i + 1) % v.size()]);
                if (s.edges.count(e) == 0) d.line(world(e.first), world(e.second), side, 2.5f);
            }
        }
    }
    draw_crop(d);
    ImDrawList* back = ImGui::GetBackgroundDrawList();
    // The selected faces lighten with their own picture, like a selected model; with that off, a steady yellow.
    const ImU32 fill = state().layers.pulse_mode == 0 ? IM_COL32(255, 230, 50, 48) : pulse_fill();
    // Cut cell by cell of the depth picture where something stands before the faces; with the mesh shown through
    // itself, or without the picture, whole faces as they are.
    std::uint64_t content = std::hash<std::string>{}(s.edit_key) * 31u + open->session->history.revision();
    for (const int f : s.faces) content = content * 1099511628211ull + static_cast<std::uint64_t>(f + 1);
    const bool cut = !seen.all && !s.faces.empty() && fill_seen(1, content, fill, [&](auto& points, auto& triangles) {
        for (const me::Vec3& p : now.points) points.push_back(to_world(open->space, p));
        for (const int f : s.faces) {
            if (f >= static_cast<int>(now.faces.size()) || seen.faces[static_cast<std::size_t>(f)] == 0) continue;
            const std::vector<int>& v = now.faces[static_cast<std::size_t>(f)].v;
            for (std::size_t i = 1; i + 1 < v.size(); ++i) triangles.push_back({v[0], v[i], v[i + 1]});
        }
    });
    for (const int f : s.faces) {
        if (f >= static_cast<int>(now.faces.size()) || seen.faces[static_cast<std::size_t>(f)] == 0) continue;
        if (!cut && !in_sight(seen, to_world(open->space, mesh::face_centre(now, f)))) continue;
        const std::vector<int>& v = now.faces[static_cast<std::size_t>(f)].v;
        std::vector<ImVec2> screen;
        for (std::size_t i = 0; i < v.size(); ++i) {
            d.line(world(v[i]), world(v[(i + 1) % v.size()]), kSelected, 1.5f);
            float x = 0, y = 0;
            if (project(world(v[i]), &x, &y)) screen.push_back(ImVec2(x, y));
        }
        if (!cut && screen.size() == v.size()) {
            for (std::size_t i = 1; i + 1 < screen.size(); ++i)
                back->AddTriangleFilled(screen[0], screen[i], screen[i + 1], fill);
        }
    }
    if (s.tool == Tool::Cut && !io.WantCaptureMouse) {
        // Where the click would land, and the line it would cut from the point before.
        const CutSpot spot = cut_spot(*open);
        const Color knife{1.0f, 0.5f, 0.1f, 1.0f};
        if (spot.kind == CutSpot::Kind::Edge) d.line(world(spot.edge.first), world(spot.edge.second), knife, 3.0f);
        const bool chain = s_cut_last >= 0 && s_cut_last < static_cast<int>(now.points.size());
        if (spot.kind != CutSpot::Kind::None) {
            const Vec3 at = v3(to_world(open->space, spot.local));
            if (chain) d.line(world(s_cut_last), at, knife, 2.0f);
            d.knob(at, spot.kind == CutSpot::Kind::Point ? 9.0f : 6.0f, {1.0f, 0.9f, 0.2f, 1.0f});
        }
        if (chain) d.knob(world(s_cut_last), 8.0f, knife);
    }
    set_depth_mode(0);
    if (s.tool == Tool::Uv) return uv_tool(d, *open);
    if (s.tool == Tool::Weld && s.element != Element::Object && weld_overlay(d, *open)) return true;
    // The click that names the target of a merge is the world's, not a handle's.
    return s.element != Element::Object && !s_merge_click && gizmo(d, *open);
}

bool mesh_pick(const Pick& pick) {
    State& s = state();
    const me::Vec3 o = a3(pick.ray_origin), dir = a3(pick.ray_dir);
    if (s_merge_click) {
        s_merge_click = false;
        std::string target;
        double nearest = 1e30;
        // The model under the pointer other than the open one, which the faces to move belong to.
        if (doc() != nullptr)
            for (const me::Item& it : doc()->items()) {
                if (it.kind != me::Kind::Model || it.key == s.edit_key || !layer_shows(it)) continue;
                const std::shared_ptr<const WorldMesh> m = world_mesh(it.key);
                if (m == nullptr) continue;
                if (const auto t = ray_world_mesh(*m, o, dir, backs_shown(it.key)); t && *t < nearest) {
                    nearest = *t;
                    target = it.key;
                }
            }
        if (target.empty()) {
            s.status = "merge: the click is on no other model of the mod; nothing was changed";
        } else {
            merge_selected_into(target);
        }
        return true;
    }
    const bool many = s.tool == Tool::DrawPolygon || s.tool == Tool::AddWallStrip || s.tool == Tool::CollisionWall;
    if (s.tool == Tool::Cut && collision_knife_click()) return true;
    if (many && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && s.pending.size() >= 2) {
        finish_pending();
        return true;
    }
    switch (s.tool) {
        case Tool::AddQuad:
        case Tool::AddBox:
        case Tool::AddStairs:
            if (const auto at = click_point(pick)) add_shape(s.tool, {*at});
            return true;
        case Tool::AddPlane:
            if (const auto at = click_point(pick)) s.pending.push_back(*at);
            if (s.pending.size() == 2) add_shape(Tool::AddPlane, std::exchange(s.pending, {}));
            return true;
        case Tool::DrawPolygon: {
            const auto at = click_point(pick);
            if (!at) return true;
            if (s.pending.size() >= 3 && length(sub(*at, s.pending.front())) < 1e-6) {
                finish_pending();
            } else if (s.pending.empty() || length(sub(*at, s.pending.back())) > 1e-6) {
                s.pending.push_back(*at);
            }
            return true;
        }
        case Tool::AddWallStrip:
        case Tool::CollisionWall:
            if (const auto at = click_point(pick);
                at && (s.pending.empty() || length(sub(*at, s.pending.back())) > 1e-6))
                s.pending.push_back(*at);
            return true;
        case Tool::CollisionFloor: {
            const auto at = click_point(pick);
            if (!at) return true;
            s.pending.push_back(*at);
            if (s.pending.size() == 2 && doc() != nullptr) {
                const std::vector<me::Vec3> p = std::exchange(s.pending, {});
                doc()->begin_group("add a floor");
                const Result<std::string> added =
                    doc()->add_floor({std::min(p[0][0], p[1][0]), std::min(p[0][2], p[1][2])},
                                     {std::max(p[0][0], p[1][0]), std::max(p[0][2], p[1][2])}, p[0][1]);
                if (added) give_ground_material(added.value());
                doc()->end_group();
                if (added) select({added.value()});
                tell(static_cast<bool>(added), added ? "added " + added.value() : added.error());
            }
            return true;
        }
        case Tool::Measure:
            if (s.pending.size() >= 2) s.pending.clear();
            if (pick.hit) s.pending.push_back(a3(pick.point));
            return true;
        case Tool::Eyedropper:
            take_brush(o, dir);
            return true;
        case Tool::Paint: {
            if (!s.brush.taken) {
                s.status = "paint: take a picture first (the eyedropper, or the Textures panel)";
                return true;
            }
            const SessionHit hit = sessions_on_ray(o, dir);
            if (hit.face < 0) {
                s.status = "paint: click a face of an editable mesh of the mod";
                return true;
            }
            if (hit.key != s.edit_key) (void)edit_mesh(hit.key, Element::Face);
            MeshSession* m = edit_session();
            if (m != nullptr) lay_brush(m->history.edit("paint"), {hit.face});
            return true;
        }
        case Tool::Cut:
            if (const std::optional<Open> open = open_mesh()) {
                cut_at_pointer(*open);
            } else {
                // A collision floor lies on the floor of a model: the knife takes the floor when one is selected,
                // otherwise the model under the pointer, opened as a mesh, and a floor only where no model is.
                const me::Item* chosen =
                    s.selection.empty() || doc() == nullptr ? nullptr : doc()->find(s.selection.back());
                const bool floor_first = chosen != nullptr && chosen->kind == me::Kind::Floor;
                if (floor_first && knife_floor_click(o, dir)) {
                } else if (const std::string key = model_on_ray(o, dir, s.pick_game); !key.empty()) {
                    s.status =
                        "knife: the model is opened as an editable mesh of the mod; then click an edge, a "
                        "point or a face (to cut a collision floor select the floor first)";
                    open_mesh_named(key, Element::Vertex);
                } else if (!knife_floor_click(o, dir)) {
                    s.status = "knife: click a model (it is opened as an editable mesh) or a collision floor";
                }
            }
            return true;
        default:
            break;
    }
    if (s.element == Element::Object) {
        if (s.tool == Tool::Extrude)
            s.status = "extrude: open a mesh first (select it and press Tab), then select faces";
        return s.tool == Tool::Extrude;
    }
    if (const std::optional<Open> open = open_mesh()) select_part(pick, *open);
    return true;
}

void mesh_select_rectangle(float x0, float y0, float x1, float y1, bool add_to, bool remove) {
    State& s = state();
    const std::optional<Open> open = open_mesh();
    if (!open) return;
    const mesh::Mesh& now = open->session->history.mesh();
    const auto inside = [&](const mesh::Vec3& local) {
        float x = 0, y = 0;
        return project(v3(to_world(open->space, local)), &x, &y) && x >= x0 && x <= x1 && y >= y0 && y <= y1;
    };
    const Seen& seen = seen_parts(now, open->space);
    const auto point_inside = [&](int p) {
        const mesh::Vec3& local = now.points[static_cast<std::size_t>(p)];
        return seen.points[static_cast<std::size_t>(p)] != 0 && inside(local) &&
               in_sight(seen, to_world(open->space, local));
    };
    if (!add_to && !remove) clear_selection();
    const auto put = [remove](auto& set, const auto& value) {
        if (remove) {
            set.erase(value);
        } else {
            set.insert(value);
        }
    };
    switch (s.element) {
        case Element::Vertex:
            for (std::size_t i = 0; i < now.points.size(); ++i)
                if (point_inside(static_cast<int>(i))) put(s.points, static_cast<int>(i));
            break;
        case Element::Edge:
            for (const mesh::Edge& e : mesh::edges(now))
                if ((seen.all || seen.edges.count(e) != 0) && point_inside(e.first) && point_inside(e.second))
                    put(s.edges, e);
            break;
        case Element::Face:
            for (std::size_t f = 0; f < now.faces.size(); ++f)
                if (seen.faces[f] != 0 && inside(mesh::face_centre(now, static_cast<int>(f))) &&
                    in_sight(seen, to_world(open->space, mesh::face_centre(now, static_cast<int>(f)))))
                    put(s.faces, static_cast<int>(f));
            break;
        default:
            break;
    }
}

void mesh_keys() {
    State& s = state();
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && !io.KeyAlt && s.element != Element::Object && edit_session() != nullptr) {
        // The faces' own clipboard while a mesh is open.
        const char* action = ImGui::IsKeyPressed(ImGuiKey_C, false)   ? "copy"
                             : ImGui::IsKeyPressed(ImGuiKey_X, false) ? "cut"
                             : ImGui::IsKeyPressed(ImGuiKey_V, false) ? "paste"
                             : ImGui::IsKeyPressed(ImGuiKey_D, false) ? "duplicate"
                                                                      : nullptr;
        if (action != nullptr)
            if (const Result<void> done = mesh_action(action); !done) tell_failed(done.error());
        // With Ctrl, as for whole things: the bare letter is the flight's "left".
        if (ImGui::IsKeyPressed(ImGuiKey_A, false))
            if (const Result<void> done = mesh_action("select_all"); !done) tell_failed(done.error());
        if (ImGui::IsKeyPressed(ImGuiKey_R, false))
            if (const Result<void> done = mesh_action("loop_cut"); !done) tell_failed(done.error());
        if (ImGui::IsKeyPressed(ImGuiKey_U, false))
            if (const Result<void> done = mesh_action("subdivide"); !done) tell_failed(done.error());
        if (ImGui::IsKeyPressed(ImGuiKey_M, false)) {
            merge_by_click();
        }
    }
    if (io.KeyCtrl || io.KeyAlt) return;
    if (ImGui::IsKeyPressed(ImGuiKey_E)) set_tool(Tool::Extrude);
    if (ImGui::IsKeyPressed(ImGuiKey_P, false)) {
        // P with faces selected takes them out as a model of their own; with Shift, or with none, it is the polygon
        // tool.
        if (io.KeyShift || s.element == Element::Object || edit_session() == nullptr || s.faces.empty()) {
            set_tool(Tool::DrawPolygon);
        } else if (const Result<void> done = mesh_action("separate"); !done) {
            tell_failed(done.error());
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_K)) set_tool(Tool::Cut);
    if (ImGui::IsKeyPressed(ImGuiKey_B)) set_tool(Tool::Paint);
    if (ImGui::IsKeyPressed(ImGuiKey_I)) set_tool(Tool::Eyedropper);
    if (ImGui::IsKeyPressed(ImGuiKey_R)) set_tool(Tool::Measure);
    if (ImGui::IsKeyPressed(ImGuiKey_U, false)) start_uv_tool();
    if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
        if (!knife_end()) finish_pending();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !s.pending.empty()) s.pending.pop_back();
    if (s.element == Element::Object || edit_session() == nullptr) {
        // 5, 6, 7 on a selected model: straight into its points, edges or faces.
        const Element wanted = ImGui::IsKeyPressed(ImGuiKey_5)   ? Element::Vertex
                               : ImGui::IsKeyPressed(ImGuiKey_6) ? Element::Edge
                               : ImGui::IsKeyPressed(ImGuiKey_7) ? Element::Face
                                                                 : Element::Object;
        if (wanted != Element::Object) {
            if (s.selection.empty()) {
                s.status = "select a model first: its points, edges and faces are then edited in place";
            } else {
                open_mesh_named(s.selection.back(), wanted);
            }
        }
        return;
    }
    const auto act = [](const char* name) {
        if (const Result<void> done = mesh_action(name); !done) tell_failed(done.error());
    };
    if (ImGui::IsKeyPressed(ImGuiKey_5)) (void)edit_mesh(s.edit_key, Element::Vertex);
    if (ImGui::IsKeyPressed(ImGuiKey_6)) (void)edit_mesh(s.edit_key, Element::Edge);
    if (ImGui::IsKeyPressed(ImGuiKey_7)) (void)edit_mesh(s.edit_key, Element::Face);
    if (ImGui::IsKeyPressed(ImGuiKey_L)) act("select_linked");
    if (ImGui::IsKeyPressed(ImGuiKey_Equal) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd)) act("grow");
    if (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_X)) act("delete");
    if (ImGui::IsKeyPressed(ImGuiKey_M)) act("merge");
    if (ImGui::IsKeyPressed(ImGuiKey_Y, false)) act("split_parts");
    if (ImGui::IsKeyPressed(ImGuiKey_N)) act("flip");
    if (ImGui::IsKeyPressed(ImGuiKey_F)) focus_on({s.edit_key});
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        if (!s.pending.empty()) {
            s.pending.clear();
        } else if (knife_end()) {
        } else if (s.tool >= Tool::Extrude) {
            set_tool(Tool::Select);
        } else if (!s.points.empty() || !s.edges.empty() || !s.faces.empty()) {
            clear_selection();
        } else {
            leave_mesh();
        }
    }
}

Result<std::map<int, int>> mirror_mesh_part(const std::string& key, mesh::Mesh& m, std::set<int> faces,
                                            const std::set<int>& points, int axis) {
    using R = Result<std::map<int, int>>;
    Space space;
    if (!space_of(key, &space)) return R::fail("no editable mesh '" + key + "'");
    if (axis < 0 || axis > 2) return R::fail("mirror: the axis is x, y or z");
    // A face all of whose points are named is turned whole.
    for (std::size_t f = 0; f < m.faces.size(); ++f) {
        const std::vector<int>& v = m.faces[f].v;
        if (std::all_of(v.begin(), v.end(), [&points](int p) { return points.count(p) != 0; }))
            faces.insert(static_cast<int>(f));
    }
    std::set<int> all = mesh::points_of_faces(m, {faces.begin(), faces.end()});
    all.insert(points.begin(), points.end());
    if (all.empty()) return R::fail("mirror: select faces, edges or points");
    me::Vec3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    for (const int p : all) {
        const me::Vec3 at = to_world(space, m.points[static_cast<std::size_t>(p)]);
        for (std::size_t k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], at[k]);
            hi[k] = std::max(hi[k], at[k]);
        }
    }
    me::Vec3 normal{};
    normal[static_cast<std::size_t>(axis)] = 1.0;
    return R::ok(
        mesh::mirror_part(m, faces, points, dir_to_local(space, normal), to_local(space, mul(add(lo, hi), 0.5))));
}

static Result<void> do_mesh_action(const std::string& name) {
    using R = Result<void>;
    State& s = state();
    const std::optional<Open> open = open_mesh();
    if (!open) return R::fail("no mesh is open: select an editable mesh and press Tab");
    mesh::History& history = open->session->history;
    const mesh::Mesh& now = history.mesh();
    const std::set<int> points = selected_points(now);

    if (name == "paste") {
        paste_faces_named();
        return R::ok();
    }
    if (name == "copy" || name == "cut" || name == "duplicate" || name == "separate") {
        // The faces every point of which is selected count too, whatever kind is being selected.
        std::vector<int> faces = selected_faces();
        if (s.element != Element::Face)
            for (std::size_t f = 0; f < now.faces.size(); ++f) {
                const std::vector<int>& v = now.faces[f].v;
                if (std::all_of(v.begin(), v.end(), [&points](int p) { return points.count(p) != 0; }))
                    faces.push_back(static_cast<int>(f));
            }
        const std::string key = s.edit_key;
        Result<std::string> done = Result<std::string>::fail("");
        if (name == "duplicate") {
            done = faces_duplicate(key, faces);
        } else if (name == "separate") {
            if (!s_name_wish && s.ask_names) {
                with_mesh_name("The selected faces become a mesh of their own. Its name:",
                               stem_of(free_file(stem_of(open->session->file) + "_part")), [] {
                                   if (const Result<void> again = mesh_action("separate"); !again)
                                       tell_failed(again.error());
                               });
                return R::ok();
            }
            done = faces_separate(key, faces);
            // The new model is the thing to work on now, where the faces stood.
            if (done && !s.selection_made.empty()) {
                leave_mesh();
                select({std::exchange(s.selection_made, {})});
                set_tool(Tool::Move);
            }
        } else {
            done = faces_copy(key, faces, name == "cut");
        }
        if (!done) return R::fail(done.error());
        s.status = done.value();
        return R::ok();
    }
    if (name == "select_all") {
        clear_selection();
        if (s.element == Element::Vertex) {
            for (std::size_t i = 0; i < now.points.size(); ++i) s.points.insert(static_cast<int>(i));
        } else if (s.element == Element::Edge) {
            for (const mesh::Edge& e : mesh::edges(now)) s.edges.insert(e);
        } else {
            for (std::size_t i = 0; i < now.faces.size(); ++i) s.faces.insert(static_cast<int>(i));
        }
        return R::ok();
    }
    if (name == "select_none") {
        clear_selection();
        return R::ok();
    }
    if (name == "select_linked" || name == "grow") {
        // Through the faces: the parts the selection touches, then back to the kind being selected.
        std::vector<int> seed;
        for (std::size_t f = 0; f < now.faces.size(); ++f) {
            const std::vector<int>& v = now.faces[f].v;
            if (s.element == Element::Face
                    ? s.faces.count(static_cast<int>(f)) != 0
                    : std::any_of(v.begin(), v.end(), [&points](int p) { return points.count(p) != 0; }))
                seed.push_back(static_cast<int>(f));
        }
        if (seed.empty()) return R::fail("select something first");
        const std::vector<int> wider = name == "grow" ? mesh::grow_faces(now, seed) : mesh::linked_faces(now, seed);
        const std::vector<int>& faces = s.element == Element::Face || name == "select_linked" ? wider : seed;
        if (s.element == Element::Face) {
            s.faces = {wider.begin(), wider.end()};
        } else if (s.element == Element::Vertex) {
            s.points = mesh::points_of_faces(now, faces);
        } else {
            const std::set<int> in = mesh::points_of_faces(now, faces);
            for (const mesh::Edge& e : mesh::edges(now))
                if (in.count(e.first) != 0 && in.count(e.second) != 0) s.edges.insert(e);
        }
        return R::ok();
    }
    if (name == "delete") {
        if (points.empty()) return R::fail("nothing is selected");
        mesh::Mesh& m = history.edit("delete");
        if (s.element == Element::Face) {
            mesh::remove_faces(m, selected_faces());
            mesh::compact(m);
        } else if (s.element == Element::Edge) {
            std::vector<int> faces;
            for (const mesh::Edge& e : s.edges)
                for (const int f : mesh::faces_of_edge(m, e)) faces.push_back(f);
            std::sort(faces.begin(), faces.end());
            faces.erase(std::unique(faces.begin(), faces.end()), faces.end());
            mesh::remove_faces(m, faces);
            mesh::compact(m);
        } else {
            mesh::remove_points(m, points);
        }
        clear_selection();
        return R::ok();
    }
    if (name == "flip") {
        if (const R ok = need_faces(); !ok) return ok;
        mesh::flip(history.edit("flip"), selected_faces());
        return R::ok();
    }
    if (name == "mirror_x" || name == "mirror_y" || name == "mirror_z") {
        if (points.empty()) return R::fail("mirror: select faces, edges or points");
        // In face mode the chosen faces only: one between them that is not chosen stays.
        const bool by_faces = s.element == Element::Face;
        const Result<std::map<int, int>> done = mirror_mesh_part(
            s.edit_key, history.edit("mirror"), s.faces, by_faces ? std::set<int>{} : points, name.back() - 'x');
        if (!done) {
            history.cancel();
            return R::fail(done.error());
        }
        const auto now_at = [&done](int p) {
            const auto it = done.value().find(p);
            return it != done.value().end() ? it->second : p;
        };
        if (s.element == Element::Vertex) {
            s.points.clear();
            for (const int p : points) s.points.insert(now_at(p));
        } else if (s.element == Element::Edge) {
            const std::set<mesh::Edge> chosen = std::exchange(s.edges, {});
            const std::vector<mesh::Edge> there = mesh::edges(history.mesh());
            const std::set<mesh::Edge> known(there.begin(), there.end());
            for (const mesh::Edge& e : chosen) {
                const mesh::Edge moved = mesh::edge_of(now_at(e.first), now_at(e.second));
                s.edges.insert(known.count(moved) != 0 ? moved : e);
            }
        }
        s.status = std::string("mirrored along ") + name.back();
        if (!done.value().empty())
            s.status += "; " + count_of(done.value().size(), "point") + " shared with other faces came apart from them";
        return R::ok();
    }
    if (name == "double_sided_on" || name == "double_sided_off") {
        if (const R ok = need_faces(); !ok) return ok;
        mesh::set_double_sided(history.edit("two sides"), selected_faces(), name == "double_sided_on");
        return R::ok();
    }
    if (name == "merge") {
        if (points.size() < 2) return R::fail("merge: select two or more points");
        const Result<int> kept = mesh::merge_points(history.edit("merge"), points);
        if (!kept) {
            history.cancel();
            return R::fail(kept.error());
        }
        clear_selection();
        if (s.element == Element::Vertex) s.points.insert(kept.value());
        return R::ok();
    }
    if (name == "weld") {
        weld_these(*open, weld_found(*open));
        return R::ok();
    }
    if (name == "subdivide") {
        if (const R ok = need_faces(); !ok) return ok;
        const std::vector<int> made = mesh::subdivide_faces(history.edit("subdivide"), selected_faces(), s_num.cuts);
        clear_selection();
        s.faces.insert(made.begin(), made.end());
        s.status = "subdivided into " + std::to_string(made.size()) + " faces";
        return R::ok();
    }
    if (name == "loop_cut") {
        if (s.edges.empty()) return R::fail("loop cut: select an edge (the cut runs round its ring of quads), or two");
        const mesh::Edge start = *s.edges.begin();
        const std::set<mesh::Edge> only = s.edges;
        const Result<std::vector<int>> made =
            mesh::loop_cut(history.edit("loop cut"), start, 0.5, only.size() > 1 ? &only : nullptr);
        if (!made) {
            history.cancel();
            return R::fail("loop cut: " + made.error());
        }
        clear_selection();
        s.element = Element::Vertex;
        s.points.insert(made.value().begin(), made.value().end());
        s.status = "loop cut: " + std::to_string(made.value().size()) + " new points";
        return R::ok();
    }
    if (name.starts_with("uv_")) return uv_action(name);
    if (name == "split_parts" || name == "split_points" || name == "split_edges" || name == "split_faces") {
        const bool any = name == "split_parts";
        if (name == "split_points" || (any && s.element == Element::Vertex)) return split_selected_points(history);
        if (name == "split_edges" || (any && s.element == Element::Edge)) return split_selected_edges(history);
        return split_selected_faces(history);
    }
    if (name == "other_side" || name == "whole_piece") {
        if (!split_holds())
            return R::fail(std::string(name == "other_side" ? "other side" : "whole piece") +
                           ": only after a split, until the mesh is cut or joined again");
        if (name == "other_side") {
            select_split_side((s_split.side + 1) % s_split.count());
            s.status =
                "side " + std::to_string(s_split.side + 1) + " of " + std::to_string(s_split.count()) + " is selected";
            return R::ok();
        }
        select_split_side(std::max(s_split.side, 0));
        const Result<void> done = mesh_action("select_linked");
        const std::set<int> piece = selected_points(now);
        const auto reaches = [&](int side) {
            const std::set<int> of = s_split.element == Element::Edge
                                         ? mesh::points_of_edges({s_split.edges[static_cast<std::size_t>(side)].begin(),
                                                                  s_split.edges[static_cast<std::size_t>(side)].end()})
                                         : s_split.points[static_cast<std::size_t>(side)];
            return std::all_of(of.begin(), of.end(), [&piece](int p) { return piece.count(p) != 0; });
        };
        int joined = 0;
        for (int i = 0; i < s_split.count(); ++i) joined += i != s_split.side && reaches(i) ? 1 : 0;
        s.status = "everything joined to side " + std::to_string(s_split.side + 1) + " is selected";
        if (joined != 0) s.status += "; the mesh still hangs together round the line, so the other side is in it too";
        return done;
    }
    if (name == "split") {
        if (s.edges.empty()) return R::fail("add middle point: select edges (the Edges button)");
        mesh::Mesh& m = history.edit("add middle points");
        const std::vector<mesh::Edge> edges(s.edges.begin(), s.edges.end());
        clear_selection();
        s.element = Element::Vertex;
        for (const mesh::Edge& e : edges)
            if (const Result<int> made = mesh::split_edge(m, e, 0.5)) s.points.insert(made.value());
        return R::ok();
    }
    if (name == "connect") {
        if (s.element != Element::Vertex || s.points.size() != 2)
            return R::fail("connect: select two points of one face");
        const int a = *s.points.begin(), b = *s.points.rbegin();
        mesh::Mesh& m = history.edit("connect");
        for (std::size_t f = 0; f < m.faces.size(); ++f)
            if (mesh::split_face(m, static_cast<int>(f), a, b)) return R::ok();
        history.cancel();
        return R::fail("connect: no face has both points apart from each other");
    }
    if (name == "move") {
        if (points.empty()) return R::fail("nothing is selected");
        mesh::translate(history.edit("move"), points,
                        dir_to_local(open->space, {s_num.move[0], -s_num.move[1], s_num.move[2]}));
        return R::ok();
    }
    if (name == "rotate") {
        if (points.empty()) return R::fail("nothing is selected");
        transform_world(history.edit("rotate"), open->space, points,
                        turn_about(kWorldAxes[s_num.turn_axis], s_num.turn), selection_pivot(now, open->space, points));
        return R::ok();
    }
    if (name == "scale") {
        if (points.empty()) return R::fail("nothing is selected");
        const me::Vec3 pivot = selection_pivot(now, open->space, points);
        transform_world(history.edit("scale"), open->space, points,
                        {s_num.size[0], 0, 0, 0, s_num.size[1], 0, 0, 0, s_num.size[2]}, pivot);
        return R::ok();
    }
    if (name == "extrude") {
        if (s.element == Element::Vertex || points.empty()) return R::fail("extrude: select faces or edges");
        const me::Vec3 out = extrude_direction(now, open->space);
        mesh::Mesh& m = history.edit("extrude");
        const std::set<int> moved = begin_extrude(m);
        mesh::translate(m, moved, dir_to_local(open->space, mul(out, s_num.extrude)));
        return R::ok();
    }
    if (name == "paint") {
        if (const R ok = need_faces(); !ok) return ok;
        if (!s.brush.taken) return R::fail("take a picture first (the eyedropper, or the list below)");
        lay_brush(history.edit("paint"), selected_faces());
        return R::ok();
    }
    return R::fail("no mesh action '" + name + "'");
}

Result<void> mesh_action(const std::string& name) {
    const MeshSession* before = edit_session();
    const std::uint32_t revision = before != nullptr ? before->history.revision() : 0;
    const Result<void> done = do_mesh_action(name);
    MeshSession* open = edit_session();
    if (!done || open == nullptr || open != before || open->history.revision() == revision ||
        !open->history.cancel_if_unchanged())
        return done;
    trim_selection(open->history.mesh());
    state().status = name + ": nothing changed";
    return done;
}

namespace {
bool s_context_wanted = false;
}

void open_context_menu() { s_context_wanted = true; }

// The menu of a right click over the picture: what is done most with the selection, each with its key.
void draw_context_menu() {
    State& s = state();
    constexpr const char* kId = "mapedit.context";
    if (std::exchange(s_context_wanted, false)) ImGui::OpenPopup(kId);
    if (!ImGui::BeginPopup(kId)) return;
    // Closed a frame after Esc: while the menu is still open the key does not reach the editor's own Esc, which
    // would drop the selection the menu was opened for.
    static bool closing = false;
    if (std::exchange(closing, false)) ImGui::CloseCurrentPopup();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) closing = true;
    const bool in_mesh = s.element != Element::Object && edit_session() != nullptr;
    const std::string chosen = s.selection.empty() ? std::string() : s.selection.back();
    const me::Item* it = doc() != nullptr && !chosen.empty() ? doc()->find(chosen) : nullptr;
    const bool model = it != nullptr && it->kind == me::Kind::Model;
    if (in_mesh) {
        draw_op_menu();
        ImGui::Separator();
        if (ImGui::MenuItem("Leave the mesh", "Tab")) leave_mesh();
    } else {
        const bool own = it != nullptr;
        ImGui::TextDisabled("%s", chosen.empty() ? "nothing selected" : chosen.c_str());
        if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, own))
            defer([keys = s.selection, step = s.step] { (void)duplicate_keys(keys, {step, 0.0, 0.0}); });
        if (ImGui::MenuItem("Combine into one model", "Ctrl+J", false, s.selection.size() > 1)) join_named(s.selection);
        if (ImGui::MenuItem("Make its own mesh (not shared with the copies)", nullptr, false, shares_mesh(s.selection)))
            ask_unique(s.selection);
        if (ImGui::MenuItem("Edit its faces", "Tab", false, model || find_piece(chosen) != nullptr))
            open_mesh_named(chosen, Element::Face);
        if (ImGui::MenuItem("Texture", "U", false, model)) defer([] { start_uv_tool(); });
        if (ImGui::MenuItem("Mirror", "M", false, own)) defer([keys = s.selection] { (void)mirror_keys(keys, 0); });
        if (ImGui::MenuItem("Paste the copied faces as a new model", "Ctrl+V", false, face_clip_filled()))
            paste_faces_named();
        if (ImGui::MenuItem("Delete", "Del", false, own)) defer([keys = s.selection] { (void)remove_keys(keys); });
    }
    if (ImGui::MenuItem("Rename the mesh...", nullptr, false, model && !it->source.file.empty())) {
        const std::string key = in_mesh ? s.edit_key : chosen;
        with_mesh_name(
            "Another name for this mesh (its model id and files):", stem_of(it->source.file),
            [key] {
                const std::string name = std::exchange(s_name_wish, std::nullopt).value_or(std::string());
                const Result<std::string> renamed = rename_mesh(key, name);
                tell(static_cast<bool>(renamed), renamed ? renamed.value() : renamed.error());
            },
            true);
    }
    ImGui::EndPopup();
}

// --- what the panels take (map_editor_mesh_internal.h) ---

bool mesh_placed() { return open_mesh().has_value(); }

me::Vec3 mesh_to_world(const me::Vec3& local) {
    const std::optional<Open> open = open_mesh();
    return open ? to_world(open->space, local) : local;
}

me::Vec3 mesh_to_local(const me::Vec3& world) {
    const std::optional<Open> open = open_mesh();
    return open ? to_local(open->space, world) : world;
}

void mesh_scale_world(mesh::Mesh& m, const std::set<int>& points, const me::Vec3& factor, const me::Vec3& about) {
    if (const std::optional<Open> open = open_mesh())
        transform_world(m, open->space, points, {factor[0], 0, 0, 0, factor[1], 0, 0, 0, factor[2]}, about);
}

std::set<int> mesh_selected_points(const mesh::Mesh& m) { return selected_points(m); }

Result<std::string> new_mesh_with_quad(const me::Vec3& at, const std::string& name) {
    const Result<std::string> made = new_mesh(at, name);
    if (!made) return made;
    (void)edit_mesh(made.value(), Element::Face);
    mesh::Mesh& m = edit_session()->history.edit("quad");
    (void)mesh::add_quad(m, {0, 0, 0}, state().primitive_size[0], state().primitive_size[2]);
    texture_new_faces(m, faces_from(m, 0));
    return made;
}

std::string mesh_file_stem(const std::string& file) { return stem_of(file); }

bool& merge_click_waits() { return s_merge_click; }
void merge_selected_faces_into(const std::string& target) { merge_selected_into(target); }

MeshCrop& mesh_crop() { return s_crop; }
void fit_mesh_crop() {
    if (const std::optional<Open> open = open_mesh()) fit_crop(*open);
}

void list_picture_files() { list_all_pictures(); }
void take_picture(const std::string& path, int palette) { choose_picture(path, palette); }
void texture_panel_drawn() { s_texture_panel_frame = ImGui::GetFrameCount(); }

}  // namespace sh::tools::mapedit
