// SPDX-License-Identifier: GPL-3.0-or-later
// Unit tests for the drawn map (engine/screens/drawn_map.h, drawn_map_paint.h): the files' readers, the rooms the
// walls cut out, what Harry sees, rooms placed through their doors, the door marks and the strokes.

#include "engine/screens/drawn_map.h"
#include "engine/screens/drawn_map_paint.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

#include "framework/sh_test.h"

namespace {
namespace sc = sh::screens;
using sh::game::DrawnMapMark;
using sh::game::DrawnMapSheet;

bool near(float a, float b, float eps = 0.02f) { return std::fabs(a - b) < eps; }

// The four walls of a box room, their floor inside.
void box(std::vector<sc::DrawnWall>& out, float x0, float z0, float x1, float z1, float height = 3.0f) {
    out.push_back({x0, z0, x1, z0, 0.0f, 1.0f, height});
    out.push_back({x1, z0, x1, z1, -1.0f, 0.0f, height});
    out.push_back({x1, z1, x0, z1, 0.0f, -1.0f, height});
    out.push_back({x0, z1, x0, z0, 1.0f, 0.0f, height});
}

// Room A (0..6 x 0..6), its door in the east wall at z 3; room B far away (100..104 x 50..58), its door in the south
// wall at x 102; room C (200..206 x 0..4), its door in the west wall at z 2.
struct World {
    sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    sc::DrawnMapPlan plan;
    sc::DrawnMapGeometry geo;
    sc::DrawnMapContext ctx;
    World(std::vector<sc::DrawnWall> extra = {}) {
        std::vector<sc::DrawnWall> walls;
        box(walls, 0, 0, 6, 6);
        box(walls, 100, 50, 104, 58);
        box(walls, 200, 0, 206, 4);
        walls.insert(walls.end(), extra.begin(), extra.end());
        geo.build(walls, {{2.0f, 5.0f, 0.3f}}, rules, plan.ignore);
        ctx = {&geo, &rules, &plan};
    }
};

// Where point p of the room around `inside` lies on the sheet (a point on a wall alone does not say which room).
sc::DrawnMapPoint placed(const DrawnMapSheet& sheet, const sc::DrawnMapGeometry& geo, sc::DrawnMapPoint p,
                         sc::DrawnMapPoint inside) {
    const sh::game::DrawnMapRoom* r = sc::drawn_map_room(sheet, geo, geo.room_at(inside.x, inside.z));
    return r != nullptr ? sc::drawn_map_place(*r).apply(p) : sc::DrawnMapPoint{NAN, NAN};
}

bool wall_line_near(const sc::DrawnMapDrawing& d, sc::DrawnMapPoint p, float reach) {
    for (const sc::DrawnMapLine& l : d.lines) {
        if (l.kind != sc::DrawnStroke::Wall) continue;
        const float dx = l.b.x - l.a.x, dz = l.b.z - l.a.z;
        const float len2 = dx * dx + dz * dz;
        const float t = len2 > 0 ? std::clamp(((p.x - l.a.x) * dx + (p.z - l.a.z) * dz) / len2, 0.0f, 1.0f) : 0.0f;
        if (std::hypot(l.a.x + dx * t - p.x, l.a.z + dz * t - p.z) < reach) return true;
    }
    return false;
}

// Pixels of the picture (RGBA) whose red stands well over its green: the marks' red ink.
int red_pixels(const std::vector<std::uint8_t>& rgba) {
    int n = 0;
    for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) {
        n += rgba[i + 3] > 0 && rgba[i] > rgba[i + 1] + 40 ? 1 : 0;
    }
    return n;
}

int count(const sc::DrawnMapDrawing& d, sc::DrawnStroke kind) {
    int n = 0;
    for (const sc::DrawnMapLine& l : d.lines) n += l.kind == kind ? 1 : 0;
    return n;
}

}  // namespace

SH_TEST(screens_drawn_map_reads_rules) {
    const auto r = sc::DrawnMapRules::parse(R"({
        "description": "x", "format": "sh-drawn-map", "version": 1,
        "reveal": {"radius": 7, "step": 0.25, "sample": 0.5, "whole_room": 30},
        "rooms": {"grid": 0.5, "furniture_height": 1.5, "turn_snap": 10},
        "doors": {"teleport": 3, "snap": 1.5, "width": 1, "handlers": {"MapEvent_DoorJammed": "jammed", "Gate": "locked"}},
        "style": {"paper": "ui/drawn_map/paper.png", "area": [10, 20, 600, 460], "pencil": [1, 2, 3], "passes": 1}
    })");
    SH_CHECK(static_cast<bool>(r));
    SH_CHECK(near(r.value().reveal_radius, 7) && near(r.value().grid_cell, 0.5f) && near(r.value().door_width, 1));
    SH_CHECK(r.value().style.pencil.b == 3 && r.value().style.pencil.a == 255 && r.value().style.passes == 1);
    SH_CHECK(r.value().handler_mark("Gate7") == DrawnMapMark::Locked);
    SH_CHECK(!r.value().handler_mark("MapEvent_DoorLocked81"));
    SH_CHECK(!sc::DrawnMapRules::parse(R"({"reveal": {"radius": 0}})"));
    SH_CHECK(!sc::DrawnMapRules::parse(R"({"colour": 1})"));
    const sc::DrawnMapRules b = sc::DrawnMapRules::builtin();
    SH_CHECK(b.handler_mark("MapEvent_DoorLocked81") == DrawnMapMark::Locked);
    SH_CHECK(b.handler_mark("MapEvent_DoorJammed") == DrawnMapMark::Jammed);
    SH_CHECK(b.handler_mark("MapEvent_DoorUnlocked") == DrawnMapMark::Door);
    SH_CHECK(!b.handler_mark("MapEvent_KeyOfOphielUse"));
}

SH_TEST(screens_drawn_map_reads_plan) {
    const auto p = sc::DrawnMapPlan::parse(R"({
        "enabled": true, "reveal_radius": 12,
        "doors": [[1, 2]], "hide_doors": [[3, 4]], "no_link": [[5, 6]], "ignore": [[10, 10, 0, 0]],
        "rooms": [{"at": [1, 1], "offset": [2, 3], "turn": 90}],
        "labels": [{"at": [0, 1], "text": "k"}], "marks": [{"at": [7, 8], "mark": "jammed"}]
    })",
                                           "map6_s04");
    SH_CHECK(static_cast<bool>(p));
    const sc::DrawnMapPlan& v = p.value();
    SH_CHECK(v.enabled && v.sheet == "map6_s04" && v.reveal_radius == 12.0f);
    SH_CHECK(v.doors.size() == 1 && v.hide_doors[0].z == 4.0f && v.no_link[0].x == 5.0f);
    SH_CHECK(v.ignore.size() == 1 && v.ignore[0].min_x == 0.0f && v.ignore[0].max_z == 10.0f);
    SH_CHECK(v.rooms[0].turn == 90.0f && v.rooms[0].offset.z == 3.0f && v.labels[0].text == "k");
    SH_CHECK(v.marks[0].mark == DrawnMapMark::Jammed);
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"marks": [{"at": [1, 2], "mark": "open"}]})", "m"));
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"enabled": 1})", "m"));
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"title": "k"})", "m"));
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"marks": [{"at": [1, 2], "mark": "locked", "floor": 1}]})", "m"));
    // A message read marks the door of the event showing it.
    const auto lift =
        sc::DrawnMapPlan::parse(R"({"messages": {"map7_s02.the_elevator_doesnt_appear_to": "locked"}})", "map7_s02");
    SH_CHECK(lift && lift.value().message_mark("map7_s02.the_elevator_doesnt_appear_to") == DrawnMapMark::Locked);
    SH_CHECK(!lift.value().message_mark("map7_s02.its_locked"));
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"messages": {"k": "open"}})", "m"));
    const auto off = sc::DrawnMapPlan::parse("{}", "m");
    SH_CHECK(off && !off.value().enabled && off.value().sheet == "m");
}

// The walls cut the floor into rooms: inside one box is one room, the boxes and the space around them are others.
SH_TEST(screens_drawn_map_rooms) {
    World w;
    const int a = w.geo.room_at(3, 3), b = w.geo.room_at(102, 54), c = w.geo.room_at(203, 2);
    SH_CHECK(a >= 0 && b >= 0 && c >= 0 && a != b && b != c && a != c);
    SH_CHECK(w.geo.room_at(0.5f, 5.5f) == a && w.geo.room_at(8, 3) != a);
    // On the wall itself the nearest room's cell answers.
    SH_CHECK(w.geo.room_at(5.99f, 3.0f) >= 0);
    float along = 0;
    // Every wall is kept from both sides: 2k as given, 2k + 1 reversed. Inside A its east wall (the second given)
    // faces the point; from outside, the same wall's other side, which is the outside's wall.
    const int wall = w.geo.nearest_wall(5.6f, 3.0f, 2.0f, &along);
    SH_CHECK(wall == 2 && near(along, 3.0f) && w.geo.wall_room(wall, along) == a);
    const int back = w.geo.nearest_wall(6.4f, 3.0f, 0.5f, &along);
    SH_CHECK(back == 3 && near(along, 3.0f) && w.geo.wall_room(back, along) != a);
    // A door point on the wall's line belongs to the room it is asked for, not to the side behind.
    SH_CHECK(w.geo.room_at(w.geo.wall_front(wall, 3.0f).x, w.geo.wall_front(wall, 3.0f).z) == a);
}

// Rooms as some maps' collision gives them: the room's outline keeps its floor side outwards, a second outline
// 0.2 m outside it turns its floor side in (the strip between them is the floor). The door points lie on the wall's
// line. Seen from inside, the inner outline is the room's wall, and a door between two such rooms still meets
// wall to wall.
SH_TEST(screens_drawn_map_nested_outlines) {
    const auto nested = [](std::vector<sc::DrawnWall>& out, float x0, float z0, float x1, float z1) {
        std::vector<sc::DrawnWall> inner;
        box(inner, x0, z0, x1, z1);
        for (sc::DrawnWall& w : inner) {
            out.push_back({w.ax, w.az, w.bx, w.bz, -w.nx, -w.nz, w.height});
        }
        box(out, x0 - 0.2f, z0 - 0.2f, x1 + 0.2f, z1 + 0.2f);
    };
    std::vector<sc::DrawnWall> walls;
    nested(walls, 0, 0, 6, 6);
    nested(walls, 100, 50, 104, 58);
    const sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    const sc::DrawnMapPlan plan;
    sc::DrawnMapGeometry geo;
    geo.build(walls, {}, rules, plan.ignore);
    const sc::DrawnMapContext ctx{&geo, &rules, &plan};
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, ctx, 3, 3);
    SH_CHECK(sc::drawn_map_reveal(sheet, ctx, 3, 3));
    sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {}, std::nullopt);
    SH_CHECK(wall_line_near(d, {6, 1}, 0.05f) && !wall_line_near(d, {6.2f, 1}, 0.1f));
    // Out through A's east wall, in through B's west wall (Harry stands a body's width off them): B lies east of
    // A, unturned, its door on A's.
    sc::drawn_map_pass(sheet, ctx, {5.6f, 3.0f}, {100.4f, 54.0f}, sc::DrawnMapCrossing::Door);
    SH_CHECK(sheet.rooms.size() == 2 && sheet.rooms[1].turn == 0);
    const sc::DrawnMapPoint q = placed(sheet, geo, {100.0f, 54.0f}, {102, 54});
    SH_CHECK(near(q.x, 6.0f) && near(q.z, 3.0f));
}

// The door he leaves by is the wall he faces, even where another wall is nearer (a corner); a room he gets into
// without a door keeps the place of the one he left.
SH_TEST(screens_drawn_map_door_ahead_and_on_foot) {
    World w;
    float along = 0;
    SH_CHECK(w.geo.nearest_wall(5.3f, 0.6f, 2.0f, &along) == 0);
    SH_CHECK(w.geo.wall_ahead(5.3f, 0.6f, 1.5707963f, 2.0f, &along) == 2 && near(along, 0.6f));
    SH_CHECK(w.geo.wall_ahead(5.3f, 0.6f, 4.712389f, 2.0f, &along) == -1);  // nothing within reach westwards
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    sc::drawn_map_pass(sheet, w.ctx, {5.3f, 0.6f}, {100.4f, 54.0f}, sc::DrawnMapCrossing::Door, 1.5707963f);
    // Out east through A's east wall at z 0.6, in through B's west wall at z 54: B unturned, east of A.
    const sc::DrawnMapPoint q = placed(sheet, w.geo, {100.0f, 54.0f}, {102, 54});
    SH_CHECK(sheet.rooms.size() == 2 && sheet.rooms[1].turn == 0 && near(q.x, 6.0f) && near(q.z, 0.6f));
    sc::drawn_map_pass(sheet, w.ctx, {102.0f, 54.0f}, {203.0f, 2.0f}, sc::DrawnMapCrossing::Foot);
    const sc::DrawnMapPoint c = placed(sheet, w.geo, {203.0f, 2.0f}, {203, 2});
    const sc::DrawnMapPoint b = placed(sheet, w.geo, {203.0f, 2.0f}, {102, 54});
    SH_CHECK(sheet.rooms.size() == 3 && near(c.x, b.x) && near(c.z, b.z));
}

