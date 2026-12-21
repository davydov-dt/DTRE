#include "mod_objects_view.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <utility>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec4.hpp>

#include <openrts/assets/model.hpp>
#include <openrts/core/load_budget.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/renderer/route_space.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::viewer {

using ui::trf;

ModObjectsView::ModObjectsView(std::shared_ptr<const core::Vfs> vfs) : vfs_(std::move(vfs)) {}

void ModObjectsView::set(std::vector<mods::DrawnObject> objects) {
    objects_ = std::move(objects);
}

renderer::RenderModel* ModObjectsView::model(const mods::DrawnObject& object, renderer::ModelLibrary& library) {
    const auto& file = object.model;
    const std::pair<std::string, const core::Vfs*> name{file, object.files.get()};
    auto it = models_.find(name);
    if (it == models_.end()) {
        Model m;
        // "@<mod id>/<path>": the mod's own, read from its files and kept in
        // the library under "~mods/<id>/<path>" (never a game file's name).
        const bool own = object.files && !file.empty() && file.front() == '@';
        const auto slash = file.find('/');
        const auto path = core::VirtualPath::parse(own ? (slash == std::string::npos ? std::string() : file.substr(slash + 1)) : file);
        const auto key = own ? core::VirtualPath::parse("~mods/" + file.substr(1)) : path;
        if (!path || !key || path->empty()) {
            std::cout << trf("mods: the model %s of a world object is not a path", file.c_str()) << '\n';
            m.failed = true;
        } else {
            m.path = *path;
            m.key = *key;
            m.files = own ? object.files : vfs_;
        }
        it = models_.emplace(name, std::move(m)).first;
    }
    auto& m = it->second;
    if (m.failed) return nullptr;
    if (auto* found = library.find(m.key)) return found;
    if (!m.requested && m.files) {
        m.requested = true;
        m.loading = std::async(std::launch::async, [files = m.files, path = m.path, key = m.key] {
            const core::LoadSlot load_slot;
            auto asset = renderer::load_model_asset(*files, path, {});
            asset.source_path = key;
            return asset;
        });
    }
    if (m.loading.valid() && m.loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto asset = m.loading.get();
        if (asset.ok()) {
            library.add(std::move(asset));
        } else {
            m.failed = true;
            std::cout << trf("mods: the model %s of a world object: %s", file.c_str(), asset.error.c_str()) << '\n';
        }
    }
    return nullptr;
}

namespace {

// The last key of a node's own animation (its rest when none).
float node_last_frame(const assets::Model& rig, const std::int32_t matrix) {
    float last = 0.0f;
    if (rig.animations.empty()) return last;
    for (const auto& node : rig.animations.front().nodes) {
        if (node.matrix_index != matrix) continue;
        for (const auto& key : node.positions) last = (std::max)(last, static_cast<float>(key.frame));
        for (const auto& key : node.rotations) last = (std::max)(last, static_cast<float>(key.frame));
    }
    return last;
}

} // namespace

void append_mod_nodes(const renderer::RenderModel& model, const std::vector<mods::DrawnNode>& nodes, std::vector<renderer::NodeAdjustment>& out) {
    const auto* rig = model.rig();
    if (!rig || nodes.empty()) return;
    for (const auto& n : nodes) {
        const auto wanted = core::fold_case(n.name);
        for (std::size_t m = 0; m < rig->nodes.size(); ++m) {
            if (core::fold_case(rig->nodes[m].name) != wanted) continue;
            const auto matrix = static_cast<std::int32_t>(m);
            const glm::quat rotation{n.rotation[3], n.rotation[0], n.rotation[1], n.rotation[2]};
            renderer::NodeAdjustment a;
            a.matrix = matrix;
            a.local = glm::translate(glm::mat4{1.0f}, glm::vec3{n.offset[0], n.offset[1], n.offset[2]}) * glm::mat4_cast(rotation)
                      * glm::scale(glm::mat4{1.0f}, glm::vec3{n.scale[0], n.scale[1], n.scale[2]});
            if (n.animation >= 0.0f) a.frame = n.animation * node_last_frame(*rig, matrix);
            a.hidden = !n.visible;
            out.push_back(a);
            break;
        }
    }
}

void ModObjectsView::submit(renderer::ModelRenderer& renderer, renderer::ModelLibrary& library, const formats::RoutePosition& origin,
                            const renderer::Frustum* frustum, const glm::vec3& eye, const float draw_distance) {
    constexpr double tile = formats::route_tile_size;
    for (const auto& o : objects_) {
        auto* m = model(o, library);
        if (!m) continue;
        // Its place as a world file's object: the tile it stands in, the
        // rotation as the scenes' bridge writes it (assets::placement_of).
        formats::WorldObjectPlacement p;
        p.position.tile_x = static_cast<std::int32_t>(std::floor((o.position.x + tile / 2.0) / tile));
        p.position.tile_z = static_cast<std::int32_t>(std::floor((o.position.z + tile / 2.0) / tile));
        p.position.x = o.position.x - p.position.tile_x * tile;
        p.position.y = o.position.y;
        p.position.z = o.position.z - p.position.tile_z * tile;
        p.rotation = {-o.rotation[0], -o.rotation[1], -o.rotation[2], o.rotation[3]};
        p.scale = o.scale;
        const auto transform = renderer::placement_transform(p, origin);
        const auto bounds = m->bounds();
        const glm::vec3 centre{transform * glm::vec4{bounds.center, 1.0f}};
        if (draw_distance > 0.0f && glm::distance(centre, eye) > draw_distance + bounds.radius) continue;
        if (frustum && !frustum->intersects_sphere(centre, bounds.radius)) continue;
        std::vector<renderer::TextureOverride> textures;
        if (screens_) screens_(o.id, *m, renderer, textures);
        std::vector<renderer::NodeAdjustment> adjustments;
        append_mod_nodes(*m, o.nodes, adjustments);
        if (!textures.empty()) {
            renderer.submit(*m, transform, adjustments, textures);
        } else if (adjustments.empty()) {
            renderer.submit(*m, transform);
        } else {
            renderer.submit(*m, transform, adjustments);
        }
        // Its colours (render.MaterialParam).
        renderer.set_material({o.tint[0], o.tint[1], o.tint[2]}, {o.emission[0], o.emission[1], o.emission[2]});
    }
}

bool ModObjectsView::holds_shape(const std::string& key) const {
    for (const auto& [_, m] : models_) {
        if (!m.failed && m.key.key() == key) return true;
    }
    return false;
}

} // namespace openrts::viewer
