// SPDX-License-Identifier: GPL-3.0-or-later
#include "features/coop/coop_master.h"

#include <algorithm>
#include <chrono>
#include <deque>
#include <mutex>

#include "engine/config/pc_config.h"
#include "engine/log/sh_log.h"
#include "formats/common/json.h"
#include "net/protocol/messages.h"
#include "net/signaling/signal_socket.h"

// The master server a build ships with (CMake option SH_COOP_MASTER_URL).
#ifndef SH_COOP_MASTER_URL
#define SH_COOP_MASTER_URL ""
#endif

namespace sh::features::coop {

std::string default_master_url() { return SH_COOP_MASTER_URL; }

std::string master_url() {
    const std::string url = sh::config::settings().coopMasterUrl;
    if (url == "off") return {};
    return url.empty() ? default_master_url() : url;
}

namespace json = sh::json;
namespace net = sh::net;

// The routes a master socket feeds: one queue of signaling texts per peer of the lobby.
struct MasterClient::Shared {
    std::mutex mutex;
    std::map<std::string, std::deque<std::string>> inbox;  // by peer id ("host" for a joiner)
    std::map<std::string, bool> gone;
    std::vector<std::string> new_peers;  // a host's joiners not yet taken
    std::vector<std::string> outbox;
};

namespace {

// The master's WebSocket protocol (server/master PROTOCOL), apart from the game's own net::kProtocolVersion: peers
// compare that in their handshake, and the master need not change with every change of the game's messages.
constexpr int kMasterProtocol = 1;

json::Value object(std::initializer_list<std::pair<const char*, json::Value>> members) {
    json::Value v = json::Value::empty_object();
    for (const auto& [k, value] : members) v.set(k, value);
    return v;
}

json::Value str(const std::string& s) { return json::Value::from_string(s); }

std::string text_of(const json::Value& v, const char* key) {
    const json::Value* f = v.find(key);
    return f != nullptr && f->is_string() ? f->string() : std::string();
}

int int_of(const json::Value& v, const char* key, int fallback = 0) {
    const json::Value* f = v.find(key);
    return f != nullptr && f->is_number() ? static_cast<int>(f->number()) : fallback;
}

bool bool_of(const json::Value& v, const char* key) {
    const json::Value* f = v.find(key);
    return f != nullptr && f->is_bool() && f->boolean();
}

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// Cloudflare drops a WebSocket idle for 100 s: the game says something well before (protocol.md section 5).
constexpr std::uint64_t kPingEveryMs = 30000;

int difficulty_of(const json::Value& v) {
    const json::Value* f = v.find("difficulty");
    if (f == nullptr) return 0;
    if (f->is_number()) return std::clamp(static_cast<int>(f->number()), -1, 1);
    if (f->is_string()) return f->string() == "easy" ? -1 : f->string() == "hard" ? 1 : 0;
    return 0;
}

sh::coop::FoundGame room_of(const json::Value& i) {
    sh::coop::FoundGame g;
    g.where = "public";
    g.name = text_of(i, "name");
    g.target = text_of(i, "lobby");
    g.lobby = g.target;
    g.players = int_of(i, "players");
    g.max_players = int_of(i, "max_players");
    g.full = bool_of(i, "full");
    g.version = text_of(i, "version");
    g.started = bool_of(i, "started") || text_of(i, "state") == "in_game";
    g.locked = bool_of(i, "locked");
    g.password_salt = text_of(i, "password_salt");
    g.map = text_of(i, "map");
    g.story = text_of(i, "story");
    g.difficulty = difficulty_of(i);
    g.relay = text_of(i, "relay");
    g.relay_name = text_of(i, "relay_name");
    g.host_ping_ms = int_of(i, "ping", -1);
    if (const json::Value* r = i.find("roster"); r != nullptr && r->is_array()) {
        for (const json::Value& p : r->array()) {
            if (p.is_object()) g.roster.push_back({text_of(p, "name"), text_of(p, "character")});
        }
    }
    if (const json::Value* m = i.find("mods"); m != nullptr && m->is_array()) {
        for (const json::Value& mod : m->array()) {
            if (mod.is_object()) g.mods.push_back({text_of(mod, "id"), text_of(mod, "version"), text_of(mod, "hash")});
        }
    }
    return g;
}

// One peer's signaling over the master: what it sends is wrapped as {"op":"signal","to":peer}.
class MasterRoute final : public net::SignalRoute {
public:
    MasterRoute(std::shared_ptr<MasterClient::Shared> shared, std::string peer)
        : shared_(std::move(shared)), peer_(std::move(peer)) {}
    bool send(const std::string& text) override {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->outbox.push_back(
            json::write(object({{"op", str("signal")}, {"to", str(peer_)}, {"data", str(text)}})));
        return true;
    }
    std::vector<std::string> take() override {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        std::deque<std::string>& q = shared_->inbox[peer_];
        std::vector<std::string> out(q.begin(), q.end());
        q.clear();
        return out;
    }
    bool alive() const override {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        const auto it = shared_->gone.find(peer_);
        return it == shared_->gone.end() || !it->second;
    }
    std::string id() const override { return peer_ == "host" ? std::string() : peer_; }

private:
    std::shared_ptr<MasterClient::Shared> shared_;
    std::string peer_;
};

class MasterSource final : public net::RouteSource {
public:
    explicit MasterSource(std::shared_ptr<MasterClient::Shared> shared) : shared_(std::move(shared)) {}
    std::vector<std::shared_ptr<net::SignalRoute>> take_new() override {
        std::vector<std::string> ids;
        {
            std::lock_guard<std::mutex> lock(shared_->mutex);
            ids.swap(shared_->new_peers);
        }
        std::vector<std::shared_ptr<net::SignalRoute>> out;
        for (std::string& id : ids) out.push_back(std::make_shared<MasterRoute>(shared_, std::move(id)));
        return out;
    }

private:
    std::shared_ptr<MasterClient::Shared> shared_;
};

class CombinedSource final : public net::RouteSource {
public:
    CombinedSource(std::unique_ptr<net::RouteSource> a, std::unique_ptr<net::RouteSource> b)
        : a_(std::move(a)), b_(std::move(b)) {}
    void update() override {
        if (a_) a_->update();
        if (b_) b_->update();
    }
    std::vector<std::shared_ptr<net::SignalRoute>> take_new() override {
        std::vector<std::shared_ptr<net::SignalRoute>> out;
        for (net::RouteSource* s : {a_.get(), b_.get()}) {
            if (s == nullptr) continue;
            for (auto& r : s->take_new()) out.push_back(std::move(r));
        }
        return out;
    }

private:
    std::unique_ptr<net::RouteSource> a_, b_;
};

}  // namespace

std::unique_ptr<net::RouteSource> combine_routes(std::unique_ptr<net::RouteSource> a,
                                                 std::unique_ptr<net::RouteSource> b) {
    if (!a) return b;
    if (!b) return a;
    return std::make_unique<CombinedSource>(std::move(a), std::move(b));
}

std::unique_ptr<MasterClient> MasterClient::create(const std::string& url, const std::string& game_version) {
    if (url.empty()) return nullptr;
    std::string ws = url;
    if (ws.starts_with("https://")) ws = "wss://" + ws.substr(8);
    if (ws.starts_with("http://")) ws = "ws://" + ws.substr(7);
    while (!ws.empty() && ws.back() == '/') ws.pop_back();
    std::unique_ptr<MasterClient> m(new MasterClient());
    m->shared_ = std::make_shared<Shared>();
    m->socket_ = net::SignalSocket::connect(ws + "/api/v1/ws");
    if (!m->socket_) {
        SH_LOG_WARN(GAME, "[COOP] master server %s: cannot open a connection", ws.c_str());
        return nullptr;
    }
    m->send(json::write(object({{"op", str("hello")},
                                {"version", str(game_version)},
                                {"protocol", json::Value::from_integer(kMasterProtocol)}})));
    return m;
}

MasterClient::~MasterClient() { close(); }

void MasterClient::clear_error() {
    error_.clear();
    error_code_.clear();
    error_left_ = -1;
    error_retry_s_ = 0;
    password_salt_.clear();
}

bool MasterClient::closed() const { return !socket_ || socket_->state() == net::SignalSocket::State::Closed; }

void MasterClient::close() {
    if (socket_) {
        if (socket_->state() == net::SignalSocket::State::Open) socket_->send(R"({"op":"leave"})");
        socket_->close();
    }
    socket_.reset();
}

void MasterClient::send(const std::string& text) {
    // Behind what still waits for the connection, or `hello` would not be the first message.
    if (socket_ && socket_->state() == net::SignalSocket::State::Open && outbox_.empty()) {
        socket_->send(text);
    } else {
        outbox_.push_back(text);
    }
}

void MasterClient::update() {
    if (!socket_) return;
    const net::SignalSocket::State state = socket_->state();
    if (state == net::SignalSocket::State::Closed) {
        if (error_.empty()) {
            error_ = welcomed_ ? "the master server closed the connection" : "no connection";
            error_code_ = "disconnected";
        }
        std::lock_guard<std::mutex> lock(shared_->mutex);
        for (auto& [peer, q] : shared_->inbox) shared_->gone[peer] = true;
        return;
    }
    if (state != net::SignalSocket::State::Open) return;
    for (const std::string& t : outbox_) socket_->send(t);
    outbox_.clear();
    std::vector<std::string> routed;
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        routed.swap(shared_->outbox);
    }
    for (const std::string& t : routed) socket_->send(t);
    for (const std::string& t : socket_->take()) on_text(t);
    const std::uint64_t now = now_ms();
    if (last_ping_ms_ == 0) last_ping_ms_ = now;
    if (now - last_ping_ms_ >= kPingEveryMs) {
        last_ping_ms_ = now;
        socket_->send(R"({"op":"ping"})");
    }
}

