// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The Inspector: the properties of what is selected (docs/modding/map-editor.md, "The Inspector"). It is made of the
// widgets of editor_style.h only, and is the example for the other panels: the name on top, a section for each part
// of the thing, names at the left and fields in one column, what is rarely needed in quiet sections at the end.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include "features/tools/editor_style.h"
#include "features/tools/flow.h"
#include "features/tools/map_editor_internal.h"
#include "features/tools/tools_internal.h"

namespace sh::tools::mapedit {

namespace {

// The number of the hold of a field: a drag of it is one step of the undo list. Each hold is its own: a field keeps
// its id from thing to thing, and the next thing's edit in the same field must not join the step before it (one undo
// then took back every such edit at once).
int gesture() {
    static ImGuiID held_before = 0;
    static int holds = 0;
    if (const ImGuiID held = ImGui::GetCurrentContext()->ActiveId; held != held_before) held_before = held, ++holds;
    return (holds & 0x3FFFFFFF) | 0x40000000;
}

void said(const Result<void>& done) {
    if (!done) tell_failed(done.error());
}

// The first line: the picture of the kind, the name, and what `ends` draws at the right end (icon buttons).
void title_row(int kind, const std::string& name, int buttons, const std::function<void()>& ends) {
    const float side = ImGui::GetFrameHeight(), right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    const float y = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(y + std::floor((side - ImGui::GetTextLineHeight()) * 0.5f));
    draw_kind_icon(kind);
    ImGui::SetCursorPosY(y);
    ImGui::AlignTextToFramePadding();
    {
        const style::Font strong(style::Face::Strong);
        const float room = right - ImGui::GetCursorPosX() - side * static_cast<float>(buttons) - style::px(4);
        const std::string shown = style::shortened(name, room, true);
        ImGui::TextUnformatted(shown.c_str());
    }
    style::item_tip(name.c_str());
    if (!ends) return;
    ImGui::SameLine(right - side * static_cast<float>(buttons));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, ImGui::GetStyle().ItemSpacing.y));
    ends();
    ImGui::PopStyleVar();
}

// --- parts of the things ---

// What a wall stops, for every selected wall at once: a kind of wall, and each switch by itself.
void wall_stops_rows(me::Document& d, const me::Item& it) {
    State& s = state();
    static constexpr struct {
        const char* name;
        std::uint8_t stops;
        const char* hint;
    } kKinds[] = {
        {"Solid: stops everything", 0x1F, "The player, every monster, their sight and shots: a wall of the game."},
        {"Low: stops the player only", 0x01,
         "A stump, a low hedge, a fence: Groaners and the like walk over it, Air Screamers fly over it, monsters see "
         "across it and shots pass it."},
        {"Fence: stops the player and walkers", 0x03,
         "The player and monsters on foot stay behind it; fliers, sight and shots pass it."},
    };
    static constexpr const char* kSwitch[5] = {"The player", "Walking monsters", "Flying monsters", "Monsters' sight",
                                               "Shots"};
    int now = 3;
    for (int k = 0; k < 3; ++k)
        if (kKinds[k].stops == it.stops) now = k;
    const auto apply = [&](std::uint8_t stops) {
        d.begin("wall kind");
        for (const std::string& key : s.selection) {
            const me::Item* w = d.find(key);
            if (w == nullptr || w->kind != me::Kind::Wall) continue;
            for (int bit = 0; bit < 5; ++bit)
                said((stops & (1u << bit)) != 0 ? d.erase_field(key, me::kWallStops[bit])
                                                : d.set_switch(key, me::kWallStops[bit], false));
        }
        d.commit();
    };
    style::row("Kind",
               "What the wall stops (mod_collision.json \"stops_player\", \"stops_walkers\", \"stops_fliers\", "
               "\"stops_sight\", \"stops_shots\"). A wall that lets something through is drawn pink. The game's own "
               "walls stop everything.");
    if (ImGui::BeginCombo("##kind", now < 3 ? kKinds[now].name : "Custom")) {
        for (int k = 0; k < 3; ++k) {
            if (ImGui::Selectable(kKinds[k].name, now == k)) apply(kKinds[k].stops);
            style::item_tip(kKinds[k].hint);
        }
        ImGui::EndCombo();
    }
    for (int bit = 0; bit < 5; ++bit) {
        bool on = (it.stops & (1u << bit)) != 0;
        style::row(bit == 0 ? "Stops" : "##stops");
        if (style::checkbox(kSwitch[bit], &on))
            apply(static_cast<std::uint8_t>(on ? it.stops | (1u << bit) : it.stops & ~(1u << bit)));
    }
}

