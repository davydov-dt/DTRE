// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/lamp_air.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

namespace openrts::renderer {
namespace {

[[nodiscard]] float smooth(const float from, const float to, const float at) noexcept {
    const float t = std::clamp((at - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// A lamp before its rectangle: the light at 1 m, and where it stands.
struct Candidate {
    const ModelExtraLight* light;
    glm::vec3 place;
    glm::vec3 units;    // rgb at 1 m
    float brightest;    // of rgb
    float softening;    // m
    float air;          // per metre round it
    float reach;        // m, its own
    float cosine;       // of its cone's half angle; 0: it shines every way
};

[[nodiscard]] std::optional<Candidate> candidate(const ModelExtraLight& light, const LampAirView& view) {
    if (!light.in_air || light.array_count >= 2) return std::nullopt;
    const int kind = static_cast<int>(light.kind) & 31;
    if (kind != 1 && kind != 2 && kind != 4) return std::nullopt; // a box of parallel light has no lamp to glow round
    Candidate c;
    c.light = &light;
    c.place = glm::vec3{glm::inverse(light.to_light)[3]};
    // As the shaders' physical light takes it (light_shapes.wgsl): a
    // photometric lamp's light at 1 m, else its colour at its reference
    // distance, at most eight times that near it.
    const float reference = (std::max)(light.size.z * light.attenuation.y, 0.01f);
    c.reach = light.size.z * (light.attenuation.y + light.attenuation.z);
    if (!(c.reach > 0.0f)) return std::nullopt;
    if (light.photometric.w > 0.5f) {
        c.units = glm::vec3{light.photometric};
        c.softening = 0.3f;
    } else {
        c.units = glm::pow(glm::max(glm::vec3{light.diffuse}, glm::vec3{0.0f}), glm::vec3{2.2f}) * (reference * reference);
        c.softening = reference / std::sqrt(8.0f);
    }
    c.units *= std::clamp(view.strength, 0.0f, 1.0f) * std::clamp(light.air, 0.0f, 1.0f) * (std::max)(view.air_strength, 0.0f);
    // The layer's a little under the lamp, where most of it is lit.
    c.air = view.air;
    if (view.mist.mist.ground > 0.0f) c.air += view.mist.mist.ground * std::exp(-(std::max)(c.place.y - view.mist.base - 5.0f, 0.0f) / view.mist.mist.height);
    c.brightest = (std::max)({c.units.r, c.units.g, c.units.b});
    if (!(c.brightest > 0.0f)) return std::nullopt;
    c.cosine = 0.0f;
    if (kind != 2) {
        const float tangent = kind == 1 ? std::abs(light.size.y) : (std::max)(std::abs(light.size.x), std::abs(light.size.y));
        c.cosine = 1.0f / std::sqrt(1.0f + tangent * tangent);
    }
    return c;
}

// How far from a lamp its glow is still at least `least`: along a view ray
// passing a lamp at a distance d the air shows some 1.6 x its scattering x
// the light at 1 m / d (the angle the ray sweeps round the lamp up to pi, a
// half of the phase's pi).
[[nodiscard]] float glow_radius(const Candidate& c, const float least) noexcept {
    const float d = 1.6f * c.air * c.brightest / least;
    if (d <= c.softening) return 0.0f;
    return (std::min)(std::sqrt(d * d - c.softening * c.softening), c.reach);
}

[[nodiscard]] glm::vec4 glow_rectangle(const Candidate& c, const LampAirView& view, const float radius) noexcept {
    if (radius <= 0.0f) return glm::vec4{0.0f};
    // A cone narrower than 60 degrees each way: the sphere round it and its
    // round end, from the lamp to its far rim.
    if (c.cosine > 0.5f) {
        const float half = radius / (2.0f * c.cosine);
        const float source = c.light->size.w;
        return sphere_rectangle(view.view, view.projection, c.place + glm::normalize(c.light->direction) * half, half + source);
    }
    return sphere_rectangle(view.view, view.projection, c.place, radius);
}

[[nodiscard]] float area(const glm::vec4& r) noexcept {
    return r.z > r.x && r.w > r.y ? (r.z - r.x) * (r.w - r.y) * 0.25f : 0.0f;
}

} // namespace

float air_scattering(const AirWeather& weather, const Mist& mist) noexcept {
    float air = 1.0e-4f + (std::max)(weather.haze, 0.0f) + (std::max)(mist.air, 0.0f);
    if (weather.precipitation > 0.0f) {
        // By the fog the rain or snow makes (viewer_scene, environment()):
        // snow scatters three times its extinction, rain a third of it, its big
        // drops let most of the light go on (all of it: over a lit station
        // the whole sky was one even wash).
        const float beyond = (std::max)(weather.precipitation - 2.0f, 0.0f);
        const float end = (weather.snow ? 2200.0f : 3500.0f) / (1.0f + 1.5f * weather.precipitation + 25.0f * beyond * beyond);
        air += (weather.snow ? 3.0f : 0.33f) / end;
    }
    return air;
}

glm::vec4 sphere_rectangle(const glm::mat4& view, const glm::mat4& projection, const glm::vec3& centre, const float radius) noexcept {
    constexpr glm::vec4 none{0.0f};
    const glm::vec3 c{view * glm::vec4{centre, 1.0f}};
    const float ahead = -c.z; // the view looks along -z
    if (ahead <= -radius || radius <= 0.0f) return none;
    // Each axis by itself: the two lines from the eye that touch the
    // sphere's circle in that plane (Mara and McGuire 2013).
    const auto axis = [&](const float side, const float scale, const float shift, float& low, float& high) {
        low = -1.0f;
        high = 1.0f;
        const float away = std::sqrt(side * side + ahead * ahead);
        if (away <= radius * 1.001f) return;
        const float middle = std::atan2(side, ahead), half = std::asin((std::min)(radius / away, 1.0f));
        constexpr float right_angle = 1.5707f;
        if (middle - half > -right_angle && middle - half < right_angle) low = scale * std::tan(middle - half) + shift;
        else if (middle - half >= right_angle) low = 1.0f;
        if (middle + half < right_angle && middle + half > -right_angle) high = scale * std::tan(middle + half) + shift;
        else if (middle + half <= -right_angle) high = -1.0f;
        if (low > high) std::swap(low, high); // a mirrored projection
        low = std::clamp(low, -1.0f, 1.0f);
        high = std::clamp(high, -1.0f, 1.0f);
    };
    glm::vec4 r;
    axis(c.x, projection[0][0], -projection[2][0], r.x, r.z);
    axis(c.y, projection[1][1], -projection[2][1], r.y, r.w);
    return r.z > r.x && r.w > r.y ? r : none;
}

LampsInAir lamps_in_air(const std::span<const SceneLight> lights, const LampAirView& view) {
    LampsInAir out;
    if (!(view.air > 0.0f) || !(view.strength > 0.0f)) return out;
    std::vector<Candidate> candidates;
    candidates.reserve(lights.size());
    // The faintest glow drawn (the frame's light): at night some 1 / 255 of
    // the screen, by day, under an exposure for the sun, far more.
    const float faintest = 0.0008f + 0.03f * std::clamp(view.daylight, 0.0f, 1.0f);
    for (const auto& entry : lights) {
        if (auto c = candidate(entry.light, view); c && glow_radius(*c, faintest) > 0.0f) candidates.push_back(*c);
    }
    if (candidates.size() > lamps_in_air_most) {
        // The brightest as seen from here.
        const auto seen = [&](const Candidate& c) { return c.brightest / (std::max)(glm::distance(c.place, view.eye), 1.0f); };
        std::nth_element(candidates.begin(), candidates.begin() + lamps_in_air_most, candidates.end(),
                         [&](const Candidate& a, const Candidate& b) { return seen(a) > seen(b); });
        candidates.resize(lamps_in_air_most);
    }
    const auto covered = [&](const float least) {
        float sum = 0.0f;
        for (const auto& c : candidates) sum += area(glow_rectangle(c, view, glow_radius(c, least)));
        return sum;
    };
    // Too much of the image: the glows cut nearer to their lamps, all by one
    // measure that moves smoothly with the view.
    float least = faintest;
    if (covered(least) > lamps_in_air_covered) {
        float low = std::log(least), high = std::log(least * 4096.0f);
        for (int i = 0; i < 14; ++i) {
            const float middle = 0.5f * (low + high);
            (covered(std::exp(middle)) > lamps_in_air_covered ? low : high) = middle;
        }
        least = std::exp(high);
    }
    // A texel of the image at 1 m: a lamp far off is no smaller than it.
    const float texel = 2.0f / ((std::max)(std::abs(view.projection[1][1]), 1e-3f) * static_cast<float>((std::max)(view.height, 1u)));
    for (const auto& c : candidates) {
        const float radius = glow_radius(c, least);
        const auto rect = glow_rectangle(c, view, radius);
        if (area(rect) <= 0.0f) continue;
        const auto& light = *c.light;
        const float footprint = texel * glm::distance(c.place, view.eye);
        out.lamps.push_back({.to_light = light.to_light,
                             .size = light.size,
                             .colour = glm::vec4{c.units, c.softening * c.softening + footprint * footprint},
                             .shape = glm::vec4{static_cast<float>(static_cast<int>(light.kind) & 31),
                                                std::clamp(1.0f - std::clamp(light.spot_exponent / 128.0f, 0.0f, 1.0f), 0.0f, 0.9f), c.reach, radius},
                             .place = glm::vec4{c.place, 0.0f}});
        out.rects.push_back(rect);
        out.covered += area(rect);
    }
    return out;
}

} // namespace openrts::renderer
