// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// How the tools' windows look: one palette, the fonts, the metrics, the icons and the widgets every panel is made of.
// A panel takes its colours and rows from here and never sets its own, so the editor stays one thing.
//
// A panel, in short (map_editor_inspector.cpp is the example to follow):
//
//     if (style::section("Transform")) {                       // a folding header; its state is kept between runs
//         style::vector_row("Position", at, 3, 0.05f, "%.3f");  // X Y Z on neutral fields
//         style::number_row("Scale", &scale, 0.01f, "%.3f", "what it does, one sentence");
//         style::check_row("Two-sided", &two_sided, "...");     // the box stands in the column of the fields
//         style::row("Kind", "...");                            // any other widget: its name first, then the widget,
//         ImGui::Combo("##kind", &kind, "...\0");               // labelled "##..." and as wide as the column
//         style::path_row("Mesh file", file);                   // shortened in the middle, whole in the tooltip
//     }
//     if (style::button("Duplicate", {.icon = Icon::Duplicate, .key = "Ctrl+D"})) ...
//     style::note("One grey sentence.");                        // warning() is amber, problem() red
//
// Words: sentence case ("Mirror picture"), short; the tooltip explains. One primary button in a panel at most; danger
// only for what deletes. A panel with nothing to show says so with empty_state() and the button that leads on.

#pragma once

#include <cstddef>
#include <functional>
#include <span>
#include <string>

#include <imgui.h>

#include "formats/common/json.h"

