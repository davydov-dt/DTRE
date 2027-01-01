// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// BMP and TGA images to RGBA8 (the ZDSimulator converter's textures), rows
// top to bottom as PNG's (PngImage).
//  - BMP: 1, 2, 4, 8 bits with a palette, 16 (5:5:5), 24, 32 (BI_RGB or
//    BI_BITFIELDS masks), rows bottom up or top down; no RLE. A 32-bit one
//    whose alpha is 0 everywhere is opaque (its fourth byte left unused).
//  - TGA: true colour 16 / 24 / 32, grey 8, colour-mapped 8, plain or RLE;
//    the descriptor's origin (bottom or top) honoured.
// At most 16384 texels a side; one whose pixels are not all there is an
// error before any memory is taken for them.

#include <filesystem>
#include <string_view>

#include <openrts/formats/png_file.hpp>

namespace openrts::formats {

[[nodiscard]] PngDecodeResult decode_bmp(std::string_view bytes);
[[nodiscard]] PngDecodeResult decode_tga(std::string_view bytes);
// By the file's extension (.bmp, .tga, .png).
[[nodiscard]] PngDecodeResult decode_image_path(const std::filesystem::path& file);

} // namespace openrts::formats
