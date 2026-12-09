// SPDX-License-Identifier: GPL-3.0-or-later
//
// Finding games on the local network without a server: a host announces itself once a second with a UDP broadcast
// on kLanPort, and a player looking for games listens on that port. The announcement says where to connect (the
// signaling port) and what game it is; the room code is never in it, a joiner still types the one the host shows.
// The player's browser measures the round trip to each host it hears: a small ping to the port the announcement
// came from, which the host answers with a pong of the same size (no amplification).
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace sh::net {

inline constexpr std::uint16_t kLanPort = 37018;

struct LanGame {
    std::string address;  // where the announcement came from
    std::uint16_t port = 0;
    std::string name;
    std::string version;
    int players = 0;
    int max_players = 0;
    // The host's room on the master server ("" none): a joiner who can reach the master joins it there, without
    // typing the code. `locked`: it has a password; `started`: the game runs.
    std::string lobby;
    bool locked = false;
    bool started = false;
    std::uint64_t seen_ms = 0;
    std::uint16_t announce_port = 0;  // the port the announcement came from, which answers pings
    int ping_ms = -1;                 // the round trip to the host; -1 not measured yet
};

// The announcement text and its reader (tested without sockets).
std::string lan_beacon_text(const LanGame& game);
bool parse_lan_beacon(const std::string& text, LanGame& out);
// A ping or a pong of the round trip measurement and its reader: `pong` false for a ping (tested without sockets).
std::string lan_ping_text(std::uint32_t sequence, bool pong);
bool parse_lan_ping(const std::string& text, std::uint32_t& sequence, bool& pong);

class LanAnnouncer {
public:
    ~LanAnnouncer() { stop(); }
    void start(const LanGame& game);
    void update(int players, bool started = false);
    void rename(const std::string& name);
    void stop();

private:
    void run();
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::mutex mutex_;
    LanGame game_;
};

class LanScanner {
public:
    ~LanScanner() { stop(); }
    // False when the port cannot be opened (another program holds it without sharing).
    bool start();
    void stop();
    // The games heard in the last few seconds, newest first.
    std::vector<LanGame> games();

private:
    void run();
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::mutex mutex_;
    std::vector<LanGame> games_;
    std::intptr_t socket_ = -1;
    struct Probe {
        std::uint32_t sequence = 0;
        std::uint64_t sent_ms = 0;
    };
    std::vector<std::pair<std::string, Probe>> probes_;  // by "<address>:<announce port>", the scanner thread's own
    std::uint32_t next_sequence_ = 1;
};

// This computer's address on its local network (the interface of the default route), for the host to show;
// "127.0.0.1" when there is none.
std::string lan_address();

}  // namespace sh::net
