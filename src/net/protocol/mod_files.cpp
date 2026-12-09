// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/protocol/mod_files.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace sh::net {

namespace {

bool plain(char c) {
    const auto u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_' || c == '-' || c == '.';
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// Windows opens a device for these names whatever the extension ("nul.txt").
bool device_name(std::string_view part) {
    std::string stem = lower(part.substr(0, part.find('.')));
    static constexpr std::array<std::string_view, 4> kPlain = {"con", "prn", "aux", "nul"};
    for (std::string_view d : kPlain) {
        if (stem == d) return true;
    }
    if (stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '0' && stem[3] <= '9') {
        return true;
    }
    return false;
}

}  // namespace

bool valid_mod_id(std::string_view id) {
    if (id.empty() || id.size() > kMaxModId || id.front() == '.') return false;
    for (char c : id) {
        if (!plain(c)) return false;
    }
    return true;
}

bool valid_mod_path(std::string_view path) {
    if (path.empty() || path.size() > kMaxModPath) return false;
    std::size_t begin = 0;
    while (begin <= path.size()) {
        const std::size_t end = std::min(path.find('/', begin), path.size());
        const std::string_view part = path.substr(begin, end - begin);
        if (part.empty() || part == "." || part == "..") return false;
        for (char c : part) {
            const auto u = static_cast<unsigned char>(c);
            if (u < 0x20 || u == 0x7f || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
                c == '>' || c == '|') {
                return false;
            }
        }
        if (part.back() == '.' || part.back() == ' ' || device_name(part)) return false;
        begin = end + 1;
    }
    return true;
}

std::string mod_folder(const ModInfo& mod) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out = mod.id + "-";
    for (std::size_t i = 0; i < 6; ++i) {
        out.push_back(kHex[mod.hash[i] >> 4]);
        out.push_back(kHex[mod.hash[i] & 15]);
    }
    return out;
}

}  // namespace sh::net
