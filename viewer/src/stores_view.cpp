// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "stores_view.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <utility>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
#include <glm/vec4.hpp>

#include <openrts/core/guarded_job.hpp>
#include <openrts/core/load_budget.hpp>
#include <openrts/renderer/cargo_shape.hpp>
#include <openrts/renderer/route_space.hpp>
#include <openrts/ui/text.hpp>

#include "cargo_view.hpp"
#include "train_view.hpp"

namespace openrts::viewer {

using industry::Store;
using ui::trf;

namespace {

[[nodiscard]] formats::WorldObjectPlacement placement(const assets::RouteStore& place) {
    formats::WorldObjectPlacement p;
    p.position = place.position;
    p.rotation = place.rotation;
    return p;
}

} // namespace

StoresView::StoresView(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, const formats::RoutePosition& origin)
    : vfs_(std::move(vfs)), route_(std::move(route)), origin_(origin) {
    if (const char* test = std::getenv("OPENRTS_TEST_STORES")) test_share_ = std::atof(test) / 100.0;
}

StoresView::~StoresView() {
    if (loading_.valid()) loading_.wait();
    for (auto& [_, m] : models_)
        if (m.loading.valid()) m.loading.wait();
}

void StoresView::set_origin(const formats::RoutePosition& origin) {
    origin_ = origin;
    for (auto& laid : laid_) laid = {};
}

void StoresView::load(std::vector<assets::RouteStore> places) {
    if (places.empty() || loading_.valid() || loaded_.stores) return;
    loading_ = std::async(std::launch::async, [vfs = vfs_, route = route_, places = std::move(places)] {
        const core::LoadSlot load_slot; // the loading threads' budget
        return core::guarded_job(
            [&] {
                const CargoCatalog catalog(vfs, route);
                Loaded out;
                out.kinds = catalog.kinds;
                auto stores = industry::load_stores(*vfs, route, places, catalog.kinds, catalog.objects, &out.problems);
                for (const auto& store : stores) {
                    std::optional<core::VirtualPath> path;
                    if (store.look != Store::Look::heap) {
                        path = store.shape;
                    } else if (const auto* kind = catalog.kinds.find(store.kind)) {
                        if (const auto texture = catalog.texture(*kind))
                            path = renderer::store_heap_path(route, store.place.tile_x, store.place.tile_z, store.place.uid, texture->filename());
                    }
                    out.models.push_back(std::move(path));
                }
                out.stores = std::make_shared<const std::vector<Store>>(std::move(stores));
                return out;
            },
            [](const std::string& error) {
                Loaded none;
                none.stores = std::make_shared<const std::vector<Store>>();
                none.problems.push_back(error);
                return none;
            });
    });
}

void StoresView::take_loaded() {
    if (!loading_.valid() || loading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    loaded_ = loading_.get();
    for (const auto& problem : loaded_.problems) std::cout << trf("an open store is left out: %s", problem.c_str()) << std::endl;
    stocks_ = industry::StoreStocks(loaded_.stores);
    laid_.resize(loaded_.stores->size());
    if (!stocks_.empty()) std::cout << trf("open stores: %zu", loaded_.stores->size()) << std::endl;
    if (!kept_.empty()) restore(std::exchange(kept_, {}));
    if (test_share_)
        for (std::size_t i = 0; i < laid_.size(); ++i) stocks_.set(i, *test_share_);
}

std::vector<industry::StoreLoad> StoresView::loads_of(const simulation::CarCargo& cargo) const {
    std::vector<industry::StoreLoad> out;
    for (const auto& load : cargo.loads()) {
        std::string id = load.object;
        if (id.empty()) {
            const auto* kind = loaded_.kinds.find(load.cargo);
            if (!kind) continue; // the loaded file's own, not named
            id = kind->id;
        }
        out.push_back({.cargo = std::move(id), .mass = load.mass});
    }
    return out;
}

void StoresView::step(const double elapsed, const TrainView& trains, const industry::WorksStocks* works) {
    take_loaded();
    if (stocks_.empty()) return;
    if (trains.loading_game()) {
        cars_.clear(); // put back with their loads: nothing was worked
        return;
    }
    since_look_ += elapsed;
    if (since_look_ < 1.0) return;
    if (!test_share_) stocks_.run(since_look_);
    since_look_ = 0.0;
    std::map<std::uint64_t, std::vector<industry::StoreLoad>> now;
    for (const auto& car : trains.worked_cars()) {
        auto loads = loads_of(*car.cargo);
        if (const auto before = cars_.find(car.id); before != cars_.end()) (void)stocks_.worked(before->second, loads, car.x, car.z);
        now.emplace(car.id, std::move(loads));
    }
    cars_ = std::move(now);
    if (works && !test_share_) (void)works->fill(stocks_);
}

std::string StoresView::save() const { return !kept_.empty() ? kept_ : stocks_.empty() ? std::string() : stocks_.text(); }

void StoresView::restore(const std::string& text) {
    cars_.clear();
    if (!loaded_.stores) {
        kept_ = text;
        return;
    }
    std::string error;
    if (!stocks_.read(text.empty() ? "{}" : text, error)) std::cout << trf("saved game: the open stores: %s", error.c_str()) << std::endl;
}

void StoresView::tell(const Told& told) {
    take_loaded();
    if (test_share_) return;
    for (const auto& [at, share] : told)
        if (const auto store = stocks_.find(std::get<0>(at), std::get<1>(at), std::get<2>(at))) stocks_.set(*store, share);
}

renderer::RenderModel* StoresView::model(const core::VirtualPath& path, renderer::ModelLibrary& library) {
    if (auto* found = library.find(path)) return found;
    if (library.pending(path)) return nullptr;
    auto& m = models_[path.key()];
    if (m.failed) return nullptr;
    // Asked for again, should the library have let it go.
    if (!m.loading.valid()) {
        m.loading = std::async(std::launch::async, [vfs = vfs_, path] {
            const core::LoadSlot load_slot;
            return renderer::load_model_asset(*vfs, path, {});
        });
    }
    if (m.loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto asset = m.loading.get();
        if (asset.ok()) {
            library.add(std::move(asset));
        } else {
            m.failed = true;
            std::cout << trf("an open store's model %s: %s", path.str().c_str(), asset.error.c_str()) << std::endl;
        }
    }
    return nullptr;
}

void StoresView::lay(const std::size_t i, const Ground& ground) {
    const auto& store = (*loaded_.stores)[i];
    auto& laid = laid_[i];
    const auto base = renderer::placement_transform(placement(store.place), origin_);
    const float own = base[3].y;
    bool missing = false;
    // A point of the store's ground, on the terrain (its own height where there is none).
    const auto on_ground = [&](const float x, const float z) {
        glm::vec3 at{base * glm::vec4{x, 0.0f, z, 1.0f}};
        const auto height = ground ? ground(at) : std::nullopt;
        missing = missing || !height;
        at.y = height.value_or(own);
        return at;
    };
    laid.spots.clear();
    const auto turned = glm::mat4{glm::mat3{base}};
    if (store.look == Store::Look::heap) {
        laid.spots.push_back(base); // its model is made on the terrain
    } else {
        const glm::vec3 foot{(store.box.low[0] + store.box.high[0]) * 0.5f, store.box.low[1], (store.box.low[2] + store.box.high[2]) * 0.5f};
        const float tall = store.box.high[1] - store.box.low[1];
        glm::vec3 at{0.0f};
        for (std::uint32_t k = 0; k < store.most(); ++k) {
            const auto spot = store.spot(k);
            if (spot.tier == 0) at = on_ground(spot.x, spot.z);
            laid.spots.push_back(glm::translate(glm::mat4{1.0f}, at + glm::vec3{0.0f, static_cast<float>(spot.tier) * tall, 0.0f}) * turned
                                 * glm::translate(glm::mat4{1.0f}, -foot));
        }
    }
    laid.on_ground = !missing || laid.on_ground;
}

void StoresView::submit(renderer::ModelRenderer& renderer, renderer::ModelLibrary& library, const Ground& ground, const renderer::Frustum* frustum,
                        const glm::vec3& eye, const float draw_distance) {
    if (!loaded_.stores) return;
    for (std::size_t i = 0; i < laid_.size(); ++i) {
        const auto& store = (*loaded_.stores)[i];
        const auto& path = loaded_.models[i];
        const auto share = stocks_.share(i);
        if (!path || share <= 0.0) continue;
        auto& laid = laid_[i];
        if (laid.radius == 0.0f) {
            laid.centre = glm::vec3{renderer::placement_transform(placement(store.place), origin_)[3]};
            laid.radius = std::hypot(store.place.width, store.place.length) * 0.5f + store.tall * static_cast<float>(store.tiers) + 10.0f;
        }
        if (draw_distance > 0.0f && glm::distance(laid.centre, eye) > draw_distance + laid.radius) continue;
        if (frustum && !frustum->intersects_sphere(laid.centre, laid.radius)) continue;
        auto* m = model(*path, library);
        if (!m) continue;
        if (!laid.on_ground) lay(i, ground);
        if (laid.spots.empty()) continue;
        if (store.look != Store::Look::goods) {
            // Down into the ground by what is missing: its slopes stay.
            const auto down = glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, -store.tall * (1.0f - Store::height_seen(share)), 0.0f});
            for (const auto& spot : laid.spots) renderer.submit(*m, down * spot);
        } else {
            const auto bounds = m->bounds();
            const auto seen = (std::min)(static_cast<std::size_t>(store.seen(share)), laid.spots.size());
            for (std::size_t k = 0; k < seen; ++k) {
                if (frustum && !frustum->intersects_sphere(glm::vec3{laid.spots[k] * glm::vec4{bounds.center, 1.0f}}, bounds.radius)) continue;
                renderer.submit(*m, laid.spots[k]);
            }
        }
    }
}

bool StoresView::holds_shape(const std::string& key) const {
    return std::any_of(loaded_.models.begin(), loaded_.models.end(), [&](const auto& path) { return path && path->key() == key; });
}

} // namespace openrts::viewer
