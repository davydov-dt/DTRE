// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/mist.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::renderer {
namespace {

[[nodiscard]] float smooth(const float from, const float to, const float at) noexcept {
    const float t = std::clamp((at - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

namespace {

// The sun's hours (h, the sunrise after midnight past 24), and how damp the
// season's nights are.
struct Night {
    float sunset = 21.0f, sunrise = 28.5f, damp = 0.75f;
};
[[nodiscard]] Night night_of(const rts::Season season, const SunHours& sun) noexcept {
    Night night;
    if (season == rts::Season::autumn) night = {18.5f, 30.5f, 1.0f};
    if (season == rts::Season::spring) night = {19.5f, 29.5f, 0.85f};
    if (season == rts::Season::winter) night = {16.5f, 32.5f, 0.6f};
    // A file's hours when they make a day (a rise before midnight is negative there).
    const float rise = static_cast<float>(sun.rise / 3600.0), set = static_cast<float>(sun.set / 3600.0);
    if (rise > 1.0f && rise < 11.0f && set > 13.0f && set < 23.5f) {
        night.sunset = set;
        night.sunrise = rise + 24.0f;
    }
    return night;
}

// Noon to noon, 12 .. 36.
[[nodiscard]] float hour_from_noon(const double time_of_day) noexcept {
    constexpr double day = 24.0 * 3600.0;
    double t = std::fmod(time_of_day, day);
    if (t < 0.0) t += day;
    const float hour = static_cast<float>(t / 3600.0);
    return hour < 12.0f ? hour + 24.0f : hour;
}

} // namespace

float night_damp(const rts::Season season, const double time_of_day, const SunHours& sun) noexcept {
    const auto [sunset, sunrise, damp] = night_of(season, sun);
    const float hour = hour_from_noon(time_of_day);
    const float grown = 0.4f * smooth(sunset - 0.5f, sunset + 2.0f, hour) + 0.6f * smooth(sunset, sunrise, hour);
    return damp * grown * (1.0f - smooth(sunrise + 0.5f, sunrise + 3.5f, hour));
}

float morning_damp(const rts::Season season, const double time_of_day, const SunHours& sun) noexcept {
    const float sunrise = night_of(season, sun).sunrise, hour = hour_from_noon(time_of_day);
    return (season == rts::Season::winter ? 0.2f : 1.0f) * smooth(sunrise - 2.2f, sunrise - 0.7f, hour) * (1.0f - smooth(sunrise + 1.2f, sunrise + 2.7f, hour));
}

Mist mist_of(const AirWeather& weather) noexcept {
    const float night = night_damp(weather.season, weather.time_of_day, weather.sun);
    const float morning = morning_damp(weather.season, weather.time_of_day, weather.sun);
    const float cloud = std::clamp(weather.cloud, 0.0f, 1.0f);
    const float overcast = smooth(0.6f, 0.95f, cloud);
    const float falling = weather.snow ? 0.0f : std::clamp(weather.precipitation, 0.0f, 1.5f);
    const float wet = std::clamp(weather.wet, 0.0f, 1.0f);
    // The ground cools most under a clear sky: its layer is the clear
    // night's; an overcast's damp stands in all the air. After a rain the
    // wet ground steams, by night most; while it falls the drops wash the air.
    Mist mist;
    const float washed = 1.0f - 0.8f * (std::min)(falling, 1.0f);
    mist.ground = (0.0036f * night * (1.0f - 0.5f * cloud) + 0.0032f * wet * (0.5f + 0.5f * night)) * washed + 0.0004f * overcast * (1.0f + night) + 0.0003f * falling;
    mist.air = (0.0003f * night + 0.0004f * wet) * washed + 0.0002f * overcast;
    mist.height = 14.0f + 12.0f * (std::max)(overcast, wet);
    // A morning is no wall of fog far off but damp air: the layer never
    // hides what stands behind it, its patches lie low on the grass after a
    // clear night or a rain, and the air shines towards the low sun.
    const float still = morning * (1.0f - (std::min)(falling, 1.0f)) * (weather.snow ? 0.0f : 1.0f);
    mist.most = 2.5f + (0.6f - 2.5f) * morning;
    mist.patches = 0.06f * still * (std::min)(1.0f - 0.7f * overcast + 0.5f * wet, 1.0f);
    // For two hours after a rain the ground steams, thinner, at any hour.
    if (!weather.snow) mist.patches = (std::max)(mist.patches, 0.02f * wet * (1.0f - (std::min)(falling, 1.0f)));
    mist.glow = 0.0001f * morning * (1.0f - overcast);
    // The dew falls on what cools most, under a clear sky, and dries some
    // two hours after the sunrise; a winter's is no dew.
    if (weather.season != rts::Season::winter) {
        const float sunrise = night_of(weather.season, weather.sun).sunrise, hour = hour_from_noon(weather.time_of_day);
        mist.dew = smooth(sunrise - 2.5f, sunrise - 1.0f, hour) * (1.0f - smooth(sunrise + 1.5f, sunrise + 3.5f, hour)) * (1.0f - 0.8f * overcast);
    }
    if (mist.ground < 1e-6f) mist.ground = 0.0f;
    if (mist.air < 1e-7f) mist.air = 0.0f;
    if (mist.patches < 1e-5f) mist.patches = 0.0f;
    return mist;
}

SceneMist scaled_mist(SceneMist mist, const float strength) noexcept {
    const float times = std::clamp(strength, 0.0f, 3.0f);
    mist.mist.air *= times;
    mist.mist.ground *= times;
    mist.mist.patches *= times;
    mist.mist.glow *= times;
    mist.mist.dew *= (std::min)(times, 1.0f);
    return mist;
}

MistWaves mist_waves(const double x, const double z, const double time_of_day) noexcept {
    struct Wave {
        double length, bearing; // m; radians from the east
        double turns;           // a day
        float share;
    };
    // They drift some 0.25 to 0.5 m/s.
    constexpr std::array<Wave, MistWaves::count> waves{{{310.0, 0.35, 90.0, 0.24f}, {170.0, 1.85, -230.0, 0.18f}, {90.0, 2.75, 310.0, 0.12f}}};
    constexpr double turn = 6.283185307179586;
    MistWaves out;
    for (std::size_t i = 0; i < waves.size(); ++i) {
        const auto& w = waves[i];
        const double kx = turn / w.length * std::cos(w.bearing), kz = turn / w.length * std::sin(w.bearing);
        double phase = std::fmod(kx * x + kz * z + turn * w.turns * (time_of_day / 86400.0), turn);
        if (phase < 0.0) phase += turn;
        out.way[i] = {static_cast<float>(kx), static_cast<float>(kz)};
        out.phase[i] = static_cast<float>(phase);
        out.share[i] = w.share;
    }
    return out;
}

float mist_depth(const SceneMist& mist, const float eye, const glm::vec3& ray) noexcept {
    if (!mist.mist.any()) return 0.0f;
    const float height = (std::max)(mist.mist.height, 1.0f);
    const float low = (eye - mist.base) / height, rise = ray.y / height, high = low + rise;
    // Below a height, in layer heights: all of it under the base, thinning
    // by e over each above.
    const auto below = [](const float h) { return (std::min)(h, 0.0f) - std::exp(-(std::max)(h, 0.0f)); };
    const float share = std::abs(rise) < 1e-3f ? std::exp(-(std::max)(low, 0.0f)) : (below(high) - below(low)) / rise;
    // Each wave: exp(s t) sin(p + w t) summed over the ray, t 0 .. 1.
    const float s = (std::max)(low, 0.0f) - (std::max)(high, 0.0f);
    float waves = 0.0f;
    for (std::size_t i = 0; i < MistWaves::count; ++i) {
        const float w = mist.waves.way[i].x * ray.x + mist.waves.way[i].y * ray.z, p = mist.waves.phase[i];
        const float size = s * s + w * w;
        const float along = size < 1e-2f ? std::exp(0.5f * s) * std::sin(p + 0.5f * w)
                                         : (std::exp(s) * (s * std::sin(p + w) - w * std::cos(p + w)) - s * std::sin(p) + w * std::cos(p)) / size;
        waves += along * mist.waves.share[i];
    }
    const float distance = std::sqrt(ray.x * ray.x + ray.y * ray.y + ray.z * ray.z);
    const float layer = mist.mist.ground * (std::max)(share + std::exp(-(std::max)(low, 0.0f)) * waves, 0.0f);
    const float depth = (mist.mist.air + layer) * distance * distance / (distance + mist_near);
    return depth * mist.mist.most / (depth + mist.mist.most);
}

} // namespace openrts::renderer
