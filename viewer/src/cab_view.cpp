// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "cab_view.hpp"
#include <openrts/core/guarded_job.hpp>
#include "walk_rules.hpp"

#include <openrts/core/load_budget.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/structures.hpp>

#include <algorithm>
#include <cstring>
#include <cctype>
#include <cstdio>
#include <cmath>
#include <map>
#include <string>

#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <openrts/formats/shape_animation.hpp>
#include <openrts/formats/shape_file.hpp>

namespace openrts::viewer {

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// A node hidden by scaling it to nothing (a removed key, a dark lamp).
const glm::mat4 hidden = glm::scale(glm::mat4{1.0f}, glm::vec3{0.0f});

constexpr float cell = 0.25f;

// An MSTS matrix as a column-vector glm matrix (each stored row is a column).
glm::mat4 column_matrix(const formats::ShapeMatrix& shape) {
    const auto& v = shape.values;
    glm::mat4 result{1.0f};
    result[0] = glm::vec4{v[0], v[1], v[2], 0.0f};
    result[1] = glm::vec4{v[3], v[4], v[5], 0.0f};
    result[2] = glm::vec4{v[6], v[7], v[8], 0.0f};
    result[3] = glm::vec4{v[9], v[10], v[11], 1.0f};
    return result;
}

// MSTS row-vector matrix: v' = v * M (three basis rows, then the translation).
glm::vec3 to_parent(const formats::ShapeMatrix& m, const glm::vec3& p) {
    const auto& v = m.values;
    return {p.x * v[0] + p.y * v[3] + p.z * v[6] + v[9], p.x * v[1] + p.y * v[4] + p.z * v[7] + v[10],
            p.x * v[2] + p.y * v[5] + p.z * v[8] + v[11]};
}

glm::vec3 to_shape(const assets::Model& model, std::int32_t node, glm::vec3 p) {
    for (std::size_t guard = 0; node >= 0 && static_cast<std::size_t>(node) < model.nodes.size()
                                && guard <= model.nodes.size();
         ++guard) {
        p = to_parent(model.nodes[static_cast<std::size_t>(node)], p);
        node = static_cast<std::size_t>(node) < model.parents.size() ? model.parents[static_cast<std::size_t>(node)] : -1;
    }
    return p;
}

bool skipped(const std::vector<std::uint8_t>& skip, const std::int32_t node) {
    return node >= 0 && static_cast<std::size_t>(node) < skip.size() && skip[static_cast<std::size_t>(node)] != 0;
}

} // namespace

CabCollision CabCollision::build(const assets::Model& model, const std::vector<std::uint8_t>& leave_out) {
    CabCollision out;
    glm::vec2 lo{1e9f}, hi{-1e9f};
    out.lower_ = glm::vec3{1e9f};
    out.upper_ = glm::vec3{-1e9f};
    for (std::size_t d = 0; d < model.draws.size(); ++d) {
        const auto& draw = model.draws[d];
        if (draw.level != 0 || (d < leave_out.size() && leave_out[d] != 0)) continue;
        if (draw.first_index >= model.indices.size()) continue;
        const auto available = model.indices.size() - draw.first_index;
        const auto count = static_cast<std::uint32_t>((std::min)(static_cast<std::size_t>(draw.index_count), available));
        const auto node = draw.node >= 0 && static_cast<std::size_t>(draw.node) < model.nodes.size() ? draw.node : -1;
        for (std::uint32_t i = 0; i + 2 < count; i += 3) {
            Triangle t;
            glm::vec3* corners[3] = {&t.a, &t.b, &t.c};
            bool valid = true;
            for (int k = 0; k < 3; ++k) {
                const auto index = static_cast<std::size_t>(draw.first_index) + i + static_cast<std::uint32_t>(k);
                if (index >= model.indices.size() || model.indices[index] >= model.vertices.size()) {
                    valid = false;
                    break;
                }
                const auto& v = model.vertices[model.indices[index]];
                *corners[k] = to_shape(model, node, {v.position[0], v.position[1], v.position[2]});
                if (!std::isfinite(corners[k]->x) || !std::isfinite(corners[k]->y) || !std::isfinite(corners[k]->z)) {
                    valid = false;
                    break;
                }
            }
            if (!valid) continue;
            const auto n = glm::cross(t.b - t.a, t.c - t.a);
            const float length = glm::length(n);
            if (!std::isfinite(length) || length < 1e-8f) continue;
            t.normal_y = n.y / length;
            t.node = node;
            for (const auto* p : corners) {
                lo = glm::min(lo, glm::vec2{p->x, p->z});
                hi = glm::max(hi, glm::vec2{p->x, p->z});
                out.lower_ = glm::min(out.lower_, *p);
                out.upper_ = glm::max(out.upper_, *p);
            }
            out.triangles_.push_back(t);
        }
    }
    if (out.triangles_.empty()) return out;
    out.origin_ = lo;
    std::int32_t last = -1;
    for (const auto& t : out.triangles_) last = (std::max)(last, t.node);
    out.node_start_.assign(static_cast<std::size_t>(last + 2), 0);
    for (const auto& t : out.triangles_)
        if (t.node >= 0) ++out.node_start_[static_cast<std::size_t>(t.node) + 1];
    for (std::size_t i = 1; i < out.node_start_.size(); ++i) out.node_start_[i] += out.node_start_[i - 1];
    out.node_items_.resize(out.node_start_.back());
    {
        auto at = out.node_start_;
        for (std::uint32_t index = 0; index < out.triangles_.size(); ++index) {
            const auto n = out.triangles_[index].node;
            if (n >= 0) out.node_items_[at[static_cast<std::size_t>(n)]++] = index;
        }
    }
    const double span_x = static_cast<double>(hi.x) - static_cast<double>(lo.x);
    const double span_z = static_cast<double>(hi.y) - static_cast<double>(lo.y);
    if (!std::isfinite(span_x) || !std::isfinite(span_z)) return out; // no grid: every visit walks the triangles
    // The grid is bounded: a broken shape whose vertices are thousands of
    // kilometres apart must not ask for a grid of billions of cells.
    constexpr int max_side = 1024;
    constexpr std::uint64_t max_entries = 4u * 1024u * 1024u;
    const double side = (std::max)(span_x, span_z);
    const double needed = side > 0.0 ? side / static_cast<double>(max_side - 1) : 0.0;
    out.cell_ = static_cast<float>((std::max)(static_cast<double>(cell), needed));
    if (!(out.cell_ > 0.0f) || !std::isfinite(out.cell_)) out.cell_ = cell;
    const auto count_cells = [&](const double span) {
        const auto n = static_cast<double>(std::ceil(span / out.cell_)) + 1.0;
        return std::clamp(static_cast<int>((std::min)(n, static_cast<double>(max_side))), 1, max_side);
    };
    out.columns_ = count_cells(span_x);
    out.rows_ = count_cells(span_z);
    const auto cell_x = [&](const float x) {
        return std::clamp(static_cast<int>((x - out.origin_.x) / out.cell_), 0, out.columns_ - 1);
    };
    const auto cell_z = [&](const float z) {
        return std::clamp(static_cast<int>((z - out.origin_.y) / out.cell_), 0, out.rows_ - 1);
    };
    const auto range = [&](const Triangle& t, auto&& each) {
        const float x0 = std::min({t.a.x, t.b.x, t.c.x}), x1 = std::max({t.a.x, t.b.x, t.c.x});
        const float z0 = std::min({t.a.z, t.b.z, t.c.z}), z1 = std::max({t.a.z, t.b.z, t.c.z});
        const int c0 = cell_x(x0), c1 = cell_x(x1), r0 = cell_z(z0), r1 = cell_z(z1);
        for (int r = r0; r <= r1; ++r)
            for (int c = c0; c <= c1; ++c) each(static_cast<std::size_t>(r) * static_cast<std::size_t>(out.columns_) + static_cast<std::size_t>(c));
    };
    std::uint64_t entries = 0;
    for (const auto& t : out.triangles_) {
        const float x0 = std::min({t.a.x, t.b.x, t.c.x}), x1 = std::max({t.a.x, t.b.x, t.c.x});
        const float z0 = std::min({t.a.z, t.b.z, t.c.z}), z1 = std::max({t.a.z, t.b.z, t.c.z});
        entries += static_cast<std::uint64_t>(cell_x(x1) - cell_x(x0) + 1) *
                   static_cast<std::uint64_t>(cell_z(z1) - cell_z(z0) + 1);
        if (entries > max_entries) {
            // Too many triangles span a large part of the shape: no grid.
            out.columns_ = out.rows_ = 0;
            return out;
        }
    }
    const auto cells = static_cast<std::size_t>(out.columns_) * static_cast<std::size_t>(out.rows_);
    std::vector<std::uint32_t> counts(cells + 1, 0);
    for (const auto& t : out.triangles_) range(t, [&](const std::size_t i) { ++counts[i + 1]; });
    for (std::size_t i = 1; i < counts.size(); ++i) counts[i] += counts[i - 1];
    out.start_ = counts;
    out.items_.resize(entries);
    for (std::uint32_t index = 0; index < out.triangles_.size(); ++index)
        range(out.triangles_[index], [&](const std::size_t i) { out.items_[counts[i]++] = index; });
    out.heights_.reserve(out.items_.size());
    for (const auto index : out.items_) {
        const auto& t = out.triangles_[index];
        out.heights_.emplace_back(std::min({t.a.y, t.b.y, t.c.y}), std::max({t.a.y, t.b.y, t.c.y}));
    }
    out.seen_.assign(out.triangles_.size(), 0);
    return out;
}

void CabCollision::node_points(const std::int32_t node, std::vector<glm::vec3>& out, const std::size_t step) const {
    if (node < 0 || static_cast<std::size_t>(node) + 1 >= node_start_.size()) return;
    std::size_t k = 0;
    for (auto i = node_start_[static_cast<std::size_t>(node)]; i < node_start_[static_cast<std::size_t>(node) + 1]; ++i) {
        const auto& t = triangles_[node_items_[i]];
        if (k++ % (std::max)(step, std::size_t{1}) != 0) continue;
        out.push_back(t.a);
        out.push_back(t.b);
        out.push_back(t.c);
    }
}

void CabCollision::node_bounds(const std::size_t nodes, std::vector<glm::vec3>& lower, std::vector<glm::vec3>& upper) const {
    lower.assign(nodes, glm::vec3{1e9f});
    upper.assign(nodes, glm::vec3{-1e9f});
    for (const auto& t : triangles_) {
        if (t.node < 0 || static_cast<std::size_t>(t.node) >= nodes) continue;
        auto& lo = lower[static_cast<std::size_t>(t.node)];
        auto& hi = upper[static_cast<std::size_t>(t.node)];
        for (const auto* p : {&t.a, &t.b, &t.c}) {
            lo = glm::min(lo, *p);
            hi = glm::max(hi, *p);
        }
    }
}

