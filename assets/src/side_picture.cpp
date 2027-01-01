// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/side_picture.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <utility>

namespace openrts::assets {

namespace {

using Vec3 = std::array<float, 3>;
using Rgba = std::array<float, 4>;

float dot(const Vec3& a, const Vec3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
Vec3 normalized(const Vec3& a) {
    const float length = std::sqrt(dot(a, a));
    return length > 1e-12f ? Vec3{a[0] / length, a[1] / length, a[2] / length} : Vec3{0.0f, 1.0f, 0.0f};
}
float smooth(const float low, const float high, const float x) {
    const float t = std::clamp((x - low) / (high - low), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// MSTS's matrix: three rows and a translation, a point a row vector
// (p' = p A + t).
struct Affine {
    std::array<float, 9> a{1, 0, 0, 0, 1, 0, 0, 0, 1};
    Vec3 t{};
    [[nodiscard]] Vec3 point(const float (&p)[3]) const {
        return {p[0] * a[0] + p[1] * a[3] + p[2] * a[6] + t[0], p[0] * a[1] + p[1] * a[4] + p[2] * a[7] + t[1],
                p[0] * a[2] + p[1] * a[5] + p[2] * a[8] + t[2]};
    }
    [[nodiscard]] Vec3 direction(const float (&p)[3]) const {
        return {p[0] * a[0] + p[1] * a[3] + p[2] * a[6], p[0] * a[1] + p[1] * a[4] + p[2] * a[7], p[0] * a[2] + p[1] * a[5] + p[2] * a[8]};
    }
};

// Child then parent: p (A_c A_p) + (t_c A_p + t_p).
Affine then(const Affine& child, const Affine& parent) {
    Affine out;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            float sum = 0.0f;
            for (int k = 0; k < 3; ++k) sum += child.a[r * 3 + k] * parent.a[k * 3 + c];
            out.a[r * 3 + c] = sum;
        }
    for (int c = 0; c < 3; ++c) out.t[c] = child.t[0] * parent.a[c] + child.t[1] * parent.a[3 + c] + child.t[2] * parent.a[6 + c] + parent.t[c];
    return out;
}

[[nodiscard]] Affine affine_of(const NodeMatrix& matrix) {
    Affine out;
    std::copy(std::begin(matrix.values), std::begin(matrix.values) + 9, out.a.begin());
    out.t = {matrix.values[9], matrix.values[10], matrix.values[11]};
    return out;
}

// Every node's matrix to the picture's space, and whether it is drawn.
struct Placed {
    Affine stands; // of what hangs on no node
    std::vector<Affine> world;
    std::vector<char> hidden;
};
Placed placed_nodes(const SidePictureModel& part) {
    const auto& model = *part.model;
    const std::span<const NodeMatrix> nodes = part.pose.size() == model.nodes.size() ? part.pose : std::span<const NodeMatrix>{model.nodes};
    Placed out;
    if (part.stands) out.stands = affine_of(*part.stands);
    out.world.resize(nodes.size());
    out.hidden.assign(nodes.size(), 0);
    for (const auto node : part.hidden)
        if (node >= 0 && static_cast<std::size_t>(node) < nodes.size()) out.hidden[static_cast<std::size_t>(node)] = 1;
    std::vector<char> done(nodes.size(), 0);
    const auto resolve = [&](const auto& self, const std::size_t i, const int depth) -> void {
        if (done[i] || depth > 256) return;
        done[i] = 1;
        const Affine local = affine_of(nodes[i]);
        const auto parent = i < model.parents.size() ? model.parents[i] : -1;
        if (parent >= 0 && static_cast<std::size_t>(parent) < nodes.size() && static_cast<std::size_t>(parent) != i) {
            self(self, static_cast<std::size_t>(parent), depth + 1);
            out.world[i] = then(local, out.world[static_cast<std::size_t>(parent)]);
        } else {
            out.world[i] = then(local, out.stands);
        }
    };
    for (std::size_t i = 0; i < nodes.size(); ++i) resolve(resolve, i, 0);
    return out;
}

// An image and its smaller levels (each half the last, 2 x 2 averaged).
// `weighted`: the colours averaged by their alpha (a cut-out's clear
// texels, whatever their colour, do not bleed into its edge).
struct Pyramid {
    struct Level {
        std::uint32_t width = 0, height = 0;
        const std::uint8_t* pixels = nullptr;
        std::vector<std::uint8_t> own;
    };
    std::vector<Level> levels;

    Pyramid(const ThumbnailTexture& image, const bool weighted) {
        levels.push_back({.width = image.width, .height = image.height, .pixels = image.pixels});
        while (levels.back().width > 1 || levels.back().height > 1) {
            const auto& last = levels.back();
            Level next;
            next.width = (std::max)(1u, last.width / 2);
            next.height = (std::max)(1u, last.height / 2);
            next.own.resize(std::size_t{next.width} * next.height * 4);
            for (std::uint32_t y = 0; y < next.height; ++y)
                for (std::uint32_t x = 0; x < next.width; ++x) {
                    float sum[4]{}, weight = 0.0f;
                    for (std::uint32_t dy = 0; dy < 2; ++dy)
                        for (std::uint32_t dx = 0; dx < 2; ++dx) {
                            const auto sx = (std::min)(last.width - 1, x * 2 + dx), sy = (std::min)(last.height - 1, y * 2 + dy);
                            const auto* t = last.pixels + (std::size_t{sy} * last.width + sx) * 4;
                            const float w = weighted ? static_cast<float>(t[3]) + 0.5f : 1.0f;
                            for (int k = 0; k < 3; ++k) sum[k] += static_cast<float>(t[k]) * w;
                            sum[3] += static_cast<float>(t[3]);
                            weight += w;
                        }
                    auto* p = next.own.data() + (std::size_t{y} * next.width + x) * 4;
                    for (int k = 0; k < 3; ++k) p[k] = static_cast<std::uint8_t>(std::clamp(sum[k] / weight, 0.0f, 255.0f) + 0.5f);
                    p[3] = static_cast<std::uint8_t>(std::clamp(sum[3] * 0.25f, 0.0f, 255.0f) + 0.5f);
                }
            levels.push_back(std::move(next));
            levels.back().pixels = levels.back().own.data();
        }
    }

    // Between four texels, the image repeated.
    [[nodiscard]] Rgba sample(const std::size_t level, float u, float v) const {
        const auto& l = levels[(std::min)(level, levels.size() - 1)];
        u = (u - std::floor(u)) * static_cast<float>(l.width) - 0.5f;
        v = (v - std::floor(v)) * static_cast<float>(l.height) - 0.5f;
        const float fx = std::floor(u), fy = std::floor(v);
        const float ax = u - fx, ay = v - fy;
        const auto wrap = [](const float value, const std::uint32_t size) {
            const auto i = static_cast<std::int64_t>(value) % static_cast<std::int64_t>(size);
            return static_cast<std::uint32_t>(i < 0 ? i + size : i);
        };
        const std::uint32_t x0 = wrap(fx, l.width), x1 = wrap(fx + 1.0f, l.width), y0 = wrap(fy, l.height), y1 = wrap(fy + 1.0f, l.height);
        const auto* p00 = l.pixels + (std::size_t{y0} * l.width + x0) * 4;
        const auto* p10 = l.pixels + (std::size_t{y0} * l.width + x1) * 4;
        const auto* p01 = l.pixels + (std::size_t{y1} * l.width + x0) * 4;
        const auto* p11 = l.pixels + (std::size_t{y1} * l.width + x1) * 4;
        Rgba out;
        for (std::size_t k = 0; k < 4; ++k) {
            const float top = static_cast<float>(p00[k]) * (1.0f - ax) + static_cast<float>(p10[k]) * ax;
            const float low = static_cast<float>(p01[k]) * (1.0f - ax) + static_cast<float>(p11[k]) * ax;
            out[k] = (top * (1.0f - ay) + low * ay) / 255.0f;
        }
        return out;
    }
};

struct Corner {
    float x, y, z;
    float u, v;
    Vec3 normal;
    float up; // m above the ground
};
struct Triangle {
    Corner c[3];
    const Pyramid* texture = nullptr;
    std::size_t level = 0;
    enum class Kind : std::uint8_t { solid, cut, blend } kind = Kind::solid;
    float depth = 0.0f;
};

// Samples a pixel's edge: the picture is drawn this many times larger and averaged.
constexpr std::uint32_t samples = 3;

} // namespace

SidePicture side_picture(const std::span<const SidePictureModel> models, const SidePictureView& view) {
    SidePicture out;
    out.width = view.width;
    out.height = view.height;
    out.pixels.assign(std::size_t{view.width} * view.height * 4, 0);
    if (view.width == 0 || view.height == 0) return out;

    // The eye at the models' left, looking across them and a little down:
    // the picture's right is the models' rear.
    const float sin_pitch = std::sin(view.pitch), cos_pitch = std::cos(view.pitch);
    const auto across = [](const Vec3& p) { return -p[2]; };
    const auto raised = [&](const Vec3& p) { return p[0] * sin_pitch + p[1] * cos_pitch; };
    const auto away = [&](const Vec3& p) { return p[0] * cos_pitch - p[1] * sin_pitch; };
    const Vec3 forward{cos_pitch, -sin_pitch, 0.0f};
    // A soft key from above the eye's left shoulder; the rest from all round.
    const Vec3 light = normalized({-0.55f, 0.72f, 0.42f});
    constexpr float ambient = 0.60f;

    std::vector<Placed> placed;
    placed.reserve(models.size());
    std::vector<std::uint8_t> nearest(models.size(), 255);
    float low_x = std::numeric_limits<float>::infinity(), high_x = -low_x, low_y = low_x, high_y = -low_x;
    float low_up = low_x, high_up = -low_x;
    for (std::size_t m = 0; m < models.size(); ++m) {
        const auto& part = models[m];
        if (!part.model) {
            placed.emplace_back();
            continue;
        }
        const auto& model = *part.model;
        placed.push_back(placed_nodes(part));
        const auto& nodes = placed.back();
        const auto drawn = [&](const Draw& draw) {
            return draw.node < 0 || static_cast<std::size_t>(draw.node) >= nodes.hidden.size() || !nodes.hidden[static_cast<std::size_t>(draw.node)];
        };
        for (const auto& draw : model.draws) nearest[m] = (std::min)(nearest[m], draw.level);
        const auto& none = nodes.stands;
        for (const auto& draw : model.draws) {
            if (draw.level != nearest[m] || !drawn(draw)) continue;
            const auto& matrix = draw.node >= 0 && static_cast<std::size_t>(draw.node) < nodes.world.size() ? nodes.world[static_cast<std::size_t>(draw.node)] : none;
            const auto end = (std::min<std::size_t>)(std::size_t{draw.first_index} + draw.index_count, model.indices.size());
            for (std::size_t k = draw.first_index; k < end; ++k) {
                const auto index = model.indices[k];
                if (index >= model.vertices.size()) continue;
                auto p = matrix.point(model.vertices[index].position);
                for (std::size_t axis = 0; axis < 3; ++axis) p[axis] += part.offset[axis];
                low_x = (std::min)(low_x, across(p));
                high_x = (std::max)(high_x, across(p));
                low_y = (std::min)(low_y, raised(p));
                high_y = (std::max)(high_y, raised(p));
                low_up = (std::min)(low_up, p[1]);
                high_up = (std::max)(high_up, p[1]);
            }
        }
    }
    if (!(high_x >= low_x) || !(high_y >= low_y)) return out;
    // The ground's own row is in the picture too (a car hung above it).
    low_y = (std::min)(low_y, view.ground * cos_pitch);

    const std::uint32_t big_w = view.width * samples, big_h = view.height * samples;
    const float room_x = static_cast<float>(big_w) * (1.0f - 2.0f * view.side);
    const float room_y = static_cast<float>(big_h) * (1.0f - view.top - view.bottom);
    float scale = (std::min)(room_x / (std::max)(high_x - low_x, 1e-3f), room_y / (std::max)(high_y - low_y, 1e-3f));
    if (view.most > 0.0f) scale = (std::min)(scale, view.most * static_cast<float>(samples));
    const float centre_x = (low_x + high_x) * 0.5f;
    const float base = static_cast<float>(big_h) * (1.0f - view.bottom); // the lowest point's row
    const auto column_of = [&](const Vec3& p) { return (across(p) - centre_x) * scale + static_cast<float>(big_w) * 0.5f; };
    const auto row_of = [&](const Vec3& p) { return base - (raised(p) - low_y) * scale; };

    std::map<std::pair<const std::uint8_t*, bool>, Pyramid> pyramids;
    std::vector<Triangle> solid, glass;
    for (std::size_t m = 0; m < models.size(); ++m) {
        const auto& part = models[m];
        if (!part.model) continue;
        const auto& model = *part.model;
        const auto& nodes = placed[m];
        const auto& none = nodes.stands;
        for (const auto& draw : model.draws) {
            if (draw.level != nearest[m] || draw.material >= model.materials.size()) continue;
            if (draw.node >= 0 && static_cast<std::size_t>(draw.node) < nodes.hidden.size() && nodes.hidden[static_cast<std::size_t>(draw.node)]) continue;
            const auto& material = model.materials[draw.material];
            const bool blend = material.shader.find("Blend") != std::string::npos;
            const auto kind = blend ? Triangle::Kind::blend : material.alpha_test != 0 ? Triangle::Kind::cut : Triangle::Kind::solid;
            const Pyramid* texture = nullptr;
            float texels = 0.0f;
            if (const auto* slot = material.drawn_texture(); slot && slot->image < part.images.size() && part.images[slot->image].pixels && part.images[slot->image].width
                                                             && part.images[slot->image].height) {
                const auto& image = part.images[slot->image];
                const auto key = std::pair{image.pixels, kind != Triangle::Kind::solid};
                auto it = pyramids.find(key);
                if (it == pyramids.end()) it = pyramids.emplace(key, Pyramid{image, key.second}).first;
                texture = &it->second;
                texels = static_cast<float>(image.width) * static_cast<float>(image.height);
            }
            const auto& matrix = draw.node >= 0 && static_cast<std::size_t>(draw.node) < nodes.world.size() ? nodes.world[static_cast<std::size_t>(draw.node)] : none;
            const auto end = (std::min<std::size_t>)(std::size_t{draw.first_index} + draw.index_count, model.indices.size());
            for (std::size_t k = draw.first_index; k + 2 < end; k += 3) {
                Triangle triangle;
                bool bad = false;
                for (int j = 0; j < 3; ++j) {
                    const auto index = model.indices[k + static_cast<std::size_t>(j)];
                    if (index >= model.vertices.size()) {
                        bad = true;
                        break;
                    }
                    const auto& vertex = model.vertices[index];
                    auto p = matrix.point(vertex.position);
                    for (std::size_t axis = 0; axis < 3; ++axis) p[axis] += part.offset[axis];
                    triangle.c[j] = {column_of(p), row_of(p), away(p), vertex.uv[0], vertex.uv[1], normalized(matrix.direction(vertex.normal)), p[1] - view.ground};
                }
                if (bad) continue;
                const auto& c = triangle.c;
                const float area = (c[1].x - c[0].x) * (c[2].y - c[0].y) - (c[1].y - c[0].y) * (c[2].x - c[0].x);
                if (std::fabs(area) < 1e-6f) continue;
                triangle.texture = texture;
                triangle.kind = kind;
                triangle.depth = (c[0].z + c[1].z + c[2].z) / 3.0f;
                if (texture) {
                    // The level whose texels are about the picture's samples.
                    const float uv_area = std::fabs((c[1].u - c[0].u) * (c[2].v - c[0].v) - (c[1].v - c[0].v) * (c[2].u - c[0].u));
                    const float density = uv_area * texels / std::fabs(area); // texels a sample, squared
                    triangle.level = density > 1.0f ? static_cast<std::size_t>((std::min)(0.5f * std::log2(density), 14.0f)) : 0;
                }
                (kind == Triangle::Kind::blend ? glass : solid).push_back(triangle);
            }
        }
    }
    // Glass over what is behind it: the farthest first.
    std::stable_sort(glass.begin(), glass.end(), [](const Triangle& a, const Triangle& b) { return a.depth > b.depth; });

    std::vector<float> depth(std::size_t{big_w} * big_h, std::numeric_limits<float>::infinity());
    std::vector<Rgba> colour(std::size_t{big_w} * big_h, Rgba{0.0f, 0.0f, 0.0f, 0.0f}); // alpha multiplied in
    const auto draw_triangle = [&](const Triangle& triangle) {
        const auto& c = triangle.c;
        const float area = (c[1].x - c[0].x) * (c[2].y - c[0].y) - (c[1].y - c[0].y) * (c[2].x - c[0].x);
        const int x0 = (std::max)(0, static_cast<int>(std::floor((std::min)({c[0].x, c[1].x, c[2].x}))));
        const int x1 = (std::min)(static_cast<int>(big_w) - 1, static_cast<int>(std::ceil((std::max)({c[0].x, c[1].x, c[2].x}))));
        const int y0 = (std::max)(0, static_cast<int>(std::floor((std::min)({c[0].y, c[1].y, c[2].y}))));
        const int y1 = (std::min)(static_cast<int>(big_h) - 1, static_cast<int>(std::ceil((std::max)({c[0].y, c[1].y, c[2].y}))));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                const float w0 = ((c[1].x - px) * (c[2].y - py) - (c[1].y - py) * (c[2].x - px)) / area;
                const float w1 = ((c[2].x - px) * (c[0].y - py) - (c[2].y - py) * (c[0].x - px)) / area;
                const float w2 = 1.0f - w0 - w1;
                if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
                const float z = w0 * c[0].z + w1 * c[1].z + w2 * c[2].z;
                const auto at = static_cast<std::size_t>(y) * big_w + static_cast<std::size_t>(x);
                if (z >= depth[at]) continue;
                Rgba texel{0.62f, 0.62f, 0.62f, 1.0f};
                if (triangle.texture) {
                    texel = triangle.texture->sample(triangle.level, w0 * c[0].u + w1 * c[1].u + w2 * c[2].u, w0 * c[0].v + w1 * c[1].v + w2 * c[2].v);
                    if (triangle.kind == Triangle::Kind::solid) texel[3] = 1.0f;
                    else if (triangle.kind == Triangle::Kind::cut && texel[3] < 0.5f) continue;
                    else if (texel[3] < 0.02f) continue;
                }
                Vec3 n = normalized({w0 * c[0].normal[0] + w1 * c[1].normal[0] + w2 * c[2].normal[0],
                                     w0 * c[0].normal[1] + w1 * c[1].normal[1] + w2 * c[2].normal[1],
                                     w0 * c[0].normal[2] + w1 * c[1].normal[2] + w2 * c[2].normal[2]});
                // Lit from either side (an inner face seen).
                if (dot(n, forward) > 0.0f) n = {-n[0], -n[1], -n[2]};
                // Darker towards the ground: what is under the car is in its shade.
                const float up = w0 * c[0].up + w1 * c[1].up + w2 * c[2].up;
                const float shade = (ambient + (1.0f - ambient) * std::clamp(dot(n, light) * 1.6f, 0.0f, 1.0f)) * (0.80f + 0.20f * smooth(0.25f, 1.7f, up));
                if (triangle.kind == Triangle::Kind::blend) {
                    const float a = texel[3];
                    auto& under = colour[at];
                    for (std::size_t k = 0; k < 3; ++k) under[k] = texel[k] * shade * a + under[k] * (1.0f - a);
                    under[3] = a + under[3] * (1.0f - a);
                } else {
                    depth[at] = z;
                    colour[at] = {texel[0] * shade, texel[1] * shade, texel[2] * shade, 1.0f};
                }
            }
    };
    for (const auto& triangle : solid) draw_triangle(triangle);
    for (const auto& triangle : glass) draw_triangle(triangle);

    // Averaged down; then the shadow under what was drawn.
    std::vector<Rgba> small(std::size_t{view.width} * view.height);
    std::vector<float> covered(view.width, 0.0f);
    for (std::uint32_t y = 0; y < view.height; ++y)
        for (std::uint32_t x = 0; x < view.width; ++x) {
            Rgba sum{};
            for (std::uint32_t dy = 0; dy < samples; ++dy)
                for (std::uint32_t dx = 0; dx < samples; ++dx) {
                    const auto& c = colour[std::size_t{y * samples + dy} * big_w + (x * samples + dx)];
                    for (std::size_t k = 0; k < 4; ++k) sum[k] += c[k];
                }
            for (auto& value : sum) value /= static_cast<float>(samples * samples);
            small[std::size_t{y} * view.width + x] = sum;
            covered[x] = (std::max)(covered[x], sum[3]);
        }
    const float px_metre = scale / static_cast<float>(samples);
    {
        // The columns the models stand over, their ends softened.
        const int blur = (std::max)(2, static_cast<int>(std::lround(0.45f * px_metre)));
        std::vector<float> soft(view.width, 0.0f);
        for (int x = 0; x < static_cast<int>(view.width); ++x) {
            float sum = 0.0f;
            for (int dx = -blur; dx <= blur; ++dx) {
                const int at = x + dx;
                if (at >= 0 && at < static_cast<int>(view.width)) sum += covered[static_cast<std::size_t>(at)];
            }
            soft[static_cast<std::size_t>(x)] = sum / static_cast<float>(2 * blur + 1);
        }
        // The ground under the models' middle line; their shadow reaches a
        // body's half width to either side of it.
        const float ground_row = (base - (view.ground * cos_pitch - low_y) * scale) / static_cast<float>(samples);
        const float half = 1.45f * sin_pitch * px_metre, edge = (std::max)(2.0f, 0.5f * px_metre);
        for (std::uint32_t y = 0; y < view.height; ++y) {
            const float off = std::fabs(static_cast<float>(y) + 0.5f - ground_row);
            const float band = 1.0f - smooth(half, half + edge, off);
            if (band <= 0.0f) continue;
            for (std::uint32_t x = 0; x < view.width; ++x) {
                auto& c = small[std::size_t{y} * view.width + x];
                const float shadow = 0.46f * band * soft[x];
                c[3] = c[3] + shadow * (1.0f - c[3]); // black under the picture: its colours stay
            }
        }
    }
    for (std::size_t i = 0; i < small.size(); ++i) {
        const auto& c = small[i];
        auto* p = out.pixels.data() + i * 4;
        if (c[3] <= 0.0f) continue;
        for (std::size_t k = 0; k < 3; ++k) p[k] = static_cast<std::uint8_t>(std::lround(std::clamp(c[k] / c[3], 0.0f, 1.0f) * 255.0f));
        p[3] = static_cast<std::uint8_t>(std::lround(std::clamp(c[3], 0.0f, 1.0f) * 255.0f));
    }
    out.scale = px_metre;
    out.length = high_x - low_x;
    out.tall = high_up - low_up;
    return out;
}

} // namespace openrts::assets
