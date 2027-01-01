// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "terrain_cdlod.hpp"
#include <openrts/core/guarded_job.hpp>

#include <algorithm>
#include <cmath>
#include <functional>

#include <glm/glm.hpp>

#include <openrts/core/load_budget.hpp>
#include <openrts/assets/terrain_tile.hpp>

namespace openrts::renderer::detail {

namespace {

// A node's box in the tile's space.
struct Box {
    glm::dvec3 low{0.0}, high{0.0};
    [[nodiscard]] bool within(const glm::dvec3& eye, const double range) const {
        const glm::dvec3 nearest = glm::clamp(eye, low, high);
        const glm::dvec3 d = nearest - eye;
        return d.x * d.x + d.y * d.y + d.z * d.z < range * range;
    }
};

[[nodiscard]] Box node_box(const assets::TerrainTile& tile, const std::uint32_t level, const std::uint32_t nx, const std::uint32_t nz) {
    const std::uint32_t per_side = (assets::terrain_cells / assets::terrain_leaf_cells) >> level;
    const std::uint32_t size = assets::terrain_leaf_cells << level;
    const auto& mm = tile.min_max.levels[level][static_cast<std::size_t>(nz) * per_side + nx];
    const double half = assets::terrain_tile_size * 0.5;
    Box box;
    box.low = {static_cast<double>(nx * size) * assets::terrain_spacing - half, tile.floor + tile.step * mm[0],
               half - static_cast<double>((nz + 1) * size) * assets::terrain_spacing};
    box.high = {static_cast<double>((nx + 1) * size) * assets::terrain_spacing - half, tile.floor + tile.step * mm[1],
                half - static_cast<double>(nz * size) * assets::terrain_spacing};
    return box;
}

void set_sphere(CdlodArea& area, const Box& box) {
    const glm::dvec3 centre = (box.low + box.high) * 0.5;
    area.centre[0] = static_cast<float>(centre.x);
    area.centre[1] = static_cast<float>(centre.y);
    area.centre[2] = static_cast<float>(centre.z);
    area.radius = static_cast<float>(glm::length(box.high - centre)) + 0.5f;
}

// The coarsest level that draws a node's heights as they are: its leaves' least.
[[nodiscard]] std::uint32_t node_exact(const CdlodExact& exact, const std::uint32_t level, const std::uint32_t nx, const std::uint32_t nz) {
    constexpr std::uint32_t leaves = assets::terrain_cells / assets::terrain_leaf_cells;
    const std::uint32_t span = 1u << level;
    std::uint32_t least = 255;
    for (std::uint32_t z = nz * span; z < (nz + 1) * span; ++z) {
        for (std::uint32_t x = nx * span; x < (nx + 1) * span; ++x) least = (std::min)(least, static_cast<std::uint32_t>(exact[z * leaves + x]));
    }
    return least;
}

void select_node(const assets::TerrainTile& tile, const glm::dvec3& eye, const CdlodRanges& ranges, const CdlodExact* exact,
                 std::vector<CdlodArea>& out, const std::uint32_t level, const std::uint32_t nx, const std::uint32_t nz, bool& taken) {
    const auto box = node_box(tile, level, nx, nz);
    taken = false;
    if (level < cdlod_top && !box.within(eye, ranges.range[level])) return;
    taken = true;
    const std::uint32_t size = assets::terrain_leaf_cells << level;
    CdlodArea node{.level = level, .column = nx * size, .row = nz * size, .first_cell = 0, .cell_count = cdlod_grid_cells};
    // Whole: the finest level, out of the next finer one's range, or its
    // heights drawn as they are at this level (no finer level adds to them:
    // its edges on this one's, no crack where they meet).
    if (level == 0 || !box.within(eye, ranges.range[level - 1]) || (exact && level <= node_exact(*exact, level, nx, nz))) {
        set_sphere(node, box);
        out.push_back(node);
        return;
    }
    for (std::uint32_t cy = 0; cy < 2; ++cy) {
        for (std::uint32_t cx = 0; cx < 2; ++cx) {
            bool child_taken = false;
            select_node(tile, eye, ranges, exact, out, level - 1, nx * 2 + cx, nz * 2 + cy, child_taken);
            if (child_taken) continue;
            // The child out of its range: its quarter of this node at this level.
            CdlodArea quarter = node;
            quarter.first_cell = ((cy << 1) | cx) * (cdlod_grid_cells / 4);
            quarter.cell_count = cdlod_grid_cells / 4;
            set_sphere(quarter, node_box(tile, level - 1, nx * 2 + cx, nz * 2 + cy));
            out.push_back(quarter);
        }
    }
}

} // namespace

std::vector<CdlodArea> select_cdlod(const assets::TerrainTile& tile, const glm::dvec3& eye, const CdlodRanges& ranges, const CdlodExact* exact) {
    std::vector<CdlodArea> out;
    if (tile.heights.size() != static_cast<std::size_t>(assets::terrain_samples) * assets::terrain_samples) return out;
    bool complete = tile.min_max.levels.size() == cdlod_levels;
    for (std::uint32_t level = 0; complete && level < cdlod_levels; ++level) {
        const std::uint32_t per_side = (assets::terrain_cells / assets::terrain_leaf_cells) >> level;
        complete = tile.min_max.levels[level].size() == static_cast<std::size_t>(per_side) * per_side;
    }
    if (!complete) {
        auto copy = tile;
        assets::update_terrain_min_max(copy);
        return select_cdlod(copy, eye, ranges, exact);
    }
    bool taken = false;
    select_node(tile, eye, ranges, exact, out, cdlod_top, 0, 0, taken);
    return out;
}

namespace {

// A leaf's samples (edges in) on level `level`'s triangles (MSTS's
// checkerboard a level up), within `tolerance` units.
[[nodiscard]] bool leaf_exact_at(const assets::TerrainTile& tile, const std::uint32_t leaf_row, const std::uint32_t leaf_column, const std::uint32_t level,
                                 const double tolerance) {
    const std::uint32_t s = 1u << level;
    const auto sample = [&](const std::uint32_t r, const std::uint32_t c) {
        return static_cast<double>(tile.heights[static_cast<std::size_t>(r) * assets::terrain_samples + c]);
    };
    const std::uint32_t r_begin = leaf_row * assets::terrain_leaf_cells, c_begin = leaf_column * assets::terrain_leaf_cells;
    for (std::uint32_t r = r_begin; r <= r_begin + assets::terrain_leaf_cells; ++r) {
        for (std::uint32_t c = c_begin; c <= c_begin + assets::terrain_leaf_cells; ++c) {
            const std::uint32_t r0 = r / s * s, c0 = c / s * s;
            if (r0 == r && c0 == c) continue;
            const double fr = static_cast<double>(r - r0) / s, fc = static_cast<double>(c - c0) / s;
            double expected = 0.0;
            if (r0 == r) {
                expected = sample(r, c0) + (sample(r, c0 + s) - sample(r, c0)) * fc;
            } else if (c0 == c) {
                expected = sample(r0, c) + (sample(r0 + s, c) - sample(r0, c)) * fr;
            } else {
                const double a = sample(r0, c0), b = sample(r0, c0 + s), cc = sample(r0 + s, c0), d = sample(r0 + s, c0 + s);
                if ((r0 / s) % 2 == (c0 / s) % 2) {
                    expected = fc >= fr ? a + (b - a) * fc + (d - b) * fr : a + (cc - a) * fr + (d - cc) * fc;
                } else {
                    expected = fc + fr <= 1.0 ? a + (b - a) * fc + (cc - a) * fr : d + (cc - d) * (1.0 - fc) + (b - d) * (1.0 - fr);
                }
            }
            if (std::abs(sample(r, c) - expected) > tolerance) return false;
        }
    }
    return true;
}

[[nodiscard]] std::uint8_t leaf_exact(const assets::TerrainTile& tile, const std::uint32_t leaf_row, const std::uint32_t leaf_column) {
    for (std::uint32_t level = cdlod_top; level > 0; --level) {
        if (leaf_exact_at(tile, leaf_row, leaf_column, level, 1.5)) return static_cast<std::uint8_t>(level);
    }
    return 0;
}

} // namespace

CdlodExact cdlod_exact_levels(const assets::TerrainTile& tile) {
    CdlodExact exact{};
    update_cdlod_exact_levels(tile, exact, 0, 0, assets::terrain_cells, assets::terrain_cells);
    return exact;
}

void update_cdlod_exact_levels(const assets::TerrainTile& tile, CdlodExact& exact, const std::uint32_t row0, const std::uint32_t column0,
                               const std::uint32_t rows, const std::uint32_t columns) {
    constexpr std::uint32_t leaves = assets::terrain_cells / assets::terrain_leaf_cells;
    if (tile.heights.size() != static_cast<std::size_t>(assets::terrain_samples) * assets::terrain_samples) {
        exact.fill(0);
        return;
    }
    // The leaves holding the samples (a sample on a leaf's edge is its neighbours' too).
    const auto first_row = (row0 > 0 ? row0 - 1 : 0) / assets::terrain_leaf_cells;
    const auto first_column = (column0 > 0 ? column0 - 1 : 0) / assets::terrain_leaf_cells;
    const auto last_row = (std::min)((row0 + rows) / assets::terrain_leaf_cells, leaves - 1);
    const auto last_column = (std::min)((column0 + columns) / assets::terrain_leaf_cells, leaves - 1);
    for (std::uint32_t lr = first_row; lr <= last_row; ++lr) {
        for (std::uint32_t lc = first_column; lc <= last_column; ++lc) exact[lr * leaves + lc] = leaf_exact(tile, lr, lc);
    }
}

std::vector<float> cdlod_grid_vertices() {
    std::vector<float> vertices;
    vertices.reserve(static_cast<std::size_t>(cdlod_grid + 1) * (cdlod_grid + 1) * 2);
    for (std::uint32_t y = 0; y <= cdlod_grid; ++y) {
        for (std::uint32_t x = 0; x <= cdlod_grid; ++x) {
            vertices.push_back(static_cast<float>(x));
            vertices.push_back(static_cast<float>(y));
        }
    }
    return vertices;
}

std::vector<std::uint16_t> cdlod_grid_indices() {
    std::vector<std::uint16_t> indices(cdlod_grid_indices_count);
    constexpr std::uint32_t stride = cdlod_grid + 1;
    for (std::uint32_t y = 0; y < cdlod_grid; ++y) {
        for (std::uint32_t x = 0; x < cdlod_grid; ++x) {
            const auto a = static_cast<std::uint16_t>(y * stride + x);
            const auto b = static_cast<std::uint16_t>(a + 1);
            const auto c = static_cast<std::uint16_t>(a + stride);
            const auto d = static_cast<std::uint16_t>(c + 1);
            auto* cell = indices.data() + static_cast<std::size_t>(cdlod_morton(x, y)) * 6;
            // As the MSTS tiles' mesh (TerrainRenderer: RTS 0x49D228).
            if (y % 2 == x % 2) {
                const std::uint16_t t[6] = {a, c, d, a, d, b};
                std::copy(std::begin(t), std::end(t), cell);
            } else {
                const std::uint16_t t[6] = {a, c, b, b, c, d};
                std::copy(std::begin(t), std::end(t), cell);
            }
        }
    }
    return indices;
}

glm::vec3 cdlod_vertex(const CdlodHeights& heights, const CdlodArea& area, const std::uint32_t gx, const std::uint32_t gy, const glm::dvec3& eye,
                       const CdlodRanges& ranges) {
    const auto s = static_cast<std::int64_t>(area.step());
    const auto column = static_cast<std::int64_t>(area.column) + static_cast<std::int64_t>(gx) * s;
    const auto row = static_cast<std::int64_t>(area.row) + static_cast<std::int64_t>(gy) * s;
    const double h = heights(row, column);
    const double x = static_cast<double>(column) * 2.0 - 1024.0;
    const double z = 1024.0 - static_cast<double>(row) * 2.0;
    const double start = ranges.morph_start(area.level), end = ranges.morph_end(area.level);
    double k = 0.0;
    if (end > start) k = std::clamp((glm::length(glm::dvec3{x, h, z} - eye) - start) / (end - start), 0.0, 1.0);
    double height = h;
    if (k > 0.0) {
        const bool odd_x = (gx & 1u) != 0, odd_y = (gy & 1u) != 0;
        std::int64_t ar = row, ac = column, br = row, bc = column;
        if (odd_x && !odd_y) {
            ac = column - s;
            bc = column + s;
        } else if (odd_y && !odd_x) {
            ar = row - s;
            br = row + s;
        } else if (odd_x && odd_y) {
            if ((((gx - 1) / 2) + ((gy - 1) / 2)) % 2 == 0) {
                ar = row - s, ac = column - s, br = row + s, bc = column + s;
            } else {
                ar = row - s, ac = column + s, br = row + s, bc = column - s;
            }
        }
        const double coarse = (heights(ar, ac) + heights(br, bc)) * 0.5;
        height = h + (coarse - h) * k;
    }
    return {static_cast<float>(x), static_cast<float>(height), static_cast<float>(z)};
}

} // namespace openrts::renderer::detail

