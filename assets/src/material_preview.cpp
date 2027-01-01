// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/material_preview.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <numbers>
#include <span>

#include "affine.hpp"

namespace openrts::assets {

namespace {

constexpr float pi = std::numbers::pi_v<float>;

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};
Vec3 operator+(const Vec3 a, const Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(const Vec3 a, const Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(const Vec3 a, const float s) { return {a.x * s, a.y * s, a.z * s}; }
Vec3 operator*(const Vec3 a, const Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
float dot(const Vec3 a, const Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(const Vec3 a, const Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec3 normalized(const Vec3 a, const Vec3 otherwise = {0.0f, 0.0f, 1.0f}) {
    const float length = std::sqrt(dot(a, a));
    return length > 1e-12f && std::isfinite(length) ? a * (1.0f / length) : otherwise;
}
Vec3 mix(const Vec3 a, const Vec3 b, const float t) { return a * (1.0f - t) + b * t; }
float mix(const float a, const float b, const float t) { return a + (b - a) * t; }

// ---- The surface -----------------------------------------------------------

// How much of a white mirror's light a rough one gives back by the angle it
// is seen at (the split-sum integral of GGX): `a` times the reflection
// straight on, plus `b`.
struct Reflected {
    float a = 1.0f, b = 0.0f;
};
class ReflectedTable {
public:
    ReflectedTable() {
        for (int r = 0; r < side; ++r)
            for (int v = 0; v < side; ++v) cells_[r][v] = integral((static_cast<float>(v) + 0.5f) / side, (static_cast<float>(r) + 0.5f) / side);
    }
    [[nodiscard]] Reflected at(const float facing, const float roughness) const {
        const float x = std::clamp(facing * side - 0.5f, 0.0f, side - 1.0f), y = std::clamp(roughness * side - 0.5f, 0.0f, side - 1.0f);
        const int x0 = static_cast<int>(x), y0 = static_cast<int>(y), x1 = (std::min)(x0 + 1, side - 1), y1 = (std::min)(y0 + 1, side - 1);
        const float fx = x - static_cast<float>(x0), fy = y - static_cast<float>(y0);
        const auto of = [&](const auto member) {
            return mix(mix(cells_[y0][x0].*member, cells_[y0][x1].*member, fx), mix(cells_[y1][x0].*member, cells_[y1][x1].*member, fx), fy);
        };
        return {of(&Reflected::a), of(&Reflected::b)};
    }

private:
    static constexpr int side = 24;
    Reflected cells_[side][side];

    static Reflected integral(const float facing, const float roughness) {
        const float alpha = (std::max)(roughness * roughness, 0.002f);
        const Vec3 view{std::sqrt((std::max)(0.0f, 1.0f - facing * facing)), 0.0f, facing};
        constexpr int points = 96;
        Reflected sum{0.0f, 0.0f};
        for (int i = 0; i < points; ++i) {
            // The microfacets' normals as GGX spreads them, evenly drawn.
            const float s = (static_cast<float>(i) + 0.5f) / points;
            const float turn = 2.0f * pi * (static_cast<float>(i) * 0.61803399f - std::floor(static_cast<float>(i) * 0.61803399f));
            const float up = std::sqrt((1.0f - s) / (1.0f + (alpha * alpha - 1.0f) * s));
            const float out = std::sqrt((std::max)(0.0f, 1.0f - up * up));
            const Vec3 half{out * std::cos(turn), out * std::sin(turn), up};
            const float met = dot(view, half);
            const Vec3 light = half * (2.0f * met) - view;
            if (light.z <= 0.0f || met <= 0.0f) continue;
            const auto masked = [&](const float c) { return 2.0f * c / (c + std::sqrt(alpha * alpha + (1.0f - alpha * alpha) * c * c)); };
            const float weight = masked(light.z) * masked(facing) * met / (std::max)(up * facing, 1e-6f);
            const float grazing = std::pow(1.0f - met, 5.0f);
            sum.a += (1.0f - grazing) * weight;
            sum.b += grazing * weight;
        }
        return {sum.a / points, sum.b / points};
    }
};

// ---- The studio ------------------------------------------------------------

// A light's rectangle seen in a direction, its edges as soft as the surface
// is rough.
struct Panel {
    Vec3 centre, right, up;
    float half_width, half_height;
    Vec3 colour;

    [[nodiscard]] float seen(const Vec3 d, const float soft) const {
        const float ahead = dot(d, centre);
        if (ahead <= 1e-3f) return 0.0f;
        const float u = dot(d, right) / ahead, v = dot(d, up) / ahead;
        const auto step = [](const float x) { return 0.5f + 0.5f * x / std::sqrt(1.0f + x * x); };
        const auto along = [&](const float x, const float half) { return step((x + half) / soft) - step((x - half) / soft); };
        // Behind the panel's plane it fades out.
        return along(u, half_width) * along(v, half_height) * (std::min)(1.0f, ahead * 4.0f);
    }
};
Panel panel(const Vec3 towards, const float half_width, const float half_height, const Vec3 colour) {
    const auto centre = normalized(towards);
    const auto right = normalized(cross({0.0f, 1.0f, 0.0f}, centre));
    return {centre, right, cross(centre, right), half_width, half_height, colour};
}

struct Studio {
    Panel key = panel({-0.62f, 0.72f, 0.62f}, 0.42f, 0.30f, {7.6f, 7.3f, 6.9f});
    Panel strip = panel({0.93f, 0.18f, 0.12f}, 0.10f, 0.75f, {3.4f, 3.7f, 4.2f});
    ReflectedTable reflected;

    // The light from a direction, as a surface of this roughness gathers it.
    [[nodiscard]] Vec3 light(const Vec3 d, const float roughness) const {
        const float alpha = roughness * roughness;
        const float soft = 0.012f + 1.15f * alpha;
        const float wide = 0.05f + 1.1f * alpha;
        const float t = std::clamp(d.y / wide * 0.5f + 0.5f, 0.0f, 1.0f);
        const float above = t * t * (3.0f - 2.0f * t);
        const float height = std::clamp(d.y, 0.0f, 1.0f);
        const Vec3 sky = mix(Vec3{0.62f, 0.66f, 0.72f}, Vec3{0.30f, 0.36f, 0.46f}, height);
        const Vec3 floor = mix(Vec3{0.19f, 0.18f, 0.17f}, Vec3{0.07f, 0.065f, 0.06f}, std::clamp(-d.y, 0.0f, 1.0f));
        return mix(floor, sky, above) + key.colour * key.seen(d, soft) + strip.colour * strip.seen(d, soft);
    }
    // What falls on a matt surface facing `n`, over pi.
    [[nodiscard]] Vec3 falling(const Vec3 n) const {
        const float up = n.y * 0.5f + 0.5f;
        const auto area = [&](const Panel& p, const float wrap) {
            const float facing = (dot(n, p.centre) + wrap) / (1.0f + wrap);
            return facing > 0.0f ? p.colour * (4.0f * p.half_width * p.half_height * facing / pi) : Vec3{};
        };
        return mix(Vec3{0.12f, 0.115f, 0.11f}, Vec3{0.46f, 0.50f, 0.57f}, up) + area(key, 0.15f) + area(strip, 0.10f);
    }
};
const Studio& studio() {
    static const Studio s;
    return s;
}

// ---- The maps --------------------------------------------------------------

using Texel = std::array<float, 4>; // 0..1

Texel read(const PreviewMap& map, float u, float v) {
    u -= std::floor(u);
    v -= std::floor(v);
    if (!(u >= 0.0f) || !(v >= 0.0f)) u = v = 0.0f; // not numbers
    const float x = u * static_cast<float>(map.width) - 0.5f, y = v * static_cast<float>(map.height) - 0.5f;
    const float x_floor = std::floor(x), y_floor = std::floor(y);
    const float fx = x - x_floor, fy = y - y_floor;
    const auto wrapped = [](const float at, const std::uint32_t size) {
        const auto i = static_cast<std::int64_t>(at) % static_cast<std::int64_t>(size);
        return static_cast<std::size_t>(i < 0 ? i + size : i);
    };
    const auto x0 = wrapped(x_floor, map.width), x1 = wrapped(x_floor + 1.0f, map.width);
    const auto y0 = wrapped(y_floor, map.height), y1 = wrapped(y_floor + 1.0f, map.height);
    const auto* p = map.pixels->data();
    Texel out{};
    for (std::size_t k = 0; k < 4; ++k) {
        const auto at = [&](const std::size_t tx, const std::size_t ty) { return static_cast<float>(p[(ty * map.width + tx) * 4 + k]); };
        out[k] = mix(mix(at(x0, y0), at(x1, y0), fx), mix(at(x0, y1), at(x1, y1), fx), fy) / 255.0f;
    }
    return out;
}

float to_linear(const float c) { return std::pow((std::max)(c, 0.0f), 2.2f); }
std::uint8_t to_byte(const float c) { return static_cast<std::uint8_t>(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f)); }

// A picture's light to the screen's: the bright rolled off, the rest as it is.
Vec3 shown(const Vec3 c) {
    const auto one = [](const float x) {
        const float exposed = (std::max)(x, 0.0f) * 0.92f;
        const float rolled = exposed * (1.0f + exposed / 9.0f) / (1.0f + 0.62f * exposed);
        return std::pow(std::clamp(rolled, 0.0f, 1.0f), 1.0f / 2.2f);
    };
    return {one(c.x), one(c.y), one(c.z)};
}

struct Shaded {
    Vec3 colour; // the screen's
    float alpha = 1.0f;
};

// The material at a point: `n` the surface's normal, `v` to the eye, `east`
// and `north` along the picture's u and up it, in the studio's axes; the maps
// read at u, v. alpha 0: cut out.
Shaded shade(const PreviewMaterial& material, const PreviewMap* picture, Vec3 n, const Vec3 v, const Vec3 east, const Vec3 north, const float u, const float w) {
    const auto& m = material.values;
    Vec3 base{m.base_color_factor[0], m.base_color_factor[1], m.base_color_factor[2]};
    float alpha = m.base_color_factor[3];
    if (picture && *picture) {
        const auto t = read(*picture, u, w);
        base = base * Vec3{to_linear(t[0]), to_linear(t[1]), to_linear(t[2])};
        alpha *= t[3];
    } else if (material.own_picture) {
        base = base * 0.55f;
    }
    if (m.alpha_mode == formats::AlphaMode::mask) {
        if (alpha <= m.alpha_cutoff.value_or(0.3f)) return {.alpha = 0.0f};
        alpha = 1.0f;
    } else if (m.alpha_mode != formats::AlphaMode::blend) {
        alpha = 1.0f;
    }
    float occlusion = 1.0f, roughness = m.roughness, metallic = m.metallic;
    if (material.orm) {
        const auto t = read(material.orm, u, w);
        const auto o = m.layout == formats::OrmLayout::orm ? 0u : m.layout == formats::OrmLayout::mrao ? 2u : 1u;
        occlusion = t[o];
        roughness *= m.layout == formats::OrmLayout::hdrp_mask ? 1.0f - t[3] : t[1];
        metallic *= m.layout == formats::OrmLayout::orm ? t[2] : t[0];
    }
    if (material.ao) occlusion = read(material.ao, u, w)[0];
    if (material.roughness) roughness = m.roughness * read(material.roughness, u, w)[0];
    if (material.metallic) metallic = m.metallic * read(material.metallic, u, w)[0];
    occlusion = mix(1.0f, occlusion, m.ao_strength);
    roughness = std::clamp(roughness, 0.03f, 1.0f);
    metallic = std::clamp(metallic, 0.0f, 1.0f);
    // The small relief: the normal map's, and the height map's slopes.
    Vec3 bent{0.0f, 0.0f, 1.0f};
    if (material.normal) {
        const auto t = read(material.normal, u, w);
        const float green = m.normal_y == formats::NormalY::down ? 1.0f - t[1] : t[1];
        const float x = (t[0] * 2.0f - 1.0f) * m.normal_strength, y = (green * 2.0f - 1.0f) * m.normal_strength;
        bent = {x, y, std::sqrt((std::max)(0.05f, 1.0f - x * x - y * y))};
    }
    if (material.height) {
        // The picture taken as a metre and a half wide.
        const float du = 1.0f / static_cast<float>(material.height.width), dv = 1.0f / static_cast<float>(material.height.height);
        const float depth = m.height_scale / 1.5f;
        bent.x -= (read(material.height, u + du, w)[0] - read(material.height, u - du, w)[0]) * 0.5f / du * depth;
        bent.y += (read(material.height, u, w + dv)[0] - read(material.height, u, w - dv)[0]) * 0.5f / dv * depth;
    }
    if (bent.x != 0.0f || bent.y != 0.0f) n = normalized(east * bent.x + north * bent.y + n * bent.z, n);

    const auto& s = studio();
    const float facing = std::clamp(dot(n, v), 0.02f, 1.0f);
    const Vec3 mirrored = normalized(n * (2.0f * dot(n, v)) - v, n);
    const auto part = s.reflected.at(facing, roughness);
    const float dielectric = m.reflectance * m.specular;
    const Vec3 straight = mix(Vec3{dielectric, dielectric, dielectric}, base, metallic);
    const float grazing = mix(m.specular, 1.0f, metallic);
    // Occluded from the whole sky, a mirror less than a matt one.
    const float hidden = mix(1.0f, occlusion, 0.35f + 0.65f * roughness);
    const Vec3 reflection = s.light(mirrored, roughness) * (straight * part.a + Vec3{grazing, grazing, grazing} * part.b) * hidden;
    const Vec3 matt = s.falling(n) * base * ((1.0f - metallic) * occlusion);
    Vec3 glow{m.emissive_factor[0], m.emissive_factor[1], m.emissive_factor[2]};
    glow = glow * m.emissive_strength;
    if (material.emissive) {
        const auto t = read(material.emissive, u, w);
        glow = glow * Vec3{to_linear(t[0]), to_linear(t[1]), to_linear(t[2])};
    }
    if (alpha >= 1.0f) return {.colour = shown(matt + reflection + glow)};
    // Glass: what it reflects lies over what is behind it.
    const auto over = shown(reflection + glow);
    const float covers = std::clamp((std::max)({over.x, over.y, over.z}), 0.0f, 1.0f);
    const float whole = alpha + (1.0f - alpha) * covers;
    if (whole <= 1e-4f) return {.alpha = 0.0f};
    const auto body = shown(matt + reflection + glow);
    return {.colour = mix(over * (1.0f / (std::max)(covers, 1e-3f)), body, alpha / whole), .alpha = whole};
}

// ---- The model -------------------------------------------------------------

// A point's row vector by a node's matrix and its parents' (the rest pose).
std::vector<detail::Affine> standing(const Model& model) {
    std::vector<detail::Affine> local(model.nodes.size()), out(model.nodes.size());
    for (std::size_t i = 0; i < model.nodes.size(); ++i)
        for (std::size_t r = 0; r < 3; ++r)
            for (std::size_t c = 0; c < 4; ++c) local[i].m[r][c] = model.nodes[i].values[c * 3 + r];
    for (std::size_t i = 0; i < model.nodes.size(); ++i) {
        out[i] = local[i];
        // As deep as there are nodes at most (a broken file's circle).
        auto up = i < model.parents.size() ? model.parents[i] : -1;
        for (std::size_t steps = 0; up >= 0 && static_cast<std::size_t>(up) < model.nodes.size() && static_cast<std::size_t>(up) != i && steps < 256; ++steps) {
            out[i] = local[static_cast<std::size_t>(up)] * out[i];
            up = static_cast<std::size_t>(up) < model.parents.size() ? model.parents[static_cast<std::size_t>(up)] : -1;
        }
    }
    return out;
}

[[nodiscard]] std::uint8_t nearest_level(const Model& model) {
    std::uint8_t level = 255;
    for (const auto& draw : model.draws) level = (std::min)(level, draw.level);
    return level;
}

[[nodiscard]] Vec3 point(const detail::Affine& a, const float (&p)[3]) {
    const auto q = a * std::array<double, 3>{p[0], p[1], p[2]};
    return {static_cast<float>(q[0]), static_cast<float>(q[1]), static_cast<float>(q[2])};
}

// Each triangle of the nearest level: `use(draw, its three vertices, where they stand)`.
template <class Use>
void triangles(const Model& model, Use&& use) {
    const auto stand = standing(model);
    const detail::Affine none;
    const auto level = nearest_level(model);
    for (const auto& draw : model.draws) {
        if (draw.level != level) continue;
        const auto& at = draw.node >= 0 && static_cast<std::size_t>(draw.node) < stand.size() ? stand[static_cast<std::size_t>(draw.node)] : none;
        const auto end = (std::min<std::size_t>)(std::size_t{draw.first_index} + draw.index_count, model.indices.size());
        for (std::size_t k = draw.first_index; k + 2 < end; k += 3) {
            const Vertex* corners[3]{};
            bool good = true;
            for (std::size_t j = 0; j < 3; ++j) {
                const auto index = model.indices[k + j];
                if (index >= model.vertices.size()) good = false;
                else corners[j] = &model.vertices[index];
            }
            if (good) use(draw, corners, at);
        }
    }
}

} // namespace

PreviewMap preview_map(std::uint32_t width, std::uint32_t height, const std::vector<std::uint8_t>& rgba, const std::uint32_t largest) {
    if (width == 0 || height == 0 || largest == 0 || rgba.size() < std::size_t{width} * height * 4) return {};
    std::vector<std::uint8_t> pixels(rgba.begin(), rgba.begin() + static_cast<std::ptrdiff_t>(std::size_t{width} * height * 4));
    while ((std::max)(width, height) > largest) {
        const auto w = (std::max)(1u, width / 2), h = (std::max)(1u, height / 2);
        std::vector<std::uint8_t> half(std::size_t{w} * h * 4);
        for (std::uint32_t y = 0; y < h; ++y)
            for (std::uint32_t x = 0; x < w; ++x)
                for (std::size_t c = 0; c < 4; ++c) {
                    unsigned sum = 0;
                    for (std::uint32_t k = 0; k < 4; ++k) {
                        const auto sx = (std::min)(width - 1, x * 2 + (k & 1)), sy = (std::min)(height - 1, y * 2 + (k >> 1));
                        sum += pixels[(std::size_t{sy} * width + sx) * 4 + c];
                    }
                    half[(std::size_t{y} * w + x) * 4 + c] = static_cast<std::uint8_t>((sum + 2) / 4);
                }
        pixels = std::move(half);
        width = w;
        height = h;
    }
    return {.width = width, .height = height, .pixels = std::make_shared<const std::vector<std::uint8_t>>(std::move(pixels))};
}

PreviewMaterial preview_material(const formats::MaterialPatch& material, const std::function<PreviewMap(const formats::MaterialMap& map)>& load) {
    PreviewMaterial out;
    const auto whole = formats::whole_material(material);
    out.values = formats::resolve_material({}, std::span(&whole, 1));
    out.own_picture = !whole.base_color;
    const auto map = [&](const std::optional<formats::MaterialMap>& from) { return from && !from->path.empty() && load ? load(*from) : PreviewMap{}; };
    out.base = map(whole.base_color);
    out.orm = map(whole.orm);
    out.ao = map(whole.ao_map);
    out.roughness = map(whole.roughness_map);
    out.metallic = map(whole.metallic_map);
    out.normal = map(whole.normal);
    out.emissive = map(whole.emissive);
    out.height = map(whole.height);
    // A glow whose map does not read: none, as in the game.
    if (whole.emissive && !out.emissive) out.values.emissive_factor = {0.0f, 0.0f, 0.0f};
    return out;
}

std::vector<std::uint8_t> material_ball(const PreviewMaterial& material, const std::uint32_t size) {
    std::vector<std::uint8_t> out(std::size_t{size} * size * 4, 0);
    if (size == 0) return out;
    const float middle = static_cast<float>(size) * 0.5f, radius = middle * 0.94f;
    for (std::uint32_t y = 0; y < size; ++y)
        for (std::uint32_t x = 0; x < size; ++x) {
            float px = (static_cast<float>(x) + 0.5f - middle) / radius, py = (middle - static_cast<float>(y) - 0.5f) / radius;
            const float away = std::sqrt(px * px + py * py);
            const float covered = std::clamp((1.0f - away) * radius + 0.5f, 0.0f, 1.0f);
            if (covered <= 0.0f) continue;
            if (away > 0.998f) {
                px *= 0.998f / away;
                py *= 0.998f / away;
            }
            const Vec3 n{px, py, std::sqrt((std::max)(0.0f, 1.0f - px * px - py * py))};
            // The picture round it twice, from pole to pole: once on the side seen.
            const float u = std::atan2(n.x, n.z) / pi + 0.5f, w = std::acos(std::clamp(n.y, -1.0f, 1.0f)) / pi;
            const Vec3 east = normalized({n.z, 0.0f, -n.x}, {1.0f, 0.0f, 0.0f});
            const auto lit = shade(material, &material.base, n, {0.0f, 0.0f, 1.0f}, east, cross(n, east), u, w);
            auto* p = out.data() + (std::size_t{y} * size + x) * 4;
            p[0] = to_byte(lit.colour.x);
            p[1] = to_byte(lit.colour.y);
            p[2] = to_byte(lit.colour.z);
            p[3] = to_byte(lit.alpha * covered);
        }
    return out;
}

std::optional<std::uint32_t> part_under(const Model& model, const std::array<float, 3>& from, const std::array<float, 3>& direction) {
    const Vec3 origin{from[0], from[1], from[2]}, ray{direction[0], direction[1], direction[2]};
    float nearest = std::numeric_limits<float>::infinity();
    std::optional<std::uint32_t> part;
    triangles(model, [&](const Draw& draw, const Vertex* const (&corners)[3], const detail::Affine& at) {
        const auto a = point(at, corners[0]->position), b = point(at, corners[1]->position) - a, c = point(at, corners[2]->position) - a;
        const auto p = cross(ray, c);
        const float d = dot(b, p);
        if (!(std::abs(d) > 1e-12f)) return;
        const auto o = origin - a;
        const float u = dot(o, p) / d;
        if (!(u >= 0.0f && u <= 1.0f)) return;
        const auto q = cross(o, b);
        const float w = dot(ray, q) / d;
        if (!(w >= 0.0f && u + w <= 1.0f)) return;
        const float t = dot(c, q) / d;
        if (t > 0.0f && t < nearest) {
            nearest = t;
            part = draw.material;
        }
    });
    return part;
}

PartPicture part_picture(const Model& model, const std::span<const std::uint32_t> parts, const PreviewMaterial& material,
                         const std::span<const PreviewMap> own, const PartView& view, const std::array<std::uint8_t, 3>& outline) {
    PartPicture out;
    if (view.width == 0 || view.height == 0 || parts.empty()) return out;
    const auto wide = static_cast<float>(view.width), high = static_cast<float>(view.height);
    struct Corner {
        float x = 0, y = 0, near_by = 0; // the picture's pixel, 1 / w
        Vec3 place, normal;              // the model's space
        float u = 0, w = 0;
    };
    struct Triangle {
        std::array<Corner, 3> corners;
        std::uint32_t part = 0;
        bool chosen = false;
    };
    std::vector<Triangle> drawn;
    float low_x = wide, low_y = high, high_x = 0.0f, high_y = 0.0f; // of the chosen parts
    const auto chosen = [&](const std::uint32_t part) { return std::find(parts.begin(), parts.end(), part) != parts.end(); };
    const auto& c = view.clip;
    triangles(model, [&](const Draw& draw, const Vertex* const (&corners)[3], const detail::Affine& at) {
        Triangle t{.part = draw.material, .chosen = chosen(draw.material)};
        for (std::size_t j = 0; j < 3; ++j) {
            auto& corner = t.corners[j];
            const auto p = point(at, corners[j]->position);
            const float w = c[3] * p.x + c[7] * p.y + c[11] * p.z + c[15];
            if (!(w > 0.05f)) return; // at the eye or behind it
            corner.near_by = 1.0f / w;
            corner.x = ((c[0] * p.x + c[4] * p.y + c[8] * p.z + c[12]) * corner.near_by * 0.5f + 0.5f) * wide;
            corner.y = (0.5f - (c[1] * p.x + c[5] * p.y + c[9] * p.z + c[13]) * corner.near_by * 0.5f) * high;
            if (!std::isfinite(corner.x) || !std::isfinite(corner.y)) return;
            corner.place = p;
            const auto turn = detail::cofactors(at);
            const auto& n = corners[j]->normal;
            corner.normal = normalized({static_cast<float>(turn.m[0][0] * n[0] + turn.m[0][1] * n[1] + turn.m[0][2] * n[2]),
                                        static_cast<float>(turn.m[1][0] * n[0] + turn.m[1][1] * n[1] + turn.m[1][2] * n[2]),
                                        static_cast<float>(turn.m[2][0] * n[0] + turn.m[2][1] * n[1] + turn.m[2][2] * n[2])});
            corner.u = corners[j]->uv[0];
            corner.w = corners[j]->uv[1];
        }
        if (t.chosen)
            for (const auto& corner : t.corners) {
                low_x = (std::min)(low_x, corner.x);
                low_y = (std::min)(low_y, corner.y);
                high_x = (std::max)(high_x, corner.x);
                high_y = (std::max)(high_y, corner.y);
            }
        drawn.push_back(t);
    });
    // The picture's piece they are in, and room for the outline.
    constexpr int edge = 2;
    const auto within = [](const float at, const float end) { return static_cast<int>(std::clamp(at, 0.0f, end)); };
    const int x0 = within(std::floor(low_x) - edge, wide), x1 = within(std::ceil(high_x) + edge, wide);
    const int y0 = within(std::floor(low_y) - edge, high), y1 = within(std::ceil(high_y) + edge, high);
    if (x1 <= x0 || y1 <= y0) return out;
    out.x = static_cast<std::uint32_t>(x0);
    out.y = static_cast<std::uint32_t>(y0);
    out.width = static_cast<std::uint32_t>(x1 - x0);
    out.height = static_cast<std::uint32_t>(y1 - y0);
    const auto pixels = std::size_t{out.width} * out.height;
    std::vector<float> depth(pixels, 0.0f); // 1 / w of what is nearest
    std::vector<std::uint32_t> front(pixels, 0xffffffffu);
    for (std::uint32_t i = 0; i < drawn.size(); ++i) {
        const auto& t = drawn[i].corners;
        const float area = (t[1].x - t[0].x) * (t[2].y - t[0].y) - (t[1].y - t[0].y) * (t[2].x - t[0].x);
        if (!(std::abs(area) > 1e-6f)) continue;
        const auto [left, right] = std::minmax({t[0].x, t[1].x, t[2].x});
        const auto [top, bottom] = std::minmax({t[0].y, t[1].y, t[2].y});
        const int tx0 = (std::max)(x0, within(left, wide)), tx1 = (std::min)(x1 - 1, within(right, wide));
        const int ty0 = (std::max)(y0, within(top, high)), ty1 = (std::min)(y1 - 1, within(bottom, high));
        for (int y = ty0; y <= ty1; ++y)
            for (int x = tx0; x <= tx1; ++x) {
                const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                const float w0 = ((t[1].x - px) * (t[2].y - py) - (t[1].y - py) * (t[2].x - px)) / area;
                const float w1 = ((t[2].x - px) * (t[0].y - py) - (t[2].y - py) * (t[0].x - px)) / area;
                const float w2 = 1.0f - w0 - w1;
                if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
                const float near_by = w0 * t[0].near_by + w1 * t[1].near_by + w2 * t[2].near_by;
                const auto at = static_cast<std::size_t>(y - y0) * out.width + static_cast<std::size_t>(x - x0);
                // The chosen one before one lying in the same place.
                if (near_by < depth[at] * (drawn[i].chosen ? 0.9999f : 1.0001f)) continue;
                depth[at] = near_by;
                front[at] = i;
            }
    }
    out.pixels.assign(pixels * 4, 0);
    const auto& studio_axes = view.studio;
    const auto turned = [&](const Vec3 d) {
        return Vec3{studio_axes[0] * d.x + studio_axes[3] * d.y + studio_axes[6] * d.z, studio_axes[1] * d.x + studio_axes[4] * d.y + studio_axes[7] * d.z,
                    studio_axes[2] * d.x + studio_axes[5] * d.y + studio_axes[8] * d.z};
    };
    const Vec3 eye{view.eye[0], view.eye[1], view.eye[2]};
    const auto picture_of = [&](const std::uint32_t part) { return !material.own_picture ? &material.base : part < own.size() ? &own[part] : nullptr; };
    const auto ours = [&](const int x, const int y) {
        if (x < 0 || y < 0 || x >= static_cast<int>(out.width) || y >= static_cast<int>(out.height)) return false;
        const auto i = front[static_cast<std::size_t>(y) * out.width + static_cast<std::size_t>(x)];
        return i != 0xffffffffu && drawn[i].chosen;
    };
    for (std::uint32_t y = 0; y < out.height; ++y)
        for (std::uint32_t x = 0; x < out.width; ++x) {
            const auto at = std::size_t{y} * out.width + x;
            auto* p = out.pixels.data() + at * 4;
            if (!ours(static_cast<int>(x), static_cast<int>(y))) {
                // Beside the part: its outline, softer farther off.
                float nearest = 9.0f;
                for (int dy = -edge; dy <= edge; ++dy)
                    for (int dx = -edge; dx <= edge; ++dx)
                        if (ours(static_cast<int>(x) + dx, static_cast<int>(y) + dy)) nearest = (std::min)(nearest, std::sqrt(static_cast<float>(dx * dx + dy * dy)));
                if (nearest < 9.0f) {
                    p[0] = outline[0], p[1] = outline[1], p[2] = outline[2];
                    p[3] = to_byte(std::clamp(2.2f - nearest, 0.0f, 1.0f));
                }
                continue;
            }
            const auto& t = drawn[front[at]].corners;
            const float area = (t[1].x - t[0].x) * (t[2].y - t[0].y) - (t[1].y - t[0].y) * (t[2].x - t[0].x);
            const float px = static_cast<float>(x) + static_cast<float>(x0) + 0.5f, py = static_cast<float>(y) + static_cast<float>(y0) + 0.5f;
            float w0 = ((t[1].x - px) * (t[2].y - py) - (t[1].y - py) * (t[2].x - px)) / area;
            float w1 = ((t[2].x - px) * (t[0].y - py) - (t[2].y - py) * (t[0].x - px)) / area;
            float w2 = 1.0f - w0 - w1;
            // On the surface itself, not on the picture (perspective).
            w0 *= t[0].near_by, w1 *= t[1].near_by, w2 *= t[2].near_by;
            const float sum = 1.0f / (std::max)(w0 + w1 + w2, 1e-12f);
            w0 *= sum, w1 *= sum, w2 *= sum;
            const auto place = t[0].place * w0 + t[1].place * w1 + t[2].place * w2;
            const auto v = normalized(turned(eye - place));
            auto n = normalized(turned(t[0].normal * w0 + t[1].normal * w1 + t[2].normal * w2));
            if (dot(n, v) < 0.0f) n = n * -1.0f;
            // Along the picture's u and up it, from the corners'.
            const auto e1 = t[1].place - t[0].place, e2 = t[2].place - t[0].place;
            const float u1 = t[1].u - t[0].u, v1 = t[1].w - t[0].w, u2 = t[2].u - t[0].u, v2 = t[2].w - t[0].w;
            const float whole = u1 * v2 - u2 * v1;
            Vec3 east{1.0f, 0.0f, 0.0f}, north{0.0f, 1.0f, 0.0f};
            if (std::abs(whole) > 1e-12f) {
                east = turned((e1 * v2 - e2 * v1) * (1.0f / whole));
                north = turned((e2 * u1 - e1 * u2) * (-1.0f / whole));
            }
            east = normalized(east - n * dot(east, n), {1.0f, 0.0f, 0.0f});
            north = normalized(north - n * dot(north, n), {0.0f, 1.0f, 0.0f});
            const auto lit = shade(material, picture_of(drawn[front[at]].part), n, v, east, north, t[0].u * w0 + t[1].u * w1 + t[2].u * w2, t[0].w * w0 + t[1].w * w1 + t[2].w * w2);
            p[0] = to_byte(lit.colour.x);
            p[1] = to_byte(lit.colour.y);
            p[2] = to_byte(lit.colour.z);
            p[3] = to_byte(lit.alpha);
        }
    return out;
}

} // namespace openrts::assets
