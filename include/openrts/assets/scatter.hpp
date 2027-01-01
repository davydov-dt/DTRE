// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Scattered instances (docs/vegetation.md 4, docs/editor.md stage 8): what
// the editor's scatter brush plants: trees, bushes, stones, posts. A tile's
// instances are a list (model, place, turn, size), not objects of its
// scene: tens of thousands of them fill neither the scene's file nor its
// tree, and the game draws them as it draws any placement of the tile.
//
// A project's source, Scatter/<x>_<z>.scatter.json5:
//   {
//     format: "openrts-scatter", version: 1, tile: [x, z],
//     models: ["SHAPES/pine.s", ...],
//     // id, model, x, y, z, turn[, size[, lean x, lean z]]
//     instances: [[1, 0, -12.5, 103.25, 40.75, 133, 1.08], ...],
//   }
// An instance: its number in the tile (from 1, kept while it lives: its
// placement's UiD is scatter_uid_base + id), its model (an index of
// `models`), its place in the tile's metres (x east, y up, z north; a
// centimetre), its turn about the vertical (whole degrees), its size (1:
// the model's own; a hundredth) and, where it leans with the slope, the
// ground's normal there (its x and z; a thousandth).
//
// Built into Scatter/<x>_<z>.scatter.json5.orc (a blob container, section
// SCAT: the same list as bytes). RouteContent adds a built tile's instances
// to its placements (route_content.hpp), a tile with nothing else listed
// too.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/assets/container.hpp>
#include <openrts/formats/route_world.hpp>

namespace openrts::assets {

// The placements' UiDs: above the scenes' objects' (from 1) and the track
// scene's (track/placements.hpp: from 0x40000000).
inline constexpr std::uint32_t scatter_uid_base = 0x80000000u;
inline constexpr std::uint32_t scatter_most_id = 0x7FFFFFFFu;
inline constexpr std::uint32_t scatter_version = 1;
inline constexpr std::uint32_t scatter_container_version = 1;
inline constexpr std::size_t scatter_most_models = 65535;

struct ScatterInstance {
    std::uint32_t id = 0;
    std::uint16_t model = 0;
    std::uint16_t turn = 0; // degrees, 0..359
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float size = 1.0f;
    float lean_x = 0.0f, lean_z = 0.0f;
    bool operator==(const ScatterInstance&) const = default;
};

struct ScatterTile {
    std::int32_t tile_x = 0, tile_z = 0;
    std::vector<std::string> models;
    std::vector<ScatterInstance> instances;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

// An instance's numbers as the source keeps them (a centimetre, a
// hundredth, a thousandth): what is made is rounded so, and reads back the
// same.
void round_scatter(ScatterInstance& instance) noexcept;

// "<x>_<z>.scatter.json5", and the tile of such a name (the built file's
// too, ".orc" after it); none for one spelled otherwise ("05_3"), which
// would never be looked for by its tile.
[[nodiscard]] std::string scatter_tile_name(std::int32_t tile_x, std::int32_t tile_z);
[[nodiscard]] std::optional<std::pair<std::int32_t, std::int32_t>> parse_scatter_tile_name(std::string_view name);

// A source read (`name`: its file's, for the errors and the tile: a text of
// another tile, a file copied by hand, is refused) and written: an instance a line, in the order of their
// numbers, the models no instance uses left out.
[[nodiscard]] ScatterTile parse_scatter_tile(std::string_view text, std::string_view name);
[[nodiscard]] std::string scatter_tile_text(const ScatterTile& tile);

// The built file.
[[nodiscard]] Container scatter_tile_container(const ScatterTile& tile);
[[nodiscard]] ScatterTile scatter_tile_from(const Container& container);
// The built file's bytes read (a container's).
[[nodiscard]] ScatterTile read_built_scatter_tile(std::string_view bytes);

// An instance as the game places it: a static object of its model.
[[nodiscard]] formats::WorldObjectPlacement scatter_placement(const ScatterTile& tile, const ScatterInstance& instance);
// Every instance's, added to `out`.
void add_scatter_placements(const ScatterTile& tile, std::vector<formats::WorldObjectPlacement>& out);

} // namespace openrts::assets
