// SPDX-License-Identifier: GPL-3.0-or-later
// Credits files: the reader, the layout into roll rows and the shipped engine credits against the roll font.

#include "engine/screens/credits_roll_file.h"
#include "engine/screens/staff_roll_data.h"
#include "engine/screens/staff_roll_screen.h"

#include "framework/sh_test.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>

namespace {
namespace sc = sh::screens;

std::string read_file(const std::string& relative) {
    std::ifstream in(std::string(SH_PROJECT_ROOT) + "/" + relative, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::string upper(const std::string& key) { return "<" + key + ">"; }

// Pixel width of a text in the roll font, from the shipped advance table.
int roll_width(const sc::RollFont& font, const std::string& text) {
    int w = 0;
    for (const char c : text) {
        w += font.advance[static_cast<unsigned char>(c)];
    }
    return w;
}

// The English strings of a text file, key by key.
std::map<std::string, std::string> english(const std::string& file) {
    std::map<std::string, std::string> out;
    const std::string text = read_file("gamedata/text/en/" + file);
    // A small reader for the flat "key": "value" lines of an sh-text file.
    std::size_t p = text.find("\"strings\"");
    while ((p = text.find("\n    \"", p)) != std::string::npos) {
        const std::size_t k0 = p + 6;
        const std::size_t k1 = text.find('"', k0);
        const std::size_t v0 = text.find('"', text.find(':', k1)) + 1;
        std::string value;
        std::size_t i = v0;
        for (; text[i] != '"'; ++i) {
            if (text[i] == '\\') {
                ++i;
                value += text[i] == 'n' ? '\n' : text[i];
            } else {
                value += text[i];
            }
        }
        out[text.substr(k0, k1 - k0)] = value;
        p = i;
    }
    return out;
}

}  // namespace

SH_TEST(credits_roll_file_parses_and_checks_keys) {
    const auto f = sc::parse_credits_roll(R"({"music": "m", "length": 600, "sections": [
        {"heading": "h", "entries": ["A", {"key": "k"}, {"name": "B", "key": "r"}]}],
        "logo": ["L1", "L2"]})");
    SH_CHECK(static_cast<bool>(f));
    SH_CHECK(f.value().music == "m" && f.value().length == 600 && f.value().row_pitch == 42);
    SH_CHECK(f.value().sections.size() == 1 && f.value().sections[0].entries.size() == 3);
    SH_CHECK(f.value().sections[0].entries[2].name == "B" && f.value().sections[0].entries[2].key == "r");
    SH_CHECK(f.value().logo.size() == 2);
    SH_CHECK(f.value().music_hold == 0 && f.value().music_fade == 180);
    SH_CHECK(sc::parse_credits_roll(R"({"music_hold": 900, "music_fade": 60, "sections": [{"heading": "h"}]})")
                 .value()
                 .music_hold == 900);
    SH_CHECK(!sc::parse_credits_roll(R"({"music_fade": 0, "sections": [{"heading": "h"}]})"));
    SH_CHECK(!sc::parse_credits_roll(R"({"sections": [{"heading": "h"}], "colour": 1})"));
    SH_CHECK(!sc::parse_credits_roll(R"({"sections": []})"));
    SH_CHECK(!sc::parse_credits_roll(R"({"sections": [{}]})"));
    SH_CHECK(!sc::parse_credits_roll(R"({"sections": [{"entries": [{"role": "x"}]}]})"));
    SH_CHECK(!sc::parse_credits_roll(R"({"sections": [{"entries": [{}]}]})"));
}

// A heading, two empty rows, the entries one empty row apart (a name, its role under it), a gap after the section;
// "\n" starts a row and {version} is the engine's.
SH_TEST(credits_roll_file_layout_spaces_like_the_game) {
    sc::CreditsRollFile f;
    f.section_gap = 3;
    f.sections.push_back({"h1", {{"Name", ""}, {"Who", "role"}}});
    f.sections.push_back({"", {{"", "two\nlines {version}"}}});
    const sc::CreditsRollRows r = sc::layout_credits_roll(
        f, [](const std::string& k) { return k == "two\nlines {version}" ? k : upper(k); }, "1.2.3");
    const std::vector<std::string> want = {"<h1>", "", "", "Name", "", "Who", "<role>", "", "", "", "two",
                                           "lines 1.2.3"};
    SH_CHECK(r.rows == want);
    // Without a length the roll takes what its rows need at the pitch: (13 rows * 42 + 504) / 2.
    SH_CHECK(r.length == (13 * 42 + 504) / 2);
}

