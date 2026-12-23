#pragma once

// A Trainz mapfile's track layout files: mapfile_<bx>_<by>.trk holds spline
// pieces (tSkt chunks) with their two vertex ids, a KUID, a flags word whose
// 0x10000 bit marks a rail track (istrack) and 0x20000 a road/other spline
// (isroad), the spline's length and its two unit tangents (board-local axes
// x south, y east, z up; the second points back toward the first), which
// define the segment as a cubic Hermite curve; mapfile_<bx>_<by>.vtx holds
// the spline vertices (xVkt chunks) in a linked list whose first id is in the
// file header and whose next id is the last word of every chunk.

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/trainz/kuid.hpp>

namespace openrts::trainz {

struct TrkSegment {
    std::uint32_t first_vertex = 0;
    std::uint32_t second_vertex = 0;
    Kuid kuid;
    std::uint32_t flags = 0;
    float length = 0.0f; // spline length, m (0: unknown)
    std::array<float, 3> tangent_first{};  // unit, forward at first_vertex
    std::array<float, 3> tangent_second{}; // unit, backward at second_vertex (toward first)
    bool has_tangents = false;
    [[nodiscard]] bool rail() const noexcept { return (flags & 0x10000u) != 0; }
    [[nodiscard]] bool road() const noexcept { return (flags & 0x20000u) != 0; }
};

struct TrkParseResult {
    std::vector<TrkSegment> segments;
    std::string error;
};

[[nodiscard]] TrkParseResult parse_trk_file(std::string_view bytes);

struct VtxVertex {
    std::uint32_t id = 0;
    std::int32_t board_x = 0; // south-positive board index (i16)
    std::int32_t board_y = 0; // east-positive board index (i16)
    float x = 0.0f;           // board-local metres, south
    float y = 0.0f;           // board-local metres, east
    float z = 0.0f;           // height
};

struct VtxParseResult {
    std::vector<VtxVertex> vertices;
    std::string error;
};

[[nodiscard]] VtxParseResult parse_vtx_file(std::string_view bytes);

} // namespace openrts::trainz
