// SPDX-License-Identifier: GPL-3.0-or-later
//
// A player's camera as a player who is out and watches him sees it (docs/coop/architecture.md, section 4): the eye
// and rotation of the view the watched game drew, its projection and what kind of view it was. The watched game
// sends it only while someone watches, a few times a second and only when it moved (ViewSender); the watcher's game
// keeps the last ones and draws a moment a little in the past between them (ViewTrack), jumping at a cut.
//
// On the wire the eye is in Q12 metres and the rotation a quaternion with Q14 components (16384 = 1).
#pragma once

#include <array>
#include <cstdint>
#include <deque>

namespace sh::coop {

// What kind of view it is: the camera style that drew it (input/camera_style.h: 0 classic, 1 third person, 2 first
// person) in the low two bits, and the flags below.
namespace view_mode {
inline constexpr std::uint8_t kStyleMask = 0x03;
inline constexpr std::uint8_t kFixedShot = 1u << 2;   // a fixed-angle shot of the room (the PC's projection centre)
inline constexpr std::uint8_t kHeadHidden = 1u << 3;  // the eye is in his head: his own head is not drawn
inline constexpr std::uint8_t kAll = 0x0F;
}  // namespace view_mode

struct SharedView {
    std::array<std::int32_t, 3> eye{};                     // Q12 world
    std::array<std::int16_t, 4> rotation{16384, 0, 0, 0};  // w, x, y, z of the eye's world rotation
    std::int16_t projection = 0;                           // the distance to the screen (the field of view)
    std::uint8_t mode = 0;
    bool operator==(const SharedView&) const = default;
};

// A view as the renderer takes it: the eye's world rotation (unit scale, row by row) and the eye (Q12 world).
struct ViewFrame {
    std::array<double, 9> rotation{1, 0, 0, 0, 1, 0, 0, 0, 1};
    std::array<double, 3> eye{};
    double projection = 0;
    std::uint8_t mode = 0;
};

SharedView quantize_view(const ViewFrame& frame);
ViewFrame frame_of(const SharedView& view);

// Whether the camera jumped between two frames (a cut to another of the room's cameras, a door, another kind of view):
// the watcher jumps with it instead of sweeping across.
bool view_cut(const SharedView& before, const SharedView& after);

// The watched game's side: once a frame, what to send of its view.
class ViewSender {
public:
    static constexpr std::uint64_t kIntervalMs = 66;     // at most about 15 a second
    static constexpr std::uint64_t kKeepAliveMs = 1000;  // a still view now and then, as the last one may be lost
    static constexpr std::int32_t kMoveEye = 8;          // Q12: 2 mm
    static constexpr std::int32_t kMoveTurn = 6;         // Q14 quaternion components: about 0.04 degrees

    // Nothing; the view at the pace above (unreliable); a cut (at once, reliably).
    enum class Send { Nothing, Pose, Cut };
    Send frame(const SharedView& view, std::uint64_t now_ms);
    // The next frame is sent as a cut (a new watcher, watching starts again).
    void restart() { have_ = false; }

private:
    bool moved(const SharedView& view) const;

    bool have_ = false;
    SharedView last_frame_;
    SharedView last_sent_;
    std::uint64_t last_sent_ms_ = 0;
};

// One view as it arrived: the sender's clock (ms, its low 32 bits) and whether it is a cut.
struct ViewSample {
    std::uint32_t at_ms = 0;
    bool cut = false;
    SharedView view;
};

// The watcher's side: the views of one watched player.
class ViewTrack {
public:
    // How far behind the sender's clock the view is drawn: a little over the sender's interval, so there is a view
    // on either side of the moment drawn while the views come in time.
    static constexpr std::int64_t kDelayMs = 110;

    void push(const ViewSample& sample, std::uint64_t now_ms);
    // The view at the moment drawn; false while none arrived.
    bool sample(std::uint64_t now_ms, ViewFrame& out) const;
    bool known() const { return !samples_.empty(); }
    void clear();

private:
    struct Kept {
        std::int64_t at = 0;  // the sender's clock, unwrapped
        bool cut = false;
        SharedView view;
    };
    std::deque<Kept> samples_;
    bool have_clock_ = false;
    std::uint32_t last_raw_ = 0;
    std::int64_t unwrapped_ = 0;
    // This game's clock minus the sender's, as low as it was seen (the fastest a view came), drifting up slowly so
    // a path that became slower is followed.
    std::int64_t offset_ = 0;
    std::uint64_t offset_ms_ = 0;
};

}  // namespace sh::coop