// With a length the gaps between sections grow so the rows keep the pitch over the music.
SH_TEST(credits_roll_file_layout_stretches_gaps_to_the_length) {
    sc::CreditsRollFile f;
    f.section_gap = 2;
    f.length = 1000;  // (2000 - 504) / 42 = 35 rows, one of them past the last line
    f.sections.push_back({"a", {}});
    f.sections.push_back({"b", {}});
    f.sections.push_back({"c", {}});
    const sc::CreditsRollRows r = sc::layout_credits_roll(f, upper, "");
    SH_CHECK(r.length == 1000);
    SH_CHECK(static_cast<int>(r.rows.size()) == 34);
    SH_CHECK(r.rows[0] == "<a>" && r.rows[1 + 2 + 14] == "<b>" && r.rows.back() == "<c>");
    SH_CHECK(sc::credits_rows_for_length(1000, 42) == 35);
    SH_CHECK(sc::credits_rows_for_length(200, 42) == 0);
}

// The shipped engine credits: they read, and every English row and logo line fits the 512-pixel roll display in the
// roll font (the game's own lines are at most 380 pixels wide).
SH_TEST(credits_roll_file_engine_credits_fit_the_roll) {
    const auto file = sc::parse_credits_roll(read_file("gamedata/credits/engine.json"));
    SH_CHECK(static_cast<bool>(file));
    if (!file) {
        return;
    }
    const auto roll = sc::parse_staff_roll(read_file("gamedata/menu/staff_roll.json"));
    SH_CHECK(static_cast<bool>(roll));
    if (!roll) {
        return;
    }
    const std::map<std::string, std::string> en = english("credits.json");
    bool all_keys = true;
    const sc::CreditsRollRows rows = sc::layout_credits_roll(
        file.value(),
        [&](const std::string& key) {
            const auto it = en.find(key);
            all_keys = all_keys && it != en.end();
            return it != en.end() ? it->second : key;
        },
        "10.20.30");
    SH_CHECK(all_keys);
    SH_CHECK(rows.length == file.value().length);
    SH_CHECK(rows.rows.size() > 200 && rows.rows.size() < 1024);
    SH_CHECK(rows.rows[0] == "Silent Hill PC Engine" && rows.rows[1] == "Version 10.20.30");
    for (const std::string& r : rows.rows) {
        for (const char c : r) {
            SH_CHECK(static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) < 0x7F);
        }
        SH_CHECK(roll_width(roll.value().font, r) <= 480);
    }
    for (const std::string& l : file.value().logo) {
        SH_CHECK(roll_width(roll.value().font, l) <= 480);
    }
}

// The engine's roll is read in English only (staff_roll_host.cpp): no other language carries its text, while the
// title's labels of the rolls are in every language.
SH_TEST(credits_roll_file_text_is_english_only) {
    const std::filesystem::path text = std::filesystem::path(SH_PROJECT_ROOT) / "gamedata" / "text";
    int languages = 0;
    for (const auto& dir : std::filesystem::directory_iterator(text)) {
        if (!dir.is_directory() || dir.path().filename() == "en") {
            continue;
        }
        ++languages;
        for (const auto& file : std::filesystem::recursive_directory_iterator(dir.path())) {
            if (file.is_regular_file() && file.path().extension() == ".json") {
                SH_CHECK(read_file(std::filesystem::relative(file.path(), SH_PROJECT_ROOT).generic_string())
                             .find("\"ui.credits.") == std::string::npos);
            }
        }
        SH_CHECK(read_file(std::filesystem::relative(dir.path() / "ui.json", SH_PROJECT_ROOT).generic_string())
                     .find("\"ui.title.credits.engine\"") != std::string::npos);
    }
    SH_CHECK(languages > 0);
    SH_CHECK(english("credits.json").count("ui.credits.legal") == 1);
}

