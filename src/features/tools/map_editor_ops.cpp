// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The operations of the open mesh (docs/modding/map-editor.md, "The mesh bar"): one table of them, and what shows it:
// the bar over the picture, the menu of a right click and the buttons of the Mesh panel.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include "features/tools/editor_style.h"
#include "features/tools/flow.h"
#include "features/tools/map_editor_internal.h"
#include "features/tools/tools_internal.h"

namespace sh::tools::mapedit {

namespace {

constexpr unsigned kP = 1, kE = 2, kF = 4, kAny = kP | kE | kF;

// In the order they are shown.
constexpr MeshOp kOps[] = {
    {"select_all", OpGroup::Selection, kAny, true, Icon::All, "All", "Ctrl+A", "every part of the mesh"},
    {"select_none", OpGroup::Selection, kAny, true, Icon::None, "None", "Esc", "nothing selected"},
    {"select_linked", OpGroup::Selection, kAny, true, Icon::Linked, "Linked", "L",
     "everything joined to the selection"},
    {"grow", OpGroup::Selection, kAny, true, Icon::Grow, "Grow", "+", "one step wider"},

    {"merge", OpGroup::SplitJoin, kP, true, Icon::Merge, "Merge", "M",
     "the selected points become one, at their middle"},
    {"split_parts", OpGroup::SplitJoin, kAny, true, Icon::Split, "Split", "Y",
     "Comes apart and stays where it is. Points: every corner of a face gets a point of its own. Edges: the mesh is "
     "cut along the line and one side of it is selected, ready to move; an end of the line inside the surface stays "
     "joined. Faces: they come off their neighbours, in this mesh. Weld joins again."},
    {"other_side", OpGroup::SplitJoin, kP | kE, true, Icon::OtherSide, "Other side", "",
     "After a split: the next side of the line is selected instead (after a split of points, the next face's corners)"},
    {"whole_piece", OpGroup::SplitJoin, kP | kE, true, Icon::WholePiece, "Whole piece", "",
     "After a split: everything joined to the selected side"},
    {"tool_weld", OpGroup::SplitJoin, kP, true, Icon::Weld, "Weld...", "",
     "the tool that marks the places where points lie in each other: a click on a mark, or Enter for all of them, "
     "makes "
     "one point of each; it is the way back from a split"},
    {"weld", OpGroup::SplitJoin, 0, false, Icon::Weld, "Weld now", "",
     "makes one point of every group of points nearer than the weld distance (among the selected points when several "
     "are selected)"},
    {"connect", OpGroup::SplitJoin, kP, true, Icon::Connect, "Connect", "",
     "cuts a face between two selected points of it"},
    {"tool_cut", OpGroup::SplitJoin, kP, true, Icon::Cut, "Knife: add points", "K",
     "a point on an edge or in a face by a click; each next click cuts the faces along the line from the one before"},
    {"split", OpGroup::SplitJoin, kE, true, Icon::MiddlePoint, "Middle point", "",
     "a new point in the middle of every selected edge; nothing comes apart"},

    {"tool_extrude", OpGroup::Shape, kE | kF, true, Icon::Extrude, "Extrude", "E",
     "the tool that draws the selected faces or edges out on new points: drag its arrow, or give the length"},
    {"loop_cut", OpGroup::Shape, kE, true, Icon::LoopCut, "Loop cut", "Ctrl+R",
     "with one edge selected: a cut round the ring of four-cornered faces it belongs to; with several: only between "
     "them"},
    {"subdivide", OpGroup::Shape, kF, true, Icon::Subdivide, "Subdivide", "Ctrl+U",
     "cuts every selected face with so many new points on each edge (\"cuts\"); the picture stays as it is"},
    {"separate", OpGroup::Copy, kF, true, Icon::Separate, "Separate", "P",
     "The selected faces leave this mesh and become a model of the mod of their own, standing exactly where they are, "
     "with their pictures. It asks for the name, then the new model is selected. Ctrl+J combines models again."},
    {"duplicate", OpGroup::Copy, kF, true, Icon::Duplicate, "Duplicate", "Ctrl+D",
     "a copy of the selected faces in place, selected"},
    {"flip", OpGroup::Shape, kF, true, Icon::Flip, "Flip", "N", "the selected faces are seen from their other side"},
    {"double_sided_on", OpGroup::Shape, kF, true, Icon::TwoSides, "Two sides", "",
     "the selected faces are seen from both sides IN THE GAME: this changes the model (View, \"show back faces\" only "
     "shows the other sides here in the editor)"},
    {"double_sided_off", OpGroup::Shape, kF, true, Icon::OneSide, "One side", "",
     "the selected faces are seen from their front only in the game: this changes the model"},
    {"tool_uv", OpGroup::Texture, kF, true, Icon::Uv, "Texture", "U",
     "move, turn, stretch, fit and repeat the picture on the selected faces: on the faces themselves, and in the "
     "Textures panel that opens"},
    {"uv_mirror_u", OpGroup::Texture, kF, true, Icon::UvMirrorU, "Mirror picture left-right", "",
     "mirrors the PICTURE on the selected faces along its width, not the mesh (that is mirror X, Y, Z). Faces that "
     "touch are one piece. Again: back."},
    {"uv_mirror_v", OpGroup::Texture, kF, true, Icon::UvMirrorV, "Mirror picture up-down", "",
     "mirrors the PICTURE on the selected faces along its height, not the mesh. Again: back."},
    {"uv_turn", OpGroup::Texture, kF, true, Icon::UvTurn, "Turn picture right", "",
     "the picture a quarter turn to the right on the selected faces, those that touch as one piece"},
    {"uv_fit_piece", OpGroup::Texture, kF, true, Icon::UvFit, "Fit picture to the part", "",
     "the part of the picture chosen in the Textures panel (else the brush's) fills the selected faces, those that "
     "touch as one piece"},
    {"uv_square", OpGroup::Texture, kF, true, Icon::UvStretch, "Square texels", "",
     "takes the stretching of the picture out: as many texels a metre along it as up it"},
    {"uv_repeat", OpGroup::Texture, kF, true, Icon::UvRepeat, "Repeat picture", "",
     "the part of the picture laid over the selected faces as often as the Repeat section of the Textures panel says; "
     "the faces are cut where it begins anew"},
    {"mirror_x", OpGroup::Shape, kAny, true, Icon::MirrorX, "Mirror X", "",
     "the selected part as one group, left - right: across the world's x, about the middle of its box. Its picture is "
     "mirrored with it; the faces beside it stay as they are. Again: back."},
    {"mirror_y", OpGroup::Shape, kAny, true, Icon::MirrorY, "Mirror Y", "",
     "the selected part as one group, up - down: across the world's y, about the middle of its box. Again: back."},
    {"mirror_z", OpGroup::Shape, kAny, true, Icon::MirrorZ, "Mirror Z", "",
     "the selected part as one group, front - back: across the world's z, about the middle of its box. Again: back."},
    {"copy", OpGroup::Copy, kF, true, Icon::Copy, "Copy", "Ctrl+C",
     "the selected faces with their pictures, for this or another mesh or map"},
    {"cut", OpGroup::Copy, kF, true, Icon::Copy, "Cut out", "Ctrl+X", "copied, and gone from this mesh"},
    {"paste", OpGroup::Copy, kAny, true, Icon::Paste, "Paste as a new model", "Ctrl+V",
     "the copied faces as a new model of the mod, where they were copied (or at the 3D cursor)"},
    {"merge_into", OpGroup::Copy, kF, true, Icon::Merge, "Merge into another mesh: click it", "Ctrl+M",
     "the selected faces leave this mesh for the mesh of the model clicked next"},
    {"delete", OpGroup::Shape, kAny, true, Icon::Delete, "Delete", "Del",
     "the selected faces; the faces along the selected edges; the selected points with every face on them"},
};

unsigned part_bit() {
    switch (state().element) {
        case Element::Vertex:
            return kP;
        case Element::Edge:
            return kE;
        case Element::Face:
            return kF;
        default:
            return 0;
    }
}

Tool tool_of(const MeshOp& op) {
    const std::string_view id = op.id;
    return id == "tool_weld"      ? Tool::Weld
           : id == "tool_cut"     ? Tool::Cut
           : id == "tool_extrude" ? Tool::Extrude
           : id == "tool_uv"      ? Tool::Uv
                                  : Tool::Select;
}

bool op_lit(const MeshOp& op) {
    const Tool tool = tool_of(op);
    return tool != Tool::Select && state().tool == tool;
}

// Shown in the present parts mode: "other side" and "whole piece" only while a split is remembered.
bool op_shown(const MeshOp& op) {
    if (!op.in_menu || (op.parts & part_bit()) == 0) return false;
    const std::string_view id = op.id;
    return (id != "other_side" && id != "whole_piece") || split_sides() > 0;
}

// The word of an operation's button; "other side" counts the sides.
std::string op_label(const MeshOp& op) {
    int side = 0;
    if (std::string_view(op.id) == "other_side" && split_sides(&side) > 0 && side > 0)
        return std::string(op.word) + " (" + std::to_string(side) + "/" + std::to_string(split_sides()) + ")###" +
               op.id;
    return std::string(op.word) + "###" + op.id;
}

const MeshOp* find_op(std::string_view id) {
    for (const MeshOp& op : kOps)
        if (id == op.id) return &op;
    return nullptr;
}

// `quiet`: on a bar, where the buttons have no ground of their own.
style::ButtonLook op_look(const MeshOp& op, bool quiet, const std::string& blocked) {
    style::ButtonLook look;
    const bool deletes = std::string_view(op.id) == "delete";
    look.weight = quiet ? style::Weight::Quiet : deletes ? style::Weight::Danger : style::Weight::Normal;
    if (quiet && deletes) look.ink = style::kDanger;
    look.icon = op.icon;
    look.key = op.key;
    look.tip = op.tip;
    look.blocked = blocked.c_str();
    look.on = op_lit(op);
    return look;
}

float op_width(const MeshOp& op) { return style::button_width(op_label(op).c_str(), op_look(op, true, "")); }

bool op_item(const MeshOp& op, bool quiet) {
    const std::string blocked = op_blocked(op);
    const bool pressed = style::button(op_label(op).c_str(), op_look(op, quiet, blocked));
    if (pressed) run_op(op);
    return pressed;
}

void op_menu_item(const MeshOp& op) {
    const std::string blocked = op_blocked(op);
    if (ImGui::MenuItem(op_label(op).c_str(), op.key, op_lit(op), blocked.empty())) run_op(op);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        style::tooltip(nullptr, nullptr, op.tip, blocked.c_str());
}

// The items of these groups that `left_out` does not name, with lines between the groups.
void op_menu_groups(const std::vector<std::string_view>& left_out) {
    bool lined = true;
    for (const OpGroup group : {OpGroup::SplitJoin, OpGroup::Shape, OpGroup::Texture, OpGroup::Copy}) {
        for (const MeshOp& op : kOps) {
            if (op.group != group || !op_shown(op)) continue;
            if (std::find(left_out.begin(), left_out.end(), std::string_view(op.id)) != left_out.end()) continue;
            if (!lined) ImGui::Separator();
            lined = true;
            op_menu_item(op);
        }
        lined = false;
    }
}

void op_select_menu() {
    if (!ImGui::BeginMenu("Select")) return;
    for (const MeshOp& op : kOps)
        if (op.group == OpGroup::Selection && op_shown(op)) op_menu_item(op);
    ImGui::EndMenu();
}

bool bar_shown() {
    const State& s = state();
    if (!s.on || s.element == Element::Object || edit_session() == nullptr) return false;
    for (const auto& [id, open] : panel_states())
        if (id == kMeshBar) return open;
    return true;
}

// The operations with a button of their own on the bar, the most used first; the others stand behind "More".
std::vector<const MeshOp*> bar_ops() {
    static constexpr const char* kPoints[] = {"merge",   "split_parts", "other_side", "whole_piece",
                                              "connect", "tool_weld",   "tool_cut"};
    static constexpr const char* kEdges[] = {"tool_extrude", "split_parts", "other_side",
                                             "whole_piece",  "loop_cut",    "split"};
    static constexpr const char* kFaces[] = {"tool_extrude", "split_parts", "subdivide", "separate",
                                             "duplicate",    "flip",        "tool_uv"};
    const Element e = state().element;
    const std::span<const char* const> ids = e == Element::Vertex ? std::span<const char* const>(kPoints)
                                             : e == Element::Edge ? std::span<const char* const>(kEdges)
                                                                  : std::span<const char* const>(kFaces);
    std::vector<const MeshOp*> out;
    for (const char* id : ids)
        if (const MeshOp* op = find_op(id); op != nullptr && op_shown(*op)) out.push_back(op);
    return out;
}

constexpr const char* kMirrors[] = {"mirror_x", "mirror_y", "mirror_z", "uv_mirror_u", "uv_mirror_v"};

// The second line of the bar, only for a tool that works with numbers.
void draw_tool_settings() {
    State& s = state();
    MeshNumbers& n = mesh_numbers();
    if (s.tool == Tool::Weld) {
        draw_weld_rows();
        return;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Extrude by");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(style::px(84));
    {
        const style::Font mono(style::Face::Mono);
        ImGui::InputDouble("##extrude", &n.extrude, 0, 0, "%.3f m");
    }
    ImGui::SameLine();
    if (style::button("Extrude##length",
                      {.tip = "Faces go out along their normal, edges up; or drag the arrow in the picture."}))
        if (const Result<void> done = mesh_action("extrude"); !done) tell_failed(done.error());
}

bool has_settings() {
    const State& s = state();
    return s.tool == Tool::Weld || (s.tool == Tool::Extrude && s.element != Element::Vertex);
}

}  // namespace

std::span<const MeshOp> mesh_ops() { return kOps; }

std::string op_title(const MeshOp& op) {
    std::string out = op.word;
    if (op.key[0] != '\0') out += std::string("  (") + op.key + ")";
    return out;
}

std::string op_blocked(const MeshOp& op) {
    const State& s = state();
    const std::string_view id = op.id;
    if (s.element == Element::Object || edit_session() == nullptr) return "open a mesh first (Tab)";
    const std::size_t points = s.points.size(), edges = s.edges.size(), faces = s.faces.size();
    const bool any = points + edges + faces != 0;
    if (id == "select_all" || id == "select_none" || id == "weld" || id == "tool_weld" || id == "tool_cut") return {};
    if (id == "merge") return points >= 2 || edges != 0 || faces != 0 ? "" : "select two or more points";
    if (id == "connect") return s.element == Element::Vertex && points == 2 ? "" : "select two points of one face";
    if (id == "other_side" || id == "whole_piece")
        return split_sides() > 0 ? "" : "only after a split, until the mesh is cut or joined again";
    if (id == "split" || id == "loop_cut") return edges != 0 ? "" : "select an edge (Edges, 6)";
    if (id == "tool_extrude") return edges != 0 || faces != 0 ? "" : "select faces or edges";
    if (id == "paste") return face_clip_filled() ? "" : "copy faces first";
    if (id == "tool_uv") return {};
    if (id.starts_with("uv_") || id == "subdivide" || id == "flip" || id == "double_sided_on" ||
        id == "double_sided_off" || id == "merge_into")
        return faces != 0 ? "" : "select faces (Faces, 7)";
    return any ? "" : "select points, edges or faces";
}

void run_op(const MeshOp& op) {
    const std::string_view id = op.id;
    if (id == "tool_uv") {
        start_uv_tool();
    } else if (const Tool tool = tool_of(op); tool != Tool::Select) {
        set_tool(state().tool == tool ? Tool::Move : tool);
    } else if (id == "merge_into") {
        merge_by_click();
    } else if (const Result<void> done = mesh_action(op.id); !done) {
        tell_failed(done.error());
    }
}

void draw_op_menu() {
    const State& s = state();
    const std::size_t count = s.element == Element::Vertex ? s.points.size()
                              : s.element == Element::Edge ? s.edges.size()
                                                           : s.faces.size();
    ImGui::TextDisabled("%zu %s selected", count,
                        s.element == Element::Vertex ? "points"
                        : s.element == Element::Edge ? "edges"
                                                     : "faces");
    op_select_menu();
    ImGui::Separator();
    op_menu_groups({});
}

void draw_weld_rows() {
    State& s = state();
    MeshNumbers& n = mesh_numbers();
    const double lowest = 0.0, highest = 1.0;
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Weld within");
    const float field = 80.0f * ui_scale();
    same_line_if_fits(field);
    ImGui::SetNextItemWidth(field);
    ImGui::DragScalar("##weld", ImGuiDataType_Double, &n.weld, 0.0005f, &lowest, &highest, "%.4f m",
                      ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(
            "the weld distance: drag, or Ctrl+click to type; with the Weld tool [ and ] halve and double it");
    for (const double preset : {0.0, 0.001, 0.01, 0.05, 0.1, 0.25}) {
        char label[24];
        std::snprintf(label, sizeof(label), preset == 0.0 ? "Exact" : "%g m", preset);
        flow_button(label);
        if (ImGui::Button(label)) n.weld = preset;
    }
    static constexpr style::Segment kMeet[] = {
        {"To the middle", Icon::Nothing, nullptr, "The welded points meet in the middle."},
        {"To the first", Icon::Nothing, nullptr, "The welded points go onto the first one."}};
    same_line_if_fits(style::segmented_width(kMeet));
    if (const int hit = style::segmented("##weld_at", kMeet, n.weld_at); hit >= 0) n.weld_at = hit;
    if (s.tool == Tool::Weld) {
        char found[96];
        std::snprintf(found, sizeof(found), "Weld all %zu places###weld_all", weld_places());
        flow_button(found);
        if (style::button(found, {.weight = style::Weight::Primary, .key = "Enter"}))
            if (const Result<void> done = mesh_action("weld"); !done) tell_failed(done.error());
    }
}

void draw_mesh_bar() {
    if (!bar_shown()) return;
    State& s = state();
    static float height = 0.0f;
    const float line = ImGui::GetFrameHeight(), pad = style::px(4);
    if (!has_settings() || height < line) height = line + 2.0f * pad + 1.0f;
    if (begin_bar("##mapedit.meshbar", ImGuiDir_Up, height)) {
        const std::vector<const MeshOp*> ops = bar_ops();
        const float gap = ImGui::GetStyle().ItemSpacing.x, divider = style::bar_divider_width();
        const style::ButtonLook mirror{.weight = style::Weight::Quiet,
                                       .icon = Icon::MirrorX,
                                       .tip = "The selected part, or its picture, as its mirror image.",
                                       .arrow = true};
        const style::ButtonLook more{.weight = style::Weight::Quiet,
                                     .icon = Icon::More,
                                     .tip = "Everything else that can be done with the selection.",
                                     .arrow = true};
        const MeshOp* remove = find_op("delete");
        const bool faces = s.element == Element::Face;
        const float cuts = faces ? style::px(34) + gap : 0.0f;
        const float keep = checkbox_width("Keep texture");
        float room = ImGui::GetContentRegionAvail().x - style::button_width("Mirror", mirror) -
                     style::button_width("More", more) - op_width(*remove) - 3.0f * divider - 3.0f * gap - cuts;
        std::size_t fits = 0;
        for (; fits < ops.size(); ++fits) {
            const float width = op_width(*ops[fits]) + gap;
            if (width > room) break;
            room -= width;
        }
        std::vector<std::string_view> out(std::begin(kMirrors), std::end(kMirrors));
        out.push_back("delete");
        for (std::size_t i = 0; i < fits; ++i) {
            const MeshOp& op = *ops[i];
            const std::string_view id = op.id;
            out.push_back(id);
            if (id == "tool_uv") {
                style::bar_divider();
            } else if (i > 0) {
                ImGui::SameLine();
            }
            (void)op_item(op, true);
            if (id == "subdivide") {
                MeshNumbers& n = mesh_numbers();
                ImGui::SameLine();
                ImGui::SetNextItemWidth(style::px(34));
                const style::Font mono(style::Face::Mono);
                ImGui::DragInt("##cuts", &n.cuts, 0.05f, 1, 16);
                n.cuts = std::clamp(n.cuts, 1, 16);
                style::item_tip("Cuts: so many new points on each edge. Drag, or double click to type.");
            }
        }
        style::bar_divider();
        if (style::button("Mirror", mirror)) ImGui::OpenPopup("##mirror");
        if (begin_bar_popup("##mirror")) {
            ImGui::TextDisabled("The part");
            for (const char* id : kMirrors) {
                if (std::string_view(id) == "uv_mirror_u") {
                    if (!faces) break;
                    ImGui::Separator();
                    ImGui::TextDisabled("Its picture only");
                }
                op_menu_item(*find_op(id));
            }
            end_bar_popup();
        }
        ImGui::SameLine();
        if (style::button("More", more)) ImGui::OpenPopup("##more");
        if (begin_bar_popup("##more")) {
            op_select_menu();
            ImGui::Separator();
            op_menu_groups(out);
            end_bar_popup();
        }
        style::bar_divider();
        (void)op_item(*remove, true);
        // Where a drag of points leaves the picture: at the right end, or in the Snap menu of the toolbar alone.
        if (room > keep + divider) {
            ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - keep);
            style::checkbox("Keep texture", &s.keep_texture);
            style::item_tip(
                "Moved points take the texture coordinates of where they now are, so the picture keeps its size and "
                "place; off: it stretches with the face.");
        }
        if (has_settings()) {
            draw_tool_settings();
            // As tall as it came out: the picture begins below it.
            height = ImGui::GetItemRectMax().y - ImGui::GetWindowPos().y + pad + 1.0f;
        }
    }
    end_bar();
}

}  // namespace sh::tools::mapedit
