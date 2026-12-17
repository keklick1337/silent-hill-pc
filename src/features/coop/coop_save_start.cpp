// SPDX-License-Identifier: GPL-3.0-or-later
//
// A session begun from one of the host's saves (docs/coop/architecture.md, section 5): the host loads it through the
// load screen; its named JSON goes to every joiner as the Start's snapshot blob, and each joiner loads the same world
// with his own body and things (engine/save/partner_start.h).
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "engine/config/pc_config.h"
#include "engine/game_state/game_state.h"
#include "engine/log/sh_log.h"
#include "engine/save/partner_start.h"
#include "engine/save/save_game.h"
#include "engine/save/save_service.h"
#include "engine/screens/save_layout.h"
#include "features/coop/coop_data.h"
#include "features/coop/coop_session.h"
#include "net/crypto/room_key.h"
#include "net/session/net_session.h"

namespace sh::features::coop {

namespace {

namespace fs = std::filesystem;
namespace gs = sh::game_state;
namespace net = sh::net;
namespace sv = sh::save;

constexpr std::size_t kMaxSnapshot = 4u << 20;  // a save's JSON is some tens of KiB
constexpr int kQuickSlots = 10;
constexpr std::size_t kListedSaves = 8;

// "q1".."q10": a quick save (0-based index), else a save's number.
struct Slot {
    bool quick = false;
    int number = 0;
};

std::optional<Slot> parse_slot(std::string_view text) {
    Slot s;
    if (!text.empty() && (text.front() == 'q' || text.front() == 'Q')) {
        s.quick = true;
        text.remove_prefix(1);
    }
    if (text.empty() || text.size() > 6) return std::nullopt;
    int n = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return std::nullopt;
        n = n * 10 + (c - '0');
    }
    if (s.quick) {
        if (n < 1 || n > kQuickSlots) return std::nullopt;
        s.number = n - 1;
    } else {
        if (n < 1) return std::nullopt;
        s.number = n;
    }
    return s;
}

std::string location_key(int location) {
    static const std::vector<std::string> keys = sh::screens::SaveScreenLayout{}.location_keys;
    return location >= 0 && location < static_cast<int>(keys.size()) ? keys[static_cast<std::size_t>(location)]
                                                                     : keys.front();
}

// The session's own save files: what the load screen of each game loads.
fs::path session_file(const std::string& name) { return sv::active_store().root() / "coop" / name; }

Result<void> write_session_file(const fs::path& path, const sv::SlotRecord& record) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) return Result<void>::fail("cannot make " + path.parent_path().string() + ": " + ec.message());
    return sv::active_store().write_at(path, record);
}

}  // namespace

std::vector<sh::coop::Api::SaveRow> Session::saves() const {
    std::vector<SaveRow> out;
    if (phase_ != Phase::Hosting) return out;
    sv::SaveStore& store = sv::active_store();
    for (int i = 0; i < kQuickSlots; ++i) {
        const sv::SlotRead r = store.read_quick(i);
        if (r.state != sv::SlotState::Ok || store.from_newer_game(r.record.game_version)) continue;
        const Result<sv::SaveGame> g = sv::from_json(r.record.state);
        if (!g) continue;
        SaveRow row;
        row.slot = "q" + std::to_string(i + 1);
        row.location = location_key(r.record.summary.location);
        row.minutes = static_cast<int>(r.record.summary.play_time / 4096u / 60u);
        row.difficulty = g.value().difficulty;
        row.story = g.value().story;
        out.push_back(std::move(row));
    }
    for (const sv::SaveEntry& e : store.list()) {
        if (out.size() >= kListedSaves) break;
        if (e.state != sv::SlotState::Ok || e.newer_format || store.from_newer_game(e.game_version)) continue;
        SaveRow row;
        row.slot = std::to_string(e.number);
        row.location = location_key(e.location_id);
        row.minutes = static_cast<int>(e.play_time_seconds / 60.0);
        row.difficulty = e.has_difficulty ? e.difficulty : 0;
        row.story = e.story;
        out.push_back(std::move(row));
    }
    return out;
}