// A room load with no door (Nowhere's open ways): the new room keeps the old one's turn and goes on from where he
// stood (moved on along his way when that is drawn already), with no door on either side; through a door the same
// rooms would be turned to meet door to door.
SH_TEST(screens_drawn_map_passage_keeps_the_turn) {
    World w;
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    sheet.rooms[0].turn = 1024;  // A drawn a quarter turned
    const std::size_t doors = sheet.doors.size();
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 3.0f}, {100.4f, 54.0f}, sc::DrawnMapCrossing::Passage, 1.5707963f);
    SH_CHECK(sheet.rooms.size() == 2 && sheet.rooms[1].turn == 1024 && sheet.doors.size() == doors);
    // Where he stood B would lie over A: it goes on along his way, a dashed line from where he left.
    const sc::DrawnMapPoint from = placed(sheet, w.geo, {5.6f, 3.0f}, {3, 3});
    const sc::DrawnMapPoint to = placed(sheet, w.geo, {100.4f, 54.0f}, {102, 54});
    const sh::game::DrawnMapRoom& b = sheet.rooms[1];
    SH_CHECK(b.linked && near(b.link_ax / 4096.0f, from.x) && near(b.link_az / 4096.0f, from.z));
    SH_CHECK(near(b.link_bx / 4096.0f, to.x) && near(b.link_bz / 4096.0f, to.z));
    // A second pass back does not move either room.
    sc::drawn_map_pass(sheet, w.ctx, {100.4f, 54.0f}, {5.6f, 3.0f}, sc::DrawnMapCrossing::Passage);
    SH_CHECK(sheet.rooms.size() == 2);

    DrawnMapSheet door;
    sc::drawn_map_enter(door, w.ctx, 3, 3);
    door.rooms[0].turn = 1024;
    sc::drawn_map_pass(door, w.ctx, {5.6f, 3.0f}, {102.0f, 50.4f}, sc::DrawnMapCrossing::Door, 1.5707963f);
    SH_CHECK(door.rooms.size() == 2 && door.rooms[1].turn != 1024);
}

// The map's file: floors of rooms (a room on two floors), signs of stairs and lifts, its own walls with a door.
SH_TEST(screens_drawn_map_reads_floors_signs_walls) {
    const auto p = sc::DrawnMapPlan::parse(R"({
        "rooms": [{"at": [1, 1], "floor": -1}, {"at": [2, 2], "floors": [0, 1]}, {"at": [3, 3], "turn": 90}],
        "marks": [{"at": [4, 4], "mark": "stairs_down", "floor": 1}, {"at": [5, 5], "mark": "lift"},
                  {"at": [6, 6], "mark": "locked"}],
        "walls": [{"at": [0, 0], "line": [[1, 0], [1, 5], [4, 5]], "doors": [[1, 2]]}]
    })",
                                           "m");
    SH_CHECK(static_cast<bool>(p));
    const sc::DrawnMapPlan& v = p.value();
    SH_CHECK(v.rooms.size() == 3 && !v.rooms[0].place && (*v.rooms[0].floors)[0] == -1 &&
             (*v.rooms[0].floors)[1] == -1);
    SH_CHECK((*v.rooms[1].floors)[1] == 1 && v.rooms[2].place && !v.rooms[2].floors);
    SH_CHECK(v.signs.size() == 2 && v.signs[0].sign == sc::DrawnMapSign::StairsDown && v.signs[0].floor == 1);
    SH_CHECK(v.signs[1].sign == sc::DrawnMapSign::Lift && v.marks.size() == 1);
    SH_CHECK(v.walls.size() == 1 && v.walls[0].line.size() == 3 && v.walls[0].doors.size() == 1);
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"rooms": [{"at": [1, 1], "floors": [2, 1]}]})", "m"));
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"walls": [{"at": [1, 1], "line": [[0, 0]]}]})", "m"));
    const sc::DrawnMapStyle style;
    SH_CHECK(sc::drawn_map_floor_name(style, 0) == "1F" && sc::drawn_map_floor_name(style, 2) == "3F" &&
             sc::drawn_map_floor_name(style, -1) == "B1");
    SH_CHECK(sc::drawn_map_floor_name(style, INT_MIN) == "B2147483648");
}

// A walkway between two pits: its borders rise a little over it and drop far to the pits' floor, so they are its
// broken edges (their normal toward the walkway); from the pits they are walls. A wall's top and a bench stay what
// they were, and a border over nothing is a wall.
SH_TEST(screens_drawn_map_floor_edges) {
    const sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    const sc::DrawnGround ground = [](float, float z) -> std::optional<float> {
        if (z > 10.0f) return std::nullopt;
        if (z >= 4.0f && z <= 6.0f) return 0.0f;  // the walkway
        return -8.0f;                             // the pits
    };
    std::vector<sc::DrawnEdge> edges;
    edges.push_back({0, 4, 10, 4, 0, -1, 0.8f});  // the walkway's south border, its normal toward the pit
    edges.push_back({10, 6, 0, 6, 0, 1, 0.8f});   // north
    edges.push_back({0, 10, 10, 10, 0, -1, -8});  // the north pit's far side: nothing beyond
    const std::vector<sc::DrawnWall> walls = sc::drawn_map_walls(edges, ground, rules);
    SH_CHECK(walls.size() == 3);
    SH_CHECK(walls[0].edge && near(walls[0].nz, 1.0f) && walls[1].edge && near(walls[1].nz, -1.0f));
    SH_CHECK(!walls[2].edge && walls[2].height >= rules.furniture_height);
    // The room's walls stand beyond the pits: the map's file gives them to the walkway, which sees them over the
    // edges; the pits are rooms of their own.
    std::vector<sc::DrawnWall> all = walls;
    all.push_back({0, 0, 10, 0, 0, 1, sc::kDrawnFullWall});
    all.push_back({0, 0, 0, 10, 1, 0, sc::kDrawnFullWall});
    all.push_back({10, 10, 10, 0, -1, 0, sc::kDrawnFullWall});
    sc::DrawnMapPlan plan;
    plan.walls.push_back({{5, 5}, {{0, 0}, {10, 0}}, {{5, 0}}});
    sc::DrawnMapGeometry geo;
    geo.build(all, {}, rules, {}, plan.walls);
    const sc::DrawnMapContext ctx{&geo, &rules, &plan};
    SH_CHECK(geo.room_at(5, 5) != geo.room_at(5, 2) && geo.room_at(5, 5) >= 0);
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, ctx, 5, 5);
    SH_CHECK(sc::drawn_map_reveal(sheet, ctx, 5, 5));
    const auto seen = [&](float x, float z) {
        return std::binary_search(sheet.seen.begin(), sheet.seen.end(), sc::drawn_map_sample_key(x, z, 0.5f));
    };
    SH_CHECK(seen(4.75f, 0.0f) && seen(4.75f, 4.0f));  // the file's wall over the edge, and the edge
    const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {}, std::nullopt);
    int edge_lines = 0, file_wall = 0;
    for (const sc::DrawnMapLine& l : d.lines) {
        if (l.kind == sc::DrawnStroke::Edge) {
            edge_lines++;
            // The drop on the left of a to b: the walkway's south edge runs west, its north one east.
            SH_CHECK(near(l.a.z, l.b.z) && (near(l.a.z, 4.0f) ? l.b.x < l.a.x : l.b.x > l.a.x));
        }
        if (l.kind == sc::DrawnStroke::Wall && near(l.a.z, 0.0f) && near(l.b.z, 0.0f)) file_wall++;
    }
    SH_CHECK(edge_lines >= 2 && file_wall >= 2 && d.doors.size() == 1);  // the file's door parts its wall
}

// Floors: a room is on the floor of its ground's height, a storey each, whatever way Harry came; down its stairs he
// is a floor lower, the room reaches both floors and keeps stairs there; through the way at their foot the next room,
// as low, is on the lower floor, with no stairs at the way. Each floor shows its own rooms, the stairs as a sign up
// from below and down from above.
SH_TEST(screens_drawn_map_floors) {
    World w;
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    int level = sc::drawn_map_climb(sheet, w.ctx, {3, 3}, 0.0f, 0);
    SH_CHECK(level == 0 && sheet.rooms[0].has_height && sheet.rooms[0].floor == 0);
    level = sc::drawn_map_climb(sheet, w.ctx, {4, 3}, -1.0f, level);  // half a storey: the same floor
    SH_CHECK(level == 0 && sheet.stairs.empty());
    level = sc::drawn_map_climb(sheet, w.ctx, {5, 3}, -1.4f, level);  // down the stairs
    SH_CHECK(level == -1 && sheet.rooms[0].floor == -1 && sheet.rooms[0].floor_top == 0 && sheet.stairs.size() == 1);
    SH_CHECK(sheet.stairs[0].floor == -1);
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 3.0f}, {100.4f, 54.0f}, sc::DrawnMapCrossing::Passage);
    level = sc::drawn_map_climb(sheet, w.ctx, {100.4f, 54.0f}, -2.6f, level, false);
    SH_CHECK(level == -1 && sheet.rooms[1].floor == -1 && sheet.rooms[1].floor_top == -1 && sheet.stairs.size() == 1);
    // The same room first, from anywhere: the same floor.
    DrawnMapSheet other;
    sc::drawn_map_enter(other, w.ctx, 100.4f, 54.0f);
    SH_CHECK(sc::drawn_map_climb(other, w.ctx, {100.4f, 54.0f}, -2.6f, 2, false) == -1 && other.rooms[0].floor == -1);
    SH_CHECK(sc::drawn_map_floors(sheet) == std::make_pair(-1, 0));
    // Room B is drawn on the lower floor only, room A on both.
    const auto rooms_drawn = [&](const sc::DrawnMapDrawing& d) {
        bool a = false, b = false;
        for (const sc::DrawnMapLine& l : d.lines) {
            (l.a.x < 7.0f && l.a.x > -1.0f && l.a.z < 7.0f && l.a.z > -1.0f ? a : b) = true;
        }
        return std::make_pair(a, b);
    };
    sc::drawn_map_reveal(sheet, w.ctx, 3, 3);
    sc::drawn_map_reveal(sheet, w.ctx, 102, 54);
    const sc::DrawnMapDrawing lower = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt, -1);
    const sc::DrawnMapDrawing upper = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt, 0);
    SH_CHECK(rooms_drawn(lower) == std::make_pair(true, true) && rooms_drawn(upper) == std::make_pair(true, false));
    SH_CHECK(lower.signs.size() == 1 && lower.signs[0].sign == sc::DrawnMapSign::StairsUp);
    SH_CHECK(upper.signs.size() == 1 && upper.signs[0].sign == sc::DrawnMapSign::StairsDown);
    // The map's file puts room B on floor 2 whatever he did: it wins.
    World f;
    f.plan.rooms.push_back({{102, 54}, {}, 0.0f, false, {}, {}, std::array<int, 2>{2, 2}});
    DrawnMapSheet fixed;
    sc::drawn_map_enter(fixed, f.ctx, 102, 54);
    SH_CHECK(sc::drawn_map_climb(fixed, f.ctx, {102, 54}, 0.0f, 0) == 2 && fixed.rooms[0].floor == 2);
    SH_CHECK(sc::drawn_map_climb(fixed, f.ctx, {102, 54}, 5.0f, 2) == 2 && fixed.rooms[0].floor_top == 2);
    // A lift on floors 0 to 2, ridden from floor 2: he is on 2 in it, on the ground floor a storey and two lower.
    World l;
    l.plan.rooms.push_back({{102, 54}, {}, 0.0f, false, {}, {}, std::array<int, 2>{0, 2}});
    DrawnMapSheet lift;
    sc::drawn_map_enter(lift, l.ctx, 102, 54);
    SH_CHECK(sc::drawn_map_climb(lift, l.ctx, {102, 54}, 0.0f, 2, false) == 2);
    SH_CHECK(sc::drawn_map_climb(lift, l.ctx, {102, 54}, -5.0f, 2) == 0 && lift.rooms[0].floor == 0);
    // A lift the collision has once, at one height: it is on the floor he comes in from, every time he comes.
    World o;
    o.plan.rooms.push_back({{102, 54}, {}, 0.0f, false, {}, {}, std::array<int, 2>{0, 2}});
    o.geo.measure_ground([](float, float) { return std::optional<float>(0.0f); });
    DrawnMapSheet once;
    sc::drawn_map_enter(once, o.ctx, 102, 54);
    SH_CHECK(sc::drawn_map_climb(once, o.ctx, {102, 54}, 0.0f, 0, false) == 0);
    SH_CHECK(sc::drawn_map_climb(once, o.ctx, {102, 54}, 0.0f, 2, false) == 2);
    SH_CHECK(sc::drawn_map_climb(once, o.ctx, {102, 54}, 0.0f, 1, false) == 1 && once.rooms[0].floor_top == 2);
}

