// SPDX-License-Identifier: GPL-3.0-or-later
//
// The developer actions: the keys of the free camera, the animation inspector and the small tools that work with
// allow_debug_controls. They are kept apart from the player's actions (input_actions.h), which become the game's pad
// bits and fill the controls screen; these never reach the game. Each has a name, a label in gamedata/text and a
// default key, and config.cfg can move it to another key with `devkey_<name> = <key>` (the console: devbind).
#pragma once

#include <optional>
#include <string_view>

namespace sh::input {

enum class DevAction : int {
    FreeCameraToggle,
    FreeCameraFog,
    FreeCameraForward,
    FreeCameraBack,
    FreeCameraLeft,
    FreeCameraRight,
    FreeCameraUp,
    FreeCameraDown,
    FreeCameraBoost,
    FreeCameraPrecise,
    FreeCameraFaster,
    FreeCameraSlower,
    FreeCameraPanel,
    AnimStepBack,
    AnimStepForward,
    AnimNextClip,
    AnimNextFigure,
    AnimLoop,
    LogPosition,
    FallRescue,
    LogCameraOffset,
    Count
};

inline constexpr int kDevActionCount = static_cast<int>(DevAction::Count);

enum class DevGroup : int { FreeCamera, AnimInspector, Tools };

struct DevActionInfo {
    std::string_view name;   // config key suffix: devkey_<name>
    std::string_view label;  // text key of gamedata/text (ui.devkeys.<name>)
    DevGroup group;
    std::string_view default_key;  // an SDL scancode name, or NONE
};

const DevActionInfo& dev_action_info(DevAction action);
std::optional<DevAction> find_dev_action(std::string_view name);

inline constexpr std::string_view kDevKeyPrefix = "devkey_";

}  // namespace sh::input
