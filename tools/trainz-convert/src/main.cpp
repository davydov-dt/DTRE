// openrts-trainz-convert: a Trainz route (CDP) made an openRTS project.
//
//   openrts-trainz-convert --route <route.cdp> --content <content.cdp> [--content <...>]...
//       --project <folder> [--id <id>] [--name <name>] [--max-texture-size <px>]
//       [--no-terrain] [--no-scenery] [--build] [--output <folder>]
//
// The CDPs are only read. --build then builds the project into <output>
// (default: <project>/Built).

#include <algorithm>
#include <cstdio>
#include <cstdlib>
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
#include <openrts/trainz_convert/trainz_convert.hpp>

namespace {

namespace fs = std::filesystem;

fs::path to_path(const std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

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
    if (done >= total || done - shown >= 200) {
        shown = done;
        std::printf("\r%s %zu / %zu   ", what, done, total);
        std::fflush(stdout);
    }
}

void usage() {
    std::cerr << "usage: openrts-trainz-convert --route <route.cdp> [--content <content.cdp>]... [--content-dir <folder>]\n"
                 "       [--tzarc <builtin.tzarc>]... --project <folder> [--id <id>] [--name <name>]\n"
                 "       [--max-texture-size <px>] [--no-terrain] [--no-scenery] [--build] [--output <folder>]\n";
}

} // namespace

int main(int argc, char* argv[]) {
    const auto args = arguments(argc, argv);
    openrts::trainz_convert::Options options;
    bool build = false;
    fs::path output;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto& a = args[i];
        const bool has_value = i + 1 < args.size();
        if (a == "--route" && has_value) options.route_cdps.push_back(to_path(args[++i]));
        else if (a == "--content" && has_value) options.content_cdps.push_back(to_path(args[++i]));
        else if (a == "--content-dir" && has_value) {
            const auto folder = to_path(args[++i]);
            std::vector<fs::path> found;
            std::error_code ec;
            for (const auto& entry : fs::directory_iterator(folder, ec)) {
                if (entry.is_regular_file(ec) && entry.path().extension() == ".cdp") found.push_back(entry.path());
            }
            std::sort(found.begin(), found.end());
            options.content_cdps.insert(options.content_cdps.end(), found.begin(), found.end());
        }
        else if (a == "--tzarc" && has_value) options.tzarcs.push_back(to_path(args[++i]));
        else if (a == "--project" && has_value) options.project = to_path(args[++i]);
        else if (a == "--id" && has_value) options.id = args[++i];
        else if (a == "--name" && has_value) options.name = args[++i];
        else if (a == "--output" && has_value) output = to_path(args[++i]);
        else if (a == "--max-texture-size" && has_value) {
            try {
                options.max_texture_size = static_cast<std::uint32_t>(std::stoul(args[++i]));
            } catch (...) {
                usage();
                return 64;
            }
        } else if (a == "--no-terrain") options.terrain = false;
        else if (a == "--no-scenery") options.scenery = false;
        else if (a == "--build") build = true;
        else {
            usage();
            return 64;
        }
    }
    if (options.route_cdps.empty() || options.project.empty()) {
        usage();
        return 64;
    }
    std::size_t shown = 0;
    options.progress = [&](const std::size_t done, const std::size_t total) { progress_line("read", done, total, shown); };
    const auto report = openrts::trainz_convert::convert(options);
    std::printf("\n");
    for (const auto& warning : report.warnings) std::cerr << "warning: " << warning << "\n";
    if (!report.ok()) {
        std::cerr << "error: " << report.error << "\n";
        return 1;
    }
    std::cout << report.route_boards << " boards (" << report.route_board_failed << " failed), " << report.terrain_tiles
              << " terrain tiles, " << report.ground_textures << " ground textures\n";
    std::cout << report.assets_indexed << " assets indexed, " << report.placements << " placements (" << report.placements_missing
              << " without a model), " << report.models_converted << " models (" << report.models_failed << " failed), "
              << report.textures_copied << " textures, " << report.scene_tiles << " scene tiles (" << report.scene_objects << " objects)\n";
    if (report.track_segments != 0)
        std::cout << report.track_segments << " rail segments, " << report.track_alignments << " alignments, " << report.track_junctions
                  << " junctions\n";
    if (report.signals != 0) std::cout << report.signals << " signals (" << report.signal_heads << " heads)\n";
    if (report.spline_segments != 0)
        std::cout << report.spline_segments << " non-rail spline segments, " << report.spline_models << " ribbon tile models\n";
    if (report.service_layers != 0 || report.service_bookmarks != 0 || report.service_rulers != 0 || report.service_vehicles != 0)
        std::cout << "service files: " << report.service_layers << " layers, " << report.service_bookmarks << " bookmarks, "
                  << report.service_rulers << " rulers, " << report.service_vehicles << " vehicles\n";
    if (!build) return 0;

    std::string error;
    const auto project = openrts::project::load_project(options.project, error);
    if (!project) {
        std::cerr << "error: " << error << "\n";
        return 1;
    }
    if (output.empty()) output = options.project / "Built";
    openrts::project::BuildOptions build_options;
    build_options.output = output;
    build_options.installation = project->root;
    build_options.version = "trainz-convert";
    shown = 0;
    build_options.progress = [&](const std::size_t done, const std::size_t total) { progress_line("built", done, total, shown); };
    const auto built = openrts::project::build_project(*project, build_options);
    std::printf("\n");
    if (!built.error.empty()) {
        std::cerr << "error: " << built.error << "\n";
        return 1;
    }
    std::size_t failed_shown = 0;
    for (const auto& source : built.sources) {
        if (source.state == openrts::project::SourceState::State::failed) {
            if (failed_shown++ < 40) std::cerr << "failed: " << openrts::project::shown_name(source.source) << ": " << source.message << "\n";
        }
    }
    if (built.failed > failed_shown) std::cerr << "failed: " << (built.failed - failed_shown) << " more\n";
    std::cout << utf8(built.output) << ": " << built.built << " built, " << built.skipped << " unchanged, " << built.failed
              << " failed\n";
    return built.failed ? 2 : 0;
}