#ifdef OPENRTS_HAS_WGPU
#include <array>
#include <cstring>
#include <future>
#include <iostream>
#include <numbers>
#include <set>

#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/core/profile.hpp>
#include <openrts/formats/material.hpp>
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/frustum.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/pbr.hpp>
#include <openrts/renderer/ray_scene.hpp>
#include <openrts/renderer/scene_effects.hpp>
#include <openrts/renderer/terrain_renderer.hpp>
#include <openrts/ui/text.hpp>

#include "shader_code.hpp"
#include "shader_loops.hpp"

namespace openrts::renderer::detail {

namespace {

// CdlodTile in terrain/cdlod_heights.wgsl.
struct TileGpu {
    float floor = 0.0f;
    float step = 0.01f;
    std::int32_t holes = -1;
    std::int32_t weights = -1;
    std::int32_t neighbours[9]{-1, -1, -1, -1, -1, -1, -1, -1, -1};
    std::uint32_t layer_count = 0;
    std::uint32_t normal_cells = 1;
    std::uint32_t patches_per_side = 0;
    std::int32_t palette[8]{-1, -1, -1, -1, -1, -1, -1, -1};
    float tiling[8]{};
    float blend[8]{};
};
static_assert(sizeof(TileGpu) == 160);

// CdlodNode.
struct NodeGpu {
    std::uint32_t column = 0, row = 0, step = 1, slot = 0;
    float morph_start = 0.0f, morph_end = 0.0f;
    std::uint32_t patch_index = 0xFFFFFFFFu;
    std::uint32_t ring = 0;
};
static_assert(sizeof(NodeGpu) == 32);

// CdlodPatch (terrain/cdlod).
struct PatchGpu {
    float uv[4]{};
    float more[4]{};
};
static_assert(sizeof(PatchGpu) == 32);

// CdlodLayer.
struct LayerGpu {
    float factors[4]{1.0f, 0.0f, 0.04f, 1.0f};
    float extra[4]{1.0f, 1.0f, 0.0f, 1.0f};
    float relief[4]{};
};
static_assert(sizeof(LayerGpu) == 48);

constexpr std::uint32_t palette_size = 512; // a layer's maps resampled to it (8 mm a texel at 4 m a repeat)
constexpr std::uint32_t palette_mips = 10;  // 512 .. 1
constexpr std::uint32_t holes_words = assets::terrain_cells * assets::terrain_cells / 32;

[[nodiscard]] WGPUStringView name_of(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

[[nodiscard]] WGPUBuffer make_buffer(const WGPUDevice device, const WGPUBufferUsage usage, const std::uint64_t size, const char* label) {
    const WGPUBufferDescriptor descriptor{.label = name_of(label), .usage = usage | WGPUBufferUsage_CopyDst, .size = (std::max)(size, std::uint64_t{16})};
    return wgpuDeviceCreateBuffer(device, &descriptor);
}

void write(const WGPUDevice device, const WGPUBuffer buffer, const std::uint64_t offset, const void* data, const std::size_t size) {
    if (!buffer || size == 0) return;
    const auto queue = wgpuDeviceGetQueue(device);
    wgpuQueueWriteBuffer(queue, buffer, offset, data, size);
    wgpuQueueRelease(queue);
}

// An RGBA8 image (a palette map) at palette_size with its mipmaps.
struct Rgba {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> pixels;
};

[[nodiscard]] Rgba resample(const Rgba& image, const std::uint32_t size) {
    Rgba out{size, size, std::vector<std::uint8_t>(static_cast<std::size_t>(size) * size * 4)};
    if (image.width == 0 || image.height == 0) return out;
    // Bilinear (the maps tile: wrapping round).
    for (std::uint32_t y = 0; y < size; ++y) {
        const double sy = (y + 0.5) * image.height / size - 0.5;
        const auto y0 = static_cast<std::int64_t>(std::floor(sy));
        const double fy = sy - static_cast<double>(y0);
        for (std::uint32_t x = 0; x < size; ++x) {
            const double sx = (x + 0.5) * image.width / size - 0.5;
            const auto x0 = static_cast<std::int64_t>(std::floor(sx));
            const double fx = sx - static_cast<double>(x0);
            const auto at = [&](std::int64_t px, std::int64_t py, int k) {
                px = ((px % image.width) + image.width) % image.width;
                py = ((py % image.height) + image.height) % image.height;
                return static_cast<double>(image.pixels[(static_cast<std::size_t>(py) * image.width + static_cast<std::size_t>(px)) * 4 + k]);
            };
            for (int k = 0; k < 4; ++k) {
                const double top = at(x0, y0, k) * (1.0 - fx) + at(x0 + 1, y0, k) * fx;
                const double bottom = at(x0, y0 + 1, k) * (1.0 - fx) + at(x0 + 1, y0 + 1, k) * fx;
                out.pixels[(static_cast<std::size_t>(y) * size + x) * 4 + k] =
                    static_cast<std::uint8_t>(std::clamp(std::lround(top * (1.0 - fy) + bottom * fy), 0L, 255L));
            }
        }
    }
    return out;
}

[[nodiscard]] std::vector<std::vector<std::uint8_t>> mip_chain(const Rgba& image) {
    std::vector<std::vector<std::uint8_t>> mips;
    std::vector<std::uint8_t> level = image.pixels;
    std::uint32_t size = image.width;
    while (size > 1) {
        const std::uint32_t half = size / 2;
        std::vector<std::uint8_t> next(static_cast<std::size_t>(half) * half * 4);
        for (std::uint32_t y = 0; y < half; ++y) {
            for (std::uint32_t x = 0; x < half; ++x) {
                for (int k = 0; k < 4; ++k) {
                    const auto at = [&](std::uint32_t px, std::uint32_t py) {
                        return static_cast<unsigned>(level[(static_cast<std::size_t>(py) * size + px) * 4 + k]);
                    };
                    next[(static_cast<std::size_t>(y) * half + x) * 4 + k] =
                        static_cast<std::uint8_t>((at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1) + 2) / 4);
                }
            }
        }
        mips.push_back(next);
        level = std::move(next);
        size = half;
    }
    return mips;
}

[[nodiscard]] Rgba solid(const std::uint8_t r, const std::uint8_t g, const std::uint8_t b, const std::uint8_t a) {
    Rgba out{palette_size, palette_size, std::vector<std::uint8_t>(static_cast<std::size_t>(palette_size) * palette_size * 4)};
    for (std::size_t i = 0; i < out.pixels.size(); i += 4) {
        out.pixels[i] = r;
        out.pixels[i + 1] = g;
        out.pixels[i + 2] = b;
        out.pixels[i + 3] = a;
    }
    return out;
}

// A layer's material as the palette takes it.
struct LoadedLayer {
    Rgba base, normal, orm; // palette_size each; base's alpha its height map (128 none)
    LayerGpu info;
    glm::vec3 mean{0.5f}; // the base colour's mean in linear light
    std::vector<std::string> messages;
};

// A texture's season's variant beside it (as TERRTEX's folders,
// resolve_terrain_texture), else itself.
[[nodiscard]] core::VirtualPath season_variant(const core::Vfs& vfs, const core::VirtualPath& file, const rts::Season season,
                                               const rts::Weather weather) {
    const bool snow = weather == rts::Weather::snow;
    std::vector<const char*> folders;
    switch (season) {
    case rts::Season::spring:
        if (snow) folders = {"SPRINGSNOW", "SNOW"};
        folders.push_back("SPRING");
        break;
    case rts::Season::autumn:
        if (snow) folders = {"AUTUMNSNOW", "SNOW"};
        folders.push_back("AUTUMN");
        break;
    case rts::Season::winter:
        if (snow) folders = {"WINTERSNOW"};
        folders.push_back("SNOW");
        break;
    case rts::Season::summer:
        break;
    }
    for (const auto* folder : folders) {
        if (const auto candidate = file.parent().resolve(std::string(folder) + "/" + std::string(file.filename()));
            candidate && assets::exists(vfs, *candidate))
            return *candidate;
    }
    return file;
}

[[nodiscard]] std::optional<core::VirtualPath> map_file(const formats::MaterialMap& map) {
    const auto from = core::VirtualPath::parse(map.from);
    if (!from) return std::nullopt;
    auto relative = map.path;
    std::replace(relative.begin(), relative.end(), '\\', '/');
    return from->parent().resolve(relative);
}

[[nodiscard]] std::optional<Rgba> read_map(const core::Vfs& vfs, const formats::MaterialMap& map, const rts::Season season,
                                           const rts::Weather weather, std::vector<std::string>& messages) {
    const auto file = map_file(map);
    if (!file) {
        messages.push_back(map.from + ": \"" + map.path + "\" is not a path in the VFS");
        return std::nullopt;
    }
    const auto path = season_variant(vfs, *file, season, weather);
    auto image = assets::load_texture_image(vfs, path);
    if (!image.ok() || !image.image || image.image->pixels.empty()) {
        messages.push_back(path.str() + ": " + (image.ok() ? std::string("no RGBA pixels (a block-compressed map is not read here)") : image.error));
        return std::nullopt;
    }
    return Rgba{image.image->width, image.image->height, std::move(image.image->pixels)};
}

// A layer whose files threw while read: the layer of a file not found, and why.
[[nodiscard]] LoadedLayer failed_layer(const core::VirtualPath& material_file, const std::string& what) {
    LoadedLayer out;
    out.base = solid(128, 128, 128, 128);
    out.normal = solid(128, 128, 255, 255);
    out.orm = solid(255, 255, 255, 255);
    out.messages.push_back(material_file.str() + ": exception: " + what);
    return out;
}

[[nodiscard]] LoadedLayer load_layer(const core::Vfs& vfs, const core::VirtualPath& material_file, const rts::Season season,
                                     const rts::Weather weather) {
    LoadedLayer out;
    out.base = solid(128, 128, 128, 128);
    out.normal = solid(128, 128, 255, 255);
    out.orm = solid(255, 255, 255, 255);
    const auto text = vfs.read(material_file);
    if (!text) {
        out.messages.push_back(material_file.str() + ": not found");
        return out;
    }
    const auto parsed = formats::parse_material(*text, material_file.str());
    for (const auto& warning : parsed.warnings) out.messages.push_back(material_file.str() + ": " + warning);
    if (!parsed.ok()) {
        out.messages.push_back(material_file.str() + ": " + parsed.error);
        return out;
    }
    formats::Material ground;
    ground.roughness = terrain_surface_material.roughness;
    ground.metallic = terrain_surface_material.metallic;
    ground.reflectance = terrain_surface_material.reflectance;
    ground.specular = 1.0f;
    const formats::MaterialPatch patches[1] = {parsed.patch};
    const auto m = formats::resolve_material(ground, patches);
    if (m.base_color) {
        if (auto image = read_map(vfs, *m.base_color, season, weather, out.messages)) out.base = resample(*image, palette_size);
    }
    // The base colour's factor on it (the palette keeps the product).
    for (std::size_t i = 0; i < out.base.pixels.size(); i += 4) {
        for (int k = 0; k < 3; ++k) {
            out.base.pixels[i + k] = static_cast<std::uint8_t>(std::clamp(std::lround(out.base.pixels[i + k] * m.base_color_factor[k]), 0L, 255L));
        }
        out.base.pixels[i + 3] = 128;
    }
    bool has_height = false;
    if (m.height) {
        if (auto image = read_map(vfs, *m.height, season, weather, out.messages)) {
            const auto height = resample(*image, palette_size);
            for (std::size_t i = 0; i < out.base.pixels.size(); i += 4) out.base.pixels[i + 3] = height.pixels[i];
            has_height = true;
        }
    }
    bool has_normal = false;
    if (m.normal) {
        if (auto image = read_map(vfs, *m.normal, season, weather, out.messages)) {
            out.normal = resample(*image, palette_size);
            if (m.normal_y == formats::NormalY::down) {
                for (std::size_t i = 0; i < out.normal.pixels.size(); i += 4) out.normal.pixels[i + 1] = static_cast<std::uint8_t>(255 - out.normal.pixels[i + 1]);
            }
            has_normal = true;
        }
    }
    if (m.orm) {
        if (auto image = read_map(vfs, *m.orm, season, weather, out.messages)) {
            out.orm = resample(*image, palette_size);
            // As occlusion, roughness, metallic in r, g, b.
            if (m.layout != formats::OrmLayout::orm) {
                out.messages.push_back(material_file.str() + ": a terrain layer's packed map is read as ORM");
            }
        }
    } else if (m.ao_map || m.roughness_map || m.metallic_map) {
        out.messages.push_back(material_file.str() + ": a terrain layer takes one ORM map (separate maps are not read)");
    }
    out.info.factors[0] = m.roughness;
    out.info.factors[1] = m.metallic;
    out.info.factors[2] = m.reflectance;
    out.info.factors[3] = m.specular;
    out.info.extra[0] = m.normal_strength;
    out.info.extra[1] = m.ao_strength;
    out.info.extra[2] = has_normal ? 1.0f : 0.0f;
    out.info.extra[3] = 1.0f;
    out.info.relief[0] = m.height_scale;
    out.info.relief[1] = has_height ? 1.0f : 0.0f;
    glm::dvec3 sum{0.0};
    for (std::size_t i = 0; i < out.base.pixels.size(); i += 4) {
        for (int k = 0; k < 3; ++k) sum[k] += std::pow(out.base.pixels[i + k] / 255.0, 2.2);
    }
    out.mean = glm::vec3(sum / static_cast<double>(out.base.pixels.size() / 4));
    return out;
}

template <typename T>
[[nodiscard]] bool is_ready(const std::future<T>& task) {
    using namespace std::chrono_literals;
    return task.valid() && task.wait_for(0ms) == std::future_status::ready;
}

} // namespace

struct CdlodTerrain::Impl {
    struct Record {
        std::shared_ptr<const assets::TerrainTile> tile;
        std::uint32_t slot = 0;
        std::int32_t weight_slot = -1; // its pair of layers in the splat array
        std::vector<std::int32_t> palette; // a layer's entry
        std::vector<CdlodArea> areas;      // this frame's
        CdlodExact exact{};                // its leaves' coarsest exact levels
        std::uint32_t first_entry = 0;     // its first depth entry
        bool holes = false;
        // The floor and the step its heights were sent with (the editor
        // changes its tile in place: compared with these, not the tile's).
        double sent_floor = 0.0, sent_step = 0.0;
        bool patches = false; // MSTS's patch layer drawn (1 to 16 a side, a power of two)
        std::uint32_t patches_per_side = 0;
    };
    struct PaletteEntry {
        core::VirtualPath material;
        std::future<LoadedLayer> loading;
        std::optional<LoadedLayer> data;
        bool uploaded = false;
        std::size_t generation = 0; // the conditions it was loaded for
    };

