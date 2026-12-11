// SPDX-License-Identifier: GPL-3.0-or-later
//
// The parts of the session's voice and chat that need no device (src/features/coop/coop_comms_parts.h).
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "features/coop/coop_comms_parts.h"
#include "framework/sh_test.h"

namespace coop = sh::features::coop;

namespace {

std::vector<std::int16_t> tone(int n, double amplitude) {
    std::vector<std::int16_t> out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        out[static_cast<std::size_t>(i)] = static_cast<std::int16_t>(amplitude * std::sin(i * 0.2));
    }
    return out;
}

std::vector<std::uint8_t> bytes(std::uint8_t b) { return {b, b}; }

}  // namespace

SH_TEST(coop_voice_gate_opens_and_holds) {
    const std::vector<std::int16_t> silence(320, 0), quiet = tone(320, 50.0), loud = tone(320, 8000.0);
    SH_CHECK(coop::VoiceGate::level_db(silence) <= -90.0f);
    SH_CHECK(std::fabs(coop::VoiceGate::level_db(loud) - (20.0f * std::log10(8000.0f / std::sqrt(2.0f) / 32768.0f))) <
             1.0f);
    coop::VoiceGate g;
    g.set(-40.0f, 3);
    SH_CHECK(!g.frame(quiet));
    SH_CHECK(g.frame(loud));
    // Three quiet frames after speech still go out, the fourth does not.
    SH_CHECK(g.frame(quiet) && g.frame(quiet) && g.frame(quiet));
    SH_CHECK(!g.frame(quiet));
    SH_CHECK(g.frame(loud));
    g.close();
    SH_CHECK(!g.open());
}

SH_TEST(coop_jitter_buffer_orders_conceals_and_ends) {
    using Kind = coop::JitterBuffer::Kind;
    coop::JitterBuffer j;
    SH_CHECK(j.pop().kind == Kind::None);
    // Out of order, with a gap at 102: it waits for three, then plays in order and conceals the gap.
    j.push(101, bytes(1), false);
    SH_CHECK(j.pop().kind == Kind::None);
    j.push(100, bytes(0), false);
    j.push(103, bytes(3), false);
    coop::JitterBuffer::Out o = j.pop();
    SH_CHECK(o.kind == Kind::Packet && o.bytes == bytes(0));
    SH_CHECK(j.pop().bytes == bytes(1));
    SH_CHECK(j.recovery() == nullptr);  // nothing is lost yet
    SH_CHECK(j.pop().kind == Kind::Lost);
    // The packet after the lost one is here: the lost frame is restored from its copy.
    SH_CHECK(j.recovery() != nullptr && *j.recovery() == bytes(3));
    SH_CHECK(j.pop().bytes == bytes(3));
    SH_CHECK(j.recovery() == nullptr);
    // 102 now comes too late.
    j.push(102, bytes(2), false);
    SH_CHECK(j.late() == 1);
    // The run's last packet ends it.
    j.push(104, bytes(4), true);
    SH_CHECK(j.pop().bytes == bytes(4));
    SH_CHECK(!j.playing());
    SH_CHECK(j.pop().kind == Kind::None);

    // Across the wrap of the sequence.
    coop::JitterBuffer w;
    for (std::uint16_t s : {std::uint16_t{65534}, std::uint16_t{65535}, std::uint16_t{0}}) w.push(s, bytes(7), false);
    SH_CHECK(w.pop().kind == Kind::Packet && w.pop().kind == Kind::Packet && w.pop().kind == Kind::Packet);
    // A silent speaker: the run ends after a few losses.
    int lost = 0;
    while (w.playing() && lost < 20) {
        if (w.pop().kind == Kind::Lost) ++lost;
    }
    SH_CHECK(!w.playing() && lost == coop::JitterBuffer::kMaxLosses);

    // While the mixer still has enough, a frame not here yet is waited for, not concealed: it plays when it comes.
    coop::JitterBuffer wait;
    for (std::uint16_t s : {std::uint16_t{10}, std::uint16_t{11}, std::uint16_t{12}}) wait.push(s, bytes(1), false);
    SH_CHECK(wait.pop(false).kind == Kind::Packet && wait.pop(false).kind == Kind::Packet);
    SH_CHECK(wait.pop(false).kind == Kind::Packet);
    SH_CHECK(wait.pop(false).kind == Kind::None && wait.playing());
    wait.push(13, bytes(3), false);
    SH_CHECK(wait.late() == 0 && wait.pop(false).bytes == bytes(3));
    // When the mixer is about to run dry the missing frame is concealed, and it is late if it comes after.
    SH_CHECK(wait.pop(true).kind == Kind::Lost);
    wait.push(14, bytes(4), false);
    SH_CHECK(wait.late() == 1);

    // A stall: more than kMaxFrames waiting drops the oldest.
    coop::JitterBuffer stall;
    for (int i = 0; i < coop::JitterBuffer::kMaxFrames + 4; ++i) {
        stall.push(static_cast<std::uint16_t>(i), bytes(static_cast<std::uint8_t>(i)), false);
    }
    SH_CHECK(stall.queued() <= coop::JitterBuffer::kMaxFrames && stall.dropped() > 0);
}

