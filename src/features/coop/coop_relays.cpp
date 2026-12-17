// SPDX-License-Identifier: GPL-3.0-or-later
//
// The relays of a multiplayer session (docs/coop/architecture.md, section 3, Relays). A room says which relay its
// links go through: "all" (each joiner his own), "auto" (the host's nearest, chosen when the room is made) or one by
// its id. The host measures its round trip to every relay when the room opens and every minute after, tells the
// master (whose list shows each room's ping as the host's part and the viewer's own added) and its joiners (in the
// Lobby message). A joiner of an "all" room adds his own round trip to each relay to the host's and makes his link
// over the relay with the shortest sum; while playing he measures again now and then, and when another relay's way is
// clearly shorter than the round trip his link has now, his link moves there: a new link over that relay is made
// beside the old one, takes over once it proved the room key, and the old one is read until what was on its way came
// (net::NetSession::renew_link). Each joiner has his own relay; the host answers each move as it answers any new link.
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cstdio>

#include "engine/log/sh_log.h"
#include "features/coop/coop_master.h"
#include "features/coop/coop_session.h"
#include "net/discovery/stun_ping.h"
#include "net/session/net_session.h"

namespace sh::features::coop {

namespace {

constexpr std::uint64_t kHostMeasureEveryMs = 60000;   // the host's round trips to the relays, measured again
constexpr std::uint64_t kJoinMeasureEveryMs = 20000;   // a joiner's, while his link goes through a relay
constexpr std::uint64_t kPingsToJoinersMs = 30000;     // the host's round trips go with a Lobby at least this often
constexpr int kPingsChangedMs = 10;                    // a change of this much is told at once
constexpr std::uint64_t kSwitchDwellMs = 60000;        // a link stays on its relay at least this long
constexpr int kSwitchVotes = 2;                        // measurements in a row that must agree on a move
constexpr int kSwitchMarginMs = 30;                    // a better way must be shorter by this much
constexpr int kSwitchMarginPercent = 25;               // or by this share of the round trip, whichever is more
constexpr std::uint64_t kSwitchSettleMs = 3000;        // after a move its new round trip is logged this much later

int ping_of(const std::vector<std::pair<std::string, int>>& list, const std::string& id) {
    for (const auto& [relay, ms] : list) {
        if (relay == id) return ms;
    }
    return -1;
}

bool differs(const std::vector<std::pair<std::string, int>>& a, const std::vector<std::pair<std::string, int>>& b) {
    if (a.size() != b.size()) return true;
    for (const auto& [id, ms] : a) {
        const int other = ping_of(b, id);
        if (other < 0 || std::abs(other - ms) >= kPingsChangedMs) return true;
    }
    return false;
}

// The relay with the shortest way host to joiner (both round trips known), and that sum; "" when none.
std::pair<std::string, int> shortest(const std::vector<std::pair<std::string, int>>& own,
                                     const std::vector<std::pair<std::string, int>>& host) {
    std::pair<std::string, int> best{"", -1};
    for (const auto& [id, ms] : own) {
        const int theirs = ping_of(host, id);
        if (ms < 0 || theirs < 0) continue;
        if (best.second < 0 || ms + theirs < best.second) best = {id, ms + theirs};
    }
    return best;
}

}  // namespace

std::vector<std::pair<std::string, int>> Session::own_pings() const {
    std::vector<std::pair<std::string, int>> out;
    for (const sh::coop::RelayRow& r : relays()) {
        if (r.ping_ms >= 0) out.emplace_back(r.id, r.ping_ms);
    }
    return out;
}

std::string Session::join_relay() const {
    if (!master_ || !master_->room()) return chosen_relay();
    const sh::coop::FoundGame& room = *master_->room();
    if (room.relay != "all" && !room.relay.empty() && room.relay != "auto") return room.relay;
    std::vector<std::pair<std::string, int>> host = host_relay_pings_;
    if (host.empty()) host = room.host_pings;
    const auto best = shortest(own_pings(), host);
    return best.first.empty() ? chosen_relay() : best.first;
}

void Session::fill_lobby_relays(net::Lobby& lobby) {
    if (!hosting_ || host_relay_pings_.empty()) return;
    // Only when they changed, and now and then for who came since: the Lobby goes out every two seconds.
    const std::uint64_t now = SDL_GetTicks();
    if (!relay_pings_changed_ && now - relay_pings_sent_ms_ < kPingsToJoinersMs) return;
    relay_pings_changed_ = false;
    relay_pings_sent_ms_ = now;
    for (const auto& [id, ms] : host_relay_pings_) {
        if (lobby.relay_pings.size() >= net::kMaxRelayPings) break;
        lobby.relay_pings.push_back({id, static_cast<std::uint16_t>(std::clamp(ms, 0, 9999))});
    }
}

void Session::take_lobby_relays(const net::Lobby& lobby) {
    if (hosting_ || lobby.relay_pings.empty()) return;
    host_relay_pings_.clear();
    for (const net::RelayPing& p : lobby.relay_pings) host_relay_pings_.emplace_back(p.relay, p.ms);
}

void Session::relay_frame(std::uint64_t now) {
    if (!master_ || master_->relays().empty()) return;
    const bool running = pinger_ && pinger_->running();
    if (hosting_) {
        if (!running && (relays_measured_ms_ == 0 || now - relays_measured_ms_ >= kHostMeasureEveryMs)) {
            measure_relays();
            relays_measured_ms_ = now;
            relays_measuring_ = true;
        } else if (relays_measuring_ && !running) {
            relays_measuring_ = false;
            const std::vector<std::pair<std::string, int>> mine = own_pings();
            if (!mine.empty() && differs(mine, host_relay_pings_)) {
                host_relay_pings_ = mine;
                relay_pings_changed_ = true;
                master_->set_pings(mine);
                broadcast_lobby(false);
            }
        }
        return;
    }
    if (!net_ || (phase_ != Phase::Lobby && phase_ != Phase::Playing)) return;
    if (link_relay_.empty()) {
        link_relay_ = join_relay();
        last_switch_ms_ = now;
    }
    const sh::coop::FoundGame* room = master_->room() ? &*master_->room() : nullptr;
    if (room == nullptr || (room->relay != "all" && !room->relay.empty())) return;
    if (host_relay_pings_.empty()) host_relay_pings_ = room->host_pings;
    relay_switch_check(now);
}

void Session::relay_switch_check(std::uint64_t now) {
    int rtt = -1;
    std::string path;
    for (const net::PeerInfo& p : net_->peers()) {
        if (p.index == 0 && !p.mesh) {
            rtt = p.ping_ms;
            path = p.path;
        }
    }
    // A move under way: done when the renewal is over, its link the new one or the old one still.
    if (switch_gen_ > 0) {
        if (net_->renewing(0)) return;
        if (net_->link_generation(0) == switch_gen_) {
            SH_LOG_INFO(NET, "[NET] relay switch from %s to %s: the new link carries the game (round trip was %d ms, "
                             "%d ms expected)",
                        link_relay_.c_str(), switch_to_.c_str(), switch_old_ms_, switch_estimate_ms_);
            link_relay_ = switch_to_;
            switch_done_ms_ = now;
        } else {
            SH_LOG_WARN(NET, "[NET] relay switch to %s failed: the link stays on %s", switch_to_.c_str(),
                        link_relay_.c_str());
        }
        switch_gen_ = 0;
        last_switch_ms_ = now;
        return;
    }
    if (switch_done_ms_ != 0 && now - switch_done_ms_ >= kSwitchSettleMs) {
        switch_done_ms_ = 0;
        SH_LOG_INFO(NET, "[NET] relay switch done: round trip %d ms on %s, %d ms before", rtt, link_relay_.c_str(),
                    switch_old_ms_);
    }
    // Only a link that goes through a relay has another relay to go through.
    const bool relayed = path.rfind("relay", 0) == 0;
    const bool running = pinger_ && pinger_->running();
    if (!running && relayed && (relays_measured_ms_ == 0 || now - relays_measured_ms_ >= kJoinMeasureEveryMs)) {
        measure_relays();
        relays_measured_ms_ = now;
        relays_measuring_ = true;
        return;
    }
    if (!relays_measuring_ || running) return;
    relays_measuring_ = false;
    const auto best = shortest(own_pings(), host_relay_pings_);
    const int margin = std::max(kSwitchMarginMs, rtt * kSwitchMarginPercent / 100);
    if (!relayed || rtt < 0 || best.first.empty() || best.first == link_relay_ || best.second + margin >= rtt) {
        switch_votes_ = 0;
        return;
    }
    ++switch_votes_;
    SH_LOG_INFO(NET, "[NET] relay %s looks shorter: %d ms expected against %d ms now on %s (%d of %d)",
                best.first.c_str(), best.second, rtt, link_relay_.c_str(), switch_votes_, kSwitchVotes);
    if (switch_votes_ < kSwitchVotes || now - last_switch_ms_ < kSwitchDwellMs) return;
    switch_votes_ = 0;
    net::IceSettings over = ice();
    over.turn.clear();
    master_->add_one_relay(over, best.first);
    if (over.turn.empty()) return;
    // Only that relay: the new link goes through it or is not made.
    over.relay_only = true;
    const int gen = net_->renew_link(0, over);
    if (gen < 0) return;
    switch_gen_ = gen;
    switch_to_ = best.first;
    switch_old_ms_ = rtt;
    switch_estimate_ms_ = best.second;
    last_switch_ms_ = now;
    SH_LOG_INFO(NET, "[NET] relay switch from %s to %s begins: round trip %d ms, %d ms expected", link_relay_.c_str(),
                best.first.c_str(), rtt, best.second);
}

}  // namespace sh::features::coop