// A door Harry went through gets an arrow the way he went, both ways when he came back; a door he went through is
// never drawn locked.
SH_TEST(screens_drawn_map_doors_went_through) {
    World w;
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 3.0f}, {100.4f, 54.0f}, sc::DrawnMapCrossing::Door);
    SH_CHECK(sheet.doors.size() == 2 && sheet.doors[0].went_out && !sheet.doors[0].went_in);
    SH_CHECK(sheet.doors[1].went_in && !sheet.doors[1].went_out);
    sc::drawn_map_reveal(sheet, w.ctx, 3, 3);
    sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt);
    sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt);
    const auto bar_at_a = [&](const sc::DrawnMapDrawing& dd) -> const sc::DrawnMapDoorBar* {
        for (const sc::DrawnMapDoorBar& b : dd.doors) {
            if (near((b.a.x + b.b.x) * 0.5f, 6.0f, 0.2f) && near((b.a.z + b.b.z) * 0.5f, 3.0f, 0.2f)) return &b;
        }
        return nullptr;
    };
    const sc::DrawnMapDoorBar* bar = bar_at_a(d);
    SH_CHECK(bar != nullptr && bar->went_out && near(bar->out.x, 1.0f) && near(bar->out.z, 0.0f));
    sc::drawn_map_pass(sheet, w.ctx, {100.4f, 54.0f}, {5.6f, 3.0f}, sc::DrawnMapCrossing::Door);
    sc::drawn_map_mark(sheet, w.ctx, {5.6f, 3.0f}, DrawnMapMark::Locked);
    SH_CHECK(sheet.doors[0].went_out && sheet.doors[0].went_in && sheet.doors[0].mark == DrawnMapMark::Door);
    d = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt);
    bar = bar_at_a(d);
    SH_CHECK(bar != nullptr && bar->went_out && bar->went_in && !bar->locked);
    // Painted, the arrow puts graphite on the bar's middle beyond its own outline.
    const sc::DrawnMapStyle style;
    const sc::DrawnMapView view = sc::drawn_map_fit(d, style, 1.0f, 200.0f, 640, 480);
    const std::vector<std::uint8_t> with = sc::drawn_map_paint(d, style, view, 640, 480);
    sc::DrawnMapDrawing plain = d;
    for (sc::DrawnMapDoorBar& b : plain.doors) b.went_out = b.went_in = false;
    const std::vector<std::uint8_t> without = sc::drawn_map_paint(plain, style, view, 640, 480);
    SH_CHECK(with != without);
    // The arrow is red, as the game's own maps mark a door: the picture has red where it had none.
    SH_CHECK(red_pixels(with) > red_pixels(without));
}

// Harry sees his room within the radius, whatever stands in the way: a wall across it hides nothing of it.
SH_TEST(screens_drawn_map_reveal_radius) {
    std::vector<sc::DrawnWall> partition;
    // A wall across room A from x 3 at z 0 to z 4, both faces, and a low counter that hides nothing.
    partition.push_back({3, 0, 3, 4, -1, 0, 3});
    partition.push_back({3, 4, 3, 0, 1, 0, 3});
    partition.push_back({4.5f, 5, 5.5f, 5, 0, -1, 1});
    World w(partition);
    w.rules.whole_room = 0.0f;
    w.rules.reveal_radius = 5.5f;
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 1, 5);
    SH_CHECK(sc::drawn_map_reveal(sheet, w.ctx, 1, 5));
    const auto seen = [&](float x, float z) {
        return std::binary_search(sheet.seen.begin(), sheet.seen.end(), sc::drawn_map_sample_key(x, z, 0.5f));
    };
    SH_CHECK(seen(0.25f, 0.0f) && seen(0.0f, 3.25f) && seen(2.75f, 0.0f));
    SH_CHECK(seen(6.0f, 4.25f) && seen(3.0f, 1.25f));     // behind the partition, and the partition itself
    SH_CHECK(!seen(6.0f, 1.25f));                         // beyond the radius
    SH_CHECK(!sc::drawn_map_reveal(sheet, w.ctx, 1, 5));  // nothing new from the same place
    // Nothing of another room, however near.
    SH_CHECK(!seen(102.25f, 50.0f));
}

// Through a door into a room far away: the new room is turned and moved so its door meets the old one, wall to
// wall, and lies on the far side of the old room's wall.
SH_TEST(screens_drawn_map_places_rooms_through_doors) {
    World w;
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    SH_CHECK(sheet.rooms.size() == 1 && sheet.rooms[0].turn == 0 && sheet.rooms[0].offset_x == 0);
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 3.0f}, {102.0f, 50.4f}, sc::DrawnMapCrossing::Door);
    SH_CHECK(sheet.rooms.size() == 2 && sheet.rooms[1].turn == 3072);
    const sc::DrawnMapPoint door_b = placed(sheet, w.geo, {102.0f, 50.0f}, {102, 54});
    SH_CHECK(near(door_b.x, 6.0f) && near(door_b.z, 3.0f));
    const sc::DrawnMapPoint far_b = placed(sheet, w.geo, {102.0f, 57.9f}, {102, 54});
    SH_CHECK(near(far_b.x, 13.9f) && near(far_b.z, 3.0f));
    // B's south wall lies on A's east wall: its corners at z 1 and 5.
    const sc::DrawnMapPoint corner = placed(sheet, w.geo, {100.0f, 50.0f}, {102, 54});
    SH_CHECK(near(corner.x, 6.0f) && near(corner.z, 5.0f));
    SH_CHECK(sheet.doors.size() == 2);

    // On to C through B's north wall: the doors meet again, C on the far side of B's wall.
    sc::drawn_map_pass(sheet, w.ctx, {102.0f, 57.6f}, {200.4f, 2.0f}, sc::DrawnMapCrossing::Door);
    SH_CHECK(sheet.rooms.size() == 3);
    const sc::DrawnMapPoint b_door = placed(sheet, w.geo, {102.0f, 58.0f}, {102, 54});
    const sc::DrawnMapPoint c_door = placed(sheet, w.geo, {200.0f, 2.0f}, {203, 2});
    SH_CHECK(near(b_door.x, c_door.x) && near(b_door.z, c_door.z));
    const sc::DrawnMapPoint b_out = placed(sheet, w.geo, {102.0f, 57.0f}, {102, 54});
    const sc::DrawnMapPoint c_in = placed(sheet, w.geo, {201.0f, 2.0f}, {203, 2});
    SH_CHECK(near(c_in.x - c_door.x, c_door.x - b_out.x) && near(c_in.z - c_door.z, c_door.z - b_out.z));

    // Back again: the rooms keep their places.
    const std::vector<sh::game::DrawnMapRoom> rooms = sheet.rooms;
    sc::drawn_map_pass(sheet, w.ctx, {200.4f, 2.0f}, {102.0f, 57.6f}, sc::DrawnMapCrossing::Door);
    SH_CHECK(sheet.rooms == rooms && sheet.doors.size() == 4);
    // Rooms that meet door to door over nothing else stay flush, without a dashed line.
    SH_CHECK(!sheet.rooms[1].linked && !sheet.rooms[2].linked);
}

// A room whose door would meet the old room's door over a room already drawn is not forced in: it starts an island
// of its own in the nearest free space by its door, its door paired with the other by a dashed line; placed once, it
// stays.
SH_TEST(screens_drawn_map_islands_on_overlap) {
    std::vector<sc::DrawnWall> extra;
    box(extra, 600, 0, 604, 4);  // room H, its door in the west wall at z 2
    World w(extra);
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 3.0f}, {102.0f, 50.4f},
                       sc::DrawnMapCrossing::Door);  // B east of A: sheet x 6..14, z 1..5
    SH_CHECK(sheet.rooms[1].island == sheet.rooms[0].island && !sheet.rooms[1].linked);
    // Through A's east wall again, higher up: flush, H would lie on B.
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 5.5f}, {600.4f, 2.0f}, sc::DrawnMapCrossing::Door);
    SH_CHECK(sheet.rooms.size() == 3);
    const sh::game::DrawnMapRoom& h = sheet.rooms[2];
    SH_CHECK(h.linked && h.has_doors && h.island != sheet.rooms[0].island);
    const float ax = h.link_ax / 4096.0f, az = h.link_az / 4096.0f, bx = h.link_bx / 4096.0f, bz = h.link_bz / 4096.0f;
    // The door stands whole in its wall: its middle half a door off the corner.
    SH_CHECK(near(ax, 6.0f) && near(az, 6.0f - w.rules.door_width * 0.5f));
    // H's door is where the dashed line ends, and all of H lies clear of A (x 0..6, z 0..6) and B (x 6..14, z 1..5).
    const sc::DrawnMapPoint h_door = placed(sheet, w.geo, {600.0f, 2.0f}, {602, 2});
    SH_CHECK(near(h_door.x, bx) && near(h_door.z, bz));
    for (const sc::DrawnMapPoint corner : {sc::DrawnMapPoint{600, 0}, {604, 0}, {604, 4}, {600, 4}}) {
        const sc::DrawnMapPoint c = placed(sheet, w.geo, corner, {602, 2});
        // The gap is measured between the rooms' raster cells, which stop a cell short of their walls.
        const float gap = w.rules.island_gap - 0.5f;
        const auto off = [&](float x0, float z0, float x1, float z1) {
            return std::hypot(std::max({x0 - c.x, 0.0f, c.x - x1}), std::max({z0 - c.z, 0.0f, c.z - z1}));
        };
        SH_CHECK(off(0, 0, 6, 6) >= gap && off(6, 1, 14, 5) >= gap);
    }
    // Next to its door, not beyond the whole sheet: H (4 m) just past B's or A's edge.
    SH_CHECK(std::hypot(bx - ax, bz - az) < 4.0f + w.rules.island_gap + 6.0f);
    const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt);
    // Its pair: a dashed way from door to door, around A and B, each end at a door.
    SH_CHECK(d.links.size() == 1 && d.links[0].path.size() >= 2);
    // Back and forth again: nothing moves.
    const std::vector<sh::game::DrawnMapRoom> rooms = sheet.rooms;
    sc::drawn_map_pass(sheet, w.ctx, {600.4f, 2.0f}, {5.6f, 5.5f}, sc::DrawnMapCrossing::Door);
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 5.5f}, {600.4f, 2.0f}, sc::DrawnMapCrossing::Door);
    SH_CHECK(sheet.rooms == rooms);
}

