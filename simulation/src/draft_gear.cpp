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

const DraftGearProfile* draft_gear_profile(const formats::DraftGear gear) noexcept {
    switch (gear) {
    case formats::DraftGear::sh1tm: return &sh1tm_sergeev();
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

} // namespace openrts::simulation
