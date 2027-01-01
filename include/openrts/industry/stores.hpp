// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Open stores of goods (docs/cargo.md, "Open stores"; a tester's idea,
// 2026-12-30): a transfer named orts_store_<cargo> is a store's ground, and
// what lies on it is seen, more or less of it as the store is full. What a
// store is and how much it holds (load_stores), how its goods stand
// (Store::spot), and its stock as the cars near it are loaded and unloaded
// (StoreStocks). The server keeps the stocks of a network game, the game its
// own; a stock is only seen: a pickup never runs out of it, as in RTS.

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/assets/route_pickups.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/cargo.hpp>

namespace openrts::industry {

struct Store {
    enum class Look : std::uint8_t {
        heap,       // openRTS's own heap of a bulk kind over its ground (assets/store_heap.hpp)
        heap_shape, // a heap's own model, let down into the ground by what is missing
        goods,      // a model set out in rows by its bounding box
    };
    assets::RouteStore place;
    Look look = Look::heap;
    std::uint16_t kind{};              // the bulk kind's code, 0 none known
    std::string cargo;                 // the kind's id, or the cargo object's; "" not known
    std::string name;                  // the cargo object's name, "" for a kind
    std::vector<std::string> objects;  // the cargo objects of its model (ids, lower case)
    core::VirtualPath shape;           // heap_shape, goods
    formats::CargoBox box;             // its bounding box, in its space
    std::uint32_t columns = 1, rows = 1, tiers = 1; // along the ground's x and z, up
    float step_x{}, step_z{};          // m from one to the next
    float tall{};                      // m: the heap's when full, the model's
    double capacity{};                 // kg when full; 0 not known

    // Of all its goods, how many are seen at that share (0..1): one at
    // least while anything is left.
    [[nodiscard]] std::uint32_t most() const noexcept { return columns * rows * tiers; }
    [[nodiscard]] std::uint32_t seen(double share) const noexcept;
    // The k-th's middle on the ground, m from the store's, and its tier:
    // stack by stack, row by row, so the last come go first.
    struct Spot {
        float x{}, z{};
        std::uint32_t tier{};
    };
    [[nodiscard]] Spot spot(std::uint32_t k) const noexcept;
    // How much of a heap's height stands over the ground at that share: its
    // slopes stay, so it goes down slower than its mass.
    [[nodiscard]] static float height_seen(double share) noexcept;
};

// The stores of those transfers, in their order; one whose name says nothing
// the game has is left out, with the reason in `problems` (a line each).
// The name is, in this order: a bulk kind's id (coal, wheat); a cargo
// object's id or its model's name (RTSObjects.dat); a model's file name in
// the route's SHAPES, GLOBAL/SHAPES or TRAINS/OBJECTS. "_x3" after it: goods
// three high (else as many as RTSObjects.dat's Stackable says).
[[nodiscard]] std::vector<Store> load_stores(const core::Vfs& vfs, const core::VirtualPath& route, std::span<const assets::RouteStore> places,
                                             const formats::CargoKinds& kinds, const std::vector<formats::CargoObject>& objects,
                                             std::vector<std::string>* problems = nullptr);

// One load of a car: its kind's id or its cargo object's, and kg.
struct StoreLoad {
    std::string cargo;
    double mass{};
};

class StoreStocks {
public:
    StoreStocks() = default;
    explicit StoreStocks(std::shared_ptr<const std::vector<Store>> stores);

    // A store nobody works at goes back to this share by itself, from empty
    // or full, at the whole of it in so many seconds.
    static constexpr double usual = 0.7;
    static constexpr double whole_in = 3.0 * 3600.0;
    // A car this near takes from the store, or adds to it (the nearest of its cargo), m.
    static constexpr double reach = 500.0;

    [[nodiscard]] bool empty() const noexcept { return shares_.empty(); }
    [[nodiscard]] const std::vector<Store>& stores() const noexcept;
    [[nodiscard]] double share(std::size_t store) const noexcept { return store < shares_.size() ? shares_[store] : 0.0; }
    void set(std::size_t store, double share);
    [[nodiscard]] std::optional<std::size_t> find(std::int32_t tile_x, std::int32_t tile_z, std::uint32_t uid) const;

    // A car's loads were `before` and are `now`: what it took, a store near
    // it gave; what it gave, a store took. Its place: m east and north of
    // the middle of the tile 0,0. True: some store's stock moved.
    bool worked(std::span<const StoreLoad> before, std::span<const StoreLoad> now, double x, double z);
    void run(double seconds);

    // {stores: {"<tile x>,<tile z>,<UiD>": 0.55, ...}}: those not at the usual share.
    [[nodiscard]] std::string text() const;
    bool read(std::string_view text, std::string& error); // the rest of them at the usual one

private:
    std::shared_ptr<const std::vector<Store>> stores_;
    std::vector<double> shares_;
};

} // namespace openrts::industry