    WGPUDevice device = nullptr;
    std::shared_ptr<const core::Vfs> vfs;
    core::VirtualPath route;
    Layouts layouts;
    CdlodRanges ranges;
    rts::Season season = rts::Season::summer;
    rts::Weather weather = rts::Weather::clear;
    std::size_t conditions = 0;

    std::map<TileKey, Record> records;
    std::vector<bool> slot_used;
    std::vector<bool> weight_used;

    WGPUBindGroupLayout group_layout = nullptr;
    WGPUBindGroup group = nullptr;
    bool group_stale = true;
    WGPUSampler clamp_sampler = nullptr;
    WGPUSampler layer_sampler = nullptr;

    WGPUBuffer grid_vertices = nullptr;
    WGPUBuffer grid_indices = nullptr;

    std::uint32_t capacity = 0; // slots
    WGPUTexture heights = nullptr;
    WGPUTextureView heights_view = nullptr;
    WGPUBuffer tiles = nullptr;
    WGPUBuffer patches = nullptr;
    WGPUBuffer holes = nullptr;
    bool tables_stale = true;

    std::uint32_t weight_capacity = 0; // pairs
    WGPUTexture splat = nullptr;
    WGPUTextureView splat_view = nullptr;

    std::vector<PaletteEntry> palette;
    std::uint32_t palette_capacity = 0;
    WGPUTexture palette_texture = nullptr;
    WGPUTextureView palette_view = nullptr;
    WGPUBuffer layers = nullptr;

