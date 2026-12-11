// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/coop/coop_pace.h"

#include <algorithm>
#include <array>

namespace sh::coop {

namespace {

constexpr std::array<std::string_view, 6> kPaceKeys = {
    "cutscene_line_gap_ms", "msg_voice_lead_ms", "msg_voice_tail_ms", "cd_speed_ps1", "cd_fast_load", "load_screen_min",
};

}  // namespace

std::span<const std::string_view> pace_keys() { return kPaceKeys; }

PaceValues pace_of(const PaceStore& store) {
    PaceValues values;
    for (const std::string_view key : kPaceKeys) {
        if (std::optional<std::string> v = store.get(key)) values.emplace_back(std::string(key), std::move(*v));
    }
    return values;
}

std::vector<PaceChange> PaceOverride::apply(const PaceValues& host, const PaceStore& store) {
    std::vector<PaceChange> changes;
    for (const auto& [key, value] : host) {
        if (std::find(kPaceKeys.begin(), kPaceKeys.end(), key) == kPaceKeys.end()) continue;
        const std::optional<std::string> before = store.get(key);
        if (!before) continue;
        if (const auto it = host_.find(key); it != host_.end() && it->second == value) continue;
        host_[key] = value;
        own_.try_emplace(key, *before);
        store.set(key, value);
        const std::string after = store.get(key).value_or(value);
        applied_[key] = after;
        if (after != *before) changes.push_back({key, *before, after});
    }
    return changes;
}

std::vector<PaceChange> PaceOverride::restore(const PaceStore& store) {
    std::vector<PaceChange> changes;
    for (const auto& [key, value] : own_) {
        const std::optional<std::string> now = store.get(key);
        if (!now || *now != applied_[key]) continue;
        if (value == *now) continue;
        store.set(key, value);
        changes.push_back({key, *now, value});
    }
    own_.clear();
    applied_.clear();
    host_.clear();
    return changes;
}

}  // namespace sh::coop
