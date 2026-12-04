// SPDX-License-Identifier: GPL-3.0-or-later
//
// The veil credits: a roll a story of a mod (or anything else) describes in a data file of its own and starts from
// Lua (sh.credits.start). Unlike the game's staff roll (staff_roll.h, the console's 24-pixel font on its clock) it is
// drawn on the engine's overlay with an outline font: the lines rise slowly and without steps, fade in through a
// soft band at the bottom and out through one at the top, and each sways and breathes a little, as text seen
// through fog. Pure: the file's reader, the placement of the lines at a time and the schedule of the background
// clips; the screen bridge (src/ui/screens/credits_veil_host.cpp) reads the font and draws.
#pragma once

#include "formats/common/status.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sh::screens {

struct VeilLine {
    std::string text;   // UTF-8; empty: a gap
    float size = 1.0f;  // in line heights
    std::optional<std::array<std::uint8_t, 3>> color;
};

// A part of a movie shown behind the lines, silent. Times in seconds of the movie.
struct VeilClip {
    std::string movie;      // a movie file of the game ("XA/M1_03500")
    float from = 0.0f;
    float to = 0.0f;        // not after `from`: to the movie's end (the reader of the file fills it in)
    float fade_in = 1.0f;   // inside the part's own time
    float fade_out = 1.0f;
    bool tail = false;      // kept at the end in the file's order, after the others (which may be shuffled)
};

struct VeilCreditsData {
    std::string font = "font/Oswald-Regular.ttf";  // a file of the game data or of a mod
    // Seconds the roll takes. 0: as long as its backgrounds run, 90 without any.
    float duration = 0.0f;
    float end_clear = 0.0f;      // the last line has left this long before the roll ends
    float line_height = 0.05f;   // of a size 1 line, as a part of the picture's height
    float spacing = 1.6f;        // from one line's top to the next, in the line's own heights
    float tracking = 0.06f;      // extra room between letters, in line heights
    float edge = 0.24f;          // height of the soft band at the top and at the bottom, part of the picture
    float sway = 0.006f;         // how far a line drifts sideways, part of the picture's width
    float sway_period = 13.0f;   // seconds
    float breath = 0.18f;        // how much of its brightness a line loses and regains
    float breath_period = 8.0f;  // seconds
    std::array<std::uint8_t, 3> color{214, 214, 208};
    bool backdrop = true;        // black under the roll (off: the game's picture stays behind the lines)
    std::array<std::uint8_t, 3> veil_color{150, 160, 170};
    float veil_strength = 0.10f; // the fog drifting behind the lines; 0: none
    float veil_period = 47.0f;   // seconds of one drift there and back
    float shadow = 0.6f;         // the dark edge under the letters that keeps them readable over a picture
    std::vector<VeilClip> backgrounds;
    bool shuffle = false;        // the backgrounds that are not `tail` come in a new order every time
    float lead = 0.0f;           // seconds of black before the first background
    float gap = 0.0f;            // and between two backgrounds
    float dim = 0.6f;            // brightness of the backgrounds, 0..1
    std::vector<VeilLine> lines;
};

// Reads the file's text. Every key is checked: an unknown key is an error.
Result<VeilCreditsData> parse_veil_credits(std::string_view json_text);
// `relative` in the game data with the active mods' copies (a mod's own file needs no base).
Result<VeilCreditsData> load_veil_credits(const std::filesystem::path& gamedata_dir,
                                          const std::filesystem::path& mods_dir, const std::string& relative,
                                          std::string* source = nullptr);

// Height of all lines, in picture heights.
float veil_content_height(const VeilCreditsData& data);

// A line on the screen at a time. Positions and sizes are parts of the picture (0..1, y down).
struct VeilRow {
    std::size_t line = 0;
    float x_offset = 0.0f;  // of the line's centre from the picture's middle
    float y_top = 0.0f;
    float height = 0.0f;    // of the text
    float alpha_top = 0.0f, alpha_bottom = 0.0f;  // 0..1 at the row's upper and lower edge
};
// The rows visible `time` seconds into a roll whose lines take `duration` seconds from the first entering to the
// last leaving, top to bottom.
std::vector<VeilRow> layout_veil(const VeilCreditsData& data, float time, float duration);

// When each background starts in the roll: one after another from `lead`, `gap` apart; the ones that are not `tail`
// first, in the file's order or, with `shuffle`, in an order drawn from `seed`, then the tail ones in the file's.
struct VeilSlot {
    std::size_t clip = 0;
    float start = 0.0f;  // seconds into the roll
};
std::vector<VeilSlot> schedule_veil_clips(const VeilCreditsData& data, std::uint32_t seed);
// Seconds the roll of a file takes: its duration, else the end of its last background, else 90.
float veil_duration(const VeilCreditsData& data, const std::vector<VeilSlot>& slots);

// The background showing at a time of the roll.
struct VeilClipAt {
    std::size_t clip = 0;
    float movie_time = 0.0f;  // seconds into the movie
    float alpha = 0.0f;       // 0..1
};
std::optional<VeilClipAt> veil_clip_at(const VeilCreditsData& data, const std::vector<VeilSlot>& slots, float time);

// The one roll of the game: a script starts and stops it, the screen bridge draws it and moves its time.
class VeilCredits {
public:
    using Loader = std::function<Result<VeilCreditsData>(const std::string& file)>;
    // How a start reads its file (set by the game; without it every start fails).
    void set_loader(Loader loader) { loader_ = std::move(loader); }

    // Starts the roll of `file` over `duration` seconds (not positive: the file's). False and `error` when the file
    // cannot be used; a roll already running is replaced only by a good one. The order of shuffled backgrounds is
    // drawn from `seed`, by default from the machine's own randomness (never the game's random numbers).
    bool start(const std::string& file, float duration, std::string& error,
               std::optional<std::uint32_t> seed = std::nullopt);
    void stop();
    bool running() const { return running_; }
    // 0..1 of the running roll, 1 when none runs.
    float progress() const;

    const VeilCreditsData& data() const { return data_; }
    float time() const { return time_; }
    float duration() const { return duration_; }
    const std::vector<VeilSlot>& slots() const { return slots_; }
    // Changes with every start, so the drawer knows its line pictures are stale.
    std::uint32_t generation() const { return generation_; }
    // Moves the time; the roll ends by itself when its duration has passed.
    void advance(float seconds);

private:
    Loader loader_;
    VeilCreditsData data_;
    std::vector<VeilSlot> slots_;
    bool running_ = false;
    float time_ = 0.0f;
    float duration_ = 0.0f;
    std::uint32_t generation_ = 0;
};
VeilCredits& veil_credits();

}  // namespace sh::screens
