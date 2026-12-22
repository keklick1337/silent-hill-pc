// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// Rows of the tools' panels that flow with the panel's width: an item goes on the same line only while it fits,
// notes wrap, and a long checkbox label wraps beside its box, so nothing is cut by the panel's edge.

#pragma once

#include <algorithm>
#include <cstdarg>
#include <cstddef>
#include <cstdio>

#include <imgui.h>
#include <imgui_internal.h>

#include "features/tools/editor_style.h"

namespace sh::tools {

// The right edge of the panel's content, in screen space.
inline float content_right() { return ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x; }

// SameLine while an item `width` wide still fits after the last one; else the next item starts a line.
inline void same_line_if_fits(float width) {
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= content_right()) ImGui::SameLine();
}

inline float label_width(const char* label) { return ImGui::CalcTextSize(label, nullptr, true).x; }
inline float button_width(const char* label) { return label_width(label) + ImGui::GetStyle().FramePadding.x * 2.0f; }
inline float checkbox_width(const char* label) {
    const float text = label_width(label);
    return ImGui::GetFrameHeight() + (text > 0.0f ? ImGui::GetStyle().ItemInnerSpacing.x + text : 0.0f);
}

// The next button, small button, checkbox or text on this line if it fits.
inline void flow_button(const char* label) { same_line_if_fits(button_width(label)); }
inline void flow_checkbox(const char* label) { same_line_if_fits(checkbox_width(label)); }

// A width for the next field that leaves its label room: at most `wanted`, never past the panel's edge.
inline float fit_width(float wanted, const char* label = "") {
    const float room = ImGui::GetContentRegionAvail().x - label_width(label) -
                       (label[0] != '\0' ? ImGui::GetStyle().ItemInnerSpacing.x : 0.0f);
    return std::max(40.0f, std::min(wanted, room));
}

// A note in the disabled colour that wraps at the panel's edge.
inline void text_disabled_wrapped(const char* fmt, ...) IM_FMTARGS(1);
inline void text_disabled_wrapped(const char* fmt, ...) {
    va_list args;
    // After SameLine() with little room left it goes to the next line instead of wrapping letter by letter.
    if (ImGui::GetCurrentWindow()->DC.IsSameLine) {
        char text[256];
        va_start(args, fmt);
        vsnprintf(text, sizeof(text), fmt, args);
        va_end(args);
        const float room = ImGui::GetContentRegionAvail().x;
        if (room < ImGui::GetFontSize() * 9.0f && ImGui::CalcTextSize(text).x > room) ImGui::NewLine();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    va_start(args, fmt);
    ImGui::TextWrappedV(fmt, args);
    va_end(args);
    ImGui::PopStyleColor();
}

// A text field whose hint says what goes in it: a hint wider than the field is shown above it, wrapped, instead of
// being cut by the field's edge.
inline bool input_with_hint(const char* label, const char* hint, char* buf, size_t size, ImGuiInputTextFlags flags = 0,
                            ImGuiInputTextCallback callback = nullptr, void* user = nullptr) {
    const float field = ImGui::CalcItemWidth();
    if (ImGui::CalcTextSize(hint).x + ImGui::GetStyle().FramePadding.x * 2.0f <= field)
        return ImGui::InputTextWithHint(label, hint, buf, size, flags, callback, user);
    if (buf[0] == '\0') text_disabled_wrapped("%s", hint);
    ImGui::SetNextItemWidth(field);
    return ImGui::InputTextWithHint(label, "", buf, size, flags, callback, user);
}

// A checkbox whose label wraps beside the box; a click on the label toggles it too. The pair is one item for the
// tooltip that follows.
inline bool checkbox_wrapped(const char* label, bool* value) {
    if (checkbox_width(label) <= ImGui::GetContentRegionAvail().x) return style::checkbox(label, value);
    ImGui::BeginGroup();
    ImGui::PushID(label);
    bool changed = style::checkbox("##box", value);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    const char* end = label;
    while (*end != '\0' && !(end[0] == '#' && end[1] == '#')) ++end;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(label, end);
    ImGui::PopTextWrapPos();
    if (ImGui::IsItemClicked()) {
        *value = !*value;
        changed = true;
    }
    ImGui::PopID();
    ImGui::EndGroup();
    return changed;
}

}  // namespace sh::tools
