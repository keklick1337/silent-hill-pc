// The end-of-game ranking (src/engine/screens/ranking.h), worked out by hand from the specification.

#include "engine/screens/ranking.h"

#include "framework/sh_test.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace sc = sh::screens;

SH_TEST(ranking_perfect_run_scores_100) {
    sc::RankingSave s;
    s.current_ending_flags = 1;       // good+ ending: 10
    s.picked_up_items = 150;          // 150 / 15 = 10: 10
    s.save_count = 2;                 // < 3: 5
    s.continue_count = 1;             // < 2: 5
    s.play_time = 60u * 60 << 12;     // 60 minutes < 90: 10
    s.clear_count = 5;                // 10
    s.special_items = 5;              // 10
    s.shots_fired = 0;                // no shots: 10
    s.melee_kills = 200;              // 200 / 5 = 40, shooting 100 / 5 = 20 (halved): 30
    sc::Ranking r;
    r.evaluate(s);
    SH_CHECK(r.score == 100);
    SH_CHECK(r.colors.ending == 0 && r.colors.items == 0 && r.colors.save_count == 0 && r.colors.enemy_kills == 0);
    SH_CHECK(r.colors.shot_percent == 0 && r.hours == 1 && r.minutes == 0);
    const sc::RankingCarryOver c = sc::carry_over(r, 0);
    SH_CHECK(c.set_special_items && c.special_items == 16);
    SH_CHECK(c.current_ending_flags == static_cast<std::int8_t>(64 | 32));
}

SH_TEST(ranking_shot_percentages_and_text) {
    sc::RankingSave s;
    s.shots_fired = 200;
    s.close_hits = 50;   // 25%
    s.mid_hits = 30;
    s.far_hits = 10;     // mid + far = 20%
    s.long_hits = 20;    // 10%
    sc::Ranking r;
    r.evaluate(s);
    SH_CHECK(r.has_fired_shot);
    SH_CHECK(r.close_percent == 25 && r.mid_percent == 20 && r.long_percent == 10 && r.no_aim_percent == 45);
    SH_CHECK(std::strcmp(r.percent_text[0], "0.25") == 0);
    SH_CHECK(std::strcmp(r.percent_text[3], "0.45") == 0);
    // No shot next time: the percentages stay.
    s.shots_fired = 0;
    r.evaluate(s);
    SH_CHECK(!r.has_fired_shot && r.close_percent == 25);
}

SH_TEST(ranking_easy_and_distances) {
    sc::RankingSave s;
    s.difficulty = -1;
    s.save_count = 1200;  // clamped to 999
    s.walk_distance = 12345u << 12;
    sc::Ranking r;
    r.evaluate(s);
    SH_CHECK(r.save_count == 999 && r.walk_km == 12 && r.walk_m == 345);
    SH_CHECK(r.score >= 0);
}

SH_TEST(ranking_kill_counts_pack_nibbles) {
    std::uint8_t melee = 0, ranged = 0, shared = 0;
    sc::store_kill_count(melee, shared, false, 0x234);
    sc::store_kill_count(ranged, shared, true, 0x567);
    SH_CHECK(sc::kill_count(melee, shared, false) == 0x234);
    SH_CHECK(sc::kill_count(ranged, shared, true) == 0x567);
    sc::store_kill_count(melee, shared, false, 9999);
    SH_CHECK(sc::kill_count(melee, shared, false) == sc::kKillsMax);
}

SH_TEST(ranking_count_attack_rules) {
    sc::AttackCounters c;
    sc::count_attack(c, 1, true, 0x10000);  // distance capped at 0x8000
    SH_CHECK(c.shots_fired == 1 && c.mid_hits == 1 && c.mid_kill_hits == 1 && c.hit_distance_total == 0x800);
    sc::count_attack(c, 7, false, 0);
    SH_CHECK(c.other_attacks == 1 && c.melee_hits == 1 && c.melee_kill_hits == 0 && c.shots_fired == 1);
    sc::count_attack(c, 5, false, 100);  // no distance
    SH_CHECK(c.shots_fired == 2 && c.hit_distance_total == 0x800);
    c.shots_fired = 50000;
    sc::count_attack(c, 0, false, 100);  // full: nothing counted
    SH_CHECK(c.close_hits == 0);
}

namespace {
std::string ranking_file() {
    std::ifstream in(std::filesystem::path(SH_PROJECT_ROOT) / "gamedata/config/ranking.json", std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
sc::RankingSave story_run() {
    sc::RankingSave s;
    s.difficulty = 1;
    s.picked_up_items = 18;
    s.save_count = 3;
    s.continue_count = 0;
    s.play_time = 55u * 60 << 12;
    s.shots_fired = 100;
    s.close_hits = 20;
    s.mid_hits = 50;
    s.long_hits = 25;  // no aim 5%: 20 + 100 + 75 - 20 = 175 -> 10 points
    s.ranged_kills = 60;
    s.melee_kills = 4;
    return s;
}
}  // namespace

// The shipped thresholds are the game's own: parsed, they equal the built-in rule, and a run scores as before.
SH_TEST(ranking_rules_shipped_are_the_games) {
    const sh::Result<sc::RankRules> shipped = sc::RankRules::parse(ranking_file(), sc::RankRules{});
    SH_CHECK(shipped && shipped.value() == sc::RankRules{});
    const sh::Result<sc::RankRules> empty = sc::RankRules::parse("{}", sc::RankRules{});
    SH_CHECK(empty && empty.value() == sc::RankRules{});
    sc::Ranking r;
    r.evaluate(story_run(), shipped.value());
    // items 18/15 = 1, saves 3: 4, continues 0: 5, 55 min: 10, shooting 10, kills 60/5 = 12 (the larger rate
    // halved: 6) + 4/5 = 0: 6
    SH_CHECK(r.score == 1 + 4 + 5 + 10 + 10 + 6);
    SH_CHECK(!sc::RankRules::parse("{\"save_bands\": [3, 2, 1, 4, 5]}", sc::RankRules{}));
    SH_CHECK(!sc::RankRules::parse("{\"parts\": [\"luck\"]}", sc::RankRules{}));
    SH_CHECK(!sc::RankRules::parse("{\"kills_per_point\": 0}", sc::RankRules{}));
}

// A story's thresholds over the game's: the parts it leaves out do not count, the rest is scaled to 100.
SH_TEST(ranking_rules_of_a_story) {
    const sh::Result<sc::RankRules> rules = sc::RankRules::parse(
        "{\"items_for_full\": 18, \"minute_bands\": [60, 75, 90, 120, 240], \"kills_per_point\": 2, "
        "\"parts\": [\"items\", \"saves\", \"continues\", \"time\", \"shooting\", \"kills\"]}",
        sc::RankRules{});
    SH_CHECK(rules && rules.value().save_bands == sc::RankRules{}.save_bands);
    sc::Ranking r;
    r.evaluate(story_run(), rules.value());
    // items 10, saves 4, continues 5, time 10, shooting 10, kills 60/2 = 30 halved: 15 + 4/2 = 2: 56 of 70 -> 80
    SH_CHECK(r.score == 56 * 100 / 70);
    SH_CHECK(r.colors.items == 0 && r.colors.enemy_kills == 7);
    sc::RankingSave easy = story_run();
    easy.difficulty = -1;
    r.evaluate(easy, rules.value());
    SH_CHECK(r.score == 56 * 100 / 70 - 5);
}
