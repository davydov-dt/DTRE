// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/route_streamer.hpp>
#include <openrts/renderer/sphere_cull.hpp>
#include <openrts/renderer/still_runs.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace openrts::viewer {

// The route's visible instances as the main pass takes them: each one's
// model, its bounding sphere side by side with the others' and what the
// renderer keeps of it (ModelRenderer::set_still). Worked out when an
// instance comes (its tile, the editor's change) or when its model comes, is
// made again or goes, and moved with the scene's origin, not every frame: a
// frame went through ten thousand instances, some 300 bytes each, for the
// third of them in view, and had each one's data made and sent anew.
class StillObjects {
public:
    // Whether an instance may be drawn otherwise than at rest and whole (a
    // switch's blades, ...); asked once an instance.
    using Special = std::function<bool(const renderer::StreamedInstance&)>;

    void clear();
    // Up to date before the frame's submits (after ModelRenderer::begin_frame).
    void refresh(const renderer::RouteStreamer& streamer, const formats::RoutePosition& origin, renderer::ModelLibrary& library,
                 renderer::ModelRenderer& renderer, const Special& special);

    // By the place in RouteStreamer::visible_instances(); null: not in yet.
    [[nodiscard]] renderer::RenderModel* model(const std::size_t k) const { return models_[k]; }
    [[nodiscard]] bool special(const std::size_t k) const { return special_[k] != 0; }
    [[nodiscard]] std::span<renderer::RenderModel* const> models() const noexcept { return models_; }
    [[nodiscard]] const renderer::SphereList& spheres() const noexcept { return spheres_; }

    // The rest is refresh() without the streamer, the library and the
    // renderer (tests/still_objects_test.cpp).
    struct Listed {
        std::span<const renderer::StreamedInstance> instances;
        std::span<const renderer::VisibleTile> tiles;
        std::uint32_t shapes = 0; // RouteStreamer::shape_count()
        formats::RoutePosition origin;
        renderer::ModelLibrary::Changes library;
        bool anew = true; // else the list is the one of the last call
    };
    struct Models {
        std::function<renderer::RenderModel*(const core::VirtualPath&)> find;
        std::function<renderer::ModelBounds(const renderer::RenderModel&)> bounds;
    };
    // What the renderer is told, in this order.
    struct News {
        bool listed = false;                      // set_still(count, kept, fresh)
        std::vector<renderer::StillRun> kept;
        std::vector<renderer::StillObject> fresh;
        std::vector<std::uint32_t> placed;        // set_still(k, object(k))
        bool moved = false;                       // move_still(k, ...) for those kept: another origin
    };
    const News& update(const Listed& listed, const Models& models, const Special& special);
    [[nodiscard]] renderer::StillObject object(std::size_t k, const renderer::StreamedInstance& instance) const;

private:
    struct Shape {
        renderer::RenderModel* model = nullptr;
        glm::vec3 centre{};
        float radius = 0.0f;
        std::uint32_t instance = UINT32_MAX; // the first placed; none: not placed
        bool changed = false;
    };
    // The shape's model as it is now; true when it is another, or its bounds are.
    static bool look(Shape& shape, renderer::RenderModel* model, const Models& models);
    void place(std::size_t k, const renderer::StreamedInstance& instance);

    std::vector<Shape> shapes_; // by StreamedInstance::shape
    // By the instance's place in the list.
    std::vector<std::uint32_t> shape_of_;
    std::vector<renderer::RenderModel*> models_;
    std::vector<std::uint8_t> special_;
    renderer::SphereList spheres_;
    // Their other halves (carry_over).
    struct {
        std::vector<std::uint32_t> shape_of;
        std::vector<renderer::RenderModel*> models;
        std::vector<std::uint8_t> special;
        renderer::SphereList spheres;
    } spare_;
    News news_;
    // What they were made of.
    const renderer::RouteStreamer* streamer_ = nullptr;
    const renderer::ModelRenderer* renderer_ = nullptr;
    std::uint64_t visible_revision_ = 0;
    std::vector<renderer::VisibleTile> tiles_;
    std::optional<formats::RoutePosition> origin_;
    renderer::ModelLibrary::Changes library_;
};

} // namespace openrts::viewer
