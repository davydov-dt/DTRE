#pragma once

// A Trainz mapfile_<bx>_<by>.obs: the route's placed objects, one record
// per object. A record is u32 uid, 4-byte tag, u32 content id, u32 packed
// user/version, u32 payload size, payload. Scenery records ("sbom") carry
// the placement block directly; other object classes (signals "bOgs", track
// side objects, switches "bOnj",...) put a 10-byte wrapper, optionally a
// saved-property ACS$ chump, before the same block. The placement block is
// marker 1, i16 board x, i16 board y, then f32 x (board-local, south), y
// (east), z (height), rotation in degrees.

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/trainz/kuid.hpp>

namespace openrts::trainz {

struct ObsObject {
    std::uint32_t uid = 0;
    Kuid kuid;
    std::array<char, 4> tag{}; // the record's class tag, e.g. "sbom", "bOgs"
    std::int32_t board_x = 0;  // the board the placement block names
    std::int32_t board_y = 0;
    float x = 0.0f; // board-local metres: +X south
    float y = 0.0f; // +Y east
    float z = 0.0f; // height
    float rotation = 0.0f; // degrees
    [[nodiscard]] bool is_signal() const noexcept { return tag[0] == 'b' && tag[1] == 'O' && tag[2] == 'g' && tag[3] == 's'; }
};

struct ObsParseResult {
    std::vector<ObsObject> objects;
    std::string warning;
};

[[nodiscard]] ObsParseResult parse_obs(std::string_view bytes);

} // namespace openrts::trainz
