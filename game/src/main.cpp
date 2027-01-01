// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts_game: the game's one window. The menu, the route setup and the
// simulation itself live in this process; openrts_viewer stays the headless
// capture and CI viewer.

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(OPENRTS_HAS_IMGUI) && defined(OPENRTS_HAS_WGPU)
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <openrts/core/core.hpp>
#include <openrts/renderer/webgpu_context.hpp>

#include "update.hpp"
#include <openrts/ui/fonts.hpp>

#include "log_console.hpp"
#include "shell.hpp"
#include "window_viewer.hpp"

namespace {

std::filesystem::path executable_folder(const char* argv0) {
#ifdef _WIN32
    wchar_t buffer[MAX_PATH * 4];
    const DWORD length = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    if (length > 0 && length < std::size(buffer)) return std::filesystem::path(buffer).parent_path();
#endif
    std::error_code error;
    return std::filesystem::absolute(argv0, error).parent_path();
}

} // namespace

int main(int argc, char* argv[]) {
#ifdef _WIN32
    // The console takes the program's UTF-8 as such (chcp 65001), the
    // game's (openrts_viewer, in this console) too: the Russian lines came
    // out in the console's code page, 866 (testers, 2026-12-04).
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    // The console's lines (F2) from the first one on.
    openrts::viewer::start_log_capture();
    const auto folder = executable_folder(argv[0]);
    // The menu's own faces (Montserrat and Onest) live beside the program.
    openrts::ui::set_font_folder(folder / "menu");
    openrts::game::GameShell shell(folder);
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    // --check-update [version]: the latest release against this build (or
    // against `version`, as if this were it), printed with what changed
    // since; --install-latest <folder>: that release laid over <folder> the
    // way the menu's window does it (no window either way).
    if (!args.empty() && (args[0] == "--check-update" || args[0] == "--install-latest")) {
        namespace update = openrts::update;
        using namespace std::chrono_literals;
        update::Updater updater;
        const bool as_version = args[0] == "--check-update" && args.size() > 1;
        updater.check(as_version ? std::string(args[1]) : std::string(openrts::core::version()));
        while (updater.busy()) std::this_thread::sleep_for(100ms);
        auto status = updater.status();
        if (!status.release) {
            std::cout << "check failed: " << status.error << ": " << status.detail << '\n';
            return 1;
        }
        const auto& release = *status.release;
        std::cout << "latest " << release.tag << " (" << release.archive_name << ", " << release.archive_size << " bytes, sha256 "
                  << (!release.sha256.empty() ? release.sha256 : release.sha256_url.empty() ? std::string("none") : "from the .sha256 file")
                  << "); this build " << openrts::core::version()
                  << (status.stage == update::Updater::Stage::available ? ": newer, offered" : ": not newer") << '\n'
                  << "summary: " << release.summary << '\n';
        for (const auto& version : release.changes) {
            std::cout << "changes " << version.tag << " - " << version.title << ": " << version.lines.size() << " lines\n";
            for (const auto& line : version.lines)
                std::cout << "  " << static_cast<int>(line.kind) << ' ' << line.text.substr(0, 100) << '\n';
        }
        if (args[0] == "--check-update") return 0;
        if (args.size() < 2) {
            std::cout << "--install-latest <folder>\n";
            return 1;
        }
        const std::filesystem::path target(std::u8string(args[1].begin(), args[1].end()));
        const auto work = std::filesystem::temp_directory_path() / "openrts_update";
        updater.install(target, work, work / "old_files.txt");
        std::uint64_t shown = 0;
        while (updater.busy()) {
            std::this_thread::sleep_for(100ms);
            status = updater.status();
            if (status.done >= shown + (8u << 20)) {
                shown = status.done;
                std::cout << "downloaded " << status.done / 1048576 << " of " << status.total / 1048576 << " MB\n";
            }
        }
        status = updater.status();
        if (status.stage != update::Updater::Stage::installed) {
            std::cout << "update failed: " << status.error << ": " << status.detail << '\n';
            return 1;
        }
        std::cout << "installed into " << openrts::core::path_text(target) << "; old files listed in " << openrts::core::path_text((work / "old_files.txt")) << '\n';
        return 0;
    }
    // --print-command: what Start and Connect would run, without a window.
    if (!args.empty() && args[0] == "--print-command") {
        std::cout << shell.summary() << '\n' << shell.command() << '\n' << shell.network_command() << '\n';
        return 0;
    }
    openrts::viewer::WindowOptions options;
    options.menu = true;
    options.title = "DTRE " + openrts::core::version_text();
    options.sound = true;
    options.msaa = 1;
    std::string play_route;
    std::string play_consist;
    bool pause_after_load = false;
    bool capture_settings = false;
    // --tab single|network|settings|controls opens that tab; --capture <file> draws
    // the menu into a file after a second and exits.
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--pause") {
            pause_after_load = true;
        } else if (args[i] == "--capture-settings") {
            capture_settings = true;
        } else if (i + 1 >= args.size()) {
            break;
        } else if (args[i] == "--tab") {
            shell.show_tab(args[++i]);
        } else if (args[i] == "--capture") {
            options.capture_path = std::string(args[++i]);
            options.capture_at = 1.0f;
            // The menu is the interface here: the capture shows it, not the
            // empty scene behind it.
            options.capture_ui = true;
        } else if (args[i] == "--capture-at") {
            options.capture_at = std::strtof(std::string(args[++i]).c_str(), nullptr);
        } else if (args[i] == "--play") {
            play_route = std::string(args[++i]);
        } else if (args[i] == "--consist") {
            play_consist = std::string(args[++i]);
            options.capture_ui = true; // the menu is all interface
        } else if (args[i] == "--backend") {
            // The graphics API for this run (auto, vulkan, dx12, opengl), as
            // the game's: a video card whose automatic choice crashes the
            // menu itself (2026-12-06, an AMD R7's OpenGL) still opens it.
            options.backend = openrts::renderer::parse_graphics_backend(args[++i]);
        }
    }
    if (capture_settings && (play_route.empty() || options.capture_path.empty())) {
        std::cerr << "--capture-settings requires --play and --capture\n";
        return 1;
    }
    if (!play_route.empty() && !shell.play(play_route, play_consist)) {
        std::cerr << "--play: no game folder is set (the menu's Settings, Game folder)\n";
        return 1;
    }
    if (pause_after_load || capture_settings) shell.pause_when_loaded(capture_settings);
    shell.apply_window_options(options);
    // A capture is a check: one sample, as before.
    if (!options.capture_path.empty()) options.msaa = 1;
    const int result = openrts::viewer::run_window_viewer(shell, options);
    return result;
}

#else
#include <openrts/simulation/simulation.hpp>

int main() {
    std::cout << "openRTS game skeleton; simulation: " << openrts::simulation::module_name() << '\n';
    return 0;
}
#endif
