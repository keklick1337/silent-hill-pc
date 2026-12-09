// SPDX-License-Identifier: GPL-3.0-or-later
//
// The drawn map in the running game (config `drawn_map`; the module is engine/screens/drawn_map.h, the game's side
// src/ui/screens/drawn_map_host.cpp). With the option off none of these touches the game.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "engine/screens/paper_map.h"

namespace sh::screens {

// Once an update: what Harry sees, the doors he goes through or tries, on the sheet of the map he is on.
void drawn_map_frame();
// The option is on and the map has a drawn map (gamedata/maps/<map>/drawn_map.json "enabled").
bool drawn_map_available();
// The drawn map as the paper map screen's sheet (engine/screens/paper_map.h): opened before the screen is entered
// in place of a page, closed by the screen as it leaves. While shown the screen asks where Harry stands on it and
// places it every frame.
void drawn_map_open();
void drawn_map_close();
bool drawn_map_shown();
// The floors of the sheet: whether there is one `step` floors from the one shown, and showing it.
bool drawn_map_has_floor(int step);
void drawn_map_turn(int step);
std::optional<PaperMapPoint> drawn_map_sheet_player();
// Where another player of a shared game stands on the sheet shown (world position, Q12 metres and turns), placed
// as Harry is; nullopt when his room is not on it.
std::optional<PaperMapPoint> drawn_map_sheet_point(std::int32_t x, std::int32_t z, std::int16_t heading);
// The other players' arrows of this frame, drawn under the player's own.
void drawn_map_place_partners(std::vector<PaperMapArrow> arrows);
// The sheet and the arrow of this frame; `screen` is the draw coordinates the picture spans (left, right, top, bottom).
void drawn_map_place(const PaperMapSheetPlace& place, const std::optional<PaperMapArrow>& arrow,
                     const std::array<float, 4>& screen);
// Every presented frame: the paper and the drawing on the overlay where the map screen placed them.
void draw_drawn_map();
// The sheet of the map Harry is on as that map's drawn_map.json (engine/screens/drawn_map.h, drawn_map_export), and
// the map's name in `map`; nullopt when the map has no drawn map.
std::optional<std::string> drawn_map_export_text(std::string* map);
// Every wall of the room Harry is in, seen at once (the console's drawn_map_reveal, to check a layout); false when
// the map has no drawn map.
bool drawn_map_reveal_room();
// The sheet painted on plain paper, one picture per floor: `<stem>_<floor name>.png`; the files written.
std::vector<std::string> drawn_map_export_pictures(const std::string& stem);

}  // namespace sh::screens
