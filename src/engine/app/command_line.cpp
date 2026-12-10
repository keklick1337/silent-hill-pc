// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/app/command_line.h"

#include <string_view>

namespace sh::app {

namespace {

// The options that take a value, and where it goes.
struct ValueOption {
    std::string_view name;
    std::optional<std::string> CommandLine::* field;
};

constexpr ValueOption kValueOptions[] = {
    {"--data-dir", &CommandLine::data_dir},         {"--image", &CommandLine::image},
    {"--renderer", &CommandLine::renderer},         {"--console-script", &CommandLine::command_file},
    {"--setup-script", &CommandLine::setup_script}, {"--import-script", &CommandLine::import_script},
    {"--command-inbox", &CommandLine::command_inbox},
};

struct SwitchOption {
    std::string_view name;
    bool CommandLine::* field;
};

constexpr SwitchOption kSwitches[] = {
    {"--reimport", &CommandLine::reimport},
    {"--quit-after-import", &CommandLine::quit_after_import},
    {"--dialogs-to-console", &CommandLine::dialogs_to_console},
    {"--skip-title", &CommandLine::skip_to_game},
    {"--setup", &CommandLine::setup},
};

}  // namespace

CommandLine parse_command_line(int argc, const char* const* argv) {
    CommandLine line;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        std::optional<std::string_view> inline_value;
        if (const std::size_t eq = arg.find('='); arg.starts_with("--") && eq != std::string_view::npos) {
            inline_value = arg.substr(eq + 1);
            arg = arg.substr(0, eq);
        }

        bool taken = false;
        for (const ValueOption& option : kValueOptions) {
            if (arg != option.name) continue;
            taken = true;
            // The value is the rest of "--name=value", or the next word whatever it looks like.
            if (inline_value) {
                line.*option.field = std::string(*inline_value);
            } else if (i + 1 < argc) {
                line.*option.field = argv[++i];
            }
        }
        for (const SwitchOption& option : kSwitches) {
            if (arg == option.name && !inline_value) {
                line.*option.field = true;
                taken = true;
            }
        }
        if (taken) continue;

        if (arg == "--install-desktop") {
            line.action = CommandLine::Action::InstallDesktop;
        } else if (arg == "--uninstall-desktop") {
            line.action = CommandLine::Action::UninstallDesktop;
        } else if (arg == "--version") {
            line.action = CommandLine::Action::ShowVersion;
            break;
        } else if (arg == "-h" || arg == "--help") {
            line.action = CommandLine::Action::ShowHelp;
            break;
        } else {
            line.unknown.emplace_back(argv[i]);
        }
    }
    return line;
}

const char* usage_text() {
    return "usage: SilentHillPC [option...]\n"
           "\n"
           "Game data\n"
           "  --data-dir <dir>         imported game data to use instead of gamedata/ beside the program\n"
           "  --image <file>           disc image (.cue, .bin or .zip) to import when the game data is missing\n"
           "  --reimport               import the disc image again over the existing game data\n"
           "  --quit-after-import      import if needed, then exit without playing; the exit code says how it\n"
           "                           went: 0 the data is ready, 1 no image or a failed import, 2 cancelled\n"
           "\n"
           "Starting\n"
           "  --renderer <name>        gl, vulkan or sdlgpu for this run, whatever config.cfg says\n"
           "  --skip-title             go past the title straight to the map named by the config key map\n"
           "  --setup                  open the quick setup (language, renderer, graphics, display) first\n"
           "\n"
           "Automation and tests\n"
           "  --console-script <file>  run the console commands of a file, one a line (@N waits N seconds,\n"
           "                           @+N waits N sixtieths of play time)\n"
           "  --command-inbox <dir>    run console commands a tool leaves in <dir>/command.txt and write\n"
           "                           what they print to <dir>/reply.txt (tools/android/shdbg.sh)\n"
           "  --setup-script <file>    drive the quick setup from the commands of a file\n"
           "  --import-script <file>   drive the disc import screen from the commands of a file\n"
           "  --dialogs-to-console     print error dialogs to stderr instead of opening them\n"
           "\n"
           "Desktop (Linux)\n"
           "  --install-desktop        add a menu entry and icons for this user\n"
           "                           (~/.local/share/applications/silent-hill-pc.desktop), then exit\n"
           "  --uninstall-desktop      remove that entry and the icons, then exit\n"
           "\n"
           "  --version                print the engine version and exit\n"
           "  -h, --help               print this text and exit\n"
           "\n"
           "An option's value can also follow an equals sign: --renderer=vulkan.\n";
}

}  // namespace sh::app
