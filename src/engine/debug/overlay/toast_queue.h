// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The notification toasts: short feedback (a cheat switched, a setting changed, a player joined, an error) shown for
// a moment while the console is closed. Each toast lives on its own: it slides in, holds and fades out; a few stack,
// the newest first, and the same text arriving again while shown counts up instead of stacking. Time comes from the
// caller in milliseconds, so the queue runs in unit tests.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sh::debug {

enum class ToastKind : std::uint8_t { Info, Success, Error };

struct Toast {
    std::string text;
    ToastKind kind = ToastKind::Info;
    std::uint32_t born_ms = 0;
    int count = 1;
};

class ToastQueue {
public:
    static constexpr std::size_t kMaxToasts = 4;
    static constexpr std::uint32_t kInMs = 220;
    static constexpr std::uint32_t kHoldMs = 3200;
    static constexpr std::uint32_t kOutMs = 420;
    static constexpr std::uint32_t kLifeMs = kInMs + kHoldMs + kOutMs;

    void push(std::string_view text, std::uint32_t now_ms, ToastKind kind = ToastKind::Info);
    // Drops the toasts whose time is over.
    void prune(std::uint32_t now_ms);

    // Newest first.
    const std::vector<Toast>& toasts() const { return toasts_; }

    // 0..1 eased progress of the toast's entrance and of its exit (1 while it holds, 0 once gone).
    static float enter(const Toast& toast, std::uint32_t now_ms);
    static float leave(const Toast& toast, std::uint32_t now_ms);

private:
    std::vector<Toast> toasts_;
};

}  // namespace sh::debug
