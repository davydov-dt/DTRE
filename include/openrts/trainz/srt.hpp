#pragma once

// SpeedTree SRT 06.0.0 (the format TANE/TRS19 stores grown trees in): a
// header, extents, LOD profile, wind, a string table, billboards, render
// state blocks with vertex declarations (property -> offset maps), draw
// call descriptors for every LOD and the vertex/index buffers.

#include <string>
#include <string_view>

#include <openrts/trainz/im.hpp>

namespace openrts::trainz {

[[nodiscard]] ImModel parse_srt(std::string_view bytes);

} // namespace openrts::trainz
