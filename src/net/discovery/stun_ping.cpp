// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/discovery/stun_ping.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <random>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
constexpr socket_t kNoSocket = INVALID_SOCKET;
#define SH_CLOSE_SOCKET closesocket
#else
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using socket_t = int;
constexpr socket_t kNoSocket = -1;
#define SH_CLOSE_SOCKET ::close
#endif

namespace sh::net {

namespace {

constexpr std::uint32_t kMagicCookie = 0x2112A442;
constexpr int kTries = 3;          // binding requests a relay; the lowest round trip counts
constexpr std::size_t kAtOnce = 5;  // relays measured at the same time (the rest wait for a free thread)
constexpr int kWaitMs = 1500;

bool sockets_ready() {
#if defined(_WIN32)
    static const bool ok = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ok;
#else
    return true;
#endif
}

void set_timeout(socket_t s, int ms) {
#if defined(_WIN32)
    DWORD t = static_cast<DWORD>(ms);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&t), sizeof t);
#else
    timeval t{};
    t.tv_sec = ms / 1000;
    t.tv_usec = (ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
#endif
}

// "host:port" or "[v6]:port" -> host and port; false when it is neither.
bool split(const std::string& text, std::string& host, std::string& port) {
    if (!text.empty() && text.front() == '[') {
        const auto close = text.find("]:");
        if (close == std::string::npos) return false;
        host = text.substr(1, close - 1);
        port = text.substr(close + 2);
    } else {
        const auto colon = text.rfind(':');
        if (colon == std::string::npos || text.find(':') != colon) return false;
        host = text.substr(0, colon);
        port = text.substr(colon + 1);
    }
    return !host.empty() && !port.empty() && port.size() <= 5;
}

std::uint64_t now_us() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// The best round trip of a few binding requests in ms, -1 without an answer.
int measure(const std::string& address) {
    std::string host, port;
    if (!sockets_ready() || !split(address, host, port)) return -1;
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &found) != 0 || found == nullptr) return -1;
    int best = -1;
    const socket_t s = socket(found->ai_family, SOCK_DGRAM, IPPROTO_UDP);
    if (s != kNoSocket) {
        set_timeout(s, kWaitMs);
        std::random_device rd;
        for (int attempt = 0; attempt < kTries; ++attempt) {
            std::uint8_t transaction[12];
            for (std::uint8_t& b : transaction) b = static_cast<std::uint8_t>(rd());
            const std::vector<std::uint8_t> request = stun_binding_request(transaction);
            const std::uint64_t sent = now_us();
            if (sendto(s, reinterpret_cast<const char*>(request.data()), static_cast<int>(request.size()), 0,
                       found->ai_addr, static_cast<int>(found->ai_addrlen)) < 0) {
                break;
            }
            // Answers to an earlier try that arrive late are not this one's.
            for (;;) {
                std::uint8_t reply[1500];
                const auto got = recv(s, reinterpret_cast<char*>(reply), sizeof reply, 0);
                if (got <= 0) break;
                if (stun_answers(reply, static_cast<std::size_t>(got), transaction)) {
                    const int ms = static_cast<int>((now_us() - sent + 500) / 1000);
                    if (best < 0 || ms < best) best = ms;
                    break;
                }
                if (now_us() - sent > kWaitMs * 1000ull) break;
            }
        }
        SH_CLOSE_SOCKET(s);
    }
    freeaddrinfo(found);
    return best;
}

}  // namespace

std::vector<std::uint8_t> stun_binding_request(const std::uint8_t (&transaction)[12]) {
    std::vector<std::uint8_t> m = {0x00,
                                   0x01,
                                   0x00,
                                   0x00,
                                   static_cast<std::uint8_t>(kMagicCookie >> 24),
                                   static_cast<std::uint8_t>(kMagicCookie >> 16),
                                   static_cast<std::uint8_t>(kMagicCookie >> 8),
                                   static_cast<std::uint8_t>(kMagicCookie)};
    m.insert(m.end(), transaction, transaction + 12);
    return m;
}

bool stun_answers(const std::uint8_t* reply, std::size_t size, const std::uint8_t (&transaction)[12]) {
    if (reply == nullptr || size < 20) return false;
    // A success response to a binding request is 0x0101.
    if (reply[0] != 0x01 || reply[1] != 0x01) return false;
    const std::uint32_t cookie = (std::uint32_t{reply[4]} << 24) | (std::uint32_t{reply[5]} << 16) |
                                 (std::uint32_t{reply[6]} << 8) | std::uint32_t{reply[7]};
    return cookie == kMagicCookie && std::memcmp(reply + 8, transaction, 12) == 0;
}

struct StunPinger::Shared {
    mutable std::mutex mutex;
    std::vector<Result> results;
};

StunPinger::~StunPinger() { join_all(); }

void StunPinger::join_all() {
    for (std::thread& t : threads_) {
        if (t.joinable()) t.join();
    }
    threads_.clear();
}

void StunPinger::start(const std::vector<Target>& targets) {
    if (running()) return;
    join_all();
    shared_ = std::make_shared<Shared>();
    for (const Target& t : targets) shared_->results.push_back({t.id, -1, false});
    // At most kAtOnce threads, each taking the next relay not yet measured.
    auto next = std::make_shared<std::atomic<std::size_t>>(0);
    const std::size_t threads = std::min(kAtOnce, targets.size());
    for (std::size_t k = 0; k < threads; ++k) {
        ++running_count_;
        threads_.emplace_back([shared = shared_, next, targets, this] {
            for (std::size_t i = (*next)++; i < targets.size(); i = (*next)++) {
                const int ms = measure(targets[i].address);
                std::lock_guard<std::mutex> lock(shared->mutex);
                shared->results[i].ms = ms;
                shared->results[i].done = true;
            }
            --running_count_;
        });
    }
}

std::vector<StunPinger::Result> StunPinger::results() const {
    if (!shared_) return {};
    std::lock_guard<std::mutex> lock(shared_->mutex);
    return shared_->results;
}

}  // namespace sh::net
