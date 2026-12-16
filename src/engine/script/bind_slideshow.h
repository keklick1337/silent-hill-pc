// SPDX-License-Identifier: GPL-3.0-or-later
//
// sh.slideshow.*: a sequence of full-screen pictures (engine/screens/slideshow.h) drawn over the picture.
//
//   sh.slideshow.start{slides = {{image, duration, transition, transition_time}, ...}, fade_out, smooth}
//       -> true | false, error
//   sh.slideshow.stop()
//   sh.slideshow.running()  -> bool
//   sh.slideshow.progress() -> 0..1
//   sh.slideshow.time()     -> seconds
//   sh.slideshow.slide()    -> the picture shown (1-based), nil when none runs
#pragma once

struct lua_State;

namespace sh::script {

class Host;

// Sets field "slideshow" of the table on top of the stack (the `sh` table) to the sh.slideshow library.
void install_slideshow_family(lua_State* L, Host* host);

}  // namespace sh::script
