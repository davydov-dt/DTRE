// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "lamps.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <numeric>
#include <string>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

namespace openrts::zds {
namespace {

[[nodiscard]] glm::dvec3 msts(const formats::ZdsPoint& p) { return {p.x, p.z, p.y}; }

// The image's colour at (u, v): v as MSTS's, from the top; repeated.
[[nodiscard]] glm::dvec3 texel(const formats::PngImage& image, double u, double v) {
    u -= std::floor(u);
    v -= std::floor(v);
    const auto x = (std::min)(static_cast<std::uint32_t>(u * image.width), image.width - 1);
    const auto y = (std::min)(static_cast<std::uint32_t>(v * image.height), image.height - 1);
    const auto* p = &image.pixels[(static_cast<std::size_t>(y) * image.width + x) * 4];
    return {p[0] / 255.0, p[1] / 255.0, p[2] / 255.0};
}

[[nodiscard]] double luminance(const glm::dvec3& c) { return 0.2126 * c.x + 0.7152 * c.y + 0.0722 * c.z; }

struct Glow {
    glm::dvec3 centre; // the face's, MSTS axes
    glm::dvec3 colour;
};

} // namespace

bool lamp_like(const std::string_view name) {
    std::string text(name);
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char* word : {"onar", "light", "lamp", "prozh", "projector", "svetil", "machta"})
        if (text.find(word) != std::string::npos) return true;
    return false;
}

std::vector<formats::ShapeLight> find_lamps(const formats::ZdsModel& model, const formats::PngImage& night, const bool v_from_bottom,
                                            const std::size_t most) {
    if (night.width == 0 || night.height == 0 || night.pixels.size() < static_cast<std::size_t>(night.width) * night.height * 4) return {};
    // The faces glowing: bright at their middle, or bright on the whole
    // (the middle and the corners); a floodlight's glass is a small round
    // spot in the middle of its square.
    std::vector<Glow> glows;
    double base = 1e9;
    for (const auto& mesh : model.meshes) {
        for (const auto& p : mesh.vertices) base = (std::min)(base, p.z);
        if (mesh.uv_faces.size() != mesh.faces.size()) continue;
        for (std::size_t f = 0; f < mesh.faces.size(); ++f) {
            std::array<std::array<double, 2>, 3> uv{};
            for (std::size_t k = 0; k < 3; ++k) {
                uv[k] = mesh.uvs[mesh.uv_faces[f][k]];
                if (v_from_bottom) uv[k][1] = 1.0 - uv[k][1];
            }
            const auto middle = texel(night, (uv[0][0] + uv[1][0] + uv[2][0]) / 3.0, (uv[0][1] + uv[1][1] + uv[2][1]) / 3.0);
            double mean = luminance(middle);
            for (const auto& c : uv) mean += luminance(texel(night, c[0], c[1]));
            mean /= 4.0;
            if (mean <= 0.7 && luminance(middle) <= 0.8) continue;
            const auto& face = mesh.faces[f];
            const auto centre = (msts(mesh.vertices[face[0]]) + msts(mesh.vertices[face[1]]) + msts(mesh.vertices[face[2]])) / 3.0;
            glows.push_back({centre, middle});
        }
    }
    if (glows.empty()) return {};

    // Gathered: a face within 1.5 m of a lamp's faces is that lamp's.
    std::vector<std::size_t> lamp_of(glows.size());
    std::iota(lamp_of.begin(), lamp_of.end(), std::size_t{0});
    const auto root = [&](std::size_t i) {
        while (lamp_of[i] != i) i = lamp_of[i] = lamp_of[lamp_of[i]];
        return i;
    };
    for (std::size_t i = 0; i < glows.size(); ++i)
        for (std::size_t j = i + 1; j < glows.size(); ++j)
            if (glm::distance(glows[i].centre, glows[j].centre) < 1.5) lamp_of[root(i)] = root(j);
    struct Lamp {
        glm::dvec3 low{1e9}, high{-1e9}, sum{}, colour{};
        std::size_t faces{};
    };
    std::vector<Lamp> lamps;
    std::vector<std::size_t> index(glows.size(), SIZE_MAX);
    for (std::size_t i = 0; i < glows.size(); ++i) {
        const auto r = root(i);
        if (index[r] == SIZE_MAX) {
            index[r] = lamps.size();
            lamps.emplace_back();
        }
        auto& lamp = lamps[index[r]];
        lamp.low = glm::min(lamp.low, glows[i].centre);
        lamp.high = glm::max(lamp.high, glows[i].centre);
        lamp.sum += glows[i].centre;
        lamp.colour += glows[i].colour;
        ++lamp.faces;
    }
    if (lamps.size() > most) return {};

    std::vector<formats::ShapeLight> out;
    for (const auto& lamp : lamps) {
        // Wider than a lamp head or down by the ground: a lit sign, a window.
        if (glm::length(lamp.high - lamp.low) > 4.0) return {};
        const auto at = lamp.sum / static_cast<double>(lamp.faces);
        const double height = at.y - base;
        if (height < 2.5) continue;
        formats::ShapeLight light;
        light.position = {static_cast<float>(at.x), static_cast<float>(at.y - 0.15), static_cast<float>(at.z)};
        // A street lamp lights the ground below it; a mast's floodlights
        // the ground round it, away from the mast (ST_Light_tower's at 25
        // m). A road's lamps stand up to some 16 m (Fonar_Trassa's at 15.2
        // m: taken for floodlights until 2026-12-01, the cones 12 m off to
        // the side; testers).
        const bool mast = height > 20.0;
        glm::dvec3 to{at.x, base, at.z};
        if (mast) {
            const glm::dvec3 out_of_mast{at.x, 0.0, at.z};
            if (glm::length(out_of_mast) > 0.2) to += glm::normalize(out_of_mast) * (height * 0.8);
        }
        light.points_to = {static_cast<float>(to.x), static_cast<float>(to.y), static_cast<float>(to.z)};
        const auto radius = static_cast<float>(mast ? std::clamp(height * 0.8, 15.0, 40.0) : std::clamp(height * 1.2, 6.0, 15.0));
        light.radius = {radius, radius};
        // Its colour as the night image's, at its brightest full.
        auto colour = lamp.colour / static_cast<double>(lamp.faces);
        const double top = (std::max)({colour.x, colour.y, colour.z, 1e-3});
        colour /= top;
        const auto channel = [](double v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); };
        light.colour = 0xFF000000u | channel(colour.x) << 16 | channel(colour.y) << 8 | channel(colour.z);
        light.flags = "NIGHT_AUTO LIGHT_CONE";
        light.distance = mast ? 500.0f : 250.0f;
        light.attenuation = {2.0f, 1.0f, 3.4f}; // as the RTS routes' station lamps (Kuban_RTS's JKU15_1Lamp)
        light.spot_exponent = 0.7f;
        out.push_back(light);
    }
    return out;
}

} // namespace openrts::zds
