// SPDX-License-Identifier: GPL-3.0-or-later
//
// The world fade: a script turns down everything the world plays (the effects of the sound banks and of files, the
// sequenced music) for a scene with music of its own, and names what keeps its level. Streamed audio (voice lines,
// streamed music) is not part of it. Here: which sound keeps its level; the gain itself is the mixer's
// (AudioEngine::set_world_gain).
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace sh::audio {

struct WorldFade {
    bool active = false;      // a level below 1 is set or being reached
    bool keep_steps = true;   // step sounds of the sound banks keep their level
    std::vector<std::uint16_t> keep;  // sound numbers that keep their level
};

// Whether a sound of the banks keyed now keeps its level: outside the fade everything does; in it a step when steps
// are kept, a sound of the keep list, and whatever is keyed while the game is not in the world (a menu's sounds).
inline bool world_fade_keeps(const WorldFade& fade, std::uint16_t sound, bool step, bool in_world) {
    if (!fade.active || !in_world) {
        return true;
    }
    if (step && fade.keep_steps) {
        return true;
    }
    return std::find(fade.keep.begin(), fade.keep.end(), sound) != fade.keep.end();
}

}  // namespace sh::audio
