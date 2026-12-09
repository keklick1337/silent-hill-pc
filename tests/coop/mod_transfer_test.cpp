// SPDX-License-Identifier: GPL-3.0-or-later
//
// The joiner's receiver of the host's mods (src/features/coop/coop_mod_files.h): a mod sent file by file arrives
// whole and hashes as the host's; a file out of turn, out of order, larger than announced, with a wrong hash, at a
// path outside the mod or twice under one name is refused and nothing of it stays.
#if SH_HAVE_DATACHANNEL

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "features/coop/coop_mod_files.h"
#include "net/crypto/room_key.h"
#include "net/protocol/mod_files.h"

#include "framework/sh_test.h"

namespace coop = sh::features::coop;
namespace fs = std::filesystem;
namespace net = sh::net;

namespace {

struct Dir {
    fs::path path;
    explicit Dir(const char* name) : path(fs::path(SH_PROJECT_ROOT) / ".tmp" / "mod_transfer" / name) {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }
    ~Dir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

// A mod as the host has it, and how the host sends it: the offer, then per file a BlobBegin and chunks.
struct Sent {
    net::ModOffer offer;
    std::vector<net::BlobBegin> begins;
    std::vector<std::vector<net::BlobChunk>> chunks;
};

Sent send(const fs::path& root, const std::string& id) {
    Sent s;
    s.offer.mod.id = id;
    s.offer.mod.version = "1.0.0";
    const std::vector<coop::TreeFile> files = coop::tree_files(root, &s.offer.mod.hash, true);
    std::uint32_t blob = 0;
    for (const coop::TreeFile& f : files) {
        ++s.offer.files;
        s.offer.bytes += f.size;
        net::BlobBegin b;
        b.id = ++blob;
        b.kind = net::BlobKind::ModFile;
        b.name = f.path;
        b.size = static_cast<std::uint32_t>(f.size);
        b.hash = f.hash;
        s.begins.push_back(b);
        std::ifstream in(f.file, std::ios::binary);
        std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<net::BlobChunk> chunks;
        for (std::size_t at = 0; at < bytes.size(); at += net::kBlobChunk) {
            net::BlobChunk c;
            c.id = b.id;
            c.offset = static_cast<std::uint32_t>(at);
            c.bytes.assign(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                           bytes.begin() + static_cast<std::ptrdiff_t>(std::min(bytes.size(), at + net::kBlobChunk)));
            chunks.push_back(std::move(c));
        }
        s.chunks.push_back(std::move(chunks));
    }
    return s;
}

void host_mod(const fs::path& root) {
    write(root / "mod.json", R"({"format": 1, "id": "m", "name": "M", "version": "1.0.0"})");
    write(root / "text" / "notes" / "readme.txt", "hello");
    write(root / "empty.txt", "");
    std::string big(40000, '\0');
    for (std::size_t i = 0; i < big.size(); ++i) big[i] = static_cast<char>(i * 7);
    write(root / "data" / "big.bin", big);
}

bool all_ok(coop::ModReceiver& rx, const Sent& s) {
    for (std::size_t i = 0; i < s.begins.size(); ++i) {
        if (!rx.begin(s.begins[i])) return false;
        for (const net::BlobChunk& c : s.chunks[i]) {
            if (!rx.chunk(c)) return false;
        }
    }
    return true;
}

}  // namespace

SH_TEST(coop_mod_receiver_takes_a_whole_mod) {
    Dir host("host"), joiner("joiner");
    host_mod(host.path / "m");
    const Sent s = send(host.path / "m", "m");
    SH_CHECK(s.offer.files == 4);
    coop::ModReceiver rx;
    SH_CHECK(rx.start(joiner.path / "partial", s.offer));
    SH_CHECK(!rx.complete());
    SH_CHECK(all_ok(rx, s));
    SH_CHECK(rx.complete());
    SH_CHECK(rx.verify());
    SH_CHECK(rx.received() == s.offer.bytes);
    SH_CHECK(coop::tree_hash(joiner.path / "partial" / "m") == s.offer.mod.hash);
}

SH_TEST(coop_mod_receiver_refuses_a_wrong_hash) {
    Dir host("host2"), joiner("joiner2");
    host_mod(host.path / "m");
    Sent s = send(host.path / "m", "m");
    s.chunks[0][0].bytes[0] ^= 1;  // a changed byte of the first file with bytes
    coop::ModReceiver rx;
    SH_CHECK(rx.start(joiner.path / "partial", s.offer));
    SH_CHECK(!all_ok(rx, s));
    rx.abort();
    SH_CHECK(!fs::exists(joiner.path / "partial"));

    // Every file right, but the whole mod is another than the host announced.
    Sent t = send(host.path / "m", "m");
    t.offer.mod.hash[0] ^= 1;
    SH_CHECK(rx.start(joiner.path / "partial", t.offer));
    SH_CHECK(all_ok(rx, t));
    SH_CHECK(!rx.verify());
}

SH_TEST(coop_mod_receiver_refuses_what_was_not_announced) {
    Dir host("host3"), joiner("joiner3");
    host_mod(host.path / "m");
    const Sent s = send(host.path / "m", "m");
    coop::ModReceiver rx;
    const fs::path dir = joiner.path / "partial";

    // Paths out of the mod.
    for (const char* bad : {"../escape.txt", "/tmp/escape.txt", "a/../../escape.txt", "C:/escape.txt", "a\\..\\b"}) {
        SH_CHECK(rx.start(dir, s.offer));
        net::BlobBegin b = s.begins[0];
        b.name = bad;
        SH_CHECK(!rx.begin(b));
    }
    SH_CHECK(!fs::exists(joiner.path / "escape.txt"));

    // One name twice, also in another case.
    SH_CHECK(rx.start(dir, s.offer));
    net::BlobBegin a = s.begins[1];  // empty.txt: done at once
    SH_CHECK(rx.begin(a));
    a.name = "EMPTY.TXT";
    SH_CHECK(!rx.begin(a));

    // More bytes than announced.
    SH_CHECK(rx.start(dir, s.offer));
    net::BlobBegin big = s.begins[0];
    big.size = static_cast<std::uint32_t>(s.offer.bytes + 1);
    SH_CHECK(!rx.begin(big));

    // More files than announced.
    net::ModOffer one = s.offer;
    one.files = 1;
    SH_CHECK(rx.start(dir, one));
    SH_CHECK(rx.begin(s.begins[1]));
    SH_CHECK(!rx.begin(s.begins[1]));

    // A chunk out of order, of another blob, or before any file.
    SH_CHECK(rx.start(dir, s.offer));
    net::BlobChunk loose = s.chunks[0][0];
    SH_CHECK(!rx.chunk(loose));
    SH_CHECK(rx.start(dir, s.offer));
    SH_CHECK(rx.begin(s.begins[0]));
    SH_CHECK(s.chunks[0].size() >= 2);
    SH_CHECK(!rx.chunk(s.chunks[0][1]));
    SH_CHECK(rx.start(dir, s.offer));
    SH_CHECK(rx.begin(s.begins[0]));
    net::BlobChunk other = s.chunks[0][0];
    other.id += 100;
    SH_CHECK(!rx.chunk(other));

    // A second file while one is open; a snapshot blob in a mod.
    SH_CHECK(rx.start(dir, s.offer));
    SH_CHECK(rx.begin(s.begins[0]));
    SH_CHECK(!rx.begin(s.begins[2]));
    SH_CHECK(rx.start(dir, s.offer));
    net::BlobBegin snap = s.begins[0];
    snap.kind = net::BlobKind::Snapshot;
    SH_CHECK(!rx.begin(snap));

    // A mod id that is no plain folder name.
    net::ModOffer evil = s.offer;
    evil.mod.id = "../m";
    SH_CHECK(!rx.start(dir, evil));
    rx.abort();
}

#endif
