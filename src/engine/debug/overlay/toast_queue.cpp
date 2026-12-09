// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "engine/debug/overlay/toast_queue.h"

#include <algorithm>

namespace sh::debug {

namespace {

float ease_out(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float u = 1.0f - t;
    return 1.0f - u * u * u;
}

}  // namespace

void ToastQueue::push(std::string_view text, std::uint32_t now_ms, ToastKind kind) {
    while (!text.empty() && (text.back() == ' ' || text.back() == '\n')) text.remove_suffix(1);
    if (text.empty()) return;
    prune(now_ms);
    if (!toasts_.empty() && toasts_.front().text == text && toasts_.front().kind == kind) {
        // Held again without a second entrance: the toast stays where it is and only counts.
        Toast& same = toasts_.front();
        same.born_ms = now_ms - std::min(kInMs, now_ms - same.born_ms);
        ++same.count;
        return;
    }
    toasts_.insert(toasts_.begin(), Toast{std::string(text), kind, now_ms, 1});
    if (toasts_.size() > kMaxToasts) toasts_.pop_back();
}

void ToastQueue::prune(std::uint32_t now_ms) {
    std::erase_if(toasts_, [now_ms](const Toast& t) { return now_ms - t.born_ms >= kLifeMs; });
}

float ToastQueue::enter(const Toast& toast, std::uint32_t now_ms) {
    return ease_out(static_cast<float>(now_ms - toast.born_ms) / static_cast<float>(kInMs));
}

float ToastQueue::leave(const Toast& toast, std::uint32_t now_ms) {
    const std::uint32_t age = now_ms - toast.born_ms;
    if (age >= kLifeMs) return 0.0f;
    if (age < kInMs + kHoldMs) return 1.0f;
    return 1.0f - ease_out(static_cast<float>(age - kInMs - kHoldMs) / static_cast<float>(kOutMs));
}

}  // namespace sh::debug
