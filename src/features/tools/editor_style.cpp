// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The look of the tools' windows (editor_style.h): the palette in ImGui's style, the fonts and the widgets.

#include "features/tools/editor_style.h"

#include <SDL3/SDL_filesystem.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <string_view>
#include <vector>

#include "engine/app/pc_paths.h"
#include "features/tools/tools.h"

namespace sh::tools::style {

namespace {

constexpr float kFontSize = 15.0f;

struct Fonts {
    ImFont* text = nullptr;
    ImFont* strong = nullptr;
    ImFont* mono = nullptr;
};
Fonts s_fonts;

std::string font_path(const char* file) {
    const std::string path = std::string(PcPaths_ExeDir()) + "/fonts/" + file;
    return SDL_GetPathInfo(path.c_str(), nullptr) ? path : std::string();
}

// Inter's figures are of different widths, and a number that changes would jump. The same file is merged a second time
// for the figures alone, each on the width of the widest; `advance` is that width, a part of the font's size.
ImFont* add_inter(const char* file, float advance) {
    const std::string path = font_path(file);
    if (path.empty()) return nullptr;
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    static constexpr ImWchar kFigures[] = {'0', '9', 0};
    static constexpr ImWchar kTheRest[] = {0x20, 0x2F, 0x3A, 0xFFFF, 0};
    ImFontConfig rest;
    rest.GlyphExcludeRanges = kFigures;
    ImFont* made = atlas->AddFontFromFileTTF(path.c_str(), kFontSize, &rest);
    if (made == nullptr) return nullptr;
    ImFontConfig figures;
    figures.MergeMode = true;
    figures.GlyphExcludeRanges = kTheRest;
    figures.GlyphMinAdvanceX = figures.GlyphMaxAdvanceX = advance * kFontSize;
    (void)atlas->AddFontFromFileTTF(path.c_str(), kFontSize, &figures);
    return made;
}

// Rounded corners of a widget, as the style has them.
float rounding() { return ImGui::GetStyle().FrameRounding; }

float icon_side() { return std::round(ImGui::GetFontSize() * 16.0f / kFontSize); }

bool named(const char* text) { return text != nullptr && text[0] != '\0'; }

void tip_text(const char* text) {
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
}

void text_in(ImU32 colour, const char* fmt, va_list args) {
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    ImGui::TextWrappedV(fmt, args);
    ImGui::PopStyleColor();
}

// --- what is folded ---

std::map<std::string, bool>& sections() {
    static std::map<std::string, bool> open;  // only those the user has folded or unfolded
    return open;
}

std::string section_key(const char* title) {
    const char* window = ImGui::GetCurrentWindow()->RootWindow->Name;
    std::string key(window, ImGui::FindRenderedTextEnd(window));
    // A title with "###id" is remembered by its id: the words before it may count something.
    const std::string_view full(title);
    const std::size_t id = full.find("###");
    key += '/';
    key += id == std::string_view::npos ? std::string(title, ImGui::FindRenderedTextEnd(title))
                                        : std::string(full.substr(id + 3));
    return key;
}

bool fold_row(const char* title, bool open_first, Icon icon, bool band, Icon action, const char* action_tip,
              bool* pressed) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    const std::string key = section_key(title);
    const auto kept = sections().find(key);
    bool open = kept != sections().end() ? kept->second : open_first;

    const float height = ImGui::GetFrameHeight(), wide = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    if (band) ImGui::Dummy(ImVec2(0.0f, 0.0f));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool with_action = action != Icon::Nothing;
    ImGui::PushID(title);
    if (ImGui::InvisibleButton("##fold", ImVec2(wide - (with_action ? height : 0.0f), height))) {
        open = !open;
        sections()[key] = open;
    }
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* list = ImGui::GetWindowDrawList();
    if (band) list->AddRectFilled(at, {at.x + wide, at.y + height}, hovered ? kButton : kHeader, rounding());
    const float side = icon_side(), top = at.y + std::floor((height - side) * 0.5f);
    const ImU32 ink = band ? kText : hovered ? kText : kSecondary;
    draw_icon(list, {at.x + px(3), top}, side, open ? Icon::Down : Icon::Right, band ? kSecondary : ink);
    float x = at.x + px(5) + side;
    if (icon != Icon::Nothing) {
        draw_icon(list, {x, top}, side, icon, kSecondary);
        x += side + px(5);
    }
    {
        const Font strong(band ? Face::Strong : Face::Text);
        const float room = at.x + wide - (with_action ? height : 0.0f) - x - px(4);
        const std::string shown = shortened(std::string(title, ImGui::FindRenderedTextEnd(title)), room);
        list->AddText({x, at.y + std::floor((height - ImGui::GetFontSize()) * 0.5f)}, ink, shown.c_str());
    }
    if (with_action) {
        ImGui::SameLine(0.0f, 0.0f);
        const bool hit = icon_button("##action", action, false, action_tip != nullptr ? action_tip : "");
        if (pressed != nullptr) *pressed = hit;
    }
    ImGui::PopID();
    return open;
}

// The part of the width the names take.
constexpr float kNameShare = 0.38f;

bool narrow() { return ImGui::GetContentRegionAvail().x < px(210); }

}  // namespace

