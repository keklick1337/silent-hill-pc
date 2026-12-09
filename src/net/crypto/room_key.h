// SPDX-License-Identifier: GPL-3.0-or-later
//
// The room code and what is derived from it (docs/coop/protocol.md section 6, docs/coop/security.md). Every room's
// invitation code, public or private, is 8 symbols of an alphabet without look-alikes (about 39.6 random bits), written
// ABCD-EFGH. From it:
//
// - the room key, HKDF-SHA256 of the code with the lobby id as salt: the handshake's MACs are made with it, and they
//   cover both peers' DTLS certificate fingerprints, so a relay or whoever carried the signaling cannot sit between
//   the players without the code;
// - the lookup value, HKDF-SHA256 of the code with a fixed salt: all a master server ever learns of a private
//   lobby's code, enough to find the lobby and not enough to derive the key.
//
// A short code is guessable online: the master rate-limits and locks out lookups, a host reached directly limits
// wrong MACs per address. A public room's password is a second secret: PBKDF2 gives the verifier the master checks
// and a key that goes into the room key, so the master that hands out the code still cannot complete a handshake.
//
// Every primitive is Mbed TLS's; nothing here is home-made cryptography.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "net/protocol/messages.h"

namespace sh::net::room {

inline constexpr int kCodeSymbols = 8;
inline constexpr std::string_view kCodeAlphabet = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";
inline constexpr std::size_t kPasswordMax = 64;
// The salt of a room reached without a master server (direct address, LAN discovery).
inline constexpr std::string_view kDirectLobby = "direct";

// A fresh invitation code from the system's random source, grouped for reading.
std::string new_code();
// A typed or pasted code in its canonical form (upper case; spaces and '-' ignored); nothing when anything else is in
// it or it is not 8 symbols long.
std::optional<std::string> normalize_code(std::string_view typed);
// A code as the master hands it out for a public room (8 to 32 of 0-9 A-Z: hosts of older versions drew 20),
// canonical; nothing when it is not one.
std::optional<std::string> normalize_public_code(std::string_view text);
// The canonical code grouped by four for showing.
std::string group_code(std::string_view canonical);

Digest room_key(std::string_view canonical_code, std::string_view lobby_id);
// The room key of a room with a password: the code followed by the password key.
Digest room_key(std::string_view canonical_code, const Digest& password_key, std::string_view lobby_id);

// A password as typed: leading and trailing spaces removed, 1 to kPasswordMax bytes; nothing when it is not one.
std::optional<std::string> clean_password(std::string_view typed);
// 32 lower-case hex digits for a new room's password salt.
std::string new_password_salt();
// Lower-case hex of the verifier the master compares (PBKDF2-HMAC-SHA256, 100000 iterations).
std::string password_verifier(std::string_view password, std::string_view salt);
// The key that goes into the room key; never sent anywhere.
Digest password_key(std::string_view password, std::string_view salt);
// Lower-case hex of the lookup value.
std::string lookup_value(std::string_view canonical_code);

// HMAC-SHA256 of `data` under `key`, with a role label first so the two directions never share a MAC.
Digest mac(const Digest& key, std::string_view label, std::span<const std::uint8_t> data);
// Comparison in time independent of where the inputs differ.
bool same(const Digest& a, const Digest& b);

Digest sha256(std::span<const std::uint8_t> data);
std::string hex(std::span<const std::uint8_t> data);
// Bytes from the system's random source (Mbed TLS's entropy collector and CTR-DRBG).
void random_bytes(std::span<std::uint8_t> out);

// Incremental SHA-256 for hashing many files.
class Sha256 {
public:
    Sha256();
    ~Sha256();
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;
    void update(std::span<const std::uint8_t> data);
    void update(std::string_view text) {
        update(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
    }
    Digest finish();

private:
    void* ctx_;
};

}  // namespace sh::net::room
