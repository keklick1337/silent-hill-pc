// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/script/bind_credits.h"

#include "engine/screens/credits_veil.h"

#include <string>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
}

namespace sh::script {

namespace {

int l_start(lua_State* L) {
    const std::string file = luaL_checkstring(L, 1);
    float duration = 0.0f;
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        if (lua_getfield(L, 2, "duration") != LUA_TNIL) {
            duration = static_cast<float>(luaL_checknumber(L, -1));
        }
        lua_pop(L, 1);
    }
    std::string error;
    if (!sh::screens::veil_credits().start(file, duration, error)) {
        lua_pushboolean(L, 0);
        lua_pushlstring(L, error.data(), error.size());
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

int l_stop(lua_State* /*L*/) {
    sh::screens::veil_credits().stop();
    return 0;
}

int l_running(lua_State* L) {
    lua_pushboolean(L, sh::screens::veil_credits().running() ? 1 : 0);
    return 1;
}

int l_progress(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(sh::screens::veil_credits().progress()));
    return 1;
}

}  // namespace

void install_credits_family(lua_State* L, Host* /*host*/) {
    static const luaL_Reg kFuncs[] = {
        {"start", l_start}, {"stop", l_stop}, {"running", l_running}, {"progress", l_progress}, {nullptr, nullptr},
    };
    lua_newtable(L);
    luaL_setfuncs(L, kFuncs, 0);
    lua_setfield(L, -2, "credits");
}

}  // namespace sh::script
