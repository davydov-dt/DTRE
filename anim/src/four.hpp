// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Four numbers at once: a turn, or a move with a fourth nobody reads. The
// processor's own where it is known, plain numbers elsewhere.

#include <array>
#include <cmath>
#include <cstdint>

#include <openrts/anim/skeleton.hpp>

#if defined(_M_X64) || defined(__x86_64__)
#define OPENRTS_ANIM_SSE 1
#include <emmintrin.h>
#endif

namespace openrts::anim::detail {

#ifdef OPENRTS_ANIM_SSE
struct Four {
    __m128 v;
};
[[nodiscard]] inline Four load(const float* p) noexcept { return {_mm_loadu_ps(p)}; }
inline void store(float* p, const Four a) noexcept { _mm_storeu_ps(p, a.v); }
[[nodiscard]] inline Four all(const float x) noexcept { return {_mm_set1_ps(x)}; }
[[nodiscard]] inline Four operator+(const Four a, const Four b) noexcept { return {_mm_add_ps(a.v, b.v)}; }
[[nodiscard]] inline Four operator-(const Four a, const Four b) noexcept { return {_mm_sub_ps(a.v, b.v)}; }
[[nodiscard]] inline Four operator*(const Four a, const Four b) noexcept { return {_mm_mul_ps(a.v, b.v)}; }
// Their product's sum, in all four.
[[nodiscard]] inline Four dot(const Four a, const Four b) noexcept {
    const auto m = _mm_mul_ps(a.v, b.v);
    const auto s = _mm_add_ps(m, _mm_shuffle_ps(m, m, _MM_SHUFFLE(2, 3, 0, 1)));
    return {_mm_add_ps(s, _mm_shuffle_ps(s, s, _MM_SHUFFLE(1, 0, 3, 2)))};
}
// `a` with the sign of `by` (by its first) turned over.
[[nodiscard]] inline Four signed_by(const Four a, const Four by) noexcept { return {_mm_xor_ps(a.v, _mm_and_ps(by.v, _mm_set1_ps(-0.0f)))}; }
[[nodiscard]] inline Four unit(const Four a) noexcept {
    const auto d = dot(a, a);
    // One of nothing stays nothing times a large number: never asked for.
    return {_mm_div_ps(a.v, _mm_sqrt_ps(_mm_max_ps(d.v, _mm_set1_ps(1e-20f))))};
}
[[nodiscard]] inline Four turn_at(const std::array<std::int16_t, 4>& q) noexcept {
    const auto half = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(q.data()));
    return {_mm_mul_ps(_mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(half, half), 16)), _mm_set1_ps(1.0f / 32767.0f))};
}
// The k-th of `a` in all four.
template <int K> [[nodiscard]] inline Four each(const Four a) noexcept { return {_mm_shuffle_ps(a.v, a.v, _MM_SHUFFLE(K, K, K, K))}; }
#else
struct Four {
    float v[4];
};
[[nodiscard]] inline Four load(const float* p) noexcept { return {{p[0], p[1], p[2], p[3]}}; }
inline void store(float* p, const Four a) noexcept {
    for (int i = 0; i < 4; ++i) p[i] = a.v[i];
}
[[nodiscard]] inline Four all(const float x) noexcept { return {{x, x, x, x}}; }
[[nodiscard]] inline Four operator+(const Four a, const Four b) noexcept { return {{a.v[0] + b.v[0], a.v[1] + b.v[1], a.v[2] + b.v[2], a.v[3] + b.v[3]}}; }
[[nodiscard]] inline Four operator-(const Four a, const Four b) noexcept { return {{a.v[0] - b.v[0], a.v[1] - b.v[1], a.v[2] - b.v[2], a.v[3] - b.v[3]}}; }
[[nodiscard]] inline Four operator*(const Four a, const Four b) noexcept { return {{a.v[0] * b.v[0], a.v[1] * b.v[1], a.v[2] * b.v[2], a.v[3] * b.v[3]}}; }
[[nodiscard]] inline Four dot(const Four a, const Four b) noexcept {
    const auto m = a * b;
    return all(m.v[0] + m.v[1] + m.v[2] + m.v[3]);
}
[[nodiscard]] inline Four signed_by(const Four a, const Four by) noexcept { return std::signbit(by.v[0]) ? all(0.0f) - a : a; }
[[nodiscard]] inline Four unit(const Four a) noexcept { return a * all(1.0f / std::sqrt((std::max)(dot(a, a).v[0], 1e-20f))); }
[[nodiscard]] inline Four turn_at(const std::array<std::int16_t, 4>& q) noexcept {
    return Four{{static_cast<float>(q[0]), static_cast<float>(q[1]), static_cast<float>(q[2]), static_cast<float>(q[3])}} * all(1.0f / 32767.0f);
}
template <int K> [[nodiscard]] inline Four each(const Four a) noexcept { return all(a.v[K]); }
#endif

// The turn, and the vectors with what lies behind them (Transform's room).
[[nodiscard]] inline float* turn_in(Transform& t) noexcept { return &t.turn.x; }
[[nodiscard]] inline const float* turn_in(const Transform& t) noexcept { return &t.turn.x; }

// Straight from one turn to another, the short way.
[[nodiscard]] inline Four between(const Four a, const Four b, const float t) noexcept {
    return unit(a * all(1.0f - t) + signed_by(b, dot(a, b)) * all(t));
}

} // namespace openrts::anim::detail
