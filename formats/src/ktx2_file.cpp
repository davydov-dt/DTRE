#include <openrts/formats/ktx2_file.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <vector>

#include <basisu_transcoder.h>
#include <openrts/formats/block_compression.hpp>

namespace openrts::formats {
namespace {

constexpr std::array<std::uint8_t, 12> identifier{0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A};
constexpr std::size_t header_size = 80;
constexpr std::size_t level_index_entry_size = 24;

// Vulkan format numbers (VkFormat) KTX 2.0 names in vkFormat.
constexpr std::uint32_t vk_r8g8b8a8_unorm = 37;
constexpr std::uint32_t vk_r8g8b8a8_srgb = 43;
constexpr std::uint32_t vk_bc1_rgb_unorm = 131;
constexpr std::uint32_t vk_bc1_rgb_srgb = 132;
constexpr std::uint32_t vk_bc1_rgba_unorm = 133;
constexpr std::uint32_t vk_bc1_rgba_srgb = 134;
constexpr std::uint32_t vk_bc2_unorm = 135;
constexpr std::uint32_t vk_bc2_srgb = 136;
constexpr std::uint32_t vk_bc3_unorm = 137;
constexpr std::uint32_t vk_bc3_srgb = 138;
constexpr std::uint32_t vk_bc4_unorm = 139;
constexpr std::uint32_t vk_bc4_srgb = 140;
constexpr std::uint32_t vk_bc5_unorm = 141;
constexpr std::uint32_t vk_bc5_srgb = 142;
constexpr std::uint32_t vk_bc7_unorm = 145;
constexpr std::uint32_t vk_bc7_srgb = 146;

std::uint32_t get_u32(const std::string_view bytes, const std::size_t at) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at]))
        | (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 1])) << 8)
        | (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 2])) << 16)
        | (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 3])) << 24);
}

std::uint64_t get_u64(const std::string_view bytes, const std::size_t at) {
    std::uint64_t value = 0;
    for (unsigned shift = 0; shift < 64; shift += 8)
        value |= static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[at + shift / 8])) << shift;
    return value;
}

void put_u16(std::string& out, const std::uint16_t value) {
    out.push_back(static_cast<char>(value & 0xFF));
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
}

void put_u32(std::string& out, const std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) out.push_back(static_cast<char>((value >> shift) & 0xFF));
}

void put_u64(std::string& out, const std::uint64_t value) {
    for (unsigned shift = 0; shift < 64; shift += 8) out.push_back(static_cast<char>((value >> shift) & 0xFF));
}

bool fits(const std::uint64_t offset, const std::uint64_t size, const std::size_t total) {
    return offset <= total && size <= total - offset;
}

std::optional<BlockFormat> block_format_of(const std::uint32_t vk) {
    switch (vk) {
    case vk_bc1_rgb_unorm:
    case vk_bc1_rgb_srgb:
    case vk_bc1_rgba_unorm:
    case vk_bc1_rgba_srgb: return BlockFormat::bc1;
    case vk_bc2_unorm:
    case vk_bc2_srgb: return BlockFormat::bc2;
    case vk_bc3_unorm:
    case vk_bc3_srgb: return BlockFormat::bc3;
    case vk_bc4_unorm:
    case vk_bc4_srgb: return BlockFormat::bc4;
    case vk_bc5_unorm:
    case vk_bc5_srgb: return BlockFormat::bc5;
    case vk_bc7_unorm:
    case vk_bc7_srgb: return BlockFormat::bc7;
    default: return std::nullopt;
    }
}

std::uint32_t vk_format_of(const BlockFormat format, const bool srgb) {
    switch (format) {
    case BlockFormat::bc1: return srgb ? vk_bc1_rgba_srgb : vk_bc1_rgba_unorm;
    case BlockFormat::bc2: return srgb ? vk_bc2_srgb : vk_bc2_unorm;
    case BlockFormat::bc3: return srgb ? vk_bc3_srgb : vk_bc3_unorm;
    case BlockFormat::bc4: return srgb ? vk_bc4_srgb : vk_bc4_unorm;
    case BlockFormat::bc5: return srgb ? vk_bc5_srgb : vk_bc5_unorm;
    case BlockFormat::bc7: return srgb ? vk_bc7_srgb : vk_bc7_unorm;
    }
    return srgb ? vk_bc7_srgb : vk_bc7_unorm;
}