namespace {

class ScreenHost final : public sc::StaffRollScreenHost {
public:
    std::filesystem::path gamedata_dir() override { return std::string(SH_PROJECT_ROOT) + "/gamedata"; }
    std::filesystem::path mods_dir() override { return std::string(SH_PROJECT_ROOT) + "/.tmp/no-mods-here"; }
    void log(bool, const std::string&) override {}
    std::int32_t sound_number(const std::string& name) override { return name == "song" ? 77 : -1; }
    void preload_stream(std::int32_t) override {}
    void play_stream(std::int32_t) override {}
    void submit(sc::RollLayer, const sh::draw2d::Command&) override {}
    std::int32_t row_count() override { return 0; }
    const std::uint8_t* row(std::int32_t) override { return nullptr; }
    const std::uint8_t* logo() override { return nullptr; }
    std::int32_t clock() override { return 0; }
    void set_clock(std::int32_t) override {}
    std::int32_t vblanks() override { return 1; }
    sc::EndingTiming ending(std::int32_t) override { return {}; }
    void preload_music(std::int32_t) override {}
    void play_music(std::int32_t) override {}
    std::int32_t music_state() override { return 0; }
    void stop_bgm() override {}
    void stop_sfx() override {}
    void stop_voice() override {}
    bool skip_pressed() override { return false; }
    void set_flat_blend_mode(std::uint32_t) override {}
    void plane_changed() override {}
    std::int32_t sin(std::int32_t) override { return 0; }
    std::int32_t cos(std::int32_t) override { return 4096; }
    std::int32_t step(int) override { return 0; }
    void set_step(int, std::int32_t) override {}
    void reset_step_timer() override {}
    bool returns_after_roll() override { return true; }
    void enter_roll_state() override {}
    void return_to_previous_state() override {}
    std::int32_t file_queue_length() override { return 0; }
    sc::Fade fade() override { return {}; }
    void set_fade(sc::Fade) override {}
    void set_fade_step(std::int32_t) override {}
    void set_background(std::uint32_t) override {}
    void save_screen() override {}
    void clear_for_roll(bool) override {}
    void set_roll_display(bool) override {}
    void set_frame_interval(std::int32_t) override {}
    void restore_screen() override {}
};

}  // namespace

// Lines of a credits file replace the game's while they are in use: centred in the roll font as the game's own lines,
// a line with letters the font lacks left to the host, the timing and music of the own roll; then the game's again.
SH_TEST(credits_roll_file_screen_uses_own_lines) {
    sc::StaffRollScreen screen;
    ScreenHost host;
    SH_CHECK(screen.use_lines({"Ab", "", "Привет"}, {"Logo", "L2"}, "song", 3000, host));
    char** lines = screen.lines();
    // {span}{back_half}Ab{/span}
    SH_CHECK(std::string(lines[0]) == std::string("\xD0\xF0" "Ab" "\xD8"));
    SH_CHECK(std::string(lines[1]).empty() && std::string(lines[2]).empty() && lines[3] == nullptr);
    SH_CHECK(screen.row_text(0) == nullptr && screen.row_text(1) == nullptr);
    SH_CHECK(screen.row_text(2) != nullptr && *screen.row_text(2) == "Привет");
    SH_CHECK(std::string(reinterpret_cast<const char*>(screen.logo())) ==
             std::string("\xD0\xF0" "Logo" "\xD8\n\n\xD0\xF0" "L2" "\xD8"));
    SH_CHECK(screen.ending_timing(sc::StaffRollScreen::kOwnRoll).start == 0);
    SH_CHECK(screen.ending_timing(sc::StaffRollScreen::kOwnRoll).length == 3000);
    SH_CHECK(screen.ending_music(sc::StaffRollScreen::kOwnRoll) == 77);
    SH_CHECK(screen.roll_width("Ab") > 0);

    screen.use_game_lines();
    SH_CHECK(screen.row_text(2) == nullptr);
    SH_CHECK(screen.ending_music(sc::StaffRollScreen::kOwnRoll) == -1);
    int n = 0;
    while (screen.lines()[n] != nullptr) {
        ++n;
    }
    SH_CHECK(n == 399);
}