// --- fonts and metrics ---

void load_fonts() {
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    s_fonts.text = add_inter("Inter-Regular.ttf", 0.5215f);
    s_fonts.strong = add_inter("Inter-SemiBold.ttf", 0.5375f);
    if (const std::string path = font_path("JetBrainsMonoNL-Regular.ttf"); !path.empty())
        s_fonts.mono = atlas->AddFontFromFileTTF(path.c_str(), kFontSize);
    if (s_fonts.mono == nullptr) s_fonts.mono = s_fonts.text == nullptr ? atlas->AddFontDefault() : s_fonts.text;
    if (s_fonts.text == nullptr) s_fonts.text = s_fonts.mono;
    if (s_fonts.strong == nullptr) s_fonts.strong = s_fonts.text;
    ImGui::GetIO().FontDefault = s_fonts.text;
}

ImFont* font(Face face) {
    ImFont* chosen = face == Face::Text ? s_fonts.text : face == Face::Strong ? s_fonts.strong : s_fonts.mono;
    return chosen != nullptr ? chosen : ImGui::GetFont();
}

float px(float design) { return std::round(design * ui_scale()); }

void apply(float scale) {
    ImGuiStyle s;
    s.FontSizeBase = kFontSize;
    s.WindowPadding = {8, 8};
    s.FramePadding = {7, 3};
    s.CellPadding = {6, 3};
    s.ItemSpacing = {6, 5};
    s.ItemInnerSpacing = {5, 4};
    s.IndentSpacing = 16;
    // The tabs of a narrow side get shorter before they scroll: each stays in sight.
    s.TabMinWidthShrink = 38;
    s.ScrollbarSize = 11;
    s.GrabMinSize = 9;
    s.WindowBorderSize = 1;
    s.ChildBorderSize = 1;
    s.PopupBorderSize = 1;
    s.FrameBorderSize = 1;
    s.TabBorderSize = 0;
    s.TabBarBorderSize = 0;
    s.TabBarOverlineSize = 2;
    s.TabCloseButtonMinWidthSelected = 0;
    s.TabCloseButtonMinWidthUnselected = 1e6f;
    s.WindowRounding = 5;
    s.ChildRounding = 3;
    s.FrameRounding = 3;
    s.PopupRounding = 4;
    s.ScrollbarRounding = 5;
    s.GrabRounding = 3;
    s.TabRounding = 3;
    s.WindowTitleAlign = {0.0f, 0.5f};
    s.WindowMenuButtonPosition = ImGuiDir_None;
    s.DockingNodeHasCloseButton = false;
    s.DockingSeparatorSize = 3;
    s.SeparatorTextBorderSize = 1;
    s.SeparatorTextPadding = {0, 3};
    s.DisabledAlpha = 0.45f;
    s.HoverStationaryDelay = 0.15f;
    s.HoverDelayShort = 0.25f;
    s.ScaleAllSizes(scale);
    s.FontScaleDpi = scale;

    const auto set = [&s](ImGuiCol which, ImU32 colour) { s.Colors[which] = vec(colour); };
    ImGui::StyleColorsDark(&s);
    set(ImGuiCol_Text, kText);
    set(ImGuiCol_TextDisabled, kSecondary);
    set(ImGuiCol_WindowBg, kPanel);
    set(ImGuiCol_ChildBg, kWindow);
    set(ImGuiCol_PopupBg, kPopup);
    set(ImGuiCol_Border, kBorder);
    set(ImGuiCol_BorderShadow, 0);
    set(ImGuiCol_FrameBg, kField);
    set(ImGuiCol_FrameBgHovered, kFieldHover);
    set(ImGuiCol_FrameBgActive, kFieldHover);
    set(ImGuiCol_TitleBg, kWindow);
    set(ImGuiCol_TitleBgActive, kWindow);
    set(ImGuiCol_TitleBgCollapsed, kWindow);
    set(ImGuiCol_MenuBarBg, kWindow);
    set(ImGuiCol_ScrollbarBg, 0);
    set(ImGuiCol_ScrollbarGrab, kHover);
    set(ImGuiCol_ScrollbarGrabHovered, IM_COL32(0x55, 0x5A, 0x63, 255));
    set(ImGuiCol_ScrollbarGrabActive, IM_COL32(0x66, 0x6B, 0x75, 255));
    set(ImGuiCol_CheckMark, kAccentHover);
    set(ImGuiCol_SliderGrab, IM_COL32(0x6A, 0x70, 0x7B, 255));
    set(ImGuiCol_SliderGrabActive, kAccent);
    set(ImGuiCol_Button, kButton);
    set(ImGuiCol_ButtonHovered, kHover);
    set(ImGuiCol_ButtonActive, kPressed);
    set(ImGuiCol_Header, kSelectedRow);
    set(ImGuiCol_HeaderHovered, kHover);
    set(ImGuiCol_HeaderActive, kPressed);
    set(ImGuiCol_Separator, kBorder);
    set(ImGuiCol_SeparatorHovered, kAccent);
    set(ImGuiCol_SeparatorActive, kAccentHover);
    set(ImGuiCol_ResizeGrip, 0);
    set(ImGuiCol_ResizeGripHovered, kHover);
    set(ImGuiCol_ResizeGripActive, kAccent);
    set(ImGuiCol_InputTextCursor, kText);
    set(ImGuiCol_Tab, kWindow);
    set(ImGuiCol_TabHovered, kHeader);
    set(ImGuiCol_TabSelected, kPanel);
    set(ImGuiCol_TabSelectedOverline, kAccent);
    set(ImGuiCol_TabDimmed, kWindow);
    set(ImGuiCol_TabDimmedSelected, kPanel);
    set(ImGuiCol_TabDimmedSelectedOverline, IM_COL32(0x5B, 0x61, 0x6B, 255));
    set(ImGuiCol_DockingPreview, IM_COL32(0x3D, 0x7E, 0xDB, 110));
    set(ImGuiCol_DockingEmptyBg, kWindow);
    set(ImGuiCol_PlotLines, kSecondary);
    set(ImGuiCol_PlotLinesHovered, kAccentHover);
    set(ImGuiCol_PlotHistogram, kAccent);
    set(ImGuiCol_PlotHistogramHovered, kAccentHover);
    set(ImGuiCol_TableHeaderBg, kHeader);
    set(ImGuiCol_TableBorderStrong, kBorder);
    set(ImGuiCol_TableBorderLight, IM_COL32(0x31, 0x34, 0x39, 255));
    set(ImGuiCol_TableRowBg, 0);
    set(ImGuiCol_TableRowBgAlt, IM_COL32(255, 255, 255, 6));
    set(ImGuiCol_TextLink, kAccentHover);
    set(ImGuiCol_TextSelectedBg, IM_COL32(0x3D, 0x7E, 0xDB, 120));
    set(ImGuiCol_TreeLines, kBorder);
    set(ImGuiCol_DragDropTarget, kAccentHover);
    set(ImGuiCol_UnsavedMarker, kWarning);
    set(ImGuiCol_NavCursor, kAccent);
    set(ImGuiCol_ModalWindowDimBg, IM_COL32(0, 0, 0, 120));
    ImGui::GetStyle() = s;
}