    WGPUBuffer nodes = nullptr;
    std::uint64_t node_capacity = 0; // entries
    // This frame's entries: the depth passes', then each colour pass's.
    std::vector<NodeGpu> entries;
    std::size_t colour_first = 0;

    WGPURenderPipeline colour[2][2]{};    // [experimental][holes]
    WGPURenderPipeline depth[4][2]{};     // [shadow, camera, surfaces, pick][holes]
    std::uint64_t bytes = 0;

    ~Impl() {
        for (auto& entry : palette) {
            if (entry.loading.valid()) entry.loading.wait();
        }
        for (auto& paths : colour) {
            for (auto* pipeline : paths) {
                if (pipeline) wgpuRenderPipelineRelease(pipeline);
            }
        }
        for (auto& kinds : depth) {
            for (auto* pipeline : kinds) {
                if (pipeline) wgpuRenderPipelineRelease(pipeline);
            }
        }
        if (group) wgpuBindGroupRelease(group);
        if (group_layout) wgpuBindGroupLayoutRelease(group_layout);
        for (auto* sampler : {clamp_sampler, layer_sampler}) {
            if (sampler) wgpuSamplerRelease(sampler);
        }
        for (auto* buffer : {grid_vertices, grid_indices, tiles, patches, holes, layers, nodes}) {
            if (buffer) wgpuBufferRelease(buffer);
        }
        for (auto* view : {heights_view, splat_view, palette_view}) {
            if (view) wgpuTextureViewRelease(view);
        }
        for (auto* texture : {heights, splat, palette_texture}) {
            if (texture) wgpuTextureRelease(texture);
        }
    }

    [[nodiscard]] WGPUTexture make_array(const char* label, const WGPUTextureFormat format, const std::uint32_t size, const std::uint32_t layers_count,
                                         const std::uint32_t mips, WGPUTextureView& view) {
        // OpenGL: one layer, or six or twelve of a square, would be made 2D
        // or a cube (texture_kinds_by_layers): a layer more, never viewed.
        const bool taken_for_another = layers_count == 1 || layers_count % 6 == 0;
        const std::uint32_t made_layers = texture_kinds_by_layers() && taken_for_another ? layers_count + 1 : layers_count;
        const WGPUTextureDescriptor descriptor{
            .label = name_of(label),
            .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst,
            .dimension = WGPUTextureDimension_2D,
            .size = {.width = size, .height = size, .depthOrArrayLayers = made_layers},
            .format = format,
            .mipLevelCount = mips,
            .sampleCount = 1,
        };
        const auto texture = wgpuDeviceCreateTexture(device, &descriptor);
        if (!texture) return nullptr;
        const WGPUTextureViewDescriptor view_descriptor{
            .format = format,
            .dimension = WGPUTextureViewDimension_2DArray,
            .baseMipLevel = 0,
            .mipLevelCount = mips,
            .baseArrayLayer = 0,
            .arrayLayerCount = layers_count,
            .aspect = WGPUTextureAspect_All,
        };
        view = wgpuTextureCreateView(texture, &view_descriptor);
        return texture;
    }

    void write_layer(const WGPUTexture texture, const std::uint32_t layer, const std::uint32_t mip, const std::uint32_t x, const std::uint32_t y,
                     const std::uint32_t width, const std::uint32_t height, const std::uint32_t texel_bytes, const void* data,
                     const std::uint32_t row_bytes) {
        if (!texture || width == 0 || height == 0) return;
        const auto queue = wgpuDeviceGetQueue(device);
        const WGPUTexelCopyTextureInfo destination{.texture = texture, .mipLevel = mip, .origin = {.x = x, .y = y, .z = layer}, .aspect = WGPUTextureAspect_All};
        const WGPUTexelCopyBufferLayout layout{.offset = 0, .bytesPerRow = row_bytes, .rowsPerImage = height};
        const WGPUExtent3D extent{.width = width, .height = height, .depthOrArrayLayers = 1};
        wgpuQueueWriteTexture(queue, &destination, data, static_cast<std::size_t>(row_bytes) * (height - 1) + static_cast<std::size_t>(width) * texel_bytes,
                              &layout, &extent);
        wgpuQueueRelease(queue);
    }

    void upload_heights(Record& record) {
        const auto& tile = *record.tile;
        record.sent_floor = tile.floor;
        record.sent_step = tile.step;
        write_layer(heights, record.slot, 0, 0, 0, assets::terrain_samples, assets::terrain_samples, 2, tile.heights.data(), assets::terrain_samples * 2);
    }

    void upload_holes(const Record& record) {
        std::vector<std::uint32_t> words(holes_words, 0);
        const auto& bits = record.tile->holes;
        if (!bits.empty()) std::memcpy(words.data(), bits.data(), (std::min)(bits.size(), words.size() * 4));
        write(device, holes, static_cast<std::uint64_t>(record.slot) * holes_words * 4, words.data(), words.size() * 4);
    }

    void upload_patches(const Record& record) {
        std::vector<PatchGpu> table(cdlod_max_patches);
        const auto& tile = *record.tile;
        for (std::size_t i = 0; i < tile.patches.size() && i < table.size(); ++i) {
            const auto& p = tile.patches[i];
            table[i].uv[0] = p.u0;
            table[i].uv[1] = p.v0;
            table[i].uv[2] = p.du_dx;
            table[i].uv[3] = p.du_dz;
            table[i].more[0] = p.dv_dx;
            table[i].more[1] = p.dv_dz;
        }
        write(device, patches, static_cast<std::uint64_t>(record.slot) * cdlod_max_patches * sizeof(PatchGpu), table.data(), table.size() * sizeof(PatchGpu));
    }

    void upload_weights(const Record& record) {
        if (record.weight_slot < 0) return;
        const auto& tile = *record.tile;
        static const std::vector<std::uint8_t> none(static_cast<std::size_t>(assets::terrain_cells) * assets::terrain_cells * 4, 0);
        for (std::uint32_t k = 0; k < 2; ++k) {
            const auto& map = tile.weights[k].size() == none.size() ? tile.weights[k] : none;
            write_layer(splat, static_cast<std::uint32_t>(record.weight_slot) * 2 + k, 0, 0, 0, assets::terrain_cells, assets::terrain_cells, 4, map.data(),
                        assets::terrain_cells * 4);
        }
    }

    // The arrays for `slots` tiles (all tiles sent again when they grow).
    bool ensure_capacity(const std::uint32_t slots) {
        if (slots <= capacity && heights) return true;
        std::uint32_t grown = (std::max)(capacity, 9u);
        while (grown < slots) grown *= 2;
        WGPUTextureView view = nullptr;
        const auto texture = make_array("terrain own heights", WGPUTextureFormat_R16Uint, assets::terrain_samples, grown, 1, view);
        if (!texture) return false;
        if (heights_view) wgpuTextureViewRelease(heights_view);
        if (heights) wgpuTextureRelease(heights);
        heights = texture;
        heights_view = view;
        for (auto* buffer : {tiles, patches, holes}) {
            if (buffer) wgpuBufferRelease(buffer);
        }
        tiles = make_buffer(device, WGPUBufferUsage_Storage, std::uint64_t{grown} * sizeof(TileGpu), "terrain own tiles");
        patches = make_buffer(device, WGPUBufferUsage_Storage, std::uint64_t{grown} * cdlod_max_patches * sizeof(PatchGpu), "terrain own patches");
        holes = make_buffer(device, WGPUBufferUsage_Storage, std::uint64_t{grown} * holes_words * 4, "terrain own holes");
        capacity = grown;
        slot_used.resize(grown, false);
        for (auto& [_, record] : records) {
            upload_heights(record);
            upload_holes(record);
            upload_patches(record);
        }
        tables_stale = true;
        group_stale = true;
        return true;
    }

