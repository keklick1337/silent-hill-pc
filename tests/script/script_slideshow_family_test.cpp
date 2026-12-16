// SPDX-License-Identifier: GPL-3.0-or-later
// sh.slideshow.* (bind_slideshow.cpp) against the game's one slideshow.

#include "framework/sh_test.h"

#include "engine/screens/slideshow.h"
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

SH_TEST(script_slideshow_family) {
    const fs::path root = fs::path(SH_PROJECT_ROOT) / ".tmp" / "script" / "slideshow_family";
    fs::remove_all(root);
    fs::create_directories(root / "scripts");
    std::ofstream(root / "scripts" / "game.lua", std::ios::binary) << R"(
function on_boot()
  sh.log("idle " .. tostring(sh.slideshow.running()) .. " " .. tostring(sh.slideshow.slide()))
  local ok, err = sh.slideshow.start { slides = { { image = "none.png", duration = 2 } } }
  sh.log("bad " .. tostring(ok) .. " " .. tostring(err))
  local typo = pcall(sh.slideshow.start, { slides = { { image = "a.png", transition = "wipe" } } })
  sh.log("typo " .. tostring(typo))
  ok = sh.slideshow.start {
    slides = { { image = "a.png", duration = 2, transition = "fade_black", transition_time = 1 },
               { image = "b.png", duration = 3, transition = "flash_white", transition_time = 0.5 } },
    fade_out = 1, smooth = false }
  sh.log("good " .. tostring(ok) .. " " .. sh.slideshow.slide() .. " " .. sh.slideshow.time())
end
)";
    sh::screens::Slideshow& show = sh::screens::slideshow();
    show.set_resolver([](const std::string& image) -> std::optional<fs::path> {
        if (image == "none.png") return std::nullopt;
        return fs::path("/pictures") / image;
    });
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
    SH_CHECK(all.find("idle false nil") != std::string::npos);
    SH_CHECK(all.find("bad false picture 1: no picture \"none.png\"") != std::string::npos);
    SH_CHECK(all.find("typo false") != std::string::npos);
    SH_CHECK(all.find("good true 1 0.0") != std::string::npos);
    SH_CHECK(show.running() && show.duration() == 5.0f && !show.data().smooth);
    SH_CHECK(show.data().slides.size() == 2 &&
             show.data().slides[1].transition == sh::screens::SlideTransition::FlashWhite);
    show.stop();
    show.set_resolver(nullptr);
    std::error_code ec;
    fs::remove_all(root, ec);
}
