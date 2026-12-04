// SPDX-License-Identifier: GPL-3.0-or-later
// Unit tests for the veil credits: the file's reader, the rows at a time and the background clips' schedule.

#include "engine/screens/credits_veil.h"

#include <cmath>

#include "framework/sh_test.h"

namespace {
namespace sc = sh::screens;

bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) < eps; }

sc::VeilCreditsData plain(std::size_t lines) {
    sc::VeilCreditsData d;
    d.duration = 10.0f;
    d.line_height = 0.1f;
    d.spacing = 2.0f;
    d.edge = 0.2f;
    d.sway = 0.0f;
    d.breath = 0.0f;
    for (std::size_t i = 0; i < lines; i++) {
        d.lines.push_back({"line", 1.0f, {}});
    }
    return d;
}
}  // namespace

SH_TEST(screens_credits_veil_reads_file) {
    const auto r = sc::parse_veil_credits(R"({
        "description": "x", "font": "font/A.ttf", "duration": 120, "end_clear": 3, "line_height": 0.04,
        "spacing": 1.5, "tracking": 0.1, "edge": 0.3, "color": [1, 2, 3], "backdrop": false, "shadow": 0.25,
        "drift": {"sway": 0.01, "sway_period": 9, "breath": 0.2, "breath_period": 5},
        "veil": {"color": [4, 5, 6], "strength": 0.5, "period": 30},
        "background": {"shuffle": true, "lead": 4, "gap": 1.5, "dim": 0.4},
        "backgrounds": [{"movie": "XA/M1_03500", "from": 2, "to": 6, "fade_in": 1, "fade_out": 2},
                        {"movie": "XA/M9_01730", "tail": true}],
        "lines": ["One", "", {"text": "Two", "size": 2, "color": [9, 8, 7]}]
    })");
    SH_CHECK(static_cast<bool>(r));
    const sc::VeilCreditsData& d = r.value();
    SH_CHECK(d.font == "font/A.ttf" && d.duration == 120.0f && d.end_clear == 3.0f && !d.backdrop);
    SH_CHECK(d.color[2] == 3 && d.veil_color[0] == 4 && near(d.veil_strength, 0.5f) && near(d.sway, 0.01f));
    SH_CHECK(near(d.shadow, 0.25f) && d.shuffle && near(d.lead, 4.0f) && near(d.gap, 1.5f) && near(d.dim, 0.4f));
    SH_CHECK(d.lines.size() == 3 && d.lines[1].text.empty() && d.lines[2].size == 2.0f);
    SH_CHECK(d.lines[2].color && (*d.lines[2].color)[0] == 9 && !d.lines[0].color);
    SH_CHECK(d.backgrounds.size() == 2 && d.backgrounds[0].to == 6.0f && !d.backgrounds[0].tail);
    // A part without "to" runs to the movie's end: the file's reader fills it in.
    SH_CHECK(d.backgrounds[1].tail && d.backgrounds[1].to == 0.0f && d.backgrounds[1].from == 0.0f);
    SH_CHECK(near(sc::veil_content_height(d), 0.04f * 1.5f * 4.0f));

    SH_CHECK(!sc::parse_veil_credits(R"({"lines": [], "speed": 1})"));
    SH_CHECK(!sc::parse_veil_credits(R"({"duration": 5})"));
    SH_CHECK(!sc::parse_veil_credits(R"({"lines": [3]})"));
    SH_CHECK(!sc::parse_veil_credits(R"({"lines": [], "backgrounds": [{"movie": "a", "from": 4, "to": 4}]})"));
    SH_CHECK(!sc::parse_veil_credits(R"({"lines": [], "backgrounds": [{"movie": "a", "at": 4}]})"));
    // Only "lines" is required; without a duration and backgrounds a roll takes 90 s.
    const auto plain_file = sc::parse_veil_credits(R"({"lines": ["a"]})");
    SH_CHECK(static_cast<bool>(plain_file) && plain_file.value().duration == 0.0f);
    SH_CHECK(near(sc::veil_duration(plain_file.value(), {}), 90.0f));
}

