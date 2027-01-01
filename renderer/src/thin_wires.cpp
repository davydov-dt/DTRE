// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/thin_wires.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <unordered_map>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/packing.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace openrts::renderer {
namespace {

// The light materials that read the vertices' colours: HalfBright (-11,
// colour1 as its ambient), vertex colour emission (-1, colour2) and, in the
// RTS path, FullBright (-8, colour1).
[[nodiscard]] bool reads_colours(const std::int32_t light_material) noexcept {
    return light_material == -11 || light_material == -1 || light_material == -8;
}

struct PointKey {
    std::uint32_t x{}, y{}, z{};
    bool operator==(const PointKey&) const = default;
};
struct PointKeyHash {
    std::size_t operator()(const PointKey& k) const noexcept {
        std::uint64_t h = k.x * 0x9E3779B97F4A7C15ull;
        h ^= (h >> 29) + k.y * 0xBF58476D1CE4E5B9ull;
        h ^= (h >> 31) + k.z * 0x94D049BB133111EBull;
        return static_cast<std::size_t>(h ^ (h >> 32));
    }
};

[[nodiscard]] std::uint32_t root_of(std::vector<std::uint32_t>& parent, std::uint32_t at) {
    while (parent[at] != at) {
        parent[at] = parent[parent[at]];
        at = parent[at];
    }
    return at;
}

} // namespace

std::array<std::uint32_t, 2> pack_thin_wire(const std::array<float, 3>& out, const float radius) noexcept {
    return {glm::packHalf2x16(glm::vec2{out[0], out[1]}), glm::packHalf2x16(glm::vec2{out[2], radius})};
}

std::array<float, 4> unpack_thin_wire(const std::array<std::uint32_t, 2>& colours) noexcept {
    const auto a = glm::unpackHalf2x16(colours[0]);
    const auto b = glm::unpackHalf2x16(colours[1]);
    return {a.x, a.y, b.x, b.y};
}

float thin_wire_half_width(const float projection_y, const float height, const float pixels) noexcept {
    if (!(projection_y > 0.0f) || !(height > 0.0f) || !(pixels > 0.0f)) return 0.0f;
    // A pixel is 2 / (projection_y * height) of the depth wide; half of
    // `pixels` of them.
    return pixels / (projection_y * height);
}

