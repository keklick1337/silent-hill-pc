// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// One undo list over a map's document and the meshes (engine/devtools/undo_order.h).

#include <filesystem>
#include <random>
#include <string>
#include <vector>

#include "engine/devtools/map_edit_doc.h"
#include "engine/devtools/mesh_edit.h"
#include "engine/devtools/undo_order.h"
#include "framework/sh_test.h"

namespace {

namespace fs = std::filesystem;
namespace me = sh::devtools::mapedit;
namespace mesh = sh::devtools::meshedit;
using sh::devtools::UndoAction;
using sh::devtools::UndoOrder;

struct Tree {
    fs::path root;
    explicit Tree(const char* name) : root(fs::temp_directory_path() / name) {
        fs::remove_all(root);
        fs::create_directories(root);
    }
    ~Tree() { fs::remove_all(root); }
};

void box(mesh::History& h, double x) { (void)mesh::add_box(h.edit("box"), {x, 0, 0}, 1, 1, 1); }

}  // namespace

SH_TEST(undo_order_walks_every_list_in_the_order_of_the_actions) {
    const Tree tree("sh_undo_order_walk");
    me::Document doc;
    SH_CHECK(doc.open(tree.root, "mymod", "map0_s01"));
    mesh::History a, b;
    UndoOrder order({&doc}, {&a, &b});
    box(a, 0);
    SH_CHECK(doc.add_floor({0, 0}, {1, 1}, 0));
    box(b, 0);
    {
        const UndoAction action("separate");
        a.edit("cut").faces.pop_back();
        box(b, 5);
        SH_CHECK(doc.add_floor({2, 2}, {3, 3}, 0));
        SH_CHECK(doc.add_floor({4, 4}, {5, 5}, 0));
    }
    SH_CHECK(order.undo_count() == 4 && order.undo_label() == "separate" && order.redo_label().empty());
    SH_CHECK(order.touches(a, false) && order.touches(doc, false) && !order.touches(a, true));
    SH_CHECK(order.undo() == "separate");
    SH_CHECK(a.mesh().faces.size() == 6 && b.mesh().faces.size() == 6 && doc.items().size() == 1);
    SH_CHECK(!order.touches(a, false) && order.touches(b, false));
    SH_CHECK(order.undo() == "box" && b.mesh().faces.empty() && doc.items().size() == 1);
    SH_CHECK(!order.undo().empty() && doc.items().empty() && a.mesh().faces.size() == 6);
    SH_CHECK(order.undo() == "box" && a.mesh().faces.empty() && order.undo().empty());
    for (int i = 0; i < 4; ++i) SH_CHECK(!order.redo().empty());
    SH_CHECK(order.redo().empty() && order.undo_count() == 4);
    SH_CHECK(a.mesh().faces.size() == 5 && b.mesh().faces.size() == 12 && doc.items().size() == 3);
}

SH_TEST(undo_order_forgets_what_was_taken_back_before_a_new_action) {
    const Tree tree("sh_undo_order_stale");
    me::Document doc;
    SH_CHECK(doc.open(tree.root, "mymod", "map0_s01"));
    mesh::History a;
    UndoOrder order({&doc}, {&a});
    SH_CHECK(doc.add_floor({0, 0}, {1, 1}, 0));
    box(a, 0);
    (void)order.undo();
    (void)order.undo();
    SH_CHECK(!order.redo_label().empty());
    // An action given up half way is none: what could be done again still can.
    a.edit("nothing");
    a.cancel();
    SH_CHECK(!order.redo_label().empty());
    box(a, 1);
    SH_CHECK(order.redo_label().empty() && order.redo().empty() && doc.items().empty());
    (void)order.undo();
    SH_CHECK(order.redo() == "box" && order.redo().empty() && doc.items().empty());
}

SH_TEST(undo_order_never_takes_back_half_an_action) {
    mesh::History a, b;
    UndoOrder order({}, {&a, &b});
    {
        const UndoAction action("both");
        box(a, 0);
        box(b, 0);
    }
    for (int i = 0; i < 300; ++i) box(a, i);
    int taken = 0;
    while (!order.undo().empty()) ++taken;
    // The list of `a` was full and lost its half of the first action.
    SH_CHECK(taken == 200 && b.mesh().faces.size() == 6 && order.undo_count() == 0);
}

