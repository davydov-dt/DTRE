// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "screen_glow.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <sstream>
#include <string_view>

namespace openrts::viewer {
namespace {

// A glyph's height in its halo's cell, px: smooth light needs no more.
constexpr int glyph_rows = 16;
constexpr std::size_t most_glyphs = 1024;
// The light, in glyph heights (a dot font's dots are a seventh apart): close
// about the dots, and wide and weaker; none past the margin.
constexpr float close_sigma = 0.13f, wide_sigma = 0.33f, margin = 0.9f;
constexpr float close_light = 1.15f, wide_light = 0.85f;

[[nodiscard]] std::uint8_t byte(const float v) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

// Glyph k's coverage at (x, y) of its cell, 0..1 across and down it.
[[nodiscard]] float coverage(const GlyphGrid& grid, const GlyphImage& font, const std::uint32_t k, const float x, const float y) {
    const float u = grid.origin_u + static_cast<float>(k % grid.per_row) * grid.step_u + x * grid.width;
    const float v = grid.origin_v + static_cast<float>(k / grid.per_row) * grid.step_v + y * grid.height;
    const auto px = static_cast<long>(std::floor(u * static_cast<float>(font.width)));
    const auto py = static_cast<long>(std::floor(v * static_cast<float>(font.height)));
    if (px < 0 || py < 0 || px >= static_cast<long>(font.width) || py >= static_cast<long>(font.height)) return 0.0f;
    return static_cast<float>(font.coverage[static_cast<std::size_t>(py) * font.width + static_cast<std::size_t>(px)]) / 255.0f;
}

// Blurred by a Gaussian, nothing past its edges.
[[nodiscard]] std::vector<float> blurred(const std::vector<float>& from, const int width, const int height, const float sigma) {
    const int reach = (std::max)(1, static_cast<int>(std::ceil(sigma * 3.0f)));
    std::vector<float> weights(static_cast<std::size_t>(reach) * 2 + 1);
    float sum = 0.0f;
    for (int i = -reach; i <= reach; ++i) {
        const float d = static_cast<float>(i) / sigma;
        sum += weights[static_cast<std::size_t>(i + reach)] = std::exp(-0.5f * d * d);
    }
    for (auto& w : weights) w /= sum;
    const auto at = [width](const int x, const int y) { return static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x); };
    std::vector<float> across(from.size(), 0.0f), out(from.size(), 0.0f);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            for (int i = (std::max)(-reach, -x); i <= (std::min)(reach, width - 1 - x); ++i)
                across[at(x, y)] += from[at(x + i, y)] * weights[static_cast<std::size_t>(i + reach)];
    for (int y = 0; y < height; ++y)
        for (int i = (std::max)(-reach, -y); i <= (std::min)(reach, height - 1 - y); ++i)
            for (int x = 0; x < width; ++x) out[at(x, y)] += across[at(x, y + i)] * weights[static_cast<std::size_t>(i + reach)];
    return out;
}

} // namespace

std::string glow_name(const GlyphGrid& grid, const std::string& name) {
    std::ostringstream out;
    out << name << "|halo|" << grid.per_row << ' ' << grid.origin_u << ' ' << grid.origin_v << ' ' << grid.width << ' ' << grid.height << ' '
        << grid.step_u << ' ' << grid.step_v << ' ' << grid.alphabet.size() << ' ' << std::hash<std::u32string_view>{}(grid.alphabet);
    return out.str();
}

std::vector<std::uint8_t> screen_image_pixels(const ScreenImage& image, const bool linear_frame) {
    auto out = image.rgba;
    if (linear_frame && image.halo)
        for (std::size_t i = 3; i < out.size(); i += 4) out[i] = byte(std::pow(static_cast<float>(out[i]) / 255.0f, 2.2f));
    return out;
}

std::array<float, 4> GlowFont::halo_uv(const std::uint32_t glyph) const {
    if (!halo || across == 0 || halo->width == 0 || halo->height == 0) return {};
    const auto w = static_cast<float>(halo->width), h = static_cast<float>(halo->height);
    const auto column = glyph % across, row = glyph / across;
    return {static_cast<float>(column * cell_width) / w, static_cast<float>(row * cell_height) / h,
            static_cast<float>((column + 1) * cell_width) / w, static_cast<float>((row + 1) * cell_height) / h};
}

