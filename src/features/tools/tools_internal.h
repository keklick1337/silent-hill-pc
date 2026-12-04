// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// Shared between the files of the tools module (src/features/tools): the viewer settings, the editor's enter and
// leave, and the few engine settings the viewer borrows while the editor is open (tools_engine.cpp).

#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "formats/common/status.h"

#include "engine/maps/map_runtime.h"

namespace sh::tools {

// The viewer panel's choices. Applied only while the editor is open; written to
// config.cfg (editor_* keys) only by the panel's "Save viewer settings".
struct ViewerSettings {
    bool fog_off = true;
    bool full_bright = false;
    float light_scale = 1.0f;
    bool flashlight_off = false;
    float brightness = 1.0f;  // multiplies the game's brightness grade
    float contrast = 1.0f;
    bool wireframe = false;
    bool collision_view = false;
};
ViewerSettings& viewer();
void load_viewer_settings();
void save_viewer_settings();

// The editor itself (tools_host.cpp).
bool tool_mode_active();
void enter_editor();
void leave_editor();
// Leaves the editor, warps to the map and opens the editor again when the map is in play. With a story chosen
// (view_story) the warp's new game is of that story.
void warp_to_map(const std::string& map);

// The story the editor shows the maps in and starts its warps in: a mod's ("mymod:main"), "" for the game's own.
// It is the running game's when the editor opens and stays the user's choice across the editor's warps.
const std::string& view_story();
// False when no active mod declares a story: there is nothing to choose, and the editor works as without stories.
bool story_filter_shown();
// "mymod:main" or "main": the choice by id; false when no active mod declares that story.
bool set_view_story(const std::string& id);
// A story's name for people: its title's text, the game's MAIN STORY for "".
std::string story_label(const std::string& id);
// How a thing of the map's data reads in the story shown (engine/maps/map_runtime.h).
sh::maps::MapRuntime::StoryView story_view(const sh::convert::mapdata::StoryCondition& when);
// " (off)" or " (story <name>)" after the label of a thing that is not there in the story shown, "" for one that is.
std::string story_view_suffix(const sh::convert::mapdata::StoryCondition& when);

// The places of the loaded map to step through (map_overlays.cpp): one map point per room where the map has
// rooms, else every map point. `room` is 0 without rooms.
struct RoomStop {
    int point = 0;
    int room = 0;
    double x = 0, z = 0;  // metres
};
std::vector<RoomStop> room_stops();
// The stop the player stands in or nearest to (-1 without stops).
int current_room_stop(const std::vector<RoomStop>& stops);
// The player onto the stop, the camera behind them.
void go_to_room_stop(const RoomStop& stop);
// Once a frame while a room stop settles: the player is held on it until its floor has loaded.
void room_stop_tick();
// The player has no floor under him (a map point only a scene uses): he goes to the first room stop that has one.
void stand_on_floor();
// The player to (x, z) metres: held there until the floor of the place has loaded, then the editor's camera goes
// behind him. The play camera follows at once (gs::place_player).
void teleport_player(double x, double z);
// What the map overlays know of the loaded map's data, for the placement editor (map_overlays.cpp).
struct EventInfo {
    std::string label;     // as the overlay labels it: the handler's name, the door's target, the kind
    int point = 0;         // the map point it triggers at
    int trigger_type = 0;  // 1 box, 2 facing point, 3 segment, 4 oriented box
    bool door = false;
    bool open = true;      // its flags let it run now
};
int map_event_count();
EventInfo map_event_info(int index);
std::string map_spawn_label(int row);
// "gamedata/<relative>  + mods: a b": the file of a kind of data and the active mods that have a copy of it.
std::string data_source(const std::string& relative);
// The next presented frame to a PNG, with or without the tool UI.
void request_shot(const std::string& path, bool with_ui);
bool set_overlay_enabled(const std::string& id, bool on);
bool overlay_enabled(const std::string& id);

// Opens <root>/<rel> of the mod `mod` in the Lua editor panel (lua_editor.cpp); the mod need not be running.
Result<void> open_in_lua_editor(const std::filesystem::path& root, const std::string& rel, const std::string& mod);

// The built-in panels (viewer, navigation, coordinates), registered through tools.h like any other.
void register_builtin_panels();

// --- tools_engine.cpp: the engine's settings and commands the editor borrows ---
bool tools_enabled();  // config.cfg modding_tools (default 0; Options > Interface)
const char* config_value(const char* key);
bool world_fog_enabled();
void set_world_fog_enabled(bool on);
int fog_debug_disabled();
void set_fog_debug_disabled(int value);
void draw_distance(int* pct, int* whole_map);
void set_draw_distance(int pct, int whole_map);
bool collision_view_enabled();
void set_collision_view(bool on);
void run_command_now(const std::string& line);

}  // namespace sh::tools
