// SPDX-License-Identifier: GPL-3.0-or-later
//
// A session kept over a break (docs/coop/architecture.md section 6): a joiner's wait for a host gone silent, and the
// seat file with which a joiner's game that stopped without leaving (killed, crashed) takes its place again when it
// starts within coop.json's rejoin_s. coop_session.cpp uses them; tests/coop/reconnect_test.cpp checks them.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace sh::features::coop {

// What a joiner shows after `silent_ms` without a word from the host: nothing before `silent_after_ms`, then that the
// connection is lost with the whole seconds left until `wait_ms`, when the session is over.
struct HostSilence {
    bool lost = false;
    bool over = false;
    int seconds_left = 0;
};
HostSilence host_silence(std::uint64_t silent_ms, int silent_after_ms, int wait_ms);

// The room a joiner's game is in and its place there, as the file keeps it.
struct Seat {
    std::string player_id;          // coop_player_id: whose file it is
    std::string address;            // a direct join's host:port ("" through the master server)
    std::string lobby;              // the master's lobby id, "direct" without the master
    std::string code;               // the room code, canonical ("" for a direct join by address alone)
    std::string seat;               // the master's seat token ("" none)
    std::string password_key;       // hex of the room's password key ("" no password)
    std::string password_verifier;  // what the master checks the password by ("" no password)
    std::string character;
    bool ready = false;
    std::int64_t until_s = 0;  // seconds since the epoch: older, the file is stale
    bool operator==(const Seat&) const = default;
};

std::string seat_text(const Seat& seat);
std::optional<Seat> parse_seat(const std::string& text);
// <dir>/seat-<player id>.json; empty when the id is not 1 to 64 hex digits.
std::filesystem::path seat_path(const std::filesystem::path& dir, const std::string& player_id);
// Written whole or not at all (a temporary file renamed over the old one).
bool write_seat(const std::filesystem::path& dir, const Seat& seat);
// The file of `player_id` when it is still good at `now_s`; it is deleted in any case (a join that fails does not try
// again at the next start). `why` says why there is none when a file was there.
std::optional<Seat> take_seat(const std::filesystem::path& dir, const std::string& player_id, std::int64_t now_s,
                              std::string* why = nullptr);
void clear_seat(const std::filesystem::path& dir, const std::string& player_id);

}  // namespace sh::features::coop