std::optional<GlowFont> glow_font(const GlyphGrid& grid, const GlyphImage& font, const std::string& name) {
    const std::size_t texels = std::size_t{font.width} * font.height;
    const auto count = grid.alphabet.size();
    if (grid.per_row == 0 || texels == 0 || font.coverage.size() < texels || count == 0 || count > most_glyphs) return std::nullopt;
    const float glyph_width = std::abs(grid.width) * static_cast<float>(font.width);
    const float glyph_height = std::abs(grid.height) * static_cast<float>(font.height);
    if (!(glyph_width > 0.0f) || !(glyph_height > 0.0f)) return std::nullopt;

    GlowFont out;
    auto dots = std::make_shared<ScreenImage>();
    dots->name = name + "|glow";
    dots->width = font.width;
    dots->height = font.height;
    dots->rgba.resize(texels * 4);
    for (std::size_t i = 0; i < texels; ++i) {
        for (std::size_t c = 0; c < 3; ++c) dots->rgba[i * 4 + c] = glow_dot_colour[c];
        dots->rgba[i * 4 + 3] = font.coverage[i];
    }

    const int rows = glyph_rows;
    const int columns = std::clamp(static_cast<int>(std::lround(static_cast<float>(rows) * glyph_width / glyph_height)), 1, 4 * rows);
    const int edge = static_cast<int>(std::ceil(static_cast<float>(rows) * margin));
    const int width = columns + 2 * edge, height = rows + 2 * edge;
    out.cell_width = static_cast<std::uint32_t>(width);
    out.cell_height = static_cast<std::uint32_t>(height);
    out.reach_x = static_cast<float>(edge) / static_cast<float>(columns);
    out.reach_y = static_cast<float>(edge) / static_cast<float>(rows);
    const auto side = std::lround(std::sqrt(static_cast<float>(count) * static_cast<float>(height) / static_cast<float>(width)));
    out.across = static_cast<std::uint32_t>(std::clamp<long>(side, 1, static_cast<long>(count)));
    auto halo = std::make_shared<ScreenImage>();
    halo->name = glow_name(grid, name);
    halo->halo = true;
    halo->width = out.across * out.cell_width;
    halo->height = (static_cast<std::uint32_t>(count) + out.across - 1) / out.across * out.cell_height;
    halo->rgba.resize(std::size_t{halo->width} * halo->height * 4);
    for (std::size_t i = 0; i < halo->rgba.size(); i += 4)
        for (std::size_t c = 0; c < 3; ++c) halo->rgba[i + c] = glow_halo_colour[c];

    // How much of the light is left at a pixel: less and less past the
    // glyph's box, none at the cell's edge (no step there, nor in a
    // neighbour's cell).
    std::vector<float> left(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const float cx = static_cast<float>(x) + 0.5f, cy = static_cast<float>(y) + 0.5f;
            const float dx = (std::max)({static_cast<float>(edge) - cx, cx - static_cast<float>(edge + columns), 0.0f});
            const float dy = (std::max)({static_cast<float>(edge) - cy, cy - static_cast<float>(edge + rows), 0.0f});
            const float t = (std::min)(std::hypot(dx, dy) / (static_cast<float>(edge) - 0.5f), 1.0f);
            left[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = (1.0f - t * t) * (1.0f - t * t);
        }
    }
    constexpr int samples = 4; // a pixel's coverage: of so many points across and down it
    std::vector<float> glyph(left.size());
    for (std::uint32_t k = 0; k < static_cast<std::uint32_t>(count); ++k) {
        std::fill(glyph.begin(), glyph.end(), 0.0f);
        bool any = false;
        for (int y = 0; y < rows; ++y) {
            for (int x = 0; x < columns; ++x) {
                float sum = 0.0f;
                for (int j = 0; j < samples; ++j)
                    for (int i = 0; i < samples; ++i)
                        sum += coverage(grid, font, k, (static_cast<float>(x) + (static_cast<float>(i) + 0.5f) / samples) / static_cast<float>(columns),
                                        (static_cast<float>(y) + (static_cast<float>(j) + 0.5f) / samples) / static_cast<float>(rows));
                any = any || sum > 0.0f;
                glyph[static_cast<std::size_t>(y + edge) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x + edge)] =
                    sum / static_cast<float>(samples * samples);
            }
        }
        if (!any) continue;
        const auto close = blurred(glyph, width, height, close_sigma * static_cast<float>(rows));
        const auto wide = blurred(glyph, width, height, wide_sigma * static_cast<float>(rows));
        const std::size_t x0 = std::size_t{k % out.across} * out.cell_width, y0 = std::size_t{k / out.across} * out.cell_height;
        for (std::size_t y = 0; y < out.cell_height; ++y) {
            for (std::size_t x = 0; x < out.cell_width; ++x) {
                const auto i = y * out.cell_width + x;
                halo->rgba[((y0 + y) * halo->width + x0 + x) * 4 + 3] = byte((close[i] * close_light + wide[i] * wide_light) * left[i]);
            }
        }
    }
    out.dots = std::move(dots);
    out.halo = std::move(halo);
    return out;
}

} // namespace openrts::viewer
