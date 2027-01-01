// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// ZDS's textures (BMP, TGA) as ACE files, packed as tightly as each allows:
//  - for openRTS: DXT1 (BC1, 4 bits a texel) when the image has no partly
//    clear texels and BC1 keeps it close enough (its PSNR against the image
//    at least `bc1_psnr`), else BC7 (8 bits a texel); zlib over the blocks;
//  - for RTS too (an RTS installation's ROUTES): DXT1, or plain RGBA where
//    the alpha is soft (RTS reads no BC7 or DXT5).
// Sides not a power of two are scaled to the nearest one (mipmaps, blocks).

#include <cstdint>
#include <filesystem>
#include <string>

#include <openrts/formats/ace_writer.hpp>

namespace openrts::zds {

enum class TextureTarget { openrts, rts };
enum class TextureAlpha { opaque, cutout, blended };

struct TextureResult {
    formats::AceFormat format = formats::AceFormat::dxt1;
    TextureAlpha alpha = TextureAlpha::opaque;
    std::uint32_t width{}, height{};
    bool scaled = false; // its sides were not powers of two
    bool translucent = false; // half clear over much of it (glass): blended, not cut out
    double bc1_psnr{};   // dB, when BC1 was tried
    std::uintmax_t source_bytes{}, ace_bytes{};
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

// BC1 where it keeps the image within this PSNR (the lower ones are mostly
// noisy images, gravel and leaves, where BC1's blocks show most).
inline constexpr double default_bc1_psnr = 33.0;

[[nodiscard]] TextureResult convert_texture(const std::filesystem::path& source, const std::filesystem::path& ace, TextureTarget target,
                                            double bc1_psnr = default_bc1_psnr);

// Whether a .dmd's v counts from this image's bottom. ZDS takes a BMP's
// rows as the file stores them and a TGA's the other way round: the v of a
// model textured by a BMP from the image's bottom (Kyiv-Poltava's 1track on
// track_new.bmp lies on its ballast and sleepers so, on its grass the other
// way), by a TGA (the file's rows from the bottom, as nearly all) from its
// top (park.tga's track, the Kyiv-Pas signs). A file stored the other way
// round (a TGA from the top: 3 of Kyiv-Poltava's; a BMP of a negative
// height: none seen) turns it (PROBABLE: ZDS ignores which way it is stored).
[[nodiscard]] bool zds_v_from_bottom(const std::filesystem::path& image);

} // namespace openrts::zds