namespace sh::tools {

// The pictures of the editor, drawn with lines on a grid of 16 (editor_icons.cpp). The first follow the order of the
// map editor's Tool.
enum class Icon : int {
    Select,
    Move,
    Rotate,
    Scale,
    Extrude,
    DrawPolygon,
    Cut,
    Paint,
    Eyedropper,
    AddQuad,
    AddBox,
    AddPlane,
    AddStairs,
    AddWallStrip,
    CollisionFloor,
    CollisionWall,
    Measure,
    Uv,
    FloorRamp,
    Meet,
    WalkHere,
    Weld,
    Object,
    Vertex,
    Edge,
    Face,
    Delete,
    Help,
    Grid,
    Layers,
    Camera,
    Room,
    Weather,
    Event,
    Model,
    Split,
    OtherSide,
    WholePiece,
    Merge,
    Connect,
    MiddlePoint,
    LoopCut,
    Subdivide,
    Flip,
    TwoSides,
    OneSide,
    MirrorX,
    MirrorY,
    MirrorZ,
    Duplicate,
    Separate,
    Copy,
    Paste,
    All,
    None,
    Linked,
    Grow,
    UvMirrorU,
    UvMirrorV,
    UvTurn,
    UvFit,
    UvRepeat,
    UvStretch,
    Save,
    Undo,
    Redo,
    Snap,
    View,
    Hidden,
    Lock,
    Unlock,
    Filter,
    Play,
    More,
    Down,
    Right,
    Left,
    Search,
    Close,
    Reset,
    Add,
    SideLeft,
    SideRight,
    Warning,
    Focus,
    Up,
    AlignLeft,
    AlignRight,
    AlignTop,
    AlignBottom,
    AlignMiddle,
    UvTurnBack,
    UvFitU,
    UvFitV,
    Pause,
    Count,
    Nothing
};
// Its name, for the sheet of all of them and for scripts.
const char* icon_name(Icon icon);
// The picture in the square at `at` of side `side`, in one colour.
void draw_icon(ImDrawList* list, ImVec2 at, float side, Icon icon, ImU32 ink);

namespace style {

// --- the palette ---

inline constexpr ImU32 kWindow = IM_COL32(0x1E, 0x1F, 0x22, 255);  // bars, tabs, lists
inline constexpr ImU32 kPanel = IM_COL32(0x26, 0x28, 0x2C, 255);   // the body of a panel
inline constexpr ImU32 kPopup = IM_COL32(0x2A, 0x2C, 0x31, 255);   // menus, tooltips
inline constexpr ImU32 kField = IM_COL32(0x17, 0x18, 0x1A, 255);   // what is typed into
inline constexpr ImU32 kFieldHover = IM_COL32(0x1C, 0x1E, 0x21, 255);
inline constexpr ImU32 kBorder = IM_COL32(0x3A, 0x3D, 0x42, 255);
inline constexpr ImU32 kHeader = IM_COL32(0x2F, 0x32, 0x37, 255);  // a section's header row
inline constexpr ImU32 kButton = IM_COL32(0x35, 0x38, 0x3E, 255);
inline constexpr ImU32 kHover = IM_COL32(0x42, 0x46, 0x4E, 255);
inline constexpr ImU32 kPressed = IM_COL32(0x2C, 0x2F, 0x34, 255);
inline constexpr ImU32 kText = IM_COL32(0xD6, 0xD8, 0xDC, 255);
inline constexpr ImU32 kSecondary = IM_COL32(0x95, 0x9A, 0xA3, 255);  // notes, units, names of the rows
inline constexpr ImU32 kDisabled = IM_COL32(0x64, 0x69, 0x71, 255);
inline constexpr ImU32 kAccent = IM_COL32(0x3D, 0x7E, 0xDB, 255);  // the active tool, the selected row, a tick
inline constexpr ImU32 kAccentHover = IM_COL32(0x4F, 0x8D, 0xE6, 255);
inline constexpr ImU32 kSelectedRow = IM_COL32(0x2B, 0x4C, 0x7A, 255);
inline constexpr ImU32 kWarning = IM_COL32(0xE5, 0xAE, 0x49, 255);  // warnings, unsaved, what a tool waits for
inline constexpr ImU32 kDanger = IM_COL32(0xE0, 0x62, 0x5C, 255);   // errors and what deletes
inline constexpr ImU32 kAxis[3] = {IM_COL32(0xE2, 0x5B, 0x58, 255), IM_COL32(0x6C, 0xB8, 0x55, 255),
                                   IM_COL32(0x5A, 0x8F, 0xF0, 255)};  // x, y, z
inline ImVec4 vec(ImU32 colour) { return ImGui::ColorConvertU32ToFloat4(colour); }

// --- fonts and metrics ---

// Text: Inter. Strong: its semibold, for headers. Mono: JetBrains Mono, for numbers in fields, coordinates, paths and
// code. A file that is missing falls back to JetBrains Mono, that one to ImGui's own font.
enum class Face { Text, Strong, Mono };
// Reads the fonts beside the executable into the atlas (once, at the start; files are read here and never in a draw).
void load_fonts();
ImFont* font(Face face);
// The whole style at an interface scale: from scratch each time, so a change never compounds.
void apply(float scale);
// Design pixels (at scale 1) as pixels of the screen, whole ones.
float px(float design);

// Pushes a font for a scope.
class Font {
public:
    explicit Font(Face face) { ImGui::PushFont(font(face), 0.0f); }
    ~Font() { ImGui::PopFont(); }
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;
};

// --- text ---

// A name, its key and one sentence, wrapped; `blocked` says why it cannot be done now.
void tooltip(const char* name, const char* key = nullptr, const char* text = nullptr, const char* blocked = nullptr);
// The same for the last item, when the pointer rests on it.
void item_tip(const char* text);
void note(const char* fmt, ...) IM_FMTARGS(1);
void warning(const char* fmt, ...) IM_FMTARGS(1);
void problem(const char* fmt, ...) IM_FMTARGS(1);
// `text` cut to `width`: at its end, or in its middle as a path is cut; the whole text when it fits.
std::string shortened(const std::string& text, float width, bool middle = false);
// A node of a tree (TreePop() when it is true) whose name is cut to the panel and whole in the tooltip.
bool tree_node(const char* id, const std::string& text, ImGuiTreeNodeFlags flags = 0);
// A path or an id in the width there is, whole in the tooltip.
void path_text(const std::string& path);

// --- buttons ---

enum class Weight { Normal, Primary, Quiet, Danger };
struct ButtonLook {
    Weight weight = Weight::Normal;
    Icon icon = Icon::Nothing;
    const char* key = nullptr;      // its shortcut, in the tooltip
    const char* tip = nullptr;      // one sentence
    const char* blocked = nullptr;  // not null and not empty: greyed, with this reason in the tooltip
    float width = 0.0f;             // 0: as its label needs; -1: all there is
    bool on = false;                // lit, as an active tool
    bool arrow = false;             // opens something: a small arrow after the label
    ImU32 ink = 0;                  // 0: the colour of its weight
};

// Before the Begin of a dialog, every frame it is open: it appears in the middle of the window.
void centre_next_dialog();
// The last line of a dialog: "Cancel" and the button that does it, at the right. What was chosen, by a click or by Esc
// (Enter is the caller's: a field may need it).
enum class Answer { None, Accept, Cancel };
Answer dialog_buttons(const char* accept, const ButtonLook& look = {.weight = Weight::Primary, .key = "Enter"});
// `label` may carry "##id". A label that begins with "##" shows the icon only, in a square.
bool button(const char* label, const ButtonLook& look = {});
float button_width(const char* label, const ButtonLook& look = {});
// The next button of a group: on this line while it fits, else on the next. `first` begins the group.
bool flow(const char* label, const ButtonLook& look = {}, bool first = false);
// The width of each of `count` buttons that fill what is left of the line.
float share(int count);
// An icon alone, in a square of `side` (0: a row's height), quiet until pointed at.
bool icon_button(const char* id, Icon icon, bool on, const char* name, const char* key = nullptr,
                 const char* tip = nullptr, const char* blocked = nullptr, float side = 0.0f);

struct Segment {
    const char* label;
    Icon icon = Icon::Nothing;
    const char* key = nullptr;
    const char* tip = nullptr;
};
// One choice of a few as joined buttons; the pressed one, or -1. `names` false: the icons only.
int segmented(const char* id, std::span<const Segment> segments, int current, bool names = true);
float segmented_width(std::span<const Segment> segments, bool names = true);

// --- the rows of a property panel ---

// A header row that folds; what is folded is kept between runs by the window and the title. `action`: an icon at the
// right end (a reset, a menu), its press reported in `*pressed`.
bool section(const char* title, bool open = true, Icon icon = Icon::Nothing, Icon action = Icon::Nothing,
             const char* action_tip = nullptr, bool* pressed = nullptr);
// The same for what is rarely needed: no band, a grey title, folded at first.
bool quiet_section(const char* title, bool open = false);
// ImGui::CollapsingHeader's signature with the look and the memory of section(), for panels not yet rewritten.
bool header(const char* label, ImGuiTreeNodeFlags flags = 0);
// What is folded, for the editor's settings file.
json::Value folded_sections();
void set_folded_sections(const json::Value* from);

// The name of the next widget, in the left column; the widget (labelled "##...") then fills the right one. On a
// narrow panel the name stands above. `reserve`: room kept after the widget for a button.
void row(const char* label, const char* tip = nullptr, float reserve = 0.0f);
bool number_row(const char* label, double* value, float speed, const char* format, const char* tip = nullptr,
                bool mixed = false);
bool check_row(const char* label, bool* value, const char* tip = nullptr);
bool combo_row(const char* label, int* value, const char* zero_separated, const char* tip = nullptr);
void value_row(const char* label, const std::string& text, const char* tip = nullptr);
void path_row(const char* label, const std::string& path, const char* tip = nullptr);
// Numbers of a vector, each with its axis's letter and colour: `count` 2 or 3, `plan` for x and z of a point on the
// ground, a bit of `mixed` for a field whose things differ (shown as a dash). The name stands above the fields, and
// `extras` draws small buttons at the right end of that line (icon buttons of the row's height).
bool vector_row(const char* label, double* values, int count, float speed, const char* format, bool plan = false,
                unsigned mixed = 0, const char* tip = nullptr, const std::function<void()>& extras = {},
                int extra_buttons = 0);
// Two or three numbers with letters of their own ("U", "V"), in the column of the fields.
bool fields_row(const char* label, std::span<const char* const> letters, double* values, float speed,
                const char* format, const char* tip = nullptr, float reserve = 0.0f);
bool integer_row(const char* label, int* value, int lowest, int highest, const char* tip = nullptr);
bool text_row(const char* label, char* buffer, std::size_t size, const char* hint = "", const char* tip = nullptr);
// A choice of a few as joined buttons in the column of the fields; the pressed one, or -1.
int choice_row(const char* label, std::span<const Segment> segments, int current, const char* tip = nullptr,
               bool names = true);
// A small "?" at the end of the line whose tooltip is the longer explanation.
void help_mark(const char* text);
// Only the fields, `width` wide in all.
bool axis_fields(const char* id, double* values, int count, float speed, const char* format, bool plan, unsigned mixed,
                 float width);
// ImGui::Checkbox's signature; the box fills with the accent when ticked.
bool checkbox(const char* label, bool* value);

// --- lists ---

// A field to search in, with a magnifier and a button that clears it, as wide as the panel.
bool search(const char* id, const char* hint, char* buffer, std::size_t size);
// Nothing to show: one grey sentence, and the button that leads on (true: pressed).
bool empty_state(const char* sentence, const char* action = nullptr, Icon icon = Icon::Nothing);

// --- bars ---

// A thin upright line between the groups of a bar, with room on both sides; stays on the line.
void bar_divider();
float bar_divider_width();

}  // namespace style

}  // namespace sh::tools
