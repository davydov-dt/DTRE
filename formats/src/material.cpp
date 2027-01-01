// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/material.hpp>

#include <algorithm>
#include <cmath>
#include <sstream>

#include <openrts/core/json5.hpp>
#include <openrts/core/json5_edit.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/formats/shape_override.hpp>

namespace openrts::formats {

namespace json5 = core::json5;

const char* layout_name(const OrmLayout layout) noexcept {
    switch (layout) {
    case OrmLayout::orm: return "orm";
    case OrmLayout::mrao: return "mrao";
    case OrmLayout::hdrp_mask: return "hdrp_mask";
    }
    return "orm";
}

const char* normal_y_name(const NormalY y) noexcept {
    return y == NormalY::down ? "down" : "up";
}

const char* layer_name(const MaterialLayer layer) noexcept {
    switch (layer) {
    case MaterialLayer::rts: return "RTS";
    case MaterialLayer::texture: return "texture";
    case MaterialLayer::texture_variant: return "texture variant";
    case MaterialLayer::shape: return "shape";
    case MaterialLayer::inspector: return "inspector";
    case MaterialLayer::model: return "model";
    }
    return "RTS";
}

bool MaterialPatch::empty() const noexcept {
    return *this == MaterialPatch{};
}

void MaterialPatch::merge(const MaterialPatch& over) {
    const auto take = [](auto& field, const auto& value) {
        if (value) field = value;
    };
    take(base_color_factor, over.base_color_factor);
    take(base_color, over.base_color);
    if (over.orm) {
        orm = over.orm;
        layout = over.layout ? over.layout : std::optional<OrmLayout>(OrmLayout::orm);
        // The new packed map says all three; single maps below it go.
        if (!over.ao_map) ao_map.reset();
        if (!over.roughness_map) roughness_map.reset();
        if (!over.metallic_map) metallic_map.reset();
    } else {
        take(layout, over.layout);
    }
    take(ao_map, over.ao_map);
    take(roughness_map, over.roughness_map);
    take(metallic_map, over.metallic_map);
    take(roughness, over.roughness);
    take(metallic, over.metallic);
    take(reflectance, over.reflectance);
    take(specular, over.specular);
    take(ao_strength, over.ao_strength);
    if (over.normal) {
        normal = over.normal;
        normal_y = over.normal_y ? over.normal_y : std::optional<NormalY>(NormalY::up);
    } else {
        take(normal_y, over.normal_y);
    }
    take(normal_strength, over.normal_strength);
    take(emissive, over.emissive);
    take(emissive_factor, over.emissive_factor);
    take(emissive_strength, over.emissive_strength);
    take(height, over.height);
    take(height_scale, over.height_scale);
    take(height_reference, over.height_reference);
    take(snow, over.snow);
    take(mask, over.mask);
    take(layers, over.layers);
    take(alpha_mode, over.alpha_mode);
    take(alpha_cutoff, over.alpha_cutoff);
    take(shadow_mode, over.shadow_mode);
    take(shadow_transmission, over.shadow_transmission);
    take(double_sided, over.double_sided);
    take(wet, over.wet);
}

Material resolve_material(const Material& rts, const std::span<const MaterialPatch> layers) {
    MaterialPatch merged;
    for (const auto& layer : layers) merged.merge(layer);
    Material m = rts;
    if (merged.base_color_factor) m.base_color_factor = *merged.base_color_factor;
    if (merged.base_color) m.base_color = merged.base_color;
    if (merged.orm) m.orm = merged.orm;
    if (merged.layout) m.layout = *merged.layout;
    if (merged.ao_map) m.ao_map = merged.ao_map;
    if (merged.roughness_map) m.roughness_map = merged.roughness_map;
    if (merged.metallic_map) m.metallic_map = merged.metallic_map;
    // A map makes the number its factor (glTF): RTS's numbers give way to 1.
    const bool roughness_map = m.orm || m.roughness_map;
    const bool metallic_map = m.orm || m.metallic_map;
    m.roughness = merged.roughness ? *merged.roughness : (roughness_map ? 1.0f : rts.roughness);
    m.metallic = merged.metallic ? *merged.metallic : (metallic_map ? 1.0f : rts.metallic);
    m.specular = merged.specular ? *merged.specular : (roughness_map || metallic_map ? 1.0f : rts.specular);
    if (merged.reflectance) m.reflectance = *merged.reflectance;
    if (merged.ao_strength) m.ao_strength = *merged.ao_strength;
    if (merged.normal) m.normal = merged.normal;
    if (merged.normal_y) m.normal_y = *merged.normal_y;
    if (merged.normal_strength) m.normal_strength = *merged.normal_strength;
    if (merged.emissive) m.emissive = merged.emissive;
    if (merged.emissive_factor) {
        m.emissive_factor = *merged.emissive_factor;
    } else if (m.emissive) {
        m.emissive_factor = {1.0f, 1.0f, 1.0f};
    }
    if (merged.emissive_strength) m.emissive_strength = *merged.emissive_strength;
    if (merged.height) m.height = merged.height;
    if (merged.height_scale) m.height_scale = *merged.height_scale;
    if (merged.height_reference) m.height_reference = *merged.height_reference;
    if (merged.snow) m.snow = merged.snow;
    if (merged.mask) m.mask = merged.mask;
    if (merged.layers) m.layers = *merged.layers;
    m.wet = merged.wet;
    m.alpha_mode = merged.alpha_mode;
    m.alpha_cutoff = merged.alpha_cutoff;
    if (merged.shadow_mode) m.shadow_mode = *merged.shadow_mode;
    if (merged.shadow_transmission) m.shadow_transmission = *merged.shadow_transmission;
    return m;
}

DrawnAlpha drawn_alpha(const Material* own, const DrawnAlpha& rts) noexcept {
    if (!own || !own->alpha_mode) return rts;
    switch (*own->alpha_mode) {
    case AlphaMode::opaque: return {};
    case AlphaMode::mask: return {.alpha_test = true};
    case AlphaMode::blend: return {.blend = true, .depth_write = rts.depth_write};
    }
    return rts;
}

ShadowCaster shadow_caster(const Material* own, const bool alpha_test, const bool blended, const std::uint8_t max_alpha) {
    using Kind = ShadowCaster::Kind;
    ShadowCaster c;
    c.cutoff = own && own->alpha_cutoff ? *own->alpha_cutoff : alpha_test ? 0.3f : blended ? 0.9f : 0.5f;
    const auto mode = own ? own->shadow_mode : ShadowMode::automatic;
    if (mode == ShadowMode::none) c.kind = Kind::none;
    else if (mode == ShadowMode::opaque) c.kind = Kind::solid;
    else if (mode == ShadowMode::mask) c.kind = Kind::mask;
    else if (mode == ShadowMode::transmission) c.kind = Kind::transmission;
    else if (own && own->alpha_mode == AlphaMode::opaque) c.kind = Kind::solid;
    else if (own && own->alpha_mode == AlphaMode::mask) c.kind = Kind::mask;
    else if (!alpha_test && !blended) c.kind = Kind::solid;
    else if (max_alpha < 230) c.kind = Kind::none;
    else c.kind = Kind::mask;
    if (c.kind == Kind::transmission) c.transmission = own->shadow_transmission;
    return c;
}

std::uint8_t cutoff_byte(const float cutoff) noexcept {
    const float at = std::clamp(cutoff, 0.0f, 1.0f) * 255.0f + 1e-3f;
    return static_cast<std::uint8_t>(std::clamp(std::floor(at), 0.0f, 255.0f));
}

namespace {

// Points spread over each of the triangles (`uvs`: 6 a triangle) by the R2
// sequence (a square's points folded into the triangle), not a grid: a
// grid's points fall on the same texel of every repeat of a texture
// stretched over the triangle. 10 on a triangle a few texels long, up to 528
// on one stretched over the texture repeated (a rail's, 0.49 to 0.80 from 10
// points of a grid), a point every 4 texels or so along its longest side.
// `at(u, v)` each point, the UVs wrapped as the sampler repeats them;
// `done()` after each triangle.
template <class At, class Done>
void spread_points(const std::span<const float> uvs, const std::uint32_t width, const std::uint32_t height, At&& at, Done&& done) {
    // The sequence folded into the triangle: the same for every one of them.
    static const auto spread = [] {
        std::array<std::array<float, 2>, 32 * 33 / 2> made{};
        for (std::size_t k = 0; k < made.size(); ++k) {
            float a = 0.5f + 0.7548776662f * static_cast<float>(k);
            float b = 0.5f + 0.5698402910f * static_cast<float>(k);
            a -= std::floor(a);
            b -= std::floor(b);
            if (a + b > 1.0f) {
                a = 1.0f - a;
                b = 1.0f - b;
            }
            made[k] = {a, b};
        }
        return made;
    }();
    for (std::size_t t = 0; t + 6 <= uvs.size(); t += 6) {
        const auto corner = uvs.subspan(t, 6);
        if (!std::all_of(corner.begin(), corner.end(), [](const float x) { return std::isfinite(x); })) continue;
        const float texels = (std::max)({std::abs(corner[2] - corner[0]) * static_cast<float>(width),
                                         std::abs(corner[4] - corner[0]) * static_cast<float>(width),
                                         std::abs(corner[4] - corner[2]) * static_cast<float>(width),
                                         std::abs(corner[3] - corner[1]) * static_cast<float>(height),
                                         std::abs(corner[5] - corner[1]) * static_cast<float>(height),
                                         std::abs(corner[5] - corner[3]) * static_cast<float>(height)});
        const int steps = static_cast<int>(std::clamp(std::ceil(texels / 4.0f), 4.0f, 32.0f));
        const int points = steps * (steps + 1) / 2;
        for (int k = 0; k < points; ++k) {
            const auto [a, b] = spread[static_cast<std::size_t>(k)];
            float u = corner[0] + a * (corner[2] - corner[0]) + b * (corner[4] - corner[0]);
            float v = corner[1] + a * (corner[3] - corner[1]) + b * (corner[5] - corner[1]);
            u -= std::floor(u);
            v -= std::floor(v);
            at(u, v);
        }
        done();
    }
}

// The alpha at (u, v) (wrapped) of a level of w x h texels of 4 bytes: its
// nearest texel.
[[nodiscard]] std::uint8_t alpha_at(const std::span<const std::uint8_t> rgba, const std::uint32_t w, const std::uint32_t h, const float u,
                                    const float v) {
    const auto x = (std::min)(static_cast<std::uint32_t>(u * static_cast<float>(w)), w - 1);
    const auto y = (std::min)(static_cast<std::uint32_t>(v * static_cast<float>(h)), h - 1);
    return rgba[(static_cast<std::size_t>(y) * w + x) * 4 + 3];
}

} // namespace

float kept_inside(const std::span<const float> uvs, const std::uint32_t width, const std::uint32_t height,
                  const std::span<const std::uint8_t> rgba, const std::uint8_t cutoff) {
    if (width == 0 || height == 0 || rgba.size() < static_cast<std::size_t>(width) * height * 4) return 1.0f;
    double sum = 0.0;
    std::size_t triangles = 0;
    int kept = 0, points = 0;
    spread_points(
        uvs, width, height,
        [&](const float u, const float v) {
            if (alpha_passes(alpha_at(rgba, width, height, u, v), cutoff)) ++kept;
            ++points;
        },
        [&] {
            sum += static_cast<double>(kept) / static_cast<double>(points);
            ++triangles;
            kept = points = 0;
        });
    return triangles > 0 ? static_cast<float>(sum / static_cast<double>(triangles)) : 1.0f;
}

bool shows_through(const std::span<const float> uv, const std::uint32_t width, const std::uint32_t height,
                   const std::span<const std::uint8_t> rgba, const std::uint8_t cutoff) {
    if (width == 0 || height == 0 || rgba.size() < static_cast<std::size_t>(width) * height * 4) return true;
    bool clear = false, seen = false;
    spread_points(
        uv.first((std::min)(uv.size(), std::size_t{6})), width, height,
        [&](const float u, const float v) {
            seen = true;
            if (!clear && !alpha_passes(alpha_at(rgba, width, height, u, v), cutoff)) clear = true;
        },
        [] {});
    return clear || !seen;
}

std::array<std::uint8_t, 8> mip_cut_factors(const std::span<const float> uvs, const std::uint32_t width, const std::uint32_t height,
                                            const std::span<const std::uint8_t> rgba,
                                            const std::span<const std::vector<std::uint8_t>> mips, const std::uint8_t cutoff) {
    std::array<std::uint8_t, 8> factors;
    factors.fill(255);
    const auto texels = static_cast<std::size_t>(width) * height;
    if (width == 0 || height == 0 || rgba.size() < texels * 4) return factors;
    // The levels there are, with their sizes.
    struct Level {
        std::span<const std::uint8_t> rgba;
        std::uint32_t width, height;
    };
    std::vector<Level> levels;
    for (std::size_t k = 0; k < mips.size() && k < factors.size(); ++k) {
        const auto w = (std::max)(width >> (k + 1), 1u);
        const auto h = (std::max)(height >> (k + 1), 1u);
        if (mips[k].size() < static_cast<std::size_t>(w) * h * 4) break;
        levels.push_back({mips[k], w, h});
    }
    if (levels.empty()) return factors;
    // The texels under the triangles (their middles inside one, the UVs
    // wrapped as the sampler repeats them; a triangle over the whole
    // texture or more marks it all): every one, not points spread over
    // them, a key's symbol two texels wide on a panel of large triangles
    // (the ЭП20's БЛОК keys) counted as much as any.
    std::vector<std::uint8_t> under(texels, 0);
    // So many texels tested at most (sixteen times the texture's): a model
    // of many large triangles over the same texels left as it is.
    std::uint64_t budget = 16 * static_cast<std::uint64_t>(texels) + 65536;
    for (std::size_t t = 0; t + 6 <= uvs.size(); t += 6) {
        const auto c = uvs.subspan(t, 6);
        if (!std::all_of(c.begin(), c.end(), [](const float x) { return std::isfinite(x); })) continue;
        const double x0 = c[0] * width, y0 = c[1] * height, x1 = c[2] * width, y1 = c[3] * height, x2 = c[4] * width, y2 = c[5] * height;
        const double low_x = std::floor((std::min)({x0, x1, x2})), high_x = std::ceil((std::max)({x0, x1, x2}));
        const double low_y = std::floor((std::min)({y0, y1, y2})), high_y = std::ceil((std::max)({y0, y1, y2}));
        if (high_x - low_x >= width && high_y - low_y >= height) {
            std::fill(under.begin(), under.end(), std::uint8_t{1});
            break;
        }
        const double area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
        if (area == 0.0) continue;
        // At most one repeat each way (its texels the same after that).
        const auto span_x = static_cast<std::int64_t>((std::min)(high_x - low_x, static_cast<double>(width)));
        const auto span_y = static_cast<std::int64_t>((std::min)(high_y - low_y, static_cast<double>(height)));
        const auto tests = static_cast<std::uint64_t>(span_x) * static_cast<std::uint64_t>(span_y);
        if (tests > budget) return factors;
        budget -= tests;
        for (std::int64_t j = 0; j < span_y; ++j) {
            const double py = low_y + static_cast<double>(j) + 0.5;
            for (std::int64_t i = 0; i < span_x; ++i) {
                const double px = low_x + static_cast<double>(i) + 0.5;
                const double a = ((x1 - px) * (y2 - py) - (x2 - px) * (y1 - py)) / area;
                const double b = ((x2 - px) * (y0 - py) - (x0 - px) * (y2 - py)) / area;
                if (a < 0.0 || b < 0.0 || a + b > 1.0) continue;
                const auto x = static_cast<std::uint32_t>(((static_cast<std::int64_t>(low_x) + i) % width + width) % width);
                const auto y = static_cast<std::uint32_t>(((static_cast<std::int64_t>(low_y) + j) % height + height) % height);
                under[static_cast<std::size_t>(y) * width + x] = 1;
            }
        }
    }
    std::uint64_t count = 0, passing = 0;
    for (std::size_t i = 0; i < texels; ++i) {
        if (!under[i]) continue;
        ++count;
        if (alpha_passes(rgba[i * 4 + 3], cutoff)) ++passing;
    }
    const std::uint64_t cut_away = count - passing;
    if (count == 0 || cut_away == 0) return factors;
    // Each level: its texels with one under a triangle (a level's texel the
    // four of the level above), their alphas counted.
    std::vector<std::uint8_t> above = std::move(under);
    std::uint32_t above_w = width, above_h = height;
    for (std::size_t k = 0; k < levels.size(); ++k) {
        const auto& level = levels[k];
        std::vector<std::uint8_t> here(static_cast<std::size_t>(level.width) * level.height, 0);
        for (std::uint32_t y = 0; y < above_h; ++y) {
            for (std::uint32_t x = 0; x < above_w; ++x) {
                if (above[static_cast<std::size_t>(y) * above_w + x])
                    here[static_cast<std::size_t>((std::min)(y / 2, level.height - 1)) * level.width + (std::min)(x / 2, level.width - 1)] = 1;
            }
        }
        std::array<std::uint64_t, 256> alphas{};
        std::uint64_t level_count = 0;
        for (std::size_t i = 0; i < here.size(); ++i) {
            if (!here[i]) continue;
            ++alphas[level.rgba[i * 4 + 3]];
            ++level_count;
        }
        above = std::move(here);
        above_w = level.width;
        above_h = level.height;
        if (level_count == 0) continue;
        // As many passing as at the full size, as a share of the level's.
        const double wanted = static_cast<double>(passing) / static_cast<double>(count) * static_cast<double>(level_count);
        const double cut_here = static_cast<double>(cut_away) / static_cast<double>(count) * static_cast<double>(level_count);
        std::uint64_t now = 0;
        for (unsigned a = cutoff + 1u; a < 256u; ++a) now += alphas[a];
        if (static_cast<double>(now) - wanted < (std::max)(0.05 * cut_here, 0.5)) continue;
        // The lowest alphas passing dropped until as many pass as wanted:
        // the last alpha dropped, the one nearer that count.
        const double drop = static_cast<double>(now) - wanted;
        double dropped = 0.0;
        unsigned last = cutoff;
        for (unsigned a = cutoff + 1u; a < 256u; ++a) {
            const double with = dropped + static_cast<double>(alphas[a]);
            if (with >= drop) {
                if (with - drop <= drop - dropped) last = a;
                break;
            }
            dropped = with;
            last = a;
        }
        if (last <= cutoff) continue;
        // alpha x factor over the cut-off from just over `last` on.
        const double factor = (static_cast<double>(cutoff) + 0.5) / (static_cast<double>(last) + 0.5);
        factors[k] = static_cast<std::uint8_t>(std::clamp(std::lround(factor * 255.0), 64L, 254L));
    }
    return factors;
}

namespace {

[[nodiscard]] std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

[[nodiscard]] bool same(const std::string_view a, const std::string_view b) {
    return a.size() == b.size() && lower(a) == lower(b);
}

// The fields of a material, read from an object's members; anything else is
// left to the caller (`rest`).
class PatchReader {
public:
    PatchReader(const std::string_view file, std::vector<std::string>& warnings, const bool shared) : file_(file), warnings_(warnings), shared_(shared) {}

