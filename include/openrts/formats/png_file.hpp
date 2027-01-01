// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// PNG to and from RGBA8 (openrts-ace: ACE textures to PNG and back). Reads
// every standard PNG: grey, grey + alpha, RGB, RGBA, a palette (with tRNS),
// bit depths 1..16 (16 taken to 8 in the RGBA), interlaced (Adam7) or not.
// A grey one's samples also kept as 16 bits (a terrain's heights,
// docs/editor.md 3.2). Writes RGBA8 or 16-bit grey, each row's filter the
// one that packs best.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::formats {

struct PngImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels; // RGBA8, rows top to bottom
    // A grey PNG's (with alpha or not) grey as 16 bits, rows top to bottom:
    // a 16-bit file's as it is, a shallower one's stretched (8 bits: v *
    // 257). Empty for colour.
    std::vector<std::uint16_t> grey16;
};

struct PngDecodeResult {
    std::optional<PngImage> image;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return image.has_value(); }
};

[[nodiscard]] PngDecodeResult decode_png(std::string_view bytes);
// A JPEG (baseline or progressive; stb_image) as RGBA8, alpha 255.
[[nodiscard]] PngDecodeResult decode_jpeg(std::string_view bytes);
[[nodiscard]] PngDecodeResult decode_png_path(const std::filesystem::path& file);
// An RGBA8 image as PNG bytes (empty when the sizes do not match the pixels).
[[nodiscard]] std::string encode_png(std::uint32_t width, std::uint32_t height, const std::vector<std::uint8_t>& rgba);
// 16-bit grey samples as a 16-bit grey PNG (empty when the sizes do not match).
[[nodiscard]] std::string encode_png_grey16(std::uint32_t width, std::uint32_t height, const std::vector<std::uint16_t>& grey);

} // namespace openrts::formats
