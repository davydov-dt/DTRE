// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's pick (docs/editor.md 3.1): what a rectangle of the Edit
// picture shows, by the GPU. The models' depth pass drawn once more into an
// R32Uint target the rectangle's size (its view-projection narrowed to the
// rectangle), each instance's index + 1, the ground its own id
// (renderer::pick_terrain); read back a frame or two later, the instances
// mapped to the scene's world objects (their owners, as the frame had them).

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

#include <glm/mat4x4.hpp>
#include <webgpu/webgpu.h>

#include <openrts/renderer/model_renderer.hpp>

#include "viewer_scene.hpp"

namespace openrts::viewer {

struct PickAnswer {
    bool done = false; // false: not drawn (no route, no draws)
    std::vector<EditorObjectId> objects; // a small rectangle's nearest its centre first
    bool ground = false;
};

class EditorPick {
public:
    using Reply = std::function<void(const PickAnswer&)>;

    explicit EditorPick(WGPUDevice device);
    ~EditorPick();
    EditorPick(const EditorPick&) = delete;
    EditorPick& operator=(const EditorPick&) = delete;

    // A rectangle of the picture, 0..1 from its top left.
    void ask(float x0, float y0, float x1, float y1, Reply reply);
    // One waits to be drawn this frame (renderer::ModelRenderer::set_pick).
    [[nodiscard]] bool wanted() const noexcept;
    // After the frame's prepare(): the first waiting one drawn into
    // `encoder` (`width` x `height`: the picture's target).
    void draw(WGPUCommandEncoder encoder, renderer::ModelRenderer& renderer, ViewerScene& scene, const glm::mat4& view_projection,
              std::uint32_t width, std::uint32_t height);
    // After the frame was submitted: the drawn one's copy mapped.
    void submitted();
    // The read ones answered (on this thread).
    void poll();
    // Every waiting one answered "not drawn" (no route shown).
    void fail_waiting();

private:
    struct Job;
    WGPUDevice device_;
    std::deque<std::unique_ptr<Job>> waiting_;
    std::vector<std::unique_ptr<Job>> flying_;
};

} // namespace openrts::viewer
