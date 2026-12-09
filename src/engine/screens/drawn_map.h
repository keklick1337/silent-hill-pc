// SPDX-License-Identifier: GPL-3.0-or-later
//
// The drawn map (config `drawn_map`, a GAMEPLAY CHANGE that is off by default): where the game gives Harry no paper
// map, he draws one himself in pencil as he walks. This is what it is made of, without the running game:
//
//   - the rules (gamedata/config/drawn_map.json) and a map's own file (gamedata/maps/<map>/drawn_map.json), which
//     switches a map on and corrects what is worked out on its own;
//   - the geometry: the walls of the map's collision in metres, split into rooms, the open floor between the walls;
//   - the sheet (sh::game::DrawnMapSheet, kept in the save): the wall pieces Harry has seen, the rooms with their
//     places on the paper, the doors he went through or tried;
//   - the drawing: the strokes of a sheet in paper coordinates.
//
// Rooms of one map may lie far apart in the world (the game moves Harry between them through doors), so every room
// gets its own place on the sheet: the room behind a door is turned and moved until its door meets the door Harry
// came through, wall to wall. Positions are metres with x east and z north, as in the world.
#pragma once

#include "engine/game_state/progress_record.h"
#include "formats/common/status.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sh::screens {

using DrawnMapMark = sh::game::DrawnMapMark;

struct DrawnMapPoint {
    float x = 0.0f, z = 0.0f;
};

struct DrawnMapColor {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;
};

// How the sheet looks. Lengths are pixels of the paper picture (paper_size), so the drawing scales with it.
struct DrawnMapStyle {
    std::string paper = "ui/drawn_map/paper.png";
    std::array<float, 2> paper_size{640.0f, 480.0f};
    std::array<float, 4> area{56.0f, 64.0f, 584.0f, 448.0f};  // where the plan may go: left, top, right, bottom
    float min_scale = 2.5f;                                   // paper pixels per metre
    float max_scale = 16.0f;
    DrawnMapColor pencil{46, 44, 43, 245};
    DrawnMapColor furniture{46, 44, 43, 140};
    DrawnMapColor mark{178, 26, 18, 255};
    float line_width = 2.2f;
    float furniture_width = 1.2f;
    float mark_width = 1.8f;
    float wobble = 0.7f;      // how far a line strays from its ruler path
    float overshoot = 1.6f;   // how far a line may run past its corner
    int passes = 2;           // strokes per wall line
    float door_bar = 6.0f;    // how thick a door's hatched bar is
    float door_hatch = 2.6f;  // how far apart its hatching lines are
    float door_hatch_width = 0.9f;
    float link_width = 2.0f;                     // the dashed line to a room moved off its door
    std::array<float, 2> link_dash{8.0f, 5.0f};  // its dashes and the gaps between them
    // A floor's broken edge: a zigzag line (each zig `edge_zigzag[0]` long, `edge_zigzag[1]` off the line) and short
    // hatching on the side of the drop.
    float edge_width = 1.4f;
    std::array<float, 2> edge_zigzag{4.0f, 1.4f};
    float edge_hatch = 3.5f;  // how far apart the hatching lines are
    float edge_hatch_length = 4.0f;
    float stairs_size = 10.0f;  // the signs of stairs (hatched steps, an arrow) and lifts (a box with a cross)
    float sign_width = 1.1f;
    float door_arrow = 17.0f;  // the red arrow across a door Harry went through, a head at both ends
    float door_arrow_width = 2.2f;
    float flight_tread = 5.0f;         // how far apart the steps of a flight of stairs are drawn
    float floor_label_size = 14.0f;    // the floor shown (1F, B1) in the top left corner of the area
    std::string floor_above = "{n}F";  // the floor's name: n counts from 1 at floor 0 upwards, from 1 at floor -1
    std::string floor_below = "B{n}";  // downwards
    float label_size = 12.0f;
    DrawnMapColor text{58, 56, 54, 220};
};

// One door kind the rules know by the start of a map event handler's name ("MapEvent_DoorLocked").
struct DrawnMapHandlerMark {
    std::string prefix;
    DrawnMapMark mark = DrawnMapMark::Door;
};

