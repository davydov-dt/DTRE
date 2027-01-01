// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where openRTS's grass does not grow (docs/grass.md): under the objects
// standing on the ground (platforms, buildings, fences, yards), as boxes
// in route metres (tile * 2048 + the tile's own metres). The viewer sets
// them from the objects placed around the camera; the grass grows again
// when they change.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace openrts::renderer {

class GrassBlockers {
public:
    // A box's footprint: its middle, its first axis (a unit vector; the
    // second at right angles), its half sizes along them, m.
    void add(double cx, double cz, double ax, double az, double half_a, double half_b);
    // Whether (x, z) is under a box (`margin` m round each).
    [[nodiscard]] bool covers(double x, double z, double margin = 0.2) const;
    [[nodiscard]] std::size_t size() const noexcept { return boxes_.size(); }
    // A sum over the boxes of the cells the rectangle [x0, x1) x [z0, z1)
    // touches: the same sum, the same boxes there. The grass grows again
    // only where it changed, not all of it when a model near the eye loads.
    [[nodiscard]] std::uint64_t area_sum(double x0, double z0, double x1, double z1) const;

private:
    struct Box {
        double cx, cz, ax, az, half_a, half_b;
    };
    static constexpr double cell = 16.0;
    [[nodiscard]] static std::uint64_t key(std::int64_t cx, std::int64_t cz) noexcept;
    std::vector<Box> boxes_;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells_;
    std::unordered_map<std::uint64_t, std::uint64_t> sums_; // a cell's boxes' hashes added up
};

void set_grass_blockers(std::shared_ptr<const GrassBlockers> blockers);
[[nodiscard]] std::shared_ptr<const GrassBlockers> grass_blockers();
// Counts each set_grass_blockers.
[[nodiscard]] std::uint64_t grass_blockers_generation();

} // namespace openrts::renderer