// An island's door is paired with the other by a dashed way that bends around the rooms between them, never through
// their walls, and leaves both doors straight out of their rooms; so is a pair the map's file draws dashed.
SH_TEST(screens_drawn_map_island_links) {
    std::vector<sc::DrawnWall> extra;
    box(extra, 600, 0, 604, 4);  // room H, its door in the west wall at z 2
    World w(extra);
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    // Out through A's west wall into B, then again higher up into H, which would lie on B.
    sc::drawn_map_pass(sheet, w.ctx, {0.4f, 3.0f}, {102.0f, 50.4f}, sc::DrawnMapCrossing::Door);
    sc::drawn_map_pass(sheet, w.ctx, {0.4f, 5.5f}, {600.4f, 2.0f}, sc::DrawnMapCrossing::Door);
    SH_CHECK(sheet.rooms.size() == 3);
    const sh::game::DrawnMapRoom& h = sheet.rooms[2];
    SH_CHECK(h.linked && h.island != 0);
    sc::drawn_map_reveal(sheet, w.ctx, 3, 3);
    sc::drawn_map_reveal(sheet, w.ctx, 102, 54);
    const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt);
    SH_CHECK(d.labels.empty() && d.links.size() == 1);
    // The way crosses no wall drawn: every point but the ends lies off the rooms' walls.
    const sc::DrawnMapLink& way = d.links[0];
    SH_CHECK(way.path.size() >= 4);
    for (std::size_t i = 1; i + 1 < way.path.size(); i++) {
        SH_CHECK(!wall_line_near(d, way.path[i], 0.1f));
    }
    // Smooth: no corner sharper than a third of a turn anywhere along it.
    for (std::size_t i = 1; i + 1 < way.path.size(); i++) {
        const sc::DrawnMapPoint a = way.path[i - 1], b = way.path[i], c = way.path[i + 1];
        const float ux = b.x - a.x, uz = b.z - a.z, vx = c.x - b.x, vz = c.z - b.z;
        const float lu = std::hypot(ux, uz), lv = std::hypot(vx, vz);
        SH_CHECK(lu < 1e-4f || lv < 1e-4f || (ux * vx + uz * vz) / (lu * lv) > -0.5f);
    }
    // A pair of the map's file drawn dashed: a second way, and no letters anywhere.
    w.plan.links.push_back({{5.6f, 3.0f}, {101.0f, 50.4f}, sc::DrawnMapLinkDraw::Dashed});
    const sc::DrawnMapDrawing both = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt);
    SH_CHECK(both.labels.empty() && both.links.size() == 2);
    // A pair drawn as an arrow: one long arrow through both doors, which get none of their own.
    const auto paired = [](const sc::DrawnMapDrawing& g) {
        return std::count_if(g.doors.begin(), g.doors.end(), [](const sc::DrawnMapDoorBar& b) { return b.paired; });
    };
    SH_CHECK(paired(both) == 0);
    w.plan.links.push_back({{0.4f, 5.5f}, {600.4f, 2.0f}, sc::DrawnMapLinkDraw::Arrow});
    const sc::DrawnMapDrawing arrow = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt);
    SH_CHECK(arrow.links.size() == 3 && arrow.links[1].arrow && !arrow.links[0].arrow && paired(arrow) == 2);
    const auto plan = sc::DrawnMapPlan::parse(R"({"links": [{"from": [1, 1], "to": [2, 2], "draw": "arrow"}]})", "m");
    SH_CHECK(plan && plan.value().links[0].draw == sc::DrawnMapLinkDraw::Arrow);
}

// A map's file places a room itself, and a door it names does not place the room behind it.
SH_TEST(screens_drawn_map_plan_fixes_rooms) {
    World w;
    w.plan.rooms.push_back({{101, 51}, {40, 0}, 0, true, {}, {}, {}});
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 3.0f}, {102.0f, 50.4f}, sc::DrawnMapCrossing::Door);
    const sc::DrawnMapPoint p = placed(sheet, w.geo, {102.0f, 54.0f}, {102, 54});
    SH_CHECK(near(p.x, 142.0f) && near(p.z, 54.0f));

    World u;
    u.plan.no_link.push_back({6, 3});
    DrawnMapSheet other;
    sc::drawn_map_enter(other, u.ctx, 3, 3);
    sc::drawn_map_pass(other, u.ctx, {5.6f, 3.0f}, {102.0f, 50.4f}, sc::DrawnMapCrossing::Door);
    // Unlinked: the new room starts where Harry stood, unturned.
    const sc::DrawnMapPoint q = placed(other, u.geo, {102.0f, 50.4f}, {102, 54});
    SH_CHECK(other.rooms.size() == 2 && other.rooms[1].turn == 0 && near(q.x, 5.6f) && near(q.z, 3.0f));
}

// A layout the map's file declares: rooms placed within islands, the islands on the sheet. A room appears in its
// final place as soon as Harry is in it, whatever way he came; rooms it does not declare are placed as ever.
SH_TEST(screens_drawn_map_declared_layout) {
    const std::string text = R"({"enabled": true,
        "islands": [{"name": "north", "offset": [0, 40], "turn": 90}],
        "rooms": [{"at": [3, 3], "island": "north", "offset": [1, 2], "turn": 0, "label": "x.room"},
                  {"at": [102, 54], "island": "north", "offset": [-100, -40], "turn": 0}],
        "links": [{"from": [5.6, 3], "to": [102, 50.4], "draw": "dashed"}]})";
    const sh::Result<sc::DrawnMapPlan> plan = sc::DrawnMapPlan::parse(text, "m");
    SH_CHECK(plan && plan.value().islands.size() == 1 && plan.value().links.size() == 1);
    SH_CHECK(plan.value().links[0].draw == sc::DrawnMapLinkDraw::Dashed && plan.value().labels.size() == 1);
    World w;
    w.plan = plan.value();
    // A at (3, 3): moved by (1, 2) in the island, then turned a quarter (x, z) -> (-z, x) and moved by (0, 40).
    const auto a_at = [&](const DrawnMapSheet& sheet) { return placed(sheet, w.geo, {3, 3}, {3, 3}); };
    const auto b_at = [&](const DrawnMapSheet& sheet) { return placed(sheet, w.geo, {102, 54}, {102, 54}); };
    DrawnMapSheet one;  // A first, then through the door into B
    sc::drawn_map_enter(one, w.ctx, 3, 3);
    sc::drawn_map_pass(one, w.ctx, {5.6f, 3.0f}, {102.0f, 50.4f}, sc::DrawnMapCrossing::Door);
    DrawnMapSheet two;  // B first (a save point there), then on foot... into A through the door
    sc::drawn_map_enter(two, w.ctx, 102, 54);
    sc::drawn_map_pass(two, w.ctx, {102.0f, 50.4f}, {5.6f, 3.0f}, sc::DrawnMapCrossing::Door);
    SH_CHECK(near(a_at(one).x, -5.0f) && near(a_at(one).z, 44.0f));
    SH_CHECK(near(b_at(one).x, -14.0f) && near(b_at(one).z, 42.0f));
    SH_CHECK(near(a_at(two).x, a_at(one).x) && near(a_at(two).z, a_at(one).z));
    SH_CHECK(near(b_at(two).x, b_at(one).x) && near(b_at(two).z, b_at(one).z));
    SH_CHECK(one.rooms[0].island == -1 && !one.rooms[1].linked);
    // The file's dashed pair is drawn once both rooms are on the sheet.
    sc::drawn_map_reveal(one, w.ctx, 3, 3);
    SH_CHECK(sc::drawn_map_drawing(one, w.ctx, {}, std::nullopt).links.size() == 1);
    // A partial layout: C is not declared, so it is placed through its door as ever, next to B where B lies.
    DrawnMapSheet three = one;
    sc::drawn_map_pass(three, w.ctx, {102.0f, 57.6f}, {200.4f, 2.0f}, sc::DrawnMapCrossing::Door);
    SH_CHECK(three.rooms.size() == 3 && three.rooms[2].island == -1);
    const sc::DrawnMapPoint b_door = placed(three, w.geo, {102.0f, 58.0f}, {102, 54});
    const sc::DrawnMapPoint c_door = placed(three, w.geo, {200.0f, 2.0f}, {203, 2});
    SH_CHECK(near(b_door.x, c_door.x) && near(b_door.z, c_door.z));
    // Quarter turns only.
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"islands": [{"name": "n", "turn": 45}]})", "m"));
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"links": [{"from": [0, 0], "to": [1, 1], "draw": "dotted"}]})", "m"));
}

// The layout check names what the map's file gets wrong: a room or a door where there is none, an unknown island,
// two rooms of one floor over each other on the sheet, a joined pair of doors that do not meet.
SH_TEST(screens_drawn_map_layout_check) {
    World w;
    SH_CHECK(sc::drawn_map_check(w.ctx, {}).empty());
    w.plan.rooms.push_back({{3, 3}, {0, 0}, 0.0f, true, "nowhere", {}, std::nullopt});
    w.plan.rooms.push_back({{-50, -50}, {}, 0.0f, false, {}, {}, std::nullopt});
    w.plan.rooms.push_back({{102, 54}, {-100, -51}, 0.0f, true, {}, {}, std::nullopt});  // over A
    w.plan.links.push_back({{5.6f, 3.0f}, {102.0f, 50.4f}, sc::DrawnMapLinkDraw::Joined});
    w.plan.links.push_back({{3.0f, 3.0f}, {102.0f, 50.4f}, sc::DrawnMapLinkDraw::Joined});
    w.plan.hidden_rooms.push_back({-50, -50});
    const std::vector<sc::DrawnMapPoint> doors{{6.0f, 3.0f}, {102.0f, 50.0f}};
    const std::vector<std::string> lines = sc::drawn_map_check(w.ctx, doors);
    const auto has = [&](std::string_view part) {
        return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != l.npos; });
    };
    SH_CHECK(has("rooms[0]: no island \"nowhere\""));
    SH_CHECK(has("rooms[1]: no room at (-50.00, -50.00)"));
    SH_CHECK(has("rooms[0] and rooms[2] lie over each other"));
    SH_CHECK(has("links[1]: no door at (3.00, 3.00)") && has("links[0]: joined, but its doors lie"));
    SH_CHECK(has("hidden_rooms[0]: no room"));
    SH_CHECK(lines.size() == 6);
}

// Rooms and areas the map's file hides are never drawn: Harry standing there draws nothing, no door places them.
SH_TEST(screens_drawn_map_hidden) {
    World w;
    w.plan.hidden_rooms.push_back({102, 54});
    w.plan.hidden_areas.push_back({{4, 4}, {7, 4}, {7, 7}, {4, 7}});
    SH_CHECK(w.ctx.hidden(103, 57) && w.ctx.hidden(5, 5) && !w.ctx.hidden(3, 3));
    // Only a hidden room is a place without a map; a hidden corner of a room is just not drawn.
    SH_CHECK(w.ctx.in_hidden_room(103, 57) && !w.ctx.in_hidden_room(5, 5) && !w.ctx.in_hidden_room(3, 3));
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 3.0f}, {102.0f, 50.4f}, sc::DrawnMapCrossing::Door);
    SH_CHECK(sheet.rooms.size() == 1);
    SH_CHECK(sc::drawn_map_enter(sheet, w.ctx, 102, 54) == -1 && !sc::drawn_map_reveal(sheet, w.ctx, 102, 54));
    SH_CHECK(sheet.rooms.size() == 1);
    // A's walls in the hidden corner are left out.
    sc::drawn_map_reveal(sheet, w.ctx, 3, 3);
    const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt);
    SH_CHECK(wall_line_near(d, {0.0f, 3.0f}, 0.1f) && !wall_line_near(d, {6.0f, 5.5f}, 0.3f) &&
             !wall_line_near(d, {5.5f, 6.0f}, 0.3f));
    // The parser takes boxes and polygons.
    const sh::Result<sc::DrawnMapPlan> plan = sc::DrawnMapPlan::parse(
        R"({"hidden_rooms": [[1, 2]], "hidden_areas": [[0, 0, 2, 2], [[0, 0], [3, 0], [0, 3]]]})", "m");
    SH_CHECK(plan && plan.value().hidden_areas.size() == 2 && plan.value().hidden_areas[0].size() == 4);
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"hidden_areas": [[[0, 0], [1, 1]]]})", "m"));
}

// A room no longer than the rule is drawn whole as Harry steps in; a longer one by what lies within the radius.
SH_TEST(screens_drawn_map_small_rooms_whole) {
    std::vector<sc::DrawnWall> partition;
    partition.push_back({3, 0, 3, 4, -1, 0, 3});
    partition.push_back({3, 4, 3, 0, 1, 0, 3});
    box(partition, 300, 0, 330, 30);  // a hall 30 m across
    World w(partition);
    w.rules.whole_room = 9.0f;
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 1, 5);
    SH_CHECK(sc::drawn_map_reveal(sheet, w.ctx, 1, 5));
    const auto seen = [&](float x, float z) {
        return std::binary_search(sheet.seen.begin(), sheet.seen.end(), sc::drawn_map_sample_key(x, z, 0.5f));
    };
    SH_CHECK(seen(6.0f, 1.25f) && seen(5.75f, 0.0f) && seen(0.0f, 0.25f));  // behind the partition too
    SH_CHECK(!seen(102.25f, 50.0f));
    sc::drawn_map_enter(sheet, w.ctx, 302, 2);
    sc::drawn_map_reveal(sheet, w.ctx, 302, 2);
    SH_CHECK(seen(300.0f, 2.25f) && !seen(329.75f, 30.0f));  // the far corner is beyond the radius
}

