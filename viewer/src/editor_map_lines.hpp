// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The lines of the map editor's layers of marks (docs/editor.md 3.4) over
// the Edit picture: tracks and paths out of .gpx and .kml files, laid on
// the ground by the editor (editor/src/mark_layers.*) and given here as
// runs of points. After the frame's tone curve, over the overlays'
// pictures: each piece a ribbon of the screen, some pixels wide with a
// thin dark rim, faint where the main pass's depth has something before
// it. Unlit, as the overlays are.

#include <openrts/editor/host.hpp>
#include <openrts/formats/route_world.hpp>

#include <cstdint>
#include <memory>

#include <glm/mat4x4.hpp>
#include <webgpu/webgpu.h>

namespace openrts::viewer {

class EditorMapLines {
public:
    explicit EditorMapLines(WGPUDevice device);
    ~EditorMapLines();
    EditorMapLines(const EditorMapLines&) = delete;
    EditorMapLines& operator=(const EditorMapLines&) = delete;

    // The lines to draw (nullptr: none), sent to the card when they are others.
    void set(std::shared_ptr<const editor::MapLines> lines);
    [[nodiscard]] bool empty() const noexcept { return !lines_; }
    // Over `target` (`format`), by `depth` as OverlayDecal::draw reads it;
    // `origin` the scene's on the route, `scale` the interface's (the
    // lines' width).
    void draw(WGPUCommandEncoder encoder, WGPUTextureView target, WGPUTextureFormat format, std::uint32_t width, std::uint32_t height,
              WGPUTextureView depth, bool multisampled, std::uint32_t depth_width, std::uint32_t depth_height, const glm::mat4& view_projection,
              const formats::RoutePosition& origin, float scale);

private:
    struct Pipeline {
        WGPURenderPipeline pipeline = nullptr;
        WGPUBindGroupLayout layout = nullptr;
        WGPUTextureFormat format = WGPUTextureFormat_Undefined;
    };
    void make(Pipeline& pipeline, WGPUTextureFormat format, bool multisampled);

    WGPUDevice device_;
    WGPUBuffer uniforms_ = nullptr;
    WGPUBuffer points_ = nullptr;
    std::uint64_t room_ = 0;  // bytes in points_
    std::uint32_t count_ = 0; // points in it
    std::shared_ptr<const editor::MapLines> lines_;
    Pipeline single_, multi_;
};

} // namespace openrts::viewer
