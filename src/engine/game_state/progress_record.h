// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// The running progress record (Session::game.save) by readable names. An engine
// class: sh::save::SaveGame converts it to and from its save files (which store names) by field, and the console's
// byte form of it (memory cards, demo setups) is read and written only by engine/save/console_records.cpp.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sh::game {

struct SaveItem {
    std::int32_t item;     // the item's run-time number (0xFF: empty)
    std::int32_t count;
    std::uint8_t command;  // the inventory command of the item
    std::uint8_t extra;
    bool operator==(const SaveItem&) const = default;
};

// What the drawn map (config `drawn_map`, engine/screens/drawn_map.h) keeps of one sheet. Positions are Q12 metres
// of the world, angles Q12 turns.
struct DrawnMapRoom {
    std::int32_t seed_x = 0, seed_z = 0;      // a point inside the room: where Harry first stood in it
    std::int32_t offset_x = 0, offset_z = 0;  // where the room lies on the sheet: turned by `turn`, then moved
    std::int32_t turn = 0;
    // A room moved off its door so it does not lie over another: the sheet points of the door it came through (a)
    // and of its own door (b), joined by a dashed line.
    bool linked = false;
    std::int32_t link_ax = 0, link_az = 0, link_bx = 0, link_bz = 0;
    // The floors the room is drawn on (a room with stairs inside spans two or more), and the height (Q12 metres,
    // up) of its lowest one: a storey above or below it is a floor up or down. No height yet: Harry has not stood
    // in the room since it got its place.
    std::int32_t floor = 0, floor_top = 0;
    bool has_height = false;
    std::int32_t height = 0;
    // The island the room belongs to: rooms joined at their doors or by open ways are one; a room whose door would
    // land on a room already drawn starts a new one, set apart on the sheet.
    std::int32_t island = 0;
    // The doors it was placed by, Q12 metres of the world: the one Harry came through (a), its own (b).
    bool has_doors = false;
    std::int32_t door_ax = 0, door_az = 0, door_bx = 0, door_bz = 0;
    bool operator==(const DrawnMapRoom&) const = default;
};
enum class DrawnMapMark : std::uint8_t { Door, Jammed, Locked };
struct DrawnMapDoor {
    std::int32_t x = 0, z = 0;  // just inside its room
    DrawnMapMark mark = DrawnMapMark::Door;
    bool went_out = false, went_in = false;  // Harry went through it out of its room, into it
    bool operator==(const DrawnMapDoor&) const = default;
};
// Where Harry went a floor up or down (from `floor` to the one above, or back): an arrow on both floors.
struct DrawnMapStairs {
    std::int32_t x = 0, z = 0;
    std::int32_t floor = 0;
    bool operator==(const DrawnMapStairs&) const = default;
};
// The floors a sheet may hold (a map's file gives -100..100) and the most wall samples a save may restore: a save
// outside them is damaged, and a drawing that large would stall the map screen.
inline constexpr std::int32_t kDrawnMapFloorLimit = 100;
inline constexpr std::size_t kDrawnMapSeenLimit = std::size_t{1} << 22;
struct DrawnMapSheet {
    std::string name;
    std::vector<std::int32_t> seen;  // the wall samples drawn: sorted keys (drawn_map_sample_key)
    std::vector<DrawnMapRoom> rooms;
    std::vector<DrawnMapDoor> doors;
    std::vector<DrawnMapStairs> stairs;
    bool operator==(const DrawnMapSheet&) const = default;
};

struct SaveRecord {
    static constexpr int kItemSlots = 40;
    static constexpr int kEnemyStateMaps = 45;
    static constexpr int kEventFlagWords = 52;
    static constexpr int kCounters = 11;

    SaveItem items[kItemSlots];
    std::int8_t player_reset;
    std::int32_t map;   // map index (the map registry's numbering)
    std::int32_t room;
    std::int16_t save_count;
    std::int8_t location;  // save point (save_game.cpp's fixed list of 25)
    std::int32_t paper_map;
    std::int32_t equipped_weapon;  // item number
    std::uint8_t slot_count;
    std::uint32_t item_toggles;  // bit 0: radio on
    // Per map: bits of the enemies still alive (-1 all).
    std::int32_t enemy_states[kEnemyStateMaps];
    std::uint32_t paper_maps;  // bit per paper map held
    std::uint32_t event_flags[kEventFlagWords];
    std::int32_t health_saturation;
    std::int16_t picked_up_items;
    std::uint8_t inventory_flags;
    std::int32_t health;
    std::int32_t position_x;
    std::int16_t rotation_y;
    std::uint8_t clear_count;
    std::uint8_t endings;  // endings reached (bit 4: UFO)
    std::int32_t position_z;
    std::uint32_t play_time;  // Q12 seconds
    std::uint32_t run_distance;
    std::uint32_t walk_distance;
    std::uint8_t mode_bits;
    std::uint8_t melee_kills;
    std::uint8_t melee_kills_b;
    std::uint8_t ranged_kills;
    // Bits 0..27: summed hit distance; bits 28..31: the action difficulty (signed).
    std::uint32_t hits_and_difficulty;
    std::uint16_t counters[kCounters];
    std::int8_t current_ending;
    std::uint8_t continues;
    // Flags beyond the original's 52 words (a mod's, the port's own): bits from kEventFlagWords * 32 on, as many
    // words as the flags handed out need (it grows on a set). Saves keep flags by name: these bits are run-time
    // numbers, written nowhere.
    std::vector<std::uint32_t> extra_flags;
    // The story the game belongs to: a mod's ("cybil_story:main", mod.json "stories"), empty for the game's own.
    // Set by the story's new game, kept by every save and load of the record.
    std::string story;
    // The maps Harry drew himself (config `drawn_map`), by sheet name; empty while the option was never on.
    std::vector<DrawnMapSheet> drawn_maps;

    bool operator==(const SaveRecord&) const = default;

    int difficulty() const { return static_cast<std::int32_t>(hits_and_difficulty) >> 28; }
    void set_difficulty(int value) {
        hits_and_difficulty = (hits_and_difficulty & 0x0FFFFFFFu) | (static_cast<std::uint32_t>(value) << 28);
    }
    // The words of every flag bit, the original's first.
    int flag_words() const { return kEventFlagWords + static_cast<int>(extra_flags.size()); }
    std::uint32_t flag_word(int w) const {
        if (w < 0) return 0;
        if (w < kEventFlagWords) return event_flags[w];
        const std::size_t e = static_cast<std::size_t>(w - kEventFlagWords);
        return e < extra_flags.size() ? extra_flags[e] : 0u;
    }
    void set_flag_word(int w, std::uint32_t value) {
        if (w < 0) return;
        if (w < kEventFlagWords) {
            event_flags[w] = value;
            return;
        }
        const std::size_t e = static_cast<std::size_t>(w - kEventFlagWords);
        if (e >= extra_flags.size()) {
            if (value == 0) return;
            extra_flags.resize(e + 1, 0u);
        }
        extra_flags[e] = value;
    }
    bool event_flag(int flag) const { return flag >= 0 && (flag_word(flag >> 5) >> (flag & 31) & 1u) != 0; }
    void set_event_flag(int flag, bool on) {
        if (flag < 0) return;
        const std::uint32_t bit = 1u << (flag & 31);
        const std::uint32_t word = flag_word(flag >> 5);
        set_flag_word(flag >> 5, on ? word | bit : word & ~bit);
    }
};

namespace save_bits {
constexpr std::uint32_t kRadioOn = 1u << 0;
constexpr std::uint8_t kEndingUfo = 1u << 4;
}  // namespace save_bits

}  // namespace sh::game
