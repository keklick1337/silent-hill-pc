// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/discovery/lan_discovery.h"

#include <algorithm>
#include <chrono>

#include "formats/common/json.h"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
constexpr socket_t kNoSocket = INVALID_SOCKET;
#define SH_CLOSE_SOCKET closesocket
#else
#include <arpa/inet.h>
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

constexpr char kTag[] = "silent-hill-pc multiplayer";
constexpr std::uint64_t kForgetMs = 5000;
// A host is pinged again this often; a ping not answered within kForgetMs counts as lost.
constexpr std::uint64_t kPingEveryMs = 2000;
// A host answers at most this many pings a second, whoever sends them.
constexpr int kPongsPerSecond = 50;

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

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

}  // namespace

std::string lan_beacon_text(const LanGame& game) {
    sh::json::Value v = sh::json::Value::empty_object();
    v.set("game", sh::json::Value::from_string(kTag));
    v.set("port", sh::json::Value::from_integer(game.port));
    v.set("name", sh::json::Value::from_string(game.name));
    v.set("version", sh::json::Value::from_string(game.version));
    v.set("players", sh::json::Value::from_integer(game.players));
    v.set("max_players", sh::json::Value::from_integer(game.max_players));
    if (!game.lobby.empty()) v.set("lobby", sh::json::Value::from_string(game.lobby));
    if (game.locked) v.set("locked", sh::json::Value::from_bool(true));
    if (game.started) v.set("started", sh::json::Value::from_bool(true));
    return sh::json::write(v);
}

bool parse_lan_beacon(const std::string& text, LanGame& out) {
    if (text.size() > 1024) return false;
    const sh::Result<sh::json::Value> parsed = sh::json::parse(text);
    if (!parsed || !parsed.value().is_object()) return false;
    const sh::json::Value& v = parsed.value();
    const auto* game = v.find("game");
    const auto* port = v.find("port");
    const auto* name = v.find("name");
    const auto* version = v.find("version");
    const auto* players = v.find("players");
    const auto* max_players = v.find("max_players");
    if (game == nullptr || !game->is_string() || game->string() != kTag || port == nullptr || !port->is_integer() ||
        name == nullptr || !name->is_string() || version == nullptr || !version->is_string() || players == nullptr ||
        !players->is_integer() || max_players == nullptr || !max_players->is_integer()) {
        return false;
    }
    if (port->integer() < 1 || port->integer() > 65535 || players->integer() < 0 || players->integer() > 64 ||
        max_players->integer() < 1 || max_players->integer() > 64 || name->string().size() > 64 ||
        version->string().size() > 32) {
        return false;
    }
    out.port = static_cast<std::uint16_t>(port->integer());
    out.name = name->string();
    out.version = version->string();
    out.players = static_cast<int>(players->integer());
    out.max_players = static_cast<int>(max_players->integer());
    const auto* lobby = v.find("lobby");
    out.lobby =
        lobby != nullptr && lobby->is_string() && lobby->string().size() <= 64 ? lobby->string() : std::string();
    const auto* locked = v.find("locked");
    out.locked = locked != nullptr && locked->is_bool() && locked->boolean();
    const auto* started = v.find("started");
    out.started = started != nullptr && started->is_bool() && started->boolean();
    return true;
}

std::string lan_ping_text(std::uint32_t sequence, bool pong) {
    sh::json::Value v = sh::json::Value::empty_object();
    v.set("game", sh::json::Value::from_string(kTag));
    v.set(pong ? "pong" : "ping", sh::json::Value::from_integer(sequence));
    return sh::json::write(v);
}

