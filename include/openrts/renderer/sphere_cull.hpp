// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/renderer/frustum.hpp>

namespace openrts::renderer {

// Bounding spheres side by side, for cull_spheres().
struct SphereList {
    std::vector<float> x, y, z, radius;

    [[nodiscard]] std::size_t size() const noexcept { return x.size(); }
    void resize(const std::size_t count) {
        for (auto* part : {&x, &y, &z, &radius}) part->resize(count);
    }
    void set(const std::size_t k, const glm::vec3& centre, const float r) noexcept {
        x[k] = centre.x;
        y[k] = centre.y;
        z[k] = centre.z;
        radius[k] = r;
    }
    // One never seen (nothing there yet).
    void set_nowhere(const std::size_t k) noexcept { set(k, glm::vec3{1e18f, 0.0f, 0.0f}, 0.0f); }
};

struct SeenSphere {
    std::uint32_t index = 0;
    bool in_view = true; // else near, out of view
};

// Those of `spheres` in view, in their order: no farther than
// `draw_distance` from the eye over the ground (their radius on top) and
// meeting the frustum (Frustum::intersects_sphere); with `near_distance`
// over 0 those out of the frustum but nearer than it too. The tests are the
// plain ones to the bit, four spheres at a time.
void cull_spheres(const SphereList& spheres, const Frustum& frustum, const glm::vec3& eye, float draw_distance, float near_distance,
                  std::vector<SeenSphere>& seen);

} // namespace openrts::renderer
