// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/session/net_session.h"

#include <algorithm>
#include <limits>
#include <cctype>
#include <chrono>
#include <deque>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

#include "formats/common/json.h"
#include "net/crypto/room_key.h"
#include "net/signaling/signal_socket.h"

namespace sh::net {

namespace {

constexpr std::uint64_t kHandshakeMs = 30000;  // three one-way trips of a 10 s round trip, its jitter and a lag spike
constexpr std::uint64_t kSilenceMs = 10000;
constexpr std::uint64_t kPingEveryMs = 1000;
constexpr std::uint64_t kRenewAfterMs = 4000;    // silence before the offering side makes a new link
constexpr std::uint64_t kRenewEveryMs = 6000;    // between two attempts at it
constexpr std::uint64_t kRenewWindowMs = 30000;  // the longest a peer is waited for while new links are tried
constexpr std::uint64_t kRetireMs = 3000;        // a replaced link is still read this long
// A reliable message that came ahead of an older one still on its way over a replaced link waits at most this long.
constexpr std::uint64_t kHoldMs = 1500;
// After a link was replaced the reliable messages lost with the old one are sent again; a gap is waited for this
// long, and two round trips more, before it is given up.
constexpr std::uint64_t kResumeMs = 10000;
// What is kept of the reliable messages a peer has not acknowledged (his pings do, every second), to send it again.
constexpr std::size_t kMaxUnacked = 8192;
constexpr std::size_t kMaxUnackedBytes = 16 * 1024 * 1024;
constexpr std::uint64_t kMeshFreshMs = 3000;     // a mesh link heard this recently carries its pair's states
constexpr std::uint64_t kDirectFreshMs = 1000;   // a direct state this recent wins over the host's relayed copy
constexpr std::uint64_t kMeshRetryMs = 15000;
constexpr int kMeshAttempts = 4;
constexpr std::string_view kClientLabel = "client";
constexpr std::string_view kHostLabel = "host";
constexpr std::string_view kMeshClientLabel = "mesh client";
constexpr std::string_view kMeshHostLabel = "mesh host";

// The generation of a signaling text ({"g":n,...}, none for 0; -1 when it is no text of a link) and whether it is an
// offer. A new generation is a new link between the same two peers.
int signal_generation(const std::string& text, bool& offer) {
    offer = false;
    const Result<sh::json::Value> v = sh::json::parse(text);
    if (!v || !v.value().is_object()) return -1;
    const sh::json::Value* t = v.value().find("t");
    offer = t != nullptr && t->is_string() && t->string() == "offer";
    const sh::json::Value* g = v.value().find("g");
    if (g == nullptr) return 0;
    return g->is_integer() && g->integer() >= 0 && g->integer() < 1000000 ? static_cast<int>(g->integer()) : -1;
}

std::string with_generation(const std::string& text, int gen) {
    if (gen == 0 || text.size() < 2 || text.front() != '{') return text;
    return "{\"g\":" + std::to_string(gen) + "," + text.substr(1);
}

std::uint64_t clock_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// A direct WebSocket. The joiner's end (`url` given) connects again after a resumable route broke; the host's end
// waits for that connection (ServerSource::adopt).
class SocketRoute final : public SignalRoute {
public:
    SocketRoute(std::shared_ptr<SignalSocket> socket, std::string url = {})
        : socket_(std::move(socket)), url_(std::move(url)) {}
    bool send(const std::string& text) override {
        if (!ready()) {
            // Texts of a link made before the socket opened (or while it is made again) wait for it.
            if (queued_.size() < 256) queued_.push_back(text);
            return true;
        }
        return socket_->send(text);
    }
    std::vector<std::string> take() override {
        std::vector<std::string> out;
        out.swap(early_);
        std::vector<std::string> texts = socket_->take();
        // The other end answered on the new connection: the break is over (a refused one closes without a word).
        if (!texts.empty() && !reconnecting_) closed_ms_ = 0;
        for (std::string& t : texts) {
            if (is_route_bye(t)) {
                ended_ = true;
                continue;
            }
            bool resume = false;
            std::string token = parse_route_text(t, resume);
            if (token.empty()) {
                out.push_back(std::move(t));
            } else if (url_.empty() && !resume && token_.empty()) {
                token_ = std::move(token);
            }
        }
        return out;
    }
    bool alive() const override {
        if (socket_->state() != SignalSocket::State::Closed) return true;
        if (token_.empty() || !ever_open_ || ended_) return false;
        return closed_ms_ == 0 || clock_ms() - closed_ms_ < kRouteGraceMs;
    }
    bool resuming() const override {
        return reconnecting_ || (socket_->state() == SignalSocket::State::Closed && alive());
    }
    int resumed() const override { return resumed_; }
    bool resumable() const override { return url_.empty() && !token_.empty() && !ended_; }
    std::string address() const override { return socket_->remote_address(); }
    void make_resumable(const std::string& token) override {
        if (url_.empty() || !token_.empty()) return;
        token_ = token;
        queued_.insert(queued_.begin(), route_text(token_, false));
    }
    void interrupt() override { socket_->close(); }
    void update() override {
        if (ready()) return;
        if (socket_->state() != SignalSocket::State::Closed || !ever_open_ || token_.empty() || ended_) return;
        const std::uint64_t now = clock_ms();
        if (closed_ms_ == 0) closed_ms_ = now;
        if (url_.empty() || now - closed_ms_ >= kRouteGraceMs || now - last_try_ms_ < kRouteRetryMs) return;
        last_try_ms_ = now;
        if (std::shared_ptr<SignalSocket> s = SignalSocket::connect(url_)) {
            // closed_ms_ stays: the grace runs from the first break, not from this attempt.
            socket_ = std::move(s);
            reconnecting_ = true;
        }
    }
    const std::string& token() const { return token_; }
    // (Host) the joiner's new connection takes this route's place.
    void adopt(std::shared_ptr<SignalSocket> socket, std::vector<std::string> texts) {
        socket_->close();
        socket_ = std::move(socket);
        early_.insert(early_.end(), std::make_move_iterator(texts.begin()), std::make_move_iterator(texts.end()));
        closed_ms_ = 0;
        ++resumed_;
    }
    void set_token(std::string token) { token_ = std::move(token); }
    void set_early(std::vector<std::string> texts) { early_ = std::move(texts); }

private:
    // True once the socket is open and what waited for it (the route's own text first) has left.
    bool ready() {
        if (socket_->state() != SignalSocket::State::Open) return false;
        if (!ever_open_ || reconnecting_) {
            if (reconnecting_) {
                socket_->send(route_text(token_, true));
                ++resumed_;
            } else {
                closed_ms_ = 0;
            }
            ever_open_ = true;
            reconnecting_ = false;
        }
        if (!queued_.empty()) {
            for (const std::string& t : queued_) socket_->send(t);
            queued_.clear();
        }
        return true;
    }

    std::shared_ptr<SignalSocket> socket_;
    std::string url_;  // the joiner's: where to connect again
    std::string token_;
    std::vector<std::string> queued_;
    std::vector<std::string> early_;  // (host) texts the source read before it handed the route out
    bool ever_open_ = false;
    bool ended_ = false;         // the other end said bye
    bool reconnecting_ = false;  // (joiner) socket_ is a new connection that has not opened yet
    std::uint64_t closed_ms_ = 0;
    std::uint64_t last_try_ms_ = 0;
    int resumed_ = 0;
};

// The host's port. A new connection is held until its first text: a joiner's connection made again names its old
// route and takes that route's place instead of coming as a new joiner.
class ServerSource final : public RouteSource {
public:
    explicit ServerSource(std::unique_ptr<SignalServer> server) : server_(std::move(server)) {}
    void update() override {
        const std::uint64_t now = clock_ms();
        for (std::shared_ptr<SignalSocket>& s : server_->take_clients()) held_.push_back({std::move(s), {}, now});
        for (auto it = held_.begin(); it != held_.end();) {
            for (std::string& t : it->socket->take()) it->texts.push_back(std::move(t));
            const bool closed = it->socket->state() == SignalSocket::State::Closed;
            if (it->texts.empty() && !closed && now - it->since_ms < kHoldMs) {
                ++it;
                continue;
            }
            if (!it->texts.empty() || !closed) place(*it);
            it = held_.erase(it);
        }
        for (auto it = routes_.begin(); it != routes_.end();) {
            it = it->second.expired() ? routes_.erase(it) : std::next(it);
        }
        for (auto it = closing_.begin(); it != closing_.end();) {
            if (now - it->second < 1000) {
                ++it;
                continue;
            }
            it->first->close();
            it = closing_.erase(it);
        }
    }
    std::vector<std::shared_ptr<SignalRoute>> take_new() override {
        std::vector<std::shared_ptr<SignalRoute>> out;
        out.swap(ready_);
        return out;
    }

private:
    static constexpr std::uint64_t kHoldMs = 5000;
    struct Held {
        std::shared_ptr<SignalSocket> socket;
        std::vector<std::string> texts;
        std::uint64_t since_ms = 0;
    };