// A floor's edge is drawn in the room whose ground it is the edge of, at a real drop: the pit in the room's floor.
// The edge of another floor (a sill along the wall, a storey up: the top of a wall is a floor of the collision too)
// is no drop of this room: from below it is the wall that floor stands on.
SH_TEST(screens_drawn_map_edges_of_the_rooms_floor) {
    sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    rules.whole_room = 100.0f;
    // A room 0..12 x 0..8; a sill 2 m up along its north wall (z 7.5..8); a pit 3 m deep in its floor.
    const sc::DrawnGround ground = [](float x, float z) -> std::optional<float> {
        if (x < 0 || x > 12 || z < 0 || z > 8) return std::nullopt;
        if (z > 7.5f) return 2.0f;
        if (x > 4 && x < 8 && z > 2 && z < 4) return -3.0f;
        return 0.0f;
    };
    std::vector<sc::DrawnEdge> edges;
    edges.push_back({0, 0, 12, 0, 0, 1, 3});
    edges.push_back({12, 0, 12, 8, -1, 0, 3});
    edges.push_back({12, 8, 0, 8, 0, -1, 3});
    edges.push_back({0, 8, 0, 0, 1, 0, 3});
    edges.push_back({0, 7.5f, 12, 7.5f, 0, 1, 2.0f});  // the sill's border, its floor to the north
    edges.push_back({4, 2, 8, 2, 0, -1, 0});           // the pit's borders, the room's floor around them
    edges.push_back({8, 2, 8, 4, 1, 0, 0});
    edges.push_back({8, 4, 4, 4, 0, 1, 0});
    edges.push_back({4, 4, 4, 2, -1, 0, 0});
    const std::vector<sc::DrawnWall> walls = sc::drawn_map_walls(edges, ground, rules);
    int rims = 0;
    for (const sc::DrawnWall& w : walls) rims += w.edge ? 1 : 0;
    SH_CHECK(rims == 5);
    sc::DrawnMapPlan plan;
    sc::DrawnMapGeometry geo;
    geo.build(walls, {}, rules, {});
    geo.measure_ground(ground);
    const sc::DrawnMapContext ctx{&geo, &rules, &plan};
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, ctx, 2, 5);
    SH_CHECK(sc::drawn_map_reveal(sheet, ctx, 2, 5));
    const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {}, std::nullopt);
    int pit = 0, sill = 0;
    for (const sc::DrawnMapLine& l : d.lines) {
        if (l.kind != sc::DrawnStroke::Edge) continue;
        const sc::DrawnMapPoint m{(l.a.x + l.b.x) * 0.5f, (l.a.z + l.b.z) * 0.5f};
        pit += m.x >= 3.9f && m.x <= 8.1f && m.z >= 1.9f && m.z <= 4.1f ? 1 : 0;
        sill += near(m.z, 7.5f, 0.2f) ? 1 : 0;
    }
    SH_CHECK(pit >= 4 && sill == 0 && count(d, sc::DrawnStroke::Edge) == pit);
    // The sill's face closes the room; nothing of the room is drawn beyond it.
    SH_CHECK(wall_line_near(d, {6, 7.5f}, 0.1f) && wall_line_near(d, {6, 0}, 0.1f));
    for (const sc::DrawnMapLine& l : d.lines) {
        SH_CHECK(l.a.z <= 7.6f && l.b.z <= 7.6f);
    }
}

// A floor that stops short of its room's walls (the collision leaves the foot of the walls open) has no drop to
// draw: its rim is the room's wall, a plain line, and nothing is drawn outside it.
SH_TEST(screens_drawn_map_floor_rim_is_the_wall) {
    sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    rules.whole_room = 100.0f;
    const sc::DrawnGround ground = [](float x, float z) -> std::optional<float> {
        if (x < 0 || x > 10 || z < 0 || z > 6) return std::nullopt;
        return x > 0.5f && x < 9.5f && z > 0.5f && z < 5.5f ? 0.0f : -2.0f;
    };
    std::vector<sc::DrawnEdge> edges;
    edges.push_back({0, 0, 10, 0, 0, 1, 3});
    edges.push_back({10, 0, 10, 6, -1, 0, 3});
    edges.push_back({10, 6, 0, 6, 0, -1, 3});
    edges.push_back({0, 6, 0, 0, 1, 0, 3});
    edges.push_back({0.5f, 0.5f, 9.5f, 0.5f, 0, 1, 0});
    edges.push_back({9.5f, 0.5f, 9.5f, 5.5f, -1, 0, 0});
    edges.push_back({9.5f, 5.5f, 0.5f, 5.5f, 0, -1, 0});
    edges.push_back({0.5f, 5.5f, 0.5f, 0.5f, 1, 0, 0});
    const std::vector<sc::DrawnWall> walls = sc::drawn_map_walls(edges, ground, rules);
    sc::DrawnMapPlan plan;
    sc::DrawnMapGeometry geo;
    geo.build(walls, {}, rules, {});
    geo.measure_ground(ground);
    const sc::DrawnMapContext ctx{&geo, &rules, &plan};
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, ctx, 5, 3);
    SH_CHECK(sc::drawn_map_reveal(sheet, ctx, 5, 3));
    const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {}, std::nullopt);
    SH_CHECK(count(d, sc::DrawnStroke::Edge) == 0 && count(d, sc::DrawnStroke::Wall) >= 4);
    SH_CHECK(wall_line_near(d, {5, 0.5f}, 0.1f) && wall_line_near(d, {9.5f, 3}, 0.1f));
    for (const sc::DrawnMapLine& l : d.lines) {
        for (const sc::DrawnMapPoint q : {l.a, l.b}) {
            SH_CHECK(q.x >= 0.4f && q.x <= 9.6f && q.z >= 0.4f && q.z <= 5.6f);
        }
    }
}

// Long corridors are not chained end to end: a corridor behind a corridor's door starts an island of its own,
// paired with that door, where a room behind the same door would go on flush. Without the rule both go on flush.
SH_TEST(screens_drawn_map_corridors_stand_apart) {
    for (const bool rule : {true, false}) {
        sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
        rules.corridor_length = rule ? 12.0f : 0.0f;
        rules.corridor_aspect = 2.0f;
        std::vector<sc::DrawnWall> walls;
        box(walls, 0, 0, 20, 3);      // corridor P, its door in the east end
        box(walls, 100, 0, 103, 20);  // corridor Q, its door in the south end
        box(walls, 200, 0, 204, 4);   // room R, its door in the west wall
        sc::DrawnMapPlan plan;
        sc::DrawnMapGeometry geo;
        geo.build(walls, {}, rules, {});
        const sc::DrawnMapContext ctx{&geo, &rules, &plan};
        DrawnMapSheet corridor, room;
        sc::drawn_map_enter(corridor, ctx, 10, 1.5f);
        sc::drawn_map_pass(corridor, ctx, {19.6f, 1.5f}, {101.5f, 0.4f}, sc::DrawnMapCrossing::Door);
        SH_CHECK(corridor.rooms.size() == 2);
        SH_CHECK(corridor.rooms[1].linked == rule && (corridor.rooms[1].island != corridor.rooms[0].island) == rule);
        const sc::DrawnMapPoint q_door = placed(corridor, geo, {101.5f, 0.0f}, {101.5f, 10});
        SH_CHECK((near(q_door.x, 20.0f) && near(q_door.z, 1.5f)) == !rule);
        sc::drawn_map_enter(room, ctx, 10, 1.5f);
        sc::drawn_map_pass(room, ctx, {19.6f, 1.5f}, {200.4f, 2.0f}, sc::DrawnMapCrossing::Door);
        const sc::DrawnMapPoint r_door = placed(room, geo, {200.0f, 2.0f}, {202, 2});
        SH_CHECK(room.rooms.size() == 2 && !room.rooms[1].linked && near(r_door.x, 20.0f) && near(r_door.z, 1.5f));
    }
}

// Rooms that share no floor never show on one sheet: a room behind a door goes on flush although a room of another
// floor lies there; one of its own floor there sets it apart. Doors paired across floors get no line.
SH_TEST(screens_drawn_map_floors_may_lie_over_each_other) {
    for (const int other_floor : {1, 0}) {
        std::vector<sc::DrawnWall> extra;
        box(extra, 300, 0, 306, 6);  // room D, laid by the file where C would go: sheet x 6..12, z 0..6
        World w(extra);
        w.plan.rooms.push_back({{303, 3}, {-294, 0}, 0.0f, true, {}, {}, std::array<int, 2>{other_floor, other_floor}});
        w.plan.rooms.push_back({{3, 3}, {}, 0.0f, false, {}, {}, std::array<int, 2>{0, 0}});
        w.plan.rooms.push_back({{203, 2}, {}, 0.0f, false, {}, {}, std::array<int, 2>{0, 0}});
        DrawnMapSheet sheet;
        sc::drawn_map_enter(sheet, w.ctx, 303, 3);
        sc::drawn_map_enter(sheet, w.ctx, 3, 3);
        sc::drawn_map_pass(sheet, w.ctx, {5.6f, 3.0f}, {200.4f, 2.0f}, sc::DrawnMapCrossing::Door);
        SH_CHECK(sheet.rooms.size() == 3);
        const sc::DrawnMapPoint c_door = placed(sheet, w.geo, {200.0f, 2.0f}, {203, 2});
        const bool flush = near(c_door.x, 6.0f) && near(c_door.z, 3.0f);
        SH_CHECK(flush == (other_floor == 1) && sheet.rooms[2].linked == (other_floor == 0));
    }
    // A door pair across floors: each door on its own floor, no line and no letter.
    World w;
    w.plan.rooms.push_back({{3, 3}, {}, 0.0f, false, {}, {}, std::array<int, 2>{0, 0}});
    w.plan.rooms.push_back({{203, 2}, {}, 0.0f, false, {}, {}, std::array<int, 2>{1, 1}});
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    int level = sc::drawn_map_climb(sheet, w.ctx, {3, 3}, 0.0f, 0, false);
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 3.0f}, {200.4f, 2.0f}, sc::DrawnMapCrossing::Door);
    level = sc::drawn_map_climb(sheet, w.ctx, {200.4f, 2.0f}, 0.0f, level, false);
    SH_CHECK(level == 1 && sheet.rooms[1].floor == 1);
    sc::drawn_map_reveal(sheet, w.ctx, 3, 3);
    sc::drawn_map_reveal(sheet, w.ctx, 203, 2);
    for (const int floor : {0, 1}) {
        const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt, floor);
        SH_CHECK(d.labels.empty() && d.links.empty() && d.doors.size() == 1);
    }
}

// Stairs: where a room's ground slopes a flight is drawn, steps across it from its low end to its high one; it leads
// to the end an open way of the events is by. A room with a chest and a cupboard beside it (the ground rises once at
// each and is level again) has none.
SH_TEST(screens_drawn_map_flight_of_stairs) {
    sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    rules.whole_room = 100.0f;
    std::vector<sc::DrawnWall> walls;
    box(walls, 0, 0, 10, 2);     // a corridor: level to x 4, then steps down to -2 at x 8, level again
    box(walls, 100, 0, 106, 6);  // a room with a chest 0.6 high and a cupboard 1.2 high beside it
    const sc::DrawnGround ground = [](float x, float z) -> std::optional<float> {
        if (x < 0 || z < 0 || z > 6 || (x < 100 && (x > 10 || z > 2)) || x > 106) return std::nullopt;
        if (x >= 100)
            return z <= 1 || z >= 5 ? 0.0f : x > 100.5f && x < 102.5f ? 0.6f : x >= 102.5f && x < 104.5f ? 1.2f : 0.0f;
        return x <= 4 ? 0.0f : x >= 8 ? -2.0f : -std::floor((x - 4) / 0.25f) * 0.125f;
    };
    sc::DrawnMapPlan plan;
    sc::DrawnMapGeometry geo;
    geo.build(walls, {}, rules, {});
    geo.measure_ground(ground);
    SH_CHECK(geo.flights().size() == 1);
    const sc::DrawnFlight f = geo.flights().at(0);
    SH_CHECK(f.room == geo.room_at(5, 1) && near(f.high.x, 4.0f, 0.6f) && near(f.low.x, 8.0f, 0.6f));
    SH_CHECK(near(f.low.z, 1.0f, 0.2f) && near(f.high.z, 1.0f, 0.2f) && f.width > 1.2f && f.width <= 2.0f);
    const std::vector<sc::DrawnMapPoint> ways{{8.5f, 1.0f}};
    for (const bool way : {false, true}) {
        sc::DrawnMapContext ctx{&geo, &rules, &plan};
        ctx.ways = way ? &ways : nullptr;
        DrawnMapSheet sheet;
        sc::drawn_map_enter(sheet, ctx, 2, 1);
        sc::drawn_map_enter(sheet, ctx, 101, 1);
        const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {}, std::nullopt);
        SH_CHECK(d.flights.size() == 1 && d.flights[0].down == way && near(d.flights[0].low.x, f.low.x));
    }
}