    // Whether `key` is a material field (read into `patch`, or warned about).
    bool read(const std::string& key, const json5::Value& value, MaterialPatch& patch) {
        if (key == "base_color_factor") {
            patch.base_color_factor = colour<4>(key, value, 0.0f, 1.0f, true);
        } else if (key == "base_color" && value.is_null()) {
            if (shared_) patch.base_color = MaterialMap{};
            else warn(value, "base_color: null (no picture) is for a project's shared material: left out");
        } else if (key == "base_color") {
            patch.base_color = map(key, value);
            if (patch.base_color && patch.base_color->uv != 0) {
                warn(value, "base_color: the base colour is always read by the first UV set (the cut-outs, the shadows and RTS read it so)");
                patch.base_color->uv = 0;
            }
        } else if (key == "orm") {
            patch.orm = map(key, value);
        } else if (key == "layout") {
            if (const auto text = word(key, value, {"orm", "mrao", "hdrp_mask", "hdrp-mask"})) {
                patch.layout = *text == "orm" ? OrmLayout::orm : *text == "mrao" ? OrmLayout::mrao : OrmLayout::hdrp_mask;
            }
        } else if (key == "ao_map" || key == "ao") {
            patch.ao_map = map(key, value);
        } else if (key == "roughness_map") {
            patch.roughness_map = map(key, value);
        } else if (key == "metallic_map") {
            patch.metallic_map = map(key, value);
        } else if (key == "roughness") {
            patch.roughness = number(key, value, 0.0f, 1.0f);
        } else if (key == "metallic") {
            patch.metallic = number(key, value, 0.0f, 1.0f);
        } else if (key == "reflectance") {
            patch.reflectance = number(key, value, 0.0f, 1.0f);
        } else if (key == "specular") {
            patch.specular = number(key, value, 0.0f, 1.0f);
        } else if (key == "ao_strength") {
            patch.ao_strength = number(key, value, 0.0f, 1.0f);
        } else if (key == "normal") {
            patch.normal = map(key, value);
        } else if (key == "normal_y") {
            if (const auto text = word(key, value, {"up", "down"})) patch.normal_y = *text == "down" ? NormalY::down : NormalY::up;
        } else if (key == "normal_strength") {
            patch.normal_strength = number(key, value, 0.0f, 2.0f);
        } else if (key == "emissive") {
            patch.emissive = map(key, value);
        } else if (key == "emissive_factor") {
            if (const auto c = colour<3>(key, value, 0.0f, 1.0f, false)) patch.emissive_factor = std::array<float, 3>{(*c)[0], (*c)[1], (*c)[2]};
        } else if (key == "emissive_strength") {
            patch.emissive_strength = number(key, value, 0.0f, 100.0f);
        } else if (key == "height") {
            patch.height = map(key, value);
        } else if (key == "snow") {
            patch.snow = map(key, value);
        } else if (key == "mask") {
            patch.mask = map(key, value);
        } else if (key == "layers") {
            patch.layers = mask_layers(key, value);
        } else if (key == "height_scale") {
            patch.height_scale = number(key, value, 0.0f, 0.1f);
        } else if (key == "height_reference") {
            patch.height_reference = number(key, value, 0.0f, 1.0f);
        } else if (key == "alpha_mode") {
            if (const auto text = word(key, value, {"opaque", "mask", "blend"}))
                patch.alpha_mode = *text == "opaque" ? AlphaMode::opaque : *text == "mask" ? AlphaMode::mask : AlphaMode::blend;
        } else if (key == "alpha_cutoff") {
            patch.alpha_cutoff = number(key, value, 0.0f, 1.0f);
        } else if (key == "shadow_mode") {
            if (const auto text = word(key, value, {"auto", "opaque", "mask", "none", "transmission"})) {
                patch.shadow_mode = *text == "opaque"     ? ShadowMode::opaque
                    : *text == "mask"                     ? ShadowMode::mask
                    : *text == "transmission"             ? ShadowMode::transmission
                    : *text == "none"                     ? ShadowMode::none
                                                          : ShadowMode::automatic;
            }
        } else if (key == "shadow_transmission") {
            if (const auto c = colour<3>(key, value, 0.0f, 1.0f, false))
                patch.shadow_transmission = std::array<float, 3>{(*c)[0], (*c)[1], (*c)[2]};
        } else if (key == "double_sided") {
            if (value.is_boolean()) {
                patch.double_sided = value.boolean;
                warn(value, "double_sided is read but not applied yet");
            } else {
                warn(value, "double_sided: true or false expected");
            }
        } else if (key == "wet") {
            if (value.is_boolean()) {
                patch.wet = value.boolean;
            } else if (value.is_object()) {
                patch.wet = true;
            } else {
                warn(value, "wet: true, false or { kind: ... } expected");
            }
        } else {
            return false;
        }
        return true;
    }