std::optional<CabCollision::Hit> CabCollision::ray(const glm::vec3& origin, const glm::vec3& direction, const float reach,
                                                   const std::vector<std::uint8_t>& skip) const {
    const glm::vec3 end = origin + direction * reach;
    std::optional<Hit> best;
    visit_segment(origin, end, [&](const Triangle& t) {
        if (skipped(skip, t.node)) return;
        const glm::vec3 e1 = t.b - t.a, e2 = t.c - t.a;
        const glm::vec3 p = glm::cross(direction, e2);
        const float det = glm::dot(e1, p);
        if (std::abs(det) < 1e-12f) return;
        const float inv = 1.0f / det;
        const glm::vec3 s = origin - t.a;
        const float u = glm::dot(s, p) * inv;
        if (u < 0.0f || u > 1.0f) return;
        const glm::vec3 q = glm::cross(s, e1);
        const float v = glm::dot(direction, q) * inv;
        if (v < 0.0f || u + v > 1.0f) return;
        const float along = glm::dot(e2, q) * inv;
        if (along < 0.0f || along > reach) return;
        if (!best || along < best->distance) best = Hit{along, t.node};
    }, [&](const float share) { return best && best->distance < share * reach; });
    return best;
}

std::shared_ptr<CabCollision> CabCollision::load(const core::Vfs& vfs, const core::VirtualPath& shape, const bool walking) {
    // openRTS's own road, platform or fence: its nearest level's mesh.
    if (const auto structure = renderer::structure_of(vfs, shape)) {
        assets::Model model;
        model.vertices.resize(structure->vertices.size());
        for (std::size_t i = 0; i < structure->vertices.size(); ++i)
            for (int k = 0; k < 3; ++k) model.vertices[i].position[k] = structure->vertices[i].position[static_cast<std::size_t>(k)];
        model.indices = structure->indices;
        for (const auto& part : structure->parts)
            if (part.level == 0) model.draws.push_back({.first_index = part.first, .index_count = part.count, .node = -1, .level = 0});
        return std::make_shared<CabCollision>(build(model));
    }
    try {
        const auto model = assets::load_msts_shape(vfs, shape).model;
        if (!model.ok()) return nullptr;
        if (!walking) return std::make_shared<CabCollision>(build(model));
    // The see-through primitives (walk_rules.hpp): BlendATex ones whose
    // texture keeps little of them. A texture not found or not read leaves
    // its primitive a surface, as before.
    std::vector<std::uint8_t> leave_out(model.draws.size(), 0);
    std::map<std::uint32_t, std::optional<formats::AceRgbaImage>> images; // by Model::images index
    for (std::size_t d = 0; d < model.draws.size(); ++d) {
        const auto& draw = model.draws[d];
        if (draw.level != 0 || draw.material >= model.materials.size()) continue;
        const auto& material = model.materials[draw.material];
        if (viewer::lower(material.shader).rfind("blendatex", 0) != 0) continue;
        const auto* slot = material.drawn_texture();
        if (!slot || slot->image >= model.images.size()) continue;
        auto image = images.find(slot->image);
        if (image == images.end()) {
            std::optional<formats::AceRgbaImage> read;
            for (const auto& candidate : renderer::shape_texture_candidates(shape, model.images[slot->image], {})) {
                if (!assets::exists(vfs, candidate)) continue;
                if (auto decoded = assets::load_texture_image(vfs, candidate); decoded.ok()) read = std::move(*decoded.image);
                break;
            }
            image = images.emplace(slot->image, std::move(read)).first;
        }
        if (!image->second) continue;
        std::vector<float> uvs;
        const auto last = (std::min)(draw.first_index + draw.index_count, static_cast<std::uint32_t>(model.indices.size()));
        for (auto i = draw.first_index; i + 2 < last; i += 3) {
            bool valid = true;
            for (std::uint32_t k = 0; k < 3; ++k) valid = valid && model.indices[i + k] < model.vertices.size();
            if (!valid) continue;
            for (std::uint32_t k = 0; k < 3; ++k) {
                const auto& v = model.vertices[model.indices[i + k]];
                uvs.push_back(v.uv[0]);
                uvs.push_back(v.uv[1]);
            }
        }
        const auto& texture = *image->second;
        if (see_through_for_walking(material.shader, material.alpha_test != 0, uvs, texture.width, texture.height, texture.pixels))
            leave_out[d] = 1;
    }
        return std::make_shared<CabCollision>(build(model, leave_out));
    } catch (...) {
        return nullptr;
    }
}

template <class F> void CabCollision::visit(float x0, float z0, float x1, float z1, F&& f) const {
    if (triangles_.empty()) return;
    if (columns_ <= 0 || rows_ <= 0 || start_.size() != static_cast<std::size_t>(columns_) * static_cast<std::size_t>(rows_) + 1) {
        for (const auto& t : triangles_) f(t);
        return;
    }
    if (x0 > x1) std::swap(x0, x1);
    if (z0 > z1) std::swap(z0, z1);
    const int c0 = static_cast<int>(std::floor((x0 - origin_.x) / cell_));
    const int c1 = static_cast<int>(std::floor((x1 - origin_.x) / cell_));
    const int r0 = static_cast<int>(std::floor((z0 - origin_.y) / cell_));
    const int r1 = static_cast<int>(std::floor((z1 - origin_.y) / cell_));
    if (c1 < 0 || r1 < 0 || c0 >= columns_ || r0 >= rows_) return;
    if (++stamp_ == 0) {
        std::fill(seen_.begin(), seen_.end(), 0u);
        stamp_ = 1;
    }
    for (int r = std::max(r0, 0); r <= std::min(r1, rows_ - 1); ++r) {
        for (int c = std::max(c0, 0); c <= std::min(c1, columns_ - 1); ++c) {
            const auto i = static_cast<std::size_t>(r) * static_cast<std::size_t>(columns_) + static_cast<std::size_t>(c);
            for (auto k = start_[i]; k < start_[i + 1]; ++k) {
                const auto index = items_[k];
                if (seen_[index] == stamp_) continue;
                seen_[index] = stamp_;
                f(triangles_[index]);
            }
        }
    }
}

template <class F, class Done>
void CabCollision::visit_segment(const glm::vec3& a, const glm::vec3& b, F&& f, Done&& done) const {
    if (triangles_.empty()) return;
    if (columns_ <= 0 || rows_ <= 0 || start_.size() != static_cast<std::size_t>(columns_) * static_cast<std::size_t>(rows_) + 1) {
        for (const auto& t : triangles_) f(t);
        return;
    }
    if (++stamp_ == 0) {
        std::fill(seen_.begin(), seen_.end(), 0u);
        stamp_ = 1;
    }
    // A cell goes from the floor to the roof: only what reaches the segment's
    // heights from its share `in` to `out` can meet it there (with a spare
    // for the rounding of both).
    constexpr float spare = 1e-3f, spare_height = 0.01f;
    const auto height_at = [&](const float share) { return a.y + (b.y - a.y) * std::clamp(share, 0.0f, 1.0f); };
    const auto cell_at = [&](const int c, const int r, const float in, const float out) {
        if (c < 0 || r < 0 || c >= columns_ || r >= rows_) return;
        const float from = height_at(in - spare), to = height_at(out + spare);
        const float low = (std::min)(from, to) - spare_height, high = (std::max)(from, to) + spare_height;
        const auto i = static_cast<std::size_t>(r) * static_cast<std::size_t>(columns_) + static_cast<std::size_t>(c);
        for (auto k = start_[i]; k < start_[i + 1]; ++k) {
            if (heights_[k].y < low || heights_[k].x > high) continue; // another cell of it may still
            const auto index = items_[k];
            if (seen_[index] == stamp_) continue;
            seen_[index] = stamp_;
            f(triangles_[index]);
        }
    };
    // Cell by cell along the segment's x-z trace (Amanatides & Woo); where
    // it crosses a corner, both cells beside it too.
    const float ax = (a.x - origin_.x) / cell_, az = (a.z - origin_.y) / cell_;
    const float bx = (b.x - origin_.x) / cell_, bz = (b.z - origin_.y) / cell_;
    int c = static_cast<int>(std::floor(ax)), r = static_cast<int>(std::floor(az));
    const int end_c = static_cast<int>(std::floor(bx)), end_r = static_cast<int>(std::floor(bz));
    const float dx = bx - ax, dz = bz - az;
    const int step_c = dx > 0.0f ? 1 : dx < 0.0f ? -1 : 0;
    const int step_r = dz > 0.0f ? 1 : dz < 0.0f ? -1 : 0;
    constexpr float never = 1e30f;
    const float delta_c = step_c != 0 ? 1.0f / std::abs(dx) : never;
    const float delta_r = step_r != 0 ? 1.0f / std::abs(dz) : never;
    float next_c = step_c > 0 ? (static_cast<float>(c) + 1.0f - ax) * delta_c : step_c < 0 ? (ax - static_cast<float>(c)) * delta_c : never;
    float next_r = step_r > 0 ? (static_cast<float>(r) + 1.0f - az) * delta_r : step_r < 0 ? (az - static_cast<float>(r)) * delta_r : never;
    const auto left_at = [&] { return c == end_c && r == end_r ? 1.0f : (std::min)(next_c, next_r); };
    cell_at(c, r, 0.0f, left_at());
    for (int guard = std::abs(end_c - c) + std::abs(end_r - r) + 2; (c != end_c || r != end_r) && guard > 0; --guard) {
        const float in = (std::min)(next_c, next_r);
        if (done(in - spare)) return;
        if (std::abs(next_c - next_r) < 1e-6f) {
            cell_at(c + step_c, r, in, in);
            cell_at(c, r + step_r, in, in);
            c += step_c;
            r += step_r;
            next_c += delta_c;
            next_r += delta_r;
        } else if (next_c < next_r) {
            c += step_c;
            next_c += delta_c;
        } else {
            r += step_r;
            next_r += delta_r;
        }
        cell_at(c, r, in, left_at());
    }
}

std::optional<float> CabCollision::floor(const float x, const float z, const float low, const float high,
                                         const std::vector<std::uint8_t>& skip) const {
    std::optional<float> best;
    visit(x, z, x, z, [&](const Triangle& t) {
        if (std::abs(t.normal_y) < 0.6f || skipped(skip, t.node)) return;
        // Barycentric (x, z) in the triangle's ground projection.
        const float d = (t.b.z - t.c.z) * (t.a.x - t.c.x) + (t.c.x - t.b.x) * (t.a.z - t.c.z);
        if (std::abs(d) < 1e-9f) return;
        const float u = ((t.b.z - t.c.z) * (x - t.c.x) + (t.c.x - t.b.x) * (z - t.c.z)) / d;
        const float v = ((t.c.z - t.a.z) * (x - t.c.x) + (t.a.x - t.c.x) * (z - t.c.z)) / d;
        const float w = 1.0f - u - v;
        if (u < 0.0f || v < 0.0f || w < 0.0f) return;
        const float y = u * t.a.y + v * t.b.y + w * t.c.y;
        if (y < low || y > high) return;
        if (!best || y > *best) best = y;
    });
    return best;
}

