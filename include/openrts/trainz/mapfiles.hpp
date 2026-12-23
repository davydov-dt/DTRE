#pragma once

// The route's service map files beside .trk/.obs/.gnd:
// - .lyr: the route / session layers (names and flags);
// - .bmk: Surveyor bookmark cameras (board-local position and view angles);
// - .rlr: rulers (pairs of board-local endpoints, chunked per board) and the
//   index of boards that have rulers;
// - .trc: vehicles placed on the route (Trainz rolling stock records).
// The chunked files share the mapfile layout: u32 version 8, u32 kind, u32
// first id; each chunk is a 4-byte tag, two u32 values, a u32 payload length
// and a u32 value, then the payload.

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::trainz {

struct Layer {
    std::string name;
    std::uint8_t flags = 0;
};

struct LayerFile {
    std::uint32_t version = 0;
    std::vector<Layer> layers;
    std::string error;
};

[[nodiscard]] LayerFile parse_lyr_file(std::string_view bytes);

struct Bookmark {
    std::int32_t board_x = 0;
    std::int32_t board_y = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f; // board-local position (x south, y east, z up)
    std::array<float, 3> angles{};     // view angles as stored
};

struct BookmarkFile {
    std::vector<Bookmark> bookmarks;
    std::string error;
};

[[nodiscard]] BookmarkFile parse_bmk_file(std::string_view bytes);

struct Ruler {
    std::array<float, 3> start{};
    std::array<float, 3> end{};
};

struct RulerFile {
    std::vector<Ruler> rulers;
    std::string error;
};

[[nodiscard]] RulerFile parse_rlr_file(std::string_view bytes);

struct RulerIndexEntry {
    std::int32_t board_x = 0;
    std::int32_t board_y = 0;
};

struct RulerIndex {
    std::vector<RulerIndexEntry> boards;
    std::string error;
};

[[nodiscard]] RulerIndex parse_rlr_index(std::string_view bytes);

struct Vehicle {
    std::string name;
    std::string running_number;
    std::int32_t board_x = 0;
    std::int32_t board_y = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float rotation = 0.0f;
};

struct VehicleFile {
    std::vector<Vehicle> vehicles;
    std::string error;
};

[[nodiscard]] VehicleFile parse_trc_file(std::string_view bytes);

} // namespace openrts::trainz