    // A shape's entry's shared material (`material`), or a warning.
    std::optional<MaterialMap> material(const json5::Value& value) {
        if (!shared_) {
            warn(value, "material: a shared material is for a project (its build writes it out): left out");
            return std::nullopt;
        }
        auto named = map("material", value);
        if (named) named->uv = 0;
        return named;
    }

    void warn(const json5::Value& value, const std::string& what) {
        warnings_.push_back(std::string(file_) + ": " + what + " (" + value.where() + ")");
    }

private:
    std::string_view file_;
    std::vector<std::string>& warnings_;
    bool shared_;

    std::optional<float> number(const std::string& key, const json5::Value& value, const float low, const float high) {
        if (!value.is_number() || !std::isfinite(value.number)) {
            warn(value, key + ": a number expected");
            return std::nullopt;
        }
        if (value.number < low || value.number > high) {
            std::ostringstream text;
            text << key << ": " << value.number << " is out of " << low << ".." << high;
            warn(value, text.str());
            return std::nullopt;
        }
        return static_cast<float>(value.number);
    }

    template <std::size_t n>
    std::optional<std::array<float, 4>> colour(const std::string& key, const json5::Value& value, const float low, const float high,
                                               const bool alpha) {
        if (!value.is_array() || (value.items.size() != n && !(alpha && value.items.size() == 3))) {
            warn(value, key + ": [" + (alpha ? std::string("r, g, b] or [r, g, b, a") : std::string("r, g, b")) + "] expected");
            return std::nullopt;
        }
        std::array<float, 4> out{1.0f, 1.0f, 1.0f, 1.0f};
        for (std::size_t i = 0; i < value.items.size(); ++i) {
            const auto item = number(key, value.items[i], low, high);
            if (!item) return std::nullopt;
            out[i] = *item;
        }
        return out;
    }

