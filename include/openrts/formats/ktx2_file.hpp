#pragma once

// KTX 2.0 textures (docs/hybrid-ktx2.md): the BC block formats openRTS draws
// and uncompressed RGBA8, read into the same AceRgbaImage the ACE reader
// gives the renderer (blocks and decoded pixels, levels), and written from
// it. No Basis Universal transcoding: KTX2 files must carry GPU blocks or
// RGBA8 (supercompressionScheme 0).

#include <cstdint>
#include <string>
#include <string_view>

#include <openrts/formats/ace_file.hpp>

namespace openrts::formats {

// The KTX2 format to write. automatic keeps what the image has: its block
// levels, its BC1 levels (a DXT1 ACE), else RGBA8.
enum class Ktx2Format : std::uint8_t { automatic, rgba8, bc1, bc2, bc3, bc4, bc5, bc7 };

struct Ktx2WriteOptions {
    Ktx2Format format = Ktx2Format::automatic;
    bool srgb = false;
};

struct Ktx2EncodeResult {
    std::string bytes;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

// A KTX 2.0 file: the GPU formats BC1, BC2, BC3, BC4, BC5 and BC7 (sRGB
// variants included) and R8G8B8A8 RGBA8. Every level's size is checked; the
// pixels and mip levels are decoded for the CPU, the blocks kept for the GPU.
[[nodiscard]] AceDecodeResult decode_ktx2(std::string_view bytes);

// `image` as a KTX 2.0 file, with a full mip chain when the option asks for
// one: automatic keeps the image's own blocks/BC1 levels where they are
// complete and otherwise encodes its RGBA8 levels; the explicit formats
// encode every level from the decoded RGBA8.
[[nodiscard]] Ktx2EncodeResult encode_ktx2(const AceRgbaImage& image, const Ktx2WriteOptions& options = {});

} // namespace openrts::formats
