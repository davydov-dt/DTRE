// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-route-convert: an RTS route made an openRTS project (docs/editor.md, 2.5).
//
//   openrts-route-convert --root <installation> --route <name> --project <folder> [--id <id>] [--with-mods] [--native-terrain] [--build]
//
// The original is only read. --build then builds the project into
// <installation>/ROUTES_OPENRTS/<id> (shown in the game as ROUTES/<id>).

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

#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/route_convert/route_convert.hpp>

namespace {

namespace fs = std::filesystem;

fs::path to_path(const std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

// The wide command line as UTF-8 (argv is in the ANSI code page).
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

void progress_line(const char* what, const std::size_t done, const std::size_t total, std::size_t& shown) {
    if (done == total || done - shown >= 500) {
        shown = done;
        std::printf("\r%s %zu / %zu", what, done, total);
        std::fflush(stdout);
    }
}

} // namespace

int main(int argc, char* argv[]) {
    const auto args = arguments(argc, argv);
    openrts::route_convert::Options options;
    bool build = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto& a = args[i];
        const bool has_value = i + 1 < args.size();
        if (a == "--root" && has_value) options.root = to_path(args[++i]);
        else if (a == "--route" && has_value) options.route = args[++i];
        else if (a == "--project" && has_value) options.project = to_path(args[++i]);
        else if (a == "--id" && has_value) options.id = args[++i];
        else if (a == "--build") build = true;
        else if (a == "--with-mods") options.with_mods = true;
        else if (a == "--native-terrain") options.native_terrain = true;
        else {
            std::cerr << "usage: openrts-route-convert --root <installation> --route <name> --project <folder> [--id <id>] [--with-mods] [--native-terrain] [--build]\n";
            return 64;
        }
    }
    if (options.root.empty() || options.route.empty() || options.project.empty()) {
        std::cerr << "usage: openrts-route-convert --root <installation> --route <name> --project <folder> [--id <id>] [--with-mods] [--native-terrain] [--build]\n";
        return 64;
    }
    std::size_t shown = 0;
    options.progress = [&](std::size_t done, std::size_t total) { progress_line("converted", done, total, shown); };
    const auto report = openrts::route_convert::convert_route(options);
    std::printf("\n");
    for (const auto& t : report.carried_tiles) std::cerr << "carried as is: " << t << "\n";
    if (!report.ok()) {
        std::cerr << "error: " << report.error << "\n";
        return 1;
    }
    std::cout << report.tiles << " tiles (" << report.objects << " objects) made scenes, " << report.copied << " files carried"
              << (report.route_made ? ", the .trk made the route's scene" : "") << "\n";
    if (options.native_terrain) {
        for (const auto& t : report.terrain_failed) std::cerr << "terrain tile left MSTS's: " << t << "\n";
        std::cout << report.terrain_tiles << " terrain tiles made openRTS's own\n";
    }
    if (report.track_made) {
        std::cout << "track scene: " << report.track_pieces << " pieces, " << report.track_alignments << " alignments, "
                  << report.track_joints << " joints, " << report.track_free_ends << " free ends\n";
        if (report.track_signals > 0)
            std::cout << "track scene: " << report.track_signals << " signals on the track, " << report.track_signal_heads << " heads there, "
                      << report.track_signal_heads_kept << " kept as the TDB has them, " << report.track_signal_ways
                      << " with a way (their switch links)\n";
        if (report.track_units > 0)
            std::cout << "track scene: the .rtsdb's signal units: " << report.track_units << ", on a signal " << report.track_units_matched << ", named "
                      << report.track_units_named << " (on a signal " << report.track_units_named_matched << "); given to " << report.track_signal_units
                      << " signals\n";
        if (!report.track_units_error.empty()) std::cerr << "track scene: the .rtsdb: " << report.track_units_error << "\n";
        if (report.track_speed_posts > 0)
            std::cout << "track scene: " << report.track_speed_posts << " speed posts on the track, " << report.track_speed_post_items
                      << " items there, " << report.track_speed_post_items_kept << " kept as the TDB has them\n";
        if (report.track_platforms + report.track_sidings > 0)
            std::cout << "track scene: " << report.track_platforms << " platforms and " << report.track_sidings << " sidings on the track, "
                      << report.track_spans_kept << " kept as the TDB has them\n";
        if (report.track_crossings > 0)
            std::cout << "track scene: " << report.track_crossings << " level crossings on the track, " << report.track_crossing_items
                      << " items there, " << report.track_crossing_items_kept << " kept as the TDB has them\n";
        if (report.track_signal_links_not_ahead > 0)
            std::cout << "track scene: RTS's links not to a switch ahead: " << report.track_signal_links_not_ahead
                      << " (kept as RTS's while their heads stay)\n";
        if (report.track_missing_objects + report.track_unknown_shapes + report.track_off_objects + report.track_links_left > 0)
            std::cout << "track scene: TDB sections made alignments (world object missing " << report.track_missing_objects
                      << ", shape unknown " << report.track_unknown_shapes << ", off their object " << report.track_off_objects
                      << "), TDB links not joined " << report.track_links_left << "\n";
    } else if (!report.track_error.empty()) {
        std::cerr << "track scene not made: " << report.track_error << "\n";
    }
    if (!build) return 0;

    std::string error;
    const auto project = openrts::project::load_project(options.project, error);
    if (!project) {
        std::cerr << "error: " << error << "\n";
        return 1;
    }
    openrts::project::BuildOptions build_options{.installation = options.root};
    shown = 0;
    build_options.progress = [&](std::size_t done, std::size_t total) { progress_line("built", done, total, shown); };
    const auto built = openrts::project::build_project(*project, build_options);
    std::printf("\n");
    if (!built.error.empty()) {
        std::cerr << "error: " << built.error << "\n";
        return 1;
    }
    for (const auto& s : built.sources)
        if (s.state == openrts::project::SourceState::State::failed) std::cerr << "failed: " << openrts::project::shown_name(s.source) << ": " << s.message << "\n";
    std::cout << utf8(built.output) << ": " << built.built << " built, " << built.skipped << " unchanged, " << built.failed << " failed\n";
    return built.failed ? 2 : 0;
}
