// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/coop/coop_rules.h"

#include <cmath>

#include "formats/common/json.h"

namespace sh::coop {

namespace {

using sh::json::Value;

struct Reader {
    std::string error;

    void fail(const Value& at, const std::string& what) {
        if (error.empty()) error = "line " + std::to_string(at.line()) + ": " + what;
    }

    void keys(const Value& object, std::initializer_list<std::string_view> allowed, const char* where) {
        if (!object.is_object()) {
            fail(object, std::string(where) + " is not an object");
            return;
        }
        for (const Value::Member& m : object.members()) {
            if (m.first == "description" || m.first.starts_with("_")) continue;
            bool known = false;
            for (std::string_view k : allowed) known = known || m.first == k;
            if (!known) fail(m.second, std::string(where) + ": unknown key \"" + m.first + "\"");
        }
    }

    std::string text(const Value& object, const char* key, std::string fallback) {
        const Value* v = object.find(key);
        if (v == nullptr) return fallback;
        if (!v->is_string()) {
            fail(*v, std::string("\"") + key + "\" is not a string");
            return fallback;
        }
        return v->string();
    }

    int integer(const Value& object, const char* key, int fallback, int lo, int hi) {
        const Value* v = object.find(key);
        if (v == nullptr) return fallback;
        if (!v->is_integer() || v->integer() < lo || v->integer() > hi) {
            fail(*v, std::string("\"") + key + "\" must be a whole number from " + std::to_string(lo) + " to " +
                         std::to_string(hi));
            return fallback;
        }
        return static_cast<int>(v->integer());
    }

    // Metres in the file, Q12 inside (truncated as the game's Q12() is).
    std::int32_t metres(const Value& object, const char* key, std::int32_t fallback) {
        const Value* v = object.find(key);
        if (v == nullptr) return fallback;
        if (!v->is_number() || v->number() < 0 || v->number() > 1000) {
            fail(*v, std::string("\"") + key + "\" must be metres from 0 to 1000");
            return fallback;
        }
        return static_cast<std::int32_t>(v->number() * 4096.0);
    }

