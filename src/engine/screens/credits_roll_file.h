// SPDX-License-Identifier: GPL-3.0-or-later
// A credits file (gamedata/credits/*.json): a roll of its own drawn by the staff roll (staff_roll.h) with the game's
// font, scroll and fades. The file names its music, the length the roll is fitted to and its sections; a section has
// a heading and entries (a name as written, a text key of gamedata/text/<lang>/, or a name with a role under it). The
// layout spaces them as the game's own roll does (a heading, two empty rows, the entries one empty row apart, a gap
// after the section) and stretches the gaps so the rows keep the game's pitch over the music's length. Pure: the
// caller gives the translation and the engine's version.
#pragma once

#include "formats/common/status.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace sh::screens {

struct CreditsEntry {
    std::string name;  // drawn as written; may be empty when `key` is set
    std::string key;   // a text key: the translated text (under the name when both are set)
};

struct CreditsSection {
    std::string heading;  // a text key; empty: none
    std::vector<CreditsEntry> entries;
};

struct CreditsRollFile {
    std::string music;            // a sound name of sounds/sounds.json (the roll's music)
    std::int32_t length = 0;      // clock ticks (1/60 s) the roll is fitted to; 0: as long as its rows need
    std::int32_t row_pitch = 42;  // pixels between rows the gaps are stretched towards
    std::int32_t section_gap = 8; // empty rows after a section at least
    // A song longer than the roll: ticks it plays on after the roll's length (the logo held), then the ticks it fades
    // out over before the roll ends. 0: the roll waits for the song's end.
    std::int32_t music_hold = 0;
    std::int32_t music_fade = 180;
    std::vector<CreditsSection> sections;
    std::vector<std::string> logo;  // the lines the roll ends on, centred; drawn as written
};

Result<CreditsRollFile> parse_credits_roll(std::string_view json_text);
// `relative` under the game data, a mod's copy taking its place (mods/data_merge.h).
Result<CreditsRollFile> load_credits_roll(const std::filesystem::path& gamedata_dir,
                                          const std::filesystem::path& mods_dir, const std::string& relative,
                                          std::string* source = nullptr);

// The roll's rows: UTF-8 text, empty for an empty row; and the length the roll is fitted to.
struct CreditsRollRows {
    std::vector<std::string> rows;
    std::int32_t length = 0;
};

// The translated text of a key (the key itself when no language has it).
using CreditsTranslate = std::function<std::string(const std::string& key)>;

// Lays the file out. "{version}" in any text becomes `version`; a "\n" in a text starts a new row.
CreditsRollRows layout_credits_roll(const CreditsRollFile& file, const CreditsTranslate& translate,
                                    std::string_view version);

// Rows the flat roll needs for `length` ticks at `pitch` pixels a row (the roll moves two pixels a tick and spans
// 504 pixels from entering to leaving).
std::int32_t credits_rows_for_length(std::int32_t length, std::int32_t pitch);

}  // namespace sh::screens
