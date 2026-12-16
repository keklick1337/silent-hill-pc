// SPDX-License-Identifier: GPL-3.0-or-later
//
// The staff roll against the running game (engine/screens/staff_roll_screen.h): its clock, the display
// mode and the video memory it keeps aside, the music, the fade and the screen steps over the session, and the
// roll's order keys. The script binds and the game state call it by the StaffRoll_* names.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <variant>

#include "engine/input/skip_watch.h"
#include "engine/app/loader/game_files.h"
#include "engine/app/pc_paths.h"
#include "engine/audio/sound_registry.h"
#include "engine/game_state/session.h"
#include "engine/memory/work_buffers.h"
#include "engine/log/sh_log.h"
#include "engine/loop/frame_view.h"
#include "engine/world/fixed_trig.h"
#include "engine/screens/staff_roll_clock.h"
#include "engine/screens/screens_view.h"
#include "engine/screens/staff_roll_screen.h"
#include "engine/app/loader/picture_places.h"
#include "audio/game/game_sound_driver.h"
#include "engine/audio/sound_api.h"
#include "engine/screens/credits_roll_file.h"
#include "engine/text/game_text.h"
#include "engine/version/engine_version.h"
#include "i18n/localization.h"
#include "ui/menu/nm_draw.h"
#include "ui/screens/title_style.h"
#include "engine/loader/queue/disc_files.h"

extern "C" {
const char* ShGameData_Path(void);
// The sound driver (src/audio/game/game_sound_driver.cpp).
void SD_Call(std::uint32_t cmd);
std::uint8_t Sd_AudioStreamingCheck(void);
void Sd_XaPreLoadAudioPreTaskAdd(std::uint16_t xaIdx);
// The display mode and the interlaced clear.
void Screen_Init(std::int32_t screenWidth, bool isInterlaced);
void Screen_RectInterlacedClear(std::int16_t x, std::int16_t y, std::int16_t w, std::int16_t h, std::uint8_t r,
                                std::uint8_t g, std::uint8_t b);
}