// The same as Edit > Mirror: about the middle of the selection, or about the 3D cursor.
void mirror_row() {
    static constexpr struct {
        const char* label;
        int axis;
        Icon icon;
        const char* key;
        const char* tip;
    } kAxes[] = {{"X##mirror", 0, Icon::MirrorX, "M", "Left - right: across X."},
                 {"Y##mirror", 1, Icon::MirrorY, "Alt+M",
                  "Up - down: across Y; placed models become editable meshes of the mod."},
                 {"Z##mirror", 2, Icon::MirrorZ, "Shift+M", "Front - back: across Z."}};
    bool& at_cursor = mirror_at_cursor();
    const std::optional<me::Vec3> about = at_cursor ? state().cursor : std::nullopt;
    style::row("Mirror", "The selection as its mirror image, about its middle or about the 3D cursor.");
    const float each = style::share(3);
    for (const auto& a : kAxes) {
        if (a.axis != 0) ImGui::SameLine();
        if (style::button(a.label, {.icon = a.icon, .key = a.key, .tip = a.tip, .width = each}))
            (void)mirror_keys(state().selection, a.axis, about);
    }
    style::row("##about");
    style::checkbox("About the 3D cursor", &at_cursor);
    style::item_tip(
        "Off, or no cursor put: about the middle of the selection. Shift and a right click put the cursor.");
}

void number_field(me::Document& d, const std::string& key, const char* label, const char* field, double value,
                  float speed, const char* tip) {
    if (!style::number_row(label, &value, speed, "%.4f", tip)) return;
    d.begin("set", gesture());
    (void)d.set_number(key, field, value);
    d.commit();
}

// The points of a wall or the corners of an area.
void point_rows(me::Document& d, const me::Item& it) {
    if (it.kind == me::Kind::Room || it.kind == me::Kind::Weather) return;  // edge_rows has them
    const bool wall = it.kind == me::Kind::Wall;
    const float side = ImGui::GetFrameHeight(), gap = style::px(2);
    for (std::size_t i = 0; i < it.points.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        double p[2] = {it.points[i][0], it.points[i][1]};
        style::row(((wall ? "Point " : "Corner ") + std::to_string(i + 1)).c_str());
        const float width = ImGui::GetContentRegionAvail().x - (wall ? 2.0f * side + 2.0f * gap : 0.0f);
        if (style::axis_fields("##point", p, 2, static_cast<float>(state().step * 0.2), "%.3f", true, 0, width)) {
            d.begin("move point", gesture());
            (void)d.set_point(it.key, static_cast<int>(i), {p[0], p[1]});
            d.commit();
        }
        if (wall) {
            ImGui::SameLine(0.0f, gap);
            if (style::icon_button("##add", Icon::Add, false, "Add a point after this one")) {
                const me::Point next = i + 1 < it.points.size() ? it.points[i + 1] : me::Point{p[0] + 1.0, p[1]};
                (void)d.insert_point(it.key, static_cast<int>(i), {(p[0] + next[0]) * 0.5, (p[1] + next[1]) * 0.5});
            }
            ImGui::SameLine(0.0f, gap);
            if (style::icon_button("##remove", Icon::Close, false, "Delete this point"))
                (void)d.remove_point(it.key, static_cast<int>(i));
        }
        ImGui::PopID();
    }
}

