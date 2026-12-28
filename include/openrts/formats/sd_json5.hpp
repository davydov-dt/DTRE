#pragma once

// The new-format .sd sidecar (docs/hybrid-ktx2.md): <file>.sd.json5 beside
// the old .sd, holding the shape description, the cab interior and the
// exterior details the three text parsers read. While both formats are
// read, a .sd.json5 beside a .sd wins for the loaders; the old .sd stays.

#include <optional>
#include <string>
#include <string_view>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/shape_description.hpp>

namespace openrts::formats {

inline constexpr std::string_view sd_json5_format = "openrts-shape-description/1";

struct SdJson5 {
    bool has_shape = false;
    ShapeDescription shape;
    bool has_cab = false;
    CabDescription cab;
    bool has_exterior = false;
    ExteriorDetails exterior;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

// The sidecar's text from the blocks it holds (description/cab/exterior).
[[nodiscard]] std::string encode_sd_json5(const SdJson5& data);

// Reads the JSON5 sidecar.
[[nodiscard]] SdJson5 parse_sd_json5(std::string_view text);

// The new-format sidecar of an RTS .repaint: <file>.repaint.json5.
inline constexpr std::string_view repaint_json5_format = "openrts-repaint/1";

struct RepaintJson5 {
    std::optional<Repaint> value;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return value.has_value(); }
};

[[nodiscard]] std::string encode_repaint_json5(const Repaint& repaint);
[[nodiscard]] RepaintJson5 parse_repaint_json5(std::string_view text);

} // namespace openrts::formats