namespace {

namespace sc = sh::screens;

constexpr std::int32_t kRollState = 21;   // the game state the roll runs in
constexpr int kScreenWidth = 320;
constexpr std::uint32_t kSoundStopMusic = 18, kSoundStopEffects = 16, kSoundStopVoice = 19;
constexpr std::uint32_t kOverlaySlot = 6;

// The video memory the roll's display mode overwrites, kept aside while it runs (x, y, w, h, where it is kept).
struct KeptArea {
    int x, y, w, h;
    sh::memory::WorkBuffer buffer;
};
constexpr KeptArea kKept[2] = {{320, 256, 160, 240, sh::memory::WorkBuffer::MovieKeep},
                               {480, 16, 32, 480, sh::memory::WorkBuffer::StaffRollKeep}};

std::uint16_t* kept_pixels(const KeptArea& a) { return sh::memory::work_buffers().as<std::uint16_t>(a.buffer); }

// The roll runs from the title's Credits (not after an ending): it returns to the title.
bool s_menuRoll = false;
// A credits file's song longer than its roll: the clock value it starts to fade out at (0: it plays to its end) and
// the ticks of the fade.
std::int32_t s_musicStop = 0;
std::int32_t s_musicFade = 180;
// The clock is shared with the map loader and keeps the last roll's end until the menu roll sets it: the fade looks
// at it only once the roll's own count has begun, or it stops the new song at its start.
bool s_musicClockOwn = false;

void fade_music_out() {
    const std::int32_t past = sc::staff_roll_clock() - s_musicStop;
    if (past < 0) {
        return;
    }
    const int level = sh::audio::game_sound_driver().default_line_level();
    if (past >= s_musicFade) {
        SD_Call(kSoundStopVoice);
        ShSound_SetLineVolume(level, level);
        s_musicStop = 0;
        return;
    }
    const int faded = static_cast<int>(static_cast<std::int64_t>(level) * (s_musicFade - past) / s_musicFade);
    ShSound_SetLineVolume(faded, faded);
}

// A row the roll font cannot spell, drawn with the game font at the roll font's height, centred like the roll's own.
void draw_row_text(std::int32_t index, std::int32_t y) {
    const std::string* text = sc::staff_roll_screen().row_text(index);
    if (text == nullptr) {
        return;
    }
    // The 16-row cell's letters drawn as tall as the roll font's (its capitals fill about two thirds of the cell).
    constexpr std::int32_t kRollGlyphScale = 7168;
    constexpr std::int32_t kRollTextColor = 7;  // white: the glyphs at their own brightness, as the roll's
    const std::string spelled = sh::ui::nm::font_text(*text, text->size() * 2 + 8);
    const sh::i18n::ScopedDrawMode verbatim(sh::i18n::DrawMode::Verbatim);
    sh::text::GameText& drawer = sh::text::game_text();
    const std::int32_t width = (sh::i18n::text_width(sh::i18n::shown(spelled.c_str())) * kRollGlyphScale) >> 12;
    drawer.set_scale(kRollGlyphScale);
    drawer.set_color(kRollTextColor);
    drawer.set_position(sh::text::kScreenOriginX - width / 2, sh::text::kScreenOriginY + y);
    drawer.draw(spelled.c_str(), static_cast<std::int32_t>(spelled.size()) + 1);
    drawer.set_scale(4096);
}

class RollHost final : public sc::StaffRollScreenHost {
public:
    std::filesystem::path gamedata_dir() override { return ShGameData_Path(); }
    std::filesystem::path mods_dir() override {
        char mods[1024];
        PcPaths_ExeFile(mods, sizeof(mods), "mods");
        return mods;
    }
    void log(bool error, const std::string& line) override {
        if (error) {
            SH_ERR("%s", line.c_str());
        } else {
            SH_LOG("%s", line.c_str());
        }
    }
    std::int32_t sound_number(const std::string& name) override {
        return sh::audio::SoundRegistry::shared(gamedata_dir(), mods_dir()).id(name);
    }
    void preload_stream(std::int32_t stream) override { Sd_XaPreLoadAudioPreTaskAdd(static_cast<std::uint16_t>(stream)); }
    void play_stream(std::int32_t stream) override { SD_Call(static_cast<std::uint16_t>(stream)); }
    void submit(sc::RollLayer layer, const sh::draw2d::Command& command) override {
        if (layer == sc::RollLayer::NextFrameBack) {
            sc::submit_2d_packet(sc::Table2d::NextBack, 0, command, packet_of(command));
        } else {
            sc::submit_2d_packet(sc::Table2d::Hud, static_cast<int>(kOverlaySlot), command, packet_of(command));
        }
    }

    // The roll scrolls one row past its last line.
    std::int32_t row_count() override {
        char** lines = sc::staff_roll_screen().lines();
        std::int32_t count = 0;
        while (lines != nullptr && lines[count] != nullptr) {
            ++count;
        }
        return count + 1;
    }
    const std::uint8_t* row(std::int32_t index) override {
        return reinterpret_cast<const std::uint8_t*>(sc::staff_roll_screen().lines()[index]);
    }
    const std::uint8_t* logo() override { return sc::staff_roll_screen().logo(); }

    std::int32_t clock() override { return sc::staff_roll_clock(); }
    void set_clock(std::int32_t value) override { sc::staff_roll_clock() = value; }
    std::int32_t vblanks() override { return sh::loop::frame_vblanks(); }

