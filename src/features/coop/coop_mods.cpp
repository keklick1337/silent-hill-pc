// SPDX-License-Identifier: GPL-3.0-or-later
//
// Mods from the host (docs/coop/architecture.md, section 5). A joiner whose mods differ from the host's is admitted
// as a guest: the host sends its mod list, the guest asks for the mods it lacks and receives them file by file into
// multiplayer/.partial/. Each file is checked against its SHA-256, the whole mod against the hash the host's Hello
// check uses, and only then is the folder moved to multiplayer/<id>-<hash>/; nothing of it is read or run before.
// With every mod in place the game takes exactly the host's set (engine/mods/session_mods.h) and joins again: at once
// when every mod of both sets applies without a restart (mod.json "requires_restart": false), else after a restart.
#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <iterator>
#include <set>

#include "engine/game_state/game_state.h"
#include "engine/log/sh_log.h"
#include "engine/mods/mods_admin.h"
#include "engine/mods/data_reload.h"
#include "engine/mods/manifest.h"
#include "engine/mods/registry.h"
#include "engine/mods/session_mods.h"
#include "features/coop/coop_data.h"
#include "features/coop/coop_master.h"
#include "features/coop/coop_mod_files.h"
#include "features/coop/coop_session.h"
#include "net/crypto/room_key.h"
#include "net/protocol/mod_files.h"
#include "net/session/net_session.h"
#include "ui/menu/pc_debug_menu.h"