// Lockers: collision as tall as a wall that the map's file calls furniture is drawn as furniture and cuts no room,
// so the room's own wall behind it is drawn.
SH_TEST(screens_drawn_map_furniture_of_the_file) {
    for (const bool lockers : {false, true}) {
        sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
        rules.whole_room = 100.0f;
        std::vector<sc::DrawnWall> walls;
        box(walls, 0, 0, 10, 6);
        walls.push_back({0, 1, 8, 1, 0, 1, sc::kDrawnFullWall});  // the lockers' front, along the south wall
        walls.push_back({8, 1, 8, 0, -1, 0, sc::kDrawnFullWall});
        std::vector<sc::DrawnMapBox> furniture;
        if (lockers) furniture.push_back({-0.1f, 0.3f, 8.1f, 1.1f});
        sc::DrawnMapPlan plan;
        sc::DrawnMapGeometry geo;
        geo.build(walls, {}, rules, {}, {}, furniture);
        const sc::DrawnMapContext ctx{&geo, &rules, &plan};
        SH_CHECK((geo.room_at(4, 0.5f) == geo.room_at(5, 3)) == lockers);
        DrawnMapSheet sheet;
        sc::drawn_map_enter(sheet, ctx, 5, 3);
        SH_CHECK(sc::drawn_map_reveal(sheet, ctx, 5, 3));
        const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {}, std::nullopt);
        SH_CHECK((count(d, sc::DrawnStroke::Furniture) >= 2) == lockers);
        SH_CHECK(wall_line_near(d, {4, 0}, 0.1f) == lockers && wall_line_near(d, {4, 1}, 0.1f) == !lockers);
    }
}

// A room's outline is straight: a locker along a wall and a bulge of the wall lie inside it as light lines, the wall
// runs on behind them, and a door on the bulge is a bar along the outline. A map of open ground (the file's
// "straight": false) is drawn as the collision has it.
SH_TEST(screens_drawn_map_straight_outline) {
    for (const bool straight : {true, false}) {
        sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
        std::vector<sc::DrawnWall> walls;
        // 0..10 x 0..6; the east wall bulges in by 0.1 between z 2 and 4.
        walls.push_back({0, 0, 10, 0, 0, 1, 3});
        walls.push_back({10, 0, 10, 2, -1, 0, 3});
        walls.push_back({10, 2, 9.9f, 2.4f, -1, 0, 3});
        walls.push_back({9.9f, 2.4f, 9.9f, 3.6f, -1, 0, 3});
        walls.push_back({9.9f, 3.6f, 10, 4, -1, 0, 3});
        walls.push_back({10, 4, 10, 6, -1, 0, 3});
        walls.push_back({10, 6, 0, 6, 0, -1, 3});
        walls.push_back({0, 6, 0, 0, 1, 0, 3});
        // A locker as tall as the walls along the south wall, x 2..8, 0.8 deep.
        walls.push_back({2, 0.8f, 8, 0.8f, 0, 1, 3});
        walls.push_back({2, 0, 2, 0.8f, -1, 0, 3});
        walls.push_back({8, 0.8f, 8, 0, 1, 0, 3});
        const sc::DrawnGround ground = [](float x, float z) -> std::optional<float> {
            if (x < 0 || x > 10 || z < 0 || z > 6) return std::nullopt;
            return x > 2 && x < 8 && z < 0.8f ? 1.9f : 0.0f;
        };
        sc::DrawnMapPlan plan;
        plan.straight = straight;
        sc::DrawnMapGeometry geo;
        geo.build(walls, {}, rules, {}, {}, {}, plan.straight);
        geo.measure_ground(ground);
        const sc::DrawnMapContext ctx{&geo, &rules, &plan};
        DrawnMapSheet sheet;
        sc::drawn_map_enter(sheet, ctx, 5, 3);
        SH_CHECK(sc::drawn_map_reveal(sheet, ctx, 5, 3));
        const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {{9.9f, 3.0f}}, std::nullopt);
        bool slanted = false, locker = false;
        for (const sc::DrawnMapLine& l : d.lines) {
            slanted = slanted || (l.kind == sc::DrawnStroke::Wall && !near(l.a.x, l.b.x) && !near(l.a.z, l.b.z));
            locker = locker || (l.kind == sc::DrawnStroke::Furniture && near(l.a.z, 0.8f) && near(l.b.z, 0.8f));
        }
        SH_CHECK(slanted == !straight && locker == straight);
        // The south wall behind the locker, the east wall straight through the bulge (less the door's opening).
        SH_CHECK(wall_line_near(d, {5, 0}, 0.05f) == straight && wall_line_near(d, {5, 0.8f}, 0.05f) == !straight);
        SH_CHECK(wall_line_near(d, {10, 2.2f}, 0.02f) == straight && wall_line_near(d, {10, 3.8f}, 0.02f) == straight);
        SH_CHECK(d.doors.size() == 1);
        if (straight && d.doors.size() == 1) {
            SH_CHECK(near(d.doors[0].a.x, 10.0f) && near(d.doors[0].b.x, 10.0f));
            SH_CHECK(near(std::fabs(d.doors[0].a.z - d.doors[0].b.z), rules.door_width));
        }
    }
    const auto open = sc::DrawnMapPlan::parse(R"({"straight": false})", "m");
    SH_CHECK(open && !open.value().straight && sc::DrawnMapPlan::parse("{}", "m").value().straight);
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"straight": 1})", "m"));
    const auto notch = sc::DrawnMapRules::parse(R"({"rooms": {"notch": 0.75}})");
    SH_CHECK(notch && near(notch.value().notch, 0.75f));
}

// A door the events show lies on its leaf, in the wall's thickness: where the collision has the top of the wall as a
// floor of its own, the door is still the room's, drawn as soon as the room is, before Harry goes through it.
SH_TEST(screens_drawn_map_event_door_in_thick_wall) {
    sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    std::vector<sc::DrawnWall> walls;
    box(walls, 0, 0, 6, 6);
    std::vector<sc::DrawnWall> outer;
    box(outer, -0.6f, -0.6f, 6.6f, 6.6f);
    for (const sc::DrawnWall& w : outer) {
        walls.push_back({w.ax, w.az, w.bx, w.bz, -w.nx, -w.nz, w.height});  // the wall's top lies inside this outline
    }
    const sc::DrawnGround ground = [](float x, float z) -> std::optional<float> {
        if (x < -0.6f || x > 6.6f || z < -0.6f || z > 6.6f) return std::nullopt;
        return x > 0 && x < 6 && z > 0 && z < 6 ? 0.0f : 3.0f;
    };
    sc::DrawnMapPlan plan;
    sc::DrawnMapGeometry geo;
    geo.build(walls, {}, rules, {});
    geo.measure_ground(ground);
    const sc::DrawnMapContext ctx{&geo, &rules, &plan};
    SH_CHECK(geo.room_at(6.3f, 3.0f) != geo.room_at(3, 3) && geo.room_at(6.3f, 3.0f) >= 0);
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, ctx, 3, 3);
    sc::drawn_map_reveal(sheet, ctx, 3, 3);
    const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {{6.3f, 3.0f}}, std::nullopt);
    SH_CHECK(d.doors.size() == 1);
    if (d.doors.size() == 1) {
        SH_CHECK(near(d.doors[0].a.x, 6.0f) && near(d.doors[0].b.x, 6.0f) && !d.doors[0].went_out);
        SH_CHECK(near((d.doors[0].a.z + d.doors[0].b.z) * 0.5f, 3.0f));
    }
}

// A pit by a wall is a hole in the room's floor: its rim is drawn as a drop and the wall runs on behind it.
SH_TEST(screens_drawn_map_pit_by_the_wall) {
    sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    const sc::DrawnGround ground = [](float x, float z) -> std::optional<float> {
        if (x < 0 || x > 10 || z < 0 || z > 6) return std::nullopt;
        return x > 4 && x < 7 && z < 1 ? -3.0f : 0.0f;
    };
    std::vector<sc::DrawnEdge> edges;
    edges.push_back({0, 0, 10, 0, 0, 1, 3});
    edges.push_back({10, 0, 10, 6, -1, 0, 3});
    edges.push_back({10, 6, 0, 6, 0, -1, 3});
    edges.push_back({0, 6, 0, 0, 1, 0, 3});
    // The pit, x 4..7 from the south wall to z 1: the floor's borders around it, level with the floor.
    edges.push_back({4, 1, 7, 1, 0, 1, 0});
    edges.push_back({4, 0, 4, 1, -1, 0, 0});
    edges.push_back({7, 1, 7, 0, 1, 0, 0});
    const std::vector<sc::DrawnWall> walls = sc::drawn_map_walls(edges, ground, rules);
    sc::DrawnMapPlan plan;
    sc::DrawnMapGeometry geo;
    geo.build(walls, {}, rules, {});
    geo.measure_ground(ground);
    const sc::DrawnMapContext ctx{&geo, &rules, &plan};
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, ctx, 5, 3);
    SH_CHECK(sc::drawn_map_reveal(sheet, ctx, 5, 3));
    const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {}, std::nullopt);
    SH_CHECK(wall_line_near(d, {5.5f, 0}, 0.05f) && !wall_line_near(d, {5.5f, 1}, 0.2f));
    int rim = 0;
    for (const sc::DrawnMapLine& l : d.lines) {
        rim += l.kind == sc::DrawnStroke::Edge && near((l.a.z + l.b.z) * 0.5f, 1.0f, 0.05f) ? 1 : 0;
    }
    SH_CHECK(rim >= 1 && count(d, sc::DrawnStroke::Edge) >= 3);
}

// A lift: its call button starts the same ride as its door and is no door (the map's file hides it); what Harry
// reads at the button is marked on the door: the message that the lift does not work locks it in red, and going
// through the door later clears the mark and leaves the red arrow of a door he went through.
SH_TEST(screens_drawn_map_lift_door_and_message) {
    World w;
    w.plan.hide_doors.push_back({6.0f, 1.5f});
    w.plan.messages.push_back({"m.the_lift_does_not_work", DrawnMapMark::Locked});
    const std::vector<sc::DrawnMapPoint> doors =
        sc::drawn_map_event_doors({{6.0f, 3.0f}, {6.0f, 3.1f}, {6.0f, 1.5f}}, &w.plan, w.rules);
    SH_CHECK(doors.size() == 1 && near(doors[0].x, 6.0f) && near(doors[0].z, 3.0f));
    const sc::DrawnMapPoint at_button = sc::drawn_map_door_of(doors, {6.0f, 1.5f}, w.rules);
    SH_CHECK(near(at_button.z, 3.0f));
    const sc::DrawnMapPoint far = sc::drawn_map_door_of(doors, {0.0f, 0.0f}, w.rules);
    SH_CHECK(near(far.x, 0.0f) && near(far.z, 0.0f));
    w.ctx.doors = &doors;
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    sc::drawn_map_reveal(sheet, w.ctx, 3, 3);
    sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, w.ctx, doors, std::nullopt);
    SH_CHECK(d.doors.size() == 1 && !d.doors[0].locked && !d.doors[0].went_out);
    const sc::DrawnMapMark mark = *w.plan.message_mark("m.the_lift_does_not_work");
    sc::drawn_map_mark(sheet, w.ctx, {at_button.x - 0.3f, at_button.z}, mark);
    d = sc::drawn_map_drawing(sheet, w.ctx, doors, std::nullopt);
    SH_CHECK(d.doors.size() == 1 && d.doors[0].locked && count(d, sc::DrawnStroke::Jammed) == 0);
    const sc::DrawnMapStyle& style = w.rules.style;
    const sc::DrawnMapView view = sc::drawn_map_fit(d, style, style.min_scale, style.max_scale, 320, 240);
    const int locked_red = red_pixels(sc::drawn_map_paint(d, style, view, 320, 240));
    SH_CHECK(locked_red > 0);
    // Boarding from beside the button: the way goes through the door the events show, not the wall he faced.
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 1.8f}, {200.4f, 2.0f}, sc::DrawnMapCrossing::Door, 1.5708f);
    d = sc::drawn_map_drawing(sheet, w.ctx, doors, std::nullopt);
    int through = 0, locked = 0;
    for (const sc::DrawnMapDoorBar& bar : d.doors) {
        through += bar.went_out || bar.went_in ? 1 : 0;
        locked += bar.locked ? 1 : 0;
    }
    // The lift's door and the hall's meet: one bar, one arrow.
    SH_CHECK(d.doors.size() == 1 && through == 1 && locked == 0);
    const sc::DrawnMapPoint lift_door = placed(sheet, w.geo, {200.0f, 2.0f}, {203, 2});
    SH_CHECK(near(lift_door.x, 6.0f) && near(lift_door.z, 3.0f));
    SH_CHECK(red_pixels(sc::drawn_map_paint(
                 d, style, sc::drawn_map_fit(d, style, style.min_scale, style.max_scale, 320, 240), 320, 240)) > 0);
}