SH_TEST(screens_credits_veil_rows_rise_and_fade) {
    const sc::VeilCreditsData d = plain(3);  // 0.6 of the picture: the roll moves 1.6 heights in 10 s
    SH_CHECK(sc::layout_veil(d, 0.0f, 10.0f).empty());  // the first line is at the bottom edge, unseen
    SH_CHECK(sc::layout_veil(d, 10.0f, 10.0f).empty());
    SH_CHECK(sc::layout_veil(d, -1.0f, 10.0f).empty() && sc::layout_veil(d, 11.0f, 10.0f).empty());

    const auto mid = sc::layout_veil(d, 5.0f, 10.0f);  // scrolled 0.8: tops at 0.2, 0.4, 0.6
    SH_CHECK(mid.size() == 3);
    SH_CHECK(near(mid[0].y_top, 0.2f) && near(mid[1].y_top, 0.4f) && near(mid[2].y_top, 0.6f));
    SH_CHECK(near(mid[0].height, 0.1f) && near(mid[0].x_offset, 0.0f));
    // Full between the bands, soft inside them, and softer nearer the edge.
    SH_CHECK(near(mid[1].alpha_top, 1.0f) && near(mid[1].alpha_bottom, 1.0f));
    SH_CHECK(near(mid[0].alpha_top, 1.0f) && near(mid[2].alpha_bottom, 1.0f));
    const auto early = sc::layout_veil(d, 1.0f, 10.0f);  // scrolled 0.16: the first line's top at 0.84
    SH_CHECK(early.size() == 1 && near(early[0].y_top, 0.84f));
    SH_CHECK(early[0].alpha_top > 0.0f && early[0].alpha_top < 1.0f && early[0].alpha_bottom < early[0].alpha_top);

    // The same roll over another time moves at another pace.
    const auto slow = sc::layout_veil(d, 10.0f, 20.0f);
    SH_CHECK(slow.size() == 3 && near(slow[0].y_top, 0.2f));

    // Drift: a line sways within its bound and dims by at most the breath.
    sc::VeilCreditsData drift = plain(3);
    drift.sway = 0.02f;
    drift.breath = 0.25f;
    bool moved = false;
    for (float t = 4.0f; t < 6.0f; t += 0.1f) {
        for (const sc::VeilRow& row : sc::layout_veil(drift, t, 10.0f)) {
            SH_CHECK(std::fabs(row.x_offset) <= 0.02f + 1e-5f);
            SH_CHECK(row.alpha_top <= 1.0f && row.alpha_top >= 0.0f);
            moved = moved || std::fabs(row.x_offset) > 0.001f;
        }
    }
    SH_CHECK(moved);
    const auto rows = sc::layout_veil(drift, 5.0f, 10.0f);
    SH_CHECK(rows.size() == 3 && rows[1].alpha_top >= 0.75f - 1e-4f);
    SH_CHECK(!near(rows[0].x_offset, rows[1].x_offset));  // each on its own phase
}

