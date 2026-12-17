// The shared monsters of a multiplayer game (engine/coop/monster_sync.h): each monster's own random generator is
// seeded alike in every game and keeps its numbers apart from everything else that rolls dice there; the monster
// passes from player to player only past the hysteresis, taking what its copy lacks from the last report; and a copy
// fed late, jittery and lossy reports (the simulated network of net/transport/netem.h) stays near its owner's monster
// without being put there.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <tuple>
#include <vector>

#include "engine/coop/coop_rules.h"
#include "engine/coop/monster_sync.h"
#include "engine/loop/game_random.h"
#include "framework/sh_test.h"
#include "net/transport/netem.h"

namespace coop = sh::coop;

namespace {

constexpr std::int32_t kMetre = 4096;
constexpr double kPi = 3.14159265358979323846;

double metres_apart(const coop::MonsterSpot& a, const coop::MonsterSpot& b) {
    const double dx = static_cast<double>(a.x) - b.x, dz = static_cast<double>(a.z) - b.z;
    return std::sqrt(dx * dx + dz * dz) / kMetre;
}

// A monster's AI as far as the tests need one: each tick it rolls whether to turn and by how much, and walks on.
struct ToyMonster {
    coop::MonsterSpot at;
    std::int16_t heading = 0;
    std::int32_t speed = 3 * kMetre;  // 3 m/s

    void tick(sh::loop::GameRandom& random, int ms) {
        if (random.next_int(0, 9) == 0) heading = static_cast<std::int16_t>((heading + random.next_int(-512, 512)) & 0xFFF);
        const double angle = heading / 4096.0 * 2.0 * kPi;
        const double way = static_cast<double>(speed) * ms / 1000.0;
        at.x += static_cast<std::int32_t>(std::lround(way * std::sin(angle)));
        at.z += static_cast<std::int32_t>(std::lround(way * std::cos(angle)));
        at.yaw = heading;
    }
};

}  // namespace

SH_TEST(coop_monster_seed_is_shared_and_distinct) {
    const std::uint32_t a = coop::monster_seed(0x1234u, "map2_s00", 5, "Groaner");
    SH_CHECK(a == coop::monster_seed(0x1234u, "map2_s00", 5, "Groaner"));  // every game gives it the same one
    SH_CHECK(a != coop::monster_seed(0x1234u, "map2_s00", 6, "Groaner"));
    SH_CHECK(a != coop::monster_seed(0x1234u, "map2_s01", 5, "Groaner"));
    SH_CHECK(a != coop::monster_seed(0x1234u, "map2_s00", 5, "AirScreamer"));
    SH_CHECK(a != coop::monster_seed(0x1235u, "map2_s00", 5, "Groaner"));  // another session, other numbers
    for (int group = 0; group < 32; ++group) SH_CHECK(coop::monster_seed(0, "", group, "") != 0);
    // A script's spawn without a group: past the groups, the same for the same type, place and state in every game.
    const int dog = coop::engine_spawn_key("Groaner", 100 * kMetre, -20 * kMetre, 3);
    SH_CHECK(dog >= 32 && dog < 65536);
    SH_CHECK(dog == coop::engine_spawn_key("Groaner", 100 * kMetre, -20 * kMetre, 3));
    SH_CHECK(dog != coop::engine_spawn_key("Groaner", 100 * kMetre + 1, -20 * kMetre, 3));
    SH_CHECK(dog != coop::engine_spawn_key("Groaner", 100 * kMetre, -20 * kMetre, 5));
}

