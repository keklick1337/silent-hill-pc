// SPDX-License-Identifier: GPL-3.0-or-later
//
// The multiplayer session of this game (docs/coop/architecture.md): the lobby, the start, and while playing the
// partners' bodies, the shared flags, items, doors and scenes, the monsters, death and revival. It answers sh.coop
// (engine/coop/coop_api.h) and the console's coop_* commands.
//
// Nothing of it runs in a single-player game: install() only registers the API and the commands; the network, the
// hooks of the game (engine/coop/coop_link.h, the hook bus) and every per-frame step exist from host() or join() to
// leave().
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "engine/console/registry.h"
#include "engine/coop/coop_api.h"
#include "engine/coop/coop_link.h"
#include "engine/coop/remote_body.h"
#include "engine/hooks/hook_bus.h"
#include "net/discovery/lan_discovery.h"
#include "net/discovery/stun_ping.h"
#include "net/protocol/messages.h"
#include "render/overlay/overlay.h"

namespace sh::net {
class NetSession;
class RouteSource;
class SignalRoute;
struct IceSettings;
}  // namespace sh::net

namespace sh::features::coop {

class MasterClient;

// Registers sh.coop and the console commands. Nothing else.
void install();
void register_commands(sh::console::Registry& registry);
// Every frame (main_frame.json hook "coop"): returns at once without a session.
void frame();
// After the game's update (hook "coop_screens"): the session's screens drawn in the game's own menu look, into the
// frame the update drew (its pause menu). Nothing without a session.
void draw_screens();

struct Partner {
    int index = 0;
    std::string name;
    std::string character;
    std::string platform;
    bool ready = false;
    bool alive = true;
    std::uint16_t flags = 0;
    std::int32_t health = 0;
    std::string map;
    sh::coop::RemoteBody body;
    std::uint64_t last_state_ms = 0;
    std::vector<sh::net::KitEntry> items;  // his inventory as he last sent it (the host's save keeps it)
};

// One monster as the peers agree on it: its slot and type on the map, and who simulates it.
struct SharedEnemy {
    std::string chara;
    int owner = 0;
    sh::net::EnemyState state;  // the owner's newest report
    std::uint64_t at_ms = 0;
};

class Session final : public sh::coop::Api {
public:
    Session();
    ~Session() override;

    // sh::coop::Api
    sh::coop::Status status() const override;
    Result<void> host(bool listed) override;
    Result<void> join(const std::string& target) override;
    void leave() override;
    Result<void> download_mods() override;
    Result<void> set_ready(bool ready) override;
    Result<void> pick_character(const std::string& id) override;
    Result<void> set_difficulty(int difficulty) override;
    Result<void> set_story(const std::string& story) override;
    Result<void> start() override;
    std::vector<SaveRow> saves() const override;
    Result<void> start_save(const std::string& slot) override;
    void search() override;
    std::vector<sh::coop::FoundGame> games() const override;
    std::vector<Character> characters() const override;
    Result<void> give(const std::string& item, int count) override;
    bool can_give(const std::string& item) const override;

    Result<void> set_cheats(bool allowed) override;
    void set_relay(const std::string& region) override;
    std::vector<Region> relay_regions() const override;
    std::vector<StoryRow> stories() const override;
    std::string clipboard() const override;
    void copy(const std::string& text) override;
    void browse(const std::string& source, const std::string& query) override;
    sh::coop::BrowserState browser() const override;
    void stop_browsing() override;
    std::vector<sh::coop::RelayRow> relays() const override;
    void measure_relays() override;
    Result<void> host_room(const sh::coop::HostOptions& options) override;
    Result<void> join_room(const std::string& target, const std::string& password) override;
    Result<void> join_code(const std::string& code) override;
    Result<void> join_address(const std::string& address, const std::string& password) override;
    Result<void> pick_save() override;
    std::string picked_save() const override { return picked_save_; }
    void clear_picked_save() override { picked_save_.clear(); }
    std::string nickname() const override;
    std::string setting(const std::string& key) const override;
    Result<void> set_setting(const std::string& key, const std::string& value) override;
    // The title came back from the load screen that picked a save for Create: the Multiplayer screen opens again.
    void pick_frame();
    Result<void> start_on(const std::string& map);
    void set_next_code(const std::string& canonical) { next_code_ = canonical; }
    bool active() const { return phase_ != Phase::Off && phase_ != Phase::Failed; }
    bool playing() const { return phase_ == Phase::Playing; }
    // Something to do each frame: a session, a master answer awaited, a search running.
    bool busy() const { return active() || browser_ != nullptr || scanner_ != nullptr || pending_ != Pending::None; }
    void frame();
    // A start with a session's mods (engine/mods/session_mods.h) joins its host again once the title shows.
    void rejoin_frame();
    // Connect by address with a password: the join again once the host named its salt.
    void retry_frame();
    void pump();  // the network alone, from a loop that holds the main loop
    std::string describe() const;

