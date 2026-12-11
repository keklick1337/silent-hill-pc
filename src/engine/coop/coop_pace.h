// SPDX-License-Identifier: GPL-3.0-or-later
//
// The pace of a multiplayer session: the settings of config.cfg that decide how long a scene, a line, a page or a
// load lasts. The host's travel with the room (net::Lobby::pace) and every joiner runs at them while the session
// lasts, or a shared scene would end at another time for each player. config.cfg is not written: the player's own
// values come back when the session is over. The settings are reached through a PaceStore (features/coop gives
// the running game's).
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sh::coop {

using PaceValues = std::vector<std::pair<std::string, std::string>>;

// The keys of the pace; a joiner takes no other key from a host.
std::span<const std::string_view> pace_keys();

struct PaceStore {
    // A setting as config.cfg writes it; nothing for a key the game does not know.
    std::function<std::optional<std::string>(std::string_view key)> get;
    // Sets it as a line of config.cfg would, for this run only, and lets the running game take it.
    std::function<void(std::string_view key, const std::string& value)> set;
};

// The values of the pace keys in `store`.
PaceValues pace_of(const PaceStore& store);

// A value the session changed: key, before, after.
struct PaceChange {
    std::string key, before, after;
};

class PaceOverride {
public:
    // Runs at the host's values from now on; a key not of the pace is left alone, and a host's value that did not
    // change since the last call is not set again (a change the player made himself meanwhile stays).
    std::vector<PaceChange> apply(const PaceValues& host, const PaceStore& store);
    // The player's own values again; a key he changed himself during the session keeps his change.
    std::vector<PaceChange> restore(const PaceStore& store);
    bool active() const { return !own_.empty(); }

private:
    std::map<std::string, std::string> own_;      // the player's value of each key set
    std::map<std::string, std::string> applied_;  // the value it set, as the setting holds it
    std::map<std::string, std::string> host_;     // the host's value as it came
};

}  // namespace sh::coop
