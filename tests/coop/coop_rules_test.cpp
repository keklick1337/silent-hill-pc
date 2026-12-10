// The rules of a multiplayer game (engine/coop): gamedata/config/coop.json reads, a typo is refused instead of
// ignored, map events are classified as docs/coop/rules.md says, the gathering check counts only living players, and
// a partner's body blends between the states that arrived.

#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "engine/coop/coop_rules.h"
#include "engine/coop/remote_body.h"
#include "framework/sh_test.h"

namespace coop = sh::coop;

namespace {

std::string read_text(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

}  // namespace

SH_TEST(coop_base_rules_read) {
    const std::string text = read_text(std::string(SH_PROJECT_ROOT) + "/gamedata/config/coop.json");
    SH_CHECK(!text.empty());
    const sh::Result<coop::Rules> rules = coop::parse_rules(text);
    SH_CHECK(rules);
    if (!rules) return;
    const coop::Rules& r = rules.value();
    SH_CHECK(r.max_players == 16);
    SH_CHECK(r.playable("Harry") != nullptr);
    SH_CHECK(r.playable("Cybil") != nullptr);
    SH_CHECK(r.joiner_character == "Cybil");
    SH_CHECK(r.starting_kit.size() >= 4);
    SH_CHECK(r.roles_by_group.at("health") == coop::ItemRole::Consumable);
    SH_CHECK(r.roles_by_group.at("guns") == coop::ItemRole::Weapon);
    SH_CHECK(r.roles_by_group.at("keys") == coop::ItemRole::Story);
    // Players go through doors alone; the story's own gates are in the game's Lua (sh.coop.gather).
    SH_CHECK(r.map_door.play == coop::EventPlay::Local);
    SH_CHECK(r.player_radius == 1228);  // 0.3 m truncated as Q12() is
    SH_CHECK(r.enemy_blend == 1024);
    // A shared new game starts at the cafe door on the town's streets, with the cafe's story done.
    SH_CHECK(r.start_map == "map2_s00");
    SH_CHECK(r.start_point == 1);
    SH_CHECK(!r.start_flags.empty());
    SH_CHECK(r.start_paper_maps == std::vector<std::string>{"OldTown"});  // the map Harry takes in the cafe
    SH_CHECK(r.start_spacing == 4096);
    SH_CHECK(r.friendly_fire_percent == 10);
}

SH_TEST(coop_rules_refuse_typos_and_bad_values) {
    const char* base = R"({"characters": [{"id": "Harry"}, {"id": "Cybil"}])";
    SH_CHECK(coop::parse_rules(std::string(base) + "}"));
    SH_CHECK(!coop::parse_rules(std::string(base) + R"(, "max_player": 4})"));
    SH_CHECK(!coop::parse_rules(std::string(base) + R"(, "max_players": 0})"));
    SH_CHECK(!coop::parse_rules(std::string(base) + R"(, "max_players": 17})"));
    SH_CHECK(!coop::parse_rules(std::string(base) + R"(, "roles_by_group": {"ammo": "food"}})"));
    SH_CHECK(!coop::parse_rules(std::string(base) + R"(, "events": {"map_door": {"play": "portal"}}})"));
    SH_CHECK(!coop::parse_rules(std::string(base) + R"(, "joiner_character": "Dahlia"})"));
    SH_CHECK(!coop::parse_rules(std::string(base) + R"(, "new_game": {"flags": "M0S01_CafeCutsceneDone"}})"));
    SH_CHECK(!coop::parse_rules(std::string(base) + R"(, "new_game": {"point": 300}})"));
    SH_CHECK(!coop::parse_rules(std::string(base) + R"(, "base_story_map": "map0_s01"})"));
    SH_CHECK(!coop::parse_rules(R"({"characters": []})"));
    SH_CHECK(!coop::parse_rules("{"));
    // A description and keys starting with _ are notes, never refused.
    SH_CHECK(coop::parse_rules(std::string(base) + R"(, "description": "x", "_note": 1})"));
}

SH_TEST(coop_event_rules_by_map_handler_shape_and_door) {
    coop::Rules rules;
    rules.play_by_shape["cutscene"] = coop::EventPlay::Gather;
    rules.play_by_handler["MapEvent_Special"] = coop::EventPlay::Door;
    const sh::Result<coop::MapRules> map = coop::parse_map_rules(R"({"events": {"MapEvent_Special": {"play": "local"}, "mod:Bell": {"play": "gather"}}})");
    SH_CHECK(map);
    const coop::MapRules* m = map ? &map.value() : nullptr;

    SH_CHECK(coop::event_rule(rules, m, "", "MapEvent_Special", "cutscene", true).play == coop::EventPlay::Local);
    SH_CHECK(coop::event_rule(rules, m, "mod:Bell", "", "script", false).play == coop::EventPlay::Gather);
    SH_CHECK(coop::event_rule(rules, nullptr, "", "MapEvent_Special", "cutscene", false).play == coop::EventPlay::Door);
    const coop::EventRule scene = coop::event_rule(rules, m, "", "MapEvent_Cafe", "cutscene", false);
    SH_CHECK(scene.play == coop::EventPlay::Gather);
    SH_CHECK(scene.hide_partners);
    const coop::EventRule door = coop::event_rule(rules, m, "", "", "", true);
    SH_CHECK(door.play == coop::EventPlay::Door);
    SH_CHECK(door.radius == rules.map_door.radius);
    SH_CHECK(coop::event_rule(rules, m, "", "", "script", false).play == coop::EventPlay::Local);

    SH_CHECK(!coop::parse_map_rules(R"({"events": {"MapEvent_Door": {"play": "portal"}}})"));
    SH_CHECK(!coop::parse_map_rules(R"({"events": {"12": {"play": "door"}}})"));
}

SH_TEST(coop_everyone_near_counts_the_living) {
    const std::int32_t r = 5 * 4096;
    std::vector<coop::PlayerSpot> players{{0, 0, true, true}, {3 * 4096, 3 * 4096, true, true}};
    SH_CHECK(coop::everyone_near(players, 0, 0, r));
    players.push_back({20 * 4096, 0, true, true});
    SH_CHECK(!coop::everyone_near(players, 0, 0, r));
    players.back().alive = false;  // the dead do not hold the others back
    SH_CHECK(coop::everyone_near(players, 0, 0, r));
    players.push_back({0, 0, true, false});  // alive on another map
    SH_CHECK(!coop::everyone_near(players, 0, 0, r));
}

SH_TEST(coop_bone_rotation_survives_the_wire) {
    // 90 degrees about Y in the game's Q12 matrix.
    const std::int16_t m[3][3] = {{0, 0, 4096}, {0, 4096, 0}, {-4096, 0, 0}};
    const std::array<std::int16_t, 4> q = coop::quaternion_of(m);
    SH_CHECK(q[3] >= 0);
    std::int16_t back[3][3];
    coop::matrix_of(q, back);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) SH_CHECK(back[r][c] - m[r][c] <= 2 && m[r][c] - back[r][c] <= 2);
    const std::int16_t identity[3][3] = {{4096, 0, 0}, {0, 4096, 0}, {0, 0, 4096}};
    const std::array<std::int16_t, 4> qi = coop::quaternion_of(identity);
    SH_CHECK(qi[0] == 0 && qi[1] == 0 && qi[2] == 0 && qi[3] == 16384);
}