SH_TEST(coop_resampler_keeps_the_rate) {
    coop::Resampler r(16000, 44100);
    std::vector<std::int16_t> out;
    const std::vector<std::int16_t> frame = tone(320, 10000.0);
    for (int i = 0; i < 50; ++i) r.run(frame, out);  // one second
    SH_CHECK(out.size() >= 44099 && out.size() <= 44101);
    // A constant stays constant.
    coop::Resampler flat(16000, 44100);
    std::vector<std::int16_t> level;
    flat.run(std::vector<std::int16_t>(320, 1234), level);
    flat.run(std::vector<std::int16_t>(320, 1234), level);
    bool same = true;
    for (std::size_t i = 4; i < level.size(); ++i) same = same && level[i] == 1234;
    SH_CHECK(same);
}

SH_TEST(coop_chat_text_is_cleaned) {
    SH_CHECK(coop::clean_chat_text("  hello    there  ", 120) == "hello there");
    SH_CHECK(coop::clean_chat_text("a\nb\tc\x1B[31m", 120) == "ab c[31m");
    SH_CHECK(coop::clean_chat_text("bad \xC3 byte", 120) == "bad byte");
    // The bidirectional overrides and the C1 controls go.
    SH_CHECK(coop::clean_chat_text("x\xE2\x80\xAEy\xC2\x85z", 120) == "xyz");
    // Cut between characters, never inside one.
    const std::string cyr = "\xD0\x96\xD0\x96\xD0\x96";  // three 2-byte letters
    SH_CHECK(coop::clean_chat_text(cyr, 5) == "\xD0\x96\xD0\x96");
    SH_CHECK(coop::clean_chat_text("\xF0\x9F\x94\xA6 ok", 120) == "\xF0\x9F\x94\xA6 ok");
    std::string typed = "ab\xD0\x96";
    coop::erase_last_character(typed);
    SH_CHECK(typed == "ab");
    coop::erase_last_character(typed);
    SH_CHECK(typed == "a");
    std::string empty;
    coop::erase_last_character(empty);
    SH_CHECK(empty.empty());
}

SH_TEST(coop_chat_line_edits_as_a_text_field) {
    coop::ChatEdit e(12);
    e.insert("hello world");
    SH_CHECK(e.text() == "hello world" && e.caret() == 11);
    e.move(-1, true, false);  // Ctrl+Left: to the start of "world"
    SH_CHECK(e.caret() == 6);
    e.move(1, true, true);  // Ctrl+Shift+Right selects the word
    SH_CHECK(e.selection() == "world");
    e.insert("there!!");  // typed over the selection, cut at the limit
    SH_CHECK(e.text() == "hello there!");
    e.home(false);
    e.erase_forward(false);  // Delete
    SH_CHECK(e.text() == "ello there!");
    e.end(false);
    e.home(true);  // Shift+Home from the end: the whole line
    SH_CHECK(e.selection() == "ello there!");
    e.select_all();
    e.erase_back(false);
    SH_CHECK(e.text().empty() && e.caret() == 0);
    // A paste: line breaks become one space, control characters go, letters are never cut in half.
    coop::ChatEdit p(9);
    p.insert("a\r\nb\x1B\xD0\x96\xD0\x96\xD0\x96");
    SH_CHECK(p.text() == "a b\xD0\x96\xD0\x96\xD0\x96");
    p.move(-1, false, false);
    SH_CHECK(p.caret() == 7);
    p.erase_back(false);
    SH_CHECK(p.text() == "a b\xD0\x96\xD0\x96");
    p.home(false);
    p.move(1, false, true);
    p.move(1, false, false);  // an arrow on a selection lands at its end
    SH_CHECK(p.caret() == 1 && !p.has_selection());
}

SH_TEST(coop_voice_prefs_read_back) {
    std::map<std::string, coop::VoicePrefs> p;
    p["Heather"] = {40, false};
    p["Dahlia Gillespie"] = {200, true};
    const std::string text = coop::format_voice_prefs(p);
    SH_CHECK(coop::parse_voice_prefs(text) == p);
    // Lines that do not read are left out; a volume is kept in range.
    const auto q = coop::parse_voice_prefs("x 1 Bad\n150 0 Kaufmann\n\n999 1 Loud\n");
    SH_CHECK(q.count("Bad") == 0 && q.at("Kaufmann").volume == 150);
    SH_CHECK(q.count("Loud") == 0 || q.at("Loud").volume == coop::kMaxVoiceVolume);
}
