// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Marks and lines out of .gpx and .kml files (docs/editor.md 3.4), for the
// map editor's layers of marks: GPX 1.0 and 1.1 (wpt, rte, trk with its
// segments), KML 2.x (Placemark with Point, LineString, LinearRing, Polygon,
// MultiGeometry, gx:Track; its Folder and Document; the colours of the Style
// and StyleMap of the same file) and .kmz (the first .kml in it). Nothing a
// file names is loaded: network links, pictures laid on the ground and
// icons are only counted. A document type's own entities are not expanded.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/formats/msts_geo.hpp>

namespace openrts::formats {

struct GeoMark {
    std::string name;
    std::string description; // as the file has it (KML's may be HTML)
    GeoPoint at;
    std::optional<std::uint32_t> colour; // 0xRRGGBB
    std::uint32_t folder = 0;            // GeoMarks::folders
};

struct GeoLine {
    std::string name;
    std::string description;
    std::optional<std::uint32_t> colour; // 0xRRGGBB
    std::uint32_t folder = 0;
    // Its runs of points, two or more in each: nothing is drawn between one
    // and the next (a track's segments, a polygon's outline and its holes).
    std::vector<std::vector<GeoPoint>> parts;
};

struct GeoMarks {
    std::string title;                // the document's own name
    std::vector<std::string> folders; // [0]: "", outside of any; "Stations / Posts"
    std::vector<GeoMark> marks;
    std::vector<GeoLine> lines;
    std::size_t line_points = 0;
    std::size_t bad_points = 0; // left out: no numbers, or off the globe
    // Named in the file and not loaded.
    std::size_t network_links = 0;
    std::size_t pictures = 0; // GroundOverlay, ScreenOverlay, PhotoOverlay
    std::size_t icons = 0;    // the styles' icons
};

struct GeoMarksLimits {
    std::size_t bytes = std::size_t{64} << 20; // the file's, a .kml's in a .kmz
    std::size_t points = 1'000'000;            // the marks' and the lines' together
    std::size_t depth = 100;                   // of elements in elements
};

enum class GeoMarksProblem : std::uint8_t {
    none,
    not_read,       // no such file, or it cannot be opened
    too_big,        // more than GeoMarksLimits::bytes
    encoding,       // not UTF-8, UTF-16 or windows-1251 (`detail` its name)
    not_xml,        // no element in it at all
    not_marks,      // XML of another kind (`detail` its root element)
    broken_tag,     // a tag, an attribute or a comment that never ends
    wrong_end,      // </a> where </b> was due (`detail`)
    cut_short,      // the file ends inside an element
    too_deep,       // GeoMarksLimits::depth
    too_many,       // GeoMarksLimits::points
    empty,          // no mark and no line
    only_links,     // the same, its links to the network left alone
    archive,        // a .kmz that is no archive (`detail` why)
    no_kml,         // a .kmz without a .kml
};

struct GeoMarksResult {
    std::optional<GeoMarks> marks;
    GeoMarksProblem problem = GeoMarksProblem::none;
    std::size_t line = 0; // of the file, where the problem is (0: nowhere in it)
    std::string detail;
    [[nodiscard]] bool ok() const noexcept { return marks.has_value(); }
    // In English, with the line ("line 12: ..."); "" when it was read.
    [[nodiscard]] std::string error() const;
};

[[nodiscard]] GeoMarksResult read_geo_marks(std::string_view bytes, const GeoMarksLimits& limits = {});
// The file, a .kmz by its first bytes.
[[nodiscard]] GeoMarksResult read_geo_marks_file(const std::filesystem::path& file, const GeoMarksLimits& limits = {});

} // namespace openrts::formats
