// SPDX-License-Identifier: GPL-3.0-or-later
//
// The shared world of a multiplayer game (docs/coop/architecture.md, sections 4 to 9): what each player's game tells
// the others while playing and what it does with what they tell it.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "engine/chara/chara_library.h"
#include "engine/chara/runtime/chara_data.h"
#include "engine/chara/runtime/chara_models.h"
#include "engine/config/gameplay_config.h"
#include "engine/coop/coop_link.h"
#include "engine/effects/map_lights.h"
#include "render/gpu/render_state.h"
#include "render/world/world_scene_source.h"
#include "engine/entities/anim_bank.h"
#include "engine/entities/character_record.h"
#include "engine/game_state/game_state.h"
#include "engine/game_state/save_record.h"
#include "engine/game_state/game_state_world.h"
#include "engine/game_state/session.h"
#include "engine/hooks/hook_bus.h"
#include "engine/gameflow/game/world_under_screen.h"
#include "engine/ids/game_numbers.h"
#include "engine/ids/ids.h"
#include "engine/inventory/game/inventory_host.h"
#include "engine/inventory/item_catalog.h"
#include "engine/log/sh_log.h"
#include "engine/maps/map_runtime.h"
#include "engine/math/geometry_state.h"
#include "engine/player/player.h"
#include "engine/world/held_item.h"
#include "engine/screens/paper_map_view.h"
#include "features/coop/coop_comms.h"
#include "features/coop/coop_data.h"
#include "features/coop/coop_session.h"
#include "features/hud/overlay_text.h"
#include "i18n/localization.h"
#include "input/mouse_pointer.h"
#include "input/pad.h"
#include "input/touch/touch_controls.h"
#include "net/session/net_session.h"
#include "render/frame/frame.h"
#include "render/decals/pc_decals.h"
#include "render/overlay/overlay.h"
#include "render/scene/scene.h"

extern "C" void WorldGfx_PartnerDraw(void* bones, const char* glb, std::int32_t shift, std::int32_t held_item,
                                     std::int32_t light);
extern "C" int Pc_Options_RequestLeave(void);
extern "C" void Combat_WeaponEffectSpawn(std::int32_t attack, std::int16_t rot_y, std::int16_t rot_x,
                                         sh::entities::BoneCoord* bones);
extern "C" void Sfx_WithFlagsAndPitchPlay(int sfx, const std::int32_t* position, std::int32_t volume,
                                          std::int32_t flags, std::int32_t pitch);
extern "C" void Sfx_WithPitchPlay(int sfx, const std::int32_t* position, std::int32_t volume, std::int8_t pitch);