    bool ensure_weight_capacity(const std::uint32_t pairs) {
        if (pairs <= weight_capacity && splat && weight_capacity > 0) return true;
        std::uint32_t grown = (std::max)(weight_capacity, 4u);
        while (grown < pairs) grown *= 2;
        WGPUTextureView view = nullptr;
        const auto texture = make_array("terrain own weights", WGPUTextureFormat_RGBA8Unorm, assets::terrain_cells, grown * 2, 1, view);
        if (!texture) return false;
        if (splat_view) wgpuTextureViewRelease(splat_view);
        if (splat) wgpuTextureRelease(splat);
        splat = texture;
        splat_view = view;
        weight_capacity = grown;
        weight_used.resize(grown, false);
        for (const auto& [_, record] : records) upload_weights(record);
        group_stale = true;
        return true;
    }

    // The palette's array for `entries` materials; all sent again.
    bool ensure_palette_capacity(const std::uint32_t count) {
        if (count <= palette_capacity && palette_texture && palette_capacity > 0) return true;
        std::uint32_t grown = (std::max)(palette_capacity, 4u);
        while (grown < count) grown *= 2;
        WGPUTextureView view = nullptr;
        const auto texture = make_array("terrain own palette", WGPUTextureFormat_RGBA8Unorm, palette_size, grown * 3, palette_mips, view);
        if (!texture) return false;
        if (palette_view) wgpuTextureViewRelease(palette_view);
        if (palette_texture) wgpuTextureRelease(palette_texture);
        palette_texture = texture;
        palette_view = view;
        if (layers) wgpuBufferRelease(layers);
        layers = make_buffer(device, WGPUBufferUsage_Storage, std::uint64_t{grown} * sizeof(LayerGpu), "terrain own layers");
        palette_capacity = grown;
        for (std::size_t i = 0; i < palette.size(); ++i) {
            if (palette[i].data) upload_palette(static_cast<std::uint32_t>(i));
        }
        group_stale = true;
        return true;
    }

    void upload_map(const std::uint32_t layer, const Rgba& image) {
        write_layer(palette_texture, layer, 0, 0, 0, image.width, image.height, 4, image.pixels.data(), image.width * 4);
        const auto mips = mip_chain(image);
        std::uint32_t size = image.width;
        for (std::uint32_t mip = 0; mip < mips.size() && mip + 1 < palette_mips; ++mip) {
            size = (std::max)(size / 2, 1u);
            write_layer(palette_texture, layer, mip + 1, 0, 0, size, size, 4, mips[mip].data(), size * 4);
        }
    }

    void upload_palette(const std::uint32_t index) {
        auto& entry = palette[index];
        if (!entry.data || index >= palette_capacity) return;
        upload_map(index * 3, entry.data->base);
        upload_map(index * 3 + 1, entry.data->normal);
        upload_map(index * 3 + 2, entry.data->orm);
        write(device, layers, std::uint64_t{index} * sizeof(LayerGpu), &entry.data->info, sizeof(LayerGpu));
        entry.uploaded = true;
    }

    [[nodiscard]] std::int32_t palette_entry(const std::string& material) {
        const auto path = route.resolve(material);
        if (!path) {
            std::cout << ui::trf("terrain layer '%s': not a path in the route", material.c_str()) << '\n';
            return -1;
        }
        for (std::size_t i = 0; i < palette.size(); ++i) {
            if (palette[i].material.key() == path->key()) return static_cast<std::int32_t>(i);
        }
        PaletteEntry entry;
        entry.material = *path;
        entry.generation = conditions;
        entry.loading = std::async(std::launch::async, [vfs = vfs, file = *path, s = season, w = weather] { const core::LoadSlot load_slot; return load_layer(*vfs, file, s, w); });
        palette.push_back(std::move(entry));
        return static_cast<std::int32_t>(palette.size() - 1);
    }

    void write_tables() {
        if (!tables_stale || !tiles) return;
        std::vector<TileGpu> table(capacity);
        for (const auto& [key, record] : records) {
            auto& t = table[record.slot];
            const auto& tile = *record.tile;
            t.floor = static_cast<float>(tile.floor);
            t.step = static_cast<float>(tile.step);
            t.holes = record.holes ? static_cast<std::int32_t>(record.slot * holes_words) : -1;
            t.weights = record.weight_slot >= 0 ? record.weight_slot * 2 : -1;
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dx = -1; dx <= 1; ++dx) {
                    // Rows north to south: north is z + 1.
                    const auto found = records.find({key.first + dx, key.second - dz});
                    t.neighbours[(dz + 1) * 3 + (dx + 1)] = found != records.end() ? static_cast<std::int32_t>(found->second.slot) : -1;
                }
            }
            t.layer_count = static_cast<std::uint32_t>((std::min)(tile.layers.size(), std::size_t{8}));
            t.patches_per_side = record.patches ? record.patches_per_side : 0;
            // A converted tile (MSTS's patches): its heights were 8 m apart,
            // its normals taken over 8 m as MSTS's.
            t.normal_cells = record.patches ? 4 : 1;
            for (std::uint32_t i = 0; i < t.layer_count; ++i) {
                t.palette[i] = i < record.palette.size() ? record.palette[i] : -1;
                t.tiling[i] = tile.layers[i].tiling;
                t.blend[i] = tile.layers[i].height_blend;
            }
        }
        write(device, tiles, 0, table.data(), table.size() * sizeof(TileGpu));
        tables_stale = false;
    }

    bool ensure_nodes(const std::uint64_t count) {
        if (nodes && count <= node_capacity) return true;
        std::uint64_t grown = (std::max)(node_capacity, std::uint64_t{8192});
        while (grown < count) grown *= 2;
        if (nodes) wgpuBufferRelease(nodes);
        nodes = make_buffer(device, WGPUBufferUsage_Storage, grown * sizeof(NodeGpu), "terrain own nodes");
        node_capacity = grown;
        group_stale = true;
        return nodes != nullptr;
    }

    // Group 3 (the colour pass) / 1 (the depth passes).
    void make_group() {
        if (!group_stale) return;
        if (group) wgpuBindGroupRelease(group);
        group = nullptr;
        if (!heights_view || !tiles || !nodes || !patches || !holes || !splat_view || !palette_view || !layers) return;
        std::array<WGPUBindGroupEntry, 9> bound{};
        bound[0] = {.binding = 0, .textureView = heights_view};
        bound[1] = {.binding = 1, .buffer = tiles, .size = WGPU_WHOLE_SIZE};
        bound[2] = {.binding = 2, .buffer = nodes, .size = WGPU_WHOLE_SIZE};
        bound[3] = {.binding = 3, .buffer = patches, .size = WGPU_WHOLE_SIZE};
        bound[4] = {.binding = 4, .buffer = holes, .size = WGPU_WHOLE_SIZE};
        bound[5] = {.binding = 5, .textureView = splat_view};
        bound[6] = {.binding = 6, .textureView = palette_view};
        bound[7] = {.binding = 7, .buffer = layers, .size = WGPU_WHOLE_SIZE};
        bound[8] = {.binding = 8, .sampler = clamp_sampler};
        const WGPUBindGroupDescriptor descriptor{.label = name_of("terrain own"), .layout = group_layout, .entryCount = bound.size(),
                                                 .entries = bound.data()};
        group = wgpuDeviceCreateBindGroup(device, &descriptor);
        group_stale = false;
    }

    void make_neighbours_stale() { tables_stale = true; }
};

namespace {

[[nodiscard]] WGPUBindGroupLayout make_group_layout(const WGPUDevice device) {
    std::array<WGPUBindGroupLayoutEntry, 9> entries{};
    constexpr auto both = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[0].binding = 0;
    entries[0].visibility = both;
    entries[0].texture = {.sampleType = WGPUTextureSampleType_Uint, .viewDimension = WGPUTextureViewDimension_2DArray};
    for (std::uint32_t b : {1u, 2u, 3u, 4u, 7u}) {
        entries[b].binding = b;
        entries[b].visibility = both;
        entries[b].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    }
    entries[5].binding = 5;
    entries[5].visibility = both;
    entries[5].texture = {.sampleType = WGPUTextureSampleType_Float, .viewDimension = WGPUTextureViewDimension_2DArray};
    entries[6].binding = 6;
    entries[6].visibility = both;
    entries[6].texture = {.sampleType = WGPUTextureSampleType_Float, .viewDimension = WGPUTextureViewDimension_2DArray};
    entries[8].binding = 8;
    entries[8].visibility = both;
    entries[8].sampler.type = WGPUSamplerBindingType_Filtering;
    const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
    return wgpuDeviceCreateBindGroupLayout(device, &descriptor);
}

[[nodiscard]] std::string with_group(std::string code, const char* group) {
    const std::string mark = "CDLOD_GROUP";
    for (auto at = code.find(mark); at != std::string::npos; at = code.find(mark, at)) code.replace(at, mark.size(), group);
    return code;
}

[[nodiscard]] WGPUShaderModule make_module(const WGPUDevice device, const std::string& code, const char* label) {
    const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = {.data = code.data(), .length = code.size()}};
    const WGPUShaderModuleDescriptor descriptor{.nextInChain = &source.chain, .label = name_of(label)};
    return detail::create_own_shader_module(device, &descriptor);
}

constexpr WGPUVertexAttribute grid_attribute{.format = WGPUVertexFormat_Float32x2, .offset = 0, .shaderLocation = 0};
constexpr WGPUVertexBufferLayout grid_layout{
    .stepMode = WGPUVertexStepMode_Vertex, .arrayStride = 2 * sizeof(float), .attributeCount = 1, .attributes = &grid_attribute};
