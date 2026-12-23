#pragma once

// The Jet LZSS blob a CDP's BINARY file tag holds: u32 uncompressed size,
// u8 (mode << 4) | method, payload. Port of CDPExplorer's exact decoder.

#include <optional>
#include <string>
#include <string_view>

namespace openrts::trainz {

// Nullopt with `error` when the blob is damaged or its length does not match.
[[nodiscard]] std::optional<std::string> decode_blob(std::string_view blob, std::string& error);

} // namespace openrts::trainz
