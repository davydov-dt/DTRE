// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/tail_disc.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::assets {

namespace {

using Point = std::array<float, 3>;
using Triangle = std::array<Point, 3>;

// A piece of the end the disc may stand at, by |x| and y.
constexpr float least_x = 0.5f, most_x = 1.45f, least_y = 0.9f, most_y = 1.6f;

bool named(const std::string& name, const std::string_view start) {
    if (name.size() < start.size()) return false;
    for (std::size_t i = 0; i < start.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(name[i])) != start[i]) return false;
    return true;
}

// The nearest level's triangles over that piece at one end, in the shape's
// space at rest; z towards the end (the rear's turned to +).
std::vector<Triangle> end_triangles(const Model& model, const bool front) {
    std::vector<Triangle> found;
    const float side = front ? -1.0f : 1.0f; // the disc's x
    const float way = front ? 1.0f : -1.0f;
    const auto count = model.nodes.size();
    for (const auto& draw : model.draws) {
        if (draw.level != 0) continue;
        // Its node's chain: a wheel or a bogie turns under the car.
        std::vector<std::size_t> chain;
        bool rolls = false;
        for (auto node = draw.node; node >= 0 && static_cast<std::size_t>(node) < count && chain.size() <= count;
             node = static_cast<std::size_t>(node) < model.parents.size() ? model.parents[static_cast<std::size_t>(node)] : -1) {
            chain.push_back(static_cast<std::size_t>(node));
            const auto& name = model.nodes[static_cast<std::size_t>(node)].name;
            rolls = rolls || named(name, "wheels") || named(name, "bogie");
        }
        if (rolls) continue;
        for (std::uint32_t k = 0; k + 2 < draw.index_count && draw.first_index + k + 2 < model.indices.size(); k += 3) {
            Triangle t{};
            bool known = true;
            for (std::size_t c = 0; c < 3 && known; ++c) {
                const auto index = model.indices[draw.first_index + k + c];
                known = index < model.vertices.size();
                if (!known) break;
                const auto& at = model.vertices[index].position;
                Point p{at[0], at[1], at[2]};
                for (const auto m : chain) {
                    const auto& v = model.nodes[m].values;
                    p = {p[0] * v[0] + p[1] * v[3] + p[2] * v[6] + v[9], p[0] * v[1] + p[1] * v[4] + p[2] * v[7] + v[10],
                         p[0] * v[2] + p[1] * v[5] + p[2] * v[8] + v[11]};
                }
                t[c] = {p[0] * side, p[1], p[2] * way};
            }
            if (!known) continue;
            const auto low = [&](const std::size_t a) { return (std::min)({t[0][a], t[1][a], t[2][a]}); };
            const auto high = [&](const std::size_t a) { return (std::max)({t[0][a], t[1][a], t[2][a]}); };
            if (high(0) < least_x || low(0) > most_x || high(1) < least_y || low(1) > most_y || high(2) < 1.0f) continue;
            found.push_back(t);
        }
    }
    return found;
}

// The outermost of them over (x, y).
std::optional<float> face(const std::vector<Triangle>& triangles, const float x, const float y) {
    std::optional<float> out;
    for (const auto& t : triangles) {
        const auto edge = [&](const Point& a, const Point& b) { return (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]); };
        const float a = edge(t[1], t[2]), b = edge(t[2], t[0]), c = edge(t[0], t[1]);
        const float area = a + b + c;
        if (std::abs(area) < 1e-7f) continue; // seen edge on
        if ((a < 0.0f || b < 0.0f || c < 0.0f) && (a > 0.0f || b > 0.0f || c > 0.0f)) continue;
        const float z = (a * t[0][2] + b * t[1][2] + c * t[2][2]) / area;
        if (!out || z > *out) out = z;
    }
    return out;
}

