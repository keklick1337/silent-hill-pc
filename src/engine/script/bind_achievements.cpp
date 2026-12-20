// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/script/bind_achievements.h"

#include <ctime>
#include <string>

#include "engine/achievements/achievements.h"
#include "engine/hooks/hook_bus.h"
#include "engine/ids/ids.h"
#include "engine/log/sh_log.h"
#include "engine/script/caller_mod.h"

extern "C" {
#include "lauxlib.h"
#include "lua.h"
}

namespace sh::script {

namespace {

namespace ach = sh::achievements;

std::int64_t now() { return static_cast<std::int64_t>(std::time(nullptr)); }

// A short name is the calling mod's own achievement first, then the base game's.
const ach::Achievement* lookup(lua_State* L, int index, std::string* full = nullptr) {
    const std::string name = luaL_checkstring(L, index);
    std::string own;
    if (name.find(':') == std::string::npos) {
        if (const std::string mod = caller_mod(L); !mod.empty()) {
            own = mod + ":" + name;
            if (const ach::Achievement* a = ach::book().find(own)) {
                if (full != nullptr) *full = own;
                return a;
            }
        }
    }
    const std::string qualified = ids::qualify(name);
    if (full != nullptr) *full = own.empty() ? qualified : own;
    return ach::book().find(qualified);
}

const ach::Achievement& checked(lua_State* L, int index, const char* fn) {
    std::string full;
    const ach::Achievement* a = lookup(L, index, &full);
    if (a == nullptr) luaL_error(L, "sh.achievement.%s: unknown achievement '%s'", fn, full.c_str());
    return *a;
}

void commit() {
    if (!ach::save_store()) SH_WARN("[ACHIEVEMENTS] achievements.json cannot be written");
}

void push_entry(lua_State* L, const ach::Achievement& a) {
    const ach::Book& b = ach::book();
    lua_createtable(L, 0, 12);
    const std::string shown(ids::display(a.name));
    lua_pushlstring(L, shown.data(), shown.size());
    lua_setfield(L, -2, "name");
    lua_pushstring(L, a.owner.c_str());
    lua_setfield(L, -2, "owner");
    lua_pushstring(L, ach::shown_title(a).c_str());
    lua_setfield(L, -2, "title");
    lua_pushstring(L, ach::shown_text(a).c_str());
    lua_setfield(L, -2, "text");
    lua_pushinteger(L, a.points);
    lua_setfield(L, -2, "points");
    lua_pushstring(L, a.badge.c_str());
    lua_setfield(L, -2, "badge");
    lua_pushinteger(L, a.target);
    lua_setfield(L, -2, "target");
    lua_pushinteger(L, b.progress(a.name));
    lua_setfield(L, -2, "progress");
    lua_pushboolean(L, a.hidden ? 1 : 0);
    lua_setfield(L, -2, "hidden");
    lua_pushboolean(L, b.unlocked(a.name) ? 1 : 0);
    lua_setfield(L, -2, "unlocked");
    lua_pushinteger(L, static_cast<lua_Integer>(b.unlock_time(a.name)));
    lua_setfield(L, -2, "time");
    lua_pushinteger(L, a.order);
    lua_setfield(L, -2, "order");
}

std::string field_string(lua_State* L, const char* key, const std::string& fallback) {
    std::string out = fallback;
    if (lua_getfield(L, 1, key) != LUA_TNIL) {
        if (!lua_isstring(L, -1)) luaL_error(L, "sh.achievement.define: %s must be a string", key);
        out = lua_tostring(L, -1);
    }
    lua_pop(L, 1);
    return out;
}

int field_int(lua_State* L, const char* key, int fallback) {
    int out = fallback;
    if (lua_getfield(L, 1, key) != LUA_TNIL) {
        if (!lua_isinteger(L, -1)) luaL_error(L, "sh.achievement.define: %s must be a whole number", key);
        out = static_cast<int>(lua_tointeger(L, -1));
    }
    lua_pop(L, 1);
    return out;
}

int l_define(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    const std::string mod = caller_mod(L);
    const std::string given = field_string(L, "name", "");
    if (given.empty()) return luaL_error(L, "sh.achievement.define: name is required");
    const std::string full = ids::qualify(given, mod.empty() ? ids::kBaseNamespace : std::string_view(mod));
    // A mod defines its own; the base game's script and the menus (no mod) may define any.
    if (!mod.empty() && ids::namespace_of(full) != mod) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, ("'" + full + "' belongs to another namespace than " + mod).c_str());
        return 2;
    }
    const ach::Achievement* old = ach::book().find(full);
    ach::Achievement a = old != nullptr ? *old : ach::Achievement{};
    a.name = full;
    a.title = field_string(L, "title", a.title);
    a.text = field_string(L, "text", a.text);
    a.badge = field_string(
        L, "badge", a.badge.empty() ? "achievements/badges/" + std::string(ids::local_name(full)) + ".png" : a.badge);
    a.points = field_int(L, "points", a.points);
    a.target = field_int(L, "target", a.target);
    a.order = field_int(L, "order", a.order);
    if (lua_getfield(L, 1, "hidden") != LUA_TNIL) a.hidden = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    if (old == nullptr) a.origin = "script";
    std::string error;
    if (!ach::book().define(std::move(a), &error)) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, error.c_str());
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

