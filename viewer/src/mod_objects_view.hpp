// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The script mods' world objects with a model (docs/mods-api.md §6.3, stage
// 4): drawn as the route's objects are, each frame as the player's mods'
// host gives them (ModHost::drawn_objects); their models read on a worker
// thread, as the road traffic's are. One whose model has bones plays its
// graph (docs/animation.md): that of anim.Of, else the one beside the model,
// else its first clip.

#include <cstddef>
#include <future>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/mods/objects.hpp>
#include <openrts/renderer/frustum.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/task_pool.hpp>

#include "animated_figures.hpp"

namespace openrts::viewer {

// The mods' posed nodes of a model (Visual:Node) as the renderer's
// adjustments: each by its shape's matrix name, any case; a name the shape
// has not is left out.
void append_mod_nodes(const renderer::RenderModel& model, const std::vector<mods::DrawnNode>& nodes,
                      std::vector<renderer::NodeAdjustment>& out);

class ModObjectsView {
public:
    ModObjectsView(std::shared_ptr<const core::Vfs> vfs, AnimatedFigures& figures);

    // This frame's objects.
    void set(std::vector<mods::DrawnObject> objects);
    // The mods' targets over their models' images (render.Target's ShowOn): asked for each object drawn.
    using Screens = std::function<void(std::uint64_t object, const renderer::RenderModel& model, renderer::ModelRenderer& renderer,
                                       std::vector<renderer::TextureOverride>& out)>;
    void set_screens(Screens screens) { screens_ = std::move(screens); }
    // Their models asked for (a missing one said once) and drawn about `origin`.
    void submit(renderer::ModelRenderer& renderer, renderer::ModelLibrary& library, const formats::RoutePosition& origin,
                const renderer::Frustum* frustum, const glm::vec3& eye, float draw_distance, renderer::TaskPool* pool);
    // How those of anim.Of are, for the mods; since it was last taken.
    [[nodiscard]] std::vector<mods::AnimationNews> take_news() noexcept { return std::exchange(news_, {}); }
    // A model one of them uses: the library keeps it.
    [[nodiscard]] bool holds_shape(const std::string& key) const;
    [[nodiscard]] std::size_t count() const noexcept { return objects_.size(); }

private:
    struct Model {
        core::VirtualPath path;  // in its files
        core::VirtualPath key;   // in the library: a mod's "~mods/<id>/<path>"
        std::shared_ptr<const core::Vfs> files;
        bool requested = false;
        bool failed = false;
        std::future<renderer::StreamedModelAsset> loading;
    };
    // One with bones.
    struct Alive {
        std::shared_ptr<const anim::Rig> rig;
        std::shared_ptr<AnimatedFigure> figure;
        std::shared_ptr<const mods::DrawnAnimation> asked; // as it was set last
        std::vector<std::pair<std::string, std::uint32_t>> fired;
        std::shared_ptr<const anim::Program> told; // whose parameters the mods know
        std::vector<std::string> machines;         // of it
        bool begun = false;
        std::uint64_t frame = 0;
    };
    Model* model_of(const mods::DrawnObject& object, renderer::ModelLibrary& library, renderer::RenderModel*& loaded);
    // As the mods have it now: its figure, its parameters and triggers.
    Alive* alive(const mods::DrawnObject& object, const Model& model, const renderer::RenderModel& loaded);
    void tell(const mods::DrawnObject& object, Alive& alive);

    std::shared_ptr<const core::Vfs> vfs_;
    std::vector<mods::DrawnObject> objects_;
    Screens screens_;
    // By the file as the object names it and the files it is read from.
    std::map<std::pair<std::string, const core::Vfs*>, Model> models_;
    AnimatedFigures& figures_;
    std::map<std::pair<bool, std::uint64_t>, Alive> alive_; // by DrawnObject::of_server and id
    std::vector<mods::AnimationNews> news_;
    std::uint64_t told_frame_ = 0;
    std::vector<AnimatedFigure*> due_;
};

} // namespace openrts::viewer
