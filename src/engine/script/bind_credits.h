// SPDX-License-Identifier: GPL-3.0-or-later
//
// sh.credits.*: the veil credits (engine/screens/credits_veil.h), a roll of a data file drawn over the picture.
//
//   sh.credits.start(file[, {duration = seconds}]) -> true | false, error
//   sh.credits.stop()
//   sh.credits.running()  -> bool
//   sh.credits.progress() -> 0..1
#pragma once

struct lua_State;

namespace sh::script {

class Host;

// Sets field "credits" of the table on top of the stack (the `sh` table) to the sh.credits library.
void install_credits_family(lua_State* L, Host* host);

}  // namespace sh::script
