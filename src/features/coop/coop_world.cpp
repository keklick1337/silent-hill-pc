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
#include "engine/config/gameplay_config.h"
#include "engine/coop/coop_link.h"
#include "render/gpu/render_state.h"
#include "render/world/world_scene_source.h"
#include "engine/entities/anim_bank.h"
#include "engine/entities/character_record.h"
#include "engine/game_state/game_state.h"
#include "engine/game_state/save_record.h"
#include "engine/game_state/session.h"
#include "engine/gameflow/game/world_under_screen.h"
#include "engine/ids/game_numbers.h"
#include "engine/inventory/game/inventory_host.h"
#include "engine/inventory/item_catalog.h"
#include "engine/log/sh_log.h"
#include "engine/maps/map_runtime.h"
#include "engine/math/geometry_state.h"
#include "engine/player/player.h"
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
#include "render/overlay/overlay.h"
#include "render/scene/scene.h"

extern "C" void WorldGfx_PartnerDraw(void* bones, const char* glb, std::int32_t shift);
extern "C" int Pc_Options_RequestLeave(void);

namespace sh::features::coop {

namespace net = sh::net;
namespace gs = sh::game_state;
namespace ent = sh::entities;
using sh::coop::ItemRole;

namespace {

constexpr std::uint32_t kPerPlayerFlag = 0x80000000u;  // a FlagChange naming a flag each player keeps for himself
constexpr int kNoticeEveryMs = 2000;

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
    l.save_partners = &Session::save_partners_hook;
    l.load_partners = &Session::load_partners_hook;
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
    l.save_partners = nullptr;
    l.load_partners = nullptr;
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
    if (!in_play()) {
        // A screen over the game (inventory, map, options): the others' worlds do not wait for it, so this one does
        // not either. Its monsters come on and may kill him; the screen closes for a player who is dying.
        const gs::GameState g = gs::game_state();
        const bool screen = g == gs::GameState::InventoryScreen || g == gs::GameState::PaperMapScreen ||
                            g == gs::GameState::OptionScreen || g == gs::GameState::LoadStatusScreen;
        if (!screen || !gs::map_events_loaded() || !last_state_) return;
        world_under_screen();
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
    if (dead_) spectate_frame(now);
    if (kit_given_) inventory_frame(now);
    if (!flag_out_.empty()) {
        last_flag_sent_ms_ = now;
        net::Flags f;
        f.changes = std::move(flag_out_);
        flag_out_.clear();
        if (hosting_) {
            net_->broadcast(f, t);
        } else {
            net_->send(0, f, t);
        }
    }
    if (t - last_pose_tick_ >= static_cast<std::uint32_t>(r.pose_every_ticks) || t < last_pose_tick_) {
        last_pose_tick_ = t;
        send_player_state();
        push_apart();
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
        const double a = late_yaw_ * (2.0 * 3.14159265358979 / 4096.0);
        const double d = rules().late_distance;
        // To the host's right, so the two do not start inside each other.
        gs::place_player(late_x_ + static_cast<std::int32_t>(std::cos(a) * d),
                         late_z_ - static_cast<std::int32_t>(std::sin(a) * d), nullptr);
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
    if (items == sent_items_) return;
    sent_items_ = items;
    net::Inventory m;
    m.health = gs::chara_health(0);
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
    SH_LOG_INFO(GAME, "[COOP] inventory restored from the host's save (%d items)", static_cast<int>(items.size()));
}

void Session::send_restore(int peer) {
    const auto p = partners_.find(peer);
    if (p == partners_.end()) return;
    const auto saved = restore_.find(p->second.name);
    if (saved == restore_.end()) return;
    net::Inventory m;
    m.restore = true;
    m.health = saved->second.health;
    for (const sh::coop::SavedPartner::Item& it : saved->second.items) {
        if (static_cast<int>(m.items.size()) >= net::kMaxKit) break;
        m.items.push_back({it.item, static_cast<std::uint16_t>(std::clamp(it.count, 0, 0xFFFF))});
    }
    net_->send(peer, m, tick());
    p->second.items = m.items;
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
    s.x = p.x;
    s.z = p.z;
    s.yaw = static_cast<std::int16_t>(gs::chara_rotation(0).y);
    s.kit = late_kit();
    // The flags follow when his game has started (give_kit asks for them): a warp would reset them before.
    net_->send(peer, s, tick());
    send_restore(peer);
    SH_LOG_INFO(GAME, "[COOP] player %d joins the game in progress on %s (%d kit items)", peer, s.map.c_str(),
                static_cast<int>(s.kit.size()));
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
    s.flags = flags;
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
    if (s.playing()) s.draw_partner_bodies();
}

void Session::draw_partner_bodies() {
    if (!in_play()) return;
    if (rules().hide_partners_in_scenes && gs::sys_state() == gs::SysState::EventCallback) return;
    static std::map<int, std::array<ent::BoneCoord, ent::kPlayerBoneCount>> puppets;
    const std::string map = local_map();
    const std::uint64_t now = now_ms();
    const ent::BoneCoord* own = slots().player_bones;
    for (auto& [index, p] : partners_) {
        sh::coop::BodyState b;
        if (!p.body.known() || !p.body.sample(now, rules().interpolation_ms, b)) continue;
        if (b.map != map || (b.flags & net::player_flag::kVisible) == 0) continue;
        const std::string glb = glb_of(p.character);
        if (glb.empty()) continue;
        std::array<ent::BoneCoord, ent::kPlayerBoneCount>& bones = puppets[index];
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
        WorldGfx_PartnerDraw(bones.data(), glb.c_str(), 1);
    }
}

// Players are as solid to each other as characters are: each game pushes its own player out of a partner by half the
// overlap, so the two pushes together part them without either game moving the other's player.
void Session::push_apart() {
    if (dead_ || gs::sys_state() != gs::SysState::Gameplay) return;
    const std::int32_t radius = rules().player_radius;
    if (radius <= 0) return;
    const std::string map = local_map();
    ent::Vec3 me = gs::chara_position(0);
    bool moved = false;
    for (const auto& [index, p] : partners_) {
        if (!p.body.known() || p.map != map || !p.alive) continue;
        const sh::coop::BodyState& b = p.body.newest();
        if (std::abs(b.y - me.y) > 2 * 4096) continue;  // another floor
        const double dx = static_cast<double>(me.x) - b.x;
        const double dz = static_cast<double>(me.z) - b.z;
        const double d = std::sqrt(dx * dx + dz * dz);
        const double min = 2.0 * radius;
        if (d >= min) continue;
        const double push = (min - d) / 2.0;
        const double nx = d > 1.0 ? dx / d : 1.0;
        const double nz = d > 1.0 ? dz / d : 0.0;
        me.x += static_cast<std::int32_t>(std::lround(nx * push));
        me.z += static_cast<std::int32_t>(std::lround(nz * push));
        moved = true;
    }
    if (moved) gs::set_chara_position(0, me);
}

// ---- flags --------------------------------------------------------------------------------------------------------

void Session::on_flag(const std::string& name, bool value) {
    if (applying_remote_) return;
    const int bit = sh::ids::flag_number(name.c_str());
    if (bit < 0) return;
    if (local_flags_.count(bit) != 0) return;
    flag_out_.push_back({static_cast<std::uint32_t>(bit), value});
}

void Session::take_flags(int peer, const net::Flags& f) {
    if (!hosting_ && peer != 0) return;
    const int end = sh::ids::flag_bit_end();
    applying_remote_ = true;
    if (f.full) {
        // The host's whole set (a repair): every shared flag as the host has it; each player's own stay.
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
            if (next != now) save.set_flag_word(w, next);
        }
        SH_LOG_INFO(GAME, "[COOP] flags %s from the host (%d words)%s%s", start_sync_ ? "taken" : "repaired", words,
                    differed.empty() ? "" : ": ", differed.c_str());
        start_sync_ = false;
    }
    std::vector<net::FlagChange> forward;
    for (const net::FlagChange& c : f.changes) {
        if ((c.flag & kPerPlayerFlag) != 0) {
            const int bit = static_cast<int>(c.flag & ~kPerPlayerFlag);
            if (bit >= 0 && bit < end) local_flags_.insert(bit);
            forward.push_back(c);
            continue;
        }
        if (c.flag >= static_cast<std::uint32_t>(end)) continue;  // a name this game does not know: refused
        if (local_flags_.count(static_cast<int>(c.flag)) != 0) continue;
        gs::set_event_flag(static_cast<int>(c.flag), c.value);
        forward.push_back(c);
    }
    applying_remote_ = false;
    if (hosting_ && !forward.empty()) {
        net::Flags out;
        out.changes = std::move(forward);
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
    for (int w = 0; w < save.flag_words(); ++w) f.words.push_back(save.flag_word(w));
    for (const int bit : local_flags_) {
        f.changes.push_back({kPerPlayerFlag | static_cast<std::uint32_t>(bit), true});
    }
    net_->send(peer, f, tick());
}

// ---- items --------------------------------------------------------------------------------------------------------

void Session::on_pickup(sh::hooks::Event& ev) {
    const std::string item = ev.get_string("item");
    const std::string flag = ev.get_string("flag");
    const ItemRole role = item_role(item);
    if (flag.empty() || (role != ItemRole::Weapon && role != ItemRole::Tool)) return;
    // A weapon or tool lies there for every player: its pickup flag is this player's alone.
    const int bit = sh::ids::flag_number(flag.c_str());
    if (bit < 0) return;
    local_flags_.insert(bit);
    flag_out_.push_back({kPerPlayerFlag | static_cast<std::uint32_t>(bit), true});
}

bool Session::can_give(const std::string& item) const {
    if (!playing() || dead_) return false;
    const ItemRole role = item_role(item);
    if (role == ItemRole::Weapon || role == ItemRole::Tool) return false;
    const std::string map = local_map();
    const ent::Vec3 me = gs::chara_position(0);
    const std::int64_t reach = static_cast<std::int64_t>(rules().hand_over_radius) * rules().hand_over_radius;
    for (const auto& [i, p] : partners_) {
        if (p.alive && p.map == map && p.body.known() &&
            dist2(me.x, me.z, p.body.newest().x, p.body.newest().z) <= reach) {
            return true;
        }
    }
    return false;
}

int Session::give_max_hook(int item, int count) {
    const Session& s = session();
    const char* name = item > 0 ? sh::ids::item_name(item) : nullptr;
    if (name == nullptr || count <= 0 || !s.can_give(name)) return 0;
    return item_role(name) == ItemRole::Consumable ? count : 1;
}

void Session::give_hook(int item, int count) {
    if (const char* name = item > 0 ? sh::ids::item_name(item) : nullptr) {
        const Result<void> r = session().give(name, count);
        if (!r) session().notice("ui.coop.give.failed", r.error());
    }
}

Result<void> Session::give(const std::string& item, int count) {
    if (!playing()) return Result<void>::fail("not in a multiplayer game");
    const int id = sh::ids::item_number(item.c_str());
    if (id < 0) return Result<void>::fail("no item " + item);
    const ItemRole role = item_role(item);
    if (role == ItemRole::Weapon || role == ItemRole::Tool) return Result<void>::fail("each player has his own");
    if (!gs::inventory_has(id)) return Result<void>::fail("you do not have it");
    const std::string map = local_map();
    const ent::Vec3 me = gs::chara_position(0);
    int to = -1;
    std::int64_t best = static_cast<std::int64_t>(rules().hand_over_radius) * rules().hand_over_radius;
    for (const auto& [i, p] : partners_) {
        if (!p.alive || p.map != map || !p.body.known()) continue;
        const std::int64_t d = dist2(me.x, me.z, p.body.newest().x, p.body.newest().z);
        if (d <= best) {
            best = d;
            to = i;
        }
    }
    if (to < 0) return Result<void>::fail(sh::i18n::ui_text("ui.coop.give.nobody"));
    int taken = 0;
    for (int k = 0; k < std::max(1, count); ++k) {
        if (!sh::inventory::game::take(id, 1)) break;
        ++taken;
    }
    sh::inventory::game::tidy_live();
    if (taken == 0) return Result<void>::fail("you do not have it");
    net::Give g{static_cast<std::uint8_t>(local_index_), static_cast<std::uint8_t>(to), sh::ids::item_name(id),
                static_cast<std::uint16_t>(taken)};
    if (hosting_) {
        net_->send(to, g, tick());
    } else {
        net_->send(0, g, tick());
    }
    notice("ui.coop.give.done", partners_[to].name);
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
    const sh::coop::EventRule rule =
        sh::coop::event_rule(rules(), md.has_rules ? &md.rules : nullptr, name, handler, shape, loads_map);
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
        net::EventStart out = e;
        out.by_player = static_cast<std::uint8_t>(peer);
        net_->broadcast(out, tick());
        pending_events_.push_back({e.map, e.event, now_ms() + 10000});
        SH_LOG_INFO(GAME, "[COOP] player %d starts %s event %d for everyone", peer, e.map.c_str(), e.event);
        return;
    }
    if (peer != 0) return;
    pending_events_.push_back({e.map, e.event, now_ms() + 10000});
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
    if (ev.sys_state == static_cast<int>(gs::SysState::LoadOverlay)) gs::map_event_place_player(e.event);
    gs::map_event_start(e.event);
    SH_LOG_INFO(GAME, "[COOP] runs %s event %d as the host started it", e.map.c_str(), e.event);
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
    if (!s.playing()) {
        s.title_notice();
        return;
    }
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

void Session::title_notice() {
    constexpr std::uint64_t kNoticeShownMs = 5000;
    const bool shown = !notice_text_.empty() && now_ms() - notice_ms_ < kNoticeShownMs;
    if (!shown) {
        // A session that ended leaves the link once its last notice is gone: a game alone takes no branch of it.
        if (!active()) sh::coop::link().draw_overlay = nullptr;
        return;
    }
    sh::overlay::Overlay& o = sh::overlay::overlay();
    const float w = o.width(), h = o.height();
    if (w <= 0.f || h <= 0.f) return;
    const float px = std::max(12.f, h / 36.f);
    std::vector<std::string> lines = sh::hud::overlay_text().wrap(notice_text_, px, w * 0.9f);
    if (lines.empty()) lines.push_back(notice_text_);
    const float pitch = px * 1.25f;
    const float top = px * 0.4f;
    o.rect(sh::overlay::Space::Picture, {0.f, 0.f, w, top * 2.f + pitch * static_cast<float>(lines.size())},
           {0.f, 0.f, 0.f, 0.7f});
    float y = top;
    for (const std::string& l : lines) {
        sh::hud::overlay_text().draw(l, px, w * 0.5f, y, {0.95f, 0.95f, 0.95f, 1.f}, sh::hud::TextAlign::Centre);
        y += pitch;
    }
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
    float notice_bottom = 0.f;
    if (!notice_text_.empty() && now_ms() - notice_ms_ < kNoticeShownMs) {
        notice_bottom = centred(notice_text_, px, h * 0.82f, {0.95f, 0.95f, 0.95f, 0.9f});
    }
    if (!in_play() || gs::game_state() != gs::GameState::InGame) return;
    if (dead_ && watching_ >= 0) {
        const auto it = partners_.find(watching_);
        const bool someone = it != partners_.end() && watching_ != kWatchingNobody;
        const std::string first =
            someone ? with_name("ui.coop.spectate.watching", it->second.name) : sh::i18n::ui_text("ui.coop.spectate.nobody");
        const float y = std::max(h * 0.86f, notice_bottom);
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

}  // namespace sh::features::coop
