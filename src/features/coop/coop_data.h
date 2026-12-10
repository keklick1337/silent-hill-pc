// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a multiplayer session reads of the game's data: the rules (config/coop.json), a map's own rules and the names
// and shapes of its event handlers, the role of each item, the fingerprint of the base data and the active mods that
// peers compare before they play together.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "engine/coop/coop_rules.h"
#include "net/protocol/messages.h"

namespace sh::features::coop {

// The rules after mods merged theirs; the base file's rules when the merged text is broken (logged).
const sh::coop::Rules& rules();
void reload_rules();

struct Handler {
    std::string name;
    std::string shape;
};

// The current map's rules and handler table, read again when the map changes.
struct MapData {
    std::string map;
    sh::coop::MapRules rules;
    bool has_rules = false;
    std::map<int, Handler> handlers;  // by handler slot
    // The flags that keep a weapon or a tool lying on this map taken (a world object named as the item, its
    // flags_clear): each player takes his own, however a script takes it up (the steel pipe's question).
    std::vector<std::string> own_flags;
};
const MapData& map_data(const std::string& map);

sh::coop::ItemRole item_role(const std::string& item);

// SHA-256 over the base data the game ships (the files under gamedata/ the import does not write), in a stable order;
// computed once (a few hundred milliseconds), on the thread that asks first.
sh::net::Digest base_data_hash();

// The active mods: id, version and a SHA-256 over each one's files (coop_mod_files.h tree_hash of its folder).
std::vector<sh::net::ModInfo> active_mods();

}  // namespace sh::features::coop
