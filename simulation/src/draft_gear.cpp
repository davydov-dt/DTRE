// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/draft_gear.hpp>

#include <algorithm>
#include <array>

namespace openrts::simulation {
namespace {

using Point = std::pair<double, double>;

// The curve at x (points by x; at a repeated x the last one: the force
// reached there). Past the last point: its force.
[[nodiscard]] double curve_at(const std::span<const Point> points, const double x) noexcept {
    if (points.empty()) return 0.0;
    if (x <= points.front().first) {
        double at = points.front().second;
        for (const auto& p : points) {
            if (p.first > points.front().first) break;
            at = p.second;
        }
        return at;
    }
    for (std::size_t i = 1; i < points.size(); ++i) {
        const auto& a = points[i - 1];
        const auto& b = points[i];
        if (x > b.first) continue;
        if (b.first <= a.first) return b.second;
        return a.second + (b.second - a.second) * (x - a.first) / (b.first - a.first);
    }
    return points.back().second;
}

// Sergeev, table 2.1 (x m, F N).
constexpr std::array<Point, 4> sergeev_loading{{{0.000, 0.0}, {0.000, 200000.0}, {0.040, 800000.0}, {0.070, 2000000.0}}};
// E F G, by x.
constexpr std::array<Point, 3> sergeev_return{{{0.000, 0.0}, {0.060, 148000.0}, {0.070, 400000.0}}};
// Osipov, figure 3 (read off the graph by testers).
constexpr std::array<Point, 7> osipov_loading{{{0.000, 200000.0},
                                               {0.020, 500000.0},
                                               {0.040, 900000.0},
                                               {0.050, 1100000.0},
                                               {0.060, 1300000.0},
                                               {0.066, 1600000.0},
                                               {0.070, 2500000.0}}};

// The passenger gears' estimates (draft_gear.hpp), every 10 mm.
constexpr std::array<Point, 9> r2p_loading{{{0.000, 0.0},
                                            {0.000, 20000.0},
                                            {0.010, 29000.0},
                                            {0.020, 68000.0},
                                            {0.030, 148000.0},
                                            {0.040, 276000.0},
                                            {0.050, 457000.0},
                                            {0.060, 697000.0},
                                            {0.070, 1000000.0}}};
constexpr std::array<Point, 8> r2p_return{{{0.000, 0.0},
                                           {0.010, 5000.0},
                                           {0.020, 29000.0},
                                           {0.030, 75000.0},
                                           {0.040, 150000.0},
                                           {0.050, 257000.0},
                                           {0.060, 398000.0},
                                           {0.070, 576000.0}}};
constexpr std::array<Point, 10> r5p_loading{{{0.000, 0.0},
                                             {0.000, 20000.0},
                                             {0.010, 112000.0},
                                             {0.020, 230000.0},
                                             {0.030, 362000.0},
                                             {0.040, 504000.0},
                                             {0.050, 652000.0},
                                             {0.060, 807000.0},
                                             {0.070, 967000.0},
                                             {0.080, 1131000.0}}};
constexpr std::array<Point, 9> r5p_return{{{0.000, 0.0},
                                           {0.010, 52000.0},
                                           {0.020, 120000.0},
                                           {0.030, 196000.0},
                                           {0.040, 277000.0},
                                           {0.050, 361000.0},
                                           {0.060, 450000.0},
                                           {0.070, 541000.0},
                                           {0.080, 635000.0}}};

} // namespace

double DraftGearProfile::loading_at(const double x) const noexcept {
    return curve_at(loading, (std::min)(x, stroke));
}

double DraftGearProfile::unloading_at(const double x) const noexcept {
    if (x > stroke) return curve_at(unloading, stroke);
    // At x = 0 the gear gives nothing back (G), whatever the preload holds.
    if (x <= 0.0) return 0.0;
    return curve_at(unloading, x);
}

const DraftGearProfile& sh1tm_sergeev() noexcept {
    static const DraftGearProfile profile{.name = "Ш-1-ТМ (Сергеев)",
                                          .stroke = 0.070,
                                          .loading = sergeev_loading,
                                          .unloading = sergeev_return};
    return profile;
}

const DraftGearProfile& sh1tm_osipov_loading() noexcept {
    static const DraftGearProfile profile{.name = "Ш-1-ТМ (Осипов, только сжатие)",
                                          .stroke = 0.070,
                                          .loading = osipov_loading,
                                          .unloading = {}};
    return profile;
}

const DraftGearProfile& r2p_estimate() noexcept {
    static const DraftGearProfile profile{.name = "Р-2П (оценка)", .stroke = 0.070, .loading = r2p_loading, .unloading = r2p_return};
    return profile;
}

const DraftGearProfile& r5p_estimate() noexcept {
    static const DraftGearProfile profile{.name = "Р-5П (оценка)", .stroke = 0.080, .loading = r5p_loading, .unloading = r5p_return};
    return profile;
}

const DraftGearProfile* draft_gear_profile(const formats::DraftGear gear) noexcept {
    switch (gear) {
    case formats::DraftGear::sh1tm: return &sh1tm_sergeev();
    case formats::DraftGear::r2p: return &r2p_estimate();
    case formats::DraftGear::r5p: return &r5p_estimate();
    default: return nullptr;
    }
}

double draft_gear_force(const DraftGearProfile& profile, DraftGearState& state, double x, const double rate,
                        const double damping, const double structure) noexcept {
    x = (std::max)(x, 0.0);
    // Past the stroke the metal stops and the frames: their stiffness on
    // the overrun, over both curves' end forces.
    const double overrun = structure * (std::max)(x - profile.stroke, 0.0);
    const double lower = profile.unloading_at(x) + overrun;
    const double upper = (std::max)(profile.loading_at(x) + overrun, lower);
    // The wedges stuck: the force follows x at the frames' stiffness, held
    // between the curves (on a curve the gear slides along it).
    const double stuck_force = state.force + structure * (x - state.x);
    state.force = std::clamp(stuck_force, lower, upper);
    state.x = x;
    const bool sticking = state.force > lower && state.force < upper;
    if (!sticking || damping <= 0.0) return state.force;
    return std::clamp(state.force + damping * rate, lower, upper);
}

double draft_gears_in_series(const DraftGearProfile& a, DraftGearState& a_state, const DraftGearProfile& b,
                             DraftGearState& b_state, double travel, const double rate, const double damping,
                             const double structure) noexcept {
    travel = (std::max)(travel, 0.0);
    double low = 0.0, high = travel;
    for (int i = 0; i < 40; ++i) {
        const double mid = 0.5 * (low + high);
        auto try_a = a_state;
        auto try_b = b_state;
        const double fa = draft_gear_force(a, try_a, mid, rate * 0.5, damping, structure);
        const double fb = draft_gear_force(b, try_b, travel - mid, rate * 0.5, damping, structure);
        (fa < fb ? low : high) = mid;
    }
    const double split = 0.5 * (low + high);
    const double fa = draft_gear_force(a, a_state, split, rate * 0.5, damping, structure);
    const double fb = draft_gear_force(b, b_state, travel - split, rate * 0.5, damping, structure);
    return 0.5 * (fa + fb);
}

} // namespace openrts::simulation
