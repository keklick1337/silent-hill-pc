// Network sessions in one process over the loopback interface (net/session): the joiner reaches the host through
// the direct signaling socket, ICE and DTLS open the link, the handshake checks the room key and both fingerprints,
// messages arrive on both channels, a wrong code is refused, and a closed host is noticed. Through a master server
// (here one in memory) the joiners link to each other for their own states, a joiner takes nothing of the world from
// another, a broken link is made again and the host relays a pair whose mesh link is down. A joiner whose signaling
// socket broke too connects again and keeps his place.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <map>
#include <set>
#include <thread>

#include "framework/sh_test.h"

#if SH_HAVE_DATACHANNEL
#include "net/crypto/room_key.h"
#include "net/session/net_session.h"

namespace net = sh::net;

namespace {

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

net::LocalInfo info(const char* name) {
    net::LocalInfo i;
    i.game_version = "1.0.0";
    i.player_name = name;
    i.character = "Harry";
    i.platform = "test";
    return i;
}

struct Pair {
    net::NetSession host, join;
    std::vector<net::NetEvent> host_events, join_events;
    void pump(int ms) {
        const std::uint64_t until = now_ms() + static_cast<std::uint64_t>(ms);
        while (now_ms() < until) {
            host.update(now_ms(), 1);
            join.update(now_ms(), 1);
            for (auto& e : host.take_events()) host_events.push_back(std::move(e));
            for (auto& e : join.take_events()) join_events.push_back(std::move(e));
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    bool joined() const {
        for (const auto& e : join_events) {
            if (e.kind == net::NetEvent::Kind::Joined) return true;
        }
        return false;
    }
    const net::NetEvent* first(const std::vector<net::NetEvent>& list, net::NetEvent::Kind k) const {
        for (const auto& e : list) {
            if (e.kind == k) return &e;
        }
        return nullptr;
    }
};

// The master server's routing in memory: texts between named members of one lobby ("host" and the joiners' ids).
struct FakeMaster {
    std::map<std::pair<std::string, std::string>, std::deque<std::string>> queues;  // (to, from)
    std::set<std::string> gone;
    std::vector<std::string> arrivals;  // joiners the host has not taken yet
    bool block_mesh = false;            // texts between two joiners are lost
};

class FakeRoute final : public net::SignalRoute {
public:
    FakeRoute(FakeMaster* m, std::string self, std::string peer)
        : m_(m), self_(std::move(self)), peer_(std::move(peer)) {}
    bool send(const std::string& text) override {
        if (m_->block_mesh && self_ != "host" && peer_ != "host") return true;
        m_->queues[{peer_, self_}].push_back(text);
        return true;
    }
    std::vector<std::string> take() override {
        std::deque<std::string>& q = m_->queues[{self_, peer_}];
        std::vector<std::string> out(q.begin(), q.end());
        q.clear();
        return out;
    }
    bool alive() const override { return m_->gone.count(peer_) == 0; }
    std::string id() const override { return peer_ == "host" ? std::string() : peer_; }

private:
    FakeMaster* m_;
    std::string self_, peer_;
};

class FakeSource final : public net::RouteSource {
public:
    explicit FakeSource(FakeMaster* m) : m_(m) {}
    std::vector<std::shared_ptr<net::SignalRoute>> take_new() override {
        std::vector<std::shared_ptr<net::SignalRoute>> out;
        for (const std::string& id : m_->arrivals) out.push_back(std::make_shared<FakeRoute>(m_, "host", id));
        m_->arrivals.clear();
        return out;
    }

private:
    FakeMaster* m_;
};

// A host and two joiners of one master lobby.
struct Trio {
    FakeMaster master;
    net::NetSession host, a, b;
    std::vector<net::NetEvent> host_events, a_events, b_events;
    explicit Trio(const std::string& code) {
        const net::Digest key = net::room::room_key(code, "l-test");
        host.host(std::make_unique<FakeSource>(&master), key, "l-test", info("Host"), {});
        // One after the other: the host numbers joiners in the order their links come up, and the tests name A
        // player 1 and B player 2.
        for (auto [s, id] : {std::pair<net::NetSession*, const char*>{&a, "p-a"}, {&b, "p-b"}}) {
            master.arrivals.push_back(id);
            const std::string self = id;
            s->join(std::make_shared<FakeRoute>(&master, self, "host"), key, info(id), {});
            s->mesh_route = [this, self](const std::string& peer) {
                return std::make_shared<FakeRoute>(&master, self, peer);
            };
            for (int i = 0; i < 300 && s->local_index() < 1; ++i) pump(100);
        }
    }
    void pump(int ms) {
        const std::uint64_t until = now_ms() + static_cast<std::uint64_t>(ms);
        while (now_ms() < until) {
            for (auto [s, list] : {std::pair{&host, &host_events}, {&a, &a_events}, {&b, &b_events}}) {
                s->update(now_ms(), 1);
                for (auto& e : s->take_events()) list->push_back(std::move(e));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    static bool meshed(const net::NetSession& s, int index) {
        for (const net::PeerInfo& p : s.peers()) {
            if (p.mesh && p.index == index && !p.path.empty()) return true;
        }
        return false;
    }
    // The x of the newest PlayerState of `player` that came from `peer`, or 0.
    static std::int32_t state_x(std::vector<net::NetEvent>& list, int peer, int player) {
        std::int32_t x = 0;
        for (const auto& e : list) {
            const auto* s = std::get_if<net::PlayerState>(&e.message.body);
            if (e.kind == net::NetEvent::Kind::Message && s != nullptr && e.peer == peer && s->player == player) {
                x = s->x;
            }
        }
        list.clear();
        return x;
    }
    static int count(const std::vector<net::NetEvent>& list, net::NetEvent::Kind k, const char* text = "") {
        int n = 0;
        for (const auto& e : list) n += e.kind == k && e.text.find(text) != std::string::npos ? 1 : 0;
        return n;
    }
};

net::PlayerState state_of(int player, std::int32_t x) {
    net::PlayerState s;
    s.player = static_cast<std::uint8_t>(player);
    s.map = "map0_s01";
    s.x = x;
    return s;
}

}  // namespace

SH_TEST(net_session_mesh_carries_states_and_nothing_else) {
    if (!net::transport_available()) SH_SKIP("no transport");
    Trio t(*net::room::normalize_code(net::room::new_code()));
    for (int i = 0; i < 150 && !(Trio::meshed(t.a, 2) && Trio::meshed(t.b, 1)); ++i) t.pump(100);
    SH_CHECK(t.a.local_index() == 1 && t.b.local_index() == 2);
    SH_CHECK(Trio::meshed(t.a, 2) && Trio::meshed(t.b, 1));
    t.pump(300);  // the MeshLinks reach the host
    t.b_events.clear();
    // A's own state goes to the host and straight to B; the host's relayed copy of it is not needed.
    t.a.send_own(state_of(1, 777), 2);
    t.pump(400);
    SH_CHECK(Trio::state_x(t.host_events, 1, 1) == 777);
    for (const auto& e : t.b_events) {
        const auto* s = std::get_if<net::PlayerState>(&e.message.body);
        if (s != nullptr) SH_CHECK(e.peer == 1);  // never through the host while the mesh link works
    }
    SH_CHECK(Trio::state_x(t.b_events, 1, 1) == 777);
    t.host.relay(1, state_of(1, 555), 3);
    t.pump(300);
    SH_CHECK(Trio::state_x(t.b_events, 0, 1) == 0);
    // The world is the host's: flags a joiner sends reach the host, not the other joiner over the mesh.
    net::Flags f;
    f.changes.push_back({7, true});
    t.a.send_own(f, 4);
    t.pump(400);
    SH_CHECK(Trio::count(t.host_events, net::NetEvent::Kind::Message) > 0);
    bool flags_at_b = false;
    for (const auto& e : t.b_events) flags_at_b = flags_at_b || std::holds_alternative<net::Flags>(e.message.body);
    SH_CHECK(!flags_at_b);
}

SH_TEST(net_session_mesh_falls_back_to_the_host_and_links_are_made_again) {
    if (!net::transport_available()) SH_SKIP("no transport");
    Trio t(*net::room::normalize_code(net::room::new_code()));
    for (int i = 0; i < 150 && !(Trio::meshed(t.a, 2) && Trio::meshed(t.b, 1)); ++i) t.pump(100);
    SH_CHECK(Trio::meshed(t.a, 2) && Trio::meshed(t.b, 1));
    t.pump(300);
    // The mesh link breaks: the offering side makes it again at once.
    t.a.break_link(2, true);
    for (int i = 0; i < 100 && Trio::count(t.b_events, net::NetEvent::Kind::Link, "made again") == 0; ++i) t.pump(100);
    SH_CHECK(Trio::count(t.a_events, net::NetEvent::Kind::Link, "lost") > 0);
    SH_CHECK(Trio::count(t.b_events, net::NetEvent::Kind::Link, "made again") > 0);
    // It breaks where no new one can be made: the host relays the pair again.
    t.master.block_mesh = true;
    t.a.break_link(2, true);
    t.pump(600);
    SH_CHECK(!Trio::meshed(t.a, 2) && !Trio::meshed(t.b, 1));
    t.host_events.clear();
    t.b_events.clear();
    t.a.send_own(state_of(1, 4242), 5);
    t.pump(300);
    SH_CHECK(Trio::state_x(t.host_events, 1, 1) == 4242);
    t.host.relay(1, state_of(1, 4242), 5);
    t.pump(300);
    SH_CHECK(Trio::state_x(t.b_events, 0, 1) == 4242);
    // The host link breaks: the joiner makes it again, proves the key again and stays in the session.
    t.a_events.clear();
    t.host_events.clear();
    t.a.break_link(0);
    for (int i = 0; i < 200 && Trio::count(t.a_events, net::NetEvent::Kind::Link, "link: made again") == 0; ++i) {
        t.pump(100);
    }
    SH_CHECK(Trio::count(t.a_events, net::NetEvent::Kind::Link, "link: made again") > 0);
    SH_CHECK(Trio::count(t.host_events, net::NetEvent::Kind::Left) == 0);
    SH_CHECK(Trio::count(t.a_events, net::NetEvent::Kind::Left) == 0);
    t.pump(300);
    t.host_events.clear();
    t.a.send_own(state_of(1, 31337), 6);
    t.pump(400);
    SH_CHECK(Trio::state_x(t.host_events, 1, 1) == 31337);
    // A joiner who leaves the master is gone for the host at once, not after the silence.
    t.master.gone.insert("p-b");
    t.b.close();
    t.pump(500);
    SH_CHECK(Trio::count(t.host_events, net::NetEvent::Kind::Left) == 1);
}

SH_TEST(net_session_loopback_handshake_and_messages) {
    if (!net::transport_available()) SH_SKIP("no transport");
    const std::string code = *net::room::normalize_code(net::room::new_code());
    Pair p;
    std::uint16_t port = 0;
    auto source = net::direct_route_source(0, &port);
    SH_CHECK(source != nullptr);
    SH_CHECK(p.host.host(std::move(source), net::room::room_key(code, "direct"), "direct", info("Host"), {}));
    SH_CHECK(p.join.join(net::direct_route("127.0.0.1", port), net::room::room_key(code, "direct"), info("Joiner"), {}));
    for (int i = 0; i < 100 && !p.joined(); ++i) p.pump(100);
    SH_CHECK(p.joined());
    SH_CHECK(p.first(p.host_events, net::NetEvent::Kind::Joined) != nullptr);
    SH_CHECK(p.join.local_index() == 1);
    p.host.broadcast(net::Lobby{}, 5);
    net::PlayerState s;
    s.player = 1;
    s.map = "map0_s01";
    s.x = 4096;
    p.join.send(0, s, 6);
    p.pump(500);
    bool lobby = false, state = false;
    for (const auto& e : p.join_events) {
        if (e.kind == net::NetEvent::Kind::Message && std::holds_alternative<net::Lobby>(e.message.body)) lobby = true;
    }
    for (const auto& e : p.host_events) {
        if (e.kind == net::NetEvent::Kind::Message && std::holds_alternative<net::PlayerState>(e.message.body)) {
            state = std::get<net::PlayerState>(e.message.body).x == 4096;
        }
    }
    SH_CHECK(lobby);
    SH_CHECK(state);
    SH_CHECK(p.host.bytes_sent() > 0 && p.join.bytes_received() > 0);
    p.host.close();
    p.pump(1500);
    SH_CHECK(p.first(p.join_events, net::NetEvent::Kind::Left) != nullptr);
}

SH_TEST(net_session_loopback_signaling_made_again_keeps_the_joiner) {
    if (!net::transport_available()) SH_SKIP("no transport");
    bool resume = false;
    SH_CHECK(net::parse_route_text(net::route_text("00ff", true), resume) == "00ff" && resume);
    SH_CHECK(net::parse_route_text(net::route_text("abcd", false), resume) == "abcd" && !resume);
    SH_CHECK(net::parse_route_text(R"({"t":"offer","sdp":"route"})", resume).empty());
    SH_CHECK(net::parse_route_text(R"({"t":"route","id":"not hex"})", resume).empty());
    const std::string code = *net::room::normalize_code(net::room::new_code());
    Pair p;
    std::uint16_t port = 0;
    auto source = net::direct_route_source(0, &port);
    SH_CHECK(p.host.host(std::move(source), net::room::room_key(code, "direct"), "direct", info("Host"), {}));
    SH_CHECK(p.join.join(net::direct_route("127.0.0.1", port), net::room::room_key(code, "direct"), info("Joiner"), {}));
    for (int i = 0; i < 100 && !p.joined(); ++i) p.pump(100);
    SH_CHECK(p.joined());
    // The joiner's network goes away: his signaling socket and the link break together. He connects again, the
    // host's end of the route takes the new socket, and a new link proves the key; nobody leaves.
    p.join_events.clear();
    p.host_events.clear();
    p.join.break_route(0);
    p.join.break_link(0);
    bool again = false;
    for (int i = 0; i < 250 && !again; ++i) {
        p.pump(100);
        for (const auto& e : p.join_events) again = again || e.text.find("link: made again") != std::string::npos;
    }
    SH_CHECK(again);
    SH_CHECK(p.first(p.join_events, net::NetEvent::Kind::Left) == nullptr);
    SH_CHECK(p.first(p.host_events, net::NetEvent::Kind::Left) == nullptr);
    SH_CHECK(p.host.peers().size() == 1);
    p.pump(300);
    p.host_events.clear();
    net::PlayerState s;
    s.player = 1;
    s.map = "map0_s01";
    s.x = 8192;
    p.join.send(0, s, 7);
    p.pump(500);
    bool state = false;
    for (const auto& e : p.host_events) {
        if (e.kind == net::NetEvent::Kind::Message && std::holds_alternative<net::PlayerState>(e.message.body)) {
            state = std::get<net::PlayerState>(e.message.body).x == 8192;
        }
    }
    SH_CHECK(state);
}

// A joiner moves his link to another path while the old one still works (a relay switch): the new link proves the
// key, the old one is read until what was on its way came, and the reliable messages of both sides arrive every one,
// once and in the order they were sent, across the switch.
static void renewed_link_keeps_reliable_order(const net::NetemSettings& netem) {
    const std::string code = *net::room::normalize_code(net::room::new_code());
    Pair p;
    std::uint16_t port = 0;
    auto source = net::direct_route_source(0, &port);
    SH_CHECK(p.host.host(std::move(source), net::room::room_key(code, "direct"), "direct", info("Host"), {}, netem));
    SH_CHECK(p.join.join(net::direct_route("127.0.0.1", port), net::room::room_key(code, "direct"), info("Joiner"), {},
                         netem));
    for (int i = 0; i < 100 && !p.joined(); ++i) p.pump(100);
    SH_CHECK(p.joined());
    p.pump(300);
    p.join_events.clear();
    p.host_events.clear();
    const auto chat = [](int n) {
        net::Chat c;
        c.player = 0;
        c.text = std::to_string(n);
        return c;
    };
    int sent = 0;
    const auto burst = [&](int count) {
        for (int i = 0; i < count; ++i, ++sent) {
            p.host.send(1, chat(sent), 1);
            p.join.send(0, chat(sent), 1);
        }
    };
    burst(20);
    const int gen = p.join.renew_link(0, {});
    SH_CHECK(gen > 0);
    SH_CHECK(p.join.renew_link(0, {}) == -1);  // one at a time
    const auto numbers = [](const std::vector<net::NetEvent>& events) {
        std::vector<int> out;
        for (const auto& e : events) {
            if (e.kind == net::NetEvent::Kind::Message && std::holds_alternative<net::Chat>(e.message.body)) {
                out.push_back(std::stoi(std::get<net::Chat>(e.message.body).text));
            }
        }
        return out;
    };
    // The longest wait between two deliveries while the link moves: a switch must not be felt.
    using Clock = std::chrono::steady_clock;
    Clock::time_point last_join = Clock::now(), last_host = last_join;
    std::size_t seen_join = numbers(p.join_events).size(), seen_host = numbers(p.host_events).size();
    long long gap_ms = 0;
    bool again = false;
    for (int i = 0; i < 100 && (!again || p.join.renewing(0)); ++i) {
        burst(3);
        p.pump(50);
        for (const auto& e : p.join_events) again = again || e.text.find("link: made again") != std::string::npos;
        const Clock::time_point now = Clock::now();
        const std::size_t join_now = numbers(p.join_events).size(), host_now = numbers(p.host_events).size();
        if (join_now > seen_join) last_join = now;
        if (host_now > seen_host) last_host = now;
        seen_join = join_now;
        seen_host = host_now;
        gap_ms = std::max<long long>(
            gap_ms, std::chrono::duration_cast<std::chrono::milliseconds>(now - std::min(last_join, last_host)).count());
    }
    SH_CHECK(again);
    SH_CHECK(p.join.link_generation(0) == gen);
    std::printf("renewal: longest wait between deliveries %lld ms\n", gap_ms);
    if (!netem.active()) SH_CHECK(gap_ms < 500);
    burst(20);
    p.pump(1000);
    std::vector<int> want(static_cast<std::size_t>(sent));
    for (int i = 0; i < sent; ++i) want[static_cast<std::size_t>(i)] = i;
    // A failed check shows only itself: what each side got tells a lost message from a duplicate or a swap.
    for (auto [name, list] : {std::pair{"join", &p.join_events}, {"host", &p.host_events}}) {
        const std::vector<int> got = numbers(*list);
        if (got == want) continue;
        std::printf("renewal: %s got %zu of %d:", name, got.size(), sent);
        for (int v : got) std::printf(" %d", v);
        std::printf("\n");
    }
    SH_CHECK(numbers(p.join_events) == want);
    SH_CHECK(numbers(p.host_events) == want);
    SH_CHECK(p.first(p.host_events, net::NetEvent::Kind::Left) == nullptr);
}

SH_TEST(net_session_loopback_renewed_link_keeps_reliable_order) {
    if (!net::transport_available()) SH_SKIP("no transport");
    renewed_link_keeps_reliable_order({});
}

// The link breaks under way, twice, and what was on it or was sent while there was none is sent again over the new one:
// every reliable message arrives once and in order.
SH_TEST(net_session_loopback_broken_link_loses_no_reliable_message) {
    if (!net::transport_available()) SH_SKIP("no transport");
    const std::string code = *net::room::normalize_code(net::room::new_code());
    net::NetemSettings netem;
    netem.delay_ms = 80;  // so that some are on their way when it breaks
    Pair p;
    std::uint16_t port = 0;
    auto source = net::direct_route_source(0, &port);
    SH_CHECK(p.host.host(std::move(source), net::room::room_key(code, "direct"), "direct", info("Host"), {}, netem));
    SH_CHECK(p.join.join(net::direct_route("127.0.0.1", port), net::room::room_key(code, "direct"), info("Joiner"), {},
                         netem));
    for (int i = 0; i < 100 && !p.joined(); ++i) p.pump(100);
    SH_CHECK(p.joined());
    int sent = 0;
    const auto burst = [&](int count) {
        for (int i = 0; i < count; ++i, ++sent) {
            net::Chat c;
            c.text = std::to_string(sent);
            SH_CHECK(p.host.send(1, c, 1));
            SH_CHECK(p.join.send(0, c, 1));
        }
    };
    for (int round = 0; round < 2; ++round) {
        burst(20);
        p.pump(30);
        burst(20);
        p.join_events.erase(std::remove_if(p.join_events.begin(), p.join_events.end(),
                                           [](const net::NetEvent& e) { return e.kind == net::NetEvent::Kind::Link; }),
                            p.join_events.end());
        p.join.break_link(0);
        bool again = false;
        for (int i = 0; i < 250 && !again; ++i) {
            burst(1);
            p.pump(50);
            for (const auto& e : p.join_events) again = again || e.text.find("link: made again") != std::string::npos;
        }
        SH_CHECK(again);
        burst(5);
        p.pump(600);
    }
    for (const auto* list : {&p.join_events, &p.host_events}) {
        std::vector<int> got;
        for (const auto& e : *list) {
            if (const auto* c = std::get_if<net::Chat>(&e.message.body);
                c != nullptr && e.kind == net::NetEvent::Kind::Message) {
                got.push_back(std::stoi(c->text));
            }
        }
        SH_CHECK(static_cast<int>(got.size()) == sent);
        for (std::size_t i = 0; i < got.size(); ++i) SH_CHECK(got[i] == static_cast<int>(i));
    }
    SH_CHECK(p.first(p.host_events, net::NetEvent::Kind::Left) == nullptr);
}

SH_TEST(net_session_address_without_its_port) {
    SH_CHECK(net::address_host("203.0.113.7:50123") == "203.0.113.7");
    SH_CHECK(net::address_host("[2001:db8::1]:50123") == "2001:db8::1");
    SH_CHECK(net::address_host("").empty());
}

// The same over a jittery network: what the old link still carries arrives after the new link's first messages (the
// host's challenge among them), as on a slow machine whose two links are served by different threads.
SH_TEST(net_session_loopback_renewed_link_keeps_reliable_order_with_jitter) {
    if (!net::transport_available()) SH_SKIP("no transport");
    net::NetemSettings netem;
    netem.delay_ms = 10;
    netem.jitter_ms = 150;
    renewed_link_keeps_reliable_order(netem);
}

SH_TEST(net_session_loopback_wrong_code_is_refused) {
    if (!net::transport_available()) SH_SKIP("no transport");
    Pair p;
    std::uint16_t port = 0;
    auto source = net::direct_route_source(0, &port);
    SH_CHECK(source != nullptr);
    const std::string code = *net::room::normalize_code(net::room::new_code());
    const std::string other = *net::room::normalize_code(net::room::new_code());
    SH_CHECK(p.host.host(std::move(source), net::room::room_key(code, "direct"), "direct", info("Host"), {}));
    SH_CHECK(p.join.join(net::direct_route("127.0.0.1", port), net::room::room_key(other, "direct"), info("J"), {}));
    for (int i = 0; i < 100 && p.first(p.join_events, net::NetEvent::Kind::Refused) == nullptr &&
                    p.first(p.join_events, net::NetEvent::Kind::Failed) == nullptr;
         ++i) {
        p.pump(100);
    }
    SH_CHECK(!p.joined());
    SH_CHECK(p.first(p.host_events, net::NetEvent::Kind::Joined) == nullptr);
    const net::NetEvent* r = p.first(p.join_events, net::NetEvent::Kind::Refused);
    SH_CHECK(r != nullptr && r->reason == net::RefuseReason::BadKey);
}

// A joiner of another version, or with other base data, is refused with that reason (the version with the host's).
SH_TEST(net_session_loopback_other_version_or_data_is_refused) {
    if (!net::transport_available()) SH_SKIP("no transport");
    const std::string code = *net::room::normalize_code(net::room::new_code());
    for (const bool version : {true, false}) {
        Pair p;
        std::uint16_t port = 0;
        auto source = net::direct_route_source(0, &port);
        SH_CHECK(source != nullptr);
        SH_CHECK(p.host.host(std::move(source), net::room::room_key(code, "direct"), "direct", info("Host"), {}));
        net::LocalInfo me = info("J");
        if (version) {
            me.game_version = "1.0.1";
        } else {
            me.data_hash[0] = 1;
        }
        SH_CHECK(p.join.join(net::direct_route("127.0.0.1", port), net::room::room_key(code, "direct"), me, {}));
        for (int i = 0; i < 100 && p.first(p.join_events, net::NetEvent::Kind::Refused) == nullptr; ++i) p.pump(100);
        SH_CHECK(!p.joined());
        SH_CHECK(p.first(p.host_events, net::NetEvent::Kind::Joined) == nullptr);
        const net::NetEvent* r = p.first(p.join_events, net::NetEvent::Kind::Refused);
        SH_CHECK(r != nullptr);
        if (r == nullptr) continue;
        SH_CHECK(r->reason == (version ? net::RefuseReason::VersionMismatch : net::RefuseReason::DataMismatch));
        if (version) SH_CHECK(r->text == "1.0.0");
    }
}

// The host bans a joiner: he hears he was banned, and a new join with his id is refused before anything else,
// with his address too (a direct route) when the id is new.
SH_TEST(net_session_loopback_banned_joiner_is_refused) {
    if (!net::transport_available()) SH_SKIP("no transport");
    const std::string code = *net::room::normalize_code(net::room::new_code());
    net::NetSession host;
    std::vector<net::NetEvent> host_events;
    std::uint16_t port = 0;
    auto source = net::direct_route_source(0, &port);
    SH_CHECK(source != nullptr);
    SH_CHECK(host.host(std::move(source), net::room::room_key(code, "direct"), "direct", info("Host"), {}));
    std::string banned_id, banned_address;
    host.banned = [&](const net::Hello& h, const std::string& address) {
        const std::string ip = address.substr(0, address.rfind(':'));
        return (!banned_id.empty() && h.player_id == banned_id) || (!banned_address.empty() && ip == banned_address);
    };
    const auto attempt = [&](const char* id) {
        Pair p;
        net::LocalInfo me = info("Joiner");
        me.player_id = id;
        SH_CHECK(p.join.join(net::direct_route("127.0.0.1", port), net::room::room_key(code, "direct"), me, {}));
        for (int i = 0; i < 100 && !p.joined() && p.first(p.join_events, net::NetEvent::Kind::Refused) == nullptr;
             ++i) {
            const std::uint64_t until = now_ms() + 100;
            while (now_ms() < until) {
                host.update(now_ms(), 1);
                p.join.update(now_ms(), 1);
                for (auto& e : host.take_events()) host_events.push_back(std::move(e));
                for (auto& e : p.join.take_events()) p.join_events.push_back(std::move(e));
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        if (p.joined()) {
            // The host bans him by what it knows of him.
            for (const net::PeerInfo& info : host.peers()) {
                if (info.player_id != id) continue;
                banned_id = info.player_id;
                SH_CHECK(info.address.starts_with("127.0.0.1"));
                host.drop(info.index, net::LeaveReason::Banned);
            }
            for (int k = 0; k < 40 && p.first(p.join_events, net::NetEvent::Kind::Left) == nullptr; ++k) {
                host.update(now_ms(), 1);
                p.join.update(now_ms(), 1);
                for (auto& e : host.take_events()) host_events.push_back(std::move(e));
                for (auto& e : p.join.take_events()) p.join_events.push_back(std::move(e));
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            const net::NetEvent* left = p.first(p.join_events, net::NetEvent::Kind::Left);
            SH_CHECK(left != nullptr && left->leave == net::LeaveReason::Banned);
            return std::string("joined");
        }
        const net::NetEvent* r = p.first(p.join_events, net::NetEvent::Kind::Refused);
        return std::string(r != nullptr && r->reason == net::RefuseReason::Banned ? "banned" : "other");
    };
    SH_CHECK(attempt("aaaa") == "joined");
    SH_CHECK(attempt("aaaa") == "banned");  // by his id
    banned_address = "127.0.0.1";
    SH_CHECK(attempt("bbbb") == "banned");  // a new id, the same address
}

#endif