std::optional<BlockFormat> block_of(const Ktx2Format format) {
    switch (format) {
    case Ktx2Format::bc1: return BlockFormat::bc1;
    case Ktx2Format::bc2: return BlockFormat::bc2;
    case Ktx2Format::bc3: return BlockFormat::bc3;
    case Ktx2Format::bc4: return BlockFormat::bc4;
    case Ktx2Format::bc5: return BlockFormat::bc5;
    case Ktx2Format::bc7: return BlockFormat::bc7;
    case Ktx2Format::rgba8:
    case Ktx2Format::automatic: break;
    }
    return std::nullopt;
}

Ktx2Format ktx2_format_of(const BlockFormat format) {
    switch (format) {
    case BlockFormat::bc1: return Ktx2Format::bc1;
    case BlockFormat::bc2: return Ktx2Format::bc2;
    case BlockFormat::bc3: return Ktx2Format::bc3;
    case BlockFormat::bc4: return Ktx2Format::bc4;
    case BlockFormat::bc5: return Ktx2Format::bc5;
    case BlockFormat::bc7: return Ktx2Format::bc7;
    }
    return Ktx2Format::bc7;
}

// The levels the image has as RGBA8: the file's when its sizes match, else
// built from level 0.
std::vector<std::vector<std::uint8_t>> rgba_levels_of(const AceRgbaImage& image) {
    std::vector<std::vector<std::uint8_t>> levels;
    if (image.width == 0 || image.height == 0 || image.pixels.size() != std::size_t{image.width} * image.height * 4) return levels;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> sizes{{image.width, image.height}};
    for (auto w = image.width, h = image.height; w > 1 || h > 1;) {
        w = (std::max)(w / 2, 1u);
        h = (std::max)(h / 2, 1u);
        sizes.push_back({w, h});
    }
    bool mips_ok = image.mips.size() + 1 >= sizes.size();
    if (mips_ok)
        for (std::size_t k = 1; k < sizes.size(); ++k) {
            if (k - 1 >= image.mips.size() || image.mips[k - 1].size() != std::size_t{sizes[k].first} * sizes[k].second * 4) {
                mips_ok = false;
                break;
            }
        }
    if (!mips_ok) {
        auto built = build_rgba_mipmaps(image.width, image.height, image.pixels);
        std::vector<std::vector<std::uint8_t>> out;
        out.push_back(image.pixels);
        for (auto& level : built) out.push_back(std::move(level));
        return out;
    }
    levels.push_back(image.pixels);
    for (const auto& level : image.mips) levels.push_back(level);
    return levels;
}

std::size_t align_up(const std::size_t value, const std::size_t alignment) { return (value + alignment - 1) / alignment * alignment; }

