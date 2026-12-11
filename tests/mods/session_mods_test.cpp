// The clean-up of multiplayer/ (engine/mods/session_mods.h): which old session folders go, and that only they go.

#include "engine/mods/mods.h"
#include "engine/mods/registry.h"
#include "engine/mods/session_mods.h"
#include "framework/sh_test.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace sh::mods;

namespace {

bool has(const std::vector<std::string>& list, const std::string& name) {
    return std::find(list.begin(), list.end(), name) != list.end();
}

void write_file(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << std::string(bytes, 'x');
}

}  // namespace

SH_TEST(session_folders_in_use_stay_whatever_their_size) {
    const std::vector<StoredFolder> stored = {{"a-1", 900, 10}, {"b-2", 900, 20}, {"c-3", 10, 30}};
    const std::vector<std::string> out = folders_to_remove(stored, {"a-1", "b-2"}, {}, 1000);
    SH_CHECK(out.size() == 1 && out[0] == "c-3");
}

SH_TEST(session_folders_of_the_last_session_stay_within_the_limit) {
    const std::vector<StoredFolder> stored = {
        {"old-1", 400, 10}, {"new-2", 400, 30}, {"mid-3", 400, 20}, {"other-4", 1, 40}};
    // The last session used three; only the two newest fit in 1000 bytes. A folder no session names goes at once.
    const std::vector<std::string> out = folders_to_remove(stored, {}, {"old-1", "new-2", "mid-3"}, 1000);
    SH_CHECK(out.size() == 2);
    SH_CHECK(has(out, "old-1") && has(out, "other-4"));
    SH_CHECK(!has(out, "new-2") && !has(out, "mid-3"));
}

SH_TEST(session_folders_in_use_count_against_the_limit) {
    const std::vector<StoredFolder> stored = {{"run-1", 800, 5}, {"last-2", 300, 50}};
    const std::vector<std::string> out = folders_to_remove(stored, {"run-1"}, {"last-2"}, 1000);
    SH_CHECK(out.size() == 1 && out[0] == "last-2");
}

SH_TEST(session_folders_none_named_all_go) {
    const std::vector<StoredFolder> stored = {{"x-1", 1, 1}, {"y-2", 1, 2}};
    SH_CHECK(folders_to_remove(stored, {}, {}, kMultiplayerKeepBytes).size() == 2);
    SH_CHECK(folders_to_remove({}, {"x-1"}, {"y-2"}, 0).empty());
}

SH_TEST(session_tidy_removes_old_folders_and_nothing_else) {
    const fs::path game = fs::path(SH_PROJECT_ROOT) / ".tmp" / "session_mods_test";
    std::error_code ec;
    fs::remove_all(game, ec);
    const fs::path mp = game / kSessionDirName;
    write_file(game / "mods" / "mine" / "mod.json", 10);
    write_file(mp / "keep-aaaa" / "keep" / "mod.json", 10);
    write_file(mp / "old-bbbb" / "old" / "mod.json", 10);
    write_file(mp / ".partial" / "half-cccc" / "half" / "a.bin", 10);
    write_file(mp / "load_order.json", 2);
    set_game_dir(game);

    // A start that runs a session keeps its folders and remembers them as the last session's.
    SessionMods run;
    run.mods.push_back({"keep", "keep-aaaa"});
    std::vector<std::string> log;
    tidy_multiplayer_dir(run, log);
    SH_CHECK(fs::is_directory(mp / "keep-aaaa" / "keep"));
    SH_CHECK(!fs::exists(mp / "old-bbbb"));
    SH_CHECK(!fs::exists(mp / ".partial"));
    SH_CHECK(fs::is_regular_file(mp / "load_order.json"));
    SH_CHECK(fs::is_regular_file(mp / "last_session.json"));
    SH_CHECK(fs::is_regular_file(game / "mods" / "mine" / "mod.json"));
    SH_CHECK(log.size() == 2);

    // The next start alone keeps the last session's folder and removes one fetched since but never run.
    write_file(mp / "never-dddd" / "never" / "mod.json", 10);
    log.clear();
    tidy_multiplayer_dir(std::nullopt, log);
    SH_CHECK(fs::is_directory(mp / "keep-aaaa"));
    SH_CHECK(!fs::exists(mp / "never-dddd"));
    SH_CHECK(fs::is_regular_file(game / "mods" / "mine" / "mod.json"));

    set_game_dir({});
    fs::remove_all(game, ec);
}

// A player without a mods/ folder who joins a host with mods runs them from multiplayer/: every loader that asks
// whether mods/ has mods must hear yes, else it reads none of the session's flags, items, scripts and texts.
SH_TEST(session_mods_stand_for_a_missing_mods_folder) {
    const fs::path game = fs::path(SH_PROJECT_ROOT) / ".tmp" / "session_mods_stand_for";
    std::error_code ec;
    fs::remove_all(game, ec);
    const fs::path mod = game / kSessionDirName / "story-0123456789ab" / "story";
    fs::create_directories(mod);
    std::ofstream(mod / "mod.json") << R"({"id": "story", "version": "1.0.0"})";
    registry().configure(RegistryConfig{});
    SH_CHECK(!folder_in_use(game / "mods"));
    SH_CHECK(!folder_in_use(fs::path()));
    RegistryConfig config;
    config.dirs = {mod.parent_path()};
    config.state_file = game / kSessionDirName / "load_order.json";
    config.stands_for = {game / "mods"};
    registry().configure(config);
    SH_CHECK(folder_in_use(game / "mods"));
    std::vector<std::string> warnings;
    SH_CHECK(discover(game / "mods", warnings).size() == registry().active().size());
    registry().configure(RegistryConfig{});
    fs::create_directories(game / "own");
    SH_CHECK(folder_in_use(game / "own"));
    fs::remove_all(game, ec);
}
