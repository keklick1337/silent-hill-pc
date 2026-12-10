// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// Console commands over what Harry carries: give, equip, areamap, saturate. Items go by their names of items/; what
// comes along with an item and the named sets are data: gamedata/config/give_kits.json.

#include "engine/debug/commands/command_groups.h"
#include "engine/debug/commands/command_kit.h"
#include "engine/game_state/game_state.h"
#include "engine/game_state/save_record.h"
#include "engine/ids/game_numbers.h"
#include "engine/ids/ids.h"
#include "engine/inventory/game/inventory_host.h"
#include "engine/inventory/item_catalog.h"
#include "engine/items/item_library.h"
#include "engine/log/sh_log.h"
#include "engine/mods/data_reload.h"
#include "engine/runtime/game_hooks.h"
#include "engine/vfs/vfs_data_json.h"
#include "formats/common/json.h"
#include "input/pc_quick_actions.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sh::debug::commands {

namespace {

namespace gs = sh::game_state;

// ---- gamedata/config/give_kits.json ----

struct Portion {
    int item = 0;
    int count = 1;
};

struct GiveKits {
    std::map<int, std::vector<Portion>> with;  // item number -> what comes along
    std::vector<int> fire_unlock;
    std::map<std::string, std::vector<Portion>> sets;  // lower-case set name -> the items
};

const sh::items::ItemLibrary* item_library() { return sh::inventory::item_catalog().library(); }

int item_number_of(const std::string& name) { return sh::ids::item_number(name.c_str()); }

std::vector<Portion> portions(const sh::json::Value* list, const char* where) {
    std::vector<Portion> out;
    if (list == nullptr || !list->is_array()) return out;
    for (const sh::json::Value& entry : list->array()) {
        const sh::json::Value* name = entry.find("item");
        const int item = name != nullptr && name->is_string() ? item_number_of(name->string()) : -1;
        if (item <= 0) {
            SH_LOG_ERROR(CONSOLE, "give_kits.json, %s: no item called %s", where,
                         name != nullptr && name->is_string() ? name->string().c_str() : "(missing)");
            continue;
        }
        const sh::json::Value* count = entry.find("count");
        out.push_back({item, count != nullptr && count->is_integer() ? static_cast<int>(count->integer()) : 1});
    }
    return out;
}

GiveKits read_kits() {
    GiveKits kits;
    const std::optional<std::string> text = ShVfs_ReadDataJsonText("config/give_kits.json");
    const Result<sh::json::Value> document = text ? sh::json::parse(*text) : Result<sh::json::Value>::fail("missing");
    if (!document || !document.value().is_object()) {
        SH_LOG_ERROR(CONSOLE, "gamedata/config/give_kits.json: %s; give hands out items alone",
                     document ? "not an object" : document.error().c_str());
        return kits;
    }
    const sh::json::Value& root = document.value();
    if (const sh::json::Value* with = root.find("with"); with != nullptr && with->is_object()) {
        for (const auto& [name, list] : with->members()) {
            const int item = item_number_of(name);
            if (item <= 0) {
                SH_LOG_ERROR(CONSOLE, "give_kits.json, with: no item called %s", name.c_str());
                continue;
            }
            kits.with[item] = portions(&list, name.c_str());
        }
    }
    if (const sh::json::Value* unlock = root.find("fire_unlock"); unlock != nullptr && unlock->is_array()) {
        for (const sh::json::Value& name : unlock->array()) {
            if (name.is_string() && item_number_of(name.string()) > 0)
                kits.fire_unlock.push_back(item_number_of(name.string()));
        }
    }
    if (const sh::json::Value* sets = root.find("sets"); sets != nullptr && sets->is_object()) {
        for (const auto& [name, list] : sets->members()) kits.sets[lower(name)] = portions(&list, name.c_str());
    }
    return kits;
}

const GiveKits& kits() {
    static GiveKits table;
    static std::uint32_t seen = sh::mods::kNeverRead;
    if (sh::mods::data_stale(seen)) table = read_kits();
    return table;
}

// Health, ammo and portable items add up; anything else is given only when Harry does not hold it yet.
void hand_over(const Portion& portion) {
    const sh::items::ItemDef* def = sh::inventory::game::item_def(static_cast<std::uint8_t>(portion.item));
    const bool adds_up = def != nullptr && (def->group == "health" || def->group == "ammo" || def->group == "portable");
    if (!adds_up && gs::inventory_has(portion.item)) return;
    const int given = sh::hooks::game_item_given(portion.item, portion.count != 0 ? portion.count : 1, "console");
    if (given > 0) gs::inventory_add(portion.item, given);
}

void unlock_if_needed(int item) {
    const std::vector<int>& unlock = kits().fire_unlock;
    if (std::find(unlock.begin(), unlock.end(), item) != unlock.end()) gs::unlock_hyperblaster();
}

// An item by its own name ("mod:Name" or the short name, any case).
const sh::items::ItemDef* item_named(const std::string& name) {
    const sh::items::ItemLibrary* library = item_library();
    if (library == nullptr) return nullptr;
    for (const sh::items::ItemDef& item : library->items()) {
        if (item.number != 0 && (same_word(name, item.id) || same_word(name, sh::ids::local_name(item.id)))) {
            return &item;
        }
    }
    return nullptr;
}

Result<void> run_give(Context& ctx, const Args& args) {
    const std::vector<std::string> words = spaced_words(args);
    if (words.empty()) {
        say_text(ctx, "give <item> [count] | give @<set>; Tab completes the names");
        return done();
    }
    if (words[0].size() > 1 && words[0][0] == '@') {
        const auto set = kits().sets.find(lower(words[0].substr(1)));
        if (set == kits().sets.end()) {
            say(ctx, "give: no set called %s in give_kits.json", words[0].c_str());
            return done();
        }
        for (const Portion& portion : set->second) {
            hand_over(portion);
            unlock_if_needed(portion.item);
        }
        say(ctx, "handed out the %s set (%d kinds of item)", set->first.c_str(), static_cast<int>(set->second.size()));
        return done();
    }
    const sh::items::ItemDef* item = item_named(words[0]);
    if (item == nullptr) {
        say(ctx, "give: no item called '%s'", words[0].c_str());
        return done();
    }
    // One pickup's worth unless a count is given.
    const int count = words.size() >= 2 ? std::max(1, whole(words[1])) : item->pickup_count;
    hand_over({item->number, count});
    const auto along = kits().with.find(item->number);
    if (along != kits().with.end()) {
        for (const Portion& portion : along->second) hand_over(portion);
    }
    unlock_if_needed(item->number);
    say(ctx, "%s x%d%s", item->id.c_str(), count, along != kits().with.end() ? " and what comes with it" : "");
    return done();
}

// What Harry carries, slot by slot (scripted checks of pickups and hand-overs read it from the log).
Result<void> run_inventory(Context& ctx, const Args&) {
    const sh::game::SaveRecord& save = sh::game::save_record();
    std::string line;
    int kinds = 0;
    for (const sh::game::SaveItem& it : save.items) {
        if (it.item == 0xFF || it.count <= 0) continue;
        const char* name = sh::ids::item_name(it.item);
        line += std::string(kinds++ == 0 ? "" : ", ") + (name != nullptr ? name : std::to_string(it.item)) + " x" +
                std::to_string(it.count);
    }
    say(ctx, "inventory (%d of %d slots): %s", kinds, static_cast<int>(save.slot_count),
        kinds == 0 ? "empty" : line.c_str());
    return done();
}

Result<void> run_equip(Context& ctx, const Args& args) {
    const std::string name = args.joined(0);
    const sh::items::ItemDef* item = item_named(name);
    const sh::items::ItemLibrary* library = item_library();
    if (item == nullptr || library == nullptr || library->weapon_of_item(item->number) == nullptr) {
        say(ctx, "equip: '%s' is no weapon's item", name.c_str());
        return done();
    }
    say(ctx, Pc_EquipOwnedWeapon(item->number) ? "%s in hand" : "%s cannot be taken in hand now (not held, or busy)",
        item->id.c_str());
    return done();
}

void complete_items(std::string_view, std::vector<Candidate>& out) {
    if (const sh::items::ItemLibrary* library = item_library()) {
        for (const sh::items::ItemDef& item : library->items()) {
            if (item.number != 0) out.push_back({std::string(sh::ids::local_name(item.id)), item.group});
        }
    }
    for (const auto& [name, list] : kits().sets) out.push_back({"@" + name, "a set of give_kits.json"});
}

void complete_weapons(std::string_view, std::vector<Candidate>& out) {
    const sh::items::ItemLibrary* library = item_library();
    if (library == nullptr) return;
    for (const sh::items::ItemDef& item : library->items()) {
        if (item.number != 0 && library->weapon_of_item(item.number) != nullptr) {
            out.push_back({std::string(sh::ids::local_name(item.id)), {}});
        }
    }
}

// ---- area maps ----
//
// The area maps are bits of the save, not inventory items, so they have a command of their own. Their names
// are the pages of gamedata/paper_maps.json, in the game's page order.

std::string area_map_name(int page) {
    const char* id = sh::ids::paper_map_name(page);
    return id != nullptr ? std::string(sh::ids::local_name(id)) : std::string();
}

void complete_area_maps(std::string_view, std::vector<Candidate>& out) {
    static std::vector<Candidate> cache;
    if (cache.empty()) {
        cache.push_back({"list", "the area maps, the held ones marked"});
        cache.push_back({"all", "every area map"});
        for (int page = 0; page < gs::kPaperMaps; ++page) cache.push_back({area_map_name(page), {}});
    }
    out.insert(out.end(), cache.begin(), cache.end());
}

Result<void> run_givemap(Context& ctx, const Args& args) {
    const std::string what = upper(args.joined(0));
    if (what == "LIST") {
        LineWrapper list(ctx, 200, 8, " ");
        for (int page = 0; page < gs::kPaperMaps; ++page) {
            const std::string name = area_map_name(page);
            list.add(std::to_string(page) + " " + name + (gs::paper_map_held(page) ? "+" : ""), name.size());
        }
        list.flush();
        say_text(ctx, "(+ marks a map Harry holds)");
        return done();
    }
    if (what == "ALL") {
        int added = 0;
        for (int page = 0; page < gs::kPaperMaps; ++page) {
            if (gs::paper_map_held(page)) continue;
            gs::grant_paper_map(page);
            ++added;
        }
        say(ctx, "every area map is held now (%d new)", added);
        return done();
    }

    int page = 0;
    int typed_number = 0;
    if (what.empty()) {
        // The area Harry stands in; areas without a map of their own all carry the Other Places tag.
        page = gs::save_paper_map();
        if (page == gs::kPaperMapOtherPlaces) {
            say_text(ctx, "Harry is where no area map covers (the game files it under Other Places)");
            return done();
        }
        if (page < 0 || page >= gs::kPaperMaps) {
            say(ctx, "this place names map page %d, which does not exist", page);
            return done();
        }
    } else if (std::sscanf(what.c_str(), "%d", &typed_number) == 1) {
        if (typed_number < 0 || typed_number >= gs::kPaperMaps) {
            say(ctx, "area maps are numbered 0..%d", gs::kPaperMaps - 1);
            return done();
        }
        page = typed_number;
    } else {
        while (page < gs::kPaperMaps && !same_word(what, area_map_name(page))) ++page;
        if (page >= gs::kPaperMaps) {
            say(ctx, "no area map called '%s'; 'areamap list' names them", what.c_str());
            return done();
        }
    }

    const std::string name = area_map_name(page);
    if (gs::paper_map_held(page)) {
        say(ctx, "Harry holds the %s map already", name.c_str());
    } else {
        gs::grant_paper_map(page);
        say(ctx, "the %s map is Harry's now", name.c_str());
    }
    return done();
}

}  // namespace

