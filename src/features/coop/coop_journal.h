// SPDX-License-Identifier: GPL-3.0-or-later
//
// The session log's account of the shared world (docs/coop/architecture.md, section 7): the flags each player sets
// and clears, the shared map variables, placings and scenes, one line per change and never one per frame. A topic
// that changes faster than kJournalBurst lines in kJournalWindowMs (a script that flips a flag every frame) is cut
// there; the lines left out are counted and said with the topic's next line.
#pragma once

#include <cstdint>

namespace sh::features::coop {

enum class Journal : int { Flags = 0, MapVars, Places, Scenes, Count };

inline constexpr int kJournalBurst = 40;
inline constexpr std::uint64_t kJournalWindowMs = 10000;

// Whether a line of `topic` fits now (at `now_ms`); a line that does not is counted as left out.
bool journal_allows(Journal topic, std::uint64_t now_ms);
// The lines of `topic` left out since the last one that fitted, and their count reset.
int journal_left_out(Journal topic);

// A line of `topic` to the net log (info), when it fits.
void journal(Journal topic, const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

}  // namespace sh::features::coop