struct DrawnMapRules {
    float reveal_radius = 14.0f;     // metres Harry sees around him, of the room he is in
    float reveal_step = 0.5f;        // he looks again once he has moved this far
    float whole_room = 40.0f;        // a room no longer than this either way is drawn whole as he steps in; 0: never
    float notch = 1.5f;              // a step of a room's outline no deeper than this is squared off
    float sample_step = 0.5f;        // a wall is seen in pieces this long
    float grid_cell = 0.25f;         // the raster that splits the floor into rooms
    float furniture_height = 1.2f;   // walls lower than this are furniture
    float drop_height = 1.0f;        // a floor's border over ground this far below, or over none, is its broken edge
    float floor_height = 2.5f;       // a storey: Harry this far over or under his room's floor is on another floor
    float teleport_distance = 2.5f;  // a jump this long across a door's load went through that door
    float door_snap = 2.0f;          // a door lies on the wall at most this far from where Harry stood
    float door_width = 1.2f;
    float turn_snap = 15.0f;   // degrees: a room turned this close to a quarter turn takes the quarter turn
    float room_margin = 0.5f;  // a room placed through a door keeps this far from the rooms already on the sheet
    float room_step = 1.0f;    // and is moved off its door in steps this long
    float island_gap = 2.0f;   // a room set apart as an island of its own keeps this far from the rest
    // A corridor: a room at least corridor_length long and corridor_aspect times as long as it is wide. A corridor
    // behind a door of another corridor starts an island of its own (long corridors chained end to end run off the
    // sheet and say nothing of where they lie). 0: no room is a corridor.
    float corridor_length = 0.0f;
    float corridor_aspect = 2.0f;
    std::vector<DrawnMapHandlerMark> door_handlers;
    DrawnMapStyle style;

    static DrawnMapRules builtin();
    static Result<DrawnMapRules> parse(std::string_view text);
    // The mark of an event handler by its name; nullopt when it is no door handler.
    std::optional<DrawnMapMark> handler_mark(std::string_view handler) const;
};

struct DrawnMapBox {
    float min_x = 0.0f, min_z = 0.0f, max_x = 0.0f, max_z = 0.0f;
    bool contains(float x, float z) const { return x >= min_x && x <= max_x && z >= min_z && z <= max_z; }
};
// What the map's file says of the room around `at`: its place (`place`: turned by `turn` degrees, then moved by
// `offset`, within its island when it names one) and its floors (`floor` up to `top`), whatever Harry's height there
// says; `label` is written in it.
struct DrawnMapRoomFix {
    DrawnMapPoint at, offset;
    float turn = 0.0f;
    bool place = false;
    std::string island;
    std::string label;
    std::optional<std::array<int, 2>> floors;
};
// A piece of the sheet the map's file lays out: its rooms are placed within it, then the island is turned by `turn`
// degrees and moved by `offset`.
struct DrawnMapIsland {
    std::string name;
    DrawnMapPoint offset;
    float turn = 0.0f;
};
// Two doors the map's file pairs: drawn meeting (Joined, nothing more) or with a dashed line between them.
enum class DrawnMapLinkDraw : std::uint8_t { Joined, Dashed, Arrow };
struct DrawnMapLinkFix {
    DrawnMapPoint a, b;
    DrawnMapLinkDraw draw = DrawnMapLinkDraw::Joined;
};
struct DrawnMapLabel {
    DrawnMapPoint at;
    std::string text;  // a text key
};
struct DrawnMapMarkFix {
    DrawnMapPoint at;
    DrawnMapMark mark = DrawnMapMark::Door;
};
// A wall the collision does not have (it stops at a broken floor's edge, the room's walls stand further out): the
// line through `line`, a wall of the room around `at`, seen as that room's other walls are; `doors` open it.
struct DrawnMapDataWall {
    DrawnMapPoint at;
    std::vector<DrawnMapPoint> line;
    std::vector<DrawnMapPoint> doors;
};
// A sign on the sheet the map's file gives: stairs up or down, a lift, electric power (a bolt of lightning: a
// generator, a switchboard), on floor `floor`.
enum class DrawnMapSign : std::uint8_t { StairsUp, StairsDown, Lift, Power };
struct DrawnMapSignFix {
    DrawnMapPoint at;
    DrawnMapSign sign = DrawnMapSign::Lift;
    int floor = 0;
};

