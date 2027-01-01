// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/scene/block.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <unordered_map>

#include <glm/geometric.hpp>

namespace openrts::scene {

namespace {

constexpr double inside_eps = 1e-6; // m: on a plane, for the cutting
constexpr double weld_eps = 1e-4;   // m: two corners are one
constexpr double far_away = 1.0e4;  // m: the sheet a face is cut out of
constexpr double pi = std::numbers::pi;

template <typename T>
void describe_look(reflect::Type<T>& type) {
    type.field("material", static_cast<AssetPath T::*>(&T::material), {.label = "Material", .asset = "material"});
    type.field("step", static_cast<glm::dvec2 T::*>(&T::step), {.label = "The picture covers", .unit = "m", .min = 0.001});
    type.field("shift", static_cast<glm::dvec2 T::*>(&T::shift), {.label = "The picture's shift", .unit = "m"});
    type.field("turn", static_cast<double T::*>(&T::turn), {.label = "The picture's turn", .unit = "°"});
}

[[nodiscard]] double tidy(const double value, const double unit) {
    const double out = std::round(value / unit) * unit;
    // As few digits as the unit has: 0.30000000000000004 is 0.3.
    const double per = std::round(1.0 / unit);
    const double text = std::round(out * per) / per;
    return text == 0.0 ? 0.0 : text;
}
[[nodiscard]] glm::dvec3 tidy(const glm::dvec3& v, const double unit) { return {tidy(v.x, unit), tidy(v.y, unit), tidy(v.z, unit)}; }

constexpr double place_unit = 1e-6;  // m, as the files have places
constexpr double normal_unit = 1e-9;

void set_plane(BlockFace& face, const glm::dvec3& normal, const double distance) {
    const double length = glm::length(normal);
    // (One along an axis stays so.)
    const auto n = tidy(normal / length, normal_unit);
    face.normal = n;
    // (A slope's corners are where it meets the others: finer, so that they stay where they were put.)
    const bool along = std::abs(n.x) == 1.0 || std::abs(n.y) == 1.0 || std::abs(n.z) == 1.0;
    face.distance = tidy(distance / length, along ? place_unit : normal_unit);
}

// A round's own two axes across it and the one along it (a ball: y): the
// angle grows to the right as one looks at it from outside, the third up.
struct Axes {
    int right, forward, along;
};
[[nodiscard]] Axes axes_of(const BlockRound& r) {
    if (r.radius.x <= 0.0) return {2, 1, 0};
    if (r.radius.z <= 0.0) return {1, 0, 2};
    return {0, 2, 1};
}

[[nodiscard]] std::uint32_t sides_of(const BlockRound& r) {
    return std::clamp(r.sides, least_round_sides, is_ball(r) ? most_ball_sides : most_cylinder_sides);
}
[[nodiscard]] std::uint32_t rings_of(const BlockRound& r) { return is_ball(r) ? (std::max)(2u, sides_of(r) / 2) : 1u; }

[[nodiscard]] double angle_of(const std::uint32_t side, const std::uint32_t sides) { return 2.0 * pi * side / sides; }

// A round's corner: `side` round it, `ring` up it (a ball's).
[[nodiscard]] glm::dvec3 round_corner(const BlockRound& r, const std::uint32_t side, const std::uint32_t ring) {
    const auto a = axes_of(r);
    const auto n = sides_of(r);
    const double angle = angle_of(side % n, n);
    double across = 1.0, up = 0.0;
    if (is_ball(r)) {
        const auto rings = rings_of(r);
        const double rise = -pi / 2.0 + pi * ring / rings;
        across = ring == 0 || ring == rings ? 0.0 : std::cos(rise);
        up = ring == 0 ? -1.0 : ring == rings ? 1.0 : std::sin(rise);
    }
    glm::dvec3 p = r.centre;
    p[a.right] += r.radius[a.right] * across * std::cos(angle);
    p[a.forward] += r.radius[a.forward] * across * std::sin(angle);
    p[a.along] += r.radius[a.along] * up;
    return p;
}

struct Plane {
    glm::dvec3 normal{0.0};
    double distance = 0.0;
    std::uint32_t face = 0, side = 0, ring = 0;
    bool round = false;
};

// Out of `centre`; none: the points are on one line.
[[nodiscard]] bool plane_through(const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c, const glm::dvec3& centre, Plane& out) {
    auto n = glm::cross(b - a, c - a);
    const double length = glm::length(n);
    if (length < 1e-12) return false;
    n /= length;
    double d = glm::dot(n, a);
    if (glm::dot(n, centre) > d) {
        n = -n;
        d = -d;
    }
    out.normal = n;
    out.distance = d;
    return true;
}

[[nodiscard]] std::vector<Plane> planes_of(const BlockShape& block) {
    std::vector<Plane> out;
    out.reserve(block.faces.size() + block.rounds.size() * 24);
    for (std::size_t i = 0; i < block.faces.size(); ++i) {
        const auto& f = block.faces[i];
        const double length = glm::length(f.normal);
        if (!(length > 1e-6) || !std::isfinite(length) || !std::isfinite(f.distance)) continue;
        out.push_back({.normal = f.normal / length, .distance = f.distance / length, .face = static_cast<std::uint32_t>(i)});
    }
    for (std::size_t i = 0; i < block.rounds.size(); ++i) {
        const auto& r = block.rounds[i];
        const auto a = axes_of(r);
        if (!(r.radius[a.right] > 0.0) || !(r.radius[a.forward] > 0.0)) continue;
        const auto sides = sides_of(r), rings = rings_of(r);
        for (std::uint32_t ring = 0; ring < rings; ++ring)
            for (std::uint32_t side = 0; side < sides; ++side) {
                Plane p{.face = static_cast<std::uint32_t>(block.faces.size() + i), .side = side, .ring = ring, .round = true};
                bool there = false;
                if (is_ball(r)) {
                    // (At a pole its corners there are one.)
                    const auto low = round_corner(r, side, ring), low_next = round_corner(r, side + 1, ring);
                    const auto high = round_corner(r, side, ring + 1), high_next = round_corner(r, side + 1, ring + 1);
                    there = ring == 0 ? plane_through(low, high, high_next, r.centre, p) : plane_through(low, low_next, ring + 1 == rings ? high : high_next, r.centre, p);
                } else {
                    auto a0 = round_corner(r, side, 0), a1 = round_corner(r, side + 1, 0);
                    auto up = a0;
                    up[a.along] += 1.0;
                    there = plane_through(a0, a1, up, r.centre, p);
                    p.normal[a.along] = 0.0;
                }
                if (there) out.push_back(p);
            }
    }
    return out;
}

// The part of a round face's picture at a place: along the ring and up it,
// in metres (docs/scene.md): round it by its chords, a cylinder's height
// from the anchor, a ball's from its lowest point along its curve.
[[nodiscard]] glm::dvec2 round_place(const BlockShape& block, const BlockRound& r, const std::uint32_t side, const std::uint32_t ring, const glm::dvec3& p) {
    const auto a = axes_of(r);
    const auto sides = sides_of(r);
    const double rx = r.radius[a.right], ry = r.radius[a.forward];
    const auto unit = [&](const std::uint32_t k) { return glm::dvec2{std::cos(angle_of(k % sides, sides)), std::sin(angle_of(k % sides, sides))}; };
    const auto length = [&](const std::uint32_t k) {
        const auto d = unit(k + 1) - unit(k);
        return glm::length(glm::dvec2{d.x * rx, d.y * ry});
    };
    double before = 0.0;
    for (std::uint32_t k = 0; k < side; ++k) before += length(k);
    const glm::dvec2 q{(p[a.right] - r.centre[a.right]) / rx, (p[a.forward] - r.centre[a.forward]) / ry};
    const auto cross = [](const glm::dvec2& u, const glm::dvec2& v) { return u.x * v.y - u.y * v.x; };
    const double from = std::abs(cross(q, unit(side))), to = std::abs(cross(q, unit(side + 1)));
    const double share = from + to > 1e-9 ? from / (from + to) : 0.5;
    glm::dvec2 out{before + share * length(side), p[a.along] - block.anchor[a.along]};
    if (is_ball(r)) {
        const auto rings = rings_of(r);
        const double rz = r.radius[a.along], wide = (rx + ry) * 0.5;
        const auto rise = [&](const std::uint32_t j) { return -pi / 2.0 + pi * j / rings; };
        const auto slant = [&](const std::uint32_t j) {
            return std::hypot((std::cos(rise(j + 1)) - std::cos(rise(j))) * wide, (std::sin(rise(j + 1)) - std::sin(rise(j))) * rz);
        };
        double under = 0.0;
        for (std::uint32_t j = 0; j < ring; ++j) under += slant(j);
        const double low = std::sin(rise(ring)), high = std::sin(rise(ring + 1));
        const double at = std::clamp(((p[a.along] - r.centre[a.along]) / rz - low) / (high - low), 0.0, 1.0);
        out.y = under + at * slant(ring);
    }
    return out;
}

[[nodiscard]] double round_length(const BlockRound& r) {
    const auto a = axes_of(r);
    const auto sides = sides_of(r);
    double out = 0.0;
    for (std::uint32_t k = 0; k < sides; ++k) {
        const double from = angle_of(k, sides), to = angle_of((k + 1) % sides, sides);
        out += std::hypot((std::cos(to) - std::cos(from)) * r.radius[a.right], (std::sin(to) - std::sin(from)) * r.radius[a.forward]);
    }
    return out;
}

[[nodiscard]] glm::dvec2 turned(const glm::dvec2& v, const double degrees) {
    const double a = degrees * pi / 180.0, c = std::cos(a), s = std::sin(a);
    return {v.x * c - v.y * s, v.x * s + v.y * c};
}

[[nodiscard]] glm::dvec2 picture_place(const BlockLook& look, const glm::dvec2& metres) {
    const auto q = turned(metres - look.shift, -look.turn);
    return {q.x / (std::max)(look.step.x, 1e-6), -q.y / (std::max)(look.step.y, 1e-6)};
}

[[nodiscard]] double step_of(const double v) { return std::isfinite(v) ? (std::max)(tidy(v, place_unit), 0.001) : 1.0; }

// Whether a block may be so.
[[nodiscard]] BlockRefusal refusal_of(const BlockShape& block, const BlockGeometry& g) {
    if (g.open) return BlockRefusal::size;
    if (!g.ok()) return BlockRefusal::gone;
    if (face_count(block) > most_block_faces) return BlockRefusal::many;
    const auto size = g.size();
    for (int k = 0; k < 3; ++k)
        if (size[k] < least_block_size * 0.999 || size[k] > most_block_size * 1.001) return BlockRefusal::size;
    return BlockRefusal::none;
}

} // namespace

void describe(reflect::Type<BlockFace>& type) {
    type.name("BlockFace");
    type.field("normal", &BlockFace::normal, {.label = "Out of the block"});
    type.field("distance", &BlockFace::distance, {.label = "Distance", .unit = "m"});
    describe_look(type);
    type.unknown(&BlockFace::unknown);
}

void describe(reflect::Type<BlockRound>& type) {
    type.name("BlockRound");
    type.field("centre", &BlockRound::centre, {.label = "Centre", .unit = "m"});
    type.field("radius", &BlockRound::radius, {.label = "Radius", .unit = "m", .min = 0.0});
    type.field("sides", &BlockRound::sides, {.label = "Sides", .min = least_round_sides, .max = most_cylinder_sides});
    type.field("smooth", &BlockRound::smooth, {.label = "Smooth"});
    describe_look(type);
    type.unknown(&BlockRound::unknown);
}

void describe(reflect::Type<Block>& type) {
    type.name("Block");
    type.field("faces", static_cast<std::vector<BlockFace> Block::*>(&Block::faces), {.label = "Faces"});
    type.field("rounds", static_cast<std::vector<BlockRound> Block::*>(&Block::rounds), {.label = "Round faces"});
    type.field("anchor", static_cast<glm::dvec3 Block::*>(&Block::anchor), {.label = "The pictures are measured from", .unit = "m"});
}

bool BlockLook::same_look(const BlockLook& other) const {
    return material.path == other.material.path && step == other.step && shift == other.shift && turn == other.turn;
}

BlockLook* face_look(BlockShape& block, const std::size_t face) noexcept {
    if (face < block.faces.size()) return &block.faces[face];
    return face < face_count(block) ? &block.rounds[face - block.faces.size()] : nullptr;
}
const BlockLook* face_look(const BlockShape& block, const std::size_t face) noexcept {
    if (face < block.faces.size()) return &block.faces[face];
    return face < face_count(block) ? &block.rounds[face - block.faces.size()] : nullptr;
}
bool face_is_round(const BlockShape& block, const std::size_t face) noexcept { return face >= block.faces.size() && face < face_count(block); }

bool BlockGeometry::has(const std::size_t face) const noexcept {
    return std::any_of(faces.begin(), faces.end(), [&](const Face& f) { return f.face == face; });
}

void face_axes(const glm::dvec3& normal, glm::dvec3& right, glm::dvec3& up) {
    // Up the face; one that lies flat: north.
    const glm::dvec3 above{0.0, 1.0, 0.0};
    up = above - normal * normal.y;
    const double length = glm::length(up);
    if (length < 1e-4) up = glm::dvec3{0.0, 0.0, 1.0} - normal * normal.z;
    up = glm::normalize(up);
    right = glm::cross(normal, up);
}

BlockGeometry block_geometry(const BlockShape& block) {
    BlockGeometry out;
    const auto planes = planes_of(block);
    if (planes.size() < 4) {
        out.open = true;
        return out;
    }
    // Each face: a wide sheet of its plane cut by all the others.
    struct Cut {
        std::size_t plane;
        std::vector<glm::dvec3> corners;
    };
    std::vector<Cut> cuts;
    cuts.reserve(planes.size());
    std::vector<glm::dvec3> polygon, next;
    for (std::size_t i = 0; i < planes.size(); ++i) {
        const auto& p = planes[i];
        glm::dvec3 right, up;
        face_axes(p.normal, right, up);
        const auto middle = p.normal * p.distance;
        polygon = {middle + (-right - up) * far_away, middle + (right - up) * far_away, middle + (right + up) * far_away, middle + (-right + up) * far_away};
        auto centre = middle;
        double reach = far_away * 1.5;
        // A round's chord by its neighbours first: its sheet is small at
        // once, and the others are passed by a glance.
        std::array<std::size_t, 4> first{};
        std::size_t firsts = 0;
        if (p.round) {
            const auto& r = block.rounds[p.face - block.faces.size()];
            const std::size_t sides = sides_of(r);
            const auto put = [&](const std::size_t j) {
                if (j < planes.size() && planes[j].round && planes[j].face == p.face && j != i) first[firsts++] = j;
            };
            put(i - p.side + (p.side + 1) % sides);
            put(i - p.side + (p.side + sides - 1) % sides);
            if (p.ring + 1 < rings_of(r)) put(i + sides);
            if (p.ring > 0) put(i - sides);
        }
        for (std::size_t step = 0; step < planes.size() + firsts && !polygon.empty(); ++step) {
            const auto j = step < firsts ? first[step] : step - firsts;
            if (j == i) continue;
            const auto& q = planes[j];
            const double off = glm::dot(q.normal, centre) - q.distance;
            if (off <= -reach) continue;
            if (glm::dot(p.normal, q.normal) > 1.0 - 1e-12 && std::abs(p.distance - q.distance) <= inside_eps) {
                // The same plane twice: the first's.
                if (j < i) polygon.clear();
                continue;
            }
            next.clear();
            bool cut = false;
            for (std::size_t k = 0; k < polygon.size(); ++k) {
                const auto &a = polygon[k], &b = polygon[(k + 1) % polygon.size()];
                const double da = glm::dot(q.normal, a) - q.distance, db = glm::dot(q.normal, b) - q.distance;
                if (da <= inside_eps) next.push_back(a);
                else cut = true;
                if ((da > inside_eps && db < -inside_eps) || (da < -inside_eps && db > inside_eps)) next.push_back(a + (b - a) * (da / (da - db)));
            }
            if (!cut) continue;
            polygon.swap(next);
            if (polygon.size() < 3) polygon.clear();
            if (polygon.empty()) break;
            centre = glm::dvec3{0.0};
            for (const auto& c : polygon) centre += c;
            centre /= static_cast<double>(polygon.size());
            reach = 0.0;
            for (const auto& c : polygon) reach = (std::max)(reach, glm::distance(c, centre));
            reach += inside_eps;
        }
        if (polygon.empty()) continue;
        for (const auto& c : polygon)
            for (int k = 0; k < 3; ++k)
                if (std::abs(c[k]) > far_away * 0.5) out.open = true;
        if (out.open) return out;
        cuts.push_back({i, polygon});
    }
    // The corners the faces share made one.
    struct Cell {
        std::int64_t x, y, z;
        bool operator==(const Cell&) const = default;
    };
    struct CellHash {
        std::size_t operator()(const Cell& c) const noexcept {
            auto h = static_cast<std::uint64_t>(c.x) * 0x9E3779B97F4A7C15ull;
            h = (h ^ static_cast<std::uint64_t>(c.y)) * 0xC2B2AE3D27D4EB4Full;
            h = (h ^ static_cast<std::uint64_t>(c.z)) * 0x165667B19E3779F9ull;
            return static_cast<std::size_t>(h ^ (h >> 29));
        }
    };
    std::unordered_map<Cell, std::vector<std::uint32_t>, CellHash> cells;
    constexpr double cell = weld_eps * 4.0;
    const auto weld = [&](const glm::dvec3& p) {
        const auto at = [](const double v) { return static_cast<std::int64_t>(std::floor(v / cell)); };
        for (int k = 0; k < 8; ++k) {
            const Cell c{at(p.x + (k & 1 ? weld_eps : -weld_eps)), at(p.y + (k & 2 ? weld_eps : -weld_eps)), at(p.z + (k & 4 ? weld_eps : -weld_eps))};
            if (const auto it = cells.find(c); it != cells.end())
                for (const auto i : it->second)
                    if (glm::distance(out.points[i], p) <= weld_eps) return i;
        }
        const auto i = static_cast<std::uint32_t>(out.points.size());
        out.points.push_back(p);
        cells[{at(p.x), at(p.y), at(p.z)}].push_back(i);
        return i;
    };
    for (const auto& c : cuts) {
        const auto& p = planes[c.plane];
        BlockGeometry::Face face{.face = p.face, .round = p.round, .side = p.side, .ring = p.ring, .normal = p.normal, .distance = p.distance, .corners = {}};
        for (const auto& corner : c.corners) {
            const auto i = weld(corner);
            if (face.corners.empty() || (face.corners.back() != i && face.corners.front() != i)) face.corners.push_back(i);
        }
        if (face.corners.size() < 3) continue;
        // In the order that has its normal out.
        glm::dvec3 turn{0.0};
        for (std::size_t k = 1; k + 1 < face.corners.size(); ++k)
            turn += glm::cross(out.points[face.corners[k]] - out.points[face.corners[0]], out.points[face.corners[k + 1]] - out.points[face.corners[0]]);
        if (glm::length(turn) < 1e-9) continue;
        if (glm::dot(turn, face.normal) < 0.0) std::reverse(face.corners.begin(), face.corners.end());
        out.faces.push_back(std::move(face));
    }
    // The points some face still has.
    std::vector<std::uint32_t> now(out.points.size(), std::numeric_limits<std::uint32_t>::max());
    std::vector<glm::dvec3> points;
    for (auto& f : out.faces)
        for (auto& c : f.corners) {
            if (now[c] == std::numeric_limits<std::uint32_t>::max()) {
                now[c] = static_cast<std::uint32_t>(points.size());
                points.push_back(out.points[c]);
            }
            c = now[c];
        }
    out.points = std::move(points);
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::size_t> known;
    for (std::uint32_t f = 0; f < out.faces.size(); ++f) {
        const auto& corners = out.faces[f].corners;
        for (std::size_t k = 0; k < corners.size(); ++k) {
            const auto a = corners[k], b = corners[(k + 1) % corners.size()];
            const auto key = std::minmax(a, b);
            if (const auto [it, fresh] = known.emplace(std::pair{key.first, key.second}, out.edges.size()); fresh) out.edges.push_back({a, b, f, f});
            else out.edges[it->second].right = f;
        }
    }
    if (out.points.empty()) return out;
    out.low = out.high = out.points.front();
    for (const auto& p : out.points) out.low = glm::min(out.low, p), out.high = glm::max(out.high, p);
    return out;
}

glm::dvec2 block_uv(const BlockShape& block, const BlockGeometry::Face& part, const glm::dvec3& point) {
    if (part.round) {
        const auto& r = block.rounds[part.face - block.faces.size()];
        return picture_place(r, round_place(block, r, part.side, part.ring, point));
    }
    glm::dvec3 right, up;
    face_axes(part.normal, right, up);
    const auto q = point - block.anchor;
    return picture_place(block.faces[part.face], {glm::dot(q, right), glm::dot(q, up)});
}

glm::dvec3 block_normal(const BlockShape& block, const BlockGeometry::Face& part, const glm::dvec3& point) {
    if (!part.round) return part.normal;
    const auto& r = block.rounds[part.face - block.faces.size()];
    if (!r.smooth) return part.normal;
    glm::dvec3 n{0.0};
    for (int k = 0; k < 3; ++k)
        if (r.radius[k] > 0.0) n[k] = (point[k] - r.centre[k]) / (r.radius[k] * r.radius[k]);
    const double length = glm::length(n);
    return length > 1e-9 ? n / length : part.normal;
}

std::optional<std::pair<glm::dvec2, glm::dvec2>> face_extent(const BlockShape& block, const BlockGeometry& geometry, const std::size_t face) {
    if (face_is_round(block, face)) {
        const auto& r = block.rounds[face - block.faces.size()];
        glm::dvec2 low{0.0, std::numeric_limits<double>::max()}, high{round_length(r), std::numeric_limits<double>::lowest()};
        for (const auto& part : geometry.faces) {
            if (part.face != face) continue;
            for (const auto c : part.corners) {
                const auto at = round_place(block, r, part.side, part.ring, geometry.points[c]);
                low.y = (std::min)(low.y, at.y);
                high.y = (std::max)(high.y, at.y);
            }
        }
        if (high.y < low.y) return std::nullopt;
        return std::pair{low, high};
    }
    for (const auto& part : geometry.faces) {
        if (part.face != face) continue;
        glm::dvec3 right, up;
        face_axes(part.normal, right, up);
        glm::dvec2 low{std::numeric_limits<double>::max()}, high{std::numeric_limits<double>::lowest()};
        for (const auto c : part.corners) {
            const auto q = geometry.points[c] - block.anchor;
            const glm::dvec2 at{glm::dot(q, right), glm::dot(q, up)};
            low = glm::min(low, at);
            high = glm::max(high, at);
        }
        return std::pair{low, high};
    }
    return std::nullopt;
}

bool fit_face(BlockShape& block, const BlockGeometry& geometry, const std::size_t face, const glm::dvec2& times) {
    auto* look = face_look(block, face);
    const auto extent = look ? face_extent(block, geometry, face) : std::nullopt;
    if (!extent) return false;
    const auto& [low, high] = *extent;
    look->turn = 0.0;
    look->shift = {tidy(low.x, place_unit), tidy(low.y, place_unit)};
    look->step = {step_of((high.x - low.x) / (std::max)(times.x, 1e-3)), step_of((high.y - low.y) / (std::max)(times.y, 1e-3))};
    return true;
}

namespace {

[[nodiscard]] BlockFace face_of(const glm::dvec3& normal, const double distance) {
    BlockFace f;
    set_plane(f, normal, distance);
    return f;
}

void put_anchor(BlockShape& block, const glm::dvec3& size) { block.anchor = tidy(glm::dvec3{-size.x * 0.5, 0.0, -size.z * 0.5}, place_unit); }

} // namespace

BlockShape box_block(const glm::dvec3& size) {
    BlockShape b;
    b.faces = {face_of({0, 1, 0}, size.y), face_of({0, -1, 0}, 0.0),           face_of({0, 0, -1}, size.z * 0.5),
               face_of({1, 0, 0}, size.x * 0.5), face_of({0, 0, 1}, size.z * 0.5), face_of({-1, 0, 0}, size.x * 0.5)};
    put_anchor(b, size);
    return b;
}

BlockShape wedge_block(const glm::dvec3& size) {
    BlockShape b;
    // The slope through the front edge below and the back one above.
    const glm::dvec3 slope{0.0, size.z, -size.y};
    b.faces = {face_of(slope, slope.z * (-size.z * 0.5)), face_of({0, -1, 0}, 0.0), face_of({1, 0, 0}, size.x * 0.5),
               face_of({0, 0, 1}, size.z * 0.5), face_of({-1, 0, 0}, size.x * 0.5)};
    put_anchor(b, size);
    return b;
}

BlockShape cylinder_block(const glm::dvec3& size, const std::uint32_t sides) {
    BlockShape b;
    b.faces = {face_of({0, 1, 0}, size.y), face_of({0, -1, 0}, 0.0)};
    BlockRound r;
    r.radius = tidy(glm::dvec3{size.x * 0.5, 0.0, size.z * 0.5}, place_unit);
    r.sides = std::clamp(sides, least_round_sides, most_cylinder_sides);
    b.rounds = {r};
    put_anchor(b, size);
    return b;
}

BlockShape ball_block(const glm::dvec3& size, const std::uint32_t sides) {
    BlockShape b;
    BlockRound r;
    r.centre = tidy(glm::dvec3{0.0, size.y * 0.5, 0.0}, place_unit);
    r.radius = tidy(size * 0.5, place_unit);
    r.sides = std::clamp(sides, 4u, most_ball_sides);
    b.rounds = {r};
    put_anchor(b, size);
    return b;
}

BlockShape figure_block(const Figure figure, const glm::dvec3& size, const std::uint32_t sides) {
    switch (figure) {
    case Figure::box: break;
    case Figure::plane: return box_block({size.x, plane_thickness, size.z});
    case Figure::wedge: return wedge_block(size);
    case Figure::cylinder: return cylinder_block(size, sides);
    case Figure::ball: return ball_block(size, sides);
    }
    return box_block(size);
}

std::optional<Figure> figure_of(const BlockShape& block) {
    if (block.rounds.size() == 1) {
        if (block.faces.empty()) return Figure::ball;
        if (block.faces.size() == 2) return Figure::cylinder;
    } else if (block.rounds.empty()) {
        const auto along = std::count_if(block.faces.begin(), block.faces.end(), [](const BlockFace& f) {
            return (std::max)({std::abs(f.normal.x), std::abs(f.normal.y), std::abs(f.normal.z)}) > 0.9999;
        });
        if (block.faces.size() == 6 && along == 6) {
            double up = 0.0, down = 0.0;
            for (const auto& f : block.faces) {
                if (f.normal.y > 0.9999) up = f.distance;
                if (f.normal.y < -0.9999) down = f.distance;
            }
            return up + down <= plane_thickness * 1.001 ? Figure::plane : Figure::box;
        }
        if (block.faces.size() == 5 && along == 4) return Figure::wedge;
    }
    return std::nullopt;
}

void set_look(BlockShape& block, const BlockLook& look) {
    for (std::size_t i = 0; i < face_count(block); ++i) *face_look(block, i) = look;
}

void move_block(BlockShape& block, const glm::dvec3& by) {
    for (auto& f : block.faces) f.distance = tidy(f.distance + glm::dot(f.normal, by), place_unit);
    for (auto& r : block.rounds) r.centre = tidy(r.centre + by, place_unit);
    block.anchor = tidy(block.anchor + by, place_unit);
}

void scale_block(BlockShape& block, const glm::dvec3& about, const glm::dvec3& factor, const bool with_anchor) {
    for (auto& f : block.faces) {
        const auto n = f.normal / factor;
        set_plane(f, n, f.distance - glm::dot(f.normal, about) + glm::dot(n, about));
    }
    for (auto& r : block.rounds) {
        r.centre = tidy(about + (r.centre - about) * factor, place_unit);
        r.radius = tidy(r.radius * glm::abs(factor), place_unit);
    }
    if (with_anchor) block.anchor = tidy(about + (block.anchor - about) * factor, place_unit);
}

BlockRefusal resize_block(BlockShape& block, const glm::dvec3& size) {
    const auto g = block_geometry(block);
    if (!g.ok()) return BlockRefusal::gone;
    const auto now = g.size();
    glm::dvec3 factor{1.0};
    for (int k = 0; k < 3; ++k) {
        if (!(size[k] >= least_block_size) || !(size[k] <= most_block_size)) return BlockRefusal::size;
        factor[k] = size[k] / now[k];
    }
    scale_block(block, {(g.low.x + g.high.x) * 0.5, g.low.y, (g.low.z + g.high.z) * 0.5}, factor, true);
    return BlockRefusal::none;
}

void prune_block(BlockShape& block) {
    const auto g = block_geometry(block);
    if (!g.ok()) return;
    const auto flat = block.faces.size();
    std::size_t at = 0;
    std::erase_if(block.faces, [&](const BlockFace&) { return !g.has(at++); });
    at = flat;
    std::erase_if(block.rounds, [&](const BlockRound&) { return !g.has(at++); });
}

BlockRefusal move_face(BlockShape& block, const std::size_t face, const double by) {
    BlockShape next = block;
    if (face_is_round(block, face)) {
        auto& r = next.rounds[face - block.faces.size()];
        for (int k = 0; k < 3; ++k) {
            if (r.radius[k] <= 0.0) continue;
            if (r.radius[k] + by < least_block_size * 0.5) return BlockRefusal::gone;
            r.radius[k] = tidy(r.radius[k] + by, place_unit);
        }
    } else if (face < block.faces.size()) {
        next.faces[face].distance = tidy(next.faces[face].distance + by * glm::length(next.faces[face].normal), place_unit);
    } else {
        return BlockRefusal::gone;
    }
    const auto g = block_geometry(next);
    if (const auto why = refusal_of(next, g); why != BlockRefusal::none) return why;
    if (!g.has(face)) return BlockRefusal::gone;
    block = std::move(next);
    return BlockRefusal::none;
}

BlockRefusal flatten_rounds(BlockShape& block) {
    if (block.rounds.empty()) return BlockRefusal::none;
    const auto g = block_geometry(block);
    if (!g.ok()) return BlockRefusal::gone;
    std::vector<BlockFace> faces;
    for (std::size_t i = 0; i < block.faces.size(); ++i)
        if (g.has(i)) faces.push_back(block.faces[i]);
    for (const auto& part : g.faces) {
        if (!part.round) continue;
        if (faces.size() >= most_block_faces) return BlockRefusal::many;
        const auto& r = block.rounds[part.face - block.faces.size()];
        BlockFace f;
        static_cast<BlockLook&>(f) = r;
        set_plane(f, part.normal, part.distance);
        // The picture where it was: the round's right as the face has it,
        // and how far apart the two are at one of its corners.
        const auto a = axes_of(r);
        glm::dvec3 middle{0.0};
        for (const auto c : part.corners) middle += g.points[c];
        middle /= static_cast<double>(part.corners.size());
        glm::dvec3 along{0.0};
        along[a.along] = 1.0;
        auto rising = along - part.normal * glm::dot(along, part.normal);
        rising = glm::length(rising) > 1e-6 ? glm::normalize(rising) : glm::dvec3{0.0, 0.0, 1.0};
        const auto across = glm::cross(part.normal, rising);
        glm::dvec3 right, up;
        face_axes(part.normal, right, up);
        const double lean = std::atan2(glm::dot(across, up), glm::dot(across, right)) * 180.0 / pi;
        const auto q = middle - block.anchor;
        const glm::dvec2 flat{glm::dot(q, right), glm::dot(q, up)};
        const auto off = round_place(block, r, part.side, part.ring, middle) - turned(flat, -lean);
        const auto shift = turned(r.shift - off, lean);
        f.shift = {tidy(shift.x, place_unit), tidy(shift.y, place_unit)};
        f.turn = tidy(std::remainder(r.turn + lean, 360.0), place_unit);
        faces.push_back(std::move(f));
    }
    block.faces = std::move(faces);
    block.rounds.clear();
    return BlockRefusal::none;
}

BlockRefusal move_corners(BlockShape& block, const BlockGeometry& geometry, const std::span<const glm::dvec3> wanted) {
    if (!block.rounds.empty()) return BlockRefusal::round;
    const auto count = geometry.points.size();
    if (wanted.size() != count || !geometry.ok()) return BlockRefusal::gone;
    if (count > most_block_faces) return BlockRefusal::many;
    std::vector<glm::dvec3> points;
    points.reserve(count);
    for (const auto& p : wanted) points.push_back(tidy(p, place_unit));
    // The planes with three of the corners and nothing outside: the faces
    // round all of them.
    struct Side {
        glm::dvec3 normal;
        double distance;
        std::vector<std::uint32_t> on;
    };
    constexpr double on_eps = 2e-5;
    std::vector<Side> sides;
    for (std::uint32_t i = 0; i < count; ++i)
        for (std::uint32_t j = i + 1; j < count; ++j)
            for (std::uint32_t k = j + 1; k < count; ++k) {
                const auto &a = points[i], &b = points[j], &c = points[k];
                auto n = glm::cross(b - a, c - a);
                const double length = glm::length(n);
                if (length < 1e-9 || length < 1e-7 * glm::distance(a, b) * glm::distance(a, c)) continue;
                n /= length;
                double d = glm::dot(n, a), low = 0.0, high = 0.0;
                for (std::uint32_t p = 0; p < count && (low >= -on_eps || high <= on_eps); ++p) {
                    const double off = glm::dot(n, points[p]) - d;
                    low = (std::min)(low, off);
                    high = (std::max)(high, off);
                }
                if (low < -on_eps && high > on_eps) continue;
                if (low >= -on_eps && high <= on_eps) return BlockRefusal::gone; // all on one plane
                if (high > on_eps) n = -n, d = -d;
                if (std::any_of(sides.begin(), sides.end(), [&](const Side& s) { return glm::dot(s.normal, n) > 1.0 - 1e-10 && std::abs(s.distance - d) < on_eps * 2.0; }))
                    continue;
                Side side{n, d, {}};
                for (std::uint32_t p = 0; p < count; ++p)
                    if (std::abs(glm::dot(n, points[p]) - d) <= on_eps) side.on.push_back(p);
                sides.push_back(std::move(side));
                if (sides.size() > most_block_faces) return BlockRefusal::many;
            }
    if (sides.size() < 4) return BlockRefusal::gone;
    // A corner in the middle of it all: the block would bend inwards there.
    for (std::uint32_t p = 0; p < count; ++p)
        if (std::none_of(sides.begin(), sides.end(), [&](const Side& s) { return std::abs(glm::dot(s.normal, points[p]) - s.distance) <= weld_eps; }))
            return BlockRefusal::hollow;
    BlockShape next = block;
    next.faces.clear();
    for (const auto& side : sides) {
        // It looks as the face most of its corners were of.
        const BlockGeometry::Face* like = nullptr;
        double best = -1.0;
        for (const auto& f : geometry.faces) {
            const auto shared = std::count_if(side.on.begin(), side.on.end(), [&](const std::uint32_t p) { return std::find(f.corners.begin(), f.corners.end(), p) != f.corners.end(); });
            const double score = static_cast<double>((std::min)(shared, std::ptrdiff_t{3})) + glm::dot(f.normal, side.normal) * 0.4 + 0.4;
            if (score > best) best = score, like = &f;
        }
        auto face = block.faces[like->face];
        // (One that did not move keeps its numbers.)
        if (glm::dot(like->normal, side.normal) < 1.0 - 1e-12 || std::abs(like->distance - side.distance) > place_unit) set_plane(face, side.normal, side.distance);
        next.faces.push_back(std::move(face));
    }
    const auto g = block_geometry(next);
    if (const auto why = refusal_of(next, g); why != BlockRefusal::none) return why;
    block = std::move(next);
    return BlockRefusal::none;
}

std::optional<BlockShape> cut_block(const BlockShape& block, const glm::dvec3& normal, const double distance, const BlockLook& look) {
    if (!(glm::length(normal) > 1e-9) || face_count(block) >= most_block_faces) return std::nullopt;
    BlockShape out = block;
    BlockFace face;
    static_cast<BlockLook&>(face) = look;
    set_plane(face, normal, distance);
    out.faces.push_back(std::move(face));
    const auto g = block_geometry(out);
    if (refusal_of(out, g) != BlockRefusal::none) return std::nullopt;
    prune_block(out);
    return out;
}

std::optional<BlockShape> extrude_face(const BlockShape& block, const BlockGeometry& geometry, const std::size_t face, const double height) {
    if (face >= block.faces.size() || !(height >= least_block_size)) return std::nullopt;
    const auto it = std::find_if(geometry.faces.begin(), geometry.faces.end(), [&](const auto& f) { return f.face == face; });
    if (it == geometry.faces.end()) return std::nullopt;
    const auto& on = *it;
    const auto at = static_cast<std::uint32_t>(it - geometry.faces.begin());
    BlockShape out;
    out.anchor = block.anchor;
    auto top = block.faces[face];
    set_plane(top, on.normal, on.distance + height);
    auto bottom = block.faces[face];
    set_plane(bottom, -on.normal, -on.distance);
    out.faces = {top, bottom};
    for (std::size_t k = 0; k < on.corners.size(); ++k) {
        const auto a = on.corners[k], b = on.corners[(k + 1) % on.corners.size()];
        const BlockGeometry::Face* beside = nullptr;
        for (const auto& e : geometry.edges)
            if ((e.a == a && e.b == b) || (e.a == b && e.b == a)) beside = &geometry.faces[e.left == at ? e.right : e.left];
        // A round side straight along the new block goes on.
        if (beside && beside->round) {
            const auto& r = block.rounds[beside->face - block.faces.size()];
            if (!is_ball(r) && std::abs(on.normal[axes_of(r).along]) > 1.0 - 1e-9) {
                const auto same = [&](const BlockRound& had) { return had.centre == r.centre && had.radius == r.radius; };
                if (std::none_of(out.rounds.begin(), out.rounds.end(), same)) out.rounds.push_back(r);
                continue;
            }
        }
        BlockFace side;
        if (beside) static_cast<BlockLook&>(side) = *face_look(block, beside->face);
        const auto along = geometry.points[b] - geometry.points[a];
        const auto normal = glm::cross(along, on.normal);
        if (glm::length(normal) < 1e-9) continue;
        // (The neighbour's own plane when it goes straight on.)
        if (beside && !beside->round && std::abs(glm::dot(beside->normal, on.normal)) < 1e-9) set_plane(side, beside->normal, beside->distance);
        else set_plane(side, normal, glm::dot(normal, geometry.points[a]));
        out.faces.push_back(std::move(side));
    }
    const auto g = block_geometry(out);
    if (refusal_of(out, g) != BlockRefusal::none) return std::nullopt;
    prune_block(out);
    return out;
}

std::vector<BlockShape> hollow_block(const BlockShape& block, const double thickness, const std::span<const std::size_t> open) {
    const auto g = block_geometry(block);
    if (!g.ok() || !(thickness >= least_block_size)) return {};
    // The walls: floors and ceilings whole, the others between them.
    std::vector<const BlockGeometry::Face*> walls;
    for (const auto& f : g.faces)
        if (std::find(open.begin(), open.end(), f.face) == open.end()) walls.push_back(&f);
    if (walls.empty() || walls.size() > most_cylinder_sides + 2) return {};
    std::stable_sort(walls.begin(), walls.end(), [](const auto* a, const auto* b) { return std::abs(a->normal.y) > std::abs(b->normal.y) + 1e-6; });
    // What is empty inside: something, or there is nothing to make hollow.
    {
        BlockShape empty = block;
        for (const auto* f : walls) empty.faces.push_back(face_of(f->normal, f->distance - thickness));
        const auto inside = block_geometry(empty);
        if (!inside.ok()) return {};
        const auto size = inside.size();
        if ((std::min)({size.x, size.y, size.z}) < least_block_size) return {};
    }
    std::vector<BlockShape> out;
    BlockShape rest = block;
    for (std::size_t i = 0; i < walls.size();) {
        // A round face's sides meet halfway, each the same as the others; a
        // flat one goes through, and the next ones stand on its inner side.
        std::size_t end = i + 1;
        if (walls[i]->round)
            while (end < walls.size() && walls[end]->face == walls[i]->face) ++end;
        const auto& look = *face_look(block, walls[i]->face);
        BlockShape inner = rest;
        for (std::size_t k = i; k < end; ++k) {
            const auto& f = *walls[k];
            BlockShape wall = rest;
            const auto add = [&](const glm::dvec3& normal, const double distance) {
                auto face = face_of(normal, distance);
                static_cast<BlockLook&>(face) = look;
                wall.faces.push_back(std::move(face));
            };
            add(-f.normal, -(f.distance - thickness));
            for (std::size_t j = i; j < end; ++j)
                if (j != k) add(walls[j]->normal - f.normal, walls[j]->distance - f.distance);
            if (refusal_of(wall, block_geometry(wall)) == BlockRefusal::none) {
                prune_block(wall);
                out.push_back(std::move(wall));
            }
            auto face = face_of(f.normal, f.distance - thickness);
            static_cast<BlockLook&>(face) = look;
            inner.faces.push_back(std::move(face));
        }
        if (block_geometry(inner).ok()) {
            prune_block(inner);
            rest = std::move(inner);
        }
        i = end;
    }
    return out;
}

std::optional<BlockHit> ray_block(const BlockGeometry& geometry, const glm::dvec3& from, const glm::dvec3& direction) {
    if (!geometry.ok()) return std::nullopt;
    double enter = 0.0, leave = std::numeric_limits<double>::max();
    std::optional<std::uint32_t> part;
    for (std::uint32_t i = 0; i < geometry.faces.size(); ++i) {
        const auto& f = geometry.faces[i];
        const double off = f.distance - glm::dot(f.normal, from), along = glm::dot(f.normal, direction);
        if (std::abs(along) < 1e-12) {
            if (off < 0.0) return std::nullopt;
            continue;
        }
        const double at = off / along;
        if (along < 0.0) {
            if (at > enter) enter = at, part = i;
        } else {
            leave = (std::min)(leave, at);
        }
    }
    if (!part || enter > leave) return std::nullopt;
    return BlockHit{*part, enter};
}

} // namespace openrts::scene
