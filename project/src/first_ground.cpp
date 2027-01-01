// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/project.hpp>

#include <openrts/assets/terrain_tile.hpp>
#include <openrts/core/core.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/project/build.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

// A new project's first ground (docs/editor.md, "A new project's ground"):
// its start tile flat under a grid of metres, drawn here.

namespace openrts::project {

namespace {

namespace fs = std::filesystem;

struct Spot {
    double x = 0.0, y = 0.0;
};
using Stroke = std::vector<Spot>; // a line through its points

double distance_to(const Stroke& stroke, const Spot& at) {
    double least = 1e9;
    for (std::size_t i = 1; i < stroke.size(); ++i) {
        const auto &a = stroke[i - 1], &b = stroke[i];
        const double dx = b.x - a.x, dy = b.y - a.y, length = dx * dx + dy * dy;
        const double t = length > 0.0 ? std::clamp(((at.x - a.x) * dx + (at.y - a.y) * dy) / length, 0.0, 1.0) : 0.0;
        least = (std::min)(least, std::hypot(at.x - a.x - dx * t, at.y - a.y - dy * t));
    }
    return least;
}

Stroke arc(const Spot& middle, const double rx, const double ry, const double from, const double to) {
    Stroke out;
    constexpr int steps = 24;
    for (int i = 0; i <= steps; ++i) {
        const double angle = (from + (to - from) * i / steps) * std::numbers::pi / 180.0;
        out.push_back({middle.x + rx * std::cos(angle), middle.y - ry * std::sin(angle)});
    }
    return out;
}

// "10 m": the letters a unit high, y down.
std::vector<Stroke> ten_metres() {
    std::vector<Stroke> out;
    out.push_back({{0.05, 0.25}, {0.35, 0.0}, {0.35, 1.0}});
    out.push_back(arc({0.95, 0.5}, 0.32, 0.5, 0.0, 360.0));
    const double m = 1.75;
    out.push_back({{m, 0.35}, {m, 1.0}});
    for (const double at : {m, m + 0.4}) {
        auto arch = arc({at + 0.2, 0.6}, 0.2, 0.25, 180.0, 0.0);
        arch.push_back({at + 0.4, 1.0});
        out.push_back(std::move(arch));
    }
    return out;
}

// The picture of a repeat: squares of 10 m in two shades, lines every metre,
// thicker ones every ten, "10 m" in each square's corner.
std::string grid_picture() {
    constexpr std::uint32_t side = 512; // a terrain layer's
    constexpr double metre = side / ground_grid_repeat, square = 10.0;
    const auto label = ten_metres();
    std::vector<std::uint8_t> pixels(std::size_t{side} * side * 4);
    // How much of a pixel `distance` metres off a line `width` pixels wide it covers.
    const auto covered = [](const double distance, const double width) { return std::clamp(width * 0.5 - distance * metre + 0.5, 0.0, 1.0); };
    const auto to_line = [](const double at, const double every) { return std::abs(at - std::round(at / every) * every); };
    for (std::uint32_t row = 0; row < side; ++row)
        for (std::uint32_t column = 0; column < side; ++column) {
            const Spot at{(column + 0.5) / metre, (row + 0.5) / metre};
            const bool other = (static_cast<int>(at.x / square) + static_cast<int>(at.y / square)) % 2 != 0;
            double light = other ? 98.0 : 112.0;
            const auto over = [&](const double value, const double part) { light += (value - light) * part; };
            over(150.0, 0.6 * covered((std::min)(to_line(at.x, 1.0), to_line(at.y, 1.0)), 1.3));
            over(212.0, covered((std::min)(to_line(at.x, square), to_line(at.y, square)), 3.2));
            constexpr double tall = 1.1, inset = 0.45;
            const Spot in{(std::fmod(at.x, square) - inset) / tall, (std::fmod(at.y, square) - inset) / tall};
            if (in.x < 3.5 && in.y < 2.0)
                for (const auto& stroke : label) over(212.0, covered(distance_to(stroke, in) * tall, 2.6));
            auto* pixel = &pixels[(std::size_t{row} * side + column) * 4];
            pixel[0] = static_cast<std::uint8_t>(std::lround(light));
            pixel[1] = static_cast<std::uint8_t>(std::lround((std::min)(light + 5.0, 255.0)));
            pixel[2] = static_cast<std::uint8_t>(std::lround((std::min)(light + 11.0, 255.0)));
            pixel[3] = 255;
        }
    return formats::encode_png(side, side, pixels);
}

} // namespace

std::filesystem::path Project::ground() const {
    const auto at = drop_folders.find("ground");
    return root / core::utf8_path(at != drop_folders.end() ? at->second : "Content/Ground");
}

bool write_first_ground(Project& project, std::string& error) {
    // Where the project's materials are named from: Content/.
    const auto folder = core::path_text(project.ground().lexically_relative(project.content()));
    const auto write = [&](const fs::path& file, const std::string& bytes) {
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        if (write_file_atomically(file, bytes)) return true;
        error = core::path_text(file) + ": cannot be written";
        return false;
    };
    if (!write(project.ground() / ground_grid_picture, grid_picture())
        || !write(project.ground() / ground_grid_material, "// A grid of metres: the ground till it has a cover of its own\n{\n  format: \"openrts-material/1\",\n  base_color: \""
                                                               + std::string(ground_grid_picture) + "\",\n  roughness: 0.95,\n  metallic: 0,\n}\n"))
        return false;
    auto next = project;
    next.new_ground.material = folder + "/" + ground_grid_material;
    next.new_ground.tiling = ground_grid_repeat;
    auto tile = assets::flat_terrain_tile(project.start_tile_x, project.start_tile_z, 0.0);
    tile.layers.push_back({.material = next.new_ground.material, .tiling = static_cast<float>(ground_grid_repeat)});
    const auto sources = assets::terrain_tile_sources(tile);
    const auto name = std::to_string(tile.tile_x) + "_" + std::to_string(tile.tile_z) + ".";
    for (const auto& [file, bytes] : sources.files)
        if (!write(project.terrain() / core::utf8_path(file), bytes)) return false;
    if (!write(project.terrain() / core::utf8_path(name + "terrain.json5"), sources.description) || !save_project(next, error)) return false;
    project = std::move(next);
    return true;
}

} // namespace openrts::project