// A basic KTX 2.0 Data Format Descriptor: the fields are informational for
// other readers; openRTS reads the layout from vkFormat. The block is laid
// out as the specification's basic block (24 bytes plus 16 per sample).
std::string make_dfd(const std::uint32_t color_model, const std::uint32_t block_side, const std::uint32_t bytes_per_block,
                     const bool uncompressed, const bool srgb) {
    struct Sample {
        std::uint16_t bit_offset;
        std::uint8_t bit_length;
        std::uint8_t channel;
        std::uint8_t position[4];
        std::uint32_t lower;
        std::uint32_t upper;
    };
    std::vector<Sample> samples;
    if (uncompressed) {
        // KHR_DF_CHANNEL_RGBSDA_RED / GREEN / BLUE / ALPHA.
        constexpr std::uint8_t red = 1, green = 2, blue = 3, alpha = 15;
        for (int i = 0; i < 4; ++i) {
            Sample s{static_cast<std::uint16_t>(i * 8), 8, i == 0 ? red : i == 1 ? green : i == 2 ? blue : alpha, {static_cast<std::uint8_t>(i), 0, 0, 0}, 0, 255};
            samples.push_back(s);
        }
    } else {
        samples.push_back(Sample{0, 0, 0, {0, 0, 0, 0}, 0, 0});
    }
    std::string dfd;
    const std::uint32_t block_size = static_cast<std::uint32_t>(24 + 16 * samples.size());
    put_u32(dfd, static_cast<std::uint32_t>(4 + block_size)); // totalSize
    put_u32(dfd, 0);                                         // vendorId 0, descriptorType 0
    put_u16(dfd, 2);                                         // versionNumber
    put_u16(dfd, static_cast<std::uint16_t>(block_size));    // descriptorBlockSize
    dfd.push_back(static_cast<char>(color_model));
    dfd.push_back(1);                                    // colorPrimaries: BT.709
    dfd.push_back(static_cast<char>(srgb ? 2 : 1));      // transferFunction: sRGB / linear
    dfd.push_back(0);                                    // flags
    dfd.push_back(static_cast<char>(block_side > 0 ? block_side - 1 : 0)); // texelBlockDimension 0
    dfd.push_back(static_cast<char>(block_side > 0 ? block_side - 1 : 0)); // 1
    dfd.push_back(0);                                    // 2
    dfd.push_back(0);                                    // 3
    for (int i = 0; i < 8; ++i) dfd.push_back(static_cast<char>(i == 0 ? bytes_per_block : 0)); // bytesPlane
    for (const auto& s : samples) {
        put_u16(dfd, s.bit_offset);
        dfd.push_back(static_cast<char>(s.bit_length));
        dfd.push_back(static_cast<char>(s.channel));
        dfd.append(reinterpret_cast<const char*>(s.position), 4);
        put_u32(dfd, s.lower);
        put_u32(dfd, s.upper);
    }
    return dfd;
}

// Basis Universal ETC1S (BasisLZ, supercompression scheme 1, vkFormat 0):
// transcoded to RGBA8 levels, as the renderer takes them.
AceDecodeResult decode_basis_ktx2(const std::string_view bytes, const std::uint32_t width, const std::uint32_t height,
                                  const std::uint32_t levels) {
    static std::once_flag init_once;
    std::call_once(init_once, [] { basist::basisu_transcoder_init(); });
    basist::ktx2_transcoder trans;
    if (!trans.init(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) return {.error = "KTX2 Basis Universal data is invalid"};
    if (!trans.is_etc1s()) return {.error = "KTX2 Basis Universal format is not supported (only ETC1S)"};
    if (trans.get_width() != width || trans.get_height() != height || trans.get_levels() != levels)
        return {.error = "KTX2 Basis Universal dimensions differ from the header"};
    if (trans.get_faces() != 1 || trans.get_layers() > 1) return {.error = "KTX2 arrays, cubes and 3D textures are not supported"};
    if (!trans.start_transcoding()) return {.error = "KTX2 Basis Universal transcoding could not start"};
    AceRgbaImage image{.width = width, .height = height};
    std::vector<std::vector<std::uint8_t>> decoded;
    decoded.reserve(levels);
    for (std::uint32_t k = 0; k < levels; ++k) {
        const auto w = (std::max)(width >> k, 1u);
        const auto h = (std::max)(height >> k, 1u);
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4);
        if (!trans.transcode_image_level(k, 0, 0, rgba.data(), static_cast<std::uint32_t>(static_cast<std::size_t>(w) * h),
                                         basist::transcoder_texture_format::cTFRGBA32))
            return {.error = "KTX2 Basis Universal level " + std::to_string(k) + " could not be transcoded"};
        decoded.push_back(std::move(rgba));
    }
    image.pixels = std::move(decoded.front());
    if (levels > 1) {
        image.mips.assign(std::make_move_iterator(decoded.begin() + 1), std::make_move_iterator(decoded.end()));
        image.mips_from_file = true;
    } else {
        image.mips = build_rgba_mipmaps(image.width, image.height, image.pixels);
    }
    return {.image = std::move(image)};
}

} // namespace