// --- text ---

void tooltip(const char* name, const char* key, const char* text, const char* blocked) {
    if (!ImGui::BeginTooltip()) return;
    if (named(name)) {
        const Font strong(Face::Strong);
        ImGui::TextUnformatted(name, ImGui::FindRenderedTextEnd(name));
    }
    if (named(key)) {
        if (named(name)) ImGui::SameLine(0.0f, px(12));
        const Font mono(Face::Mono);
        ImGui::TextDisabled("%s", key);
    }
    if (named(blocked)) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarning);
        tip_text(blocked);
        ImGui::PopStyleColor();
    }
    if (named(text)) {
        ImGui::PushStyleColor(ImGuiCol_Text, named(name) ? kSecondary : kText);
        tip_text(text);
        ImGui::PopStyleColor();
    }
    ImGui::EndTooltip();
}

void item_tip(const char* text) {
    if (named(text) && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        tooltip(nullptr, nullptr, text);
}

void note(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    text_in(kSecondary, fmt, args);
    va_end(args);
}

void warning(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    text_in(kWarning, fmt, args);
    va_end(args);
}

void problem(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    text_in(kDanger, fmt, args);
    va_end(args);
}

std::string shortened(const std::string& text, float width, bool middle) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
    // The starts of the characters: a cut never falls inside one.
    std::vector<std::size_t> starts;
    for (std::size_t i = 0; i < text.size(); ++i)
        if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) starts.push_back(i);
    const std::string dots = "\xE2\x80\xA6";
    const auto keep = [&](std::size_t kept) {
        const std::size_t tail = middle ? kept - kept / 3 : 0, front = kept - tail;
        std::string out = text.substr(0, front < starts.size() ? starts[front] : text.size()) + dots;
        if (tail > 0) out += text.substr(starts[starts.size() - tail]);
        return out;
    };
    std::size_t low = 0, high = starts.size();
    while (low + 1 < high) {
        const std::size_t half = (low + high) / 2;
        (ImGui::CalcTextSize(keep(half).c_str()).x <= width ? low : high) = half;
    }
    return keep(low);
}

