// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/mods/session_mods.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <sstream>

#include "formats/common/json.h"

namespace sh::mods {

namespace fs = std::filesystem;

namespace {

constexpr const char* kNextFile = "next_session.json";
constexpr const char* kOrderFile = "load_order.json";
constexpr const char* kLastFile = "last_session.json";
constexpr const char* kPartialDir = ".partial";
// A restart takes seconds; an older hand-over is from a start that never happened (a crash, a closed game).
constexpr std::int64_t kMaxAgeSeconds = 600;

fs::path& game_dir() {
    static fs::path dir;
    return dir;
}

std::optional<SessionMods>& running() {
    static std::optional<SessionMods> s;
    return s;
}

std::int64_t now_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool plain_name(const std::string& name) {
    if (name.empty() || name.size() > 96 || name.front() == '.') return false;
    for (char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) == 0 && c != '_' && c != '-' && c != '.') return false;
    }
    return true;
}

}  // namespace

void set_game_dir(const fs::path& dir) { game_dir() = dir; }

fs::path multiplayer_dir() { return game_dir() / kSessionDirName; }

Result<void> write_next_session(const SessionMods& session) {
    std::error_code ec;
    const fs::path dir = multiplayer_dir();
    fs::create_directories(dir, ec);
    json::Writer w(true);
    w.begin_object();
    w.member("format", 1);
    w.member("written", now_seconds());
    w.member("rejoin", session.rejoin);
    w.member("character", session.character);
    w.member("ready", session.ready);
    w.key("mods").begin_array();
    for (const SessionMod& m : session.mods) {
        w.inline_next().begin_object();
        w.member("id", m.id);
        w.member("folder", m.folder);
        w.end_object();
    }
    w.end_array();
    w.end_object();
    const fs::path tmp = dir / (std::string(kNextFile) + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << w.str() << "\n";
        if (!out) return Result<void>::fail("cannot write " + tmp.string());
    }
    fs::rename(tmp, dir / kNextFile, ec);
    if (ec) return Result<void>::fail("cannot write " + (dir / kNextFile).string() + ": " + ec.message());
    return Result<void>::ok();
}

std::optional<SessionMods> take_next_session(std::vector<std::string>& warnings) {
    const fs::path dir = multiplayer_dir();
    const fs::path file = dir / kNextFile;
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return std::nullopt;
    std::string text;
    {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        text = ss.str();
    }
    // One start only, whatever it holds.
    fs::remove(file, ec);
    const Result<json::Value> doc = json::parse(text);
    if (!doc || !doc.value().is_object()) {
        warnings.push_back(file.string() + ": not a session file; ignored");
        return std::nullopt;
    }
    const json::Value& root = doc.value();
    const json::Value* written = root.find("written");
    const std::int64_t age = written != nullptr && written->is_integer() ? now_seconds() - written->integer() : -1;
    if (age < -60 || age > kMaxAgeSeconds) {
        warnings.push_back(file.string() + ": an old session; the player's own mods load");
        return std::nullopt;
    }
    SessionMods out;
    if (const json::Value* r = root.find("rejoin"); r != nullptr && r->is_string()) out.rejoin = r->string();
    if (const json::Value* c = root.find("character"); c != nullptr && c->is_string()) out.character = c->string();
    if (const json::Value* r = root.find("ready"); r != nullptr && r->is_bool()) out.ready = r->boolean();
    const json::Value* list = root.find("mods");
    if (list == nullptr || !list->is_array()) {
        warnings.push_back(file.string() + ": no mod list; ignored");
        return std::nullopt;
    }
    for (const json::Value& item : list->array()) {
        const json::Value* id = item.find("id");
        const json::Value* folder = item.find("folder");
        if (id == nullptr || folder == nullptr || !id->is_string() || !folder->is_string() ||
            !plain_name(id->string()) || !plain_name(folder->string())) {
            warnings.push_back(file.string() + ": a mod entry is not valid; ignored");
            return std::nullopt;
        }
        const fs::path root_dir = dir / folder->string();
        if (fs::is_symlink(root_dir, ec) || !fs::is_directory(root_dir / id->string(), ec) ||
            fs::is_symlink(root_dir / id->string(), ec)) {
            warnings.push_back(file.string() + ": " + folder->string() + " is missing; ignored");
            return std::nullopt;
        }
        out.mods.push_back({id->string(), folder->string()});
    }
    return out;
}

RegistryConfig session_registry_config(const SessionMods& session, const fs::path& base_dir) {
    RegistryConfig config;
    UserState state;
    for (const SessionMod& m : session.mods) {
        config.dirs.push_back(multiplayer_dir() / m.folder);
        state.mods.push_back({m.id, true});
    }
    config.state_file = multiplayer_dir() / kOrderFile;
    config.base_dir = base_dir;
    std::ofstream out(config.state_file, std::ios::binary | std::ios::trunc);
    out << write_user_state(state);
    return config;
}

void set_running_session(std::optional<SessionMods> session) { running() = std::move(session); }