// Two games run the same monster from the same seed. Between its ticks each game rolls the shared generator for
// other things, a different number of times; with the monster's generator swapped in for its ticks (as the NPC update
// does: npc_main_host.cpp StandIn) both monsters roll the same numbers and walk the same way.
SH_TEST(coop_monster_random_stream_stays_in_step) {
    const std::uint32_t seed = coop::monster_seed(77u, "map1_s02", 3, "GreyChild");
    sh::loop::GameRandom game_a, game_b;
    game_a.set_seed(111u);
    game_b.set_seed(999u);
    std::uint32_t own_a = seed, own_b = seed;
    ToyMonster a, b;
    for (int t = 0; t < 600; ++t) {
        for (int i = 0; i < t % 3; ++i) game_a.next32();  // the player, the effects, a fog flicker
        for (int i = 0; i < t % 7; ++i) game_b.next32();
        for (auto [game, own, monster] : {std::tuple{&game_a, &own_a, &a}, std::tuple{&game_b, &own_b, &b}}) {
            const std::uint32_t kept = game->seed();
            game->set_seed(*own);
            monster->tick(*game, 33);
            *own = game->seed();
            game->set_seed(kept);
        }
        SH_CHECK(a.at.x == b.at.x && a.at.z == b.at.z && own_a == own_b);
    }
    // Without the swap the two would part at the first roll the others moved.
    sh::loop::GameRandom shared_a, shared_b;
    shared_a.set_seed(seed);
    shared_b.set_seed(seed);
    shared_b.next32();
    ToyMonster c, d;
    bool parted = false;
    for (int t = 0; t < 600 && !parted; ++t) {
        c.tick(shared_a, 33);
        d.tick(shared_b, 33);
        parted = c.at.x != d.at.x || c.at.z != d.at.z;
    }
    SH_CHECK(parted);
}

SH_TEST(coop_monster_report_set_forward) {
    coop::MonsterReport r;
    r.at = {10 * kMetre, -kMetre, 20 * kMetre, 0};
    r.speed = 2 * kMetre;  // 2 m/s
    r.heading = 1024;      // a quarter turn: towards +x
    const coop::MonsterSpot half = coop::predicted_spot(r, 500, 1000);
    SH_CHECK(half.x == 11 * kMetre && half.z == 20 * kMetre && half.y == -kMetre);
    // At most lead_ms ahead: a report lost for a while does not throw the copy far.
    const coop::MonsterSpot capped = coop::predicted_spot(r, 5000, 300);
    SH_CHECK(std::abs(capped.x - (10 * kMetre + 2 * kMetre * 3 / 10)) <= 1);
    SH_CHECK(coop::predicted_spot(r, 0, 300).x == r.at.x);
    r.speed = 0;
    SH_CHECK(coop::predicted_spot(r, 300, 300).x == r.at.x);
    // The age: the time since it came and half of each round trip (the host's own way is none, unknown is none).
    SH_CHECK(coop::report_age_ms(40, 200, 300) == 290);
    SH_CHECK(coop::report_age_ms(40, -1, 0) == 40);
}

