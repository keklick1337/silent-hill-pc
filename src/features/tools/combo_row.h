#pragma once

// A row of an opened drop-down list of the editor: the list opens at its chosen row, with the keys on it, so the
// arrows go on from the choice and not from the top.

#include <imgui.h>

namespace sh::tools {

inline bool combo_row(const char* label, bool chosen) {
    const bool pressed = ImGui::Selectable(label, chosen);
    if (chosen) {
        if (ImGui::IsWindowAppearing()) ImGui::SetScrollHereY(0.5f);
        ImGui::SetItemDefaultFocus();
    }
    return pressed;
}

}  // namespace sh::tools