void transform_section(me::Document& d, const me::Item& it) {
    State& s = state();
    // The fields show the last selected thing's values; one where the selection differs shows a dash until edited.
    unsigned mixed_position = 0, mixed_rotation = 0;
    bool mixed_scale = false;
    for (const std::string& k : s.selection) {
        const me::Item* o = d.find(k);
        if (o == nullptr) continue;
        for (int i = 0; i < 3; ++i) {
            if (std::abs(o->position[i] - it.position[i]) > 1e-6) mixed_position |= 1u << i;
            if (o->kind == me::Kind::Model && std::abs(o->rotation[i] - it.rotation[i]) > 1e-6)
                mixed_rotation |= 1u << i;
        }
        if (o->kind == me::Kind::Model && o->source.plain.empty() && std::abs(o->source.scale - it.source.scale) > 1e-9)
            mixed_scale = true;
    }
    if (!style::section("Transform")) return;
    const bool several = s.selection.size() > 1;
    double position[3] = {it.position[0], it.position[1], it.position[2]};
    const auto copy = [&it] {
        if (style::icon_button("##copy", Icon::Copy, false, "Copy as { x, y, z }"))
            copy_to_clipboard(me::point_lua(it.position));
    };
    if (style::vector_row("Position", position, 3, static_cast<float>(s.step * 0.2), "%.4f", false, mixed_position,
                          several ? "Metres; every selected thing moves by the same way." : "Metres; Y grows downward.",
                          copy, 1))
        said(edit_selection_position(s.selection, it.key, {position[0], position[1], position[2]}, gesture()));
    if (it.kind != me::Kind::Model) return;

    double rotation[3] = {it.rotation[0], it.rotation[1], it.rotation[2]};
    const auto quarter = [&] {
        for (const double turn : {-90.0, 90.0}) {
            if (turn > 0.0) ImGui::SameLine(0.0f, 0.0f);
            if (!style::button(turn < 0.0 ? "-90\xC2\xB0" : "+90\xC2\xB0",
                               {.weight = style::Weight::Quiet,
                                .tip = "A quarter turn about the upright axis; each model about its own origin.",
                                .width = ImGui::GetFrameHeight() * 2.0f}))
                continue;
            std::vector<std::pair<std::string, me::Vec3>> models;
            for (const std::string& k : s.selection)
                if (const me::Item* o = d.find(k); o != nullptr && o->kind == me::Kind::Model)
                    models.push_back({k, o->position});
            d.begin("rotate");
            for (const auto& [k, at] : models) (void)d.rotate_y(k, at[0], at[2], turn);
            d.commit();
        }
    };
    if (style::vector_row("Rotation", rotation, 3, 0.5f, "%.2f\xC2\xB0", false, mixed_rotation, "Degrees.", quarter, 4))
        said(edit_selection_rotation(s.selection, it.key, {rotation[0], rotation[1], rotation[2]}, gesture()));
    if (it.source.plain.empty()) {
        double scale = it.source.scale;
        if (style::number_row("Scale", &scale, 0.01f, "%.3f",
                              several ? "Multiplies the scale of every selected model by the same factor." : nullptr,
                              mixed_scale) &&
            scale > 0.01)
            said(edit_selection_scale(s.selection, it.key, scale, gesture()));
    }
    if (!it.source.map.empty() && !several) {
        bool mirror = it.source.mirror;
        if (style::check_row("Mirrored", &mirror, "The model as its mirror image, left - right."))
            (void)d.mirror_x(it.key, it.position[0]);
    }
    bool two_sided = it.two_sided;
    if (style::check_row(
            "Two-sided", &two_sided,
            "Draws every face of this model from behind too (\"two_sided\" of its record), for a one-sided "
            "plane of the game such as a sign; the game itself culls their backs. Off by default."))
        said(two_sided ? d.set_switch(it.key, "two_sided", true) : d.erase_field(it.key, "two_sided"));
}