    sc::EndingTiming ending(std::int32_t index) override { return sc::staff_roll_screen().ending_timing(index); }
    void preload_music(std::int32_t ending) override {
        if (const std::int32_t music = sc::staff_roll_screen().ending_music(ending); music >= 0) {
            preload_stream(music);
        }
    }
    void play_music(std::int32_t ending) override {
        if (const std::int32_t music = sc::staff_roll_screen().ending_music(ending); music >= 0) {
            play_stream(music);
        }
    }
    std::int32_t music_state() override {
        if (s_menuRoll && s_musicClockOwn && s_musicStop > 0) {
            fade_music_out();
        }
        return Sd_AudioStreamingCheck();
    }
    void stop_bgm() override { SD_Call(kSoundStopMusic); }
    void stop_sfx() override { SD_Call(kSoundStopEffects); }
    void stop_voice() override { SD_Call(kSoundStopVoice); }

    bool skip_pressed() override {
        const sh::game::GameBlock& g = sh::game::session().game;
        sh::input::note_skip_asked();
        // A roll watched from the title is left with Back as well.
        const std::uint32_t keys = g.settings.binds.skip | (s_menuRoll ? g.settings.binds.cancel : 0u);
        if ((g.pads[0].clicked & keys) == 0) {
            return false;
        }
        // The music of a roll from the title stops with it, so the logo does not wait for the song's end.
        if (s_menuRoll) {
            SD_Call(kSoundStopVoice);
        }
        return true;
    }

    void row_placed(std::int32_t index, std::int32_t y) override { draw_row_text(index, y); }

    void set_flat_blend_mode(std::uint32_t mode) override { sc::staff_roll_screen().set_flat_blend_mode(mode); }
    void plane_changed() override { sc::staff_roll_screen().plane_changed(); }

    std::int32_t sin(std::int32_t angle) override { return sh::world::fixed_sin(angle); }
    std::int32_t cos(std::int32_t angle) override { return sh::world::fixed_cos(angle); }

    std::int32_t step(int level) override { return sh::game::session().game.game_steps[level]; }
    void set_step(int level, std::int32_t value) override { sh::game::session().game.game_steps[level] = value; }
    void reset_step_timer() override { sh::game::session().system.flow.frame_counters[1] = 0; }
    bool returns_after_roll() override {
        return s_menuRoll || sh::game::session().game.game_state_previous == sh::game::game_state::kInGame;
    }
    void enter_roll_state() override { sh::game::session().set_game_state_next(kRollState); }
    void return_to_previous_state() override {
        if (s_menuRoll) {
            s_menuRoll = false;
            s_musicClockOwn = false;
            // A roll left during its song's fade leaves the line turned down.
            const int level = sh::audio::game_sound_driver().default_line_level();
            ShSound_SetLineVolume(level, level);
            sc::staff_roll_screen().use_game_lines();
            // The roll's font was read over the title picture's texture pages.
            sh::ui::title_art().load();
            SH_LOG("[CREDITS] the roll is over, back to the title");
        }
        sh::game::session().return_to_previous_screen();
    }
    std::int32_t file_queue_length() override { return sh::loader::queue_length(); }

    sc::Fade fade() override {
        const std::int32_t v = sh::screens::fade_control().status;
        if (v < 0 || v > 15) {
            return {sc::FadeState::Other, false};
        }
        return {static_cast<sc::FadeState>(v & 7), (v & 8) != 0};
    }
    void set_fade(sc::Fade f) override { sh::screens::fade_control().status = static_cast<std::int32_t>(f.state) | (f.white ? 8 : 0); }
    void set_fade_step(std::int32_t step_q12) override { sh::screens::fade_control().timestep = step_q12; }
    void set_background(std::uint32_t rgb) override {
        sh::game::Rgbx& c = sh::game::session().game.clear_color;
        c.r = rgb & 0xFF;
        c.g = (rgb >> 8) & 0xFF;
        c.b = (rgb >> 16) & 0xFF;
    }

