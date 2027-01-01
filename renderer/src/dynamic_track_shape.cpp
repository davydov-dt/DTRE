// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "dynamic_track_shape.hpp"

#include <openrts/assets/route_content.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace openrts::renderer {

std::optional<core::VirtualPath> dynamic_track_shape_path(const core::VirtualPath& world_file, const std::uint32_t uid) {
    const auto stem = world_file.with_extension("");
    return world_file.parent().resolve(std::string(stem.filename()) + "." + std::to_string(uid) + ".dyntrack");
}

core::VirtualPath dynamic_track_template() { return core::VirtualPath::parse("GLOBAL/SHAPES/dyntrack.s").value_or(core::VirtualPath{}); }

DynamicTrackObject find_dynamic_track(const core::Vfs& vfs, const core::VirtualPath& path) {
    DynamicTrackObject result;
    const auto name = std::string(path.with_extension("").filename());
    const auto dot = name.rfind('.');
    if (dot == std::string::npos) {
        result.error = "not a dynamic track path";
        return result;
    }
    const auto uid = static_cast<std::uint32_t>(std::strtoul(name.c_str() + dot + 1, nullptr, 10));
    const auto world_file = path.parent().resolve(name.substr(0, dot) + ".w");
    if (!world_file) {
        result.error = "bad world file";
        return result;
    }
    result.world_file = *world_file;
    // Through the route's shared tiles: read once for every object of it.
    const auto shared_tile = assets::RouteContent::for_world_file(vfs, *world_file)->world_tile(*world_file);
    const auto& tile = *shared_tile;
    if (!tile.ok()) {
        result.error = tile.error;
        return result;
    }
    for (const auto& object : tile.objects) {
        if (object.kind == formats::WorldObjectKind::dynamic_track && object.uid == uid) {
            result.sections = object.dynamic_track;
            result.curve = object.track_curve;
            return result;
        }
    }
    result.error = "dynamic track " + std::to_string(uid) + " not in " + world_file->str();
    return result;
}

