// SPDX-License-Identifier: GPL-3.0-or-later
//
// A multiplayer session with the host's mods (docs/coop/architecture.md, section 5.1): the joiner fetched them into
// multiplayer/<id>-<hash>/<id>/ beside the game and restarts; that one start reads only those mods, in the host's
// order, and joins the host again. The player's own mods/ and its load_order.json are never read or written for it:
// the next start after that one is the player's own again.
//
// The hand-over is multiplayer/next_session.json, written just before the restart and deleted by the start that
// reads it (an old one is ignored), so a crash or a later start never runs the host's set by accident.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "engine/mods/registry.h"
#include "formats/common/status.h"

namespace sh::mods {

inline constexpr const char* kSessionDirName = "multiplayer";

struct SessionMod {
    std::string id;
    std::string folder;  // a folder of multiplayer/ holding <id>/ with the mod's files
};

struct SessionMods {
    std::string rejoin;            // what the session joins again (sh.coop.join's target)
    std::vector<SessionMod> mods;  // the host's load order
    // The lobby as the player left it for the restart: he comes back with the same character and ready state.
    std::string character;
    bool ready = false;
};

// The game's folder (where mods/ is); multiplayer/ is beside it.
void set_game_dir(const std::filesystem::path& dir);
std::filesystem::path multiplayer_dir();

Result<void> write_next_session(const SessionMods& session);
// Reads multiplayer/next_session.json and deletes it. Nothing when there is none, it is older than a few minutes,
// or a folder it names is not a plain folder of multiplayer/ (each problem in `warnings`).
std::optional<SessionMods> take_next_session(std::vector<std::string>& warnings);

// The registry of a start that runs `session`: one folder per mod, switched on in the host's order through a state
// file of multiplayer/ (written here), nothing of mods/.
RegistryConfig session_registry_config(const SessionMods& session, const std::filesystem::path& base_dir);

// The session this start runs with, if any.
void set_running_session(std::optional<SessionMods> session);
const std::optional<SessionMods>& running_session();

// ---- Old folders of multiplayer/ ----

// What multiplayer/ may hold at most in mod folders kept for a later session (the folders this start runs are kept
// whatever their size).
inline constexpr std::uint64_t kMultiplayerKeepBytes = 1024ull * 1024ull * 1024ull;

// A mod folder of multiplayer/ (<id>-<hash>), its size and when a session last used it (seconds; larger is newer).
struct StoredFolder {
    std::string name;
    std::uint64_t bytes = 0;
    std::int64_t used = 0;
};

// The folders to delete: every one but those `in_use` (the session this start runs) and those the last session
// used (`last`); of the last session's, only the newest that fit beside the ones in use within `keep_bytes`.
std::vector<std::string> folders_to_remove(const std::vector<StoredFolder>& stored,
                                           const std::vector<std::string>& in_use, const std::vector<std::string>& last,
                                           std::uint64_t keep_bytes);

// Marks the folders of `session` as the last session's (a session switched to without a restart), so the next
// start keeps them for a later one.
void mark_session_used(const SessionMods& session);

// Deletes the old folders of multiplayer/ (and an unfinished download) at start, as folders_to_remove chooses: in
// use are the folders of `running` when this start runs a session, the last session's are those
// multiplayer/last_session.json names (written here when a start runs one). Only plain folders directly in
// multiplayer/ are removed; nothing outside it, the player's mods/ least of all. Says what it did in `log`.
void tidy_multiplayer_dir(const std::optional<SessionMods>& running, std::vector<std::string>& log);

}  // namespace sh::mods