    void save_screen() override {
        for (const KeptArea& a : kKept) sc::keep_vram(a.x, a.y, a.w, a.h, kept_pixels(a));
    }
    void clear_for_roll(bool white) override {
        const std::uint8_t c = white ? 0xFF : 0;
        Screen_RectInterlacedClear(0, 32, 512, 448, c, c, c);
    }
    void set_roll_display(bool on) override { Screen_Init(on ? 512 : kScreenWidth, on); }
    void set_frame_interval(std::int32_t vblanks) override { sh::loop::frame_interval_vblanks() = vblanks; }
    void restore_screen() override {
        Screen_RectInterlacedClear(0, 32, 320, 448, 0, 0, 0);
        for (const KeptArea& a : kKept) sc::restore_vram(a.x, a.y, a.w, a.h, kept_pixels(a));
        sc::wait_vblanks(2);
    }

private:
    // The packet the game's drawer built for each command (the packet area keeps every later drawer's addresses).
    static sc::Packet2d packet_of(const sh::draw2d::Command& command) {
        if (const auto* s = std::get_if<sh::draw2d::Sprite>(&command)) {
            return s->size == sh::draw2d::RectSize::Free ? sc::Packet2d::Sprite : sc::Packet2d::Sprite16;
        }
        if (std::holds_alternative<sh::draw2d::DrawMode>(command)) {
            return sc::Packet2d::DrawMode;
        }
        if (std::holds_alternative<sh::draw2d::Fill>(command)) {
            return sc::Packet2d::Tile;
        }
        return sc::Packet2d::PolyFT4;
    }
};

RollHost s_rollHost;

}  // namespace

namespace sh::screens {

StaffRollScreen& staff_roll_screen() {
    static StaffRollScreen screen;
    return screen;
}

}  // namespace sh::screens

extern "C" {

void GameFs_StfRollBinLoad(void) {
    sh::loader::queue_read(sh::loader::disc_files().find("VIN/STF_ROLL.BIN"),
                           sh::memory::work_buffers().data(sh::memory::WorkBuffer::FileStaging));

    // The font's page and palette are known before the read lands.
    const std::int32_t font_file = sh::loader::disc_files().find("TIM/FONT24.TIM");
    void* font = sh::memory::work_buffers().data(sh::memory::WorkBuffer::SheetImage);
    const sh::loader::ImagePlace& atlas = sh::loader::picture_places().font24_atlas;
    sh::loader::queue_read_image(font_file, font, &atlas);
    sh::screens::staff_roll_screen().set_font_image(atlas.page[1], atlas.palette_x, atlas.palette_y);
}

void GameState_StaffRoll_Update(void) { sh::screens::staff_roll_screen().update(s_rollHost); }
void StaffRoll_StartFlat(std::int32_t idx) { sh::screens::staff_roll_screen().start_flat(idx, s_rollHost); }
int StaffRoll_MusicStarted(void) { return sh::screens::staff_roll_screen().music_started(s_rollHost) ? 1 : 0; }
int StaffRoll_Finish(void) { return sh::screens::staff_roll_screen().finish(s_rollHost) ? 1 : 0; }
void StaffRoll_StartPerspective(void) { sh::screens::staff_roll_screen().start_perspective(s_rollHost); }
int StaffRoll_UpdatePerspective(void) {
    return sh::screens::staff_roll_screen().update_perspective(s_rollHost) ? 1 : 0;
}

}  // extern "C"