void model_section(const me::Item& it) {
    const State& s = state();
    if (!style::section("Model")) return;
    if (s.selection.size() == 1) draw_name_rows(it.key);
    if (!it.source.map.empty()) {
        style::value_row("Made of", it.source.model);
        style::value_row("From", it.source.map + (it.source.cell.empty() ? "" : ", cell " + it.source.cell));
    } else if (!it.source.file.empty()) {
        if (s.selection.size() == 1) draw_mesh_users_rows(it.key);
    } else {
        style::value_row("Made of", it.source.plain + " of this map");
    }
    if (style::button("Collision from the model...",
                      {.icon = Icon::CollisionFloor,
                       .tip = "Finds floors, stairs, walls and columns on the faces of the selected models and shows "
                              "them: you tick what becomes collision (the Collision panel).",
                       .width = -1.0f}))
        defer([] { colgen_open(); });
}

void other_section(me::Document& d, const me::Item& it) {
    if (!style::section("Properties")) return;
    switch (it.kind) {
        case me::Kind::Floor:
            if (!it.outline.empty()) {
                style::note(
                    "A floor of %zu corners. Its corners, heights, edges and material are in the Collision panel.",
                    it.outline.size());
                if (style::button("Open the Collision panel", {.icon = Icon::CollisionFloor, .width = -1.0f}))
                    show_panel("mapedit.collision");
                return;
            }
            number_field(d, it.key, "Height", "y", it.y, 0.01f, "Y of the floor, metres; down is +.");
            number_field(d, it.key, "Material", "ground", it.number, 0.05f,
                         "What the ground is made of: a number of the game, it decides the footsteps.");
            draw_ramp_rows(it);
            break;
        case me::Kind::Wall:
            number_field(d, it.key, "Top", "top", it.top, 0.01f, "Y of its upper edge, metres; down is +.");
            wall_stops_rows(d, it);
            break;
        case me::Kind::Foliage:
            number_field(d, it.key, "Kind", "kind", it.number, 0.02f, "0 is a tree, 1 a bush.");
            break;
        case me::Kind::Room:
        case me::Kind::Weather:
            area_rows(it);
            break;
        case me::Kind::Camera:
            camera_selection_rows(it);
            return;
        case me::Kind::Hidden:
            style::note("%s of the game's cells is not drawn (after a save). Delete this entry to show it again.",
                        it.detail.c_str());
            break;
        case me::Kind::Event:
            style::note("An event of the mod (%s)%s.", it.detail.c_str(),
                        it.has_place ? "" : ". It stands at a point of the map and is not moved here");
            if (!it.has_place) style::value_row("Map point", std::to_string(it.number));
            break;
        default:
            break;
    }
    if (it.outline.empty()) point_rows(d, it);
}

void actions_section(const me::Item& it) {
    State& s = state();
    if (!style::section("Actions")) return;
    if (s.selection.size() > 1 && it.kind == me::Kind::Model) {
        if (style::button("Combine into one model",
                          {.icon = Icon::Merge,
                           .key = "Ctrl+J",
                           .tip = "The first selected model takes the faces of the others in, where they stand; the "
                                  "others are removed. Models that are not editable meshes yet are made so first.",
                           .width = -1.0f}))
            join_named(s.selection);
    }
    const float each = style::share(2);
    if (style::button("Duplicate", {.icon = Icon::Duplicate, .key = "Ctrl+D", .width = each}))
        (void)duplicate_keys(s.selection, {s.step, 0.0, 0.0});
    ImGui::SameLine();
    if (style::button("Delete", {.weight = style::Weight::Danger, .icon = Icon::Delete, .key = "Del", .width = each}))
        (void)remove_keys(s.selection);
    mirror_row();
}

// The numbers as the files and the Lua API have them.
void q12_section(const me::Item& it) {
    if (!style::quiet_section("Q12 values")) return;
    const style::Font mono(style::Face::Mono);
    static constexpr const char* kLetter[3] = {"X", "Y", "Z"};
    for (std::size_t i = 0; i < 3; ++i) style::value_row(kLetter[i], std::to_string(me::to_q12(it.position[i])));
}

