// SPDX-License-Identifier: GPL-3.0-or-later

#include "features/hud/achievement_popup.h"

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

#include "engine/achievements/achievements.h"
#include "engine/config/pc_config.h"
#include "engine/debug/overlay/debug_overlay.h"
#include "engine/debug/overlay/toast_queue.h"
#include "i18n/text_bridge.h"

namespace sh::hud {

namespace {

namespace ach = sh::achievements;

constexpr std::uint32_t kHoldMs = 4200;
constexpr std::uint32_t kStepHoldMs = 2500;

// When the toast shown last has gone: the next waits for it.
std::uint32_t s_free_at_ms = 0;

std::string text_of(const std::string& key_or_literal) {
    const char* t = Pc_TextGet(key_or_literal.c_str());
    return t != nullptr ? t : key_or_literal;
}

std::string filled(std::string text, const char* name, const std::string& value) {
    const std::string mark = std::string("{") + name + "}";
    if (const auto at = text.find(mark); at != std::string::npos) text.replace(at, mark.size(), value);
    return text;
}

void feed_toasts() {
    ach::Book& book = ach::book();
    if (sh::config::settings().achievementPopups == 0 || sh::config::settings().achievementsEnabled == 0) {
        ach::Popup skipped;
        while (book.take_popup(&skipped)) {
        }
        return;
    }
    const std::uint32_t now = static_cast<std::uint32_t>(SDL_GetTicks());
    if (static_cast<std::int32_t>(now - s_free_at_ms) < 0) return;
    ach::Popup card;
    if (!book.take_popup(&card)) return;
    const ach::Achievement* a = book.find(card.name);
    if (a == nullptr) return;
    // A counter's step shows how far it is instead of the points.
    const bool step = card.progress && a->target > 0;
    sh::debug::Toast toast;
    toast.kind = sh::debug::ToastKind::Info;
    toast.picture = a->badge;
    toast.heading = text_of(step ? "ui.achievements.progress_popup" : "ui.achievements.popup");
    toast.text = text_of(ach::shown_title(*a));
    if (step) {
        toast.note = filled(filled(text_of("ui.achievements.progress"), "progress", std::to_string(card.value)),
                            "target", std::to_string(a->target));
        toast.bar = std::clamp(static_cast<float>(card.value) / static_cast<float>(a->target), 0.0f, 1.0f);
    } else {
        toast.note = filled(text_of("ui.achievements.points"), "points", std::to_string(a->points));
    }
    toast.hold_ms = step ? kStepHoldMs : kHoldMs;
    const std::uint32_t life = sh::debug::ToastQueue::life_ms(toast);
    if (!sh::debug::show_toast(std::move(toast))) {
        book.return_popup(std::move(card));  // no toasts yet (the boot): shown on the first frame that has them
        return;
    }
    s_free_at_ms = now + life;
}

}  // namespace

void install_achievement_popups() { sh::debug::add_overlay_drawer(feed_toasts); }

}  // namespace sh::hud
