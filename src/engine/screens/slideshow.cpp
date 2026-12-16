// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/screens/slideshow.h"

#include <algorithm>
#include <cmath>

namespace sh::screens {

namespace {

float smooth(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

// Half the time of the change into picture i (i >= 1), so that two changes never overlap.
float half_change(const SlideshowData& data, std::size_t i) {
    const float limit = std::min(data.slides[i - 1].duration, data.slides[i].duration) * 0.5f;
    return std::clamp(data.slides[i].transition_time * 0.5f, 0.0f, limit);
}

// The change from picture i - 1 to picture i at `u` (0..1 of the change's time, the change itself at 0.5).
void blend(SlideTransition kind, int i, float u, SlideshowFrame& f) {
    const bool before = u < 0.5f;
    switch (kind) {
        case SlideTransition::Cut:
            f.below = before ? i - 1 : i;
            break;
        case SlideTransition::Crossfade:
            f.below = i - 1;
            f.above = i;
            f.above_alpha = smooth(u);
            break;
        case SlideTransition::FlashWhite: {
            // A glare that gathers slowly and burns out at the change, then lets the new picture out more gently.
            f.below = before ? i - 1 : i;
            const float s = before ? 2.0f * u : 2.0f * u - 1.0f;
            f.white = before ? s * s : 1.0f - smooth(s);
            break;
        }
        case SlideTransition::FadeBlack:
            f.below = before ? i - 1 : i;
            f.black = before ? smooth(2.0f * u) : smooth(2.0f - 2.0f * u);
            break;
    }
}

}  // namespace

std::optional<SlideTransition> parse_slide_transition(std::string_view name) {
    if (name == "cut") return SlideTransition::Cut;
    if (name == "crossfade") return SlideTransition::Crossfade;
    if (name == "flash_white") return SlideTransition::FlashWhite;
    if (name == "fade_black") return SlideTransition::FadeBlack;
    return std::nullopt;
}

float slideshow_duration(const SlideshowData& data) {
    float total = 0.0f;
    for (const Slide& s : data.slides) {
        total += s.duration;
    }
    return total;
}

SlideshowFrame slideshow_at(const SlideshowData& data, float time) {
    SlideshowFrame f;
    if (data.slides.empty()) {
        return f;
    }
    const float total = slideshow_duration(data);
    const float t = std::clamp(time, 0.0f, total);
    const std::size_t n = data.slides.size();
    std::size_t cur = 0;
    float start = 0.0f;
    while (cur + 1 < n && t >= start + data.slides[cur].duration) {
        start += data.slides[cur].duration;
        ++cur;
    }
    f.current = static_cast<int>(cur);
    f.below = static_cast<int>(cur);

    // The change into the next picture once its first half has begun, else the change into this one.
    std::size_t into = cur;
    float change = start;
    if (cur + 1 < n && t >= start + data.slides[cur].duration - half_change(data, cur + 1)) {
        into = cur + 1;
        change = start + data.slides[cur].duration;
    }
    if (into >= 1) {
        const float half = half_change(data, into);
        if (half > 0.0f && t >= change - half && t < change + half) {
            blend(data.slides[into].transition, static_cast<int>(into), (t - (change - half)) / (2.0f * half), f);
        }
    } else {
        const Slide& first = data.slides[0];
        const float in = std::min(first.transition_time, first.duration);
        if (in > 0.0f && t < in) {
            const float veil = 1.0f - smooth(t / in);
            if (first.transition == SlideTransition::FlashWhite) {
                f.white = veil;
            } else if (first.transition != SlideTransition::Cut) {
                f.black = veil;
            }
        }
    }
    if (data.fade_out > 0.0f && t > total - data.fade_out) {
        f.black = std::max(f.black, smooth((t - (total - data.fade_out)) / data.fade_out));
    }
    return f;
}

bool Slideshow::start(SlideshowData data, std::string& error) {
    if (!resolver_) {
        error = "a slideshow cannot be shown here";
        return false;
    }
    if (data.slides.empty()) {
        error = "a slideshow needs at least one picture";
        return false;
    }
    for (std::size_t i = 0; i < data.slides.size(); i++) {
        Slide& s = data.slides[i];
        const std::string which = "picture " + std::to_string(i + 1);
        if (!std::isfinite(s.duration) || s.duration <= 0.0f) {
            error = which + ": the duration must be more than 0 seconds";
            return false;
        }
        if (!std::isfinite(s.transition_time) || s.transition_time < 0.0f) {
            error = which + ": the transition time must be 0 seconds or more";
            return false;
        }
        const std::optional<std::filesystem::path> found = s.image.empty() ? std::nullopt : resolver_(s.image);
        if (!found) {
            error = which + ": no picture \"" + s.image + "\"";
            return false;
        }
        s.path = *found;
    }
    const float total = slideshow_duration(data);
    if (!std::isfinite(data.fade_out) || data.fade_out < 0.0f || data.fade_out > total) {
        error = "the fade out must be 0 seconds or more and not longer than the slideshow";
        return false;
    }
    data_ = std::move(data);
    duration_ = total;
    time_ = 0.0f;
    running_ = true;
    ++generation_;
    return true;
}

void Slideshow::stop() { running_ = false; }

float Slideshow::progress() const {
    if (!running_ || duration_ <= 0.0f) {
        return 1.0f;
    }
    return std::clamp(time_ / duration_, 0.0f, 1.0f);
}

void Slideshow::advance(float seconds) {
    if (!running_) {
        return;
    }
    time_ += std::max(seconds, 0.0f);
    if (time_ >= duration_) {
        running_ = false;
    }
}

Slideshow& slideshow() {
    static Slideshow show;
    return show;
}

}  // namespace sh::screens
