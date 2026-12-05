// The fly camera of the developer tools (src/engine/devtools/fly_camera.h): the speed ladder, the steady speed-up and
// stop, the precise mode, the look and the card toggle.

#include "engine/devtools/fly_camera.h"
#include "framework/sh_test.h"

#include <cmath>

namespace dt = sh::devtools;

namespace {

dt::FlyInput step(float seconds = 1.0f / 60.0f) {
    dt::FlyInput in;
    in.seconds = seconds;
    return in;
}

}  // namespace

SH_TEST(fly_camera_starts_still_and_level) {
    dt::FlyCamera cam;
    cam.start({4096, -8192, 12288}, 1024);  // a quarter turn: facing +X
    SH_CHECK(cam.position()[0] == 4096 && cam.position()[1] == -8192 && cam.position()[2] == 12288);
    SH_CHECK(cam.yaw() == 1024 && cam.pitch() == 0);
    SH_CHECK(cam.moving_speed() == 0.0f);
    // Five metres ahead along +X.
    SH_CHECK(std::abs(cam.look_at()[0] - (4096 + 5 * 4096)) <= 1 && std::abs(cam.look_at()[2] - 12288) <= 1);
}

SH_TEST(fly_camera_speeds_up_and_stops_at_a_steady_rate) {
    dt::FlyCamera cam;
    cam.start({0, 0, 0}, 0);
    const float top = cam.level_speed();
    dt::FlyInput in = step(0.05f);
    in.forward = 1.0f;
    cam.update(in);
    // A twentieth of a second of a 0.35 s ramp: a seventh of the top speed, not all of it.
    SH_CHECK(cam.moving_speed() > 0.1f * top && cam.moving_speed() < 0.2f * top);
    for (int i = 0; i < 20; ++i) cam.update(in);
    SH_CHECK(std::abs(cam.moving_speed() - top) < 0.01f);
    SH_CHECK(cam.position()[2] > 0 && cam.position()[0] == 0);  // straight along +Z
    dt::FlyInput stop = step(0.05f);
    cam.update(stop);
    SH_CHECK(cam.moving_speed() > 0.0f && cam.moving_speed() < top);
    for (int i = 0; i < 10; ++i) cam.update(stop);
    SH_CHECK(cam.moving_speed() == 0.0f);
}

SH_TEST(fly_camera_ladder_boost_and_precise) {
    dt::FlyCamera cam;
    cam.start({0, 0, 0}, 0);
    const int first = cam.speed_level();
    dt::FlyInput in = step();
    in.speed_steps = 2;
    cam.update(in);
    SH_CHECK(cam.speed_level() == first + 2);
    in.speed_steps = 100;
    cam.update(in);
    SH_CHECK(cam.speed_level() == dt::FlyCamera::kSpeedLevels - 1);
    in.speed_steps = -100;
    cam.update(in);
    SH_CHECK(cam.speed_level() == 0);

    // Up is world up (-Y), whatever the view.
    cam.set_speed_level(4);
    dt::FlyInput rise = step(0.1f);
    rise.up = 1.0f;
    for (int i = 0; i < 10; ++i) cam.update(rise);
    SH_CHECK(cam.position()[1] < 0 && std::abs(cam.moving_speed() - cam.level_speed()) < 0.01f);
    rise.boost = true;
    for (int i = 0; i < 10; ++i) cam.update(rise);
    SH_CHECK(std::abs(cam.moving_speed() - 3.0f * cam.level_speed()) < 0.01f && cam.boosting());
    rise.boost = false;
    rise.precise_toggle = true;
    cam.update(rise);
    rise.precise_toggle = false;
    SH_CHECK(cam.precise());
    for (int i = 0; i < 30; ++i) cam.update(rise);
    SH_CHECK(std::abs(cam.moving_speed() - 0.2f * cam.level_speed()) < 0.01f);
    // Held precise on the pad: precise while down, the toggle stays as it was.
    rise.precise_toggle = true;
    cam.update(rise);
    rise.precise_toggle = false;
    rise.precise_hold = true;
    cam.update(rise);
    SH_CHECK(cam.precise());
    rise.precise_hold = false;
    cam.update(rise);
    SH_CHECK(!cam.precise());
}

SH_TEST(fly_camera_look_and_the_card) {
    dt::FlyCamera cam;
    cam.start({0, 0, 0}, 0);
    dt::FlyInput in = step();
    in.mouse_x = 600.0f;  // 600 counts at 0.15 degrees: 90 degrees to the right
    in.mouse_y = 100.0f;  // 15 degrees down
    cam.update(in);
    SH_CHECK(std::abs(cam.exact_yaw() - 1024.0) < 0.5 && std::abs(cam.exact_pitch() - 15.0 * 4096.0 / 360.0) < 0.5);
    in.mouse_x = 0.0f;
    in.mouse_y = 10000.0f;
    cam.update(in);
    SH_CHECK(std::abs(cam.exact_pitch() - 85.0 * 4096.0 / 360.0) < 0.5);  // the tilt stops short of straight down
    in.mouse_y = 0.0f;
    in.invert_mouse_y = true;

    // In precise mode the view glides after the hand.
    cam.aim(0.0, 0.0);
    dt::FlyInput glide = step();
    glide.precise_toggle = true;
    glide.mouse_x = 200.0f;  // 200 counts at a third of the turn: 9 degrees
    cam.update(glide);
    SH_CHECK(cam.exact_yaw() > 0.0 && cam.exact_yaw() < 9.0 * 4096.0 / 360.0);
    dt::FlyInput still = step();
    for (int i = 0; i < 120; ++i) cam.update(still);
    SH_CHECK(std::abs(cam.exact_yaw() - 9.0 * 4096.0 / 360.0) < 0.5);

    SH_CHECK(!cam.panel_hidden());
    dt::FlyInput card = step();
    card.panel_toggle = true;
    cam.update(card);
    SH_CHECK(cam.panel_hidden());
    cam.update(card);
    SH_CHECK(!cam.panel_hidden());
}
