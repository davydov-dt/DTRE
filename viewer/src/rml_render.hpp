// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// RmlUi's drawing on WebGPU into images of its own: a train's displays
// (docs/train-displays.md). Each display is an image (RGBA8 Unorm,
// display-encoded colour, alpha premultiplied, with its mipmaps) that the
// model renderer lays over the primitives of the shape's image it replaces
// (renderer::TextureOverride). A context's Render() between begin() and
// end() is only recorded; encode() draws everything recorded since its last
// call into the images, before the frame's main pass.

#if defined(OPENRTS_HAS_WGPU) && defined(OPENRTS_HAS_RMLUI)
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <RmlUi/Core/RenderInterface.h>
#include <webgpu/webgpu.h>

namespace openrts::viewer {

class RmlRender final : public Rml::RenderInterface {
public:
    // An image RmlUi asks for by its path (an <img>, a decorator): straight
    // RGBA8, false when it cannot be read.
    using ImageLoader = std::function<bool(const std::string& source, std::uint32_t& width, std::uint32_t& height,
                                           std::vector<std::uint8_t>& rgba)>;

    RmlRender(WGPUDevice device, ImageLoader loader);
    ~RmlRender() override;
    RmlRender(const RmlRender&) = delete;
    RmlRender& operator=(const RmlRender&) = delete;

    [[nodiscard]] bool ready() const noexcept;

    // A display's image of `width` x `height` pixels, edges smoothed by
    // `samples` (1 or 4): its id, 0 on failure.
    [[nodiscard]] std::uint32_t create_target(std::uint32_t width, std::uint32_t height, std::uint32_t samples);
    void release_target(std::uint32_t id);
    // Every level of it, for the model renderer (alive while the target is);
    // with a canvas, the canvas's.
    [[nodiscard]] WGPUTextureView target_view(std::uint32_t id) const;
    // A display over a part of a shape's image (Rect, lit by the scene):
    // target `id` gets a copy of the image, `width` x `height` pixels of
    // display-encoded colour with straight alpha; each drawing of the target
    // starts from that part of the image (x, y, w, h in its pixels) and goes
    // back into it, the rest of the copy left as painted (its mipmaps redone
    // only about the part). False when it cannot be made (too large).
    bool set_canvas(std::uint32_t id, std::uint32_t width, std::uint32_t height, const std::vector<std::uint8_t>& straight_rgba,
                    std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h);

    // What a context's Render() draws between them goes into target `id`:
    // the part of the context from (x, y) (a script mod's HUD laid out on
    // the whole screen, drawn in an image of its own size).
    void begin(std::uint32_t id, int x = 0, int y = 0);
    void end();
    // Draws what was recorded into the targets (and their mipmaps).
    void encode(WGPUCommandEncoder encoder);
    // Draw calls in the last encode(), for the panel.
    [[nodiscard]] std::size_t last_draws() const noexcept;

    // Rml::RenderInterface
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;
    Rml::TextureHandle LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i source_dimensions) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;
    void EnableScissorRegion(bool enable) override;
    void SetScissorRegion(Rml::Rectanglei region) override;
    void SetTransform(const Rml::Matrix4f* transform) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::viewer
#endif
