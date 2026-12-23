#pragma once

// TANE/TRS19 trainzmesh ("tzMF", big-endian header, little-endian vertex
// buffers): a sequence of draw chunks, each with a vertex format string,
// vertex/index counts, vertex data, index data and a material property
// block with its texture names.

#include <string>
#include <string_view>

#include <openrts/trainz/im.hpp>

namespace openrts::trainz {

[[nodiscard]] ImModel parse_trainzmesh(std::string_view bytes);

} // namespace openrts::trainz