// The best flat place at an end: the outermost (the end beam, not the wall
// set back behind a platform), by the usual place first.
std::optional<Point> flat_place(const std::vector<Triangle>& triangles) {
    constexpr float reach = 0.09f; // the disc's back lies on so much round its middle
    constexpr float flat = 0.03f;  // and the face is so even there
    constexpr float outer = 0.10f; // farther out by this: a better place
    std::optional<Point> best;
    for (const float y : {1.15f, 1.20f, 1.10f, 1.25f, 1.30f, 1.05f, 1.35f, 1.40f, 1.45f}) {
        for (const float x : {1.0f, 1.05f, 0.95f, 1.1f, 0.9f, 1.15f, 0.85f, 1.2f, 0.8f, 0.75f}) {
            float near = 1e9f, far = -1e9f;
            bool whole = true;
            for (const auto& [dx, dy] : {std::pair{0.0f, 0.0f}, {-reach, 0.0f}, {reach, 0.0f}, {0.0f, -reach}, {0.0f, reach}}) {
                const auto z = face(triangles, x + dx, y + dy);
                whole = z.has_value();
                if (!whole) break;
                near = (std::min)(near, *z);
                far = (std::max)(far, *z);
            }
            if (!whole || far - near > flat) continue;
            if (!best || far > (*best)[2] + outer) best = Point{x, y, far};
        }
    }
    return best;
}

} // namespace

std::optional<float> car_end_face(const Model& model, const bool front, const float x, const float y) {
    const auto z = face(end_triangles(model, front), front ? -x : x, y);
    return z ? std::optional(front ? *z : -*z) : std::nullopt;
}

bool own_tail_disc(const formats::WagonObject& object) {
    return !object.shape.empty() && (object.kind == "brakepipea" || object.kind == "brakepipeb" || object.kind == "chargingpipea" ||
                                     object.kind == "chargingpipeb");
}

bool takes_shared_tail_disc(const formats::WagonDefinition& car, const formats::ExteriorDetails& details) {
    if (car.kind != formats::WagonKind::freight || car.engine || !car.lights.empty()) return false;
    return std::none_of(details.wagon_objects.begin(), details.wagon_objects.end(), own_tail_disc);
}

bool engine_folder(const core::Vfs& vfs, const std::string_view folder) {
    const auto at = core::VirtualPath::parse("TRAINS/TRAINSET/" + std::string(folder));
    if (!at) return false;
    for (const auto& entry : vfs.list(*at))
        if (!entry.directory && core::fold_case(entry.path.extension()) == ".eng") return true;
    return false;
}

std::vector<formats::WagonObject> shared_tail_discs(const TailDiscPlaces& places) {
    std::vector<formats::WagonObject> discs;
    for (const bool front : {true, false}) {
        const auto& at = front ? places.front : places.rear;
        if (!at) continue;
        formats::WagonObject disc;
        disc.kind = front ? "brakepipea" : "brakepipeb";
        disc.first_state_invisible = true;
        disc.shape = "DISK.s";
        disc.position = *at;
        disc.direction = {0.0f, front ? 180.0f : 0.0f, 0.0f};
        discs.push_back(std::move(disc));
    }
    return discs;
}

TailDiscPlaces tail_disc_places(const Model& model) {
    TailDiscPlaces places;
    for (const bool front : {true, false}) {
        const auto triangles = end_triangles(model, front);
        auto place = flat_place(triangles);
        if (!place) continue;
        // Not deep in under a car that goes on over it.
        float end = 0.0f;
        for (const auto& t : triangles) end = (std::max)({end, t[0][2], t[1][2], t[2][2]});
        if (end - (*place)[2] > 1.2f) continue;
        constexpr float proud = 0.01f; // off the face, m: the content's stand 0 to 2 cm off it
        const float z = (*place)[2] + proud;
        (front ? places.front : places.rear) = Point{front ? -(*place)[0] : (*place)[0], (*place)[1], front ? z : -z};
    }
    return places;
}

} // namespace openrts::assets
