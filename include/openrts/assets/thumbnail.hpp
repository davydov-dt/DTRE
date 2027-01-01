// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Small pictures of models and images for the editor's Assets window
// (docs/editor.md 3.1), made on the processor: a model's nearest distance
// level seen from its front right and above, fitted to the square, its
// drawn textures (nearest texel) lit by a fixed light from behind the
// viewer; several models as they stand together (a prefab); an image
// fitted, its sides kept. RGBA8, size x size, the background transparent.

#include <array>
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

// A model of a picture: `images` by Model::images' index; where it stands in
// the whole (MSTS's matrix: three rows, then the translation, a point a row
// vector).
struct ThumbnailModel {
    const Model* model = nullptr;
    std::span<const ThumbnailTexture> images;
    std::array<float, 12> place{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
};
// A lamp of its own (no model): a glow.
struct ThumbnailLamp {
    std::array<float, 3> position{};
    std::array<float, 3> colour{1.0f, 1.0f, 1.0f};
};

[[nodiscard]] std::vector<std::uint8_t> models_thumbnail(std::span<const ThumbnailModel> models, std::span<const ThumbnailLamp> lamps, std::uint32_t size);
[[nodiscard]] std::vector<std::uint8_t> model_thumbnail(const Model& model, std::span<const ThumbnailTexture> images, std::uint32_t size);
[[nodiscard]] std::vector<std::uint8_t> image_thumbnail(const ThumbnailTexture& image, std::uint32_t size);

} // namespace openrts::assets
