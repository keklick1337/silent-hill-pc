// SPDX-License-Identifier: GPL-3.0-or-later
//
// Achievements: things the player has done, kept across games. The engine knows only names and counters; what earns
// one is Lua (gamedata/scripts/achievements.lua, a mod's scripts), what one is called and looks like is data
// (gamedata/achievements/<Name>.json, a mod's achievements/<Name>.json, or sh.achievement.define at run time).
// What the player has earned is kept by name in achievements.json beside config.cfg, never in a save: a new game, a
// loaded save or a change of the mod set takes nothing away. They change no rule of the game.
#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace sh::achievements {

struct Achievement {
    std::string name;   // full id, "silenthill:WhatANightmare", "mymod:Pacifist"
    std::string owner;  // its namespace: "silenthill" or the mod's id
    std::string title;  // text key or literal
    std::string text;   // what to do: text key or literal
    int points = 0;
    std::string badge;    // a picture of gamedata/ or a mod ("achievements/badges/WhatANightmare.png"); "" none
    int target = 0;       // > 0: earned by a counter reaching it (set_progress), shown as a bar
    bool hidden = false;  // its title and text stay secret until it is earned
    int order = 0;        // place among its owner's achievements (then the name)
    std::string origin;   // where it was defined: a file, or "script"
};

// A card for the popups: an achievement earned, or a counter that passed a milestone (progress_milestone).
struct Popup {
    std::string name;
    bool progress = false;  // a counter's step, not an unlock
    int value = 0;          // the counter then
};

// Whether a counter going from `before` to `after` (of `target`) passes a quarter of the way: 25 %, 50 % or 75 %,
// never the target itself (that is the unlock's card). At most one card for one step, however far it went.
bool progress_milestone(int before, int after, int target);

struct Totals {
    int unlocked = 0, total = 0;
    int points = 0, points_total = 0;
};

class Book {
public:
    // ---- definitions ----
    void clear_definitions();
    // Adds or replaces `a` (a.name full, a.owner its namespace). False with `error` for a bad name or values.
    bool define(Achievement a, std::string* error = nullptr);
    const Achievement* find(std::string_view name) const;
    // Base game first, then the owners in the order given to set_owner_order (the mods' load order), then the rest;
    // within an owner by `order`, then by name.
    std::vector<const Achievement*> list() const;
    void set_owner_order(std::vector<std::string> owners) { owner_order_ = std::move(owners); }

    // ---- what the player earned (kept for names without a definition too: a mod switched off keeps its own) ----
    bool unlocked(std::string_view name) const;
    std::int64_t unlock_time(std::string_view name) const;  // seconds since 1970, 0 when locked
    // Earns a defined achievement: true when it was not earned before (the listeners hear it, a popup waits).
    bool unlock(std::string_view name, std::int64_t now);
    bool lock(std::string_view name);  // the console's way back (and a counter is set to 0)
    int progress(std::string_view name) const;
    // Sets the counter of an achievement with a target, kept between 0 and the target; reaching it earns it. Returns
    // true when that earned it now.
    bool set_progress(std::string_view name, int value, std::int64_t now);
    void reset();
    Totals totals() const;

    // ---- the file ----
    std::string to_json() const;
    bool from_json(std::string_view text, std::string* error = nullptr);
    // Set by every change; save() clears it.
    bool dirty() const { return dirty_; }
    void set_clean() { dirty_ = false; }

    // ---- who hears an unlock ----
    using Listener = std::function<void(const Achievement&)>;
    void add_listener(Listener fn) { listeners_.push_back(std::move(fn)); }
    // The cards waiting for the popups, oldest first (a counter's card only while no other counter's waits).
    bool take_popup(Popup* popup);
    // A card taken but not shown goes back to the head of the line.
    void return_popup(Popup popup) { popups_.push_front(std::move(popup)); }

private:
    struct State {
        std::int64_t time = 0;  // 0: locked
        int progress = 0;
    };
    std::map<std::string, Achievement, std::less<>> defs_;
    std::map<std::string, State, std::less<>> states_;
    std::vector<std::string> owner_order_;
    std::vector<Listener> listeners_;
    std::deque<Popup> popups_;
    bool dirty_ = false;
};

// Reads <base>/achievements/*.json, then every mod's achievements/*.json (load order; `mods` as mods::discover gives
// them: id and root). A mod's file of a name the base game has changes that one, field by field; a new name is the
// mod's own. Returns how many were defined; problems go to `warnings`.
struct ModDir {
    std::string id;
    std::filesystem::path root;
};
int load_definitions(Book& book, const std::filesystem::path& base_dir, const std::vector<ModDir>& mods,
                     std::vector<std::string>& warnings);
// One file's definition (exposed for the tests): `name` full, `owner` the namespace, `over` an earlier definition the
// file changes (nullptr: a new one).
bool parse_definition(std::string_view json, const std::string& name, const Achievement* over, Achievement& out,
                      std::string& error);

// How the texts of an achievement are read (the language layer's lookup, null for a key it does not have); unset in
// tests. An achievement whose title key has no text shows its name, never the raw key (a file renamed in a mod or
// left from an older version).
using TextLookup = const char* (*)(const char* key);
void set_text_lookup(TextLookup fn);

// Whether the player wants achievements shown (config achievements_enabled): while not, they are still earned and
// counted, only their notices and pages are hidden. Shown until the game gives its answer.
void set_shown_query(bool (*shown)());
bool shown();
std::string shown_title(const Achievement& a);  // a key that has text, a literal, or the name
std::string shown_text(const Achievement& a);   // a key that has text, a literal, or ""

// The process-wide book and where it is kept.
Book& book();
// `persist` false (a replay, a test run): nothing is read or written.
void set_store_file(std::filesystem::path file, bool persist);
bool load_store();
bool save_store();  // writes when there is something new; false when the file cannot be written

}  // namespace sh::achievements