// The title's Credits: a staff roll started from the menu, the game's own (by ending) or the lines of a credits file
// (engine/screens/credits_roll_file.h). The title has faded out before the first step; the roll then runs on its game
// state as after an ending and returns to the title.
namespace {

struct MenuRoll {
    int step = -1;
    std::string ending;
    std::string file;
    std::int32_t index = 0;
    int waited = 0;
};
MenuRoll s_menuStart;

// Frames the music may take to start before the roll goes on without waiting for it.
constexpr int kMusicWaitFrames = 300;
// Clock ticks of the roll's own fade-in before its lines reach the screen.
constexpr std::int32_t kMenuRollLead = 120;

bool prepare_menu_roll(MenuRoll& m) {
    sc::StaffRollScreen& screen = sc::staff_roll_screen();
    if (m.file.empty()) {
        for (std::size_t i = 0; i < sc::kEndingCount; ++i) {
            if (sc::kEndingNames[i] == m.ending) {
                m.index = static_cast<std::int32_t>(i);
                return true;
            }
        }
        SH_ERR("[CREDITS] no ending \"%s\" in the staff roll", m.ending.c_str());
        return false;
    }
    std::string source;
    sh::Result<sc::CreditsRollFile> file =
        sc::load_credits_roll(s_rollHost.gamedata_dir(), s_rollHost.mods_dir(), m.file, &source);
    if (!file) {
        SH_ERR("[CREDITS] %s", file.error().c_str());
        return false;
    }
    // The engine's credits read the same in every language.
    const sc::CreditsRollRows rows = sc::layout_credits_roll(
        file.value(), [](const std::string& key) { return std::string(sh::i18n::ui_text_english(key.c_str())); },
        sh::version::kText);
    if (!screen.use_lines(rows.rows, file.value().logo, file.value().music, rows.length, s_rollHost)) {
        return false;
    }
    SH_LOG("[CREDITS] %s: %zu rows over %d ticks, music %s", source.empty() ? m.file.c_str() : source.c_str(),
           rows.rows.size(), static_cast<int>(rows.length), file.value().music.c_str());
    m.index = sc::StaffRollScreen::kOwnRoll;
    s_musicStop = file.value().music_hold > 0 ? rows.length + file.value().music_hold : 0;
    s_musicFade = file.value().music_fade;
    return true;
}

}  // namespace

extern "C" {

int StaffRoll_MenuStart(const char* ending, const char* file) {
    s_menuStart = {};
    s_musicStop = 0;
    s_musicClockOwn = false;
    s_menuStart.ending = ending != nullptr ? ending : "";
    s_menuStart.file = file != nullptr ? file : "";
    if (s_menuStart.ending.empty() == s_menuStart.file.empty()) {
        return 0;
    }
    s_menuStart.step = 0;
    return 1;
}

int StaffRoll_MenuStep(void) {
    MenuRoll& m = s_menuStart;
    sc::StaffRollScreen& screen = sc::staff_roll_screen();
    switch (m.step) {
        case 0:
            GameFs_StfRollBinLoad();
            m.step = 1;
            return 0;
        case 1:
            if (sh::loader::queue_length() != 0) {
                return 0;
            }
            if (!prepare_menu_roll(m)) {
                m.step = -1;
                screen.use_game_lines();
                return -1;
            }
            s_menuRoll = true;
            screen.start_flat(m.index, s_rollHost);
            m.step = screen.ending_music(m.index) >= 0 ? 2 : 3;
            SH_LOG("[CREDITS] roll %s from the title, music %s (sound %d)", m.file.empty() ? m.ending.c_str() : m.file.c_str(),
                   screen.ending_music_name(m.index).c_str(), static_cast<int>(screen.ending_music(m.index)));
            return 0;
        case 2:
            if (!screen.music_started(s_rollHost) && ++m.waited < kMusicWaitFrames) {
                return 0;
            }
            if (m.waited >= kMusicWaitFrames) {
                SH_ERR("[CREDITS] the roll's music did not start; the roll goes on without it");
            }
            m.step = 3;
            [[fallthrough]];
        case 3:
            // From the title the lines start with the music, no ending scene before them: the first line rises from
            // the bottom once the roll has faded in.
            sc::staff_roll_clock() = -kMenuRollLead;
            s_musicClockOwn = true;
            m.step = 4;
            [[fallthrough]];
        case 4:
            if (!screen.finish(s_rollHost)) {
                return 0;
            }
            m.step = -1;
            return 1;
        default:
            return -1;
    }
}

}  // extern "C"
