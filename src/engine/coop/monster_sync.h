// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arithmetic of shared monsters in a multiplayer game (docs/coop/architecture.md, section 4): the random generator
// each monster draws from, where its owner's report puts it now, how a copy is brought there, and what a game takes
// over from the last report when the monster passes to it. features/coop applies it to the running game.
#pragma once

#include <cstdint>
#include <string_view>

#include "engine/coop/coop_rules.h"

namespace sh::coop {

// The first state of the random generator of the monster of spawn group `group` and type `chara` on map `map`, from
// the session's seed (the host's): every game that spawns that monster gives it the same one, so their AIs roll the
// same numbers as long as they make the same decisions. Never 0 (a generator at 0 is one nobody seeded).
std::uint32_t monster_seed(std::uint32_t session_seed, std::string_view map, int group, std::string_view chara);

// The key of a monster a script or the console spawned without a spawn group (sh.entity.spawn), from 32 up (below
// are the spawn groups): its type, the place and the state step its spawn gave it. Two games whose scripts spawn it at
// the same place know it as one monster; a game that spawns a copy from another's report keeps that game's key.
int engine_spawn_key(std::string_view chara, std::int32_t x, std::int32_t z, int state_step);

// A point on the ground (Q12 metres) and a heading (Q12 turn).
struct MonsterSpot {
    std::int32_t x = 0, y = 0, z = 0;
    std::int16_t yaw = 0;
};

// What the owner reported: the monster's place and facing, and its motion (speed in Q12 metres a second along
// `heading`).
struct MonsterReport {
    MonsterSpot at;
    std::int32_t speed = 0;
    std::int16_t heading = 0;
};

// Where the reported monster is `age_ms` after the report as its motion goes on, at most `lead_ms` ahead: a report
// is old by the time it is drawn (half the owner's round trip to the host, half this game's, and the time since it
// came), and the copy is to stand where the owner's monster stands now, not where it stood.
MonsterSpot predicted_spot(const MonsterReport& report, int age_ms, int lead_ms);

// The age of a report this game took `since_ms` ago: the owner's and this game's way to the host, each half a round
// trip (`owner_ping_ms`, `own_ping_ms`; negative: not known, taken as none; the host's own way is none).
int report_age_ms(std::uint64_t since_ms, int owner_ping_ms, int own_ping_ms);

// One step of a copy towards `target` over `elapsed_ms`: within the rule's dead zone it stays (its own AI moves it),
// beyond enemy_snap it is put there (`snapped`), else a share of the gap per tick of 1/30 s is closed, so the
// correction is the same at any frame rate: the rule's enemy_blend just past the dead zone, growing to the whole gap at
// enemy_snap. The heading turns enemy_blend the short way round.
struct CopyStep {
    MonsterSpot at;
    bool snapped = false;
    bool moved = false;
};
CopyStep copy_step(const MonsterSpot& copy, const MonsterSpot& target, int elapsed_ms, const Rules& rules);

// What a game takes from the last report of a monster that passes to it (it ran as a copy until now): the reported
// behaviour state and the random generator when its own behaviour state is another (the copy's AI went elsewhere:
// the monster goes on from where the owner left it), and the reported place only when the copy stands beyond
// enemy_snap from it: nearer, the monster goes on from where this player sees it (a jump would show, and the players
// who see it from now on take this game's place, a correction they blend). A copy in the owner's state keeps its own
// generator: it rolled the same numbers on the way.
struct Handover {
    bool behaviour = false;
    bool random = false;
    bool place = false;
};
Handover handover(int copy_control, int copy_clip, int report_control, int report_clip, const MonsterSpot& copy,
                  const MonsterSpot& predicted, const Rules& rules);

}  // namespace sh::coop