// A room the map's file puts on several floors (a lift) is drawn whole on each of them, at the same place.
SH_TEST(screens_drawn_map_room_on_every_floor) {
    World w;
    w.plan.rooms.push_back({{3, 3}, {}, 0.0f, false, {}, {}, std::array<int, 2>{0, 2}});
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    sc::drawn_map_climb(sheet, w.ctx, {3, 3}, 0.0f, 0, false);
    sc::drawn_map_reveal(sheet, w.ctx, 3, 3);
    for (int floor = 0; floor <= 2; floor++) {
        const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt, floor);
        SH_CHECK(wall_line_near(d, {6, 3}, 0.1f) && wall_line_near(d, {0, 3}, 0.1f));
    }
    SH_CHECK(!wall_line_near(sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt, 3), {6, 3}, 0.1f));
}

// Walls a few degrees off the sheet's axes are drawn on them: a square room stays square.
SH_TEST(screens_drawn_map_walls_on_axes) {
    std::vector<sc::DrawnWall> walls;
    walls.push_back({0, 0, 8, 0.25f, 0, 1, 3});  // under 2 degrees off
    walls.push_back({8, 0.25f, 8, 6, -1, 0, 3});
    walls.push_back({8, 6, 0, 6, 0, -1, 3});
    walls.push_back({0, 6, 0, 0, 1, 0, 3});
    const sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    sc::DrawnMapPlan plan;
    sc::DrawnMapGeometry geo;
    geo.build(walls, {}, rules, {});
    const sc::DrawnMapContext ctx{&geo, &rules, &plan};
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, ctx, 4, 3);
    sc::drawn_map_reveal(sheet, ctx, 4, 3);
    const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {}, std::nullopt);
    SH_CHECK(!d.lines.empty());
    for (const sc::DrawnMapLine& l : d.lines) {
        SH_CHECK(near(l.a.x, l.b.x, 1e-4f) || near(l.a.z, l.b.z, 1e-4f));
    }
}

// The export writes the sheet's layout as a map's file that reads back and places the rooms where they are.
SH_TEST(screens_drawn_map_export) {
    std::vector<sc::DrawnWall> extra;
    box(extra, 600, 0, 604, 4);
    World w(extra);
    w.plan.hidden_rooms.push_back({202, 2});
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 3.0f}, {102.0f, 50.4f}, sc::DrawnMapCrossing::Door);
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 5.5f}, {600.4f, 2.0f}, sc::DrawnMapCrossing::Door);
    const std::string text = sc::drawn_map_export(sheet, w.ctx);
    const sh::Result<sc::DrawnMapPlan> back = sc::DrawnMapPlan::parse(text, "m");
    SH_CHECK(back && back.value().enabled && back.value().rooms.size() == 3 && back.value().islands.size() == 2);
    SH_CHECK(back.value().links.size() == 2 && back.value().hidden_rooms.size() == 1);
    SH_CHECK(back.value().links[0].draw == sc::DrawnMapLinkDraw::Joined &&
             back.value().links[1].draw == sc::DrawnMapLinkDraw::Dashed);
    // Laid out by the export, the rooms land where they were, whatever the way in.
    World again(extra);
    again.plan = back.value();
    SH_CHECK(sc::drawn_map_check(again.ctx, {{6, 3}, {102, 50}, {6, 5.5f}, {600, 2}}).empty());
    DrawnMapSheet fresh;
    sc::drawn_map_enter(fresh, again.ctx, 602, 2);
    const sc::DrawnMapPoint h0 = placed(sheet, w.geo, {600, 0}, {602, 2});
    const sc::DrawnMapPoint h1 = placed(fresh, again.geo, {600, 0}, {602, 2});
    SH_CHECK(near(h0.x, h1.x, 0.02f) && near(h0.z, h1.z, 0.02f));
}

// The drawing: seen walls with the door openings left out, jambs at the openings, red marks of tried doors; Harry's
// arrow where he stands, turned with his room (the host draws it over the picture).
SH_TEST(screens_drawn_map_drawing) {
    World w;
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    sc::drawn_map_reveal(sheet, w.ctx, 3, 3);
    sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, w.ctx, {}, sc::DrawnMapPose{3, 3, 0});
    SH_CHECK(d.any && wall_line_near(d, {6, 3}, 0.1f) && wall_line_near(d, {0, 3}, 0.1f));
    SH_CHECK(d.doors.empty() && d.circles.size() == 1);
    SH_CHECK(d.harry && near(d.harry_at.x, 3) && near(d.harry_angle, 0));

    // A door the map's events show: an opening with its jambs once the wall is seen.
    d = sc::drawn_map_drawing(sheet, w.ctx, {{5.5f, 3.0f}, {150.0f, 150.0f}}, std::nullopt);
    SH_CHECK(!wall_line_near(d, {6, 3}, 0.3f) && wall_line_near(d, {6, 1}, 0.1f));
    SH_CHECK(d.doors.size() == 1 && !d.harry);

    // A tried door: locked, then opened.
    sc::drawn_map_mark(sheet, w.ctx, {0.5f, 3.0f}, DrawnMapMark::Locked);
    d = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt);
    // Red hatching over its bar.
    SH_CHECK(d.doors.size() == 1 && d.doors[0].locked && !wall_line_near(d, {0, 3}, 0.3f));
    {
        const sc::DrawnMapStyle style;
        const sc::DrawnMapView view = sc::drawn_map_fit(d, style, 1.0f, 200.0f, 640, 480);
        sc::DrawnMapDrawing open = d;
        open.doors[0].locked = false;
        SH_CHECK(red_pixels(sc::drawn_map_paint(d, style, view, 640, 480)) >
                 red_pixels(sc::drawn_map_paint(open, style, view, 640, 480)));
    }
    sc::drawn_map_mark(sheet, w.ctx, {0.5f, 3.2f}, DrawnMapMark::Door);
    d = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt);
    SH_CHECK(d.doors.size() == 1 && !d.doors[0].locked && sheet.doors.size() == 1);
    // The map's file hides a door or gives it its own mark.
    w.plan.marks.push_back({{0.2f, 3.0f}, DrawnMapMark::Jammed});
    d = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt);
    SH_CHECK(count(d, sc::DrawnStroke::Jammed) == 2);
    w.plan.hide_doors.push_back({0.0f, 3.0f});
    d = sc::drawn_map_drawing(sheet, w.ctx, {}, std::nullopt);
    SH_CHECK(count(d, sc::DrawnStroke::Jammed) == 0 && wall_line_near(d, {0, 3}, 0.1f));

    // Into room B: its walls lie east of A's door, the arrow there faces east for a heading north in B.
    sc::drawn_map_pass(sheet, w.ctx, {5.6f, 3.0f}, {102.0f, 50.4f}, sc::DrawnMapCrossing::Door);
    sc::drawn_map_reveal(sheet, w.ctx, 102.0f, 54.0f);
    d = sc::drawn_map_drawing(sheet, w.ctx, {}, sc::DrawnMapPose{102.0f, 54.0f, 0.0f});
    SH_CHECK(wall_line_near(d, {14.0f, 3.0f}, 0.1f) && d.bounds.max_x > 13.9f && d.bounds.max_x < 14.1f);
    SH_CHECK(d.harry && near(d.harry_at.x, 10.0f) && near(d.harry_at.z, 3.0f) && near(d.harry_angle, 1.5707963f));
    // The opening is drawn once where the two doors meet.
    SH_CHECK(!wall_line_near(d, {6.0f, 3.0f}, 0.3f) && d.doors.size() == 1);
}

// The strokes on a picture: the same drawing always gives the same pixels, inside the style's area, at any size.
SH_TEST(screens_drawn_map_paint) {
    World w;
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, w.ctx, 3, 3);
    sc::drawn_map_reveal(sheet, w.ctx, 3, 3);
    sc::drawn_map_mark(sheet, w.ctx, {0.5f, 3.0f}, DrawnMapMark::Jammed);
    const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, w.ctx, {}, sc::DrawnMapPose{3, 3, 0.5f});
    const sc::DrawnMapStyle& style = w.rules.style;
    for (const int width : {320, 640, 1600}) {
        const int height = width * 3 / 4;
        const sc::DrawnMapView view = sc::drawn_map_fit(d, style, style.min_scale, style.max_scale, width, height);
        const std::vector<std::uint8_t> a = sc::drawn_map_paint(d, style, view, width, height);
        SH_CHECK(a == sc::drawn_map_paint(d, style, view, width, height));
        SH_CHECK(a.size() == static_cast<std::size_t>(width) * height * 4);
        const float k = width / 640.0f;
        int inked = 0, outside = 0, red = 0;
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
                const std::uint8_t* p = &a[(static_cast<std::size_t>(y) * width + x) * 4];
                if (p[3] < 40) continue;
                inked++;
                red += p[0] > p[1] + 60 ? 1 : 0;
                if (x < style.area[0] * k - 4 || x > style.area[2] * k + 4 || y < style.area[1] * k - 4 ||
                    y > style.area[3] * k + 4) {
                    outside++;
                }
            }
        }
        SH_CHECK(inked > 100 && outside == 0 && red > 10);
    }
    // A 6 m room is drawn at the largest scale, centred in the area.
    const sc::DrawnMapView view = sc::drawn_map_fit(d, style, style.min_scale, style.max_scale, 640, 480);
    const sc::DrawnMapPoint mid{(d.bounds.min_x + d.bounds.max_x) * 0.5f, (d.bounds.min_z + d.bounds.max_z) * 0.5f};
    SH_CHECK(near(view.scale, style.max_scale) && near(view.to_pixel(mid).x, 320.0f, 0.5f));
}

// A bench against a wall, as the collision gives it (the park): the ground is one floor under everything, its
// border the wall at its own height; the bench's top is a floor 0.45 m up whose four borders stand on the ground, its
// back on the wall's line. The wall stays one straight line, the bench is furniture of its own, and neither the
// bench nor a bin cuts the ground's room.
SH_TEST(screens_drawn_map_furniture_off_the_wall) {
    const sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    // The ground: 0 south of the wall, the bench's top over its foot, nothing north of the wall.
    const sc::DrawnGround ground = [](float x, float z) -> std::optional<float> {
        if (z > 0.0f) return std::nullopt;
        if (x > 4.0f && x < 5.0f && z > -0.5f) return 0.45f;
        return 0.0f;
    };
    std::vector<sc::DrawnEdge> edges;
    edges.push_back({0, 0, 10, 0, 0, -1, 0});        // the wall: the ground's north border
    edges.push_back({4, 0, 5, 0, 0, -1, 0.45f});     // the bench's back, on the wall's line
    edges.push_back({4, -0.5f, 4, 0, 1, 0, 0.45f});  // its sides and front over the ground
    edges.push_back({5, -0.5f, 4, -0.5f, 0, 1, 0.45f});
    edges.push_back({5, 0, 5, -0.5f, -1, 0, 0.45f});
    // The ground's border around the bench's foot, as some maps give it too: the same bench, left out.
    edges.push_back({4, -0.5f, 5, -0.5f, 0, -1, 0});
    const std::vector<sc::DrawnWall> walls = sc::drawn_map_walls(edges, ground, rules);
    float covered = 0.0f;
    int furniture = 0;
    for (const sc::DrawnWall& w : walls) {
        if (w.height >= rules.furniture_height) {
            SH_CHECK(near(w.az, 0) && near(w.bz, 0));  // every wall piece on the wall's line
            covered += std::fabs(w.bx - w.ax);
        } else {
            furniture++;
            SH_CHECK(near(w.height, 0.45f) && std::min(w.ax, w.bx) >= 3.99f && std::max(w.ax, w.bx) <= 5.01f);
        }
    }
    // The ground's border is the whole wall; the bench's back over the wall line is a wall piece too.
    SH_CHECK(near(covered, 11.0f) && furniture == 3);
    // The rooms: the bench and a bin stand in the ground's room.
    std::vector<sc::DrawnWall> room = walls;
    room.push_back({0, -6, 10, -6, 0, 1, sc::kDrawnFullWall});
    room.push_back({0, 0, 0, -6, 1, 0, sc::kDrawnFullWall});
    room.push_back({10, -6, 10, 0, -1, 0, sc::kDrawnFullWall});
    sc::DrawnMapGeometry geo;
    geo.build(room, {{7.0f, -2.0f, 0.3f}}, rules, {});
    const int open = geo.room_at(2.0f, -3.0f);
    SH_CHECK(open >= 0 && geo.room_at(4.5f, -1.0f) == open && geo.room_at(4.5f, -0.25f) == open &&
             geo.room_at(7.0f, -2.0f) == open);
    // The bench does not hide the wall behind it.
    SH_CHECK(geo.sight(4.5f, -2.0f, 4.5f, 0.2f, 1.5f, -1) == false);
    SH_CHECK(geo.sight(4.5f, -2.0f, 4.5f, -0.1f, 1.5f, -1));
}

