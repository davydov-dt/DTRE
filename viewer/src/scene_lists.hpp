// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/route_streamer.hpp>

#include <chrono>
#include <cstdint>
#include <vector>

namespace openrts::viewer {

// The library's models of the visible instances, each shape's looked up once
// (StreamedInstance::shape): an instance's own lookup hashes its path, and
// ten thousand of them made a frame at each tile's border long.
class ShapeModels {
public:
    ShapeModels(const renderer::RouteStreamer& streamer, renderer::ModelLibrary& library)
        : library_(&library), models_(streamer.shape_count() + 1, nullptr), looked_(models_.size(), 0) {}
    [[nodiscard]] renderer::RenderModel* find(const renderer::StreamedInstance& instance) {
        if (instance.shape == 0) return nullptr;
        if (!looked_[instance.shape]) {
            looked_[instance.shape] = 1;
            models_[instance.shape] = library_->find(instance.source_path);
        }
        return models_[instance.shape];
    }

private:
    renderer::ModelLibrary* library_;
    std::vector<renderer::RenderModel*> models_;
    std::vector<char> looked_;
};

// The visible instances sorted by what is done with them every frame or
// every second (docs/profiling.md, "Scene lists"): lamps, signals, level
// crossings, speed posts, the road traffic's spawners, cargo pickups. Each
// entry is its instance's index in RouteStreamer::visible_instances() and
// its model (null: not in yet; its user looks it up as before).
//
// Built again when the streamer's instances change (tiles in or out, the
// editor's changes: RouteStreamer::visible_revision) or a model leaves the
// library (a pointer held would be gone), at once; when models only come
// in, at most four times a second (a lamp or a pickup of a model just made
// found up to a quarter of a second late). Not looked through every frame:
// a frame went through every instance and looked each one's model up by
// its name (its path's text hashed) in several places.
//
// OPENRTS_SCENE_LISTS=off: every list holds every instance and no model,
// so each user goes through all of them and looks each model up every
// frame, as before (comparisons, docs/profiling.md).
class SceneLists {
public:
    struct Entry {
        std::uint32_t index{};
        renderer::RenderModel* model = nullptr;
    };

    [[nodiscard]] static bool enabled();
    // Built again if it has to be; true when it was.
    bool refresh(const renderer::RouteStreamer& streamer, renderer::ModelLibrary& library);
    void clear();

    // Instances with lamps: their model's or their own (scene Light components).
    [[nodiscard]] const std::vector<Entry>& lamps() const noexcept { return lamps_; }
    [[nodiscard]] const std::vector<Entry>& signals() const noexcept { return signals_; }
    [[nodiscard]] const std::vector<Entry>& crossings() const noexcept { return crossings_; }
    [[nodiscard]] const std::vector<Entry>& posts() const noexcept { return posts_; }
    [[nodiscard]] const std::vector<Entry>& spawners() const noexcept { return spawners_; }
    // World Pickups and objects whose model is one (its .sd's ESD_Pickup_Object).
    [[nodiscard]] const std::vector<Entry>& pickups() const noexcept { return pickups_; }
    // Grows with each build.
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

private:
    std::vector<Entry> lamps_, signals_, crossings_, posts_, spawners_, pickups_;
    std::uint64_t revision_ = 0;
    std::uint64_t visible_revision_ = ~std::uint64_t{0};
    renderer::ModelLibrary::Changes library_{~std::uint64_t{0}, ~std::uint64_t{0}};
    std::chrono::steady_clock::time_point built_{};
};

} // namespace openrts::viewer
