// SPDX-License-Identifier: GPL-3.0-or-later
//
// A slideshow: a sequence of full-screen pictures that a script starts (sh.slideshow.start), each on the screen for
// its own time and changing to the next by a cut, a crossfade, a flash to white or a dip to black. Pure: the
// sequence, its clock and what the screen shows at a time of it; the screen bridge (src/ui/screens/slideshow_host.cpp)
// reads the pictures and draws them on the engine's overlay, the same for every renderer.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sh::screens {

// How a picture replaces the one before it. Its time is centred on the change: half of it still shows the picture
// before. The first picture comes in from black over its whole time instead.
enum class SlideTransition : std::uint8_t {
    Cut,         // at once
    Crossfade,   // the new picture fades in over the old one
    FlashWhite,  // the old picture burns out to white, the new one comes out of the white
    FadeBlack,   // the old picture goes to black, the new one comes out of the black
};
std::optional<SlideTransition> parse_slide_transition(std::string_view name);

struct Slide {
    std::string image;          // a picture of the game data or of a mod ("movies/ufo/001.png"), PNG
    std::filesystem::path path; // where it was found (filled in by the start)
    float duration = 3.0f;      // seconds from its change to the next one's
    SlideTransition transition = SlideTransition::Cut;
    float transition_time = 0.0f;  // seconds; shortened to half of the shorter of the two pictures' times
};

struct SlideshowData {
    std::vector<Slide> slides;
    float fade_out = 0.0f;   // seconds to black at the end, inside the last picture's time
    bool smooth = true;      // the pictures are scaled with a linear filter (false: the nearest pixel)
};

// Seconds the whole sequence takes.
float slideshow_duration(const SlideshowData& data);

// What the screen shows at a time: the picture `below`, the picture `above` over it at `above_alpha`, then a white
// and a black veil over both. -1: none (black).
struct SlideshowFrame {
    int below = -1;
    int above = -1;
    float above_alpha = 0.0f;
    float white = 0.0f;
    float black = 0.0f;
    int current = -1;  // the picture whose time it is
};
SlideshowFrame slideshow_at(const SlideshowData& data, float time);

// The one slideshow of the game: a script starts and stops it, the screen bridge draws it and moves its time.
class Slideshow {
public:
    // Where a picture of the data is (set by the game; without it every start fails). nullopt: no such file.
    using Resolver = std::function<std::optional<std::filesystem::path>(const std::string& image)>;
    void set_resolver(Resolver resolver) { resolver_ = std::move(resolver); }

    // Starts the sequence. False and `error` when it cannot be shown (no pictures, a bad time, a missing file); a
    // sequence already running is replaced only by a good one.
    bool start(SlideshowData data, std::string& error);
    void stop();
    bool running() const { return running_; }
    // 0..1 of the running sequence, 1 when none runs.
    float progress() const;

    const SlideshowData& data() const { return data_; }
    float time() const { return time_; }
    float duration() const { return duration_; }
    // Changes with every start, so the drawer knows its pictures are stale.
    std::uint32_t generation() const { return generation_; }
    // Moves the time; the sequence ends by itself when its duration has passed.
    void advance(float seconds);

private:
    Resolver resolver_;
    SlideshowData data_;
    bool running_ = false;
    float time_ = 0.0f;
    float duration_ = 0.0f;
    std::uint32_t generation_ = 0;
};
Slideshow& slideshow();

}  // namespace sh::screens
