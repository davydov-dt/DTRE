// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A .gpx or .kml file's marks and lines on the route (docs/editor.md 3.4,
// "Marks and lines"): where the route is on the globe (formats/route_geo.hpp)
// gives each its place; a long piece between two points is parted before, so
// that it bends as the map does; the lines are cut at the terrain tiles'
// edges, so only those round the camera are worked on. Then the names over
// a picture without one on another. No ImGui, no GPU and no files here.

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/editor/terrain_edit.hpp>
#include <openrts/formats/geo_marks.hpp>
#include <openrts/formats/route_geo.hpp>

namespace openrts::editor {

class PlacedMarks {
public:
    PlacedMarks(std::shared_ptr<const formats::GeoMarks> file, const formats::RouteGeo& geo);

    // A line's points on one terrain tile, as the file has them, and those
    // where it crosses the tile's edges.
    struct Run {
        std::uint32_t line = 0; // GeoMarks::lines
        std::vector<RoutePoint> points;
    };
    struct Tile {
        std::vector<std::uint32_t> marks; // GeoMarks::marks
        std::vector<Run> runs;
    };

    [[nodiscard]] const formats::GeoMarks& file() const noexcept { return *file_; }
    [[nodiscard]] const formats::RouteGeo& geo() const noexcept { return geo_; }
    [[nodiscard]] const std::map<TerrainKey, Tile>& tiles() const noexcept { return tiles_; }
    // Where a mark, a line's middle point lies; nullopt off the route's map.
    [[nodiscard]] std::optional<RoutePoint> mark(std::size_t index) const;
    [[nodiscard]] std::optional<RoutePoint> line_middle(std::size_t index) const;
    // How far a line reaches, metres: its box's longer side.
    [[nodiscard]] double line_size(std::size_t index) const;
    // The file's middle: its mark or point nearest the middle of all of
    // them; and that place on the route (nullopt off its map).
    [[nodiscard]] const formats::GeoPoint& middle() const noexcept { return middle_; }
    [[nodiscard]] std::optional<RoutePoint> middle_place() const;
    // From the nearest of its tiles to the nearest of `route`'s, metres
    // (0: on the same tile or side by side); nullopt: one of them has none.
    [[nodiscard]] std::optional<double> distance(std::span<const TerrainKey> route) const;

    // A line's pieces on the world's map in Web Mercator (0..1, x east, y
    // south), of at most `map_run` points each, for the map window.
    struct MapRun {
        std::uint32_t line = 0;
        std::vector<std::array<double, 2>> points;
        std::array<double, 2> low{}, high{};
    };
    static constexpr std::size_t map_run = 128;
    [[nodiscard]] const std::vector<MapRun>& map_runs() const noexcept { return map_runs_; }
    // The marks there, as GeoMarks::marks.
    [[nodiscard]] const std::vector<std::array<double, 2>>& map_marks() const noexcept { return map_marks_; }

private:
    void put_line(std::uint32_t index);

    std::shared_ptr<const formats::GeoMarks> file_;
    formats::RouteGeo geo_;
    std::map<TerrainKey, Tile> tiles_;
    std::vector<std::optional<RoutePoint>> marks_;
    std::vector<std::optional<RoutePoint>> line_middles_;
    std::vector<double> line_sizes_;
    std::vector<MapRun> map_runs_;
    std::vector<std::array<double, 2>> map_marks_;
    std::vector<double> cuts_; // put_line's own
    formats::GeoPoint middle_;
    std::size_t parted_ = 0; // the points put between the file's
};

// A run with points between its own, none farther than `step` metres from
// the next.
[[nodiscard]] std::vector<RoutePoint> dense(std::span<const RoutePoint> points, double step);

// Names over a picture: which are shown and where, none over another.
struct NameAsk {
    float x = 0.0f, y = 0.0f; // its sign, pixels
    float width = 0.0f, height = 0.0f;
    double distance = 0.0; // the nearer ones first
    bool shown = false;    // it was shown the last time: it keeps its place against one about as near
};
struct NamePlace {
    std::size_t index = 0;    // of the asks
    float x = 0.0f, y = 0.0f; // its top left
};
// `gap` pixels beside the sign, right of it or else left; inside `low` ..
// `high`; at most `most`. The signs of the names shown are kept clear too.
[[nodiscard]] std::vector<NamePlace> place_names(std::span<const NameAsk> asks, std::array<float, 2> low, std::array<float, 2> high, float gap,
                                                 std::size_t most);

// Text without KML's HTML tags, its white space in one blank each.
[[nodiscard]] std::string plain_text(std::string_view text, std::size_t most = 400);

// "#rrggbb" and back.
[[nodiscard]] std::string colour_text(std::uint32_t colour);
[[nodiscard]] std::optional<std::uint32_t> colour_of(std::string_view text);

} // namespace openrts::editor
