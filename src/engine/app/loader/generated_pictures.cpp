// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "engine/app/loader/generated_pictures.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <utility>

namespace sh::app {
namespace {

std::map<std::string, GeneratedPicture>& pictures() {
    static std::map<std::string, GeneratedPicture> map;
    return map;
}

std::string key_of(std::string path) {
    std::transform(path.begin(), path.end(), path.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    std::replace(path.begin(), path.end(), '\\', '/');
    return path;
}

}  // namespace

void set_generated_picture(const std::string& disc_path, GeneratedPicture picture) {
    pictures()[key_of(disc_path)] = std::move(picture);
}

void clear_generated_picture(const std::string& disc_path) { pictures().erase(key_of(disc_path)); }

const GeneratedPicture* generated_picture(const std::string& disc_path) {
    const auto it = pictures().find(key_of(disc_path));
    return it != pictures().end() && !it->second.rgba.empty() ? &it->second : nullptr;
}

}  // namespace sh::app
