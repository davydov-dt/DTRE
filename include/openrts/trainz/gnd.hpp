#pragma once

// A Trainz v0x15 ground tile (mapfile_<bx>_<by>.gnd): a sparse slot list of
// ground texture KUIDs, then 5776 cells (76 x 76, index col * 76 + row,
// col east, row south). Each cell is a list of 3-byte layer terms (slot,
// weight, flags) ending 0xff followed by a f32 height, or the compact
// 0xfd <slot> <flags> followed by the f32 height (one layer, weight 253).

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/trainz/kuid.hpp>

namespace openrts::trainz {

struct GndLayer {
    Kuid kuid;
    bool valid = false;
};

struct GndBoard {
    std::vector<GndLayer> layers;          // by slot number
    int stride = 76;                       // stored cells a side: 76 (10 m) or 148 (5 m)
    int grid_samples = 73;                 // valid samples a side: 73 (10 m) or 145 (5 m)
    double spacing = 10.0;                 // metres between samples: 10 or 5
    std::vector<float> heights;            // stride * stride, col * stride + row
    std::vector<std::uint8_t> cell_layer;  // dominant slot number
    std::vector<std::uint8_t> cell_second; // second slot number (255 none)
    std::vector<std::uint8_t> cell_weight;
    std::vector<std::uint8_t> cell_second_weight;
    bool ok = false;
};

struct GndParseResult {
    GndBoard board;
    std::string error;
};

[[nodiscard]] GndParseResult parse_gnd(std::string_view bytes);

} // namespace openrts::trainz
