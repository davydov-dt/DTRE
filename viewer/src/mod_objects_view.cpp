// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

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

ModObjectsView::ModObjectsView(std::shared_ptr<const core::Vfs> vfs, AnimatedFigures& figures) : vfs_(std::move(vfs)), figures_(figures) {}

void ModObjectsView::set(std::vector<mods::DrawnObject> objects) {
    objects_ = std::move(objects);
}

ModObjectsView::Model* ModObjectsView::model_of(const mods::DrawnObject& object, renderer::ModelLibrary& library, renderer::RenderModel*& loaded) {
    loaded = nullptr;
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
    if (loaded = library.find(m.key); loaded) return &m;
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

ModObjectsView::Alive* ModObjectsView::alive(const mods::DrawnObject& object, const Model& model, const renderer::RenderModel& loaded) {
    const auto rig = loaded.skeleton();
    if (!rig) return nullptr;
    auto& a = alive_[{object.of_server, object.id}];
    const auto& asked = object.animation;
    // Another model, another graph: somebody else.
    const bool same = a.begun && a.rig == rig && (asked ? asked->graph : std::string()) == (a.asked ? a.asked->graph : std::string())
                      && (asked ? asked->files : nullptr) == (a.asked ? a.asked->files : nullptr);
    if (!same) a = {.rig = rig};
    if (!a.figure) {
        // Asked every frame till there is one: its file may be put right.
        const auto seed = asked ? asked->seed : static_cast<std::uint32_t>(object.id);
        if (asked && !asked->graph.empty()) {
            if (const auto path = core::VirtualPath::parse(asked->graph)) a.figure = figures_.make(*path, rig, seed, asked->files);
        } else {
            a.figure = figures_.make_beside(model.path, rig, seed, model.files);
        }
    }
    if (a.figure && asked && (asked != a.asked || !a.begun)) {
        auto& animator = a.figure->body.animator;
        const auto unknown = [&](const std::string& name) {
            if (!a.begun) std::cout << trf("mods: the animation graph of %s has no parameter %s", object.model.c_str(), name.c_str()) << std::endl;
        };
        for (const auto& [name, value] : asked->values)
            if (!animator.set(name, value)) unknown(name);
        const bool other = !a.asked || a.asked->key != asked->key; // another handle: its count begins anew
        if (other) a.told = nullptr;
        for (const auto& [name, count] : asked->fired) {
            auto it = std::find_if(a.fired.begin(), a.fired.end(), [&](const auto& f) { return f.first == name; });
            if (it == a.fired.end()) it = a.fired.insert(a.fired.end(), {name, 0u});
            if (other) it->second = 0;
            if (count != it->second && !animator.fire(name)) unknown(name);
            it->second = count;
        }
    }
    if (a.figure || !asked) {
        a.asked = asked;
        a.begun = true;
    }
    a.frame = figures_.frame();
    return &a;
}

void ModObjectsView::tell(const mods::DrawnObject& object, Alive& a) {
    if (!object.animation) return;
    mods::AnimationNews news{.key = object.animation->key, .of_server = object.of_server, .ready = a.figure != nullptr};
    if (!a.figure) {
        news.error = object.animation->graph.empty() ? trf("%s has no animation graph that does and no clips", object.model.c_str())
                                                     : trf("the animation graph %s does not do (the log says why)", object.animation->graph.c_str());
        news_.push_back(std::move(news));
        return;
    }
    auto& animator = a.figure->body.animator;
    const auto& program = animator.shared_program();
    if (a.told != program) {
        auto about = std::make_shared<mods::AnimationNews::About>();
        for (const auto& p : program->parameters) {
            using To = mods::AnimationNews::Parameter::Type;
            using From = graph::ParameterType;
            about->parameters.push_back({.name = p.name,
                                         .type = p.type == From::trigger ? To::trigger : p.type == From::boolean ? To::boolean : p.type == From::integer ? To::integer : To::number,
                                         .otherwise = p.otherwise,
                                         .min = p.min,
                                         .max = p.max});
        }
        for (const auto& clip : program->rig->clips) about->clips.push_back(clip->name);
        news.about = std::move(about);
        a.machines.clear();
        for (const auto& node : program->nodes)
            if (node.kind == anim::Program::Node::Kind::machine || node.kind == anim::Program::Node::Kind::random) a.machines.push_back(node.path);
        a.told = program;
    }
    for (const auto& machine : a.machines) news.states.emplace_back(machine, animator.state(machine));
    for (auto& event : animator.take_events()) news.events.push_back(std::move(event.name));
    news_.push_back(std::move(news));
}

void ModObjectsView::submit(renderer::ModelRenderer& renderer, renderer::ModelLibrary& library, const formats::RoutePosition& origin,
                            const renderer::Frustum* frustum, const glm::vec3& eye, const float draw_distance, renderer::TaskPool* pool) {
    constexpr double tile = formats::route_tile_size;
    struct Held {
        const mods::DrawnObject* object;
        renderer::RenderModel* model;
        Alive* alive;
        glm::mat4 transform;
        bool shown;
    };
    std::vector<Held> held; // by bones: after the others, their bones worked out at once
    due_.clear();
    for (const auto& o : objects_) {
        renderer::RenderModel* m = nullptr;
        const auto* source = model_of(o, library, m);
        if (!source || !m) continue;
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
        const float far = glm::distance(centre, eye);
        const bool shown = (draw_distance <= 0.0f || far <= draw_distance + bounds.radius) && (!frustum || frustum->intersects_sphere(centre, bounds.radius));
        if (auto* a = alive(o, *source, *m)) {
            // Out of view its time goes on for a mod: it waits for its events.
            if (!shown && !o.animation) continue;
            if (a->figure) {
                a->figure->body.distance = shown ? (std::max)(far - bounds.radius, 0.0f) : -1.0f;
                due_.push_back(a->figure.get());
            }
            held.push_back({&o, m, a, transform, shown});
            continue;
        }
        if (!shown) continue;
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
    figures_.work_out(due_, pool);
    for (const auto& h : held) {
        if (!h.shown) continue;
        if (h.alive->figure) figures_.submit(renderer, *h.model, *h.alive->figure, h.transform, false);
        else renderer.submit(*h.model, h.transform);
        renderer.set_material({h.object->tint[0], h.object->tint[1], h.object->tint[2]}, {h.object->emission[0], h.object->emission[1], h.object->emission[2]});
    }
    // Once a frame, however many views it has.
    if (std::exchange(told_frame_, figures_.frame()) == figures_.frame()) return;
    for (const auto& h : held) tell(*h.object, *h.alive);
    std::erase_if(alive_, [&](const auto& entry) { return entry.second.frame != figures_.frame(); });
}

bool ModObjectsView::holds_shape(const std::string& key) const {
    for (const auto& [_, m] : models_) {
        if (!m.failed && m.key.key() == key) return true;
    }
    return false;
}

} // namespace openrts::viewer