bool CabCollision::crosses(const glm::vec3& a, const glm::vec3& b, const std::vector<std::uint8_t>& skip) const {
    const glm::vec3 direction = b - a;
    bool hit = false;
    visit_segment(a, b, [&](const Triangle& t) {
        if (hit || skipped(skip, t.node)) return;
        // Möller–Trumbore, the segment a + s·direction, s in [0, 1].
        const glm::vec3 e1 = t.b - t.a, e2 = t.c - t.a;
        const glm::vec3 p = glm::cross(direction, e2);
        const float det = glm::dot(e1, p);
        if (std::abs(det) < 1e-9f) return;
        const float inv = 1.0f / det;
        const glm::vec3 s = a - t.a;
        const float u = glm::dot(s, p) * inv;
        if (u < 0.0f || u > 1.0f) return;
        const glm::vec3 q = glm::cross(s, e1);
        const float v = glm::dot(direction, q) * inv;
        if (v < 0.0f || u + v > 1.0f) return;
        const float along = glm::dot(e2, q) * inv;
        if (along >= 0.0f && along <= 1.0f) hit = true;
    }, [&](float) { return hit; });
    return hit;
}

bool CabView::has_room(const formats::WagonDefinition& car) {
    return (car.engine && !car.engine->cabin.empty()) || !car.interior.empty();
}

std::unique_ptr<CabView> CabView::create(const core::Vfs& vfs, const formats::WagonDefinition& car,
                                         const core::VirtualPath& file) {
    // An engine's Cabin (its cab, or a motor car's salon), else a passenger
    // car's Interior (RTS 0x51CD88 / 0x515434).
    const bool cabin = car.engine && !car.engine->cabin.empty();
    if (!cabin && car.interior.empty()) return nullptr;
    const auto drawn = file.parent().resolve(cabin ? car.engine->cabin : car.interior);
    if (!drawn) return nullptr;
    // An RTS .repaint names the shape and its .sd; the model is drawn from
    // the repaint (its TextureReplace images, renderer::load_model_asset, as
    // RTS's 0x4AAAE0 for cabs and salons too), read from its shape.
    auto shape = drawn;
    auto sd = shape->with_extension(".sd");
    if (core::fold_case(std::string(shape->extension())) == ".repaint") {
        const auto repaint = formats::load_repaint(vfs, *shape);
        if (!repaint.ok()) return nullptr;
        const auto base = shape->parent();
        shape = base.resolve(repaint.shape);
        if (!shape) return nullptr;
        if (!repaint.description.empty()) {
            if (const auto d = base.resolve(repaint.description)) sd = *d;
        } else {
            sd = shape->with_extension(".sd");
        }
    }
    if (!assets::exists(vfs, *shape)) return nullptr;
    auto view = std::make_unique<CabView>();
    view->shape_ = *drawn;
    view->shape_file_ = *shape;
    view->salon_ = !cabin;
    // Cabin ( "x.s" 1 ) turns the cab round (0x44247C: == 1); InteriorFile's
    // Flipped any value but 0 (0x515434: & 0xC).
    view->turned_ = cabin ? car.engine->cabin_param == 1 : car.interior_flipped != 0;
    view->cab_ = formats::load_cab_description(vfs, sd);
    if (!view->cab_.ok()) return nullptr;
    view->screens_ = std::make_unique<CabScreens>(view->cab_, view->shape_file_, &vfs);
    if (view->screens_->empty()) view->screens_.reset();
    if (!view->cab_.chairs.empty()) {
        const auto& seat = view->cab_.chairs.front().seated;
        view->eye_ = {seat[0], seat[1], seat[2]};
    }
    view->doors_.resize(view->cab_.doors.size());
    view->windows_.resize(view->cab_.windows.size());
    view->size_state();
    // Opened: open from the start (RTS 0x51CD88 sets State and SetState).
    // The view's own state, the car's when bound to a car seen first.
    for (std::size_t i = 0; i < view->doors_.size(); ++i) {
        const auto root = view->door_root(i);
        view->own_.doors[i].target = view->cab_.doors[root].opened;
        view->own_.doors[i].open = view->own_.doors[i].target ? 1.0f : 0.0f;
    }
    for (std::size_t i = 0; i < view->windows_.size(); ++i) {
        view->own_.windows[i].target = view->cab_.windows[i].opened;
        view->own_.windows[i].open = view->own_.windows[i].target ? 1.0f : 0.0f;
    }
    view->acoustics_ = audio::InteriorAcoustics(view->cab_);
    // The cab shape's surfaces and nodes for the engineer on foot, read
    // aside (the renderer keeps no vertices on the CPU).
    view->loading_ = std::async(std::launch::async, [&vfs, path = *shape]() -> std::shared_ptr<Geometry> {
        const core::LoadSlot load_slot; // the loading threads' budget
        try {
            const core::LoadSlot load_slot; // the loading threads' budget
            const auto model = assets::load_msts_shape(vfs, path).model;
            if (!model.ok()) return nullptr;
            auto g = std::make_shared<Geometry>();
        g->collision = CabCollision::build(model);
        g->rig = std::make_shared<const assets::Model>(model);
        g->hierarchy = model.parents;
        g->origins.resize(model.nodes.size());
        g->last_frames.resize(model.nodes.size());
        g->first_frames.resize(model.nodes.size());
        if (!model.animations.empty() && model.animations.front().frame_rate > 0) g->frame_rate = model.animations.front().frame_rate;
        for (std::size_t i = 0; i < model.nodes.size(); ++i) {
            g->origins[i] = to_shape(model, static_cast<std::int32_t>(i), glm::vec3{0.0f});
            g->nodes.emplace(lower(model.nodes[i].name), static_cast<std::int32_t>(i));
            g->last_frames[i] = assets::last_key_frame(model, 0, i);
            g->first_frames[i] = assets::first_key_frame(model, 0, i);
            }
            return g;
        } catch (...) {
            return nullptr;
        }
    });
    return view;
}

void CabView::size_state() {
    state_->doors.resize(cab_.doors.size());
    state_->windows.resize(cab_.windows.size());
    state_->blink_clock.resize(cab_.displays.size(), 0.0f);
    if (state_->animations.size() < free_anims_.size()) state_->animations.resize(free_anims_.size());
}

void CabView::bind_state(simulation::CarCab& state) {
    if (&state == state_) return;
    if (!state.made) {
        // The car seen for the first time: as this view starts it (the
        // .sd's starting states).
        state = *state_;
        state.made = true;
    }
    state_ = &state;
    size_state();
    follow_doors();
    rebuild_skip();
}

void CabView::unbind_state() {
    if (state_ == &own_) return;
    own_ = *state_;
    state_ = &own_;
}

void CabView::bind(const assets::Model& rig) {
    std::map<std::string, std::int32_t> nodes;
    for (std::size_t i = 0; i < rig.nodes.size(); ++i) nodes.emplace(lower(rig.nodes[i].name), static_cast<std::int32_t>(i));
    auto find = [&](const std::string& name) -> Bound {
        const auto it = nodes.find(lower(name));
        if (it == nodes.end()) return {};
        return {it->second, assets::last_key_frame(rig, 0, static_cast<std::size_t>(it->second)),
                assets::first_key_frame(rig, 0, static_cast<std::size_t>(it->second))};
    };
    switches_.clear();
    displays_.clear();
    switch_source_.clear();
    switch_nodes_ = 0;
    for (const auto& s : cab_.switches) {
        switches_.push_back(find(s.name));
        if (switches_.back().node >= 0) ++switch_nodes_;
        switch_source_.push_back(cab_.root_switch(s.id));
    }
    for (const auto& d : cab_.displays) displays_.push_back(find(d.name));
    state_nodes_.clear();
    for (const auto& d : cab_.displays) {
        std::vector<std::int32_t> list;
        for (const auto& name : d.state_nodes) list.push_back(find(name).node);
        state_nodes_.push_back(std::move(list));
    }
    // The car's blinking goes on from where it is (a view drawn anew).
    state_->blink_clock.resize(cab_.displays.size(), 0.0f);
    signal_lights_.clear();
    for (const auto& light : cab_.signalization.lights) signal_lights_.push_back(find(light).node);
    lamp_nodes_.clear();
    for (const auto& lamp : cab_.lights) lamp_nodes_.push_back(lamp.name.empty() ? -1 : find(lamp.name).node);
    bound_ = true;
}

void CabView::step_displays(const float elapsed) {
    size_state();
    for (std::size_t i = 0; i < cab_.displays.size(); ++i) {
        const float blink = cab_.displays[i].blink;
        if (blink <= 0.0f) continue;
        auto& clock = state_->blink_clock[i];
        clock += elapsed;
        if (clock > blink * 2.0f) clock = std::fmod(clock, blink * 2.0f);
    }
    for (std::size_t k = 0; k < free_anims_.size(); ++k) {
        const auto& def = free_anims_[k];
        auto& a = state_->animations[k];
        const bool running = k < free_anim_running_.size() && free_anim_running_[k] != 0;
        if (!def.continuous) {
            // Not CONTINUOUS (the ЭП20's mirrors: the DLL keeps it running
            // while they are out): to the last key frame while running, back
            // to the first when not. Until 2026-11-22 it went round and
            // round and stood wherever the DLL stopped it.
            const float step = elapsed / def.time;
            a.phase = running ? (std::min)(a.phase + step, 1.0f) : (std::max)(a.phase - step, 0.0f);
            a.moving = running ? a.phase < 1.0f : a.phase > 0.0f;
            continue;
        }
        if (!def.loop) {
            // CONTINUOUS without LOOP goes to its last key frame and back
            // (ts.h's FreeAnimation: bit 2 LOOP, byte 1's "goes down"). The
            // ЭП1М-500's new cab keys its wipers one way only: going round
            // they jumped back to the left (testers, 2026-11-22). Keys made
            // there and back (the old cab's, the ЭД4М's) look the same either
            // way. Stopped, RETURNS goes on to frame 0, else it stands.
            if (!running && (!a.moving || !def.returns)) {
                a.moving = false;
                continue;
            }
            a.moving = true;
            const float step = elapsed / def.time;
            a.phase += a.down ? -step : step;
            if (a.phase >= 1.0f) {
                a.phase = 2.0f - a.phase;
                a.down = true;
            }
            if (a.phase <= 0.0f) {
                a.phase = 0.0f;
                a.down = false;
                if (!running) a.moving = false; // back at frame 0
            }
            continue;
        }
        if (!running && (!a.moving || !def.returns)) {
            a.moving = false; // stopped where it is
            continue;
        }
        a.moving = true;
        a.phase += elapsed / def.time;
        if (a.phase >= 1.0f) {
            if (running) {
                a.phase = std::fmod(a.phase, 1.0f);
            } else {
                a.phase = 0.0f; // the round finished: it stands
                a.moving = false;
            }
        }
    }
}

