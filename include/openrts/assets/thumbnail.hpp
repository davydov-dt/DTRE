#pragma once

// Small pictures of models and images for the editor's Assets window
// (docs/editor.md 3.1), made on the processor: a model's nearest distance
// level seen from its front right and above, fitted to the square, its
// drawn textures (nearest texel) lit by a fixed light from behind the
// viewer; an image fitted, its sides kept. RGBA8, size x size, the
// background transparent.

#include <cstdint>
#include <span>
#include <vector>

#include <openrts/assets/model.hpp>

namespace openrts::assets {

// A model image's level 0 (RGBA8), or none (pixels null): drawn grey.
struct ThumbnailTexture {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    const std::uint8_t* pixels = nullptr;
};

// `images`: by Model::images' index.
[[nodiscard]] std::vector<std::uint8_t> model_thumbnail(const Model& model, std::span<const ThumbnailTexture> images, std::uint32_t size);
[[nodiscard]] std::vector<std::uint8_t> image_thumbnail(const ThumbnailTexture& image, std::uint32_t size);

} // namespace openrts::assets