// A map's own file, gamedata/maps/<map>/drawn_map.json.
struct DrawnMapPlan {
    bool enabled = false;
    // The rooms have straight outlines (indoors). False for a map of open ground, whose walls run any way: they
    // are drawn as the collision has them.
    bool straight = true;
    std::string sheet;  // maps of one sheet share their drawing; default: the map's name
    std::optional<float> reveal_radius, min_scale, max_scale;
    std::vector<DrawnMapPoint> doors;       // doors the map's events do not show
    std::vector<DrawnMapPoint> hide_doors;  // doors not drawn
    std::vector<DrawnMapPoint> no_link;     // doors that do not place the room behind them
    std::vector<DrawnMapBox> ignore;        // collision inside is no wall (invisible walls, trigger boxes)
    std::vector<DrawnMapBox> furniture;     // collision inside is furniture whatever its height (lockers, shelves)
    std::vector<DrawnMapRoomFix> rooms;
    std::vector<DrawnMapLabel> labels;
    std::vector<DrawnMapMarkFix> marks;  // a door's mark, whatever Harry found there
    std::vector<DrawnMapSignFix> signs;  // the marks that are signs: stairs, lifts, power
    std::vector<DrawnMapDataWall> walls;
    // Lines drawn in thin pencil in the room around their `at`: what stands there and the collision does not
    // outline, or outlines too roughly (two machines it has as one box). They cut and block nothing.
    std::vector<DrawnMapDataWall> pencil;
    std::vector<DrawnMapIsland> islands;
    std::vector<DrawnMapLinkFix> links;
    // Never drawn: the rooms around these points and what lies in these areas (polygons; a box is four corners).
    // Harry standing there draws nothing and no door places them.
    std::vector<DrawnMapPoint> hidden_rooms;
    std::vector<std::vector<DrawnMapPoint>> hidden_areas;
    // Messages (text keys) that mark the door of the event showing them once Harry has read them: "the elevator
    // doesn't appear to be working" locks the lift's door. That event's point is a door of the map.
    std::vector<std::pair<std::string, DrawnMapMark>> messages;

    std::optional<DrawnMapMark> message_mark(std::string_view key) const;
    static Result<DrawnMapPlan> parse(std::string_view text, std::string_view map);
};

// ---- Geometry ---------------------------------------------------------------------------------------------------

// A wall: from a to b, `nx, nz` the unit normal toward its floor, `height` how far its top stands over that floor.
// `edge`: no wall but the broken edge of the floor, a drop beyond; it bounds the room and hides nothing. It is drawn
// only for a room whose own ground is that floor: the top of a wall is a floor of the collision too, and no room's.
struct DrawnWall {
    float ax = 0.0f, az = 0.0f, bx = 0.0f, bz = 0.0f;
    float nx = 0.0f, nz = 0.0f;
    float height = 0.0f;
    bool edge = false;
    float floor_y = 0.0f;  // an edge's own floor (the higher one), metres up
};
struct DrawnPillar {
    float x = 0.0f, z = 0.0f, radius = 0.0f;
};
// A line of a room as it is drawn. The room's outline is straight (DrawnMapPlan::straight; else every wall of the
// collision is a line of the room on its side, a low one Inside): runs of the raster squared off (a locker along a
// wall, a pilaster, a pit by the wall are steps of rules.notch at most and lie inside it), each run on the line of
// the collision's wall there. Wall: a piece of the outline, or a wall of the map's file. Edge: the outline where the
// room ends in a drop. Inside: what stands in the room (furniture, lockers, the faces of a pilaster). InsideEdge: the
// rim of a hole in its floor. `nx, nz`: the unit normal into the room (Inside: the collision's own). An edge's drop
// lies on the left of a to b.
enum class DrawnRoomLineKind : std::uint8_t { Wall, Edge, Inside, InsideEdge };
struct DrawnRoomLine {
    DrawnMapPoint a, b;
    float nx = 0.0f, nz = 0.0f;
    DrawnRoomLineKind kind = DrawnRoomLineKind::Wall;
};
// A flight of stairs: the sloping part of a room's ground, from the middle of its low end to that of its high end,
// `width` across.
struct DrawnFlight {
    int room = -1;
    DrawnMapPoint low, high;
    float width = 0.0f;
};

