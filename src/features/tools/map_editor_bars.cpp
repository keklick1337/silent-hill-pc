// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The bars round the map editor's picture (docs/modding/map-editor.md, "The window"): the toolbar under the menu bar,
// the strip of tools at the left edge, the status line, and the axes in the corner of the picture. The bar of an open
// mesh is in map_editor_ops.cpp.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <numbers>
#include <span>
#include <string>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include "engine/log/sh_log.h"
#include "features/tools/editor_style.h"
#include "features/tools/map_editor_internal.h"
#include "features/tools/tools_internal.h"

namespace sh::tools::mapedit {

namespace {

constexpr ToolInfo kTools[] = {
    {Tool::Select, "Select", "1", "click: select; Shift adds, Ctrl takes away; drag: a rectangle"},
    {Tool::Move, "Move", "2",
     "drag an arrow (one axis) or the yellow knob (level); Shift+drag carries a copy; Ctrl turns the snapping around"},
    {Tool::Rotate, "Rotate", "3",
     "drag a ring: green turns about the upright axis, red and blue tilt the models about x and z; Shift+drag turns a "
     "copy"},
    {Tool::Scale, "Scale", "4", "drag the white knob: size about the middle of the selection; Shift+drag sizes a copy"},
    {Tool::Extrude, "Extrude", "E", "select faces or edges, then drag the arrow: they move out on new points"},
    {Tool::DrawPolygon, "Draw polygon", "P (Shift+P with faces selected)",
     "click the corners (they snap to points of the mesh and to the grid); Enter, a double click or a click on the "
     "first corner closes"},
    {Tool::Cut, "Knife: add points, split", "K",
     "click an edge, a face or a point: a new point there (the yellow dot shows where); each next click cuts the "
     "faces along the line from the one before; Enter, Esc or a right click ends the line. On a model not open yet "
     "the first click opens it; on a collision floor two clicks cut it in two"},
    {Tool::Paint, "Paint texture", "B", "click a face: it takes the brush's picture (the Textures panel)"},
    {Tool::Eyedropper, "Eyedropper", "I",
     "click a face of the game or of a mesh: its picture and density become the brush"},
    {Tool::AddQuad, "Add quad", "", "click: a level rectangle there (the sizes are in the Mesh panel)"},
    {Tool::AddBox, "Add box", "", "click: a box standing there"},
    {Tool::AddPlane, "Add plane", "", "two clicks: an upright rectangle from the first to the second"},
    {Tool::AddStairs, "Add stairs", "", "click: stairs rising away from the camera"},
    {Tool::AddWallStrip, "Add wall strip", "",
     "click the line on the ground; Enter or a double click ends: an upright rectangle on every part"},
    {Tool::CollisionFloor, "Collision floor", "",
     "click its corners on the model (each takes the height under it); Enter ends: two clicks are a rectangle, "
     "more are its outline"},
    {Tool::FloorRamp, "Ramp between two edges", "",
     "click the bottom edge of the stairs on the model, then the top edge: a ramp as wide as they are"},
    {Tool::Meet, "Corner onto corner", "",
     "click a corner of the selection, then the corner it has to meet: the selection moves whole"},
    {Tool::WalkHere, "Walk here", "", "click a place: the game plays from there; F2 comes back"},
    {Tool::Weld, "Weld close points", "",
     "the places where points of the open mesh lie in each other are marked red: click a mark to make its points "
     "one, Enter welds them all (the distance: [ and ] halve and double it, the Mesh panel has the field). Several "
     "meshes are combined first (Ctrl+J)"},
    {Tool::CollisionWall, "Collision wall", "",
     "click the line on the ground; Enter or a double click ends: a wall nobody walks through"},
    {Tool::Measure, "Measure", "R", "two clicks: the distance between them"},
    {Tool::Uv, "Move the picture", "U",
     "drag on a face: its picture slides; Shift+drag turns it, Ctrl+drag sizes it; arrows: a texel (Shift: eight)"},
};

const ToolInfo& info_of(Tool tool) {
    for (const ToolInfo& t : kTools)
        if (t.tool == tool) return t;
    return kTools[0];
}

Icon icon_of(Tool tool) { return static_cast<Icon>(static_cast<int>(tool)); }

// --- the toolbar ---

struct SnapMode {
    const char* word;
    bool* on;
    const char* tip;
};

// What a move lands on: the grid, the geometry under the pointer, and what happens to the points and pictures.
void snap_popup() {
    State& s = state();
    ImGui::TextDisabled("Grid");
    style::checkbox("Snap to the grid", &s.snap);
    style::item_tip("A move goes by the step. Ctrl held turns this round for the drag.");
    const float field = style::px(76);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Step");
    ImGui::SameLine(style::px(64));
    {
        const style::Font mono(style::Face::Mono);
        ImGui::SetNextItemWidth(field);
        ImGui::InputDouble("##step", &s.step, 0, 0, "%.4g m");
        s.step = std::clamp(s.step, 0.001, 40.0);
        for (const double preset : {0.0625, 0.25, 0.5, 1.0, 4.0}) {
            char label[24];
            std::snprintf(label, sizeof(label), "%g", preset);
            ImGui::SameLine();
            if (style::button(label, {.weight = style::Weight::Quiet, .on = std::abs(s.step - preset) < 1e-9}))
                s.step = preset;
        }
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Angle");
    ImGui::SameLine(style::px(64));
    {
        const style::Font mono(style::Face::Mono);
        ImGui::SetNextItemWidth(field);
        ImGui::InputDouble("##angle", &s.angle_step, 0, 0, "%.1f\xC2\xB0");
        s.angle_step = std::clamp(s.angle_step, 0.1, 180.0);
        for (const double preset : {5.0, 15.0, 45.0, 90.0}) {
            char label[24];
            std::snprintf(label, sizeof(label), "%g##angle", preset);
            ImGui::SameLine();
            if (style::button(label, {.weight = style::Weight::Quiet, .on = std::abs(s.angle_step - preset) < 1e-9}))
                s.angle_step = preset;
        }
    }
    ImGui::Separator();
    ImGui::TextDisabled("Geometry");
    const auto modes = [](std::initializer_list<SnapMode> list) {
        for (const SnapMode& m : list) {
            style::checkbox(m.word, m.on);
            style::item_tip(m.tip);
        }
    };
    modes({{"Corners", &s.snap_vertex,
            "The grabbed corner of what is moved lands on the corner under the pointer, of the mod's meshes and of the "
            "game's own geometry. V held turns the three round for the drag."},
           {"Edges", &s.snap_edge, "Onto the edge under the pointer, or its middle."},
           {"Surfaces", &s.snap_face, "Onto the surface under the pointer."}});
    ImGui::Separator();
    ImGui::TextDisabled("Points of an open mesh");
    modes({{"Weld on touch", &s.snap_weld, "A point laid on a point of its own mesh becomes one with it."},
           {"Keep texture in place", &s.keep_texture,
            "Moved points take the texture coordinates of where they now are, so the picture keeps its size and place; "
            "off: it stretches with the face."}});
    ImGui::Separator();
    if (style::button("Grid & point...", {.weight = style::Weight::Quiet, .icon = Icon::Grid}))
        show_panel("mapedit.workspace");
}

struct ViewChoice {
    const char* id;
    const char* name;
    const char* tip;
};
constexpr ViewChoice kViews[] = {
    {"free", "Perspective", "The lens of the game."},
    {"top", "Top", "From above through a long lens: a plan."},
    {"front", "Front", "Along Z through a long lens."},
    {"side", "Side", "Along X through a long lens."},
};

// What the camera looks along now: one of kViews. An axis view is one through a long lens.
int current_view() {
    if (state().lens < 4.0f) return 0;
    double yaw = 0, pitch = 0;
    camera_angles(&yaw, &pitch);
    if (pitch > 70.0) return 1;
    if (std::abs(pitch) > 5.0) return 0;
    const double turn = std::remainder(yaw, 180.0);
    return std::abs(turn) < 5.0 ? 2 : std::abs(std::abs(turn) - 90.0) < 5.0 ? 3 : 0;
}

void view_choice_items() {
    const int now = current_view();
    for (int i = 0; i < static_cast<int>(std::size(kViews)); ++i) {
        if (ImGui::MenuItem(kViews[i].name, nullptr, i == now)) set_view(kViews[i].id);
        style::item_tip(kViews[i].tip);
    }
}

struct Switch {
    const char* name;
    const char* key;
    bool on;
    std::function<void(bool)> set;
    const char* tip;
};

// The game's picture under the editor: how much of its mood stays while one works.
std::vector<Switch> picture_switches() {
    ViewerSettings& v = viewer();
    Layers& l = state().layers;
    return {
        {"Fog", "", !v.fog_off, [&v](bool on) { v.fog_off = !on; }, "The game's fog, and its far edge."},
        {"Darkness", "", !v.full_bright, [&v](bool on) { v.full_bright = !on; },
         "The game's own light. Off: everything is lit evenly."},
        {"Flashlight", "", !v.flashlight_off, [&v](bool on) { v.flashlight_off = !on; }, "The player's flashlight."},
        {"Weather", "", l.weather, [&l](bool on) { l.weather = on; },
         "The snow and rain of the map. They fall around the game's own camera, so from the free camera they look "
         "like a clump in one place."},
        {"Wireframe", "", v.wireframe, [&v](bool on) { v.wireframe = on; }, "The world as the lines of its faces."}};
}

std::vector<Switch> layer_switches() {
    Layers& l = state().layers;
    const auto flag = [](const char* name, const char* key, bool& on, const char* tip) {
        return Switch{name, key, on, [&on](bool to) { on = to; }, tip};
    };
    return {flag("Grid", "G", l.grid, "The grid of the snapping step at the height of the selection."),
            flag("Models", "", l.models, "The placed models of the mod."),
            flag("Collision floors", "", l.floors, "Where the player stands."),
            flag("Collision walls", "", l.walls, "What nobody walks through."),
            flag("Rooms", "", l.rooms, "The rectangles the map and the events know as rooms."),
            flag("Weather zones", "", l.weather_zones, "Where the mod keeps the snow and the rain out."),
            flag("Camera zones", "", l.cameras, "Where a camera of the mod takes over."),
            flag("Marks through walls", "", l.through_walls,
                 "Everything the editor draws lies over the picture, also what a surface hides.")};
}

void view_popup() {
    State& s = state();
    ImGui::TextDisabled("View");
    static constexpr style::Segment kSegments[] = {{.label = "Persp", .tip = "The lens of the game."},
                                                   {.label = "Top", .tip = "A plan, through a long lens."},
                                                   {.label = "Front", .tip = "Along Z, through a long lens."},
                                                   {.label = "Side", .tip = "Along X, through a long lens."}};
    if (const int hit = style::segmented("##views", kSegments, current_view()); hit >= 0) set_view(kViews[hit].id);
    const auto column = [](const char* title, const std::vector<Switch>& list) {
        ImGui::BeginGroup();
        ImGui::TextDisabled("%s", title);
        for (const Switch& t : list) {
            bool on = t.on;
            if (style::checkbox(t.name, &on)) t.set(on);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) style::tooltip(t.name, t.key, t.tip);
        }
        ImGui::EndGroup();
    };
    ImGui::Separator();
    column("Picture", picture_switches());
    ImGui::SameLine(0.0f, style::px(20));
    column("Shown over it", layer_switches());
    ImGui::Separator();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Back faces");
    ImGui::SameLine();
    static constexpr style::Segment kBacks[] = {
        {.label = "Off", .tip = "As the game draws: a face has one side."},
        {.label = "Open mesh", .tip = "The open mesh is drawn from behind too, and can be clicked there."},
        {.label = "All", .tip = "Every model is. Only here in the editor: nothing of it is saved in the mod."}};
    if (const int hit = style::segmented("##backs", kBacks, s.layers.back_faces); hit >= 0) s.layers.back_faces = hit;
    if (style::button("All layers and colours...", {.weight = style::Weight::Quiet, .icon = Icon::Layers}))
        show_panel("mapedit.layers");
}

void filter_popup() {
    ImGui::TextDisabled("A click and the rectangle take");
    for (int i = 0; i < pick_kind_count(); ++i) {
        if (ImGui::MenuItem(pick_kind_name(i), nullptr, state().pick_filter == i)) set_pick_filter(i);
        style::item_tip(pick_kind_hint(i));
        if (i == 0) ImGui::Separator();
    }
}

void play_popup() {
    State& s = state();
    ImGui::TextDisabled("The game started from here");
    ImGui::Dummy(ImVec2(style::px(340), 0.0f));  // the width the rows share
    play_switches(false);
    style::check_row("Hold map events", &s.play_holds_events,
                     "The map's own events stay off. "
                     "The scenes and the doors' events of the map do not start, so a place can be walked in peace.");
}

constexpr Tool kTransform[] = {Tool::Select, Tool::Move, Tool::Rotate, Tool::Scale};
constexpr style::Segment kParts[] = {
    {"Object", Icon::Object, "Tab", "A click selects whole things: placed models, floors, walls."},
    {"Points", Icon::Vertex, "5", "A click selects points of the selected model's mesh."},
    {"Edges", Icon::Edge, "6", "A click selects edges of the selected model's mesh."},
    {"Faces", Icon::Face, "7", "A click selects faces of the selected model's mesh."},
};

// A group of the toolbar. `names`: with room for its words. The ones that may go behind "..." say so.
struct Group {
    std::function<float(bool names)> width;
    std::function<void(bool names)> draw;
    int names_go = 0;  // the higher, the sooner its words are left out
    int goes = 0;      // the higher, the sooner it goes behind "..."; 0: never
    bool names = true, shown = true;
};

style::ButtonLook tool_look(Tool tool) {
    const ToolInfo& i = info_of(tool);
    return {
        .weight = style::Weight::Quiet, .icon = icon_of(tool), .key = i.key, .tip = i.hint, .on = state().tool == tool};
}

std::vector<Group> toolbar_groups() {
    std::vector<Group> out;
    // Files and history.
    out.push_back({[](bool) { return ImGui::GetFrameHeight() * 3.0f; },
                   [](bool) {
                       const bool changed = unsaved();
                       if (style::icon_button("##save", Icon::Save, false, "Save", "Ctrl+S",
                                              "Writes the mod's files (a backup first) and reads them into the running "
                                              "map.",
                                              changed ? nullptr : "Everything is saved."))
                           defer([] { (void)save_all(true); });
                       if (changed) {
                           const ImVec2 at = ImGui::GetItemRectMax();
                           ImGui::GetWindowDrawList()->AddCircleFilled(
                               ImVec2(at.x - style::px(5), ImGui::GetItemRectMin().y + style::px(5)), style::px(3),
                               style::kWarning, 12);
                       }
                       for (const bool again : {false, true}) {
                           ImGui::SameLine(0.0f, 0.0f);
                           const std::string label = undo_label(again);
                           if (style::icon_button(again ? "##redo" : "##undo", again ? Icon::Redo : Icon::Undo, false,
                                                  again ? "Redo" : "Undo", again ? "Ctrl+Y" : "Ctrl+Z", label.c_str(),
                                                  label.empty() ? "Nothing to take back." : nullptr))
                               state().status = (again ? "redo: " : "undo: ") + editor_undo(again);
                       }
                   }});
    // The four tools of the hand.
    out.push_back({[](bool names) {
                       float width = 0.0f;
                       for (const Tool t : kTransform)
                           width += style::button_width(names ? info_of(t).name : "##", tool_look(t));
                       return width;
                   },
                   [](bool names) {
                       for (const Tool t : kTransform) {
                           if (t != Tool::Select) ImGui::SameLine(0.0f, 0.0f);
                           const ToolInfo& i = info_of(t);
                           if (names ? style::button(i.name, tool_look(t))
                                     : style::icon_button(i.name, icon_of(t), state().tool == t, i.name, i.key, i.hint))
                               set_tool(t);
                       }
                   },
                   4});
    // What a click takes: whole things, or the parts of a mesh.
    out.push_back({[](bool names) { return style::segmented_width(kParts, names); },
                   [](bool names) {
                       const int hit = style::segmented("##parts", kParts, static_cast<int>(state().element), names);
                       if (hit >= 0) set_parts(static_cast<Element>(hit));
                   },
                   1});
    // Snapping.
    const auto snap_label = [](bool names) {
        char step[40];
        std::snprintf(step, sizeof(step), "%.4g m###snap", state().step);
        if (!names) return std::string("###snap");
        return std::string(state().snap ? step : "Snap off###snap");
    };
    const style::ButtonLook snap{.weight = style::Weight::Quiet,
                                 .icon = Icon::Snap,
                                 .tip =
                                     "A move goes by the step of the grid; Ctrl held turns it round for the drag. The "
                                     "arrow beside it has the step, the corners, edges and surfaces.",
                                 .on = state().snap};
    out.push_back({[=](bool names) { return style::button_width(snap_label(names).c_str(), snap) + style::px(16); },
                   [=](bool names) {
                       State& s = state();
                       if (style::button(snap_label(names).c_str(), snap)) s.snap = !s.snap;
                       ImGui::SameLine(0.0f, 0.0f);
                       if (style::button("##snap_more", {.weight = style::Weight::Quiet,
                                                         .tip = "What a move lands on.",
                                                         .width = style::px(16),
                                                         .arrow = true}))
                           ImGui::OpenPopup("##snap");
                       if (begin_bar_popup("##snap")) {
                           snap_popup();
                           end_bar_popup();
                       }
                   },
                   3, 1});
    // The filter of a click.
    const bool narrowed = state().pick_filter != 0;
    const style::ButtonLook filter{.weight = style::Weight::Quiet,
                                   .icon = Icon::Filter,
                                   .tip =
                                       "What a click, an Alt+click and the selection rectangle take. A kind: the "
                                       "others are passed through, still drawn. Esc with nothing selected goes "
                                       "back to all.",
                                   .arrow = true,
                                   .ink = narrowed ? style::kWarning : 0};
    const auto filter_label = [narrowed](bool names) {
        return !names && !narrowed
                   ? std::string("###filter")
                   : std::string(narrowed ? pick_kind_name(state().pick_filter) : "Select all") + "###filter";
    };
    out.push_back({[=](bool names) { return style::button_width(filter_label(names).c_str(), filter); },
                   [=](bool names) {
                       if (style::button(filter_label(names).c_str(), filter)) ImGui::OpenPopup("##filter");
                       if (begin_bar_popup("##filter")) {
                           filter_popup();
                           end_bar_popup();
                       }
                   },
                   5, 2});
    // What is seen.
    const style::ButtonLook view{.weight = style::Weight::Quiet,
                                 .icon = Icon::View,
                                 .tip =
                                     "The view, the fog and the darkness of the game, and what the editor draws over "
                                     "the picture.",
                                 .arrow = true};
    out.push_back({[=](bool names) { return style::button_width(names ? "View" : "###view", view); },
                   [=](bool names) {
                       if (style::button(names ? "View###view" : "###view", view)) ImGui::OpenPopup("##view");
                       if (begin_bar_popup("##view")) {
                           view_popup();
                           end_bar_popup();
                       }
                   },
                   2, 3});
    return out;
}

void draw_toolbar() {
    const float height = ImGui::GetFrameHeight() + 2.0f * style::px(4) + 1.0f;
    if (begin_bar("##mapedit.toolbar", ImGuiDir_Up, height)) {
        State& s = state();
        const float divider = style::bar_divider_width();
        const style::ButtonLook play{.icon = Icon::Play,
                                     .tip =
                                         "Saves, puts the player on the last clicked point (or under the camera) and "
                                         "lets the game run. F2 comes back to the editor."};
        const style::ButtonLook walk{
            .icon = Icon::WalkHere, .tip = info_of(Tool::WalkHere).hint, .on = s.tool == Tool::WalkHere};
        const float arrow = style::px(16);
        std::vector<Group> groups = toolbar_groups();
        bool play_names = true;
        const auto width = [&] {
            float sum = style::button_width(play_names ? "Play" : "##play", play) + arrow + style::px(4) +
                        style::button_width(play_names ? "Test here" : "##walk", walk) + divider;
            bool hidden = false;
            for (const Group& g : groups) {
                if (g.shown) sum += g.width(g.names) + divider;
                hidden = hidden || !g.shown;
            }
            return sum + (hidden ? ImGui::GetFrameHeight() + divider : 0.0f);
        };
        // With too little room the words go first, one group after the other, then whole groups behind "...".
        const float room = ImGui::GetContentRegionAvail().x;
        while (width() > room) {
            Group* next = nullptr;
            for (Group& g : groups)
                if (g.names && g.names_go > 0 && (next == nullptr || g.names_go > next->names_go)) next = &g;
            if (next != nullptr) {
                next->names = false;
                continue;
            }
            if (play_names) {
                play_names = false;
                continue;
            }
            for (Group& g : groups)
                if (g.shown && g.goes > 0 && (next == nullptr || g.goes > next->goes)) next = &g;
            if (next == nullptr) break;
            next->shown = false;
        }
        bool first = true, hidden = false;
        for (std::size_t i = 0; i < groups.size(); ++i) {
            Group& g = groups[i];
            hidden = hidden || !g.shown;
            if (!g.shown) continue;
            if (!first) style::bar_divider();
            first = false;
            ImGui::PushID(static_cast<int>(i));
            g.draw(g.names);
            ImGui::PopID();
        }
        if (hidden) {
            style::bar_divider();
            if (style::icon_button("##more", Icon::More, false, "More", nullptr, "What has no room on the bar."))
                ImGui::OpenPopup("##rest");
            if (begin_bar_popup("##rest")) {
                for (std::size_t i = 0; i < groups.size(); ++i) {
                    if (groups[i].shown) continue;
                    ImGui::PushID(static_cast<int>(i));
                    groups[i].draw(true);
                    ImGui::PopID();
                }
                end_bar_popup();
            }
        }
        // The game, always at the right end.
        const char* play_label = play_names ? "Play###play" : "###play";
        const char* walk_label = play_names ? "Test here###walk" : "###walk";
        const float wide =
            style::button_width(play_label, play) + arrow + style::px(4) + style::button_width(walk_label, walk);
        ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - wide);
        if (style::button(walk_label, walk)) set_tool(s.tool == Tool::WalkHere ? Tool::Select : Tool::WalkHere);
        ImGui::SameLine(0.0f, style::px(4));
        if (style::button(play_label, play)) play_here();
        ImGui::SameLine(0.0f, 0.0f);
        if (style::button("##play_more",
                          {.tip = "How the game started from here treats the player.", .width = arrow, .arrow = true}))
            ImGui::OpenPopup("##play_how");
        if (begin_bar_popup("##play_how")) {
            play_popup();
            end_bar_popup();
        }
    }
    end_bar();
}

// --- the strip of tools at the left edge ---

struct AddTool {
    AddKind kind;
    Icon icon;
    const char* name;
    const char* hint;
};
constexpr AddTool kAdd[] = {
    {AddKind::Model, Icon::Model, "Add a model",
     "The Models panel opens; choose one, then \"place\" and click the world."},
    {AddKind::Event, Icon::Event, "Add an event",
     "One click on the map. A box 2 m square answering the action button; a script answers it on the hook map.event by "
     "its id."},
    {AddKind::Room, Icon::Room, "Add a room",
     "One click on the map. A rectangle 10 m square round the point counts as a room (rooms.json): its sounds and "
     "footsteps hold in it. A window asks its name and number."},
    {AddKind::WeatherZone, Icon::Weather, "Add a weather zone",
     "Two clicks, its opposite corners on the map, then its name and kind. The mod keeps the snow and the rain out of "
     "it or lets them fall; windows and doors are its openings."},
    {AddKind::CameraZone, Icon::Camera, "Add a camera zone",
     "Two clicks (or a drag), the opposite corners of the ground the character stands on; a window then asks its name "
     "and how the camera behaves."},
};
constexpr Tool kStripTools[][6] = {
    {Tool::AddQuad, Tool::AddBox, Tool::AddPlane, Tool::AddStairs, Tool::AddWallStrip, Tool::DrawPolygon},
    {Tool::Cut, Tool::Paint, Tool::Eyedropper, Tool::Count, Tool::Count, Tool::Count},
    {Tool::CollisionFloor, Tool::FloorRamp, Tool::CollisionWall, Tool::Meet, Tool::Count, Tool::Count},
};

void draw_strip() {
    // One column while its buttons are not squeezed, else two, else three: the strip never scrolls.
    const float gap = style::px(2), line = style::px(9), pad = style::px(4);
    const float room = ImGui::GetMainViewport()->WorkSize.y - 2.0f * pad - 4.0f * line;
    const auto fits = [&](int columns) {
        const auto rows = [columns](int buttons) { return (buttons + columns - 1) / columns; };
        int all = rows(static_cast<int>(std::size(kAdd))) + 1;
        for (const auto& group : kStripTools)
            all += rows(static_cast<int>(
                std::count_if(std::begin(group), std::end(group), [](Tool t) { return t != Tool::Count; })));
        return std::floor(room / static_cast<float>(all)) - gap;
    };
    int columns = 1;
    while (columns < 3 && fits(columns) < style::px(23)) ++columns;
    const float side = std::min(fits(columns), style::px(columns == 1 ? 28 : 26));
    const float width = side * static_cast<float>(columns) + gap * static_cast<float>(columns - 1) + 2.0f * pad;
    if (begin_bar("##mapedit.strip", ImGuiDir_Left, width + 1.0f)) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
        int column = 0;
        const auto place = [&] {
            if (column % columns != 0) ImGui::SameLine();
            ++column;
        };
        const auto divide = [&] {
            column = 0;
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled(
                ImVec2(at.x + style::px(3), at.y + style::px(3)),
                ImVec2(at.x + width - 2.0f * pad - style::px(3), at.y + style::px(3) + 1.0f), style::kBorder);
            ImGui::Dummy(ImVec2(1.0f, line - gap));
        };
        const auto tool = [&](Tool t) {
            const ToolInfo& i = info_of(t);
            place();
            if (style::icon_button(i.name, icon_of(t), state().tool == t, i.name, i.key, i.hint, nullptr, side))
                set_tool(state().tool == t ? Tool::Select : t);
        };
        bool first = true;
        for (const auto& group : kStripTools) {
            if (!first) divide();
            first = false;
            for (const Tool t : group)
                if (t != Tool::Count) tool(t);
        }
        divide();
        for (const AddTool& a : kAdd) {
            place();
            if (style::icon_button(a.name, a.icon, add_waits(a.kind), a.name, nullptr, a.hint,
                                   doc() == nullptr ? "Choose a mod first." : nullptr, side))
                start_add(a.kind);
        }
        divide();
        tool(Tool::Measure);
        ImGui::PopStyleVar();
    }
    end_bar();
}

