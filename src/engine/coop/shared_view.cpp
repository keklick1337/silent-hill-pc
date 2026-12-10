// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/coop/shared_view.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace sh::coop {

namespace {

constexpr double kQ14 = 16384.0;
constexpr std::int64_t kCutEye = 3072;  // Q12: 0.75 m in one frame
constexpr double kCutTurnDot = 0.976;   // |q1.q2| below it: more than 25 degrees in one frame
constexpr std::size_t kKept = 64;
constexpr std::int64_t kKeptSpanMs = 1500;

std::int16_t q14(double v) { return static_cast<std::int16_t>(std::lround(std::clamp(v * kQ14, -32767.0, 32767.0))); }

std::array<double, 4> unit_quaternion(const std::array<std::int16_t, 4>& q) {
    std::array<double, 4> d{q[0] / kQ14, q[1] / kQ14, q[2] / kQ14, q[3] / kQ14};
    const double n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2] + d[3] * d[3]);
    if (n < 1e-9) return {1, 0, 0, 0};
    for (double& c : d) c /= n;
    return d;
}

double dot(const std::array<double, 4>& a, const std::array<double, 4>& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
}

void matrix_of(const std::array<double, 4>& q, std::array<double, 9>& m) {
    const double w = q[0], x = q[1], y = q[2], z = q[3];
    m = {1 - 2 * (y * y + z * z), 2 * (x * y - w * z),     2 * (x * z + w * y),
         2 * (x * y + w * z),     1 - 2 * (x * x + z * z), 2 * (y * z - w * x),
         2 * (x * z - w * y),     2 * (y * z + w * x),     1 - 2 * (x * x + y * y)};
}

}  // namespace

SharedView quantize_view(const ViewFrame& frame) {
    const std::array<double, 9>& a = frame.rotation;
    double w, x, y, z;
    const double trace = a[0] + a[4] + a[8];
    if (trace > 0) {
        const double s = std::sqrt(trace + 1.0) * 2;
        w = 0.25 * s;
        x = (a[7] - a[5]) / s;
        y = (a[2] - a[6]) / s;
        z = (a[3] - a[1]) / s;
    } else if (a[0] > a[4] && a[0] > a[8]) {
        const double s = std::sqrt(1.0 + a[0] - a[4] - a[8]) * 2;
        w = (a[7] - a[5]) / s;
        x = 0.25 * s;
        y = (a[1] + a[3]) / s;
        z = (a[2] + a[6]) / s;
    } else if (a[4] > a[8]) {
        const double s = std::sqrt(1.0 + a[4] - a[0] - a[8]) * 2;
        w = (a[2] - a[6]) / s;
        x = (a[1] + a[3]) / s;
        y = 0.25 * s;
        z = (a[5] + a[7]) / s;
    } else {
        const double s = std::sqrt(1.0 + a[8] - a[0] - a[4]) * 2;
        w = (a[3] - a[1]) / s;
        x = (a[2] + a[6]) / s;
        y = (a[5] + a[7]) / s;
        z = 0.25 * s;
    }
    const double n = std::sqrt(w * w + x * x + y * y + z * z);
    // q and -q are one rotation: w is kept positive so equal views quantize alike.
    const double sign = (w < 0 ? -1.0 : 1.0) / (n > 1e-9 ? n : 1.0);
    SharedView v;
    v.rotation = {q14(w * sign), q14(x * sign), q14(y * sign), q14(z * sign)};
    for (int i = 0; i < 3; ++i) {
        v.eye[static_cast<std::size_t>(i)] = static_cast<std::int32_t>(
            std::llround(std::clamp(frame.eye[static_cast<std::size_t>(i)], -2147483647.0, 2147483647.0)));
    }
    v.projection = static_cast<std::int16_t>(std::lround(std::clamp(frame.projection, 0.0, 32767.0)));
    v.mode = frame.mode;
    return v;
}

ViewFrame frame_of(const SharedView& view) {
    ViewFrame f;
    matrix_of(unit_quaternion(view.rotation), f.rotation);
    for (int i = 0; i < 3; ++i) f.eye[static_cast<std::size_t>(i)] = view.eye[static_cast<std::size_t>(i)];
    f.projection = view.projection;
    f.mode = view.mode;
    return f;
}

bool view_cut(const SharedView& before, const SharedView& after) {
    if ((before.mode & ~view_mode::kHeadHidden) != (after.mode & ~view_mode::kHeadHidden)) return true;
    std::int64_t d2 = 0;
    for (int i = 0; i < 3; ++i) {
        const std::int64_t d =
            std::int64_t{after.eye[static_cast<std::size_t>(i)]} - before.eye[static_cast<std::size_t>(i)];
        d2 += d * d;
    }
    if (d2 > kCutEye * kCutEye) return true;
    if (std::fabs(dot(unit_quaternion(before.rotation), unit_quaternion(after.rotation))) < kCutTurnDot) return true;
    const int h = std::max<int>(before.projection, 1);
    return std::abs(after.projection - before.projection) * 8 > h;
}

