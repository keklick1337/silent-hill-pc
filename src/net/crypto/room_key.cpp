// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/crypto/room_key.h"

#include <cstring>
#include <mutex>
#include <stdexcept>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/hkdf.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/sha256.h>

namespace sh::net::room {

namespace {

constexpr std::string_view kKeyInfo = "silent-hill-pc multiplayer room key v1";
constexpr std::string_view kLookupSalt = "silent-hill-pc multiplayer lobby lookup v1";
constexpr std::string_view kLookupInfo = "lookup";
constexpr std::string_view kVerifierSalt = "silent-hill-pc room password verifier v1:";
constexpr std::string_view kPasswordKeySalt = "silent-hill-pc room password key v1:";
constexpr unsigned kPasswordIterations = 100000;

std::span<const std::uint8_t> bytes_of(std::string_view s) {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}

Digest hkdf(std::string_view ikm, std::string_view salt, std::string_view info) {
    Digest out{};
    const mbedtls_md_info_t* md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    const int rc =
        mbedtls_hkdf(md, reinterpret_cast<const unsigned char*>(salt.data()), salt.size(),
                     reinterpret_cast<const unsigned char*>(ikm.data()), ikm.size(),
                     reinterpret_cast<const unsigned char*>(info.data()), info.size(), out.data(), out.size());
    if (rc != 0) throw std::runtime_error("mbedtls_hkdf failed");
    return out;
}

struct Drbg {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    std::mutex mutex;
    Drbg() {
        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&drbg);
        static constexpr char kPersonal[] = "silent-hill-pc multiplayer";
        if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                                  reinterpret_cast<const unsigned char*>(kPersonal), sizeof kPersonal - 1) != 0) {
            throw std::runtime_error("no system random source");
        }
    }
    ~Drbg() {
        mbedtls_ctr_drbg_free(&drbg);
        mbedtls_entropy_free(&entropy);
    }
};

Drbg& drbg() {
    static Drbg d;
    return d;
}

// `count` symbols of the code alphabet: a byte below 248 (8 x 31) gives one, so every symbol is equally likely.
std::string random_symbols(int count) {
    const std::size_t n = kCodeAlphabet.size();
    const unsigned limit = static_cast<unsigned>(256 / n * n);
    std::string code;
    while (static_cast<int>(code.size()) < count) {
        std::uint8_t b[32];
        random_bytes(b);
        for (std::uint8_t v : b) {
            if (v < limit && static_cast<int>(code.size()) < count) code.push_back(kCodeAlphabet[v % n]);
        }
    }
    return code;
}

Digest pbkdf2(std::string_view password, std::string_view salt_prefix, std::string_view salt) {
    const std::string full = std::string(salt_prefix) + std::string(salt);
    Digest out{};
    const int rc =
        mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, reinterpret_cast<const unsigned char*>(password.data()),
                                      password.size(), reinterpret_cast<const unsigned char*>(full.data()), full.size(),
                                      kPasswordIterations, static_cast<std::uint32_t>(out.size()), out.data());
    if (rc != 0) throw std::runtime_error("PBKDF2 failed");
    return out;
}

}  // namespace

void random_bytes(std::span<std::uint8_t> out) {
    Drbg& d = drbg();
    std::lock_guard<std::mutex> lock(d.mutex);
    std::size_t done = 0;
    while (done < out.size()) {
        const std::size_t n = std::min<std::size_t>(out.size() - done, MBEDTLS_CTR_DRBG_MAX_REQUEST);
        if (mbedtls_ctr_drbg_random(&d.drbg, out.data() + done, n) != 0) {
            throw std::runtime_error("random source failed");
        }
        done += n;
    }
}

std::string new_code() { return group_code(random_symbols(kCodeSymbols)); }

std::optional<std::string> normalize_code(std::string_view typed) {
    std::string out;
    for (char c : typed) {
        if (c == '-' || c == ' ') continue;
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        if (kCodeAlphabet.find(c) == std::string_view::npos) return std::nullopt;
        out.push_back(c);
        if (static_cast<int>(out.size()) > kCodeSymbols) return std::nullopt;
    }
    if (static_cast<int>(out.size()) != kCodeSymbols) return std::nullopt;
    return out;
}

