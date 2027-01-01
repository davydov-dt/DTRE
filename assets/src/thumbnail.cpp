// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/thumbnail.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>

namespace openrts::assets {

namespace {

using Vec3 = std::array<float, 3>;

Vec3 sub(const Vec3& a, const Vec3& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
float dot(const Vec3& a, const Vec3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
Vec3 normalized(const Vec3& a) {
    const float length = std::sqrt(dot(a, a));
    return length > 1e-12f ? Vec3{a[0] / length, a[1] / length, a[2] / length} : Vec3{0.0f, 1.0f, 0.0f};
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

// The nodes' matrices, the model standing at `place`.
std::vector<Affine> world_matrices(const Model& model, const Affine& place) {
    std::vector<Affine> world(model.nodes.size());
    std::vector<char> done(model.nodes.size(), 0);
    const auto resolve = [&](const auto& self, const std::size_t i, const int depth) -> const Affine& {
        if (done[i] || depth > 256) return world[i];
        Affine local;
        const auto& v = model.nodes[i].values;
        std::copy(std::begin(v), std::begin(v) + 9, local.a.begin());
        local.t = {v[9], v[10], v[11]};
        const auto parent = i < model.parents.size() ? model.parents[i] : -1;
        world[i] = parent >= 0 && static_cast<std::size_t>(parent) < model.nodes.size() && static_cast<std::size_t>(parent) != i
                       ? then(local, self(self, static_cast<std::size_t>(parent), depth + 1))
                       : then(local, place);
        done[i] = 1;
        return world[i];
    };
    for (std::size_t i = 0; i < model.nodes.size(); ++i) resolve(resolve, i, 0);
    return world;
}

} // namespace

std::vector<std::uint8_t> model_thumbnail(const Model& model, const std::span<const ThumbnailTexture> images, const std::uint32_t size) {
    const ThumbnailModel one{.model = &model, .images = images};
    return models_thumbnail(std::span(&one, 1), {}, size);
}

std::vector<std::uint8_t> models_thumbnail(const std::span<const ThumbnailModel> models, const std::span<const ThumbnailLamp> lamps, const std::uint32_t size) {
    std::vector<std::uint8_t> out(std::size_t{size} * size * 4, 0);
    if (size == 0) return out;
    // Drawn at twice the size, then each 2 x 2 averaged (smooth edges).
    const std::uint32_t big = size * 2;
    std::vector<float> depth(std::size_t{big} * big, std::numeric_limits<float>::infinity());
    std::vector<std::array<float, 4>> colour(std::size_t{big} * big, {0.0f, 0.0f, 0.0f, 0.0f});

    // Each one's nearest level and its nodes in the whole.
    struct Standing {
        const Model* model = nullptr;
        std::span<const ThumbnailTexture> images;
        std::uint8_t level = 255;
        Affine place;
        std::vector<Affine> world;
        [[nodiscard]] const Affine& matrix(const std::int32_t node) const {
            return node >= 0 && static_cast<std::size_t>(node) < world.size() ? world[static_cast<std::size_t>(node)] : place;
        }
    };
    std::vector<Standing> standing;
    standing.reserve(models.size());
    for (const auto& one : models) {
        if (!one.model || one.model->draws.empty()) continue;
        auto& put = standing.emplace_back();
        put.model = one.model;
        put.images = one.images;
        std::copy(one.place.begin(), one.place.begin() + 9, put.place.a.begin());
        put.place.t = {one.place[9], one.place[10], one.place[11]};
        for (const auto& draw : one.model->draws) put.level = (std::min)(put.level, draw.level);
        put.world = world_matrices(*one.model, put.place);
    }

    // From the front right and above (MSTS: +Z forward, +X right).
    const Vec3 eye = normalized({0.62f, 0.48f, 0.78f});
    const Vec3 forward{-eye[0], -eye[1], -eye[2]};
    const Vec3 right = normalized(cross({0.0f, 1.0f, 0.0f}, forward));
    const Vec3 up = cross(forward, right);
    const Vec3 light = normalized({eye[0] - 0.35f, eye[1] + 0.55f, eye[2] + 0.1f});

    // The view's extent over the levels' vertices and the lamps' glows.
    constexpr float glow = 0.45f; // m
    float low_x = std::numeric_limits<float>::infinity(), high_x = -low_x, low_y = low_x, high_y = -low_x;
    const auto reach = [&](const float x, const float y, const float by) {
        low_x = (std::min)(low_x, x - by);
        high_x = (std::max)(high_x, x + by);
        low_y = (std::min)(low_y, y - by);
        high_y = (std::max)(high_y, y + by);
    };
    for (const auto& one : standing)
        for (const auto& draw : one.model->draws) {
            if (draw.level != one.level) continue;
            const auto& model = *one.model;
            const auto& m = one.matrix(draw.node);
            for (std::uint32_t k = draw.first_index; k < draw.first_index + draw.index_count && k < model.indices.size(); ++k) {
                const auto index = model.indices[k];
                if (index >= model.vertices.size()) continue;
                const auto p = m.point(model.vertices[index].position);
                reach(dot(p, right), dot(p, up), 0.0f);
            }
        }
    for (const auto& lamp : lamps) reach(dot(lamp.position, right), dot(lamp.position, up), glow);
    if (!(high_x >= low_x) || !(high_y >= low_y)) return out;
    const float span = (std::max)((std::max)(high_x - low_x, high_y - low_y), 1e-4f);
    const float scale = static_cast<float>(big) * 0.92f / span;
    const float centre_x = (low_x + high_x) * 0.5f, centre_y = (low_y + high_y) * 0.5f;
    const float half = static_cast<float>(big) * 0.5f;

    struct Corner {
        float x, y, z;
        float u, v;
        Vec3 normal;
    };
    for (const auto& one : standing) {
        const auto& model = *one.model;
        for (const auto& draw : model.draws) {
            if (draw.level != one.level || draw.material >= model.materials.size()) continue;
            const auto& material = model.materials[draw.material];
            const ThumbnailTexture* texture = nullptr;
            if (const auto* slot = material.drawn_texture(); slot && slot->image < one.images.size() && one.images[slot->image].pixels
                                                             && one.images[slot->image].width && one.images[slot->image].height)
                texture = &one.images[slot->image];
            const bool cut = material.alpha_test != 0 || material.shader.find("Blend") != std::string::npos;
            const auto& m = one.matrix(draw.node);
            const auto end = (std::min<std::size_t>)(std::size_t{draw.first_index} + draw.index_count, model.indices.size());
            for (std::size_t k = draw.first_index; k + 2 < end; k += 3) {
                Corner c[3];
                bool bad = false;
                for (int j = 0; j < 3; ++j) {
                    const auto index = model.indices[k + static_cast<std::size_t>(j)];
                    if (index >= model.vertices.size()) {
                        bad = true;
                        break;
                    }
                    const auto& vertex = model.vertices[index];
                    const auto p = m.point(vertex.position);
                    c[j] = {(dot(p, right) - centre_x) * scale + half, half - (dot(p, up) - centre_y) * scale, dot(p, forward), vertex.uv[0], vertex.uv[1],
                            normalized(m.direction(vertex.normal))};
                }
                if (bad) continue;
                const float area = (c[1].x - c[0].x) * (c[2].y - c[0].y) - (c[1].y - c[0].y) * (c[2].x - c[0].x);
                if (std::fabs(area) < 1e-8f) continue;
                const int x0 = (std::max)(0, static_cast<int>(std::floor((std::min)({c[0].x, c[1].x, c[2].x}))));
                const int x1 = (std::min)(static_cast<int>(big) - 1, static_cast<int>(std::ceil((std::max)({c[0].x, c[1].x, c[2].x}))));
                const int y0 = (std::max)(0, static_cast<int>(std::floor((std::min)({c[0].y, c[1].y, c[2].y}))));
                const int y1 = (std::min)(static_cast<int>(big) - 1, static_cast<int>(std::ceil((std::max)({c[0].y, c[1].y, c[2].y}))));
                for (int y = y0; y <= y1; ++y)
                    for (int x = x0; x <= x1; ++x) {
                        const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                        const float w0 = ((c[1].x - px) * (c[2].y - py) - (c[1].y - py) * (c[2].x - px)) / area;
                        const float w1 = ((c[2].x - px) * (c[0].y - py) - (c[2].y - py) * (c[0].x - px)) / area;
                        const float w2 = 1.0f - w0 - w1;
                        if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
                        const float z = w0 * c[0].z + w1 * c[1].z + w2 * c[2].z;
                        const auto at = static_cast<std::size_t>(y) * big + static_cast<std::size_t>(x);
                        if (z >= depth[at]) continue;
                        std::array<float, 4> texel{0.62f, 0.62f, 0.62f, 1.0f};
                        if (texture) {
                            float u = w0 * c[0].u + w1 * c[1].u + w2 * c[2].u;
                            float v = w0 * c[0].v + w1 * c[1].v + w2 * c[2].v;
                            u -= std::floor(u);
                            v -= std::floor(v);
                            const auto tx = (std::min)(texture->width - 1, static_cast<std::uint32_t>(u * static_cast<float>(texture->width)));
                            const auto ty = (std::min)(texture->height - 1, static_cast<std::uint32_t>(v * static_cast<float>(texture->height)));
                            const auto* t = texture->pixels + (std::size_t{ty} * texture->width + tx) * 4;
                            texel = {t[0] / 255.0f, t[1] / 255.0f, t[2] / 255.0f, t[3] / 255.0f};
                            if (cut && texel[3] < 0.5f) continue;
                        }
                        Vec3 n = normalized({w0 * c[0].normal[0] + w1 * c[1].normal[0] + w2 * c[2].normal[0],
                                             w0 * c[0].normal[1] + w1 * c[1].normal[1] + w2 * c[2].normal[1],
                                             w0 * c[0].normal[2] + w1 * c[1].normal[2] + w2 * c[2].normal[2]});
                        // Lit from either side (an inner face seen).
                        if (dot(n, forward) > 0.0f) n = {-n[0], -n[1], -n[2]};
                        const float shade = 0.38f + 0.62f * (std::max)(0.0f, dot(n, light));
                        depth[at] = z;
                        colour[at] = {texel[0] * shade, texel[1] * shade, texel[2] * shade, 1.0f};
                    }
            }
        }
    }
    // The lamps: a glow each, over what is behind it.
    for (const auto& lamp : lamps) {
        const float cx = (dot(lamp.position, right) - centre_x) * scale + half, cy = half - (dot(lamp.position, up) - centre_y) * scale;
        const float z = dot(lamp.position, forward) - glow;
        const float radius = (std::max)(glow * scale, static_cast<float>(big) * 0.03f);
        const auto first = [&](const float at) { return (std::max)(0, static_cast<int>(std::floor(at - radius))); };
        const auto last = [&](const float at) { return (std::min)(static_cast<int>(big) - 1, static_cast<int>(std::ceil(at + radius))); };
        for (int y = first(cy); y <= last(cy); ++y)
            for (int x = first(cx); x <= last(cx); ++x) {
                const float dx = (static_cast<float>(x) + 0.5f - cx) / radius, dy = (static_cast<float>(y) + 0.5f - cy) / radius;
                const float away = 1.0f - (dx * dx + dy * dy);
                const auto at = static_cast<std::size_t>(y) * big + static_cast<std::size_t>(x);
                if (away <= 0.0f || z >= depth[at]) continue;
                // White at its middle, its colour round it.
                const float much = away * away, white = much * much;
                auto& c = colour[at];
                for (std::size_t k = 0; k < 3; ++k) {
                    const float own = lamp.colour[k] + (1.0f - lamp.colour[k]) * white;
                    c[k] = c[3] > 0.0f ? c[k] + (own - c[k]) * much : own;
                }
                c[3] = c[3] + (1.0f - c[3]) * much;
            }
    }
    for (std::uint32_t y = 0; y < size; ++y)
        for (std::uint32_t x = 0; x < size; ++x) {
            std::array<float, 4> sum{};
            for (std::uint32_t dy = 0; dy < 2; ++dy)
                for (std::uint32_t dx = 0; dx < 2; ++dx) {
                    const auto& c = colour[std::size_t{y * 2 + dy} * big + (x * 2 + dx)];
                    for (int k = 0; k < 3; ++k) sum[static_cast<std::size_t>(k)] += c[static_cast<std::size_t>(k)] * c[3];
                    sum[3] += c[3];
                }
            auto* p = out.data() + (std::size_t{y} * size + x) * 4;
            if (sum[3] > 0.0f)
                for (int k = 0; k < 3; ++k) p[k] = static_cast<std::uint8_t>(std::lround(std::clamp(sum[static_cast<std::size_t>(k)] / sum[3], 0.0f, 1.0f) * 255.0f));
            p[3] = static_cast<std::uint8_t>(std::lround(sum[3] / 4.0f * 255.0f));
        }
    return out;
}

std::vector<std::uint8_t> image_thumbnail(const ThumbnailTexture& image, const std::uint32_t size) {
    std::vector<std::uint8_t> out(std::size_t{size} * size * 4, 0);
    if (!image.pixels || image.width == 0 || image.height == 0 || size == 0) return out;
    // Fitted, its sides kept, centred; each pixel the mean of the texels it covers.
    const float fit = static_cast<float>(size) / static_cast<float>((std::max)(image.width, image.height));
    const auto w = (std::max)(1u, static_cast<std::uint32_t>(std::lround(static_cast<float>(image.width) * fit)));
    const auto h = (std::max)(1u, static_cast<std::uint32_t>(std::lround(static_cast<float>(image.height) * fit)));
    const auto ox = (size - (std::min)(w, size)) / 2, oy = (size - (std::min)(h, size)) / 2;
    for (std::uint32_t y = 0; y < h && y < size; ++y)
        for (std::uint32_t x = 0; x < w && x < size; ++x) {
            const auto sx0 = static_cast<std::uint32_t>(static_cast<std::uint64_t>(x) * image.width / w);
            const auto sx1 = (std::max)(sx0 + 1, static_cast<std::uint32_t>(static_cast<std::uint64_t>(x + 1) * image.width / w));
            const auto sy0 = static_cast<std::uint32_t>(static_cast<std::uint64_t>(y) * image.height / h);
            const auto sy1 = (std::max)(sy0 + 1, static_cast<std::uint32_t>(static_cast<std::uint64_t>(y + 1) * image.height / h));
            // At most 8 x 8 texels sampled a pixel (a big image stays quick).
            const auto step_x = (std::max)(1u, (sx1 - sx0) / 8), step_y = (std::max)(1u, (sy1 - sy0) / 8);
            std::array<std::uint64_t, 4> sum{};
            std::uint64_t count = 0;
            for (auto sy = sy0; sy < sy1 && sy < image.height; sy += step_y)
                for (auto sx = sx0; sx < sx1 && sx < image.width; sx += step_x) {
                    const auto* t = image.pixels + (std::size_t{sy} * image.width + sx) * 4;
                    for (int k = 0; k < 4; ++k) sum[static_cast<std::size_t>(k)] += t[k];
                    ++count;
                }
            auto* p = out.data() + (std::size_t{y + oy} * size + (x + ox)) * 4;
            for (int k = 0; k < 4; ++k) p[k] = static_cast<std::uint8_t>(count ? sum[static_cast<std::size_t>(k)] / count : 0);
        }
    return out;
}

} // namespace openrts::assets