SH_TEST(coop_monster_copy_step) {
    coop::Rules rules;
    rules.enemy_blend = 1024;            // a quarter of the gap a tick
    rules.enemy_dead_zone = kMetre / 4;  // 0.25 m
    rules.enemy_snap_distance = 3 * kMetre;
    const coop::MonsterSpot copy{0, 0, 0, 0};
    // Within the dead zone it stays where its own AI put it.
    const coop::CopyStep still = coop::copy_step(copy, {kMetre / 8, 0, 0, 0}, 33, rules);
    SH_CHECK(!still.moved && !still.snapped && still.at.x == 0);
    // Beyond it, a share of the part past the dead zone per tick of 1/30 s, never into the dead zone.
    const coop::CopyStep step = coop::copy_step(copy, {2 * kMetre, 0, 0, 0}, 33, rules);
    SH_CHECK(step.moved && !step.snapped && step.at.x > 0 && step.at.x < 2 * kMetre - kMetre / 4);
    // A wider gap closes a larger share of itself: just past the dead zone, about enemy_blend.
    const coop::CopyStep near = coop::copy_step(copy, {kMetre / 2, 0, 0, 0}, 33, rules);
    SH_CHECK(near.at.x > 0 && near.at.x < kMetre / 2 * 4 / 10);
    SH_CHECK(static_cast<double>(step.at.x) / (2 * kMetre) > static_cast<double>(near.at.x) / (kMetre / 2));
    // The same at any frame rate: two half ticks close about what one whole tick closes.
    const coop::CopyStep first = coop::copy_step(copy, {2 * kMetre, 0, 0, 0}, 17, rules);
    const coop::CopyStep second = coop::copy_step(first.at, {2 * kMetre, 0, 0, 0}, 16, rules);
    SH_CHECK(std::abs(second.at.x - step.at.x) < kMetre / 50);
    // A copy whose AI walks 0.18 m a tick away from a monster that stopped settles within a metre of it.
    coop::MonsterSpot walker{0, 0, 0, 0};
    for (int t = 0; t < 120; ++t) {
        walker.x -= kMetre * 18 / 100;
        walker = coop::copy_step(walker, {0, 0, 0, 0}, 33, rules).at;
    }
    SH_CHECK(walker.x < 0 && walker.x > -kMetre);
    // Far off it is put there at once.
    const coop::CopyStep snap = coop::copy_step(copy, {4 * kMetre, kMetre, 0, 100}, 33, rules);
    SH_CHECK(snap.snapped && snap.at.x == 4 * kMetre && snap.at.yaw == 100);
    // It turns the short way round towards the report's facing.
    const coop::CopyStep turn = coop::copy_step({0, 0, 0, 4000}, {0, 0, 0, 200}, 33, rules);
    SH_CHECK(turn.moved && (turn.at.yaw > 4000 || turn.at.yaw < 200));
}

// A monster between two players changes hands only when the other is clearly nearer and the hold time passed; when
// it does, the game it passes to takes from the last report what its copy lacks.
SH_TEST(coop_monster_ownership_handover) {
    coop::TargetRule rule;
    rule.switch_margin = 2 * kMetre;
    rule.hold_ms = 1500;
    const auto at = [](int player, double x) {
        coop::TargetCandidate c;
        c.player = player;
        c.x = static_cast<std::int32_t>(x * kMetre);
        c.health = 100 * kMetre;
        return c;
    };
    int owner = coop::pick_target(rule, 0, 0, {at(0, 5), at(1, 8)}, -1, 0, false);
    SH_CHECK(owner == 0);
    std::uint64_t held = 0;
    int changes = 0;
    // Player 1 walks in from 8 m to 2 m while player 0 stays at 5 m; then he wavers about 4 m.
    for (int t = 0; t < 120; ++t) {
        const double x1 = t < 60 ? 8.0 - t * 0.1 : 4.0 + std::sin(t * 0.7) * 0.8;
        const int next = coop::pick_target(rule, 0, 0, {at(0, 5), at(1, x1)}, owner, held, false);
        held += 100;
        if (next != owner) {
            ++changes;
            owner = next;
            held = 0;
        }
    }
    SH_CHECK(changes == 1 && owner == 1);
    // One held by his monster keeps it, however near the other comes.
    SH_CHECK(coop::pick_target(rule, 0, 0, {at(0, 5), at(1, 0.5)}, 0, 10000, true) == 0);

    coop::Rules rules;
    rules.enemy_dead_zone = kMetre / 4;
    rules.enemy_snap_distance = 3 * kMetre;
    // A copy in its owner's state and near its place keeps its own (its generator rolled the same numbers).
    coop::Handover h = coop::handover(3, 8, 3, 8, {0, 0, 0, 0}, {kMetre / 8, 0, 0, 0}, rules);
    SH_CHECK(!h.behaviour && !h.random && !h.place);
    // A copy whose AI went elsewhere takes the owner's state and generator; a metre off, it stays where it is seen.
    h = coop::handover(2, 16, 5, 6, {0, 0, 0, 0}, {kMetre, 0, 0, 0}, rules);
    SH_CHECK(h.behaviour && h.random && !h.place);
    // Far from the owner's place, it is put there.
    h = coop::handover(2, 16, 2, 16, {0, 0, 0, 0}, {4 * kMetre, 0, 0, 0}, rules);
    SH_CHECK(!h.behaviour && h.place);
}

