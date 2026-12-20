// The achievements: their data files (base, a mod's change, a mod's own), what is earned and counted, the file
// beside config.cfg, sh.achievement in Lua and the menu rows' pictures.

#include "framework/sh_test.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "engine/achievements/achievements.h"
#include "engine/menu/menu_model.h"
#include "engine/script/bind_menu.h"
#include "framework/mod_fixture.h"

namespace {

namespace fs = std::filesystem;
namespace ach = sh::achievements;

struct Scratch {
    fs::path root;
    explicit Scratch(const char* name) : root(fs::path(SH_PROJECT_ROOT) / ".tmp" / "achievements" / name) {
        fs::remove_all(root);
        fs::create_directories(root);
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void write(const fs::path& rel, const std::string& text) const {
        fs::create_directories((root / rel).parent_path());
        std::ofstream(root / rel, std::ios::binary) << text;
        sh::test::mod_file_written(root / rel);
    }
    std::string read(const fs::path& rel) const {
        std::ifstream in(root / rel, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }
};

ach::Achievement make(const char* name, int points, int target = 0) {
    ach::Achievement a;
    a.name = name;
    a.points = points;
    a.target = target;
    return a;
}

}  // namespace

SH_TEST(achievements_definitions_from_base_and_mods) {
    Scratch s("defs");
    s.write("gamedata/achievements/Awakening.json", R"({"description": "x", "points": 10, "order": 20})");
    s.write("gamedata/achievements/Ayyy.json", R"({"points": 5, "order": 10, "hidden": true})");
    s.write("gamedata/achievements/badges/Ayyy.png", "png");
    s.write("gamedata/achievements/Bad.json", R"({"points": "ten"})");
    s.write("mods/alpha/achievements/Ayyy.json", R"({"points": 50})");
    s.write("mods/alpha/achievements/Pacifist.json", R"({"points": 15, "target": 3, "title": "alpha.pacifist"})");
    ach::Book book;
    std::vector<std::string> warnings;
    const int n = ach::load_definitions(book, s.root / "gamedata", {{"alpha", s.root / "mods" / "alpha"}}, warnings);
    SH_CHECK(n == 4);                // two of the base game, the mod's change of one, the mod's own
    SH_CHECK(warnings.size() == 1);  // Bad.json: points is not a number

    const ach::Achievement* ayyy = book.find("silenthill:Ayyy");
    SH_CHECK(ayyy != nullptr);
    SH_CHECK(ayyy->points == 50);  // the mod changed it
    SH_CHECK(ayyy->hidden);        // and kept what it did not say
    SH_CHECK(ayyy->owner == "silenthill");
    SH_CHECK(ayyy->badge == "achievements/badges/Ayyy.png");
    SH_CHECK(ayyy->title == "achievements.Ayyy.title");
    SH_CHECK(book.find("silenthill:Awakening")->badge == "achievements/badges/NoBadge.png");

    const ach::Achievement* own = book.find("alpha:Pacifist");
    SH_CHECK(own != nullptr && own->owner == "alpha" && own->target == 3);
    SH_CHECK(own->title == "alpha.pacifist");
    SH_CHECK(own->text == "alpha.achievements.Pacifist.text");

    // The base game first (by order), then the mods.
    const auto list = book.list();
    SH_CHECK(list.size() == 3);
    SH_CHECK(list[0]->name == "silenthill:Ayyy");
    SH_CHECK(list[1]->name == "silenthill:Awakening");
    SH_CHECK(list[2]->name == "alpha:Pacifist");
}

SH_TEST(achievements_unlock_progress_and_listeners) {
    ach::Book book;
    SH_CHECK(book.define(make("silenthill:A", 10)));
    SH_CHECK(book.define(make("silenthill:Count", 5, 3)));
    SH_CHECK(!book.define(make("no namespace", 1)));
    SH_CHECK(!book.define(make("silenthill:Big", 5000)));
    std::vector<std::string> heard;
    book.add_listener([&](const ach::Achievement& a) { heard.push_back(a.name); });

    SH_CHECK(!book.unlock("silenthill:Unknown", 100));
    SH_CHECK(book.unlock("silenthill:A", 100));
    SH_CHECK(!book.unlock("silenthill:A", 200));  // once only
    SH_CHECK(book.unlock_time("silenthill:A") == 100);

    SH_CHECK(!book.set_progress("silenthill:Count", 2, 300));
    SH_CHECK(book.progress("silenthill:Count") == 2);
    SH_CHECK(book.set_progress("silenthill:Count", 99, 300));  // kept to the target, which earns it
    SH_CHECK(book.progress("silenthill:Count") == 3);
    SH_CHECK(!book.set_progress("silenthill:A", 1, 300));  // no target

    SH_CHECK(heard.size() == 2 && heard[0] == "silenthill:A" && heard[1] == "silenthill:Count");
    ach::Popup popup;
    SH_CHECK(book.take_popup(&popup) && popup.name == "silenthill:A" && !popup.progress);
    SH_CHECK(book.take_popup(&popup) && popup.name == "silenthill:Count" && popup.progress && popup.value == 2);
    SH_CHECK(book.take_popup(&popup) && popup.name == "silenthill:Count" && !popup.progress && popup.value == 3);
    SH_CHECK(!book.take_popup(&popup));

    const ach::Totals t = book.totals();
    SH_CHECK(t.unlocked == 2 && t.total == 2 && t.points == 15 && t.points_total == 15);
    SH_CHECK(book.lock("silenthill:A"));
    SH_CHECK(!book.unlocked("silenthill:A"));
    SH_CHECK(book.totals().points == 5);
}

// Hidden (config achievements_enabled = 0) is only hidden: unlocks and counters go on, and reset clears them all.
SH_TEST(achievements_hidden_still_counts_and_reset_clears) {
    ach::set_shown_query([] { return false; });
    SH_CHECK(!ach::shown());
    ach::Book book;
    book.define(make("silenthill:A", 10));
    book.define(make("silenthill:Count", 5, 30));
    SH_CHECK(book.unlock("silenthill:A", 100));
    SH_CHECK(!book.set_progress("silenthill:Count", 12, 100));
    SH_CHECK(book.unlocked("silenthill:A") && book.progress("silenthill:Count") == 12);
    book.reset();
    SH_CHECK(!book.unlocked("silenthill:A") && book.progress("silenthill:Count") == 0);
    SH_CHECK(book.totals().unlocked == 0 && book.totals().points == 0);
    ach::set_shown_query(nullptr);
    SH_CHECK(ach::shown());
}

// A counter's card comes at a quarter, a half and three quarters of the way, once per step, never at every kill.
SH_TEST(achievements_progress_milestones) {
    SH_CHECK(!ach::progress_milestone(0, 4, 20));
    SH_CHECK(ach::progress_milestone(4, 5, 20));
    SH_CHECK(!ach::progress_milestone(5, 6, 20));
    SH_CHECK(ach::progress_milestone(9, 10, 20));
    SH_CHECK(ach::progress_milestone(14, 15, 20));
    SH_CHECK(!ach::progress_milestone(19, 20, 20));  // the target is the unlock's card
    SH_CHECK(!ach::progress_milestone(5, 5, 20));
    SH_CHECK(!ach::progress_milestone(6, 5, 20));
    SH_CHECK(ach::progress_milestone(0, 1, 2));   // half of two
    SH_CHECK(!ach::progress_milestone(0, 1, 1));  // a target of one has only the unlock

    ach::Book book;
    book.define(make("silenthill:Kills", 10, 90));
    int cards = 0;
    for (int kill = 1; kill <= 90; ++kill) {
        book.set_progress("silenthill:Kills", kill, 1);
        ach::Popup p;
        while (book.take_popup(&p)) cards += p.progress ? 1 : 100;
    }
    SH_CHECK(cards == 103);  // three steps and the unlock

    // One kill that moves two counters past a step shows one card, not two.
    book.define(make("silenthill:Melee", 5, 20));
    book.define(make("silenthill:Katana", 10, 30));
    book.set_progress("silenthill:Melee", 5, 1);
    book.set_progress("silenthill:Katana", 8, 1);
    ach::Popup p;
    SH_CHECK(book.take_popup(&p) && p.name == "silenthill:Melee" && p.progress);
    SH_CHECK(!book.take_popup(&p));
}

SH_TEST(achievements_file_round_trip) {
    ach::Book book;
    book.define(make("silenthill:A", 10));
    book.define(make("silenthill:Count", 5, 30));
    book.unlock("silenthill:A", 1700000000);
    book.set_progress("silenthill:Count", 12, 1);
    const std::string text = book.to_json();

    ach::Book again;
    again.define(make("silenthill:Count", 5, 30));
    SH_CHECK(again.from_json(text));
    SH_CHECK(again.unlocked("silenthill:A"));  // kept by name though nothing defines it here
    SH_CHECK(again.unlock_time("silenthill:A") == 1700000000);
    SH_CHECK(again.progress("silenthill:Count") == 12);
    SH_CHECK(!again.dirty());
    SH_CHECK(again.to_json() == text);
    SH_CHECK(!again.from_json("[1, 2]"));
    SH_CHECK(!again.from_json("{ broken"));
}

SH_TEST(achievements_store_beside_config) {
    Scratch s("store");
    const fs::path file = s.root / "achievements.json";
    ach::Book& book = ach::book();
    book.reset();
    book.clear_definitions();
    book.define(make("silenthill:A", 10));

    ach::set_store_file(file, false);  // a replay keeps nothing
    book.unlock("silenthill:A", 5);
    SH_CHECK(ach::save_store());
    SH_CHECK(!fs::exists(file));

    ach::set_store_file(file, true);
    book.lock("silenthill:A");
    book.unlock("silenthill:A", 6);
    SH_CHECK(ach::save_store());
    SH_CHECK(fs::exists(file));
    SH_CHECK(s.read("achievements.json").find("\"silenthill:A\": 6") != std::string::npos);

    book.reset();
    SH_CHECK(ach::load_store());
    SH_CHECK(book.unlocked("silenthill:A"));

    // A counter is kept from one run of the game to the next.
    book.define(make("silenthill:Katana", 10, 30));
    book.set_progress("silenthill:Katana", 17, 7);
    SH_CHECK(ach::save_store());
    book.reset();
    SH_CHECK(book.progress("silenthill:Katana") == 0);
    SH_CHECK(ach::load_store());
    SH_CHECK(book.progress("silenthill:Katana") == 17 && !book.unlocked("silenthill:Katana"));
    book.reset();
    book.clear_definitions();
    ach::set_store_file({}, false);
}

SH_TEST(achievements_lua_api_and_picture_rows) {
    Scratch s("lua");
    ach::Book& book = ach::book();
    book.reset();
    book.clear_definitions();
    ach::set_store_file({}, false);
    book.define(make("silenthill:Base", 10));
    // The menu state has sh.achievement too: the page is built from it.
    s.write("gamedata/menus/test.lua", R"(
local A = sh.achievement
local ok, err = A.define{ name = "Counted", points = 7, target = 2, title = "Counted!" }
assert(ok, err)
assert(A.define{ name = "Base", points = 20 })
assert(not A.is_unlocked("Base"))
assert(A.unlock("Base") == true and A.unlock("Base") == false)
local value, earned = A.add_progress("Counted")
assert(value == 1 and earned == false)
assert(A.set_progress("Counted", 5) == true)
assert(select(2, A.progress("Counted")) == 2)
assert(not A.is_unlocked("nobody:Nothing"))
assert(A.get("nobody:Nothing") == nil)
assert(not pcall(A.unlock, "nobody:Nothing"))
local list = A.list()
assert(#list == 2 and list[1].name == "Base" and list[1].points == 20 and list[1].unlocked)
local t = A.totals()
assert(t.unlocked == 2 and t.total == 2 and t.points == 27)
sh.menu.define{ id = "page", title = "Page", preview = true,
  buttons = { { id = "back", label = "Back", back = true } },
  rows = { { kind = "action", id = "a", label = "A", picture = "achievements/badges/A.png", picture_grey = true,
             detail = "what", progress = 0.5, progress_text = "1 / 2", activate = function() end } } }
sh.log("lua ok")
)");
    std::vector<std::string> lines;
    sh::menu::Registry registry;
    sh::script::load_menu_scripts(s.root / "gamedata", s.root / "mods", registry,
                                  [&](int, const std::string& m) { lines.push_back(m); });
    bool ok = false;
    for (const std::string& l : lines) ok = ok || l.find("lua ok") != std::string::npos;
    SH_CHECK(ok);
    SH_CHECK(book.unlocked("silenthill:Base") && book.unlocked("silenthill:Counted"));
    SH_CHECK(book.find("silenthill:Base")->points == 20);
    const sh::menu::MenuDef* page = registry.find("page");
    SH_CHECK(page != nullptr && page->preview && page->rows.size() == 1);
    const sh::menu::RowDef& row = page->rows[0];
    SH_CHECK(row.picture == "achievements/badges/A.png" && row.picture_grey);
    SH_CHECK(row.detail == "what" && row.progress == 0.5 && row.progress_text == "1 / 2");
    book.reset();
    book.clear_definitions();
}
