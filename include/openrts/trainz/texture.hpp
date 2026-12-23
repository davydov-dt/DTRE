#pragma once

// Trainz committed binary texture ("FT2E"): a header with dimensions and
// mip count, a mip size table and DXT1/DXT3/DXT5 (or raw ABGR) mip data.
// Only the largest mip of the first texture is decoded for openRTS.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::trainz {

struct DecodedTrainzTexture {
    bool ok = false;
    std::string error;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba; // 4 bytes per pixel, row major
};

[[nodiscard]] DecodedTrainzTexture decode_trainz_texture(std::string_view bytes);

} // namespace openrts::trainz