    // Voice, chat and the session's pause menu (coop_voice.cpp, coop_chat.cpp, coop_pause.cpp): attached while the
    // game is played, like the world.
    void attach_comms();
    void detach_comms();
    void comms_frame(std::uint64_t now_ms);
    void comms_overlay();
    std::string comms_describe() const;
    void take_voice(int peer, const sh::net::Voice& v);
    void take_chat(int peer, const sh::net::Chat& c);
    void send_voice(const sh::net::Voice& v);
    Result<void> say(const std::string& text);
    bool lobby_closed() const override { return lobby_closed_; }
    Result<void> set_lobby_closed(bool closed) override;
    std::vector<VoiceRow> voices() const override;
    Result<void> set_voice(const std::string& name, int volume, bool muted) override;
    bool hosting() const { return hosting_; }
    int local_index() const { return local_index_; }
    // This game's own player or a partner, by player index ("" when there is none).
    std::string name_of(int index) const;
    std::string character_of(int index) const;
    std::vector<int> partner_indices() const;

    // The game's hooks (coop_link.h): static entries that reach the session.
    static bool gate_event(int event, int sys_state, int param);
    static void draw_partners();
    static bool player_died();
    static bool cheats_blocked();
    static void draw_overlay();
    static std::vector<sh::coop::MapMarker> map_markers();
    static bool player_hidden();
    static int give_max_hook(int item, int count);
    static void give_hook(int item, int count);
    static std::vector<sh::coop::SavedPartner> save_partners_hook();
    static void load_partners_hook(const std::vector<sh::coop::SavedPartner>& partners);
    std::vector<sh::net::KitEntry> own_items() const;
    void inventory_frame(std::uint64_t now);
    void take_inventory(int peer, const sh::net::Inventory& m);
    void restore_items(const std::vector<sh::net::KitEntry>& items);
    void send_restore(int peer);

private:
    enum class Phase { Off, Hosting, Connecting, Lobby, Mods, Playing, Failed };

    Result<void> open_host(std::unique_ptr<sh::net::RouteSource> source, const std::string& lobby_id, bool listed);
    Result<void> open_join(std::shared_ptr<sh::net::SignalRoute> route, const std::string& code,
                           const std::string& lobby_id);
    void fail(const std::string& key, const std::string& detail);
    void pending_frame(std::uint64_t now);
    void network_frame(std::uint64_t now);
    void close_all(const std::string& why_key, const std::string& detail);
    sh::net::IceSettings ice() const;
    // The relay a host or joiner goes through: a relay id, "auto" resolved to the lowest measured ping (or the master's
    // choice while nothing is measured), "" none.
    std::string chosen_relay() const;
    // The room key of the session's code, lobby and password.
    sh::net::Digest session_key(const std::string& lobby_id) const;
    // The names every player is shown by: duplicates numbered (Harry 1, Harry 2), in the order of the players.
    std::map<int, std::string> shown_names() const;
    void update_master_room();
    void report_host_ping();
    // The host's lobby without a master: an 8-symbol code anyone typing it can use, no password.
    void become_direct();
    // A master's refusal while joining as a text key and detail.
    void fail_master(const MasterClient& m);

    void on_event_joined(int peer);
    void on_event_left(int peer, const std::string& why);
    void on_message(int peer, const sh::net::Message& m);
    void broadcast_lobby();
    std::string free_character(const std::string& wanted, int for_index) const;
    // `save_file`: the save the game loads instead of the new game (a session begun from a save).
    void begin_game(const std::string& save_file = {});
    // A joiner's start from the host's save: the snapshot as it arrives, then his own save made of it.
    void take_snapshot_begin(const sh::net::BlobBegin& b);
    void take_snapshot_chunk(const sh::net::BlobChunk& c);
    std::string joiner_save_file(std::uint32_t blob);