namespace {

// Along +z, + to the right (+x), as simulation/track_geometry.cpp.
[[nodiscard]] glm::dvec3 forward_of(const double heading) { return {std::sin(heading), 0.0, std::cos(heading)}; }
[[nodiscard]] glm::dvec3 right_of(const double heading) { return {std::cos(heading), 0.0, -std::sin(heading)}; }

// A place on the track's centre line and its axes: along the track, to its
// right, up from it.
struct Frame {
    glm::dvec3 position{0.0};
    glm::dvec3 forward{0.0, 0.0, 1.0};
    glm::dvec3 right{1.0, 0.0, 0.0};
    glm::dvec3 up{0.0, 1.0, 0.0};
};

// The track's centre line: where it is and which way it runs at a distance.
class TrackLine {
public:
    explicit TrackLine(const std::vector<formats::DynamicTrackSection>& sections) {
        glm::dvec3 at{};
        double heading = 0.0;
        double s = 0.0;
        for (const auto& section : sections) {
            const double length = section.length();
            if (!(length > 0.0)) continue;
            parts_.push_back({section, at, heading, s, length});
            const auto end = evaluate(parts_.back(), length);
            at = end.first;
            heading = end.second;
            s += length;
        }
        length_ = s;
    }
    [[nodiscard]] double length() const { return length_; }
    // The point and heading at distance s.
    [[nodiscard]] std::pair<glm::dvec3, double> at(const double s) const {
        if (parts_.empty()) return {{}, 0.0};
        std::size_t i = 0;
        while (i + 1 < parts_.size() && s > parts_[i].start + parts_[i].length) ++i;
        return evaluate(parts_[i], std::clamp(s - parts_[i].start, 0.0, parts_[i].length));
    }
    // Level, as the sections lie in the object's plane.
    [[nodiscard]] Frame frame(const double s) const {
        const auto [position, heading] = at(s);
        return {position, forward_of(heading), right_of(heading), {0.0, 1.0, 0.0}};
    }

private:
    struct Part {
        formats::DynamicTrackSection section;
        glm::dvec3 origin;
        double heading;
        double start;
        double length;
    };
    [[nodiscard]] static std::pair<glm::dvec3, double> evaluate(const Part& part, const double t) {
        double forward = t, lateral = 0.0, turn = 0.0;
        if (part.section.curved && part.section.b > 0.0f) {
            turn = static_cast<double>(part.section.a) * (part.length > 0.0 ? t / part.length : 0.0);
            const double radius = part.section.b;
            forward = radius * std::sin(std::abs(turn));
            lateral = radius * (1.0 - std::cos(turn)) * (turn > 0.0 ? 1.0 : -1.0);
        }
        return {part.origin + forward_of(part.heading) * forward + right_of(part.heading) * lateral, part.heading + turn};
    }
    std::vector<Part> parts_;
    double length_ = 0.0;
};

// A curve's samples (formats::TrackCurve): between two, their place and
// axes in proportion.
class CurveLine {
public:
    explicit CurveLine(const formats::TrackCurve& curve) : samples_(curve.samples) {}
    [[nodiscard]] double length() const { return samples_.size() < 2 ? 0.0 : static_cast<double>(samples_.back().s) - samples_.front().s; }
    [[nodiscard]] Frame frame(double s) const {
        if (samples_.empty()) return {};
        s += samples_.front().s;
        std::size_t i = 0;
        // Samples in order of s: the pair holding it.
        auto it = std::upper_bound(samples_.begin(), samples_.end(), s, [](const double v, const formats::TrackCurveSample& x) { return v < x.s; });
        if (it == samples_.begin()) i = 0;
        else i = static_cast<std::size_t>(it - samples_.begin()) - 1;
        if (i + 1 >= samples_.size()) i = samples_.size() >= 2 ? samples_.size() - 2 : 0;
        const auto& a = samples_[i];
        const auto& b = samples_[(std::min)(i + 1, samples_.size() - 1)];
        const double span = static_cast<double>(b.s) - a.s;
        const double t = span > 1e-9 ? std::clamp((s - a.s) / span, 0.0, 1.0) : 0.0;
        const auto lerp = [t](const double x, const double y) { return x + (y - x) * t; };
        Frame f;
        f.position = {lerp(a.position[0], b.position[0]), lerp(a.position[1], b.position[1]), lerp(a.position[2], b.position[2])};
        // The heading the short way round between the two.
        double dh = static_cast<double>(b.heading) - a.heading;
        while (dh > std::numbers::pi) dh -= 2.0 * std::numbers::pi;
        while (dh < -std::numbers::pi) dh += 2.0 * std::numbers::pi;
        const double heading = a.heading + dh * t;
        const double grade = lerp(a.grade, b.grade);
        const double roll = lerp(a.roll, b.roll);
        f.forward = glm::normalize(glm::dvec3{std::sin(heading), grade, std::cos(heading)});
        const glm::dvec3 level_right = right_of(heading);
        const glm::dvec3 level_up = glm::normalize(glm::cross(f.forward, level_right));
        // Rolled about the track: + the left rail up, the right side down.
        f.right = level_right * std::cos(roll) - level_up * std::sin(roll);
        f.up = level_up * std::cos(roll) + level_right * std::sin(roll);
        return f;
    }

private:
    std::vector<formats::TrackCurveSample> samples_;
};

struct Corner {
    glm::dvec3 p;   // in the piece's space
    glm::dvec2 uv;
    glm::dvec3 n;
    std::uint32_t colour1{}, colour2{};
};

[[nodiscard]] Corner mix(const Corner& a, const Corner& b, const double t) {
    return {a.p + (b.p - a.p) * t, a.uv + (b.uv - a.uv) * t, a.n + (b.n - a.n) * t, t < 0.5 ? a.colour1 : b.colour1, t < 0.5 ? a.colour2 : b.colour2};
}

// The polygon's part with z >= limit (keep_above) or z <= limit.
[[nodiscard]] std::vector<Corner> clip(const std::vector<Corner>& polygon, const double limit, const bool keep_above) {
    std::vector<Corner> out;
    const auto inside = [&](const Corner& c) { return keep_above ? c.p.z >= limit : c.p.z <= limit; };
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const auto& a = polygon[i];
        const auto& b = polygon[(i + 1) % polygon.size()];
        const bool ia = inside(a), ib = inside(b);
        if (ia) out.push_back(a);
        if (ia != ib) {
            const double dz = b.p.z - a.p.z;
            out.push_back(mix(a, b, std::abs(dz) > 1e-12 ? (limit - a.p.z) / dz : 0.0));
        }
    }
    return out;
}

// A corner of the piece, the piece starting at `start` along the line.
template <typename Line>
[[nodiscard]] formats::ShapeMeshVertex bent(const Corner& c, const Line& line, const double start) {
    const auto f = line.frame(start + c.p.z);
    const auto p = f.position + f.right * c.p.x + f.up * c.p.y;
    auto n = f.right * c.n.x + f.up * c.n.y + f.forward * c.n.z;
    const double nl = glm::length(n);
    if (nl > 1e-12) n /= nl;
    formats::ShapeMeshVertex v;
    v.position[0] = static_cast<float>(p.x);
    v.position[1] = static_cast<float>(p.y);
    v.position[2] = static_cast<float>(p.z);
    v.normal[0] = static_cast<float>(n.x);
    v.normal[1] = static_cast<float>(n.y);
    v.normal[2] = static_cast<float>(n.z);
    v.uv[0] = static_cast<float>(c.uv.x);
    v.uv[1] = static_cast<float>(c.uv.y);
    v.colour1 = c.colour1;
    v.colour2 = c.colour2;
    return v;
}

