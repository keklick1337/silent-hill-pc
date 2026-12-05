// One value of config.cfg by the rules of its key (src/engine/config/config_value.h): what the console's `set`
// stores and shows, and what a line of the file does.

#include "engine/config/config_value.h"
#include "framework/sh_test.h"

#include <string>
#include <string_view>

namespace cfg = sh::config;

namespace {

const cfg::Setting& setting(std::string_view key) {
    for (const cfg::Setting& s : cfg::kSettings) {
        if (s.key == key) return s;
    }
    static const cfg::Setting none{};
    SH_CHECK(false && "no such key in the table");
    return none;
}

}  // namespace

SH_TEST(config_value_numbers_clamp_like_the_file) {
    sh::config::Settings c = cfg::built_in_defaults();
    SH_CHECK(cfg::store_value(setting("fps_fov"), "90", c) && c.fpsFov == 90.0f);
    SH_CHECK(cfg::value_text(setting("fps_fov"), c) == "90");
    cfg::store_value(setting("fps_fov"), "500", c);
    SH_CHECK(c.fpsFov == 140.0f);  // the key's own range
    cfg::store_value(setting("fog_strength"), "0.35", c);
    SH_CHECK(cfg::value_text(setting("fog_strength"), c) == "0.35");
    cfg::store_value(setting("dream_blur"), "7", c);
    SH_CHECK(c.dreamBlur == 1 && cfg::value_text(setting("dream_blur"), c) == "1");
    // A positive-only real keeps its value for zero, as the file's reader does.
    cfg::store_value(setting("world_vscale"), "0", c);
    SH_CHECK(c.worldVScale > 1.0f);
    // A whole number outside its range falls back to the key's own fallback.
    cfg::store_value(setting("fullscreen"), "9", c);
    SH_CHECK(c.fullscreen == 0);
}

SH_TEST(config_value_words_and_texts) {
    sh::config::Settings c = cfg::built_in_defaults();
    cfg::store_value(setting("audio_output"), "hrtf", c);
    SH_CHECK(c.audioOutput == 5 && cfg::value_text(setting("audio_output"), c) == "hrtf");
    cfg::store_value(setting("audio_output"), "nonsense", c);
    SH_CHECK(c.audioOutput == 0);  // the key's fallback
    cfg::store_value(setting("load_screen_trail"), "nonsense", c);
    SH_CHECK(cfg::value_text(setting("load_screen_trail"), c) == "smooth");  // keeps what it had
    cfg::store_value(setting("renderer"), "vulkan", c);
    SH_CHECK(cfg::value_text(setting("renderer"), c) == "vulkan");
    // A key read by a hook or by another part is not stored here.
    SH_CHECK(!cfg::store_value(setting("culling"), "original", c));
    SH_CHECK(!cfg::store_value(setting("gamedata_dir"), "/x", c));
}

SH_TEST(config_value_accepted_values_read_as_words) {
    SH_CHECK(cfg::accepted_values(setting("dream_blur")) == "0 or 1");
    SH_CHECK(cfg::accepted_values(setting("tonemap")) == "a whole number 0..3");
    SH_CHECK(cfg::accepted_values(setting("load_screen_trail")) == "one of off, original, smooth");
    SH_CHECK(cfg::accepted_values(setting("width")) == "a whole number from 320");
    SH_CHECK(cfg::accepted_values(setting("language")) == "text");
}