int l_unlock(lua_State* L) {
    const ach::Achievement& a = checked(L, 1, "unlock");
    const bool fresh = ach::book().unlock(a.name, now());
    if (fresh) commit();
    lua_pushboolean(L, fresh ? 1 : 0);
    return 1;
}

int l_lock(lua_State* L) {
    const ach::Achievement& a = checked(L, 1, "lock");
    const bool done = ach::book().lock(a.name);
    if (done) commit();
    lua_pushboolean(L, done ? 1 : 0);
    return 1;
}

int l_is_unlocked(lua_State* L) {
    const ach::Achievement* a = lookup(L, 1);
    lua_pushboolean(L, a != nullptr && ach::book().unlocked(a->name) ? 1 : 0);
    return 1;
}

int l_progress(lua_State* L) {
    const ach::Achievement& a = checked(L, 1, "progress");
    lua_pushinteger(L, ach::book().progress(a.name));
    lua_pushinteger(L, a.target);
    return 2;
}

int l_set_progress(lua_State* L) {
    const ach::Achievement& a = checked(L, 1, "set_progress");
    if (a.target <= 0) return luaL_error(L, "sh.achievement.set_progress: '%s' has no target", a.name.c_str());
    const lua_Integer value = luaL_checkinteger(L, 2);
    const bool earned = ach::book().set_progress(a.name, static_cast<int>(value), now());
    commit();
    lua_pushboolean(L, earned ? 1 : 0);
    return 1;
}

int l_add_progress(lua_State* L) {
    const ach::Achievement& a = checked(L, 1, "add_progress");
    if (a.target <= 0) return luaL_error(L, "sh.achievement.add_progress: '%s' has no target", a.name.c_str());
    const lua_Integer delta = luaL_optinteger(L, 2, 1);
    const lua_Integer value = static_cast<lua_Integer>(ach::book().progress(a.name)) + delta;
    const bool earned = ach::book().set_progress(a.name, static_cast<int>(value), now());
    commit();
    lua_pushinteger(L, ach::book().progress(a.name));
    lua_pushboolean(L, earned ? 1 : 0);
    return 2;
}

int l_get(lua_State* L) {
    const ach::Achievement* a = lookup(L, 1);
    if (a == nullptr) {
        lua_pushnil(L);
    } else {
        push_entry(L, *a);
    }
    return 1;
}

int l_list(lua_State* L) {
    const std::string owner = luaL_optstring(L, 1, "");
    lua_newtable(L);
    int i = 0;
    for (const ach::Achievement* a : ach::book().list()) {
        if (!owner.empty() && a->owner != owner) continue;
        push_entry(L, *a);
        lua_rawseti(L, -2, ++i);
    }
    return 1;
}

int l_totals(lua_State* L) {
    const ach::Totals t = ach::book().totals();
    lua_createtable(L, 0, 4);
    lua_pushinteger(L, t.unlocked);
    lua_setfield(L, -2, "unlocked");
    lua_pushinteger(L, t.total);
    lua_setfield(L, -2, "total");
    lua_pushinteger(L, t.points);
    lua_setfield(L, -2, "points");
    lua_pushinteger(L, t.points_total);
    lua_setfield(L, -2, "points_total");
    return 1;
}

// Takes back everything earned and every counter (Options' Reset Achievements, after its question).
int l_reset(lua_State* /*L*/) {
    ach::book().reset();
    ach::save_store();
    return 0;
}

int l_enabled(lua_State* L) {
    lua_pushboolean(L, ach::shown() ? 1 : 0);
    return 1;
}

// Once per process: every unlock, from any script, the console or a test, reaches the mods' handlers and the log.
void connect_events() {
    static bool connected = false;
    if (connected) return;
    connected = true;
    ach::book().add_listener([](const ach::Achievement& a) {
        SH_LOG("[ACHIEVEMENTS] unlocked %s (%d points)", a.name.c_str(), a.points);
        if (!hooks::bus().has("achievement.unlock")) return;
        hooks::Event ev("achievement.unlock");
        ev.set("achievement", std::string(ids::display(a.name)), true)
            .set("owner", a.owner, true)
            .set("points", std::int64_t{a.points}, true);
        hooks::bus().emit(ev);
    });
}

}  // namespace

void install_achievement_family(lua_State* L, Host* host) {
    connect_events();
    static const luaL_Reg kFuncs[] = {
        {"define", l_define},
        {"unlock", l_unlock},
        {"lock", l_lock},
        {"is_unlocked", l_is_unlocked},
        {"progress", l_progress},
        {"set_progress", l_set_progress},
        {"add_progress", l_add_progress},
        {"get", l_get},
        {"list", l_list},
        {"totals", l_totals},
        {"enabled", l_enabled},
        {nullptr, nullptr},
    };
    lua_newtable(L);
    luaL_setfuncs(L, kFuncs, 0);
    // Forgetting everything is the player's choice on a menu page, not a game or mod script's.
    if (host == nullptr) {
        lua_pushcfunction(L, l_reset);
        lua_setfield(L, -2, "reset");
    }
    lua_setfield(L, -2, "achievement");
}

}  // namespace sh::script
