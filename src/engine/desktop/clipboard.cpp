// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "engine/desktop/clipboard.h"

#include "engine/log/sh_log.h"
#include "engine/utf8/utf8.h"

#include <SDL3/SDL.h>

namespace sh::desktop {

std::string clean_clipboard_text(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    while (!text.empty()) {
        const auto c = static_cast<unsigned char>(text.front());
        if (c == 0x1B && text.size() > 1 && text[1] == '[') {
            // A terminal's colour sequence: up to its final letter.
            std::size_t end = 2;
            while (end < text.size() && (text[end] < '@' || text[end] > '~')) ++end;
            text.remove_prefix(end < text.size() ? end + 1 : end);
            continue;
        }
        if (c < 0x80) {
            if (c >= 0x20 ? c != 0x7F : c == '\n' || c == '\t') out.push_back(static_cast<char>(c));
            text.remove_prefix(1);
            continue;
        }
        std::string_view rest = text;
        if (utf8::advance(rest, 1)) {
            out.append(text.substr(0, text.size() - rest.size()));
            text = rest;
        } else {
            text.remove_prefix(1);
        }
    }
    return out;
}

bool clipboard_put(std::string_view text) {
    const std::string clean = clean_clipboard_text(text);
    if (clean.empty()) return false;
    if (SDL_SetClipboardText(clean.c_str())) return true;
    SH_WARN("[CLIPBOARD] the system did not take the text: %s", SDL_GetError());
    return false;
}

std::string clipboard_get() {
    char* clip = SDL_GetClipboardText();
    std::string out = clean_clipboard_text(clip != nullptr ? clip : "");
    SDL_free(clip);
    return out;
}

}  // namespace sh::desktop
