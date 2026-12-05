// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/input/dev_actions.h"

#include <array>

namespace sh::input {

namespace {

// Defaults keep clear of the player's keys where the tool runs beside play (the inspector, the tools); the free
// camera takes the pad from the game while it flies, so it may use the movement keys.
constexpr std::array<DevActionInfo, kDevActionCount> kDevActions = {{
    {"freecam_toggle", "ui.devkeys.freecam_toggle", DevGroup::FreeCamera, "NONE"},
    {"freecam_fog", "ui.devkeys.freecam_fog", DevGroup::FreeCamera, "NONE"},
    {"freecam_forward", "ui.devkeys.freecam_forward", DevGroup::FreeCamera, "W"},
    {"freecam_back", "ui.devkeys.freecam_back", DevGroup::FreeCamera, "S"},
    {"freecam_left", "ui.devkeys.freecam_left", DevGroup::FreeCamera, "A"},
    {"freecam_right", "ui.devkeys.freecam_right", DevGroup::FreeCamera, "D"},
    {"freecam_up", "ui.devkeys.freecam_up", DevGroup::FreeCamera, "Space"},
    {"freecam_down", "ui.devkeys.freecam_down", DevGroup::FreeCamera, "Left Ctrl"},
    {"freecam_boost", "ui.devkeys.freecam_boost", DevGroup::FreeCamera, "Left Shift"},
    {"freecam_precise", "ui.devkeys.freecam_precise", DevGroup::FreeCamera, "Z"},
    {"freecam_faster", "ui.devkeys.freecam_faster", DevGroup::FreeCamera, "PageUp"},
    {"freecam_slower", "ui.devkeys.freecam_slower", DevGroup::FreeCamera, "PageDown"},
    {"freecam_panel", "ui.devkeys.freecam_panel", DevGroup::FreeCamera, "F1"},
    {"anim_step_back", "ui.devkeys.anim_step_back", DevGroup::AnimInspector, "["},
    {"anim_step_forward", "ui.devkeys.anim_step_forward", DevGroup::AnimInspector, "]"},
    {"anim_next_clip", "ui.devkeys.anim_next_clip", DevGroup::AnimInspector, "\\"},
    {"anim_next_figure", "ui.devkeys.anim_next_figure", DevGroup::AnimInspector, "="},
    {"anim_loop", "ui.devkeys.anim_loop", DevGroup::AnimInspector, "-"},
    {"log_position", "ui.devkeys.log_position", DevGroup::Tools, "Insert"},
    {"fall_rescue", "ui.devkeys.fall_rescue", DevGroup::Tools, "End"},
    {"log_camera_offset", "ui.devkeys.log_camera_offset", DevGroup::Tools, "NONE"},
}};

}  // namespace

const DevActionInfo& dev_action_info(DevAction action) { return kDevActions[static_cast<std::size_t>(action)]; }

std::optional<DevAction> find_dev_action(std::string_view name) {
    for (int i = 0; i < kDevActionCount; ++i) {
        if (kDevActions[static_cast<std::size_t>(i)].name == name) return static_cast<DevAction>(i);
    }
    return std::nullopt;
}

}  // namespace sh::input
