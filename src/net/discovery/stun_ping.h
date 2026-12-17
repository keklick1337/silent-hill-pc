// SPDX-License-Identifier: GPL-3.0-or-later
//
// The round trip to a relay as the game measures it (docs/coop/protocol.md section 5.1): one STUN binding request
// (RFC 5389) to the relay's `stun` address and the time until its answer. The relays' list in the Create screen and
// the choice of Automatic (the lowest) use it. Three requests a relay, the lowest counting; at most five relays are
// measured at once, each on a thread of the pinger's own, read when done.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace sh::net {

// The binding request for `transaction` (12 bytes), and whether `reply` answers it (a success response of that
// transaction); tested without sockets.
std::vector<std::uint8_t> stun_binding_request(const std::uint8_t (&transaction)[12]);
bool stun_answers(const std::uint8_t* reply, std::size_t size, const std::uint8_t (&transaction)[12]);

class StunPinger {
public:
    struct Target {
        std::string id;
        std::string address;  // host:port, an IPv6 address in brackets
    };
    struct Result {
        std::string id;
        int ms = -1;  // -1: no answer (yet)
        bool done = false;
    };
    ~StunPinger();
    // Measures every target again (a few tries each, the best one counts); earlier results are forgotten.
    void start(const std::vector<Target>& targets);
    std::vector<Result> results() const;
    bool running() const { return running_count_.load() > 0; }

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
    std::vector<std::thread> threads_;
    std::atomic<int> running_count_{0};
    void join_all();
};

}  // namespace sh::net
