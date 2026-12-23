#include <openrts/trainz/texture.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace openrts::trainz {

namespace {

std::uint32_t le32(const char* data) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(data[0])) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(data[1])) << 8 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(data[2])) << 16 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(data[3])) << 24;
}

std::uint16_t le16(const char* data) {
    return static_cast<std::uint16_t>(static_cast<unsigned char>(data[0]) |
                                      static_cast<unsigned short>(static_cast<unsigned char>(data[1])) << 8);
}

struct Rgba {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;
};

Rgba expand565(const std::uint16_t value) {
    const auto r5 = static_cast<std::uint8_t>((value >> 11) & 31);
    const auto g6 = static_cast<std::uint8_t>((value >> 5) & 63);
    const auto b5 = static_cast<std::uint8_t>(value & 31);
    return {static_cast<std::uint8_t>((r5 << 3) | (r5 >> 2)), static_cast<std::uint8_t>((g6 << 2) | (g6 >> 4)),
            static_cast<std::uint8_t>((b5 << 3) | (b5 >> 2)), 255};
}

void decode_color_block(const char* block, const bool allow_transparent, Rgba pixels[16]) {
    const auto c0 = le16(block);
    const auto c1 = le16(block + 2);
    Rgba palette[4];
    palette[0] = expand565(c0);
    palette[1] = expand565(c1);
    if (!allow_transparent || c0 > c1) {
        palette[2] = {static_cast<std::uint8_t>((2 * palette[0].r + palette[1].r) / 3),
                      static_cast<std::uint8_t>((2 * palette[0].g + palette[1].g) / 3),
                      static_cast<std::uint8_t>((2 * palette[0].b + palette[1].b) / 3), 255};
        palette[3] = {static_cast<std::uint8_t>((palette[0].r + 2 * palette[1].r) / 3),
                      static_cast<std::uint8_t>((palette[0].g + 2 * palette[1].g) / 3),
                      static_cast<std::uint8_t>((palette[0].b + 2 * palette[1].b) / 3), 255};
    } else {
        palette[2] = {static_cast<std::uint8_t>((palette[0].r + palette[1].r) / 2),
                      static_cast<std::uint8_t>((palette[0].g + palette[1].g) / 2),
                      static_cast<std::uint8_t>((palette[0].b + palette[1].b) / 2), 255};
        palette[3] = {0, 0, 0, 0};
    }
    const auto bits = le32(block + 4);
    for (int i = 0; i < 16; ++i) pixels[i] = palette[(bits >> (2 * i)) & 3];
}

void decode_dxt(const char* data, const std::uint32_t width, const std::uint32_t height, const bool dxt1, const bool dxt3,
                const bool dxt5, std::vector<std::uint8_t>& rgba) {
    rgba.assign(static_cast<std::size_t>(width) * height * 4, 0);
    const std::size_t block_size = dxt1 ? 8 : 16;
    const std::uint32_t blocks_x = (width + 3) / 4;
    const std::uint32_t blocks_y = (height + 3) / 4;
    std::array<std::uint8_t, 256> alpha_ramp{};
    for (std::uint32_t by = 0; by < blocks_y; ++by) {
        for (std::uint32_t bx = 0; bx < blocks_x; ++bx) {
            const char* block = data + (static_cast<std::size_t>(by) * blocks_x + bx) * block_size;
            Rgba pixels[16]{};
            if (dxt1) {
                decode_color_block(block, true, pixels);
            } else {
                if (dxt3) {
                    decode_color_block(block + 8, false, pixels);
                    for (int p = 0; p < 16; ++p) {
                        const auto byte = static_cast<unsigned char>(block[p / 2]);
                        const auto nibble = static_cast<unsigned>(p % 2 == 0 ? (byte & 0x0f) : (byte >> 4));
                        pixels[p].a = static_cast<std::uint8_t>(nibble * 17);
                    }
                } else if (dxt5) {
                    decode_color_block(block + 8, false, pixels);
                    const auto a0 = static_cast<unsigned char>(block[0]);
                    const auto a1 = static_cast<unsigned char>(block[1]);
                    alpha_ramp[0] = a0;
                    alpha_ramp[1] = a1;
                    if (a0 > a1) {
                        for (int i = 1; i <= 6; ++i)
                            alpha_ramp[static_cast<std::size_t>(i + 1)] =
                                static_cast<std::uint8_t>(((7 - i) * a0 + i * a1) / 7);
                    } else {
                        for (int i = 1; i <= 4; ++i)
                            alpha_ramp[static_cast<std::size_t>(i + 1)] =
                                static_cast<std::uint8_t>(((5 - i) * a0 + i * a1) / 5);
                        alpha_ramp[6] = 0;
                        alpha_ramp[7] = 255;
                    }
                    std::uint64_t bits = 0;
                    for (int i = 0; i < 6; ++i) bits |= static_cast<std::uint64_t>(static_cast<unsigned char>(block[2 + i])) << (8 * i);
                    for (int p = 0; p < 16; ++p)
                        pixels[p].a = alpha_ramp[static_cast<std::size_t>((bits >> (3 * p)) & 7)];
                }
            }
            for (int py = 0; py < 4; ++py) {
                const std::uint32_t y = by * 4 + static_cast<std::uint32_t>(py);
                if (y >= height) continue;
                for (int px = 0; px < 4; ++px) {
                    const std::uint32_t x = bx * 4 + static_cast<std::uint32_t>(px);
                    if (x >= width) continue;
                    const auto& pixel = pixels[py * 4 + px];
                    const auto at = (static_cast<std::size_t>(y) * width + x) * 4;
                    rgba[at] = pixel.r;
                    rgba[at + 1] = pixel.g;
                    rgba[at + 2] = pixel.b;
                    rgba[at + 3] = pixel.a;
                }
            }
        }
    }
}

} // namespace

