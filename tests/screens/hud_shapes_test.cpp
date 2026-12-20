// SPDX-License-Identifier: GPL-3.0-or-later
// The game-free parts of the engine's own screens in src/ui: the crosshair's shapes and when it shows
// (ui/hud/crosshair.h), the title style a disc can show (ui/screens/title_style.h), the frames of the boot
// warning (ui/screens/boot_warning.h) and the pause menu's save rule (ui/pause/pause_menu.h).

#include "ui/hud/crosshair.h"
#include "ui/pause/pause_menu.h"
#include "ui/screens/boot_warning.h"
#include "ui/screens/title_style.h"

#include "framework/sh_test.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace sh::ui;

// The pixels the rectangles cover: colour 2, outline 1; false when two rectangles share a pixel.
bool paint(const std::vector<CrosshairRect>& rects, std::map<std::pair<int, int>, int>& out) {
    for (const CrosshairRect& r : rects) {
        for (int y = r.y; y < r.y + r.h; ++y) {
            for (int x = r.x; x < r.x + r.w; ++x) {
                if (!out.emplace(std::pair{x, y}, r.outline ? 1 : 2).second) return false;
            }
        }
    }
    return true;
}

int count(const std::map<std::pair<int, int>, int>& px, int kind) {
    int n = 0;
    for (const auto& [at, k] : px) n += k == kind ? 1 : 0;
    return n;
}

int at(const std::map<std::pair<int, int>, int>& px, int x, int y) {
    const auto it = px.find({x, y});
    return it == px.end() ? 0 : it->second;
}

// The darkness of every frame of a warning ("-" for a frame without darkening), `skip_at` the frame a skip
// is held on (-1: never).
std::string frames_of(WarningSequence w, int skip_at = -1) {
    std::string out;
    for (int frame = 0; !w.done() && frame < 1000; frame++) {
        if (!out.empty()) {
            out += ' ';
        }
        out += w.darkened() ? std::to_string(w.darkness()) : "-";
        if (w.final_frame()) {
            out += '!';
        }
        w.advance(frame == skip_at);
    }
    return out;
}

}  // namespace

SH_TEST(crosshair_default_at_1080_lines) {
    // A unit is 2.25 pixels: lines 2 thick and 11 long, 4 pixels clear of the middle square, a 1 pixel outline.
    const CrosshairLook look;
    const CrosshairPixels p = crosshair_pixels(look, 1080.0f, 0.0f);
    SH_CHECK(p.thickness == 2 && p.length == 11 && p.gap == 4 && p.outline == 1);
    std::map<std::pair<int, int>, int> px;
    SH_CHECK(paint(crosshair_rects(look, 960.0f, 540.0f, 1080.0f, 0.0f), px));
    SH_CHECK(count(px, 2) == 4 * 11 * 2 && count(px, 1) == 4 * (13 * 4 - 11 * 2));
    // The middle square is 959..960 x 539..540: the lines start 4 pixels from it on every side, alike.
    SH_CHECK(at(px, 965, 539) == 2 && at(px, 975, 540) == 2 && at(px, 964, 539) == 1 && at(px, 976, 539) == 1);
    SH_CHECK(at(px, 954, 539) == 2 && at(px, 944, 540) == 2 && at(px, 955, 539) == 1);
    SH_CHECK(at(px, 959, 534) == 2 && at(px, 960, 524) == 2 && at(px, 959, 545) == 2 && at(px, 960, 555) == 2);
    SH_CHECK(at(px, 959, 539) == 0 && at(px, 960, 540) == 0);
}

SH_TEST(crosshair_scales_with_the_picture) {
    const CrosshairLook look;
    const CrosshairPixels p4k = crosshair_pixels(look, 2160.0f, 0.0f);
    SH_CHECK(p4k.thickness == 5 && p4k.length == 23 && p4k.outline == 2);
    const CrosshairPixels small = crosshair_pixels(look, 480.0f, 0.0f);
    SH_CHECK(small.thickness == 1 && small.length == 5 && small.outline == 1);
    // A line is never thinner than a pixel, a gap never wider open than the middle.
    CrosshairLook thin;
    thin.thickness = 0.5f;
    thin.gap = -20.0f;
    const CrosshairPixels t = crosshair_pixels(thin, 480.0f, 0.0f);
    SH_CHECK(t.thickness == 1 && t.gap == -1);
}

