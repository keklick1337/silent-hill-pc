// SPDX-License-Identifier: GPL-3.0-or-later
//
// The voice and chat messages of a session (src/net/protocol/messages.h): they read back, and what a peer must not
// send is refused at decode.
#include <cstdint>
#include <string>
#include <vector>

#include "framework/sh_test.h"
#include "net/protocol/messages.h"

namespace net = sh::net;

namespace {

sh::Result<net::Message> again(const net::Body& body) {
    net::Message m;
    m.sequence = 3;
    m.tick = 0;
    m.body = body;
    return net::decode(net::encode(m));
}

}  // namespace

SH_TEST(net_voice_and_chat_read_back) {
    net::Voice v;
    v.player = 2;
    v.voice_sequence = 65535;
    v.opus = std::vector<std::uint8_t>(60, 0xA5);
    const sh::Result<net::Message> back = again(v);
    SH_CHECK(back && std::get<net::Voice>(back.value().body) == v);
    // The end of a run may come without a packet.
    net::Voice end;
    end.player = 1;
    end.last = true;
    const sh::Result<net::Message> end_back = again(end);
    SH_CHECK(end_back && std::get<net::Voice>(end_back.value().body) == end);
    SH_CHECK(net::unreliable(net::MessageType::Voice));
    SH_CHECK(!net::unreliable(net::MessageType::Chat));

    net::Chat c{1, "Cheryl? \xD0\x93\xD0\xB4\xD0\xB5 \xE3\x81\x82 \xF0\x9F\x94\xA6"};
    const sh::Result<net::Message> chat_back = again(c);
    SH_CHECK(chat_back && std::get<net::Chat>(chat_back.value().body) == c);
    SH_CHECK(std::string(net::type_name(net::MessageType::Chat)) == "chat");
}

SH_TEST(net_voice_and_chat_refuse_bad_fields) {
    net::Voice v;
    v.player = net::kMaxPlayers;
    v.opus = {1};
    SH_CHECK(!again(v));
    v.player = 1;
    v.opus.clear();  // empty and not the last
    SH_CHECK(!again(v));
    v.opus = std::vector<std::uint8_t>(net::kVoiceMax + 1, 1);
    SH_CHECK(!again(v));
    v.opus = std::vector<std::uint8_t>(net::kVoiceMax, 1);
    SH_CHECK(again(v));

    SH_CHECK(!again(net::Chat{net::kMaxPlayers, "hi"}));
    SH_CHECK(!again(net::Chat{1, ""}));
    SH_CHECK(!again(net::Chat{1, std::string(net::kChatMax + 1, 'a')}));
    SH_CHECK(again(net::Chat{1, std::string(net::kChatMax, 'a')}));
    SH_CHECK(!again(net::Chat{1, "line\nbreak"}));
    SH_CHECK(!again(net::Chat{1, "esc\x1B[31m"}));
    SH_CHECK(!again(net::Chat{1, "bad \xC3"}));  // cut UTF-8

    // A refusal of a closed lobby reads back; one past the last reason does not.
    SH_CHECK(again(net::Refuse{net::RefuseReason::Closed, "closed"}));
}

// A late joiner's Start and the inventories the host's save keeps read back; a late Start without a map does not.
SH_TEST(net_late_start_and_inventory_read_back) {
    net::Start s;
    s.difficulty = 1;
    s.map = "map1_s00";
    s.late = true;
    s.x = -4096 * 12;
    s.z = 4096 * 3;
    s.yaw = -1024;
    s.kit = {{"silenthill:Handgun", 15}, {"silenthill:Flashlight", 1}};
    const sh::Result<net::Message> back = again(s);
    SH_CHECK(back && std::get<net::Start>(back.value().body) == s);
    s.map.clear();
    SH_CHECK(!again(s));

    net::Inventory inv;
    inv.restore = true;
    inv.health = 4096 * 80;
    inv.items = {{"silenthill:HealthDrink", 3}, {"silenthill:Shotgun", 6}};
    const sh::Result<net::Message> inv_back = again(inv);
    SH_CHECK(inv_back && std::get<net::Inventory>(inv_back.value().body) == inv);
    SH_CHECK(!net::unreliable(net::MessageType::Inventory));
    inv.items.assign(net::kMaxKit + 1, {"silenthill:HealthDrink", 1});
    SH_CHECK(!again(inv));
}