constexpr WGPUStencilFaceState keep{
    .compare = WGPUCompareFunction_Always, .failOp = WGPUStencilOperation_Keep, .depthFailOp = WGPUStencilOperation_Keep, .passOp = WGPUStencilOperation_Keep};

} // namespace

CdlodTerrain::CdlodTerrain(const WGPUDevice device, const WGPUTextureFormat target_format, const Layouts& layouts,
                           std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route)
    : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.device = device;
    impl.vfs = std::move(vfs);
    impl.route = std::move(route);
    impl.layouts = layouts;
    impl.group_layout = make_group_layout(device);

    const WGPUSamplerDescriptor clamp{
        .addressModeU = WGPUAddressMode_ClampToEdge,
        .addressModeV = WGPUAddressMode_ClampToEdge,
        .addressModeW = WGPUAddressMode_ClampToEdge,
        .magFilter = WGPUFilterMode_Linear,
        .minFilter = WGPUFilterMode_Linear,
        .mipmapFilter = WGPUMipmapFilterMode_Nearest,
        .lodMaxClamp = 32.0f,
        .maxAnisotropy = 1,
    };
    impl.clamp_sampler = wgpuDeviceCreateSampler(device, &clamp);

    const auto vertices = cdlod_grid_vertices();
    const auto indices = cdlod_grid_indices();
    impl.grid_vertices = make_buffer(device, WGPUBufferUsage_Vertex, vertices.size() * sizeof(float), "terrain own grid");
    impl.grid_indices = make_buffer(device, WGPUBufferUsage_Index, indices.size() * sizeof(std::uint16_t), "terrain own grid indices");
    write(device, impl.grid_vertices, 0, vertices.data(), vertices.size() * sizeof(float));
    write(device, impl.grid_indices, 0, indices.data(), indices.size() * sizeof(std::uint16_t));

    // The weights and the palette stand in at their least until a tile wants them.
    impl.ensure_weight_capacity(1);
    impl.ensure_palette_capacity(1);
    impl.ensure_nodes(1);

    // The colour pass: terrain/terrain's functions, the heights in group 3.
    const auto colour_code = std::string(shader_code("common/light_shapes")) + shader_code("common/effects_struct") + shader_code("common/mist") + shader_code("common/effects_main") + wet_code()
        + ray_shadow_code() + shader_code("common/fog_ring") + shader_code("common/pbr") + shader_code("terrain/terrain")
        + with_group(shader_code("terrain/cdlod_heights"), "3") + shader_code("terrain/cdlod");
    if (const auto module = make_module(device, colour_code, "terrain own")) {
        const std::array<WGPUBindGroupLayout, 4> groups{layouts.material, layouts.frame, layouts.effects, impl.group_layout};
        const WGPUPipelineLayoutDescriptor layout_descriptor{.bindGroupLayoutCount = groups.size(), .bindGroupLayouts = groups.data()};
        const auto layout = wgpuDeviceCreatePipelineLayout(device, &layout_descriptor);
        WGPUDepthStencilState depth{
            .format = depth_format,
            .depthWriteEnabled = WGPUOptionalBool_True,
            .depthCompare = depth_nearer_or_equal,
            .stencilFront = keep,
            .stencilBack = keep,
            .stencilReadMask = ~0u,
            .stencilWriteMask = ~0u,
        };
        const WGPUColorTargetState target{.format = target_format, .writeMask = WGPUColorWriteMask_All};
        for (int variant = 0; variant < 4; ++variant) {
            const int experimental = variant & 1, holes = variant >> 1;
            // The new renderer's after the solid models, as MSTS's tiles (create_pipeline).
            depth.depthCompare = experimental ? depth_nearer : depth_nearer_or_equal;
            const std::array<WGPUConstantEntry, 4> constants{{
                {.key = name_of("experimental"), .value = experimental ? 1.0 : 0.0},
                {.key = name_of("hdr_output"), .value = scene_hdr() ? 1.0 : 0.0},
                {.key = name_of("lod_view"), .value = terrain_lod_view() ? 1.0 : 0.0},
                {.key = name_of("holes"), .value = holes ? 1.0 : 0.0},
            }};
            const WGPUFragmentState fragment{.module = module, .entryPoint = name_of("fs_cdlod"), .constantCount = constants.size(),
                                             .constants = constants.data(), .targetCount = 1, .targets = &target};
            const WGPURenderPipelineDescriptor descriptor{
                .label = name_of("terrain own"),
                .layout = layout,
                .vertex = {.module = module, .entryPoint = name_of("vs_cdlod"), .bufferCount = 1, .buffers = &grid_layout},
                .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
                .depthStencil = &depth,
                .multisample = scene_multisample(),
                .fragment = &fragment,
            };
            impl.colour[experimental][holes] = wgpuDeviceCreateRenderPipeline(device, &descriptor);
        }
        wgpuPipelineLayoutRelease(layout);
        wgpuShaderModuleRelease(module);
    }

    // The depth passes: the depth uniform in group 0, the heights in group 1.
    const auto depth_code = with_group(shader_code("terrain/cdlod_heights"), "1") + shader_code("terrain/cdlod_depth");
    if (const auto module = make_module(device, depth_code, "terrain own depth")) {
        const std::array<WGPUBindGroupLayout, 2> groups{layouts.depth, impl.group_layout};
        const WGPUPipelineLayoutDescriptor layout_descriptor{.bindGroupLayoutCount = groups.size(), .bindGroupLayouts = groups.data()};
        const auto layout = wgpuDeviceCreatePipelineLayout(device, &layout_descriptor);
        for (int kind = 0; kind < 4; ++kind) {
            const bool shadow = kind == 0, surfaces = kind == 2, pick = kind == 3;
            for (int holed = 0; holed < 2; ++holed) {
                const WGPUDepthStencilState depth{
                    .format = depth_format,
                    .depthWriteEnabled = WGPUOptionalBool_True,
                    .depthCompare = shadow ? WGPUCompareFunction_LessEqual : depth_nearer_or_equal,
                    .stencilFront = keep,
                    .stencilBack = keep,
                    .stencilReadMask = ~0u,
                    .stencilWriteMask = ~0u,
                    .depthBias = shadow ? 2 : 0,
                    .depthBiasSlopeScale = shadow ? 2.0f : 0.0f,
                    .depthBiasClamp = 0.0f,
                };
                const WGPUColorTargetState id_target{.format = pick ? pick_format : surfaces_format, .writeMask = WGPUColorWriteMask_All};
                WGPUFragmentState fragment{.module = module, .targetCount = 0, .targets = nullptr};
                if (pick || surfaces) {
                    fragment.entryPoint = name_of(pick ? "fs_cdlod_pick" : "fs_cdlod_surfaces");
                    fragment.targetCount = 1;
                    fragment.targets = &id_target;
                } else {
                    fragment.entryPoint = name_of("fs_cdlod_holes");
                }
                const bool with_fragment = pick || surfaces || holed;
                const WGPURenderPipelineDescriptor descriptor{
                    .label = name_of("terrain own depth"),
                    .layout = layout,
                    .vertex = {.module = module, .entryPoint = name_of("vs_cdlod_depth"), .bufferCount = 1, .buffers = &grid_layout},
                    .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
                    .depthStencil = &depth,
                    .multisample = {.count = 1, .mask = ~0u, .alphaToCoverageEnabled = false},
                    .fragment = with_fragment ? &fragment : nullptr,
                };
                impl.depth[kind][holed] = wgpuDeviceCreateRenderPipeline(device, &descriptor);
            }
        }
        wgpuPipelineLayoutRelease(layout);
        wgpuShaderModuleRelease(module);
    }
}

CdlodTerrain::~CdlodTerrain() = default;

bool CdlodTerrain::ready() const noexcept {
    return impl_ && impl_->colour[0][0] && impl_->colour[1][0] && impl_->colour[0][1] && impl_->colour[1][1] && impl_->depth[0][0] && impl_->depth[1][0] && impl_->grid_vertices && impl_->grid_indices
        && impl_->group_layout;
}

void CdlodTerrain::add_tile(std::shared_ptr<const assets::TerrainTile> tile) {
    if (!tile || tile->heights.size() != static_cast<std::size_t>(assets::terrain_samples) * assets::terrain_samples) return;
    auto& impl = *impl_;
    const TileKey key{tile->tile_x, tile->tile_z};
    auto found = impl.records.find(key);
    if (found == impl.records.end()) {
        // A free slot, the arrays grown for it.
        std::uint32_t slot = 0;
        while (slot < impl.slot_used.size() && impl.slot_used[slot]) ++slot;
        if (!impl.ensure_capacity(slot + 1)) {
            std::cout << ui::trf("terrain tile %d %d: no GPU memory for its heights", key.first, key.second) << '\n';
            return;
        }
        impl.slot_used[slot] = true;
        found = impl.records.emplace(key, Impl::Record{.slot = slot}).first;
        impl.make_neighbours_stale();
    }
    auto& record = found->second;
    if (record.weight_slot >= 0 && static_cast<std::size_t>(record.weight_slot) < impl.weight_used.size())
        impl.weight_used[static_cast<std::size_t>(record.weight_slot)] = false;
    record.weight_slot = -1;
    record.tile = std::move(tile);
    const auto& own = *record.tile;
    record.exact = cdlod_exact_levels(own);
    record.holes = !own.holes.empty() && std::any_of(own.holes.begin(), own.holes.end(), [](const std::uint8_t b) { return b != 0; });
    record.patches_per_side = own.patches_per_side;
    // MSTS's patches drawn when each is a whole number of the coarsest
    // level's steps (16 cells): 1 to 64 a side, a power of two.
    const auto pps = own.patches_per_side;
    record.patches = pps > 0 && pps <= 16 && (pps & (pps - 1)) == 0 && own.patches.size() == static_cast<std::size_t>(pps) * pps;
    if (pps > 0 && !record.patches) {
        std::cout << ui::trf("terrain tile %d %d: its %u patches a side are not drawn (1 to 16, a power of two)", key.first, key.second, pps) << '\n';
    }
    record.palette.clear();
    for (const auto& layer : own.layers) record.palette.push_back(impl.palette_entry(layer.material));
    if (!own.layers.empty() && (!own.weights[0].empty() || !own.weights[1].empty())) {
        std::uint32_t pair = 0;
        while (pair < impl.weight_used.size() && impl.weight_used[pair]) ++pair;
        if (impl.ensure_weight_capacity(pair + 1)) {
            impl.weight_used[pair] = true;
            record.weight_slot = static_cast<std::int32_t>(pair);
        }
    }
    impl.upload_heights(record);
    impl.upload_holes(record);
    impl.upload_patches(record);
    impl.upload_weights(record);
    impl.tables_stale = true;
}

