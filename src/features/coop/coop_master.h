// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's side of the master server (server/master, docs/coop/protocol.md section 5): one WebSocket that opens a
// lobby or finds one, lists public games, hands out STUN and short-lived TURN credentials, and carries the WebRTC
// signaling between the host and each joiner. It never carries game traffic. Every call returns at once; answers
// arrive through update() on the following frames.
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "engine/coop/coop_api.h"
#include "net/session/net_session.h"
#include "net/transport/peer_link.h"

namespace sh::net {
class SignalSocket;
}
namespace sh::json {
class Value;
}

namespace sh::features::coop {

// The master server in use: coop_master_url, or the build's default (SH_COOP_MASTER_URL) when that is empty; "off"
// means none. Empty: no master server.
std::string master_url();
// The build's default master server (SH_COOP_MASTER_URL).
std::string default_master_url();

class MasterClient {
public:
    // nullptr when `url` is empty.
    static std::unique_ptr<MasterClient> create(const std::string& url, const std::string& game_version);
    ~MasterClient();

    void update();
    void close();
    // The connection broke or the master refused (a text for the log and the player); empty while all is well.
    const std::string& error() const { return error_; }
    // The master's error code of the last refusal ("not_found", "locked", "bad_password", ...; "disconnected" when the
    // connection broke), and its numbers: lookups or passwords left, seconds until a lockout ends.
    const std::string& error_code() const { return error_code_; }
    int error_left() const { return error_left_; }
    int error_retry_s() const { return error_retry_s_; }
    void clear_error();
    // The master answered hello: the connection works.
    bool welcomed() const { return welcomed_; }
    bool closed() const;

    // A host's room (docs/coop/protocol.md section 5.1). `code` goes to the master only for a listed room (the master
    // hands it to who joins from the list); a private room is found by `lookup` alone.
    struct Room {
        std::string lookup, code;
        bool listed = false;
        std::string name;
        int max_players = 4;
        std::string password_salt, password_verifier;  // a public room's password, both or neither
        std::string story;
        int difficulty = 0;
        std::string relay;  // "", "auto" or a relay id
        std::vector<sh::coop::FoundGame::Mod> mods;
    };
    void open_lobby(const Room& room);
    const std::optional<std::string>& lobby_id() const { return lobby_; }
    // What the browser shows of the host's room as it changes.
    void update_lobby(const std::vector<sh::coop::FoundGame::Player>& roster, bool started, const std::string& map);
    // The host's round trip to the room's relay, for the browser's ping column (-1 unknown).
    void set_ping(int ms);
    // The host closed or opened the lobby during the game: a closed one is off the list and refuses joiners.
    void set_closed(bool closed);
    // The host renamed the room (a master older than the rename keeps the old name in its list).
    void set_name(const std::string& name);
    // The host's round trip to each relay ("all" rooms): every joiner adds his own and takes the shortest sum.
    void set_pings(const std::vector<std::pair<std::string, int>>& pings);
    // A joiner: the room as the master described it with `found` or `joined` (its relay, the host's pings).
    const std::optional<sh::coop::FoundGame>& room() const { return room_; }
    // The STUN servers and the TURN server of the relay `relay` alone (a link moved to that relay).
    void add_one_relay(sh::net::IceSettings& ice, const std::string& relay) const;
    // The host's direct port seen from the internet: the master connects back to the address it sees this game at.
    void probe(int port);
    // "ip:port" when that connection went through (others on the internet can join by it); empty before the answer
    // and when it did not.
    const std::string& external_address() const { return external_address_; }
    // The joiners who came through the master, each a signaling route of its own.
    std::unique_ptr<sh::net::RouteSource> host_routes();

    // A joiner: the lobby of a code (by its lookup value), or a public one by its id (the answer carries its code).
    void find(const std::string& lookup);
    // `verifier`: of a room with a password (room::password_verifier), "" without.
    void join_public(const std::string& lobby, const std::string& verifier = {});
    // A room with a password answered without the right verifier: its salt ("" none asked).
    const std::string& password_salt() const { return password_salt_; }
    const std::optional<std::string>& found_lobby() const { return found_; }
    const std::optional<std::string>& public_code() const { return public_code_; }
    // The master answered the join: the host knows of this joiner, the ICE servers are known.
    bool joined() const { return joined_; }
    // His place in the room as the master gave it, and the password verifier he joined with (the seat file).
    const std::string& seat() const { return seat_; }
    const std::string& join_verifier() const { return join_verifier_; }
    // A game started again: its next join shows this seat and takes that place at once.
    void set_seat(const std::string& seat) { seat_ = seat; }
    std::shared_ptr<sh::net::SignalRoute> route_to_host();
    // Another member of the lobby by his master id (the mesh of a master session).
    std::shared_ptr<sh::net::SignalRoute> route_to(const std::string& peer);

    // The public rooms of this version whose name contains `query`.
    void request_list(const std::string& query = {});
    bool list_arrived() const { return list_arrived_; }
    const std::vector<sh::coop::FoundGame>& listed() const { return listed_; }
    void request_relays();
    const std::vector<sh::coop::RelayRow>& relays() const { return relays_; }

    // The STUN servers (the master's and every relay's) and two TURN servers: the relay asked for first (a relay or
    // region id), then the least loaded other ("" and "auto" the two the master lists first, which it orders by
    // load); TURN credentials are valid for a few hours. With two relays a link made again after one relay died
    // goes through the other.
    void add_ice(sh::net::IceSettings& ice, const std::string& relay) const;
    // The relay regions the master named in its welcome or with a list of games.
    const std::vector<sh::coop::Api::Region>& regions() const { return regions_; }
    bool ice_known() const { return ice_known_; }

    struct Shared;

private:
    MasterClient() = default;
    void send(const std::string& text);
    void on_text(const std::string& text);

    void parse_relays(const sh::json::Value& list);
    // (Joiner in a session) the connection broke: connect and join again, true while that is still tried.
    bool rejoin();

    std::shared_ptr<sh::net::SignalSocket> socket_;
    std::shared_ptr<Shared> shared_;
    std::vector<std::string> outbox_;  // until the socket is open
    std::string error_;
    std::string error_code_;
    int error_left_ = -1;
    int error_retry_s_ = 0;
    bool welcomed_ = false;
    bool list_arrived_ = false;
    std::uint64_t last_ping_ms_ = 0;
    std::string password_salt_;
    std::vector<sh::coop::RelayRow> relays_;
    std::optional<std::string> lobby_;
    std::optional<std::string> found_;
    std::optional<std::string> public_code_;
    std::vector<sh::coop::FoundGame> listed_;
    std::vector<std::string> stun_;
    struct Turn {
        std::string region, relay;
        sh::net::TurnServer server;
    };
    std::vector<Turn> turn_;
    std::vector<sh::coop::Api::Region> regions_;
    std::string external_address_;
    std::optional<sh::coop::FoundGame> room_;
    bool ice_known_ = false;
    bool joined_ = false;
    std::string url_, version_;
    std::string join_verifier_;
    std::string seat_;  // his place in the room the master gave him with `joined`, shown when he joins again
    std::uint64_t rejoin_since_ms_ = 0;
    std::uint64_t rejoin_try_ms_ = 0;
    bool rejoining_ = false;
};

// Joiners from two places at once: the host's own port and the master.
std::unique_ptr<sh::net::RouteSource> combine_routes(std::unique_ptr<sh::net::RouteSource> a,
                                                     std::unique_ptr<sh::net::RouteSource> b);

}  // namespace sh::features::coop