ThinWires find_thin_wires(const assets::Model& model, const ThinWireLimits& limits) {
    ThinWires result;
    result.draws.assign(model.draws.size(), 0);
    const auto vertex_count = model.vertices.size();
    if (vertex_count == 0 || model.indices.empty()) return result;

    const auto light_of = [&](const assets::Draw& draw) -> std::int32_t {
        if (draw.material >= model.materials.size()) return -5;
        const auto& material = model.materials[draw.material];
        return material.vertex_state ? material.light_material : -5;
    };
    const auto position = [&](const std::uint32_t vertex) {
        const auto& p = model.vertices[vertex].position;
        return glm::vec3{p[0], p[1], p[2]};
    };
    const auto triangles_of = [&](const assets::Draw& draw, const auto& each) {
        const auto end = (std::min)(static_cast<std::size_t>(draw.first_index) + draw.index_count, model.indices.size());
        for (std::size_t t = draw.first_index; t + 2 < end; t += 3) {
            const std::uint32_t v[3] = {model.indices[t], model.indices[t + 1], model.indices[t + 2]};
            if (v[0] >= vertex_count || v[1] >= vertex_count || v[2] >= vertex_count) continue;
            each(v);
        }
    };

    // The draws by distance level and node: a draw's vertices are in its
    // node's space, so only points of the same node and level are one.
    std::map<std::pair<std::uint8_t, std::int32_t>, std::vector<std::size_t>> groups;
    for (std::size_t d = 0; d < model.draws.size(); ++d) groups[{model.draws[d].level, model.draws[d].node}].push_back(d);

    // Each vertex's way out from its wire's axis and the ring's radius (w;
    // 0: none).
    std::vector<std::array<float, 4>> found;
    std::vector<std::uint32_t> vertex_point(vertex_count, UINT32_MAX);
    std::vector<std::uint32_t> touched;
    std::unordered_map<PointKey, std::uint32_t, PointKeyHash> ids;
    std::vector<glm::vec3> points;
    std::vector<std::uint8_t> sliver, big;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> short_edges;
    std::vector<std::uint32_t> parent;
    for (const auto& [key, draws] : groups) {
        ids.clear();
        points.clear();
        sliver.clear();
        big.clear();
        short_edges.clear();
        for (const auto v : touched) vertex_point[v] = UINT32_MAX;
        touched.clear();
        const auto point_of = [&](const std::uint32_t vertex) {
            if (vertex_point[vertex] != UINT32_MAX) return vertex_point[vertex];
            const auto p = position(vertex);
            const PointKey k{std::bit_cast<std::uint32_t>(p.x + 0.0f), std::bit_cast<std::uint32_t>(p.y + 0.0f),
                             std::bit_cast<std::uint32_t>(p.z + 0.0f)};
            const auto [at, fresh] = ids.try_emplace(k, static_cast<std::uint32_t>(points.size()));
            if (fresh) {
                points.push_back(p);
                sliver.push_back(0);
                big.push_back(0);
            }
            vertex_point[vertex] = at->second;
            touched.push_back(vertex);
            return at->second;
        };
        // Each triangle: a sliver (one short edge, two long ones: a side of a
        // thin prism or a strip), tiny (every edge short: a wire's end cap,
        // a clamp) or anything else, whose points are no wire's (a pole's
        // narrow bevel beside its broad faces).
        for (const auto d : draws) {
            triangles_of(model.draws[d], [&](const std::uint32_t (&v)[3]) {
                const std::uint32_t p[3] = {point_of(v[0]), point_of(v[1]), point_of(v[2])};
                float length[3];
                for (int e = 0; e < 3; ++e) length[e] = glm::distance(points[p[e]], points[p[(e + 1) % 3]]);
                int shortest = 0;
                for (int e = 1; e < 3; ++e)
                    if (length[e] < length[shortest]) shortest = e;
                const float s = length[shortest];
                const float other = (std::min)(length[(shortest + 1) % 3], length[(shortest + 2) % 3]);
                const float longest = (std::max)(length[(shortest + 1) % 3], length[(shortest + 2) % 3]);
                if (!(s > 1e-5f)) return; // degenerate: says nothing
                if (s <= limits.widest && other >= (std::max)(limits.longest_ratio * s, limits.least_length)) {
                    for (const auto q : p) sliver[q] = 1;
                    short_edges.emplace_back(p[shortest], p[(shortest + 1) % 3]);
                } else if (longest > limits.widest) {
                    for (const auto q : p) big[q] = 1;
                }
            });
        }
        if (short_edges.empty()) continue;
        // The rings: the points the slivers' short edges join.
        parent.resize(points.size());
        for (std::uint32_t i = 0; i < parent.size(); ++i) parent[i] = i;
        for (const auto& [a, b] : short_edges) {
            const auto ra = root_of(parent, a);
            const auto rb = root_of(parent, b);
            if (ra != rb) parent[ra] = rb;
        }
        struct Ring {
            glm::vec3 sum{0.0f};
            std::uint32_t count = 0;
            bool able = true;
            float radius = 0.0f;
            bool kept = false;
        };
        std::unordered_map<std::uint32_t, Ring> rings;
        for (std::uint32_t i = 0; i < points.size(); ++i) {
            if (!sliver[i]) continue;
            auto& ring = rings[root_of(parent, i)];
            ring.sum += points[i];
            ++ring.count;
            // A point that is also a broad face's is no wire's: nor its ring.
            if (big[i]) ring.able = false;
        }
        for (std::uint32_t i = 0; i < points.size(); ++i) {
            if (!sliver[i]) continue;
            auto& ring = rings[root_of(parent, i)];
            if (ring.count < 2) continue;
            ring.radius = (std::max)(ring.radius, glm::distance(points[i], ring.sum / static_cast<float>(ring.count)));
        }
        for (auto& [root, ring] : rings) {
            ring.kept = ring.able && ring.count >= 2 && ring.count <= limits.ring_points && ring.radius > 1e-4f && ring.radius <= limits.radius;
            if (ring.kept) ++result.rings;
        }
        for (const auto v : touched) {
            const auto p = vertex_point[v];
            if (!sliver[p]) continue;
            const auto it = rings.find(root_of(parent, p));
            if (it == rings.end() || !it->second.kept) continue;
            if (found.empty()) found.assign(vertex_count, {0.0f, 0.0f, 0.0f, 0.0f});
            const auto out = points[p] - it->second.sum / static_cast<float>(it->second.count);
            found[v] = {out.x, out.y, out.z, it->second.radius};
        }
    }
    if (found.empty()) return result;

    // The draws that keep them: their light material reads no vertex
    // colour, nor does any draw sharing their vertices.
    std::vector<std::uint8_t> colour_read(vertex_count, 0);
    for (const auto& draw : model.draws) {
        if (!reads_colours(light_of(draw))) continue;
        triangles_of(draw, [&](const std::uint32_t (&v)[3]) {
            for (const auto q : v) colour_read[q] = 1;
        });
    }
    for (std::size_t d = 0; d < model.draws.size(); ++d) {
        const auto& draw = model.draws[d];
        if (reads_colours(light_of(draw))) continue;
        bool wire = false, shared = false;
        triangles_of(draw, [&](const std::uint32_t (&v)[3]) {
            for (const auto q : v) {
                if (found[q][3] > 0.0f) wire = true;
                if (colour_read[q]) shared = true;
            }
        });
        if (wire && !shared) result.draws[d] = 1;
    }
    result.replaced.assign(vertex_count, 0);
    result.colours.assign(vertex_count, {0u, 0u});
    for (std::size_t d = 0; d < model.draws.size(); ++d) {
        if (!result.draws[d]) continue;
        triangles_of(model.draws[d], [&](const std::uint32_t (&v)[3]) {
            for (const auto q : v) {
                if (result.replaced[q]) continue;
                result.replaced[q] = 1;
                if (found[q][3] > 0.0f) {
                    result.colours[q] = pack_thin_wire({found[q][0], found[q][1], found[q][2]}, found[q][3]);
                    ++result.wire_vertices;
                }
            }
        });
    }
    if (result.wire_vertices == 0) {
        result.replaced.clear();
        result.colours.clear();
    }
    return result;
}

} // namespace openrts::renderer