bool parse_lan_ping(const std::string& text, std::uint32_t& sequence, bool& pong) {
    if (text.size() > 128) return false;
    const sh::Result<sh::json::Value> parsed = sh::json::parse(text);
    if (!parsed || !parsed.value().is_object()) return false;
    const sh::json::Value& v = parsed.value();
    const auto* game = v.find("game");
    if (game == nullptr || !game->is_string() || game->string() != kTag) return false;
    const auto* ping = v.find("ping");
    const auto* answer = v.find("pong");
    const auto* n = ping != nullptr ? ping : answer;
    if (n == nullptr || (ping != nullptr && answer != nullptr) || !n->is_integer() || n->integer() < 0 ||
        n->integer() > 0xffffffffLL) {
        return false;
    }
    sequence = static_cast<std::uint32_t>(n->integer());
    pong = answer != nullptr;
    return true;
}

void LanAnnouncer::start(const LanGame& game) {
    stop();
    if (!sockets_ready()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        game_ = game;
    }
    running_ = true;
    thread_ = std::thread([this] { run(); });
}

void LanAnnouncer::update(int players, bool started) {
    std::lock_guard<std::mutex> lock(mutex_);
    game_.players = players;
    game_.started = started;
}

void LanAnnouncer::rename(const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    game_.name = name;
}

void LanAnnouncer::stop() {
    running_ = false;
    if (thread_.joinable()) thread_.join();
}

void LanAnnouncer::run() {
    const socket_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kNoSocket) return;
    int on = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof on);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(kLanPort);
    to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    set_timeout(s, 100);
    std::uint64_t next_beacon = 0, second = 0;
    int pongs = 0;
    char buffer[256];
    while (running_) {
        const std::uint64_t now = now_ms();
        if (now >= next_beacon) {
            next_beacon = now + 1000;
            std::string text;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                text = lan_beacon_text(game_);
            }
            sendto(s, text.data(), static_cast<int>(text.size()), 0, reinterpret_cast<const sockaddr*>(&to), sizeof to);
        }
        // Between the announcements: the pings of players' browsers, answered at once.
        sockaddr_in from{};
#if defined(_WIN32)
        int from_len = sizeof from;
#else
        socklen_t from_len = sizeof from;
#endif
        const auto n = recvfrom(s, buffer, sizeof buffer, 0, reinterpret_cast<sockaddr*>(&from), &from_len);
        if (n <= 0) continue;
        std::uint32_t sequence = 0;
        bool pong = false;
        if (!parse_lan_ping(std::string(buffer, static_cast<std::size_t>(n)), sequence, pong) || pong) continue;
        if (now / 1000 != second) {
            second = now / 1000;
            pongs = 0;
        }
        if (++pongs > kPongsPerSecond) continue;
        const std::string answer = lan_ping_text(sequence, true);
        sendto(s, answer.data(), static_cast<int>(answer.size()), 0, reinterpret_cast<const sockaddr*>(&from),
               from_len);
    }
    SH_CLOSE_SOCKET(s);
}

bool LanScanner::start() {
    stop();
    if (!sockets_ready()) return false;
    const socket_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kNoSocket) return false;
    int on = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof on);
#ifdef SO_REUSEPORT
    setsockopt(s, SOL_SOCKET, SO_REUSEPORT, reinterpret_cast<const char*>(&on), sizeof on);
#endif
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_port = htons(kLanPort);
    at.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, reinterpret_cast<const sockaddr*>(&at), sizeof at) != 0) {
        SH_CLOSE_SOCKET(s);
        return false;
    }
    set_timeout(s, 200);
    socket_ = static_cast<std::intptr_t>(s);
    running_ = true;
    thread_ = std::thread([this] { run(); });
    return true;
}

