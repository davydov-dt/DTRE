// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A transform of a column vector, a 3×3 and a move, in the double numbers
// the importers of other programs' models count in (model_builder.hpp).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

namespace openrts::assets::detail {

struct Affine {
    double m[3][4]{{1.0, 0.0, 0.0, 0.0}, {0.0, 1.0, 0.0, 0.0}, {0.0, 0.0, 1.0, 0.0}};

    // No number in it a model could not have, nor a float hold.
    [[nodiscard]] bool finite() const {
        for (const auto& row : m)
            for (const double x : row)
                if (!(std::abs(x) < 1e12)) return false;
        return true;
    }
};

[[nodiscard]] inline Affine operator*(const Affine& a, const Affine& b) {
    Affine out;
    for (std::size_t r = 0; r < 3; ++r)
        for (std::size_t c = 0; c < 4; ++c) {
            double sum = c == 3 ? a.m[r][3] : 0.0;
            for (std::size_t k = 0; k < 3; ++k) sum += a.m[r][k] * b.m[k][c];
            out.m[r][c] = sum;
        }
    return out;
}

[[nodiscard]] inline std::array<double, 3> operator*(const Affine& a, const std::array<double, 3>& p) {
    std::array<double, 3> out;
    for (std::size_t r = 0; r < 3; ++r) out[r] = a.m[r][0] * p[0] + a.m[r][1] * p[1] + a.m[r][2] * p[2] + a.m[r][3];
    return out;
}

// Of the 3×3 alone: its cofactors, as [row][column] (a normal turns by them).
[[nodiscard]] inline Affine cofactors(const Affine& a) {
    Affine out;
    for (std::size_t r = 0; r < 3; ++r)
        for (std::size_t c = 0; c < 3; ++c) {
            const auto r1 = (r + 1) % 3, r2 = (r + 2) % 3, c1 = (c + 1) % 3, c2 = (c + 2) % 3;
            out.m[r][c] = a.m[r1][c1] * a.m[r2][c2] - a.m[r1][c2] * a.m[r2][c1];
        }
    return out;
}

[[nodiscard]] inline double determinant(const Affine& a) {
    const auto c = cofactors(a);
    return a.m[0][0] * c.m[0][0] + a.m[0][1] * c.m[0][1] + a.m[0][2] * c.m[0][2];
}

[[nodiscard]] inline std::optional<Affine> inverse(const Affine& a) {
    const double d = determinant(a);
    if (!std::isfinite(d) || std::abs(d) < 1e-300) return std::nullopt;
    const auto c = cofactors(a);
    Affine out;
    for (std::size_t r = 0; r < 3; ++r)
        for (std::size_t k = 0; k < 3; ++k) out.m[r][k] = c.m[k][r] / d;
    for (std::size_t r = 0; r < 3; ++r) out.m[r][3] = -(out.m[r][0] * a.m[0][3] + out.m[r][1] * a.m[1][3] + out.m[r][2] * a.m[2][3]);
    return out;
}

// Its 3×3 without the stretch and the slant, in place: x as it points, y
// square to it, z square to both (so a mirrored one is mirrored no more).
// False for a flat one. `scaled`: it stretched.
inline bool make_rigid(Affine& a, bool& scaled) {
    auto& r = a.m;
    for (std::size_t c = 0; c < 2; ++c) {
        double length = std::sqrt(r[0][c] * r[0][c] + r[1][c] * r[1][c] + r[2][c] * r[2][c]);
        if (!(length > 1e-9) || !std::isfinite(length)) return false;
        if (std::abs(length - 1.0) > 1e-3) scaled = true;
        for (std::size_t k = 0; k < 3; ++k) r[k][c] /= length;
        if (c == 0) continue;
        const double along = r[0][1] * r[0][0] + r[1][1] * r[1][0] + r[2][1] * r[2][0];
        for (std::size_t k = 0; k < 3; ++k) r[k][1] -= along * r[k][0];
        length = std::sqrt(r[0][1] * r[0][1] + r[1][1] * r[1][1] + r[2][1] * r[2][1]);
        if (!(length > 1e-6)) return false;
        for (std::size_t k = 0; k < 3; ++k) r[k][1] /= length;
    }
    if (std::abs(std::sqrt(r[0][2] * r[0][2] + r[1][2] * r[1][2] + r[2][2] * r[2][2]) - 1.0) > 1e-3) scaled = true;
    for (std::size_t k = 0; k < 3; ++k) r[k][2] = r[(k + 1) % 3][0] * r[(k + 2) % 3][1] - r[(k + 2) % 3][0] * r[(k + 1) % 3][1];
    return true;
}

// A turn's 3×3 as a quaternion (x y z w).
[[nodiscard]] inline std::array<double, 4> quaternion_of(const Affine& a) {
    const auto& r = a.m;
    std::array<double, 4> q{0.0, 0.0, 0.0, 1.0};
    const double trace = r[0][0] + r[1][1] + r[2][2];
    if (trace > 0.0) {
        const double s = std::sqrt(trace + 1.0) * 2.0;
        return {(r[2][1] - r[1][2]) / s, (r[0][2] - r[2][0]) / s, (r[1][0] - r[0][1]) / s, 0.25 * s};
    }
    std::size_t i = r[1][1] > r[0][0] ? 1 : 0;
    if (r[2][2] > r[i][i]) i = 2;
    const auto j = (i + 1) % 3, k = (i + 2) % 3;
    const double s = std::sqrt((std::max)(0.0, r[i][i] - r[j][j] - r[k][k] + 1.0)) * 2.0;
    if (!(s > 0.0)) return q;
    q[i] = 0.25 * s;
    q[j] = (r[j][i] + r[i][j]) / s;
    q[k] = (r[k][i] + r[i][k]) / s;
    q[3] = (r[k][j] - r[j][k]) / s;
    return q;
}

// The turn in a transform's 3×3; `scaled`: it stretches too. None for a
// mirrored or flat one.
[[nodiscard]] inline std::optional<std::array<double, 4>> turn_of(Affine a, bool& scaled) {
    if (determinant(a) < 0.0 || !make_rigid(a, scaled)) return std::nullopt;
    return quaternion_of(a);
}

// Turned by a quaternion (x y z w), stretched, moved.
[[nodiscard]] inline Affine placed(const std::array<double, 3>& move, const std::array<double, 4>& q, const std::array<double, 3>& size) {
    const auto [x, y, z, w] = q;
    Affine out;
    const double r[3][3]{{1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)},
                         {2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)},
                         {2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)}};
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t k = 0; k < 3; ++k) out.m[i][k] = r[i][k] * size[k];
        out.m[i][3] = move[i];
    }
    return out;
}

} // namespace openrts::assets::detail
