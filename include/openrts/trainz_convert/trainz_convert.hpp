#pragma once

// A Trainz route (CDP) converted into an openRTS project: the page the tool
// (tools/trainz-convert) drives and the conversion fills in.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace openrts::trainz_convert {

struct Options {
    std::vector<std::filesystem::path> route_cdps;
    std::vector<std::filesystem::path> content_cdps;
    std::vector<std::filesystem::path> tzarcs;
    std::filesystem::path project; // the folder the project is made in
    std::string id;                // empty: from the route's name
    std::string name;              // empty: the route's own name
    std::uint32_t max_texture_size = 0; // 0: as they are
    bool terrain = true;
    bool scenery = true;
    // Files read / boards read / tiles made: done of total.
    std::function<void(std::size_t, std::size_t)> progress;
};

struct Report {
    std::vector<std::string> warnings;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }

    std::size_t route_boards = 0, route_board_failed = 0;
    std::size_t terrain_tiles = 0, ground_textures = 0;
    std::size_t assets_indexed = 0;
    std::size_t placements = 0, placements_missing = 0;
    std::size_t models_converted = 0, models_failed = 0;
    std::size_t textures_copied = 0;
    std::size_t scene_tiles = 0, scene_objects = 0;
    std::size_t track_segments = 0, track_alignments = 0, track_junctions = 0;
    std::size_t signals = 0, signal_heads = 0;
    std::size_t spline_segments = 0, spline_models = 0, spline_chains = 0;
    std::size_t service_layers = 0, service_bookmarks = 0, service_rulers = 0, service_vehicles = 0;
};

[[nodiscard]] Report convert(const Options& options);

} // namespace openrts::trainz_convert
