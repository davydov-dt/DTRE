#pragma once

// The script mods' world objects with a model (docs/mods-api.md §6.3, stage
// 4): drawn as the route's objects are, each frame as the player's mods'
// host gives them (ModHost::drawn_objects); their models read on a worker
// thread, as the road traffic's are.

#include <cstddef>
#include <future>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/mods/objects.hpp>
#include <openrts/renderer/frustum.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>

namespace openrts::viewer {

// The mods' posed nodes of a model (Visual:Node) as the renderer's
// adjustments: each by its shape's matrix name, any case; a name the shape
// has not is left out.
void append_mod_nodes(const renderer::RenderModel& model, const std::vector<mods::DrawnNode>& nodes,
                      std::vector<renderer::NodeAdjustment>& out);

class ModObjectsView {
public:
    explicit ModObjectsView(std::shared_ptr<const core::Vfs> vfs);

    // This frame's objects.
    void set(std::vector<mods::DrawnObject> objects);
    // The mods' targets over their models' images (render.Target's ShowOn): asked for each object drawn.
    using Screens = std::function<void(std::uint64_t object, const renderer::RenderModel& model, renderer::ModelRenderer& renderer,
                                       std::vector<renderer::TextureOverride>& out)>;
    void set_screens(Screens screens) { screens_ = std::move(screens); }
    // Their models asked for (a missing one said once) and drawn about `origin`.
    void submit(renderer::ModelRenderer& renderer, renderer::ModelLibrary& library, const formats::RoutePosition& origin,
                const renderer::Frustum* frustum, const glm::vec3& eye, float draw_distance);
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
    renderer::RenderModel* model(const mods::DrawnObject& object, renderer::ModelLibrary& library);

    std::shared_ptr<const core::Vfs> vfs_;
    std::vector<mods::DrawnObject> objects_;
    Screens screens_;
    // By the file as the object names it and the files it is read from.
    std::map<std::pair<std::string, const core::Vfs*>, Model> models_;
};

} // namespace openrts::viewer
