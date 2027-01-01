// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's overlays over the Edit picture (docs/editor.md 3.4): a
// decal from above by the depth. The editor works out a picture of each of
// the 3 x 3 terrain tiles round the camera (editor/overlay_tools.*); they
// wait here in a texture array (a layer a tile, with its mip levels). After
// the frame's tone curve one triangle over the picture reads the main
// pass's depth, finds each pixel's point, its tile and place in it, and
// lays the tile's picture there, as seen from straight above: on the
// ground and whatever faces up (a roof, a platform), fading out on steep
// faces, never on the sky. Unlit, so the map reads as it is.

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <glm/mat4x4.hpp>
#include <webgpu/webgpu.h>

namespace openrts::viewer {

struct OverlayDecalPicture {
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    std::uint32_t size = 0;
    const std::vector<std::vector<std::uint8_t>>* levels = nullptr; // premultiplied RGBA8 (sRGB), rows from the north
    std::shared_ptr<const void> owner; // the same owner: not sent again
};

// The scene's origin on the route (its metres from the scene's space: x
// east, z north).
struct OverlayDecalOrigin {
    std::int32_t tile_x = 0;
    std::int32_t tile_z = 0;
    float x = 0.0f;
    float z = 0.0f;
};

class OverlayDecal {
public:
    explicit OverlayDecal(WGPUDevice device);
    ~OverlayDecal();
    OverlayDecal(const OverlayDecal&) = delete;
    OverlayDecal& operator=(const OverlayDecal&) = delete;

    // The pictures to draw (new or changed ones sent to the card; others gone).
    void set_pictures(std::span<const OverlayDecalPicture> pictures);
    [[nodiscard]] bool empty() const noexcept;
    // Over `target` (`format`), by `depth` as BrushDecal::draw reads it.
    void draw(WGPUCommandEncoder encoder, WGPUTextureView target, WGPUTextureFormat format, std::uint32_t width, std::uint32_t height,
              WGPUTextureView depth, bool multisampled, std::uint32_t depth_width, std::uint32_t depth_height, const glm::mat4& view_projection,
              const OverlayDecalOrigin& origin);

private:
    struct Pipeline {
        WGPURenderPipeline pipeline = nullptr;
        WGPUBindGroupLayout layout = nullptr;
        WGPUTextureFormat format = WGPUTextureFormat_Undefined;
    };
    struct Slot {
        bool used = false;
        std::int32_t tile_x = 0, tile_z = 0;
        std::shared_ptr<const void> owner;
    };
    void make(Pipeline& pipeline, WGPUTextureFormat format, bool multisampled);
    bool ensure_texture(std::uint32_t size, std::uint32_t levels);

    WGPUDevice device_;
    WGPUBuffer uniforms_ = nullptr;
    WGPUSampler sampler_ = nullptr;
    WGPUTexture texture_ = nullptr;
    WGPUTextureView view_ = nullptr;
    std::uint32_t size_ = 0, levels_ = 0;
    std::vector<Slot> slots_; // 9
    Pipeline single_, multi_;
};

} // namespace openrts::viewer
