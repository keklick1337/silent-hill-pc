// SPDX-License-Identifier: GPL-3.0-or-later
// The world fade: which sound keeps its level (world_fade.h) and the mixer's gain moving to its level evenly.

#include "engine/audio/engine.h"
#include "engine/audio/world_fade.h"

#include <cmath>
#include <vector>

#include "framework/sh_test.h"

SH_TEST(audio_world_fade_keeps_steps_and_named_sounds) {
    using sh::audio::WorldFade;
    using sh::audio::world_fade_keeps;
    WorldFade fade;
    // No fade: everything plays as it does.
    SH_CHECK(world_fade_keeps(fade, 1300, false, true) && world_fade_keeps(fade, 1300, true, true));
    fade.active = true;
    fade.keep = {1400, 1500};
    SH_CHECK(!world_fade_keeps(fade, 1300, false, true));
    SH_CHECK(world_fade_keeps(fade, 1300, true, true));   // a step
    SH_CHECK(world_fade_keeps(fade, 1500, false, true));  // named
    SH_CHECK(world_fade_keeps(fade, 1300, false, false)); // keyed in a menu
    fade.keep_steps = false;
    SH_CHECK(!world_fade_keeps(fade, 1300, true, true) && world_fade_keeps(fade, 1400, true, true));
}

SH_TEST(audio_world_fade_gain_moves_evenly) {
    sh::audio::AudioEngine engine;
    std::vector<std::int16_t> out(2 * 44100);
    SH_CHECK(engine.world_gain() == 1.0f);
    engine.render(out.data(), 4410);
    SH_CHECK(engine.world_gain() == 1.0f);
    engine.set_world_gain(0.0f, 2.0f);
    engine.render(out.data(), 44100);
    SH_CHECK(std::fabs(engine.world_gain() - 0.5f) < 0.01f);
    engine.render(out.data(), 22050);
    SH_CHECK(std::fabs(engine.world_gain() - 0.25f) < 0.01f);
    engine.render(out.data(), 44100);
    SH_CHECK(engine.world_gain() == 0.0f);
    // Back up over a second, then at once.
    engine.set_world_gain(1.0f, 1.0f);
    engine.render(out.data(), 22050);
    SH_CHECK(std::fabs(engine.world_gain() - 0.5f) < 0.01f);
    engine.set_world_gain(1.0f, 0.0f);
    SH_CHECK(engine.world_gain() == 1.0f);
    engine.set_world_gain(0.3f, 0.0f);
    SH_CHECK(std::fabs(engine.world_gain() - 0.3f) < 1e-6f);
}