void MasterClient::parse_relays(const json::Value& list) {
    std::vector<sh::coop::RelayRow> next;
    for (const json::Value& r : list.array()) {
        if (!r.is_object()) continue;
        sh::coop::RelayRow row;
        row.id = text_of(r, "id");
        row.name = text_of(r, "name");
        row.region = text_of(r, "region");
        row.stun = text_of(r, "stun");
        row.load = int_of(r, "load");
        if (row.id.empty()) continue;
        // A ping measured before stays until it is measured again.
        for (const sh::coop::RelayRow& old : relays_) {
            if (old.id == row.id) row.ping_ms = old.ping_ms;
        }
        next.push_back(std::move(row));
    }
    relays_ = std::move(next);
}

void MasterClient::on_text(const std::string& text) {
    const Result<json::Value> doc = json::parse(text);
    if (!doc || !doc.value().is_object()) return;
    const json::Value& m = doc.value();
    const std::string op = text_of(m, "op");
    if (op == "error" || op == "password_required" || op == "bad_password") {
        error_code_ = op == "error" ? text_of(m, "code") : op;
        error_ = error_code_ + (text_of(m, "message").empty() ? "" : ": " + text_of(m, "message"));
        error_left_ = int_of(m, "left", -1);
        error_retry_s_ = int_of(m, "retry_s");
        if (const std::string salt = text_of(m, "password_salt"); !salt.empty()) password_salt_ = salt;
        SH_LOG_WARN(GAME, "[COOP] master server: %s", error_.c_str());
    } else if (op == "welcome") {
        welcomed_ = true;
    } else if (op == "created") {
        lobby_ = text_of(m, "lobby");
    } else if (op == "found") {
        found_ = text_of(m, "lobby");
    } else if (op == "joined") {
        found_ = text_of(m, "lobby");
        joined_ = true;
        if (const std::string code = text_of(m, "code"); !code.empty()) public_code_ = code;
    } else if (op == "lobbies") {
        listed_.clear();
        list_arrived_ = true;
        if (const json::Value* items = m.find("items"); items != nullptr && items->is_array()) {
            for (const json::Value& i : items->array()) {
                if (!i.is_object()) continue;
                sh::coop::FoundGame g = room_of(i);
                if (!g.target.empty()) listed_.push_back(std::move(g));
            }
        }
    } else if (op == "peer") {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->new_peers.push_back(text_of(m, "peer"));
    } else if (op == "peer_left") {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->gone[text_of(m, "peer")] = true;
    } else if (op == "signal") {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        // Texts of a member nobody routes yet (a mesh partner's offer before the host named him) wait, a few only.
        std::deque<std::string>& q = shared_->inbox[text_of(m, "from")];
        if (q.size() < 512) q.push_back(text_of(m, "data"));
    }
    if (const json::Value* ice = m.find("ice"); ice != nullptr && ice->is_object()) {
        stun_.clear();
        turn_.clear();
        if (const json::Value* s = ice->find("stun"); s != nullptr && s->is_array()) {
            for (const json::Value& u : s->array()) {
                if (u.is_string()) stun_.push_back(u.string());
            }
        }
        if (const json::Value* t = ice->find("turn"); t != nullptr && t->is_array()) {
            for (const json::Value& u : t->array()) {
                net::TurnServer ts;
                ts.url = text_of(u, "url");
                ts.username = text_of(u, "username");
                ts.credential = text_of(u, "credential");
                if (!ts.url.empty()) turn_.push_back({text_of(u, "region"), text_of(u, "relay"), std::move(ts)});
            }
        }
        ice_known_ = true;
    }
    if (const json::Value* list = m.find("relays"); list != nullptr && list->is_array()) parse_relays(*list);
    if (const json::Value* list = m.find("regions"); list != nullptr && list->is_array()) {
        regions_.clear();
        for (const json::Value& r : list->array()) {
            sh::coop::Api::Region region;
            region.id = text_of(r, "id");
            region.name = text_of(r, "name");
            const json::Value* online = r.find("online");
            region.online = online == nullptr || !online->is_bool() || online->boolean();
            if (!region.id.empty()) regions_.push_back(std::move(region));
        }
    }
}

