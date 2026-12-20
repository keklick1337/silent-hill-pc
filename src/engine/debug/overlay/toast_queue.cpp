// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "engine/debug/overlay/toast_queue.h"

#include <algorithm>
#include <cmath>
#include <utility>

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
    if (!toasts_.empty() && toasts_.front().text == text && toasts_.front().kind == kind &&
        toasts_.front().heading.empty() && toasts_.front().picture.empty()) {
        // Held again without a second entrance: the toast stays where it is and only counts.
        Toast& same = toasts_.front();
        same.born_ms = now_ms - std::min(kInMs, now_ms - same.born_ms);
        ++same.count;
        return;
    }
    Toast toast;
    toast.text = std::string(text);
    toast.kind = kind;
    push(std::move(toast), now_ms);
}

void ToastQueue::push(Toast toast, std::uint32_t now_ms) {
    prune(now_ms);
    toast.born_ms = now_ms;
    toast.count = 1;
    toasts_.insert(toasts_.begin(), std::move(toast));
    if (toasts_.size() > kMaxToasts) toasts_.pop_back();
}

void ToastQueue::prune(std::uint32_t now_ms) {
    std::erase_if(toasts_, [now_ms](const Toast& t) { return now_ms - t.born_ms >= life_ms(t); });
}

float ToastQueue::enter(const Toast& toast, std::uint32_t now_ms) {
    return ease_out(static_cast<float>(now_ms - toast.born_ms) / static_cast<float>(kInMs));
}

float ToastQueue::leave(const Toast& toast, std::uint32_t now_ms) {
    const std::uint32_t age = now_ms - toast.born_ms;
    if (age >= life_ms(toast)) return 0.0f;
    if (age < kInMs + toast.hold_ms) return 1.0f;
    return 1.0f - ease_out(static_cast<float>(age - kInMs - toast.hold_ms) / static_cast<float>(kOutMs));
}

namespace {

std::vector<KeepOut>& keep_outs() {
    static std::vector<KeepOut> list;
    return list;
}

float overlap(const KeepOut& a, const KeepOut& b) {
    const float w = std::min(a.x1, b.x1) - std::max(a.x0, b.x0);
    const float h = std::min(a.y1, b.y1) - std::max(a.y0, b.y0);
    return w > 0.0f && h > 0.0f ? w * h : 0.0f;
}

}  // namespace

void keep_toasts_off(const KeepOut& area) {
    std::vector<KeepOut>& list = keep_outs();
    // Nobody took them for a long while (no toasts drawn): the oldest go.
    constexpr std::size_t kMost = 256;
    if (list.size() >= kMost) list.erase(list.begin(), list.begin() + kMost / 2);
    list.push_back(area);
}

namespace {
std::vector<KeepOut>& last_keep_outs() {
    static std::vector<KeepOut> list;
    return list;
}
}  // namespace

std::vector<KeepOut> take_toast_keep_outs() {
    std::vector<KeepOut> out;
    out.swap(keep_outs());
    last_keep_outs() = out;
    return out;
}

const std::vector<KeepOut>& last_toast_keep_outs() { return last_keep_outs(); }

ToastPlace place_toasts(float box_w, float box_h, float screen_w, float screen_h, float margin,
                        const std::vector<KeepOut>& keep_out) {
    const float top = margin;
    const float centre_x = std::round((screen_w - box_w) * 0.5f);
    std::vector<ToastPlace> tries = {
        {screen_w - margin - box_w, top, ToastSide::Right},
        {centre_x, margin, ToastSide::Centre},
        {margin, top, ToastSide::Left},
    };
    // Then a search of the free rectangles: each top edge the screen or a part to keep off gives, highest first (a
    // stack low on the screen covers the play more than one under a row of buttons), against each left edge they
    // give, the sides and the centre first.
    std::vector<float> ys = {margin, top, screen_h - margin - box_h};
    std::vector<float> xs = {screen_w - margin - box_w, centre_x, margin};
    for (const KeepOut& k : keep_out) {
        ys.push_back(k.y1 + margin);
        ys.push_back(k.y0 - margin - box_h);
        xs.push_back(k.x1 + margin);
        xs.push_back(k.x0 - margin - box_w);
    }
    std::sort(ys.begin(), ys.end());
    ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
    const auto side_of = [&](float x) {
        if (x + box_w >= screen_w - margin - 1.0f) return ToastSide::Right;
        return x <= margin + 1.0f ? ToastSide::Left : ToastSide::Centre;
    };
    for (const float y : ys) {
        for (const float x : xs) tries.push_back({x, y, side_of(x)});
    }
    ToastPlace best = tries.front();
    float least = -1.0f;
    for (const ToastPlace& t : tries) {
        if (t.y < 0.0f || t.y + box_h > screen_h || t.x < 0.0f || t.x + box_w > screen_w) continue;
        const KeepOut box{t.x, t.y, t.x + box_w, t.y + box_h};
        float covered = 0.0f;
        for (const KeepOut& k : keep_out) covered += overlap(box, k) * k.weight;
        if (covered <= 0.0f) return t;
        if (least < 0.0f || covered < least) least = covered, best = t, best.covered = covered;
    }
    return best;
}

}  // namespace sh::debug