    // A file name, or `{ texture: "file", uv: 0 | 1 }` (the UV set it is
    // read by, MaterialMap::uv).
    std::optional<MaterialMap> map(const std::string& key, const json5::Value& value) {
        const json5::Value* name = &value;
        std::uint8_t uv = 0;
        if (value.is_object()) {
            name = nullptr;
            for (const auto& [member, item] : value.members) {
                if (member == "texture") {
                    name = &item;
                } else if (member == "uv") {
                    if (!item.is_number() || (item.number != 0.0 && item.number != 1.0)) {
                        warn(item, key + ".uv: 0 (the first UV set) or 1 (the second) expected");
                        return std::nullopt;
                    }
                    uv = static_cast<std::uint8_t>(item.number);
                } else {
                    warn(item, key + ": \"" + member + "\" is not a map's field (texture, uv)");
                }
            }
            if (!name) {
                warn(value, key + ": { texture: \"file\", uv: 0 or 1 } expected");
                return std::nullopt;
            }
        }
        if (!name->is_string() || name->string.empty()) {
            warn(*name, key + ": a file name expected");
            return std::nullopt;
        }
        const auto& path = name->string;
        if (path.front() == '/' || path.front() == '\\' || path.find(':') != std::string::npos) {
            warn(*name, key + ": \"" + path + "\" must be relative to this file's folder");
            return std::nullopt;
        }
        return MaterialMap{.path = path, .from = std::string(file_), .uv = uv};
    }

