// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "still_objects.hpp"

#include <openrts/core/profile.hpp>

#include <algorithm>

namespace openrts::viewer {

namespace {

bool same_place(const formats::RoutePosition& a, const formats::RoutePosition& b) {
    return a.tile_x == b.tile_x && a.tile_z == b.tile_z && a.x == b.x && a.y == b.y && a.z == b.z;
}

} // namespace

void StillObjects::clear() {
    shapes_.clear();
    shape_of_.clear();
    models_.clear();
    special_.clear();
    spheres_.resize(0);
    news_ = {};
    streamer_ = nullptr;
    renderer_ = nullptr;
    tiles_.clear();
    origin_.reset();
}

bool StillObjects::look(Shape& shape, renderer::RenderModel* model, const Models& models) {
    const auto bounds = model ? models.bounds(*model) : renderer::ModelBounds{};
    const bool same = shape.model == model && shape.centre == bounds.center && shape.radius == bounds.radius;
    shape.model = model;
    shape.centre = bounds.center;
    shape.radius = bounds.radius;
    return !same;
}

void StillObjects::place(const std::size_t k, const renderer::StreamedInstance& instance) {
    const auto& shape = shapes_[shape_of_[k]];
    models_[k] = shape.model;
    if (shape.model) {
        spheres_.set(k, glm::vec3{instance.transform * glm::vec4{shape.centre, 1.0f}}, shape.radius);
    } else {
        spheres_.set_nowhere(k);
    }
}

renderer::StillObject StillObjects::object(const std::size_t k, const renderer::StreamedInstance& instance) const {
    return {.model = models_[k],
            .transform = instance.transform,
            .static_flags = instance.static_flags,
            .transfer = instance.kind == formats::WorldObjectKind::transfer,
            .forest = instance.kind == formats::WorldObjectKind::forest};
}

const StillObjects::News& StillObjects::update(const Listed& listed, const Models& models, const Special& special) {
    const auto& instances = listed.instances;
    const auto count = instances.size();
    news_.listed = listed.anew;
    news_.kept.clear();
    news_.fresh.clear();
    news_.placed.clear();
    news_.moved = false;
    if (listed.anew) {
        news_.kept = renderer::kept_runs(tiles_, listed.tiles);
        news_.moved = !news_.kept.empty() && !(origin_ && same_place(*origin_, listed.origin));
        renderer::carry_over(shape_of_, spare_.shape_of, count, news_.kept);
        renderer::carry_over(models_, spare_.models, count, news_.kept);
        renderer::carry_over(special_, spare_.special, count, news_.kept);
        for (const auto part : {&renderer::SphereList::x, &renderer::SphereList::y, &renderer::SphereList::z, &renderer::SphereList::radius})
            renderer::carry_over(spheres_.*part, spare_.spheres.*part, count, news_.kept);
        renderer::each_gap(count, news_.kept, [&](const std::size_t first, const std::size_t many) {
            for (std::size_t k = first; k < first + many; ++k) shape_of_[k] = instances[k].shape;
        });
        shapes_.resize(std::size_t{listed.shapes} + 1);
        for (auto& shape : shapes_) shape.instance = UINT32_MAX;
        for (std::size_t k = count; k-- > 0;) shapes_[shape_of_[k]].instance = static_cast<std::uint32_t>(k);
        shapes_[0] = {}; // an empty path: a lamp alone
        // Nowhere placed: its model may go meanwhile.
        for (auto& shape : shapes_)
            if (shape.instance == UINT32_MAX) shape = {};
    }
    // The models: those not in yet looked for, those there looked at again
    // (one made again has its bounds anew; the renderer sees the rest
    // itself); once one left, every one looked for (it may be it).
    const bool left = listed.library.let_go != library_.let_go;
    bool any = false;
    for (auto& shape : shapes_) {
        shape.changed = shape.instance != UINT32_MAX
                        && look(shape, left || !shape.model ? models.find(instances[shape.instance].source_path) : shape.model, models);
        any = any || shape.changed;
    }
    if (listed.anew) {
        std::size_t fresh = 0;
        renderer::each_gap(count, news_.kept, [&](std::size_t, const std::size_t many) { fresh += many; });
        news_.fresh.reserve(fresh);
        renderer::each_gap(count, news_.kept, [&](const std::size_t first, const std::size_t many) {
            for (std::size_t k = first; k < first + many; ++k) {
                place(k, instances[k]);
                special_[k] = special(instances[k]) ? 1 : 0;
                news_.fresh.push_back(object(k, instances[k]));
            }
        });
        // Another origin: the others stand elsewhere in the scene, as they were.
        if (news_.moved)
            for (const auto& run : news_.kept)
                for (std::size_t k = run.to; k < run.to + run.count; ++k) place(k, instances[k]);
    }
    if (any) {
        const auto look_over = [&](const std::size_t first, const std::size_t many) {
            for (std::size_t k = first; k < first + many; ++k) {
                if (!shapes_[shape_of_[k]].changed) continue;
                place(k, instances[k]);
                news_.placed.push_back(static_cast<std::uint32_t>(k));
            }
        };
        if (listed.anew) {
            for (const auto& run : news_.kept) look_over(run.to, run.count);
        } else {
            look_over(0, count);
        }
    }
    tiles_.assign(listed.tiles.begin(), listed.tiles.end());
    origin_ = listed.origin;
    library_ = listed.library;
    return news_;
}

void StillObjects::refresh(const renderer::RouteStreamer& streamer, const formats::RoutePosition& origin, renderer::ModelLibrary& library,
                           renderer::ModelRenderer& renderer, const Special& special) {
    const auto& visible = streamer.visible_instances();
    const auto changes = library.changes();
    if (streamer_ != &streamer || renderer_ != &renderer) clear();
    const bool same_instances = streamer_ == &streamer && visible_revision_ == streamer.visible_revision() && origin_ && same_place(*origin_, origin)
                                && models_.size() == visible.size();
    if (same_instances && changes.made == library_.made && changes.let_go == library_.let_go) return;
    OPENRTS_ZONE("scene: still objects");
    const Models models{.find = [&library](const core::VirtualPath& path) { return library.find(path); },
                        .bounds = [](const renderer::RenderModel& model) { return model.bounds(); }};
    const auto& news = update({.instances = visible,
                               .tiles = streamer.visible_tiles(),
                               .shapes = streamer.shape_count(),
                               .origin = origin,
                               .library = changes,
                               .anew = !same_instances},
                              models, special);
    if (news.listed) renderer.set_still(visible.size(), news.kept, news.fresh);
    for (const auto k : news.placed) renderer.set_still(k, object(k, visible[k]));
    if (news.moved)
        for (const auto& run : news.kept)
            for (std::size_t k = run.to; k < run.to + run.count; ++k) renderer.move_still(k, visible[k].transform[3]);
    streamer_ = &streamer;
    renderer_ = &renderer;
    visible_revision_ = streamer.visible_revision();
}

} // namespace openrts::viewer
