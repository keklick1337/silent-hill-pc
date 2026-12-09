// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a joiner accepts of the host's mods (docs/coop/security.md): the names a host may give a mod and its files,
// and the limits of one download. Everything a host sends is checked here before a single byte reaches the disk;
// a path that passes is relative, made of plain names and the same on every platform's file system.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "net/protocol/messages.h"

namespace sh::net {

inline constexpr std::uint32_t kMaxModFiles = 4096;                            // files of one mod
inline constexpr std::uint64_t kMaxModFileBytes = kMaxBlob;                    // one file
inline constexpr std::uint64_t kMaxModDownload = 1024ull * 1024ull * 1024ull;  // everything one join fetches
inline constexpr std::size_t kMaxModPath = 200;                                // bytes of a path inside a mod
inline constexpr std::size_t kMaxModId = 64;

// A mod id that can name a folder: letters, digits, '_', '-', '.', not starting with '.'.
bool valid_mod_id(std::string_view id);

// A file's path inside a mod as the host sends it: '/' between plain names; no absolute path, drive, backslash,
// "." or "..", empty part, control character, ':' (a Windows stream or drive) or a name Windows keeps for a device
// (con, nul, com1...) or ends with a dot or a space; at most kMaxModPath bytes.
bool valid_mod_path(std::string_view path);

// The folder of a downloaded mod in multiplayer/: "<id>-<first 12 hex digits of its hash>".
std::string mod_folder(const ModInfo& mod);

}  // namespace sh::net