    // Mods from the host (coop_mods.cpp): the host serves its guests' requests, a guest fetches and verifies them.
    struct ModServe;
    struct ModFetch;
    bool admit_mod_guest(const sh::net::Hello& hello);
    void on_mods_only();
    void on_mod_guest(int peer);
    bool forget_mod_guest(int peer, const std::string& why);
    void mods_frame();
    void take_mod_request(int peer, const sh::net::ModRequest& r);
    void take_mod_list(int peer, const sh::net::ModList& m);
    void take_blob_begin(int peer, const sh::net::BlobBegin& b);
    void take_blob_chunk(int peer, const sh::net::BlobChunk& c);
    void request_next_mod();
    void complete_mod();
    void finish_mods();
    void fail_mods(const std::string& detail);
    void mods_status(sh::coop::Status& s) const;
    void reset_mods();

    // World (coop_world.cpp).
    void attach_world();
    void detach_world();
    void world_frame(std::uint64_t now_ms);
    void world_under_screen();
    void send_player_state();
    sh::net::PlayerState own_state() const;
    std::vector<int> watchable() const;
    void spectate_frame(std::uint64_t now_ms);
    void late_start(int peer);
    std::vector<sh::net::KitEntry> late_kit() const;
    void take_player_state(int peer, const sh::net::PlayerState& s, std::uint64_t now_ms);
    void on_flag(const std::string& name, bool value);
    void take_flags(int peer, const sh::net::Flags& f);
    void on_pickup(sh::hooks::Event& ev);
    void take_give(int peer, const sh::net::Give& g);
    void take_event_start(int peer, const sh::net::EventStart& e);
    bool gate(int event, int sys_state, int param);
    void run_pending_events();
    void enemies_frame(std::uint64_t now_ms);
    void take_enemies(int peer, const sh::net::EnemyStates& e, std::uint64_t now_ms);
    void take_enemy_hit(int peer, const sh::net::EnemyHit& h);
    void on_npc_damage(int slot, std::int32_t amount);
    void push_apart();
    void checksum_frame();
    void take_checksum(int peer, const sh::net::Checksum& c);
    void send_full_flags(int peer);
    void on_death();
    void take_down(int peer, const sh::net::PlayerDown& d);
    void take_revive(int peer, const sh::net::Revive& r);
    void revive_here();
    void give_kit();
    void draw_partner_bodies();
    void overlay();
    // Out of a shared game (the title, or playing on alone after it ended): the newest notice, whole and in any
    // language, at the top of the screen.
    void title_notice();
    std::string local_map() const;
    std::uint32_t flags_crc() const;
    std::string glb_of(const std::string& character) const;
    void notice(const char* key, const std::string& value = {});

    Phase phase_ = Phase::Off;
    bool hosting_ = false;
    std::unique_ptr<sh::net::NetSession> net_;
    std::unique_ptr<MasterClient> master_;
    std::unique_ptr<MasterClient> browser_;   // the public list while searching
    std::uint64_t browser_unseen_ms_ = 0;     // since when no menu shows the browser (0: one does)
    std::string browse_source_ = "internet";  // "internet", "lan" or "all" (coop_search)
    std::string browse_query_;
    std::string browser_error_;  // the master could not even be asked
    std::uint64_t browse_since_ms_ = 0;
    std::unique_ptr<sh::net::StunPinger> pinger_;
    std::vector<std::string> pinged_;  // the relay ids the pinger measures
    // Create's choices: the room's name, its password (host) or the one typed (joiner), the save it begins from.
    std::string room_name_;
    std::string password_;
    std::string password_salt_;
    std::optional<sh::net::Digest> password_key_;
    int requested_max_ = 0;  // 0: coop.json's max_players
    std::string host_save_;
    std::string picked_save_;
    bool pick_pending_ = false;
    std::uint64_t pick_since_ms_ = 0;
    std::string shown_name_;  // a joiner's own name as the host numbered it
    enum class Pending { None, HostLobby, Join };
    Pending pending_ = Pending::None;
    std::unique_ptr<sh::net::RouteSource> pending_source_;
    std::uint64_t pending_since_ms_ = 0;
    bool join_requested_ = false;
    std::string code_;
    std::string next_code_;
    std::string lobby_id_ = "direct";
    std::string address_;
    // Connect by address: the password typed for it, the salt each host asked a password with (its PasswordRequired),
    // and a join to try again with the password once its salt arrived.
    std::string join_password_;
    std::map<std::string, std::string> address_salts_;
    std::string retry_address_;
    std::string error_;
    std::uint16_t port_ = 0;
    bool listed_ = false;
    std::string relay_ = "auto";
    std::string room_relay_;    // the relay the host's room named on the master ("auto": the lowest ping)
    int sent_host_ping_ = -1;   // the host's ping to it as last told to the master
    bool host_pinged_ = false;  // the host measured its relays once
    int checks_ = 0, checks_matched_ = 0, repairs_ = 0;  // the host's checksums a joiner compared
    std::string notice_text_;  // the newest notice, on screen for a few seconds
    std::uint64_t notice_ms_ = 0;