void centre_next_dialog() {
    // Wrapped text gives a window its size over the first frames; it is centred again until that is settled.
    static int last = -10, first = 0;
    const int now = ImGui::GetFrameCount();
    if (now > last + 1) first = now;
    last = now;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            now - first < 5 ? ImGuiCond_Always : ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
}

Answer dialog_buttons(const char* accept, const ButtonLook& look) {
    ImGui::Spacing();
    ButtonLook does = look, cancel{.key = "Esc"};
    does.width = std::max(px(84), button_width(accept, look));
    cancel.width = px(84);
    const float whole = does.width + cancel.width + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - whole));
    const bool given_up = button("Cancel", cancel) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    ImGui::SameLine();
    if (button(accept, does)) return Answer::Accept;
    return given_up ? Answer::Cancel : Answer::None;
}

bool tree_node(const char* id, const std::string& text, ImGuiTreeNodeFlags flags) {
    const float room = ImGui::GetContentRegionAvail().x - ImGui::GetTreeNodeToLabelSpacing() - px(2);
    const std::string shown = shortened(text, room);
    const bool open = ImGui::TreeNodeEx((shown + "###" + id).c_str(), flags | ImGuiTreeNodeFlags_SpanAvailWidth);
    if (shown != text) item_tip(text.c_str());
    return open;
}

void path_text(const std::string& path) {
    const Font mono(Face::Mono);
    const std::string shown = shortened(path, ImGui::GetContentRegionAvail().x, true);
    ImGui::TextUnformatted(shown.c_str());
    if (shown != path) item_tip(path.c_str());
}

// --- buttons ---

float button_width(const char* label, const ButtonLook& look) {
    const float pad = ImGui::GetStyle().FramePadding.x, text = ImGui::CalcTextSize(label, nullptr, true).x;
    if (text <= 0.0f && !look.arrow) return ImGui::GetFrameHeight();
    float width = pad * 2.0f + text;
    if (look.icon != Icon::Nothing) width += icon_side() + (text > 0.0f ? px(4) : 0.0f) - (text > 0.0f ? px(1) : px(4));
    if (look.arrow) width += px(11);
    return std::round(width);
}

bool button(const char* label, const ButtonLook& look) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    const bool enabled =
        !named(look.blocked) && (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) == 0;
    const float height = ImGui::GetFrameHeight();
    const float width = look.width < 0.0f   ? std::max(1.0f, ImGui::GetContentRegionAvail().x)
                        : look.width > 0.0f ? look.width
                                            : button_width(label, look);
    ImGui::BeginDisabled(named(look.blocked));
    const bool pressed = ImGui::InvisibleButton(label, ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled), held = ImGui::IsItemActive();
    ImGui::EndDisabled();
    // The rectangle of the item: a bar may have lowered the button to the middle of its line.
    const ImVec2 at = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
    ImU32 back = kButton, ink = kText;
    switch (look.weight) {
        case Weight::Normal:
            back = held ? kPressed : hovered ? kHover : kButton;
            break;
        case Weight::Primary:
            back = held ? kSelectedRow : hovered ? kAccentHover : kAccent;
            ink = IM_COL32_WHITE;
            break;
        case Weight::Quiet:
            back = held ? kPressed : hovered ? kHover : 0;
            break;
        case Weight::Danger:
            back = held ? kPressed : hovered ? IM_COL32(0x6B, 0x35, 0x36, 255) : kButton;
            ink = hovered ? IM_COL32_WHITE : kDanger;
            break;
    }
    if (look.ink != 0) ink = look.ink;
    if (look.on) back = hovered ? kAccentHover : kAccent, ink = IM_COL32_WHITE;
    if (!enabled) {
        if (look.weight == Weight::Primary) back = kButton;
        if (look.weight == Weight::Quiet) back = 0;
        if (look.weight == Weight::Normal || look.weight == Weight::Danger) back = kPressed;
        ink = kDisabled;
    }
    ImDrawList* list = ImGui::GetWindowDrawList();
    if (back != 0) list->AddRectFilled(at, to, back, rounding());
    const char* end = ImGui::FindRenderedTextEnd(label);
    const float text = ImGui::CalcTextSize(label, end).x, side = icon_side();
    const float whole = button_width(label, look);
    const bool alone = end == label;
    float x = at.x + std::floor((width - whole) * 0.5f);
    if (look.icon != Icon::Nothing) {
        x += alone && !look.arrow ? std::floor((whole - side) * 0.5f) : px(6);
        draw_icon(list, {x, at.y + std::floor((height - side) * 0.5f)}, side, look.icon, ink);
        x += side + px(4);
    } else {
        x += ImGui::GetStyle().FramePadding.x;
    }
    if (!alone) {
        // A button narrower than its label shortens it instead of running over its edge.
        const float room = to.x - px(4) - (look.arrow ? px(11) : 0.0f) - x;
        const std::string shown = text > room ? shortened(std::string(label, end), room) : std::string(label, end);
        list->AddText({x, at.y + std::floor((height - ImGui::GetFontSize()) * 0.5f)}, ink, shown.c_str());
    }
    if (look.arrow) {
        const float small = std::round(side * 0.75f);
        draw_icon(list, {to.x - small - px(3), at.y + std::floor((height - small) * 0.5f)}, small, Icon::Down,
                  look.on || !enabled ? ink : kSecondary);
    }
    if (hovered && (named(look.tip) || named(look.key) || named(look.blocked)) &&
        ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        tooltip(alone ? nullptr : label, look.key, look.tip, look.blocked);
    return pressed && enabled;
}