// A border of a floor with no floor of its own beyond: from a to b, `nx, nz` the unit normal toward the floor, its
// top at `y` (metres, up). The collision gives a wall no bottom: it stops whatever stands lower than its top. Every
// surface Harry may stand on is a floor of its own (the ground, a step, the top of a bench).
struct DrawnEdge {
    float ax = 0.0f, az = 0.0f, bx = 0.0f, bz = 0.0f;
    float nx = 0.0f, nz = 0.0f;
    float y = 0.0f;
};
// The height (metres, up) of the ground Harry would stand on at a point; nullopt where there is none.
using DrawnGround = std::function<std::optional<float>(float x, float z)>;
inline constexpr float kDrawnFullWall = 10.0f;  // the height of a wall that is not furniture
// Walls and furniture from the borders, piece by piece, by the ground just beyond: a border whose top stands a little
// over the ground beyond (less than rules.furniture_height: a bench, a box) is furniture as tall as that; the foot of
// such an object, a border looking at ground a little higher, is the same object and is left out; a border between
// floors at least rules.drop_height apart (never less than furniture_height) that rises less than furniture_height
// over the higher one is that floor's broken edge (`edge`, its normal toward the higher floor); a border level with
// the ground beyond, one with no ground beyond, or one a storey off is a wall of kDrawnFullWall.
std::vector<DrawnWall> drawn_map_walls(const std::vector<DrawnEdge>& edges, const DrawnGround& ground,
                                       const DrawnMapRules& rules);

class DrawnMapGeometry {
public:
    // The walls and pillars of a map; what lies in an `ignore` box is left out. The rooms are the pieces of the
    // raster (rules.grid_cell) the walls and pillars cut apart. Every wall is kept from both sides: walls() 2k is
    // the wall as given, 2k + 1 the same wall reversed, its normal turned the other way.
    // `data_walls` (a map's own walls) are walls of the room around their `at`; they cut no room. `pencil`: the
    // map's own furniture lines, of the room around their `at`.
    void build(std::vector<DrawnWall> walls, std::vector<DrawnPillar> pillars, const DrawnMapRules& rules,
               const std::vector<DrawnMapBox>& ignore, const std::vector<DrawnMapDataWall>& data_walls = {},
               const std::vector<DrawnMapBox>& furniture = {}, bool straight = true,
               const std::vector<DrawnMapDataWall>& pencil = {});
    bool empty() const { return walls_.empty(); }
    const std::vector<DrawnWall>& walls() const { return walls_; }
    const std::vector<DrawnPillar>& pillars() const { return pillars_; }

    // The room at a point; on a wall the nearest room within one raster cell. -1: none.
    int room_at(float x, float z) const;
    // The room on the side of wall `wall` its normal points to, at `along` metres from its start; wall_front is
    // the point that answers it (a door is kept there, plainly inside its room).
    int wall_room(int wall, float along) const;
    DrawnMapPoint wall_front(int wall, float along) const;
    // The nearest wall within `reach` whose side faces the point from the point's room; -1 for none. `along`: where
    // the point's foot lies, from the wall's start.
    int nearest_wall(float x, float z, float reach, float* along) const;
    // The same for a point of room `room` (a door on a wall of the map's file, which lies past the room's floor).
    int nearest_wall_of(int room, float x, float z, float reach, float* along) const;
    // The first wall within `reach` straight ahead of a point looking along `heading` (radians: 0 faces +z, a
    // quarter turn +x), the side that faces the point's room; -1 for none.
    int wall_ahead(float x, float z, float heading, float reach, float* along) const;
    // Nothing at least `min_height` tall stands between the two points (wall `skip` does not count). Furniture
    // (lower than rules.furniture_height) never stands in the way.
    bool sight(float ax, float az, float bx, float bz, float min_height, int skip) const;
    // The drop past edge `wall` at `along` is a hole in its room's floor: across it the room's floor goes on or a
    // wall the map's file gives the room stands. False where the floor just ends: the room's rim.
    bool drop_inside(int wall, float along) const;
    // The raster cells of each room (their centres), by room number; worked out once by build.
    const std::vector<std::vector<DrawnMapPoint>>& room_cells() const { return room_cells_; }
    float cell() const { return cell_; }
    // The walls that may touch the box.
    std::vector<int> walls_near(float min_x, float min_z, float max_x, float max_z) const;
    // The box around a room's raster cells.
    DrawnMapBox room_box(int room) const;
    // What is drawn of a room (worked out once per room; after measure_ground, which tells a locker's top and a pit
    // from the room's floor).
    const std::vector<DrawnRoomLine>& room_lines(int room) const;
    // Samples the ground over every room, a metre apart: what floors a room lies on is the collision's own height.
    // Where a room's ground slopes for at least `rise` metres it has a flight of stairs.
    void measure_ground(const DrawnGround& ground, float rise = 1.0f);
    const std::vector<DrawnFlight>& flights() const { return flights_; }
    // The height of a room's ground (metres up), low and high, stray samples (a table top, a hole) left out; none
    // before measure_ground or where no ground was found.
    std::optional<std::array<float, 2>> room_ground(int room) const;

private:
    int cell_room(int cx, int cz) const;

