// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The open stores in the world (docs/cargo.md, "Open stores"): the heaps
// and goods lying on the transfers named orts_store_<cargo>, as much of them
// as the store is full. Single player's stocks are kept here, moved by the
// cars worked near a store; a network game's as its server tells them.

#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/industry/stores.hpp>
#include <openrts/industry/works.hpp>
#include <openrts/renderer/frustum.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/simulation/cargo.hpp>

namespace openrts::viewer {

class TrainView;

class StoresView {
public:
    StoresView(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, const formats::RoutePosition& origin);
    ~StoresView();

    // The scene's origin moved: they are laid out again.
    void set_origin(const formats::RoutePosition& origin);
    // The route's transfers so named (SignalView's walk over the world
    // files): what lies on them is read aside.
    void load(std::vector<assets::RouteStore> places);
    [[nodiscard]] bool empty() const noexcept { return stocks_.empty(); }
    // Read by now (a network game's stocks are for those).
    [[nodiscard]] bool read() {
        take_loaded();
        return loaded_.stores != nullptr;
    }

    // --- Single player: once a second, what the cars took and gave.
    // `works`: the route's, whose own stores are as full as they have in stock.
    void step(double elapsed, const TrainView& trains, const industry::WorksStocks* works);
    // Kept in a saved game: "" none; whether the stores are read yet or not.
    [[nodiscard]] std::string save() const;
    void restore(const std::string& text);

    // --- A network game: the server's, by the transfer (tile x, tile z, UiD).
    using Told = std::map<std::tuple<std::int32_t, std::int32_t, std::uint32_t>, float>;
    void tell(const Told& told);

    using Ground = std::function<std::optional<float>(const glm::vec3&)>; // the terrain's height at a scene point
    void submit(renderer::ModelRenderer& renderer, renderer::ModelLibrary& library, const Ground& ground, const renderer::Frustum* frustum,
                const glm::vec3& eye, float draw_distance);
    // A model one of them uses: the library keeps it.
    [[nodiscard]] bool holds_shape(const std::string& key) const;

private:
    struct Loaded {
        std::shared_ptr<const std::vector<industry::Store>> stores;
        std::vector<std::optional<core::VirtualPath>> models; // by store: its shape or openRTS's heap; none: nothing to draw
        formats::CargoKinds kinds;
        std::vector<std::string> problems;
    };
    struct Model {
        bool failed = false;
        std::future<renderer::StreamedModelAsset> loading;
    };
    // A store as it stands on the ground, made when it is first near.
    struct Laid {
        glm::vec3 centre{0.0f};
        float radius{};
        bool on_ground = false;       // the spots below are made
        std::vector<glm::mat4> spots; // the heap's place, or each piece's
    };
    void take_loaded();
    renderer::RenderModel* model(const core::VirtualPath& path, renderer::ModelLibrary& library);
    void lay(std::size_t store, const Ground& ground);
    [[nodiscard]] std::vector<industry::StoreLoad> loads_of(const simulation::CarCargo& cargo) const;

    std::shared_ptr<const core::Vfs> vfs_;
    core::VirtualPath route_;
    formats::RoutePosition origin_;
    std::future<Loaded> loading_;
    Loaded loaded_;
    industry::StoreStocks stocks_;
    std::string kept_; // restore()'s before the stores are read
    std::vector<Laid> laid_;
    std::map<std::string, Model> models_; // by path key
    double since_look_ = 0.0;
    std::map<std::uint64_t, std::vector<industry::StoreLoad>> cars_; // their loads as last looked at
    // OPENRTS_TEST_STORES=<percent> (automated runs): every store so full.
    std::optional<double> test_share_;
};

} // namespace openrts::viewer
