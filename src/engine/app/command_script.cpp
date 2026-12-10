// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/app/command_script.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>

#include <SDL3/SDL.h>

#include "engine/console/instance.h"
#include "engine/debug/console_host.h"
#include "engine/log/sh_log.h"
#include "engine/app/loop/frame_loop.h"
#include "engine/loop/frame_view.h"
#include "engine/timing/vblank.h"


namespace sh::app {

namespace {

// Commands that may run from a presented frame outside the game loop. The window size is among them: a window
// manager resizing the window during a movie is what it stands in for.
bool runs_while_presenting(const std::string& command) {
    for (const std::string_view name : {"shot", "screenshot", "shotwin", "winsize"}) {
        if (command.size() >= name.size() && SDL_strncasecmp(command.c_str(), name.data(), name.size()) == 0 &&
            (command.size() == name.size() || command[name.size()] == ' ' || command[name.size()] == '\t')) {
            return true;
        }
    }
    return false;
}

class CommandScript {
public:
    void set_file(const std::string& file) { path_ = file; }

    void step(bool presenting) {
        if (path_.empty() || state_ == State::Done) {
            return;
        }
        if (!presenting && sh::loop::in_play()) {
            count_play_time();
        }
        if (state_ == State::NotOpened) {
            open();
            return;
        }
        const float elapsed = seconds_since_start();
        for (;;) {
            if (!have_line_ && !next_line()) {
                return;
            }
            if (!due(presenting, elapsed)) {
                return;
            }
            if (line_.command.empty()) {
                // A bare wait is over: read on.
                consumed();
                continue;
            }
            if (presenting && !runs_while_presenting(line_.command)) {
                return;
            }
            consumed();
            ShConsole_Run(line_.command.c_str());
            return;  // one command a call keeps the console's output readable
        }
    }

private:
    enum class State { NotOpened, Running, Done };

    void open() {
        file_.open(path_);
        state_ = file_ ? State::Running : State::Done;
        start_ns_ = SDL_GetTicksNS();
        if (state_ == State::Done) {
            SH_LOG_WARN(CONSOLE, "[CONSOLECMD] cannot open %s", path_.c_str());
        }
    }

    // The game's own step, summed while the player is in control. A scripted check compares runs update by
    // update, so a frame that took a longer step is told in the log.
    void count_play_time() {
        const int step = sh::loop::frame_delta();
        if (last_step_ != 0 && step != last_step_) {
            // tests/smoke/fps_ab.py counts these lines.
            SH_LOG_INFO(CONSOLE, "[CONSOLECMD] step %d -> %d at update %d", last_step_, step,
                        static_cast<int>(sh::loop::frame_ticks()));
        }
        last_step_ = step;
        play_time_ += step;
    }

    // Seconds, not frames: the boot screens and the movies present outside the game loop, slow renderers draw
    // fewer frames, and the scripts' callers stop the game at a wall-clock limit. In a replay the game's own clock.
    float seconds_since_start() {
        namespace clock = sh::timing::virtual_time;
        if (!clock::active()) {
            return static_cast<float>(static_cast<double>(SDL_GetTicksNS() - start_ns_) / 1e9);
        }
        if (virtual_start_ms_ == 0) {
            virtual_start_ms_ = clock::ticks_ms() + 1;  // never 0, which means "not taken yet"
        }
        return static_cast<float>(clock::ticks_ms() + 1 - virtual_start_ms_) / 1000.0f;
    }

    bool next_line() {
        std::string text;
        while (std::getline(file_, text)) {
            if (ScriptLine::parse(text, line_)) {
                have_line_ = true;
                return true;
            }
        }
        file_.close();
        state_ = State::Done;
        return false;
    }

    bool due(bool presenting, float elapsed) const {
        if (line_.wait != ScriptLine::Wait::PlayTime) {
            return elapsed >= line_.seconds;
        }
        // Play time (4096 units a second) advances only in the game loop's frames.
        return !presenting &&
               (play_time_ - last_run_) * 60 >= static_cast<std::int64_t>(line_.sixtieths) * 4096;
    }

    void consumed() {
        have_line_ = false;
        last_run_ = play_time_;
    }

    std::string path_;
    std::ifstream file_;
    State state_ = State::NotOpened;
    std::uint64_t start_ns_ = 0;
    std::uint32_t virtual_start_ms_ = 0;
    ScriptLine line_;
    bool have_line_ = false;
    int last_step_ = 0;
    std::int64_t play_time_ = 0;
    std::int64_t last_run_ = 0;
};

CommandScript& script() {
    static CommandScript s;
    return s;
}

// What the inbox's commands print: kept for the reply, shown in the console and logged as a typed line's is.
class InboxOutput final : public sh::console::Output {
public:
    void print(sh::console::Level, std::string_view line) override {
        lines.emplace_back(line);
        const std::string text(line);
        ConsoleHost_PushLine(text.c_str(), 0);
        SH_LOG_INFO(CONSOLE, "%s", text.c_str());
    }
    std::vector<std::string> lines;
};

class CommandInbox {
public:
    void set_dir(const std::string& dir) { dir_ = dir; }

    void step() {
        constexpr std::uint64_t kEveryMs = 200;
        if (dir_.empty()) return;
        const std::uint64_t now = SDL_GetTicks();
        if (now - last_ms_ < kEveryMs) return;
        last_ms_ = now;
        namespace fs = std::filesystem;
        std::error_code ec;
        if (!created_) {
            fs::create_directories(dir_, ec);
            created_ = true;
            SH_LOG_INFO(CONSOLE, "[INBOX] console commands from %s/command.txt", dir_.c_str());
        }
        const fs::path in = fs::path(dir_) / "command.txt";
        if (!fs::exists(in, ec)) return;
        std::string text;
        {
            std::ifstream file(in, std::ios::binary);
            std::ostringstream all;
            all << file.rdbuf();
            text = all.str();
        }
        fs::remove(in, ec);
        InboxRequest request;
        if (!parse_inbox(text, request)) {
            SH_LOG_WARN(CONSOLE, "[INBOX] command.txt without its #<id> line ignored");
            return;
        }
        InboxOutput out;
        sh::console::Output* const outer = sh::console::active_output();
        sh::console::set_active_output(&out);
        for (const std::string& command : request.commands) {
            SH_LOG_INFO(CONSOLE, "> %s", command.c_str());
            ConsoleHost_PushLine(("> " + command).c_str(), 0);
            if (!sh::console::global_registry().execute(command, out)) break;
        }
        sh::console::set_active_output(outer);
        const fs::path part = fs::path(dir_) / "reply.tmp";
        {
            std::ofstream file(part, std::ios::binary | std::ios::trunc);
            file << inbox_reply(request.id, out.lines);
        }
        fs::rename(part, fs::path(dir_) / "reply.txt", ec);
        if (ec) SH_LOG_WARN(CONSOLE, "[INBOX] cannot write the reply: %s", ec.message().c_str());
    }

private:
    std::string dir_;
    std::uint64_t last_ms_ = 0;
    bool created_ = false;
};

CommandInbox& inbox() {
    static CommandInbox i;
    return i;
}

}  // namespace

void set_command_inbox(const std::string& dir) { inbox().set_dir(dir); }

void set_command_script(const std::string& file) { script().set_file(file); }
void command_script_frame() {
    script().step(false);
    inbox().step();
}
void command_script_present() { script().step(true); }

}  // namespace sh::app
