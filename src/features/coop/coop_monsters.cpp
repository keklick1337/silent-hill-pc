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
#include <climits>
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
#include "engine/entities/game/remains_host.h"
#include "engine/game_state/game_state.h"
#include "engine/game_state/game_state_world.h"
#include "engine/ids/game_numbers.h"
#include "engine/log/sh_log.h"
#include "engine/player/harry_states.h"
#include "engine/player/player.h"
#include "engine/world/game/character_world.h"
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
// A game that takes its owner's clip sets it forward by the report's age, at most this far.
constexpr int kClipLeadMs = 2000;
// A copy whose correction a wall has stopped this long is put where its owner's report says (a place the monster
// stands at in the owner's game): its own AI found no way round.
constexpr std::uint64_t kWalledMs = 1000;
// The rays that stop a correction at a wall go this high over the monster's feet (Q12 metres, +Y down): over a kerb
// or a step, under a low ceiling.
constexpr std::int32_t kWallRayHeight = 2048;
// A copy of a monster that lives in the host's game and whose owner's reports have not come for this long is stuck:
// the host's roster sets it right.
constexpr std::uint64_t kStaleReportMs = 3000;
// A monster this game killed and freed is forgotten after this long (longer than a report of it alive can be on its
// way), so that a later one of its group is a new monster.
constexpr std::uint64_t kDeadForgetMs = 20000;
// A copy takes a report's health only once its AI has taken the hits it already has; one its script never takes does
// not hold the report back longer than this.
constexpr std::uint64_t kPendingHitMs = 500;
// The killing blow of a monster dead in its owner's game is waited for this long; then the copy is struck dead.
constexpr std::uint64_t kDeathBlowMs = 1000;
constexpr std::int32_t kLethalDamage = 4096 * 4096;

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

// A type as this game names it (a report may write it another way), "" for one it does not know or that is no enemy.
std::string known_enemy(const std::string& name) {
    const int chara = sh::ids::chara_number(name.c_str());
    return chara > 0 && is_enemy(chara) ? chara_name(chara) : std::string();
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
    e.report_cut = 0;
    e.pending_ms = e.dead_there_ms = 0;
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
    s.strikes = e.strikes;
    return s;
}