namespace sh::features::coop {

namespace net = sh::net;
namespace fs = std::filesystem;
namespace gs = sh::game_state;

namespace {

constexpr std::size_t kMaxGuests = 4;
// The host sends while less than this waits in the channel, and at most kSendPerFrame a frame: a transfer never
// fills the memory with what the network has not taken yet, nor holds up the host's game.
constexpr std::size_t kSendWindow = 512 * 1024;
constexpr std::size_t kSendPerFrame = 2 * 1024 * 1024;
// The menu shows "restarting" for a moment before the game goes.
constexpr std::uint64_t kRestartDelayMs = 700;
// The Multiplayer screen of a re-join is tried this long while the title is not yet ready for it.
constexpr std::uint64_t kRejoinMenuMs = 10000;
// A guest who asks for nothing this long gives his place to others.
constexpr std::uint64_t kGuestIdleMs = 5 * 60 * 1000;

std::uint64_t clock_ms() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

}  // namespace

struct Session::ModServe {
    std::vector<std::string> queue;  // ids asked for, first first
    std::vector<TreeFile> files;     // of the mod being sent
    std::size_t next_file = 0;
    std::ifstream in;
    bool sending = false;  // a file's BlobBegin went out, its bytes follow
    std::uint32_t blob = 0;
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
    std::uint64_t busy_ms = 0;  // when he last asked for something or was sent something
};

struct Session::ModFetch {
    std::vector<net::ModOffer> offers;
    std::vector<bool> have;
    std::string stage;  // "" until the list came, "offer", "download", "apply" (no restart), "restart", "manual"
    std::uint64_t total = 0;
    std::uint64_t done = 0;  // bytes of the mods finished before the current one
    std::size_t current = 0;
    bool fetching = false;  // offers[current] is on its way
    ModReceiver rx;
    std::uint64_t restart_at_ms = 0;
    sh::mods::SessionMods next;  // the set "apply" switches to
};

Session::Session() = default;
Session::~Session() = default;

// ---- the host -----------------------------------------------------------------------------------------------------

bool Session::admit_mod_guest(const net::Hello& hello) {
    if (!hosting_ || lobby_closed_ || mod_serves_.size() >= kMaxGuests) return false;
    SH_LOG_INFO(NET, "[COOP] %s has other mods (%zu, this game %zu): offering this game's", hello.player_name.c_str(),
                hello.mods.size(), own_mods_.size());
    return true;
}

void Session::on_mod_guest(int peer) {
    mod_serves_[peer] = std::make_unique<ModServe>();
    mod_serves_[peer]->busy_ms = clock_ms();
    net::ModList list;
    for (const net::ModInfo& own : own_mods_) {
        net::ModOffer offer;
        offer.mod = own;
        for (const sh::mods::ResolvedMod* m : sh::mods::registry().active()) {
            if (m->candidate.manifest.id != own.id) continue;
            for (const TreeFile& f : tree_files(m->candidate.root, nullptr, false)) {
                ++offer.files;
                offer.bytes += f.size;
            }
        }
        list.mods.push_back(std::move(offer));
    }
    net_->send(peer, list, 0);
}

bool Session::forget_mod_guest(int peer, const std::string& why) {
    if (mod_serves_.erase(peer) == 0) return false;
    SH_LOG_INFO(NET, "[COOP] mod guest %d left: %s", peer, why.c_str());
    return true;
}

void Session::take_mod_request(int peer, const net::ModRequest& r) {
    const auto it = mod_serves_.find(peer);
    if (!hosting_ || it == mod_serves_.end()) return;
    const bool known =
        std::any_of(own_mods_.begin(), own_mods_.end(), [&](const net::ModInfo& m) { return m.id == r.id; });
    if (!known || it->second->queue.size() >= static_cast<std::size_t>(net::kMaxMods)) {
        SH_LOG_WARN(NET, "[COOP] guest %d asked for '%s', which this game does not offer", peer, r.id.c_str());
        net_->drop(peer, net::LeaveReason::Error);
        mod_serves_.erase(it);
        return;
    }
    it->second->queue.push_back(r.id);
    it->second->busy_ms = clock_ms();
}

void Session::mods_frame() {
    if (!net_) return;
    if (!hosting_) {
        if (fetch_ && fetch_->stage == "apply") {
            apply_mods_live();
            return;
        }
        if (fetch_ && fetch_->stage == "restart" && fetch_->restart_at_ms != 0 && clock_ms() >= fetch_->restart_at_ms) {
            fetch_->restart_at_ms = 0;
            net_->close(net::LeaveReason::Quit);
            const Result<void> r = sh::mods::request_restart();
            // Here only when this game cannot start itself again (a phone): the player does, within a few minutes.
            SH_LOG_WARN(NET, "[COOP] restart: %s; start the game again to play with the host's mods",
                        r ? "" : r.error().c_str());
            fetch_->stage = "manual";
            notice("ui.coop.mods.manual");
        }
        return;
    }
    std::vector<int> drops;
    const std::uint64_t now = clock_ms();
    for (auto& [peer, owned] : mod_serves_) {
        ModServe& sv = *owned;
        std::size_t budget = kSendPerFrame;
        std::string error;
        const bool idle = !sv.sending && sv.queue.empty() && sv.next_file >= sv.files.size();
        if (!idle) sv.busy_ms = now;
        if (idle && now - sv.busy_ms > kGuestIdleMs) error = "asked for nothing for five minutes";
        while (budget > 0 && error.empty() && net_->buffered(peer) < kSendWindow) {
            if (!sv.sending) {
                if (sv.next_file >= sv.files.size()) {
                    if (sv.queue.empty()) break;
                    const std::string id = sv.queue.front();
                    sv.queue.erase(sv.queue.begin());
                    const auto own = std::find_if(own_mods_.begin(), own_mods_.end(),
                                                  [&](const net::ModInfo& m) { return m.id == id; });
                    const sh::mods::ResolvedMod* mod = nullptr;
                    for (const sh::mods::ResolvedMod* m : sh::mods::registry().active()) {
                        if (m->candidate.manifest.id == id) mod = m;
                    }
                    if (own == own_mods_.end() || mod == nullptr) {
                        error = "mod " + id + " is gone";
                        break;
                    }
                    net::Digest tree{};
                    sv.files = tree_files(mod->candidate.root, &tree, true);
                    sv.next_file = 0;
                    if (tree != own->hash) {
                        error = "mod " + id + " changed since the game was opened";
                        break;
                    }
                    for (const TreeFile& f : sv.files) {
                        if (!net::valid_mod_path(f.path) || f.size > net::kMaxModFileBytes) {
                            error = "mod " + id + " has a file no joiner may take: " + f.path;
                        }
                    }
                    SH_LOG_INFO(NET, "[COOP] sending mod %s (%zu files) to guest %d", id.c_str(), sv.files.size(),
                                peer);
                    continue;
                }
                const TreeFile& f = sv.files[sv.next_file];
                net::BlobBegin b;
                b.id = ++next_blob_ == 0 ? ++next_blob_ : next_blob_;
                b.kind = net::BlobKind::ModFile;
                b.name = f.path;
                b.size = static_cast<std::uint32_t>(f.size);
                b.hash = f.hash;
                if (!net_->send(peer, b, 0)) {
                    error = "the link refused a message";
                    break;
                }
                sv.blob = b.id;
                sv.offset = 0;
                sv.size = b.size;
                if (sv.size == 0) {
                    ++sv.next_file;
                    continue;
                }
                sv.in = std::ifstream(f.file, std::ios::binary);
                sv.sending = true;
                if (!sv.in) error = "cannot read " + f.path;
                continue;
            }
            net::BlobChunk c;
            c.id = sv.blob;
            c.offset = sv.offset;
            const std::size_t want = std::min<std::size_t>(net::kBlobChunk, sv.size - sv.offset);
            c.bytes.resize(want);
            sv.in.read(reinterpret_cast<char*>(c.bytes.data()), static_cast<std::streamsize>(want));
            if (static_cast<std::size_t>(sv.in.gcount()) != want) {
                error = "a file got shorter while it was sent";
                break;
            }
            if (!net_->send(peer, c, 0)) {
                error = "the link refused a message";
                break;
            }
            sv.offset += static_cast<std::uint32_t>(want);
            budget -= std::min(budget, want);
            if (sv.offset == sv.size) {
                sv.in.close();
                sv.sending = false;
                ++sv.next_file;
            }
        }
        if (!error.empty()) {
            SH_LOG_WARN(NET, "[COOP] mods for guest %d: %s", peer, error.c_str());
            drops.push_back(peer);
        }
    }
    for (int peer : drops) {
        net_->drop(peer, net::LeaveReason::Error);
        mod_serves_.erase(peer);
    }
}

// ---- the joiner ---------------------------------------------------------------------------------------------------

void Session::on_mods_only() {
    phase_ = Phase::Mods;
    fetch_ = std::make_unique<ModFetch>();
    // Who fetches the host's mods means to play: he comes back from the restart ready, unless he says otherwise.
    ready_ = true;
    SH_LOG_INFO(NET, "[COOP] the host plays with other mods: waiting for its list");
}

void Session::take_mod_list(int peer, const net::ModList& m) {
    if (hosting_ || peer != 0 || phase_ != Phase::Mods || !fetch_ || !fetch_->stage.empty()) return;
    std::set<std::string> ids;
    std::uint64_t total = 0;
    fetch_->offers = m.mods;
    fetch_->have.assign(m.mods.size(), false);
    for (std::size_t i = 0; i < m.mods.size(); ++i) {
        const net::ModOffer& o = m.mods[i];
        if (!net::valid_mod_id(o.mod.id) || !ids.insert(lower(o.mod.id)).second) {
            fail_mods("the host named a mod '" + o.mod.id + "'");
            return;
        }
        if (o.files > net::kMaxModFiles || o.bytes > net::kMaxModDownload) {
            fail_mods("mod " + o.mod.id + " is too large");
            return;
        }
        // A mod fetched for an earlier session is used again when it is still the same.
        const fs::path cached = sh::mods::multiplayer_dir() / net::mod_folder(o.mod) / utf8_path(o.mod.id);
        std::error_code ec;
        if (fs::is_directory(cached, ec) && !fs::is_symlink(cached, ec) && tree_hash(cached) == o.mod.hash) {
            fetch_->have[i] = true;
            continue;
        }
        total += o.bytes;
    }
    if (total > net::kMaxModDownload) {
        fail_mods("the host's mods are larger than a download may be");
        return;
    }
    fetch_->total = total;
    fetch_->stage = "offer";
    SH_LOG_INFO(NET, "[COOP] the host plays with %zu mod(s); %llu bytes to download", m.mods.size(),
                static_cast<unsigned long long>(total));
    for (std::size_t i = 0; i < m.mods.size(); ++i) {
        SH_LOG_INFO(NET, "[COOP]   %s %s, %u files, %llu bytes%s", m.mods[i].mod.id.c_str(),
                    m.mods[i].mod.version.c_str(), m.mods[i].files, static_cast<unsigned long long>(m.mods[i].bytes),
                    fetch_->have[i] ? ", already here" : "");
    }
    // A host without mods, or with mods all here already, asks for a restart and no download; a download is asked
    // on the page itself, which a toast would cover.
    if (total == 0) notice(m.mods.empty() ? "ui.coop.mods.short.none" : "ui.coop.mods.short.have");
}

Result<void> Session::download_mods() {
    if (phase_ != Phase::Mods || !fetch_ || fetch_->stage != "offer") {
        return Result<void>::fail("no mods of a host are offered");
    }
    fetch_->stage = "download";
    fetch_->current = 0;
    fetch_->fetching = false;
    request_next_mod();
    return Result<void>::ok();
}

void Session::request_next_mod() {
    ModFetch& f = *fetch_;
    std::size_t i = f.fetching ? f.current + 1 : 0;
    while (i < f.offers.size() && f.have[i]) ++i;
    if (i >= f.offers.size()) {
        finish_mods();
        return;
    }
    const net::ModOffer& o = f.offers[i];
    f.current = i;
    f.fetching = true;
    const Result<void> started = f.rx.start(sh::mods::multiplayer_dir() / ".partial" / net::mod_folder(o.mod), o);
    if (!started) {
        fail_mods(started.error());
        return;
    }
    SH_LOG_INFO(NET, "[COOP] downloading mod %s (%u files)", o.mod.id.c_str(), o.files);
    if (f.rx.complete()) {
        complete_mod();
        return;
    }
    net_->send(0, net::ModRequest{o.mod.id}, 0);
}

void Session::take_blob_begin(int peer, const net::BlobBegin& b) {
    if (hosting_ || peer != 0 || !fetch_ || fetch_->stage != "download" || !fetch_->fetching) return;
    if (const Result<void> r = fetch_->rx.begin(b); !r) {
        fail_mods(r.error());
        return;
    }
    if (fetch_->rx.complete()) complete_mod();
}

void Session::take_blob_chunk(int peer, const net::BlobChunk& c) {
    if (hosting_ || peer != 0 || !fetch_ || fetch_->stage != "download" || !fetch_->fetching) return;
    if (const Result<void> r = fetch_->rx.chunk(c); !r) {
        fail_mods(r.error());
        return;
    }
    if (fetch_->rx.complete()) complete_mod();
}

void Session::complete_mod() {
    ModFetch& f = *fetch_;
    const net::ModOffer& o = f.offers[f.current];
    if (const Result<void> r = f.rx.verify(); !r) {
        fail_mods(r.error());
        return;
    }
    const fs::path final_dir = sh::mods::multiplayer_dir() / net::mod_folder(o.mod);
    std::error_code ec;
    fs::remove_all(final_dir, ec);
    fs::rename(f.rx.dir(), final_dir, ec);
    if (ec) {
        fail_mods("cannot move " + o.mod.id + " into place: " + ec.message());
        return;
    }
    SH_LOG_INFO(NET, "[COOP] mod %s %s verified (%u files) in %s", o.mod.id.c_str(), o.mod.version.c_str(), o.files,
                final_dir.string().c_str());
    f.have[f.current] = true;
    f.done += o.bytes;
    request_next_mod();
}

void Session::finish_mods() {
    ModFetch& f = *fetch_;
    sh::mods::SessionMods next;
    // The way back to this host: its address with the code, or the code alone through the master server.
    next.rejoin = address_.empty() ? code_ : address_ + " " + code_;
    if (address_.empty() && code_.empty()) {
        // A public room has neither: its lobby and what opens it, as the seat file keeps them.
        if (const std::optional<Seat> seat = current_seat()) next.rejoin = seat_text(*seat);
    }
    next.character = character_;
    next.ready = ready_;
    for (const net::ModOffer& o : f.offers) next.mods.push_back({o.mod.id, net::mod_folder(o.mod)});
    if (mods_apply_live(next)) {
        SH_LOG_INFO(NET, "[COOP] the host's %zu mod(s) are in place; switching to them without a restart",
                    f.offers.size());
        f.next = std::move(next);
        f.stage = "apply";
        return;
    }
    const Result<void> written = sh::mods::write_next_session(next);
    if (!written) {
        fail_mods(written.error());
        return;
    }
    SH_LOG_INFO(NET, "[COOP] the host's %zu mod(s) are in place; restarting with them", f.offers.size());
    f.stage = "restart";
    f.restart_at_ms = clock_ms() + kRestartDelayMs;
    notice("ui.coop.mods.restart");
}

// Whether the switch to the host's set needs no restart: every mod running now and every mod of the host has
// "requires_restart": false, said or inferred (data, text and models only; scripts and gameplay rules load only at
// start).
bool Session::mods_apply_live(const sh::mods::SessionMods& next) const {
    for (const sh::mods::ResolvedMod* m : sh::mods::registry().active()) {
        if (m->candidate.manifest.requires_restart) return false;
    }
    for (const sh::mods::SessionMod& m : next.mods) {
        std::ifstream in(sh::mods::multiplayer_dir() / utf8_path(m.folder) / utf8_path(m.id) / "mod.json",
                         std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        sh::mods::ManifestResult parsed = sh::mods::parse_manifest_json(text, m.id);
        if (!in || !parsed.manifest) return false;
        sh::mods::infer_requires_restart(*parsed.manifest,
                                         sh::mods::multiplayer_dir() / utf8_path(m.folder) / utf8_path(m.id));
        if (parsed.manifest->requires_restart) return false;
    }
    return true;
}

// Outside the network's messages (the link closes here): the registry takes the host's set, what changed is read
// again, and the game joins the host again as one of his players (rejoin_frame), with his character and ready.
void Session::apply_mods_live() {
    const sh::mods::SessionMods next = std::move(fetch_->next);
    sh::mods::Registry& reg = sh::mods::registry();
    if (!own_mods_config_) own_mods_config_ = reg.config();
    sh::mods::RegistryConfig config = sh::mods::session_registry_config(next, own_mods_config_->base_dir);
    config.stands_for = own_mods_config_->dirs;
    config.stands_for.insert(config.stands_for.end(), own_mods_config_->stands_for.begin(),
                             own_mods_config_->stands_for.end());
    std::vector<std::string> lines;
    sh::mods::reconfigure_live(reg, std::move(config), &lines);
    for (const std::string& line : lines) SH_LOG_INFO(NET, "[COOP] mods: %s", line.c_str());
    sh::mods::mark_session_used(next);
    sh::mods::set_running_session(next);
    close_all({}, {});
    phase_ = Phase::Off;
    rejoin_checked_ = false;
    SH_LOG_INFO(NET, "[COOP] the host's mods apply now; joining again");
}

// The session that switched to the host's mods without a restart is over (left, refused, failed): the player's own
// mods come back the same way.
void Session::own_mods_frame() {
    if (active() || !rejoin_checked_ || rejoin_) return;
    if (pace_.active()) {
        for (const sh::coop::PaceChange& c : pace_.restore(config_pace())) {
            SH_LOG_INFO(NET, "[COOP] the player's own pace again: %s %s", c.key.c_str(), c.after.c_str());
        }
    }
    if (!own_mods_config_) return;
    std::vector<std::string> lines;
    sh::mods::reconfigure_live(sh::mods::registry(), std::move(*own_mods_config_), &lines);
    own_mods_config_.reset();
    sh::mods::set_running_session(std::nullopt);
    for (const std::string& line : lines) SH_LOG_INFO(NET, "[COOP] mods: %s", line.c_str());
    SH_LOG_INFO(NET, "[COOP] the session is over: the player's own mods again");
}

void Session::fail_mods(const std::string& detail) {
    if (fetch_) fetch_->rx.abort();
    SH_LOG_WARN(NET, "[COOP] the host's mods: %s", detail.c_str());
    fail("ui.coop.error.mod_download", detail);
}

void Session::reset_mods() {
    mod_serves_.clear();
    if (fetch_ && fetch_->stage == "download") fetch_->rx.abort();
    fetch_.reset();
    own_mods_.clear();
}

void Session::mods_status(sh::coop::Status& s) const {
    s.session_mods = sh::mods::running_session().has_value();
    if (!fetch_) return;
    s.mods_stage = fetch_->stage;
    s.mods_bytes = fetch_->total;
    s.mods_received = fetch_->stage == "download" ? fetch_->done + fetch_->rx.received() : fetch_->done;
    // The mods are fetched one after another in the list's order: those before the current one are whole.
    const bool done = fetch_->stage == "apply" || fetch_->stage == "restart" || fetch_->stage == "manual";
    for (std::size_t i = 0; i < fetch_->offers.size(); ++i) {
        const net::ModOffer& o = fetch_->offers[i];
        const bool have = fetch_->have[i];
        std::uint64_t received = 0;
        if (have || done || (fetch_->stage == "download" && i < fetch_->current)) {
            received = o.bytes;
        } else if (fetch_->stage == "download" && i == fetch_->current && fetch_->fetching) {
            received = std::min<std::uint64_t>(fetch_->rx.received(), o.bytes);
        }
        s.host_mods.push_back({o.mod.id, o.mod.version, o.bytes, have, received});
    }
}

void Session::rejoin_frame() {
    if (gs::game_state() != gs::GameState::MainMenu) return;
    if (!rejoin_checked_) {
        rejoin_checked_ = true;
        const std::optional<sh::mods::SessionMods>& running = sh::mods::running_session();
        if (!running || running->rejoin.empty()) return;
        SH_LOG_INFO(NET, "[COOP] joining the host again with its mods (%s, %s)",
                    running->character.empty() ? "any character" : running->character.c_str(),
                    running->ready ? "ready" : "not ready");
        const std::optional<Seat> seat =
            running->rejoin.front() == '{' ? parse_seat(running->rejoin) : std::optional<Seat>();
        const Result<void> r = seat ? join_seat(*seat) : join(running->rejoin);
        if (!r) notice("ui.coop.error.connect", r.error());
        rejoin_ = Rejoin{running->character, running->ready, clock_ms(), false};
        return;
    }
    if (!rejoin_) return;
    // The Multiplayer screen opens by itself, so the player sees the lobby (or why the join failed) at once. The
    // title may take a few frames before it lets a menu open over it.
    if (!rejoin_->menu_open) {
        if (Pc_DebugMenu_OpenById("multiplayer") != 0) {
            rejoin_->menu_open = true;
            SH_LOG_INFO(NET, "[COOP] the Multiplayer screen opened for the re-join");
        } else if (clock_ms() - rejoin_->since_ms > kRejoinMenuMs) {
            rejoin_->menu_open = true;
        }
    }
    if (phase_ == Phase::Lobby) {
        if (!rejoin_->character.empty() && rejoin_->character != character_) {
            if (const Result<void> r = pick_character(rejoin_->character); !r) {
                SH_LOG_INFO(NET, "[COOP] re-join: %s", r.error().c_str());
            }
        }
        if (rejoin_->ready) (void)set_ready(true);
        SH_LOG_INFO(NET, "[COOP] re-joined the lobby%s", rejoin_->ready ? ", ready" : "");
        rejoin_.reset();
    } else if (phase_ != Phase::Connecting) {
        rejoin_.reset();
    }
}

}  // namespace sh::features::coop