    void place(Held& h) {
        bool resume = false;
        std::string token = h.texts.empty() ? std::string() : parse_route_text(h.texts.front(), resume);
        if (!token.empty()) h.texts.erase(h.texts.begin());
        if (resume) {
            const auto it = routes_.find(token);
            if (it != routes_.end()) {
                if (std::shared_ptr<SocketRoute> old = it->second.lock()) {
                    old->adopt(std::move(h.socket), std::move(h.texts));
                    return;
                }
            }
            // Nothing waits for it any more (the player was dropped): he hears so, and the socket closes a moment
            // later, or the bye could be lost with it.
            h.socket->send(route_bye_text());
            closing_.emplace_back(std::move(h.socket), clock_ms());
            return;
        }
        auto route = std::make_shared<SocketRoute>(std::move(h.socket));
        route->set_early(std::move(h.texts));
        if (!token.empty() && routes_.count(token) == 0) {
            route->set_token(token);
            routes_[token] = route;
        }
        ready_.push_back(std::move(route));
    }

    std::unique_ptr<SignalServer> server_;
    std::vector<Held> held_;
    std::vector<std::shared_ptr<SignalRoute>> ready_;
    std::map<std::string, std::weak_ptr<SocketRoute>> routes_;
    std::vector<std::pair<std::shared_ptr<SignalSocket>, std::uint64_t>> closing_;
};

}  // namespace

std::unique_ptr<RouteSource> direct_route_source(std::uint16_t port, std::uint16_t* bound_port) {
    std::unique_ptr<SignalServer> server = SignalServer::listen(port);
    if (!server) return nullptr;
    if (bound_port != nullptr) *bound_port = server->port();
    return std::make_unique<ServerSource>(std::move(server));
}

std::shared_ptr<SignalRoute> direct_route(const std::string& address, std::uint16_t port) {
    // An IPv6 literal goes in brackets in a URL.
    const bool v6 = address.find(':') != std::string::npos && address.front() != '[';
    const std::string host = v6 ? "[" + address + "]" : address;
    const std::string url = "ws://" + host + ":" + std::to_string(port);
    std::shared_ptr<SignalSocket> socket = SignalSocket::connect(url);
    if (!socket) return nullptr;
    return std::make_shared<SocketRoute>(std::move(socket), url);
}

std::string address_host(const std::string& address) {
    if (!address.empty() && address.front() == '[') return address.substr(1, address.find(']') - 1);
    const auto colon = address.rfind(':');
    return colon == std::string::npos ? address : address.substr(0, colon);
}

std::string route_text(const std::string& token, bool resume) {
    sh::json::Value v = sh::json::Value::empty_object();
    v.set("t", sh::json::Value::from_string(resume ? "resume" : "route"));
    v.set("id", sh::json::Value::from_string(token));
    return sh::json::write(v);
}

std::string parse_route_text(const std::string& text, bool& resume) {
    resume = false;
    // Cheap test first: every offer and candidate passes through here.
    if (text.find("\"route\"") == std::string::npos && text.find("\"resume\"") == std::string::npos) return {};
    const Result<sh::json::Value> v = sh::json::parse(text);
    if (!v || !v.value().is_object()) return {};
    const sh::json::Value* t = v.value().find("t");
    const sh::json::Value* id = v.value().find("id");
    if (t == nullptr || !t->is_string() || id == nullptr || !id->is_string()) return {};
    if (t->string() != "route" && t->string() != "resume") return {};
    const std::string& token = id->string();
    if (token.empty() || token.size() > 64) return {};
    for (char c : token) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) return {};
    }
    resume = t->string() == "resume";
    return token;
}

std::string route_bye_text() { return R"({"t":"bye"})"; }

bool is_route_bye(const std::string& text) { return text == route_bye_text(); }

std::string new_route_token() {
    std::uint8_t bytes[16];
    room::random_bytes(bytes);
    return room::hex(bytes);
}