void register_item_commands(Registry& registry) {
    add(registry, "give", "items", "put an item, with what comes along with it, into the inventory",
        {arg("item", ArgType::String, false, "an item of items/ by name, or @set", {}, complete_items),
         arg("count", ArgType::Int, true, "how many; one pickup's worth when left out")},
        run_give, {},
        "A gun comes with a box of its rounds (give_kits.json, with). Health, ammo and portable items add up; any\n"
        "other item is given only when Harry does not hold it. 'give @ammo', '@arsenal', '@healing' hand out sets.");

    add(registry, "inventory", "items", "list what Harry carries: each item and its count", {}, run_inventory);

    add(registry, "equip", "items", "take a weapon Harry holds in hand",
        {arg("weapon", ArgType::String, false, "the weapon's item name", {}, complete_weapons)}, run_equip);

    add(registry, "areamap", "items", "give an area map, or list them",
        {arg("map", ArgType::String, true, "an area's name or number, list or all; none: the area Harry is in", {},
             complete_area_maps)},
        run_givemap);

    // For scenarios: the health still to come back, as after an ampoule.
    add(registry, "saturate", "items", "health still to come back, as after an ampoule", {opt_number("points", "")},
        [](Context& ctx, const Args& args) {
            const double points = real(args.str(0));
            gs::set_health_saturation(static_cast<std::int32_t>(points * 4096.0));
            say(ctx, "%.1f health to come back", points);
            return done();
        });
}

}  // namespace sh::debug::commands
