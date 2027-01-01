// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A material's picture for the map editor (docs/editor.md 3.1, "Materials of
// their own"), made on the processor: a ball in a studio (a soft light on
// the left, a strip on the right, a bright sky over a dark floor), and a
// model's part as it would look with the material on it, over the game's
// picture. The surface is worked out as the physically based light does
// (GGX, metallic-roughness: docs/pbr-materials.md); the studio is the same
// everywhere, so two materials can be compared.

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <openrts/assets/model.hpp>
#include <openrts/formats/material.hpp>

namespace openrts::assets {

// One of a material's maps: RGBA8, rows from the top.
struct PreviewMap {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::shared_ptr<const std::vector<std::uint8_t>> pixels;
    [[nodiscard]] explicit operator bool() const noexcept {
        return pixels && width > 0 && height > 0 && pixels->size() >= std::size_t{width} * height * 4;
    }
};
// An image as a map: made smaller until no side is over `largest`.
[[nodiscard]] PreviewMap preview_map(std::uint32_t width, std::uint32_t height, const std::vector<std::uint8_t>& rgba, std::uint32_t largest = 512);

struct PreviewMaterial {
    formats::Material values; // every number said
    PreviewMap base, orm, ao, roughness, metallic, normal, emissive, height;
    // It says nothing of a picture (no base_color): the part's own one shows,
    // on the ball a light grey.
    bool own_picture = true;
};
// A shared material (formats::whole_material) with its maps read; `load`: an
// empty map for one that cannot be.
[[nodiscard]] PreviewMaterial preview_material(const formats::MaterialPatch& material,
                                               const std::function<PreviewMap(const formats::MaterialMap& map)>& load);

// The ball, size x size, RGBA8 with straight alpha, the background clear.
[[nodiscard]] std::vector<std::uint8_t> material_ball(const PreviewMaterial& material, std::uint32_t size);

// The part (a material's number) of a model's nearest distance level a ray
// meets first, in the model's space; nullopt: it passes by.
[[nodiscard]] std::optional<std::uint32_t> part_under(const Model& model, const std::array<float, 3>& from, const std::array<float, 3>& direction);

// How a model stands in a picture.
struct PartView {
    std::array<float, 16> clip{};        // its points to clip space, a column after a column (y up, x and y within -w .. w)
    std::array<float, 9> studio{};       // its directions to the studio's (x right, y up, z towards the eye), likewise
    std::array<float, 3> eye{};          // the eye, in the model's space
    std::uint32_t width = 0, height = 0; // the whole picture's size
};
// A piece of that picture.
struct PartPicture {
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    std::vector<std::uint8_t> pixels; // RGBA8, straight alpha
};
// The parts `parts` with the material on them where the rest of the model
// does not hide them, an outline of `outline` (r, g, b) round them; `own`:
// the parts' own pictures by their numbers, for a material that brings none
// (fewer, or empty ones: grey).
[[nodiscard]] PartPicture part_picture(const Model& model, std::span<const std::uint32_t> parts, const PreviewMaterial& material,
                                       std::span<const PreviewMap> own, const PartView& view, const std::array<std::uint8_t, 3>& outline);

} // namespace openrts::assets