std::string canonical_fingerprint(const std::string& text) {
    std::string out;
    for (char c : text) {
        if (c == ':' || c == ' ' || c == '-') continue;
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

struct NetSession::Impl {
    // A link that has not proved the room key yet: a mesh link, or the successor of a peer's broken link.
    struct Pending {
        std::shared_ptr<PeerLink> link;
        int gen = 0;
        bool challenged = false;
        HostChallenge challenge;
        Hello hello;
        std::uint64_t created_ms = 0;
    };

    struct Peer {
        int index = -1;  // assigned once admitted
        std::shared_ptr<SignalRoute> route;
        std::shared_ptr<PeerLink> link;
        bool admitted = false;
        bool guest = false;  // admitted for the host's mods only
        bool challenged = false;
        HostChallenge challenge;
        Hello hello;
        std::uint64_t created_ms = 0;
        std::uint64_t last_heard_ms = 0;
        std::uint64_t last_ping_ms = 0;
        int ping_ms = -1;  // no answer yet
        std::uint16_t reliable_sequence = 0;
        std::uint16_t unreliable_sequence = 0;
        std::map<std::uint8_t, SequenceWindow> windows;
        PeerInfo info;
        bool gone = false;
        std::uint64_t linger_until = 0;  // a refused peer is kept until its refusal had time to leave

        bool mesh = false;     // a joiner's link to another joiner: states and voice only
        bool offerer = false;  // this side offers: a joiner to the host, the higher index of a mesh pair
        std::string route_id;
        int gen = 0;       // the generation of `link` (signaling texts carry it as "g")
        int max_gen = -1;  // the newest generation made or answered
        std::unique_ptr<Pending> next;
        // Links a successor replaced, still read until the time given: what was already on its way is not lost.
        struct Retired {
            std::shared_ptr<PeerLink> link;
            std::uint64_t until = 0;
            int gen = 0;
        };
        std::vector<Retired> retiring;
        std::uint64_t last_attempt_ms = 0;
        int attempts = 0;             // mesh links tried (the pair is left to the host's relay after a few)
        bool down = false;            // the link broke; its successor is awaited
        bool quit = false;            // a mesh partner said he leaves: no new link to him
        std::uint16_t mesh_mask = 0;  // (host) the joiner's working mesh links, as his MeshLinks said
        std::uint64_t direct_ms = 0;  // (mesh) when a state or voice last came over this link
        std::string last_path;
        // (host) the key this joiner proved when it is not the room's (Connect by address: the open key).
        std::optional<Digest> key;
        int route_resumed = 0;  // the route's resumed() when last seen
        bool any_unreliable = false;
        std::uint16_t newest_unreliable = 0;
        // The reliable messages in the order of their numbers across the links that replace each other: one that
        // came over a newer link before the older ones over an older link waits for them (`held`, with the
        // generation of the link it came over; an empty one is a handshake message the successor took itself).
        bool order_started = false;
        std::uint16_t next_reliable = 0;
        std::map<std::uint16_t, std::pair<int, std::optional<Message>>> held;
        std::uint64_t held_since = 0;
        // The reliable messages sent and not yet known to have come, oldest first: a link that breaks takes what was
        // on its way with it, and the one that replaces it carries them again. Not for mesh links (states only).
        std::deque<std::pair<std::uint16_t, std::vector<std::uint8_t>>> unacked;
        std::size_t unacked_bytes = 0;
        std::uint64_t resume_until = 0;  // the other side's lost messages are awaited until then; 0: not awaited
        std::string mesh_signature;      // (host) the MeshPeers last sent to him
    };

    const Digest& key_of(const Peer& p) const { return p.key ? *p.key : key; }

    bool hosting = false;
    bool active = false;
    int local_index = -1;
    Digest key{};
    std::string lobby_id;
    LocalInfo local;
    IceSettings ice;
    NetemSettings netem;
    std::unique_ptr<RouteSource> source;
    std::vector<std::unique_ptr<Peer>> peers;
    std::vector<NetEvent> events;
    std::uint64_t now = 0;
    std::uint64_t sent = 0;
    std::uint64_t received = 0;
    std::uint64_t relayed = 0;
    std::uint64_t spared = 0;
    std::function<Admission(const Hello&)>* admit = nullptr;
    std::function<bool(const Hello&)>* admit_for_mods = nullptr;
    std::function<bool(const Hello&, const std::string&)>* banned = nullptr;
    std::function<std::shared_ptr<SignalRoute>(const std::string&)>* mesh_route = nullptr;
    std::optional<MeshPeers> mesh_peers;  // (joiner) the host's newest, applied after the peers' loop
    int sent_mask = -1;                   // (joiner) the MeshLinks last sent
    std::function<Digest(const std::string&)>* key_for_lobby = nullptr;
    std::optional<Digest>* open_key = nullptr;
    std::optional<Digest>* open_password_key = nullptr;
    std::string* password_salt = nullptr;
    // (host) wrong room keys by the address of a direct route.
    struct WrongKeys {
        int count = 0;
        std::uint64_t first_ms = 0;
        std::uint64_t locked_until = 0;
    };
    std::map<std::string, WrongKeys> wrong_keys;

    bool address_locked(const std::string& address) {
        if (address.empty()) return false;
        const auto it = wrong_keys.find(address);
        return it != wrong_keys.end() && it->second.locked_until > now;
    }
    void count_wrong_key(const std::string& address) {
        if (address.empty()) return;
        if (wrong_keys.size() > 4096) wrong_keys.clear();  // a flood of addresses forgets the old ones
        WrongKeys& w = wrong_keys[address];
        if (w.count == 0 || now - w.first_ms > NetSession::kWrongKeyWindowMs) {
            w.count = 0;
            w.first_ms = now;
        }
        if (++w.count >= NetSession::kWrongKeyLimit) {
            w.locked_until = now + NetSession::kWrongKeyLockMs;
            w.count = 0;
        }
    }

    std::shared_ptr<PeerLink> make_link(const std::shared_ptr<SignalRoute>& route, bool offerer, int gen = 0,
                                        const IceSettings* own_ice = nullptr) {
        // The link's thread hands texts to a queue the frame sends; a route is not thread-safe.
        auto outbox = std::make_shared<std::pair<std::mutex, std::vector<std::string>>>();
        outboxes.emplace_back(route, outbox);
        return PeerLink::create(
            own_ice != nullptr ? *own_ice : ice, offerer,
            [outbox, gen](std::string text) {
                std::lock_guard<std::mutex> lock(outbox->first);
                if (outbox->second.size() < 512) outbox->second.push_back(with_generation(text, gen));
            },
            netem);
    }
    std::vector<std::pair<std::weak_ptr<SignalRoute>, std::shared_ptr<std::pair<std::mutex, std::vector<std::string>>>>>
        outboxes;

    void flush_outboxes() {
        for (auto it = outboxes.begin(); it != outboxes.end();) {
            std::shared_ptr<SignalRoute> route = it->first.lock();
            if (!route) {
                it = outboxes.erase(it);
                continue;
            }
            std::vector<std::string> texts;
            {
                std::lock_guard<std::mutex> lock(it->second->first);
                texts.swap(it->second->second);
            }
            for (const std::string& t : texts) route->send(t);
            ++it;
        }
    }

    bool send_on(PeerLink* link, Peer& p, const Body& body, std::uint32_t tick) {
        if (link == nullptr) return false;
        Message m;
        const MessageType type = type_of(body);
        const bool unrel = unreliable(type);
        const bool numbered = type != MessageType::LinkResume;  // outside the order it restores
        m.sequence = !numbered ? 0 : unrel ? p.unreliable_sequence : p.reliable_sequence;
        m.tick = tick;
        m.body = body;
        std::vector<std::uint8_t> bytes = encode(m);
        const std::size_t limit = unrel ? kMaxUnreliableMessage : kMaxReliableMessage;
        if (bytes.size() > limit) {
            // No number is spent on it: the other side would wait for one that never comes.
            link_event(p, std::string("a message too large to send: ") + type_name(type) + ", " +
                              std::to_string(bytes.size()) + " bytes of " + std::to_string(limit));
            return false;
        }
        if (numbered) ++(unrel ? p.unreliable_sequence : p.reliable_sequence);
        sent += bytes.size();
        count_kind(sent_kinds, type, bytes.size());
        const bool went = link->send(!unrel, bytes);
        if (unrel || !numbered || p.mesh || !p.admitted || link != p.link.get()) return went;
        p.unacked_bytes += bytes.size();
        p.unacked.emplace_back(m.sequence, std::move(bytes));
        while (p.unacked.size() > kMaxUnacked || p.unacked_bytes > kMaxUnackedBytes) drop_oldest_unacked(p);
        return true;  // over a broken link: its successor carries it
    }

    static void drop_oldest_unacked(Peer& p) {
        p.unacked_bytes -= p.unacked.front().second.size();
        p.unacked.pop_front();
    }
    // The other side has every reliable message before `next`.
    static void acknowledged(Peer& p, std::uint16_t next) {
        if (static_cast<std::int16_t>(static_cast<std::uint16_t>(p.reliable_sequence - next)) < 0) return;
        while (!p.unacked.empty() &&
               static_cast<std::int16_t>(static_cast<std::uint16_t>(p.unacked.front().first - next)) < 0) {
            drop_oldest_unacked(p);
        }
    }
    void link_resume(Peer& p, const LinkResume& m) {
        if (p.mesh || !p.admitted) return;
        if (m.done) {
            p.resume_until = 0;
            release_held(p);
            return;
        }
        acknowledged(p, m.next);
        if (!p.unacked.empty()) {
            link_event(p, std::to_string(p.unacked.size()) + " reliable message(s) sent again");
        }
        for (const auto& [sequence, bytes] : p.unacked) {
            sent += bytes.size();
            p.link->send(true, bytes);
        }
        send_raw(p, LinkResume{p.next_reliable, true}, 0);
    }
    bool send_raw(Peer& p, const Body& body, std::uint32_t tick) { return send_on(p.link.get(), p, body, tick); }

    std::array<NetSession::KindCount, NetSession::kKindSlots> sent_kinds{};
    std::array<NetSession::KindCount, NetSession::kKindSlots> received_kinds{};
    static void count_kind(std::array<NetSession::KindCount, NetSession::kKindSlots>& kinds, MessageType type,
                           std::size_t bytes) {
        NetSession::KindCount& k = kinds[static_cast<std::size_t>(type) % NetSession::kKindSlots];
        ++k.count;
        k.bytes += bytes;
    }
    // The unreliable channel numbers its messages per link: a jump forward counts the skipped ones as lost, one that
    // comes late (out of order) takes its loss back.
    static void count_unreliable(Peer& p, std::uint16_t sequence) {
        ++p.info.unreliable_got;
        if (!p.any_unreliable) {
            p.any_unreliable = true;
            p.newest_unreliable = sequence;
            return;
        }
        const auto ahead = static_cast<std::uint16_t>(sequence - p.newest_unreliable);
        if (ahead != 0 && ahead < 0x8000) {
            p.info.unreliable_lost += ahead - 1u;
            p.newest_unreliable = sequence;
        } else if (ahead != 0 && p.info.unreliable_lost > 0) {
            --p.info.unreliable_lost;
        }
    }

    void link_event(const Peer& p, const std::string& text) {
        NetEvent e;
        e.kind = NetEvent::Kind::Link;
        e.peer = p.index;
        e.text = (p.mesh ? "mesh link: " : "link: ") + text;
        events.push_back(std::move(e));
    }

    bool route_alive(const Peer& p) const { return p.route && p.route->alive(); }

    void fail_peer(Peer& p, NetEvent::Kind kind, const std::string& why, LeaveReason leave = LeaveReason::Error) {
        if (p.gone) return;
        p.gone = true;
        const std::uint64_t silent = now > p.last_heard_ms ? now - p.last_heard_ms : 0;
        // What both ends need to tell a network that went from a game that stopped: the state of each way to him.
        static constexpr const char* kStates[] = {"connecting", "open", "closed", "failed"};
        char detail[192];
        std::snprintf(detail, sizeof(detail), "; last heard %.1f s ago, link %s, signaling %s, path %s",
                      static_cast<double>(silent) / 1000.0,
                      p.link ? kStates[static_cast<int>(p.link->state())] : "none", route_alive(p) ? "alive" : "closed",
                      p.info.path.empty() ? "none" : p.info.path.c_str());
        if (p.link) p.link->close();
        if (p.next) p.next->link->close();
        if (p.admitted || !hosting) {
            NetEvent e;
            e.kind = kind;
            e.peer = p.index;
            e.text = why + detail;
            e.leave = leave;
            e.silent_ms = silent;
            events.push_back(std::move(e));
        }
    }

    // A mesh link that stops is no event of the session: the pair's states go through the host again.
    void mesh_down(Peer& p, const std::string& why) {
        if (p.link) p.link->close();
        p.link.reset();
        if (!p.down && p.admitted) link_event(p, "lost (" + why + "), the host relays this pair");
        p.down = true;
    }

    void refuse(Peer& p, RefuseReason reason, const std::string& detail) {
        send_raw(p, Refuse{reason, detail}, 0);
        p.gone = true;
        p.linger_until = now + 1500;
    }

    void on_host_message(Peer& p, Message& m) {
        if (!p.admitted) {
            Hello* hello = std::get_if<Hello>(&m.body);
            if (hello == nullptr || !p.challenged) {
                refuse(p, RefuseReason::Malformed, "expected hello");
                return;
            }
            if (hello->protocol != kProtocolVersion) {
                refuse(p, RefuseReason::ProtocolMismatch, "protocol " + std::to_string(kProtocolVersion));
                return;
            }
            const Digest expected = room::mac(key, kClientLabel, handshake_transcript(p.challenge, *hello));
            const std::string address = p.route ? p.route->address() : std::string();
            const std::string from = net::address_host(address);
            if (address_locked(from)) {
                refuse(p, RefuseReason::BadKey, "too many wrong codes from this address");
                return;
            }
            if (!room::same(expected, hello->mac)) {
                // Only a direct route may skip the code: the master's routes were opened with it.
                const auto matches = [&](const std::optional<Digest>* k) {
                    return !address.empty() && k != nullptr && k->has_value() &&
                           room::same(room::mac(**k, kClientLabel, handshake_transcript(p.challenge, *hello)),
                                      hello->mac);
                };
                if (matches(open_key) && open_password_key != nullptr && open_password_key->has_value()) {
                    refuse(p, RefuseReason::PasswordRequired, password_salt != nullptr ? *password_salt : "");
                    return;
                }
                if (matches(open_password_key)) {
                    p.key = **open_password_key;
                } else if (matches(open_key) && (open_password_key == nullptr || !open_password_key->has_value())) {
                    p.key = **open_key;
                } else {
                    count_wrong_key(from);
                    refuse(p, RefuseReason::BadKey, "");
                    return;
                }
            }
            // The certificate DTLS verified must be the one the joiner vouched for with the key.
            if (canonical_fingerprint(hello->client_fingerprint) != canonical_fingerprint(p.link->remote_fingerprint())) {
                refuse(p, RefuseReason::BadKey, "certificate");
                return;
            }
            if (hello->game_version != local.game_version) {
                refuse(p, RefuseReason::VersionMismatch, local.game_version);
                return;
            }
            if (hello->data_hash != local.data_hash) {
                refuse(p, RefuseReason::DataMismatch, "");
                return;
            }
            if (banned != nullptr && *banned && (*banned)(*hello, address)) {
                refuse(p, RefuseReason::Banned, "");
                return;
            }
            if (hello->mods != local.mods) {
                if (admit_for_mods == nullptr || !*admit_for_mods || !(*admit_for_mods)(*hello)) {
                    refuse(p, RefuseReason::ModsMismatch, "");
                    return;
                }
                p.index = next_guest_index();
                p.admitted = true;
                p.guest = true;
                p.hello = *hello;
                p.info.index = p.index;
                p.info.name = hello->player_name;
                p.info.platform = hello->platform;
                send_raw(p, welcome_for(p, *hello, 0, {}, true), 0);
                NetEvent e;
                e.kind = NetEvent::Kind::Guest;
                e.peer = p.index;
                e.message.body = *hello;
                events.push_back(std::move(e));
                return;
            }
            Admission a;
            if (admit != nullptr && *admit) {
                a = (*admit)(*hello);
            } else {
                a.index = next_index();
                a.character = hello->character;
            }
            if (a.refuse) {
                refuse(p, a.refuse->reason, a.refuse->detail);
                return;
            }
            p.index = a.index;
            p.admitted = true;
            p.hello = *hello;
            p.info.index = a.index;
            p.info.name = hello->player_name;
            p.info.character = a.character;
            p.info.platform = hello->platform;
            p.info.player_id = hello->player_id;
            p.info.address = address;
            send_raw(p, welcome_for(p, *hello, a.index, a.character, false), 0);
            NetEvent e;
            e.kind = NetEvent::Kind::Joined;
            e.peer = p.index;
            e.message.body = *hello;
            events.push_back(std::move(e));
            return;
        }
        deliver(p, m);
    }

    Welcome welcome_for(const Peer& p, const Hello& hello, int index, const std::string& character, bool mods_only) {
        Welcome w;
        w.player_index = static_cast<std::uint8_t>(index);
        w.max_players = static_cast<std::uint8_t>(kMaxPlayers);
        w.character = character;
        w.mods_only = mods_only;
        w.mac = room::mac(key_of(p), kHostLabel, welcome_transcript(p.challenge, hello, w));
        return w;
    }

    static std::vector<std::uint8_t> welcome_transcript(const HostChallenge& challenge, const Hello& hello,
                                                        const Welcome& w) {
        std::vector<std::uint8_t> transcript = handshake_transcript(challenge, hello);
        transcript.push_back(w.player_index);
        transcript.push_back(w.mods_only ? 1 : 0);
        return transcript;
    }

    Hello own_hello() const {
        Hello h;
        h.protocol = kProtocolVersion;
        h.game_version = local.game_version;
        h.data_hash = local.data_hash;
        h.player_name = local.player_name;
        h.character = local.character;
        h.platform = local.platform;
        h.player_id = local.player_id;
        h.mods = local.mods;
        return h;
    }

    void on_join_message(Peer& p, Message& m) {
        if (!p.admitted) {
            if (auto* challenge = std::get_if<HostChallenge>(&m.body)) {
                if (p.challenged) return;
                p.challenged = true;
                p.challenge = *challenge;
                if (canonical_fingerprint(challenge->host_fingerprint) !=
                    canonical_fingerprint(p.link->remote_fingerprint())) {
                    fail_peer(p, NetEvent::Kind::Failed, "certificate");
                    return;
                }
                lobby_id = challenge->lobby_id;
                if (key_for_lobby != nullptr && *key_for_lobby) key = (*key_for_lobby)(lobby_id);
                Hello h = own_hello();
                room::random_bytes(h.client_nonce);
                h.client_fingerprint = p.link->local_fingerprint();
                h.mac = room::mac(key, kClientLabel, handshake_transcript(p.challenge, h));
                p.hello = h;
                send_raw(p, h, 0);
                return;
            }
            if (auto* welcome = std::get_if<Welcome>(&m.body)) {
                if (!p.challenged) return;
                if (!room::same(room::mac(key, kHostLabel, welcome_transcript(p.challenge, p.hello, *welcome)),
                                welcome->mac)) {
                    fail_peer(p, NetEvent::Kind::Failed, "host failed the key");
                    return;
                }
                p.admitted = true;
                p.index = 0;
                p.info.index = 0;
                local_index = welcome->mods_only ? -1 : welcome->player_index;
                NetEvent e;
                e.kind = NetEvent::Kind::Joined;
                e.peer = 0;
                e.message.body = *welcome;
                events.push_back(std::move(e));
                return;
            }
            if (auto* r = std::get_if<Refuse>(&m.body)) {
                p.gone = true;
                NetEvent e;
                e.kind = NetEvent::Kind::Refused;
                e.peer = 0;
                e.reason = r->reason;
                e.text = r->detail;
                events.push_back(std::move(e));
                return;
            }
            return;
        }
        deliver(p, m);
    }

    // ---- links made again, and the mesh ----

    // Mesh MACs have labels of their own and cover both players' indices: a mesh handshake never stands for one with
    // the host, nor for another pair's.
    std::vector<std::uint8_t> pair_transcript(const Peer& p, const Pending& c) const {
        std::vector<std::uint8_t> t = handshake_transcript(c.challenge, c.hello);
        if (p.mesh) {
            t.push_back(static_cast<std::uint8_t>(p.offerer ? p.index : local_index));
            t.push_back(static_cast<std::uint8_t>(p.offerer ? local_index : p.index));
        }
        return t;
    }
    std::vector<std::uint8_t> pair_welcome_transcript(const Peer& p, const Pending& c, const Welcome& w) const {
        std::vector<std::uint8_t> t = pair_transcript(p, c);
        t.push_back(w.player_index);
        t.push_back(w.mods_only ? 1 : 0);
        return t;
    }
    static std::string_view client_label(const Peer& p) { return p.mesh ? kMeshClientLabel : kClientLabel; }
    static std::string_view host_label(const Peer& p) { return p.mesh ? kMeshHostLabel : kHostLabel; }

    void start_attempt(Peer& p, const IceSettings* own_ice = nullptr) {
        auto c = std::make_unique<Pending>();
        c->gen = ++p.max_gen;
        c->link = make_link(p.route, true, c->gen, own_ice);
        c->created_ms = now;
        if (!c->link) return;
        if (p.next) p.next->link->close();
        p.next = std::move(c);
        p.last_attempt_ms = now;
        ++p.attempts;
        if (p.admitted) link_event(p, "making it again (attempt " + std::to_string(p.next->gen) + ")");
    }

    void abandon(Peer& p, const std::string& why) {
        if (!p.next) return;
        link_event(p, "attempt " + std::to_string(p.next->gen) + " failed: " + why);
        p.next->link->close();
        p.next.reset();
    }

    // The successor proved the key: it carries everything from now on.
    void adopt(Peer& p) {
        const bool first = !p.admitted;
        // What the old link still carries is up to a one-way trip behind: on a slow network it is read that much
        // longer, so the reliable messages already on their way are not lost with it.
        const std::uint64_t retire = std::max<std::uint64_t>(kRetireMs, p.ping_ms > 0 ? p.ping_ms + 1000u : 0u);
        if (p.link) p.retiring.push_back({p.link, now + retire, p.gen});
        p.link = std::move(p.next->link);
        p.gen = p.next->gen;
        p.next.reset();
        p.down = false;
        p.admitted = true;
        p.last_heard_ms = now;
        p.last_ping_ms = 0;
        p.last_path.clear();
        p.info.path.clear();
        p.attempts = 0;
        link_event(p, first ? "up" : "made again");
        if (!p.mesh) {
            p.resume_until = now + kResumeMs + 2u * static_cast<std::uint64_t>(std::max(p.ping_ms, 0));
            send_raw(p, LinkResume{p.next_reliable, false}, 0);
        }
    }

    void pending_message(Peer& p, const Message& m, std::uint32_t tick) {
        Pending& c = *p.next;
        if (p.offerer) {
            if (const auto* ch = std::get_if<HostChallenge>(&m.body)) {
                if (c.challenged) return;
                c.challenged = true;
                c.challenge = *ch;
                if (ch->protocol != kProtocolVersion || canonical_fingerprint(ch->host_fingerprint) !=
                                                            canonical_fingerprint(c.link->remote_fingerprint())) {
                    abandon(p, "certificate");
                    return;
                }
                c.hello = own_hello();
                room::random_bytes(c.hello.client_nonce);
                c.hello.client_fingerprint = c.link->local_fingerprint();
                c.hello.mac = room::mac(key_of(p), client_label(p), pair_transcript(p, c));
                send_on(c.link.get(), p, c.hello, tick);
                return;
            }
            if (const auto* w = std::get_if<Welcome>(&m.body)) {
                if (!c.challenged) return;
                if (!room::same(room::mac(key_of(p), host_label(p), pair_welcome_transcript(p, c, *w)), w->mac)) {
                    abandon(p, "the key");
                    return;
                }
                const bool index_ok = p.mesh ? w->player_index == p.index
                                             : (w->mods_only ? local_index < 0 : w->player_index == local_index);
                if (!index_ok) {
                    abandon(p, "player index");
                    return;
                }
                adopt(p);
            }
            return;
        }
        const auto* hello = std::get_if<Hello>(&m.body);
        if (hello == nullptr || !c.challenged) return;
        c.hello = *hello;
        if (hello->protocol != kProtocolVersion ||
            !room::same(room::mac(key_of(p), client_label(p), pair_transcript(p, c)), hello->mac) ||
            canonical_fingerprint(hello->client_fingerprint) != canonical_fingerprint(c.link->remote_fingerprint()) ||
            (!p.mesh && hello->player_name != p.hello.player_name)) {
            abandon(p, "the key");
            return;
        }
        Welcome w;
        w.player_index = static_cast<std::uint8_t>(p.mesh ? local_index : (p.guest ? 0 : p.index));
        w.max_players = static_cast<std::uint8_t>(kMaxPlayers);
        w.character = p.mesh ? local.character : p.info.character;
        w.mods_only = !p.mesh && p.guest;
        w.mac = room::mac(key_of(p), host_label(p), pair_welcome_transcript(p, c, w));
        send_on(c.link.get(), p, w, tick);
        adopt(p);
    }

    void pending_frame(Peer& p, std::uint32_t tick) {
        const PeerLink::State state = p.next->link->state();
        if (state == PeerLink::State::Failed || state == PeerLink::State::Closed) {
            abandon(p, "no connection");
            return;
        }
        if (now - p.next->created_ms > kHandshakeMs) {
            abandon(p, "no answer");
            return;
        }
        if (state != PeerLink::State::Open) return;
        if (!p.offerer && !p.next->challenged) {
            Pending& c = *p.next;
            c.challenged = true;
            c.challenge.protocol = kProtocolVersion;
            c.challenge.game_version = local.game_version;
            c.challenge.lobby_id = lobby_id;
            room::random_bytes(c.challenge.host_nonce);
            c.challenge.host_fingerprint = c.link->local_fingerprint();
            send_on(c.link.get(), p, c.challenge, tick);
        }
        const std::shared_ptr<PeerLink> link = p.next->link;
        for (LinkMessage& lm : link->take()) {
            received += lm.bytes.size();
            Result<Message> decoded = decode(lm.bytes, lm.reliable ? kMaxReliableMessage : kMaxUnreliableMessage);
            if (!decoded || lm.reliable == unreliable(type_of(decoded.value().body))) continue;
            const std::uint16_t sequence = decoded.value().sequence;
            if (p.next && p.next->link == link) {
                const int gen = p.next->gen;
                pending_message(p, decoded.value(), tick);
                if (lm.reliable) reliable_in(p, sequence, std::nullopt, gen);
            } else if (p.link == link) {
                // Adopted within this batch: what follows the Welcome is the game's.
                p.last_heard_ms = now;
                if (lm.reliable) {
                    reliable_in(p, sequence, std::move(decoded.value()), p.gen);
                } else {
                    take_message(p, decoded.value());
                }
                if (p.gone) return;
            }
        }
    }

    // Signaling texts to the link of their generation; a newer offer makes a successor (the other side renews).
    void route_signals(Peer& p) {
        if (!p.route) return;
        p.route->update();
        for (const std::string& text : p.route->take()) {
            bool offer = false;
            const int gen = signal_generation(text, offer);
            if (gen < 0) continue;
            if (p.next && gen == p.next->gen) {
                p.next->link->signal_in(text);
            } else if (p.link && gen == p.gen) {
                p.link->signal_in(text);
            } else if (offer && !p.offerer && gen > p.max_gen && (p.mesh || p.admitted)) {
                if (p.next) p.next->link->close();
                auto c = std::make_unique<Pending>();
                c->gen = gen;
                c->link = make_link(p.route, false, gen);
                c->created_ms = now;
                p.max_gen = gen;
                if (!c->link) continue;
                p.next = std::move(c);
                p.next->link->signal_in(text);
            }
        }
    }

    // Whether a link older than generation `gen` still works: what was sent over it before may still come. The
    // current link counts for a successor still in its handshake: the other side keeps sending over the current
    // link after its challenge went over the successor, and those messages may arrive after the challenge.
    static bool older_may_come(const Peer& p, int gen) {
        for (const Peer::Retired& r : p.retiring) {
            if (r.gen < gen && r.link->state() == PeerLink::State::Open) return true;
        }
        return p.link && p.gen < gen && p.link->state() == PeerLink::State::Open;
    }

    // The other side has yet to send again what a broken link lost.
    bool resuming(const Peer& p) const { return !p.mesh && p.admitted && (p.down || now < p.resume_until); }

    // A reliable message (or, without `m`, a handshake message a successor took itself) that came over the link of
    // generation `gen`, in its place among the others: taken at once when it is the next, or when nothing older can
    // come any more; held otherwise.
    void reliable_in(Peer& p, std::uint16_t sequence, std::optional<Message> m, int gen) {
        if (m) {
            if (const auto* resume = std::get_if<LinkResume>(&m->body)) {
                // One that comes late over a link replaced since asks for nothing any more.
                if (gen == p.gen) link_resume(p, *resume);
                return;
            }
        }
        if (!p.order_started) {
            p.order_started = true;
            p.next_reliable = sequence;
        }
        const auto ahead = static_cast<std::int16_t>(static_cast<std::uint16_t>(sequence - p.next_reliable));
        if (ahead < 0) return;  // taken before (or given up on)
        // A handshake message never ends a wait: what a broken link lost before it comes once the new link is up.
        if (ahead > 0 && (!m || older_may_come(p, gen) || resuming(p))) {
            if (m && !holds_message(p)) p.held_since = now;
            p.held.emplace(sequence, std::make_pair(gen, std::move(m)));
            return;
        }
        p.next_reliable = static_cast<std::uint16_t>(sequence + 1);
        std::erase_if(p.held, [&](const auto& h) {
            return static_cast<std::int16_t>(static_cast<std::uint16_t>(h.first - p.next_reliable)) < 0;
        });
        if (m) take_message(p, *m);
        release_held(p);
    }

    static bool holds_message(const Peer& p) {
        return std::any_of(p.held.begin(), p.held.end(), [](const auto& h) { return h.second.second.has_value(); });
    }

    // The held messages whose turn came; after kHoldMs, or once the replaced link is gone, the gap is given up.
    void release_held(Peer& p) {
        while (!p.held.empty() && !p.gone) {
            auto it = p.held.find(p.next_reliable);
            if (it == p.held.end()) {
                if (!holds_message(p)) return;  // only handshake numbers: nothing waits for the gap
                // The gap can only come over a link older than those of the held messages (each link keeps order).
                int oldest = p.held.begin()->second.first;
                for (const auto& [sequence, held] : p.held) oldest = std::min(oldest, held.first);
                if (resuming(p) || (older_may_come(p, oldest) && now - p.held_since < kHoldMs)) return;
                it = p.held.begin();
                for (auto k = p.held.begin(); k != p.held.end(); ++k) {
                    if (static_cast<std::uint16_t>(k->first - p.next_reliable) <
                        static_cast<std::uint16_t>(it->first - p.next_reliable)) {
                        it = k;
                    }
                }
            }
            std::optional<Message> m = std::move(it->second.second);
            p.next_reliable = static_cast<std::uint16_t>(it->first + 1);
            p.held.erase(it);
            p.held_since = now;
            if (m) take_message(p, *m);
        }
    }

    // Messages of a link to the game; false with `error` when one did not decode (the peer's fault, not the net's).
    bool read_link(Peer& p, PeerLink& link, int gen, std::string& error) {
        for (LinkMessage& lm : link.take()) {
            received += lm.bytes.size();
            p.last_heard_ms = now;
            Result<Message> decoded = decode(lm.bytes, lm.reliable ? kMaxReliableMessage : kMaxUnreliableMessage);
            if (!decoded) {
                error = decoded.error();
                return false;
            }
            if (lm.reliable == unreliable(type_of(decoded.value().body))) {
                continue;  // a message on the other channel than its type's is ignored
            }
            count_kind(received_kinds, type_of(decoded.value().body), lm.bytes.size());
            if (!lm.reliable) {
                count_unreliable(p, decoded.value().sequence);
                take_message(p, decoded.value());
            } else {
                const std::uint16_t sequence = decoded.value().sequence;
                reliable_in(p, sequence, std::move(decoded.value()), gen);
            }
            if (p.gone) return true;
        }
        return true;
    }

    void take_message(Peer& p, Message& m) {
        if (p.mesh) {
            mesh_message(p, m);
        } else if (hosting) {
            on_host_message(p, m);
        } else {
            on_join_message(p, m);
        }
    }

    void read_retiring(Peer& p) {
        for (auto it = p.retiring.begin(); it != p.retiring.end();) {
            if (now >= it->until) {
                it->link->close();
                it = p.retiring.erase(it);
                continue;
            }
            std::string error;
            read_link(p, *it->link, it->gen, error);
            if (p.gone) return;
            ++it;
        }
    }

    void mesh_message(Peer& p, Message& m) {
        const MessageType type = type_of(m.body);
        if (type == MessageType::Leave) {
            p.quit = true;
            mesh_down(p, "left");
            return;
        }
        // The world is the host's: another joiner's word about it is not taken.
        if (type != MessageType::PlayerState && type != MessageType::Voice && type != MessageType::Ping &&
            type != MessageType::Pong && type != MessageType::CameraView && type != MessageType::CameraCut) {
            return;
        }
        if (type == MessageType::PlayerState || type == MessageType::Voice) p.direct_ms = now;
        deliver(p, m);
    }

    void mesh_frame(Peer& p, std::uint32_t tick) {
        if (p.next) pending_frame(p, tick);
        if (p.gone) return;
        read_retiring(p);
        if (p.gone) return;
        release_held(p);
        if (p.gone) return;
        if (p.link) {
            const PeerLink::State state = p.link->state();
            if (state == PeerLink::State::Failed || state == PeerLink::State::Closed) {
                mesh_down(p, state == PeerLink::State::Failed ? "connection failed" : "closed");
            } else if (state == PeerLink::State::Open) {
                refresh_path(p);
                std::string error;
                if (!read_link(p, *p.link, p.gen, error)) mesh_down(p, error);
            }
        }
        if (p.link && !p.down) {
            if (now - p.last_ping_ms >= kPingEveryMs) {
                p.last_ping_ms = now;
                send_raw(p, Ping{static_cast<std::uint32_t>(now), p.next_reliable}, tick);
            }
            if (now - p.last_heard_ms > kSilenceMs) mesh_down(p, "silent");
        }
        const bool wanted = !p.link || p.down || now - p.last_heard_ms >= kRenewAfterMs;
        if (p.offerer && wanted && !p.next && !p.quit && route_alive(p) && p.attempts < kMeshAttempts &&
            (p.attempts == 0 || now - p.last_attempt_ms >= kMeshRetryMs)) {
            start_attempt(p);
        }
    }

    void refresh_path(Peer& p) {
        if (!p.info.path.empty() && (now / 1000) % 5 != 0) return;
        p.info.path = p.link->path();
        if (p.admitted && !p.info.path.empty() && p.info.path != p.last_path) {
            p.last_path = p.info.path;
            link_event(p, "path " + p.info.path);
        }
    }

    // (Joiner) the host named the players' master ids: a link to every other joiner, and none to who is gone.
    void apply_mesh(const MeshPeers& m) {
        if (mesh_route == nullptr || !*mesh_route || local_index < 1) return;
        std::map<int, std::string> want;
        for (const MeshPeer& e : m.peers) {
            if (e.index != local_index && e.index != 0) want[e.index] = e.id;
        }
        for (auto& q : peers) {
            if (!q->mesh || q->gone) continue;
            const auto it = want.find(q->index);
            if (it != want.end() && it->second == q->route_id) {
                want.erase(it);
                continue;
            }
            if (q->link) q->link->close();
            if (q->next) q->next->link->close();
            q->gone = true;
        }
        for (const auto& [index, id] : want) {
            std::shared_ptr<SignalRoute> route = (*mesh_route)(id);
            if (!route) continue;
            auto q = std::make_unique<Peer>();
            q->mesh = true;
            q->index = index;
            q->info.index = index;
            q->info.mesh = true;
            q->route = std::move(route);
            q->route_id = id;
            q->offerer = local_index > index;
            q->created_ms = now;
            q->last_heard_ms = now;
            peers.push_back(std::move(q));
        }
    }

    // (Host) every player's master id to every player, when they changed.
    void announce_mesh(std::uint32_t tick) {
        MeshPeers m;
        std::string signature;
        for (const auto& p : peers) {
            if (!p->admitted || p->gone || p->guest || !p->route) continue;
            const std::string id = p->route->id();
            if (id.empty()) continue;
            m.peers.push_back({static_cast<std::uint8_t>(p->index), id});
            signature += std::to_string(p->index) + "=" + id + ";";
        }
        for (auto& p : peers) {
            if (!p->admitted || p->gone || p->guest || !p->route || p->route->id().empty()) continue;
            if (p->mesh_signature != signature && send_raw(*p, m, tick)) p->mesh_signature = signature;
        }
    }

    // (Joiner) which partners' states come over a working mesh link, for the host to stop relaying them.
    void report_mesh(std::uint32_t tick) {
        if (hosting || local_index < 1) return;
        int mask = 0;
        for (const auto& p : peers) {
            if (p->mesh && !p->gone && p->admitted && !p->down && p->link && now - p->last_heard_ms < kMeshFreshMs) {
                mask |= 1 << p->index;
            }
        }
        if (mask == sent_mask || (sent_mask < 0 && mask == 0)) return;
        if (Peer* host = find(0);
            host != nullptr && send_raw(*host, MeshLinks{static_cast<std::uint16_t>(mask)}, tick)) {
            sent_mask = mask;
        }
    }

    // A partner's state or voice the host relays while it also comes directly: the direct one is newer.
    bool relayed_duplicate(const Body& body) const {
        int player = -1;
        if (const auto* s = std::get_if<PlayerState>(&body)) player = s->player;
        if (const auto* v = std::get_if<Voice>(&body)) player = v->player;
        if (const auto* c = std::get_if<CameraView>(&body)) player = c->player;
        if (const auto* c = std::get_if<CameraCut>(&body)) player = c->view.player;
        if (player < 0) return false;
        for (const auto& p : peers) {
            if (p->mesh && !p->gone && !p->down && p->index == player && p->direct_ms != 0 &&
                now - p->direct_ms < kDirectFreshMs) {
                return true;
            }
        }
        return false;
    }

    void deliver(Peer& p, Message& m) {
        const MessageType type = type_of(m.body);
        if (unreliable(type) && !p.windows[static_cast<std::uint8_t>(type)].accept(m.sequence)) {
            return;  // older than one already taken
        }
        if (auto* ping = std::get_if<Ping>(&m.body)) {
            acknowledged(p, ping->received);
            send_raw(p, Pong{ping->sent_ms}, 0);
            return;
        }
        if (auto* pong = std::get_if<Pong>(&m.body)) {
            const auto now32 = static_cast<std::uint32_t>(now);
            p.ping_ms = static_cast<int>(std::min<std::uint32_t>(now32 - pong->sent_ms, 60000));
            p.info.ping_ms = p.ping_ms;
            return;
        }
        if (auto* leave = std::get_if<Leave>(&m.body)) {
            fail_peer(p, NetEvent::Kind::Left, "left", leave->reason);
            return;
        }
        // A guest has no place in the game: anything but asking for a mod ends him.
        if (hosting && p.guest && type != MessageType::ModRequest) {
            send_raw(p, Leave{LeaveReason::Error}, 0);
            fail_peer(p, NetEvent::Kind::Left, std::string("guest sent ") + type_name(type), LeaveReason::Error);
            return;
        }
        if (auto* links = std::get_if<MeshLinks>(&m.body)) {
            if (hosting) p.mesh_mask = links->players;
            return;
        }
        if (auto* mesh = std::get_if<MeshPeers>(&m.body)) {
            if (!hosting && !p.mesh) mesh_peers = std::move(*mesh);
            return;
        }
        if (!hosting && !p.mesh && relayed_duplicate(m.body)) return;
        NetEvent e;
        e.kind = NetEvent::Kind::Message;
        e.peer = p.index;
        e.message = std::move(m);
        events.push_back(std::move(e));
    }

    int next_index() const {
        for (int i = 1; i < kMaxPlayers; ++i) {
            bool used = false;
            for (const auto& p : peers) used = used || (!p->mesh && p->admitted && !p->gone && p->index == i);
            if (!used) return i;
        }
        return -1;
    }

    // Guests count from kMaxPlayers up, so they never take a player's index.
    int next_guest_index() const {
        for (int i = kMaxPlayers;; ++i) {
            bool used = false;
            for (const auto& p : peers) used = used || (p->admitted && p->index == i);
            if (!used) return i;
        }
    }

    Peer* find(int index, bool mesh = false) {
        for (auto& p : peers) {
            if (p->admitted && !p->gone && p->mesh == mesh && p->index == index) return p.get();
        }
        return nullptr;
    }
};

NetSession::NetSession() : impl_(std::make_unique<Impl>()) {
    impl_->admit = &admit;
    impl_->admit_for_mods = &admit_for_mods;
    impl_->banned = &banned;
    impl_->mesh_route = &mesh_route;
    impl_->key_for_lobby = &key_for_lobby;
    impl_->open_key = &open_key;
    impl_->open_password_key = &open_password_key;
    impl_->password_salt = &password_salt;
}
NetSession::~NetSession() { close(); }

Result<void> NetSession::host(std::unique_ptr<RouteSource> source, const Digest& room_key,
                              const std::string& lobby_id, const LocalInfo& local, const IceSettings& ice,
                              NetemSettings netem) {
    if (!transport_available()) return Result<void>::fail("this build has no network transport");
    if (!source) return Result<void>::fail("no way for joiners to reach this game");
    close();
    impl_->hosting = true;
    impl_->active = true;
    impl_->local_index = 0;
    impl_->key = room_key;
    impl_->lobby_id = lobby_id;
    impl_->local = local;
    impl_->ice = ice;
    impl_->netem = netem;
    impl_->source = std::move(source);
    return Result<void>::ok();
}

Result<void> NetSession::join(std::shared_ptr<SignalRoute> route, const Digest& room_key, const LocalInfo& local,
                              const IceSettings& ice, NetemSettings netem) {
    if (!transport_available()) return Result<void>::fail("this build has no network transport");
    if (!route) return Result<void>::fail("cannot reach the host");
    close();
    impl_->hosting = false;
    impl_->active = true;
    impl_->local_index = -1;
    impl_->key = room_key;
    impl_->local = local;
    impl_->ice = ice;
    impl_->netem = netem;
    route->make_resumable(new_route_token());
    auto peer = std::make_unique<Impl::Peer>();
    peer->route = route;
    peer->link = impl_->make_link(route, true);
    peer->offerer = true;
    peer->max_gen = 0;
    peer->created_ms = impl_->now;
    peer->last_heard_ms = impl_->now;
    impl_->peers.push_back(std::move(peer));
    return Result<void>::ok();
}

void NetSession::update(std::uint64_t now_ms, std::uint32_t tick) {
    Impl& s = *impl_;
    if (!s.active) return;
    // A long gap since this game's last update was this game's own stall (a load): the peers were not silent.
    if (s.now != 0 && now_ms - s.now > 2000) {
        for (auto& p : s.peers) p->last_heard_ms = now_ms;
    }
    s.now = now_ms;
    if (s.source) {
        s.source->update();
        for (std::shared_ptr<SignalRoute>& route : s.source->take_new()) {
            auto peer = std::make_unique<Impl::Peer>();
            peer->route = route;
            peer->link = s.make_link(route, false);
            peer->max_gen = 0;
            peer->created_ms = now_ms;
            peer->last_heard_ms = now_ms;
            s.peers.push_back(std::move(peer));
        }
    }
    s.flush_outboxes();
    for (auto& owned : s.peers) {
        Impl::Peer& p = *owned;
        if (p.gone) continue;
        // A joiner's link is made before the first update knows the time.
        if (p.created_ms == 0) p.created_ms = now_ms;
        if (p.last_heard_ms == 0) p.last_heard_ms = now_ms;
        s.route_signals(p);
        if (p.route && p.route->resumed() != p.route_resumed) {
            // The signaling came back after a break: the link (most likely gone with the network) is made anew at
            // once, and the silence is counted from now. A link still heard from is kept: only the master's
            // connection broke, and a new link would cost a renewal (new relay allocations) for nothing.
            const bool heard = p.link && !p.down && p.link->state() == PeerLink::State::Open &&
                               now_ms - p.last_heard_ms < kRenewAfterMs;
            p.route_resumed = p.route->resumed();
            p.last_heard_ms = now_ms;
            if (p.admitted && !p.mesh) {
                s.link_event(p, heard ? "signaling made again; the link still works and is kept"
                                      : "signaling made again");
                if (p.offerer && !heard) {
                    s.abandon(p, "the signaling broke");
                    p.down = true;
                    p.last_attempt_ms = 0;
                }
            }
        }
        if (p.mesh) {
            s.mesh_frame(p, tick);
            continue;
        }
        if (p.next) s.pending_frame(p, tick);
        if (p.gone) continue;
        s.read_retiring(p);
        if (!p.gone) s.release_held(p);
        if (p.gone || !p.link) continue;
        const PeerLink::State state = p.link->state();
        if (!p.down && (state == PeerLink::State::Failed || state == PeerLink::State::Closed)) {
            // An admitted peer whose signaling still works gets a new link (the joiner offers it); else he is gone.
            if (p.admitted && s.route_alive(p)) {
                p.down = true;
                s.link_event(p, state == PeerLink::State::Failed ? "connection failed" : "closed");
            } else {
                s.fail_peer(p, NetEvent::Kind::Left, state == PeerLink::State::Failed ? "connection failed" : "closed",
                            LeaveReason::Timeout);
                continue;
            }
        }
        if (!p.admitted && now_ms - p.created_ms > kHandshakeMs) {
            s.fail_peer(p, NetEvent::Kind::Failed, "no answer", LeaveReason::Timeout);
            continue;
        }
        // A joiner whose signaling closed before any link came up (nothing listens there, the master let go) has
        // nothing left to wait for.
        if (!s.hosting && !p.admitted && state != PeerLink::State::Open && !s.route_alive(p)) {
            s.fail_peer(p, NetEvent::Kind::Failed, "the host cannot be reached", LeaveReason::Timeout);
            continue;
        }
        if (!p.down && state == PeerLink::State::Open) {
            if (s.hosting && !p.challenged) {
                p.challenged = true;
                p.challenge.protocol = kProtocolVersion;
                p.challenge.game_version = s.local.game_version;
                p.challenge.lobby_id = s.lobby_id;
                room::random_bytes(p.challenge.host_nonce);
                p.challenge.host_fingerprint = p.link->local_fingerprint();
                s.send_raw(p, p.challenge, tick);
            }
            s.refresh_path(p);
            std::string error;
            if (!s.read_link(p, *p.link, p.gen, error)) {
                // A malformed message from a peer that passed the handshake ends that peer: it is not our game.
                if (s.hosting && !p.admitted) {
                    s.refuse(p, RefuseReason::Malformed, error);
                } else {
                    s.fail_peer(p, NetEvent::Kind::Left, error, LeaveReason::Error);
                }
            }
            if (p.gone) continue;
            if (p.admitted && now_ms - p.last_ping_ms >= kPingEveryMs) {
                p.last_ping_ms = now_ms;
                s.send_raw(p, Ping{static_cast<std::uint32_t>(now_ms), p.next_reliable}, tick);
            }
        }
        if (!p.admitted) continue;
        const std::uint64_t silent = now_ms - p.last_heard_ms;
        if (p.offerer && !p.next && (p.down || silent >= kRenewAfterMs) && s.route_alive(p) &&
            !p.route->resuming() && now_ms - p.last_attempt_ms >= kRenewEveryMs) {
            s.start_attempt(p);
        }
        if (silent > kSilenceMs || (p.down && !s.route_alive(p))) {
            // While the signaling works and a new link is on its way, the peer is waited for a while longer.
            // So is one whose signaling is being made again (his network went away for a while).
            const bool waiting =
                s.route_alive(p) && ((silent < kRenewWindowMs && (p.offerer || p.next || p.route->resumable())) ||
                                     p.route->resuming());
            if (!waiting) {
                const bool closed = p.down && !s.route_alive(p);
                s.fail_peer(p, NetEvent::Kind::Left, closed ? "closed" : "silent",
                            closed ? LeaveReason::Quit : LeaveReason::Timeout);
            }
        }
    }
    if (s.mesh_peers) {
        const MeshPeers m = std::move(*s.mesh_peers);
        s.mesh_peers.reset();
        s.apply_mesh(m);
    }
    if (s.hosting) {
        s.announce_mesh(tick);
    } else {
        s.report_mesh(tick);
    }
    // Peers that are gone are dropped once their last message had a frame to leave.
    s.peers.erase(std::remove_if(s.peers.begin(), s.peers.end(),
                                 [now_ms](const std::unique_ptr<Impl::Peer>& p) {
                                     return p->gone && now_ms >= p->linger_until;
                                 }),
                  s.peers.end());
}

std::vector<NetEvent> NetSession::take_events() {
    std::vector<NetEvent> out;
    out.swap(impl_->events);
    return out;
}

bool NetSession::send(int peer, const Body& body, std::uint32_t tick) {
    Impl::Peer* p = impl_->find(peer);
    return p != nullptr && impl_->send_raw(*p, body, tick);
}

void NetSession::broadcast(const Body& body, std::uint32_t tick, int except) {
    for (auto& p : impl_->peers) {
        if (p->admitted && !p->gone && !p->guest && !p->mesh && p->index != except) impl_->send_raw(*p, body, tick);
    }
}

void NetSession::send_own(const Body& body, std::uint32_t tick) {
    if (impl_->hosting) {
        broadcast(body, tick);
        return;
    }
    send(0, body, tick);
    for (auto& p : impl_->peers) {
        if (p->mesh && p->admitted && !p->gone && !p->down && p->link) impl_->send_raw(*p, body, tick);
    }
}

void NetSession::send_own_to(std::uint16_t players, const Body& body, std::uint32_t tick) {
    const auto wanted = [players](int index) { return index >= 0 && index < kMaxPlayers && (players & (1u << index)); };
    if (impl_->hosting) {
        for (auto& p : impl_->peers) {
            if (p->admitted && !p->gone && !p->guest && !p->mesh && wanted(p->index)) impl_->send_raw(*p, body, tick);
        }
        return;
    }
    // Those reached by a working mesh link directly, the others (and the host himself) through the host.
    std::uint16_t through_host = players;
    for (auto& p : impl_->peers) {
        if (p->mesh && p->admitted && !p->gone && !p->down && p->link && wanted(p->index) &&
            impl_->send_raw(*p, body, tick)) {
            through_host &= static_cast<std::uint16_t>(~(1u << p->index));
        }
    }
    if (wanted(impl_->local_index)) through_host &= static_cast<std::uint16_t>(~(1u << impl_->local_index));
    if (through_host != 0) send(0, body, tick);
}

void NetSession::relay(int from, const Body& body, std::uint32_t tick, std::uint16_t only) {
    const Impl::Peer* src = impl_->find(from);
    for (auto& p : impl_->peers) {
        if (!p->admitted || p->gone || p->guest || p->mesh || p->index == from) continue;
        if (p->index >= 0 && p->index < kMaxPlayers && (only & (1u << p->index)) == 0) continue;
        // Both ends said their link works: the pair needs no relay.
        if (src != nullptr && from < kMaxPlayers && p->index < kMaxPlayers &&
            (src->mesh_mask & (1u << p->index)) != 0 && (p->mesh_mask & (1u << from)) != 0) {
            ++impl_->spared;
            continue;
        }
        if (impl_->send_raw(*p, body, tick)) ++impl_->relayed;
    }
}

void NetSession::drop(int peer, LeaveReason reason) {
    Impl& s = *impl_;
    if (Impl::Peer* p = s.find(peer)) {
        s.send_raw(*p, Leave{reason}, 0);
        // The player hears why (kicked, banned) before his link closes: it lingers as a refused one's does.
        if (p->gone) return;
        p->gone = true;
        p->linger_until = s.now + 1500;
        NetEvent e;
        e.kind = NetEvent::Kind::Left;
        e.peer = p->index;
        e.text = "dropped";
        e.leave = reason;
        s.events.push_back(std::move(e));
    }
}

void NetSession::close(LeaveReason reason) {
    Impl& s = *impl_;
    std::vector<std::shared_ptr<SignalRoute>> routes;
    for (auto& p : s.peers) {
        if (p->admitted && !p->gone && !p->down) s.send_raw(*p, Leave{reason}, 0);
        if (p->route && !p->gone) {
            p->route->send(route_bye_text());
            routes.push_back(p->route);
        }
        if (p->link) p->link->close();
        if (p->next) p->next->link->close();
        for (auto& r : p->retiring) r.link->close();
    }
    if (!routes.empty()) {
        // A socket closed right after a text may lose it: the bye must arrive, or the other end waits for a route
        // that will not come back. The routes are let go a moment later.
        std::thread([kept = std::move(routes)]() mutable {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            kept.clear();
        }).detach();
    }
    s.peers.clear();
    s.outboxes.clear();
    s.source.reset();
    s.active = false;
    s.events.clear();
    s.mesh_peers.reset();
    s.sent_mask = -1;
}

bool NetSession::hosting() const { return impl_->hosting; }
bool NetSession::active() const { return impl_->active; }
int NetSession::local_index() const { return impl_->local_index; }

std::vector<PeerInfo> NetSession::peers() const {
    std::vector<PeerInfo> out;
    for (const auto& p : impl_->peers) {
        if (!p->admitted || p->gone || p->guest) continue;
        PeerInfo info = p->info;
        if (p->mesh && (p->down || !p->link)) info.path.clear();
        out.push_back(std::move(info));
    }
    return out;
}

int NetSession::renew_link(int peer, const IceSettings& ice) {
    Impl::Peer* p = impl_->find(peer);
    if (p == nullptr || !p->offerer || p->mesh || !p->admitted || p->down || p->next || !impl_->route_alive(*p)) {
        return -1;
    }
    impl_->start_attempt(*p, &ice);
    return p->next != nullptr ? p->next->gen : -1;
}

int NetSession::link_generation(int peer) const {
    const Impl::Peer* p = impl_->find(peer);
    return p != nullptr ? p->gen : -1;
}

bool NetSession::renewing(int peer) const {
    const Impl::Peer* p = impl_->find(peer);
    return p != nullptr && p->next != nullptr;
}

void NetSession::break_link(int peer, bool mesh) {
    if (Impl::Peer* p = impl_->find(peer, mesh); p != nullptr && p->link) p->link->close();
}

void NetSession::break_route(int peer) {
    if (Impl::Peer* p = impl_->find(peer); p != nullptr && p->route) p->route->interrupt();
}

std::size_t NetSession::buffered(int peer) const {
    Impl::Peer* p = impl_->find(peer);
    if (p == nullptr || !p->link) return 0;
    // While the link is down, what waits for its successor counts: a sender of a large file holds back.
    return p->down ? std::max(p->unacked_bytes, p->link->buffered()) : p->link->buffered();
}

std::uint64_t NetSession::silent_ms(int peer) const {
    const Impl::Peer* p = impl_->find(peer);
    if (p == nullptr) return std::numeric_limits<std::uint64_t>::max();
    return impl_->now > p->last_heard_ms ? impl_->now - p->last_heard_ms : 0;
}

std::uint64_t NetSession::bytes_sent() const { return impl_->sent; }
std::uint64_t NetSession::bytes_received() const { return impl_->received; }
std::uint64_t NetSession::relayed() const { return impl_->relayed; }
std::uint64_t NetSession::relays_spared() const { return impl_->spared; }
const std::array<NetSession::KindCount, NetSession::kKindSlots>& NetSession::sent_kinds() const {
    return impl_->sent_kinds;
}
const std::array<NetSession::KindCount, NetSession::kKindSlots>& NetSession::received_kinds() const {
    return impl_->received_kinds;
}

}  // namespace sh::net
