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
    // The inventory's Give row: how many of item `item` (a stack of `count`) may go to a partner now (0: no Give);
    // choosing it opens the session's Give window over the inventory (the player and the count), which owns the
    // input while it is open (give_open).
    int (*give_max)(int item, int count) = nullptr;
    void (*give)(int item) = nullptr;
    bool (*give_open)() = nullptr;
    // The host's save writes the partners of the session; a loaded save hands them back (empty: a game alone).
    std::vector<SavedPartner> (*save_partners)() = nullptr;
    void (*load_partners)(const std::vector<SavedPartner>& partners) = nullptr;
    // A new game's save was just wiped, before its first map loads: the session sets the flags its start needs (the
    // story done before the shared start, a late joiner's copy of the host's).
    void (*new_game_flags)() = nullptr;
    // A scene's script asks whether its skip was pressed (`pressed`: this player's own press): the session answers
    // for a scene every player watches (the host's skip goes to everyone; a joiner's own press does nothing).
    bool (*scene_skip)(bool pressed) = nullptr;
    // What this player's body does that the partners see and hear where his body is drawn: a sound of his body (a
    // shot, a swing, a footstep; `step`: a footstep's request), his gun's flash (the attack and the aim) and a bullet's
    // mark on a wall (Q12 world points).
    void (*player_sound)(int sound, int volume, int pitch, int flags, bool step) = nullptr;
    void (*player_flash)(int attack, int yaw, int pitch) = nullptr;
    void (*player_bullet_mark)(const std::int32_t* point, const std::int32_t* direction,
                               const std::int32_t* origin) = nullptr;
    // A stretch this player's attack shoots or sweeps through (Q12 world: its start and its length on each axis) and
    // the damage it deals (Q12): with friendly fire on, a partner standing in it is hurt.
    void (*player_strike)(const std::int32_t* from, const std::int32_t* offset, std::int32_t damage) = nullptr;
    // A map item another player is taking now (its pickup flag's full id): true on the frames its ghost is drawn
    // (the item shows where it lay, flickering, though its flag says it is taken).
    bool (*pickup_ghost)(const char* flag) = nullptr;
    // A scene every player watches was skipped for everyone and its script has not come to the skip yet: its text
    // boxes close as by this player's own button.
    bool (*scene_text_skipped)() = nullptr;
};

Link& link();

}  // namespace sh::coop