Result<void> Session::start_save(const std::string& slot_text) {
    if (phase_ != Phase::Hosting) return Result<void>::fail("only the host starts, from the lobby");
    if (const Result<void> ready = everyone_ready(); !ready) return ready;
    const std::optional<Slot> slot = parse_slot(slot_text);
    if (!slot) return Result<void>::fail("no save " + slot_text + " (a save's number, or q1 for the quick save)");
    sv::SaveStore& store = sv::active_store();
    const sv::SlotRead read = slot->quick ? store.read_quick(slot->number) : store.read(slot->number);
    if (read.state == sv::SlotState::Empty) return Result<void>::fail("save " + slot_text + " is empty");
    if (read.state != sv::SlotState::Ok) return Result<void>::fail("save " + slot_text + " is damaged: " + read.error);
    if (store.from_newer_game(read.record.game_version)) {
        return Result<void>::fail("save " + slot_text + " was made by a newer version of the game");
    }
    const Result<sv::SaveGame> game = sv::from_json(read.record.state);
    if (!game) return Result<void>::fail("save " + slot_text + " is damaged: " + game.error());
    if (!game.value().map.named() || gs::map_find(game.value().map.name.c_str()) < 0) {
        return Result<void>::fail("save " + slot_text + " is on a map this game does not have");
    }
    const std::string& text = read.record.state;
    if (text.size() > kMaxSnapshot) return Result<void>::fail("save " + slot_text + " is too large to share");
    const fs::path own = session_file("host.sav");
    if (const Result<void> w = write_session_file(own, read.record); !w) return Result<void>::fail(w.error());

    // The save's JSON goes first on the reliable channel: every joiner has it when the Start that names it comes.
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    net::BlobBegin b;
    b.id = ++next_blob_ == 0 ? ++next_blob_ : next_blob_;
    b.kind = net::BlobKind::Snapshot;
    b.size = static_cast<std::uint32_t>(text.size());
    b.hash = net::room::sha256(bytes);
    net_->broadcast(b, 0);
    for (std::size_t at = 0; at < bytes.size(); at += net::kBlobChunk) {
        net::BlobChunk c;
        c.id = b.id;
        c.offset = static_cast<std::uint32_t>(at);
        const std::span<const std::uint8_t> part = bytes.subspan(at, std::min(net::kBlobChunk, bytes.size() - at));
        c.bytes.assign(part.begin(), part.end());
        net_->broadcast(c, 0);
    }

    difficulty_ = game.value().difficulty;
    story_ = game.value().story;
    start_map_.clear();
    from_save_ = true;
    checkpoint_ = slot->quick ? "q" + std::to_string(slot->number + 1) : std::to_string(slot->number);
    net::Start s;
    s.rng_seed = monster_seed_;
    s.snapshot_blob = b.id;
    s.difficulty = static_cast<std::int8_t>(difficulty_);
    s.story = story_;
    s.allow_cheats = allow_cheats_;
    net_->broadcast(s, 0);
    phase_ = Phase::Playing;
    broadcast_lobby();
    SH_LOG_INFO(NET, "[COOP] the session starts from save %s (%s, %zu bytes to every joiner)", slot_text.c_str(),
                game.value().map.name.c_str(), text.size());
    begin_game(own.string());
    return Result<void>::ok();
}

void Session::take_snapshot_begin(const net::BlobBegin& b) {
    if (phase_ != Phase::Lobby) return;
    snapshot_ = {};
    if (b.size > kMaxSnapshot) {
        SH_LOG_WARN(NET, "[COOP] the host's save is %u bytes: refused", b.size);
        return;
    }
    snapshot_.id = b.id;
    snapshot_.size = b.size;
    snapshot_.hash = b.hash;
    snapshot_.bytes.reserve(b.size);
}

void Session::take_snapshot_chunk(const net::BlobChunk& c) {
    // In order on the reliable channel; anything else spoils the snapshot, and the Start that names it then fails.
    if (c.offset != snapshot_.bytes.size() || snapshot_.bytes.size() + c.bytes.size() > snapshot_.size) {
        SH_LOG_WARN(NET, "[COOP] the host's save came out of order (offset %u)", c.offset);
        snapshot_.id = 0;
        return;
    }
    snapshot_.bytes.append(reinterpret_cast<const char*>(c.bytes.data()), c.bytes.size());
}

std::string Session::joiner_save_file(std::uint32_t blob) {
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(snapshot_.bytes.data()),
                                              snapshot_.bytes.size());
    if (snapshot_.id != blob || snapshot_.bytes.size() != snapshot_.size ||
        !net::room::same(net::room::sha256(bytes), snapshot_.hash)) {
        fail("ui.coop.error.snapshot", "the host's save did not arrive whole");
        return {};
    }
    const Result<sv::SaveGame> host = sv::from_json(snapshot_.bytes);
    if (!host) {
        fail("ui.coop.error.snapshot", host.error());
        return {};
    }
    sv::PartnerStart own = sv::partner_start(host.value(), name_, sh::config::settings().coopPlayerId);
    restore_items_.reset();
    if (own.saved) {
        std::vector<net::KitEntry> items;
        for (const sh::coop::SavedPartner::Item& it : own.saved->items) {
            if (static_cast<int>(items.size()) >= net::kMaxKit) break;
            items.push_back({it.item, static_cast<std::uint16_t>(std::clamp(it.count, 0, 0xFFFF))});
        }
        restore_items_ = std::move(items);
    }
    sv::SlotRecord record;
    record.state = sv::to_json(own.game);
    record.game_version = sv::active_store().game_version();
    record.summary.sequence = 1;
    record.summary.play_time = own.game.play_time;
    record.summary.save_count = static_cast<std::uint16_t>(own.game.save_count);
    // Named by the player's place in the room: games that share one save folder (a machine running several) do not
    // write over each other's start.
    const fs::path path = session_file("joiner" + std::to_string(local_index_) + ".sav");
    if (const Result<void> w = write_session_file(path, record); !w) {
        fail("ui.coop.error.snapshot", w.error());
        return {};
    }
    SH_LOG_INFO(NET, "[COOP] the host's save (%zu bytes) is this game's start on %s, %s", snapshot_.bytes.size(),
                own.game.map.name.c_str(), own.saved ? "with what this player carried in it" : "with the starting kit");
    snapshot_ = {};
    return path.string();
}

}  // namespace sh::features::coop