std::optional<std::string> normalize_public_code(std::string_view text) {
    if (text.size() < 8 || text.size() > 32) return std::nullopt;
    for (const char c : text) {
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'))) return std::nullopt;
    }
    return std::string(text);
}

std::string group_code(std::string_view canonical) {
    std::string out;
    for (std::size_t i = 0; i < canonical.size(); ++i) {
        if (i > 0 && i % 4 == 0) out.push_back('-');
        out.push_back(canonical[i]);
    }
    return out;
}

Digest room_key(std::string_view canonical_code, std::string_view lobby_id) {
    return hkdf(canonical_code, lobby_id, kKeyInfo);
}

Digest room_key(std::string_view canonical_code, const Digest& password_key, std::string_view lobby_id) {
    std::string ikm(canonical_code);
    ikm.append(reinterpret_cast<const char*>(password_key.data()), password_key.size());
    return hkdf(ikm, lobby_id, kKeyInfo);
}

std::optional<std::string> clean_password(std::string_view typed) {
    while (!typed.empty() && typed.front() == ' ') typed.remove_prefix(1);
    while (!typed.empty() && typed.back() == ' ') typed.remove_suffix(1);
    if (typed.empty() || typed.size() > kPasswordMax) return std::nullopt;
    return std::string(typed);
}

std::string new_password_salt() {
    std::uint8_t b[16];
    random_bytes(b);
    return hex(b);
}

std::string password_verifier(std::string_view password, std::string_view salt) {
    return hex(pbkdf2(password, kVerifierSalt, salt));
}

Digest password_key(std::string_view password, std::string_view salt) {
    return pbkdf2(password, kPasswordKeySalt, salt);
}

std::string lookup_value(std::string_view canonical_code) {
    const Digest d = hkdf(canonical_code, kLookupSalt, kLookupInfo);
    return hex(d);
}

Digest mac(const Digest& key, std::string_view label, std::span<const std::uint8_t> data) {
    Digest out{};
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    const mbedtls_md_info_t* md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    int rc = mbedtls_md_setup(&ctx, md, 1);
    if (rc == 0) rc = mbedtls_md_hmac_starts(&ctx, key.data(), key.size());
    const std::uint8_t length = static_cast<std::uint8_t>(label.size());
    if (rc == 0) rc = mbedtls_md_hmac_update(&ctx, &length, 1);
    if (rc == 0) rc = mbedtls_md_hmac_update(&ctx, bytes_of(label).data(), label.size());
    if (rc == 0) rc = mbedtls_md_hmac_update(&ctx, data.data(), data.size());
    if (rc == 0) rc = mbedtls_md_hmac_finish(&ctx, out.data());
    mbedtls_md_free(&ctx);
    if (rc != 0) throw std::runtime_error("HMAC failed");
    return out;
}

bool same(const Digest& a, const Digest& b) {
    unsigned diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned>(a[i] ^ b[i]);
    return diff == 0;
}

Digest sha256(std::span<const std::uint8_t> data) {
    Sha256 h;
    h.update(data);
    return h.finish();
}

std::string hex(std::span<const std::uint8_t> data) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string s;
    s.reserve(data.size() * 2);
    for (std::uint8_t b : data) {
        s.push_back(kHex[b >> 4]);
        s.push_back(kHex[b & 15]);
    }
    return s;
}

Sha256::Sha256() : ctx_(new mbedtls_sha256_context) {
    auto* c = static_cast<mbedtls_sha256_context*>(ctx_);
    mbedtls_sha256_init(c);
    mbedtls_sha256_starts(c, 0);
}

Sha256::~Sha256() {
    auto* c = static_cast<mbedtls_sha256_context*>(ctx_);
    mbedtls_sha256_free(c);
    delete c;
}

void Sha256::update(std::span<const std::uint8_t> data) {
    mbedtls_sha256_update(static_cast<mbedtls_sha256_context*>(ctx_), data.data(), data.size());
}

Digest Sha256::finish() {
    Digest d{};
    mbedtls_sha256_finish(static_cast<mbedtls_sha256_context*>(ctx_), d.data());
    return d;
}

}  // namespace sh::net::room