    // The lobby.
    std::string name_;
    std::string character_;
    bool ready_ = false;
    int local_index_ = 0;
    int max_players_ = 4;
    int difficulty_ = 0;
    std::string story_;
    std::string start_map_;
    bool from_save_ = false;  // the session began from the host's save: no starting kit for what the save holds
    // The host's save as a joiner receives it (Start names it by its blob id).
    struct Snapshot {
        std::uint32_t id = 0;
        std::uint32_t size = 0;
        sh::net::Digest hash{};
        std::string bytes;
    };
    Snapshot snapshot_;
    bool allow_cheats_ = false;
    std::map<int, Partner> partners_;

    // Finding games.
    std::unique_ptr<sh::net::LanAnnouncer> announcer_;
    std::unique_ptr<sh::net::LanScanner> scanner_;

    // Play.
    bool world_attached_ = false;
    bool kit_given_ = false;
    bool wears_model_ = false;
    bool dead_ = false;
    bool closing_screen_ = false;  // he is dying under a screen, which was asked to close
    // A dead player watches a living partner: whom, and where he fell (what the others are told while he is out).
    static constexpr int kWatchingNobody = 1000;  // out, and no living partner on this map to watch
    int watching_ = -1;
    std::uint64_t died_ms_ = 0;
    sh::net::PlayerState fallen_;
    std::optional<sh::net::PlayerState> last_state_;  // what the others were told last, repeated under a menu
    bool applying_remote_ = false;
    std::vector<sh::hooks::Token> hook_tokens_;
    std::uint32_t last_pose_tick_ = 0;
    std::uint32_t last_enemy_tick_ = 0;
    std::uint32_t last_checksum_tick_ = 0;
    std::set<int> local_flags_;  // pickup flags of items each player takes for himself
    std::vector<sh::net::FlagChange> flag_out_;
    struct PendingEvent {
        std::string map;
        int event = 0;
        std::uint64_t until_ms = 0;
    };
    std::deque<PendingEvent> pending_events_;
    std::set<int> allowed_events_;  // events the host started that this game runs now (the gate lets them through)
    std::uint64_t wait_notice_ms_ = 0;
    std::map<int, SharedEnemy> enemies_;  // by NPC slot
    std::string enemies_map_;
    std::uint32_t repair_requested_tick_ = 0;
    std::uint64_t last_flag_sent_ms_ = 0;
    bool start_sync_ = false;  // a joiner asked for the host's flags at the start and waits for them
    // A player who joined a game in progress: where he arrives (beside the host) and what he is given.
    bool late_ = false;
    std::vector<sh::net::KitEntry> late_kit_;
    std::int32_t late_x_ = 0, late_z_ = 0;
    std::int16_t late_yaw_ = 0;
    // The inventory a joiner last told the host, and what a loaded save gives back (host: by player name; joiner:
    // the items waiting for his game to start).
    std::vector<sh::net::KitEntry> sent_items_;
    std::uint64_t last_inventory_ms_ = 0;
    std::map<std::string, sh::coop::SavedPartner, std::less<>> restore_;
    std::optional<std::vector<sh::net::KitEntry>> restore_items_;
    bool lobby_closed_ = false;  // the host closed the lobby (the session's pause menu): no new players
    // Mods from the host: what the host serves to each guest, and what this joiner fetches.
    std::map<int, std::unique_ptr<ModServe>> mod_serves_;
    std::unique_ptr<ModFetch> fetch_;
    std::vector<sh::net::ModInfo> own_mods_;  // the host's, as its Hello compares them
    std::uint32_t next_blob_ = 0;
    bool rejoin_checked_ = false;
    // A start with a session's mods joins again: the lobby it comes back to, and whether its screen is open yet.
    struct Rejoin {
        std::string character;
        bool ready = false;
        std::uint64_t since_ms = 0;
        bool menu_open = false;
    };
    std::optional<Rejoin> rejoin_;
};

Session& session();
// The colour of a character's name (chat, markers): the hue of his map arrow, light (coop.json map_hue).
sh::overlay::Color character_colour(const std::string& character, float alpha);

}  // namespace sh::features::coop
