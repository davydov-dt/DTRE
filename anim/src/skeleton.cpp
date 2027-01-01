// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/anim/skeleton.hpp>

#include <cmath>

#include <openrts/anim/clip.hpp>

#include "four.hpp"

namespace openrts::anim {

namespace {

[[nodiscard]] bool same_name(const std::string_view a, const std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    const auto low = [](const char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    for (std::size_t i = 0; i < a.size(); ++i)
        if (low(a[i]) != low(b[i])) return false;
    return true;
}

} // namespace

glm::mat4 Matrix34::matrix() const noexcept { return glm::transpose(glm::mat4(rows[0], rows[1], rows[2], glm::vec4(0.0f, 0.0f, 0.0f, 1.0f))); }

glm::vec3 Matrix34::point(const glm::vec3& p) const noexcept {
    const glm::vec4 v(p, 1.0f);
    return {glm::dot(rows[0], v), glm::dot(rows[1], v), glm::dot(rows[2], v)};
}

glm::vec3 Matrix34::direction(const glm::vec3& d) const noexcept {
    return {glm::dot(glm::vec3(rows[0]), d), glm::dot(glm::vec3(rows[1]), d), glm::dot(glm::vec3(rows[2]), d)};
}

Matrix34 matrix34(const Transform& t) noexcept {
    const auto& q = t.turn;
    const float x2 = q.x + q.x, y2 = q.y + q.y, z2 = q.z + q.z;
    const float xx = q.x * x2, xy = q.x * y2, xz = q.x * z2;
    const float yy = q.y * y2, yz = q.y * z2, zz = q.z * z2;
    const float wx = q.w * x2, wy = q.w * y2, wz = q.w * z2;
    Matrix34 out;
    out.rows[0] = {(1.0f - (yy + zz)) * t.scale.x, (xy - wz) * t.scale.y, (xz + wy) * t.scale.z, t.move.x};
    out.rows[1] = {(xy + wz) * t.scale.x, (1.0f - (xx + zz)) * t.scale.y, (yz - wx) * t.scale.z, t.move.y};
    out.rows[2] = {(xz - wy) * t.scale.x, (yz + wx) * t.scale.y, (1.0f - (xx + yy)) * t.scale.z, t.move.z};
    return out;
}

Matrix34 matrix34(const glm::mat4& m) noexcept {
    const auto t = glm::transpose(m);
    Matrix34 out;
    for (int r = 0; r < 3; ++r) out.rows[r] = t[r];
    return out;
}

Matrix34 operator*(const Matrix34& a, const Matrix34& b) noexcept {
    using detail::each;
    const auto x = detail::load(&b.rows[0].x), y = detail::load(&b.rows[1].x), z = detail::load(&b.rows[2].x);
    Matrix34 out;
    for (int r = 0; r < 3; ++r) {
        const auto row = detail::load(&a.rows[r].x);
        detail::store(&out.rows[r].x, each<0>(row) * x + each<1>(row) * y + each<2>(row) * z);
        out.rows[r].w += a.rows[r].w;
    }
    return out;
}

Matrix34 inverse(const Matrix34& m) noexcept {
    const glm::dvec3 a(m.rows[0]), b(m.rows[1]), c(m.rows[2]);
    const glm::dvec3 move(m.rows[0].w, m.rows[1].w, m.rows[2].w);
    const auto bc = glm::cross(b, c), ca = glm::cross(c, a), ab = glm::cross(a, b);
    const double d = glm::dot(a, bc);
    if (!(std::abs(d) > 1e-30)) return {};
    Matrix34 out;
    for (int r = 0; r < 3; ++r) {
        const glm::dvec3 row(bc[r] / d, ca[r] / d, ab[r] / d);
        out.rows[r] = glm::vec4(glm::vec3(row), static_cast<float>(-glm::dot(row, move)));
    }
    return out;
}

Transform transform_of(const Matrix34& m) noexcept {
    Transform out;
    out.move = {m.rows[0].w, m.rows[1].w, m.rows[2].w};
    glm::vec3 x(m.rows[0].x, m.rows[1].x, m.rows[2].x), y(m.rows[0].y, m.rows[1].y, m.rows[2].y), z(m.rows[0].z, m.rows[1].z, m.rows[2].z);
    out.scale = {glm::length(x), glm::length(y), glm::length(z)};
    if (!(out.scale.x > 1e-12f) || !(out.scale.y > 1e-12f) || !(out.scale.z > 1e-12f)) return out;
    if (glm::dot(glm::cross(x, y), z) < 0.0f) out.scale.x = -out.scale.x;
    x /= out.scale.x;
    y /= out.scale.y;
    z /= out.scale.z;
    // Square to one another again.
    y = glm::normalize(y - x * glm::dot(x, y));
    z = glm::cross(x, y);
    out.turn = glm::normalize(glm::quat_cast(glm::mat3(x, y, z)));
    return out;
}

std::int32_t Rig::joint(const std::string_view name) const noexcept {
    for (std::size_t i = 0; i < joints.size(); ++i)
        if (same_name(joints[i].name, name)) return static_cast<std::int32_t>(i);
    return -1;
}

std::shared_ptr<const Clip> Rig::clip(const std::string_view name) const noexcept {
    for (const auto& c : clips)
        if (same_name(c->name, name)) return c;
    return nullptr;
}

} // namespace openrts::anim
