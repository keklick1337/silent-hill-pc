// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "engine/debug/overlay/toast_queue.h"

namespace sh::debug {

namespace {

// The longest start of `text` that fits `width` bytes, ending at a space when there is one and never inside a UTF-8
// sequence.
std::size_t piece_end(std::string_view text, std::size_t width) {
    if (text.size() <= width) return text.size();
    std::size_t end = width;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0u) == 0x80u) --end;
    const std::size_t space = text.substr(0, end + 1).rfind(' ');
    if (space != std::string_view::npos && space > 0) return space;
    return end > 0 ? end : width;
}

}  // namespace

void ToastQueue::push(std::string_view line, std::uint32_t now_ms) {
    if (lines_.empty() || now_ms - last_ms_ > kHoldMs) lines_.clear();
    // A line wider than the panel goes on over the next rows instead of being cut.
    while (!line.empty()) {
        const std::size_t end = piece_end(line, kColumns - 1);
        std::string_view piece = line.substr(0, end);
        line.remove_prefix(end);
        while (!piece.empty() && piece.back() == ' ') piece.remove_suffix(1);
        if (piece.empty()) continue;
        if (lines_.size() >= kMaxLines) lines_.erase(lines_.begin());
        lines_.emplace_back(piece);
        while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
    }
    last_ms_ = now_ms;
}

int ToastQueue::alpha(std::uint32_t now_ms) const {
    if (lines_.empty()) return 0;
    const std::uint32_t age = now_ms - last_ms_;
    if (age < kFadeInMs) return static_cast<int>(255u * age / kFadeInMs);
    if (age < kHoldMs) return 255;
    if (age < kHoldMs + kFadeOutMs) return 255 - static_cast<int>(255u * (age - kHoldMs) / kFadeOutMs);
    return 0;
}

}  // namespace sh::debug
