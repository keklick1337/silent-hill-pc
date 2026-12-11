// SPDX-License-Identifier: GPL-3.0-or-later
//
// A joiner runs at the host's pace for the session only (src/engine/coop/coop_pace.h).
#include <map>

#include "engine/coop/coop_pace.h"
#include "framework/sh_test.h"

SH_TEST(coop_pace_host_values_for_the_session_only) {
    // The joiner's settings, as config.cfg writes them.
    std::map<std::string, std::string, std::less<>> cfg = {
        {"cutscene_line_gap_ms", "0"}, {"cd_speed_ps1", "0"}, {"msg_voice_tail_ms", "500"}, {"xa_volume", "1"}};
    const sh::coop::PaceStore store{[&](std::string_view key) -> std::optional<std::string> {
                                        const auto it = cfg.find(key);
                                        if (it == cfg.end()) return std::nullopt;
                                        return it->second;
                                    },
                                    [&](std::string_view key, const std::string& v) { cfg[std::string(key)] = v; }};

    // A host sends its own values of the pace keys only.
    const sh::coop::PaceValues own = sh::coop::pace_of(store);
    SH_CHECK(own.size() == 3);

    sh::coop::PaceOverride o;
    SH_CHECK(o.apply({{"cutscene_line_gap_ms", "800"}, {"cd_speed_ps1", "1"}, {"xa_volume", "0"}}, store).size() == 2);
    SH_CHECK(o.active());
    SH_CHECK(cfg["cutscene_line_gap_ms"] == "800" && cfg["cd_speed_ps1"] == "1");
    // A key that is not of the pace is not taken from a host.
    SH_CHECK(cfg["xa_volume"] == "1");

    // The player changes one himself; the host's unchanged value does not overwrite it, and it stays after.
    cfg["cd_speed_ps1"] = "0";
    SH_CHECK(o.apply({{"cutscene_line_gap_ms", "800"}, {"cd_speed_ps1", "1"}}, store).empty());
    SH_CHECK(cfg["cd_speed_ps1"] == "0");
    // A late change of the host's.
    SH_CHECK(o.apply({{"cutscene_line_gap_ms", "600"}, {"msg_voice_tail_ms", "900"}}, store).size() == 2);
    SH_CHECK(cfg["cutscene_line_gap_ms"] == "600" && cfg["msg_voice_tail_ms"] == "900");

    o.restore(store);
    SH_CHECK(!o.active());
    SH_CHECK(cfg["cutscene_line_gap_ms"] == "0" && cfg["msg_voice_tail_ms"] == "500" && cfg["cd_speed_ps1"] == "0");
}