void Session::enemies_frame(std::uint64_t now) {
    enemy_map_frame();
    const std::string& map = enemies_map_;
    const sh::coop::Rules& r = rules();
    remains_frame();
    if (hosting_) roster_frame();
    // This game's copies, bound to their entries; an entry whose copy is gone here has none any more.
    for (int slot = 1; slot <= gs::kNpcSlots; ++slot) {
        if (gs::chara_id(slot) > 0) bind_enemy(slot, now);
    }
    for (auto& [key, e] : enemies_) {
        if (e.slot == 0 || enemy_slot_live(e)) continue;
        // A copy this game spawned from a report that its own scripts took away at once (a mod that clears the
        // monsters of its maps) is not spawned again for a while.
        if (e.owner != local_index_ && now - e.since_ms < kShowRetryMs * 4) e.shown_ms = now + kShowBackOffMs;
        // This game freed it (its player went away, a corpse left behind): one it ran goes to another game. A dead one
        // stays dead: handed on, a partner's report sent before its death reached him would make it live again.
        if (e.owner == local_index_ && !(e.lived && e.state.health <= 0)) {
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
        const bool own_dead = e.owner == local_index_ && e.lived && e.state.health <= 0;
        if (e.slot == 0 && e.release_left == 0 && (e.owner != local_index_ || own_dead) &&
            now - std::max(e.at_ms, e.since_ms) > (own_dead ? kDeadForgetMs : kForgetMs)) {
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
            pick_owner(e, pos, map, now);
            if (assignment_waits(e)) {
                net::EnemyState s = e.state;
                s.target = static_cast<std::uint8_t>(e.owner);
                s.released = false;
                out.enemies.push_back(s);
            }
        } else if (e.slot != 0 && e.owner < 0 && !dead_ &&
                   now - e.since_ms >= static_cast<std::uint64_t>(r.enemy_claim_ms) +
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
        std::int32_t copy = health;
        if (copy_takes_health(e, health, now)) {
            const bool rose = std::exchange(e.health_rose, false);
            copy = sh::coop::copy_health(health, e.state.health, rose, e.lived);
            if (rose) {
                e.report_cut = 0;
            } else if (copy < health) {
                e.report_cut += health - copy;
            }
            if (copy != health) gs::set_chara_health(e.slot, copy);
        }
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
        if (hosting_ && now - e.at_ms < kFreshReportMs && !assignment_waits(e)) {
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
                pick_owner(e, pos, m->first, now);
                if (assignment_waits(e)) {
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

// (host) A joiner is to run it and has not reported it since: he is told with every report, as one may be lost.
bool Session::assignment_waits(const SharedEnemy& e) const {
    return hosting_ && e.owner > 0 && e.at_ms != 0 && e.at_ms <= e.owner_since_ms;
}

// Whether a copy takes the health its owner reports now. Not while its AI has a hit to take (the report may hold it
// already). A monster dead there and alive here waits for the killing blow, which plays its death; when none comes it
// is struck dead, as health alone tells no script to die. A boss only hides its health at times: his is taken as is.
bool Session::copy_takes_health(SharedEnemy& e, std::int32_t health, std::uint64_t now) {
    if (gs::chara_pending_damage(e.slot) > 0) {
        if (e.pending_ms == 0) e.pending_ms = now;
        if (now - e.pending_ms < kPendingHitMs) return false;
    } else {
        e.pending_ms = 0;
    }
    const sh::chara::CharacterDef* def = sh::chara::type_def(gs::chara_id(e.slot));
    if (health <= 0 || !e.lived || e.state.health > 0 || def == nullptr || def->spawn_kind != "enemy") {
        e.dead_there_ms = 0;
        return true;
    }
    if (e.dead_there_ms == 0) e.dead_there_ms = now;
    const std::uint64_t waited = now - e.dead_there_ms;
    if (waited < kDeathBlowMs) return false;
    if (waited >= 2 * kDeathBlowMs) return true;  // its script takes no blow: the health at least agrees
    SH_LOG_INFO(NET, "[COOP] %s (key %d) is dead in its owner's game: it dies here", e.chara.c_str(), e.state.key);
    gs::chara_take_damage(e.slot, kLethalDamage);
    return false;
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
    const sh::coop::MonsterSpot at = predicted_now(e, e.state, now);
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
        take_behaviour(slot, e.state, report_age(e, now));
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
    const sh::coop::MonsterSpot target = predicted_now(e, e.state, now);
    sh::coop::CopyStep step = sh::coop::copy_step(here, target, elapsed, r);
    if (!step.moved) {
        e.walled_ms = 0;
        return;
    }
    if (!step.snapped) {
        // A blended step goes no further than a wall on its way: never into it, not even for a frame. One that a wall
        // keeps from its owner's place for long is put there (a place the monster stands at in the owner's game).
        const sh::coop::MonsterSpot stopped = walled(here, step.at);
        if (stopped.x != step.at.x || stopped.z != step.at.z) {
            if (e.walled_ms == 0) e.walled_ms = now;
            if (now - e.walled_ms >= kWalledMs) {
                step.at = target;
                step.snapped = true;
                SH_LOG_DEBUG(NET, "[COOP] %s (key %d) here was walled off from its owner's place: put there",
                             e.chara.c_str(), e.state.key);
            } else {
                const std::int16_t yaw = step.at.yaw;
                step.at = stopped;
                step.at.yaw = yaw;
            }
        } else {
            e.walled_ms = 0;
        }
    }
    if (step.snapped) e.walled_ms = 0;
    gs::set_chara_position(e.slot, ent::Vec3{step.at.x, step.at.y, step.at.z});
    gs::set_chara_rotation_y(e.slot, step.at.yaw);
    if (step.snapped) {
        SH_LOG_DEBUG(NET, "[COOP] %s (key %d) here was %.1f m from its owner's: put there", e.chara.c_str(),
                     e.state.key,
                     std::sqrt(static_cast<double>(dist2(here.x, here.z, target.x, target.z))) / 4096.0);
    }
}

sh::coop::MonsterSpot Session::walled(const sh::coop::MonsterSpot& from, const sh::coop::MonsterSpot& to) {
    const std::int64_t dx = static_cast<std::int64_t>(to.x) - from.x;
    const std::int64_t dz = static_cast<std::int64_t>(to.z) - from.z;
    if (dx * dx + dz * dz < 16) return to;
    const sh::world::Vec3 eye{from.x, from.y - kWallRayHeight, from.z};
    const sh::world::Vec3 way{static_cast<std::int32_t>(dx), to.y - from.y, static_cast<std::int32_t>(dz)};
    const std::int32_t wall = sh::world::game::peek_wall(eye, way);
    return sh::coop::short_of_wall(from, to, wall, rules().enemy_wall_margin);
}

sh::coop::MonsterSpot Session::predicted_now(const SharedEnemy& e, const net::EnemyState& s,
                                             std::uint64_t now) const {
    const sh::coop::MonsterReport report = report_of(s);
    const sh::coop::MonsterSpot ahead = sh::coop::predicted_spot(report, report_age(e, now), rules().enemy_lead_ms);
    // The report's own place is one the monster stood at; its motion set forward may run into a wall it was about to
    // turn at.
    return walled(report.at, ahead);
}

// The owner's behaviour at the time of report `s`, set forward by the report's age: the copy does not start the clip
// over (a blend into it and its first keyframe), it plays on where the owner's monster is in it now.
void Session::take_behaviour(int slot, const net::EnemyState& s, int age_ms) {
    gs::set_chara_behaviour(slot, s.control, s.step, s.anim_status);
    if ((s.anim_status & 1) == 0) return;  // the owner's is blending into its clip: this one blends from its own pose
    int kind = 0;
    sh::coop::ClipSpan clip;
    if (!gs::chara_clip_span(slot, s.anim_status, &kind, &clip.start_keyframe, &clip.end_keyframe, &clip.speed)) {
        return;
    }
    clip.kind = kind == 1 ? sh::coop::ClipSpan::Kind::Once
                          : kind == 2 ? sh::coop::ClipSpan::Kind::Loop : sh::coop::ClipSpan::Kind::Other;
    if (clip.kind == sh::coop::ClipSpan::Kind::Other) return;
    gs::set_chara_clip(slot, s.anim_status,
                       sh::coop::clip_time_after(clip, s.anim_time, std::clamp(age_ms, 0, kClipLeadMs)));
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
        // A blow that landed: the host may give the monster to a partner near him at once.
        if (e->strikes != e->state.strikes) return true;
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
    take_behaviour(slot, e.state, report_age(e, now));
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
        const sh::coop::MonsterSpot target = predicted_now(e, last, now);
        const sh::coop::Handover h =
            sh::coop::handover(control, status >> 1, last.control, last.anim_status >> 1, here, target, r);
        if (h.behaviour) take_behaviour(e.slot, last, report_age(e, now));
        if (h.random) e.random = last.random;
        if (h.place) {
            gs::set_chara_position(e.slot, ent::Vec3{target.x, target.y, target.z});
            gs::set_chara_rotation_y(e.slot, target.yaw);
        }
        const std::int32_t health = gs::chara_health(e.slot);
        const std::int32_t agreed = sh::coop::copy_health(health, last.health, false, e.lived);
        if (agreed != health) gs::set_chara_health(e.slot, agreed);
        if (agreed < health) e.report_cut += health - agreed;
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
    // Its blow landed on the player it goes for, in his game (his own count: not across a change of hands).
    if (e.owner == peer && e.at_ms != 0 && s.strikes != e.state.strikes) {
        e.struck_ms = now;
        SH_LOG_INFO(NET, "[COOP] %s (key %d) struck player %d", s.chara.c_str(), s.key, peer);
    }
    if (e.owner != peer) {
        // A report of it alive from a game that did not run it when it died left before the death reached that game
        // (a slow network): the monster stays dead.
        const std::uint64_t late_ms = kForgetMs + static_cast<std::uint64_t>(std::max(ping_of(peer), 0));
        if (e.lived && e.state.health <= 0 && s.health > 0 && e.at_ms != 0 && now - e.at_ms < late_ms) return false;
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
        e.struck_ms = 0;
    }
    if (s.health > e.state.health) e.health_rose = true;
    if (s.health > 0) e.lived = true;
    if (e.at_ms != 0 && !same_behaviour(s.control, s.anim_status, e.state)) e.changed_ms = now;
    e.state = s;
    e.at_ms = now;
    return true;
}

void Session::take_enemies(int peer, const net::EnemyStates& reported, std::uint64_t now) {
    enemy_map_frame();
    net::EnemyStates states;
    states.map = reported.map;
    for (const net::EnemyState& s : reported.enemies) {
        std::string name = known_enemy(s.chara);
        if (name.empty()) continue;
        states.enemies.push_back(s);
        states.enemies.back().chara = std::move(name);
    }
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
    SharedEnemy& e = it->second;
    if (enemy_in(e.slot) != &e) return;
    const auto p = partners_.find(by);
    const WeaponSounds bank(p != partners_.end() ? p->second.weapon_bank : std::string());
    // A report that overtook this hit has taken it off already.
    const std::int32_t back = std::min(h.amount, e.report_cut);
    if (back > 0) {
        e.report_cut -= back;
        gs::set_chara_health(e.slot, gs::chara_health(e.slot) + back);
    }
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
    // Its body too comes from the game that killed it, as long as that player is in the session.
    if (dead && (e.owner < 0 || e.owner == local_index_ || partners_.count(e.owner) != 0)) return false;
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
    // A blow of it that just landed on its target lets it turn to a partner near him sooner, by the difficulty.
    const int struck_ago = current >= 0 && e.struck_ms != 0
                               ? static_cast<int>(std::min<std::uint64_t>(now - e.struck_ms, INT_MAX))
                               : -1;
    const sh::coop::StrikeSwitch& after_strike = rule.strike_switch(e.chara, gs::save_difficulty());
    const int owner = sh::coop::pick_target(rule, pos.x, pos.z, players, current, now - e.owner_since_ms, held,
                                            struck_ago, &after_strike);
    if (owner < 0 || owner == e.owner) return false;
    const bool after_blow = struck_ago >= 0 && struck_ago < rule.strike_window_ms;
    SH_LOG_INFO(NET, "[COOP] %s (key %d) goes for player %d now (was %d)%s%s%s", e.chara.c_str(), e.state.key, owner,
                e.owner, owner == e.hurt_by && hurt_lately ? ", who hurt it" : "", e.state.alert ? ", hunting" : "",
                after_blow ? ", after its blow on the other" : "");
    const int before = e.owner;
    e.owner = owner;
    e.owner_since_ms = now;
    e.struck_ms = 0;
    // The last report of the old owner says where it was and whether it hunted; one that is older says nothing.
    if (owner == local_index_ && before != local_index_ && e.at_ms != 0 &&
        now - e.at_ms < static_cast<std::uint64_t>(rule.hunt_ms)) {
        take_over(e, e.state, now);
    }
    return true;
}

// A blow of the monster in `slot` landed on this game's player: its next report says so at once (behaviour_news), and
// the host lets it turn to a partner near him sooner (coop.json monster_target after_strike).
void Session::note_strike(int slot) {
    SharedEnemy* e = enemy_in(slot);
    if (e == nullptr || e->owner != local_index_) return;
    ++e->strikes;
    if (hosting_) {
        e->struck_ms = now_ms();
        SH_LOG_INFO(NET, "[COOP] %s (key %d) struck this player", e->chara.c_str(), e->state.key);
    }
}

// ---- the consistency check of the monsters ----------------------------------------------------------------------------

void Session::roster_frame() {
    const std::uint32_t t = tick();
    const std::uint32_t every = static_cast<std::uint32_t>(rules().checksum_every_ticks);
    if (t - last_roster_tick_ < every && t >= last_roster_tick_) return;
    last_roster_tick_ = t;
    for (const auto& [index, p] : partners_) {
        if (p.map.empty() || !p.body.known()) continue;
        const EnemyTable* table = nullptr;
        if (p.map == enemies_map_) {
            table = &enemies_;
        } else if (const auto far = far_enemies_.find(p.map); far != far_enemies_.end()) {
            table = &far->second;
        }
        net::EnemyRoster roster;
        roster.map = p.map;
        if (table != nullptr) {
            for (const auto& [key, e] : *table) {
                if (e.at_ms == 0 || e.chara.empty()) continue;
                if (static_cast<int>(roster.enemies.size()) >= net::kMaxRosterEnemies) break;
                net::RosterEnemy r;
                r.state = e.state;
                r.state.key = static_cast<std::uint16_t>(key);
                r.state.chara = e.chara;
                r.state.target = static_cast<std::uint8_t>(std::max(e.owner, 0));
                r.state.released = false;
                r.owner = static_cast<std::int8_t>(std::clamp(e.owner, -1, net::kMaxPlayers - 1));
                r.lived = e.lived || e.state.health > 0;
                roster.enemies.push_back(std::move(r));
            }
        }
        net_->send(index, roster, t);
    }
}

void Session::take_roster(int peer, const net::EnemyRoster& told, std::uint64_t now) {
    if (hosting_ || peer != 0) return;
    net::EnemyRoster roster;
    roster.map = told.map;
    for (const net::RosterEnemy& h : told.enemies) {
        std::string name = known_enemy(h.state.chara);
        if (name.empty()) continue;
        roster.enemies.push_back(h);
        roster.enemies.back().state.chara = std::move(name);
    }
    enemy_map_frame();
    // Another map's (this player moved on since it left the host), or a game not yet in its world: nothing to compare.
    if (roster.map != enemies_map_ || !kit_given_ || dead_ || copy_held() != nullptr) return;
    ++roster_checks_;
    std::vector<sh::coop::RosterLine> host_lines, own_lines;
    for (const net::RosterEnemy& h : roster.enemies) {
        host_lines.push_back({h.state.key, h.state.chara, h.owner, h.lived && h.state.health <= 0});
    }
    for (const auto& [key, e] : enemies_) {
        if (e.at_ms == 0 && e.slot == 0) continue;
        const bool dead = e.slot != 0 ? gs::chara_health(e.slot) <= 0 && e.lived : e.lived && e.state.health <= 0;
        own_lines.push_back({key, e.chara, e.owner, dead});
    }
    const std::uint32_t host_sum = sh::coop::roster_sum(host_lines);
    const std::uint32_t own_sum = sh::coop::roster_sum(own_lines);
    int apart = 0, repaired = 0;
    // One difference: said when first seen, set right when a later roster shows the same (one roster may cross a
    // change still on its way: a monster that just changed hands, one that died a moment ago), on a slow network only
    // when it has lasted longer than a message goes there and back.
    const std::uint64_t lasting = static_cast<std::uint64_t>(std::max(ping_of(local_index_), 0)) + 1000;
    const auto differ = [&](SharedEnemy& e, int key, std::uint32_t code, const char* what) {
        ++apart;
        if (e.roster_apart != code) {
            e.roster_apart = code;
            e.roster_apart_ms = now;
            SH_LOG_INFO(NET, "[CHECKSUM] monster %s (key %d) on %s differs from the host's: %s", e.chara.c_str(), key,
                        roster.map.c_str(), what);
            return false;
        }
        if (now - e.roster_apart_ms < lasting) return false;
        e.roster_apart = 0;
        ++repaired;
        ++roster_repairs_;
        return true;
    };
    std::vector<int> listed;
    for (const net::RosterEnemy& h : roster.enemies) {
        const int key = h.state.key;
        listed.push_back(key);
        const bool host_dead = h.lived && h.state.health <= 0;
        auto it = enemies_.find(key);
        if (it != enemies_.end() && it->second.chara != h.state.chara) {
            if (it->second.slot != 0) continue;  // this game's live monster of that group is another one
            enemies_.erase(it);
            it = enemies_.end();
        }
        if (it == enemies_.end()) {
            // The host has this game run it, and this game knows nothing of it: nobody runs it.
            if (h.owner != local_index_ || host_dead) continue;
            SharedEnemy fresh;
            fresh.chara = h.state.chara;
            fresh.since_ms = now;
            it = enemies_.emplace(key, std::move(fresh)).first;
        }
        SharedEnemy& e = it->second;
        const bool live_here = e.slot != 0 && gs::chara_health(e.slot) > 0;
        const std::uint32_t tag = static_cast<std::uint32_t>(h.owner + 2) << 8;
        if (h.owner == local_index_ && e.owner != local_index_ && !host_dead) {
            if (!differ(e, key, tag | 1u, "the host has this game run it, this game does not")) continue;
            SH_LOG_INFO(NET, "[CHECKSUM] monster %s (key %d) set right: this game runs it, from the host's state",
                        e.chara.c_str(), key);
            const int before = e.owner;
            e.owner = local_index_;
            if (e.slot == 0 || e.at_ms == 0) {
                e.state = h.state;
                e.at_ms = now;
                e.lived = e.lived || h.lived;
            }
            if (before != local_index_) take_over(e, h.state, now);
        } else if (h.owner != local_index_ && e.owner != h.owner && !host_dead) {
            if (!differ(e, key, tag | 2u, "another player runs it as the host has it")) continue;
            SH_LOG_INFO(NET, "[CHECKSUM] monster %s (key %d) set right: player %d runs it", e.chara.c_str(), key,
                        h.owner);
            e.owner = h.owner;
            e.release_left = 0;
            if (h.owner >= 0) {
                e.state = h.state;
                e.at_ms = now;
            }
        } else if (host_dead && live_here && e.owner != local_index_) {
            if (!differ(e, key, tag | 3u, "dead in the host's game, alive here")) continue;
            SH_LOG_INFO(NET, "[CHECKSUM] monster %s (key %d) set right: it dies here too", e.chara.c_str(), key);
            e.state = h.state;
            e.lived = true;
            e.at_ms = now;
            if (e.owner < 0) e.owner = h.owner;
        } else if (!host_dead && live_here && h.owner >= 0 && h.owner != local_index_ && e.owner == h.owner &&
                   now - e.at_ms > kStaleReportMs) {
            if (!differ(e, key, tag | 4u, "no report of its owner came for long")) continue;
            SH_LOG_INFO(NET, "[CHECKSUM] monster %s (key %d) set right: it follows the host's last report of it",
                        e.chara.c_str(), key);
            e.state = h.state;
            e.at_ms = now;
        } else {
            e.roster_apart = 0;
        }
    }
    // A copy here of a monster the host does not know: its owner's reports never reached him. This game runs it from
    // now on and reports it; one it already runs is reported anyway (the host takes it).
    for (auto& [key, e] : enemies_) {
        if (std::find(listed.begin(), listed.end(), key) != listed.end()) continue;
        if (e.slot == 0 || !enemy_slot_live(e) || gs::chara_health(e.slot) <= 0 || e.owner == local_index_) {
            e.roster_apart = 0;
            continue;
        }
        if (!differ(e, key, 5u, "the host does not know it")) continue;
        SH_LOG_INFO(NET, "[CHECKSUM] monster %s (key %d) set right: nobody runs it, this game claims it",
                    e.chara.c_str(), key);
        e.owner = -1;
        e.since_ms = now - static_cast<std::uint64_t>(rules().enemy_claim_ms);
    }
    if (apart == 0) {
        ++roster_matched_;
        if (host_sum != own_sum) {
            SH_LOG_DEBUG(NET, "[CHECKSUM] monsters on %s: host %08x, here %08x (changes on their way)",
                         roster.map.c_str(), host_sum, own_sum);
        }
        return;
    }
    SH_LOG_INFO(NET,
                "[CHECKSUM] monsters on %s differ from the host's (host %08x, here %08x; %d apart, %d set right; %d of "
                "%d rosters matched)",
                roster.map.c_str(), host_sum, own_sum, apart, repaired, roster_matched_, roster_checks_);
}

// ---- the bodies kept for good ---------------------------------------------------------------------------------------

namespace {

net::RemainsBody wire_body(const ent::CorpseRemains& c) {
    net::RemainsBody b;
    b.chara = c.chara;
    b.room = c.room;
    b.x = c.position.x;
    b.y = c.position.y;
    b.z = c.position.z;
    b.rx = c.rotation.x;
    b.ry = c.rotation.y;
    b.rz = c.rotation.z;
    b.clip_status = c.clip_status;
    b.clip_time = c.clip_time;
    b.keyframe = c.keyframe;
    b.palette = c.palette;
    b.timer = c.timer;
    b.variant = c.variant;
    return b;
}

ent::CorpseRemains game_body(const net::RemainsBody& b) {
    ent::CorpseRemains c;
    c.chara = b.chara;
    c.room = b.room;
    c.position = {b.x, b.y, b.z};
    c.rotation = {b.rx, b.ry, b.rz};
    c.clip_status = b.clip_status;
    c.clip_time = b.clip_time;
    c.keyframe = b.keyframe;
    c.palette = b.palette;
    c.timer = b.timer;
    c.variant = b.variant;
    return c;
}

net::RemainsStain wire_stain(const ent::BloodStain& s) {
    return {s.room, s.position.x, s.position.y, s.position.z, s.size, s.color, s.shape};
}

ent::BloodStain game_stain(const net::RemainsStain& s) {
    ent::BloodStain b;
    b.room = s.room;
    b.position = {s.x, s.y, s.z};
    b.size = s.size;
    b.color = s.color;
    b.shape = s.shape;
    return b;
}

}  // namespace

void Session::remains_frame() {
    namespace remains = sh::entities::game::remains;
    for (const remains::SharedBody& kept : remains::take_kept()) {
        net::Remains m;
        m.map = kept.map;
        m.owned = kept.owned;
        m.bodies.push_back(wire_body(kept.corpse));
        for (const ent::BloodStain& st : kept.stains) {
            if (static_cast<int>(m.stains.size()) < net::kMaxRemainsStains) m.stains.push_back(wire_stain(st));
        }
        SH_LOG_INFO(NET, "[REMAINS] player %d (this game) killed %s on %s at (%.2f, %.2f)%s: its body goes to everyone",
                    local_index_, kept.corpse.chara.c_str(), kept.map.c_str(), kept.corpse.position.x / 4096.0,
                    kept.corpse.position.z / 4096.0, kept.owned ? "" : " (a copy here)");
        if (hosting_) {
            net_->broadcast(m, tick());
        } else {
            net_->send(0, m, tick());
        }
    }
    if (!hosting_) return;
    // A player whose game is in the world now (a new start, a late join, a save) gets every body the host keeps.
    for (auto& [index, p] : partners_) {
        if (p.remains_sent || p.map.empty() || !p.body.known()) continue;
        p.remains_sent = true;
        send_remains(index);
    }
}

void Session::send_remains(int peer) {
    const ent::RemainsStore all = sh::entities::game::remains::shared_store();
    for (const auto& [map, here] : all.maps()) {
        if (here.corpses.empty() && here.stains.empty()) continue;
        net::Remains m;
        m.map = map;
        m.owned = true;
        m.whole = true;
        for (const ent::CorpseRemains& c : here.corpses) {
            if (static_cast<int>(m.bodies.size()) < net::kMaxRemainsBodies) m.bodies.push_back(wire_body(c));
        }
        for (const ent::BloodStain& st : here.stains) {
            if (static_cast<int>(m.stains.size()) < net::kMaxRemainsStains) m.stains.push_back(wire_stain(st));
        }
        net_->send(peer, m, tick());
        SH_LOG_INFO(NET, "[REMAINS] player %d gets the %d body(ies) and %d pool(s) kept on %s", peer,
                    static_cast<int>(m.bodies.size()), static_cast<int>(m.stains.size()), map.c_str());
    }
}

void Session::take_remains(int peer, const net::Remains& m) {
    namespace remains = sh::entities::game::remains;
    if (!hosting_ && peer != 0) return;
    // The host keeps every player's bodies (his save) and passes them on to the others.
    if (hosting_ && !m.whole) net_->broadcast(m, tick(), peer);
    remains::SharedBody body;
    body.map = m.map;
    body.owned = m.owned;
    for (const net::RemainsStain& st : m.stains) body.stains.push_back(game_stain(st));
    if (m.whole) {
        // The bodies first, then every pool of the map.
        for (const net::RemainsBody& b : m.bodies) remains::add_shared({m.map, game_body(b), {}, true});
        body.corpse = {};
        remains::add_shared(body);
        return;
    }
    for (const net::RemainsBody& b : m.bodies) {
        body.corpse = game_body(b);
        const bool kept = remains::add_shared(body);
        if (hosting_) {
            SH_LOG_INFO(NET, "[REMAINS] player %d killed %s on %s at (%.2f, %.2f)%s", peer, b.chara.c_str(),
                        m.map.c_str(), b.x / 4096.0, b.z / 4096.0, kept ? "" : ": the body kept here stays");
        } else {
            SH_LOG_INFO(NET, "[REMAINS] a partner killed %s on %s at (%.2f, %.2f)%s", b.chara.c_str(), m.map.c_str(),
                        b.x / 4096.0, b.z / 4096.0, kept ? "" : ": the body kept here stays");
        }
    }
}

}  // namespace sh::features::coop
