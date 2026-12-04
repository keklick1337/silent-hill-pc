// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// sh.camera.zone_add(id, {kind=, switch_area=, position=, look_at=, ...}) -> true | nil, err
// sh.camera.zone_remove(id) -> removed
// sh.camera.zone_enable(id[, on]) -> found
// sh.camera.zones() -> {{id=, kind=, replaces=, enabled=, on=, current=, script=}, ...}
// A script's zone has the keys of an entry of maps/<map>/mod_cameras.json and lives until the map changes: the
// camera's own zone selection runs on it, so it holds whatever the script does between two ticks.

#include "engine/script/bind_camera_zones.h"

#include "engine/camera/game_camera.h"
#include "engine/maps/map_runtime.h"
#include "engine/script/caller_mod.h"
#include "formats/common/json.h"
#include "formats/convert/mapdata/mapdata.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
}

namespace sh::script {

namespace {

namespace md = sh::convert::mapdata;

int fail(lua_State* L, const std::string& why) {
    lua_pushnil(L);
    lua_pushlstring(L, why.data(), why.size());
    return 2;
}

// A zone's id as a script writes it: a short name is the calling mod's ("yard" -> "mymod:yard").
std::string full_id(lua_State* L, const char* name) {
    if (std::string_view(name).find(':') != std::string_view::npos) {
        return name;
    }
    const std::string mod = caller_mod(L);
    return mod.empty() ? std::string(name) : mod + ":" + name;
}

// The Lua value at `index` as JSON text: a table with a first element is a list, any other table an object of its
// string keys. False when it holds something data cannot (a function, a cycle deeper than the limit).
bool to_json(lua_State* L, int index, int depth, std::string& out) {
    index = lua_absindex(L, index);
    switch (lua_type(L, index)) {
        case LUA_TBOOLEAN:
            out += lua_toboolean(L, index) != 0 ? "true" : "false";
            return true;
        case LUA_TNUMBER:
            out += lua_isinteger(L, index) ? std::to_string(lua_tointeger(L, index))
                                           : sh::json::format_number(lua_tonumber(L, index));
            return true;
        case LUA_TSTRING: {
            out += '"';
            for (const char c : std::string_view(lua_tostring(L, index))) {
                if (c == '"' || c == '\\') out += '\\';
                // A name or an id has no control characters; one would break the text.
                if (static_cast<unsigned char>(c) < 0x20) return false;
                out += c;
            }
            out += '"';
            return true;
        }
        case LUA_TTABLE: {
            if (depth > 4) return false;
            const bool list = lua_rawgeti(L, index, 1) != LUA_TNIL;
            lua_pop(L, 1);
            if (list) {
                out += '[';
                const lua_Integer count = static_cast<lua_Integer>(lua_rawlen(L, index));
                for (lua_Integer i = 1; i <= count; ++i) {
                    if (i > 1) out += ',';
                    lua_rawgeti(L, index, i);
                    const bool ok = to_json(L, -1, depth + 1, out);
                    lua_pop(L, 1);
                    if (!ok) return false;
                }
                out += ']';
                return true;
            }
            out += '{';
            bool first = true;
            lua_pushnil(L);
            while (lua_next(L, index) != 0) {
                bool ok = lua_type(L, -2) == LUA_TSTRING;
                if (ok) {
                    if (!first) out += ',';
                    first = false;
                    ok = to_json(L, -2, depth + 1, out);
                    out += ':';
                    ok = ok && to_json(L, -1, depth + 1, out);
                }
                if (!ok) {
                    lua_pop(L, 2);
                    return false;
                }
                lua_pop(L, 1);
            }
            out += '}';
            return true;
        }
        default:
            return false;
    }
}

int l_zone_add(lua_State* L) {
    const std::string id = full_id(L, luaL_checkstring(L, 1));
    luaL_checktype(L, 2, LUA_TTABLE);
    // The id is the first argument; inside the table it would be a second name for the same zone.
    lua_pushlstring(L, id.data(), id.size());
    lua_setfield(L, 2, "id");
    std::string text;
    if (!to_json(L, 2, 0, text)) {
        return fail(L, "the zone is a table of numbers, strings, true/false and lists of them");
    }
    std::vector<std::string> warnings;
    sh::Result<md::ModCamera> camera = md::read_mod_camera(text, warnings);
    if (!camera) {
        return fail(L, camera.error());
    }
    sh::maps::MapRuntime& map = sh::maps::map_runtime();
    if (!map.loaded()) {
        return fail(L, "no map is running");
    }
    if (const sh::Result<void> added = map.add_mod_camera(camera.value(), true); !added) {
        return fail(L, added.error());
    }
    lua_pushboolean(L, 1);
    return 1;
}

int l_zone_remove(lua_State* L) {
    lua_pushboolean(L, sh::maps::map_runtime().remove_mod_camera(full_id(L, luaL_checkstring(L, 1))));
    return 1;
}

int l_zone_enable(lua_State* L) {
    const bool on = lua_isnoneornil(L, 2) || lua_toboolean(L, 2) != 0;
    lua_pushboolean(L, sh::maps::map_runtime().enable_mod_camera(full_id(L, luaL_checkstring(L, 1)), on));
    return 1;
}

int l_zones(lua_State* L) {
    const sh::maps::MapRuntime& map = sh::maps::map_runtime();
    const int current = sh::camera::game_camera().state().current_road.road;
    lua_newtable(L);
    int n = 0;
    for (const sh::maps::ModCameraInfo& c : map.mod_cameras()) {
        if (c.removed) {
            continue;
        }
        const bool on = map.mod_camera_on(c);
        lua_createtable(L, 0, 7);
        lua_pushlstring(L, c.id.data(), c.id.size());
        lua_setfield(L, -2, "id");
        lua_pushstring(L, c.kind == md::ModCamera::Kind::Fixed ? "fixed"
                          : c.kind == md::ModCamera::Kind::Off ? "off"
                                                               : "zone");
        lua_setfield(L, -2, "kind");
        if (c.replaces >= 0) {
            lua_pushinteger(L, c.replaces);
            lua_setfield(L, -2, "replaces");
        }
        lua_pushboolean(L, c.enabled);
        lua_setfield(L, -2, "enabled");
        lua_pushboolean(L, on);
        lua_setfield(L, -2, "on");
        lua_pushboolean(L, on && current >= 0 && map.mod_camera_at(current) == &c);
        lua_setfield(L, -2, "current");
        lua_pushboolean(L, c.from_script);
        lua_setfield(L, -2, "script");
        lua_rawseti(L, -2, ++n);
    }
    return 1;
}

}  // namespace

void install_camera_zone_family(lua_State* L, Host* host) {
    if (lua_getfield(L, -1, "camera") != LUA_TTABLE) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, -3, "camera");
    }
    for (const auto& f : {std::pair<const char*, lua_CFunction>{"zone_add", l_zone_add},
                          {"zone_remove", l_zone_remove},
                          {"zone_enable", l_zone_enable},
                          {"zones", l_zones}}) {
        lua_pushlightuserdata(L, host);
        lua_pushcclosure(L, f.second, 1);
        lua_setfield(L, -2, f.first);
    }
    lua_pop(L, 1);
}

}  // namespace sh::script
