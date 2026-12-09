// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/protocol/wire.h"

namespace sh::net {

void Writer::u16(std::uint16_t v) {
    u8(static_cast<std::uint8_t>(v));
    u8(static_cast<std::uint8_t>(v >> 8));
}

void Writer::u32(std::uint32_t v) {
    u16(static_cast<std::uint16_t>(v));
    u16(static_cast<std::uint16_t>(v >> 16));
}

void Writer::varint(std::uint64_t v) {
    while (v >= 0x80) {
        u8(static_cast<std::uint8_t>(v | 0x80));
        v >>= 7;
    }
    u8(static_cast<std::uint8_t>(v));
}

void Writer::svarint(std::int64_t v) {
    varint((static_cast<std::uint64_t>(v) << 1) ^ static_cast<std::uint64_t>(v >> 63));
}

void Writer::str(std::string_view s) {
    varint(s.size());
    bytes_.insert(bytes_.end(), s.begin(), s.end());
}

void Writer::blob(std::span<const std::uint8_t> b) {
    varint(b.size());
    raw(b);
}

bool Reader::take(std::size_t n) {
    if (failed_ || bytes_.size() - pos_ < n) {
        failed_ = true;
        return false;
    }
    pos_ += n;
    return true;
}

std::uint8_t Reader::u8() { return take(1) ? bytes_[pos_ - 1] : 0; }

std::uint16_t Reader::u16() {
    if (!take(2)) return 0;
    return static_cast<std::uint16_t>(bytes_[pos_ - 2] | (bytes_[pos_ - 1] << 8));
}

std::uint32_t Reader::u32() {
    const std::uint32_t lo = u16();
    const std::uint32_t hi = u16();
    return failed_ ? 0 : lo | (hi << 16);
}

std::uint64_t Reader::varint() {
    std::uint64_t v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        const std::uint8_t b = u8();
        if (failed_) return 0;
        v |= static_cast<std::uint64_t>(b & 0x7F) << shift;
        if ((b & 0x80) == 0) return v;
    }
    failed_ = true;  // more than ten bytes: not a number this protocol writes
    return 0;
}

std::int64_t Reader::svarint() {
    const std::uint64_t z = varint();
    return static_cast<std::int64_t>((z >> 1) ^ (~(z & 1) + 1));
}

std::string Reader::str(std::size_t max) {
    const std::uint64_t n = varint();
    if (failed_ || n > max || n > remaining()) {
        failed_ = true;
        return {};
    }
    std::string s(reinterpret_cast<const char*>(bytes_.data() + pos_), static_cast<std::size_t>(n));
    pos_ += static_cast<std::size_t>(n);
    if (!valid_text(s)) {
        failed_ = true;
        return {};
    }
    return s;
}

std::vector<std::uint8_t> Reader::blob(std::size_t max) {
    const std::uint64_t n = varint();
    if (failed_ || n > max || n > remaining()) {
        failed_ = true;
        return {};
    }
    std::vector<std::uint8_t> b(bytes_.begin() + static_cast<std::ptrdiff_t>(pos_),
                                bytes_.begin() + static_cast<std::ptrdiff_t>(pos_ + n));
    pos_ += static_cast<std::size_t>(n);
    return b;
}

std::size_t Reader::count(std::size_t max, std::size_t min_bytes) {
    const std::uint64_t n = varint();
    if (failed_ || n > max || (min_bytes > 0 && n > remaining() / min_bytes)) {
        failed_ = true;
        return 0;
    }
    return static_cast<std::size_t>(n);
}

bool valid_text(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x20 || c == 0x7F) return false;
        int extra = 0;
        std::uint32_t cp = 0;
        if (c < 0x80) {
            ++i;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            extra = 1;
            cp = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            extra = 2;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            extra = 3;
            cp = c & 0x07;
        } else {
            return false;
        }
        if (i + static_cast<std::size_t>(extra) >= s.size()) {
            return false;
        }
        for (int k = 1; k <= extra; ++k) {
            const auto cc = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        // Overlong forms and surrogates are refused; C1 controls are control characters too.
        static constexpr std::uint32_t kMin[4] = {0, 0x80, 0x800, 0x10000};
        if (cp < kMin[extra] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF) || (cp >= 0x80 && cp < 0xA0)) {
            return false;
        }
        i += static_cast<std::size_t>(extra) + 1;
    }
    return true;
}

}  // namespace sh::net
