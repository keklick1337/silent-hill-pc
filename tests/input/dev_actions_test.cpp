// The developer actions (src/engine/input/dev_actions.h): every action has its own name, a label in every language
// and a default key that is not a key of the console.

#include "engine/input/dev_actions.h"
#include "framework/sh_test.h"

#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

namespace fs = std::filesystem;
using sh::input::DevAction;

SH_TEST(dev_actions_names_and_defaults) {
    std::set<std::string> names;
    for (int i = 0; i < sh::input::kDevActionCount; ++i) {
        const sh::input::DevActionInfo& info = sh::input::dev_action_info(static_cast<DevAction>(i));
        SH_CHECK(names.insert(std::string(info.name)).second);
        SH_CHECK(info.label == "ui.devkeys." + std::string(info.name));
        SH_CHECK(!info.default_key.empty() && info.default_key != "`");
        SH_CHECK(sh::input::find_dev_action(info.name) == static_cast<DevAction>(i));
    }
    SH_CHECK(!sh::input::find_dev_action("freecam_fly").has_value());
    // The free camera's switch and its fog have no key until the player gives them one.
    SH_CHECK(sh::input::dev_action_info(DevAction::FreeCameraToggle).default_key == "NONE");
    SH_CHECK(sh::input::dev_action_info(DevAction::FreeCameraFog).default_key == "NONE");
}

SH_TEST(dev_actions_labels_in_every_language) {
    const fs::path text = fs::path(SH_PROJECT_ROOT) / "gamedata" / "text";
    if (!fs::exists(text / "en" / "devtools.json")) SH_SKIP("gamedata/text is not there");
    for (const auto& dir : fs::directory_iterator(text)) {
        if (!dir.is_directory()) continue;
        std::ifstream in(dir.path() / "devtools.json");
        SH_CHECK(static_cast<bool>(in));
        std::stringstream all;
        all << in.rdbuf();
        for (int i = 0; i < sh::input::kDevActionCount; ++i) {
            const std::string key =
                "\"" + std::string(sh::input::dev_action_info(static_cast<DevAction>(i)).label) + "\"";
            SH_CHECK(all.str().find(key) != std::string::npos);
        }
    }
}
