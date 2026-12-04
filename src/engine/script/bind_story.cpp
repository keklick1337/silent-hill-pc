// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)

#include "engine/script/bind_story.h"

#include "engine/game_state/session.h"
#include "engine/mods/stories.h"
#include "engine/script/caller_mod.h"

#include <string>
#include <string_view>
#include <vector>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
}

namespace sh::script {

namespace {

const std::string& active_story() { return sh::game::session().game.save.story; }

int l_active(lua_State* L) {
    const std::string& story = active_story();
    if (story.empty()) {
        lua_pushnil(L);
    } else {
        lua_pushlstring(L, story.data(), story.size());
    }
    return 1;
}

// A story's id as a script writes it: a short name from a mod's script is that mod's story ("main" in
// cybil_story's scripts is "cybil_story:main").
std::string full_id(lua_State* L, const char* name) {
    if (name == nullptr || name[0] == '\0' || std::string_view(name).find(':') != std::string_view::npos) {
        return name != nullptr ? name : "";
    }
    const std::string mod = caller_mod(L);
    return mod.empty() ? std::string(name) : mod + ":" + name;
}

int l_is(lua_State* L) {
    const std::string id = lua_isnoneornil(L, 1) ? std::string() : full_id(L, luaL_checkstring(L, 1));
    lua_pushboolean(L, active_story() == id ? 1 : 0);
    return 1;
}

void set_string(lua_State* L, const char* key, const std::string& value) {
    lua_pushlstring(L, value.data(), value.size());
    lua_setfield(L, -2, key);
}

int l_list(lua_State* L) {
    const std::vector<sh::mods::Story>& stories = sh::mods::active_stories();
    lua_createtable(L, static_cast<int>(stories.size()), 0);
    for (std::size_t i = 0; i < stories.size(); ++i) {
        const sh::mods::Story& s = stories[i];
        lua_createtable(L, 0, 7);
        set_string(L, "id", s.decl.id);
        set_string(L, "mod", s.mod);
        set_string(L, "title", s.decl.title);
        set_string(L, "start", sh::mods::story_start_event(s));
        set_string(L, "start_map", s.decl.start_map);
        lua_pushinteger(L, s.decl.start_point);
        lua_setfield(L, -2, "start_point");
        lua_pushboolean(L, s.decl.opening_movie ? 1 : 0);
        lua_setfield(L, -2, "opening_movie");
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int fail(lua_State* L, const std::string& error) {
    lua_pushboolean(L, 0);
    lua_pushlstring(L, error.data(), error.size());
    return 2;
}

// sh.story.new_game{story = id, difficulty = "easy"|"normal"|"hard", map = "map2_s00", point = n,
// opening_movie = bool}: every key may be left out (the story being started, normal, the declaration's start).
int l_new_game(lua_State* L) {
    sh::mods::StoryNewGame game;
    if (!lua_isnoneornil(L, 1)) {
        luaL_checktype(L, 1, LUA_TTABLE);
        if (lua_getfield(L, 1, "story") != LUA_TNIL) {
            game.story = full_id(L, luaL_checkstring(L, -1));
        }
        lua_pop(L, 1);
        if (lua_getfield(L, 1, "difficulty") != LUA_TNIL) {
            const std::string d = luaL_checkstring(L, -1);
            if (d == "easy") {
                game.difficulty = -1;
            } else if (d == "normal") {
                game.difficulty = 0;
            } else if (d == "hard") {
                game.difficulty = 1;
            } else {
                lua_pop(L, 1);
                return fail(L, "difficulty must be \"easy\", \"normal\" or \"hard\", not \"" + d + "\"");
            }
        }
        lua_pop(L, 1);
        if (lua_getfield(L, 1, "map") != LUA_TNIL) {
            game.map = luaL_checkstring(L, -1);
        }
        lua_pop(L, 1);
        if (lua_getfield(L, 1, "point") != LUA_TNIL) {
            game.point = static_cast<int>(luaL_checkinteger(L, -1));
        }
        lua_pop(L, 1);
        if (lua_getfield(L, 1, "opening_movie") != LUA_TNIL) {
            game.opening_movie = lua_toboolean(L, -1) != 0;
        }
        lua_pop(L, 1);
    }
    if (!game.story.empty() && sh::mods::find_story(game.story) == nullptr) {
        return fail(L, "no active mod declares the story \"" + game.story + "\"");
    }
    std::string error;
    if (!sh::mods::story_start().request(std::move(game), error)) {
        return fail(L, error);
    }
    lua_pushboolean(L, 1);
    return 1;
}

// sh.story.set(id | nil): makes the game played a story of the calling mod (a save made before the mod declared its
// story, recognised by the mod's own flags), or with nil gives a story of the calling mod back to the game.
int l_set(lua_State* L) {
    const std::string mod = caller_mod(L);
    const std::string& now = active_story();
    if (lua_isnoneornil(L, 1)) {
        if (!now.empty() && (mod.empty() || now.rfind(mod + ":", 0) != 0)) {
            return fail(L, "the game is story \"" + now + "\", which is not this mod's");
        }
        sh::game::session().game.save.story.clear();
        lua_pushboolean(L, 1);
        return 1;
    }
    const std::string id = full_id(L, luaL_checkstring(L, 1));
    const sh::mods::Story* story = sh::mods::find_story(id);
    if (story == nullptr) {
        return fail(L, "no active mod declares the story \"" + id + "\"");
    }
    if (!mod.empty() && story->mod != mod) {
        return fail(L, "the story \"" + id + "\" is mod " + story->mod + "'s, not this mod's");
    }
    sh::game::session().game.save.story = id;
    lua_pushboolean(L, 1);
    return 1;
}

// sh.story.finish{clear_save = bool, ending = text, keep_music = bool, items_total = n}: declares the end of the game played. The item screen shows
// the results sheet when it opens next (sh.state_set of the status menu).
int l_finish(lua_State* L) {
    sh::mods::StoryFinish finish;
    if (!lua_isnoneornil(L, 1)) {
        luaL_checktype(L, 1, LUA_TTABLE);
        if (lua_getfield(L, 1, "clear_save") != LUA_TNIL) {
            finish.clear_save = lua_toboolean(L, -1) != 0;
        }
        lua_pop(L, 1);
        if (lua_getfield(L, 1, "keep_music") != LUA_TNIL) {
            finish.keep_music = lua_toboolean(L, -1) != 0;
        }
        lua_pop(L, 1);
        if (lua_getfield(L, 1, "items_total") != LUA_TNIL) {
            const lua_Integer total = luaL_checkinteger(L, -1);
            luaL_argcheck(L, total >= 0 && total <= 9999, 1, "items_total is 0 to 9999");
            finish.items_total = static_cast<int>(total);
        }
        lua_pop(L, 1);
        if (lua_getfield(L, 1, "ending") != LUA_TNIL) {
            finish.ending = luaL_checkstring(L, -1);
        }
        lua_pop(L, 1);
    }
    sh::mods::story_end().declare(std::move(finish));
    return 0;
}

}  // namespace

void install_story_family(lua_State* L, Host* /*host*/) {
    static const luaL_Reg kFuncs[] = {
        {"active", l_active},     {"is", l_is},   {"list", l_list},
        {"new_game", l_new_game}, {"set", l_set}, {"finish", l_finish}, {nullptr, nullptr},
    };
    lua_newtable(L);
    luaL_setfuncs(L, kFuncs, 0);
    lua_setfield(L, -2, "story");
}

}  // namespace sh::script
