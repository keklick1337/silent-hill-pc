// SPDX-License-Identifier: GPL-3.0-or-later
//
// The rules of a multiplayer session as data (gamedata/config/coop.json, docs/coop/architecture.md): how many may
// play, the characters a player can pick, the starting kit, what each kind of item does in a shared game, which map
// events gather every player and how close they must stand, revival at save points, how often the peers tell each
// other what they see. Nothing here touches the running game; features/coop applies it.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "formats/common/status.h"

namespace sh::coop {

// A character a player can be: the type (a name of chara/) whose "as_player" model and portrait he wears; Harry's
// controls, animations and sounds stay.
struct Playable {
    std::string id;         // "Harry", "Cybil": what the lobby shows and the save keeps
    std::string chara;      // chara/<name>/
    std::string label;      // text key of the name in the lobby
    bool unique = true;     // two players may not both pick it
    // The turn of the map arrow's hue, degrees: 0 keeps the game's own arrow (Harry's), any other value is the same
    // arrow in another colour.
    float map_hue = 0.0f;
};

struct KitItem {
    std::string item;
    int count = 1;
};

// What an item is in a shared game (items/<Name>.json key "coop", else its "group" by roles_by_group).
enum class ItemRole : std::uint8_t {
    Consumable,  // taken once (the first player has it), lost at death, may be handed over with a count
    Weapon,      // every player takes his own; kept at death
    Story,       // taken once, handed over freely; at death it goes to a living player
    Tool,        // the flashlight, the radio: everyone has his own
};
const char* role_name(ItemRole role);
std::optional<ItemRole> role_from_name(std::string_view name);

// How a map event plays in a shared game.
enum class EventPlay : std::uint8_t {
    Local,   // only the player who started it (an item, a message, a room door)
    Gather,  // every player is put into it (a cutscene)
    Door,    // a way out of the map: every player must stand near it first, then all go
};
std::optional<EventPlay> event_play_from_name(std::string_view name);

struct EventRule {
    EventPlay play = EventPlay::Local;
    std::int32_t radius = 0;  // Q12 metres; 0: no gathering needed
    bool hide_partners = false;  // the partners are not drawn while it plays
};

struct Rules {
    int max_players = 4;
    std::vector<Playable> characters;
    std::string host_character = "Harry";
    std::string joiner_character = "Cybil";
    std::vector<KitItem> starting_kit;
    // Where a shared new game of the base story starts: the map, the map point the players stand at, the flags of
    // the story before it (what the alley and the cafe left done), and how far apart the players are placed.
    std::string start_map = "map2_s00";
    int start_point = 1;
    std::vector<std::string> start_flags;
    std::vector<std::string> start_paper_maps;  // the paper map pages they hold (the town's, as the cafe gave it)
    std::int32_t start_spacing = 1 * 4096;

    std::map<std::string, ItemRole> roles_by_group;
    ItemRole default_role = ItemRole::Story;
    std::int32_t hand_over_radius = 3 * 4096;  // consumables are handed to a partner this close

    // Map events: by the shape of their handler (handlers.json "shape"), by handler name, and the doors out of a map.
    std::map<std::string, EventPlay> play_by_shape;
    std::map<std::string, EventPlay> play_by_handler;
    EventRule map_door{EventPlay::Door, 5 * 4096, false};
    bool hide_partners_in_scenes = true;
    std::string wait_message = "ui.coop.wait_for_partner";

    // Death and revival.
    std::string revive_question = "ui.coop.revive_question";
    std::int32_t revive_distance = 1 * 4096;  // the revived player appears this far from the save point's user
    // A player who joins a game in progress: copies of the host's weapons (guns with one full magazine and no
    // spare ammunition) and of his tools; no consumables, no story items. He appears this far beside the host.
    bool late_weapons = true;
    bool late_tools = true;
    std::int32_t late_distance = 1 * 4096;

    // What the peers send, in logic ticks (30 a second).
    int pose_every_ticks = 2;
    int enemies_every_ticks = 3;
    int checksum_every_ticks = 150;
    // A remote body is shown this far behind the newest state, to have two states to blend between.
    int interpolation_ms = 100;
    // Correction of a local enemy towards the host's: the share of the gap closed each tick (Q12), and the gap beyond
    // which it is put there at once.
    std::int32_t enemy_blend = 1024;
    std::int32_t enemy_snap_distance = 3 * 4096;
    // Players are solid to each other: the radius of each (Q12 metres).
    std::int32_t player_radius = 1228;  // 0.3 m
    // With friendly fire on: the share of an attack's power (as an enemy takes it) a partner loses, in percent. A
    // handgun shot is 100, all of Harry's health.
    int friendly_fire_percent = 10;

    const Playable* playable(std::string_view id) const;
};

// Reads coop.json (the text after mods merged theirs). Unknown keys are refused, so a typo is not silently ignored.
Result<Rules> parse_rules(std::string_view text);

// A map's own rules (maps/<map>/coop.json): events by the name of their handler ("MapEvent_CafeCutscene") or, for
// an event a mod added, by its own name ("<mod id>:<name>"), each a Gather, Door or Local with its radius.
struct MapRules {
    std::map<std::string, EventRule, std::less<>> events;
};
Result<MapRules> parse_map_rules(std::string_view text);

// How an event of a map plays: the map's own entry for its name (a mod's event) or its handler, else the rules by
// its handler's name, else by its handler's shape, else a map door by `loads_map`, else Local.
EventRule event_rule(const Rules& rules, const MapRules* map, std::string_view name, std::string_view handler,
                     std::string_view shape, bool loads_map);

// Whether every living player stands within `radius` (Q12 metres, on the ground plane) of `x`, `z`.
struct PlayerSpot {
    std::int32_t x = 0, z = 0;
    bool alive = true;
    bool on_map = true;
};
bool everyone_near(const std::vector<PlayerSpot>& players, std::int32_t x, std::int32_t z, std::int32_t radius);

// The names players are shown by, in the order given: names that are the same (any case of ASCII letters) get " 1",
// " 2"... in that order, so two players who kept their character's name are Harry 1 and Harry 2; a name nobody
// shares stays as it is. A numbered name is cut first to stay within `max_bytes`, between UTF-8 characters.
std::vector<std::string> numbered_names(const std::vector<std::string>& names, std::size_t max_bytes);

}  // namespace sh::coop