    // `layers: [ { channel: "r", colour: [r, g, b], blend: "mix", roughness,
    // metallic, strength, name }, ... ]`, at most max_mask_layers.
    std::optional<std::vector<MaskLayer>> mask_layers(const std::string& key, const json5::Value& value) {
        if (!value.is_array()) {
            warn(value, key + ": [ { channel: \"r\", colour: [r, g, b], strength: 1 }, ... ] expected");
            return std::nullopt;
        }
        std::vector<MaskLayer> out;
        for (const auto& item : value.items) {
            if (!item.is_object()) {
                warn(item, key + ": a layer { channel: \"r\", ... } expected");
                continue;
            }
            if (out.size() == max_mask_layers) {
                warn(item, key + ": four layers at most; the rest are left out");
                break;
            }
            MaskLayer layer;
            bool good = true;
            for (const auto& [member, field] : item.members) {
                const auto name = key + "." + member;
                if (member == "channel") {
                    if (const auto text = word(name, field, {"r", "g", "b", "a"})) {
                        layer.channel = *text == "r" ? MaskChannel::r : *text == "g" ? MaskChannel::g : *text == "b" ? MaskChannel::b : MaskChannel::a;
                    } else {
                        good = false;
                    }
                } else if (member == "colour" || member == "color") {
                    if (const auto c = colour<3>(name, field, 0.0f, 1.0f, false)) layer.colour = std::array<float, 3>{(*c)[0], (*c)[1], (*c)[2]};
                } else if (member == "blend") {
                    if (const auto text = word(name, field, {"mix", "multiply"})) layer.blend = *text == "multiply" ? LayerBlend::multiply : LayerBlend::mix;
                } else if (member == "roughness") {
                    layer.roughness = number(name, field, 0.0f, 1.0f);
                } else if (member == "metallic") {
                    layer.metallic = number(name, field, 0.0f, 1.0f);
                } else if (member == "strength") {
                    if (const auto s = number(name, field, 0.0f, 4.0f)) layer.strength = *s;
                } else if (member == "name") {
                    if (field.is_string()) layer.name = field.string;
                    else warn(field, name + ": a text expected");
                } else {
                    warn(field, key + ": \"" + member + "\" is not a layer's field (channel, colour, blend, roughness, metallic, strength, name)");
                }
            }
            if (!item.find("channel")) {
                warn(item, key + ": a layer without its channel (\"r\", \"g\", \"b\" or \"a\") is left out");
                good = false;
            }
            if (good) out.push_back(std::move(layer));
        }
        return out;
    }