DecodedTrainzTexture decode_trainz_texture(const std::string_view bytes) {
    DecodedTrainzTexture out;
    if (bytes.size() < 32 || bytes.substr(0, 4) != "FT2E") {
        out.error = "not an FT2E texture";
        return out;
    }
    const auto width = le32(bytes.data() + 8);
    const auto height = le32(bytes.data() + 12);
    const auto mip_skip = static_cast<unsigned char>(bytes[16]);
    const auto mip_count = static_cast<unsigned char>(bytes[17]);
    (void)mip_skip;
    const auto texture_count = static_cast<unsigned char>(bytes[20]);
    const std::string format(bytes.substr(24, 4));
    if (width == 0 || height == 0 || width > 16384 || height > 16384 || mip_count == 0 || texture_count == 0) {
        out.error = "FT2E header has invalid dimensions or mip count";
        return out;
    }
    std::uint64_t table_entries = static_cast<std::uint64_t>(mip_count) * texture_count;
    std::uint64_t header_end = 32 + table_entries * 4;
    if (header_end > bytes.size()) {
        out.error = "FT2E mip table is truncated";
        return out;
    }
    std::vector<std::uint32_t> mip_sizes(static_cast<std::size_t>(table_entries));
    std::uint64_t data_bytes = 0;
    for (std::size_t i = 0; i < mip_sizes.size(); ++i) {
        mip_sizes[i] = le32(bytes.data() + 32 + i * 4);
        data_bytes += mip_sizes[i];
    }
    if (header_end + data_bytes > bytes.size()) {
        out.error = "FT2E mip data runs past the file";
        return out;
    }
    // Data is stored smallest mip first, mip 0 last (per texture).
    std::uint64_t tail_of_mip0 = 0;
    for (std::size_t t = 0; t < texture_count; ++t) tail_of_mip0 += mip_sizes[t];
    const std::uint64_t mip0_offset = header_end + data_bytes - tail_of_mip0;
    const std::uint64_t mip0_size = mip_sizes[0];
    const char* data = bytes.data() + mip0_offset;
    const auto expected_blocks = ((static_cast<std::uint64_t>(width) + 3) / 4) * ((static_cast<std::uint64_t>(height) + 3) / 4);
    if (format == "1txd" || format == "3txd" || format == "5txd") {
        const std::size_t block_size = format == "1txd" ? 8 : 16;
        if (mip0_size < expected_blocks * block_size) {
            out.error = "FT2E DXT mip is smaller than its dimensions";
            return out;
        }
        decode_dxt(data, width, height, format == "1txd", format == "3txd", format == "5txd", out.rgba);
    } else if (format == "abgr") {
        if (mip0_size < static_cast<std::uint64_t>(width) * height * 4) {
            out.error = "FT2E raw mip is smaller than its dimensions";
            return out;
        }
        out.rgba.resize(static_cast<std::size_t>(width) * height * 4);
        for (std::size_t i = 0; i < static_cast<std::size_t>(width) * height; ++i) {
            out.rgba[i * 4] = static_cast<std::uint8_t>(data[i * 4 + 3]);
            out.rgba[i * 4 + 1] = static_cast<std::uint8_t>(data[i * 4 + 2]);
            out.rgba[i * 4 + 2] = static_cast<std::uint8_t>(data[i * 4 + 1]);
            out.rgba[i * 4 + 3] = static_cast<std::uint8_t>(data[i * 4]);
        }
    } else {
        out.error = "unsupported FT2E texture format '" + format + "'";
        return out;
    }
    out.width = width;
    out.height = height;
    out.ok = true;
    return out;
}

} // namespace openrts::trainz