SH_TEST(coop_remote_body_blends_between_states) {
    coop::RemoteBody body;
    coop::BodyState out;
    SH_CHECK(!body.sample(1000, 100, out));
    coop::BodyState a;
    a.at_ms = 1000;
    a.map = "map0_s01";
    a.x = 0;
    a.yaw = 4090;
    coop::BodyState b = a;
    b.at_ms = 1100;
    b.x = 4096;
    b.yaw = 10;  // across the wrap: the short way round
    body.push(a);
    body.push(b);
    SH_CHECK(body.sample(1150, 100, out));
    SH_CHECK(out.x == 2048);
    SH_CHECK(out.yaw == 4096 - 6 + 8 || out.yaw == 2);  // halfway from 4090 to 10 is 2
    SH_CHECK(body.sample(5000, 100, out));
    SH_CHECK(out.x == 4096);
    SH_CHECK(body.sample(900, 100, out));
    SH_CHECK(out.x == 0);
    coop::BodyState other = b;
    other.map = "map1_s00";
    other.at_ms = 1200;
    body.push(other);  // another map: no blending from the old one
    SH_CHECK(body.sample(1150, 100, out));
    SH_CHECK(out.map == "map1_s00");
}

SH_TEST(coop_numbered_names) {
    using V = std::vector<std::string>;
    SH_CHECK(coop::numbered_names(V{"Harry", "Cybil"}, 32) == (V{"Harry", "Cybil"}));
    SH_CHECK(coop::numbered_names(V{"Harry", "Cybil", "Harry", "harry"}, 32) ==
             (V{"Harry 1", "Cybil", "Harry 2", "harry 3"}));
    SH_CHECK(coop::numbered_names(V{"Bob", "Bob"}, 32) == (V{"Bob 1", "Bob 2"}));
    // Cut to fit, never inside a character.
    SH_CHECK(coop::numbered_names(V{"abcd\xc3\xa9", "abcd\xc3\xa9"}, 7) == (V{"abcd 1", "abcd 2"}));
    SH_CHECK(coop::numbered_names(V{"ab\xc3\xa9x", "ab\xc3\xa9x"}, 5) == (V{"ab 1", "ab 2"}));
    SH_CHECK(coop::numbered_names(V{"ab\xc3\xa9x", "ab\xc3\xa9x"}, 6) == (V{"ab\xc3\xa9 1", "ab\xc3\xa9 2"}));
}
