// SPDX-License-Identifier: GPL-3.0-or-later
//
// The watched player's view (src/engine/coop/shared_view.h): its quantisation, what the watched game sends and when,
// and the watcher's blend between the views that came.
#include <cmath>
#include <cstdint>

#include "engine/coop/shared_view.h"
#include "framework/sh_test.h"

namespace coop = sh::coop;

namespace {

// A view turned `yaw` about Y and tilted `pitch` about X (radians), at `x` Q12 along X.
coop::ViewFrame view_at(double yaw, double pitch, double x, std::uint8_t mode = 1) {
    const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    coop::ViewFrame f;
    // Ry * Rx
    f.rotation = {cy, sy * sp, sy * cp, 0, cp, -sp, -sy, cy * sp, cy * cp};
    f.eye = {x, -6553.0, 1103872.0};
    f.projection = 320;
    f.mode = mode;
    return f;
}

double rotation_error(const coop::ViewFrame& a, const coop::ViewFrame& b) {
    double e = 0;
    for (std::size_t i = 0; i < 9; ++i) e = std::fmax(e, std::fabs(a.rotation[i] - b.rotation[i]));
    return e;
}

coop::ViewSample sample(std::uint32_t at, double x, bool cut = false) {
    coop::ViewSample s;
    s.at_ms = at;
    s.cut = cut;
    s.view = coop::quantize_view(view_at(0.3, -0.1, x));
    return s;
}

}  // namespace

SH_TEST(coop_view_quantizes_and_reads_back) {
    const coop::ViewFrame f = view_at(2.5, -0.4, -409600.4);
    const coop::SharedView v = coop::quantize_view(f);
    SH_CHECK(v.rotation[0] >= 0);  // w kept positive
    const coop::ViewFrame back = coop::frame_of(v);
    SH_CHECK(rotation_error(f, back) < 2e-4);
    SH_CHECK(back.eye[0] == -409600.0 && back.eye[1] == -6553.0 && back.eye[2] == 1103872.0);
    SH_CHECK(back.projection == 320.0 && back.mode == 1);
    // A half turn (w near 0) and the identity read back too.
    SH_CHECK(rotation_error(view_at(3.14159, 0.0, 0.0),
                            coop::frame_of(coop::quantize_view(view_at(3.14159, 0.0, 0.0)))) < 2e-4);
    SH_CHECK(coop::quantize_view(view_at(0, 0, 0)).rotation == (std::array<std::int16_t, 4>{16384, 0, 0, 0}));
}

SH_TEST(coop_view_sender_paces_skips_and_cuts) {
    coop::ViewSender s;
    using Send = coop::ViewSender::Send;
    const coop::SharedView a = coop::quantize_view(view_at(0.3, 0.0, 0.0));
    SH_CHECK(s.frame(a, 1000) == Send::Cut);  // the first view is whole and reliable
    SH_CHECK(s.frame(a, 1016) == Send::Nothing);
    // Still: nothing until the keep-alive.
    SH_CHECK(s.frame(a, 1100) == Send::Nothing);
    SH_CHECK(s.frame(a, 1999) == Send::Nothing);
    SH_CHECK(s.frame(a, 2000) == Send::Pose);
    // Moving: at most every interval.
    const coop::SharedView b = coop::quantize_view(view_at(0.31, 0.0, 400.0));
    SH_CHECK(s.frame(b, 2030) == Send::Nothing);
    SH_CHECK(s.frame(b, 2066) == Send::Pose);
    // A move below the thresholds is not sent.
    const coop::SharedView c = coop::quantize_view(view_at(0.31, 0.0, 404.0));
    SH_CHECK(s.frame(c, 2140) == Send::Nothing);
    // A jump of the eye, a sharp turn, another kind of view: a cut at once.
    SH_CHECK(s.frame(coop::quantize_view(view_at(0.31, 0.0, 40000.0)), 2141) == Send::Cut);
    SH_CHECK(s.frame(coop::quantize_view(view_at(1.5, 0.0, 40000.0)), 2142) == Send::Cut);
    SH_CHECK(s.frame(coop::quantize_view(view_at(1.5, 0.0, 40000.0, 2)), 2143) == Send::Cut);
    // The head hidden or shown is no cut.
    SH_CHECK(s.frame(coop::quantize_view(view_at(1.5, 0.0, 40000.0, 2 | coop::view_mode::kHeadHidden)), 2144) ==
             Send::Nothing);
    s.restart();
    SH_CHECK(s.frame(coop::quantize_view(view_at(1.5, 0.0, 40000.0, 2)), 2145) == Send::Cut);
}

SH_TEST(coop_view_track_blends_and_jumps_at_cuts) {
    constexpr std::uint64_t kLatency = 50;
    const std::int64_t delay = coop::ViewTrack::kDelayMs;
    coop::ViewTrack t;
    coop::ViewFrame f;
    SH_CHECK(!t.sample(0, f));
    t.push(sample(0, 0.0, true), kLatency);
    t.push(sample(66, 660.0), 66 + kLatency);
    t.push(sample(133, 1330.0), 133 + kLatency);
    // Between the second and the third view.
    SH_CHECK(t.sample(100 + kLatency + delay, f));
    SH_CHECK(std::fabs(f.eye[0] - (660.0 + 670.0 * 34.0 / 67.0)) < 1.0);
    // Past the newest: the newest; before the oldest: the oldest.
    SH_CHECK(t.sample(500 + kLatency + delay, f) && f.eye[0] == 1330.0);
    SH_CHECK(t.sample(kLatency + delay - 30, f) && f.eye[0] == 0.0);
    // A cut is not swept across: the view before it holds until its moment.
    t.push(sample(160, 100000.0, true), 160 + kLatency);
    SH_CHECK(t.sample(150 + kLatency + delay, f) && f.eye[0] == 1330.0);
    SH_CHECK(t.sample(160 + kLatency + delay, f) && f.eye[0] == 100000.0);
    // A view that came late (the reliable cut after a later pose) takes its place in time.
    coop::ViewTrack late;
    late.push(sample(0, 0.0, true), 40);
    late.push(sample(100, 1000.0), 140);
    late.push(sample(66, 50000.0, true), 160);
    SH_CHECK(late.sample(66 + 40 + delay, f) && f.eye[0] == 50000.0);
}

SH_TEST(coop_view_track_holds_a_still_view) {
    const std::int64_t delay = coop::ViewTrack::kDelayMs;
    coop::ViewTrack t;
    coop::ViewFrame f;
    t.push(sample(0, 0.0, true), 20);
    // The sender sent nothing for a second (its view stood still), then it moves: no slow sweep from long ago.
    t.push(sample(1000, 660.0), 1020);
    SH_CHECK(t.sample(900 + 20 + delay, f) && f.eye[0] == 0.0);
    SH_CHECK(t.sample(967 + 20 + delay, f) && std::fabs(f.eye[0] - 330.0) < 6.0);
    // The same view twice (directly and through the host) is kept once.
    t.push(sample(1000, 660.0), 1030);
    SH_CHECK(t.sample(5000, f) && f.eye[0] == 660.0);
}

SH_TEST(coop_view_track_reads_the_senders_clock_across_its_wrap) {
    const std::int64_t delay = coop::ViewTrack::kDelayMs;
    coop::ViewTrack t;
    coop::ViewFrame f;
    t.push(sample(0xFFFFFFE0u, 0.0, true), 1000);
    t.push(sample(0x00000020u, 640.0), 1064);
    SH_CHECK(t.sample(1032 + delay, f) && std::fabs(f.eye[0] - 320.0) < 1.0);
}
