// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The notification toasts: short feedback (a cheat switched, a setting changed, a player joined, an error) shown for
// a moment while the console is closed. Each toast lives on its own: it slides in, holds and fades out; a few stack,
// the newest first, and the same text arriving again while shown counts up instead of stacking. A toast may carry a
// picture at its left, a heading line, a short note at the right of its first line and a thin bar (an earned
// achievement, a counter's step). Time comes from the caller in milliseconds, so the queue runs in unit tests.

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
    std::string picture;  // a picture file of the game's data, square at the left; empty: none
    std::string heading;  // a first line above `text` in the accent's colour; empty: none
    std::string note;     // small, at the right of the first line (points, "12 / 50")
    float bar = -1.0f;    // 0..1: a thin bar under the text filled that far; below 0: none
    std::uint32_t hold_ms = 3200;
};

class ToastQueue {
public:
    static constexpr std::size_t kMaxToasts = 4;
    static constexpr std::uint32_t kInMs = 220;
    static constexpr std::uint32_t kHoldMs = 3200;
    static constexpr std::uint32_t kOutMs = 420;
    static constexpr std::uint32_t kLifeMs = kInMs + kHoldMs + kOutMs;

    void push(std::string_view text, std::uint32_t now_ms, ToastKind kind = ToastKind::Info);
    // A toast with its own parts (born now); never merged with another.
    void push(Toast toast, std::uint32_t now_ms);
    // The time from a toast's entrance to its end.
    static std::uint32_t life_ms(const Toast& toast) { return kInMs + toast.hold_ms + kOutMs; }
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

// A part of the screen the toasts keep off: what can be pressed there (the inventory's commands, the touch buttons, a
// menu's list and bars) and what is read there (the health portrait, an item's description, a message box).
// Fractions of the window, 0..1, left/top to right/bottom.
struct KeepOut {
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    // How much covering it costs when nothing is free: a menu's long list or a text less than a button.
    float weight = 1.0f;
    bool touch = false;  // an on-screen touch control (the touch Back button keeps off all the rest)
};
// The weights of what is only read: less than a list, far less than a button.
constexpr float kReadWeight = 0.4f;
// Drawers call this every frame they show such a part; the toasts of that frame keep off it.
void keep_toasts_off(const KeepOut& area);
// The parts given since the last call (the toasts' drawing takes them once a frame).
std::vector<KeepOut> take_toast_keep_outs();
// What the last take_toast_keep_outs() gave: the screen of the frame before.
const std::vector<KeepOut>& last_toast_keep_outs();

// Where the stack of toasts goes. `Right` and `Left` stand at a side under the top, `Centre` anywhere across.
enum class ToastSide : std::uint8_t { Right, Centre, Left };
struct ToastPlace {
    float x = 0.0f, y = 0.0f;  // the stack's top left, pixels
    ToastSide side = ToastSide::Right;
    float covered = 0.0f;  // the weighted area of the parts it lies on (0: a free place)
};
// The first free place for a stack `box_w` x `box_h` on a `screen_w` x `screen_h` screen, `margin` from its edges,
// that covers none of `keep_out` (pixels): the top right, the top centre, the top left, then the highest free
// rectangle the edges of the screen and of the parts to keep off give. When none is free, the one that covers least
// (by weight).
ToastPlace place_toasts(float box_w, float box_h, float screen_w, float screen_h, float margin,
                        const std::vector<KeepOut>& keep_out);

}  // namespace sh::debug
