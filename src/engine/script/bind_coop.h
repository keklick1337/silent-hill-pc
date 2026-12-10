// SPDX-License-Identifier: GPL-3.0-or-later
//
// sh.coop.*: the multiplayer session (engine/coop/coop_api.h) for the Multiplayer menu (gamedata/menus/multiplayer.lua)
// and for game scripts; docs/coop/api.md lists every call. Without a session it reads "off" and every action
// answers nil and a reason.
//
//   sh.coop.status()            -> {state = "off"|"hosting"|"connecting"|"lobby"|"playing"|"failed", host, code,
//                                   address, path, error, ping_ms, difficulty, story, max_players, public, cheats,
//                                   relay, master, sent, received, players = {{index, name, character, ready,
//                                   ["local"], alive, ping_ms, map}, ...}}
//   sh.coop.active()            -> true while a session is open or being opened
//   sh.coop.host(public)        -> true | nil, error
//   sh.coop.join(target)        -> true | nil, error   ("address[:port] CODE", "CODE", "lan:<n> CODE", "public:<n>")
//   sh.coop.leave()
//   sh.coop.ready(on), sh.coop.character(id), sh.coop.difficulty(-1|0|1), sh.coop.story(id), sh.coop.cheats(on),
//   sh.coop.start()             -> true | nil, error
//   sh.coop.search()            starts looking for games; sh.coop.games() -> {{where, name, target, players,
//                                   max_players, version}, ...}
//   sh.coop.characters()        -> {{id, label, taken}, ...}
//   sh.coop.relay(region)       "" none, "auto", or an id of sh.coop.regions() -> {{id, name, online}, ...}
//   sh.coop.stories()           -> {{id, title}, ...} the mods' stories the host may pick ("" the game's own)
//   sh.coop.give(item, count)   -> true | nil, error;  sh.coop.can_give(item) -> bool
//   sh.coop.clipboard()         -> the clipboard text;  sh.coop.copy(text)
//   sh.coop.rename_room(name), sh.coop.kick(index[, ban]), sh.coop.unban(name) -> true | nil, error (the host)
//   sh.coop.clear_error()       forgets why the last session ended
//   sh.coop.give_offer()        -> {item, label, max, players = {{index, name, character}, ...}} (the Give window)
//   sh.coop.give_to(index, count) -> true | nil, error
#pragma once

struct lua_State;

namespace sh::script {

// Sets field "coop" of the table on top of the stack (the `sh` table).
void open_coop_api(lua_State* L);

}  // namespace sh::script
