// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "textures.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstdint>
#include <cmath>
#include <fstream>

#include <openrts/formats/block_compression.hpp>
#include <openrts/formats/bmp_tga.hpp>

#include "msts_text.hpp"

namespace openrts::zds {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::uint32_t nearest_power_of_two(const std::uint32_t n) {
    const auto low = std::bit_floor(n);
    const auto high = low << 1;
    return n - low <= high - n ? low : high;
}

// Bilinear, texel centres on texel centres.
[[nodiscard]] std::vector<std::uint8_t> scaled(const std::vector<std::uint8_t>& rgba, const std::uint32_t w, const std::uint32_t h,
                                               const std::uint32_t to_w, const std::uint32_t to_h) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(to_w) * to_h * 4);
    for (std::uint32_t y = 0; y < to_h; ++y) {
        const double sy = std::clamp((y + 0.5) * h / to_h - 0.5, 0.0, h - 1.0);
        const auto y0 = static_cast<std::uint32_t>(sy);
        const auto y1 = (std::min)(y0 + 1, h - 1);
        const double fy = sy - y0;
        for (std::uint32_t x = 0; x < to_w; ++x) {
            const double sx = std::clamp((x + 0.5) * w / to_w - 0.5, 0.0, w - 1.0);
            const auto x0 = static_cast<std::uint32_t>(sx);
            const auto x1 = (std::min)(x0 + 1, w - 1);
            const double fx = sx - x0;
            for (int c = 0; c < 4; ++c) {
                const auto at = [&](std::uint32_t px, std::uint32_t py) { return rgba[(static_cast<std::size_t>(py) * w + px) * 4 + c]; };
                const double v = (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) + (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
                out[(static_cast<std::size_t>(y) * to_w + x) * 4 + c] = static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0, 255.0)));
            }
        }
    }
    return out;
}

[[nodiscard]] TextureAlpha alpha_of(const std::vector<std::uint8_t>& rgba, bool& translucent) {
    bool clear = false;
    std::size_t soft = 0, half = 0;
    for (std::size_t i = 3; i < rgba.size(); i += 4) {
        const auto a = rgba[i];
        if (a == 255) continue;
        clear = true;
        if (a > 8 && a < 247) ++soft;
        if (a >= 32 && a <= 223) ++half;
    }
    const std::size_t texels = rgba.size() / 4;
    // Glass: a good part of it half clear (a fifth); leaves', fences' and
    // wires' soft edges are a thin rim.
    translucent = half * 5 >= texels;
    if (!clear) return TextureAlpha::opaque;
    // A few soft texels (an edge's antialiasing) still cut out well.
    return soft * 200 <= texels ? TextureAlpha::cutout : TextureAlpha::blended;
}

// BC1's PSNR over the colour of the texels that are drawn (alpha >= 128).
[[nodiscard]] double bc1_quality(const std::vector<std::uint8_t>& rgba, const std::uint32_t w, const std::uint32_t h) {
    const auto blocks = formats::encode_blocks(formats::BlockFormat::bc1, w, h, rgba.data());
    const auto back = formats::decode_blocks(formats::BlockFormat::bc1, w, h, blocks.data(), blocks.size());
    if (back.size() != rgba.size()) return 0.0;
    double sum = 0.0;
    std::size_t n = 0;
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        if (rgba[i + 3] < 128) continue;
        for (int c = 0; c < 3; ++c) {
            const double d = static_cast<double>(rgba[i + c]) - back[i + c];
            sum += d * d;
        }
        n += 3;
    }
    if (n == 0) return 99.0;
    const double mse = sum / static_cast<double>(n);
    return mse <= 1e-9 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

} // namespace

TextureResult convert_texture(const fs::path& source, const fs::path& ace, const TextureTarget target, const double bc1_psnr) {
    TextureResult result;
    std::error_code ec;
    result.source_bytes = fs::file_size(source, ec);
    auto decoded = formats::decode_image_path(source);
    if (!decoded.ok()) {
        result.error = decoded.error;
        return result;
    }
    auto& image = *decoded.image;
    std::uint32_t w = image.width, h = image.height;
    auto rgba = std::move(image.pixels);
    const auto to_w = nearest_power_of_two(w), to_h = nearest_power_of_two(h);
    if (to_w != w || to_h != h) {
        rgba = scaled(rgba, w, h, to_w, to_h);
        w = to_w;
        h = to_h;
        result.scaled = true;
    }
    result.width = w;
    result.height = h;
    result.alpha = alpha_of(rgba, result.translucent);
    if (target == TextureTarget::rts) {
        result.format = result.alpha == TextureAlpha::blended ? formats::AceFormat::rgba : formats::AceFormat::dxt1;
    } else if (result.alpha == TextureAlpha::blended) {
        result.format = formats::AceFormat::bc7;
    } else {
        result.bc1_psnr = bc1_quality(rgba, w, h);
        result.format = result.bc1_psnr >= bc1_psnr ? formats::AceFormat::dxt1 : formats::AceFormat::bc7;
    }
    const auto encoded = formats::encode_ace(w, h, rgba, {.format = result.format, .mipmaps = true, .zlib = true});
    if (!encoded.ok()) {
        result.error = encoded.error;
        return result;
    }
    fs::create_directories(ace.parent_path(), ec);
    std::ofstream out(ace, std::ios::binary);
    note_written(ace);
    out.write(encoded.bytes.data(), static_cast<std::streamsize>(encoded.bytes.size()));
    if (!out) result.error = "cannot write " + ace.string();
    result.ace_bytes = encoded.bytes.size();
    return result;
}

bool zds_v_from_bottom(const fs::path& image) {
    std::ifstream in(image, std::ios::binary);
    unsigned char head[26]{};
    if (!in.read(reinterpret_cast<char*>(head), sizeof head)) return false;
    auto extension = image.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (extension == ".bmp") {
        // BITMAPINFOHEADER's height: positive, the rows from the bottom.
        const auto height = static_cast<std::int32_t>(static_cast<std::uint32_t>(head[22]) | static_cast<std::uint32_t>(head[23]) << 8 |
                                                      static_cast<std::uint32_t>(head[24]) << 16 | static_cast<std::uint32_t>(head[25]) << 24);
        return height > 0;
    }
    if (extension == ".tga") return (head[17] & 0x20u) != 0; // bit 5: the rows from the top
    return false;
}

} // namespace openrts::zds