bool flow(const char* label, const ButtonLook& look, bool first) {
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (!first && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + button_width(label, look) <= right)
        ImGui::SameLine();
    return button(label, look);
}

float share(int count) {
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    return std::floor((ImGui::GetContentRegionAvail().x - gap * static_cast<float>(count - 1)) /
                      static_cast<float>(count));
}

bool icon_button(const char* id, Icon icon, bool on, const char* name, const char* key, const char* tip,
                 const char* blocked, float side) {
    if (side <= 0.0f) side = ImGui::GetFrameHeight();
    const bool enabled =
        !named(blocked) && (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) == 0;
    ImGui::BeginDisabled(named(blocked));
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(side, side));
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled), held = ImGui::IsItemActive();
    ImGui::EndDisabled();
    const ImVec2 at = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImU32 back = on ? (hovered ? kAccentHover : kAccent) : !enabled ? 0 : held ? kPressed : hovered ? kHover : 0;
    if (back != 0) list->AddRectFilled(at, to, back, rounding());
    const float picture = std::min(icon_side(), side);
    draw_icon(list, {at.x + std::floor((side - picture) * 0.5f), at.y + std::floor((side - picture) * 0.5f)}, picture,
              icon,
              !enabled ? kDisabled
              : on     ? IM_COL32_WHITE
                       : kText);
    if ((named(name) || named(tip)) &&
        ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        tooltip(name, key, tip, blocked);
    return pressed && enabled;
}

float segmented_width(std::span<const Segment> segments, bool names) {
    float width = 0.0f;
    for (const Segment& s : segments)
        width += names ? button_width(s.label, {.icon = s.icon}) : std::round(ImGui::GetFrameHeight() * 1.25f);
    return width;
}

int segmented(const char* id, std::span<const Segment> segments, int current, bool names) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return -1;
    int pressed = -1;
    const float height = ImGui::GetFrameHeight(), side = icon_side();
    ImGui::PushID(id);
    ImGui::BeginGroup();
    ImDrawList* list = ImGui::GetWindowDrawList();
    const int count = static_cast<int>(segments.size());
    for (int i = 0; i < count; ++i) {
        const Segment& s = segments[static_cast<std::size_t>(i)];
        const float width = names ? button_width(s.label, {.icon = s.icon}) : std::round(height * 1.25f);
        if (i > 0) ImGui::SameLine(0.0f, 0.0f);
        if (ImGui::InvisibleButton(s.label, ImVec2(width, height))) pressed = i;
        const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled), on = i == current;
        const bool enabled = (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) == 0;
        const ImVec2 at = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
        const ImDrawFlags corners = count == 1       ? ImDrawFlags_RoundCornersAll
                                    : i == 0         ? ImDrawFlags_RoundCornersLeft
                                    : i == count - 1 ? ImDrawFlags_RoundCornersRight
                                                     : ImDrawFlags_RoundCornersNone;
        list->AddRectFilled(at, to,
                            on                   ? (hovered ? kAccentHover : kAccent)
                            : hovered && enabled ? kHover
                                                 : kField,
                            rounding(), corners);
        list->AddRect(at, to, kBorder, rounding(), corners);
        const ImU32 ink = !enabled ? kDisabled : on ? IM_COL32_WHITE : kText;
        float x = at.x + (names ? px(6) : std::floor((width - side) * 0.5f));
        if (s.icon != Icon::Nothing) {
            draw_icon(list, {x, at.y + std::floor((height - side) * 0.5f)}, side, s.icon, ink);
            x += side + px(4);
        } else {
            x = at.x + ImGui::GetStyle().FramePadding.x;
        }
        if (names || s.icon == Icon::Nothing)
            list->AddText({x, at.y + std::floor((height - ImGui::GetFontSize()) * 0.5f)}, ink, s.label,
                          ImGui::FindRenderedTextEnd(s.label));
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
            tooltip(s.label, s.key, s.tip);
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return pressed;
}