void record_section(const me::Document& d, const me::Item& it) {
    if (!style::quiet_section("The record in the file")) return;
    const style::Font mono(style::Face::Mono);
    const std::string text = d.record_text(it.key);
    const float lines =
        static_cast<float>(std::min<std::ptrdiff_t>(std::count(text.begin(), text.end(), '\n') + 2, 24));
    if (ImGui::BeginChild("##record", ImVec2(0.0f, lines * ImGui::GetTextLineHeight() + style::px(12)),
                          ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
        ImGui::TextUnformatted(text.c_str());
    ImGui::EndChild();
}

// --- what can be selected ---

// A piece of the game's own map: read only, with the ways to make it the mod's.
void piece_rows(const std::string& key, const Piece& piece) {
    State& s = state();
    title_row(static_cast<int>(me::Kind::Model), piece.at.cell + "/" + piece.at.model, 0, {});
    style::note("A piece of the game's map: read only.");
    if (style::section("Transform")) {
        char text[96];
        std::snprintf(text, sizeof(text), "%.3f  %.3f  %.3f", piece.at.position[0], piece.at.position[1],
                      piece.at.position[2]);
        {
            const style::Font mono(style::Face::Mono);
            style::value_row("Position", text);
            std::snprintf(text, sizeof(text), "%.1f\xC2\xB0", piece.at.yaw);
            style::value_row("Turned", text);
        }
        if (!piece.at.upright) style::note("The cell leans or sizes it: a copy stands upright at size 1.");
    }
    if (style::section("Make it the mod's")) {
        const float each = style::share(2);
        if (style::button("Copy", {.icon = Icon::Copy, .key = "Ctrl+C", .width = each})) copy_keys(s.selection);
        ImGui::SameLine();
        if (style::button(
                "Copy it here",
                {.icon = Icon::Duplicate, .tip = "A placed model of the mod where the piece stands.", .width = each}))
            defer([keys = s.selection] { (void)copy_into_mod(keys); });
        style::note(
            "The game's cells are read only: make a copy the mod owns and take the original out of the picture. Its "
            "collision stays the game's.");
        if (style::button("Make an editable copy, hide the original",
                          {.weight = style::Weight::Primary, .width = -1.0f})) {
            with_mesh_name("The copy is an editable mesh of the mod. Its name:", suggest_mesh_name(key), [key] {
                const UndoAction action("replace " + key.substr(5));
                const Result<std::string> made = mesh_from_model(key);
                const Result<void> hidden = made ? hide_piece(key) : Result<void>::fail(made.error());
                if (made) select({made.value()});
                tell(made && hidden, !made     ? made.error()
                                     : !hidden ? hidden.error()
                                               : "an editable copy stands in the piece's place; the original goes "
                                                 "from the picture after the next save");
            });
        }
        if (style::button("Hide the original only", {.icon = Icon::Hidden, .width = -1.0f})) said(hide_piece(key));
    }
}

// An author's group selected whole: its name, the point it turns about, and the place and turn of that point, which
// move and turn every thing of it together.
void group_rows(me::Document& d, int group) {
    State& s = state();
    static int named_for = -1;
    static char name[64] = "";
    static std::string turned_for;
    static double turned = 0.0;
    std::string chosen;
    for (const std::string& k : s.selection) chosen += k + '\n';
    if (named_for != group || turned_for != chosen) {
        named_for = group;
        std::snprintf(name, sizeof(name), "%s", outliner_group_name(group).c_str());
    }
    if (turned_for != chosen) turned_for = chosen, turned = 0.0;
    title_row(-1, outliner_group_name(group), 0, {});
    style::note("%zu things: the handles move, turn and size them as one.", s.selection.size());
    style::row("Name");
    if (ImGui::InputText("##group", name, sizeof(name), ImGuiInputTextFlags_EnterReturnsTrue) ||
        (ImGui::IsItemDeactivatedAfterEdit() && name[0] != '\0'))
        outliner_rename_group(group, name);
    if (style::section("Transform")) {
        style::combo_row(
            "Pivot", &s.group_pivot, "The centre\0The first thing\0The picked point\0",
            "The point the group turns and sizes about: the middle of its box (as \"handles at\" in Layers "
            "says), the first thing of it, or the point last picked in the picture.");
        const std::vector<std::string> keys = selected_things();
        const me::Vec3 pivot = selection_pivot(keys);
        double at[3] = {pivot[0], pivot[1], pivot[2]};
        if (style::vector_row("Position", at, 3, 0.05f, "%.3f")) {
            const me::Vec3 by{at[0] - pivot[0], at[1] - pivot[1], at[2] - pivot[2]};
            d.begin("move group", gesture());
            for (const std::string& k : keys) (void)d.translate(k, by);
            d.commit();
        }
        double turn = turned;
        if (style::number_row("Turn about Y", &turn, 0.5f, "%.1f\xC2\xB0",
                              "How far the group has been turned since it was selected.") &&
            std::abs(turn - turned) > 1e-9) {
            d.begin("turn group", gesture());
            for (const std::string& k : keys) (void)d.rotate_y(k, pivot[0], pivot[2], turn - turned);
            d.commit();
            turned = turn;
        }
    }
    if (style::section("Actions")) mirror_row();
}

void thing_rows(me::Document& d, const std::string& key) {
    const State& s = state();
    const me::Item* found = d.find(key);
    if (found == nullptr) return;
    const me::Item it = *found;  // the edits below remake the list
    const bool several = s.selection.size() > 1;
    title_row(static_cast<int>(it.kind), it.kind == me::Kind::Hidden ? it.detail : it.id, 2, [&it] {
        const bool hidden = item_hidden(it.key), locked = item_locked(it.key);
        if (style::icon_button("##eye", hidden ? Icon::Hidden : Icon::View, false, hidden ? "Show" : "Hide", nullptr,
                               "Whether it is drawn in the editor's view (the eye of its Scene row)."))
            set_item_hidden({it.key}, !hidden, locked);
        ImGui::SameLine(0.0f, 0.0f);
        if (style::icon_button("##lock", locked ? Icon::Lock : Icon::Unlock, locked, locked ? "Unlock" : "Lock",
                               nullptr,
                               "Locked, a click in the picture passes through it (the lock of its Scene row)."))
            set_item_hidden({it.key}, hidden, !locked);
    });
    if (several)
        style::note("and %zu more. The handles and the fields change them all; a dash: they differ.",
                    s.selection.size() - 1);
    // What a hidden layer holds is selected from the Scene list only: said, with the way back.
    if (!layer_shows(it)) {
        style::warning("Its layer is hidden: it cannot be clicked in the picture.");
        if (style::button("Show the layer", {.icon = Icon::View})) *layer_switch(it.kind) = true;
    }
    transform_section(d, it);
    if (it.kind == me::Kind::Model) {
        model_section(it);
    } else {
        other_section(d, it);
    }
    // The rows above may have remade or removed the thing.
    const me::Item* now = d.find(it.key);
    if (now == nullptr) return;
    const me::Item after = *now;
    actions_section(after);
    q12_section(after);
    if (d.find(after.key) != nullptr) record_section(d, after);
}

}  // namespace

void draw_inspector_panel() {
    State& s = state();
    if (!s.on || doc() == nullptr) {
        if (style::empty_state("No mod is chosen.", "Choose a mod...", Icon::Model)) show_panel("mapedit.main");
        return;
    }
    me::Document& d = *doc();
    if (camview_selection_rows()) return;
    if (s.selection.empty()) {
        if (style::empty_state("Nothing is selected. Click a thing in the picture or in the Scene list.",
                               side_open(true) ? nullptr : "Open the Scene list"))
            show_panel("mapedit.scene");
        return;
    }
    const std::string key = s.selection.back();
    if (is_marker(key)) {
        draw_marker_properties(key);
        style::note("F flies to it.");
    } else if (const Piece* piece = key.starts_with("game:") ? find_piece(key) : nullptr; piece != nullptr) {
        piece_rows(key, *piece);
    } else if (const int group = outliner_selected_group(); group >= 0) {
        group_rows(d, group);
    } else {
        thing_rows(d, key);
    }
}

}  // namespace sh::tools::mapedit