    std::vector<DrawnWall> walls_;
    std::vector<DrawnPillar> pillars_;
    float cell_ = 0.25f;
    float min_x_ = 0.0f, min_z_ = 0.0f;
    int cols_ = 0, rows_ = 0;
    std::vector<std::int32_t> rooms_;  // per raster cell: the room, -1 on a wall
    std::vector<std::int32_t> owner_;  // per wall: the room of a map's own wall, -1 for the raster's answer
    std::vector<DrawnMapBox> room_boxes_;
    std::vector<std::vector<DrawnMapPoint>> room_cells_;
    std::vector<std::optional<std::array<float, 2>>> room_ground_;
    std::vector<DrawnFlight> flights_;
    mutable std::vector<std::optional<std::vector<DrawnRoomLine>>> room_lines_;
    std::size_t collision_walls_ = 0;  // walls_ from here on are the map's file's
    std::vector<DrawnMapDataWall> pencil_;
    float notch_ = 1.5f;
    bool straight_ = true;
    static constexpr float kBucket = 4.0f;
    int bucket_cols_ = 0, bucket_rows_ = 0;
    std::vector<std::vector<int>> buckets_;
    float furniture_height_ = 1.9f;
};

// ---- The sheet --------------------------------------------------------------------------------------------------

// The key of a wall sample at a point: its cell of `step` metres.
std::int32_t drawn_map_sample_key(float x, float z, float step);
// Where the samples of a wall lie: `count` pieces of equal length, sample i in the middle of piece i.
int drawn_map_wall_samples(const DrawnWall& wall, float step);

// How a room lies on the sheet: sheet = turn(world) + offset.
struct DrawnMapPlace {
    float c = 1.0f, s = 0.0f, tx = 0.0f, tz = 0.0f;
    DrawnMapPoint apply(DrawnMapPoint p) const { return {c * p.x - s * p.z + tx, s * p.x + c * p.z + tz}; }
    DrawnMapPoint turn(DrawnMapPoint v) const { return {c * v.x - s * v.z, s * v.x + c * v.z}; }
};
DrawnMapPlace drawn_map_place(const sh::game::DrawnMapRoom& room);

// The sheet of that name, made when there is none yet.
sh::game::DrawnMapSheet& drawn_map_sheet(std::vector<sh::game::DrawnMapSheet>& sheets, std::string_view name);

// What the running map tells the sheet: the rules with the map's own changes.
struct DrawnMapContext {
    const DrawnMapGeometry* geometry = nullptr;
    const DrawnMapRules* rules = nullptr;
    const DrawnMapPlan* plan = nullptr;
    // The doors the map's events show (drawn_map_event_doors), when they are known: a way through a wall goes
    // through the door there.
    const std::vector<DrawnMapPoint>* doors = nullptr;
    // Where the events take Harry on to another room with no door (stairs that go on a floor below): a flight of
    // stairs by such a point leads there.
    const std::vector<DrawnMapPoint>* ways = nullptr;
    float reveal_radius() const;
    // The map's file hides the point (`hidden_rooms`, `hidden_areas`).
    bool hidden(float x, float z) const;
    // The point lies in one of the file's `hidden_rooms`: a place Harry has no map of.
    bool in_hidden_room(float x, float z) const;
};