namespace sh::features::coop {

namespace net = sh::net;
namespace gs = sh::game_state;
namespace ent = sh::entities;
using sh::coop::ItemRole;

namespace {

constexpr int kNoticeEveryMs = 2000;
// How long a scene the host started waits for this game to be in play (a slow load) before it is dropped.
constexpr std::uint64_t kEventWaitMs = 60000;

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

std::uint32_t tick() { return static_cast<std::uint32_t>(gs::tick_count()); }

ent::CharacterSlots& slots() { return sh::game::session().system.characters; }

bool in_play() {
    const gs::GameState g = gs::game_state();
    return (g == gs::GameState::InGame || g == gs::GameState::MapEvent) && gs::map_events_loaded();
}

// A menu or a message over the game: the world goes on under it (Session::world_under_screen).
bool under_menu() {
    const gs::GameState g = gs::game_state();
    if (g == gs::GameState::InventoryScreen || g == gs::GameState::PaperMapScreen ||
        g == gs::GameState::OptionScreen || g == gs::GameState::LoadStatusScreen || g == gs::GameState::MapEvent) {
        return true;
    }
    const gs::SysState s = gs::sys_state();
    return g == gs::GameState::InGame && (s == gs::SysState::StatusMenu || s == gs::SysState::MapScreen ||
                                          s == gs::SysState::OptionsMenu || s == gs::SysState::ReadMessage);
}

// A scene, a load or anything else but play and the menus.
bool in_scene() {
    if (under_menu()) return false;
    return gs::game_state() != gs::GameState::InGame || gs::sys_state() != gs::SysState::Gameplay;
}

std::uint32_t crc32(std::span<const std::uint32_t> words) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::uint32_t w : words) {
        for (int b = 0; b < 4; ++b) {
            crc ^= (w >> (8 * b)) & 0xFFu;
            for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

std::string chara_name(int chara_id) {
    const sh::chara::CharacterDef* def = sh::chara::type_def(chara_id);
    return def != nullptr ? def->folder : std::string();
}

bool is_enemy(int chara_id) {
    const sh::chara::CharacterDef* def = sh::chara::type_def(chara_id);
    return def != nullptr && def->enemy;
}

// The skeletons the partners are drawn with, kept from frame to frame: a partner's gun flash follows his hand. In
// static storage, not on the heap: the frame walk takes a tagged heap address (Android arm64) for a wild link and
// would pose the partner from the identity, out of sight.
std::array<std::array<ent::BoneCoord, ent::kPlayerBoneCount>, net::kMaxPlayers>& puppets() {
    static std::array<std::array<ent::BoneCoord, ent::kPlayerBoneCount>, net::kMaxPlayers> bones;
    return bones;
}

std::int64_t dist2(std::int32_t ax, std::int32_t az, std::int32_t bx, std::int32_t bz) {
    const std::int64_t dx = static_cast<std::int64_t>(ax) - bx;
    const std::int64_t dz = static_cast<std::int64_t>(az) - bz;
    return dx * dx + dz * dz;
}

}  // namespace

// ---- attaching to the game ----------------------------------------------------------------------------------------

void Session::attach_world() {
    if (world_attached_) return;
    world_attached_ = true;
    sh::coop::Link& l = sh::coop::link();
    l.event_gate = &Session::gate_event;
    l.draw_partners = &Session::draw_partners;
    l.keep_world_running = [] { return true; };
    l.player_died = &Session::player_died;
    l.map_markers = &Session::map_markers;
    l.player_hidden = &Session::player_hidden;
    l.give_max = &Session::give_max_hook;
    l.give = &Session::give_hook;
    l.give_open = &Session::give_open_hook;
    l.save_partners = &Session::save_partners_hook;
    l.load_partners = &Session::load_partners_hook;
    l.scene_skip = &Session::scene_skip_hook;
    l.player_sound = &Session::player_sound_hook;
    l.player_flash = &Session::player_flash_hook;
    l.player_bullet_mark = &Session::player_bullet_mark_hook;
    l.player_strike = &Session::player_strike_hook;
    l.pickup_ghost = &Session::pickup_ghost_hook;
    l.scene_text_skipped = &Session::scene_text_skipped_hook;
    sh::hooks::HandlerOptions o;
    o.owner = "silenthill";
    o.id = "coop";
    o.priority = -1000;  // after every mod: what was finally decided is shared
    hook_tokens_.push_back(sh::hooks::bus().on(
        "flag.set", [this](sh::hooks::Event& ev) { on_flag(ev.get_string("flag"), ev.get_bool("value")); }, o));
    hook_tokens_.push_back(sh::hooks::bus().on("item.pickup", [this](sh::hooks::Event& ev) { on_pickup(ev); }, o));
    last_pose_tick_ = last_enemy_tick_ = last_checksum_tick_ = 0;
    attach_comms();
}

void Session::detach_world() {
    detach_comms();
    for (const sh::hooks::Token t : hook_tokens_) sh::hooks::bus().off(t);
    hook_tokens_.clear();
    sh::coop::Link& l = sh::coop::link();
    l.event_gate = nullptr;
    l.draw_partners = nullptr;
    l.keep_world_running = nullptr;
    l.player_died = nullptr;
    l.map_markers = nullptr;
    l.player_hidden = nullptr;
    l.give_max = nullptr;
    l.give = nullptr;
    l.give_open = nullptr;
    if (!give_item_.empty()) give_window_close();
    give_item_.clear();
    l.save_partners = nullptr;
    l.load_partners = nullptr;
    l.scene_skip = nullptr;
    l.new_game_flags = nullptr;
    l.player_sound = nullptr;
    l.player_flash = nullptr;
    l.player_bullet_mark = nullptr;
    l.player_strike = nullptr;
    l.pickup_ghost = nullptr;
    l.scene_text_skipped = nullptr;
    world_attached_ = false;
}

std::string Session::local_map() const {
    const char* name = gs::map_name(gs::current_map());
    return name != nullptr ? name : std::string();
}

// ---- each frame of play -------------------------------------------------------------------------------------------

void Session::world_frame(std::uint64_t now) {
    const sh::coop::Rules& r = rules();
    const std::uint32_t t = tick();
    if (screen_refresh_) screen_refresh_ = !sh::inventory::game::refresh_open_screen();
    if (!in_play()) {
        // A screen over the game (inventory, map, options): the others' worlds do not wait for it, so this one does
        // not either. Its monsters come on and may kill him; the screen closes for a player who is dying.
        const gs::GameState g = gs::game_state();
        const bool screen = g == gs::GameState::InventoryScreen || g == gs::GameState::PaperMapScreen ||
                            g == gs::GameState::OptionScreen || g == gs::GameState::LoadStatusScreen;
        if (!screen || !gs::map_events_loaded() || !last_state_) return;
        world_under_screen();
        effects_frame();
        if (t - last_pose_tick_ >= static_cast<std::uint32_t>(r.pose_every_ticks) || t < last_pose_tick_) {
            last_pose_tick_ = t;
            send_player_state();
        }
        if (t - last_enemy_tick_ >= static_cast<std::uint32_t>(r.enemies_every_ticks) || t < last_enemy_tick_) {
            last_enemy_tick_ = t;
            enemies_frame(now);
        }
        return;
    }
    // An examined picture is a screen of its own over the game; an item being taken and the "no map" message hold
    // the world's picture (the pause bit of the last frame, which the frame clears after this hook) and its update.
    const sh::game::Session& game = sh::game::session();
    const bool held = (game.system.process.music_status & sh::game::music_status::kPause) != 0 &&
                      !game.sys_flag(sh::game::sys_flag::kCutscene);
    if (gs::game_state() == gs::GameState::MapEvent || held) world_under_screen();
    if (!kit_given_ && gs::game_state() == gs::GameState::InGame && gs::sys_state() == gs::SysState::Gameplay) {
        give_kit();
    }
    // A script that gives the player back his own look (a story mod's sh.player.set_character(nil) as its main story
    // runs) gives him the character he plays in this session; a look of its own it sets stays.
    if (!worn_model_.empty() && sh::chara::CharaModels::model_override(sh::chara::kPlayerChara).empty()) {
        sh::chara::CharaModels::set_model_override(sh::chara::kPlayerChara, worn_model_);
    }
    scene_frame();
    pickup_frame();
    effects_frame();
    collide_with_partners();
    if (dead_) spectate_frame(now);
    if (kit_given_) inventory_frame(now);
    // The pages of the paper map this player found go to everyone, as the flags do.
    const std::uint32_t pages = sh::game::save_record().paper_maps;
    if (!flag_out_.empty() || (kit_given_ && (pages & ~paper_maps_sent_) != 0)) {
        last_flag_sent_ms_ = now;
        net::Flags f;
        f.changes = std::move(flag_out_);
        flag_out_.clear();
        f.paper_maps = pages;
        paper_maps_sent_ |= pages;
        if (hosting_) {
            net_->broadcast(f, t);
        } else {
            net_->send(0, f, t);
        }
    }
    if (t - last_pose_tick_ >= static_cast<std::uint32_t>(r.pose_every_ticks) || t < last_pose_tick_) {
        last_pose_tick_ = t;
        send_player_state();
    }
    if (t - last_enemy_tick_ >= static_cast<std::uint32_t>(r.enemies_every_ticks) || t < last_enemy_tick_) {
        last_enemy_tick_ = t;
        enemies_frame(now);
    }
    if (hosting_ && (t - last_checksum_tick_ >= static_cast<std::uint32_t>(r.checksum_every_ticks) ||
                     t < last_checksum_tick_)) {
        last_checksum_tick_ = t;
        checksum_frame();
    }
    run_pending_events();
}

// The world goes on under the screen as play runs it, without the player's input; nothing of it is drawn.
void Session::world_under_screen() {
    sh::frame::Frame& lists = sh::frame::frame();
    const std::uint64_t mark = lists.next_seq();
    std::vector<sh::scene::PrelitMesh>& meshes = sh::scene::current_frame().prelit;
    const std::size_t kept = meshes.size();
    const sh::math::GeometryState view = sh::math::geometry();
    sh::gameflow::game::update_world_under_screen();
    sh::math::geometry() = view;
    lists.discard_since(mark);
    if (meshes.size() > kept) meshes.erase(meshes.begin() + static_cast<std::ptrdiff_t>(kept), meshes.end());

    if (gs::chara_health(0) > 0) {
        closing_screen_ = false;
        return;
    }
    // Dying under a screen: it closes as Cancel would (as soon as it can), so he falls in the world.
    bool asked = false;
    switch (gs::game_state()) {
        case gs::GameState::InventoryScreen: asked = sh::inventory::game::leave_item_screen(); break;
        case gs::GameState::PaperMapScreen: asked = sh::screens::leave_paper_map_screen(); break;
        case gs::GameState::OptionScreen: asked = Pc_Options_RequestLeave() != 0; break;
        default: break;
    }
    if (asked && !closing_screen_) {
        closing_screen_ = true;
        SH_LOG_INFO(GAME, "[COOP] dying under a screen (game state %d): it closes",
                    static_cast<int>(gs::game_state()));
    }
}

void Session::give_kit() {
    kit_given_ = true;
    // The two games may start with different flags (another game's options, what its first map did on load): a
    // joiner takes the host's whole set once at the start, so the first sums compare like with like.
    if (!hosting_) {
        start_sync_ = true;
        net_->send(0, net::RepairRequest{1u << static_cast<int>(net::ChecksumPart::Flags)}, tick());
    }
    if (from_save_) {
        // The host's save holds his inventory; a joiner gets what he carried in it, else the starting kit.
        if (hosting_) return;
        if (restore_items_) {
            restore_items(*std::exchange(restore_items_, std::nullopt));
            return;
        }
    }
    if (late_) {
        // A game in progress: the host's weapons and tools as he sent them, then beside him.
        for (const net::KitEntry& k : late_kit_) {
            const int id = sh::ids::item_number(k.item.c_str());
            if (id < 0 || gs::inventory_has(id)) continue;
            gs::inventory_add(id, k.count);
        }
        // The free place beside him the host chose.
        gs::place_player(late_x_, late_z_, nullptr);
        gs::set_chara_rotation_y(0, late_yaw_);
        SH_LOG_INFO(GAME, "[COOP] joined a game in progress: %d items from the host", static_cast<int>(late_kit_.size()));
        if (restore_items_) restore_items(*std::exchange(restore_items_, std::nullopt));
        return;
    }
    for (const sh::coop::KitItem& k : rules().starting_kit) {
        const int id = sh::ids::item_number(k.item.c_str());
        if (id < 0) {
            SH_LOG_WARN(GAME, "[COOP] starting kit: no item %s", k.item.c_str());
            continue;
        }
        const ItemRole role = item_role(k.item);
        if (role != ItemRole::Consumable && gs::inventory_has(id)) continue;
        gs::inventory_add(id, k.count);
    }
    SH_LOG_INFO(GAME, "[COOP] starting kit given (%d items)", static_cast<int>(rules().starting_kit.size()));
    if (hosting_ || !start_story_flags_) return;
    // Every game put its player on the same map point: the host stays there, each joiner takes his own free place
    // beside it, by his rank among the joiners (the same list in every game).
    int rank = 0;
    for (const auto& [i, p] : partners_) {
        if (i != 0 && i < local_index_) ++rank;
    }
    const ent::Vec3 at = gs::chara_position(0);
    const auto yaw = static_cast<std::int16_t>(gs::chara_rotation(0).y);
    const std::vector<Spot> spots = free_spots(at.x, at.z, yaw, rules().start_spacing, {{at.x, at.z}}, rank + 1);
    if (rank < static_cast<int>(spots.size())) {
        gs::place_player(spots[static_cast<std::size_t>(rank)].x, spots[static_cast<std::size_t>(rank)].z, nullptr);
        gs::set_chara_rotation_y(0, yaw);
        SH_LOG_INFO(GAME, "[COOP] placed beside the host's start (%.2f, %.2f), place %d",
                    spots[static_cast<std::size_t>(rank)].x / 4096.0, spots[static_cast<std::size_t>(rank)].z / 4096.0,
                    rank + 1);
    } else {
        SH_LOG_WARN(GAME, "[COOP] no free place beside the start for place %d", rank + 1);
    }
}

// The flags of a session's new game, set as its save is wiped and before its map loads.
void Session::new_game_flags_hook() {
    sh::coop::link().new_game_flags = nullptr;  // this start only
    Session& s = session();
    if (!s.start_words_.empty()) {
        sh::game::SaveRecord& save = sh::game::save_record();
        const int words = std::min<int>(static_cast<int>(s.start_words_.size()), save.flag_words());
        for (int w = 0; w < words; ++w) save.set_flag_word(w, s.start_words_[static_cast<std::size_t>(w)]);
        const int end = sh::ids::flag_bit_end();
        for (const std::uint32_t bit : s.start_own_) {
            if (static_cast<int>(bit) < end) s.local_flags_.insert(static_cast<int>(bit));
        }
        SH_LOG_INFO(GAME, "[COOP] the host's flags set before the map loads (%d words, %d own)", words,
                    static_cast<int>(s.start_own_.size()));
        s.start_words_.clear();
        s.start_own_.clear();
        return;
    }
    if (!s.start_story_flags_) return;
    int set = 0;
    // Every game sets the same flags itself: none of them is news to the others.
    s.applying_remote_ = true;
    for (const std::string& name : rules().start_flags) {
        const int bit = sh::ids::flag_number(name.c_str());
        if (bit < 0) {
            SH_LOG_WARN(GAME, "[COOP] new_game: no flag %s", name.c_str());
            continue;
        }
        gs::set_event_flag(bit, true);
        ++set;
    }
    s.applying_remote_ = false;
    // The pages of the paper map the story before it gave (the town's, from the cafe): a shared start skips the
    // scene that hands it over.
    for (const std::string& page : rules().start_paper_maps) {
        const int number = sh::ids::paper_map_number(page.c_str());
        if (number < 0 || number >= 32) {
            SH_LOG_WARN(GAME, "[COOP] new_game: no paper map %s", page.c_str());
            continue;
        }
        gs::grant_paper_map(number);
    }
    SH_LOG_INFO(GAME, "[COOP] the shared start: %d flags of the story before it set, %d paper map pages held", set,
                static_cast<int>(rules().start_paper_maps.size()));
}

std::vector<Session::Spot> Session::free_spots(std::int32_t x, std::int32_t z, std::int16_t yaw, std::int32_t spacing,
                                               const std::vector<Spot>& taken, int count) const {
    std::vector<Spot> out;
    if (count <= 0 || spacing <= 0) return out;
    const std::int32_t radius = std::max<std::int32_t>(rules().player_radius, 1);
    const std::int32_t ground = gs::ground_height(x, z);
    constexpr std::int32_t kStep = 2048;   // 0.5 m: a higher or lower ground is another floor or a ledge
    constexpr std::int32_t kChest = 4096;  // the line of sight is tested 1 m above the ground (+Y is down)
    // Turns from his facing (Q12): beside him first, then behind, then before him.
    static constexpr std::int32_t kTurns[] = {1024, -1024, 1536, -1536, 2048, 512, -512, 0};
    const auto clear_of = [&](std::int32_t cx, std::int32_t cz, const std::vector<Spot>& list) {
        const std::int64_t min = static_cast<std::int64_t>(2 * radius + 410);  // and 0.1 m between them
        for (const Spot& o : list) {
            if (dist2(cx, cz, o.x, o.z) < min * min) return false;
        }
        return true;
    };
    for (int ring = 1; ring <= 4 && static_cast<int>(out.size()) < count; ++ring) {
        for (const std::int32_t turn : kTurns) {
            if (static_cast<int>(out.size()) >= count) break;
            const std::int32_t a = yaw + turn;
            const std::int32_t sx = gs::sin_q12(a), cz = gs::cos_q12(a);
            const std::int64_t d = static_cast<std::int64_t>(spacing) * ring;
            const std::int32_t px = x + static_cast<std::int32_t>((sx * d) >> 12);
            const std::int32_t pz = z + static_cast<std::int32_t>((cz * d) >> 12);
            const std::int32_t g = gs::ground_height(px, pz);
            if (std::abs(g - ground) > kStep || !gs::cell_has_collision(px, pz)) continue;
            // A wall between, or one he would stand in: the line reaches a body's radius past the place.
            const std::int64_t reach = d + radius;
            const std::array<std::int32_t, 3> from{x, ground - kChest, z};
            const std::array<std::int32_t, 3> to{x + static_cast<std::int32_t>((sx * reach) >> 12), g - kChest,
                                                 z + static_cast<std::int32_t>((cz * reach) >> 12)};
            if (gs::ray_blocked(from, to)) continue;
            if (!clear_of(px, pz, taken) || !clear_of(px, pz, out)) continue;
            out.push_back({px, pz});
        }
    }
    return out;
}

// ---- the inventories the host's save keeps -------------------------------------------------------------------------

std::vector<net::KitEntry> Session::own_items() const {
    std::vector<net::KitEntry> out;
    const sh::game::SaveRecord& save = sh::game::save_record();
    for (int i = 0; i < save.slot_count && i < sh::game::SaveRecord::kItemSlots; ++i) {
        const sh::game::SaveItem& it = save.items[i];
        const char* name = it.item > 0 && it.item != 0xFF ? sh::ids::item_name(it.item) : nullptr;
        if (name == nullptr || static_cast<int>(out.size()) >= net::kMaxKit) continue;
        out.push_back({name, static_cast<std::uint16_t>(std::clamp(it.count, 0, 0xFFFF))});
    }
    return out;
}

void Session::inventory_frame(std::uint64_t now) {
    if (hosting_ || now - last_inventory_ms_ < 1000) return;
    last_inventory_ms_ = now;
    std::vector<net::KitEntry> items = own_items();
    // The host keeps what each joiner carries (his save, his return after a drop): the items with the rounds in each
    // gun, and his health.
    const std::int32_t health = gs::chara_health(0);
    if (items == sent_items_ && health == sent_health_) return;
    sent_items_ = items;
    sent_health_ = health;
    net::Inventory m;
    m.health = health;
    m.items = std::move(items);
    net_->send(0, m, tick());
}

void Session::take_inventory(int peer, const net::Inventory& m) {
    if (hosting_ && !m.restore) {
        if (auto it = partners_.find(peer); it != partners_.end()) {
            it->second.items = m.items;
            it->second.health = m.health;
        }
    } else if (!hosting_ && m.restore && peer == 0) {
        if (m.health > 0) restore_health_ = m.health;
        if (kit_given_) {
            restore_items(m.items);
        } else {
            restore_items_ = m.items;
        }
    }
}

// What a loaded save gives back replaces the inventory, never adds to it.
void Session::restore_items(const std::vector<net::KitEntry>& items) {
    for (const net::KitEntry& k : own_items()) {
        const int id = sh::ids::item_number(k.item.c_str());
        if (id >= 0) sh::inventory::game::take(id, std::max<int>(1, k.count));
    }
    for (const net::KitEntry& k : items) {
        const int id = sh::ids::item_number(k.item.c_str());
        if (id >= 0) gs::inventory_add(id, k.count);
    }
    sent_items_.clear();
    if (restore_health_) gs::set_chara_health(0, *std::exchange(restore_health_, std::nullopt));
    SH_LOG_INFO(GAME, "[COOP] inventory restored as the host kept it (%d items, health %d)",
                static_cast<int>(items.size()), gs::chara_health(0));
}

void Session::send_restore(int peer) {
    const auto p = partners_.find(peer);
    if (p == partners_.end()) return;
    // A player who dropped out and came back (his game's id, else his name) gets what he had then; else what the
    // host's loaded save kept under his name.
    auto back = dropped_.find(p->second.player_id.empty() ? "name:" + p->second.name : p->second.player_id);
    // A game that lost its id (a phone stopped before its settings were written) still has his name.
    if (back == dropped_.end()) {
        back = std::find_if(dropped_.begin(), dropped_.end(),
                            [&](const auto& d) { return d.second.name == p->second.name; });
    }
    const bool returned = back != dropped_.end();
    const auto from_save = restore_.find(p->second.name);
    if (!returned && from_save == restore_.end()) return;
    const sh::coop::SavedPartner kept = returned ? back->second : from_save->second;
    if (returned) {
        dropped_.erase(back);
        SH_LOG_INFO(GAME, "[COOP] player %d (%s) is back: his inventory (%d items) and health %d given back", peer,
                    p->second.name.c_str(), static_cast<int>(kept.items.size()), kept.health);
    }
    const sh::coop::SavedPartner* saved_partner = &kept;
    net::Inventory m;
    m.restore = true;
    m.health = saved_partner->health;
    for (const sh::coop::SavedPartner::Item& it : saved_partner->items) {
        if (static_cast<int>(m.items.size()) >= net::kMaxKit) break;
        m.items.push_back({it.item, static_cast<std::uint16_t>(std::clamp(it.count, 0, 0xFFFF))});
    }
    net_->send(peer, m, tick());
    p->second.items = m.items;
    p->second.health = m.health;
}

std::vector<sh::coop::SavedPartner> Session::save_partners_hook() {
    std::vector<sh::coop::SavedPartner> out;
    const Session& s = session();
    if (!s.hosting_ || !s.playing()) return out;
    for (const auto& [i, p] : s.partners_) {
        sh::coop::SavedPartner sp;
        sp.name = p.name;
        sp.character = p.character;
        sp.health = p.health;
        for (const net::KitEntry& k : p.items) sp.items.push_back({k.item, k.count});
        out.push_back(std::move(sp));
    }
    return out;
}

void Session::load_partners_hook(const std::vector<sh::coop::SavedPartner>& partners) {
    Session& s = session();
    if (!s.hosting_ || !s.playing()) return;
    s.restore_.clear();
    for (const sh::coop::SavedPartner& p : partners) s.restore_[p.name] = p;
    for (const auto& [i, p] : s.partners_) s.send_restore(i);
    SH_LOG_INFO(GAME, "[COOP] the save holds %d partners", static_cast<int>(partners.size()));
}

std::vector<net::KitEntry> Session::late_kit() const {
    std::vector<net::KitEntry> kit;
    const sh::coop::Rules& r = rules();
    const sh::items::ItemLibrary* lib = sh::inventory::item_catalog().library();
    const sh::game::SaveRecord& save = sh::game::save_record();
    for (int i = 0; i < save.slot_count && i < sh::game::SaveRecord::kItemSlots; ++i) {
        const sh::game::SaveItem& it = save.items[i];
        const char* name = it.item > 0 && it.item != 0xFF ? sh::ids::item_name(it.item) : nullptr;
        if (name == nullptr || static_cast<int>(kit.size()) >= net::kMaxKit) continue;
        const ItemRole role = item_role(name);
        if (role == ItemRole::Weapon && r.late_weapons) {
            // A copy, never the host's own rounds: a gun with one full magazine, a melee weapon as it is.
            const sh::items::WeaponDef* w = lib != nullptr ? lib->weapon_of_item(it.item) : nullptr;
            const int clip = w != nullptr ? lib->clip_capacity(w->number) : 0;
            kit.push_back({name, static_cast<std::uint16_t>(clip > 0 ? clip : 1)});
        } else if (role == ItemRole::Tool && r.late_tools) {
            kit.push_back({name, static_cast<std::uint16_t>(std::max(1, it.count))});
        }
    }
    return kit;
}

void Session::late_start(int peer) {
    net::Start s;
    s.difficulty = static_cast<std::int8_t>(difficulty_);
    s.story = story_;
    s.allow_cheats = allow_cheats_;
    s.map = local_map();
    s.late = true;
    const ent::Vec3 p = gs::chara_position(0);
    s.yaw = static_cast<std::int16_t>(gs::chara_rotation(0).y);
    // A free place beside the host, clear of every player on this map.
    std::vector<Spot> taken{{p.x, p.z}};
    for (const auto& [i, q] : partners_) {
        if (i != peer && q.body.known() && q.map == s.map) taken.push_back({q.body.newest().x, q.body.newest().z});
    }
    const std::vector<Spot> spots = free_spots(p.x, p.z, s.yaw, rules().late_distance, taken, 1);
    s.x = spots.empty() ? p.x : spots.front().x;
    s.z = spots.empty() ? p.z : spots.front().z;
    s.kit = late_kit();
    // The host's flags go with it: his game sets them before the map loads, so the map's one-time scenes count as
    // seen there and nothing plays again. A flag each player keeps for himself goes cleared, by its number.
    const sh::game::SaveRecord& save = sh::game::save_record();
    for (int w = 0; w < save.flag_words(); ++w) s.flag_words.push_back(save.flag_word(w));
    for (const int bit : local_flags_) {
        if (bit / 32 < static_cast<int>(s.flag_words.size())) {
            s.flag_words[static_cast<std::size_t>(bit / 32)] &= ~(1u << (bit % 32));
        }
        s.own_flags.push_back(static_cast<std::uint32_t>(bit));
    }
    net_->send(peer, s, tick());
    send_restore(peer);
    SH_LOG_INFO(GAME, "[COOP] player %d joins the game in progress on %s at (%.2f, %.2f) (%d kit items, %d flag words)",
                peer, s.map.c_str(), s.x / 4096.0, s.z / 4096.0, static_cast<int>(s.kit.size()),
                static_cast<int>(s.flag_words.size()));
}

// ---- bodies -------------------------------------------------------------------------------------------------------

void Session::send_player_state() {
    // While he watches a partner his own body stays where he fell: that is what the others see.
    const net::PlayerState s = dead_ && watching_ >= 0 ? fallen_ : own_state();
    if (dead_ && watching_ < 0) fallen_ = s;
    last_state_ = s;
    net_->send_own(s, tick());
}

net::PlayerState Session::own_state() const {
    net::PlayerState s;
    s.player = static_cast<std::uint8_t>(local_index_);
    s.map = local_map();
    const ent::Vec3 p = gs::chara_position(0);
    s.x = p.x;
    s.y = p.y;
    s.z = p.z;
    s.yaw = static_cast<std::int16_t>(gs::chara_rotation(0).y);
    s.health = gs::chara_health(0);
    std::uint16_t flags = net::player_flag::kVisible;
    if (dead_) flags |= net::player_flag::kDown;
    if (in_scene()) flags |= net::player_flag::kInScene;
    if (gs::game_state() != gs::GameState::InGame || under_menu()) flags |= net::player_flag::kInMenu;
    if (gs::player_aiming()) flags |= net::player_flag::kAiming;
    if (sh::game::session().system.environment.flashlight_on != 0) flags |= net::player_flag::kFlashlight;
    s.flags = flags;
    const sh::world::HeldItemState& held = sh::world::held_item();
    if (held.item() != sh::world::HeldItemState::kNone && !held.hidden()) {
        if (const char* name = held.item() > 0 ? sh::ids::item_name(held.item()) : nullptr) s.held = name;
    }
    const ent::BoneCoord* bones = slots().player_bones;
    s.pose_count = static_cast<std::uint8_t>(std::min(ent::kPlayerBoneCount, net::kPoseBones));
    for (int b = 0; b < s.pose_count; ++b) {
        net::BonePose& bp = s.pose[static_cast<std::size_t>(b)];
        bp.rotation = sh::coop::quaternion_of(bones[b].local.m);
        if (b > 0) {
            for (int c = 0; c < 3; ++c) {
                bp.offset[static_cast<std::size_t>(c)] =
                    static_cast<std::int16_t>(std::clamp<std::int32_t>(bones[b].local.t[c], -32768, 32767));
            }
        }
    }
    return s;
}

void Session::take_player_state(int peer, const net::PlayerState& s, std::uint64_t now) {
    // A joiner speaks only for himself, to the host and over the mesh; the host relays each joiner's body to the
    // others he has no mesh link with. Only the host's relays name another player.
    const int who = hosting_ || peer != 0 ? peer : s.player;
    if (who == local_index_) return;
    if (hosting_) {
        net::PlayerState relayed = s;
        relayed.player = static_cast<std::uint8_t>(peer);
        net_->relay(peer, relayed, tick());
    }
    const auto it = partners_.find(who);
    if (it == partners_.end()) return;
    Partner& p = it->second;
    sh::coop::BodyState b;
    b.at_ms = now;
    b.map = s.map;
    b.x = s.x;
    b.y = s.y;
    b.z = s.z;
    b.yaw = s.yaw;
    b.health = s.health;
    b.flags = s.flags;
    b.bone_count = std::min<int>(s.pose_count, sh::coop::kBodyBones);
    for (int k = 0; k < b.bone_count; ++k) {
        b.bones[static_cast<std::size_t>(k)].rotation = s.pose[static_cast<std::size_t>(k)].rotation;
        b.bones[static_cast<std::size_t>(k)].offset = s.pose[static_cast<std::size_t>(k)].offset;
    }
    p.body.push(b);
    p.map = s.map;
    p.health = s.health;
    p.flags = s.flags;
    p.alive = (s.flags & net::player_flag::kDown) == 0;
    p.held = s.held;
    p.last_state_ms = now;
}

std::string Session::glb_of(const std::string& character) const {
    const sh::coop::Playable* p = rules().playable(character);
    const int id = Pc_CharaIdFind(p != nullptr ? p->chara.c_str() : character.c_str());
    const sh::chara::CharacterDef* def = id > 0 ? sh::chara::type_def(id) : nullptr;
    if (def == nullptr) return {};
    return !def->player_model.empty() ? def->player_model : def->model;
}

std::vector<sh::coop::MapMarker> Session::map_markers() {
    Session& s = session();
    std::vector<sh::coop::MapMarker> out;
    if (!s.playing()) return out;
    const auto hue_of = [](const std::string& character) {
        const sh::coop::Playable* p = rules().playable(character);
        return p != nullptr ? p->map_hue : 0.0f;
    };
    sh::coop::MapMarker me;
    me.local = true;
    me.hue = hue_of(s.character_);
    out.push_back(me);
    for (const auto& [i, p] : s.partners_) {
        if (!p.body.known() || p.map.empty()) continue;
        sh::coop::MapMarker m;
        m.map = p.map;
        m.x = p.body.newest().x;
        m.z = p.body.newest().z;
        m.heading = static_cast<std::int16_t>(p.body.newest().yaw);
        m.hue = hue_of(p.character);
        out.push_back(std::move(m));
    }
    return out;
}

void Session::draw_partners() {
    Session& s = session();
    std::vector<const void*> lights;
    if (s.playing()) s.draw_partner_bodies(lights);
    sh::effects::set_partner_flashlights(std::move(lights));
}

void Session::draw_partner_bodies(std::vector<const void*>& lights) {
    if (!in_play()) return;
    // A scene every player watches hides them; an event of this player alone (a pickup, a message) does not.
    if (rules().hide_partners_in_scenes && scene_ && gs::sys_state() == gs::SysState::EventCallback) return;
    auto& puppet_bones = puppets();
    const std::string map = local_map();
    const std::uint64_t now = now_ms();
    const ent::BoneCoord* own = slots().player_bones;
    for (auto& [index, p] : partners_) {
        sh::coop::BodyState b;
        if (!p.body.known() || !p.body.sample(now, rules().interpolation_ms, b)) continue;
        if (b.map != map || (b.flags & net::player_flag::kVisible) == 0) continue;
        const std::string glb = glb_of(p.character);
        if (glb.empty()) continue;
        if (index < 0 || index >= static_cast<int>(puppet_bones.size())) continue;
        std::array<ent::BoneCoord, ent::kPlayerBoneCount>& bones = puppet_bones[static_cast<std::size_t>(index)];
        for (int k = 0; k < ent::kPlayerBoneCount; ++k) {
            ent::BoneCoord& d = bones[static_cast<std::size_t>(k)];
            const ent::BoneCoord& src = own[k];
            d = src;
            d.child = nullptr;
            d.parent = src.parent != nullptr ? &bones[static_cast<std::size_t>(src.parent - own)] : nullptr;
            d.world_current = 0;
            if (k < b.bone_count) {
                sh::coop::matrix_of(b.bones[static_cast<std::size_t>(k)].rotation, d.local.m);
                if (k > 0) {
                    for (int c = 0; c < 3; ++c) d.local.t[c] = b.bones[static_cast<std::size_t>(k)].offset[c];
                }
            }
        }
        // The root's translation is in geometry units (Q8), as the game places its characters.
        bones[0].local.t[0] = b.x >> 4;
        bones[0].local.t[1] = b.y >> 4;
        bones[0].local.t[2] = b.z >> 4;
        sh::entities::anim_bank().posed_like(bones.data(), own);
        // His weapon in his hand and his flashlight, as his game shows them.
        const int held = p.held.empty() ? -1 : sh::ids::item_number(p.held.c_str());
        const bool light = (b.flags & net::player_flag::kFlashlight) != 0 && (b.flags & net::player_flag::kDown) == 0;
        if (light) lights.push_back(bones.data());
        WorldGfx_PartnerDraw(bones.data(), glb.c_str(), 1, held > 0 ? held : -1, light ? 1 : 0);
    }
}

// Players are solid to each other: nobody walks into a partner (as this game draws him), and two who stand inside
// each other (placed or pushed so) can step apart but come no closer. Each game moves only its own player, each
// frame, against where it left him the frame before.
void Session::collide_with_partners() {
    const std::string map = local_map();
    ent::Vec3 me = gs::chara_position(0);
    const bool had = has_last_spot_ && last_map_ == map;
    const std::int32_t radius = rules().player_radius;
    if (radius > 0 && !dead_ && gs::game_state() == gs::GameState::InGame &&
        gs::sys_state() == gs::SysState::Gameplay) {
        const double min = 2.0 * radius;
        const std::uint64_t now = now_ms();
        bool moved = false;
        for (const auto& [index, p] : partners_) {
            if (!p.body.known() || p.map != map || !p.alive) continue;
            sh::coop::BodyState b;
            if (!p.body.sample(now, rules().interpolation_ms, b) || b.map != map) continue;
            if (std::abs(b.y - me.y) > 2 * 4096) continue;  // another floor
            const double dx = static_cast<double>(me.x) - b.x;
            const double dz = static_cast<double>(me.z) - b.z;
            const double d = std::sqrt(dx * dx + dz * dz);
            if (d >= min) continue;
            // The nearest he may be: outside, the two radii; inside already, where he was.
            double allowed = min;
            double px = dx, pz = dz, pd = d;
            if (had) {
                px = static_cast<double>(last_x_) - b.x;
                pz = static_cast<double>(last_z_) - b.z;
                pd = std::sqrt(px * px + pz * pz);
                if (pd < min) allowed = pd;
            }
            if (d >= allowed) continue;
            double nx = 1.0, nz = 0.0;
            if (d > 1.0) {
                nx = dx / d;
                nz = dz / d;
            } else if (pd > 1.0) {
                nx = px / pd;
                nz = pz / pd;
            }
            me.x = b.x + static_cast<std::int32_t>(std::lround(nx * allowed));
            me.z = b.z + static_cast<std::int32_t>(std::lround(nz * allowed));
            moved = true;
        }
        if (moved) gs::set_chara_position(0, me);
    }
    has_last_spot_ = true;
    last_x_ = me.x;
    last_z_ = me.z;
    last_map_ = map;
}

// ---- flags --------------------------------------------------------------------------------------------------------

void Session::on_flag(const std::string& name, bool value) {
    if (applying_remote_) return;
    const int bit = sh::ids::flag_number(name.c_str());
    if (bit < 0) return;
    if (local_flags_.count(bit) != 0) return;
    if (const auto echo = remote_flags_.find(bit); echo != remote_flags_.end()) {
        const bool is_echo = echo->second.first == value && now_ms() - echo->second.second < 1000;
        remote_flags_.erase(echo);
        if (is_echo) return;
    }
    // A weapon or tool a script hands over where it lies (the steel pipe's question): each player takes his own.
    if (value) {
        for (const std::string& own : map_data(local_map()).own_flags) {
            if (sh::ids::flag_number(own.c_str()) != bit) continue;
            local_flags_.insert(bit);
            flag_out_.push_back({static_cast<std::uint32_t>(bit), true, true});
            return;
        }
    }
    flag_out_.push_back({static_cast<std::uint32_t>(bit), value});
}

void Session::take_flags(int peer, const net::Flags& f) {
    if (!hosting_ && peer != 0) return;
    const int end = sh::ids::flag_bit_end();
    // The pages of the paper map any player found are every player's.
    sh::game::SaveRecord& record = sh::game::save_record();
    const std::uint32_t new_pages = f.paper_maps & ~record.paper_maps;
    if (new_pages != 0) {
        record.paper_maps |= new_pages;
        SH_LOG_INFO(GAME, "[COOP] paper map pages 0x%x from player %d", new_pages, peer);
    }
    paper_maps_sent_ |= f.paper_maps;
    applying_remote_ = true;
    // A partner's weapon or tool pickup makes its flag each player's own. A script may have set it as a shared flag
    // first (the steel pipe's before its question): here it then stands only by the partner's pickup, since this
    // player's own pickup would have made it his already, so the item lies here again.
    const auto take_own = [&](std::uint32_t flag) {
        const int bit = static_cast<int>(flag);
        if (bit < end && local_flags_.insert(bit).second) gs::set_event_flag(bit, false);
    };
    if (f.full) {
        // The host's whole set (a repair): every shared flag as the host has it; each player's own stay, those the
        // host names among them too.
        for (const net::FlagChange& c : f.changes) {
            if (c.own) take_own(c.flag);
        }
        sh::game::SaveRecord& save = sh::game::save_record();
        // Words past the shorter set count too: a flag beyond the original's words that only one game set would
        // otherwise part the sums for good while no repair touched it.
        const int words = std::max<int>(static_cast<int>(f.words.size()), save.flag_words());
        std::string differed;
        int named = 0;
        for (int w = 0; w < words; ++w) {
            std::uint32_t keep_mask = 0;
            for (int b = 0; b < 32; ++b) {
                if (local_flags_.count(w * 32 + b) != 0) keep_mask |= 1u << b;
            }
            const std::uint32_t now = save.flag_word(w);
            const std::uint32_t host = w < static_cast<int>(f.words.size()) ? f.words[static_cast<std::size_t>(w)] : 0u;
            const std::uint32_t next = (now & keep_mask) | (host & ~keep_mask);
            // The flags that differed, by name: what made the two games part (a few are enough for the log).
            for (int b = 0; b < 32 && named < 8; ++b) {
                if (((now ^ next) >> b & 1u) == 0) continue;
                const char* flag = sh::ids::flag_name(w * 32 + b);
                differed += std::string(differed.empty() ? "" : ", ") + (flag != nullptr ? flag : "?") +
                            ((next >> b & 1u) != 0 ? "=1" : "=0");
                ++named;
            }
            if (next != now) {
                save.set_flag_word(w, next);
                for (int b = 0; b < 32; ++b) {
                    if (((now ^ next) >> b & 1u) != 0) remote_flags_[w * 32 + b] = {(next >> b & 1u) != 0, now_ms()};
                }
            }
        }
        SH_LOG_INFO(GAME, "[COOP] flags %s from the host (%d words)%s%s", start_sync_ ? "taken" : "repaired", words,
                    differed.empty() ? "" : ": ", differed.c_str());
        start_sync_ = false;
    }
    std::vector<net::FlagChange> forward;
    for (const net::FlagChange& c : f.changes) {
        if (c.own) {
            take_own(c.flag);
            forward.push_back(c);
            continue;
        }
        if (c.flag >= static_cast<std::uint32_t>(end)) continue;  // a name this game does not know: refused
        if (local_flags_.count(static_cast<int>(c.flag)) != 0) continue;
        if (gs::event_flag(static_cast<int>(c.flag)) != c.value) {
            gs::set_event_flag(static_cast<int>(c.flag), c.value);
            remote_flags_[static_cast<int>(c.flag)] = {c.value, now_ms()};
        }
        forward.push_back(c);
    }
    applying_remote_ = false;
    if (hosting_ && (!forward.empty() || new_pages != 0)) {
        net::Flags out;
        out.changes = std::move(forward);
        out.paper_maps = record.paper_maps;
        net_->broadcast(out, tick(), peer);
    }
}

std::uint32_t Session::flags_crc() const {
    const sh::game::SaveRecord& save = sh::game::save_record();
    std::vector<std::uint32_t> words(static_cast<std::size_t>(save.flag_words()));
    for (int w = 0; w < save.flag_words(); ++w) words[static_cast<std::size_t>(w)] = save.flag_word(w);
    for (const int bit : local_flags_) {
        if (bit / 32 < static_cast<int>(words.size())) words[static_cast<std::size_t>(bit / 32)] &= ~(1u << (bit % 32));
    }
    // A game that once set a flag past the original's words keeps that word when the flag is cleared again.
    while (!words.empty() && words.back() == 0) words.pop_back();
    return crc32(words);
}

void Session::checksum_frame() {
    net::Checksum c;
    c.parts.push_back({net::ChecksumPart::Flags, flags_crc()});
    net_->broadcast(c, tick());
}

void Session::take_checksum(int peer, const net::Checksum& c) {
    if (hosting_ || peer != 0) return;
    // Changes still on their way either side make a difference that is no divergence: ask only when none are. A
    // flag this game sent may still be on its way to the host when the host's sum left it: a round trip and a half
    // second after it, a difference is not yet one.
    // Nothing is compared before this game has started and taken the host's flags (a joiner still loading).
    if (!kit_given_ || !flag_out_.empty() || start_sync_) return;
    int ping = 0;
    for (const net::PeerInfo& info : net_->peers()) {
        if (info.index == 0) ping = info.ping_ms;
    }
    const std::uint64_t settle_ms = static_cast<std::uint64_t>(std::max(ping, 0)) + 500;
    if (now_ms() - last_flag_sent_ms_ < settle_ms) return;
    for (const net::ChecksumEntry& e : c.parts) {
        if (e.part != net::ChecksumPart::Flags) continue;
        ++checks_;
        if (e.crc == flags_crc()) {
            ++checks_matched_;
            continue;
        }
        if (tick() - repair_requested_tick_ < 60) return;
        ++repairs_;
        repair_requested_tick_ = tick();
        SH_LOG_INFO(GAME, "[COOP] flags differ from the host's: repair asked");
        net_->send(0, net::RepairRequest{1u << static_cast<int>(net::ChecksumPart::Flags)}, tick());
    }
}

void Session::send_full_flags(int peer) {
    const sh::game::SaveRecord& save = sh::game::save_record();
    net::Flags f;
    f.full = true;
    f.paper_maps = save.paper_maps;
    for (int w = 0; w < save.flag_words(); ++w) f.words.push_back(save.flag_word(w));
    for (const int bit : local_flags_) {
        if (bit / 32 < static_cast<int>(f.words.size()))
            f.words[static_cast<std::size_t>(bit / 32)] &= ~(1u << (bit % 32));
        f.changes.push_back({static_cast<std::uint32_t>(bit), true, true});
    }
    net_->send(peer, f, tick());
}

// ---- items --------------------------------------------------------------------------------------------------------

void Session::on_pickup(sh::hooks::Event& ev) {
    const std::string item = ev.get_string("item");
    const std::string flag = ev.get_string("flag");
    const ItemRole role = item_role(item);
    if (!flag.empty() && role != ItemRole::Weapon && role != ItemRole::Tool && playing()) {
        // An item taken once: while his question is open the others see it where it lies, as a ghost.
        const int bit = sh::ids::flag_number(flag.c_str());
        if (bit >= 0) {
            own_pickup_ = OwnPickup{bit, item, true};
            net::Pickup m{static_cast<std::uint8_t>(local_index_), item, static_cast<std::uint32_t>(bit),
                          net::PickupStage::Holds, local_map(),
                          static_cast<std::int32_t>(ev.get_int("x")), static_cast<std::int32_t>(ev.get_int("y")),
                          static_cast<std::int32_t>(ev.get_int("z"))};
            if (m.map.empty()) m.map = "-";
            if (hosting_) {
                net_->broadcast(m, tick());
            } else {
                net_->send(0, m, tick());
            }
        }
    }
    if (flag.empty() || (role != ItemRole::Weapon && role != ItemRole::Tool)) return;
    // A weapon or tool lies there for every player: its pickup flag is this player's alone.
    const int bit = sh::ids::flag_number(flag.c_str());
    if (bit < 0) return;
    local_flags_.insert(bit);
    flag_out_.push_back({static_cast<std::uint32_t>(bit), true, true});
}

std::vector<int> Session::partners_in_reach() const {
    std::vector<std::pair<std::int64_t, int>> near;
    if (!playing() || dead_) return {};
    const std::string map = local_map();
    const ent::Vec3 me = gs::chara_position(0);
    const std::int64_t reach = static_cast<std::int64_t>(rules().hand_over_radius) * rules().hand_over_radius;
    for (const auto& [i, p] : partners_) {
        if (!p.alive || p.map != map || !p.body.known()) continue;
        const std::int64_t d = dist2(me.x, me.z, p.body.newest().x, p.body.newest().z);
        if (d <= reach) near.emplace_back(d, i);
    }
    std::sort(near.begin(), near.end());
    std::vector<int> out;
    for (const auto& [d, i] : near) out.push_back(i);
    return out;
}

bool Session::can_give(const std::string& item) const {
    const ItemRole role = item_role(item);
    if (role == ItemRole::Weapon || role == ItemRole::Tool) return false;
    return !partners_in_reach().empty();
}

int Session::give_max_hook(int item, int count) {
    const Session& s = session();
    const char* name = item > 0 ? sh::ids::item_name(item) : nullptr;
    if (name == nullptr || count <= 0 || !s.can_give(name)) return 0;
    return item_role(name) == ItemRole::Consumable ? count : 1;
}

// The inventory's Give row: the Give window opens over the screen to choose the partner and the count.
void Session::give_hook(int item) {
    Session& s = session();
    const char* name = item > 0 ? sh::ids::item_name(item) : nullptr;
    if (name == nullptr || !s.can_give(name)) return;
    s.give_item_ = name;
    give_window_open();
}

bool Session::give_open_hook() { return give_window_shown(); }

Result<void> Session::open_give_window(const std::string& item) {
    if (!playing() || gs::game_state() != gs::GameState::InventoryScreen) {
        return Result<void>::fail("the inventory of a multiplayer game is not open");
    }
    const int id = sh::ids::item_number(item.c_str());
    sh::game::SaveRecord& save = sh::game::save_record();
    int slot = -1;
    for (int i = 0; id >= 0 && i < save.slot_count && slot < 0; ++i) {
        if (save.items[i].item == id) slot = i;
    }
    if (slot < 0) return Result<void>::fail("you do not have it");
    if (!can_give(item)) return Result<void>::fail("it cannot be given now (nobody near, or each player has his own)");
    // The ring turns to the item first, as the Give row of its commands would be reached.
    sh::game::session().system.inventory_selected = static_cast<std::uint8_t>(slot);
    sh::inventory::game::refresh_open_screen();
    give_hook(id);
    return Result<void>::ok();
}

sh::coop::GiveOffer Session::give_offer() const {
    sh::coop::GiveOffer o;
    if (give_item_.empty()) return o;
    const int id = sh::ids::item_number(give_item_.c_str());
    if (id < 0) return o;
    o.item = give_item_;
    o.label = "item." + std::string(sh::ids::display(give_item_)) + ".name";
    int count = 0;
    for (int i = 0; i < sh::game::save_record().slot_count; ++i) {
        const sh::game::SaveItem& it = sh::game::save_record().items[i];
        if (it.item == id) count += it.count;
    }
    o.max = item_role(give_item_) == ItemRole::Consumable ? count : std::min(count, 1);
    for (const int i : partners_in_reach()) {
        o.players.push_back({i, name_of(i), partners_.at(i).character});
    }
    return o;
}

Result<void> Session::give_to(int player, int count) {
    if (give_item_.empty()) return Result<void>::fail("no Give window is open");
    return hand_over(give_item_, player, count);
}

void Session::close_give() { give_item_.clear(); }

Result<void> Session::give(const std::string& item, int count) {
    const std::vector<int> near = partners_in_reach();
    if (!playing()) return Result<void>::fail("not in a multiplayer game");
    if (near.empty()) return Result<void>::fail(sh::i18n::ui_text("ui.coop.give.nobody"));
    return hand_over(item, near.front(), count);
}

Result<void> Session::hand_over(const std::string& item, int to, int count) {
    if (!playing()) return Result<void>::fail("not in a multiplayer game");
    const int id = sh::ids::item_number(item.c_str());
    if (id < 0) return Result<void>::fail("no item " + item);
    const ItemRole role = item_role(item);
    if (role == ItemRole::Weapon || role == ItemRole::Tool) return Result<void>::fail("each player has his own");
    if (!gs::inventory_has(id)) return Result<void>::fail("you do not have it");
    const std::vector<int> near = partners_in_reach();
    if (std::find(near.begin(), near.end(), to) == near.end()) {
        return Result<void>::fail(sh::i18n::ui_text("ui.coop.give.nobody"));
    }
    int taken = 0;
    for (int k = 0; k < std::max(1, count); ++k) {
        if (!sh::inventory::game::take(id, 1)) break;
        ++taken;
    }
    sh::inventory::game::tidy_live();
    if (taken == 0) return Result<void>::fail("you do not have it");
    screen_refresh_ = !sh::inventory::game::refresh_open_screen();
    net::Give g{static_cast<std::uint8_t>(local_index_), static_cast<std::uint8_t>(to), sh::ids::item_name(id),
                static_cast<std::uint16_t>(taken)};
    if (hosting_) {
        net_->send(to, g, tick());
    } else {
        net_->send(0, g, tick());
    }
    notice("ui.coop.give.done", name_of(to));
    SH_LOG_INFO(GAME, "[COOP] gave %d x %s to player %d", taken, item.c_str(), to);
    return Result<void>::ok();
}

void Session::take_give(int peer, const net::Give& g) {
    const int from = hosting_ ? peer : g.from;
    if (hosting_ && g.to != local_index_) {
        // To another joiner: the host passes it on.
        if (partners_.count(g.to) == 0) return;
        net::Give relayed = g;
        relayed.from = static_cast<std::uint8_t>(peer);
        net_->send(g.to, relayed, tick());
        return;
    }
    const int id = sh::ids::item_number(g.item.c_str());
    if (id < 0 || g.count == 0) return;
    gs::inventory_add(id, g.count);
    screen_refresh_ = !sh::inventory::game::refresh_open_screen();
    const auto it = partners_.find(from);
    notice("ui.coop.give.got", it != partners_.end() ? it->second.name : std::string());
    SH_LOG_INFO(GAME, "[COOP] got %d x %s from player %d", g.count, g.item.c_str(), from);
}

// ---- map events: doors that need everyone, scenes everyone sees -----------------------------------------------------

bool Session::gate_event(int event, int sys_state, int param) {
    Session& s = session();
    return !s.playing() || s.gate(event, sys_state, param);
}

bool Session::gate(int event, int sys_state, int param) {
    // A player who is out watches; his body follows a partner, and nothing he passes starts.
    if (dead_ && watching_ >= 0) return false;
    // A joiner starts nothing before his game has the host's flags: a scene the others saw long ago would ask to
    // play again for everyone.
    if (!hosting_ && (!kit_given_ || start_sync_)) return false;
    const std::string map = local_map();
    const MapData& md = map_data(map);
    std::string name, handler, shape;
    if (sys_state == static_cast<int>(gs::SysState::EventCallback)) {
        if (const sh::maps::ModEventInfo* mod = sh::maps::map_runtime().mod_event_at_slot(param)) {
            name = mod->id;
            handler = mod->handler;
        } else if (const auto it = md.handlers.find(param); it != md.handlers.end()) {
            handler = it->second.name;
            shape = it->second.shape;
        }
    }
    if (sys_state == static_cast<int>(gs::SysState::SaveMenu0) ||
        sys_state == static_cast<int>(gs::SysState::SaveMenu1)) {
        // A save point: it brings a fallen partner back first; only the host keeps the story's save.
        for (const auto& [i, p] : partners_) {
            if (p.alive) continue;
            const ent::Vec3 me = gs::chara_position(0);
            net::Revive r{static_cast<std::uint8_t>(i), me.x, me.z, static_cast<std::int16_t>(gs::chara_rotation(0).y)};
            if (hosting_) {
                net_->send(i, r, tick());
            } else {
                net_->send(0, r, tick());
            }
            notice("ui.coop.revived", p.name);
            return false;
        }
        if (!hosting_) {
            const std::uint64_t now = now_ms();
            if (now - wait_notice_ms_ > kNoticeEveryMs) {
                wait_notice_ms_ = now;
                notice("ui.coop.host_saves");
            }
            return false;
        }
        return true;
    }
    const bool loads_map = sys_state == static_cast<int>(gs::SysState::LoadOverlay);
    sh::coop::EventRule rule =
        sh::coop::event_rule(rules(), md.has_rules ? &md.rules : nullptr, name, handler, shape, loads_map);
    // A game script's own choice for its event (sh.coop.set_event_play), by the mod event's name or the handler.
    for (const std::string& key : {name, handler}) {
        if (key.empty()) continue;
        if (const auto it = script_event_play_.find(key); it != script_event_play_.end()) {
            rule.play = it->second;
            rule.radius = it->second == sh::coop::EventPlay::Door ? rules().map_door.radius : 0;
            break;
        }
    }
    // The game's Lua decides the story's own moments (scripts/game.lua): how the event plays, or to hold it while the
    // players it needs are not together (sh.coop.gather).
    if (sh::hooks::bus().has("coop.event")) {
        const char* plays[] = {"local", "gather", "door"};
        sh::hooks::Event ev("coop.event", true);
        ev.set("map", map, true)
            .set("handler", handler, true)
            .set("event", std::int64_t{event}, true)
            .set("kind", std::string(loads_map ? "door" : shape == "cutscene" ? "scene" : "event"), true)
            .set("play", std::string(plays[static_cast<int>(rule.play)]))
            .set("radius", std::int64_t{rule.radius});
        if (!sh::hooks::bus().emit(ev)) return false;
        if (const std::optional<sh::coop::EventPlay> play = sh::coop::event_play_from_name(ev.get_string("play"))) {
            rule.play = *play;
        }
        rule.radius = static_cast<std::int32_t>(std::clamp<std::int64_t>(ev.get_int("radius"), 0, INT32_MAX));
    }
    if (rule.play == sh::coop::EventPlay::Local) return true;
    if (rule.radius > 0) {
        std::vector<sh::coop::PlayerSpot> spots;
        const ent::Vec3 me = gs::chara_position(0);
        spots.push_back({me.x, me.z, !dead_, true});
        for (const auto& [i, p] : partners_) {
            sh::coop::PlayerSpot spot;
            spot.alive = p.alive;
            spot.on_map = p.map == map && p.body.known();
            if (spot.on_map) {
                spot.x = p.body.newest().x;
                spot.z = p.body.newest().z;
            }
            spots.push_back(spot);
        }
        if (!sh::coop::everyone_near(spots, me.x, me.z, rule.radius)) {
            const std::uint64_t now = now_ms();
            if (now - wait_notice_ms_ > kNoticeEveryMs) {
                wait_notice_ms_ = now;
                notice(rules().wait_message.c_str());
            }
            return false;
        }
    }
    net::EventStart e{map, static_cast<std::uint16_t>(event), handler, static_cast<std::uint8_t>(local_index_)};
    if (hosting_) {
        net_->broadcast(e, tick());
        if (rule.play == sh::coop::EventPlay::Gather) scene_ = SharedScene{map, event, false};
        SH_LOG_INFO(GAME, "[COOP] %s event %d (%s) for everyone", map.c_str(), event,
                    handler.empty() ? (loads_map ? "map door" : "-") : handler.c_str());
        return true;
    }
    // A joiner asks; the host starts it for everyone, this game included.
    const std::uint64_t now = now_ms();
    if (now - wait_notice_ms_ > 500) {
        wait_notice_ms_ = now;
        net_->send(0, e, tick());
    }
    return false;
}

void Session::take_event_start(int peer, const net::EventStart& e) {
    if (hosting_) {
        // A joiner's request: started for everyone when it is on the host's map (a scene) or everyone gathered (a
        // door, checked by the joiner who stands there).
        if (e.map != local_map()) return;
        // Only what could start here now: an event this game already played (its done flag set) or one whose
        // condition does not hold (a joiner whose flags are behind) is not played again for everyone.
        if (e.event >= gs::map_event_count()) return;
        const gs::MapEvent ev = gs::map_event(e.event);
        if ((ev.disabled_flag != 0 && gs::event_flag(ev.disabled_flag)) ||
            (ev.required_flag != 0 && !gs::event_flag(ev.required_flag))) {
            SH_LOG_INFO(GAME, "[COOP] player %d asked for %s event %d, which cannot start here: refused", peer,
                        e.map.c_str(), e.event);
            return;
        }
        net::EventStart out = e;
        out.by_player = static_cast<std::uint8_t>(peer);
        net_->broadcast(out, tick());
        pending_events_.push_back({e.map, e.event, now_ms() + kEventWaitMs});
        SH_LOG_INFO(GAME, "[COOP] player %d starts %s event %d for everyone", peer, e.map.c_str(), e.event);
        return;
    }
    if (peer != 0) return;
    pending_events_.push_back({e.map, e.event, now_ms() + kEventWaitMs});
}

void Session::run_pending_events() {
    const std::uint64_t now = now_ms();
    while (!pending_events_.empty() && pending_events_.front().until_ms < now) pending_events_.pop_front();
    if (pending_events_.empty()) return;
    if (gs::game_state() != gs::GameState::InGame || gs::sys_state() != gs::SysState::Gameplay) return;
    const PendingEvent e = pending_events_.front();
    pending_events_.pop_front();
    if (e.map != local_map() || e.event < 0 || e.event >= gs::map_event_count()) return;
    const gs::MapEvent ev = gs::map_event(e.event);
    // A joiner's request the host's own trigger has played meanwhile is not played twice (a joiner's game follows
    // the host's start, whose done flag may arrive before it runs).
    if (hosting_ && ev.disabled_flag != 0 && gs::event_flag(ev.disabled_flag)) return;
    if (ev.sys_state == static_cast<int>(gs::SysState::LoadOverlay)) gs::map_event_place_player(e.event);
    gs::map_event_start(e.event);
    if (ev.sys_state == static_cast<int>(gs::SysState::EventCallback)) scene_ = SharedScene{e.map, e.event, false};
    SH_LOG_INFO(GAME, "[COOP] runs %s event %d as the host started it", e.map.c_str(), e.event);
}

// ---- scenes every player watches: one skip for all ----------------------------------------------------------------

void Session::scene_frame() {
    if (!scene_) return;
    if (scene_->map != local_map()) {
        scene_.reset();
        skip_in_.reset();
        return;
    }
    const bool running = gs::game_state() == gs::GameState::InGame && gs::sys_state() == gs::SysState::EventCallback;
    if (running) {
        scene_->running = true;
        return;
    }
    if (scene_->running && gs::sys_state() == gs::SysState::Gameplay) {
        // The scene is over: a skip of it that did not land has nothing left to skip.
        scene_.reset();
        skip_in_.reset();
        skip_sent_step_ = -1;
    }
}

bool Session::scene_shared() const { return playing() && scene_ && gs::sys_state() == gs::SysState::EventCallback; }

Result<void> Session::skip_scene() {
    if (!scene_shared()) return Result<void>::fail("no scene every player watches is playing");
    if (!hosting_ && skip_mode_ != net::SkipMode::Anyone) {
        return Result<void>::fail("only the host skips a scene for everyone");
    }
    skip_requested_ = true;
    return Result<void>::ok();
}

Result<void> Session::set_skip_mode(const std::string& mode) {
    if (!hosting_) return Result<void>::fail("only the host chooses who skips scenes");
    if (mode != "host" && mode != "anyone") {
        return Result<void>::fail("scenes are skipped by host or anyone, not " + mode);
    }
    skip_mode_ = mode == "anyone" ? net::SkipMode::Anyone : net::SkipMode::Host;
    broadcast_lobby();
    SH_LOG_INFO(GAME, "[COOP] scenes are skipped by %s, for everyone", mode.c_str());
    return Result<void>::ok();
}

Result<void> Session::set_friendly_fire(bool on) {
    if (!hosting_) return Result<void>::fail("only the host chooses friendly fire");
    friendly_fire_ = on;
    broadcast_lobby();
    SH_LOG_INFO(GAME, "[COOP] friendly fire %s", on ? "on" : "off");
    return Result<void>::ok();
}

Result<void> Session::set_event_play(const std::string& name, const std::string& play) {
    if (name.empty()) return Result<void>::fail("an event needs a name");
    if (play.empty()) {
        script_event_play_.erase(name);
        return Result<void>::ok();
    }
    const std::optional<sh::coop::EventPlay> p = sh::coop::event_play_from_name(play);
    if (!p) return Result<void>::fail("an event plays local, gather or door, not " + play);
    script_event_play_[name] = *p;
    return Result<void>::ok();
}

bool Session::scene_skip_hook(bool pressed) {
    Session& s = session();
    if (!s.scene_shared()) return pressed;
    const int step = static_cast<int>(sh::game::session().system.flow.sys_steps[0]);
    if (s.hosting_) {
        pressed = pressed || std::exchange(s.skip_requested_, false);
        if (pressed && s.skip_sent_step_ != step) {
            s.skip_sent_step_ = step;
            s.net_->broadcast(net::SceneSkip{s.scene_->map, static_cast<std::uint16_t>(s.scene_->event), step}, tick());
            SH_LOG_INFO(GAME, "[COOP] the host skips %s event %d at step %d for everyone", s.scene_->map.c_str(),
                        s.scene_->event, step);
        }
        return pressed;
    }
    // A joiner's scene follows the host's skip, once his own script has come as far. His own press asks the host to
    // skip it for everyone when the room lets anyone skip; else it does nothing.
    pressed = pressed || std::exchange(s.skip_requested_, false);
    if (pressed && s.skip_mode_ == net::SkipMode::Anyone && s.skip_asked_step_ != step) {
        s.skip_asked_step_ = step;
        s.net_->send(0, net::SceneSkip{s.scene_->map, static_cast<std::uint16_t>(s.scene_->event), step}, tick());
        SH_LOG_INFO(GAME, "[COOP] asks the host to skip %s event %d at step %d for everyone", s.scene_->map.c_str(),
                    s.scene_->event, step);
    }
    if (s.skip_in_ && s.skip_in_->map == s.scene_->map && s.skip_in_->event == s.scene_->event &&
        step >= s.skip_in_->step) {
        s.skip_in_.reset();
        SH_LOG_INFO(GAME, "[COOP] %s event %d skipped at step %d as the host skipped it", s.scene_->map.c_str(),
                    s.scene_->event, step);
        return true;
    }
    return false;
}

bool Session::scene_text_skipped_hook() {
    const Session& s = session();
    if (!s.playing() || !s.scene_) return false;
    if (s.hosting_) return s.skip_requested_;
    return s.skip_in_ && s.skip_in_->map == s.scene_->map && s.skip_in_->event == s.scene_->event;
}

void Session::take_scene_skip(int peer, const net::SceneSkip& m) {
    if (hosting_) {
        // A joiner's skip: for everyone when the room lets anyone skip. The host's own scene is skipped here (its skip
        // goes to everyone); a scene the host does not watch is skipped by the others as the joiner asked.
        if (peer == 0 || skip_mode_ != net::SkipMode::Anyone) {
            SH_LOG_INFO(GAME, "[COOP] player %d asked to skip a scene: only the host skips", peer);
            return;
        }
        SH_LOG_INFO(GAME, "[COOP] player %d skips %s event %d for everyone", peer, m.map.c_str(), m.event);
        if (scene_shared() && scene_->map == m.map && scene_->event == m.event) {
            skip_requested_ = true;
        } else {
            net_->broadcast(m, tick());
        }
        return;
    }
    if (peer != 0) return;
    skip_in_ = m;
    SH_LOG_INFO(GAME, "[COOP] the host skipped %s event %d at step %d", m.map.c_str(), m.event, m.step);
}

// ---- monsters -----------------------------------------------------------------------------------------------------

// Each monster is simulated by one player's game, its owner: the nearest player, as the host decides. The owner's
// game runs it as in a single-player game (it goes for him); every other game moves its copy towards the owner's
// reports. A hit lands as the shooter saw it: a game that hurts a copy tells the owner, who takes the damage off.
void Session::enemies_frame(std::uint64_t now) {
    const std::string map = local_map();
    if (map != enemies_map_) {
        enemies_.clear();
        enemies_map_ = map;
    }
    const sh::coop::Rules& r = rules();
    net::EnemyStates out;
    out.map = map;
    for (int slot = 1; slot <= gs::kNpcSlots; ++slot) {
        const int chara = gs::chara_id(slot);
        if (chara <= 0 || !is_enemy(chara)) {
            enemies_.erase(slot);
            continue;
        }
        const std::string name = chara_name(chara);
        auto it = enemies_.find(slot);
        if (it == enemies_.end() || it->second.chara != name) {
            SharedEnemy e;
            e.chara = name;
            e.owner = 0;
            e.state.health = gs::chara_health(slot);
            it = enemies_.insert_or_assign(slot, e).first;
        }
        SharedEnemy& e = it->second;
        const ent::Vec3 pos = gs::chara_position(slot);
        if (hosting_) {
            // The nearest living player on this map owns it; a nearer one takes it over only by a margin. A player
            // in a scene has no world running under it: the monster goes to one who plays, so the scene holds nobody
            // else's game; only when everyone is in one does the nearest keep it. Under a menu the world goes on.
            const bool host_busy = in_scene();
            constexpr std::uint16_t kBusy = net::player_flag::kInScene;
            for (const bool busy_too : {false, true}) {
                std::int64_t best = INT64_MAX, current = INT64_MAX;
                int owner = -1;
                if (!dead_ && (busy_too || !host_busy)) {
                    best = dist2(pos.x, pos.z, gs::chara_position(0).x, gs::chara_position(0).z);
                    owner = 0;
                    if (e.owner == 0) current = best;
                }
                for (const auto& [i, p] : partners_) {
                    if (!p.alive || p.map != map || !p.body.known()) continue;
                    if (!busy_too && (p.body.newest().flags & kBusy) != 0) continue;
                    const std::int64_t d = dist2(pos.x, pos.z, p.body.newest().x, p.body.newest().z);
                    if (i == e.owner) current = d;
                    if (d < best) {
                        best = d;
                        owner = i;
                    }
                }
                if (owner < 0) continue;
                constexpr std::int64_t kMargin = static_cast<std::int64_t>(2 * 4096) * (2 * 4096);
                if (owner != e.owner && (current == INT64_MAX || best + kMargin < current)) e.owner = owner;
                break;
            }
        }
        const std::int32_t health = gs::chara_health(slot);
        if (e.owner == local_index_) {
            net::EnemyState s;
            s.slot = static_cast<std::uint8_t>(slot);
            s.chara = name;
            s.x = pos.x;
            s.y = pos.y;
            s.z = pos.z;
            s.yaw = static_cast<std::int16_t>(gs::chara_rotation(slot).y);
            s.health = health;
            s.target = static_cast<std::uint8_t>(e.owner);
            e.state = s;
            e.at_ms = now;
            out.enemies.push_back(s);
            continue;
        }
        // A copy: what this game's player did to it goes to the owner; then it follows the owner's report.
        if (health < e.state.health && health >= 0 && e.at_ms != 0) {
            net::EnemyHit h{static_cast<std::uint8_t>(slot), name, e.state.health - health, 0};
            if (hosting_) {
                if (partners_.count(e.owner) != 0) net_->send(e.owner, h, tick());
            } else {
                net_->send(0, h, tick());
            }
            e.state.health = health;
        }
        if (e.at_ms == 0) continue;
        const std::int64_t gap = dist2(pos.x, pos.z, e.state.x, e.state.z);
        ent::Vec3 next = pos;
        if (gap > static_cast<std::int64_t>(r.enemy_snap_distance) * r.enemy_snap_distance) {
            next = {e.state.x, e.state.y, e.state.z};
        } else {
            next.x += static_cast<std::int32_t>((static_cast<std::int64_t>(e.state.x - pos.x) * r.enemy_blend) >> 12);
            next.y += static_cast<std::int32_t>((static_cast<std::int64_t>(e.state.y - pos.y) * r.enemy_blend) >> 12);
            next.z += static_cast<std::int32_t>((static_cast<std::int64_t>(e.state.z - pos.z) * r.enemy_blend) >> 12);
        }
        gs::set_chara_position(slot, next);
        gs::set_chara_rotation_y(slot, e.state.yaw);
        if (e.state.health < health) gs::set_chara_health(slot, e.state.health);
        if (hosting_) {
            // The host passes on what the owner reported, with the owner it decided.
            net::EnemyState s = e.state;
            s.target = static_cast<std::uint8_t>(e.owner);
            out.enemies.push_back(s);
        }
    }
    if (out.enemies.empty()) return;
    // Long lists go in parts that fit the unreliable channel.
    while (!out.enemies.empty()) {
        net::EnemyStates part;
        part.map = out.map;
        const std::size_t n = std::min<std::size_t>(out.enemies.size(), 12);
        part.enemies.assign(out.enemies.begin(), out.enemies.begin() + static_cast<std::ptrdiff_t>(n));
        out.enemies.erase(out.enemies.begin(), out.enemies.begin() + static_cast<std::ptrdiff_t>(n));
        if (hosting_) {
            net_->broadcast(part, tick());
        } else {
            net_->send(0, part, tick());
        }
    }
}

void Session::take_enemies(int peer, const net::EnemyStates& states, std::uint64_t now) {
    if (states.map != local_map()) return;
    for (const net::EnemyState& s : states.enemies) {
        auto it = enemies_.find(s.slot);
        if (it == enemies_.end() || it->second.chara != s.chara) continue;  // not the same monster here
        SharedEnemy& e = it->second;
        if (hosting_) {
            // A joiner reports only what it owns.
            if (e.owner != peer) continue;
        } else {
            if (peer != 0) continue;
            e.owner = s.target;
            if (e.owner == local_index_) continue;  // this game runs it
        }
        e.state = s;
        e.at_ms = now;
    }
}

void Session::take_enemy_hit(int peer, const net::EnemyHit& h) {
    const auto it = enemies_.find(h.slot);
    if (it == enemies_.end() || it->second.chara != h.chara || h.amount <= 0) return;
    if (it->second.owner != local_index_) {
        if (hosting_ && partners_.count(it->second.owner) != 0) net_->send(it->second.owner, h, tick());
        return;
    }
    (void)peer;
    const std::int32_t health = gs::chara_health(h.slot);
    if (health > 0) gs::set_chara_health(h.slot, std::max(0, health - h.amount));
}

// ---- death and revival --------------------------------------------------------------------------------------------

bool Session::player_died() {
    Session& s = session();
    if (!s.playing()) return false;
    s.on_death();
    for (const auto& [i, p] : s.partners_) {
        if (p.alive) return true;  // the others play on; this player waits for a save point
    }
    return false;  // nobody is left: the game is over
}

void Session::on_death() {
    if (dead_) return;
    dead_ = true;
    watching_ = -1;
    died_ms_ = now_ms();
    (void)sh::input::touch::take_free_taps();  // taps of the play before do not switch whom he watches
    SH_LOG_INFO(GAME, "[COOP] this player is down");
    // Consumables are lost, weapons kept; story items go to the nearest living player in this room, else the host.
    sh::game::SaveRecord& save = sh::game::save_record();
    const std::string map = local_map();
    const ent::Vec3 me = gs::chara_position(0);
    int heir = -1;
    std::int64_t best = INT64_MAX;
    for (const auto& [i, p] : partners_) {
        if (!p.alive || p.map != map || !p.body.known()) continue;
        const std::int64_t d = dist2(me.x, me.z, p.body.newest().x, p.body.newest().z);
        if (d < best) {
            best = d;
            heir = i;
        }
    }
    if (heir < 0 && !hosting_ && partners_.count(0) != 0 && partners_[0].alive) heir = 0;
    for (int slot = 0; slot < sh::game::SaveRecord::kItemSlots; ++slot) {
        const int item = save.items[slot].item;
        const int count = save.items[slot].count;
        if (item == 0xFF || item <= 0 || count <= 0) continue;
        const char* name = sh::ids::item_name(item);
        if (name == nullptr) continue;
        const ItemRole role = item_role(name);
        if (role == ItemRole::Consumable) {
            for (int k = 0; k < count; ++k) sh::inventory::game::take(item, 1);
        } else if (role == ItemRole::Story && heir >= 0) {
            for (int k = 0; k < count; ++k) sh::inventory::game::take(item, 1);
            net::Give g{static_cast<std::uint8_t>(local_index_), static_cast<std::uint8_t>(heir), name,
                        static_cast<std::uint16_t>(count)};
            if (hosting_) {
                net_->send(heir, g, tick());
            } else {
                net_->send(0, g, tick());
            }
        }
    }
    sh::inventory::game::tidy_live();
    const net::PlayerDown d{static_cast<std::uint8_t>(local_index_)};
    if (hosting_) {
        net_->broadcast(d, tick());
    } else {
        net_->send(0, d, tick());
    }
    notice("ui.coop.down");
}

void Session::take_down(int peer, const net::PlayerDown& d) {
    const int who = hosting_ ? peer : d.player;
    if (hosting_) net_->broadcast(net::PlayerDown{static_cast<std::uint8_t>(peer)}, tick(), peer);
    if (const auto it = partners_.find(who); it != partners_.end()) {
        it->second.alive = false;
        notice("ui.coop.partner_down", it->second.name);
    }
    if (!dead_) return;
    for (const auto& [i, p] : partners_) {
        if (p.alive) return;
    }
    // Everyone is down at once: the game is over for all.
    gs::set_sys_state_next(gs::SysState::GameOver);
}

void Session::take_revive(int peer, const net::Revive& r) {
    if (hosting_ && r.player != local_index_) {
        if (partners_.count(r.player) != 0) net_->send(r.player, r, tick());
        return;
    }
    (void)peer;
    if (!dead_) return;
    dead_ = false;
    watching_ = -1;
    sh::game::player().reset_state();
    const std::int32_t health = Gameplay_MaxHealthQ12() / 2;
    gs::set_chara_health(0, health > 0 ? health : 50 * 4096);
    const std::int32_t d = rules().revive_distance;
    const std::int32_t x = r.x + static_cast<std::int32_t>((static_cast<std::int64_t>(gs::sin_q12(r.yaw)) * d) >> 12);
    const std::int32_t z = r.z + static_cast<std::int32_t>((static_cast<std::int64_t>(gs::cos_q12(r.yaw)) * d) >> 12);
    if (r.x != 0 || r.z != 0) gs::place_player(x, z, nullptr);
    notice("ui.coop.back");
    SH_LOG_INFO(GAME, "[COOP] revived at a save point");
}

// ---- watching while out ------------------------------------------------------------------------------------------

bool Session::player_hidden() {
    const Session& s = session();
    return s.playing() && s.dead_ && s.watching_ >= 0;
}

// The living partners on this map, in their order: whom a dead player can watch.
std::vector<int> Session::watchable() const {
    std::vector<int> out;
    const std::string map = local_map();
    for (const auto& [i, p] : partners_) {
        if (p.alive && p.map == map && p.body.known()) out.push_back(i);
    }
    return out;
}

// A dead player's camera follows a living partner: his own (hidden) body goes where the partner is each frame, so
// the camera, the rooms and the fog follow as they follow the player. Left and right (or a click, a tap) pick the
// next partner. He starts watching once his death has played out.
void Session::spectate_frame(std::uint64_t now) {
    constexpr std::uint64_t kFallMs = 3000;
    if (gs::game_state() != gs::GameState::InGame) return;
    if (watching_ < 0 && now - died_ms_ < kFallMs) return;
    const std::vector<int> list = watchable();
    if (list.empty()) {
        watching_ = watching_ >= 0 ? kWatchingNobody : watching_;
        return;
    }
    auto at = std::find(list.begin(), list.end(), watching_);
    if (at == list.end()) at = list.begin();
    const sh::game::PadState& pad = sh::game::session().game.pads[0];
    int step = 0;
    if ((pad.clicked & (gs::pad::kDpadRight | gs::pad::kStickRight)) != 0 || sh::input::mouse_pointer().left_clicked() ||
        sh::input::touch::take_free_taps() > 0) {
        step = 1;
    }
    if ((pad.clicked & (gs::pad::kDpadLeft | gs::pad::kStickLeft)) != 0) step = -1;
    std::ptrdiff_t k = (at - list.begin()) + step;
    const std::ptrdiff_t n = static_cast<std::ptrdiff_t>(list.size());
    k = ((k % n) + n) % n;
    if (watching_ != list[static_cast<std::size_t>(k)]) {
        watching_ = list[static_cast<std::size_t>(k)];
        SH_LOG_INFO(GAME, "[COOP] watching player %d (%s)", watching_, partners_.at(watching_).name.c_str());
    }
    const Partner& p = partners_.at(watching_);
    sh::coop::BodyState b;
    if (!p.body.sample(now, rules().interpolation_ms, b)) b = p.body.newest();
    gs::set_chara_position(0, {b.x, b.y, b.z});
    gs::set_chara_rotation_y(0, b.yaw);
}

// ---- the overlay: who is where ------------------------------------------------------------------------------------

void Session::draw_overlay() {
    Session& s = session();
    if (!s.playing()) return;
    s.overlay();
    s.comms_overlay();
}

namespace {

// A text of the interface with a player's name in it.
std::string with_name(const char* key, const std::string& name) {
    std::string line = sh::i18n::ui_text(key);
    if (const std::size_t at = line.find("{name}"); at != std::string::npos) line.replace(at, 6, name);
    return line;
}

// A text of the interface with a count of milliseconds in it ("{ms}").
std::string with_ms(const char* key, int ms) {
    std::string line = sh::i18n::ui_text(key);
    if (const std::size_t at = line.find("{ms}"); at != std::string::npos) line.replace(at, 4, std::to_string(ms));
    return line;
}

}  // namespace

sh::overlay::Color character_colour(const std::string& character, float alpha) {
    // The hue of the tip of the character's map arrow (the game's arrow is blue at the tip), light enough to read.
    const sh::coop::Playable* p = rules().playable(character);
    const float hue = std::fmod(240.0f + (p != nullptr ? p->map_hue : 0.0f), 360.0f) / 60.0f;
    const float x = 1.0f - std::fabs(std::fmod(hue, 2.0f) - 1.0f);
    float c[3] = {0.0f, 0.0f, 0.0f};
    static constexpr int kOrder[6][2] = {{0, 1}, {1, 0}, {1, 2}, {2, 1}, {2, 0}, {0, 2}};
    const int sector = std::min(5, static_cast<int>(hue));
    c[kOrder[sector][0]] = 1.0f;
    c[kOrder[sector][1]] = x;
    constexpr float kWhite = 0.55f;  // mixed with white: a pastel of the hue
    return {kWhite + (1.0f - kWhite) * c[0], kWhite + (1.0f - kWhite) * c[1], kWhite + (1.0f - kWhite) * c[2], alpha};
}

void Session::overlay() {
    sh::overlay::Overlay& o = sh::overlay::overlay();
    const float w = o.width(), h = o.height();
    if (w <= 0.f || h <= 0.f) return;
    const float px = std::max(12.f, h / 36.f);
    // A centred line wrapped to most of the screen's width; returns the y under it.
    auto centred = [&](const std::string& line, float size, float top, const sh::overlay::Color& c) {
        std::vector<std::string> lines = sh::hud::overlay_text().wrap(line, size, w * 0.9f);
        if (lines.empty()) lines.push_back(line);
        for (const std::string& l : lines) {
            sh::hud::overlay_text().draw(l, size, w * 0.5f, top, c, sh::hud::TextAlign::Centre);
            top += size * 1.2f;
        }
        return top;
    };
    constexpr std::uint64_t kNoticeShownMs = 4000;
    if (!in_play() || gs::game_state() != gs::GameState::InGame) return;
    // A joiner's own ping to the host, small in the lower left corner.
    if (const int own = hosting_ ? -1 : ping_of(0); own >= 0) {
        sh::hud::overlay_text().draw(with_ms("ui.coop.ping", own), px * 0.6f, px * 0.5f, h - px * 0.9f,
                                     {0.8f, 0.8f, 0.8f, 0.75f});
    }
    if (dead_ && watching_ >= 0) {
        const auto it = partners_.find(watching_);
        const bool someone = it != partners_.end() && watching_ != kWatchingNobody;
        const std::string first =
            someone ? with_name("ui.coop.spectate.watching", it->second.name) : sh::i18n::ui_text("ui.coop.spectate.nobody");
        const float y = h * 0.86f;
        const sh::overlay::Color c =
            someone ? character_colour(it->second.character, 0.95f) : sh::overlay::Color{0.85f, 0.85f, 0.85f, 0.9f};
        const float below = centred(first, px, y, c);
        // While the notice of the fall is up it already says how to come back.
        const bool noticed = !notice_text_.empty() && now_ms() - notice_ms_ < kNoticeShownMs;
        std::string second = noticed ? std::string() : std::string(sh::i18n::ui_text("ui.coop.spectate.revive"));
        if (someone && watchable().size() > 1) {
            const bool touch = sh::input::touch::controls_enabled() && sh::input::last_device() != sh::input::LastDevice::Pad;
            second += (second.empty() ? "" : "   ") +
                      std::string(sh::i18n::ui_text(touch ? "ui.coop.spectate.switch_touch" : "ui.coop.spectate.switch"));
        }
        if (!second.empty()) centred(second, px * 0.7f, below, {0.8f, 0.8f, 0.8f, 0.8f});
    }
    const std::string map = local_map();
    const sh::world_scene::source::Camera cam = sh::world_scene::source::camera();
    const sh::overlay::Rect pic = o.frame().picture;
    float row = px * 0.6f;
    for (const auto& [i, p] : partners_) {
        const bool here = p.map == map && p.body.known();
        char line[160];
        if (!here) {
            std::snprintf(line, sizeof(line), "%s: %s", p.name.c_str(),
                          p.map.empty() ? sh::i18n::ui_text("ui.coop.connecting") : sh::i18n::ui_text("ui.coop.elsewhere"));
        } else {
            std::snprintf(line, sizeof(line), "%s%s", p.name.c_str(),
                          p.alive ? "" : sh::i18n::ui_text("ui.coop.down_mark"));
        }
        sh::hud::overlay_text().draw(line, px * 0.8f, px * 0.6f, row, {0.85f, 0.85f, 0.85f, 0.8f});
        // His ping beside his name, and a speaker while he is heard.
        float after = px * 0.6f + sh::hud::overlay_text().measure(line, px * 0.8f).width + px * 0.4f;
        if (const int ping = ping_of(i); ping >= 0) {
            const std::string ms = with_ms("ui.coop.ping.short", ping);
            sh::hud::overlay_text().draw(ms, px * 0.65f, after, row + px * 0.1f, {0.7f, 0.7f, 0.7f, 0.75f});
            after += sh::hud::overlay_text().measure(ms, px * 0.65f).width + px * 0.3f;
        }
        if (voice_talking(i)) voice_mark(after, row, px * 0.8f, character_colour(p.character, 0.95f));
        row += px;
        if (!here || gs::sys_state() != gs::SysState::Gameplay) continue;
        // The marker over the partner's head (about 1.9 m up), projected as the world pass draws.
        const sh::coop::BodyState& b = p.body.newest();
        const double g[3] = {b.x / 16.0, (b.y - 7782) / 16.0, b.z / 16.0};
        double v[3];
        for (int r = 0; r < 3; ++r) v[r] = cam.m[r][0] * g[0] + cam.m[r][1] * g[1] + cam.m[r][2] * g[2] + cam.t[r];
        if (v[2] <= 16.0 || cam.h <= 0.f) continue;
        const float* rect = sh::render::published().world_ortho_rect;
        if (rect[1] == rect[0] || rect[3] == rect[2]) continue;
        const double fx = (cam.h * v[0] / v[2] + cam.ofs_x - rect[0]) / (rect[1] - rect[0]);
        const double fy = (cam.h * v[1] / v[2] + cam.ofs_y - rect[2]) / (rect[3] - rect[2]);
        const float x = static_cast<float>(pic.x + fx * pic.w), y = static_cast<float>(pic.y + fy * pic.h);
        if (x < 0.f || x > w || y < 0.f || y > h) continue;
        const sh::overlay::Color c =
            p.alive ? character_colour(p.character, 0.9f) : sh::overlay::Color{0.9f, 0.3f, 0.3f, 0.9f};
        sh::hud::overlay_text().draw(p.name, px * 0.7f, x, y - px, c, sh::hud::TextAlign::Centre);
        o.quad(sh::overlay::Space::Picture, {x - px * 0.15f, y - px * 0.15f, px * 0.3f, px * 0.3f}, c);
        if (voice_talking(i)) {
            const float half = sh::hud::overlay_text().measure(p.name, px * 0.7f).width * 0.5f;
            voice_mark(x + half + px * 0.2f, y - px, px * 0.7f, c);
        }
    }
}

// ---- what a player's body does: sounds, gun flashes, bullet marks ---------------------------------------------------

namespace {

constexpr std::size_t kMaxEffectsQueued = 64;
// Effect::sound_flags: a footstep's request (the placement fades by distance).
constexpr std::uint8_t kSoundStep = 0x80;

}  // namespace

void Session::player_sound_hook(int sound, int volume, int pitch, int flags, bool step) {
    Session& s = session();
    if (!s.playing() || sound <= 0 || sound > 0xFFFF || s.effects_out_.size() >= kMaxEffectsQueued) return;
    net::Effect e;
    e.kind = net::EffectKind::Sound;
    e.sound = static_cast<std::uint16_t>(sound);
    e.volume = static_cast<std::uint8_t>(std::clamp(volume, 0, 255));
    e.pitch = static_cast<std::int8_t>(std::clamp(pitch, -128, 127));
    e.sound_flags = static_cast<std::uint8_t>((flags & 0x7) | (step ? kSoundStep : 0));
    s.effects_out_.push_back(e);
}

void Session::player_flash_hook(int attack, int yaw, int pitch) {
    Session& s = session();
    if (!s.playing() || s.effects_out_.size() >= kMaxEffectsQueued) return;
    net::Effect e;
    e.kind = net::EffectKind::Flash;
    e.attack = attack;
    e.yaw = static_cast<std::int16_t>(yaw);
    e.aim_pitch = static_cast<std::int16_t>(pitch);
    s.effects_out_.push_back(e);
}

void Session::player_bullet_mark_hook(const std::int32_t* point, const std::int32_t* direction,
                                      const std::int32_t* origin) {
    Session& s = session();
    if (!s.playing() || s.effects_out_.size() >= kMaxEffectsQueued) return;
    net::Effect e;
    e.kind = net::EffectKind::Decal;
    for (int c = 0; c < 3; ++c) {
        e.point[static_cast<std::size_t>(c)] = point[c];
        e.direction[static_cast<std::size_t>(c)] = direction[c];
        e.origin[static_cast<std::size_t>(c)] = origin[c];
    }
    s.effects_out_.push_back(e);
}

void Session::effects_frame() {
    if (effects_out_.empty()) return;
    net::Effects m;
    m.player = static_cast<std::uint8_t>(local_index_);
    m.map = local_map();
    if (m.map.empty()) {
        effects_out_.clear();
        return;
    }
    for (std::size_t at = 0; at < effects_out_.size(); at += net::kMaxEffects) {
        const std::size_t n = std::min<std::size_t>(effects_out_.size() - at, net::kMaxEffects);
        m.effects.assign(effects_out_.begin() + static_cast<std::ptrdiff_t>(at),
                         effects_out_.begin() + static_cast<std::ptrdiff_t>(at + n));
        if (hosting_) {
            net_->broadcast(m, tick());
        } else {
            net_->send(0, m, tick());
        }
    }
    effects_out_.clear();
}

// A partner's shot, swing or step, where this game draws his body: the same sound placed by distance and side, his
// gun's flash in his hand and the mark his bullet left on the wall.
void Session::take_effects(int peer, const net::Effects& m) {
    const int who = hosting_ ? peer : m.player;
    if (hosting_) {
        net::Effects relayed = m;
        relayed.player = static_cast<std::uint8_t>(peer);
        net_->broadcast(relayed, tick(), peer);
    } else if (peer != 0) {
        return;
    }
    if (who == local_index_ || m.map != local_map() || !in_play()) return;
    const auto it = partners_.find(who);
    if (it == partners_.end() || !it->second.body.known()) return;
    sh::coop::BodyState b;
    if (!it->second.body.sample(now_ms(), rules().interpolation_ms, b)) b = it->second.body.newest();
    const std::int32_t at[3] = {b.x, b.y, b.z};
    int flashes = 0, marks = 0, sounds = 0;
    for (const net::Effect& e : m.effects) {
        switch (e.kind) {
            case net::EffectKind::Sound:
                if ((e.sound_flags & kSoundStep) != 0) {
                    Sfx_WithPitchPlay(e.sound, at, e.volume, e.pitch);
                } else {
                    Sfx_WithFlagsAndPitchPlay(e.sound, at, e.volume, e.sound_flags & 0x7, e.pitch);
                }
                ++sounds;
                break;
            case net::EffectKind::Flash:
                if (who >= 0 && who < static_cast<int>(puppets().size())) {
                    Combat_WeaponEffectSpawn(e.attack, e.yaw, e.aim_pitch,
                                             puppets()[static_cast<std::size_t>(who)].data());
                }
                ++flashes;
                break;
            case net::EffectKind::Decal:
                sh::render::bullet_decal_add({e.point[0], e.point[1], e.point[2]},
                                             {e.direction[0], e.direction[1], e.direction[2]},
                                             {e.origin[0], e.origin[1], e.origin[2]});
                ++marks;
                break;
        }
    }
    if (flashes + marks > 0) {
        SH_LOG_INFO(GAME, "[COOP] player %d shot: %d flash, %d bullet marks, %d sounds at (%.2f, %.2f)", who, flashes,
                    marks, sounds, b.x / 4096.0, b.z / 4096.0);
    } else {
        SH_LOG_DEBUG(GAME, "[COOP] player %d: %d sounds", who, sounds);
    }
}

// ---- friendly fire ------------------------------------------------------------------------------------------------

// The stretch this player's shot or swing passed through: a partner standing in it is hurt, when the host allows it.
// Aiming never takes a partner for a target: only what the weapon really passes through counts.
void Session::player_strike_hook(const std::int32_t* from, const std::int32_t* offset, std::int32_t damage) {
    Session& s = session();
    if (!s.playing() || !s.friendly_fire_ || s.dead_ || damage <= 0) return;
    // An enemy takes the attack's power whole; a partner a share of it (a handgun shot's power is all his health).
    damage = static_cast<std::int32_t>(static_cast<std::int64_t>(damage) * rules().friendly_fire_percent / 100);
    if (damage <= 0) return;
    constexpr std::int32_t kHeight = 7168;  // 1.75 m: a body from the feet up (+Y is down)
    constexpr std::uint64_t kOncePerMs = 300;  // a swing's steps or a burst of pellets hurt him once
    const double reach = static_cast<double>(rules().player_radius) + 410.0;
    const double ox = offset[0], oy = offset[1], oz = offset[2];
    const double flat = ox * ox + oz * oz;
    const std::string map = s.local_map();
    const std::uint64_t now = now_ms();
    for (auto& [i, p] : s.partners_) {
        if (!p.alive || p.map != map || !p.body.known() || now - p.struck_ms < kOncePerMs) continue;
        sh::coop::BodyState b;
        if (!p.body.sample(now, rules().interpolation_ms, b)) b = p.body.newest();
        double t = 0.0;
        if (flat > 1.0) t = std::clamp(((b.x - from[0]) * ox + (b.z - from[2]) * oz) / flat, 0.0, 1.0);
        const double dx = from[0] + ox * t - b.x, dz = from[2] + oz * t - b.z;
        const double y = from[1] + oy * t;
        if (dx * dx + dz * dz > reach * reach || y < b.y - kHeight || y > b.y + 410) continue;
        p.struck_ms = now;
        const net::PlayerHit h{static_cast<std::uint8_t>(i), damage, 0, static_cast<std::uint8_t>(s.local_index_)};
        if (s.hosting_ || i == 0) {
            s.net_->send(i, h, tick());
        } else {
            s.net_->send(0, h, tick());
        }
        SH_LOG_INFO(GAME, "[COOP] friendly fire: this player's attack hit player %d (%s) for %d", i, p.name.c_str(),
                    damage);
    }
}

void Session::take_player_hit(int peer, const net::PlayerHit& h) {
    const int by = hosting_ ? peer : h.attacker_slot;
    if (hosting_ && h.player != local_index_) {
        if (partners_.count(h.player) == 0) return;
        net::PlayerHit relayed = h;
        relayed.attacker_slot = static_cast<std::uint8_t>(peer);
        net_->send(h.player, relayed, tick());
        return;
    }
    if (h.player != local_index_ || !friendly_fire_ || dead_ || h.amount <= 0) return;
    const std::int32_t health = gs::chara_health(0);
    if (health <= 0) return;
    gs::set_chara_health(0, std::max(0, health - std::min(h.amount, 1000 * 4096)));
    SH_LOG_INFO(GAME, "[COOP] friendly fire: hit by player %d for %d (health %d)", by, h.amount, gs::chara_health(0));
}

// ---- pickups: a ghost of the item another player is taking --------------------------------------------------------

void Session::take_pickup(int peer, const net::Pickup& m) {
    const int who = hosting_ ? peer : m.player;
    if (hosting_) {
        net::Pickup relayed = m;
        relayed.player = static_cast<std::uint8_t>(peer);
        net_->broadcast(relayed, tick(), peer);
    } else if (peer != 0) {
        return;
    }
    if (who == local_index_) return;
    if (m.stage == net::PickupStage::Holds) {
        if (m.map != local_map()) return;
        ghosts_[static_cast<int>(m.flag)] = Ghost{who, now_ms()};
        SH_LOG_INFO(GAME, "[COOP] player %d is taking %s: its ghost shows here", who, m.item.c_str());
        return;
    }
    if (ghosts_.erase(static_cast<int>(m.flag)) != 0) {
        SH_LOG_INFO(GAME, "[COOP] player %d %s %s", who, m.stage == net::PickupStage::Took ? "took" : "left",
                    m.item.c_str());
    }
}

// This player's pickup question closed: the others hear whether he took the item.
void Session::pickup_frame() {
    if (own_pickup_.flag < 0) return;
    if (gs::game_state() != gs::GameState::InGame || gs::sys_state() != gs::SysState::Gameplay) return;
    const bool took = gs::event_flag(own_pickup_.flag);
    net::Pickup m{static_cast<std::uint8_t>(local_index_), own_pickup_.item,
                  static_cast<std::uint32_t>(own_pickup_.flag), took ? net::PickupStage::Took : net::PickupStage::Left,
                  local_map().empty() ? std::string("-") : local_map(), 0, 0, 0};
    if (hosting_) {
        net_->broadcast(m, tick());
    } else {
        net_->send(0, m, tick());
    }
    own_pickup_ = {};
}

bool Session::pickup_ghost_hook(const char* flag) {
    Session& s = session();
    if (s.ghosts_.empty() || flag == nullptr) return false;
    const auto it = s.ghosts_.find(sh::ids::flag_number(flag));
    if (it == s.ghosts_.end()) return false;
    const std::uint64_t now = now_ms();
    constexpr std::uint64_t kLongestMs = 60000;  // a question nobody closes (a lost message) ends the ghost
    if (now - it->second.since_ms > kLongestMs) {
        s.ghosts_.erase(it);
        return false;
    }
    // Drawn on two frames of three, a flicker that reads as half there.
    return (now / 33) % 3 != 0;
}

// ---- the story's gates ----------------------------------------------------------------------------------------------

bool Session::everyone_here(std::int32_t radius) const {
    if (!playing()) return true;
    const std::string map = local_map();
    std::vector<sh::coop::PlayerSpot> spots;
    const ent::Vec3 me = gs::chara_position(0);
    spots.push_back({me.x, me.z, !dead_, true});
    for (const auto& [i, p] : partners_) {
        sh::coop::PlayerSpot spot;
        spot.alive = p.alive;
        spot.on_map = p.map == map && p.body.known();
        if (spot.on_map) {
            spot.x = p.body.newest().x;
            spot.z = p.body.newest().z;
        }
        spots.push_back(spot);
    }
    return sh::coop::everyone_near(spots, me.x, me.z, radius);
}

bool Session::all_players_near(std::int32_t radius) const { return everyone_here(radius); }

bool Session::gather(std::int32_t radius, const std::string& message) {
    if (everyone_here(radius)) return true;
    const std::uint64_t now = now_ms();
    if (now - wait_notice_ms_ > kNoticeEveryMs) {
        wait_notice_ms_ = now;
        const std::string key = message.empty() ? rules().wait_message : message;
        notice(key.c_str());
        SH_LOG_INFO(GAME, "[COOP] the story waits for every player within %.1f m", radius / 4096.0);
    }
    return false;
}

}  // namespace sh::features::coop