const std::optional<SessionMods>& running_session() { return running(); }

std::vector<std::string> folders_to_remove(const std::vector<StoredFolder>& stored,
                                           const std::vector<std::string>& in_use, const std::vector<std::string>& last,
                                           std::uint64_t keep_bytes) {
    const auto named = [](const std::vector<std::string>& list, const std::string& name) {
        return std::find(list.begin(), list.end(), name) != list.end();
    };
    std::uint64_t total = 0;
    std::vector<const StoredFolder*> candidates;
    for (const StoredFolder& f : stored) {
        if (named(in_use, f.name)) {
            total += f.bytes;
        } else if (named(last, f.name)) {
            candidates.push_back(&f);
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const StoredFolder* a, const StoredFolder* b) { return a->used > b->used; });
    std::vector<std::string> kept;
    for (const StoredFolder* f : candidates) {
        if (total + f->bytes > keep_bytes) continue;
        total += f->bytes;
        kept.push_back(f->name);
    }
    std::vector<std::string> out;
    for (const StoredFolder& f : stored) {
        if (!named(in_use, f.name) && !named(kept, f.name)) out.push_back(f.name);
    }
    return out;
}

namespace {

std::uint64_t tree_bytes(const fs::path& dir) {
    std::uint64_t bytes = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec) && !it->is_symlink(ec)) bytes += it->file_size(ec);
    }
    return bytes;
}

std::int64_t used_seconds(const fs::path& dir) {
    std::error_code ec;
    const fs::file_time_type t = fs::last_write_time(dir, ec);
    if (ec) return 0;
    return std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch()).count();
}

std::vector<std::string> read_last_folders(const fs::path& file) {
    std::vector<std::string> out;
    std::ifstream in(file, std::ios::binary);
    if (!in) return out;
    std::ostringstream ss;
    ss << in.rdbuf();
    const Result<json::Value> doc = json::parse(ss.str());
    if (!doc || !doc.value().is_object()) return out;
    const json::Value* list = doc.value().find("folders");
    if (list == nullptr || !list->is_array()) return out;
    for (const json::Value& v : list->array()) {
        if (v.is_string() && plain_name(v.string())) out.push_back(v.string());
    }
    return out;
}

void write_last_folders(const fs::path& file, const std::vector<std::string>& folders) {
    json::Writer w(true);
    w.begin_object();
    w.member("format", 1);
    w.key("folders").begin_array();
    for (const std::string& f : folders) w.value(f);
    w.end_array();
    w.end_object();
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << w.str() << "\n";
}

}  // namespace

void mark_session_used(const SessionMods& session) {
    if (game_dir().empty()) return;
    const fs::path dir = multiplayer_dir();
    std::vector<std::string> in_use;
    std::error_code ec;
    for (const SessionMod& m : session.mods) {
        in_use.push_back(m.folder);
        fs::last_write_time(dir / m.folder, fs::file_time_type::clock::now(), ec);
    }
    write_last_folders(dir / kLastFile, in_use);
}

void tidy_multiplayer_dir(const std::optional<SessionMods>& running, std::vector<std::string>& log) {
    // Without the game's folder multiplayer/ would be taken relative to wherever the process runs.
    if (game_dir().empty()) return;
    const fs::path dir = multiplayer_dir();
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || fs::is_symlink(dir, ec)) return;

    std::vector<std::string> in_use;
    std::vector<std::string> last;
    if (running) {
        for (const SessionMod& m : running->mods) in_use.push_back(m.folder);
        write_last_folders(dir / kLastFile, in_use);
        // The folders' time is when a session last ran them: the newest win when the kept ones exceed the limit.
        for (const std::string& f : in_use) fs::last_write_time(dir / f, fs::file_time_type::clock::now(), ec);
    } else {
        last = read_last_folders(dir / kLastFile);
    }

    // A download that did not finish is never used again (a new one starts from nothing).
    if (fs::exists(fs::symlink_status(dir / kPartialDir, ec))) {
        const std::uintmax_t n = fs::remove_all(dir / kPartialDir, ec);
        if (!ec && n > 0) log.push_back("removed an unfinished download (" + (dir / kPartialDir).string() + ")");
    }

    std::vector<StoredFolder> stored;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        std::error_code e2;
        if (!plain_name(name)) continue;
        if (it->is_symlink(e2)) {
            stored.push_back({name, 0, 0});
            continue;
        }
        if (!it->is_directory(e2)) continue;
        stored.push_back({name, tree_bytes(it->path()), used_seconds(it->path())});
    }
    for (const std::string& name : folders_to_remove(stored, in_use, last, kMultiplayerKeepBytes)) {
        // A link is removed itself, never what it points at.
        std::error_code e2;
        fs::remove_all(dir / name, e2);
        log.push_back(e2 ? "could not remove " + (dir / name).string() + ": " + e2.message()
                         : "removed the old session folder " + (dir / name).string());
    }
}

}  // namespace sh::mods
