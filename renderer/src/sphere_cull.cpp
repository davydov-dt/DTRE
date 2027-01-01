// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/sphere_cull.hpp>

#include <glm/geometric.hpp>

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#define OPENRTS_CULL_SSE2 1
#endif

namespace openrts::renderer {

void cull_spheres(const SphereList& spheres, const Frustum& frustum, const glm::vec3& eye, const float draw_distance, const float near_distance,
                  std::vector<SeenSphere>& seen) {
    seen.clear();
    const auto count = spheres.size();
    std::size_t k = 0;
#ifdef OPENRTS_CULL_SSE2
    const auto each = [](const float value) { return _mm_set1_ps(value); };
    struct Plane {
        __m128 x, y, z, w;
    } planes[6];
    for (std::size_t p = 0; p < 6; ++p) {
        const auto& plane = frustum.planes()[p];
        planes[p] = {each(plane.x), each(plane.y), each(plane.z), each(plane.w)};
    }
    const auto eye_x = each(eye.x), eye_y = each(eye.y), eye_z = each(eye.z);
    const auto far_away = each(draw_distance), near_by = each(near_distance), sign = each(-0.0f);
    for (; k + 4 <= count; k += 4) {
        const auto x = _mm_loadu_ps(spheres.x.data() + k);
        const auto z = _mm_loadu_ps(spheres.z.data() + k);
        const auto radius = _mm_loadu_ps(spheres.radius.data() + k);
        const auto dx = _mm_sub_ps(x, eye_x), dz = _mm_sub_ps(z, eye_z);
        const auto dx2 = _mm_mul_ps(dx, dx), dz2 = _mm_mul_ps(dz, dz);
        const auto limit = _mm_add_ps(far_away, radius);
        const auto beyond = _mm_cmpgt_ps(_mm_add_ps(dx2, dz2), _mm_mul_ps(limit, limit));
        if (_mm_movemask_ps(beyond) == 15) continue;
        const auto y = _mm_loadu_ps(spheres.y.data() + k);
        const auto less = _mm_xor_ps(radius, sign);
        auto outside = _mm_setzero_ps();
        for (const auto& plane : planes) {
            const auto along = _mm_add_ps(_mm_add_ps(_mm_mul_ps(plane.x, x), _mm_mul_ps(plane.y, y)), _mm_mul_ps(plane.z, z));
            outside = _mm_or_ps(outside, _mm_cmplt_ps(_mm_add_ps(along, plane.w), less));
        }
        const int out = _mm_movemask_ps(outside);
        int taken = ~out & 15;
        if (near_distance > 0.0f && out != 0) {
            const auto dy = _mm_sub_ps(y, eye_y);
            const auto distance = _mm_sqrt_ps(_mm_add_ps(_mm_add_ps(dx2, _mm_mul_ps(dy, dy)), dz2));
            taken |= _mm_movemask_ps(_mm_cmplt_ps(_mm_sub_ps(distance, radius), near_by));
        }
        taken &= ~_mm_movemask_ps(beyond);
        for (int lane = 0; lane < 4; ++lane)
            if ((taken >> lane & 1) != 0) seen.push_back({static_cast<std::uint32_t>(k + static_cast<std::size_t>(lane)), (out >> lane & 1) == 0});
    }
#endif
    for (; k < count; ++k) {
        const glm::vec3 centre{spheres.x[k], spheres.y[k], spheres.z[k]};
        const float radius = spheres.radius[k];
        const auto dx = centre.x - eye.x, dz = centre.z - eye.z;
        const auto limit = draw_distance + radius;
        if (dx * dx + dz * dz > limit * limit) continue;
        const bool in_view = frustum.intersects_sphere(centre, radius);
        if (in_view || (near_distance > 0.0f && glm::distance(centre, eye) - radius < near_distance)) seen.push_back({static_cast<std::uint32_t>(k), in_view});
    }
}

} // namespace openrts::renderer