void CdlodTerrain::remove_tile(const TileKey key) {
    auto& impl = *impl_;
    const auto found = impl.records.find(key);
    if (found == impl.records.end()) return;
    if (found->second.slot < impl.slot_used.size()) impl.slot_used[found->second.slot] = false;
    if (found->second.weight_slot >= 0 && static_cast<std::size_t>(found->second.weight_slot) < impl.weight_used.size())
        impl.weight_used[static_cast<std::size_t>(found->second.weight_slot)] = false;
    impl.records.erase(found);
    impl.tables_stale = true;
}

void CdlodTerrain::update_heights(std::shared_ptr<const assets::TerrainTile> tile, const std::uint32_t row0, const std::uint32_t column0,
                                  const std::uint32_t rows, const std::uint32_t columns) {
    if (!tile) return;
    auto& impl = *impl_;
    const auto found = impl.records.find({tile->tile_x, tile->tile_z});
    if (found == impl.records.end()) {
        add_tile(std::move(tile));
        return;
    }
    auto& record = found->second;
    const bool same_scale = record.sent_floor == tile->floor && record.sent_step == tile->step;
    record.tile = std::move(tile);
    if (!same_scale) {
        // Another floor or step: every sample's number changed.
        record.exact = cdlod_exact_levels(*record.tile);
        impl.upload_heights(record);
        impl.tables_stale = true;
        return;
    }
    update_cdlod_exact_levels(*record.tile, record.exact, row0, column0, rows, columns);
    // The cells' samples, their far edges in.
    const auto r0 = (std::min)(row0, assets::terrain_cells), c0 = (std::min)(column0, assets::terrain_cells);
    const auto r1 = (std::min)(row0 + rows, assets::terrain_cells), c1 = (std::min)(column0 + columns, assets::terrain_cells);
    const auto width = c1 - c0 + 1, height = r1 - r0 + 1;
    std::vector<std::uint16_t> part(static_cast<std::size_t>(width) * height);
    for (std::uint32_t r = 0; r < height; ++r) {
        std::memcpy(part.data() + static_cast<std::size_t>(r) * width,
                    record.tile->heights.data() + static_cast<std::size_t>(r0 + r) * assets::terrain_samples + c0, width * 2);
    }
    impl.write_layer(impl.heights, record.slot, 0, c0, r0, width, height, 2, part.data(), width * 2);
}

void CdlodTerrain::update_cells(std::shared_ptr<const assets::TerrainTile> tile, const std::uint32_t row0, const std::uint32_t column0,
                                const std::uint32_t rows, const std::uint32_t columns) {
    if (!tile) return;
    auto& impl = *impl_;
    const auto found = impl.records.find({tile->tile_x, tile->tile_z});
    if (found == impl.records.end()) {
        add_tile(std::move(tile));
        return;
    }
    auto& record = found->second;
    // Weights where it had none, or other layers: the tile in again (its
    // weights' slot, its palette).
    const bool weighted = !tile->layers.empty() && (!tile->weights[0].empty() || !tile->weights[1].empty());
    if ((weighted && record.weight_slot < 0) || record.palette.size() != tile->layers.size()) {
        add_tile(std::move(tile));
        return;
    }
    record.tile = std::move(tile);
    const auto& own = *record.tile;
    const bool holes = !own.holes.empty() && std::any_of(own.holes.begin(), own.holes.end(), [](const std::uint8_t b) { return b != 0; });
    if (holes != record.holes) impl.tables_stale = true;
    record.holes = holes;
    impl.upload_holes(record);
    if (record.weight_slot < 0) return;
    const auto c0 = (std::min)(column0, assets::terrain_cells - 1), r0 = (std::min)(row0, assets::terrain_cells - 1);
    const auto c1 = (std::min)(column0 + columns, assets::terrain_cells), r1 = (std::min)(row0 + rows, assets::terrain_cells);
    if (c1 <= c0 || r1 <= r0) return;
    const auto width = c1 - c0, height = r1 - r0;
    std::vector<std::uint8_t> part(static_cast<std::size_t>(width) * height * 4, 0);
    for (std::uint32_t k = 0; k < 2; ++k) {
        const auto& map = own.weights[k];
        const bool present = map.size() == static_cast<std::size_t>(assets::terrain_cells) * assets::terrain_cells * 4;
        for (std::uint32_t r = 0; r < height; ++r) {
            if (present)
                std::memcpy(part.data() + static_cast<std::size_t>(r) * width * 4,
                            map.data() + (static_cast<std::size_t>(r0 + r) * assets::terrain_cells + c0) * 4, static_cast<std::size_t>(width) * 4);
            else
                std::memset(part.data() + static_cast<std::size_t>(r) * width * 4, 0, static_cast<std::size_t>(width) * 4);
        }
        impl.write_layer(impl.splat, static_cast<std::uint32_t>(record.weight_slot) * 2 + k, 0, c0, r0, width, height, 4, part.data(), width * 4);
    }
}

bool CdlodTerrain::has(const TileKey key) const noexcept {
    return impl_->records.contains(key);
}

std::shared_ptr<const assets::TerrainTile> CdlodTerrain::tile(const TileKey key) const {
    const auto found = impl_->records.find(key);
    return found == impl_->records.end() ? nullptr : found->second.tile;
}

std::size_t CdlodTerrain::tile_count() const noexcept {
    return impl_->records.size();
}

void CdlodTerrain::set_conditions(const rts::Season season, const rts::Weather weather) {
    auto& impl = *impl_;
    if (impl.season == season && impl.weather == weather) return;
    impl.season = season;
    impl.weather = weather;
    ++impl.conditions;
    // The layers loaded again for them (the old ones drawn meanwhile).
    for (auto& entry : impl.palette) {
        if (entry.loading.valid()) entry.loading.wait();
        entry.generation = impl.conditions;
        entry.loading = std::async(std::launch::async, [vfs = impl.vfs, file = entry.material, s = season, w = weather] { const core::LoadSlot load_slot; return load_layer(*vfs, file, s, w); });
    }
}

void CdlodTerrain::update() {
    auto& impl = *impl_;
    for (std::size_t i = 0; i < impl.palette.size(); ++i) {
        auto& entry = impl.palette[i];
        if (!is_ready(entry.loading)) continue;
        auto data = core::guarded_job([&] { return entry.loading.get(); }, [&](const std::string& what) { return failed_layer(entry.material, what); });
        for (const auto& message : data.messages) std::cout << ui::trf("terrain layer: %s", message.c_str()) << '\n';
        entry.data = std::move(data);
        if (impl.ensure_palette_capacity(static_cast<std::uint32_t>(impl.palette.size()))) impl.upload_palette(static_cast<std::uint32_t>(i));
    }
    impl.write_tables();
    impl.make_group();
}

void CdlodTerrain::select(const std::function<glm::dvec3(TileKey)>& eye_local) {
    OPENRTS_ZONE("terrain: own tiles' nodes");
    auto& impl = *impl_;
    auto& entries = impl.entries;
    entries.clear();
    triangles_ = 0;
    for (auto& [key, record] : impl.records) {
        record.areas = select_cdlod(*record.tile, eye_local(key), impl.ranges, &record.exact);
        record.first_entry = static_cast<std::uint32_t>(entries.size());
        for (const auto& area : record.areas) {
            entries.push_back({.column = area.column,
                               .row = area.row,
                               .step = area.step(),
                               .slot = record.slot,
                               .morph_start = impl.ranges.morph_start(area.level),
                               .morph_end = impl.ranges.morph_end(area.level)});
            triangles_ += area.cell_count * 2ull;
        }
    }
    depth_entries_ = entries.size();
    // Room for the colour passes' entries after them (a patch an entry).
    impl.ensure_nodes(entries.size() * 8 + 1024);
    write(impl.device, impl.nodes, 0, entries.data(), entries.size() * sizeof(NodeGpu));
    impl.write_tables();
    impl.make_group();
}

