// SPDX-License-Identifier: GPL-3.0-or-later
//
// The byte order of the multiplayer protocol (docs/coop/protocol.md): every value is written field by field,
// little-endian, with fixed widths or LEB128 varints; strings and byte runs carry their length first. Nothing is
// copied from memory as a structure, and no float is sent, so every platform reads what every other wrote.
//
// A Reader never reads past its buffer: a short or malformed message only sets failed(), and every value read after
// that is zero, so a decoder checks once at its end.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sh::net {

class Writer {
public:
    void u8(std::uint8_t v) { bytes_.push_back(v); }
    void u16(std::uint16_t v);
    void u32(std::uint32_t v);
    void i8(std::int8_t v) { u8(static_cast<std::uint8_t>(v)); }
    void i16(std::int16_t v) { u16(static_cast<std::uint16_t>(v)); }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void varint(std::uint64_t v);
    // Zigzag: small negative numbers stay short.
    void svarint(std::int64_t v);
    void str(std::string_view s);
    void blob(std::span<const std::uint8_t> b);
    void raw(std::span<const std::uint8_t> b) { bytes_.insert(bytes_.end(), b.begin(), b.end()); }
    template <std::size_t N>
    void fixed(const std::array<std::uint8_t, N>& a) {
        raw(std::span<const std::uint8_t>(a.data(), N));
    }

    const std::vector<std::uint8_t>& bytes() const { return bytes_; }
    std::vector<std::uint8_t> take() { return std::move(bytes_); }
    std::size_t size() const { return bytes_.size(); }

private:
    std::vector<std::uint8_t> bytes_;
};

class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

    std::uint8_t u8();
    std::uint16_t u16();
    std::uint32_t u32();
    std::int8_t i8() { return static_cast<std::int8_t>(u8()); }
    std::int16_t i16() { return static_cast<std::int16_t>(u16()); }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    std::uint64_t varint();
    std::int64_t svarint();
    // A string of at most `max` bytes; a longer one fails the reader. Its bytes must be UTF-8 without NUL.
    std::string str(std::size_t max);
    std::vector<std::uint8_t> blob(std::size_t max);
    template <std::size_t N>
    std::array<std::uint8_t, N> fixed() {
        std::array<std::uint8_t, N> a{};
        if (take(N)) {
            for (std::size_t i = 0; i < N; ++i) a[i] = bytes_[pos_ - N + i];
        }
        return a;
    }
    // A count of elements that each need at least `min_bytes`: more than the rest of the buffer can hold fails.
    std::size_t count(std::size_t max, std::size_t min_bytes = 1);

    bool failed() const { return failed_; }
    void fail() { failed_ = true; }
    std::size_t remaining() const { return failed_ ? 0 : bytes_.size() - pos_; }
    bool at_end() const { return !failed_ && pos_ == bytes_.size(); }

private:
    bool take(std::size_t n);

    std::span<const std::uint8_t> bytes_;
    std::size_t pos_ = 0;
    bool failed_ = false;
};

// Whether `s` is UTF-8 a peer may send as a name: well formed, no control characters.
bool valid_text(std::string_view s);

}  // namespace sh::net