// The owner's monster walks and turns for 30 s; its reports (10 a second) reach the copy's game through a network of
// 200 ms with up to 150 ms of jitter each way and a tenth of them lost. The copy's own AI (the prediction) walks as the
// owner's would from the copy's place, but its turns come from rolls that drift from the owner's; the reports, set
// forward by their age, bring it back. It stays within a metre and a half of the owner's monster and is never put
// there, where the old correction (a quarter of the way to the newest report each tick, the report not set forward)
// trails it by its speed times the age.
SH_TEST(coop_monster_copy_under_latency) {
    coop::Rules rules;
    rules.enemy_snap_distance = 3 * kMetre;
    rules.enemy_dead_zone = 1228;
    rules.enemy_blend = 409;
    rules.enemy_lead_ms = 400;
    struct Sent {
        coop::MonsterReport report;
    };
    sh::net::NetemSettings bad;
    bad.delay_ms = 200;
    bad.jitter_ms = 150;
    bad.loss_percent = 10;
    sh::net::Netem<Sent> wire(bad, 7);

    sh::loop::GameRandom owner_random, copy_random;
    owner_random.set_seed(coop::monster_seed(9u, "map2_s00", 1, "Groaner"));
    copy_random.set_seed(owner_random.seed() ^ 0x5A5A5A5Au);  // its rolls drift: the worst case of a prediction
    ToyMonster owner, copy, old_copy;
    owner.at = copy.at = old_copy.at = {0, 0, 0, 0};
    coop::MonsterReport newest{};
    std::uint64_t newest_ms = 0;
    bool have = false;
    double worst = 0, worst_old = 0, sum = 0;
    int samples = 0, snaps = 0;
    constexpr int kTickMs = 33;
    for (std::uint64_t now = 0; now < 30000; now += kTickMs) {
        owner.tick(owner_random, kTickMs);
        if (now % 99 == 0) wire.push(Sent{{owner.at, owner.speed, owner.heading}}, false, now);
        for (const Sent& s : wire.take(now)) {
            newest = s.report;
            newest_ms = now;
            have = true;
        }
        // The copy's AI walks on its own heading, nudged towards the report's as a copy that faces its target is.
        copy.tick(copy_random, kTickMs);
        if (have) {
            copy.heading = static_cast<std::int16_t>(newest.heading);
            const int age = coop::report_age_ms(now - newest_ms, 400, 0);
            const coop::MonsterSpot target = coop::predicted_spot(newest, age, rules.enemy_lead_ms);
            const coop::CopyStep step = coop::copy_step(copy.at, target, kTickMs, rules);
            if (step.snapped) ++snaps;
            copy.at = step.at;
            // The old way: a quarter of the gap to the newest report as it is.
            old_copy.at.x += (newest.at.x - old_copy.at.x) / 4;
            old_copy.at.z += (newest.at.z - old_copy.at.z) / 4;
        }
        if (now > 2000) {
            const double off = metres_apart(copy.at, owner.at);
            worst = std::max(worst, off);
            worst_old = std::max(worst_old, metres_apart(old_copy.at, owner.at));
            sum += off;
            ++samples;
        }
    }
    const double mean = sum / samples;
    SH_CHECK(snaps == 0);
    SH_CHECK(worst < 1.5);
    SH_CHECK(mean < 0.6);
    SH_CHECK(worst_old > worst);
    std::printf("coop_monster_copy_under_latency: mean %.2f m, worst %.2f m (old correction worst %.2f m)\n", mean,
                worst, worst_old);
}

