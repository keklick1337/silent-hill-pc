// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "engine/mods/stories.h"

#include "engine/mods/data_reload.h"
#include "engine/mods/load_order.h"
#include "engine/mods/registry.h"

#include <utility>

namespace sh::mods {

std::vector<Story> stories_of(const std::vector<const ResolvedMod*>& mods) {
    std::vector<Story> out;
    for (const ResolvedMod* m : mods) {
        if (m == nullptr) {
            continue;
        }
        for (const StoryDecl& d : m->candidate.manifest.stories) {
            out.push_back(Story{d, m->candidate.manifest.id, m->candidate.root});
        }
    }
    return out;
}

const std::vector<Story>& active_stories() {
    static std::vector<Story> stories;
    static std::uint32_t epoch = kNeverRead;
    if (data_stale(epoch)) {
        stories = registry().configured() ? stories_of(registry().active()) : std::vector<Story>{};
    }
    return stories;
}

const Story* find_story(std::string_view id) {
    if (id.empty()) {
        return nullptr;
    }
    for (const Story& s : active_stories()) {
        if (s.decl.id == id) {
            return &s;
        }
    }
    return nullptr;
}

std::string story_start_event(const Story& story) {
    return story.decl.start.empty() ? std::string("story.start") : story.decl.start;
}

void StoryStart::begin(std::string story) {
    open_ = true;
    story_ = std::move(story);
    requested_.reset();
}

bool StoryStart::request(StoryNewGame game, std::string& error) {
    if (!open_) {
        error = "a story's new game starts only from its start (the hook event of the new game's story choice)";
        return false;
    }
    if (game.story.empty()) {
        game.story = story_;
    }
    requested_ = std::move(game);
    return true;
}

std::optional<StoryNewGame> StoryStart::take() {
    std::optional<StoryNewGame> out = std::move(requested_);
    requested_.reset();
    return out;
}

StoryStart& story_start() {
    static StoryStart start;
    return start;
}

StoryEnd& story_end() {
    static StoryEnd end;
    return end;
}

}  // namespace sh::mods