void CdlodTerrain::begin_colour() {
    auto& impl = *impl_;
    // A frame without select (no update): its passes' entries made again.
    if (impl.entries.size() > (std::size_t{1} << 20)) impl.entries.resize(depth_entries_);
    impl.colour_first = impl.entries.size();
}

void CdlodTerrain::colour_draws(const TileKey key, const Frustum& frustum, const glm::vec3& tile_offset,
                                const std::function<std::uint32_t(const glm::vec3&, float)>& ring_of, std::vector<ColourDraw>& out) {
    auto& impl = *impl_;
    const auto found = impl.records.find(key);
    if (found == impl.records.end()) return;
    const auto& record = found->second;
    for (const auto& area : record.areas) {
        const glm::vec3 centre = tile_offset + glm::vec3{area.centre[0], area.centre[1], area.centre[2]};
        if (!frustum.intersects_sphere(centre, area.radius)) continue;
        const auto ring = ring_of(centre, area.radius);
        NodeGpu entry{.column = area.column,
                      .row = area.row,
                      .step = area.step(),
                      .slot = record.slot,
                      .morph_start = impl.ranges.morph_start(area.level),
                      .morph_end = impl.ranges.morph_end(area.level),
                      .ring = ring};
        if (!record.patches) {
            out.push_back({.first_index = area.first_cell * 6,
                           .index_count = area.cell_count * 6,
                           .instance = static_cast<std::uint32_t>(impl.entries.size())});
            impl.entries.push_back(entry);
            continue;
        }
        // A draw a patch: its cells a square of the grid, a run in Morton order.
        const std::uint32_t patch_cells = assets::terrain_cells / record.patches_per_side; // 2 m cells a side
        const std::uint32_t side = area.cell_count == cdlod_grid_cells ? cdlod_grid : cdlod_grid / 2;
        const std::uint32_t block = std::clamp(patch_cells >> area.level, 1u, side); // grid cells a side
        // The area's first cell in the grid.
        std::uint32_t gx = 0, gy = 0;
        for (std::uint32_t bit = 0; bit < 8; ++bit) {
            gx |= ((area.first_cell >> (2 * bit)) & 1u) << bit;
            gy |= ((area.first_cell >> (2 * bit + 1)) & 1u) << bit;
        }
        for (std::uint32_t by = gy; by < gy + side; by += block) {
            for (std::uint32_t bx = gx; bx < gx + side; bx += block) {
                const std::uint32_t column = area.column + bx * area.step();
                const std::uint32_t row = area.row + by * area.step();
                entry.patch_index = (row / patch_cells) * record.patches_per_side + column / patch_cells;
                out.push_back({.first_index = cdlod_morton(bx, by) * 6,
                               .index_count = block * block * 6,
                               .instance = static_cast<std::uint32_t>(impl.entries.size()),
                               .patch = static_cast<std::int32_t>(entry.patch_index)});
                impl.entries.push_back(entry);
            }
        }
    }
}

void CdlodTerrain::end_colour() {
    auto& impl = *impl_;
    if (impl.entries.size() == impl.colour_first) return;
    if (impl.nodes && impl.entries.size() <= impl.node_capacity) {
        write(impl.device, impl.nodes, impl.colour_first * sizeof(NodeGpu), impl.entries.data() + impl.colour_first,
              (impl.entries.size() - impl.colour_first) * sizeof(NodeGpu));
    } else {
        // A new buffer: all this frame's entries in it (the passes before
        // drew with the old one, kept by their group).
        impl.ensure_nodes(impl.entries.size());
        write(impl.device, impl.nodes, 0, impl.entries.data(), impl.entries.size() * sizeof(NodeGpu));
    }
    impl.make_group();
}

void CdlodTerrain::bind_colour(const WGPURenderPassEncoder pass, const bool experimental) {
    auto& impl = *impl_;
    wgpuRenderPassEncoderSetPipeline(pass, impl.colour[experimental ? 1 : 0][0]);
    wgpuRenderPassEncoderSetBindGroup(pass, 3, impl.group, 0, nullptr);
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0, impl.grid_vertices, 0, WGPU_WHOLE_SIZE);
    wgpuRenderPassEncoderSetIndexBuffer(pass, impl.grid_indices, WGPUIndexFormat_Uint16, 0, WGPU_WHOLE_SIZE);
}

WGPURenderPipeline CdlodTerrain::colour_pipeline(const TileKey key, const bool experimental) const {
    const auto& impl = *impl_;
    const auto found = impl.records.find(key);
    const bool holes = found != impl.records.end() && found->second.holes;
    return impl.colour[experimental ? 1 : 0][holes ? 1 : 0];
}

void CdlodTerrain::draw(const WGPURenderPassEncoder pass, const ColourDraw& draw) {
    wgpuRenderPassEncoderDrawIndexed(pass, draw.index_count, 1, draw.first_index, 0, draw.instance);
}

void CdlodTerrain::draw_depth(const WGPURenderPassEncoder pass, const TileKey key, const Frustum& frustum, const glm::vec3& tile_offset,
                              const DepthPassKind kind) {
    auto& impl = *impl_;
    const auto found = impl.records.find(key);
    if (found == impl.records.end() || !impl.group) return;
    const auto& record = found->second;
    const int which = kind == DepthPassKind::pick              ? 3
                      : kind == DepthPassKind::camera_surfaces ? 2
                      : kind == DepthPassKind::camera          ? 1
                                                               : 0;
    const auto pipeline = impl.depth[which][record.holes ? 1 : 0];
    if (!pipeline) return;
    bool bound = false;
    for (std::size_t i = 0; i < record.areas.size(); ++i) {
        const auto& area = record.areas[i];
        if (!frustum.intersects_sphere(tile_offset + glm::vec3{area.centre[0], area.centre[1], area.centre[2]}, area.radius)) continue;
        if (!bound) {
            wgpuRenderPassEncoderSetPipeline(pass, pipeline);
            wgpuRenderPassEncoderSetBindGroup(pass, 1, impl.group, 0, nullptr);
            wgpuRenderPassEncoderSetVertexBuffer(pass, 0, impl.grid_vertices, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderSetIndexBuffer(pass, impl.grid_indices, WGPUIndexFormat_Uint16, 0, WGPU_WHOLE_SIZE);
            bound = true;
        }
        wgpuRenderPassEncoderDrawIndexed(pass, area.cell_count * 6, 1, area.first_cell * 6, 0, record.first_entry + static_cast<std::uint32_t>(i));
    }
}

std::optional<std::vector<glm::vec3>> CdlodTerrain::layer_albedo(const TileKey key) const {
    const auto& impl = *impl_;
    const auto found = impl.records.find(key);
    if (found == impl.records.end()) return std::nullopt;
    const auto& record = found->second;
    const auto& tile = *record.tile;
    if (tile.layers.empty()) return std::nullopt;
    std::vector<glm::vec3> means;
    for (const auto index : record.palette) {
        if (index < 0) {
            means.push_back(glm::vec3{0.2f});
            continue;
        }
        const auto& entry = impl.palette[static_cast<std::size_t>(index)];
        if (!entry.data) return std::nullopt;
        means.push_back(entry.data->mean);
    }
    constexpr std::uint32_t per_side = 16, cells = assets::terrain_cells / per_side;
    std::vector<glm::vec3> out(per_side * per_side, glm::vec3{0.0f});
    for (std::uint32_t pr = 0; pr < per_side; ++pr) {
        for (std::uint32_t pc = 0; pc < per_side; ++pc) {
            std::array<double, 8> sums{};
            // Every 4th cell's weights (enough for a mean).
            for (std::uint32_t r = pr * cells; r < (pr + 1) * cells; r += 4) {
                for (std::uint32_t c = pc * cells; c < (pc + 1) * cells; c += 4) {
                    const auto at = (static_cast<std::size_t>(r) * assets::terrain_cells + c) * 4;
                    for (std::uint32_t k = 0; k < 8; ++k) {
                        const auto& map = tile.weights[k / 4];
                        sums[k] += map.empty() ? (k == 0 && tile.weights[0].empty() ? 255.0 : 0.0) : map[at + k % 4];
                    }
                }
            }
            double total = 0.0;
            glm::dvec3 colour{0.0};
            for (std::size_t k = 0; k < means.size() && k < 8; ++k) {
                total += sums[k];
                colour += glm::dvec3(means[k]) * sums[k];
            }
            out[static_cast<std::size_t>(pr) * per_side + pc] = total > 0.0 ? glm::vec3(colour / total) : glm::vec3{0.2f};
        }
    }
    return out;
}

std::uint64_t CdlodTerrain::gpu_bytes() const noexcept {
    const auto& impl = *impl_;
    std::uint64_t bytes = std::uint64_t{impl.capacity} * (assets::terrain_samples * assets::terrain_samples * 2ull + sizeof(TileGpu)
                                                          + cdlod_max_patches * sizeof(PatchGpu) + holes_words * 4ull);
    bytes += std::uint64_t{impl.weight_capacity} * 2 * assets::terrain_cells * assets::terrain_cells * 4ull;
    bytes += std::uint64_t{impl.palette_capacity} * 3 * palette_size * palette_size * 4ull * 4 / 3;
    bytes += impl.node_capacity * sizeof(NodeGpu);
    return bytes;
}

std::size_t CdlodTerrain::pending_loads() const noexcept {
    std::size_t count = 0;
    for (const auto& entry : impl_->palette) count += entry.loading.valid() ? 1 : 0;
    return count;
}

} // namespace openrts::renderer::detail
#endif