void MasterClient::open_lobby(const Room& room) {
    json::Value v = object({{"op", str("create")},
                            {"lookup", str(room.lookup)},
                            {"listed", json::Value::from_bool(room.listed)},
                            {"name", str(room.name)},
                            {"max_players", json::Value::from_integer(room.max_players)},
                            {"story", str(room.story)},
                            {"difficulty", json::Value::from_integer(room.difficulty)},
                            {"relay", str(room.relay)}});
    if (room.listed) v.set("code", str(room.code));
    if (room.listed && !room.password_salt.empty() && !room.password_verifier.empty()) {
        v.set("password_salt", str(room.password_salt));
        v.set("password_verifier", str(room.password_verifier));
    }
    json::Value mods = json::Value::empty_array();
    for (const sh::coop::FoundGame::Mod& mod : room.mods) {
        mods.array_mut().push_back(
            object({{"id", str(mod.id)}, {"version", str(mod.version)}, {"hash", str(mod.hash)}}));
    }
    v.set("mods", mods);
    send(json::write(v));
}

void MasterClient::update_lobby(const std::vector<sh::coop::FoundGame::Player>& roster, bool started,
                                const std::string& map) {
    json::Value list = json::Value::empty_array();
    for (const sh::coop::FoundGame::Player& p : roster) {
        list.array_mut().push_back(object({{"name", str(p.name)}, {"character", str(p.character)}}));
    }
    send(json::write(object(
        {{"op", str("update")}, {"roster", list}, {"started", json::Value::from_bool(started)}, {"map", str(map)}})));
}