SH_TEST(undo_order_trims_whole_actions_to_a_size) {
    mesh::History a, b;
    UndoOrder order({}, {&a, &b});
    for (int i = 0; i < 40; ++i) {
        const UndoAction action("grow");
        box(a, i);
        if (i % 2 == 0) box(b, i);
    }
    const std::size_t full = a.undo_bytes() + b.undo_bytes();
    order.trim(full);
    SH_CHECK(order.undo_count() == 40);
    order.trim(full / 2);
    const std::size_t left = order.undo_count();
    SH_CHECK(left > 1 && left < 40 && a.undo_bytes() + b.undo_bytes() <= full / 2);
    const std::size_t a_faces = a.mesh().faces.size(), b_faces = b.mesh().faces.size();
    for (std::size_t i = 0; i < left; ++i) SH_CHECK(order.undo() == "grow");
    SH_CHECK(order.undo().empty());
    for (std::size_t i = 0; i < left; ++i) SH_CHECK(order.redo() == "grow");
    SH_CHECK(a.mesh().faces.size() == a_faces && b.mesh().faces.size() == b_faces);
    // Steps taken back and given up by a new edit go before any that can still be taken back.
    for (std::size_t i = 2; i < left; ++i) SH_CHECK(order.undo() == "grow");
    box(b, 0);
    order.trim(full / 2);
    SH_CHECK(order.undo_count() == 3);
    order.trim(0);
    SH_CHECK(order.undo_count() == 1);
}

SH_TEST(undo_order_random_actions_undone_and_done_again) {
    const Tree tree("sh_undo_order_random");
    for (unsigned seed = 1; seed <= 30; ++seed) {
        std::mt19937 rng(seed);
        me::Document one, two;
        SH_CHECK(one.open(tree.root, "mymod", "map0_s01") && two.open(tree.root, "mymod", "map0_s02"));
        mesh::History a, b;
        UndoOrder order({&one, &two}, {&a, &b});
        const auto state = [&] {
            std::string text = mesh::write_source(a.mesh()) + mesh::write_source(b.mesh());
            for (const me::Document* d : {&one, &two})
                for (int i = 0; i < 7; ++i) text += d->file_text(i) + "|";
            return text;
        };
        const auto change = [&] {
            const double x = static_cast<double>(rng() % 50);
            switch (rng() % 4) {
                case 0:
                    box(a, x);
                    break;
                case 1:
                    box(b, x);
                    break;
                case 2:
                    (void)one.add_floor({x, 0}, {x + 1, 1}, 0);
                    break;
                default:
                    (void)two.add_wall({{x, 0}, {x + 1, 1}}, -2);
                    break;
            }
        };
        std::vector<std::string> states{state()};
        for (int step = 0; step < 60; ++step) {
            const unsigned what = rng() % 10;
            if (what < 3 && states.size() > 1) {
                const unsigned back = 1 + rng() % static_cast<unsigned>(states.size() - 1);
                for (unsigned i = 0; i < back; ++i) SH_CHECK(!order.undo().empty());
                SH_CHECK(state() == states[states.size() - 1 - back]);
                if (what == 0) {
                    states.resize(states.size() - back);
                    change();
                    states.push_back(state());
                    SH_CHECK(order.redo().empty());
                } else {
                    for (unsigned i = 0; i < back; ++i) SH_CHECK(!order.redo().empty());
                    SH_CHECK(state() == states.back() && order.redo().empty());
                }
            } else if (what < 5) {
                const UndoAction action("several");
                for (unsigned i = 0; i < 2 + rng() % 3; ++i) change();
                states.push_back(state());
            } else {
                change();
                states.push_back(state());
            }
            SH_CHECK(order.undo_count() == states.size() - 1);
        }
    }
}

SH_TEST(map_edit_doc_saves_without_a_model_whose_file_is_missing) {
    const Tree tree("sh_undo_order_without");
    me::Document doc;
    SH_CHECK(doc.open(tree.root, "mymod", "map0_s01"));
    me::ModelSource source;
    source.file = "mymod/empty.glb";
    const auto left = doc.add_model(source, {0, 0, 0}, {0, 0, 0});
    SH_CHECK(left && doc.save(5, {left.value()}));
    SH_CHECK(!fs::exists(tree.root / "maps/map0_s01/world_objects.json") && doc.dirty());
    source.file = "mymod/full.glb";
    SH_CHECK(doc.add_model(source, {1, 0, 0}, {0, 0, 0}) && doc.add_floor({0, 0}, {1, 1}, 0));
    SH_CHECK(doc.save(5, {left.value()}) && doc.dirty() && doc.items().size() == 3);
    me::Document read;
    SH_CHECK(read.open(tree.root, "mymod", "map0_s01") && read.items().size() == 2);
    SH_CHECK(read.find(left.value()) == nullptr);
    // Once it has a file it is written like the others.
    const auto all = doc.save();
    SH_CHECK(all && all.value().written.size() == 1 && !doc.dirty());
    SH_CHECK(read.open(tree.root, "mymod", "map0_s01") && read.items().size() == 3);
}