// --- the status line ---

void draw_status() {
    State& s = state();
    const float height = ImGui::GetTextLineHeight() + 2.0f * style::px(4) + 1.0f;
    if (begin_bar("##mapedit.status", ImGuiDir_Down, height)) {
        ImGui::SetCursorPosY(style::px(4) + 1.0f);
        // What the last action said takes the line for a few seconds, whichever panel is open; then the tool's hint.
        static std::string said;
        static double said_at = -100.0;
        if (s.status != said) {
            said = s.status;
            said_at = ImGui::GetTime();
            // The trail of what the editor did, to send along with a report of something going wrong.
            if (!said.empty()) SH_LOG("[MAPEDIT] status: %s", said.c_str());
        }
        ImDrawList* list = ImGui::GetWindowDrawList();
        const float pad = ImGui::GetStyle().WindowPadding.x, space = style::px(10);
        const float y = ImGui::GetCursorScreenPos().y;

        // The facts at the right, from the most to the least needed; the last ones go when the window is narrow.
        struct Fact {
            std::string text;
            const char* tip;
            bool mono = false;
            ImU32 ink = style::kSecondary;
        };
        std::vector<Fact> facts;
        const char* parts = s.element == Element::Vertex ? "point"
                            : s.element == Element::Edge ? "edge"
                            : s.element == Element::Face ? "face"
                                                         : "thing";
        const std::size_t count = s.element == Element::Vertex ? s.points.size()
                                  : s.element == Element::Edge ? s.edges.size()
                                  : s.element == Element::Face ? s.faces.size()
                                                               : s.selection.size();
        facts.push_back({std::to_string(count) + " " + parts + (count == 1 ? "" : "s") + " selected", nullptr, false,
                         count != 0 ? style::kText : style::kSecondary});
        char text[96];
        std::snprintf(text, sizeof(text), s.snap ? "Snap %.4g m" : "Snap off", s.step);
        std::string snap = text;
        if (s.snap_vertex || s.snap_edge || s.snap_face) {
            snap += " +";
            if (s.snap_vertex) snap += " corners";
            if (s.snap_edge) snap += " edges";
            if (s.snap_face) snap += " surfaces";
        }
        facts.push_back({snap, "What a move lands on: Snap in the toolbar. Ctrl and V turn it round for a drag."});
        if (const Pick& pick = last_pick(); pick.hit) {
            std::snprintf(text, sizeof(text), "%.2f  %.2f  %.2f", pick.point.x, pick.point.y, pick.point.z);
            facts.push_back({text, "The last clicked point: x, y (down is +), z in metres.", true});
        }
        const Vec3 eye = camera_position();
        std::snprintf(text, sizeof(text), "Camera %.1f  %.1f  %.1f", eye.x, eye.y, eye.z);
        facts.push_back({text,
                         "Where the camera stands, metres. Hold the right button to look, W A S D to fly, Q down, E "
                         "up; the wheel sets the speed.",
                         true});
        const auto width_of = [](const Fact& f) {
            const style::Font face(f.mono ? style::Face::Mono : style::Face::Text);
            return ImGui::CalcTextSize(f.text.c_str()).x;
        };
        float right = 0.0f;
        std::size_t shown = 0;
        for (; shown < facts.size(); ++shown) {
            const float w = width_of(facts[shown]) + 2.0f * space;
            if (shown > 0 && right + w > ImGui::GetWindowWidth() * 0.55f) break;
            right += w;
        }
        const float edge = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - pad - right;

        // The message or the hint, then what stands in the way of a click.
        const std::string waiting = waiting_hint();
        std::string line;
        ImU32 ink = style::kWarning;
        bool wrong = false;
        if (!waiting.empty()) {
            line = waiting;
        } else if (!said.empty() && ImGui::GetTime() - said_at < 6.0) {
            wrong = s.failure == said;
            line = said;
            ink = wrong ? style::kDanger : style::kText;
        } else {
            line = tool_hint();
        }
        std::string notes;
        if (s.pick_filter != 0) notes = std::string("Clicks take ") + pick_kind_name(s.pick_filter) + " only";
        if (!s.layers.models) notes += std::string(notes.empty() ? "" : ", ") + "models are hidden";
        float x = ImGui::GetCursorScreenPos().x;
        const float side = ImGui::GetTextLineHeight();
        if (wrong) {
            draw_icon(list, {x, y}, side, Icon::Warning, ink);
            x += side + style::px(5);
        }
        const float notes_width = notes.empty() ? 0.0f : ImGui::CalcTextSize(notes.c_str()).x + 2.0f * space;
        const float room = std::max(style::px(40), edge - space - x - notes_width);
        const std::string cut = style::shortened(line, room);
        list->AddText({x, y}, ink, cut.c_str());
        ImGui::SetCursorScreenPos({x, y});
        ImGui::InvisibleButton("##said", ImVec2(std::min(room, ImGui::CalcTextSize(cut.c_str()).x + 1.0f), side));
        if (cut != line) style::item_tip(line.c_str());
        if (!notes.empty()) {
            const float at = std::min(x + ImGui::CalcTextSize(cut.c_str()).x + space, edge - notes_width);
            list->AddRectFilled({at, y + style::px(1)}, {at + 1.0f, y + side - style::px(1)}, style::kBorder);
            list->AddText({at + space, y}, style::kWarning, notes.c_str());
            ImGui::SetCursorScreenPos({at + space, y});
            ImGui::InvisibleButton("##notes", ImVec2(notes_width - space, side));
            style::item_tip(
                "The filter and the View menu of the toolbar set it. Esc with nothing selected: every kind.");
        }
        x = edge;
        for (std::size_t i = 0; i < shown; ++i) {
            const Fact& f = facts[i];
            const float w = width_of(f);
            list->AddRectFilled({x, y + style::px(1)}, {x + 1.0f, y + side - style::px(1)}, style::kBorder);
            {
                const style::Font face(f.mono ? style::Face::Mono : style::Face::Text);
                list->AddText({x + space, y}, f.ink, f.text.c_str());
            }
            ImGui::SetCursorScreenPos({x + space, y});
            ImGui::PushID(static_cast<int>(i));
            ImGui::InvisibleButton("##fact", ImVec2(w, side));
            ImGui::PopID();
            style::item_tip(f.tip);
            x += w + 2.0f * space;
        }
    }
    end_bar();
}