void CabView::poll() {
    if (geometry_ || !loading_.valid()) return;
    if (loading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    geometry_ = core::guarded_job([&] { return loading_.get(); }, [](const std::string&) { return std::shared_ptr<Geometry>(); });
    if (!geometry_) return;
    free_anims_.clear();
    for (const auto& animation : cab_.animations) {
        FreeAnim a;
        a.time = animation.anim_time > 0.0f ? animation.anim_time : 1.0f;
        a.returns = lower(animation.flags).find("returns") != std::string::npos;
        a.continuous = lower(animation.flags).find("continuous") != std::string::npos;
        a.loop = lower(animation.flags).find("loop") != std::string::npos;
        for (const auto& name : animation.nodes) {
            const auto it = geometry_->nodes.find(lower(name));
            if (it == geometry_->nodes.end()) continue; // a misspelt one (the ВЛ80Т's WIRER2) moves nothing, as in RTS
            const float last = geometry_->last_frames[static_cast<std::size_t>(it->second)];
            if (last <= 0.0f) continue;
            a.nodes.push_back(it->second);
            a.last.push_back(last);
        }
        free_anims_.push_back(std::move(a));
    }
    size_state(); // the car's animations as many as the cab's
    // A node and every node below it.
    const auto with_children = [&](const std::int32_t top) {
        std::vector<std::int32_t> nodes{top};
        for (bool grew = true; grew;) {
            grew = false;
            for (std::size_t n = 0; n < geometry_->hierarchy.size(); ++n) {
                const auto parent = geometry_->hierarchy[n];
                if (parent < 0 || std::find(nodes.begin(), nodes.end(), parent) == nodes.end()) continue;
                if (std::find(nodes.begin(), nodes.end(), static_cast<std::int32_t>(n)) != nodes.end()) continue;
                nodes.push_back(static_cast<std::int32_t>(n));
                grew = true;
            }
        }
        return nodes;
    };
    for (std::size_t i = 0; i < cab_.doors.size() && i < doors_.size(); ++i) {
        auto& door = doors_[i];
        const auto it = geometry_->nodes.find(lower(cab_.doors[i].name));
        if (it == geometry_->nodes.end()) continue;
        door.node = it->second;
        door.last_frame = geometry_->last_frames[static_cast<std::size_t>(it->second)];
        door.first_frame = geometry_->first_frames[static_cast<std::size_t>(it->second)];
        door.nodes = with_children(door.node);
    }
    for (std::size_t i = 0; i < cab_.windows.size() && i < windows_.size(); ++i) {
        const auto it = geometry_->nodes.find(lower(cab_.windows[i].name));
        if (it == geometry_->nodes.end()) continue;
        windows_[i].node = it->second;
        windows_[i].last_frame = geometry_->last_frames[static_cast<std::size_t>(it->second)];
        windows_[i].first_frame = geometry_->first_frames[static_cast<std::size_t>(it->second)];
        windows_[i].nodes = with_children(windows_[i].node);
    }
    build_owners();
    rebuild_skip();
}

void CabView::build_owners() {
    const auto count = geometry_->hierarchy.size();
    owner_.assign(count, 0);
    // A node belongs to the nearest control above it (itself first).
    std::vector<std::int32_t> direct(count, 0);
    for (std::size_t i = 0; i < cab_.displays.size(); ++i) {
        const auto it = geometry_->nodes.find(lower(cab_.displays[i].name));
        if (it != geometry_->nodes.end()) direct[static_cast<std::size_t>(it->second)] = -static_cast<std::int32_t>(i + 1);
    }
    for (std::size_t i = 0; i < cab_.switches.size(); ++i) {
        const auto it = geometry_->nodes.find(lower(cab_.switches[i].name));
        if (it != geometry_->nodes.end()) direct[static_cast<std::size_t>(it->second)] = static_cast<std::int32_t>(i + 1);
    }
    for (std::size_t n = 0; n < count; ++n) {
        std::int32_t node = static_cast<std::int32_t>(n);
        for (std::size_t guard = 0; node >= 0 && guard <= count; ++guard) {
            if (direct[static_cast<std::size_t>(node)] != 0) {
                owner_[n] = direct[static_cast<std::size_t>(node)];
                break;
            }
            node = geometry_->hierarchy[static_cast<std::size_t>(node)];
        }
    }
    // The middle of each control's surfaces, for its caption.
    std::vector<glm::vec3> lower, upper;
    geometry_->collision.node_bounds(count, lower, upper);
    std::vector<glm::vec3> s_lo(cab_.switches.size(), glm::vec3{1e9f}), s_hi(cab_.switches.size(), glm::vec3{-1e9f});
    std::vector<glm::vec3> d_lo(cab_.displays.size(), glm::vec3{1e9f}), d_hi(cab_.displays.size(), glm::vec3{-1e9f});
    for (std::size_t n = 0; n < count; ++n) {
        if (owner_[n] == 0 || lower[n].x > upper[n].x) continue;
        if (owner_[n] > 0) {
            const auto i = static_cast<std::size_t>(owner_[n] - 1);
            s_lo[i] = glm::min(s_lo[i], lower[n]);
            s_hi[i] = glm::max(s_hi[i], upper[n]);
        } else {
            const auto i = static_cast<std::size_t>(-owner_[n] - 1);
            d_lo[i] = glm::min(d_lo[i], lower[n]);
            d_hi[i] = glm::max(d_hi[i], upper[n]);
        }
    }
    switch_lower_ = s_lo;
    switch_upper_ = s_hi;
    switch_owned_.assign(cab_.switches.size(), {});
    for (std::size_t n = 0; n < count; ++n) {
        if (owner_[n] > 0) switch_owned_[static_cast<std::size_t>(owner_[n] - 1)].push_back(static_cast<std::uint32_t>(n));
    }
    control_centres_.assign(cab_.switches.size(), std::nullopt);
    display_centres_.assign(cab_.displays.size(), std::nullopt);
    for (std::size_t i = 0; i < s_lo.size(); ++i)
        if (s_lo[i].x <= s_hi[i].x) control_centres_[i] = (s_lo[i] + s_hi[i]) * 0.5f;
    for (std::size_t i = 0; i < d_lo.size(); ++i)
        if (d_lo[i].x <= d_hi[i].x) display_centres_[i] = (d_lo[i] + d_hi[i]) * 0.5f;
}

std::optional<glm::vec3> CabView::control_label_point(const std::size_t switch_index) const {
    if (switch_index < control_centres_.size() && control_centres_[switch_index]) return control_centres_[switch_index];
    return control_point(switch_index);
}

std::optional<glm::vec3> CabView::display_label_point(const std::size_t display_index) const {
    if (display_index < display_centres_.size() && display_centres_[display_index]) return display_centres_[display_index];
    return display_point(display_index);
}

glm::mat4 CabView::placement() const noexcept {
    return turned_ ? glm::rotate(glm::mat4{1.0f}, 3.14159265f, glm::vec3{0.0f, 1.0f, 0.0f}) : glm::mat4{1.0f};
}

std::optional<std::size_t> CabView::find_window(const std::string_view name) const {
    const auto wanted = lower(std::string(name));
    for (std::size_t i = 0; i < cab_.windows.size(); ++i)
        if (lower(cab_.windows[i].name) == wanted) return i;
    return std::nullopt;
}

bool CabView::window_open(const std::size_t window) const noexcept {
    // A window without a node of its own is an opening.
    return window < windows_.size() && (windows_[window].node < 0 || window_state(window).open >= 0.95f);
}

float CabView::sound_transmission(const int from, const int to) const {
    // A door or window with a node passes sound as far as the node has
    // opened; one without passes it by its state (RTS 0x5143DC: the node's
    // position, else the activator's State).
    const auto fractions = [](const std::vector<Door>& list, const std::vector<simulation::CabOpening>& states) {
        std::vector<float> out(list.size());
        for (std::size_t i = 0; i < list.size() && i < states.size(); ++i)
            out[i] = list[i].node >= 0 ? states[i].open : (states[i].target ? 1.0f : 0.0f);
        return out;
    };
    return acoustics_.transmission(from, to, fractions(doors_, state_->doors), fractions(windows_, state_->windows));
}

void CabView::toggle_window(const std::size_t window) {
    if (window >= windows_.size()) return;
    window_state(window).target = !window_state(window).target;
    if (window < cab_.windows.size()) sound(cab_.windows[window].sms_triggers, window_state(window).target);
}

std::vector<float> CabView::switch_node_frames() const {
    // Each switch's node at the frame it is drawn at (-1: at rest, as the
    // shape has it), and the doors', windows' and FreeAnimations' nodes as
    // adjustments() draws them: a control hung on a window (the ТЭ10М's
    // vent ftchm on its sliding window oktchm) is drawn where the window
    // takes it, and picked there (testers 2026-12-05: the vent answered only
    // where it hung with the window shut).
    std::vector<float> frames(geometry_ && geometry_->rig ? geometry_->rig->nodes.size() : 0, -1.0f);
    const auto set = [&](const std::int32_t node, const float frame) {
        if (node >= 0 && static_cast<std::size_t>(node) < frames.size()) frames[static_cast<std::size_t>(node)] = frame;
    };
    for (const auto& [list, states] : {std::pair{&doors_, &state_->doors}, std::pair{&windows_, &state_->windows}})
        for (std::size_t k = 0; k < list->size() && k < states->size(); ++k)
            if ((*list)[k].last_frame > 0.0f) set((*list)[k].node, (*list)[k].at((*states)[k].open));
    for (std::size_t k = 0; k < free_anims_.size() && k < state_->animations.size(); ++k) {
        const float phase = state_->animations[k].phase;
        if (phase <= 0.0f) continue;
        for (std::size_t n = 0; n < free_anims_[k].nodes.size(); ++n) set(free_anims_[k].nodes[n], phase * free_anims_[k].last[n]);
    }
    for (std::size_t i = 0; i < switch_frames_.size() && i < switches_.size(); ++i) {
        const auto node = switches_[i].node;
        if (switch_frames_[i] >= 0.0f && node >= 0 && static_cast<std::size_t>(node) < frames.size())
            frames[static_cast<std::size_t>(node)] = switch_frames_[i];
    }
    return frames;
}

glm::mat4 CabView::switch_pose(const std::size_t index, const std::vector<float>& node_frames) const {
    // What takes switch `index`'s rest-pose surfaces to where they are drawn:
    // (posed parent chain) x (posed local) x (rest local)^-1 x (rest parent chain)^-1.
    // A control hung on another's node (the VL10's sun visor: STORM2 on
    // STORM1) is drawn where its parent's pose takes it, and is picked there
    // (before 2026-12-03 under its parent's rest pose: a visor let down was
    // caught only where it hung at the start; testers).
    // A switch at rest on a posed parent (the vent on an open window) goes
    // with its parent.
    if (!geometry_ || !geometry_->rig || index >= switches_.size()) return glm::mat4{1.0f};
    const auto& rig = *geometry_->rig;
    const auto node = switches_[index].node;
    const auto count = rig.nodes.size();
    if (node < 0 || static_cast<std::size_t>(node) >= count) return glm::mat4{1.0f};
    glm::mat4 parent{1.0f}, parent_posed{1.0f};
    std::size_t guard = 0;
    for (auto p = rig.parents[static_cast<std::size_t>(node)]; p >= 0 && static_cast<std::size_t>(p) < count && guard <= count;
         p = rig.parents[static_cast<std::size_t>(p)], ++guard) {
        const auto at = static_cast<std::size_t>(p);
        const auto rest_local = column_matrix(rig.nodes[at]);
        parent = rest_local * parent;
        const bool posed = at < node_frames.size() && node_frames[at] >= 0.0f;
        parent_posed = (posed ? column_matrix(assets::animate_node(rig, 0, at, node_frames[at])) : rest_local) * parent_posed;
    }
    const auto rest = column_matrix(rig.nodes[static_cast<std::size_t>(node)]);
    const bool own = index < switch_frames_.size() && switch_frames_[index] >= 0.0f;
    const auto posed = own ? column_matrix(assets::animate_node(rig, 0, static_cast<std::size_t>(node), switch_frames_[index])) : rest;
    return parent_posed * posed * glm::inverse(rest) * glm::inverse(parent);
}

bool CabView::switch_moved(const std::size_t index, const std::vector<float>& node_frames) const {
    if (index < switch_frames_.size() && switch_frames_[index] >= 0.0f) return true;
    if (!geometry_ || !geometry_->rig || index >= switches_.size()) return false;
    const auto& rig = *geometry_->rig;
    const auto count = rig.nodes.size();
    const auto node = switches_[index].node;
    if (node < 0 || static_cast<std::size_t>(node) >= count) return false;
    std::size_t guard = 0;
    for (auto p = rig.parents[static_cast<std::size_t>(node)]; p >= 0 && static_cast<std::size_t>(p) < count && guard <= count;
         p = rig.parents[static_cast<std::size_t>(p)], ++guard)
        if (static_cast<std::size_t>(p) < node_frames.size() && node_frames[static_cast<std::size_t>(p)] >= 0.0f) return true;
    return false;
}

std::optional<glm::vec3> CabView::control_drawn_point(const std::size_t switch_index) const {
    const auto rest = control_label_point(switch_index);
    if (!rest) return std::nullopt;
    const auto frames = switch_node_frames();
    if (!switch_moved(switch_index, frames)) return rest;
    return glm::vec3{switch_pose(switch_index, frames) * glm::vec4{*rest, 1.0f}};
}

std::optional<CabView::Picked> CabView::pick(const glm::vec3& origin, const glm::vec3& direction, const float reach) const {
    if (!geometry_) return std::nullopt;
    // RTS 0x528EA0: a control answers only with the eye within its Radius of
    // its .sd Position (no Radius: openRTS's reach).
    auto within = [&](const std::array<float, 3>& position, const float radius) {
        if (radius <= 0.0f) return true;
        const glm::vec3 p{position[0], position[1], position[2]};
        return glm::distance(origin, p) <= radius;
    };
    std::optional<Picked> best;
    // The switches whose nodes are drawn away from their rest pose are tested
    // where they are (RTS picks a control by drawing its node, 0x5290C8): the
    // ray taken back into the node's rest pose, against its own surfaces.
    auto skip = skip_;
    // Nodes not drawn now (a lamp out) are not there to be met.
    const auto shown = [&](const std::uint32_t n) { return n >= hidden_nodes_.size() || hidden_nodes_[n] == 0; };
    if (skip.size() < hidden_nodes_.size()) skip.resize(hidden_nodes_.size(), 0);
    for (std::size_t n = 0; n < hidden_nodes_.size(); ++n)
        if (hidden_nodes_[n]) skip[n] = 1;
    std::optional<CabCollision::Hit> hit;
    const auto& rig = geometry_->rig;
    // Windows drawn away from their rest pose (a slid or swung window) are
    // met where they are drawn, as RTS's pick draws the cab as it stands
    // (0x417114): their own surfaces, not the switches on them (tried posed
    // below). Not in `hit`: that keeps the switches' posed hits only.
    std::optional<CabCollision::Hit> window_hit;
    if (rig && !rig->animations.empty()) {
        if (skip.size() < owner_.size()) skip.resize(owner_.size(), 0);
        for (std::size_t k = 0; k < windows_.size() && k < state_->windows.size(); ++k) {
            const auto& window = windows_[k];
            const float open = state_->windows[k].open;
            if (window.node < 0 || window.last_frame <= 0.0f || open <= 0.0f) continue;
            std::vector<std::int32_t> surfaces;
            for (const auto n : window.nodes) {
                if (n < 0 || static_cast<std::size_t>(n) >= owner_.size() || owner_[static_cast<std::size_t>(n)] > 0) continue;
                skip[static_cast<std::size_t>(n)] = 1;
                if (shown(static_cast<std::uint32_t>(n))) surfaces.push_back(n);
            }
            if (surfaces.empty()) continue;
            const auto h = geometry_->collision.ray_posed(*rig, window.node, window.at(open), surfaces, origin, direction, reach);
            if (h && (!window_hit || h->distance < window_hit->distance)) window_hit = h;
        }
    }
    if (rig && !rig->animations.empty() && !switches_.empty()) {
        const auto nodes = owner_.size();
        if (skip.size() < nodes) skip.resize(nodes, 0);
        std::vector<std::uint8_t> only(nodes, 1);
        const auto posed_frame = switch_node_frames();
        for (std::size_t i = 0; i < switches_.size(); ++i) {
            const auto node = switches_[i].node;
            if (node < 0 || static_cast<std::size_t>(node) >= rig->nodes.size() || !switch_moved(i, posed_frame)) continue;
            if (i >= switch_owned_.size() || switch_owned_[i].empty()) continue;
            // Its nodes leave the rest-pose test and are tried posed.
            for (const auto n : switch_owned_[i]) skip[n] = 1;
            if (switch_lower_[i].x > switch_upper_[i].x) continue; // no surfaces
            const glm::mat4 back = glm::inverse(switch_pose(i, posed_frame));
            const glm::vec3 o{back * glm::vec4{origin, 1.0f}};
            const glm::vec3 d = glm::normalize(glm::vec3{back * glm::vec4{direction, 0.0f}});
            // The ray against the box of its surfaces first (slabs).
            float t0 = 0.0f, t1 = reach;
            for (int axis = 0; axis < 3 && t0 <= t1; ++axis) {
                const float lo = switch_lower_[i][axis] - 1e-3f, hi = switch_upper_[i][axis] + 1e-3f;
                if (std::abs(d[axis]) < 1e-9f) {
                    if (o[axis] < lo || o[axis] > hi) t0 = reach + 1.0f;
                    continue;
                }
                float near_t = (lo - o[axis]) / d[axis], far_t = (hi - o[axis]) / d[axis];
                if (near_t > far_t) std::swap(near_t, far_t);
                t0 = (std::max)(t0, near_t);
                t1 = (std::min)(t1, far_t);
            }
            if (t0 > t1 || (hit && t0 > hit->distance)) continue;
            for (const auto n : switch_owned_[i])
                if (shown(n)) only[n] = 0;
            const auto posed_hit = geometry_->collision.ray(o, d, reach, only);
            for (const auto n : switch_owned_[i]) only[n] = 1;
            if (posed_hit && (!hit || posed_hit->distance < hit->distance)) hit = posed_hit;
        }
    }
    const auto owner_of = [&](const std::optional<CabCollision::Hit>& h) {
        return h && h->node >= 0 && static_cast<std::size_t>(h->node) < owner_.size() ? owner_[static_cast<std::size_t>(h->node)] : 0;
    };
    const auto switch_hit = hit; // the posed tests meet switches only
    auto rest_hit = geometry_->collision.ray(origin, direction, reach, skip);
    if (window_hit && (!rest_hit || window_hit->distance < rest_hit->distance)) rest_hit = window_hit;
    if (rest_hit && (!hit || rest_hit->distance < hit->distance)) {
        hit = rest_hit;
        // A display's surfaces lying on a switch's (a lit backlight over a
        // key, a glow over a button) do not take the click from it: RTS
        // tries only the controls' nodes (0x5290C8).
        if (owner_of(hit) < 0) {
            auto switches_only = skip;
            if (switches_only.size() < owner_.size()) switches_only.resize(owner_.size(), 0);
            for (std::size_t n = 0; n < owner_.size(); ++n)
                if (owner_[n] <= 0) switches_only[n] = 1;
            auto under = geometry_->collision.ray(origin, direction, reach, switches_only);
            if (switch_hit && (!under || switch_hit->distance < under->distance)) under = switch_hit;
            if (under && under->distance <= hit->distance + 0.01f) hit = under;
        }
    }
    if (hit && hit->node >= 0 && static_cast<std::size_t>(hit->node) < owner_.size()) {
        const auto owner = owner_[static_cast<std::size_t>(hit->node)];
        if (owner > 0) {
            const auto i = static_cast<std::size_t>(owner - 1);
            if (within(cab_.switches[i].position, cab_.switches[i].radius)) best = Picked{true, i, hit->distance};
        }
        if (owner < 0) {
            const auto i = static_cast<std::size_t>(-owner - 1);
            if (within(cab_.displays[i].position, cab_.displays[i].radius)) best = Picked{false, i, hit->distance};
        }
    }
    if (!best) {
        // Not a control's own surface: a small control right on the ray,
        // before what the ray meets.
        const float limit = hit ? hit->distance + 0.05f : reach;
        float nearest = 0.04f;
        for (std::size_t i = 0; i < cab_.switches.size(); ++i) {
            // Only controls without a surface of their own (RTS: no node,
            // picked by the Position near the cursor).
            if (i < control_centres_.size() && control_centres_[i]) continue;
            if (!within(cab_.switches[i].position, cab_.switches[i].radius)) continue;
            const auto p = control_point(i);
            if (!p) continue;
            const float along = glm::dot(*p - origin, direction);
            if (along < 0.0f || along > limit) continue;
            const float off = glm::length(*p - (origin + direction * along));
            if (off > nearest) continue;
            nearest = off;
            best = Picked{true, i, along};
        }
    }
    return best;
}

namespace {

// A node posed at `frame`, in shape coordinates: what takes its rest-pose
// surfaces (and its children's) to where they are drawn.
// parent chain x (posed local) x (rest local)^-1 x (parent chain)^-1, as a switch's (pick()).
glm::mat4 posed_correction(const assets::Model& rig, const std::int32_t node, const float frame) {
    const auto count = rig.nodes.size();
    glm::mat4 parent{1.0f};
    std::size_t guard = 0;
    for (auto p = static_cast<std::size_t>(node) < rig.parents.size() ? rig.parents[static_cast<std::size_t>(node)] : -1;
         p >= 0 && static_cast<std::size_t>(p) < count && guard <= count;
         p = static_cast<std::size_t>(p) < rig.parents.size() ? rig.parents[static_cast<std::size_t>(p)] : -1, ++guard)
        parent = column_matrix(rig.nodes[static_cast<std::size_t>(p)]) * parent;
    const auto posed = column_matrix(assets::animate_node(rig, 0, static_cast<std::size_t>(node), frame));
    const auto rest = column_matrix(rig.nodes[static_cast<std::size_t>(node)]);
    return parent * posed * glm::inverse(rest) * glm::inverse(parent);
}

} // namespace

glm::mat4 CabCollision::pose_of(const assets::Model& rig, const std::int32_t node, const float frame) {
    if (node < 0 || static_cast<std::size_t>(node) >= rig.nodes.size() || rig.animations.empty()) return glm::mat4{1.0f};
    return posed_correction(rig, node, frame);
}

std::optional<CabCollision::Hit> CabCollision::ray_posed(const assets::Model& rig, const std::int32_t node, const float frame,
                                                         const std::vector<std::int32_t>& nodes, const glm::vec3& origin,
                                                         const glm::vec3& direction, const float reach) const {
    const auto count = rig.nodes.size();
    if (node < 0 || static_cast<std::size_t>(node) >= count || rig.animations.empty() || nodes.empty()) return std::nullopt;
    const glm::mat4 back = glm::inverse(posed_correction(rig, node, frame));
    const glm::vec3 o{back * glm::vec4{origin, 1.0f}};
    const glm::vec3 d = glm::normalize(glm::vec3{back * glm::vec4{direction, 0.0f}});
    std::vector<std::uint8_t> only(count, 1);
    for (const auto n : nodes)
        if (n >= 0 && static_cast<std::size_t>(n) < count) only[static_cast<std::size_t>(n)] = 0;
    return ray(o, d, reach, only);
}

std::optional<CabView::DoorPicked> CabView::pick_door(const glm::vec3& origin, const glm::vec3& direction, const float reach) const {
    if (!geometry_ || doors_.empty()) return std::nullopt;
    // What the ray meets first as the cab stands (an open door's surfaces
    // are out of skip_: they are tried where they are drawn, below).
    const auto rest = geometry_->collision.ray(origin, direction, reach, skip_);
    std::optional<DoorPicked> best;
    if (rest && rest->node >= 0) {
        for (std::size_t k = 0; k < doors_.size() && !best; ++k) {
            const auto& nodes = doors_[k].nodes;
            if (std::find(nodes.begin(), nodes.end(), rest->node) != nodes.end()) best = DoorPicked{k, rest->distance};
        }
    }
    if (const auto& rig = geometry_->rig) {
        for (std::size_t k = 0; k < doors_.size(); ++k) {
            const auto& door = doors_[k];
            const float open = door_state(k).open;
            if (door.node < 0 || door.last_frame <= 0.0f || open < 0.6f) continue; // the ones skip_ leaves out
            const float limit = best ? best->distance : rest ? rest->distance : reach;
            if (const auto hit = geometry_->collision.ray_posed(*rig, door.node, door.at(open), door.nodes, origin, direction, limit))
                best = DoorPicked{k, hit->distance};
        }
    }
    return best;
}

std::optional<CabView::ChairPicked> CabView::pick_chair(const glm::vec3& origin, const glm::vec3& direction, const float reach) const {
    if (!geometry_ || cab_.chairs.empty()) return std::nullopt;
    const auto rest = geometry_->collision.ray(origin, direction, reach, skip_);
    std::optional<ChairPicked> best;
    float best_off = 1e9f;
    for (std::size_t i = 0; i < cab_.chairs.size(); ++i) {
        const auto& position = cab_.chairs[i].position;
        const glm::vec3 at{position[0], position[1], position[2]};
        const float along = glm::dot(at - origin, direction);
        if (along < 0.0f || along > reach) continue;
        const float off = glm::length(at - (origin + direction * along));
        if (off > 0.45f || off >= best_off) continue;
        // A surface at the seat itself is the chair; one well before it hides it.
        if (rest && rest->distance < along - 0.45f) continue;
        best_off = off;
        best = ChairPicked{i, along};
    }
    return best;
}

std::string CabView::door_pick_report(const glm::vec3& eye) const {
    if (!geometry_) return "the cab's surfaces not read";
    std::vector<glm::vec3> lo, hi;
    geometry_->collision.node_bounds(geometry_->hierarchy.size(), lo, hi);
    std::string report;
    for (std::size_t k = 0; k < doors_.size() && k < cab_.doors.size(); ++k) {
        const auto& door = doors_[k];
        if (door.node < 0) continue;
        glm::vec3 a{1e9f}, b{-1e9f};
        for (const auto n : door.nodes) {
            if (static_cast<std::size_t>(n) >= lo.size() || lo[static_cast<std::size_t>(n)].x > hi[static_cast<std::size_t>(n)].x) continue;
            a = glm::min(a, lo[static_cast<std::size_t>(n)]);
            b = glm::max(b, hi[static_cast<std::size_t>(n)]);
        }
        if (a.x > b.x) continue;
        glm::vec3 centre = (a + b) * 0.5f;
        const float open = door_state(k).open;
        if (geometry_->rig && door.last_frame > 0.0f && open > 0.0f)
            centre = glm::vec3{posed_correction(*geometry_->rig, door.node, door.at(open)) * glm::vec4{centre, 1.0f}};
        const glm::vec3 to = centre - eye;
        const float d = glm::length(to);
        if (d < 1e-3f) continue;
        const auto picked = pick_door(eye, to / d, d + 0.5f);
        char line[256];
        std::snprintf(line, sizeof line, "door %s (open %.2f, %.2f m): %s%s%s\n", cab_.doors[k].name.c_str(), open, d,
                      picked ? "picked " : "nothing", picked ? cab_.doors[picked->door].name.c_str() : "",
                      picked ? (" at " + std::to_string(picked->distance).substr(0, 4) + " m").c_str() : "");
        report += line;
        if (!picked) {
            const auto first = geometry_->collision.ray(eye, to / d, d + 0.5f, skip_);
            std::string name = "?";
            if (first && geometry_->rig && first->node >= 0 && static_cast<std::size_t>(first->node) < geometry_->rig->nodes.size())
                name = geometry_->rig->nodes[static_cast<std::size_t>(first->node)].name;
            for (std::size_t j = 0; first && j < doors_.size(); ++j)
                if (std::find(doors_[j].nodes.begin(), doors_[j].nodes.end(), first->node) != doors_[j].nodes.end())
                    name += " (of door " + cab_.doors[j].name + ")";
            report += "  the ray meets " + (first ? name + " at " + std::to_string(first->distance) : std::string("nothing")) + "\n";
        }
    }
    return report;
}

float CabView::switch_frames_per_state(const std::size_t index) const noexcept {
    if (index >= switches_.size() || index >= cab_.switches.size() || switches_[index].node < 0
        || switches_[index].last_frame <= 0.0f || !geometry_)
        return 0.0f;
    const auto& s = cab_.switches[index];
    const std::uint32_t positions = s.num_states; // a KEY switch's key-out state is not one
    if (positions <= 1) return 0.0f;
    auto frames = static_cast<std::uint32_t>(static_cast<float>(geometry_->frame_rate) * s.anim_time
                                             * static_cast<float>(positions - 1));
    if (frames == 0) frames = positions;
    if (frames <= 1) return 0.0f;
    return static_cast<float>(frames - 1) / static_cast<float>(positions - 1);
}

bool CabView::door_open(const std::size_t door) const noexcept {
    if (door >= doors_.size()) return false;
    // Not read yet (the cab of a car he only stands at): as it was left.
    if (!geometry_) return door_state(door).target;
    // A door without a node of its own (DUMMY) is a doorway that is always open.
    return doors_[door].node < 0 || door_state(door).open >= 0.6f;
}

bool CabView::door_moving(const std::size_t door) const noexcept {
    return door < doors_.size() && door_state(door).open != (door_state(door).target ? 1.0f : 0.0f);
}

std::size_t CabView::door_root(std::size_t door) const noexcept {
    // A chain of parents, never round (a broken file: the door itself).
    for (std::size_t hops = 0; door < cab_.doors.size() && hops < cab_.doors.size(); ++hops) {
        const auto parent = cab_.doors[door].parent;
        if (parent < 0 || static_cast<std::size_t>(parent) >= cab_.doors.size() || static_cast<std::size_t>(parent) == door) return door;
        door = static_cast<std::size_t>(parent);
    }
    return door;
}

void CabView::toggle_door(std::size_t door) {
    if (door >= doors_.size()) return;
    door = door_root(door);
    door_state(door).target = !door_state(door).target;
    if (door < cab_.doors.size()) sound(cab_.doors[door].sms_triggers, door_state(door).target);
}

void CabView::want_door(std::size_t door, const bool open, const bool sound) {
    if (door >= doors_.size()) return;
    door = door_root(door);
    if (door_state(door).target == open) return;
    if (sound) toggle_door(door);
    else door_state(door).target = open;
}

void CabView::want_window(const std::size_t window, const bool open, const bool sound) {
    if (window >= windows_.size() || window_state(window).target == open) return;
    if (sound) toggle_window(window);
    else window_state(window).target = open;
}

void CabView::open_door(std::size_t door) {
    if (door >= doors_.size()) return;
    door = door_root(door);
    if (!door_state(door).target && door < cab_.doors.size()) sound(cab_.doors[door].sms_triggers, true);
    door_state(door).target = true;
    door_state(door).open = 1.0f;
    follow_doors();
    rebuild_skip();
}

void CabView::follow_doors() {
    // ParentObject: a door's state is always its parent's.
    for (std::size_t i = 0; i < doors_.size(); ++i) {
        const auto root = door_root(i);
        if (root == i || root >= doors_.size()) continue;
        door_state(i) = door_state(root);
    }
}

void CabView::step_doors(const float elapsed) {
    for (std::size_t i = 0; i < windows_.size(); ++i) {
        auto& window = window_state(i);
        const float goal = window.target ? 1.0f : 0.0f;
        const float time = i < cab_.windows.size() && cab_.windows[i].anim_time > 0.05f ? cab_.windows[i].anim_time : 1.0f;
        window.open = goal > window.open ? std::min(goal, window.open + elapsed / time) : std::max(goal, window.open - elapsed / time);
    }
    bool changed = false;
    for (std::size_t i = 0; i < doors_.size(); ++i) {
        if (door_root(i) != i) continue; // moves with its parent
        auto& door = door_state(i);
        const float goal = door.target ? 1.0f : 0.0f;
        if (door.open == goal) continue;
        const float time = i < cab_.doors.size() && cab_.doors[i].anim_time > 0.05f ? cab_.doors[i].anim_time : 1.0f;
        const float was = door.open;
        door.open = goal > door.open ? std::min(goal, door.open + elapsed / time) : std::max(goal, door.open - elapsed / time);
        if ((was >= 0.6f) != (door.open >= 0.6f)) changed = true;
    }
    follow_doors();
    if (changed) rebuild_skip();
}

void CabView::rebuild_skip() {
    if (!geometry_) return;
    skip_.assign(geometry_->hierarchy.size(), 0);
    for (std::size_t k = 0; k < doors_.size(); ++k) {
        const auto& door = doors_[k];
        if (door.node < 0 || door_state(k).open < 0.6f) continue;
        for (const auto n : door.nodes)
            if (n >= 0 && static_cast<std::size_t>(n) < skip_.size()) skip_[static_cast<std::size_t>(n)] = 1;
    }
}

std::optional<glm::vec3> CabView::control_point(const std::size_t switch_index) const {
    if (switch_index >= cab_.switches.size()) return std::nullopt;
    const auto& p = cab_.switches[switch_index].position;
    if (p[0] != 0.0f || p[1] != 0.0f || p[2] != 0.0f) return glm::vec3{p[0], p[1], p[2]};
    if (!geometry_) return std::nullopt;
    const auto it = geometry_->nodes.find(lower(cab_.switches[switch_index].name));
    if (it == geometry_->nodes.end()) return std::nullopt;
    return geometry_->origins[static_cast<std::size_t>(it->second)];
}

std::optional<glm::vec3> CabView::display_point(const std::size_t display_index) const {
    if (display_index >= cab_.displays.size()) return std::nullopt;
    const auto& p = cab_.displays[display_index].position;
    if (p[0] != 0.0f || p[1] != 0.0f || p[2] != 0.0f) return glm::vec3{p[0], p[1], p[2]};
    if (!geometry_) return std::nullopt;
    const auto it = geometry_->nodes.find(lower(cab_.displays[display_index].name));
    if (it == geometry_->nodes.end()) return std::nullopt;
    return geometry_->origins[static_cast<std::size_t>(it->second)];
}

float CabView::gauge_value(const formats::CabDisplay& display, const float value, const AirGauges* air) {
    if (!air) return value;
    const auto named = [&](const char* name) {
        if (display.name.size() != std::strlen(name)) return false;
        for (std::size_t c = 0; c < display.name.size(); ++c)
            if (std::toupper(static_cast<unsigned char>(display.name[c])) != name[c]) return false;
        return true;
    };
    if (named("DTM")) return air->pipe;
    if (named("DTC1") || named("DTC2")) return air->cylinder;
    if (named("DGR")) return air->main_reservoir;
    if (named("DURA") && air->equalising >= 0.0f) return air->equalising;
    return value;
}

void CabView::adjustments(const dllhost::CarOutput* state, std::vector<renderer::NodeAdjustment>& out,
                          const std::uint32_t aspect, const Blend* blend, const AirGauges* air,
                          const std::span<const DrawnSwitch> drawn) const {
    const auto between = [&](const std::vector<float>* before, const std::uint32_t id, const float now) {
        if (!blend || !before || id >= before->size()) return now;
        const float was = (*before)[id];
        return was + (now - was) * std::clamp(blend->alpha, 0.0f, 1.0f);
    };
    if (!bound_) return;
    const std::size_t first = out.size(); // this cab's entries start here
    switch_frames_.assign(cab_.switches.size(), -1.0f);
    for (std::size_t i = 0; i < cab_.switches.size() && i < switches_.size(); ++i) {
        const auto& b = switches_[i];
        if (b.node < 0) continue;
        const auto& s = cab_.switches[i];
        const bool key = (s.flags & formats::cab_key) != 0;
        // Without a DLL's state: as RTS loads it, a KEY switch with its key out.
        float position = key ? 0.0f : static_cast<float>(s.initial_state);
        std::uint32_t whole = key ? 0u : s.initial_state;
        // A piece following another (ParentObject) is drawn where its root
        // is, every frame (the host gives it the root's SetState per step).
        const std::uint32_t source = i < switch_source_.size() ? switch_source_[i] : s.id;
        if (state && source < state->switches.size()) {
            // Between the steps only a move of up to one position: a DLL that
            // throws a lever over many (C_MAIN 12 -> 1 on the ChS4z) has it
            // there at once, as RTS draws it, not swept through the others.
            // The switch in the mouse's hand: where it is now.
            const float now = state->switches[source].current_frame;
            const auto* before = blend && blend->live_switch != source ? blend->switch_frames : nullptr;
            const bool near = before && source < before->size() && std::abs((*before)[source] - now) <= 1.001f;
            position = near ? between(before, source, now) : now;
            whole = state->switches[source].state;
            const auto by_desk = std::find_if(drawn.begin(), drawn.end(), [&](const DrawnSwitch& one) { return one.id == source; });
            if (by_desk != drawn.end()) position = by_desk->state;
        }
        if (key) {
            // State 0: the key is out; positions are the states 1..States.
            if (whole == 0) {
                out.push_back({.matrix = b.node, .local = hidden});
                continue;
            }
            position = (std::max)(position - 1.0f, 0.0f);
        }
        const float steps = static_cast<float>(s.num_states > 1 ? s.num_states - 1 : 1);
        const float frame = b.last_frame > 0.0f ? b.at(std::clamp(position / steps, 0.0f, 1.0f)) : 0.0f;
        out.push_back({.matrix = b.node, .frame = frame});
        if (b.last_frame > 0.0f) switch_frames_[i] = frame;
    }
    // RTS 0x525DB0 goes through the displays in their order, each setting or
    // clearing its nodes' flag 1 itself: of two displays on one node the
    // later decides. The ЭП2К's gauge dials (node manom_1) are a LAMP
    // display its DLL leaves out and, later, a DISPLAY's StateNode it lights
    // with the gauges' light switch; the LAMP hid them whatever the switch
    // (testers 2026-12-02: only the needles glowed).
    const auto shown = [&](const std::int32_t node) {
        for (auto it = out.begin() + static_cast<std::ptrdiff_t>(first); it != out.end();) {
            it = it->matrix == node && it->hidden ? out.erase(it) : it + 1;
        }
    };
    for (std::size_t i = 0; i < cab_.displays.size() && i < displays_.size(); ++i) {
        const auto& b = displays_[i];
        const auto& d = cab_.displays[i];
        float value = 0.0f;
        std::uint32_t lit = d.initial_state;
        if (state && d.id < state->displays.size()) {
            value = state->displays[d.id].value;
            if (d.type == formats::CabDisplayType::arrow) value = between(blend ? blend->display_values : nullptr, d.id, value);
            lit = state->displays[d.id].state;
        }
        // The air gauges by their names (AirGauges), the model's air. The
        // VL80's cab calls them ARR10/ARR11/... and only the hint says ТМ,
        // УР, ТЦ, ГР; the 2ES6 writes "Давление ТМ" and so on. Match the
        // hint too (the DLL leaves those needles on its own lagging air).
        if (air && d.type == formats::CabDisplayType::arrow) {
            const auto named = [&](const char* name) {
                const std::size_t length = std::strlen(name);
                const auto matches = [&](const std::string& text) {
                    if (text.size() != length) return false;
                    for (std::size_t c = 0; c < text.size(); ++c)
                        if (std::toupper(static_cast<unsigned char>(text[c])) !=
                            static_cast<unsigned char>(name[c]))
                            return false;
                    return true;
                };
                return matches(d.name) || matches(d.hint);
            };
            // "Давление ТМ" / "Давление в ТМ" / "Манометр ТМ" as well as
            // the bare "ТМ". The TU2 says "Давление в ...", the VL80k-125
            // "Манометр ...".
            const auto pressure = [&](const char* token) {
                if (named(token)) return true;
                const std::size_t token_length = std::strlen(token);
                constexpr const char* prefixes[] = {
                    "\xD0\x94\xD0\xB0\xD0\xB2\xD0\xBB\xD0\xB5\xD0\xBD\xD0\xB8\xD0\xB5 ",
                    "\xD0\x94\xD0\xB0\xD0\xB2\xD0\xBB\xD0\xB5\xD0\xBD\xD0\xB8\xD0\xB5 \xD0\xB2 ",
                    "\xD0\x9C\xD0\xB0\xD0\xBD\xD0\xBE\xD0\xBC\xD0\xB5\xD1\x82\xD1\x80 "};
                for (const char* prefix : prefixes) {
                    const std::size_t length = std::strlen(prefix);
                    if (d.hint.size() >= length + token_length &&
                        d.hint.compare(0, length, prefix) == 0 &&
                        d.hint.compare(length, token_length, token) == 0)
                        return true;
                }
                return false;
            };
            // Older cabs spell the whole name out: the D_TM / ST_TM family
            // says "Тормозная магистраль", D_UR / ST_UR "Уравнительный
            // резервуар", D_TC / ST_TC "Тормозной цилиндр". DM_TM is the
            // control circuit ("Давление в ЦУ"), not the brake pipe.
            const auto contains = [&](const char* phrase) {
                return d.hint.find(phrase) != std::string::npos;
            };
            constexpr const char* full_pipe =
                "\xD0\xA2\xD0\xBE\xD1\x80\xD0\xBC\xD0\xBE\xD0\xB7\xD0\xBD\xD0\xB0\xD1\x8F\x20"
                "\xD0\xBC\xD0\xB0\xD0\xB3\xD0\xB8\xD1\x81\xD1\x82\xD1\x80\xD0\xB0\xD0\xBB\xD1\x8C";
            constexpr const char* full_equalising =
                "\xD0\xA3\xD1\x80\xD0\xB0\xD0\xB2\xD0\xBD\xD0\xB8\xD1\x82\xD0\xB5\xD0\xBB\xD1\x8C"
                "\xD0\xBD\xD1\x8B\xD0\xB9\x20\xD1\x80\xD0\xB5\xD0\xB7\xD0\xB5\xD1\x80\xD0\xB2"
                "\xD1\x83\xD0\xB0\xD1\x80";
            constexpr const char* full_cylinder =
                "\xD0\xA2\xD0\xBE\xD1\x80\xD0\xBC\xD0\xBE\xD0\xB7\xD0\xBD\xD0\xBE\xD0\xB9\x20"
                "\xD1\x86\xD0\xB8\xD0\xBB\xD0\xB8\xD0\xBD\xD0\xB4\xD1\x80";
            constexpr const char* full_main =
                "\xD0\x93\xD0\xBB\xD0\xB0\xD0\xB2\xD0\xBD\xD1\x8B\xD0\xB9\x20\xD1\x80\xD0\xB5"
                "\xD0\xB7\xD0\xB5\xD1\x80\xD0\xB2\xD1\x83\xD0\xB0\xD1\x80";
            constexpr const char* full_feed =
                "\xD0\x9D\xD0\xB0\xD0\xBF\xD0\xBE\xD1\x80\xD0\xBD\xD0\xB0\xD1\x8F\x20"
                "\xD0\xBC\xD0\xB0\xD0\xB3\xD0\xB8\xD1\x81\xD1\x82\xD1\x80\xD0\xB0\xD0\xBB\xD1\x8C";
            if (named("DTM") || pressure("\xD0\xA2\xD0\x9C") || contains(full_pipe)) {
                value = air->pipe;
            } else if (named("DTC1") || named("DTC2") || pressure("\xD0\xA2\xD0\xA6") ||
                       contains(full_cylinder)) {
                value = air->cylinder;
            } else if (named("DGR") || pressure("\xD0\x93\xD0\xA0") ||
                       pressure("\xD0\x9D\xD0\x9C") || contains(full_main) ||
                       contains(full_feed)) {
                value = air->main_reservoir;
            } else if ((named("DURA") || pressure("\xD0\xA3\xD0\xA0") || contains(full_equalising)) &&
                       air->equalising >= 0.0f) {
                value = air->equalising;
            }
        }
        // RTS 0x525DB0: with a blink the display is hidden for the second
        // half of each 2 x blink period.
        const bool blinked_off = d.blink > 0.0f && i < state_->blink_clock.size() && state_->blink_clock[i] > d.blink;
        if (d.type == formats::CabDisplayType::display && i < state_nodes_.size()) {
            // StateNodes: node j shows for bit j of the State, or with
            // DISPLAY_SEQUENCE for the State j + 1; all hidden while blinked off.
            const bool sequence = (d.flags & formats::cab_check_distance) != 0;
            for (std::size_t j = 0; j < state_nodes_[i].size(); ++j) {
                const auto node = state_nodes_[i][j];
                if (node < 0) continue;
                bool show = sequence ? lit == j + 1 : j < 32 && (lit & (1u << j)) != 0;
                if (blinked_off) show = false;
                if (!show) out.push_back({.matrix = node, .hidden = true});
                else shown(node);
            }
        }
        if (b.node < 0) continue;
        switch (d.type) {
        case formats::CabDisplayType::arrow: {
            const float span = d.range[1] - d.range[0];
            // Past the scale a little: the needle meets its stop and bounces.
            const float goal = span != 0.0f ? std::clamp((value - d.range[0]) / span, -0.08f, 1.08f) : 0.0f;
            if (needles_.size() < cab_.displays.size()) needles_.resize(cab_.displays.size());
            auto& n = needles_[i];
            const auto now = std::chrono::steady_clock::now();
            float dt = n.set ? std::chrono::duration<float>(now - n.when).count() : 1.0f;
            if (!n.set || dt > 0.5f) {
                n.at = std::clamp(goal, 0.0f, 1.0f);
                n.speed = 0.0f;
                n.set = true;
                n.when = now;
            } else if (dt > 0.0005f) {
                n.when = now;
                constexpr float omega = 14.0f, damping = 0.55f, restitution = 0.35f;
                while (dt > 0.0f) {
                    const float h = (std::min)(dt, 1.0f / 480.0f);
                    dt -= h;
                    n.speed += (omega * omega * (goal - n.at) - 2.0f * damping * omega * n.speed) * h;
                    n.at += n.speed * h;
                    if (n.at > 1.0f) {
                        n.at = 1.0f;
                        if (n.speed > 0.0f) n.speed = -n.speed * restitution;
                    } else if (n.at < 0.0f) {
                        n.at = 0.0f;
                        if (n.speed < 0.0f) n.speed = -n.speed * restitution;
                    }
                }
            }
            out.push_back({.matrix = b.node, .frame = b.at(n.at)});
            break;
        }
        case formats::CabDisplayType::lamp:
            if (blinked_off) lit = 0;
            // A lamp shows its node only while lit (RTS 0x4B355C with
            // AnimTime 0, which a display has not: the node's flag 1, its
            // own primitives), keys or none. The ВЛ80с-1274's gauges' light
            // (pr_nig, one key at frame 1) showed at frame 0 when out: the
            // gauges glowed whatever the switch (testers 2026-11-28).
            // Its frame it leaves alone, lit or out (0x525DB0 sets a frame
            // for an ARROW only): the node stands as the shape has it, or as
            // another control of the same node turns it. The ЧМЭ3's 3СЛ2М
            // needle glow (speezdel_l, a child of the needle with the
            // needle's keys) stood at its last key, a second needle at
            // 150 km/h (testers 2026-12-12).
            if (!lit) {
                out.push_back({.matrix = b.node, .hidden = true});
                break;
            }
            shown(b.node);
            break;
        default:
            break; // DISPLAY: its StateNodes above; SCREEN: CabScreens
        }
    }
    // A lamp's node (its Name; rts1.exe 0x514630): without SOURCE_VISIBLE it
    // shows only while the lamp burns (node flag 1 otherwise); with it, it
    // stays and is drawn unlit while lit (node flag 0x40).
    for (std::size_t k = 0; k < cab_.lights.size() && k < lamp_nodes_.size(); ++k) {
        if (lamp_nodes_[k] < 0) continue;
        const bool on = state && k < state->internal_lights.size() && state->internal_lights[k] != 0;
        if (lower(cab_.lights[k].flags).find("source_visible") != std::string::npos) {
            if (on) out.push_back({.matrix = lamp_nodes_[k], .unlit = true});
        } else if (!on) {
            out.push_back({.matrix = lamp_nodes_[k], .hidden = true});
        }
    }
    for (const auto& [list, states] : {std::pair{&doors_, &state_->doors}, std::pair{&windows_, &state_->windows}}) {
        for (std::size_t k = 0; k < list->size() && k < states->size(); ++k) {
            const auto& door = (*list)[k];
            if (door.node < 0 || door.last_frame <= 0.0f) continue;
            out.push_back({.matrix = door.node, .frame = door.at((*states)[k].open)});
        }
    }
    // The windows its DLL keeps shut or open (CanBeOpened taken away).
    windows_locked_.assign(windows_.size(), 0);
    if (state)
        for (std::size_t k = 0; k < windows_locked_.size() && k < state->cab_windows_operable.size(); ++k)
            windows_locked_[k] = state->cab_windows_operable[k] ? 0 : 1;
    doors_locked_.assign(doors_.size(), 0);
    if (state)
        for (std::size_t k = 0; k < doors_locked_.size() && k < state->cab_doors_operable.size(); ++k)
            doors_locked_[k] = state->cab_doors_operable[k] ? 0 : 1;
    // The DLL's FreeAnimations (the wipers): running as its flag says.
    free_anim_running_.assign(free_anims_.size(), 0);
    for (std::size_t k = 0; k < free_anims_.size(); ++k) {
        if (state && k < state->cab_anims.size()) free_anim_running_[k] = (state->cab_anims[k].flags & 1u) ? 1 : 0;
        const auto& a = free_anims_[k];
        const float phase = k < state_->animations.size() ? state_->animations[k].phase : 0.0f;
        if (phase <= 0.0f) continue; // at frame 0: as the shape stands
        for (std::size_t n = 0; n < a.nodes.size(); ++n) out.push_back({.matrix = a.nodes[n], .frame = phase * a.last[n]});
    }
    // The locomotive signal lights (RTS 0x525DB0): the aspect is
    // Cabin::Signal.Aspect[0]; the engine's ALSNOn 0 puts every light out,
    // -1 lights them all (a lamp test), another negative value shows the
    // aspect in its low 12 bits; an aspect past the list shows the first.
    const auto& sig = cab_.signalization;
    if (!sig.aspects.empty() && !signal_lights_.empty()) {
        int on = 1;
        std::uint32_t shown = aspect;
        if (state) {
            shown = state->cab_aspect;
            if (state->has_engine) on = static_cast<std::int16_t>(state->engine.alsn_on);
        }
        if (on < 0 && on != -1) shown = static_cast<std::uint32_t>(on) & 0xFFFu;
        if (shown >= sig.aspects.size()) shown = 0;
        const auto& lit = sig.aspects[shown];
        for (std::size_t m = 0; m < signal_lights_.size(); ++m) {
            const auto node = signal_lights_[m];
            if (node < 0) continue;
            const bool show = on != 0 && (on == -1 || std::find(lit.begin(), lit.end(), static_cast<std::uint32_t>(m)) != lit.end());
            if (!show) {
                out.push_back({.matrix = node, .hidden = true}); // node flag 1 (0x525DB0)
                continue;
            }
            // RTS sets the lights after the displays and clears the flag of
            // one that burns: a LAMP display of the same node left out does
            // not put it out (the ER9P / ER9M 3SL cabs' A_G1..A_W1 are both,
            // their displays at 0; every ALSN light stayed dark, 2026-11-14).
            for (auto it = out.begin() + static_cast<std::ptrdiff_t>(first); it != out.end();) {
                it = it->matrix == node && it->hidden ? out.erase(it) : it + 1;
            }
        }
    }
    // What is not drawn now is not picked (RTS draws the controls into the
    // stencil against the cab as drawn, 0x5290C8): a lamp out, a display's
    // state node off. The VL10's clock winder key wears its backlight (LAMP
    // klzavodL, the key's surfaces again, out by day): the ray met the
    // backlight and the click went to it (testers 2026-12-03).
    hidden_nodes_.assign(geometry_ ? geometry_->hierarchy.size() : 0, 0);
    for (auto it = out.begin() + static_cast<std::ptrdiff_t>(first); it != out.end(); ++it) {
        if (it->hidden && it->matrix >= 0 && static_cast<std::size_t>(it->matrix) < hidden_nodes_.size())
            hidden_nodes_[static_cast<std::size_t>(it->matrix)] = 1;
    }
}

void CabView::wiper_points(std::vector<glm::vec3>& out) const {
    if (!geometry_ || !geometry_->rig) return;
    const auto& rig = *geometry_->rig;
    const auto count = static_cast<std::int32_t>(rig.nodes.size());
    const auto parent_of = [&](const std::int32_t n) {
        return n >= 0 && static_cast<std::size_t>(n) < rig.parents.size() ? rig.parents[static_cast<std::size_t>(n)] : -1;
    };
    std::vector<glm::vec3> rest;
    for (std::size_t k = 0; k < free_anims_.size() && k < state_->animations.size(); ++k) {
        const auto& a = free_anims_[k];
        const auto& at = state_->animations[k];
        if (!at.moving) continue; // a blade at rest wipes nothing
        // Every node the animation moves: its nodes and all below them (a
        // blade is often a child of the arm the keys turn), each by the
        // corrections of its animated ancestors, outermost last.
        for (std::int32_t node = 0; node < count; ++node) {
            glm::mat4 pose{1.0f};
            bool moved = false;
            std::int32_t guard = 0;
            for (std::int32_t up = node; up >= 0 && up < count && guard <= count; up = parent_of(up), ++guard) {
                for (std::size_t n = 0; n < a.nodes.size(); ++n) {
                    if (a.nodes[n] != up) continue;
                    pose = CabCollision::pose_of(rig, up, at.phase * (n < a.last.size() ? a.last[n] : 0.0f)) * pose;
                    moved = true;
                }
            }
            if (!moved) continue;
            rest.clear();
            geometry_->collision.node_points(node, rest, 1);
            // Whole triangles, at most some 150 a node.
            const std::size_t triangles = rest.size() / 3;
            if (triangles == 0) continue;
            const std::size_t step = (std::max)(std::size_t{1}, triangles / 150);
            for (std::size_t t = 0; t < triangles; t += step)
                for (std::size_t k = 0; k < 3; ++k) out.push_back(glm::vec3{pose * glm::vec4{rest[t * 3 + k], 1.0f}});
        }
    }
}

std::optional<CabView::PickedScreen> CabView::pick_screen(const glm::vec3& eye, const glm::vec3& along, const float max_distance) const {
    std::optional<PickedScreen> best;
    const float length = glm::length(along);
    if (length < 1e-6f) return best;
    const glm::vec3 dir = along / length;
    for (const auto& plane : screen_planes_) {
        const glm::vec3 across = plane.top_right - plane.top_left;
        const glm::vec3 down = plane.bottom_right - plane.top_right;
        const glm::vec3 normal = glm::cross(across, down);
        const float denominator = glm::dot(dir, normal);
        if (std::abs(denominator) < 1e-8f) continue;
        const float t = glm::dot(plane.top_left - eye, normal) / denominator;
        if (t <= 0.0f || t > max_distance) continue;
        const glm::vec3 hit = eye + dir * t;
        const float across_sq = glm::dot(across, across);
        const float down_sq = glm::dot(down, down);
        if (across_sq < 1e-8f || down_sq < 1e-8f) continue;
        const float u = glm::dot(hit - plane.top_left, across) / across_sq;
        const float v = glm::dot(hit - plane.top_right, down) / down_sq;
        if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) continue;
        if (!best || t < best->distance) best = PickedScreen{.plane = plane, .distance = t};
    }
    return best;
}

} // namespace openrts::viewer
