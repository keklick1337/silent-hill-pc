// SPDX-License-Identifier: GPL-3.0-or-later
//
// The few places where the running game asks a multiplayer session (features/coop) what to do. Every entry is empty
// until a session starts and empty again when it ends, so a single-player game takes none of these branches.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sh::coop {

// A player as the map screens show him: where he stands and the turn of his arrow's hue (coop.json map_hue).
struct MapMarker {
    std::string map;
    std::int32_t x = 0, z = 0;  // Q12 metres
    std::int16_t heading = 0;   // Q12 turns
    float hue = 0.0f;
    bool local = false;  // this game's own player: only his hue is taken, his place is the game's
};

// A partner of a shared game as the host's save keeps him: by name, in his character, with what he carried.
struct SavedPartner {
    struct Item {
        std::string item;  // namespaced item name
        std::int32_t count = 0;
        bool operator==(const Item&) const = default;
    };
    std::string name;
    std::string character;  // coop.json playable id
    std::int32_t health = 0;  // Q12
    std::vector<Item> items;
    bool operator==(const SavedPartner&) const = default;
};

struct Link {
    // The trigger scan of a frame started map event `event` (its system state and parameter): false holds it, the
    // frame reports no event (a door out of the map while a partner is far, a scene the host plays for everyone).
    bool (*event_gate)(int event, int sys_state, int param) = nullptr;
    // After the player is drawn: the partners on the same map.
    void (*draw_partners)() = nullptr;
    // The player's death is about to start the game over: true when the session takes it (the player is out and
    // waits for a revival; the world goes on), false for the game over.
    bool (*player_died)() = nullptr;
    // True while a session keeps cheats and debug tools out (the debug menu, the modding editor); its host may
    // allow them.
    bool (*cheats_blocked)() = nullptr;
    // Loops of their own that hold the main loop (a movie) call it each of their frames: the session's network only.
    void (*network_pump)() = nullptr;
    // The overlay of the frame: partner markers, names and the session's notices.
    void (*draw_overlay)() = nullptr;
    // True while the game must not pause: the pause button does nothing, no message stops the world, and the
    // session runs the world under the inventory, map and options screens itself.
    bool (*keep_world_running)() = nullptr;
    // The players the map screens draw as arrows: this player (for the hue of his arrow) and the partners.
    std::vector<MapMarker> (*map_markers)() = nullptr;
    // True while this player is out and watches a partner: his own body is not drawn (it follows the partner).
    bool (*player_hidden)() = nullptr;
    // The inventory's Give row: how many of item `item` (a stack of `count`) may go to the nearest partner now (0:
    // no Give), and handing them over.
    int (*give_max)(int item, int count) = nullptr;
    void (*give)(int item, int count) = nullptr;
    // The host's save writes the partners of the session; a loaded save hands them back (empty: a game alone).
    std::vector<SavedPartner> (*save_partners)() = nullptr;
    void (*load_partners)(const std::vector<SavedPartner>& partners) = nullptr;
};

Link& link();

}  // namespace sh::coop
