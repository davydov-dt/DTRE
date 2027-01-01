// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/bmp_tga.hpp>
#include <openrts/core/core.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace openrts::formats {
namespace {

[[nodiscard]] std::uint32_t u16(const std::string_view b, const std::size_t at) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(b[at]) | (static_cast<unsigned char>(b[at + 1]) << 8));
}

[[nodiscard]] std::uint32_t u32(const std::string_view b, const std::size_t at) {
    return u16(b, at) | (u16(b, at + 2) << 16);
}

[[nodiscard]] std::uint8_t byte(const std::string_view b, const std::size_t at) { return static_cast<std::uint8_t>(b[at]); }

PngDecodeResult failed(std::string error) { return {.image = std::nullopt, .error = std::move(error)}; }

// The largest side read: 1 GB of pixels at most.
constexpr std::int64_t largest_side = 16384;

// A channel of a 32/16-bit BI_BITFIELDS pixel scaled to 8 bits.
[[nodiscard]] std::uint8_t channel(const std::uint32_t pixel, const std::uint32_t mask) {
    if (mask == 0) return 0;
    const int shift = std::countr_zero(mask);
    const std::uint32_t bits = std::popcount(mask);
    const std::uint32_t value = (pixel & mask) >> shift;
    if (bits >= 8) return static_cast<std::uint8_t>(value >> (bits - 8));
    const std::uint32_t top = (1u << bits) - 1u;
    return static_cast<std::uint8_t>((value * 255u + top / 2) / top);
}

} // namespace

PngDecodeResult decode_bmp(const std::string_view b) {
    if (b.size() < 26 || b[0] != 'B' || b[1] != 'M') return failed("not a BMP");
    const auto data = u32(b, 10);
    const auto header = u32(b, 14);
    // 12 bytes OS/2's first, 40 and more Windows's; OS/2's second may be cut
    // after any field from the 16th byte on, the others then 0.
    if ((header != 12 && header < 16) || 14 + std::size_t{header} > b.size()) return failed("a BMP header cut short");
    std::int64_t width{}, height{};
    std::uint32_t bits{}, compression = 0, colours = 0;
    if (header == 12) { // OS/2 BITMAPCOREHEADER
        width = static_cast<std::int16_t>(u16(b, 18));
        height = static_cast<std::int16_t>(u16(b, 20));
        bits = u16(b, 24);
    } else {
        width = static_cast<std::int32_t>(u32(b, 18));
        height = static_cast<std::int32_t>(u32(b, 22));
        bits = u16(b, 28);
        if (header >= 20) compression = u32(b, 30);
        if (header >= 36) colours = u32(b, 46);
    }
    const bool top_down = height < 0;
    height = height < 0 ? -height : height;
    if (width <= 0 || height <= 0 || width > largest_side || height > largest_side) return failed("a BMP of no size, or of one too large");
    if (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16 && bits != 24 && bits != 32) return failed("a BMP of " + std::to_string(bits) + " bits");
    if (compression != 0 && compression != 3) return failed("a compressed BMP (RLE) is not read");
    // Masks: BI_BITFIELDS's after the header (or inside a V4/V5 one).
    std::uint32_t red = 0x00FF0000u, green = 0x0000FF00u, blue = 0x000000FFu, alpha = 0xFF000000u;
    if (bits == 16) {
        red = 0x7C00u;
        green = 0x03E0u;
        blue = 0x001Fu;
        alpha = 0;
    }
    if (compression == 3 && 14 + std::size_t{header} + (header >= 52 ? 0 : 12) <= b.size()) {
        const std::size_t at = header >= 52 ? 54 : 14 + std::size_t{header};
        red = u32(b, at);
        green = u32(b, at + 4);
        blue = u32(b, at + 8);
        alpha = header >= 56 ? u32(b, 66) : 0;
    }
    // The palette (1/4/8 bits).
    std::vector<std::array<std::uint8_t, 4>> palette;
    if (bits <= 8) {
        const std::size_t entry = header == 12 ? 3 : 4;
        const std::size_t count = (std::min)(colours ? colours : 256u, 1u << bits);
        for (std::size_t i = 0, at = 14 + std::size_t{header}; i < count && at + 3 <= b.size(); ++i, at += entry)
            palette.push_back({byte(b, at + 2), byte(b, at + 1), byte(b, at), 255});
        if (palette.empty()) return failed("a BMP palette missing");
    }
    // The pixels there before their memory is taken.
    const std::size_t stride = ((static_cast<std::size_t>(width) * bits + 31) / 32) * 4;
    if (data + stride * static_cast<std::size_t>(height) > b.size()) return failed("a BMP's pixels cut short");
    PngImage image{.width = static_cast<std::uint32_t>(width), .height = static_cast<std::uint32_t>(height)};
    image.pixels.resize(static_cast<std::size_t>(width) * height * 4);
    bool any_alpha = false;
    for (std::int64_t y = 0; y < height; ++y) {
        const std::size_t row = data + stride * static_cast<std::size_t>(top_down ? y : height - 1 - y);
        auto* out = image.pixels.data() + static_cast<std::size_t>(y) * width * 4;
        for (std::int64_t x = 0; x < width; ++x, out += 4) {
            if (bits <= 8) {
                const std::size_t bit = static_cast<std::size_t>(x) * bits;
                const auto value = (byte(b, row + bit / 8) >> (8 - bits - bit % 8)) & ((1u << bits) - 1u);
                const auto& c = palette[(std::min<std::size_t>)(value, palette.size() - 1)];
                std::copy(c.begin(), c.end(), out);
            } else if (bits == 24) {
                const auto at = row + static_cast<std::size_t>(x) * 3;
                out[0] = byte(b, at + 2);
                out[1] = byte(b, at + 1);
                out[2] = byte(b, at);
                out[3] = 255;
            } else {
                const auto pixel = bits == 32 ? u32(b, row + static_cast<std::size_t>(x) * 4) : u16(b, row + static_cast<std::size_t>(x) * 2);
                out[0] = channel(pixel, red);
                out[1] = channel(pixel, green);
                out[2] = channel(pixel, blue);
                out[3] = alpha ? channel(pixel, alpha) : 255;
                any_alpha = any_alpha || out[3] != 0;
            }
        }
    }
    // A 32-bit BMP that left its fourth byte 0 everywhere is opaque.
    if (bits == 32 && alpha && !any_alpha)
        for (std::size_t i = 3; i < image.pixels.size(); i += 4) image.pixels[i] = 255;
    return {.image = std::move(image), .error = {}};
}