// --- the rows of a property panel ---

bool section(const char* title, bool open, Icon icon, Icon action, const char* action_tip, bool* pressed) {
    return fold_row(title, open, icon, true, action, action_tip, pressed);
}

bool quiet_section(const char* title, bool open) {
    return fold_row(title, open, Icon::Nothing, false, Icon::Nothing, nullptr, nullptr);
}

bool header(const char* label, ImGuiTreeNodeFlags flags) {
    return fold_row(label, (flags & ImGuiTreeNodeFlags_DefaultOpen) != 0, Icon::Nothing, true, Icon::Nothing, nullptr,
                    nullptr);
}

json::Value folded_sections() {
    json::Value out = json::Value::empty_object();
    for (const auto& [key, open] : sections()) out.set(key, json::Value::from_bool(open));
    return out;
}

void set_folded_sections(const json::Value* from) {
    if (from == nullptr || !from->is_object()) return;
    for (const auto& [key, open] : from->members())
        if (open.is_bool()) sections()[key] = open.boolean();
}

void row(const char* label, const char* tip, float reserve) {
    const float all = ImGui::GetContentRegionAvail().x, start = ImGui::GetCursorPosX();
    const bool above = narrow();
    // In a wide panel (the bottom dock) the field stays near its name.
    const float width = above ? all : std::floor(std::min(all * kNameShare, px(170)));
    const std::string name(label, ImGui::FindRenderedTextEnd(label));
    const std::string shown = shortened(name, width - px(4));
    if (above && name.empty()) {
        ImGui::SetNextItemWidth(reserve > 0.0f ? -reserve - ImGui::GetStyle().ItemSpacing.x : -FLT_MIN);
        return;
    }
    if (!above) ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, kSecondary);
    ImGui::TextUnformatted(shown.c_str());
    ImGui::PopStyleColor();
    if (named(tip) || shown != name)
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) tooltip(name.c_str(), nullptr, tip);
    if (!above) ImGui::SameLine(start + width);
    ImGui::SetNextItemWidth(reserve > 0.0f ? -reserve - ImGui::GetStyle().ItemSpacing.x : -FLT_MIN);
}

bool number_row(const char* label, double* value, float speed, const char* format, const char* tip, bool mixed) {
    row(label, tip);
    const Font mono(Face::Mono);
    ImGui::PushID(label);
    const bool changed = ImGui::DragScalar("##value", ImGuiDataType_Double, value, speed, nullptr, nullptr,
                                           mixed ? "\xE2\x80\x94" : format);
    ImGui::PopID();
    return changed;
}

bool check_row(const char* label, bool* value, const char* tip) {
    // A box is small: a name longer than the column is not cut, the box then stands at the right end.
    const float all = ImGui::GetContentRegionAvail().x, box = ImGui::GetFrameHeight();
    const char* const end = ImGui::FindRenderedTextEnd(label);
    const float name = ImGui::CalcTextSize(label, end).x;
    if (narrow() && name + box + px(4) <= all) {
        const bool changed = checkbox(label, value);
        if (named(tip)) item_tip(tip);
        return changed;
    }
    if (narrow() || name > std::min(all * kNameShare, px(170)) - px(4)) {
        const float start = ImGui::GetCursorPosX(), room = all - box - px(4);
        const std::string whole(label, end), shown = shortened(whole, room);
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, kSecondary);
        ImGui::TextUnformatted(shown.c_str());
        ImGui::PopStyleColor();
        if ((named(tip) || shown != whole) && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            tooltip(whole.c_str(), nullptr, tip);
        ImGui::SameLine(start + std::max(std::floor(all * kNameShare), std::min(name + px(8), all - box)));
    } else {
        row(label, tip);
    }
    ImGui::PushID(label);
    const bool changed = checkbox("##value", value);
    ImGui::PopID();
    if (named(tip)) item_tip(tip);
    return changed;
}

bool combo_row(const char* label, int* value, const char* zero_separated, const char* tip) {
    row(label, tip);
    ImGui::PushID(label);
    const bool changed = ImGui::Combo("##value", value, zero_separated);
    ImGui::PopID();
    if (named(tip)) item_tip(tip);
    return changed;
}

void value_row(const char* label, const std::string& text, const char* tip) {
    row(label, tip);
    ImGui::AlignTextToFramePadding();
    const std::string shown = shortened(text, ImGui::GetContentRegionAvail().x);
    ImGui::TextUnformatted(shown.c_str());
    if (shown != text) item_tip(text.c_str());
}

void path_row(const char* label, const std::string& path, const char* tip) {
    row(label, tip);
    ImGui::AlignTextToFramePadding();
    path_text(path);
}