    std::optional<std::string> word(const std::string& key, const json5::Value& value, std::initializer_list<const char*> allowed) {
        if (value.is_string()) {
            for (const char* each : allowed) {
                if (value.string == each) return value.string == "hdrp-mask" ? std::string("hdrp_mask") : value.string;
            }
        }
        std::string list;
        for (const char* each : allowed) list += (list.empty() ? "\"" : ", \"") + std::string(each) + "\"";
        warn(value, key + ": one of " + list + " expected");
        return std::nullopt;
    }
};

// "openrts-material/1" or "openrts-material/1.x"; empty when it fits.
[[nodiscard]] std::string check_format(const json5::Value& root, const std::string_view expected) {
    const auto* format = root.find("format");
    if (!format || !format->is_string()) return "no format (format: \"" + std::string(expected) + "\")";
    const auto& text = format->string;
    if (text == expected || (text.size() > expected.size() && text.compare(0, expected.size(), expected) == 0 && text[expected.size()] == '.'))
        return {};
    return "the format \"" + text + "\" is not \"" + std::string(expected) + "\"";
}

} // namespace

MaterialFile parse_material(const std::string_view text, const std::string_view file, const bool shared) {
    MaterialFile result;
    const auto parsed = json5::parse(text);
    if (!parsed.ok()) {
        result.error = std::string(file) + ": " + parsed.error;
        return result;
    }
    const auto& root = *parsed.value;
    if (!root.is_object()) {
        result.error = std::string(file) + ": an object { ... } expected";
        return result;
    }
    if (auto problem = check_format(root, "openrts-material/1"); !problem.empty()) {
        result.error = std::string(file) + ": " + problem;
        return result;
    }
    PatchReader reader(file, result.warnings, shared);
    for (const auto& [key, value] : root.members) {
        if (key == "format") continue;
        if (!reader.read(key, value, result.patch)) reader.warn(value, "unknown key \"" + key + "\"");
    }
    return result;
}

MaterialPatch whole_material(MaterialPatch patch) {
    const bool metallic_map = patch.orm || patch.metallic_map;
    if (!patch.base_color_factor) patch.base_color_factor = std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f};
    if (!patch.roughness) patch.roughness = 1.0f; // a map's factor, or matt
    if (!patch.metallic) patch.metallic = metallic_map ? 1.0f : 0.0f;
    if (!patch.reflectance) patch.reflectance = 0.04f;
    if (!patch.specular) patch.specular = 1.0f;
    return patch;
}

ShapeMaterialFile parse_shape_material(const std::string_view text, const std::string_view file, const bool shared) {
    ShapeMaterialFile result;
    const auto parsed = json5::parse(text);
    if (!parsed.ok()) {
        result.error = std::string(file) + ": " + parsed.error;
        return result;
    }
    const auto& root = *parsed.value;
    if (!root.is_object()) {
        result.error = std::string(file) + ": an object { ... } expected";
        return result;
    }
    if (auto problem = check_format(root, "openrts-shape-material/1"); !problem.empty()) {
        result.error = std::string(file) + ": " + problem;
        return result;
    }
    PatchReader reader(file, result.warnings, shared);
    for (const auto& [key, value] : root.members) {
        if (key == "format") continue;
        if (key != "primitives") {
            reader.warn(value, "unknown key \"" + key + "\"");
            continue;
        }
        if (!value.is_array()) {
            reader.warn(value, "primitives: a list [ ... ] expected");
            continue;
        }
        for (const auto& item : value.items) {
            if (!item.is_object()) {
                reader.warn(item, "a primitive's entry { match: ..., ... } expected");
                continue;
            }
            ShapeMaterialEntry entry{.line = item.line};
            bool has_match = false;
            for (const auto& [field, field_value] : item.members) {
                if (field == "match") {
                    if (!field_value.is_object()) {
                        reader.warn(field_value, "match: { name, image, matrix, index } expected");
                        continue;
                    }
                    has_match = true;
                    for (const auto& [m, m_value] : field_value.members) {
                        if (m == "all") {
                            if (m_value.is_boolean()) entry.match.all = m_value.boolean;
                            else reader.warn(m_value, "all: true or false expected");
                        } else if (m == "index") {
                            if (m_value.is_number() && m_value.number >= 0 && m_value.number == std::floor(m_value.number))
                                entry.match.index = static_cast<std::uint32_t>(m_value.number);
                            else reader.warn(m_value, "index: a whole number expected");
                        } else if (m == "name" || m == "image" || m == "matrix") {
                            if (!m_value.is_string()) {
                                reader.warn(m_value, m + ": a string expected");
                                continue;
                            }
                            (m == "name" ? entry.match.name : m == "image" ? entry.match.image : entry.match.matrix) = m_value.string;
                        } else {
                            reader.warn(m_value, "unknown key \"" + m + "\" in match");
                        }
                    }
                } else if (field == "all") {
                    if (field_value.is_boolean()) entry.match.all = field_value.boolean;
                    else reader.warn(field_value, "all: true or false expected");
                } else if (field == "material") {
                    entry.material = reader.material(field_value);
                } else if (!reader.read(field, field_value, entry.patch)) {
                    reader.warn(field_value, "unknown key \"" + field + "\"");
                }
            }
            const auto& s = entry.match;
            if (!has_match || (!s.name && !s.image && !s.matrix && !s.index && !s.all)) {
                reader.warn(item, "an entry without match: left out (match: { all: true } is for every primitive)");
                continue;
            }
            result.primitives.push_back(std::move(entry));
        }
    }
    return result;
}