AceDecodeResult decode_ktx2(const std::string_view bytes) {
    if (bytes.size() < header_size || std::memcmp(bytes.data(), identifier.data(), identifier.size()) != 0)
        return {.error = "not a KTX 2.0 file"};
    const auto vk = get_u32(bytes, 12);
    const auto type_size = get_u32(bytes, 16);
    const auto width = get_u32(bytes, 20);
    const auto height = get_u32(bytes, 24);
    const auto depth = get_u32(bytes, 28);
    const auto layers = get_u32(bytes, 32);
    const auto faces = get_u32(bytes, 36);
    const auto declared_levels = get_u32(bytes, 40);
    const auto supercompression = get_u32(bytes, 44);
    const auto dfd_offset = get_u32(bytes, 48);
    const auto dfd_length = get_u32(bytes, 52);
    const auto kvd_offset = get_u32(bytes, 56);
    const auto kvd_length = get_u32(bytes, 60);
    const auto sgd_offset = get_u64(bytes, 64);
    const auto sgd_length = get_u64(bytes, 72);
    (void)type_size;
    if (supercompression != 0 && supercompression != 1) return {.error = "KTX2 supercompression is not supported"};
    if (width == 0 || height == 0 || width > 16384 || height > 16384) return {.error = "KTX2 dimensions are invalid or exceed the decoder limit"};
    if (depth > 1 || layers > 1 || faces != 1) return {.error = "KTX2 arrays, cubes and 3D textures are not supported"};
    if (dfd_length != 0 && !fits(dfd_offset, dfd_length, bytes.size())) return {.error = "KTX2 DFD is out of the file"};
    if (kvd_length != 0 && !fits(kvd_offset, kvd_length, bytes.size())) return {.error = "KTX2 key/value data is out of the file"};
    if (sgd_length != 0 && !fits(sgd_offset, sgd_length, bytes.size())) return {.error = "KTX2 supercompression data is out of the file"};
    const auto levels = declared_levels == 0 ? 1u : declared_levels;
    if (levels > 32) return {.error = "KTX2 has too many mip levels"};
    if (vk == 0) {
        if (supercompression != 1) return {.error = "KTX2 Basis Universal format is not supported (only BasisLZ ETC1S)"};
        return decode_basis_ktx2(bytes, width, height, levels);
    }
    if (supercompression != 0) return {.error = "KTX2 supercompression is not supported"};
    if (!fits(header_size, std::uint64_t{levels} * level_index_entry_size, bytes.size())) return {.error = "KTX2 level index is out of the file"};

    bool rgba8 = false;
    std::optional<BlockFormat> block;
    if (vk == vk_r8g8b8a8_unorm || vk == vk_r8g8b8a8_srgb) rgba8 = true;
    else if (const auto found = block_format_of(vk)) block = *found;
    else return {.error = "KTX2 format " + std::to_string(vk) + " is not supported"};

    std::vector<std::string_view> data_levels;
    data_levels.reserve(levels);
    for (std::uint32_t k = 0; k < levels; ++k) {
        const auto at = header_size + static_cast<std::size_t>(k) * level_index_entry_size;
        const auto offset = get_u64(bytes, at);
        const auto length = get_u64(bytes, at + 8);
        const auto uncompressed = get_u64(bytes, at + 16);
        const auto w = (std::max)(width >> k, 1u);
        const auto h = (std::max)(height >> k, 1u);
        const std::size_t expected = rgba8 ? std::size_t{w} * h * 4 : level_block_bytes(*block, w, h);
        if (length < expected || uncompressed < expected || !fits(offset, length, bytes.size()))
            return {.error = "KTX2 level " + std::to_string(k) + " has the wrong size"};
        data_levels.emplace_back(bytes.data() + offset, expected);
    }

    AceRgbaImage image{.width = width, .height = height};
    std::vector<std::vector<std::uint8_t>> decoded;
    decoded.reserve(levels);
    if (rgba8) {
        for (std::uint32_t k = 0; k < levels; ++k) {
            const auto w = (std::max)(width >> k, 1u);
            const auto h = (std::max)(height >> k, 1u);
            const auto data = data_levels[k];
            decoded.emplace_back(data.begin(), data.end());
            (void)w;
            (void)h;
        }
        image.pixels = std::move(decoded.front());
        if (levels > 1) {
            image.mips.assign(std::make_move_iterator(decoded.begin() + 1), std::make_move_iterator(decoded.end()));
            image.mips_from_file = true;
        } else {
            image.mips = build_rgba_mipmaps(image.width, image.height, image.pixels);
        }
        return {.image = std::move(image)};
    }

    const auto format = *block;
    image.block_format = format;
    std::vector<std::vector<std::uint8_t>> pieces;
    pieces.reserve(levels);
    for (std::uint32_t k = 0; k < levels; ++k) {
        const auto w = (std::max)(width >> k, 1u);
        const auto h = (std::max)(height >> k, 1u);
        const auto data = data_levels[k];
        auto pixels = decode_blocks(format, w, h, reinterpret_cast<const std::uint8_t*>(data.data()), data.size());
        if (pixels.empty()) return {.error = "KTX2 level " + std::to_string(k) + " is not " + std::string(block_format_name(format)) + " blocks"};
        decoded.push_back(std::move(pixels));
        pieces.emplace_back(data.begin(), data.end());
    }
    image.pixels = std::move(decoded.front());
    if (levels > 1) {
        image.mips.assign(std::make_move_iterator(decoded.begin() + 1), std::make_move_iterator(decoded.end()));
        image.mips_from_file = true;
        if (format == BlockFormat::bc1) image.bc1 = std::move(pieces);
        else image.blocks = std::move(pieces);
    } else {
        // A single level: the renderer makes the chain from the decoded pixels.
        image.mips = build_rgba_mipmaps(image.width, image.height, image.pixels);
    }
    return {.image = std::move(image)};
}

