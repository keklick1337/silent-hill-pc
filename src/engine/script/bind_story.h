// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// sh.story.*: the stories of mods (mod.json "stories", engine/mods/stories.h) and the story of the game played.
//
//   sh.story.active()          -> the story of the game played ("cybil_story:main"), nil for the game's own
//   sh.story.is(id)            -> true when the game played is that story (nil or "": the game's own; a short
//                                 name from a mod's script is that mod's story)
//   sh.story.list()            -> { {id, mod, title, start, start_map, start_point, opening_movie}, ... } of the
//                                 active mods, in load order
//   sh.story.new_game{story, difficulty, map, point, opening_movie}
//                              -> true | false, error: inside a story's start (its hook event) begins the story's new
//                                 game at once instead of the game's difficulty list
//   sh.story.set(id | nil)     -> true | false, error: makes the game played a story of the calling mod (a save made
//                                 before the mod declared it), nil gives the mod's story back to the game's own
//   sh.story.finish{clear_save, ending, keep_music, items_total}
//                              -> declares the end of the game played: the item screen, when it opens next, shows the
//                                 results sheet with `ending` (a text) beside "Ending"; clear_save = false leaves out
//                                 the offer to save for the next game and goes to the title after the sheet;
//                                 keep_music = true lets the streamed recording that plays go on under the sheet;
//                                 items_total is the divisor of the sheet's Items row (default: the game's own)
#pragma once

struct lua_State;

namespace sh::script {

class Host;

// Sets field "story" of the table on top of the stack (the `sh` table) to the sh.story library.
void install_story_family(lua_State* L, Host* host);

}  // namespace sh::script