void LanScanner::stop() {
    running_ = false;
    if (thread_.joinable()) thread_.join();
    if (socket_ != -1) {
        SH_CLOSE_SOCKET(static_cast<socket_t>(socket_));
        socket_ = -1;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    games_.clear();
}

void LanScanner::run() {
    const auto s = static_cast<socket_t>(socket_);
    char buffer[1500];
    while (running_) {
        sockaddr_in from{};
#if defined(_WIN32)
        int from_len = sizeof from;
#else
        socklen_t from_len = sizeof from;
#endif
        const auto n = recvfrom(s, buffer, sizeof buffer, 0, reinterpret_cast<sockaddr*>(&from), &from_len);
        if (n <= 0) continue;
        const std::string text(buffer, static_cast<std::size_t>(n));
        char address[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &from.sin_addr, address, sizeof address);
        const std::uint16_t from_port = ntohs(from.sin_port);
        const std::string probe_key = std::string(address) + ":" + std::to_string(from_port);
        const std::uint64_t now = now_ms();
        std::uint32_t sequence = 0;
        bool pong = false;
        if (parse_lan_ping(text, sequence, pong)) {
            if (!pong) continue;
            for (auto& [key, probe] : probes_) {
                if (key != probe_key || probe.sequence != sequence || sequence == 0) continue;
                const int ms = static_cast<int>(std::min<std::uint64_t>(now - probe.sent_ms, 9999));
                probe.sequence = 0;  // answered: a late duplicate counts no more
                std::lock_guard<std::mutex> lock(mutex_);
                for (LanGame& g : games_) {
                    if (g.address == address && g.announce_port == from_port) g.ping_ms = ms;
                }
                break;
            }
            continue;
        }
        LanGame game;
        if (!parse_lan_beacon(text, game)) continue;
        game.address = address;
        game.announce_port = from_port;
        game.seen_ms = now;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto same = std::find_if(games_.begin(), games_.end(), [&](const LanGame& g) {
                return g.address == game.address && g.port == game.port;
            });
            if (same != games_.end()) {
                if (same->announce_port == game.announce_port) game.ping_ms = same->ping_ms;
                *same = game;
            } else if (games_.size() < 32) {
                games_.push_back(game);
            } else {
                continue;
            }
        }
        // Each host heard is pinged every few seconds, one ping in flight at a time.
        std::erase_if(probes_, [now](const auto& p) { return now - p.second.sent_ms > 2 * kForgetMs; });
        auto it = std::find_if(probes_.begin(), probes_.end(), [&](const auto& p) { return p.first == probe_key; });
        if (it != probes_.end() && now - it->second.sent_ms < kPingEveryMs) continue;
        if (it == probes_.end()) {
            if (probes_.size() >= 64) continue;
            probes_.emplace_back(probe_key, Probe{});
            it = probes_.end() - 1;
        }
        if (next_sequence_ == 0) next_sequence_ = 1;
        it->second = Probe{next_sequence_++, now};
        const std::string ping = lan_ping_text(it->second.sequence, false);
        sendto(s, ping.data(), static_cast<int>(ping.size()), 0, reinterpret_cast<const sockaddr*>(&from), from_len);
    }
}

std::vector<LanGame> LanScanner::games() {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::uint64_t now = now_ms();
    games_.erase(std::remove_if(games_.begin(), games_.end(),
                                [now](const LanGame& g) { return now - g.seen_ms > kForgetMs; }),
                 games_.end());
    std::vector<LanGame> out = games_;
    std::sort(out.begin(), out.end(), [](const LanGame& a, const LanGame& b) { return a.seen_ms > b.seen_ms; });
    return out;
}

std::string lan_address() {
    if (!sockets_ready()) return "127.0.0.1";
    const socket_t s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s == kNoSocket) return "127.0.0.1";
    // A connected UDP socket sends nothing; it only makes the system pick the interface of its default route.
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(9);
    inet_pton(AF_INET, "192.0.2.1", &to.sin_addr);
    std::string out = "127.0.0.1";
    if (::connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof to) == 0) {
        sockaddr_in me{};
        socklen_t len = sizeof me;
        char text[INET_ADDRSTRLEN] = {};
        if (::getsockname(s, reinterpret_cast<sockaddr*>(&me), &len) == 0 &&
            inet_ntop(AF_INET, &me.sin_addr, text, sizeof text) != nullptr) {
            out = text;
        }
    }
    SH_CLOSE_SOCKET(s);
    return out;
}

}  // namespace sh::net