namespace {

// Numbers side by side, each with its letter on the field's own ground at the left end.
bool lettered_fields(const char* id, const char* const* letters, const ImU32* inks, double* values, int count,
                     float speed, const char* format, unsigned mixed, float width) {
    bool changed = false;
    ImGui::PushID(id);
    ImGui::BeginGroup();
    const Font mono(Face::Mono);
    const float gap = px(4), letter = ImGui::CalcTextSize("X").x + px(7);
    const float beside = std::floor((width - gap * static_cast<float>(count - 1)) / static_cast<float>(count));
    // In the narrowest panels the numbers stand one under another: side by side they would be cut.
    const bool stacked = beside < px(56);
    const float each = std::max(px(24), stacked ? width : beside);
    ImDrawList* list = ImGui::GetWindowDrawList();
    for (int i = 0; i < count; ++i) {
        if (i > 0 && !stacked) ImGui::SameLine(0.0f, gap);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float height = ImGui::GetFrameHeight();
        list->AddRectFilled(at, {at.x + letter + px(3), at.y + height}, kField, rounding(),
                            ImDrawFlags_RoundCornersLeft);
        list->AddRectFilled({at.x, at.y + px(3)}, {at.x + px(2), at.y + height - px(3)}, inks[i]);
        list->AddText({at.x + px(5), at.y + std::floor((height - ImGui::GetFontSize()) * 0.5f)}, inks[i], letters[i]);
        ImGui::SetCursorScreenPos({at.x + letter, at.y});
        ImGui::SetNextItemWidth(each - letter);
        ImGui::PushID(i);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(2), ImGui::GetStyle().FramePadding.y));
        changed |= ImGui::DragScalar("##v", ImGuiDataType_Double, &values[i], speed, nullptr, nullptr,
                                     (mixed & (1u << i)) != 0 ? "\xE2\x80\x94" : format);
        ImGui::PopStyleVar();
        ImGui::PopID();
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

}  // namespace

bool axis_fields(const char* id, double* values, int count, float speed, const char* format, bool plan, unsigned mixed,
                 float width) {
    const char* const letters[3] = {"X", plan ? "Z" : "Y", "Z"};
    const ImU32 inks[3] = {kAxis[0], plan ? kAxis[2] : kAxis[1], kAxis[2]};
    return lettered_fields(id, letters, inks, values, count, speed, format, mixed, width);
}

bool fields_row(const char* label, std::span<const char* const> letters, double* values, float speed,
                const char* format, const char* tip, float reserve) {
    static constexpr ImU32 kInks[3] = {kSecondary, kSecondary, kSecondary};
    row(label, tip);
    const float room =
        ImGui::GetContentRegionAvail().x - (reserve > 0.0f ? reserve + ImGui::GetStyle().ItemSpacing.x : 0.0f);
    return lettered_fields(label, letters.data(), kInks, values,
                           static_cast<int>(std::min<std::size_t>(letters.size(), 3)), speed, format, 0, room);
}

bool integer_row(const char* label, int* value, int lowest, int highest, const char* tip) {
    row(label, tip);
    const Font mono(Face::Mono);
    ImGui::PushID(label);
    const bool changed = ImGui::DragInt("##value", value, 0.05f, lowest, highest, "%d", ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopID();
    return changed;
}

bool text_row(const char* label, char* buffer, std::size_t size, const char* hint, const char* tip) {
    row(label, tip);
    ImGui::PushID(label);
    const bool changed = ImGui::InputTextWithHint("##value", hint, buffer, size);
    ImGui::PopID();
    return changed;
}

int choice_row(const char* label, std::span<const Segment> segments, int current, const char* tip, bool names) {
    row(label, tip);
    return segmented(label, segments, current, names);
}

void help_mark(const char* text) {
    const float side = ImGui::GetFrameHeight();
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - side));
    ImGui::PushID(text);
    (void)icon_button("##help", Icon::Help, false, nullptr, nullptr, text);
    ImGui::PopID();
}

bool vector_row(const char* label, double* values, int count, float speed, const char* format, bool plan,
                unsigned mixed, const char* tip, const std::function<void()>& extras, int extra_buttons) {
    const std::string name(label, ImGui::FindRenderedTextEnd(label));
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_Text, kSecondary);
    if (extras) ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(name.c_str());
    ImGui::PopStyleColor();
    if (named(tip) && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) tooltip(name.c_str(), nullptr, tip);
    if (extras) {
        ImGui::PushID(label);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, ImGui::GetStyle().ItemSpacing.y));
        ImGui::SameLine(right - ImGui::GetFrameHeight() * static_cast<float>(extra_buttons));
        extras();
        ImGui::PopStyleVar();
        ImGui::PopID();
    }
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - px(2));
    return axis_fields(label, values, count, speed, format, plan, mixed, ImGui::GetContentRegionAvail().x);
}