bool ViewSender::moved(const SharedView& view) const {
    if (view.mode != last_sent_.mode || view.projection != last_sent_.projection) return true;
    for (std::size_t i = 0; i < 3; ++i) {
        if (std::abs(std::int64_t{view.eye[i]} - last_sent_.eye[i]) > kMoveEye) return true;
    }
    // q and -q are one rotation.
    int same = 0, flipped = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        same = std::max(same, std::abs(view.rotation[i] - last_sent_.rotation[i]));
        flipped = std::max(flipped, std::abs(view.rotation[i] + last_sent_.rotation[i]));
    }
    return std::min(same, flipped) > kMoveTurn;
}

ViewSender::Send ViewSender::frame(const SharedView& view, std::uint64_t now_ms) {
    const bool cut = !have_ || view_cut(last_frame_, view);
    last_frame_ = view;
    have_ = true;
    if (cut) {
        last_sent_ = view;
        last_sent_ms_ = now_ms;
        return Send::Cut;
    }
    if (now_ms - last_sent_ms_ < kIntervalMs) return Send::Nothing;
    if (!moved(view) && now_ms - last_sent_ms_ < kKeepAliveMs) return Send::Nothing;
    last_sent_ = view;
    last_sent_ms_ = now_ms;
    return Send::Pose;
}

void ViewTrack::clear() {
    samples_.clear();
    have_clock_ = false;
}

void ViewTrack::push(const ViewSample& sample, std::uint64_t now_ms) {
    std::int64_t at;
    if (!have_clock_) {
        at = sample.at_ms;
        unwrapped_ = at;
        last_raw_ = sample.at_ms;
    } else {
        // A late view (the other channel, a lost one before it) may be older than the newest: signed distance.
        at = unwrapped_ + static_cast<std::int32_t>(sample.at_ms - last_raw_);
        if (at > unwrapped_) {
            unwrapped_ = at;
            last_raw_ = sample.at_ms;
        }
    }
    const std::int64_t gap = static_cast<std::int64_t>(now_ms) - at;
    if (!have_clock_ || gap < offset_) {
        offset_ = gap;
    } else {
        offset_ = std::min(gap, offset_ + static_cast<std::int64_t>(now_ms - offset_ms_) / 50);
    }
    offset_ms_ = now_ms;
    have_clock_ = true;

    auto it = std::find_if(samples_.begin(), samples_.end(), [&](const Kept& k) { return k.at >= at; });
    if (it != samples_.end() && it->at == at) {
        // The same view twice (directly and through the host): a cut stays a cut.
        it->cut = it->cut || sample.cut;
        return;
    }
    // The sender sends nothing while its view stands still: the view it held until just before this one moved is
    // its last one, not a slow sweep from long ago.
    if (it == samples_.end() && !samples_.empty() && !sample.cut &&
        at - samples_.back().at > 2 * static_cast<std::int64_t>(ViewSender::kIntervalMs)) {
        Kept held = samples_.back();
        held.at = at - static_cast<std::int64_t>(ViewSender::kIntervalMs);
        held.cut = false;
        samples_.push_back(held);
        it = samples_.end();
    }
    samples_.insert(it, Kept{at, sample.cut, sample.view});
    const std::int64_t oldest = unwrapped_ - kKeptSpanMs;
    while (samples_.size() > kKept || (samples_.size() > 2 && samples_[1].at < oldest)) samples_.pop_front();
}

bool ViewTrack::sample(std::uint64_t now_ms, ViewFrame& out) const {
    if (samples_.empty()) return false;
    const double t = static_cast<double>(static_cast<std::int64_t>(now_ms) - offset_ - kDelayMs);
    auto b =
        std::find_if(samples_.begin(), samples_.end(), [&](const Kept& k) { return static_cast<double>(k.at) > t; });
    if (b == samples_.end()) {
        out = frame_of(samples_.back().view);
        return true;
    }
    if (b == samples_.begin()) {
        out = frame_of(b->view);
        return true;
    }
    const Kept& a = *(b - 1);
    // A cut is not swept across: the view before it holds until its moment.
    if (b->cut) {
        out = frame_of(a.view);
        return true;
    }
    const double f = std::clamp((t - static_cast<double>(a.at)) / static_cast<double>(b->at - a.at), 0.0, 1.0);
    std::array<double, 4> qa = unit_quaternion(a.view.rotation), qb = unit_quaternion(b->view.rotation);
    if (dot(qa, qb) < 0) {
        for (double& c : qb) c = -c;
    }
    // Normalised linear blend: the views are close (a cut is never blended), where it equals the slerp closely.
    std::array<double, 4> q;
    double n = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        q[i] = qa[i] + (qb[i] - qa[i]) * f;
        n += q[i] * q[i];
    }
    n = std::sqrt(n);
    for (double& c : q) c /= n > 1e-9 ? n : 1.0;
    matrix_of(q, out.rotation);
    for (std::size_t i = 0; i < 3; ++i) out.eye[i] = a.view.eye[i] + (b->view.eye[i] - a.view.eye[i]) * f;
    out.projection = a.view.projection + (b->view.projection - a.view.projection) * f;
    out.mode = f < 0.5 ? a.view.mode : b->view.mode;
    return true;
}

}  // namespace sh::coop