Ktx2EncodeResult encode_ktx2(const AceRgbaImage& image, const Ktx2WriteOptions& options) {
    auto levels_rgba = rgba_levels_of(image);
    if (levels_rgba.empty()) return {.error = "the image has no RGBA8 pixels to write"};

    Ktx2Format wanted = options.format;
    const bool automatic = wanted == Ktx2Format::automatic;
    if (automatic) {
        if (!image.blocks.empty()) wanted = ktx2_format_of(image.block_format);
        else if (!image.bc1.empty()) wanted = Ktx2Format::bc1;
        else wanted = Ktx2Format::rgba8;
    }
    const auto block = block_of(wanted);
    if (wanted != Ktx2Format::rgba8 && !block) return {.error = "unknown KTX2 format"};

    // One level's bytes, level 0 first, down to 1 x 1.
    std::vector<std::vector<std::uint8_t>> level_data;
    std::uint32_t width = image.width, height = image.height;
    if (wanted == Ktx2Format::rgba8) {
        level_data = std::move(levels_rgba);
    } else {
        const auto format = *block;
        const auto encode_level = [&](const std::size_t k) {
            const auto w = (std::max)(width >> k, 1u);
            const auto h = (std::max)(height >> k, 1u);
            return encode_blocks(format, w, h, levels_rgba[k].data(), 0);
        };
        const auto source_blocks = format == image.block_format && !image.blocks.empty()
                                       ? &image.blocks
                                       : format == BlockFormat::bc1 && !image.bc1.empty() ? &image.bc1 : nullptr;
        for (std::size_t k = 0; k < levels_rgba.size(); ++k) {
            const auto w = (std::max)(width >> k, 1u);
            const auto h = (std::max)(height >> k, 1u);
            const auto expected = level_block_bytes(format, w, h);
            if (source_blocks && k < source_blocks->size() && (*source_blocks)[k].size() == expected) {
                level_data.push_back((*source_blocks)[k]);
                continue;
            }
            if (source_blocks && automatic) {
                // Keep the source's blocks where it has them; encode the small
                // levels it did not (an ACE's DXT1 chain stops at 4 x 4).
                level_data.push_back(encode_level(k));
                continue;
            }
            if (source_blocks && !automatic && wanted != Ktx2Format::rgba8) {
                // Explicitly asked for this format: the source's blocks are
                // already it (keep them), otherwise encode below.
                if (k < source_blocks->size() && (*source_blocks)[k].size() == expected) {
                    level_data.push_back((*source_blocks)[k]);
                    continue;
                }
            }
            level_data.push_back(encode_level(k));
        }
    }

    const std::uint32_t vk = wanted == Ktx2Format::rgba8 ? (options.srgb ? vk_r8g8b8a8_srgb : vk_r8g8b8a8_unorm)
                                                         : vk_format_of(*block, options.srgb);
    const std::uint32_t block_side = wanted == Ktx2Format::rgba8 ? 0u : 4u;
    const std::uint32_t bytes_per_block = wanted == Ktx2Format::rgba8 ? 16u : block_bytes(*block);
    // DFD colorModel: RGBSDA 1; BC1A 128, BC2 129, BC3 130, BC4 131, BC5 132, BC7 134.
    std::uint32_t color_model = 1;
    switch (wanted) {
    case Ktx2Format::bc1: color_model = 128; break;
    case Ktx2Format::bc2: color_model = 129; break;
    case Ktx2Format::bc3: color_model = 130; break;
    case Ktx2Format::bc4: color_model = 131; break;
    case Ktx2Format::bc5: color_model = 132; break;
    case Ktx2Format::bc7: color_model = 134; break;
    default: break;
    }
    const auto dfd = make_dfd(color_model, block_side, bytes_per_block, wanted == Ktx2Format::rgba8, options.srgb);

    const std::size_t count = level_data.size();
    const std::size_t dfd_offset = header_size + count * level_index_entry_size;
    const std::size_t dfd_length = dfd.size();
    std::size_t cursor = align_up(dfd_offset + dfd_length, 16);
    std::vector<std::size_t> offsets;
    offsets.reserve(count);
    for (const auto& level : level_data) {
        offsets.push_back(cursor);
        cursor = align_up(cursor + level.size(), 16);
    }
    std::string out;
    out.reserve(cursor);
    out.append(reinterpret_cast<const char*>(identifier.data()), identifier.size());
    put_u32(out, vk);
    put_u32(out, 1); // typeSize
    put_u32(out, width);
    put_u32(out, height);
    put_u32(out, 0); // pixelDepth
    put_u32(out, 0); // layerCount: not an array
    put_u32(out, 1); // faceCount
    put_u32(out, static_cast<std::uint32_t>(count));
    put_u32(out, 0); // supercompressionScheme
    put_u32(out, static_cast<std::uint32_t>(dfd_offset));
    put_u32(out, static_cast<std::uint32_t>(dfd_length));
    put_u32(out, 0); // kvdByteOffset
    put_u32(out, 0); // kvdByteLength
    put_u64(out, 0); // sgdByteOffset
    put_u64(out, 0); // sgdByteLength
    for (std::size_t k = 0; k < count; ++k) {
        put_u64(out, offsets[k]);
        put_u64(out, level_data[k].size());
        put_u64(out, level_data[k].size());
    }
    out += dfd;
    for (std::size_t k = 0; k < count; ++k) {
        if (out.size() < offsets[k]) out.resize(offsets[k], '\0');
        out += std::string(reinterpret_cast<const char*>(level_data[k].data()), level_data[k].size());
    }
    return {.bytes = std::move(out)};
}

} // namespace openrts::formats