// --- the corner of the picture ---

// The world's axes as the camera sees them, and the name of the view: a click on an axis looks along it.
void draw_axes() {
    float area[4];
    if (!free_area(area) || area[2] < style::px(260) || area[3] < style::px(200)) return;
    const float size = style::px(72), label = ImGui::GetFrameHeight(), gap = style::px(8);
    ImGui::SetNextWindowPos(ImVec2(area[0] + area[2] - size - gap, area[1] + gap));
    ImGui::SetNextWindowSize(ImVec2(size, size + label));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const bool open =
        ImGui::Begin("##mapedit.axes", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBackground |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus |
                         ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    if (open) {
        ImDrawList* list = ImGui::GetWindowDrawList();
        const ImVec2 at = ImGui::GetWindowPos(), middle(at.x + size * 0.5f, at.y + size * 0.5f);
        double yaw = 0, pitch = 0;
        camera_angles(&yaw, &pitch);
        const double y = yaw * std::numbers::pi / 180.0, p = pitch * std::numbers::pi / 180.0;
        // The view's right, down and forward in the world; the drawn "up" end of Y is the world's -y.
        const double right[3] = {std::cos(y), 0.0, -std::sin(y)};
        const double down[3] = {-std::sin(y) * std::sin(p), std::cos(p), -std::cos(y) * std::sin(p)};
        const double ahead[3] = {std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p)};
        struct End {
            int axis;
            bool named;
            ImVec2 to;
            double depth;
        };
        std::vector<End> ends;
        const float reach = size * 0.36f;
        for (int k = 0; k < 3; ++k)
            for (const double sign : {1.0, -1.0}) {
                const bool named = k == 1 ? sign < 0 : sign > 0;
                ends.push_back({k,
                                named,
                                {middle.x + static_cast<float>(sign * right[k]) * reach,
                                 middle.y + static_cast<float>(sign * down[k]) * reach},
                                sign * ahead[k]});
            }
        std::sort(ends.begin(), ends.end(), [](const End& a, const End& b) { return a.depth > b.depth; });
        const bool over = ImGui::IsWindowHovered();
        list->AddCircleFilled(middle, size * 0.5f,
                              over ? IM_COL32(0x1E, 0x1F, 0x22, 190) : IM_COL32(0x1E, 0x1F, 0x22, 110), 48);
        const float dot = style::px(8);
        static constexpr const char* kLetter[3] = {"X", "Y", "Z"};
        const End* hit = nullptr;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        for (const End& e : ends)
            if (over && std::hypot(mouse.x - e.to.x, mouse.y - e.to.y) < dot * 1.25f) hit = &e;
        const style::Font strong(style::Face::Strong);
        for (const End& e : ends) {
            const ImU32 ink = style::kAxis[e.axis], faint = (ink & 0x00FFFFFFu) | 0x90000000u;
            if (e.named) {
                list->AddLine(middle, e.to, ink, style::px(2));
                list->AddCircleFilled(e.to, dot, &e == hit ? IM_COL32_WHITE : ink, 20);
                const ImVec2 letter = ImGui::CalcTextSize(kLetter[e.axis]);
                list->AddText({std::round(e.to.x - letter.x * 0.5f), std::round(e.to.y - letter.y * 0.5f)},
                              style::kWindow, kLetter[e.axis]);
            } else {
                list->AddCircleFilled(e.to, dot * 0.62f, &e == hit ? IM_COL32_WHITE : style::kWindow, 16);
                list->AddCircle(e.to, dot * 0.62f, faint, 16, style::px(1.5f));
            }
        }
        if (ImGui::InvisibleButton("##axes", ImVec2(size, size)) && hit != nullptr)
            set_view(hit->axis == 0 ? "side" : hit->axis == 1 ? "top" : "front");
        if (hit != nullptr)
            style::tooltip(hit->axis == 0   ? "Side"
                           : hit->axis == 1 ? "Top"
                                            : "Front",
                           nullptr, "Looks along this axis through a long lens.");
        // The name of the view, which opens the choice.
        static constexpr const char* kShort[] = {"Persp", "Top", "Front", "Side"};
        const char* name = kShort[current_view()];
        const ImVec2 words = ImGui::CalcTextSize(name);
        ImGui::SetCursorScreenPos({at.x, at.y + size});
        if (ImGui::InvisibleButton("##view", ImVec2(size, label))) ImGui::OpenPopup("##views");
        const bool pointed = ImGui::IsItemHovered();
        style::item_tip("The view and its lens.");
        const ImVec2 text(std::round(middle.x - words.x * 0.5f), at.y + size + std::floor((label - words.y) * 0.5f));
        list->AddText({text.x + 1.0f, text.y + 1.0f}, IM_COL32(0, 0, 0, 200), name);
        list->AddText(text, pointed ? IM_COL32_WHITE : style::kText, name);
        if (begin_bar_popup("##views")) {
            const style::Font plain(style::Face::Text);
            view_choice_items();
            ImGui::Separator();
            ImGui::TextDisabled("Lens");
            ImGui::SetNextItemWidth(style::px(150));
            ImGui::SliderFloat("##lens", &state().lens, 1.0f, 16.0f, "x%.1f", ImGuiSliderFlags_Logarithmic);
            style::item_tip("A longer lens flattens the perspective: at x8 and more an axis view reads as a drawing.");
            end_bar_popup();
        }
    }
    ImGui::End();
}

}  // namespace

