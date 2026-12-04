// SPDX-License-Identifier: GPL-3.0-or-later
// sh.credits.* (bind_credits.cpp) against the game's one veil roll, and sh.story.finish (bind_story.cpp) against
// the story's end the item screen reads.

#include "framework/sh_test.h"

#include "engine/mods/stories.h"
#include "engine/screens/credits_veil.h"
#include "engine/script/script_host.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using sh::script::Host;
using sh::script::HostConfig;
}  // namespace

SH_TEST(script_credits_family_and_story_finish) {
    const fs::path root = fs::path(SH_PROJECT_ROOT) / ".tmp" / "script" / "credits_family";
    fs::remove_all(root);
    fs::create_directories(root / "scripts");
    std::ofstream(root / "scripts" / "game.lua", std::ios::binary) << R"(
function on_boot()
  sh.log("idle " .. tostring(sh.credits.running()) .. " " .. sh.credits.progress())
  local ok, err = sh.credits.start("menu/none.json")
  sh.log("bad " .. tostring(ok) .. " " .. tostring(err))
  sh.log("good " .. tostring(sh.credits.start("menu/credits.json", { duration = 8 })))
  sh.log("run " .. tostring(sh.credits.running()) .. " " .. sh.credits.progress())
  sh.credits.stop()
  sh.log("stopped " .. tostring(sh.credits.running()))
  sh.credits.start("menu/credits.json")
  sh.story.finish { clear_save = false, ending = "OTHER SIDE", keep_music = true }
  sh.log("done")
end
)";
    sh::screens::VeilCredits& roll = sh::screens::veil_credits();
    roll.set_loader([](const std::string& file) {
        if (file != "menu/credits.json") {
            return sh::Result<sh::screens::VeilCreditsData>::fail("cannot read " + file);
        }
        sh::screens::VeilCreditsData d;
        d.duration = 20.0f;
        return sh::Result<sh::screens::VeilCreditsData>::ok(d);
    });
    sh::mods::story_end().reset();
    std::vector<std::string> lines;
    HostConfig c;
    c.gamedata_dir = root;
    c.log = [&lines](int, const std::string& m) { lines.push_back(m); };
    {
        Host host(c);
        SH_CHECK(host.load().value());
        host.on_boot();
    }
    std::string all;
    for (const auto& l : lines) all += l + "\n";
    SH_CHECK(all.find("idle false 1.0") != std::string::npos);
    SH_CHECK(all.find("bad false cannot read menu/none.json") != std::string::npos);
    SH_CHECK(all.find("good true") != std::string::npos);
    SH_CHECK(all.find("run true 0.0") != std::string::npos);
    SH_CHECK(all.find("stopped false") != std::string::npos);
    SH_CHECK(all.find("done") != std::string::npos);
    SH_CHECK(roll.running() && roll.duration() == 20.0f);
    sh::mods::StoryEnd& end = sh::mods::story_end();
    SH_CHECK(end.pending() && end.declared() != nullptr && end.declared()->keep_music);
    end.open();
    SH_CHECK(end.shown() != nullptr && !end.shown()->clear_save && end.shown()->ending == "OTHER SIDE");
    end.reset();
    roll.stop();
    roll.set_loader(nullptr);
    std::error_code ec;
    fs::remove_all(root, ec);
}
