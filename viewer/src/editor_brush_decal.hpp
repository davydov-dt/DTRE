// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's brush over the ground (docs/editor.md 3.3): a decal by
// the depth. After the frame's tone curve, one triangle over the picture
// reads the main pass's depth (or the camera's depth pre-pass), finds each
// pixel's point in the scene and draws the brush's circle there (a ring at
// its radius, a fainter one where its full strength ends, a light fill
// within): on the ground, the objects, whatever the picture shows, hidden
// behind nothing. A ramp's mark: the band from its start to the cursor.

#include <cstdint>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <webgpu/webgpu.h>

namespace openrts::viewer {

struct BrushDecalShape {
    glm::vec3 centre{0.0f}; // the scene's metres (its origin's)
    float radius = 0.0f;
    float inner = 0.0f;     // full strength within (0: no ring)
    bool ramp = false;
    glm::vec3 start{0.0f};  // a ramp's first point
    float half_width = 0.0f;
    glm::vec4 colour{1.0f};
    bool active = false;    // a stroke under way: the fill stronger
};

class BrushDecal {
public:
    explicit BrushDecal(WGPUDevice device);
    ~BrushDecal();
    BrushDecal(const BrushDecal&) = delete;
    BrushDecal& operator=(const BrushDecal&) = delete;

    // Over `target` (`width` x `height`, `format`): `depth` (Depth32Float
    // with texture binding, reversed Z; `multisampled`: its sample 0) of
    // `depth_width` x `depth_height`, drawn with `view_projection`.
    void draw(WGPUCommandEncoder encoder, WGPUTextureView target, WGPUTextureFormat format, std::uint32_t width, std::uint32_t height,
              WGPUTextureView depth, bool multisampled, std::uint32_t depth_width, std::uint32_t depth_height, const glm::mat4& view_projection,
              const BrushDecalShape& shape);

private:
    struct Pipeline {
        WGPURenderPipeline pipeline = nullptr;
        WGPUBindGroupLayout layout = nullptr;
        WGPUTextureFormat format = WGPUTextureFormat_Undefined;
    };
    void make(Pipeline& pipeline, WGPUTextureFormat format, bool multisampled);

    WGPUDevice device_;
    WGPUBuffer uniforms_ = nullptr;
    Pipeline single_, multi_;
};

} // namespace openrts::viewer
