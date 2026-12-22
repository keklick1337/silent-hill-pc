// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The map editor's document (engine/devtools/map_edit_doc.h) under long runs of edits: every kind of edit one step,
// a failed one none, undone to the first state and done again to the last one byte for byte, saved and read back the
// same; and the mistakes such runs and a review found, each with a test of its own.

#include "engine/devtools/map_edit_doc.h"

#include "formats/common/json.h"
#include "framework/sh_test.h"

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <set>
#include <string>

namespace {

namespace me = sh::devtools::mapedit;
namespace fs = std::filesystem;

constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

bool near(double a, double b) { return std::fabs(a - b) < 1e-3; }

void write(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
}

std::string read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// An empty mod folder of its own.
struct Mod {
    fs::path root;
    explicit Mod(const char* name) : root(fs::temp_directory_path() / "sh_map_edit_random" / name) {
        fs::remove_all(root);
        fs::create_directories(root);
    }
    ~Mod() { fs::remove_all(root); }
    me::Document open() const {
        me::Document doc;
        SH_CHECK(doc.open(root, "mymod", "map2_s00"));
        return doc;
    }
};

using State = std::array<std::string, me::Document::kFiles>;
State state(const me::Document& doc) {
    State s;
    for (int i = 0; i < me::Document::kFiles; ++i) s[static_cast<std::size_t>(i)] = doc.file_text(i);
    return s;
}

// What the game's readers refuse, with which they would refuse the whole file.
void check_sound(const me::Document& doc) {
    std::set<std::string> keys;
    for (const me::Item& it : doc.items()) {
        SH_CHECK(keys.insert(it.key).second);
        for (const double v : it.position) SH_CHECK(std::isfinite(v));
        if (it.kind != me::Kind::Wall && it.points.size() == 2)
            SH_CHECK(it.points[0][0] < it.points[1][0] && it.points[0][1] < it.points[1][1]);
        if (it.kind == me::Kind::Model) SH_CHECK(it.source.scale > 0.0 && it.model_name.size() <= 8);
        if (it.kind == me::Kind::Floor && it.ceiling) SH_CHECK(*it.ceiling < it.y);
        if (it.kind == me::Kind::Floor) SH_CHECK(std::abs(it.slope[0]) <= 4.0 && std::abs(it.slope[1]) <= 4.0);
    }
}

// One edit of the kinds the editor has, on something the document holds or a new thing.
bool random_edit(me::Document& doc, std::mt19937& rng) {
    const auto pick = [&rng](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
    const auto place = [&] { return pick(161) * 0.25 - 20.0; };
    const auto some = [&]() -> std::string {
        const auto& items = doc.items();
        return items.empty() ? "model:nobody"
                             : items[static_cast<std::size_t>(pick(static_cast<int>(items.size())))].key;
    };
    const auto of_kind = [&](me::Kind kind) -> std::string {
        std::vector<std::string> keys;
        for (const me::Item& it : doc.items())
            if (it.kind == kind) keys.push_back(it.key);
        return keys.empty() ? "model:nobody" : keys[static_cast<std::size_t>(pick(static_cast<int>(keys.size())))];
    };
    switch (pick(34)) {
        case 0: {
            me::ModelSource s;
            if (pick(2) == 0) {
                s.map = "map2_s00", s.model = "GAKU02_N", s.scale = pick(2) == 0 ? 1.0 : 1.5;
            } else {
                s.file = "mymod/bike.glb";
            }
            return static_cast<bool>(doc.add_model(s, {place(), 0, place()}, {0, 45.0 * pick(8), 0}));
        }
        case 1:
            return static_cast<bool>(doc.add_floor({place(), place()}, {place(), place()}, -pick(4)));
        case 2:
            return static_cast<bool>(doc.add_wall({{place(), place()}, {place(), place()}, {place(), place()}}, -2.5));
        case 3:
            return static_cast<bool>(doc.add_foliage({place(), -1.5, place()}, pick(3)));
        case 4:
            return static_cast<bool>(doc.add_camera({place(), place()}, {place(), place()}, pick(2) == 0,
                                                    {place(), -3, place()}, {place(), -1, place()}));
        case 5:
            return static_cast<bool>(doc.add_room({place(), place()}, {place(), place()}, pick(300)));
        case 6:
            return static_cast<bool>(doc.add_weather({place(), place()}, {place(), place()},
                                                     "mymod:zone_" + std::to_string(pick(20)), "snow"));
        case 7:
            return static_cast<bool>(doc.add_event({place(), place()}, pick(5) * 0.5));
        case 8:
            return static_cast<bool>(doc.add_hidden("THR0205/GAKU02_N#" + std::to_string(pick(6))));
        case 9:
            return static_cast<bool>(
                doc.add_floor_outline({{place(), 0, place()}, {place(), 0, place()}, {place(), -1, place()}}));
        case 10:
        case 11:
            return static_cast<bool>(doc.duplicate(some(), {place(), 0, place()}));
        case 12:
            return static_cast<bool>(doc.remove(some()));
        case 13:
        case 14:
            return static_cast<bool>(doc.translate(some(), {place(), pick(3) - 1.0, place()}));
        case 15:
            return static_cast<bool>(doc.set_position(some(), {place(), 0, place()}));
        case 16:
            return static_cast<bool>(doc.set_rotation(some(), {0, place() * 10, 0}));
        case 17:
        case 18:
            return static_cast<bool>(doc.rotate_y(some(), place(), place(), 15.0 * pick(24)));
        case 19:
            return static_cast<bool>(doc.scale(some(), pick(4) * 0.5, {place(), place()}));
        case 20:
            return static_cast<bool>(doc.set_scale(of_kind(me::Kind::Model), pick(5) * 0.5));
        case 21:
        case 22:
            return static_cast<bool>(doc.mirror(some(), pick(3), pick(5) - 2.0, pick(2) == 0));
        case 23:
            return static_cast<bool>(doc.set_point(some(), pick(3), {place(), place()}));
        case 24:
            return static_cast<bool>(doc.insert_point(of_kind(me::Kind::Wall), pick(3) - 1, {place(), place()}));
        case 25:
            return static_cast<bool>(doc.remove_point(of_kind(me::Kind::Wall), pick(3)));
        case 26:
            return static_cast<bool>(doc.set_ramp(of_kind(me::Kind::Floor), -1, {pick(11) - 5.0, pick(3) * 0.5}));
        case 27:
            return static_cast<bool>(doc.set_number(of_kind(me::Kind::Floor), "ceiling", pick(8) - 6.0));
        case 28:
            return static_cast<bool>(doc.set_number(some(), "ground", pick(14)));
        case 29:
            return static_cast<bool>(
                doc.set_openings(of_kind(me::Kind::Weather), {{place(), place(), place(), place()}}));
        case 30:
            return static_cast<bool>(doc.set_model_file(of_kind(me::Kind::Model), "mymod/x.glb", pick(2) == 0));
        case 31:
            return static_cast<bool>(doc.rename(some(), "mymod:named_" + std::to_string(pick(9))));
        case 32:
            return static_cast<bool>(doc.set_camera_kind(of_kind(me::Kind::Camera), pick(2) == 0 ? "zone" : "fixed",
                                                         {place(), -3, place()}));
        default:
            return static_cast<bool>(doc.set_text(some(), "description", pick(2) == 0 ? "a note" : ""));
    }
}

SH_TEST(map_edit_doc_random_edits_undo_redo_save_and_reload) {
    Mod mod("sequences");
    for (unsigned seed = 1; seed <= 40; ++seed) {
        fs::remove_all(mod.root);
        std::mt19937 rng(seed);
        me::Document doc = mod.open();
        std::vector<State> states{state(doc)};
        for (int i = 0; i < 80; ++i) {
            const std::size_t before = doc.undo_count();
            const bool done = random_edit(doc, rng);
            const State now = state(doc);
            // A step for every change and none for what changed nothing.
            SH_CHECK(doc.undo_count() == before + (now != states.back() ? 1 : 0));
            SH_CHECK(done || now == states.back());
            if (now != states.back()) states.push_back(now);
        }
        check_sound(doc);
        const State last = state(doc);
        SH_CHECK(doc.save(1) && !doc.dirty());
        // A file that never had anything is not made: its text is empty then.
        const State again = state(mod.open());
        for (std::size_t i = 0; i < again.size(); ++i)
            SH_CHECK(again[i] == last[i] || (again[i].empty() && last[i].find("[]") != std::string::npos));
        for (std::size_t i = states.size() - 1; i-- > 0;) {
            SH_CHECK(!doc.undo().empty());
            SH_CHECK(state(doc) == states[i]);
        }
        SH_CHECK(!doc.can_undo() && (states.size() == 1 || doc.dirty()));
        // Saved with everything taken back, nothing is there after a reload.
        SH_CHECK(doc.save(1) && mod.open().items().empty());
        for (std::size_t i = 1; i < states.size(); ++i) SH_CHECK(!doc.redo().empty() && state(doc) == states[i]);
        SH_CHECK(!doc.can_redo() && state(doc) == last);
        SH_CHECK(doc.save(1) && mod.open().items().size() == doc.items().size());
    }
}

SH_TEST(map_edit_doc_a_failed_or_empty_edit_is_no_step) {
    Mod mod("no_step");
    me::Document doc = mod.open();
    const std::string floor = doc.add_floor({0, 0}, {4, 4}, 0).value();
    SH_CHECK(doc.translate(floor, {1, 0, 0}));
    SH_CHECK(doc.undo() == "move" && doc.can_redo());
    SH_CHECK(!doc.set_rotation(floor, {0, 90, 0}) && !doc.set_number(floor, "id", 1));
    SH_CHECK(doc.translate(floor, {0, 0, 0}) && doc.set_number(floor, "y", 0));
    SH_CHECK(doc.undo_count() == 1 && doc.can_redo());
    SH_CHECK(doc.redo() == "move" && near(doc.find(floor)->points[0][0], 1));
    // Several in one step, one of which fails: the others stand.
    doc.begin("two");
    SH_CHECK(doc.translate(floor, {1, 0, 0}) && !doc.set_rotation(floor, {0, 1, 0}));
    doc.commit();
    SH_CHECK(doc.undo_count() == 3 && doc.undo() == "two");
}

SH_TEST(map_edit_doc_a_copy_that_fails_leaves_nothing) {
    Mod mod("copy");
    write(mod.root / "maps/map2_s00/mod_events.json", R"({"events": [{"id": "mymod:door", "point": 3}]})");
    me::Document doc = mod.open();
    SH_CHECK(!doc.duplicate("event:mymod:door", {1, 0, 0}));
    SH_CHECK(doc.items().size() == 1 && !doc.can_undo() && !doc.dirty());
}

SH_TEST(map_edit_doc_undone_to_what_is_on_the_disk_is_not_unsaved) {
    Mod mod("dirty");
    me::Document doc = mod.open();
    const std::string wall = doc.add_wall({{0, 0}, {4, 0}}, -2.5).value();
    SH_CHECK(doc.dirty() && !doc.undo().empty() && !doc.dirty());
    SH_CHECK(!doc.redo().empty() && doc.save() && !doc.dirty());
    SH_CHECK(doc.translate(wall, {1, 0, 0}) && doc.dirty() && !doc.undo().empty() && !doc.dirty());
    // The first thing of a new file taken back after a save: the file no longer brings it back.
    SH_CHECK(!doc.undo().empty() && doc.dirty());
    const auto saved = doc.save();
    SH_CHECK(saved && saved.value().written.size() == 1 && !saved.value().backup.empty() && !doc.dirty());
    SH_CHECK(mod.open().items().empty());
    SH_CHECK(!doc.redo().empty() && doc.dirty() && doc.save() && mod.open().items().size() == 1);
}

SH_TEST(map_edit_doc_writes_nothing_the_game_refuses) {
    Mod mod("refused");
    me::Document doc = mod.open();
    SH_CHECK(!doc.add_floor({1, 1}, {1, 4}, 0) && !doc.add_floor({kNan, 0}, {1, 1}, 0) &&
             !doc.add_floor({0, 0}, {1, 1}, kInf));
    SH_CHECK(!doc.add_room({0, 0}, {0, 0}, 3) && !doc.add_wall({{0, 0}, {kInf, 0}}, -2.5));
    SH_CHECK(!doc.add_weather({0, 0}, {5000, 1}, "mymod:far", "snow") && !doc.add_foliage({0, 0, 0}, 2));
    SH_CHECK(!doc.can_undo() && doc.items().empty());
    const std::string floor = doc.add_floor({0, 0}, {4, 4}, 0).value();
    SH_CHECK(!doc.set_number(floor, "ground", 12) && !doc.set_number(floor, "ceiling", 0) &&
             !doc.set_number(floor, "y", 101));
    // A key the reader does not know costs the mod the file as well.
    SH_CHECK(!doc.set_number(floor, "yy", 1) && !doc.set_triple(floor, "position", {1, 1, 1}));
    SH_CHECK(!doc.set_number(floor, "y", kNan) && !doc.set_ramp(floor, 0, {5, 0}) &&
             !doc.set_ramp(floor, kNan, {1, 0}));
    SH_CHECK(!doc.set_point(floor, 0, {4, 1}) && !doc.translate(floor, {kInf, 0, 0}) &&
             !doc.scale(floor, 0.0001, {0, 0}));
    SH_CHECK(!doc.rotate_y(floor, 0, 0, kNan) && !doc.scale(floor, kInf, {0, 0}));
    const std::string model =
        doc.add_model({{}, {}, {}, "mymod/bike.glb", {}, 1.0, false}, {0, 0, 0}, {0, 0, 0}).value();
    SH_CHECK(!doc.set_scale(model, 0.00001) && !doc.set_scale(model, kInf) && !doc.set_position(model, {0, kNan, 0}));
    SH_CHECK(!doc.set_scale(model, 1e30) && !doc.translate(model, {1e9, 0, 0}));
    SH_CHECK(!doc.add_model({{}, {}, {}, "mymod/bike.glb", {}, 0.00001, false}, {0, 0, 0}, {0, 0, 0}));
    SH_CHECK(doc.undo_count() == 2);
    check_sound(doc);
    // What a file has wrong already can be put right piece by piece.
    write(mod.root / "maps/map2_s00/mod_collision.json",
          R"({"solids": [{"id": "mymod:bad", "floor": [0, 0, 0, 4], "y": 300}]})");
    me::Document bad = mod.open();
    SH_CHECK(bad.set_number("floor:mymod:bad", "y", 0) && bad.set_point("floor:mymod:bad", 1, {4, 4}));
    check_sound(bad);
}

SH_TEST(map_edit_doc_a_ceiling_stays_over_its_floor) {
    Mod mod("ceiling");
    me::Document doc = mod.open();
    const std::string floor = doc.add_floor({0, 0}, {4, 4}, 0).value();
    SH_CHECK(doc.set_number(floor, "ceiling", -3) && doc.translate(floor, {0, -5, 0}));
    SH_CHECK(near(*doc.find(floor)->ceiling, -8));
    SH_CHECK(doc.mirror(floor, 1, 0) && near(doc.find(floor)->y, 5) && near(*doc.find(floor)->ceiling, 2));
}

// The height of a rectangle's ramp at a place.
double ramp_at(const me::Item& it, double x, double z) {
    return it.y + it.slope[0] * (x - it.points[0][0]) + it.slope[1] * (z - it.points[0][1]);
}

SH_TEST(map_edit_doc_a_mirrored_or_scaled_ramp_keeps_its_ends) {
    Mod mod("ramp");
    me::Document doc = mod.open();
    const std::string ramp = doc.add_floor({1, 2}, {5, 4}, 0).value();
    SH_CHECK(doc.set_ramp(ramp, -1, {-0.5, 0.25}));
    const me::Item was = *doc.find(ramp);
    SH_CHECK(doc.mirror(ramp, 0, 0));
    for (const double x : {1.0, 5.0})
        for (const double z : {2.0, 4.0}) SH_CHECK(near(ramp_at(*doc.find(ramp), -x, z), ramp_at(was, x, z)));
    SH_CHECK(doc.mirror(ramp, 0, 0) && doc.mirror(ramp, 2, 1));
    for (const double x : {1.0, 5.0})
        for (const double z : {2.0, 4.0}) SH_CHECK(near(ramp_at(*doc.find(ramp), x, 2 - z), ramp_at(was, x, z)));
    SH_CHECK(doc.mirror(ramp, 2, 1) && doc.mirror(ramp, 1, 0));
    SH_CHECK(near(ramp_at(*doc.find(ramp), 5, 4), -ramp_at(was, 5, 4)));
    SH_CHECK(doc.mirror(ramp, 1, 0) && doc.scale(ramp, 2, {0, 0}));
    SH_CHECK(near(ramp_at(*doc.find(ramp), 10, 8), ramp_at(was, 5, 4)));
}

SH_TEST(map_edit_doc_a_turned_box_keeps_its_size_and_what_it_holds) {
    Mod mod("turn");
    me::Document doc = mod.open();
    const std::string room = doc.add_room({0, 0}, {4, 2}, 3).value();
    // Half a quarter once left a room of no width.
    SH_CHECK(doc.rotate_y(room, 2, 1, 45));
    const auto size = [&](const std::string& key) {
        const auto& p = doc.find(key)->points;
        return std::array<double, 2>{p[1][0] - p[0][0], p[1][1] - p[0][1]};
    };
    SH_CHECK(near(size(room)[0], 2) && near(size(room)[1], 4));
    SH_CHECK(doc.rotate_y(room, 2, 1, -45) && near(size(room)[0], 4) && near(size(room)[1], 2));
    const std::string zone = doc.add_camera({0, 0}, {4, 2}, false, {}, {}).value();
    SH_CHECK(doc.rotate_y(zone, 0, 0, 90));
    // (4, 2) goes to (2, -4), and the camera's box, two metres wider, with it.
    SH_CHECK(near(doc.find(zone)->points[0][1], -4) && near(doc.find(zone)->points[1][0], 2));
    SH_CHECK(near((*doc.find(zone)->road)[0], -2) && near((*doc.find(zone)->road)[1], 4) &&
             near((*doc.find(zone)->road)[2], -6) && near((*doc.find(zone)->road)[3], 2));
    const std::string snow = doc.add_weather({0, 0}, {4, 2}, "mymod:porch", "none").value();
    SH_CHECK(doc.set_openings(snow, {{0, 0, 4, 0}}) && doc.rotate_y(snow, 0, 0, 90));
    SH_CHECK(near(doc.find(snow)->openings[0][3], -4) && near(doc.find(snow)->openings[0][2], 0));
    SH_CHECK(doc.mirror(snow, 2, 0) && near(doc.find(snow)->openings[0][3], 4));
    SH_CHECK(doc.scale(snow, 0.5, {0, 0}) && near(doc.find(snow)->openings[0][3], 2));
    const std::string event = doc.add_event({4, 2}, 0.5).value();
    SH_CHECK(doc.rotate_y(event, 0, 0, 90) && near(doc.find(event)->position[0], 2) &&
             near(doc.find(event)->position[2], -4));
}

SH_TEST(map_edit_doc_one_name_is_one_mesh_at_one_size) {
    Mod mod("names");
    me::Document doc = mod.open();
    me::ModelSource s{{}, {}, {}, "mymod/bike.glb", {}, 1.00001, false};
    const std::string a = doc.add_model(s, {0, 0, 0}, {0, 0, 0}).value(),
                      b = doc.add_model(s, {1, 0, 0}, {0, 0, 0}).value();
    SH_CHECK(doc.find(a)->model_name == doc.find(b)->model_name);
    // Two sizes of one file moved to another file, each keeping its size.
    SH_CHECK(doc.set_scale(b, 2) && doc.set_model_file(a, "mymod/new.glb", true) &&
             doc.set_model_file(b, "mymod/new.glb", true));
    SH_CHECK(near(doc.find(b)->source.scale, 2) && doc.find(a)->model_name != doc.find(b)->model_name);
}

SH_TEST(map_edit_doc_backups_of_one_second_sort_by_age) {
    Mod mod("backups");
    write(mod.root / "a.txt", "0");
    std::vector<std::string> made;
    for (int i = 1; i <= 12; ++i) {
        made.push_back(me::backup_files(mod.root, {"a.txt"}, 100).value());
        write(mod.root / "a.txt", std::to_string(i));
    }
    const auto listed = me::list_backups(mod.root);
    SH_CHECK(listed.size() == 12);
    for (std::size_t i = 0; i < listed.size() && listed.size() == 12; ++i) SH_CHECK(listed[i].name == made[11 - i]);
    SH_CHECK(read(mod.root / ".editor_backups" / made[11] / "a.txt") == "11");
}

SH_TEST(map_edit_doc_opens_another_map_after_a_group_left_open) {
    Mod mod("group");
    me::Document doc = mod.open();
    doc.begin_group("left open");
    SH_CHECK(doc.open(mod.root, "mymod", "map2_s01"));
    SH_CHECK(doc.add_floor({0, 0}, {1, 1}, 0) && doc.undo_count() == 1);
}

}  // namespace