bool checkbox(const char* label, bool* value) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    const char* end = ImGui::FindRenderedTextEnd(label);
    const float height = ImGui::GetFrameHeight(), side = std::round(ImGui::GetFontSize());
    const float inner = ImGui::GetStyle().ItemInnerSpacing.x, text = ImGui::CalcTextSize(label, end).x;
    // As wide as ImGui's own, so rows measured by checkbox_width() (flow.h) still fit.
    const bool pressed = ImGui::InvisibleButton(label, {height + (text > 0.0f ? inner + text : 0.0f), height});
    if (pressed) {
        *value = !*value;
        ImGui::MarkItemEdited(ImGui::GetItemID());
    }
    const bool hovered = ImGui::IsItemHovered(), enabled = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) == 0;
    const ImVec2 at = ImGui::GetItemRectMin();
    const float off = std::floor((height - side) * 0.5f);
    const ImVec2 lo(at.x + (text > 0.0f ? px(1) : 0.0f), at.y + off), hi(lo.x + side, lo.y + side);
    ImDrawList* list = ImGui::GetWindowDrawList();
    const bool mixed = (ImGui::GetItemFlags() & ImGuiItemFlags_MixedValue) != 0;
    if (*value && !mixed) {
        list->AddRectFilled(lo, hi, !enabled ? kButton : hovered ? kAccentHover : kAccent, rounding());
        const float u = side / 15.0f;
        const ImVec2 tick[3] = {{lo.x + 3.6f * u, lo.y + 7.8f * u},
                                {lo.x + 6.4f * u, lo.y + 10.6f * u},
                                {lo.x + 11.4f * u, lo.y + 4.8f * u}};
        list->AddPolyline(tick, 3, enabled ? IM_COL32_WHITE : kDisabled, 0, std::max(1.6f, 1.6f * u));
    } else {
        list->AddRectFilled(lo, hi, hovered ? kFieldHover : kField, rounding());
        list->AddRect(lo, hi, hovered && enabled ? kSecondary : IM_COL32(0x4E, 0x53, 0x5B, 255), rounding());
        if (mixed)
            list->AddRectFilled({lo.x + side * 0.28f, lo.y + side * 0.44f}, {hi.x - side * 0.28f, hi.y - side * 0.44f},
                                kSecondary);
    }
    if (text > 0.0f)
        list->AddText({lo.x + side + inner + px(1), at.y + std::floor((height - ImGui::GetFontSize()) * 0.5f)},
                      ImGui::GetColorU32(enabled ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : vec(kDisabled)), label,
                      end);
    return pressed;
}

// --- lists ---

bool search(const char* id, const char* hint, char* buffer, std::size_t size) {
    const float height = ImGui::GetFrameHeight(), side = std::round(icon_side() * 0.9f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float wide = std::max(px(40), ImGui::GetContentRegionAvail().x);
    ImGui::PushID(id);
    ImGui::BeginGroup();
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(at, {at.x + wide, at.y + height}, kField, rounding());
    list->AddRect(at, {at.x + wide, at.y + height}, kBorder, rounding());
    draw_icon(list, {at.x + px(5), at.y + std::floor((height - side) * 0.5f)}, side, Icon::Search, kSecondary);
    ImGui::SetCursorScreenPos({at.x + side + px(5), at.y});
    ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, 0);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, 0);
    ImGui::SetNextItemWidth(wide - side - px(5) - (buffer[0] != '\0' ? height : 0.0f));
    bool changed = ImGui::InputTextWithHint("##text", hint, buffer, size);
    ImGui::PopStyleColor(3);
    if (buffer[0] != '\0') {
        ImGui::SameLine(0.0f, 0.0f);
        if (icon_button("##clear", Icon::Close, false, "Clear")) {
            buffer[0] = '\0';
            changed = true;
        }
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

bool empty_state(const char* sentence, const char* action, Icon icon) {
    ImGui::Dummy(ImVec2(0.0f, px(4)));
    note("%s", sentence);
    if (action == nullptr) return false;
    ImGui::Dummy(ImVec2(0.0f, px(2)));
    return button(action, {.weight = Weight::Primary, .icon = icon});
}

// --- bars ---

float bar_divider_width() { return px(13); }

void bar_divider() {
    ImGui::SameLine(0.0f, 0.0f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetFrameHeight(), x = at.x + std::floor(bar_divider_width() * 0.5f);
    ImGui::GetWindowDrawList()->AddRectFilled({x, at.y + px(3)}, {x + 1.0f, at.y + height - px(3)}, kBorder);
    ImGui::Dummy(ImVec2(bar_divider_width(), height));
    ImGui::SameLine(0.0f, 0.0f);
}

}  // namespace sh::tools::style
