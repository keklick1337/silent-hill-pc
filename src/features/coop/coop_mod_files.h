// SPDX-License-Identifier: GPL-3.0-or-later
//
// The files of a mod on both sides of a download (coop_mods.cpp): what the host lists and hashes, and the joiner's
// receiver that writes one mod into a folder of its own and accepts nothing the host did not announce. Apart from
// the session so its rules are tested on their own (tests/coop/mod_transfer_test.cpp).
#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "formats/common/status.h"
#include "net/protocol/messages.h"

namespace sh::net::room {
class Sha256;
}

namespace sh::features::coop {

// A mod folder's files by path ('/' between names, sorted), with their size and, with `hash_each`, each one's SHA-256.
// `tree`: the hash of the whole folder (every path, a zero byte, its bytes, a zero byte, in that order), the hash the
// handshake compares (active_mods()).
struct TreeFile {
    std::string path;
    std::filesystem::path file;
    std::uint64_t size = 0;
    sh::net::Digest hash{};
};
std::vector<TreeFile> tree_files(const std::filesystem::path& root, sh::net::Digest* tree, bool hash_each);
sh::net::Digest tree_hash(const std::filesystem::path& root);

// A path of the wire (UTF-8) as a path of this system.
std::filesystem::path utf8_path(std::string_view text);

// Receives one mod announced by a ModOffer into `dir`/<id>/: files one after the other, each no larger than
// announced in all, at a checked path, its bytes in order and matching the SHA-256 of its BlobBegin; then the whole
// folder against the offer's hash. Any failure leaves the folder to abort(), which removes it.
class ModReceiver {
public:
    ModReceiver();
    ~ModReceiver();
    ModReceiver(const ModReceiver&) = delete;
    ModReceiver& operator=(const ModReceiver&) = delete;

    // Empties `dir` and starts. `dir` is a folder the caller owns (multiplayer/.partial/<id>-<hash>).
    Result<void> start(const std::filesystem::path& dir, const sh::net::ModOffer& offer);
    Result<void> begin(const sh::net::BlobBegin& b);
    // Bytes of the open file; the file is checked when its last byte came.
    Result<void> chunk(const sh::net::BlobChunk& c);
    // Every announced file came and passed.
    bool complete() const { return files_done_ == offer_.files && !open_; }
    // The folder's hash and number of files against the offer.
    Result<void> verify() const;
    void abort();
    std::uint64_t received() const { return received_; }
    const std::filesystem::path& dir() const { return dir_; }

private:
    Result<void> finish_file();

    std::filesystem::path dir_;
    sh::net::ModOffer offer_;
    std::uint32_t files_done_ = 0;
    std::uint64_t bytes_ = 0;
    std::uint64_t received_ = 0;
    std::set<std::string> names_;  // lower-cased: one name, one file on every system
    bool open_ = false;
    std::uint32_t blob_ = 0, size_ = 0, written_ = 0;
    sh::net::Digest expect_{};
    std::unique_ptr<sh::net::room::Sha256> sha_;
    std::ofstream out_;
};

}  // namespace sh::features::coop
