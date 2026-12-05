// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Vladislav Tislenko (keklick1337)
//
// Console commands over the save's event flags: flags, setflag, getflags, clearflags, setending. Which flags
// decide the ending is data: gamedata/config/console_endings.json.

#include "engine/debug/command_services.h"
#include "engine/debug/commands/command_groups.h"
#include "engine/debug/commands/command_kit.h"
#include "engine/debug/commands/remembered_flags.h"
#include "engine/debug/dbg_trace.h"
#include "engine/game_state/game_state.h"
#include "engine/ids/game_numbers.h"
#include "engine/log/sh_log.h"
#include "engine/mods/data_reload.h"
#include "engine/vfs/vfs_data_json.h"
#include "formats/common/json.h"

#include <cctype>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sh::debug {

namespace {

using namespace sh::debug::commands;
namespace gs = sh::game_state;

int flag_count() { return sh::ids::flag_bit_end(); }

RememberedFlags& remembered() {
    static RememberedFlags flags;
    return flags;
}

bool flag_is_set(int flag) { return gs::event_flag(flag); }

// Named event flags by lower-case name, for typing and completion; read again when the data is reloaded.
const std::map<std::string, int>& flags_by_name() {
    static std::map<std::string, int> names;
    static std::uint32_t seen = sh::mods::kNeverRead;
    if (sh::mods::data_stale(seen)) names.clear();
    if (names.empty()) {
        for (int flag = 0; flag < flag_count(); ++flag) {
            const char* name = DbgTrace_EventFlagName(flag);
            if (name != nullptr && name[0] != '\0') names.emplace(lower(name), flag);
        }
    }
    return names;
}

void complete_flags(std::string_view, std::vector<Candidate>& out) {
    static std::vector<Candidate> cache;
    if (cache.empty()) {
        for (const auto& [name, flag] : flags_by_name()) cache.push_back({name, "#" + std::to_string(flag)});
    }
    out.insert(out.end(), cache.begin(), cache.end());
}

// ---- the ending's flags (gamedata/config/console_endings.json) ----

struct EndingData {
    struct Ending {
        std::string name;
        bool cybil_saved = false;
        bool good_path = false;
    };
    struct Shown {
        std::string label;
        std::string flag;
    };
    std::string cybil_saved_flag;
    std::string good_path_flag;
    std::vector<Ending> endings;
    std::vector<Shown> shown;
};

std::string text_of(const sh::json::Value& object, std::string_view key) {
    const sh::json::Value* value = object.find(key);
    return value != nullptr && value->is_string() ? value->string() : std::string();
}

bool truth_of(const sh::json::Value& object, std::string_view key) {
    const sh::json::Value* value = object.find(key);
    return value != nullptr && value->is_bool() && value->boolean();
}

EndingData read_ending_data() {
    EndingData data;
    const std::optional<std::string> text = ShVfs_ReadDataJsonText("config/console_endings.json");
    const Result<sh::json::Value> document = text ? sh::json::parse(*text) : Result<sh::json::Value>::fail("missing");
    if (!document || !document.value().is_object()) {
        SH_ERR("[CONSOLE] gamedata/config/console_endings.json: %s; the ending commands know no flags",
               document ? "not an object" : document.error().c_str());
        return data;
    }
    const sh::json::Value& root = document.value();
    data.cybil_saved_flag = text_of(root, "cybil_saved_flag");
    data.good_path_flag = text_of(root, "good_path_flag");
    if (const sh::json::Value* endings = root.find("endings"); endings != nullptr && endings->is_array()) {
        for (const sh::json::Value& entry : endings->array()) {
            data.endings.push_back({text_of(entry, "name"), truth_of(entry, "cybil_saved"), truth_of(entry, "good_path")});
        }
    }
    if (const sh::json::Value* shown = root.find("shown"); shown != nullptr && shown->is_array()) {
        for (const sh::json::Value& entry : shown->array()) {
            data.shown.push_back({text_of(entry, "label"), text_of(entry, "flag")});
        }
    }
    return data;
}

const EndingData& ending_data() {
    static EndingData data;
    static std::uint32_t seen = sh::mods::kNeverRead;
    if (sh::mods::data_stale(seen)) data = read_ending_data();
    return data;
}

// ---- commands ----

// A flag by its name of gamedata/flags (the base prefix may be left out), a mod's full id, or a save bit number;
// -1 when nothing has that name.
int flag_named(const std::string& word) {
    std::string typed = lower(word);
    if (typed.rfind("silenthill:", 0) == 0) typed.erase(0, 11);
    if (!typed.empty() && std::isdigit(static_cast<unsigned char>(typed[0])) != 0) return whole(typed);
    if (const auto known = flags_by_name().find(typed); known != flags_by_name().end()) return known->second;
    return sh::ids::flag_number(word.c_str());
}

std::string flag_label(int flag) {
    const char* name = sh::ids::flag_name(flag);
    return name != nullptr ? std::string(name) : "#" + std::to_string(flag);
}

void list_flags(Context& ctx, const std::string& filter) {
    int set = 0, shown = 0;
    LineWrapper list(ctx, 120, 2, "  ");
    for (int flag = 0; flag < flag_count(); ++flag) {
        if (!flag_is_set(flag)) continue;
        ++set;
        const char* name = DbgTrace_EventFlagName(flag);
        if (!filter.empty() && (name == nullptr || !contains_word(name, filter))) continue;
        const std::string item = std::to_string(flag) + (name != nullptr ? std::string(" ") + name : std::string());
        list.add(item.substr(0, 63), item.size());
        ++shown;
    }
    list.flush();
    say(ctx, "%d of %d flags are set%s%s; %d listed", set, flag_count(), filter.empty() ? "" : ", matching ",
        filter.c_str(), shown);
}

Result<void> run_flag(Context& ctx, const Args& args) {
    const std::vector<std::string> words = spaced_words(args);
    const std::string verb = words.empty() ? std::string() : lower(words[0]);
    if (verb.empty() || verb == "list") {
        list_flags(ctx, words.size() >= 2 ? words[1] : std::string());
        return done();
    }
    if (verb == "forget") {
        // Only the kept list goes; flags already in the game stay until a save is loaded.
        remembered().forget_all();
        say_text(ctx, "the flags kept across map changes are forgotten; the ones set now stay until a load");
        return done();
    }
    const bool get = verb == "get";
    const bool set = verb == "set" || verb == "clear";
    if ((!get && !set) || words.size() < 2) {
        say_text(ctx, "flag list [part] | flag get <flag> | flag set <flag> [0|1] | flag clear <flag> | flag forget");
        return done();
    }
    const int flag = flag_named(words[1]);
    if (flag < 0) {
        ctx.out.error("no flag called '" + words[1] + "'");
        return Result<void>::fail("unknown flag");
    }
    if (flag >= flag_count() || (set && flag == 0)) {
        say(ctx, "flag %d is outside the flags of the save (1..%d)", flag, flag_count() - 1);
        return done();
    }
    if (get) {
        say(ctx, "%s (#%d) is %s", flag_label(flag).c_str(), flag, flag_is_set(flag) ? "set" : "clear");
        return done();
    }
    const bool value = verb == "clear" ? false : words.size() >= 3 ? Args({words[2]}).boolean(0, true) : true;
    gs::set_event_flag(flag, value);
    remembered().remember(flag, value);
    say(ctx, "%s %s", flag_label(flag).c_str(), value ? "set" : "cleared");
    return done();
}

// The flags must be set before the final boss falls (the ending reads them there); story progress is not
// touched.
Result<void> run_ending(Context& ctx, const Args& args) {
    const EndingData& data = ending_data();
    if (!args.has(0)) {
        say(ctx, "the ending follows %s and %s when the last boss falls:", data.cybil_saved_flag.c_str(),
            data.good_path_flag.c_str());
        for (const EndingData::Shown& row : data.shown) {
            const int flag = sh::ids::flag_number(row.flag.c_str());
            say(ctx, "  %-16s %s  (%s)", row.label.c_str(), flag > 0 && gs::event_flag(flag) ? "yes" : "no ",
                row.flag.c_str());
        }
        std::string names;
        for (const EndingData::Ending& e : data.endings) names += (names.empty() ? "" : ", ") + e.name;
        say(ctx, "'ending <%s>' sets the two flags", names.c_str());
        return done();
    }
    const EndingData::Ending* ending = nullptr;
    for (const EndingData::Ending& known : data.endings) {
        if (same_word(known.name, args.str(0))) ending = &known;
    }
    const int cybil_flag = sh::ids::flag_number(data.cybil_saved_flag.c_str());
    const int good_flag = sh::ids::flag_number(data.good_path_flag.c_str());
    if (ending == nullptr || cybil_flag <= 0 || good_flag <= 0) {
        say(ctx, "ending: '%s' is not an ending of console_endings.json, or its flags are missing",
            args.str(0).c_str());
        return done();
    }
    gs::set_event_flag(cybil_flag, ending->cybil_saved);
    gs::set_event_flag(good_flag, ending->good_path);
    remembered().remember(cybil_flag, ending->cybil_saved);
    remembered().remember(good_flag, ending->good_path);
    say(ctx, "the '%s' ending is set (%s %s, %s %s); it holds across map changes until the last boss",
        ending->name.c_str(), data.cybil_saved_flag.c_str(), ending->cybil_saved ? "set" : "clear",
        data.good_path_flag.c_str(), ending->good_path ? "set" : "clear");
    return done();
}

void complete_endings(std::string_view, std::vector<Candidate>& out) {
    for (const EndingData::Ending& e : ending_data().endings) out.push_back({e.name, {}});
}

}  // namespace

void apply_remembered_flags() {
    for (const RememberedFlags::Entry& entry : remembered().entries()) gs::set_event_flag(entry.flag, entry.value);
}

namespace commands {

void register_flag_commands(Registry& registry) {
    add(registry, "flag", "story", "read, set or list the event flags",
        {arg("verb", ArgType::String, true, "list, get, set, clear or forget",
             {"list", "get", "set", "clear", "forget"}),
         arg("flag", ArgType::String, true, "a flag of gamedata/flags by name, or its number", {}, complete_flags),
         arg("value", ArgType::Bool, true, "set: 1 (the default) or 0")},
        run_flag, {},
        "flag list [part]        the flags that are set, their names holding the part\n"
        "flag get <flag>         one flag\n"
        "flag set <flag> [0|1]   set it (or clear it with 0); it is kept across map changes\n"
        "flag clear <flag>       the same as set ... 0\n"
        "flag forget             stop keeping the flags set here across map changes");

    add(registry, "ending", "story", "show the two flags the ending follows, or set them for one ending",
        {arg("which", ArgType::String, true, "an ending of gamedata/config/console_endings.json", {},
             complete_endings)},
        run_ending);
}

}  // namespace commands
}  // namespace sh::debug
