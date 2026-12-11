// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Options rows of the voice chat (Options > Audio, gamedata/menus/options.lua) and the console commands of the
// voice, the chat and the pause menu of a multiplayer session.
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "engine/config/pc_config.h"
#include "engine/debug/commands/command_kit.h"
#include "engine/menu/menu_model.h"
#include "features/coop/coop_comms.h"
#include "features/coop/coop_comms_parts.h"
#include "features/coop/coop_session.h"

namespace sh::features::coop {

namespace {

using sh::console::Args;
using sh::console::ArgType;
using sh::console::Context;
using sh::debug::commands::add;
using sh::debug::commands::arg;
using sh::debug::commands::done;

constexpr int kThresholdLo = -70, kThresholdHi = -10, kThresholdStep = 2;

// A level in dB reads left to right in a right-to-left language too: left-to-right marks keep "-96 dB" from
// turning into "dB 96-".
std::string db_text(int db) { return "\xE2\x80\x8E" + std::to_string(db) + " dB\xE2\x80\x8E"; }

// The microphones there are now, "" first (the system's default).
std::vector<std::string> microphones() {
    std::vector<std::string> out{""};
    int count = 0;
    SDL_AudioDeviceID* ids = SDL_GetAudioRecordingDevices(&count);
    for (int i = 0; ids != nullptr && i < count; ++i) {
        if (const char* n = SDL_GetAudioDeviceName(ids[i]); n != nullptr && *n != '\0') out.emplace_back(n);
    }
    SDL_free(ids);
    return out;
}

void set_device(const std::string& name) {
    char* field = sh::config::settings().coopVoiceDevice;
    const std::size_t size = sizeof(sh::config::settings().coopVoiceDevice);
    std::strncpy(field, name.c_str(), size - 1);
    field[size - 1] = '\0';
    sh::config::save_value("coop_voice_device", field);
}

}  // namespace

void install_comms() {
    sh::menu::Registry& reg = sh::menu::registry();

    // Off, voice activation, push to talk: the config's 0, 1, 2.
    static const char* const kModes[] = {"off", "activation", "push_to_talk"};
    const auto mode_text = [](int m) { return std::string("ui.options.coop_voice.") + kModes[m]; };
    sh::menu::NativeSetting mode;
    mode.step = [](int dir) {
        int& v = sh::config::settings().coopVoice;
        v = (std::clamp(v, 0, 2) + (dir < 0 ? 2 : 1)) % 3;
        sh::config::save_value("coop_voice", kModes[v]);
    };
    mode.text = [mode_text]() { return mode_text(std::clamp(sh::config::settings().coopVoice, 0, 2)); };
    mode.texts = [mode_text]() { return std::vector<std::string>{mode_text(0), mode_text(1), mode_text(2)}; };
    reg.native_setting("setting.coop_voice", std::move(mode));

    // The microphone by its name; an empty name is the system's default.
    sh::menu::NativeSetting device;
    device.step = [](int dir) {
        const std::vector<std::string> list = microphones();
        const std::string now = sh::config::settings().coopVoiceDevice;
        const auto it = std::find(list.begin(), list.end(), now);
        const int n = static_cast<int>(list.size());
        const int at = it != list.end() ? static_cast<int>(it - list.begin()) : 0;
        set_device(list[static_cast<std::size_t>((at + (dir < 0 ? n - 1 : 1)) % n)]);
    };
    device.text = []() {
        const std::string now = sh::config::settings().coopVoiceDevice;
        return now.empty() ? std::string("ui.options.coop_voice_device.default") : now;
    };
    device.texts = []() {
        std::vector<std::string> list = microphones();
        list.front() = "ui.options.coop_voice_device.default";
        return list;
    };
    reg.native_setting("setting.coop_voice_device", std::move(device));

    // How loud the microphone must be before voice activation sends, in dB of full scale.
    sh::menu::NativeSetting threshold;
    threshold.step = [](int dir) {
        int& v = sh::config::settings().coopVoiceThreshold;
        v = std::clamp(v + (dir < 0 ? -kThresholdStep : kThresholdStep), kThresholdLo, kThresholdHi);
        sh::config::save_value("coop_voice_threshold", std::to_string(v).c_str());
    };
    threshold.text = []() { return db_text(sh::config::settings().coopVoiceThreshold); };
    threshold.fraction = []() {
        return static_cast<double>(sh::config::settings().coopVoiceThreshold - kThresholdLo) /
               (kThresholdHi - kThresholdLo);
    };
    threshold.texts = []() { return std::vector<std::string>{db_text(kThresholdLo), db_text(kThresholdHi)}; };
    reg.native_setting("setting.coop_voice_threshold", std::move(threshold));

    // The microphone test: its level now on the threshold's scale, read while the row shows (the reads keep the
    // microphone open, in a game or not).
    sh::menu::NativeSetting meter;
    meter.step = [](int /*dir*/) {};
    meter.text = []() {
        const MicMeter m = voice_meter();
        const std::string state = m.state;
        if (state == "failed") return std::string("ui.options.coop_voice_meter.failed");
        if (state != "ok") return std::string("ui.options.coop_voice_meter.waiting");
        return db_text(static_cast<int>(std::lround(std::max(m.level_db, -99.0f))));
    };
    meter.fraction = []() {
        const MicMeter m = voice_meter();
        return std::clamp(static_cast<double>(m.level_db - kThresholdLo) / (kThresholdHi - kThresholdLo), 0.0, 1.0);
    };
    // The threshold marked on the bar; the bar's colour says whether voice activation sends (its release included).
    meter.meter = []() {
        const MicMeter m = voice_meter();
        sh::menu::BarMeter b;
        b.mark = static_cast<double>(sh::config::settings().coopVoiceThreshold - kThresholdLo) /
                 (kThresholdHi - kThresholdLo);
        b.over = std::string_view(m.state) == "ok" && m.open;
        return b;
    };
    meter.texts = []() {
        return std::vector<std::string>{db_text(-99), "ui.options.coop_voice_meter.failed",
                                        "ui.options.coop_voice_meter.waiting"};
    };
    reg.native_setting("setting.coop_voice_meter", std::move(meter));
}

void register_comms_commands(sh::console::Registry& registry) {
    add(registry, "coop_voice_test", "coop",
        "send a tone in place of the microphone for some seconds (partners hear it; tests without a microphone)",
        {arg("seconds", ArgType::Float, true, "default 3")}, [](Context& ctx, const Args& args) -> Result<void> {
            if (!session().active()) return Result<void>::fail("coop_voice_test: not in a multiplayer session");
            const double seconds = std::clamp(args.number(0, 3.0), 0.1, 60.0);
            voice_test(seconds);
            sh::debug::commands::say(ctx, "coop_voice_test: a tone for %.1f s", seconds);
            return done();
        });
    add(registry, "coop_say", "coop", "send a line to the chat of the multiplayer game",
        {arg("text", ArgType::Rest, false, "the line")}, [](Context& ctx, const Args& args) -> Result<void> {
            const Result<void> r = session().say(args.joined(0));
            if (!r) ctx.out.error("coop_say: " + r.error());
            return r;
        });
    add(registry, "coop_lobby", "coop", "the host closes (0) or opens (1) the lobby to new players",
        {arg("open", ArgType::Bool, false, "1 open, 0 closed")}, [](Context& ctx, const Args& args) -> Result<void> {
            const Result<void> r = session().set_lobby_closed(!args.boolean(0, true));
            if (!r) ctx.out.error("coop_lobby: " + r.error());
            return r;
        });
    add(registry, "coop_voice_volume", "coop",
        "a partner's voice here: coop_voice_volume <name> <percent 0-200> [muted 0|1]; kept by his name",
        {arg("name", ArgType::String, false, "the player's name"), arg("percent", ArgType::Int, false, "0 to 200"),
         arg("muted", ArgType::Bool, true, "1: muted")},
        [](Context& ctx, const Args& args) -> Result<void> {
            PartnerVoice v = partner_voice(args.str(0));
            v.volume = static_cast<int>(std::clamp<long long>(args.integer(1), 0, kMaxVoiceVolume));
            v.muted = args.boolean(2, v.muted);
            set_partner_voice(args.str(0), v);
            sh::debug::commands::say(ctx, "coop_voice_volume: %s %d%%%s", args.str(0).c_str(), v.volume,
                                     v.muted ? ", muted" : "");
            return done();
        });
    add(registry, "coop_pause", "coop", "open the session's pause menu (as the pause button does in a game)", {},
        [](Context&, const Args&) -> Result<void> {
            if (!session().playing()) return Result<void>::fail("coop_pause: not in a multiplayer game");
            pause_open_menu();
            return done();
        });
}

}  // namespace sh::features::coop
