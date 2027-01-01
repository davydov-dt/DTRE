// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/terrain_tile.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <limits>
#include <sstream>

#include <openrts/core/json5.hpp>
#include <openrts/formats/png_file.hpp>

#include "binary_io.hpp"

namespace openrts::assets {

namespace json5 = core::json5;
using detail::Reader;
using detail::Writer;

namespace {

constexpr std::size_t sample_count = static_cast<std::size_t>(terrain_samples) * terrain_samples;
constexpr std::size_t cell_count = static_cast<std::size_t>(terrain_cells) * terrain_cells;
constexpr std::size_t mask_bytes = cell_count / 8;
constexpr std::size_t weight_bytes = cell_count * 4;
constexpr std::uint32_t leaves = terrain_cells / terrain_leaf_cells; // a side

constexpr std::uint32_t head_code = fourcc("HEAD");
constexpr std::uint32_t heights_code = fourcc("HGHT");
constexpr std::uint32_t min_max_code = fourcc("MNMX");
constexpr std::uint32_t holes_code = fourcc("HOLE");
constexpr std::uint32_t layers_code = fourcc("LAYR");
constexpr std::uint32_t weights0_code = fourcc("WGT0");
constexpr std::uint32_t weights1_code = fourcc("WGT1");
constexpr std::uint32_t water_code = fourcc("WATR");
constexpr std::uint32_t patch_shaders_code = fourcc("PSHD");
constexpr std::uint32_t patches_code = fourcc("PTCH");

constexpr std::string_view format_name = "openrts-terrain/1";

[[nodiscard]] std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// A leaf's min/max: its 65 x 65 samples (edges in).
[[nodiscard]] std::array<std::uint16_t, 2> leaf_min_max(const TerrainTile& tile, const std::uint32_t leaf_row, const std::uint32_t leaf_column) {
    std::uint16_t low = std::numeric_limits<std::uint16_t>::max(), high = 0;
    for (std::uint32_t r = leaf_row * terrain_leaf_cells; r <= (leaf_row + 1) * terrain_leaf_cells; ++r) {
        const auto* row = tile.heights.data() + static_cast<std::size_t>(r) * terrain_samples;
        for (std::uint32_t c = leaf_column * terrain_leaf_cells; c <= (leaf_column + 1) * terrain_leaf_cells; ++c) {
            low = (std::min)(low, row[c]);
            high = (std::max)(high, row[c]);
        }
    }
    return {low, high};
}

// The levels above the leaves, from them.
void min_max_upper(TerrainMinMax& tree) {
    tree.levels.resize(1);
    for (std::uint32_t side = leaves; side > 1; side /= 2) {
        const auto& below = tree.levels.back();
        std::vector<std::array<std::uint16_t, 2>> level(static_cast<std::size_t>(side / 2) * (side / 2));
        for (std::uint32_t r = 0; r < side / 2; ++r) {
            for (std::uint32_t c = 0; c < side / 2; ++c) {
                std::array<std::uint16_t, 2> node{std::numeric_limits<std::uint16_t>::max(), 0};
                for (std::uint32_t dr = 0; dr < 2; ++dr) {
                    for (std::uint32_t dc = 0; dc < 2; ++dc) {
                        const auto& child = below[static_cast<std::size_t>(r * 2 + dr) * side + c * 2 + dc];
                        node[0] = (std::min)(node[0], child[0]);
                        node[1] = (std::max)(node[1], child[1]);
                    }
                }
                level[static_cast<std::size_t>(r) * (side / 2) + c] = node;
            }
        }
        tree.levels.push_back(std::move(level));
    }
}

[[nodiscard]] std::string number(const double value) { return json5::number(value); }
[[nodiscard]] std::string single(const float value) { return json5::number(value, true); }

// A cell mask from an image's red (over 127: on); empty when no cell is.
[[nodiscard]] std::vector<std::uint8_t> mask_from(const formats::PngImage& image) {
    std::vector<std::uint8_t> mask(mask_bytes, 0);
    bool any = false;
    for (std::uint32_t r = 0; r < terrain_cells; ++r) {
        for (std::uint32_t c = 0; c < terrain_cells; ++c) {
            if (image.pixels[(static_cast<std::size_t>(r) * terrain_cells + c) * 4] > 127) {
                set_cell_bit(mask, r, c, true);
                any = true;
            }
        }
    }
    if (!any) mask.clear();
    return mask;
}

// A cell mask as a black and white PNG.
[[nodiscard]] std::string mask_png(const std::vector<std::uint8_t>& mask) {
    std::vector<std::uint8_t> rgba(weight_bytes, 0);
    for (std::uint32_t r = 0; r < terrain_cells; ++r) {
        for (std::uint32_t c = 0; c < terrain_cells; ++c) {
            auto* pixel = rgba.data() + (static_cast<std::size_t>(r) * terrain_cells + c) * 4;
            const std::uint8_t v = cell_bit(mask, r, c) ? 255 : 0;
            pixel[0] = pixel[1] = pixel[2] = v;
            pixel[3] = 255;
        }
    }
    return formats::encode_png(terrain_cells, terrain_cells, rgba);
}

} // namespace

bool cell_bit(const std::vector<std::uint8_t>& mask, const std::uint32_t row, const std::uint32_t column) noexcept {
    const auto at = static_cast<std::size_t>(row) * terrain_cells + column;
    return at / 8 < mask.size() && (mask[at / 8] >> (at % 8) & 1) != 0;
}

void set_cell_bit(std::vector<std::uint8_t>& mask, const std::uint32_t row, const std::uint32_t column, const bool on) {
    if (mask.size() != mask_bytes) mask.assign(mask_bytes, 0);
    const auto at = static_cast<std::size_t>(row) * terrain_cells + column;
    if (on) mask[at / 8] = static_cast<std::uint8_t>(mask[at / 8] | (1u << (at % 8)));
    else mask[at / 8] = static_cast<std::uint8_t>(mask[at / 8] & ~(1u << (at % 8)));
}

bool TerrainTile::hole(const std::uint32_t row, const std::uint32_t column) const noexcept { return cell_bit(holes, row, column); }

bool TerrainTile::water_at(const std::uint32_t row, const std::uint32_t column) const noexcept {
    return water && cell_bit(water->mask, row, column);
}

float TerrainTile::water_height(const float east, const float south) const noexcept {
    if (!water) return 0.0f;
    const auto& h = water->heights; // south-west, south-east, north-east, north-west
    const float north = h[3] + (h[2] - h[3]) * east;
    const float southern = h[0] + (h[1] - h[0]) * east;
    return north + (southern - north) * south;
}

std::pair<double, double> terrain_floor_step(const double low, const double high) {
    const double floor = std::floor(low * 100.0) / 100.0;
    const double span = (std::max)(high - floor, 0.0);
    if (span <= 655.35) return {floor, 0.01};
    return {floor, std::ceil(span / 65535.0 * 100.0) / 100.0};
}

bool set_terrain_heights(TerrainTile& tile, const std::span<const float> metres) {
    if (metres.size() != sample_count) return false;
    double low = std::numeric_limits<double>::max(), high = std::numeric_limits<double>::lowest();
    for (const float m : metres) {
        if (!std::isfinite(m)) continue;
        low = (std::min)(low, static_cast<double>(m));
        high = (std::max)(high, static_cast<double>(m));
    }
    if (low > high) low = high = 0.0;
    const auto [floor, step] = terrain_floor_step(low, high);
    tile.floor = floor;
    tile.step = step;
    tile.heights.resize(sample_count);
    for (std::size_t i = 0; i < sample_count; ++i) {
        const double m = std::isfinite(metres[i]) ? static_cast<double>(metres[i]) : low;
        tile.heights[i] = static_cast<std::uint16_t>(std::clamp(std::round((m - floor) / step), 0.0, 65535.0));
    }
    update_terrain_min_max(tile);
    return true;
}

void update_terrain_min_max(TerrainTile& tile) {
    update_terrain_min_max(tile, 0, 0, terrain_cells, terrain_cells);
}

void update_terrain_min_max(TerrainTile& tile, const std::uint32_t row0, const std::uint32_t column0, const std::uint32_t rows,
                            const std::uint32_t columns) {
    if (tile.heights.size() != sample_count) {
        tile.min_max.levels.clear();
        return;
    }
    auto& tree = tile.min_max;
    const bool whole = tree.levels.empty() || tree.levels[0].size() != static_cast<std::size_t>(leaves) * leaves;
    if (whole) tree.levels.assign(1, std::vector<std::array<std::uint16_t, 2>>(static_cast<std::size_t>(leaves) * leaves));
    // The leaves whose samples the rectangle's (its edges' too) touch.
    const auto first = [](const std::uint32_t sample) { return sample == 0 ? 0u : (sample - 1) / terrain_leaf_cells; };
    const auto last = [](const std::uint32_t sample) { return (std::min)(sample / terrain_leaf_cells, leaves - 1); };
    const std::uint32_t r_end = (std::min)(row0 + rows, terrain_cells), c_end = (std::min)(column0 + columns, terrain_cells);
    const std::uint32_t lr0 = whole ? 0 : first(row0), lr1 = whole ? leaves - 1 : last(r_end);
    const std::uint32_t lc0 = whole ? 0 : first(column0), lc1 = whole ? leaves - 1 : last(c_end);
    for (std::uint32_t r = lr0; r <= lr1; ++r) {
        for (std::uint32_t c = lc0; c <= lc1; ++c) tree.levels[0][static_cast<std::size_t>(r) * leaves + c] = leaf_min_max(tile, r, c);
    }
    min_max_upper(tree);
}

TerrainTile flat_terrain_tile(const std::int32_t tile_x, const std::int32_t tile_z, const double height) {
    TerrainTile tile;
    tile.tile_x = tile_x;
    tile.tile_z = tile_z;
    const std::vector<float> metres(sample_count, static_cast<float>(height));
    set_terrain_heights(tile, metres);
    return tile;
}

Container terrain_tile_container(const TerrainTile& tile) {
    Container c;
    c.type = AssetType::terrain_tile;
    c.type_version = terrain_tile_container_version;
    c.importer = "terrain";
    c.importer_version = terrain_importer_version;
    {
        Writer w;
        w.put(tile.tile_x);
        w.put(tile.tile_z);
        w.put(tile.floor);
        w.put(tile.step);
        w.put(tile.patches_per_side);
        c.sections.push_back({head_code, std::move(w.out), false});
    }
    {
        Writer w;
        w.pods(tile.heights);
        c.sections.push_back({heights_code, std::move(w.out)});
    }
    {
        Writer w;
        w.put(static_cast<std::uint32_t>(tile.min_max.levels.size()));
        for (const auto& level : tile.min_max.levels) w.pods(level);
        c.sections.push_back({min_max_code, std::move(w.out)});
    }
    if (!tile.holes.empty()) {
        Writer w;
        w.pods(tile.holes);
        c.sections.push_back({holes_code, std::move(w.out)});
    }
    {
        Writer w;
        w.put(static_cast<std::uint32_t>(tile.layers.size()));
        for (const auto& layer : tile.layers) {
            w.text(layer.material);
            w.put(layer.tiling);
            w.put(layer.height_blend);
        }
        c.sections.push_back({layers_code, std::move(w.out), false});
    }
    for (std::size_t i = 0; i < tile.weights.size(); ++i) {
        if (tile.weights[i].empty()) continue;
        Writer w;
        w.pods(tile.weights[i]);
        c.sections.push_back({i == 0 ? weights0_code : weights1_code, std::move(w.out)});
    }
    if (tile.water) {
        Writer w;
        for (const float h : tile.water->heights) w.put(h);
        w.pods(tile.water->mask);
        c.sections.push_back({water_code, std::move(w.out)});
    }
    if (!tile.patches.empty()) {
        Writer shaders;
        shaders.put(static_cast<std::uint32_t>(tile.patch_shaders.size()));
        for (const auto& shader : tile.patch_shaders) {
            shaders.text(shader.name);
            shaders.put(static_cast<std::uint32_t>(shader.textures.size()));
            for (const auto& texture : shader.textures) shaders.text(texture);
        }
        c.sections.push_back({patch_shaders_code, std::move(shaders.out)});
        Writer w;
        w.put(static_cast<std::uint32_t>(tile.patches.size()));
        for (const auto& p : tile.patches) {
            w.put(p.flags);
            for (const float v : p.centre) w.put(v);
            w.put(p.factor_y);
            w.put(p.radius);
            w.put(p.shader_index);
            for (const float v : {p.u0, p.v0, p.du_dx, p.du_dz, p.dv_dx, p.dv_dz, p.error_bias}) w.put(v);
        }
        c.sections.push_back({patches_code, std::move(w.out)});
    }
    return c;
}

std::optional<TerrainTile> terrain_tile_from_container(const Container& c, std::string& error) {
    if (c.type != AssetType::terrain_tile || c.type_version != terrain_tile_container_version) {
        error = "not a terrain tile of this version";
        return std::nullopt;
    }
    const auto bad = [&](const char* what) -> std::optional<TerrainTile> {
        error = std::string("a terrain tile's ") + what + " is damaged";
        return std::nullopt;
    };
    TerrainTile tile;
    const auto* head = c.find(head_code);
    const auto* heights = c.find(heights_code);
    if (!head || !heights) return bad("header or heights");
    {
        Reader r(head->bytes);
        tile.tile_x = r.get<std::int32_t>();
        tile.tile_z = r.get<std::int32_t>();
        tile.floor = r.get<double>();
        tile.step = r.get<double>();
        tile.patches_per_side = r.get<std::uint32_t>();
        if (!r.done() || !(tile.step > 0.0) || !std::isfinite(tile.floor)) return bad("header");
    }
    {
        Reader r(heights->bytes);
        r.pods(tile.heights);
        if (!r.done() || tile.heights.size() != sample_count) return bad("heights");
    }
    if (const auto* s = c.find(min_max_code)) {
        Reader r(s->bytes);
        const auto count = r.get<std::uint32_t>();
        if (count > 16) return bad("min/max tree");
        tile.min_max.levels.resize(count);
        for (auto& level : tile.min_max.levels) r.pods(level);
        if (!r.done()) return bad("min/max tree");
    }
    if (tile.min_max.levels.empty() || tile.min_max.levels[0].size() != static_cast<std::size_t>(leaves) * leaves) update_terrain_min_max(tile);
    if (const auto* s = c.find(holes_code)) {
        Reader r(s->bytes);
        r.pods(tile.holes);
        if (!r.done() || tile.holes.size() != mask_bytes) return bad("holes");
    }
    if (const auto* s = c.find(layers_code)) {
        Reader r(s->bytes);
        const auto count = r.get<std::uint32_t>();
        if (count > terrain_max_layers) return bad("layers");
        for (std::uint32_t i = 0; i < count && !r.bad; ++i) {
            TerrainLayer layer;
            layer.material = r.text();
            layer.tiling = r.get<float>();
            layer.height_blend = r.get<float>();
            tile.layers.push_back(std::move(layer));
        }
        if (!r.done()) return bad("layers");
    }
    for (std::size_t i = 0; i < tile.weights.size(); ++i) {
        if (const auto* s = c.find(i == 0 ? weights0_code : weights1_code)) {
            Reader r(s->bytes);
            r.pods(tile.weights[i]);
            if (!r.done() || tile.weights[i].size() != weight_bytes) return bad("weights");
        }
    }
    if (const auto* s = c.find(water_code)) {
        Reader r(s->bytes);
        TerrainWater water;
        for (float& h : water.heights) h = r.get<float>();
        r.pods(water.mask);
        if (!r.done() || (!water.mask.empty() && water.mask.size() != mask_bytes)) return bad("water");
        tile.water = std::move(water);
    }
    if (const auto* s = c.find(patch_shaders_code)) {
        Reader r(s->bytes);
        const auto count = r.get<std::uint32_t>();
        if (count > 4096) return bad("patch shaders");
        for (std::uint32_t i = 0; i < count && !r.bad; ++i) {
            formats::TerrainShader shader;
            shader.name = r.text();
            const auto textures = r.get<std::uint32_t>();
            if (textures > 64) return bad("patch shaders");
            for (std::uint32_t t = 0; t < textures && !r.bad; ++t) shader.textures.push_back(r.text());
            tile.patch_shaders.push_back(std::move(shader));
        }
        if (!r.done()) return bad("patch shaders");
    }
    if (const auto* s = c.find(patches_code)) {
        Reader r(s->bytes);
        const auto count = r.get<std::uint32_t>();
        if (count != static_cast<std::size_t>(tile.patches_per_side) * tile.patches_per_side || count > 4096) return bad("patches");
        for (std::uint32_t i = 0; i < count && !r.bad; ++i) {
            formats::TerrainPatch p;
            p.flags = r.get<std::uint32_t>();
            for (float& v : p.centre) v = r.get<float>();
            p.factor_y = r.get<float>();
            p.radius = r.get<float>();
            p.shader_index = r.get<std::uint32_t>();
            for (float* v : {&p.u0, &p.v0, &p.du_dx, &p.du_dz, &p.dv_dx, &p.dv_dz, &p.error_bias}) *v = r.get<float>();
            tile.patches.push_back(p);
        }
        if (!r.done()) return bad("patches");
    }
    return tile;
}

std::optional<std::pair<std::int32_t, std::int32_t>> terrain_tile_of(const std::string_view file_name) {
    auto name = lower(file_name);
    if (name.size() > 4 && name.ends_with(".orc")) name.resize(name.size() - 4);
    constexpr std::string_view suffix = ".terrain.json5";
    if (!name.ends_with(suffix)) return std::nullopt;
    name.resize(name.size() - suffix.size());
    const auto underscore = name.find('_', 1);
    if (underscore == std::string::npos) return std::nullopt;
    std::int32_t x = 0, z = 0;
    const auto* begin = name.data();
    const auto* middle = begin + underscore;
    const auto* end = begin + name.size();
    const auto rx = std::from_chars(begin, middle, x);
    const auto rz = std::from_chars(middle + 1, end, z);
    if (rx.ec != std::errc{} || rx.ptr != middle || rz.ec != std::errc{} || rz.ptr != end) return std::nullopt;
    return std::pair{x, z};
}

TerrainImport import_terrain_tile(const std::string_view text, const std::string_view name, const TerrainFileReader& read_beside) {
    TerrainImport result;
    auto& tile = result.tile;
    const auto where = terrain_tile_of(name);
    if (!where) {
        result.error = std::string(name) + ": the name is not <x>_<z>.terrain.json5";
        return result;
    }
    tile.tile_x = where->first;
    tile.tile_z = where->second;
    const auto stem = std::to_string(tile.tile_x) + "_" + std::to_string(tile.tile_z);
    const auto parsed = json5::parse(text);
    if (!parsed.ok()) {
        result.error = parsed.error;
        return result;
    }
    const auto& root = *parsed.value;
    if (!root.is_object()) {
        result.error = "an object expected";
        return result;
    }
    const auto* format = root.find("format");
    if (!format || !format->is_string() || format->string != format_name) {
        result.error = "format: \"" + std::string(format_name) + "\" expected";
        return result;
    }
    const auto number_of = [&](const json5::Value& v, const std::string& what, const double fallback) {
        if (v.is_number() && std::isfinite(v.number)) return v.number;
        result.warnings.push_back(what + ": a number expected (" + v.where() + ")");
        return fallback;
    };
    for (const auto& [key, value] : root.members) {
        if (key == "format") continue;
        if (key == "floor") tile.floor = number_of(value, "floor", 0.0);
        else if (key == "step") {
            tile.step = number_of(value, "step", 0.01);
            if (!(tile.step > 0.0)) {
                result.warnings.push_back("step: over 0 expected (" + value.where() + ")");
                tile.step = 0.01;
            }
        } else if (key == "layers") {
            if (!value.is_array()) {
                result.warnings.push_back("layers: an array expected (" + value.where() + ")");
                continue;
            }
            for (const auto& item : value.items) {
                const auto* material = item.is_object() ? item.find("material") : nullptr;
                if (!material || !material->is_string() || material->string.empty()) {
                    result.warnings.push_back("a layer without its material, left out (" + item.where() + ")");
                    continue;
                }
                if (tile.layers.size() == terrain_max_layers) {
                    result.warnings.push_back("more than 8 layers: the rest left out (" + item.where() + ")");
                    break;
                }
                TerrainLayer layer{.material = material->string};
                for (const auto& [k, v] : item.members) {
                    if (k == "material") continue;
                    if (k == "tiling") layer.tiling = static_cast<float>(number_of(v, "tiling", 4.0));
                    else if (k == "height_blend") layer.height_blend = static_cast<float>(number_of(v, "height_blend", 0.0));
                    else result.warnings.push_back("a layer's " + k + ": not known (" + v.where() + ")");
                }
                if (!(layer.tiling > 0.0f)) layer.tiling = 4.0f;
                layer.height_blend = (std::max)(layer.height_blend, 0.0f);
                tile.layers.push_back(std::move(layer));
            }
        } else if (key == "water") {
            const auto* heights = value.is_object() ? value.find("heights") : nullptr;
            if (!heights || !heights->is_array() || heights->items.size() != 4) {
                result.warnings.push_back("water: { heights: [south-west, south-east, north-east, north-west] } expected (" + value.where() + ")");
                continue;
            }
            TerrainWater water;
            for (std::size_t i = 0; i < 4; ++i) water.heights[i] = static_cast<float>(number_of(heights->items[i], "water's heights", 0.0));
            tile.water = std::move(water);
        } else if (key == "patches") {
            const auto* per_side = value.is_object() ? value.find("per_side") : nullptr;
            const auto* shaders = value.is_object() ? value.find("shaders") : nullptr;
            const auto* list = value.is_object() ? value.find("list") : nullptr;
            if (!per_side || !per_side->is_number() || !shaders || !shaders->is_array() || !list || !list->is_array() || per_side->number < 1 ||
                per_side->number > 64 || list->items.size() != static_cast<std::size_t>(per_side->number * per_side->number)) {
                result.warnings.push_back("patches: { per_side, shaders, list of per_side² } expected, left out (" + value.where() + ")");
                continue;
            }
            for (const auto& s : shaders->items) {
                formats::TerrainShader shader;
                if (const auto* n = s.is_object() ? s.find("name") : nullptr; n && n->is_string()) shader.name = n->string;
                if (const auto* t = s.is_object() ? s.find("textures") : nullptr; t && t->is_array()) {
                    for (const auto& file : t->items)
                        if (file.is_string()) shader.textures.push_back(file.string);
                }
                tile.patch_shaders.push_back(std::move(shader));
            }
            bool fine = true;
            for (const auto& p : list->items) {
                if (!p.is_array() || p.items.size() != 14 ||
                    !std::all_of(p.items.begin(), p.items.end(), [](const json5::Value& v) { return v.is_number(); })) {
                    fine = false;
                    break;
                }
                const auto at = [&](const std::size_t i) { return static_cast<float>(p.items[i].number); };
                formats::TerrainPatch patch;
                patch.flags = static_cast<std::uint32_t>(p.items[0].number);
                patch.centre[0] = at(1);
                patch.centre[1] = at(2);
                patch.centre[2] = at(3);
                patch.factor_y = at(4);
                patch.radius = at(5);
                patch.shader_index = static_cast<std::uint32_t>(p.items[6].number);
                patch.u0 = at(7);
                patch.v0 = at(8);
                patch.du_dx = at(9);
                patch.du_dz = at(10);
                patch.dv_dx = at(11);
                patch.dv_dz = at(12);
                patch.error_bias = at(13);
                tile.patches.push_back(patch);
            }
            if (!fine) {
                result.warnings.push_back("patches: each [flags, x, y, z, factor_y, radius, shader, u0, v0, du_dx, du_dz, dv_dx, dv_dz, error_bias], left out (" +
                                          value.where() + ")");
                tile.patches.clear();
                tile.patch_shaders.clear();
                continue;
            }
            tile.patches_per_side = static_cast<std::uint32_t>(per_side->number);
        } else {
            result.warnings.push_back(key + ": not known (" + value.where() + ")");
        }
    }

    // The images beside it.
    const auto image = [&](const std::string& suffix, const std::uint32_t side, const bool required) -> std::optional<formats::PngImage> {
        const auto file = stem + suffix;
        const auto bytes = read_beside(file);
        if (!bytes) {
            if (required) result.error = file + ": missing";
            return std::nullopt;
        }
        result.depends.push_back(file);
        auto decoded = formats::decode_png(*bytes);
        if (!decoded.ok()) {
            (required ? result.error : result.warnings.emplace_back()) = file + ": " + decoded.error;
            return std::nullopt;
        }
        if (decoded.image->width != side || decoded.image->height != side) {
            (required ? result.error : result.warnings.emplace_back()) =
                file + ": " + std::to_string(side) + " x " + std::to_string(side) + " expected, not " + std::to_string(decoded.image->width) + " x " +
                std::to_string(decoded.image->height);
            return std::nullopt;
        }
        return std::move(*decoded.image);
    };
    const auto heights = image(".height.png", terrain_samples, true);
    if (!heights) return result;
    if (heights->grey16.empty()) {
        result.error = stem + ".height.png: grey expected (16 bits)";
        return result;
    }
    tile.heights = heights->grey16;
    for (std::size_t i = 0; i < 2; ++i) {
        if (const auto splat = image(".splat" + std::to_string(i) + ".png", terrain_cells, false)) tile.weights[i] = splat->pixels;
    }
    if (const auto holes = image(".holes.png", terrain_cells, false)) tile.holes = mask_from(*holes);
    const auto water = image(".water.png", terrain_cells, false);
    if (tile.water) {
        if (water) tile.water->mask = mask_from(*water);
        else {
            result.warnings.push_back(stem + ".water.png missing: the tile's water left out");
            tile.water.reset();
        }
    } else if (water) {
        result.warnings.push_back(stem + ".water.png without water's heights in the file: left out");
    }
    if (tile.water && tile.water->mask.empty()) tile.water.reset();
    update_terrain_min_max(tile);
    return result;
}

TerrainSources terrain_tile_sources(const TerrainTile& tile) {
    TerrainSources sources;
    const auto stem = std::to_string(tile.tile_x) + "_" + std::to_string(tile.tile_z);
    std::ostringstream out;
    out << "// openRTS terrain tile " << tile.tile_x << ", " << tile.tile_z << " (docs/editor.md, 3.2): heights in " << stem
        << ".height.png (16-bit grey,\n// a sample's height floor + step * grey), layers' weights in " << stem << ".splat0.png and .splat1.png.\n";
    out << "{\n";
    out << "    format: " << json5::quote(format_name) << ",\n";
    out << "    floor: " << number(tile.floor) << ",\n";
    out << "    step: " << number(tile.step) << ",\n";
    out << "    layers: [\n";
    for (const auto& layer : tile.layers) {
        out << "        { material: " << json5::quote(layer.material) << ", tiling: " << single(layer.tiling) << ", height_blend: " << single(layer.height_blend)
            << " },\n";
    }
    out << "    ],\n";
    if (tile.water) {
        out << "    water: { heights: [";
        for (std::size_t i = 0; i < 4; ++i) out << (i ? ", " : "") << single(tile.water->heights[i]);
        out << "] }, // south-west, south-east, north-east, north-west; the cells in " << stem << ".water.png\n";
    }
    if (!tile.patches.empty()) {
        out << "    patches: {\n        per_side: " << tile.patches_per_side << ",\n        shaders: [\n";
        for (const auto& shader : tile.patch_shaders) {
            out << "            { name: " << json5::quote(shader.name) << ", textures: [";
            for (std::size_t i = 0; i < shader.textures.size(); ++i) out << (i ? ", " : "") << json5::quote(shader.textures[i]);
            out << "] },\n";
        }
        out << "        ],\n        // flags, centre x, y, z, factor_y, radius, shader, u0, v0, du_dx, du_dz, dv_dx, dv_dz, error_bias\n        list: [\n";
        for (const auto& p : tile.patches) {
            out << "            [" << p.flags;
            for (const float v : {p.centre[0], p.centre[1], p.centre[2], p.factor_y, p.radius}) out << ", " << single(v);
            out << ", " << p.shader_index;
            for (const float v : {p.u0, p.v0, p.du_dx, p.du_dz, p.dv_dx, p.dv_dz, p.error_bias}) out << ", " << single(v);
            out << "],\n";
        }
        out << "        ],\n    },\n";
    }
    out << "}\n";
    sources.description = out.str();
    if (tile.heights.size() == sample_count) sources.files[stem + ".height.png"] = formats::encode_png_grey16(terrain_samples, terrain_samples, tile.heights);
    for (std::size_t i = 0; i < tile.weights.size(); ++i) {
        if (tile.weights[i].size() == weight_bytes)
            sources.files[stem + ".splat" + std::to_string(i) + ".png"] = formats::encode_png(terrain_cells, terrain_cells, tile.weights[i]);
    }
    if (tile.holes.size() == mask_bytes) sources.files[stem + ".holes.png"] = mask_png(tile.holes);
    if (tile.water && tile.water->mask.size() == mask_bytes) sources.files[stem + ".water.png"] = mask_png(tile.water->mask);
    return sources;
}

} // namespace openrts::assets
