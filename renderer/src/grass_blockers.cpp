// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/grass_blockers.hpp>

#include <algorithm>
#include <cmath>
#include <mutex>

namespace openrts::renderer {

std::uint64_t GrassBlockers::key(const std::int64_t cx, const std::int64_t cz) noexcept {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(cx)) << 32) | static_cast<std::uint32_t>(cz);
}

namespace {

std::uint64_t mix(std::uint64_t h) noexcept {
    h += 0x9E3779B97F4A7C15ull;
    h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
    return h ^ (h >> 31);
}

// A box to a number: its place and sizes to the centimetre, its axis to 1e-4.
std::uint64_t box_hash(const double cx, const double cz, const double ax, const double az, const double half_a, const double half_b) noexcept {
    std::uint64_t h = 0;
    for (const auto v : {std::llround(cx * 100.0), std::llround(cz * 100.0), std::llround(ax * 1e4), std::llround(az * 1e4), std::llround(half_a * 100.0),
                         std::llround(half_b * 100.0)})
        h = mix(h ^ static_cast<std::uint64_t>(v));
    return h;
}

} // namespace

void GrassBlockers::add(const double cx, const double cz, const double ax, const double az, const double half_a, const double half_b) {
    const auto index = static_cast<std::uint32_t>(boxes_.size());
    boxes_.push_back({cx, cz, ax, az, half_a, half_b});
    const auto hash = box_hash(cx, cz, ax, az, half_a, half_b);
    // The cells its bounding square touches.
    const double reach = std::abs(ax) * half_a + std::abs(az) * half_b + 1.0;
    const double reach_z = std::abs(az) * half_a + std::abs(ax) * half_b + 1.0;
    const auto x0 = static_cast<std::int64_t>(std::floor((cx - reach) / cell)), x1 = static_cast<std::int64_t>(std::floor((cx + reach) / cell));
    const auto z0 = static_cast<std::int64_t>(std::floor((cz - reach_z) / cell)), z1 = static_cast<std::int64_t>(std::floor((cz + reach_z) / cell));
    for (auto z = z0; z <= z1; ++z)
        for (auto x = x0; x <= x1; ++x) {
            cells_[key(x, z)].push_back(index);
            sums_[key(x, z)] += hash; // added: the boxes' order does not count
        }
}

std::uint64_t GrassBlockers::area_sum(const double x0, const double z0, const double x1, const double z1) const {
    std::uint64_t sum = 0;
    const auto c0 = static_cast<std::int64_t>(std::floor(x0 / cell)), c1 = static_cast<std::int64_t>(std::floor((x1 - 1e-6) / cell));
    const auto r0 = static_cast<std::int64_t>(std::floor(z0 / cell)), r1 = static_cast<std::int64_t>(std::floor((z1 - 1e-6) / cell));
    for (auto z = r0; z <= r1; ++z)
        for (auto x = c0; x <= c1; ++x)
            if (const auto found = sums_.find(key(x, z)); found != sums_.end()) sum += mix(key(x, z) ^ found->second);
    return sum;
}

bool GrassBlockers::covers(const double x, const double z, const double margin) const {
    const auto found = cells_.find(key(static_cast<std::int64_t>(std::floor(x / cell)), static_cast<std::int64_t>(std::floor(z / cell))));
    if (found == cells_.end()) return false;
    for (const auto i : found->second) {
        const auto& b = boxes_[i];
        const double dx = x - b.cx, dz = z - b.cz;
        const double a = dx * b.ax + dz * b.az;
        const double c = -dx * b.az + dz * b.ax;
        if (std::abs(a) <= b.half_a + margin && std::abs(c) <= b.half_b + margin) return true;
    }
    return false;
}

namespace {
std::mutex blockers_mutex;
std::shared_ptr<const GrassBlockers> blockers_set;
std::uint64_t blockers_generation = 0;
} // namespace

void set_grass_blockers(std::shared_ptr<const GrassBlockers> blockers) {
    const std::lock_guard lock(blockers_mutex);
    blockers_set = std::move(blockers);
    ++blockers_generation;
}

std::shared_ptr<const GrassBlockers> grass_blockers() {
    const std::lock_guard lock(blockers_mutex);
    return blockers_set;
}

std::uint64_t grass_blockers_generation() {
    const std::lock_guard lock(blockers_mutex);
    return blockers_generation;
}

} // namespace openrts::renderer
