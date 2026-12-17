// SPDX-License-Identifier: GPL-3.0-or-later
#include "features/coop/coop_journal.h"

#include <array>
#include <chrono>
#include <cstdarg>
#include <cstdio>

#include "engine/log/sh_log.h"

namespace sh::features::coop {

namespace {

struct Budget {
    std::uint64_t window_ms = 0;
    int used = 0;
    int left_out = 0;
};

std::array<Budget, static_cast<std::size_t>(Journal::Count)>& budgets() {
    static std::array<Budget, static_cast<std::size_t>(Journal::Count)> b{};
    return b;
}

const char* topic_name(Journal topic) {
    switch (topic) {
        case Journal::Flags: return "flag";
        case Journal::MapVars: return "map variable";
        case Journal::Places: return "placing";
        case Journal::Scenes: return "scene";
        case Journal::Count: break;
    }
    return "?";
}

std::uint64_t steady_ms() {
    using namespace std::chrono;
    return static_cast<std::uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

}  // namespace

bool journal_allows(Journal topic, std::uint64_t now_ms) {
    Budget& b = budgets()[static_cast<std::size_t>(topic)];
    if (b.window_ms == 0 || now_ms - b.window_ms >= kJournalWindowMs) {
        b.window_ms = now_ms;
        b.used = 0;
    }
    if (b.used >= kJournalBurst) {
        ++b.left_out;
        return false;
    }
    ++b.used;
    return true;
}

int journal_left_out(Journal topic) {
    Budget& b = budgets()[static_cast<std::size_t>(topic)];
    const int n = b.left_out;
    b.left_out = 0;
    return n;
}

void journal(Journal topic, const char* fmt, ...) {
    if (!journal_allows(topic, steady_ms())) return;
    char line[1024];
    std::va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (const int skipped = journal_left_out(topic); skipped > 0) {
        SH_LOG_INFO(NET, "%s (%d %s line(s) left out before it: too many at once)", line, skipped, topic_name(topic));
    } else {
        SH_LOG_INFO(NET, "%s", line);
    }
}

}  // namespace sh::features::coop