std::span<const ToolInfo> tool_infos() { return kTools; }

std::string tool_hint() {
    const State& s = state();
    const ToolInfo& t = info_of(s.tool);
    std::string out = std::string(t.name) + ": " + t.hint;
    if (!s.pending.empty())
        out += "  [" + std::to_string(s.pending.size()) + " point" + (s.pending.size() == 1 ? "" : "s") +
               "; Backspace takes one back, Esc drops them]";
    return out;
}

bool begin_bar(const char* id, int dir, float height) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(style::px(dir == ImGuiDir_Left ? 4 : 8), style::px(4)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style::px(2), style::px(4)));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, style::kWindow);
    const bool open = ImGui::BeginViewportSideBar(
        id, ImGui::GetMainViewport(), static_cast<ImGuiDir>(dir), height,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking);
    // One line towards the picture instead of a frame round the bar.
    const ImVec2 lo = ImGui::GetWindowPos(), size = ImGui::GetWindowSize(), hi(lo.x + size.x, lo.y + size.y);
    ImDrawList* list = ImGui::GetWindowDrawList();
    if (dir == ImGuiDir_Up) list->AddRectFilled({lo.x, hi.y - 1.0f}, hi, style::kBorder);
    if (dir == ImGuiDir_Down) list->AddRectFilled(lo, {hi.x, lo.y + 1.0f}, style::kBorder);
    if (dir == ImGuiDir_Left) list->AddRectFilled({hi.x - 1.0f, lo.y}, hi, style::kBorder);
    return open;
}

