// The relay ping's STUN messages (net/discovery/stun_ping.h): the binding request is RFC 5389's 20-byte header with
// the magic cookie and the transaction, and only a success response of that transaction counts as the answer.

#include <cstdint>
#include <vector>

#include "net/discovery/stun_ping.h"

#include "framework/sh_test.h"

namespace net = sh::net;

namespace {

const std::uint8_t kTransaction[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};

// A binding success response of `transaction` with one XOR-MAPPED-ADDRESS attribute (12 bytes), as coturn sends.
std::vector<std::uint8_t> success_reply(const std::uint8_t (&transaction)[12]) {
    std::vector<std::uint8_t> r = {0x01, 0x01, 0x00, 0x0C, 0x21, 0x12, 0xA4, 0x42};
    r.insert(r.end(), transaction, transaction + 12);
    const std::uint8_t attribute[12] = {0x00, 0x20, 0x00, 0x08, 0x00, 0x01, 0x12, 0x34, 0xE1, 0xBA, 0xA5, 0x43};
    r.insert(r.end(), attribute, attribute + 12);
    return r;
}

}  // namespace

SH_TEST(net_stun_binding_request_layout) {
    const std::vector<std::uint8_t> m = net::stun_binding_request(kTransaction);
    SH_CHECK(m.size() == 20);
    if (m.size() != 20) return;
    // Binding request, no attributes, the magic cookie, then the transaction as given.
    SH_CHECK(m[0] == 0x00 && m[1] == 0x01 && m[2] == 0x00 && m[3] == 0x00);
    SH_CHECK(m[4] == 0x21 && m[5] == 0x12 && m[6] == 0xA4 && m[7] == 0x42);
    bool same = true;
    for (int i = 0; i < 12; ++i) same = same && m[static_cast<std::size_t>(8 + i)] == kTransaction[i];
    SH_CHECK(same);
}

SH_TEST(net_stun_answers_only_its_own_success) {
    const std::vector<std::uint8_t> ok = success_reply(kTransaction);
    SH_CHECK(net::stun_answers(ok.data(), ok.size(), kTransaction));
    // Another transaction, an error response, a missing cookie and a short datagram are no answer.
    const std::uint8_t other[12] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};
    SH_CHECK(!net::stun_answers(ok.data(), ok.size(), other));
    std::vector<std::uint8_t> error = ok;
    error[0] = 0x01;
    error[1] = 0x11;
    SH_CHECK(!net::stun_answers(error.data(), error.size(), kTransaction));
    std::vector<std::uint8_t> no_cookie = ok;
    no_cookie[4] = 0;
    SH_CHECK(!net::stun_answers(no_cookie.data(), no_cookie.size(), kTransaction));
    SH_CHECK(!net::stun_answers(ok.data(), 19, kTransaction));
    // The request itself is not an answer to itself.
    const std::vector<std::uint8_t> request = net::stun_binding_request(kTransaction);
    SH_CHECK(!net::stun_answers(request.data(), request.size(), kTransaction));
}
