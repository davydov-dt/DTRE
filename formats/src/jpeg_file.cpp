// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/png_file.hpp>

// JPEG only, from memory, no file I/O: PNG, BMP and TGA keep openRTS's own
// readers (png_file.cpp, bmp_tga.cpp).
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <stb_image.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <cstring>
#include <limits>

namespace openrts::formats {

PngDecodeResult decode_jpeg(const std::string_view bytes) {
    PngDecodeResult result;
    if (bytes.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        result.error = "the JPEG is too large";
        return result;
    }
    int width = 0, height = 0, channels = 0;
    auto* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()), &width, &height, &channels, 4);
    if (!pixels) {
        const char* why = stbi_failure_reason();
        result.error = std::string("the JPEG cannot be decoded") + (why ? std::string(": ") + why : std::string());
        return result;
    }
    PngImage image;
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    image.pixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u);
    std::memcpy(image.pixels.data(), pixels, image.pixels.size());
    stbi_image_free(pixels);
    result.image = std::move(image);
    return result;
}

} // namespace openrts::formats