SH_TEST(coop_monster_takes_its_owners_clip_where_it_is_now) {
    // A loop over keyframes 10..19 at 20 keyframes a second: half a second on is 10 keyframes on, round once.
    const coop::ClipSpan loop{coop::ClipSpan::Kind::Loop, 10, 19, 20 * kMetre};
    SH_CHECK(coop::clip_time_after(loop, 12 * kMetre, 0) == 12 * kMetre);
    SH_CHECK(coop::clip_time_after(loop, 12 * kMetre, 250) == 17 * kMetre);
    SH_CHECK(coop::clip_time_after(loop, 12 * kMetre, 500) == 12 * kMetre);
    SH_CHECK(coop::clip_time_after(loop, 18 * kMetre, 150) == 11 * kMetre);
    // A one-shot stops at its last keyframe (its end hands over to the next clip in the game's own step).
    const coop::ClipSpan once{coop::ClipSpan::Kind::Once, 30, 40, 20 * kMetre};
    SH_CHECK(coop::clip_time_after(once, 32 * kMetre, 250) == 37 * kMetre);
    SH_CHECK(coop::clip_time_after(once, 32 * kMetre, 2000) == 40 * kMetre);
    // Played backwards it stops at its first.
    const coop::ClipSpan back{coop::ClipSpan::Kind::Once, 40, 30, -20 * kMetre};
    SH_CHECK(coop::clip_time_after(back, 32 * kMetre, 1000) == 30 * kMetre);
    // A blend, a loop with no start of its own and a still clip keep the time as it is.
    SH_CHECK(coop::clip_time_after({coop::ClipSpan::Kind::Other, 0, 9, kMetre}, 3 * kMetre, 500) == 3 * kMetre);
    SH_CHECK(coop::clip_time_after({coop::ClipSpan::Kind::Loop, -1, 9, kMetre}, 3 * kMetre, 500) == 3 * kMetre);
    SH_CHECK(coop::clip_time_after({coop::ClipSpan::Kind::Loop, 0, 9, 0}, 3 * kMetre, 500) == 3 * kMetre);
}

SH_TEST(coop_monster_correction_stops_short_of_a_wall) {
    const coop::MonsterSpot from{0, -kMetre, 0, 100};
    const coop::MonsterSpot to{4 * kMetre, -3 * kMetre, 0, 900};
    // No wall, or one beyond the way and the body: the whole move.
    SH_CHECK(coop::short_of_wall(from, to, -1, 1228) == to);
    SH_CHECK(coop::short_of_wall(from, to, 6 * kMetre, 1228) == to);
    // A wall 2 m ahead: the body stops 0.3 m before it, the height by the share of the way, facing as asked.
    const coop::MonsterSpot stopped = coop::short_of_wall(from, to, 2 * kMetre, 1228);
    SH_CHECK(stopped.x == 2 * kMetre - 1228 && stopped.z == 0);
    SH_CHECK(stopped.y == -kMetre - (2 * kMetre - 1228) / 2);
    SH_CHECK(stopped.yaw == 900);
    // Against the wall already: it does not move into it, nor back.
    const coop::MonsterSpot held = coop::short_of_wall(from, to, 1000, 1228);
    SH_CHECK(held.x == 0 && held.z == 0 && held.y == from.y);
}

SH_TEST(coop_monster_roster_sum_ignores_order) {
    const std::vector<coop::RosterLine> a{{1, "Groaner", 0, false}, {17, "Stalker", 1, true}};
    const std::vector<coop::RosterLine> b{{17, "Stalker", 1, true}, {1, "Groaner", 0, false}};
    SH_CHECK(coop::roster_sum(a) == coop::roster_sum(b));
    std::vector<coop::RosterLine> other = a;
    other[0].owner = 1;  // another owner
    SH_CHECK(coop::roster_sum(other) != coop::roster_sum(a));
    other = a;
    other[1].dead = false;  // alive in one game, dead in the other
    SH_CHECK(coop::roster_sum(other) != coop::roster_sum(a));
    SH_CHECK(coop::roster_sum({}) != coop::roster_sum(a));
}