std::vector<std::pair<std::string, std::string>> material_fields(const MaterialPatch& p) {
    std::vector<std::pair<std::string, std::string>> out;
    const auto num = [](const float value) { return json5::number(static_cast<double>(value), true); };
    // A map: its file, or { texture, uv } on the second UV set.
    const auto map = [](const MaterialMap& m) {
        return m.uv == 0 ? json5::quote(m.path) : "{ texture: " + json5::quote(m.path) + ", uv: " + std::to_string(m.uv) + " }";
    };
    const auto field = [&](const char* key, std::string value) { out.emplace_back(key, std::move(value)); };
    const auto colour = [&](const auto& c, const std::size_t n) {
        std::string text = "[";
        for (std::size_t i = 0; i < n; ++i) text += (i ? ", " : "") + num(c[i]);
        return text + "]";
    };
    if (p.base_color_factor) field("base_color_factor", colour(*p.base_color_factor, 4));
    if (p.base_color) field("base_color", p.base_color->path.empty() ? "null" : json5::quote(p.base_color->path));
    if (p.orm) field("orm", map(*p.orm));
    if (p.layout) field("layout", json5::quote(layout_name(*p.layout)));
    if (p.ao_map) field("ao_map", map(*p.ao_map));
    if (p.roughness_map) field("roughness_map", map(*p.roughness_map));
    if (p.metallic_map) field("metallic_map", map(*p.metallic_map));
    if (p.roughness) field("roughness", num(*p.roughness));
    if (p.metallic) field("metallic", num(*p.metallic));
    if (p.reflectance) field("reflectance", num(*p.reflectance));
    if (p.specular) field("specular", num(*p.specular));
    if (p.ao_strength) field("ao_strength", num(*p.ao_strength));
    if (p.normal) field("normal", map(*p.normal));
    if (p.normal_y) field("normal_y", json5::quote(normal_y_name(*p.normal_y)));
    if (p.normal_strength) field("normal_strength", num(*p.normal_strength));
    if (p.emissive) field("emissive", map(*p.emissive));
    if (p.emissive_factor) field("emissive_factor", colour(*p.emissive_factor, 3));
    if (p.emissive_strength) field("emissive_strength", num(*p.emissive_strength));
    if (p.height) field("height", map(*p.height));
    if (p.height_scale) field("height_scale", num(*p.height_scale));
    if (p.height_reference) field("height_reference", num(*p.height_reference));
    if (p.snow) field("snow", map(*p.snow));
    if (p.mask) field("mask", map(*p.mask));
    if (p.layers) {
        std::string text = "[";
        for (const auto& layer : *p.layers) {
            static constexpr const char* channels[]{"r", "g", "b", "a"};
            text += std::string(text.size() > 1 ? ", " : "") + "{ channel: \"" + channels[static_cast<int>(layer.channel)] + "\"";
            if (!layer.name.empty()) text += ", name: " + json5::quote(layer.name);
            if (layer.colour) text += ", colour: " + colour(*layer.colour, 3);
            if (layer.blend == LayerBlend::multiply) text += ", blend: \"multiply\"";
            if (layer.roughness) text += ", roughness: " + num(*layer.roughness);
            if (layer.metallic) text += ", metallic: " + num(*layer.metallic);
            text += ", strength: " + num(layer.strength) + " }";
        }
        field("layers", text + "]");
    }
    if (p.double_sided) field("double_sided", *p.double_sided ? "true" : "false");
    if (p.wet) field("wet", *p.wet ? "true" : "false");
    if (p.alpha_mode)
        field("alpha_mode", json5::quote(*p.alpha_mode == AlphaMode::opaque ? "opaque" : *p.alpha_mode == AlphaMode::mask ? "mask" : "blend"));
    if (p.alpha_cutoff) field("alpha_cutoff", num(*p.alpha_cutoff));
    if (p.shadow_mode) {
        const auto m = *p.shadow_mode;
        field("shadow_mode", json5::quote(m == ShadowMode::opaque ? "opaque"
                                              : m == ShadowMode::mask ? "mask"
                                              : m == ShadowMode::transmission ? "transmission"
                                              : m == ShadowMode::none ? "none"
                                                                      : "auto"));
    }
    if (p.shadow_transmission) field("shadow_transmission", colour(*p.shadow_transmission, 3));
    return out;
}

std::string write_material(const MaterialPatch& patch, const std::string_view comment) {
    std::string out;
    if (!comment.empty()) out += "// " + std::string(comment) + "\n";
    out += "{\n  format: \"openrts-material/1\",\n";
    for (const auto& [key, value] : material_fields(patch)) out += "  " + key + ": " + value + ",\n";
    return out + "}\n";
}

std::optional<std::string> edit_material(const std::string_view text, const MaterialPatch& patch, std::string& error) {
    const auto now = parse_material(text, "", true);
    if (!now.ok()) {
        error = now.error;
        return std::nullopt;
    }
    std::string out(text);
    const auto failed = [&] {
        error = "the file cannot be changed in place";
        return std::nullopt;
    };
    const auto before = material_fields(now.patch), after = material_fields(patch);
    const auto value_of = [](const auto& fields, const std::string& key) -> const std::string* {
        for (const auto& [name, value] : fields)
            if (name == key) return &value;
        return nullptr;
    };
    // The occlusion map's other name.
    const auto root = json5::parse(text);
    const auto written = [&](const std::string& key) -> std::string {
        return key == "ao_map" && root.ok() && root.value->find("ao") && !root.value->find("ao_map") ? "ao" : key;
    };
    for (const auto& [key, value] : before) {
        if (value_of(after, key)) continue;
        auto next = json5::remove_member(out, {}, written(key));
        if (!next) return failed();
        out = std::move(*next);
    }
    for (const auto& [key, value] : after) {
        if (const auto* old = value_of(before, key); old && *old == value) continue;
        auto next = json5::set_member(out, {}, written(key), value);
        if (!next) return failed();
        out = std::move(*next);
    }
    return out;
}

namespace {

// A selector as an entry's `match`: { name: "x", all: true }.
[[nodiscard]] std::string match_text(const PrimitiveSelector& match) {
    std::string out = "{";
    const auto item = [&](const char* key, const std::string& value) { out += (out.size() > 1 ? ", " : " ") + std::string(key) + ": " + value; };
    if (match.name) item("name", json5::quote(*match.name));
    if (match.image) item("image", json5::quote(*match.image));
    if (match.matrix) item("matrix", json5::quote(*match.matrix));
    if (match.index) item("index", std::to_string(*match.index));
    if (match.all) item("all", "true");
    return out + " }";
}

void write_patch(std::ostream& out, const MaterialPatch& p) {
    for (const auto& [key, value] : material_fields(p)) out << ", " << key << ": " << value;
}

} // namespace

std::optional<std::string> assign_material(const std::string_view text, const PrimitiveSelector& match, const std::string_view material,
                                           std::string& error) {
    std::string out(text);
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos)
        out = "// openRTS: the materials of this model's parts (docs/pbr-materials.md).\n"
              "{\n  format: \"openrts-shape-material/1\",\n  primitives: [\n  ],\n}\n";
    const auto now = parse_shape_material(out, "", true);
    if (!now.ok()) {
        error = now.error;
        return std::nullopt;
    }
    const auto failed = [&] {
        error = "the file cannot be changed in place";
        return std::nullopt;
    };
    const auto root = json5::parse(out);
    const auto* list = root.ok() ? root.value->find("primitives") : nullptr;
    if (!list) {
        auto next = json5::set_member(out, {}, "primitives", "[]");
        if (!next) return failed();
        out = std::move(*next);
    } else if (!list->is_array()) {
        error = "primitives: a list [ ... ] expected";
        return std::nullopt;
    } else {
        // The part's entries out, the last first (their numbers stay).
        for (std::size_t i = list->items.size(); i-- > 0;) {
            const auto& item = list->items[i];
            const auto entry = std::find_if(now.primitives.begin(), now.primitives.end(), [&](const auto& e) { return e.line == item.line && e.match == match; });
            if (!item.is_object() || entry == now.primitives.end()) continue;
            auto next = json5::remove_item(out, {"primitives"}, i);
            if (!next) return failed();
            out = std::move(*next);
        }
    }
    if (material.empty()) return out;
    auto next = json5::add_item(out, {"primitives"}, "{ match: " + match_text(match) + ", material: " + json5::quote(material) + " }");
    if (!next) return failed();
    return next;
}