void end_bar() {
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(5);
}

bool begin_bar_popup(const char* id) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(style::px(10), style::px(8)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style::px(6), style::px(5)));
    if (ImGui::BeginPopup(id)) return true;
    ImGui::PopStyleVar(3);
    return false;
}

void end_bar_popup() {
    ImGui::EndPopup();
    ImGui::PopStyleVar(3);
}

void draw_bars() {
    if (!state().on) return;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style::px(7), style::px(4.5f)));
    draw_toolbar();
    ImGui::PopStyleVar();
    draw_status();
    draw_strip();
    draw_mesh_bar();
    draw_axes();
}

void draw_view_items() {
    State& s = state();
    if (!s.on) return;
    view_choice_items();
    if (ImGui::MenuItem("Focus on the selection", "F", false, !s.selection.empty())) focus_on(s.selection);
    ImGui::Separator();
    for (const Switch& t : picture_switches())
        if (ImGui::MenuItem(t.name, t.key, t.on)) t.set(!t.on);
    ImGui::Separator();
    for (const Switch& t : layer_switches())
        if (ImGui::MenuItem(t.name, t.key, t.on)) t.set(!t.on);
    if (ImGui::BeginMenu("Labels")) {
        static constexpr const char* kModes[] = {"All near enough to read", "The selected only", "Off"};
        for (int i = 0; i < 3; ++i)
            if (ImGui::MenuItem(kModes[i], i == 0 ? "F6" : nullptr, label_settings().mode == i))
                label_settings().mode = i;
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("All rooms (off: only the room flown to)", nullptr, s.isolate_room == 0))
        show_all_rooms(s.isolate_room != 0);
    ImGui::Separator();
    if (ImGui::MenuItem("Layers and colours...")) show_panel("mapedit.layers");
    if (ImGui::MenuItem("Rooms...")) show_panel("mapedit.rooms");
    if (ImGui::MenuItem("Grid & point...")) show_panel("mapedit.workspace");
    if (ImGui::MenuItem("Camera view...")) show_panel("mapedit.camview");
    ImGui::Separator();
}

void draw_tool_items() {
    if (!ImGui::BeginMenu("Tools")) return;
    bool lined = true;
    for (const ToolInfo& t : kTools) {
        // Those of the hand, of the mesh, of the map: a line where the one kind ends.
        if (!lined && (t.tool == Tool::Extrude || t.tool == Tool::CollisionFloor)) ImGui::Separator();
        lined = false;
        if (ImGui::MenuItem(t.name, t.key, state().tool == t.tool)) {
            if (t.tool == Tool::Uv) {
                start_uv_tool();
            } else {
                set_tool(t.tool);
            }
        }
        style::item_tip(t.hint);
    }
    ImGui::EndMenu();
}

}  // namespace sh::tools::mapedit