// A vertex of the piece in the piece's space (its node chain applied; MSTS
// row vectors), its normal turned likewise.
[[nodiscard]] Corner corner_of(const assets::Model& piece, const std::uint32_t index, const std::int32_t node) {
    const auto& v = piece.vertices[index];
    glm::dvec3 p{v.position[0], v.position[1], v.position[2]};
    glm::dvec3 n{v.normal[0], v.normal[1], v.normal[2]};
    std::int32_t m = node;
    for (std::size_t guard = 0; m >= 0 && static_cast<std::size_t>(m) < piece.nodes.size() && guard <= piece.nodes.size(); ++guard) {
        const auto& r = piece.nodes[static_cast<std::size_t>(m)].values;
        p = {p.x * r[0] + p.y * r[3] + p.z * r[6] + r[9], p.x * r[1] + p.y * r[4] + p.z * r[7] + r[10], p.x * r[2] + p.y * r[5] + p.z * r[8] + r[11]};
        n = {n.x * r[0] + n.y * r[3] + n.z * r[6], n.x * r[1] + n.y * r[4] + n.z * r[7], n.x * r[2] + n.y * r[5] + n.z * r[8]};
        m = static_cast<std::size_t>(m) < piece.parents.size() ? piece.parents[static_cast<std::size_t>(m)] : -1;
    }
    return {p, {v.uv[0], v.uv[1]}, n, v.colour1, v.colour2};
}

template <typename Line>
assets::Model bend_along(const assets::Model& piece, const Line& line, float length, float subdivision);

} // namespace

assets::Model bend_dynamic_track(const assets::Model& piece, const std::vector<formats::DynamicTrackSection>& sections, const float length,
                                 const float subdivision) {
    return bend_along(piece, TrackLine(sections), length, subdivision);
}

assets::Model bend_track_curve(const assets::Model& piece, const formats::TrackCurve& curve, const float length, const float subdivision) {
    return bend_along(piece, CurveLine(curve), length, subdivision);
}

namespace {

template <typename Line>
assets::Model bend_along(const assets::Model& piece, const Line& line, float length, float subdivision) {
    assets::Model out;
    out.materials = piece.materials;
    out.images = piece.images;
    out.description = piece.description;
    out.origin.importer = "dyntrack";
    out.origin.importer_version = 1;
    formats::ShapeMatrix node;
    node.name = "DYNTRACK";
    const float identity[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    std::copy(std::begin(identity), std::end(identity), node.values);
    out.nodes.push_back(node);
    out.parents.push_back(-1);

    if (!(length > 0.5f)) length = 20.0f;
    if (!(subdivision > 0.1f)) subdivision = 5.0f;
    const double total = line.length();
    if (!(total > 0.0)) {
        out.error = "a dynamic track of no length";
        return out;
    }
    const auto pieces = static_cast<std::size_t>(std::ceil(total / length - 1e-9));
    for (const auto& draw : piece.draws) {
        if (draw.level != 0) continue;
        assets::Draw range{.first_index = static_cast<std::uint32_t>(out.indices.size()),
                           .material = draw.material,
                           .node = 0,
                           .level = 0};
        for (std::uint32_t k = 0; k + 2 < draw.index_count; k += 3) {
            const auto i0 = piece.indices[draw.first_index + k], i1 = piece.indices[draw.first_index + k + 1], i2 = piece.indices[draw.first_index + k + 2];
            if (i0 >= piece.vertices.size() || i1 >= piece.vertices.size() || i2 >= piece.vertices.size()) continue;
            const std::vector<Corner> triangle{corner_of(piece, i0, draw.node), corner_of(piece, i1, draw.node),
                                               corner_of(piece, i2, draw.node)};
            const double low = (std::min)({triangle[0].p.z, triangle[1].p.z, triangle[2].p.z});
            const double high = (std::max)({triangle[0].p.z, triangle[1].p.z, triangle[2].p.z});
            for (std::size_t p = 0; p < pieces; ++p) {
                const double start = static_cast<double>(p) * length;
                const double piece_length = (std::min)(static_cast<double>(length), total - start);
                // The piece cut where the track ends, and across every
                // `subdivision` metres.
                for (double a = 0.0; a < piece_length - 1e-9; a += subdivision) {
                    const double b = (std::min)(a + subdivision, piece_length);
                    if (high < a - 1e-9 || low > b + 1e-9) continue;
                    // The piece's first and last slab keep what sticks out past
                    // its ends (a sleeper's edge, the -0.0001 of dyntrack.s).
                    const bool first = a <= 1e-9, last = b >= piece_length - 1e-9 && piece_length >= length - 1e-6;
                    auto polygon = first ? triangle : clip(triangle, a, true);
                    if (polygon.size() >= 3) polygon = last ? polygon : clip(polygon, b, false);
                    if (polygon.size() < 3) continue;
                    const auto base = static_cast<std::uint32_t>(out.vertices.size());
                    for (const auto& c : polygon) out.vertices.push_back(bent(c, line, start));
                    for (std::uint32_t f = 1; f + 1 < polygon.size(); ++f) {
                        out.indices.push_back(base);
                        out.indices.push_back(base + f);
                        out.indices.push_back(base + f + 1);
                    }
                }
            }
        }
        range.index_count = static_cast<std::uint32_t>(out.indices.size()) - range.first_index;
        if (range.index_count > 0) out.draws.push_back(range);
    }
    if (out.draws.empty()) out.error = "the dynamic track's piece has nothing to draw";
    return out;
}

} // namespace

} // namespace openrts::renderer
