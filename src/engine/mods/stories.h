// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
#pragma once

// The stories of the active mods (mod.json "stories"): campaigns of their own, offered beside the game's story when
// a new game starts. The story a game belongs to is the progress record's `story` (empty: the game's own), saved by
// name; this file only knows the declarations and the start of one.

#include "engine/mods/manifest.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sh::mods {

struct ResolvedMod;

struct Story {
    StoryDecl decl;              // decl.id in full ("cybil_story:main")
    std::string mod;             // the mod's id
    std::filesystem::path root;  // the mod's folder
};

// The stories of `mods` in their order, each mod's in the order of its mod.json.
std::vector<Story> stories_of(const std::vector<const ResolvedMod*>& mods);
// The stories of the running set (the registry's active mods), read again after `mods reload`.
const std::vector<Story>& active_stories();
// The active story with this id; nullptr when no active mod declares it.
const Story* find_story(std::string_view id);
// The hook event a story's start emits.
std::string story_start_event(const Story& story);

// A new game of a story asked for by its start (sh.story.new_game while the start's hook event runs).
struct StoryNewGame {
    std::string story;
    int difficulty = 0;                 // the game's value: -1 easy, 0 normal, 1 hard
    std::string map;                    // empty: the declaration's start_map
    int point = -1;                     // -1: the declaration's start_point
    std::optional<bool> opening_movie;  // none: the declaration's
};

// The start of one story: open while its hook event runs. A script's request is kept until the title takes it.
class StoryStart {
public:
    void begin(std::string story);
    void end() { open_ = false; }
    bool open() const { return open_; }
    const std::string& story() const { return story_; }
    // False (and `error` says why) outside a start.
    bool request(StoryNewGame game, std::string& error);
    // The request of the last start, taken once.
    std::optional<StoryNewGame> take();

private:
    bool open_ = false;
    std::string story_;
    std::optional<StoryNewGame> requested_;
};
StoryStart& story_start();

// The end of a story as its script declares it (sh.story.finish): the results sheet the item screen shows when it
// opens next, and what follows the sheet.
struct StoryFinish {
    // The game's own offer after the sheet: to save, so that the next game starts from this one. Without it the
    // sheet is followed by the title and nothing of the finished game is carried over.
    bool clear_save = true;
    std::string ending;  // the word beside "Ending" on the sheet; empty: none
    // The streamed recording that plays (the story's ending music) goes on under the sheet; the game stops streamed
    // audio when the item screen opens.
    bool keep_music = false;
    // The divisor of the sheet's "Items" row: how many things the story lets its player pick up. 0: the game's own
    // total (menu/results_info.json), which counts the game's story.
    int items_total = 0;
};

class StoryEnd {
public:
    void declare(StoryFinish finish) { declared_ = std::move(finish); }
    bool pending() const { return declared_.has_value(); }
    const StoryFinish* declared() const { return declared_ ? &*declared_ : nullptr; }
    // The item screen opens the sheet: the declared end becomes the one shown.
    void open() {
        shown_ = std::move(declared_);
        declared_.reset();
    }
    // The end whose sheet is on the screen; nullptr for the game's own endings.
    const StoryFinish* shown() const { return shown_ ? &*shown_ : nullptr; }
    void close() { shown_.reset(); }
    void reset() {
        declared_.reset();
        shown_.reset();
    }

private:
    std::optional<StoryFinish> declared_;
    std::optional<StoryFinish> shown_;
};
StoryEnd& story_end();

}  // namespace sh::mods