SH_TEST(screens_credits_veil_background_clips) {
    sc::VeilCreditsData d = plain(1);
    d.duration = 0.0f;
    d.backgrounds.push_back({"A", 10.0f, 14.0f, 1.0f, 2.0f, false});
    d.backgrounds.push_back({"T1", 0.0f, 3.0f, 0.0f, 0.0f, true});
    d.backgrounds.push_back({"B", 5.0f, 6.0f, 0.0f, 0.0f, false});
    d.backgrounds.push_back({"T2", 2.0f, 4.0f, 0.0f, 0.0f, true});
    d.backgrounds.push_back({"unread", 0.0f, 0.0f, 0.0f, 0.0f, false});  // no end filled in: left out

    // In the file's order: the plain ones, then the tail; one after another.
    auto slots = sc::schedule_veil_clips(d, 1);
    SH_CHECK(slots.size() == 4 && slots[0].clip == 0 && slots[1].clip == 2 && slots[2].clip == 1 && slots[3].clip == 3);
    SH_CHECK(near(slots[0].start, 0.0f) && near(slots[1].start, 4.0f) && near(slots[2].start, 5.0f) &&
             near(slots[3].start, 8.0f));
    SH_CHECK(near(sc::veil_duration(d, slots), 10.0f));
    auto c = sc::veil_clip_at(d, slots, 0.0f);
    SH_CHECK(c && c->clip == 0 && near(c->movie_time, 10.0f) && near(c->alpha, 0.0f));
    c = sc::veil_clip_at(d, slots, 0.5f);
    SH_CHECK(c && near(c->alpha, 0.5f) && near(c->movie_time, 10.5f));
    c = sc::veil_clip_at(d, slots, 1.5f);
    SH_CHECK(c && near(c->alpha, 1.0f));
    c = sc::veil_clip_at(d, slots, 3.0f);
    SH_CHECK(c && near(c->alpha, 0.5f));
    c = sc::veil_clip_at(d, slots, 4.5f);
    SH_CHECK(c && c->clip == 2 && near(c->alpha, 1.0f) && near(c->movie_time, 5.5f));
    c = sc::veil_clip_at(d, slots, 9.0f);
    SH_CHECK(c && c->clip == 3 && near(c->movie_time, 3.0f));
    SH_CHECK(!sc::veil_clip_at(d, slots, 10.0f) && !sc::veil_clip_at(d, slots, -1.0f));

    // A lead before the first and a gap between two: black there.
    d.lead = 2.0f;
    d.gap = 0.5f;
    slots = sc::schedule_veil_clips(d, 1);
    SH_CHECK(near(slots[0].start, 2.0f) && near(slots[1].start, 6.5f) && near(slots[3].start, 11.5f));
    SH_CHECK(!sc::veil_clip_at(d, slots, 1.0f) && !sc::veil_clip_at(d, slots, 6.2f));
    SH_CHECK(near(sc::veil_duration(d, slots), 13.5f));
    d.duration = 30.0f;
    SH_CHECK(near(sc::veil_duration(d, slots), 30.0f));

    // Shuffled: the plain ones in an order of the seed, the same for the same seed, the tail where it was.
    sc::VeilCreditsData many = plain(1);
    many.shuffle = true;
    for (int i = 0; i < 7; i++) {
        many.backgrounds.push_back({"S", static_cast<float>(i), static_cast<float>(i) + 1.0f, 0.0f, 0.0f, false});
    }
    many.backgrounds.push_back({"T1", 0.0f, 3.0f, 0.0f, 0.0f, true});
    many.backgrounds.push_back({"T2", 0.0f, 2.0f, 0.0f, 0.0f, true});
    const auto one = sc::schedule_veil_clips(many, 12345);
    const auto same = sc::schedule_veil_clips(many, 12345);
    bool differs = false;
    for (std::uint32_t seed = 1; seed < 20 && !differs; seed++) {
        const auto other = sc::schedule_veil_clips(many, seed);
        for (std::size_t i = 0; i < 7; i++) {
            differs = differs || other[i].clip != one[i].clip;
        }
    }
    SH_CHECK(differs);
    unsigned seen = 0;
    for (std::size_t i = 0; i < 9; i++) {
        SH_CHECK(one[i].clip == same[i].clip && near(one[i].start, static_cast<float>(i < 8 ? i : 10)));
        seen |= 1u << one[i].clip;
    }
    SH_CHECK(seen == 0x1FF && one[7].clip == 7 && one[8].clip == 8);
}

SH_TEST(screens_credits_veil_roll_state) {
    sc::VeilCredits roll;
    std::string error;
    SH_CHECK(!roll.start("menu/credits.json", 0.0f, error) && !error.empty() && !roll.running());
    roll.set_loader([](const std::string& file) {
        if (file != "menu/credits.json") {
            return sh::Result<sc::VeilCreditsData>::fail("no file");
        }
        return sh::Result<sc::VeilCreditsData>::ok(plain(2));
    });
    SH_CHECK(!roll.start("other.json", 0.0f, error) && error == "no file");
    SH_CHECK(near(roll.progress(), 1.0f));
    SH_CHECK(roll.start("menu/credits.json", 0.0f, error) && roll.running() && near(roll.duration(), 10.0f));
    const std::uint32_t first = roll.generation();
    roll.advance(2.5f);
    SH_CHECK(near(roll.progress(), 0.25f));
    // A bad file leaves the running roll alone; a good one replaces it, here over its own time.
    SH_CHECK(!roll.start("other.json", 0.0f, error) && roll.running() && near(roll.time(), 2.5f));
    SH_CHECK(roll.start("menu/credits.json", 4.0f, error) && roll.generation() != first && near(roll.time(), 0.0f));
    roll.advance(3.0f);
    SH_CHECK(roll.running());
    roll.advance(1.5f);
    SH_CHECK(!roll.running() && near(roll.progress(), 1.0f));
    SH_CHECK(roll.start("menu/credits.json", 0.0f, error));
    roll.stop();
    SH_CHECK(!roll.running());
}
