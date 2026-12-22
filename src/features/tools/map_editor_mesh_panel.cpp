// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The Mesh and the Textures panels of the map editor (docs/modding/map-editor.md, "Meshes" and "Textures"). What
// their buttons do is in map_editor_mesh.cpp and map_editor_uv.cpp.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include "features/tools/asset_views.h"
#include "features/tools/editor_style.h"
#include "features/tools/flow.h"
#include "features/tools/map_editor_internal.h"
#include "features/tools/map_editor_mesh_internal.h"
#include "features/tools/tools_internal.h"
#include "render/scene/area_cells.h"
#include "render/scene/materials.h"
#include "render/scene/scene.h"

namespace sh::tools::mapedit {

namespace {

me::Vec3 add(const me::Vec3& a, const me::Vec3& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
me::Vec3 sub(const me::Vec3& a, const me::Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
me::Vec3 mul(const me::Vec3& a, double k) { return {a[0] * k, a[1] * k, a[2] * k}; }
double length(const me::Vec3& a) { return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); }
me::Vec3 a3(const Vec3& a) { return {a.x, a.y, a.z}; }

void act(const char* action) {
    if (const Result<void> done = mesh_action(action); !done) tell_failed(done.error());
}

// The end of the name line of a vector: the button that does it.
constexpr int kApplyCells = 3;
void apply_button(const char* action, const char* tip) {
    if (style::button("Apply", {.tip = tip, .width = ImGui::GetFrameHeight() * static_cast<float>(kApplyCells)}))
        act(action);
}

void said(const Result<std::string>& done) { tell(static_cast<bool>(done), done ? done.value() : done.error()); }

// The box and the plane the mesh is cropped by.
void draw_crop_rows() {
    State& s = state();
    MeshCrop& crop = mesh_crop();
    if (crop.of != s.edit_key) fit_mesh_crop();
    style::check_row("Show the box", &crop.show, "The box in the view.");
    if (style::vector_row("From", crop.lo.data(), 3, 0.02f, "%.2f", false, 0,
                          "The corner of the box with the lower numbers, world metres; up is negative."))
        crop.show = true;
    if (style::vector_row("To", crop.hi.data(), 3, 0.02f, "%.2f", false, 0,
                          "The corner of the box with the higher numbers, world metres."))
        crop.show = true;
    if (style::flow("Fit to the selection",
                    {.tip = "The box of the selected points, or of the whole mesh when none is selected."}, true)) {
        fit_mesh_crop();
        crop.show = true;
    }
    if (style::flow("Crop to the box", {.tip = "Deletes what is outside the box; the faces its sides cross are cut "
                                               "there, their pictures cut with them."}))
        said(mesh_crop_box(s.edit_key, crop.lo, crop.hi));
    ImGui::Spacing();
    static constexpr style::Segment kAxes[] = {{"X"}, {"Y"}, {"Z"}};
    if (const int axis = style::choice_row("Plane across", kAxes, crop.axis,
                                           "A plane through the last clicked point of the world, across this axis.");
        axis >= 0)
        crop.axis = axis;
    style::check_row("Other side", &crop.far_side,
                     "Off: the part with the smaller numbers goes; on: the part with the larger ones.");
    const bool picked = last_pick().hit;
    if (style::button("Cut away", {.tip = "Deletes the part of the mesh on that side of the plane, cutting the faces "
                                          "the plane crosses.",
                                   .blocked = picked ? nullptr : "Click a point of the world first."})) {
        me::Vec3 n{0, 0, 0};
        n[static_cast<std::size_t>(crop.axis)] = crop.far_side ? -1.0 : 1.0;
        said(mesh_crop_plane(s.edit_key, a3(last_pick().point), n));
    }
}

}  // namespace

// Where the selected faces go: another model of the map, by a click or from the list.
void draw_merge_row() {
    State& s = state();
    const char* const blocked = s.faces.empty() ? "Select faces first." : nullptr;
    static constexpr const char* kTip =
        "The selected faces leave this mesh for the mesh of another model, where they stand and with their pictures; "
        "points within the weld distance of its points are sewn. The target keeps its name. A model that is not an "
        "editable mesh yet is made one.";
    if (style::button(merge_click_waits() ? "Click the other model...###merge" : "Merge into another mesh...###merge",
                      {.icon = Icon::Merge,
                       .key = "Ctrl+M",
                       .tip = kTip,
                       .blocked = blocked,
                       .width = -1.0f,
                       .on = merge_click_waits()})) {
        merge_click_waits() = !merge_click_waits();
        if (merge_click_waits()) s.status = "merge: click the model the selected faces go into (Esc gives it up)";
    }
    ImGui::BeginDisabled(blocked != nullptr);
    style::row("Or into", "The same, the model chosen by its name.");
    if (ImGui::BeginCombo("##merge_into", "Choose...")) {
        if (doc() != nullptr)
            for (const me::Item& it : doc()->items()) {
                if (it.kind != me::Kind::Model || it.key == s.edit_key) continue;
                const MeshSession* m = session_of(it.key);
                const std::string row = it.id + (m != nullptr ? "  (" + mesh_file_stem(m->file) + ")" : std::string());
                if (ImGui::Selectable(row.c_str())) merge_selected_faces_into(it.key);
            }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (merge_click_waits() && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) merge_click_waits() = false;
}

// The name of the mesh a placed model draws, and another one for it.
void draw_name_rows(const std::string& key) {
    const me::Item* it = doc() != nullptr ? doc()->find(key) : nullptr;
    if (it == nullptr || it->kind != me::Kind::Model) return;
    style::value_row("Object", it->id);
    style::value_row("Model id", it->model_name);
    if (it->source.file.empty()) {
        style::note("A model of the game: it gets a name when it is made editable.");
        return;
    }
    static std::string shown_for;
    static char text[48] = "";
    const std::string name = mesh_file_stem(it->source.file);
    if (shown_for != key + "|" + name) {
        shown_for = key + "|" + name;
        std::snprintf(text, sizeof(text), "%s", name.c_str());
    }
    style::path_row("Mesh file", it->source.file);
    constexpr const char* kTip =
        "Another name for this mesh: its model id, its glb and its editable source, and every model and file of the "
        "mod that names it. One step of the undo list; the files follow with the next save. Small letters, digits and "
        "_.";
    style::row("Mesh name", kTip);
    bool go = ImGui::InputText("##mesh_name", text, sizeof(text), ImGuiInputTextFlags_EnterReturnsTrue);
    // Only a changed name can be given: the button comes with it, in the column of the fields.
    if (name != text) {
        style::row("##rename");
        go = style::button("Rename", {.key = "Enter", .tip = kTip, .width = -1.0f}) || go;
    }
    if (go && name != text) {
        defer([key, wanted = std::string(text)] { said(rename_mesh(key, wanted)); });
    }
}

namespace {

// The coordinates of what is selected, typed or dragged: one step of the undo list per field touched.
void draw_selection_coords(MeshSession& m) {
    State& s = state();
    static bool local = false;
    static int gesture = 0;
    const mesh::Mesh& now = m.history.mesh();
    const std::set<int> points = mesh_selected_points(now);
    if (points.empty() || !mesh_placed()) {
        style::note("Select points, edges or faces: their place and size are set here.");
        return;
    }
    static constexpr style::Segment kSpaces[] = {{"World", Icon::Nothing, nullptr, "Metres of the map."},
                                                 {"Model", Icon::Nothing, nullptr, "The model's own metres."}};
    if (const int space = style::choice_row("Space", kSpaces, local ? 1 : 0); space >= 0) local = space == 1;
    const auto shown = [&](int p) {
        const me::Vec3& at = now.points[static_cast<std::size_t>(p)];
        return local ? at : mesh_to_world(at);
    };
    const auto stored = [&](const me::Vec3& at) { return local ? at : mesh_to_local(at); };
    me::Vec3 centre{}, lo = shown(*points.begin()), hi = lo;
    for (const int p : points) {
        const me::Vec3 at = shown(p);
        centre = add(centre, at);
        for (std::size_t a = 0; a < 3; ++a) lo[a] = std::min(lo[a], at[a]), hi[a] = std::max(hi[a], at[a]);
    }
    centre = mul(centre, 1.0 / static_cast<double>(points.size()));
    // A field taken in hand starts a step; all it does until it is let go is that one step.
    const auto touched = [] {
        if (ImGui::IsItemActivated()) gesture = next_mesh_gesture();
    };
    const auto change = [&](const char* label, const std::set<int>& which,
                            const std::function<void(mesh::Mesh&)>& act_on) {
        mesh::Mesh& edited = m.history.edit(label, gesture);
        const mesh::UvKeep kept = s.keep_texture ? mesh::uv_keep(edited, which) : mesh::UvKeep{};
        act_on(edited);
        mesh::uv_keep_apply(edited, kept, which);
    };
    const float speed = static_cast<float>(std::max(0.005, s.step * 0.2));

    me::Vec3 typed = centre;
    const bool moved =
        style::vector_row(points.size() == 1 ? "Position" : "Middle", typed.data(), 3, speed, "%.4f", false, 0,
                          "Metres; Y grows downward. Drag a number, or double click and type: "
                          "everything selected moves by the difference.");
    touched();
    if (moved && length(sub(typed, centre)) > 1e-12) {
        const me::Vec3 by = sub(stored(typed), stored(centre));
        change("move", points, [&](mesh::Mesh& edited) { mesh::translate(edited, points, by); });
    }

    const me::Vec3 size = sub(hi, lo);
    if (points.size() > 1) {
        me::Vec3 wanted = size;
        const bool sized = style::vector_row("Size", wanted.data(), 3, speed, "%.4f", false, 0,
                                             "The box of the selection. A new number sizes the selection along that "
                                             "axis about its middle; a flat side (0) stays flat.");
        touched();
        if (sized) {
            me::Vec3 factor{1, 1, 1};
            bool any = false;
            for (std::size_t a = 0; a < 3; ++a)
                if (size[a] > 1e-6 && wanted[a] > 1e-6 && std::abs(wanted[a] - size[a]) > 1e-12)
                    factor[a] = wanted[a] / size[a], any = true;
            if (any)
                change("scale", points, [&](mesh::Mesh& edited) {
                    if (local) {
                        for (const int p : points) {
                            me::Vec3& at = edited.points[static_cast<std::size_t>(p)];
                            for (std::size_t a = 0; a < 3; ++a) at[a] = centre[a] + (at[a] - centre[a]) * factor[a];
                        }
                    } else {
                        mesh_scale_world(edited, points, factor, centre);
                    }
                });
        }
    }

    constexpr std::size_t kRows = 16;
    if (points.size() > 1 && points.size() <= kRows && style::quiet_section("Each point", true)) {
        for (const int p : points) {
            const me::Vec3 at = shown(p);
            me::Vec3 put = at;
            ImGui::PushID(p);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%d", p);
            style::item_tip("The number of the point in the mesh.");
            ImGui::SameLine(style::px(40));
            const bool set =
                style::axis_fields("##at", put.data(), 3, speed, "%.3f", false, 0, ImGui::GetContentRegionAvail().x);
            touched();
            if (set && length(sub(put, at)) > 1e-12)
                change("move", {p},
                       [&](mesh::Mesh& edited) { edited.points[static_cast<std::size_t>(p)] = stored(put); });
            ImGui::PopID();
        }
    } else if (points.size() > kRows) {
        style::note("Up to %zu selected points have a row each.", kRows);
    }
    if (style::quiet_section("Q12 values")) {
        const style::Font mono(style::Face::Mono);
        const auto q12_row = [](const char* name, const me::Vec3& v) {
            char text[64];
            std::snprintf(text, sizeof(text), "%d  %d  %d", me::to_q12(v[0]), me::to_q12(v[1]), me::to_q12(v[2]));
            style::value_row(name, text);
        };
        q12_row(points.size() == 1 ? "Position" : "Middle", centre);
        if (points.size() > 1) q12_row("Size", size);
    }
}

// The selection moved, turned and sized by numbers instead of to them.
void draw_by_numbers() {
    MeshNumbers& n = mesh_numbers();
    (void)style::vector_row(
        "Move by", n.move, 3, 0.02f, "%.3f", false, 0, "Metres; Y grows downward.",
        [] { apply_button("move", "Moves the selection by so many metres."); }, kApplyCells);
    style::row("Turn by",
               "Degrees about the axis through the middle of the selection; the ring of the Rotate tool "
               "uses the same axis. Y is upright.");
    {
        const float room = ImGui::GetContentRegionAvail().x, gap = style::px(4);
        const float apply = ImGui::GetFrameHeight() * static_cast<float>(kApplyCells);
        const float field = std::floor((room - apply - 2.0f * gap) * 0.5f);
        ImGui::SetNextItemWidth(field);
        {
            const style::Font mono(style::Face::Mono);
            ImGui::DragScalar("##turn", ImGuiDataType_Double, &n.turn, 0.5f, nullptr, nullptr, "%.1f\xC2\xB0");
        }
        ImGui::SameLine(0.0f, gap);
        ImGui::SetNextItemWidth(field);
        ImGui::Combo("##axis", &n.turn_axis, "X\0Y\0Z\0");
        ImGui::SameLine(0.0f, gap);
        ImGui::PushID("turn");
        apply_button("rotate", "Turns the selection by so many degrees.");
        ImGui::PopID();
    }
    (void)style::vector_row(
        "Scale by", n.size, 3, 0.01f, "%.3f", false, 0,
        "How many times larger along each axis, about the middle of the selection.",
        [] { apply_button("scale", "Sizes the selection."); }, kApplyCells);
    style::row("Extrude by",
               "The selected faces or edges out by so many metres: faces along their normal, edges upward.",
               ImGui::GetFrameHeight() * static_cast<float>(kApplyCells));
    {
        const style::Font mono(style::Face::Mono);
        ImGui::DragScalar("##extrude", ImGuiDataType_Double, &n.extrude, 0.01f, nullptr, nullptr, "%.3f m");
    }
    ImGui::SameLine();
    ImGui::PushID("extrude");
    apply_button("extrude", "Pulls the selected faces or edges out.");
    ImGui::PopID();
    (void)style::integer_row("Cuts", &n.cuts, 1, 16, "Subdivide puts so many new points on each edge.");
}

void draw_new_meshes(bool open) {
    State& s = state();
    MeshNumbers& n = mesh_numbers();
    if (!style::section("New mesh", open)) return;
    (void)style::text_row("Name", n.name, sizeof(n.name), "",
                          "The name of the next new mesh: of this button and of the Add tools.");
    if (style::button("Create at the clicked point",
                      {.icon = Icon::AddQuad,
                       .tip = "A new mesh of one quad of the size below, open for editing.",
                       .blocked = last_pick().hit ? nullptr : "Click a point of the world first.",
                       .width = -1.0f})) {
        const Result<std::string> made = new_mesh_with_quad(a3(last_pick().point), n.name);
        tell(static_cast<bool>(made), made ? "a new mesh: " + made.value() : made.error());
    }
    if (style::vector_row("Size of new shapes", s.primitive_size, 3, 0.02f, "%.2f", false, 0,
                          "Width, height and depth of what the Add tools make, metres."))
        for (double& v : s.primitive_size) v = std::clamp(v, 0.05, 200.0);
    (void)style::integer_row("Steps of stairs", &s.stairs_steps, 1, 64);
    s.stairs_steps = std::clamp(s.stairs_steps, 1, 64);
}

void draw_face_collision() {
    const auto made = [](const Result<std::string>& done) {
        if (!done) tell_failed(done.error());
    };
    const char* const blocked = state().faces.empty() ? "Select faces first." : nullptr;
    if (style::button("Find floors and walls...",
                      {.icon = Icon::CollisionFloor,
                       .tip = "Reads the selected faces the way \"Collision from the model\" reads a whole model: "
                              "floors, stairs, walls and columns are shown and you tick what becomes collision (the "
                              "Collision panel).",
                       .width = -1.0f}))
        defer([] { colgen_open(); });
    if (style::flow("One ramp for stairs",
                    {.tip = "Select the treads of a staircase, or all of it: ONE floor with a slope is laid under "
                            "them, from the floor at the foot to the landing at the top, the way the game's own "
                            "stairs are stored. A character walks up it smoothly (he does not step up onto a lip). "
                            "It gives ground only inside its rectangle; its corner heights are in the Inspector. "
                            "Stairs across the axes get the rectangle round them.",
                     .blocked = blocked},
                    true))
        made(ramp_from_faces());
    if (style::flow("A floor per level face",
                    {.tip = "A level floor over the box of every level face. It covers the whole metre squares it "
                            "reaches and the highest one wins, and a character does not climb a lip between two of "
                            "them: for steps use the ramp.",
                     .blocked = blocked}))
        made(collision_from_faces(1));
    if (style::flow("Walls from upright faces",
                    {.tip = "A wall along every upright face, as tall as the face.", .blocked = blocked}))
        made(collision_from_faces(2));
    if (style::flow("Floors and walls",
                    {.tip = "A floor from every level face and a wall along every upright one. They are things of the "
                            "mod's collision: select and change them like the ones drawn by hand.",
                     .blocked = blocked}))
        made(collision_from_faces(0));
}

// No mesh is open: what is selected, and what leads on.
void draw_no_mesh() {
    State& s = state();
    const std::string chosen = s.selection.empty() ? std::string() : s.selection.back();
    const MeshSession* editable = chosen.empty() ? nullptr : session_of(chosen);
    if (editable != nullptr) {
        const mesh::Mesh& m = editable->history.mesh();
        style::path_row("Mesh", editable->file);
        style::value_row("Made of",
                         std::to_string(m.points.size()) + " points, " + std::to_string(m.faces.size()) + " faces");
        draw_mesh_users_rows(chosen);
        if (style::button("Edit it", {.weight = style::Weight::Primary,
                                      .icon = Icon::Face,
                                      .key = "Tab",
                                      .tip = "Opens its points, edges and faces.",
                                      .width = -1.0f}))
            if (const Result<void> opened = edit_mesh(chosen, Element::Face); !opened) tell_failed(opened.error());
        return;
    }
    const bool model = chosen.starts_with("model:") || chosen.starts_with("game:");
    if (!model) {
        style::empty_state(
            "No mesh is open. Select an editable mesh and press Tab, or make a new one: here, or with "
            "the Add tools of the toolbar.");
        return;
    }
    style::value_row("Selected", chosen.substr(chosen.find(':') + 1));
    style::note(
        "A copy of its triangles becomes a mesh of the mod where the model stands. A piece of the game's map "
        "stays as it is; a placed model of the mod is replaced.");
    if (style::button("Make it editable...", {.weight = style::Weight::Primary, .icon = Icon::Vertex, .width = -1.0f}))
        with_mesh_name("The model becomes an editable mesh of the mod. Its name:", suggest_mesh_name(chosen), [chosen] {
            if (const Result<std::string> made = mesh_from_model(chosen); !made) tell_failed(made.error());
        });
}

// Which mesh is open and what of it is selected.
void draw_open_mesh(const MeshSession& m) {
    State& s = state();
    const mesh::Mesh& now = m.history.mesh();
    const bool unsaved = m.history.dirty() || !m.on_disk;
    const style::ButtonLook leave{.key = "Tab", .tip = "Closes its points and faces; nothing is lost."};
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    const float button = style::button_width("Leave", leave);
    ImGui::AlignTextToFramePadding();
    {
        const style::Font strong(style::Face::Strong);
        const std::string name =
            style::shortened(m.file, right - button - ImGui::GetCursorPosX() - style::px(unsaved ? 26.0f : 8.0f), true);
        ImGui::TextUnformatted(name.c_str());
    }
    style::item_tip(m.file.c_str());
    if (unsaved) {
        ImGui::SameLine(0.0f, style::px(6));
        ImGui::TextColored(style::vec(style::kWarning), "*");
        style::item_tip("Not saved yet.");
    }
    ImGui::SameLine(right - button);
    if (style::button("Leave", leave)) defer([] { leave_mesh(); });
    style::note("%zu points, %zu faces, %zu pictures", now.points.size(), now.faces.size(), now.materials.size());
    char selected[96];
    std::snprintf(selected, sizeof(selected), "%zu points, %zu edges, %zu faces", s.points.size(), s.edges.size(),
                  s.faces.size());
    style::value_row("Selected", selected);
}

}  // namespace

void draw_mesh_panel() {
    State& s = state();
    if (!s.on || doc() == nullptr) {
        if (style::empty_state("Meshes belong to a mod. Choose one first.", "Open the Mod panel"))
            show_panel("mapedit.main");
        return;
    }
    MeshSession* m = edit_session();
    if (m == nullptr) {
        draw_no_mesh();
        draw_new_meshes(true);
        return;
    }
    draw_open_mesh(*m);
    draw_mesh_users_rows(s.edit_key);
    if (style::section("Transform")) draw_selection_coords(*m);
    if (style::section("By numbers")) draw_by_numbers();
    if (style::section(
            "Weld", true, Icon::Nothing, Icon::Help,
            "Points nearer to each other than this distance become one. The button Weld of the bar above the "
            "picture welds the selection, the Weld tool shows the places first; Merge into another mesh sews "
            "by the same distance. A new point on an edge or in a face, and a cut by clicks: the knife (K)."))
        draw_weld_rows();
    if (style::section("Name", false)) draw_name_rows(s.edit_key);
    if (style::section("Join with another mesh", false)) {
        draw_merge_row();
        style::note("Whole models: leave the mesh, select them and press Ctrl+J (Combine into one model).");
        const bool one_edge = s.element == Element::Edge && s.edges.size() == 1;
        if (style::button("Lay the edge on another edge...",
                          {.icon = Icon::Meet,
                           .tip = "The next click names an edge of another thing (a mesh of the mod or a piece of the "
                                  "game), and the whole mesh is turned and moved so that the two edges lie on each "
                                  "other. One undo step.",
                           .blocked = one_edge ? nullptr : "Select one edge of this mesh first (Edges, 6).",
                           .width = -1.0f}))
            match_edge_wait(s.edit_key, *s.edges.begin());
        if (style::button(
                "Snapping and seams...",
                {.icon = Icon::Snap,
                 .tip = "What a dragged point is drawn to, and the gaps between meshes: the Grid & point panel.",
                 .width = -1.0f}))
            show_panel("mapedit.workspace");
    }
    if (style::section("Crop", false)) {
        if (mesh_placed()) draw_crop_rows();
    }
    if (style::section("Collision of the selected faces", false)) draw_face_collision();
    draw_new_meshes(false);
}

namespace {

// From the selected points or edges to the faces that have them.
void take_faces_around() {
    State& s = state();
    const MeshSession* session = edit_session();
    if (session == nullptr) return;
    const mesh::Mesh& m = session->history.mesh();
    std::set<int> faces;
    for (int f = 0; f < static_cast<int>(m.faces.size()); ++f) {
        const std::vector<int>& v = m.faces[static_cast<std::size_t>(f)].v;
        for (std::size_t i = 0; i < v.size(); ++i) {
            const int a = v[i], b = v[(i + 1) % v.size()];
            if (s.element == Element::Edge ? s.edges.count({std::min(a, b), std::max(a, b)}) != 0
                                           : s.points.count(a) != 0)
                faces.insert(f);
        }
    }
    s.element = Element::Face;
    s.points.clear();
    s.edges.clear();
    s.faces = std::move(faces);
    s.status = std::to_string(s.faces.size()) + (s.faces.size() == 1 ? " face" : " faces") + " taken";
}

void take_all_faces() {
    State& s = state();
    s.element = Element::Object;  // the tool takes every face of a mesh it opens
    s.faces.clear();
    start_uv_tool();
}

// What the panel works on, by the selection. True with faces of an open mesh selected.
bool draw_texture_target() {
    State& s = state();
    const MeshSession* session = s.element == Element::Object ? nullptr : edit_session();
    if (session == nullptr) {
        std::string key;
        for (const std::string& chosen : s.selection)
            if (chosen.starts_with("model:") || chosen.starts_with("game:")) key = chosen;
        if (key.empty()) {
            style::empty_state("Nothing to texture is selected. Select a model, or faces of an open mesh.");
            return false;
        }
        style::value_row("Model", key.substr(key.find(':') + 1));
        if (style::button("Edit its texture",
                          {.weight = style::Weight::Primary,
                           .icon = Icon::Uv,
                           .key = "U",
                           .tip = "Opens the model's faces, all of them selected, with what the picture does on them.",
                           .width = -1.0f}))
            start_uv_tool();
        return false;
    }
    const mesh::Mesh& m = session->history.mesh();
    const std::size_t parts = s.element == Element::Edge ? s.edges.size() : s.points.size();
    char target[96];
    if (!s.faces.empty()) {
        std::snprintf(target, sizeof(target), "%zu of %zu faces", s.faces.size(), m.faces.size());
    } else if (parts != 0) {
        std::snprintf(target, sizeof(target), "%zu %s%s", parts, s.element == Element::Edge ? "edge" : "point",
                      parts == 1 ? "" : "s");
    } else {
        std::snprintf(target, sizeof(target), "No face");
    }
    ImGui::AlignTextToFramePadding();
    {
        const style::Font strong(style::Face::Strong);
        ImGui::TextUnformatted(target);
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, style::kSecondary);
    const float tool = s.faces.empty() ? 0.0f : ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
    ImGui::TextUnformatted(style::shortened(session->file, ImGui::GetContentRegionAvail().x - tool, true).c_str());
    ImGui::PopStyleColor();
    style::item_tip(session->file.c_str());
    if (!s.faces.empty()) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                             std::max(0.0f, ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight()));
        if (style::icon_button("##tool_uv", Icon::Uv, s.tool == Tool::Uv, "Picture tool", "U",
                               "Moves, turns and sizes the picture right on the faces."))
            start_uv_tool();
    } else {
        style::note("A picture lies on faces.");
        if (parts != 0) {
            if (style::flow("Take the faces around", {.weight = style::Weight::Primary}, true)) take_faces_around();
            if (style::flow("Take all faces")) take_all_faces();
        } else if (style::button("Take all faces", {.weight = style::Weight::Primary})) {
            take_all_faces();
        }
    }
    style::checkbox("Keep the texture in place", &s.keep_texture);
    style::item_tip(
        "Dragged points take the texture coordinates of where they now are on the face: the picture keeps its size "
        "and place, the face shows more or less of it. Off: the picture stretches with the face. A picture of the "
        "game is one part of a page: past its edge its neighbours show.");
    return !s.faces.empty();
}

// The picture with the part the brush lays; a drag chooses another part.
void draw_brush_picture(const assets::Picture& picture, float side) {
    Brush& b = state().brush;
    const float k = side / static_cast<float>(std::max(picture.width(), picture.height()));
    const ImVec2 size(static_cast<float>(picture.width()) * k, static_cast<float>(picture.height()) * k);
    assets::image_on_checker(picture, size);
    const ImVec2 p0 = ImGui::GetItemRectMin();
    ImGui::GetWindowDrawList()->AddRect(
        ImVec2(p0.x + static_cast<float>(b.lo[0]) * size.x, p0.y + static_cast<float>(b.lo[1]) * size.y),
        ImVec2(p0.x + static_cast<float>(b.hi[0]) * size.x, p0.y + static_cast<float>(b.hi[1]) * size.y),
        IM_COL32(255, 230, 50, 255), 0, 0, 2.0f);
    static ImVec2 from;
    static bool dragging = false;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const auto texel = [&](float v, float span, int texels) {
        return std::clamp(std::round((v / span) * static_cast<float>(texels)) / static_cast<double>(texels), 0.0, 1.0);
    };
    if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        dragging = true;
        from = mouse;
    }
    if (!dragging) return;
    const double u0 = texel(from.x - p0.x, size.x, b.width), v0 = texel(from.y - p0.y, size.y, b.height);
    const double u1 = texel(mouse.x - p0.x, size.x, b.width), v1 = texel(mouse.y - p0.y, size.y, b.height);
    if (std::abs(u1 - u0) > 1e-6 && std::abs(v1 - v0) > 1e-6) {
        b.lo = {std::min(u0, u1), std::min(v0, v1)};
        b.hi = {std::max(u0, u1), std::max(v0, v1)};
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) dragging = false;
}

void draw_brush_section() {
    State& s = state();
    Brush& b = s.brush;
    if (!style::section("Brush", true, Icon::Nothing, Icon::Help,
                        "What the Paint tool (B) lays on a face: a picture, a part of it and its size. The eyedropper "
                        "(I) takes them from a face; a picture below takes the whole picture."))
        return;
    if (!b.taken) {
        style::note("No picture is taken. Click a face with the eyedropper (I), or choose a picture below.");
        return;
    }
    const std::shared_ptr<const scene::SceneTexture> texture =
        b.material.texture.empty() ? nullptr : scene::find_texture(b.material.texture, b.material.palette);
    const assets::Picture* picture = texture ? assets::scene_picture(texture) : nullptr;
    const bool drawn = picture != nullptr && picture->valid();
    if (drawn) {
        const float side = style::px(56);
        const float k = side / static_cast<float>(std::max(picture->width(), picture->height()));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##brush_picture", ImVec2(side, side))) ImGui::OpenPopup("##brush_part");
        const bool hovered = ImGui::IsItemHovered();
        style::item_tip("Click: the picture in large, where a drag chooses the part the brush lays.");
        const ImVec2 size(static_cast<float>(picture->width()) * k, static_cast<float>(picture->height()) * k);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(at, ImVec2(at.x + side, at.y + side), style::kField);
        dl->AddImage(picture->id(), at, ImVec2(at.x + size.x, at.y + size.y));
        dl->AddRect(ImVec2(at.x + static_cast<float>(b.lo[0]) * size.x, at.y + static_cast<float>(b.lo[1]) * size.y),
                    ImVec2(at.x + static_cast<float>(b.hi[0]) * size.x, at.y + static_cast<float>(b.hi[1]) * size.y),
                    IM_COL32(255, 230, 50, 255), 0, 0, style::px(1));
        dl->AddRect(at, ImVec2(at.x + side, at.y + side), hovered ? style::kSecondary : style::kBorder);
        if (ImGui::BeginPopup("##brush_part")) {
            ImGui::TextDisabled("Drag over the part the brush lays");
            draw_brush_picture(*picture, style::px(340));
            if (style::button("The whole picture")) b.lo = {0.0, 0.0}, b.hi = {1.0, 1.0};
            ImGui::EndPopup();
        }
        ImGui::SameLine();
    }
    ImGui::BeginGroup();
    style::path_text(b.material.texture.empty() ? "no picture" : b.material.texture);
    ImGui::PushStyleColor(ImGuiCol_Text, style::kSecondary);
    if (drawn) {
        ImGui::Text("%d x %d", b.width, b.height);
        if (b.material.palette >= 0) {
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::Text(", palette %d", b.material.palette);
        }
        ImGui::Text("Part %.0f, %.0f to %.0f, %.0f", b.lo[0] * b.width, b.lo[1] * b.height, b.hi[0] * b.width,
                    b.hi[1] * b.height);
    } else if (b.material.palette >= 0) {
        ImGui::Text("Palette %d", b.material.palette);
    }
    ImGui::PopStyleColor();
    ImGui::EndGroup();
    if (style::number_row("Texels a metre", &b.density, 0.5f, "%.1f",
                          "The eyedropper measures it on the face it takes: lay the picture at the same number and "
                          "the new surface has the grain of the game's own."))
        b.density = std::clamp(b.density, 1.0, 4096.0);
    static constexpr style::Segment kModes[] = {
        {"Fit", Icon::Nothing, nullptr, "The part fits each face."},
        {"Tile", Icon::Nothing, nullptr,
         "The whole picture repeats over the faces at the texels a metre above. Right for a picture that is one "
         "material; a page of many small parts repeats as a whole page."}};
    if (const int mode = style::choice_row("Lay it", kModes, s.paint_tiles ? 1 : 0); mode >= 0)
        s.paint_tiles = mode == 1;
    if (style::button("Lay on the selected faces", {.icon = Icon::Paint,
                                                    .tip = "Or click faces with the Paint tool (B).",
                                                    .blocked = s.faces.empty() ? "Select faces first." : nullptr,
                                                    .width = -1.0f}))
        act("paint");
}

// A picture of the list: its name under the pointer, a frame round the one the brush has.
bool picture_tile(const assets::Picture& picture, float side, bool current) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("pic", ImVec2(side, side));
    const float k = side / static_cast<float>(std::max({1, picture.width(), picture.height()}));
    const ImVec2 size(static_cast<float>(picture.width()) * k, static_cast<float>(picture.height()) * k);
    const ImVec2 lo(at.x + std::floor((side - size.x) * 0.5f), at.y + std::floor((side - size.y) * 0.5f));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + side, at.y + side), style::kField);
    dl->AddImage(picture.id(), lo, ImVec2(lo.x + size.x, lo.y + size.y));
    if (current) {
        dl->AddRect(at, ImVec2(at.x + side, at.y + side), style::kAccent, 0, 0, style::px(2));
    } else if (ImGui::IsItemHovered()) {
        dl->AddRect(at, ImVec2(at.x + side, at.y + side), style::kSecondary);
    }
    return clicked;
}

