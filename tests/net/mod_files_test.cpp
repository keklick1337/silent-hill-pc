// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a joiner accepts of the host's mods (net/protocol/mod_files.h): mod ids and file paths that cannot leave the
// mod's folder on any system, and the messages of the download read back as written.
#include <string>

#include "net/protocol/messages.h"
#include "net/protocol/mod_files.h"

#include "framework/sh_test.h"

namespace net = sh::net;

SH_TEST(net_mod_paths_stay_inside_the_mod) {
    SH_CHECK(net::valid_mod_path("mod.json"));
    SH_CHECK(net::valid_mod_path("convert/textures/CHARA/HERO.png"));
    SH_CHECK(net::valid_mod_path(".hidden/file.txt"));
    SH_CHECK(net::valid_mod_path("text/ru/\xd1\x82\xd0\xb5\xd0\xba\xd1\x81\xd1\x82.json"));  // UTF-8 names pass
    SH_CHECK(!net::valid_mod_path(""));
    SH_CHECK(!net::valid_mod_path("/etc/passwd"));
    SH_CHECK(!net::valid_mod_path("../outside.txt"));
    SH_CHECK(!net::valid_mod_path("a/../../outside.txt"));
    SH_CHECK(!net::valid_mod_path("a/./b.txt"));
    SH_CHECK(!net::valid_mod_path("a//b.txt"));
    SH_CHECK(!net::valid_mod_path("a/b/"));
    SH_CHECK(!net::valid_mod_path("..\\outside.txt"));
    SH_CHECK(!net::valid_mod_path("a\\b.txt"));
    SH_CHECK(!net::valid_mod_path("C:/Windows/win.ini"));
    SH_CHECK(!net::valid_mod_path("c:evil"));
    SH_CHECK(!net::valid_mod_path("file.txt:stream"));
    SH_CHECK(!net::valid_mod_path("nul"));
    SH_CHECK(!net::valid_mod_path("dir/CON.txt"));
    SH_CHECK(!net::valid_mod_path("com1.json"));
    SH_CHECK(!net::valid_mod_path("trailing."));
    SH_CHECK(!net::valid_mod_path("trailing "));
    SH_CHECK(!net::valid_mod_path(std::string("a\0b", 3)));
    SH_CHECK(!net::valid_mod_path("line\nbreak"));
    SH_CHECK(!net::valid_mod_path(std::string(net::kMaxModPath + 1, 'a')));
    SH_CHECK(net::valid_mod_path(std::string(net::kMaxModPath, 'a')));
    SH_CHECK(net::valid_mod_path("console.txt"));  // only the device names themselves are refused
}

SH_TEST(net_mod_ids_name_plain_folders) {
    SH_CHECK(net::valid_mod_id("cybil_story"));
    SH_CHECK(net::valid_mod_id("my-mod.v2"));
    SH_CHECK(!net::valid_mod_id(""));
    SH_CHECK(!net::valid_mod_id(".partial"));
    SH_CHECK(!net::valid_mod_id(".."));
    SH_CHECK(!net::valid_mod_id("a/b"));
    SH_CHECK(!net::valid_mod_id("a\\b"));
    SH_CHECK(!net::valid_mod_id("a:b"));
    SH_CHECK(!net::valid_mod_id(std::string(net::kMaxModId + 1, 'a')));
    net::ModInfo m;
    m.id = "cybil_story";
    m.hash[0] = 0xAB;
    m.hash[5] = 0x01;
    SH_CHECK(net::mod_folder(m) == "cybil_story-ab0000000001");
}

SH_TEST(net_mod_download_messages_read_back) {
    net::ModList list;
    net::ModOffer o;
    o.mod = {"coop_test_mod", "0.1.0", {}};
    o.mod.hash[31] = 7;
    o.files = 4;
    o.bytes = 5000000000ull;
    list.mods.push_back(o);
    list.mods.push_back({{"second", "2.0.0", {}}, 1, 10});
    net::Message m;
    m.body = list;
    const sh::Result<net::Message> back = net::decode(net::encode(m));
    SH_CHECK(back && back.value().body == net::Body(list));

    net::Welcome guest;
    guest.player_index = 0;
    guest.max_players = net::kMaxPlayers;
    guest.mods_only = true;
    m.body = guest;
    const sh::Result<net::Message> w = net::decode(net::encode(m));
    SH_CHECK(w && w.value().body == net::Body(guest));
    // A player's welcome needs a player's index, a guest's has none.
    guest.mods_only = false;
    m.body = guest;
    SH_CHECK(!net::decode(net::encode(m)));
    guest.mods_only = true;
    guest.player_index = 2;
    m.body = guest;
    SH_CHECK(!net::decode(net::encode(m)));

    m.body = net::ModRequest{"coop_test_mod"};
    const sh::Result<net::Message> r = net::decode(net::encode(m));
    SH_CHECK(r && r.value().body == m.body);
    // An unknown type past the last one is refused.
    std::vector<std::uint8_t> bytes = net::encode(m);
    bytes[0] = static_cast<std::uint8_t>(net::MessageType::ModList) + 1;
    SH_CHECK(!net::decode(bytes));
}
