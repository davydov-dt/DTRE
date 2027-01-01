// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-build: builds an openRTS project into a route (docs/editor.md, 2.3).
//
//   openrts-build <project folder> [--root <installation>] [--output <folder>]
//                 [--jobs N] [--pack]
//   openrts-build --new <project folder> --id <route id> [--name <name>]
//
// Without --output it builds into <installation>/ROUTES_OPENRTS/<id>, which
// the game mounts as ROUTES/<id>; --pack makes <id>.zip of it beside.

#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

#include <openrts/core/installation.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>

namespace {

namespace fs = std::filesystem;

fs::path to_path(const std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

// The C runtime's argv is in the ANSI code page (a Cyrillic name would be
// spoiled): the wide command line as UTF-8.
std::vector<std::string> arguments(const int argc, char** argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    int count = 0;
    if (wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 1; i < count; ++i) {
            const int length = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
            std::string text(static_cast<std::size_t>(length > 0 ? length : 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, text.data(), length, nullptr, nullptr);
            text.resize(text.empty() ? 0 : text.size() - 1);
            out.push_back(std::move(text));
        }
        LocalFree(wide);
        return out;
    }
#endif
    for (int i = 1; i < argc; ++i) out.emplace_back(argv[i]);
    return out;
}

void usage() {
    std::cout << "usage:\n"
                 "  openrts-build <project folder> [--root <installation>] [--output <folder>] [--jobs N] [--pack]\n"
                 "  openrts-build --new <project folder> --id <route id> [--name <name>]\n";
}

} // namespace

int main(int argc, char* argv[]) {
    fs::path folder, root, output, made;
    std::string id, name;
    unsigned jobs = 0;
    bool pack = false;
    const auto args = arguments(argc, argv);
    const int n = static_cast<int>(args.size());
    for (int i = 0; i < n; ++i) {
        const std::string_view a = args[i];
        const auto next = [&]() -> std::string_view { return i + 1 < n ? std::string_view(args[++i]) : std::string_view{}; };
        if (a == "--root") root = to_path(next());
        else if (a == "--output") output = to_path(next());
        else if (a == "--jobs") jobs = static_cast<unsigned>(std::stoul(std::string(next())));
        else if (a == "--pack") pack = true;
        else if (a == "--new") made = to_path(next());
        else if (a == "--id") id = std::string(next());
        else if (a == "--name") name = std::string(next());
        else if (a == "--help" || a == "-h") {
            usage();
            return 0;
        } else if (!a.empty() && a[0] != '-' && folder.empty()) folder = to_path(a);
        else {
            usage();
            return 64;
        }
    }
    std::string error;
    if (!made.empty()) {
        const auto p = openrts::project::create_project(made, name, id, error);
        // Its route described from the start, as the editor's "New project"
        // does (the route scene is where its name and start are edited).
        if (!p || !openrts::project::write_route_scene(*p, error)) {
            std::cerr << "error: " << error << "\n";
            return 1;
        }
        std::cout << "project " << p->id << " made in " << utf8(made) << "\n";
        return 0;
    }
    if (folder.empty()) {
        usage();
        return 64;
    }
    const auto project = openrts::project::load_project(folder, error);
    if (!project) {
        std::cerr << "error: " << error << "\n";
        return 1;
    }
    if (root.empty() && output.empty() && project->output.empty()) {
        if (const auto found = openrts::core::find_installation_root(fs::current_path())) root = *found;
        else if (const auto registered = openrts::core::registered_installation()) root = *registered;
    }
    openrts::project::BuildOptions options{.installation = root, .output = output, .jobs = jobs};
    std::size_t shown = 0;
    options.progress = [&](std::size_t done, std::size_t total) {
        if (done == total || done - shown >= 200) {
            shown = done;
            std::printf("\r%zu / %zu", done, total);
            std::fflush(stdout);
        }
    };
    const auto report = openrts::project::build_project(*project, options);
    std::printf("\n");
    if (!report.error.empty()) {
        std::cerr << "error: " << report.error << "\n";
        return 1;
    }
    for (const auto& s : report.sources)
        if (s.state == openrts::project::SourceState::State::failed) std::cerr << "failed: " << openrts::project::shown_name(s.source) << ": " << s.message << "\n";
    std::cout << utf8(report.output) << ": " << report.built << " built, " << report.skipped << " unchanged, " << report.failed << " failed, "
              << report.deleted.size() << " deleted\n";
    // The project's consists and cars: they go into the route all the same.
    if (report.trains.files) std::cout << "trains: " << report.trains.consists.size() << " consists, the data of " << report.trains.cars.size() << " cars\n";
    for (const auto& problem : report.trains.problems) std::cerr << "warning: " << openrts::project::train_problem_text(problem) << "\n";
    if (pack) {
        if (!openrts::project::pack_built_route(report.output, error)) {
            std::cerr << "error: " << error << "\n";
            return 1;
        }
        std::cout << utf8(report.output) << ".zip made\n";
    }
    return report.failed ? 2 : 0;
}