void MasterClient::set_ping(int ms) {
    send(json::write(object({{"op", str("update")}, {"ping", json::Value::from_integer(std::clamp(ms, -1, 9999))}})));
}

void MasterClient::set_name(const std::string& name) {
    send(json::write(object({{"op", str("update")}, {"name", str(name)}})));
}

void MasterClient::set_closed(bool closed) {
    send(json::write(object({{"op", str("update")}, {"closed", json::Value::from_bool(closed)}})));
}

std::unique_ptr<net::RouteSource> MasterClient::host_routes() { return std::make_unique<MasterSource>(shared_); }

void MasterClient::find(const std::string& lookup) {
    send(json::write(object({{"op", str("find")}, {"lookup", str(lookup)}})));
}

void MasterClient::join_public(const std::string& lobby, const std::string& verifier) {
    json::Value v = object({{"op", str("join")}, {"lobby", str(lobby)}});
    if (!verifier.empty()) v.set("password_verifier", str(verifier));
    send(json::write(v));
}

std::shared_ptr<net::SignalRoute> MasterClient::route_to_host() {
    return std::make_shared<MasterRoute>(shared_, "host");
}

std::shared_ptr<net::SignalRoute> MasterClient::route_to(const std::string& peer) {
    if (peer.empty() || peer == "host") return nullptr;
    return std::make_shared<MasterRoute>(shared_, peer);
}

void MasterClient::request_list(const std::string& query) {
    // Every version: the browser shows the others greyed (they cannot be joined) rather than hiding them.
    json::Value v = object({{"op", str("list")}});
    if (!query.empty()) v.set("q", str(query));
    send(json::write(v));
}

void MasterClient::request_relays() { send(R"({"op":"relays"})"); }

void MasterClient::add_ice(net::IceSettings& ice, const std::string& relay) const {
    const auto add_stun = [&ice](const std::string& url) {
        if (std::find(ice.stun.begin(), ice.stun.end(), url) == ice.stun.end()) ice.stun.push_back(url);
    };
    for (const std::string& s : stun_) add_stun(s);
    // Every relay answers STUN too: the master's own list may be empty.
    for (const sh::coop::RelayRow& r : relays_) {
        if (!r.stun.empty()) add_stun("stun:" + r.stun);
    }
    // Even a room that asked for no relay of its own gets TURN: a player behind a strict NAT has no other way.
    if (turn_.empty()) return;
    // The ICE agent takes two TURN servers at most: the one asked for first, then the least loaded other.
    constexpr std::size_t kRelays = 2;
    for (const Turn& t : turn_) {
        if ((t.relay == relay || t.region == relay) && ice.turn.size() < kRelays) ice.turn.push_back(t.server);
    }
    for (const Turn& t : turn_) {
        if (ice.turn.size() >= kRelays) break;
        bool taken = false;
        for (const net::TurnServer& have : ice.turn) taken = taken || have.url == t.server.url;
        if (!taken) ice.turn.push_back(t.server);
    }
}

}  // namespace sh::features::coop
