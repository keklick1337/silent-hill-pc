// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/config/config_value.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string_view>

namespace sh::config {

namespace {

void copy_text(std::span<char> field, std::string_view text, bool clear_rest) {
    const std::size_t n = text.size() < field.size() - 1 ? text.size() : field.size() - 1;
    std::memcpy(field.data(), text.data(), n);
    if (clear_rest) {
        std::memset(field.data() + n, 0, field.size() - n);
    } else {
        field[n] = '\0';
    }
}

int clamp_whole(int v, const Setting& s) {
    const int lo = static_cast<int>(s.lo), hi = static_cast<int>(s.hi);
    return v < lo ? lo : v > hi ? hi : v;
}

float clamp_real(float v, const Setting& s) {
    const float lo = static_cast<float>(s.lo), hi = static_cast<float>(s.hi);
    return v < lo ? lo : v > hi ? hi : v;
}

// Decimals as short as they read back the same, the way a person writes them in the file.
std::string real_text(double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.4f", value);
    std::string out = text;
    while (out.size() > 1 && out.back() == '0') out.pop_back();
    if (!out.empty() && out.back() == '.') out.pop_back();
    return out;
}

}  // namespace

bool store_value(const Setting& s, const char* value, sh::config::Settings& c) {
    switch (s.kind) {
        case Kind::Flag:
            c.*s.whole = std::atoi(value) != 0;
            return true;
        case Kind::Whole:
            c.*s.whole = clamp_whole(std::atoi(value), s);
            return true;
        case Kind::WholeAtLeast: {
            const int v = std::atoi(value);
            if (v >= static_cast<int>(s.lo)) c.*s.whole = v;
            return true;
        }
        case Kind::WholeOr: {
            const int v = std::atoi(value);
            c.*s.whole = v < static_cast<int>(s.lo) || v > static_cast<int>(s.hi) ? s.otherwise : v;
            return true;
        }
        case Kind::Real:
            c.*s.real = clamp_real(static_cast<float>(std::atof(value)), s);
            return true;
        case Kind::RealPositive: {
            const float v = static_cast<float>(std::atof(value));
            if (v > 0.0f) c.*s.real = clamp_real(v, s);
            return true;
        }
        case Kind::Word: {
            const Word* hit = nullptr;
            for (const Word& w : s.words) {
                if (w.text == value) {
                    hit = &w;
                    break;
                }
            }
            if (hit) {
                c.*s.whole = hit->value;
            } else if (!s.keep_unknown) {
                c.*s.whole = s.otherwise;
            }
            return true;
        }
        case Kind::Text:
            // The renderer is copied with its tail cleared, the other texts with only a terminator.
            copy_text(s.text(c), value, s.text == &text_field<&sh::config::Settings::renderer>);
            return true;
        case Kind::TextFit: {
            const std::span<char> field = s.text(c);
            const std::size_t n = std::strlen(value);
            if (n > 0 && n < field.size()) copy_text(field, value, true);
            return true;
        }
        case Kind::Custom:
        case Kind::Elsewhere:
            return false;
    }
    return false;
}

std::string value_text(const Setting& s, const sh::config::Settings& c) {
    if (s.kind == Kind::Word) {
        for (const Word& w : s.words) {
            if (w.value == c.*s.whole) return std::string(w.text);
        }
        return std::to_string(c.*s.whole);
    }
    if (s.kind == Kind::Text || s.kind == Kind::TextFit) {
        const std::span<char> field = s.text(const_cast<sh::config::Settings&>(c));
        return std::string(field.data(), strnlen(field.data(), field.size()));
    }
    if (s.kind == Kind::Elsewhere) return {};
    if (s.whole != nullptr) return std::to_string(c.*s.whole);
    if (s.real != nullptr) return real_text(c.*s.real);
    return {};
}

std::string accepted_values(const Setting& s) {
    char text[96];
    switch (s.kind) {
        case Kind::Flag:
            return "0 or 1";
        case Kind::Whole:
        case Kind::WholeOr:
            if (s.lo <= -2147483647.0) return "a whole number";
            std::snprintf(text, sizeof text, "a whole number %d..%d", static_cast<int>(s.lo), static_cast<int>(s.hi));
            return text;
        case Kind::WholeAtLeast:
            std::snprintf(text, sizeof text, "a whole number from %d", static_cast<int>(s.lo));
            return text;
        case Kind::Real:
        case Kind::RealPositive:
            std::snprintf(text, sizeof text, "a number %g..%g", s.lo, s.hi);
            return text;
        case Kind::Word: {
            std::string words;
            for (const Word& w : s.words) {
                if (words.find(std::string(w.text) + ",") == std::string::npos) words += std::string(w.text) + ", ";
            }
            if (words.size() >= 2) words.resize(words.size() - 2);
            return "one of " + words;
        }
        case Kind::Text:
        case Kind::TextFit:
            return "text";
        default:
            return "what config.cfg describes";
    }
}

}  // namespace sh::config