// The room record of room `room` of the geometry (its seed lies in it); nullptr when the room has no place yet.
const sh::game::DrawnMapRoom* drawn_map_room(const sh::game::DrawnMapSheet& sheet, const DrawnMapGeometry& geometry,
                                             int room);
// Harry stands at (x, z): his room gets a place if it has none (a room the map's file places, else the world's own
// place). Returns the room, -1 off the floor.
int drawn_map_enter(sh::game::DrawnMapSheet& sheet, const DrawnMapContext& ctx, float x, float z);
// What Harry sees from (x, z): his room within the radius, whatever stands in the way; all of a room no longer than
// rules.whole_room. True when something new was seen.
bool drawn_map_reveal(sh::game::DrawnMapSheet& sheet, const DrawnMapContext& ctx, float x, float z);
// How Harry got from one place to another in one update.
enum class DrawnMapCrossing {
    Foot,     // across a room border on foot, or put there by a scene: the new room keeps the old one's place
    Door,     // through a door: both openings are kept, and the new room is placed so its door meets the other
    Passage,  // a room load with no door (its sound set opens nothing): the way goes on, the new room unturned
};
// `from_heading`: where he faced as he left (radians, as DrawnMapPose); the door he left by is the wall he faced.
// `to_door`: the point the door's event puts him at; the door he came in by stands there, wherever in the room a
// scene behind the door has walked him on to.
void drawn_map_pass(sh::game::DrawnMapSheet& sheet, const DrawnMapContext& ctx, DrawnMapPoint from, DrawnMapPoint to,
                    DrawnMapCrossing crossing, std::optional<float> from_heading = std::nullopt,
                    std::optional<DrawnMapPoint> to_door = std::nullopt);
// Harry tried the door at (x, z) and found it jammed or locked (or, Door, opened it). Kept on the nearest wall; with
// `from` (where he stands) on that wall's side of his room: a door's point may lie in the wall's thickness.
void drawn_map_mark(sh::game::DrawnMapSheet& sheet, const DrawnMapContext& ctx, DrawnMapPoint at, DrawnMapMark mark,
                    std::optional<DrawnMapPoint> from = std::nullopt);
// Harry stands at `at`, his feet `y` metres up, and was on floor `level` a moment ago: the floor he is on now. The
// floor is the ground's height, a storey (rules.floor_height) each, so the room reaches every floor he stands on in
// it; a room the map's file gives floors keeps them (one on several floors is first on `level`, the nearest of its
// own). Where he `walked` from one floor to another within a room the sheet keeps stairs.
int drawn_map_climb(sh::game::DrawnMapSheet& sheet, const DrawnMapContext& ctx, DrawnMapPoint at, float y, int level,
                    bool walked = true);
// The lowest and highest floor of the sheet's rooms.
std::pair<int, int> drawn_map_floors(const sh::game::DrawnMapSheet& sheet);

// The doors the map's events show, from the points of those events: one per place, without the points the map's
// file hides (`hide_doors`: a lift's call button beside its door starts the same ride and is no door).
std::vector<DrawnMapPoint> drawn_map_event_doors(const std::vector<DrawnMapPoint>& events, const DrawnMapPlan* plan,
                                                 const DrawnMapRules& rules);
// The door of `doors` an event at `at` belongs to (the nearest within rules.door_snap), else `at` itself: what
// Harry learns at the button is marked on the door.
DrawnMapPoint drawn_map_door_of(const std::vector<DrawnMapPoint>& doors, DrawnMapPoint at, const DrawnMapRules& rules);

// ---- The drawing ------------------------------------------------------------------------------------------------

// Link: the dashed line from a door to the room moved off it. Edge: a floor's broken edge, the drop on the left of
// a to b (sheet metres, north up).
enum class DrawnStroke : std::uint8_t { Wall, Furniture, Jammed, Locked, Link, Edge };

