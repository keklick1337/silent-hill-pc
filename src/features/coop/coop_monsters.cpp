// SPDX-License-Identifier: GPL-3.0-or-later
//
// The monsters of a multiplayer game (docs/coop/architecture.md, section 4, Monsters). A monster is known in every
// game by its spawn group on the map and its type, whatever NPC slot each game put it in. One game runs it, its
// owner's: the host gives it to the player it goes for (pick_owner: the nearest, with hysteresis). Every other game
// near it runs the same AI on its own copy as a prediction (with the owner's player standing in for its own, and its
// own random generator, seeded alike everywhere) and brings the copy towards the owner's reports, set forward by
// their age. A monster another game reports and this one lacks (an event of that player's spawned it, it walked here)
// is spawned here as that game spawned it. A game that holds a monster nobody runs runs it and says so; one that lets
// its monster go (its player went away) says that too, and the host gives it to another.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "audio/game/game_sound_driver.h"
#include "engine/chara/chara_library.h"
#include "engine/chara/runtime/chara_data.h"
#include "engine/coop/coop_link.h"
#include "engine/coop/monster_sync.h"
#include "engine/entities/character_record.h"
#include "engine/game_state/game_state.h"
#include "engine/game_state/game_state_world.h"
#include "engine/ids/game_numbers.h"
#include "engine/log/sh_log.h"
#include "engine/player/harry_states.h"
#include "engine/player/player.h"
#include "features/coop/coop_data.h"
#include "features/coop/coop_session.h"
#include "net/session/net_session.h"

extern "C" void PcCombat_RemoteStrike(int slot, int attack, const std::int32_t* point, std::int32_t damage,
                                      const std::int32_t* push, const std::int32_t* from);