// A pit in a room's floor is no room behind a door: a door in the wall by the pit's rim is the room's own, drawn as
// soon as the room is, and trying it marks it.
SH_TEST(screens_drawn_map_door_by_a_pit) {
    sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    // 0..6 x 0..14; the pit x 3.4..5.2, z 0.7..5, eight metres deep: a ledge 0.8 wide along the east wall.
    const sc::DrawnGround ground = [](float x, float z) -> std::optional<float> {
        if (x < 0 || x > 6 || z < 0 || z > 14) return std::nullopt;
        return x > 3.4f && x < 5.2f && z > 0.7f && z < 5 ? -8.0f : 0.0f;
    };
    std::vector<sc::DrawnEdge> edges;
    edges.push_back({0, 0, 6, 0, 0, 1, 3});
    edges.push_back({6, 0, 6, 14, -1, 0, 3});
    edges.push_back({6, 14, 0, 14, 0, -1, 3});
    edges.push_back({0, 14, 0, 0, 1, 0, 3});
    edges.push_back({3.4f, 0.7f, 5.2f, 0.7f, 0, -1, 0});
    edges.push_back({5.2f, 0.7f, 5.2f, 5, 1, 0, 0});
    edges.push_back({5.2f, 5, 3.4f, 5, 0, 1, 0});
    edges.push_back({3.4f, 5, 3.4f, 0.7f, -1, 0, 0});
    sc::DrawnMapPlan plan;
    sc::DrawnMapGeometry geo;
    geo.build(sc::drawn_map_walls(edges, ground, rules), {}, rules, {});
    geo.measure_ground(ground);
    const sc::DrawnMapContext ctx{&geo, &rules, &plan};
    SH_CHECK(geo.room_at(4.3f, 3) != geo.room_at(2, 10) && geo.room_at(4.3f, 3) >= 0);
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, ctx, 2, 10);
    sc::drawn_map_reveal(sheet, ctx, 2, 10);
    const std::vector<sc::DrawnMapPoint> doors{{4.3f, -0.1f}, {6.1f, 2.0f}};
    sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, doors, std::nullopt);
    SH_CHECK(d.doors.size() == 2 && count(d, sc::DrawnStroke::Jammed) == 0);
    sc::drawn_map_mark(sheet, ctx, {6.1f, 2.0f}, DrawnMapMark::Jammed, sc::DrawnMapPoint{5.6f, 2.3f});
    d = sc::drawn_map_drawing(sheet, ctx, doors, std::nullopt);
    SH_CHECK(d.doors.size() == 2 && count(d, sc::DrawnStroke::Jammed) == 2);
}

// A door's leaf stands on the rim of its wall's top, a floor of the collision a storey over the room: the room under
// that rim is the door's, though the rim is a broken edge like a pit's.
SH_TEST(screens_drawn_map_door_on_the_walls_rim) {
    sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    // The room 0..6 x 0..6; the wall around it 0.6 thick, its top 3 up.
    const sc::DrawnGround ground = [](float x, float z) -> std::optional<float> {
        if (x < -0.6f || x > 6.6f || z < -0.6f || z > 6.6f) return std::nullopt;
        return x > 0 && x < 6 && z > 0 && z < 6 ? 0.0f : 3.0f;
    };
    std::vector<sc::DrawnEdge> edges;
    edges.push_back({0, 0, 6, 0, 0, 1, 3});
    edges.push_back({6, 0, 6, 6, -1, 0, 3});
    edges.push_back({6, 6, 0, 6, 0, -1, 3});
    edges.push_back({0, 6, 0, 0, 1, 0, 3});
    edges.push_back({-0.6f, -0.6f, 6.6f, -0.6f, 0, 1, 3});
    edges.push_back({6.6f, -0.6f, 6.6f, 6.6f, -1, 0, 3});
    edges.push_back({6.6f, 6.6f, -0.6f, 6.6f, 0, -1, 3});
    edges.push_back({-0.6f, 6.6f, -0.6f, -0.6f, 1, 0, 3});
    const std::vector<sc::DrawnWall> walls = sc::drawn_map_walls(edges, ground, rules);
    SH_CHECK(std::any_of(walls.begin(), walls.end(), [](const sc::DrawnWall& w) { return w.edge; }));
    sc::DrawnMapPlan plan;
    sc::DrawnMapGeometry geo;
    geo.build(walls, {}, rules, {});
    geo.measure_ground(ground);
    const sc::DrawnMapContext ctx{&geo, &rules, &plan};
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, ctx, 3, 3);
    sc::drawn_map_reveal(sheet, ctx, 3, 3);
    // On the rim itself and a little into the wall.
    const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {{6.0f, 3.0f}, {3.0f, -0.15f}}, std::nullopt);
    SH_CHECK(d.doors.size() == 2);
}

// The door Harry comes in by is where the door's event puts him, though a scene behind it has walked him on across
// the room to another wall.
SH_TEST(screens_drawn_map_door_of_arrival) {
    for (const bool told : {false, true}) {
        World w;
        DrawnMapSheet sheet;
        sc::drawn_map_enter(sheet, w.ctx, 3, 3);
        sc::drawn_map_pass(sheet, w.ctx, {5.5f, 3.0f}, {102.0f, 57.0f}, sc::DrawnMapCrossing::Door, 3.14159265f * 0.5f,
                           told ? std::optional<sc::DrawnMapPoint>{{102.0f, 49.9f}} : std::nullopt);
        bool south = false, north = false;
        for (const sh::game::DrawnMapDoor& d : sheet.doors) {
            const float z = static_cast<float>(d.z) / 4096.0f;
            south = south || (d.went_in && near(z, 50.0f, 0.6f));
            north = north || (d.went_in && near(z, 58.0f, 0.6f));
        }
        SH_CHECK(south == told && north == !told);
    }
}

// Shelves as tall as the walls along a wall: the outline runs straight behind them and they are drawn in thin
// pencil. A partition from wall to wall the map's file calls furniture is a thin line across the room.
SH_TEST(screens_drawn_map_shelves_along_a_wall) {
    sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    rules.whole_room = 100.0f;
    // 0..10 x 0..6; shelves x 0..0.8, z 0..4, their top a floor of the collision; a partition at x 7.
    const sc::DrawnGround ground = [](float x, float z) -> std::optional<float> {
        if (x < 0 || x > 10 || z < 0 || z > 6) return std::nullopt;
        return x < 0.8f && z < 4 ? 3.6f : 0.0f;
    };
    std::vector<sc::DrawnEdge> edges;
    edges.push_back({0, 0, 10, 0, 0, 1, 3.6f});
    edges.push_back({10, 0, 10, 6, -1, 0, 3.6f});
    edges.push_back({10, 6, 0, 6, 0, -1, 3.6f});
    edges.push_back({0, 6, 0, 0, 1, 0, 3.6f});
    edges.push_back({0.8f, 0, 0.8f, 4, 1, 0, 3.6f});
    edges.push_back({0.8f, 4, 0, 4, 0, 1, 3.6f});
    edges.push_back({7, 0, 7, 6, -1, 0, 3.6f});
    sc::DrawnMapPlan plan;
    sc::DrawnMapGeometry geo;
    geo.build(sc::drawn_map_walls(edges, ground, rules), {}, rules, {}, {}, {{6.9f, 0.1f, 7.1f, 5.9f}});
    geo.measure_ground(ground);
    const sc::DrawnMapContext ctx{&geo, &rules, &plan};
    SH_CHECK(geo.room_at(8.5f, 3) == geo.room_at(4, 3));
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, ctx, 4, 3);
    sc::drawn_map_reveal(sheet, ctx, 4, 3);
    const sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {}, std::nullopt);
    bool shelves = false, partition = false;
    for (const sc::DrawnMapLine& l : d.lines) {
        const bool thin = l.kind == sc::DrawnStroke::Furniture;
        shelves = shelves || (thin && near(l.a.x, 0.8f) && near(l.b.x, 0.8f) && std::fabs(l.a.z - l.b.z) > 3.0f);
        partition = partition || (thin && near(l.a.x, 7.0f) && near(l.b.x, 7.0f) && std::fabs(l.a.z - l.b.z) > 5.0f);
    }
    SH_CHECK(shelves && partition);
    SH_CHECK(wall_line_near(d, {0, 2}, 0.05f) && !wall_line_near(d, {0.8f, 2}, 0.3f) &&
             !wall_line_near(d, {7, 3}, 0.3f));
}

// The map's file draws thin lines of its own in a room ("pencil") and a sign of electric power.
SH_TEST(screens_drawn_map_pencil_and_power) {
    const auto p = sc::DrawnMapPlan::parse(R"({
        "marks": [{"at": [3, 3], "mark": "power", "floor": 0}],
        "pencil": [{"at": [3, 3], "line": [[4, 1], [4, 5], [5, 5]]}]
    })",
                                           "m");
    SH_CHECK(static_cast<bool>(p));
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"pencil": [{"at": [3, 3], "line": [[4, 1]]}]})", "m"));
    SH_CHECK(!sc::DrawnMapPlan::parse(R"({"pencil": [{"line": [[4, 1], [4, 5]]}]})", "m"));
    if (!p) return;
    const sc::DrawnMapPlan& plan = p.value();
    SH_CHECK(plan.signs.size() == 1 && plan.signs[0].sign == sc::DrawnMapSign::Power && plan.pencil.size() == 1);
    sc::DrawnMapRules rules = sc::DrawnMapRules::builtin();
    std::vector<sc::DrawnWall> walls;
    box(walls, 0, 0, 6, 6);
    box(walls, 20, 0, 26, 6);
    sc::DrawnMapGeometry geo;
    geo.build(walls, {}, rules, {}, {}, {}, true, plan.pencil);
    const sc::DrawnMapContext ctx{&geo, &rules, &plan};
    DrawnMapSheet sheet;
    sc::drawn_map_enter(sheet, ctx, 23, 3);
    sc::drawn_map_reveal(sheet, ctx, 23, 3);
    sc::DrawnMapDrawing d = sc::drawn_map_drawing(sheet, ctx, {}, std::nullopt);
    SH_CHECK(count(d, sc::DrawnStroke::Furniture) == 0 && d.signs.empty());
    sc::drawn_map_enter(sheet, ctx, 3, 3);
    sc::drawn_map_reveal(sheet, ctx, 3, 3);
    d = sc::drawn_map_drawing(sheet, ctx, {}, std::nullopt);
    SH_CHECK(count(d, sc::DrawnStroke::Furniture) == 2);
    SH_CHECK(d.signs.size() == 1 && d.signs[0].sign == sc::DrawnMapSign::Power);
    const std::string text = sc::drawn_map_export(sheet, ctx);
    SH_CHECK(text.find("\"pencil\"") != std::string::npos && text.find("\"power\"") != std::string::npos);
    const sc::DrawnMapView view =
        sc::drawn_map_fit(d, rules.style, rules.style.min_scale, rules.style.max_scale, 640, 480);
    const std::vector<std::uint8_t> with = sc::drawn_map_paint(d, rules.style, view, 640, 480);
    d.signs.clear();
    SH_CHECK(with != sc::drawn_map_paint(d, rules.style, view, 640, 480));
}
