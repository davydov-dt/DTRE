// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The blocks of a tile's scene in the built route (docs/editor.md, "Figures"
// and "Blocks"): those that stand near one another put into one model by
// their materials, the faces hidden in others left out. The game knows no
// blocks: it has an ordinary model in Blocks/ and a static object of it.

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/mat4x4.hpp>

#include <openrts/assets/block_model.hpp>
#include <openrts/assets/model.hpp>
#include <openrts/formats/material.hpp>
#include <openrts/scene/block.hpp>
#include <openrts/scene/scene.hpp>

namespace openrts::project {

inline constexpr std::uint32_t block_rule_version = 1;
inline constexpr std::string_view block_models_folder = "Blocks/";
// The picture of the faces with no material, one for the route.
inline constexpr std::string_view plain_block_image = "openrts-plain.png";
// The blocks whose middles are in one square of this size are one model.
inline constexpr double block_cell = 128.0; // m

struct BlockModels {
    struct File {
        std::string name; // "Blocks/<x>_<z>_<n>.s": the game finds its .orc
        assets::Model model;
        std::uint32_t uid = 0;
    };
    std::vector<File> files;
    struct Look {
        std::string name; // a face's material, in Content
        bool found = false;
        std::string error; // it does not parse
    };
    std::vector<Look> materials;
    std::size_t blocks = 0, faces = 0, hidden = 0; // the blocks, all their faces, those left out
    std::vector<std::string> empty; // blocks there is nothing of: the objects' names
};
// The scene's blocks (its prefabs' copies put in and linked) taken out of
// their objects, the models' objects put in at the end. An object that was
// nothing else but a block goes. `read`: a file of Content by its name.
[[nodiscard]] BlockModels merge_blocks(scene::Scene& scene, std::int32_t tile_x, std::int32_t tile_z,
                                       const std::function<std::optional<std::string>(std::string_view file)>& read);

// Blocks put together, the hidden faces left out, for a model file of them
// ("Save as a model"): the triangles by their materials, in their names'
// order. `through`: whether one sees through a material.
struct StandingBlock {
    const scene::BlockShape* block = nullptr;
    glm::dmat4 at{1.0};
};
[[nodiscard]] std::vector<assets::BlockPart> joined_blocks(std::span<const StandingBlock> blocks, const std::function<bool(const std::string& material)>& through);

} // namespace openrts::project