struct DrawnMapLine {
    DrawnMapPoint a, b;
    DrawnStroke kind = DrawnStroke::Wall;
    std::uint32_t seed = 0;  // the hand's wobble along it
};
struct DrawnMapCircle {
    DrawnMapPoint centre;
    float radius = 0.0f;
    std::uint32_t seed = 0;
};
// A door opening, a passage: a hatched bar from a to b across the gap in the wall. Went through: an arrow across it
// along `out` (out of its room), a head at both ends.
struct DrawnMapDoorBar {
    DrawnMapPoint a, b;
    std::uint32_t seed = 0;
    DrawnMapPoint out;
    bool went_out = false, went_in = false;
    bool locked = false;  // red hatching over the bar
    bool paired = false;  // an arrow link ends here: its arrow is the link's, the bar gets none of its own
};
// Two doors paired across the sheet: a dashed line from one to the other, a smooth curve that leaves both doors
// straight out of their rooms.
struct DrawnMapLink {
    std::vector<DrawnMapPoint> path;  // at least two points, from one door to the other
    std::uint32_t seed = 0;
    // One long arrow through both doors, a head in each room, instead of a dashed line between two doors' arrows.
    bool arrow = false;
};
struct DrawnMapText {
    DrawnMapPoint at;
    std::string text;  // a text key
};
struct DrawnMapSymbol {
    DrawnMapPoint at;
    DrawnMapSign sign = DrawnMapSign::Lift;
};
// A flight of stairs in a room: steps across it from `low` to `high`, an arrow along the middle: the way the
// flight leads on to another room (`down`: to its low end), up where it leads nowhere else.
struct DrawnMapFlight {
    DrawnMapPoint low, high;
    float width = 0.0f;
    bool down = false;
    std::uint32_t seed = 0;
};

// The sheet's strokes in sheet metres, the bounds of all of them and Harry's arrow.
struct DrawnMapDrawing {
    std::vector<DrawnMapLine> lines;
    std::vector<DrawnMapCircle> circles;
    std::vector<DrawnMapDoorBar> doors;
    std::vector<DrawnMapLink> links;
    std::vector<DrawnMapText> labels;
    std::vector<DrawnMapSymbol> signs;
    std::vector<DrawnMapFlight> flights;
    bool any = false;
    DrawnMapBox bounds;
    bool harry = false;
    DrawnMapPoint harry_at;
    float harry_angle = 0.0f;  // radians on the sheet: 0 north, clockwise
};

struct DrawnMapPose {
    float x = 0.0f, z = 0.0f;
    float heading = 0.0f;  // radians: 0 faces +z, a quarter turn faces +x
};

// The drawing of a sheet. `event_doors`: the doors the map's events show; drawn where Harry has seen their wall.
// `floor`: only the rooms on that floor; none for every room. The floor's name for the sheet (rules.style).
std::string drawn_map_floor_name(const DrawnMapStyle& style, int floor);
// `floor`: only the rooms on that floor; none for every room.
DrawnMapDrawing drawn_map_drawing(const sh::game::DrawnMapSheet& sheet, const DrawnMapContext& ctx,
                                  const std::vector<DrawnMapPoint>& event_doors, std::optional<DrawnMapPose> harry,
                                  std::optional<int> floor = std::nullopt);
// Where another pose of the map lies on that drawing, placed as Harry's arrow is (the room it stands in, moved and
// turned as the sheet shows the room): x and z on the drawing, the heading as harry_angle. Nullopt when that room
// is not drawn on `floor` (not seen yet, hidden, or on another floor).
std::optional<DrawnMapPose> drawn_map_sheet_pose(const sh::game::DrawnMapSheet& sheet, const DrawnMapContext& ctx,
                                                 const DrawnMapPose& pose, std::optional<int> floor);

// ---- The layout tools -------------------------------------------------------------------------------------------

// What is wrong with the layout of the map's file: rooms or doors it names where there are none, unknown islands,
// rooms of one floor laid over each other. One line each; empty when it is sound.
std::vector<std::string> drawn_map_check(const DrawnMapContext& ctx, const std::vector<DrawnMapPoint>& event_doors);
// The sheet's layout as a map's file (islands, rooms, links, stairs and lift marks, hidden rooms and areas) to edit
// and ship: the rooms laid out by hand, the rest kept from the map's own file.
std::string drawn_map_export(const sh::game::DrawnMapSheet& sheet, const DrawnMapContext& ctx);

}  // namespace sh::screens