std::string write_shape_material(const ShapeMaterialFile& data, const std::string_view comment) {
    std::ostringstream out;
    if (comment.empty())
        out << "// openRTS: changes to this shape's materials made in the inspector.\n"
               "// Machine-written into openrts_edits; a file of your own is never changed.\n";
    else
        out << "// " << comment << '\n';
    out << "{\n  format: \"openrts-shape-material/1\",\n  primitives: [\n";
    for (const auto& entry : data.primitives) {
        out << "    { match: " << match_text(entry.match);
        if (entry.material) out << ", material: " << json5::quote(entry.material->path);
        write_patch(out, entry.patch);
        out << " },\n";
    }
    out << "  ],\n}\n";
    return out.str();
}

std::vector<PrimitiveSignature> primitive_signatures(const ShapeModel& model) {
    std::vector<PrimitiveSignature> result;
    result.reserve(model.primitive_states.size());
    for (std::size_t i = 0; i < model.primitive_states.size(); ++i) {
        const auto& state = model.primitive_states[i];
        PrimitiveSignature s{.index = static_cast<std::uint32_t>(i), .name = state.name,
                             .image = primitive_image(model, static_cast<std::uint32_t>(i))};
        if (state.shader_index < model.shader_names.size()) s.shader = model.shader_names[state.shader_index];
        if (state.vertex_state_index >= 0 && static_cast<std::size_t>(state.vertex_state_index) < model.vertex_states.size()) {
            const auto& vertex = model.vertex_states[static_cast<std::size_t>(state.vertex_state_index)];
            s.light_material = vertex.light_material_index;
            if (vertex.matrix_index >= 0 && static_cast<std::size_t>(vertex.matrix_index) < model.matrices.size())
                s.matrix = model.matrices[static_cast<std::size_t>(vertex.matrix_index)].name;
        }
        result.push_back(std::move(s));
    }
    return result;
}

namespace {

[[nodiscard]] bool matches(const PrimitiveSignature& p, const PrimitiveSelector& s) {
    if (s.name && !same(p.name, *s.name)) return false;
    if (s.image) {
        // A path's folders do not count: the file name.
        const auto slash = s.image->find_last_of("/\\");
        if (!same(p.image, slash == std::string::npos ? *s.image : s.image->substr(slash + 1))) return false;
    }
    if (s.matrix && !same(p.matrix, *s.matrix)) return false;
    if (s.index && p.index != *s.index) return false;
    return true;
}

[[nodiscard]] std::string describe(const PrimitiveSelector& s) {
    std::string text;
    const auto add = [&](const std::string& part) { text += (text.empty() ? "" : ", ") + part; };
    if (s.name) add("name \"" + *s.name + "\"");
    if (s.image) add("image \"" + *s.image + "\"");
    if (s.matrix) add("matrix \"" + *s.matrix + "\"");
    if (s.index) add("index " + std::to_string(*s.index));
    if (text.empty()) text = "every primitive";
    return text;
}

} // namespace

std::vector<std::vector<std::uint32_t>> select_primitives(const std::span<const PrimitiveSignature> primitives, const ShapeMaterialFile& file,
                                                          std::vector<std::string>& warnings) {
    std::vector<std::vector<std::uint32_t>> result;
    result.reserve(file.primitives.size());
    for (const auto& entry : file.primitives) {
        std::vector<std::uint32_t> chosen;
        for (const auto& p : primitives) {
            if (matches(p, entry.match)) chosen.push_back(p.index);
        }
        if (chosen.empty()) {
            warnings.push_back("line " + std::to_string(entry.line) + ": " + describe(entry.match) + " matches no primitive");
        } else if (chosen.size() > 1 && !entry.match.all) {
            std::string list;
            for (const auto index : chosen) {
                const auto& p = primitives[index];
                list += (list.empty() ? "" : "; ") + std::to_string(index) + (p.name.empty() ? "" : " \"" + p.name + "\"") + " " + p.image
                    + (p.matrix.empty() ? "" : " on " + p.matrix);
            }
            warnings.push_back("line " + std::to_string(entry.line) + ": " + describe(entry.match) + " matches " + std::to_string(chosen.size())
                               + " primitives (" + list + "): applied to none; add all: true to mean all of them");
            chosen.clear();
        }
        result.push_back(std::move(chosen));
    }
    return result;
}

PrimitiveSelector stable_selector(const std::span<const PrimitiveSignature> primitives, const std::uint32_t index) {
    if (index >= primitives.size()) return {.index = index};
    const auto& p = primitives[index];
    const auto count = [&](const PrimitiveSelector& s) {
        return std::count_if(primitives.begin(), primitives.end(), [&](const PrimitiveSignature& each) { return matches(each, s); });
    };
    if (!p.name.empty()) {
        const PrimitiveSelector by_name{.name = p.name};
        if (count(by_name) == 1) return by_name;
    }
    if (!p.image.empty()) {
        const PrimitiveSelector by_image{.image = p.image, .matrix = p.matrix.empty() ? std::nullopt : std::optional<std::string>(p.matrix)};
        if (count(by_image) == 1) return by_image;
    }
    PrimitiveSelector by_index{.index = index};
    if (!p.image.empty()) by_index.image = p.image;
    return by_index;
}

std::string texture_material_name(const std::string_view texture_file) {
    const auto slash = texture_file.find_last_of("/\\");
    const auto dot = texture_file.find_last_of('.');
    const auto stem = dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash) ? texture_file.substr(0, dot) : texture_file;
    return std::string(stem) + ".material.json5";
}

std::string shape_material_name(const std::string_view shape_file) {
    return std::string(shape_file) + ".material.json5";
}

} // namespace openrts::formats
