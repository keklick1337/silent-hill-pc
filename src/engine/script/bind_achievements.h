// SPDX-License-Identifier: GPL-3.0-or-later
//
// sh.achievement.*: the player's achievements (engine/achievements/achievements.h), in the game host and in the menu
// state. A short name from a mod's script is that mod's achievement first, then the base game's.
//
//   sh.achievement.define{name, title, text, points, badge, target, hidden, order} -> true | false, error
//                                    a new achievement of the calling mod (or a change of one), as a data file would
//   sh.achievement.unlock(name)      -> true when it was earned now (false: earned before)
//   sh.achievement.is_unlocked(name) -> bool (false for a name nobody defined)
//   sh.achievement.progress(name)    -> value, target
//   sh.achievement.set_progress(name, value) -> true when that earned it
//   sh.achievement.add_progress(name[, delta = 1]) -> value, earned now
//   sh.achievement.get(name)         -> {name, owner, title, text, points, badge, target, progress, hidden,
//                                        unlocked, time, order} | nil
//   sh.achievement.list([owner])     -> the same tables in the page's order (the base game first)
//   sh.achievement.totals()          -> {unlocked, total, points, points_total}
//   sh.achievement.lock(name)        -> bool: takes it back (for testing a mod)
//   sh.achievement.enabled()         -> bool: false while the player turned achievements off
//   sh.achievement.reset()           takes back everything earned and every counter (menu pages only)
//
// Every new unlock sends the hook event achievement.unlock {name, owner, points}.
#pragma once

struct lua_State;

namespace sh::script {

class Host;

// Sets field "achievement" of the table on top of the stack (the `sh` table) to the sh.achievement library.
void install_achievement_family(lua_State* L, Host* host);

}  // namespace sh::script