    bool boolean(const Value& object, const char* key, bool fallback) {
        const Value* v = object.find(key);
        if (v == nullptr) return fallback;
        if (!v->is_bool()) {
            fail(*v, std::string("\"") + key + "\" is not true or false");
            return fallback;
        }
        return v->boolean();
    }
};

EventPlay play_or(Reader& r, const Value& v, EventPlay fallback) {
    if (!v.is_string()) {
        r.fail(v, "an event's play is \"local\", \"gather\" or \"door\"");
        return fallback;
    }
    const std::optional<EventPlay> p = event_play_from_name(v.string());
    if (!p) r.fail(v, "unknown event play \"" + v.string() + "\"");
    return p.value_or(fallback);
}

EventRule event_rule_of(Reader& r, const Value& v, EventRule fallback) {
    r.keys(v, {"play", "radius_m", "hide_partners"}, "event");
    EventRule e = fallback;
    if (const Value* play = v.find("play")) e.play = play_or(r, *play, e.play);
    e.radius = r.metres(v, "radius_m", e.radius);
    e.hide_partners = r.boolean(v, "hide_partners", e.hide_partners);
    return e;
}

}  // namespace

const char* role_name(ItemRole role) {
    switch (role) {
        case ItemRole::Consumable: return "consumable";
        case ItemRole::Weapon: return "weapon";
        case ItemRole::Story: return "story";
        case ItemRole::Tool: return "tool";
    }
    return "story";
}

std::optional<ItemRole> role_from_name(std::string_view name) {
    if (name == "consumable") return ItemRole::Consumable;
    if (name == "weapon") return ItemRole::Weapon;
    if (name == "story") return ItemRole::Story;
    if (name == "tool") return ItemRole::Tool;
    return std::nullopt;
}

std::optional<EventPlay> event_play_from_name(std::string_view name) {
    if (name == "local") return EventPlay::Local;
    if (name == "gather") return EventPlay::Gather;
    if (name == "door") return EventPlay::Door;
    return std::nullopt;
}

const Playable* Rules::playable(std::string_view id) const {
    for (const Playable& p : characters) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

Result<Rules> parse_rules(std::string_view text) {
    const Result<Value> parsed = sh::json::parse(text);
    if (!parsed) return Result<Rules>::fail(parsed.error());
    const Value& root = parsed.value();
    Reader r;
    r.keys(root,
           {"format", "max_players", "characters", "host_character", "joiner_character", "starting_kit", "new_game",
            "roles_by_group", "default_role", "hand_over_radius_m", "events", "revive", "network", "player_radius_m",
            "late_join", "friendly_fire_percent"},
           "coop.json");
    Rules rules;
    rules.max_players = r.integer(root, "max_players", rules.max_players, 1, 16);
    if (const Value* chars = root.find("characters")) {
        if (!chars->is_array()) r.fail(*chars, "\"characters\" is not a list");
        for (const Value& c : chars->array()) {
            r.keys(c, {"id", "chara", "label", "unique", "map_hue"}, "character");
            Playable p;
            p.id = r.text(c, "id", "");
            p.chara = r.text(c, "chara", p.id);
            p.label = r.text(c, "label", p.id);
            p.unique = r.boolean(c, "unique", true);
            if (const Value* hue = c.find("map_hue")) {
                if (!hue->is_number() || hue->number() < 0.0 || hue->number() >= 360.0) {
                    r.fail(*hue, "\"map_hue\" is a turn of the hue in degrees, 0 to 359");
                } else {
                    p.map_hue = static_cast<float>(hue->number());
                }
            }
            if (p.id.empty()) r.fail(c, "a character needs an \"id\"");
            rules.characters.push_back(std::move(p));
        }
    }
    rules.host_character = r.text(root, "host_character", rules.host_character);
    rules.joiner_character = r.text(root, "joiner_character", rules.joiner_character);
    if (const Value* kit = root.find("starting_kit")) {
        if (!kit->is_array()) r.fail(*kit, "\"starting_kit\" is not a list");
        for (const Value& k : kit->array()) {
            r.keys(k, {"item", "count"}, "starting_kit entry");
            KitItem item;
            item.item = r.text(k, "item", "");
            item.count = r.integer(k, "count", 1, 1, 999);
            if (item.item.empty()) r.fail(k, "a kit entry needs an \"item\"");
            rules.starting_kit.push_back(std::move(item));
        }
    }
    if (const Value* start = root.find("new_game")) {
        r.keys(*start, {"description", "map", "point", "flags", "paper_maps", "spacing_m"}, "new_game");
        rules.start_map = r.text(*start, "map", rules.start_map);
        rules.start_point = r.integer(*start, "point", rules.start_point, -1, 255);
        rules.start_spacing = r.metres(*start, "spacing_m", rules.start_spacing);
        if (const Value* flags = start->find("flags")) {
            if (!flags->is_array()) r.fail(*flags, "\"flags\" is a list of flag names");
            for (const Value& f : flags->array()) {
                if (!f.is_string() || f.string().empty()) {
                    r.fail(f, "a flag is a name of gamedata/flags");
                    continue;
                }
                rules.start_flags.push_back(f.string());
            }
        }
        if (const Value* pages = start->find("paper_maps")) {
            if (!pages->is_array()) r.fail(*pages, "\"paper_maps\" is a list of paper map pages");
            for (const Value& p : pages->array()) {
                if (!p.is_string() || p.string().empty()) {
                    r.fail(p, "a paper map page is a name of paper_maps.json");
                    continue;
                }
                rules.start_paper_maps.push_back(p.string());
            }
        }
    }
    if (const Value* groups = root.find("roles_by_group")) {
        if (!groups->is_object()) r.fail(*groups, "\"roles_by_group\" is not an object");
        for (const Value::Member& m : groups->members()) {
            if (m.first == "description") continue;
            const std::optional<ItemRole> role =
                m.second.is_string() ? role_from_name(m.second.string()) : std::nullopt;
            if (!role) {
                r.fail(m.second, "a role is consumable, weapon, story or tool");
                continue;
            }
            rules.roles_by_group[m.first] = *role;
        }
    }
    if (const Value* d = root.find("default_role")) {
        const std::optional<ItemRole> role = d->is_string() ? role_from_name(d->string()) : std::nullopt;
        if (!role) r.fail(*d, "\"default_role\" is consumable, weapon, story or tool");
        rules.default_role = role.value_or(rules.default_role);
    }
    rules.hand_over_radius = r.metres(root, "hand_over_radius_m", rules.hand_over_radius);
    rules.player_radius = r.metres(root, "player_radius_m", rules.player_radius);
    rules.friendly_fire_percent = r.integer(root, "friendly_fire_percent", rules.friendly_fire_percent, 0, 100);
    if (const Value* ev = root.find("events")) {
        r.keys(*ev, {"by_shape", "by_handler", "map_door", "hide_partners_in_scenes", "wait_message"}, "events");
        if (const Value* by = ev->find("by_shape"); by != nullptr && by->is_object()) {
            for (const Value::Member& m : by->members()) {
                if (m.first != "description") rules.play_by_shape[m.first] = play_or(r, m.second, EventPlay::Local);
            }
        }
        if (const Value* by = ev->find("by_handler"); by != nullptr && by->is_object()) {
            for (const Value::Member& m : by->members()) {
                if (m.first != "description") rules.play_by_handler[m.first] = play_or(r, m.second, EventPlay::Local);
            }
        }
        if (const Value* door = ev->find("map_door")) rules.map_door = event_rule_of(r, *door, rules.map_door);
        rules.hide_partners_in_scenes = r.boolean(*ev, "hide_partners_in_scenes", rules.hide_partners_in_scenes);
        rules.wait_message = r.text(*ev, "wait_message", rules.wait_message);
    }
    if (const Value* late = root.find("late_join")) {
        r.keys(*late, {"weapons", "tools", "distance_m"}, "late_join");
        rules.late_weapons = r.boolean(*late, "weapons", rules.late_weapons);
        rules.late_tools = r.boolean(*late, "tools", rules.late_tools);
        rules.late_distance = r.metres(*late, "distance_m", rules.late_distance);
    }
    if (const Value* rv = root.find("revive")) {
        r.keys(*rv, {"question", "distance_m"}, "revive");
        rules.revive_question = r.text(*rv, "question", rules.revive_question);
        rules.revive_distance = r.metres(*rv, "distance_m", rules.revive_distance);
    }
    if (const Value* net = root.find("network")) {
        r.keys(*net,
               {"pose_every_ticks", "enemies_every_ticks", "checksum_every_ticks", "interpolation_ms", "enemy_blend",
                "enemy_snap_m"},
               "network");
        rules.pose_every_ticks = r.integer(*net, "pose_every_ticks", rules.pose_every_ticks, 1, 30);
        rules.enemies_every_ticks = r.integer(*net, "enemies_every_ticks", rules.enemies_every_ticks, 1, 30);
        rules.checksum_every_ticks = r.integer(*net, "checksum_every_ticks", rules.checksum_every_ticks, 10, 3000);
        rules.interpolation_ms = r.integer(*net, "interpolation_ms", rules.interpolation_ms, 0, 1000);
        if (const Value* b = net->find("enemy_blend")) {
            if (!b->is_number() || b->number() <= 0 || b->number() > 1) {
                r.fail(*b, "\"enemy_blend\" is a share from 0 to 1");
            } else {
                rules.enemy_blend = static_cast<std::int32_t>(b->number() * 4096.0);
            }
        }
        rules.enemy_snap_distance = r.metres(*net, "enemy_snap_m", rules.enemy_snap_distance);
    }
    if (rules.characters.empty()) r.fail(root, "\"characters\" lists no character");
    if (rules.playable(rules.host_character) == nullptr) r.fail(root, "\"host_character\" is not in \"characters\"");
    if (rules.playable(rules.joiner_character) == nullptr) {
        r.fail(root, "\"joiner_character\" is not in \"characters\"");
    }
    if (!r.error.empty()) return Result<Rules>::fail(r.error);
    return Result<Rules>::ok(std::move(rules));
}

Result<MapRules> parse_map_rules(std::string_view text) {
    const Result<Value> parsed = sh::json::parse(text);
    if (!parsed) return Result<MapRules>::fail(parsed.error());
    const Value& root = parsed.value();
    Reader r;
    r.keys(root, {"events"}, "map coop.json");
    MapRules out;
    if (const Value* ev = root.find("events"); ev != nullptr && ev->is_object()) {
        for (const Value::Member& m : ev->members()) {
            if (m.first == "description") continue;
            // The naming rule of the data: a thing has a readable name, never a number of a table.
            if (m.first.empty() || m.first.find_first_not_of("0123456789") == std::string::npos) {
                r.fail(m.second, "an event is named by its handler (MapEvent_...) or a mod's event name, not an index");
                continue;
            }
            out.events[m.first] = event_rule_of(r, m.second, EventRule{});
        }
    }
    if (!r.error.empty()) return Result<MapRules>::fail(r.error);
    return Result<MapRules>::ok(std::move(out));
}

EventRule event_rule(const Rules& rules, const MapRules* map, std::string_view name, std::string_view handler,
                     std::string_view shape, bool loads_map) {
    if (map != nullptr) {
        for (const std::string_view key : {name, handler}) {
            if (key.empty()) continue;
            if (const auto it = map->events.find(key); it != map->events.end()) return it->second;
        }
    }
    EventRule out;
    if (!handler.empty()) {
        if (const auto it = rules.play_by_handler.find(std::string(handler)); it != rules.play_by_handler.end()) {
            out.play = it->second;
            out.hide_partners = out.play == EventPlay::Gather && rules.hide_partners_in_scenes;
            return out;
        }
    }
    if (!shape.empty()) {
        if (const auto it = rules.play_by_shape.find(std::string(shape)); it != rules.play_by_shape.end()) {
            out.play = it->second;
            out.hide_partners = out.play == EventPlay::Gather && rules.hide_partners_in_scenes;
            return out;
        }
    }
    if (loads_map) return rules.map_door;
    return out;
}

bool everyone_near(const std::vector<PlayerSpot>& players, std::int32_t x, std::int32_t z, std::int32_t radius) {
    for (const PlayerSpot& p : players) {
        if (!p.alive) continue;
        if (!p.on_map) return false;
        const double dx = static_cast<double>(p.x) - x;
        const double dz = static_cast<double>(p.z) - z;
        if (dx * dx + dz * dz > static_cast<double>(radius) * radius) return false;
    }
    return true;
}

std::vector<std::string> numbered_names(const std::vector<std::string>& names, std::size_t max_bytes) {
    const auto folded = [](std::string s) {
        for (char& c : s) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        return s;
    };
    std::map<std::string, int> total;
    for (const std::string& n : names) ++total[folded(n)];
    std::map<std::string, int> seen;
    std::vector<std::string> out;
    out.reserve(names.size());
    for (const std::string& n : names) {
        const std::string key = folded(n);
        if (total[key] < 2) {
            out.push_back(n);
            continue;
        }
        const std::string suffix = " " + std::to_string(++seen[key]);
        std::string base = n;
        while (!base.empty() && base.size() + suffix.size() > max_bytes) {
            // One whole character: its continuation bytes, then the byte that began it.
            unsigned char c = 0;
            do {
                c = static_cast<unsigned char>(base.back());
                base.pop_back();
            } while (!base.empty() && (c & 0xC0) == 0x80);
        }
        out.push_back(base + suffix);
    }
    return out;
}

}  // namespace sh::coop
