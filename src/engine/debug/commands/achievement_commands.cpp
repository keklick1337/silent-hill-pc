// SPDX-License-Identifier: GPL-3.0-or-later
//
// The console's achievements command: list them, earn one or take it back, start over. For testing a mod's
// achievements and the popup; what a player earns comes from the scripts.

#include <ctime>
#include <string>
#include <vector>

#include "engine/achievements/achievements.h"
#include "engine/debug/commands/command_groups.h"
#include "engine/debug/commands/command_kit.h"
#include "engine/ids/ids.h"

namespace sh::debug::commands {

namespace {

namespace ach = sh::achievements;

const ach::Achievement* find(const std::string& word) {
    if (const ach::Achievement* a = ach::book().find(word)) return a;
    return ach::book().find(sh::ids::qualify(word));
}

Result<void> run_achievements(Context& ctx, const Args& args) {
    const std::string verb = args.has(0) ? lower(args.str(0)) : "list";
    ach::Book& book = ach::book();
    if (verb == "list") {
        const std::string part = args.str(1);
        for (const ach::Achievement* a : book.list()) {
            if (!contains_word(a->name, part)) continue;
            const int target = a->target;
            const std::string counter =
                target > 0 ? " " + std::to_string(book.progress(a->name)) + "/" + std::to_string(target) : "";
            say(ctx, "%s %-40s %3d%s", book.unlocked(a->name) ? "[x]" : "[ ]",
                std::string(sh::ids::display(a->name)).c_str(), a->points, counter.c_str());
        }
        const ach::Totals t = book.totals();
        say(ctx, "%d of %d earned, %d of %d points", t.unlocked, t.total, t.points, t.points_total);
        return done();
    }
    if (verb == "reset") {
        book.reset();
        ach::save_store();
        say(ctx, "every achievement is locked again");
        return done();
    }
    if (verb == "unlock" || verb == "lock" || verb == "progress") {
        const ach::Achievement* a = find(args.str(1));
        if (a == nullptr) {
            say(ctx, "no achievement called '%s' (achievements list)", args.str(1).c_str());
            return done();
        }
        const std::string name = a->name;
        bool changed = false;
        if (verb == "unlock") {
            changed = book.unlock(name, static_cast<std::int64_t>(std::time(nullptr)));
        } else if (verb == "lock") {
            changed = book.lock(name);
        } else {
            changed = book.set_progress(name, whole(args.str(2)), static_cast<std::int64_t>(std::time(nullptr)));
        }
        ach::save_store();
        if (verb == "progress") {
            say(ctx, "%s: %d/%d, %s", name.c_str(), book.progress(name), a->target,
                book.unlocked(name) ? "earned" : "locked");
            return done();
        }
        say(ctx, "%s: %s%s", name.c_str(), book.unlocked(name) ? "earned" : "locked", changed ? "" : " (unchanged)");
        return done();
    }
    say(ctx, "achievements list [part] | unlock <name> | lock <name> | progress <name> <n> | reset");
    return done();
}

void complete_names(std::string_view, std::vector<Candidate>& out) {
    for (const ach::Achievement* a : ach::book().list()) out.push_back({std::string(sh::ids::display(a->name)), {}});
}

}  // namespace

void register_achievement_commands(Registry& registry) {
    add(registry, "achievements", "story", "list the achievements, earn one or take it back",
        {arg("verb", ArgType::String, true, "list, unlock, lock, progress or reset",
             {"list", "unlock", "lock", "progress", "reset"}),
         arg("name", ArgType::String, true, "an achievement by name (list: a part of the names)", {}, complete_names),
         arg("value", ArgType::Int, true, "progress: the counter")},
        run_achievements, {},
        "achievements [list [part]]       every achievement, [x] earned, its points and its counter\n"
        "achievements unlock <name>       earn it (the popup shows, mods hear achievement.unlock)\n"
        "achievements lock <name>         take it back\n"
        "achievements progress <name> <n> set its counter\n"
        "achievements reset               take them all back");
}

}  // namespace sh::debug::commands
