// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A picture of models from their side, made on the processor: the consist
// editor's cards of cars (docs/consist-editor.md, "The catalogue"). The
// eye stands at the models' left (-X) and looks a little down, their front
// (+Z) on the picture's left: as the editor's picture of the train shows a
// car. The nearest distance level, the drawn textures (smoothed by size)
// under a fixed soft light, cut-outs cut, glass let through; a soft shadow
// on the ground under them. RGBA8, the background transparent.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <openrts/assets/model.hpp>
#include <openrts/assets/thumbnail.hpp>

namespace openrts::assets {

// One model of the picture (a car's body; its load).
struct SidePictureModel {
    const Model* model = nullptr;
    // By Model::images' index; one with no pixels is drawn grey.
    std::span<const ThumbnailTexture> images;
    // The nodes' local matrices when not the model's own (a pantograph
    // lowered): as many as Model::nodes, else the model's are used.
    std::span<const NodeMatrix> pose;
    // Nodes whose own parts are not drawn (what hangs on them still is).
    std::span<const std::int32_t> hidden;
    // Added to every point, m (a car's lift above the rails' foot).
    std::array<float, 3> offset{};
    // Where the model stands in the first one's space, how it is turned
    // (a load's place in its car), before `offset`; none: as it is made.
    std::optional<NodeMatrix> stands;
};

struct SidePictureView {
    std::uint32_t width = 0, height = 0;
    // The eye looks this much down, radians.
    float pitch = 0.16f;
    // Left clear at the left and right, at the top, at the bottom (the
    // shadow's room): shares of the width and of the height.
    float side = 0.035f, top = 0.05f, bottom = 0.13f;
    // The ground the shadow lies on, m (the models' own heights).
    float ground = 0.0f;
    // No closer than this, px a metre (0: as close as fits): a short car
    // is not blown up over the whole picture.
    float most = 0.0f;
};

struct SidePicture {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> pixels; // width x height RGBA8, alpha not premultiplied
    float scale = 0.0f;               // px a metre (0: nothing drawn)
    // The models' extent as drawn, m: along them (front to rear), their height.
    float length = 0.0f, tall = 0.0f;
    [[nodiscard]] bool drawn() const noexcept { return scale > 0.0f; }
};

[[nodiscard]] SidePicture side_picture(std::span<const SidePictureModel> models, const SidePictureView& view);

} // namespace openrts::assets