namespace sh::features::coop {

namespace net = sh::net;
namespace gs = sh::game_state;
namespace ent = sh::entities;

namespace {

// A report older than this says nothing of where the monster is now: no copy is spawned from it.
constexpr std::uint64_t kFreshReportMs = 1500;
// An entry this game has no copy of and heard nothing of this long is forgotten.
constexpr std::uint64_t kForgetMs = 6000;
// A game that let a monster go is not given it again this soon.
constexpr std::uint64_t kReleaseHoldMs = 2000;
// How often a copy that could not be spawned is tried again, and how long a game that is to run a monster it cannot
// spawn tries before it lets it go.
constexpr std::uint64_t kShowRetryMs = 500;
constexpr std::uint64_t kShowGiveUpMs = 2000;
// A release goes out in this many reports (the reports may be lost on the way).
constexpr int kReleaseReports = 3;
constexpr int kGroups = 32;
// A copy its own game's scripts took away as soon as it came is not spawned again this soon.
constexpr std::uint64_t kShowBackOffMs = 8000;

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

std::uint32_t tick() { return static_cast<std::uint32_t>(gs::tick_count()); }

std::string chara_name(int chara_id) {
    const sh::chara::CharacterDef* def = sh::chara::type_def(chara_id);
    return def != nullptr ? def->folder : std::string();
}

bool is_enemy(int chara_id) {
    const sh::chara::CharacterDef* def = sh::chara::type_def(chara_id);
    return def != nullptr && def->enemy;
}

std::int64_t dist2(std::int32_t ax, std::int32_t az, std::int32_t bx, std::int32_t bz) {
    const std::int64_t dx = static_cast<std::int64_t>(ax) - bx;
    const std::int64_t dz = static_cast<std::int64_t>(az) - bz;
    return dx * dx + dz * dz;
}

bool within(std::int32_t ax, std::int32_t az, std::int32_t bx, std::int32_t bz, std::int32_t radius) {
    return dist2(ax, az, bx, bz) <= static_cast<std::int64_t>(radius) * radius;
}

// Why no copy may appear in this game now, or nullptr: in play, and under the screens and messages the world runs
// on under in a session (a monster near a player in his inventory still comes for him), not in a scene, a load or
// an event's own step, whose scripts move the map's characters themselves.
const char* copy_held() {
    if (!gs::map_events_loaded()) return "the map's events are not loaded";
    const gs::GameState g = gs::game_state();
    if (g == gs::GameState::InventoryScreen || g == gs::GameState::PaperMapScreen ||
        g == gs::GameState::OptionScreen || g == gs::GameState::LoadStatusScreen) {
        return nullptr;
    }
    if (g != gs::GameState::InGame) return "a scene or a load holds this game";
    switch (gs::sys_state()) {
        case gs::SysState::Gameplay:
        case gs::SysState::OptionsMenu:
        case gs::SysState::StatusMenu:
        case gs::SysState::MapScreen:
        case gs::SysState::ReadMessage:
        case gs::SysState::GamePaused:
            return nullptr;
        case gs::SysState::LoadOverlay:
        case gs::SysState::LoadRoom:
            return "a room loads here";
        case gs::SysState::Fmv:
            return "a movie plays here";
        case gs::SysState::GameOver:
            return "the game is over here";
        case gs::SysState::SaveMenu0:
        case gs::SysState::SaveMenu1:
            return "the save screen is open here";
        default:
            return "an event runs here";
    }
}

bool in_scene() {
    const gs::GameState g = gs::game_state();
    if (g == gs::GameState::InventoryScreen || g == gs::GameState::PaperMapScreen ||
        g == gs::GameState::OptionScreen || g == gs::GameState::LoadStatusScreen || g == gs::GameState::MapEvent) {
        return false;
    }
    const gs::SysState s = gs::sys_state();
    if (g == gs::GameState::InGame && (s == gs::SysState::StatusMenu || s == gs::SysState::MapScreen ||
                                       s == gs::SysState::OptionsMenu || s == gs::SysState::ReadMessage)) {
        return false;
    }
    return g != gs::GameState::InGame || s != gs::SysState::Gameplay;
}

bool player_held() {
    const std::int64_t state = sh::game::player().get(sh::game::PlayerVar::State);
    return gs::chara_health(0) > 0 && state >= sh::game::harry::state::kFirstReaction &&
           state <= sh::game::harry::state::kLastReaction;
}

sh::coop::MonsterSpot spot_of(const net::EnemyState& s) { return {s.x, s.y, s.z, s.yaw}; }

sh::coop::MonsterReport report_of(const net::EnemyState& s) {
    sh::coop::MonsterReport r;
    r.at = spot_of(s);
    r.speed = s.speed;
    r.heading = s.heading;
    return r;
}

bool same_behaviour(int control, int status, const net::EnemyState& s) {
    // A clip's start and its play are one clip (the packed status without bit 0).
    return control == s.control && (status >> 1) == (s.anim_status >> 1);
}

// While it lives, the weapon sounds played key their tones from a partner's weapon bank (`bank`: his Effects' own).
class WeaponSounds {
public:
    explicit WeaponSounds(const std::string& bank) {
        if (!bank.empty()) sh::audio::set_weapon_slot_override(sh::audio::partner_weapon_slot(bank));
    }
    ~WeaponSounds() { sh::audio::set_weapon_slot_override(-1); }
    WeaponSounds(const WeaponSounds&) = delete;
    WeaponSounds& operator=(const WeaponSounds&) = delete;
};

}  // namespace

// ---- the tables ---------------------------------------------------------------------------------------------------

void Session::enemy_map_frame() {
    const std::string map = local_map();
    if (map == enemies_map_) return;
    // The host keeps what the others report of the map he leaves (they still play there); his copies are gone.
    if (hosting_ && !enemies_map_.empty()) {
        for (auto& [key, e] : enemies_) e.slot = 0;
        far_enemies_[enemies_map_] = std::move(enemies_);
    }
    enemies_.clear();
    engine_keys_.clear();
    if (hosting_) {
        const auto far = far_enemies_.find(map);
        if (far != far_enemies_.end()) {
            enemies_ = std::move(far->second);
            far_enemies_.erase(far);
        }
    }
    enemies_map_ = map;
}

int Session::enemy_key(int slot, const gs::NpcSpawnInfo& info, const std::string& chara) const {
    // A body put back where it fell is this game's own picture of a death that has played.
    if (info.statue) return -1;
    if (!info.console) return info.group >= 0 && info.group < kGroups ? info.group : -1;
    const auto own = engine_keys_.find(slot);
    if (own != engine_keys_.end() && own->second.first == info.serial) return own->second.second;
    return sh::coop::engine_spawn_key(chara, info.x, info.z, info.state_step);
}

SharedEnemy* Session::bind_enemy(int slot, std::uint64_t now) {
    if (slot < 1 || slot > gs::kNpcSlots) return nullptr;
    const int chara = gs::chara_id(slot);
    if (chara <= 0 || !is_enemy(chara)) return nullptr;
    const gs::NpcSpawnInfo info = gs::npc_spawn_info(slot);
    const std::string name = chara_name(chara);
    const int key = enemy_key(slot, info, name);
    if (key < 0) return nullptr;
    enemy_map_frame();
    auto it = enemies_.find(key);
    if (it != enemies_.end() && it->second.slot == slot && it->second.spawn_serial == info.serial &&
        it->second.chara == name) {
        return &it->second;
    }
    // Another live copy here holds the key (another type of the same group, a second spawn at one place): the entry
    // stays with it, this one is this game's own.
    if (it != enemies_.end() && it->second.slot != 0 && it->second.slot != slot && enemy_slot_live(it->second)) {
        return nullptr;
    }
    if (it != enemies_.end() && it->second.chara != name) {
        enemies_.erase(it);  // a mere report of another type gives way
        it = enemies_.end();
    }
    if (it == enemies_.end()) {
        SharedEnemy e;
        e.chara = name;
        e.state.key = static_cast<std::uint16_t>(key);
        e.state.chara = name;
        it = enemies_.emplace(key, std::move(e)).first;
    }
    SharedEnemy& e = it->second;
    e.slot = slot;
    e.spawn_serial = info.serial;
    e.since_ms = now;
    e.apart_ms = e.changed_ms = e.died_here_ms = 0;
    e.corrected_ms = now;
    // Every game's copy starts from the same generator; a report the owner sends later brings this one in step.
    e.random = sh::coop::monster_seed(monster_seed_, enemies_map_, key, name);
    return &e;
}

bool Session::enemy_slot_live(const SharedEnemy& e) const {
    if (e.slot == 0 || gs::chara_id(e.slot) <= 0) return false;
    const gs::NpcSpawnInfo info = gs::npc_spawn_info(e.slot);
    return info.serial == e.spawn_serial && chara_name(gs::chara_id(e.slot)) == e.chara;
}

SharedEnemy* Session::enemy_in(int slot) {
    if (!playing() || slot < 1 || slot > gs::kNpcSlots) return nullptr;
    return bind_enemy(slot, now_ms());
}

const SharedEnemy* Session::enemy_in(int slot) const {
    if (!playing() || slot < 1 || slot > gs::kNpcSlots || enemies_map_ != local_map()) return nullptr;
    const int chara = gs::chara_id(slot);
    if (chara <= 0) return nullptr;
    const gs::NpcSpawnInfo info = gs::npc_spawn_info(slot);
    const std::string name = chara_name(chara);
    const auto it = enemies_.find(enemy_key(slot, info, name));
    if (it == enemies_.end() || it->second.slot != slot || it->second.spawn_serial != info.serial ||
        it->second.chara != name) {
        return nullptr;
    }
    return &it->second;
}

bool Session::on_map(int index, const std::string& map) const {
    if (index == local_index_) return !dead_ && local_map() == map;
    const auto p = partners_.find(index);
    return p != partners_.end() && p->second.alive && p->second.map == map && p->second.body.known();
}

int Session::report_age(const SharedEnemy& e, std::uint64_t now) const {
    const int owner_ping = e.owner == 0 ? 0 : ping_of(e.owner);
    const int own_ping = hosting_ ? 0 : ping_of(local_index_);
    return sh::coop::report_age_ms(now >= e.at_ms ? now - e.at_ms : 0, owner_ping, own_ping);
}

// ---- each tick of play ----------------------------------------------------------------------------------------------

net::EnemyState Session::own_report(int key, SharedEnemy& e, std::uint64_t now) const {
    const sh::coop::Rules& r = rules();
    net::EnemyState s;
    s.key = static_cast<std::uint16_t>(key);
    s.chara = e.chara;
    const ent::Vec3 pos = gs::chara_position(e.slot);
    s.x = pos.x;
    s.y = pos.y;
    s.z = pos.z;
    s.yaw = static_cast<std::int16_t>(gs::chara_rotation(e.slot).y);
    s.health = gs::chara_health(e.slot);
    int control = 0, step = 0, status = 0;
    gs::chara_control(e.slot, &control, &step);
    gs::chara_anim(e.slot, &status, &s.anim_time);
    s.control = static_cast<std::uint8_t>(control);
    s.step = static_cast<std::uint8_t>(step);
    s.anim_status = static_cast<std::uint8_t>(status);
    s.target = static_cast<std::uint8_t>(local_index_);
    s.alert = e.sensed_ms != 0 && now - e.sensed_ms < static_cast<std::uint64_t>(r.monster_target.hunt_ms);
    const gs::NpcSpawnInfo info = gs::npc_spawn_info(e.slot);
    s.spawn_step = static_cast<std::uint8_t>(info.state_step);
    s.ai = static_cast<std::uint8_t>(info.console ? std::clamp(info.ai, 0, 3) : 0);
    gs::chara_motion(e.slot, &s.speed, &s.heading);
    s.random = e.random;
    return s;
}

void Session::enemies_frame(std::uint64_t now) {
    enemy_map_frame();
    const std::string& map = enemies_map_;
    const sh::coop::Rules& r = rules();
    // This game's copies, bound to their entries; an entry whose copy is gone here has none any more.
    for (int slot = 1; slot <= gs::kNpcSlots; ++slot) {
        if (gs::chara_id(slot) > 0) bind_enemy(slot, now);
    }
    for (auto& [key, e] : enemies_) {
        if (e.slot == 0 || enemy_slot_live(e)) continue;
        // A copy this game spawned from a report that its own scripts took away at once (a mod that clears the
        // monsters of its maps) is not spawned again for a while.
        if (e.owner != local_index_ && now - e.since_ms < kShowRetryMs * 4) e.shown_ms = now + kShowBackOffMs;
        // This game freed it (its player went away, a corpse left behind): one it ran goes to another game.
        if (e.owner == local_index_) {
            SH_LOG_INFO(NET, "[COOP] %s (key %d) is gone from this game: another player's game takes it",
                        e.chara.c_str(), key);
            e.release_left = kReleaseReports;
            if (!hosting_) e.owner = -1;
        }
        e.slot = 0;
    }
    net::EnemyStates out;
    out.map = map;
    for (auto it = enemies_.begin(); it != enemies_.end();) {
        const int key = it->first;
        SharedEnemy& e = it->second;
        if (e.slot == 0 && e.release_left == 0 && e.owner != local_index_ && now - std::max(e.at_ms, e.since_ms) > kForgetMs) {
            it = enemies_.erase(it);
            continue;
        }
        ++it;
        const ent::Vec3 pos = e.slot != 0 ? gs::chara_position(e.slot) : ent::Vec3{e.state.x, e.state.y, e.state.z};
        if (hosting_) {
            if (e.release_left > 0) {
                // The host lets go of his own: the others take it as from a joiner's release.
                e.release_left = 0;
                e.released_by = local_index_;
                e.released_ms = now;
                e.owner = -1;
            }
            if (pick_owner(e, pos, map, now) && e.owner != local_index_ && e.at_ms != 0) {
                net::EnemyState s = e.state;
                s.target = static_cast<std::uint8_t>(e.owner);
                s.released = false;
                out.enemies.push_back(s);
            }
        } else if (e.slot != 0 && e.owner < 0 && now - e.since_ms >= static_cast<std::uint64_t>(r.enemy_claim_ms) +
                                                                   static_cast<std::uint64_t>(std::max(ping_of(local_index_), 0))) {
            // Nobody runs it as far as the host told: this game does, and says so (the host gives it to the first).
            SH_LOG_INFO(NET, "[COOP] %s (key %d) has no owner: this game runs it", e.chara.c_str(), key);
            e.owner = local_index_;
        }
        if (e.slot == 0) {
            if (e.release_left > 0) {
                net::EnemyState s = e.state;
                s.key = static_cast<std::uint16_t>(key);
                s.target = static_cast<std::uint8_t>(local_index_);
                s.released = true;
                out.enemies.push_back(s);
                --e.release_left;
            }
            show_reported(key, e, now);
            continue;
        }
        const std::int32_t health = gs::chara_health(e.slot);
        if (e.owner == local_index_) {
            e.release_left = 0;
            net::EnemyState s = own_report(key, e, now);
            if (health > 0) e.lived = true;
            e.state = s;
            e.at_ms = now;
            out.enemies.push_back(s);
            continue;
        }
        // A copy (the hits on it went to every game as they landed: player_hit_hook; its place: correct_copy).
        if (e.at_ms == 0 || e.owner < 0) continue;
        const std::int32_t copy =
            sh::coop::copy_health(health, e.state.health, std::exchange(e.health_rose, false), e.lived);
        if (copy != health) gs::set_chara_health(e.slot, copy);
        // A copy killed here first takes the monster, so it dies in every game; a moment's wait lets the owner's report
        // of a monster that only hides its health (the Twinfeeler going under) catch up.
        constexpr std::uint64_t kDiedFirstMs = 500;
        if (!sh::coop::copy_died_first(copy, e.state.health, e.lived)) {
            e.died_here_ms = 0;
        } else if (e.died_here_ms == 0) {
            e.died_here_ms = now;
        } else if (now - e.died_here_ms >= kDiedFirstMs) {
            net::EnemyState s = own_report(key, e, now);
            s.health = copy;
            if (hosting_) {
                SH_LOG_INFO(NET, "[COOP] %s (key %d) died here before player %d's: this game runs it now",
                            e.chara.c_str(), key, e.owner);
                e.owner = local_index_;
                e.owner_since_ms = now;
                e.died_here_ms = 0;
                e.state = s;  // dead with this game: pick_owner keeps it here
                continue;     // reported as this game's from the next frame
            }
            out.enemies.push_back(s);  // the host gives it to this game (host_takes)
            continue;
        }
        if (hosting_ && now - e.at_ms < kFreshReportMs) {
            // The host passes on what the owner reported, with the owner it decided (take_enemies passed each report
            // on as it came; this one stands in for a report lost on the way).
            net::EnemyState s = e.state;
            s.target = static_cast<std::uint8_t>(e.owner);
            s.released = false;
            out.enemies.push_back(s);
        }
    }
    // The host also decides for the maps he is not on, from what their games report.
    if (hosting_) {
        for (auto m = far_enemies_.begin(); m != far_enemies_.end();) {
            net::EnemyStates far;
            far.map = m->first;
            for (auto it = m->second.begin(); it != m->second.end();) {
                SharedEnemy& e = it->second;
                if (now - e.at_ms > kForgetMs) {
                    it = m->second.erase(it);
                    continue;
                }
                const ent::Vec3 pos{e.state.x, e.state.y, e.state.z};
                if (pick_owner(e, pos, m->first, now) && e.owner >= 0) {
                    net::EnemyState s = e.state;
                    s.target = static_cast<std::uint8_t>(e.owner);
                    s.released = false;
                    far.enemies.push_back(s);
                }
                ++it;
            }
            for (std::size_t i = 0; i < far.enemies.size(); i += 12) {
                net::EnemyStates part;
                part.map = far.map;
                part.enemies.assign(far.enemies.begin() + static_cast<std::ptrdiff_t>(i),
                                    far.enemies.begin() + static_cast<std::ptrdiff_t>(std::min(i + 12, far.enemies.size())));
                net_->broadcast(part, tick());
            }
            m = m->second.empty() ? far_enemies_.erase(m) : std::next(m);
        }
    }
    if (out.enemies.empty() || map.empty()) return;
    // Long lists go in parts that fit the unreliable channel.
    for (std::size_t i = 0; i < out.enemies.size(); i += 12) {
        net::EnemyStates part;
        part.map = out.map;
        part.enemies.assign(out.enemies.begin() + static_cast<std::ptrdiff_t>(i),
                            out.enemies.begin() + static_cast<std::ptrdiff_t>(std::min(i + 12, out.enemies.size())));
        if (hosting_) {
            net_->broadcast(part, tick());
        } else {
            net_->send(0, part, tick());
        }
    }
}

// A monster another game reports, of which this game has no copy: spawned here as that game spawned it (its group,
// type and spawn step) where it stands now, when this player is near it or this game is to run it. A dead one, an old
// report or a type this map has not loaded spawns nothing.
void Session::show_reported(int key, SharedEnemy& e, std::uint64_t now) {
    if (e.at_ms == 0 || e.slot != 0) return;
    const bool mine = e.owner == local_index_;
    const auto give_up = [&](const char* why) {
        e.not_shown = why;
        if (!mine || now - e.at_ms < kShowGiveUpMs) return;
        SH_LOG_INFO(NET, "[COOP] %s (key %d) cannot be run here (%s): another player's game takes it",
                    e.chara.c_str(), key, why);
        e.release_left = kReleaseReports;
        if (!hosting_) e.owner = -1;
        e.at_ms = now;  // the release goes out with its last report
    };
    if (!mine && now - e.at_ms > kFreshReportMs) {
        e.not_shown = "no fresh report";
        return;
    }
    if ((e.lived && e.state.health <= 0) || e.state.health < 0) {
        e.not_shown = "dead";
        return;
    }
    if (e.owner < 0) {
        e.not_shown = "nobody runs it";
        return;
    }
    if (dead_) {
        e.not_shown = "this player is out";
        return;
    }
    if (const char* held = copy_held(); held != nullptr) {
        e.not_shown = held;
        return;
    }
    if (now < e.shown_ms + kShowRetryMs) return;
    e.shown_ms = now;
    const sh::coop::Rules& r = rules();
    const sh::coop::MonsterSpot at = sh::coop::predicted_spot(report_of(e.state), report_age(e, now), r.enemy_lead_ms);
    const ent::Vec3 me = gs::chara_position(0);
    if (!within(at.x, at.z, me.x, me.z, r.enemy_show_distance)) {
        give_up("its player is far from it");
        return;
    }
    const int chara = sh::ids::chara_number(e.chara.c_str());
    // A script's or the console's spawn loads its type as the spawner's did; a map's group is of the map's types.
    const bool resident = chara > 0 && gs::chara_model_loaded(chara) && gs::chara_anim_slot(chara) >= 0;
    if (chara <= 0 || (key < kGroups && !resident)) {
        give_up("its type is not loaded on this map");
        return;
    }
    const ent::Vec3 place{at.x, at.y, at.z};
    const int slot = key < kGroups ? gs::spawn_npc_of_group(chara, key, e.state.spawn_step, place, at.yaw)
                                   : gs::spawn_npc_engine(chara, e.state.spawn_step, e.state.ai, place, at.yaw);
    if (slot == 0) {
        give_up("no room for it");
        return;
    }
    // A spawn without a group is known here by the key of the game that spawned it, not by where it stands now.
    if (key >= kGroups) engine_keys_[slot] = {gs::npc_spawn_info(slot).serial, key};
    SharedEnemy* bound = bind_enemy(slot, now);
    if (bound != &e) {
        e.not_shown = "its spawn here is known as another";
        return;
    }
    SH_LOG_INFO(NET, "[COOP] %s (key %d) spawned here in slot %d as player %d's game has it, at (%.2f, %.2f)%s",
                e.chara.c_str(), key, slot, e.state.target, at.x / 4096.0, at.z / 4096.0,
                mine ? ": this game runs it" : "");
    if (mine && e.lived) {
        // It takes the owner's place in its story at once: its state, its generator, its health.
        gs::set_chara_behaviour(slot, e.state.control, e.state.step, e.state.anim_status);
        e.random = e.state.random;
    }
}

// Every frame: a copy is brought towards where its owner's monster stands now, set forward from the report by the
// report's age along its motion, and its behaviour towards the owner's (follow_owner).
void Session::follow_frame(std::uint64_t now) {
    if (enemies_map_ != local_map()) return;
    for (auto& [key, e] : enemies_) {
        if (e.slot == 0 || e.at_ms == 0 || e.owner < 0 || e.owner == local_index_) continue;
        if (enemy_in(e.slot) != &e) continue;
        correct_copy(e, now);
        follow_owner(e.slot, e, now);
    }
}

void Session::correct_copy(SharedEnemy& e, std::uint64_t now) {
    const sh::coop::Rules& r = rules();
    const int elapsed = static_cast<int>(std::min<std::uint64_t>(now - e.corrected_ms, 200));
    e.corrected_ms = now;
    if (elapsed <= 0) return;
    // A dying or dead monster plays its death where it fell here.
    if (gs::chara_health(e.slot) <= 0) return;
    const ent::Vec3 pos = gs::chara_position(e.slot);
    const sh::coop::MonsterSpot here{pos.x, pos.y, pos.z, static_cast<std::int16_t>(gs::chara_rotation(e.slot).y)};
    const sh::coop::MonsterSpot target =
        sh::coop::predicted_spot(report_of(e.state), report_age(e, now), r.enemy_lead_ms);
    const sh::coop::CopyStep step = sh::coop::copy_step(here, target, elapsed, r);
    if (!step.moved) return;
    gs::set_chara_position(e.slot, ent::Vec3{step.at.x, step.at.y, step.at.z});
    gs::set_chara_rotation_y(e.slot, step.at.yaw);
    if (step.snapped) {
        SH_LOG_DEBUG(NET, "[COOP] %s (key %d) here was %.1f m from its owner's: put there", e.chara.c_str(),
                     e.state.key,
                     std::sqrt(static_cast<double>(dist2(here.x, here.z, target.x, target.z))) / 4096.0);
    }
}

// ---- the hooks of the running game ----------------------------------------------------------------------------------

// Another game runs the monster in `slot`: this game's copy only shows it and strikes nobody here (its blows land on
// the owner's player there), so a monster near several players hurts one of them at a time, as alone it hurts Harry.
bool Session::monster_copy_hook(int slot) {
    Session& s = session();
    const SharedEnemy* e = s.enemy_in(slot);
    return e != nullptr && e->owner >= 0 && e->owner != s.local_index_;
}

std::int32_t Session::monster_health_hook(int slot, std::int32_t health) {
    const Session& s = session();
    if (!s.playing() || s.monster_health_percent_ == 100 || slot < 1 || slot > gs::kNpcSlots) return health;
    const int chara = gs::chara_id(slot);
    if (chara <= 0 || !is_enemy(chara)) return health;
    const std::int32_t scaled = sh::coop::scaled_health(health, s.monster_health_percent_);
    SH_LOG_INFO(NET, "[COOP] %s (slot %d) set up with %d health: %d at %d%%", chara_name(chara).c_str(), slot, health,
                scaled, s.monster_health_percent_);
    return scaled;
}

std::uint32_t* Session::monster_random_hook(int slot) {
    SharedEnemy* e = session().enemy_in(slot);
    return e != nullptr ? &e->random : nullptr;
}

bool Session::stand_in_of(int slot, sh::coop::StandIn* out) const {
    const SharedEnemy* e = enemy_in(slot);
    if (e == nullptr || e->owner < 0 || e->owner == local_index_ || e->at_ms == 0) return false;
    const auto p = partners_.find(e->owner);
    if (p == partners_.end() || !p->second.alive || !p->second.body.known()) return false;
    const std::string map = local_map();
    const std::uint64_t now = now_ms();
    const int delay = rules().interpolation_ms;
    sh::coop::BodyState b, before;
    if (!p->second.body.sample(now, delay, b) || b.map != map) return false;
    // His speed and heading over the last tenth of a second, as the game keeps them for Harry (a monster that leads
    // its leap aims where he is going).
    constexpr int kSpanMs = 100;
    if (!p->second.body.sample(now, delay + kSpanMs, before) || before.map != map) before = b;
    const double dx = static_cast<double>(b.x) - before.x, dz = static_cast<double>(b.z) - before.z;
    const double d = std::sqrt(dx * dx + dz * dz);
    out->x = b.x;
    out->y = b.y;
    out->z = b.z;
    out->yaw = b.yaw;
    out->move_speed = static_cast<std::int32_t>(std::lround(d * 1000.0 / kSpanMs));
    out->heading = d > 1.0 ? static_cast<std::int16_t>(
                                 static_cast<int>(std::lround(std::atan2(dx, dz) * 2048.0 / 3.14159265358979)) & 0xFFF)
                           : b.yaw;
    out->health = p->second.health > 0 ? p->second.health : b.health;
    out->held = (b.flags & net::player_flag::kHeld) != 0;
    return true;
}

bool Session::monster_target_hook(int slot, sh::coop::StandIn* out) { return session().stand_in_of(slot, out); }

// A monster this game runs changed its behaviour, or a new one came: it is reported at once, not at the next report.
bool Session::behaviour_news() const {
    if (enemies_map_ != local_map()) return true;
    for (int slot = 1; slot <= gs::kNpcSlots; ++slot) {
        const int chara = gs::chara_id(slot);
        if (chara <= 0 || !is_enemy(chara)) continue;
        const SharedEnemy* e = enemy_in(slot);
        if (e == nullptr) {
            // A new spawn here, unless another monster holds its key (it stays this game's own) or it is no shared
            // one (a body put back where it fell).
            const gs::NpcSpawnInfo info = gs::npc_spawn_info(slot);
            const int key = enemy_key(slot, info, chara_name(chara));
            if (key < 0) continue;
            const auto held = enemies_.find(key);
            if (held != enemies_.end() && held->second.slot != 0 && held->second.slot != slot) continue;
            return true;
        }
        if (e->owner != local_index_ || e->at_ms == 0) continue;
        int control = 0, step = 0, status = 0;
        std::int32_t time = 0;
        gs::chara_control(slot, &control, &step);
        gs::chara_anim(slot, &status, &time);
        if (!same_behaviour(control, status, e->state)) return true;
    }
    return false;
}

void Session::follow_owner(int slot, SharedEnemy& e, std::uint64_t now) {
    const sh::coop::Rules& r = rules();
    const sh::chara::CharacterDef* def = sh::chara::type_def(gs::chara_id(slot));
    if (r.monster_target.copy_follow_ms <= 0 || def == nullptr || def->spawn_kind != "enemy") return;
    int control = 0, step = 0, status = 0;
    std::int32_t time = 0;
    gs::chara_control(slot, &control, &step);
    gs::chara_anim(slot, &status, &time);
    if (same_behaviour(control, status, e.state) || e.state.health <= 0 || gs::chara_health(slot) <= 0) {
        e.apart_ms = 0;
        e.changed_ms = 0;
        return;
    }
    if (e.apart_ms == 0) e.apart_ms = now;
    // The owner's monster went on to a new state that this copy's AI has not reached (yet): taken after
    // copy_catch_s. A copy whose own AI went somewhere else: taken back after copy_follow_s.
    const bool missed =
        e.changed_ms != 0 && now - e.changed_ms >= static_cast<std::uint64_t>(r.monster_target.copy_catch_ms);
    const bool drifted = now - e.apart_ms >= static_cast<std::uint64_t>(r.monster_target.copy_follow_ms);
    if (!missed && !drifted) return;
    gs::set_chara_behaviour(slot, e.state.control, e.state.step, e.state.anim_status);
    // Its generator goes with it: from here the copy rolls what the owner's rolled after that report.
    e.random = e.state.random;
    e.apart_ms = 0;
    e.changed_ms = 0;
    SH_LOG_DEBUG(NET, "[COOP] %s (slot %d) here took its owner's state %d/%d, clip %d (was %d/%d, clip %d)",
                 e.chara.c_str(), slot, e.state.control, e.state.step, e.state.anim_status >> 1, control, step,
                 status >> 1);
}

// The monster passes to this game: it goes on from its owner's last report (what the copy lacks of it: the state, the
// generator, the place; handover), with the health the two agree on, hunting when the owner's hunted.
void Session::take_over(SharedEnemy& e, const net::EnemyState& last, std::uint64_t now) {
    const sh::coop::Rules& r = rules();
    if (e.slot != 0 && e.at_ms != 0 && gs::chara_health(e.slot) > 0 && last.health > 0) {
        int control = 0, step = 0, status = 0;
        std::int32_t time = 0;
        gs::chara_control(e.slot, &control, &step);
        gs::chara_anim(e.slot, &status, &time);
        const ent::Vec3 pos = gs::chara_position(e.slot);
        const sh::coop::MonsterSpot here{pos.x, pos.y, pos.z, static_cast<std::int16_t>(gs::chara_rotation(e.slot).y)};
        const sh::coop::MonsterSpot target =
            sh::coop::predicted_spot(report_of(last), report_age(e, now), r.enemy_lead_ms);
        const sh::coop::Handover h =
            sh::coop::handover(control, status >> 1, last.control, last.anim_status >> 1, here, target, r);
        if (h.behaviour) gs::set_chara_behaviour(e.slot, last.control, last.step, last.anim_status);
        if (h.random) e.random = last.random;
        if (h.place) {
            gs::set_chara_position(e.slot, ent::Vec3{target.x, target.y, target.z});
            gs::set_chara_rotation_y(e.slot, target.yaw);
        }
        const std::int32_t health = gs::chara_health(e.slot);
        const std::int32_t agreed = sh::coop::copy_health(health, last.health, false, e.lived);
        if (agreed != health) gs::set_chara_health(e.slot, agreed);
        SH_LOG_INFO(NET, "[COOP] %s (key %d) passes to this game%s%s%s", e.chara.c_str(), last.key,
                    h.behaviour ? ", in its owner's state" : "", h.place ? ", at its owner's place" : "",
                    last.alert ? ", hunting" : "");
    }
    e.apart_ms = e.changed_ms = e.died_here_ms = 0;
    if (!last.alert) return;
    e.hunt_until_ms = now + static_cast<std::uint64_t>(r.monster_target.hunt_ms);
}

// A monster's AI looks or listens for this game's player. The owner's game remembers when it found him (its reports
// say it hunts); one taken over from a hunt finds him while he is within hunt_m, as the old target was found.
bool Session::monster_senses_hook(int slot, bool sensed) {
    Session& s = session();
    SharedEnemy* e = s.enemy_in(slot);
    if (e == nullptr) return sensed;
    if (e->owner >= 0 && e->owner != s.local_index_) {
        // A copy looks for the partner it goes for: it finds him when its owner's AI did.
        sh::coop::StandIn t;
        return sensed || (e->state.alert && s.stand_in_of(slot, &t));
    }
    const std::uint64_t now = now_ms();
    if (sensed) {
        e->sensed_ms = now;
        return true;
    }
    if (now >= e->hunt_until_ms || s.dead_) return false;
    const ent::Vec3 at = gs::chara_position(slot);
    const ent::Vec3 me = gs::chara_position(0);
    return within(at.x, at.z, me.x, me.z, rules().monster_target.hunt_radius);
}

// ---- what the others report -----------------------------------------------------------------------------------------

bool Session::host_takes(int peer, const std::string& map, EnemyTable& table, const net::EnemyState& s,
                         std::uint64_t now) {
    auto it = table.find(s.key);
    if (it != table.end() && it->second.chara != s.chara) {
        if (it->second.slot != 0) return false;  // the host's own live monster of that group keeps it
        table.erase(it);
        it = table.end();
    }
    if (it == table.end()) {
        SharedEnemy e;
        e.chara = s.chara;
        e.state = s;
        it = table.emplace(s.key, std::move(e)).first;
    }
    SharedEnemy& e = it->second;
    if (s.released) {
        if (e.owner != peer) return false;
        SH_LOG_INFO(NET, "[COOP] player %d's game let %s (key %d) go", peer, s.chara.c_str(), s.key);
        e.owner = -1;
        e.released_by = peer;
        e.released_ms = now;
        e.state = s;
        e.state.released = false;
        e.at_ms = now;
        const ent::Vec3 pos = e.slot != 0 ? gs::chara_position(e.slot) : ent::Vec3{s.x, s.y, s.z};
        pick_owner(e, pos, map, now);
        return e.owner >= 0;
    }
    if (e.owner != peer) {
        if (e.owner >= 0 && on_map(e.owner, map)) {
            // A joiner reports only what it runs, or a copy that died in his game before the owner's: his now.
            if (s.target != peer || !sh::coop::copy_died_first(s.health, e.state.health, e.lived)) return false;
            SH_LOG_INFO(NET, "[COOP] %s (key %d) died in player %d's game before player %d's: that game runs it",
                        s.chara.c_str(), s.key, peer, e.owner);
        } else {
            SH_LOG_INFO(NET, "[COOP] player %d's game runs %s (key %d) on %s", peer, s.chara.c_str(), s.key,
                        map.c_str());
        }
        if (e.owner == local_index_ && e.slot != 0) e.release_left = 0;
        e.owner = peer;
        e.owner_since_ms = now;
    }
    if (s.health > e.state.health) e.health_rose = true;
    if (s.health > 0) e.lived = true;
    if (e.at_ms != 0 && !same_behaviour(s.control, s.anim_status, e.state)) e.changed_ms = now;
    e.state = s;
    e.at_ms = now;
    return true;
}

void Session::take_enemies(int peer, const net::EnemyStates& states, std::uint64_t now) {
    enemy_map_frame();
    if (hosting_) {
        const bool here = states.map == enemies_map_;
        EnemyTable& table = here ? enemies_ : far_enemies_[states.map];
        net::EnemyStates forward;
        forward.map = states.map;
        for (const net::EnemyState& s : states.enemies) {
            if (!host_takes(peer, states.map, table, s, now)) continue;
            const SharedEnemy& e = table.at(s.key);
            // Passed on at once with the owner the host decided, not at its own next report: a copy in a third game
            // trails the owner by one hop less.
            net::EnemyState out = e.state;
            out.target = static_cast<std::uint8_t>(std::max(e.owner, 0));
            out.released = false;
            if (e.owner >= 0) forward.enemies.push_back(out);
        }
        if (!here && table.empty()) far_enemies_.erase(states.map);
        if (!forward.enemies.empty() && partners_.size() > 1) net_->broadcast(forward, tick(), peer);
        return;
    }
    if (peer != 0 || states.map != enemies_map_) return;
    for (const net::EnemyState& s : states.enemies) {
        auto it = enemies_.find(s.key);
        if (it != enemies_.end() && it->second.chara != s.chara) {
            if (it->second.slot != 0) continue;  // this game's live monster of that group is another one
            enemies_.erase(it);
            it = enemies_.end();
        }
        if (it == enemies_.end()) {
            SharedEnemy e;
            e.chara = s.chara;
            e.since_ms = now;
            it = enemies_.emplace(s.key, std::move(e)).first;
        }
        SharedEnemy& e = it->second;
        const int before = e.owner;
        e.owner = s.target;
        if (e.owner == local_index_) {
            e.release_left = 0;
            if (before != local_index_) {
                // The host gives it to this game: it goes on from the last report.
                if (e.at_ms == 0 || e.slot == 0) {
                    e.state = s;
                    e.at_ms = now;
                }
                take_over(e, s, now);
            }
            continue;  // this game runs it: its own state is the truth
        }
        if (s.health > e.state.health) e.health_rose = true;
        if (s.health > 0) e.lived = true;
        if (e.at_ms != 0 && !same_behaviour(s.control, s.anim_status, e.state)) e.changed_ms = now;
        e.state = s;
        e.at_ms = now;
    }
}

// This player's attack struck a monster: every other game lands the same hit on its copy (the owner's copy is the
// one that counts), so everyone sees the blood, the reaction and the death; the host remembers who hurt it.
void Session::player_hit_hook(int slot, int attack, const std::int32_t* point, std::int32_t damage,
                              const std::int32_t* push) {
    Session& s = session();
    const SharedEnemy* e = s.enemy_in(slot);
    if (e == nullptr) return;
    net::EnemyHit h;
    h.key = e->state.key;
    h.chara = e->chara;
    h.amount = std::clamp(damage, 0, 4096 * 4096);
    h.attack = std::clamp(attack, 0, 0xFFFF);
    h.player = static_cast<std::uint8_t>(s.local_index_);
    h.point = {point[0], point[1], point[2]};
    h.push = {push[0], push[1], push[2]};
    h.map = s.local_map();
    if (h.map.empty()) return;
    if (s.hosting_) {
        s.net_->broadcast(h, tick());
        s.note_hurt(h.key, h.chara, s.local_index_);
    } else {
        s.net_->send(0, h, tick());
    }
    SH_LOG_INFO(NET, "[COOP] this player hit %s (key %d) for %d with attack %d", h.chara.c_str(), h.key, h.amount,
                attack);
}

void Session::take_enemy_hit(int peer, const net::EnemyHit& h) {
    const int by = hosting_ ? peer : h.player;
    if (hosting_) {
        net::EnemyHit relayed = h;
        relayed.player = static_cast<std::uint8_t>(peer);
        net_->broadcast(relayed, tick(), peer);
    } else if (peer != 0) {
        return;
    }
    if (by == local_index_ || h.map != local_map()) return;
    enemy_map_frame();
    if (hosting_) note_hurt(h.key, h.chara, by);
    const auto it = enemies_.find(h.key);
    if (it == enemies_.end() || it->second.chara != h.chara || it->second.slot == 0) return;
    const SharedEnemy& e = it->second;
    if (enemy_in(e.slot) != &e) return;
    const auto p = partners_.find(by);
    const WeaponSounds bank(p != partners_.end() ? p->second.weapon_bank : std::string());
    const std::int32_t before = gs::chara_health(e.slot);
    std::int32_t from[3] = {h.point[0], h.point[1], h.point[2]};
    if (p != partners_.end() && p->second.body.known()) {
        from[0] = p->second.body.newest().x;
        from[1] = p->second.body.newest().y;
        from[2] = p->second.body.newest().z;
    }
    PcCombat_RemoteStrike(e.slot, h.attack, h.point.data(), h.amount, h.push.data(), from);
    SH_LOG_INFO(NET, "[COOP] player %d hit %s (key %d, %s here) for %d with attack %d (health %d)", by,
                h.chara.c_str(), h.key, e.owner == local_index_ ? "owned" : "a copy", h.amount, h.attack, before);
}

void Session::note_hurt(int key, const std::string& chara, int player) {
    const auto it = enemies_.find(key);
    if (it == enemies_.end() || it->second.chara != chara) return;
    it->second.hurt_by = player;
    it->second.hurt_ms = now_ms();
}

// Whom a monster goes for, as the host decides: of the living players on its map who play (one in a scene has no
// world running under him; under a menu the world goes on), the one with the lowest score by coop.json's
// monster_target (sh::coop::pick_target: the nearest, a wounded one and the one who hurt it lately counted nearer,
// with hysteresis), and never away from a player it holds. Only a player near it (enemy_show_m: his game has a copy
// or makes one) or the one whose game runs it counts; one whose game just let it go does not. Its owner's game runs
// it (its AI only knows that game's player), so it goes for him.
bool Session::pick_owner(SharedEnemy& e, const ent::Vec3& pos, const std::string& map, std::uint64_t now) {
    const sh::coop::Rules& r = rules();
    const sh::coop::TargetRule& rule = r.monster_target;
    // A monster killed stays with the game that killed it while its player is there: its death plays out there, while
    // a copy elsewhere (its script never told of the killing blow) would fight on in a new owner's game. One that
    // only hides its health (the Twinfeeler underground) changes hands again when it shows itself.
    if (e.at_ms != 0 && e.state.health > 0) e.lived = true;
    const bool dead = e.lived && e.state.health <= 0 && e.at_ms != 0;
    if (dead && (e.owner < 0 || on_map(e.owner, map))) return false;
    const bool hurt_lately = e.hurt_by >= 0 && now - e.hurt_ms < static_cast<std::uint64_t>(rule.attacker_ms);
    const bool released_lately = e.released_by >= 0 && now - e.released_ms < kReleaseHoldMs;
    const auto eligible = [&](int player, std::int32_t x, std::int32_t z) {
        if (player == e.owner) return true;
        if (released_lately && player == e.released_by) return false;
        return within(x, z, pos.x, pos.z, r.enemy_show_distance);
    };
    std::vector<sh::coop::TargetCandidate> players;
    bool held = false;
    if (!dead_ && local_map() == map) {
        const ent::Vec3 me = gs::chara_position(0);
        if (eligible(0, me.x, me.z) || (e.slot != 0 && e.owner < 0)) {
            sh::coop::TargetCandidate c;
            c.player = 0;
            c.x = me.x;
            c.z = me.z;
            c.health = gs::chara_health(0);
            c.hurt_it = hurt_lately && e.hurt_by == 0;
            c.busy = in_scene();
            players.push_back(c);
            if (e.owner == 0) held = player_held();
        }
    }
    for (const auto& [i, p] : partners_) {
        if (!p.alive || p.map != map || !p.body.known()) continue;
        const sh::coop::BodyState& b = p.body.newest();
        if (!eligible(i, b.x, b.z)) continue;
        sh::coop::TargetCandidate c;
        c.player = i;
        c.x = b.x;
        c.z = b.z;
        c.health = p.health;
        c.hurt_it = hurt_lately && e.hurt_by == i;
        c.busy = (b.flags & net::player_flag::kInScene) != 0;
        players.push_back(c);
        if (i == e.owner) held = (b.flags & net::player_flag::kHeld) != 0;
    }
    if (players.empty()) {
        // Nobody near it plays there: nobody runs it until someone comes (a game that has it claims it then).
        if (e.owner < 0 || on_map(e.owner, map)) return false;
        SH_LOG_INFO(NET, "[COOP] %s (key %d) on %s: player %d left it, nobody near it", e.chara.c_str(),
                    e.state.key, map.c_str(), e.owner);
        e.owner = -1;
        return false;
    }
    const int current = e.owner >= 0 && on_map(e.owner, map) ? e.owner : -1;
    const int owner = sh::coop::pick_target(rule, pos.x, pos.z, players, current, now - e.owner_since_ms, held);
    if (owner < 0 || owner == e.owner) return false;
    SH_LOG_INFO(NET, "[COOP] %s (key %d) goes for player %d now (was %d)%s%s", e.chara.c_str(), e.state.key, owner,
                e.owner, owner == e.hurt_by && hurt_lately ? ", who hurt it" : "", e.state.alert ? ", hunting" : "");
    const int before = e.owner;
    e.owner = owner;
    e.owner_since_ms = now;
    // The last report of the old owner says where it was and whether it hunted; one that is older says nothing.
    if (owner == local_index_ && before != local_index_ && e.at_ms != 0 &&
        now - e.at_ms < static_cast<std::uint64_t>(rule.hunt_ms)) {
        take_over(e, e.state, now);
    }
    return true;
}

}  // namespace sh::features::coop
