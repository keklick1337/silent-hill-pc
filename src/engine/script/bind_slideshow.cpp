// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/script/bind_slideshow.h"

#include "engine/screens/slideshow.h"

#include <optional>
#include <string>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
}

namespace sh::script {

namespace {

using sh::screens::Slide;
using sh::screens::SlideshowData;

// A number field of the table at `index`; `fallback` when it is missing.
float number_field(lua_State* L, int index, const char* key, float fallback) {
    float out = fallback;
    if (lua_getfield(L, index, key) != LUA_TNIL) {
        if (!lua_isnumber(L, -1)) {
            luaL_error(L, "sh.slideshow.start: \"%s\" must be a number", key);
        }
        out = static_cast<float>(lua_tonumber(L, -1));
    }
    lua_pop(L, 1);
    return out;
}

Slide read_slide(lua_State* L, int index, lua_Integer number) {
    Slide s;
    if (lua_getfield(L, index, "image") != LUA_TSTRING) {
        luaL_error(L, "sh.slideshow.start: picture %d has no \"image\"", static_cast<int>(number));
    }
    s.image = lua_tostring(L, -1);
    lua_pop(L, 1);
    s.duration = number_field(L, index, "duration", s.duration);
    s.transition_time = number_field(L, index, "transition_time", s.transition_time);
    if (lua_getfield(L, index, "transition") != LUA_TNIL) {
        const char* name = lua_tostring(L, -1);
        const std::optional<sh::screens::SlideTransition> kind =
            name != nullptr ? sh::screens::parse_slide_transition(name) : std::nullopt;
        if (!kind) {
            luaL_error(L, "sh.slideshow.start: picture %d: transition is \"cut\", \"crossfade\", \"flash_white\" or "
                          "\"fade_black\"", static_cast<int>(number));
        }
        s.transition = *kind;
    }
    lua_pop(L, 1);
    return s;
}

int l_start(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    SlideshowData data;
    if (lua_getfield(L, 1, "slides") != LUA_TTABLE) {
        return luaL_error(L, "sh.slideshow.start: \"slides\" must be a list of pictures");
    }
    const lua_Integer count = luaL_len(L, -1);
    for (lua_Integer i = 1; i <= count; i++) {
        if (lua_geti(L, -1, i) != LUA_TTABLE) {
            return luaL_error(L, "sh.slideshow.start: picture %d is not a table", static_cast<int>(i));
        }
        data.slides.push_back(read_slide(L, lua_gettop(L), i));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    data.fade_out = number_field(L, 1, "fade_out", data.fade_out);
    if (lua_getfield(L, 1, "smooth") != LUA_TNIL) {
        data.smooth = lua_toboolean(L, -1) != 0;
    }
    lua_pop(L, 1);
    std::string error;
    if (!sh::screens::slideshow().start(std::move(data), error)) {
        lua_pushboolean(L, 0);
        lua_pushlstring(L, error.data(), error.size());
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

int l_stop(lua_State* /*L*/) {
    sh::screens::slideshow().stop();
    return 0;
}

int l_running(lua_State* L) {
    lua_pushboolean(L, sh::screens::slideshow().running() ? 1 : 0);
    return 1;
}

int l_progress(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(sh::screens::slideshow().progress()));
    return 1;
}

int l_time(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(sh::screens::slideshow().time()));
    return 1;
}

int l_slide(lua_State* L) {
    const sh::screens::Slideshow& show = sh::screens::slideshow();
    if (!show.running()) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, sh::screens::slideshow_at(show.data(), show.time()).current + 1);
    return 1;
}

}  // namespace

void install_slideshow_family(lua_State* L, Host* /*host*/) {
    static const luaL_Reg kFuncs[] = {
        {"start", l_start}, {"stop", l_stop}, {"running", l_running}, {"progress", l_progress},
        {"time", l_time},   {"slide", l_slide}, {nullptr, nullptr},
    };
    lua_newtable(L);
    luaL_setfuncs(L, kFuncs, 0);
    lua_setfield(L, -2, "slideshow");
}

}  // namespace sh::script