SH_TEST(crosshair_pieces) {
    CrosshairLook look;
    look.dot = true;
    look.t_style = true;
    look.outline = false;
    std::map<std::pair<int, int>, int> px;
    SH_CHECK(paint(crosshair_rects(look, 960.0f, 540.0f, 1080.0f, 0.0f), px));
    SH_CHECK(count(px, 1) == 0 && count(px, 2) == 3 * 11 * 2 + 4);
    SH_CHECK(at(px, 959, 539) == 2 && at(px, 959, 534) == 0 && at(px, 959, 545) == 2);
    // No lines: the dot alone; nothing at all without it.
    look.size = 0.0f;
    SH_CHECK(crosshair_rects(look, 960.0f, 540.0f, 1080.0f, 0.0f).size() == 1);
    look.dot = false;
    SH_CHECK(crosshair_rects(look, 960.0f, 540.0f, 1080.0f, 0.0f).empty());
}

SH_TEST(crosshair_closed_gap_has_no_overlap) {
    // The lines meet over the middle: a translucent crosshair must not be darker where they cross.
    CrosshairLook look;
    look.gap = -5.0f;
    look.dot = true;
    std::map<std::pair<int, int>, int> px;
    SH_CHECK(paint(crosshair_rects(look, 960.0f, 540.0f, 1080.0f, 0.0f), px));
    SH_CHECK(at(px, 959, 539) == 2 && at(px, 960, 540) == 2 && at(px, 958, 539) == 2 && at(px, 959, 538) == 2);
    SH_CHECK(at(px, 958, 538) == 1);  // the outline fills the corners between the arms
}

SH_TEST(crosshair_dynamic_opens) {
    CrosshairLook look;
    SH_CHECK(crosshair_pixels(look, 1080.0f, 4.0f).gap == crosshair_pixels(look, 1080.0f, 0.0f).gap);
    look.dynamic = true;
    SH_CHECK(crosshair_pixels(look, 1080.0f, 4.0f).gap == 8);
    SH_CHECK(crosshair_pixels(look, 1080.0f, 100.0f).gap == crosshair_pixels(look, 1080.0f, kCrosshairMaxSpread).gap);

    CrosshairSpread s;
    SH_CHECK(s.update(0.0f, false, 0.03f) == 0.0f);
    SH_CHECK(s.update(0.0f, true, 0.0f) == CrosshairSpread::kShot);  // a shot opens it at once
    for (int i = 0; i < 30; ++i) s.update(0.0f, false, 1.0f / 30.0f);
    SH_CHECK(s.shown == 0.0f);  // and it closes within a second
    for (int i = 0; i < 30; ++i) s.update(8.0f, false, 1.0f / 30.0f);
    SH_CHECK(s.shown == CrosshairSpread::kRun);
    SH_CHECK(s.update(8.0f, true, 0.0f) == kCrosshairMaxSpread);
}

SH_TEST(crosshair_colours) {
    SH_CHECK(crosshair_preset(CrosshairColor::White).r == 255 && crosshair_preset(CrosshairColor::Green).g == 250);
    SH_CHECK(crosshair_preset(CrosshairColor::Red).r == 250 && crosshair_preset(CrosshairColor::Red).g == 50);
}

SH_TEST(crosshair_shows_when_it_should) {
    CrosshairView v;
    SH_CHECK(!crosshair_visible(v));
    v.enabled = v.aimed_camera = v.in_play = true;
    SH_CHECK(crosshair_visible(v));  // shown whenever it is on: the weapon need not be raised
    v.only_while_aiming = true;
    SH_CHECK(!crosshair_visible(v));
    v.aiming = true;
    SH_CHECK(crosshair_visible(v));
    v.hide_without_gun = true;
    SH_CHECK(!crosshair_visible(v));
    v.gun_in_hand = true;
    SH_CHECK(crosshair_visible(v));
    v.in_play = false;  // a cutscene, a menu, the map
    SH_CHECK(!crosshair_visible(v));
    v.in_play = true;
    v.aimed_camera = false;  // the classic camera
    SH_CHECK(!crosshair_visible(v));
    v.aimed_camera = true;
    v.enabled = false;
    SH_CHECK(!crosshair_visible(v));
}