void draw_pictures() {
    State& s = state();
    const Brush& b = s.brush;
    MeshNumbers& n = mesh_numbers();
    static float tile_size = 60.0f;
    (void)style::search("##pictures", "Search pictures", n.filter, sizeof(n.filter));
    const char* const every = n.all_listed ? "List again###every" : "List every picture###every";
    const float slider = style::px(90);
    if (style::button(every, {.tip = "Below the pictures this map has loaded: every picture of the game's data and of "
                                     "the mod, by name."}))
        list_picture_files();
    same_line_if_fits(slider);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - slider));
    ImGui::SetNextItemWidth(slider);
    ImGui::SliderFloat("##tile", &tile_size, 32.0f, 160.0f, "%.0f px");
    style::item_tip("How large the pictures are shown.");
    const float thumb = style::px(tile_size), gap = style::px(4);
    // What is left of the panel, and never a slit under the sections above.
    const float room = std::max(ImGui::GetContentRegionAvail().y, 260.0f * ui_scale());
    if (ImGui::BeginChild("pictures", ImVec2(0, room), ImGuiChildFlags_Borders)) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
        const float width = ImGui::GetContentRegionAvail().x + gap;
        const int columns = std::max(1, static_cast<int>(width / (thumb + gap)));
        int shown = 0;
        std::set<std::string> loaded;
        std::set<std::pair<std::string, int>> drawn;
        const auto tile = [&](const std::string& path, int palette, const auto& texture) {
            if (!texture || !matches(path, n.filter)) return;
            const assets::Picture* picture = assets::scene_picture(texture);
            if (picture == nullptr || !picture->valid() || !drawn.emplace(path, palette).second) return;
            ImGui::PushID(static_cast<int>(drawn.size()));
            if (shown % columns != 0) ImGui::SameLine();
            const bool current = b.taken && b.material.texture == path && b.material.palette == palette;
            const bool clicked = picture_tile(*picture, thumb, current);
            if (list_row(current, path) || clicked) take_picture(path, palette);
            if (ImGui::IsItemHovered()) {
                char size[64];
                std::snprintf(size, sizeof(size), "Palette %d, %d x %d", palette, texture->width, texture->height);
                style::tooltip(path.c_str(), nullptr, size);
            }
            ImGui::PopID();
            ++shown;
        };
        list_begin(true);
        if (const MeshSession* session = s.element == Element::Object ? nullptr : edit_session(); session != nullptr) {
            ImGui::TextDisabled("In this mesh");
            // A copy: a click may add a material to the mesh.
            const std::vector<mesh::Material> own = session->history.mesh().materials;
            for (const mesh::Material& of : own)
                if (!of.texture.empty()) tile(of.texture, of.palette, scene::find_texture(of.texture, of.palette));
            shown = 0;
        }
        ImGui::TextDisabled("Loaded by this map");
        for (const scene::LoadedTexture& t : scene::loaded_textures()) {
            loaded.insert(t.path);
            tile(t.path, t.palette, t.texture);
        }
        if (drawn.empty() && n.filter[0] != '\0') style::note("No picture has \"%s\" in its name.", n.filter);
        if (n.all_listed) {
            ImGui::TextDisabled("Every picture (%zu)", n.all.size());
            int listed = 0;
            for (const std::string& path : n.all) {
                if (loaded.count(path) != 0 || !matches(path, n.filter)) continue;
                if (++listed > 400) {
                    ImGui::TextDisabled("There are more: narrow the search");
                    break;
                }
                const bool current = b.taken && b.material.texture == path;
                const std::string text = style::shortened(path, ImGui::GetContentRegionAvail().x, true) + "##" + path;
                const bool clicked = ImGui::Selectable(text.c_str(), current);
                if (list_row(current, path) || clicked) take_picture(path, -1);
                style::item_tip(path.c_str());
            }
        }
        (void)list_end();
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
}

}  // namespace

void draw_texture_panel() {
    texture_panel_drawn();
    if (!state().on || doc() == nullptr) {
        if (style::empty_state("Pictures are laid on the meshes of a mod. Choose one first.", "Open the Mod panel"))
            show_panel("mapedit.main");
        return;
    }
    if (draw_texture_target()) draw_uv_section();
    draw_brush_section();
    if (style::section("Pictures")) draw_pictures();
}

}  // namespace sh::tools::mapedit