PngDecodeResult decode_tga(const std::string_view b) {
    if (b.size() < 18) return failed("a TGA header cut short");
    const auto id_length = byte(b, 0);
    const auto map_type = byte(b, 1);
    const auto type = byte(b, 2);
    const auto map_first = u16(b, 3), map_length = u16(b, 5);
    const auto map_bits = byte(b, 7);
    const auto width = u16(b, 12), height = u16(b, 14);
    const auto bits = byte(b, 16);
    const auto descriptor = byte(b, 17);
    const bool rle = type >= 9;
    const auto kind = rle ? type - 8 : type;
    if (kind != 1 && kind != 2 && kind != 3) return failed("a TGA of type " + std::to_string(type));
    if (width == 0 || height == 0 || width > largest_side || height > largest_side) return failed("a TGA of no size, or of one too large");
    // A palette's numbers take 8 or 16 bits, a colour (a palette's too) 8, 15, 16, 24 or 32.
    const auto colour_bits = [](const std::uint32_t n) { return n == 8 || n == 15 || n == 16 || n == 24 || n == 32; };
    if (!colour_bits(bits) || (kind == 1 && bits > 16)) return failed("a TGA of " + std::to_string(bits) + " bits");
    std::size_t at = 18 + id_length;
    std::vector<std::array<std::uint8_t, 4>> palette;
    const auto read_colour = [&](const std::size_t from, const std::uint32_t pixel_bits) -> std::array<std::uint8_t, 4> {
        if (pixel_bits == 8) return {byte(b, from), byte(b, from), byte(b, from), 255};
        if (pixel_bits == 15 || pixel_bits == 16) {
            const auto v = u16(b, from);
            const auto five = [](std::uint32_t c) { return static_cast<std::uint8_t>((c << 3) | (c >> 2)); };
            return {five((v >> 10) & 31u), five((v >> 5) & 31u), five(v & 31u),
                    static_cast<std::uint8_t>(pixel_bits == 16 && (descriptor & 15) != 0 ? ((v & 0x8000u) ? 255 : 0) : 255)};
        }
        return {byte(b, from + 2), byte(b, from + 1), byte(b, from), pixel_bits == 32 ? byte(b, from + 3) : static_cast<std::uint8_t>(255)};
    };
    if (map_type == 1) {
        const std::size_t entry = (map_bits + 7) / 8;
        if (at + entry * map_length > b.size()) return failed("a TGA palette cut short");
        // One a true-colour image brings along is stepped over.
        if (kind == 1) {
            if (!colour_bits(map_bits)) return failed("a TGA palette of " + std::to_string(map_bits) + " bits");
            palette.resize(map_first + map_length, {0, 0, 0, 255});
            for (std::size_t i = 0; i < map_length; ++i) palette[map_first + i] = read_colour(at + i * entry, map_bits);
        }
        at += entry * map_length;
    }
    if (kind == 1 && palette.empty()) return failed("a colour-mapped TGA without its map");
    const std::size_t bytes_per_pixel = (bits + 7) / 8;
    const std::size_t count = static_cast<std::size_t>(width) * height;
    // The pixels there before their memory is taken: a packet has 128 at most.
    const std::size_t left = b.size() - (std::min)(at, b.size());
    if (rle ? left / (1 + bytes_per_pixel) < (count + 127) / 128 : left / bytes_per_pixel < count) return failed("a TGA's pixels cut short");
    std::vector<std::array<std::uint8_t, 4>> pixels;
    pixels.reserve(count);
    const auto pixel_at = [&](const std::size_t from) -> std::array<std::uint8_t, 4> {
        if (kind == 1) {
            const auto index = bytes_per_pixel == 1 ? byte(b, from) : u16(b, from);
            return index < palette.size() ? palette[index] : std::array<std::uint8_t, 4>{0, 0, 0, 255};
        }
        return read_colour(from, kind == 3 ? 8 : bits);
    };
    while (pixels.size() < count) {
        if (!rle) {
            if (at + bytes_per_pixel > b.size()) return failed("a TGA's pixels cut short");
            pixels.push_back(pixel_at(at));
            at += bytes_per_pixel;
            continue;
        }
        if (at >= b.size()) return failed("a TGA's packets cut short");
        const auto head = byte(b, at++);
        const std::size_t n = (head & 0x7Fu) + 1u;
        if (head & 0x80u) {
            if (at + bytes_per_pixel > b.size()) return failed("a TGA's packets cut short");
            const auto c = pixel_at(at);
            at += bytes_per_pixel;
            for (std::size_t i = 0; i < n && pixels.size() < count; ++i) pixels.push_back(c);
        } else {
            for (std::size_t i = 0; i < n && pixels.size() < count; ++i) {
                if (at + bytes_per_pixel > b.size()) return failed("a TGA's packets cut short");
                pixels.push_back(pixel_at(at));
                at += bytes_per_pixel;
            }
        }
    }
    // Bit 5: rows from the top; else from the bottom. Bit 4: right to left.
    const bool top = (descriptor & 0x20u) != 0, right = (descriptor & 0x10u) != 0;
    PngImage image{.width = width, .height = height};
    image.pixels.resize(count * 4);
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint32_t source_row = top ? y : height - 1 - y;
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint32_t source_x = right ? width - 1 - x : x;
            const auto& c = pixels[static_cast<std::size_t>(source_row) * width + source_x];
            std::copy(c.begin(), c.end(), image.pixels.data() + (static_cast<std::size_t>(y) * width + x) * 4);
        }
    }
    return {.image = std::move(image), .error = {}};
}

PngDecodeResult decode_image_path(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return failed("cannot read " + core::path_text(file));
    const std::string bytes(std::istreambuf_iterator<char>(in), {});
    auto extension = core::path_text(file.extension());
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (extension == ".bmp") return decode_bmp(bytes);
    if (extension == ".tga") return decode_tga(bytes);
    if (extension == ".png") return decode_png(bytes);
    // By the bytes when the name says nothing known.
    if (bytes.size() > 2 && bytes[0] == 'B' && bytes[1] == 'M') return decode_bmp(bytes);
    return decode_tga(bytes);
}

} // namespace openrts::formats