SH_TEST(title_style_shown_and_named) {
    SH_CHECK(shown_title_style(kTitleStyleJapanese) == kTitleStyleJapanese);
    SH_CHECK(shown_title_style(kTitleStyleUs) == kTitleStyleUs && shown_title_style(kTitleStyleAuto) == kTitleStyleUs);
    SH_CHECK(shown_title_style(3) == kTitleStyleUs && shown_title_style(-7) == kTitleStyleUs);

    SH_CHECK(std::string(title_style_name(kTitleStyleUs)) == "us");
    SH_CHECK(std::string(title_style_name(kTitleStyleJapanese)) == "japanese");
    SH_CHECK(std::string(title_style_name(kTitleStyleAuto)) == "auto" && std::string(title_style_name(9)) == "auto");
}

SH_TEST(boot_warning_frames) {
    // Step 100, held 2 frames, 1 black frame: in from black, the bare picture, out to black, black, the last.
    SH_CHECK(frames_of(WarningSequence(100, 2, 1)) == "255 155 55 - - 0 100 200 255 255!");
    // The shipped timing: 32 frames in, 180 held, 32 out, 3 black and the last.
    const std::string shipped = frames_of(WarningSequence(8, 180, 3));
    SH_CHECK(shipped.substr(0, 11) == "255 247 239" && shipped.substr(shipped.size() - 20) == "248 255 255 255 255!");
    int held = 0;
    for (const char c : shipped) {
        held += c == '-' ? 1 : 0;
    }
    SH_CHECK(held == 180);

    // No hold, no black frames.
    SH_CHECK(frames_of(WarningSequence(128, 0, 0)) == "255 127 0 128 255!");
    // A step that lands on 0 shows the bare picture on that fade frame too.
    SH_CHECK(frames_of(WarningSequence(255, 1, 0)) == "255 0 - 0 255!");
}

SH_TEST(boot_warning_skip) {
    // Held on the first frame, all black still: no picture is shown at all.
    SH_CHECK(frames_of(WarningSequence(100, 2, 1), 0) == "255 255 255!");
    // During the fade in: the fade out goes on from that darkness instead of showing the full picture first.
    SH_CHECK(frames_of(WarningSequence(100, 2, 1), 1) == "255 155 155 255 255!");
    SH_CHECK(frames_of(WarningSequence(100, 2, 1), 2) == "255 155 55 55 155 255 255!");
    // While held: the rest of the hold is left out.
    SH_CHECK(frames_of(WarningSequence(100, 5, 1), 3) == "255 155 55 - 0 100 200 255 255!");
    // Once it fades out it runs to its end.
    SH_CHECK(frames_of(WarningSequence(100, 2, 1), 6) == frames_of(WarningSequence(100, 2, 1)));
    const WarningSequence start(100, 2, 1);
    SH_CHECK(start.skippable() && start.darkened() && !start.final_frame() && !start.done());
}

SH_TEST(pause_menu_save_rule) {
    SH_CHECK(save_block(false, true, false) == SaveBlock::None && save_block(false, false, true) == SaveBlock::None);
    // Back brought the menu up and neither option allows saving here: only at the notebooks, as in the original.
    SH_CHECK(save_block(false, false, false) == SaveBlock::SavePointsOnly);
    SH_CHECK(save_block(true, true, true) == SaveBlock::BossFight && save_block(true, false, false) == SaveBlock::BossFight);
    SH_CHECK(save_allowed(SaveBlock::None) && !save_allowed(SaveBlock::BossFight) && !save_allowed(SaveBlock::SavePointsOnly));
    SH_CHECK(save_block_notice(SaveBlock::None) == nullptr);
    SH_CHECK(std::string(save_block_notice(SaveBlock::BossFight)).find("boss") != std::string::npos);
    SH_CHECK(std::string(save_block_notice(SaveBlock::SavePointsOnly)).find("notebook") != std::string::npos);
}
