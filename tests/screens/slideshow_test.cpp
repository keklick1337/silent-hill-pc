// SPDX-License-Identifier: GPL-3.0-or-later
// Unit tests for the slideshow: what the screen shows at a time of the sequence, and its start and clock.

#include "engine/screens/slideshow.h"

#include <cmath>

#include "framework/sh_test.h"

namespace {
namespace sc = sh::screens;

bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) < eps; }

sc::Slide slide(float duration, sc::SlideTransition kind = sc::SlideTransition::Cut, float time = 0.0f) {
    sc::Slide s;
    s.image = "p.png";
    s.duration = duration;
    s.transition = kind;
    s.transition_time = time;
    return s;
}
}  // namespace

SH_TEST(screens_slideshow_transitions) {
    sc::SlideshowData d;
    d.slides = {slide(4.0f, sc::SlideTransition::FadeBlack, 2.0f), slide(4.0f, sc::SlideTransition::Crossfade, 2.0f),
                slide(4.0f, sc::SlideTransition::FlashWhite, 2.0f), slide(4.0f, sc::SlideTransition::FadeBlack, 2.0f),
                slide(2.0f)};
    d.fade_out = 1.0f;
    SH_CHECK(near(sc::slideshow_duration(d), 18.0f));
    // The first comes in from black over its transition time.
    sc::SlideshowFrame f = sc::slideshow_at(d, 0.0f);
    SH_CHECK(f.below == 0 && near(f.black, 1.0f));
    f = sc::slideshow_at(d, 2.5f);
    SH_CHECK(f.below == 0 && f.above == -1 && near(f.black, 0.0f) && near(f.white, 0.0f));
    // A crossfade centred on the change at 4 s: half way at the change.
    f = sc::slideshow_at(d, 4.0f);
    SH_CHECK(f.below == 0 && f.above == 1 && near(f.above_alpha, 0.5f) && f.current == 1);
    f = sc::slideshow_at(d, 3.5f);
    SH_CHECK(f.above == 1 && f.above_alpha > 0.0f && f.above_alpha < 0.5f && f.current == 0);
    f = sc::slideshow_at(d, 6.0f);
    SH_CHECK(f.below == 1 && f.above == -1);
    // The flash at 8 s: white grows on the old picture, all white at the change, the new one comes out of it.
    f = sc::slideshow_at(d, 7.5f);
    SH_CHECK(f.below == 1 && f.white > 0.0f && f.white < 1.0f);
    f = sc::slideshow_at(d, 8.0f);
    SH_CHECK(f.below == 2 && near(f.white, 1.0f));
    f = sc::slideshow_at(d, 8.5f);
    SH_CHECK(f.below == 2 && f.white > 0.0f && f.white < 1.0f);
    // The dip to black at 12 s.
    f = sc::slideshow_at(d, 11.99f);
    SH_CHECK(f.below == 2 && f.black > 0.99f);
    f = sc::slideshow_at(d, 12.0f);
    SH_CHECK(f.below == 3 && near(f.black, 1.0f));
    // A cut, then the fade out over the last second.
    f = sc::slideshow_at(d, 16.0f);
    SH_CHECK(f.below == 4 && near(f.black, 0.0f) && near(f.white, 0.0f));
    f = sc::slideshow_at(d, 17.5f);
    SH_CHECK(f.below == 4 && near(f.black, 0.5f));
    f = sc::slideshow_at(d, 30.0f);
    SH_CHECK(f.below == 4 && near(f.black, 1.0f));
}

SH_TEST(screens_slideshow_short_change_is_clamped) {
    sc::SlideshowData d;
    d.slides = {slide(1.0f), slide(1.0f, sc::SlideTransition::Crossfade, 10.0f)};
    // Half of the shorter picture's time on each side of the change: 0.5 s to 1.5 s.
    SH_CHECK(sc::slideshow_at(d, 0.4f).above == -1);
    SH_CHECK(sc::slideshow_at(d, 0.6f).above == 1);
    SH_CHECK(near(sc::slideshow_at(d, 1.0f).above_alpha, 0.5f));
}

SH_TEST(screens_slideshow_start_and_clock) {
    sc::Slideshow show;
    std::string error;
    sc::SlideshowData d;
    d.slides = {slide(2.0f), slide(3.0f)};
    SH_CHECK(!show.start(d, error) && !error.empty());  // no resolver
    show.set_resolver([](const std::string& image) -> std::optional<std::filesystem::path> {
        if (image == "missing.png") return std::nullopt;
        return std::filesystem::path("/pictures") / image;
    });
    sc::SlideshowData bad = d;
    bad.slides[1].image = "missing.png";
    SH_CHECK(!show.start(bad, error) && error.find("picture 2") != std::string::npos);
    bad = d;
    bad.slides[0].duration = 0.0f;
    SH_CHECK(!show.start(bad, error));
    bad = d;
    bad.fade_out = 6.0f;
    SH_CHECK(!show.start(bad, error));
    SH_CHECK(!show.start(sc::SlideshowData{}, error));
    SH_CHECK(!show.running() && near(show.progress(), 1.0f));

    SH_CHECK(show.start(d, error));
    SH_CHECK(show.running() && near(show.duration(), 5.0f));
    SH_CHECK(show.data().slides[1].path == std::filesystem::path("/pictures") / "p.png");
    const std::uint32_t generation = show.generation();
    show.advance(2.5f);
    SH_CHECK(show.running() && near(show.progress(), 0.5f));
    SH_CHECK(sc::slideshow_at(show.data(), show.time()).current == 1);
    show.advance(3.0f);
    SH_CHECK(!show.running());
    SH_CHECK(show.start(d, error) && show.generation() != generation && near(show.time(), 0.0f));
    show.stop();
    SH_CHECK(!show.running());
}
