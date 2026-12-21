// openRTS's own terrain tiles drawn by CDLOD (renderer/src/terrain_cdlod.hpp,
// docs/editor.md 3.2): the selection covers each cell once, neighbouring
// areas differ by a level at most, no cracks where the levels meet (the
// finer one's edge morphed onto the coarser one's); exact levels (a node
// drawn whole where its level draws the heights as they are) without
// cracks and worked out again after an edit; the grid's Morton order
// (an aligned block a run of indices), the MSTS checkerboard; an MSTS tile
// made openRTS's own (assets::terrain_tile_from_msts) the ground MSTS draws;
// MSTS's tile names read back (a world file .w, not its sounds .ws);
// the own tile's mesh for rays, grass, water; two tiles side by side (an
// edited tile beside an MSTS one the renderer made own as it read it) without
// a crack along their shared edge, whatever levels either draws there.

#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <openrts/assets/height_field.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/terrain.hpp>
#include <openrts/renderer/terrain_renderer.hpp>

#include "../renderer/src/terrain_cdlod.hpp"

using namespace openrts;
using namespace openrts::renderer::detail;

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

// A tile of rolling ground (a sample of 1 cm), its min/max tree made.
[[nodiscard]] assets::TerrainTile rolling_tile(const double amplitude) {
    std::vector<float> metres(static_cast<std::size_t>(assets::terrain_samples) * assets::terrain_samples);
    for (std::uint32_t r = 0; r < assets::terrain_samples; ++r) {
        for (std::uint32_t c = 0; c < assets::terrain_samples; ++c) {
            const double x = c * 2.0 - 1024.0, z = 1024.0 - r * 2.0;
            metres[static_cast<std::size_t>(r) * assets::terrain_samples + c] =
                static_cast<float>(60.0 + amplitude * std::sin(x / 157.0) * std::cos(z / 231.0) + 0.3 * std::sin(x * 0.7 + z * 1.3));
        }
    }
    auto tile = assets::flat_terrain_tile(0, 0, 0.0);
    assets::set_terrain_heights(tile, metres);
    assets::update_terrain_min_max(tile);
    return tile;
}

struct Coverage {
    std::vector<int> area_of; // a cell's area, -1 none
    bool once = true;
};

[[nodiscard]] Coverage cover(const std::vector<CdlodArea>& areas) {
    Coverage out;
    out.area_of.assign(static_cast<std::size_t>(assets::terrain_cells) * assets::terrain_cells, -1);
    for (std::size_t a = 0; a < areas.size(); ++a) {
        const auto& area = areas[a];
        const auto s = area.step();
        const std::uint32_t side = area.cell_count == cdlod_grid_cells ? cdlod_grid : cdlod_grid / 2;
        // The quarter's first grid cell (Morton: x in the even bits).
        std::uint32_t gx = 0, gy = 0;
        for (std::uint32_t bit = 0; bit < 8; ++bit) {
            gx |= ((area.first_cell >> (2 * bit)) & 1u) << bit;
            gy |= ((area.first_cell >> (2 * bit + 1)) & 1u) << bit;
        }
        for (std::uint32_t r = area.row + gy * s; r < area.row + (gy + side) * s; ++r) {
            for (std::uint32_t c = area.column + gx * s; c < area.column + (gx + side) * s; ++c) {
                if (r >= assets::terrain_cells || c >= assets::terrain_cells) {
                    out.once = false;
                    continue;
                }
                auto& at = out.area_of[static_cast<std::size_t>(r) * assets::terrain_cells + c];
                if (at >= 0) out.once = false;
                at = static_cast<int>(a);
            }
        }
    }
    for (const auto a : out.area_of) out.once = out.once && a >= 0;
    return out;
}

[[nodiscard]] CdlodHeights tile_heights(const assets::TerrainTile& tile) {
    return [&tile](const std::int64_t row, const std::int64_t column) {
        // As the shader without neighbours: the nearest of the tile's own.
        const auto r = static_cast<std::uint32_t>(std::clamp<std::int64_t>(row, 0, assets::terrain_cells));
        const auto c = static_cast<std::uint32_t>(std::clamp<std::int64_t>(column, 0, assets::terrain_cells));
        return static_cast<float>(tile.height(r, c));
    };
}

const std::vector<glm::dvec3> test_eyes{
    {0.0, 64.0, 0.0},      {900.0, 80.0, -700.0}, {1024.0, 62.0, 1024.0}, {-300.0, 400.0, 250.0},
    {3000.0, 100.0, 0.0},  {0.0, 70.0, -2600.0},  {12000.0, 50.0, 0.0},   {517.3, 61.0, 333.9},
    {-700.0, 61.0, 800.0}, {-150.0, 62.0, 60.0},
};

struct SelectionResult {
    std::uint64_t edges_checked = 0; // fine vertices on a coarser area's edge
    float worst_gap = 0.0f;          // m
    std::size_t cells = 0;           // grid cells drawn over the eyes
};

// The selection from each eye: each cell covered once; levels a level
// apart at most (without `exact`), the finer area's vertices on the
// coarser one's edge lines.
[[nodiscard]] SelectionResult check_selection(const assets::TerrainTile& tile, const CdlodExact* exact, const std::string& label) {
    const CdlodRanges ranges;
    const auto heights = tile_heights(tile);
    SelectionResult result;
    auto& edges_checked = result.edges_checked;
    auto& worst_gap = result.worst_gap;
    for (const auto& eye : test_eyes) {
        const auto areas = select_cdlod(tile, eye, ranges, exact);
        for (const auto& area : areas) result.cells += area.cell_count;
        const std::string where = " (" + label + ", eye " + std::to_string(eye.x) + ", " + std::to_string(eye.z) + ")";
        check(!areas.empty(), "the selection draws something" + where);
        const auto coverage = cover(areas);
        check(coverage.once, "each cell covered by one area" + where);
        if (!coverage.once) continue;
        bool levels_ok = true;
        // Every edge between two cells: their areas' levels within one; where
        // they differ, the finer area's vertices on the edge on the coarser
        // area's edge line (its two vertices there interpolated).
        const auto area_at = [&](const std::uint32_t r, const std::uint32_t c) {
            return &areas[static_cast<std::size_t>(coverage.area_of[static_cast<std::size_t>(r) * assets::terrain_cells + c])];
        };
        const auto vertex_height = [&](const CdlodArea& area, const std::uint32_t row, const std::uint32_t column) {
            const auto s = area.step();
            return cdlod_vertex(heights, area, (column - area.column) / s, (row - area.row) / s, eye, ranges).y;
        };
        for (int vertical = 0; vertical < 2; ++vertical) {
            for (std::uint32_t line = 1; line < assets::terrain_cells; ++line) {
                for (std::uint32_t along = 0; along < assets::terrain_cells; ++along) {
                    // vertical: the line x = line between columns line-1 and line, the cell row `along`.
                    const auto* a = vertical ? area_at(along, line - 1) : area_at(line - 1, along);
                    const auto* b = vertical ? area_at(along, line) : area_at(line, along);
                    if (a->level == b->level) continue;
                    if (std::abs(static_cast<int>(a->level) - static_cast<int>(b->level)) > 1) levels_ok = false;
                    const auto* fine = a->level < b->level ? a : b;
                    const auto* coarse = a->level < b->level ? b : a;
                    // The edge's start (a sample on the line) when it is the fine area's vertex.
                    const auto fs = fine->step(), cs = coarse->step();
                    const std::uint32_t row = vertical ? along : line, column = vertical ? line : along;
                    if ((vertical ? (row - fine->row) % fs : (column - fine->column) % fs) != 0) continue;
                    const float h = vertex_height(*fine, row, column);
                    // The coarse edge's two vertices round it.
                    const std::uint32_t at = vertical ? row : column;
                    const std::uint32_t origin = vertical ? coarse->row : coarse->column;
                    const std::uint32_t low = origin + (at - origin) / cs * cs, high = low + cs;
                    const float h0 = vertical ? vertex_height(*coarse, low, column) : vertex_height(*coarse, row, low);
                    const float h1 = vertical ? vertex_height(*coarse, (std::min)(high, assets::terrain_cells), column)
                                              : vertex_height(*coarse, row, (std::min)(high, assets::terrain_cells));
                    const float t = static_cast<float>(at - low) / static_cast<float>(cs);
                    const float gap = std::abs(h - (h0 + (h1 - h0) * t));
                    worst_gap = (std::max)(worst_gap, gap);
                    ++edges_checked;
                }
            }
        }
        // Drawn whole where exact, a node may meet finer ones two levels down.
        check(levels_ok || exact, "neighbouring areas a level apart at most" + where);
    }
    return result;
}

// An MSTS-like tile: heights every 8 m, the samples between on their
// triangles (the checkerboard); flat in the north quarter, 2 m detail in
// the leaves (8, 8) .. (9, 9).
[[nodiscard]] assets::TerrainTile msts_like_tile() {
    const auto coarse = [](const std::uint32_t r, const std::uint32_t c) {
        if (r < 256) return 60.0;
        const double x = c * 2.0 - 1024.0, z = 1024.0 - r * 2.0;
        return 60.0 + 20.0 * std::sin(x / 143.0) * std::cos(z / 197.0);
    };
    std::vector<float> metres(static_cast<std::size_t>(assets::terrain_samples) * assets::terrain_samples);
    for (std::uint32_t r = 0; r < assets::terrain_samples; ++r) {
        for (std::uint32_t c = 0; c < assets::terrain_samples; ++c) {
            const std::uint32_t r0 = (std::min)(r / 4 * 4, assets::terrain_cells - 4), c0 = (std::min)(c / 4 * 4, assets::terrain_cells - 4);
            const double fr = (r - r0) / 4.0, fc = (c - c0) / 4.0;
            const double a = coarse(r0, c0), b = coarse(r0, c0 + 4), cc = coarse(r0 + 4, c0), d = coarse(r0 + 4, c0 + 4);
            double h = 0.0;
            if ((r0 / 4) % 2 == (c0 / 4) % 2) h = fc >= fr ? a + (b - a) * fc + (d - b) * fr : a + (cc - a) * fr + (d - cc) * fc;
            else h = fc + fr <= 1.0 ? a + (b - a) * fc + (cc - a) * fr : d + (cc - d) * (1.0 - fc) + (b - d) * (1.0 - fr);
            if (r > 512 && r < 640 && c > 512 && c < 640) h += 0.3 * std::sin(c * 0.9 + r * 1.7);
            metres[static_cast<std::size_t>(r) * assets::terrain_samples + c] = static_cast<float>(h);
        }
    }
    auto tile = assets::flat_terrain_tile(0, 0, 0.0);
    assets::set_terrain_heights(tile, metres);
    assets::update_terrain_min_max(tile);
    return tile;
}

void selection_checks() {
    const auto tile = rolling_tile(25.0);
    const CdlodRanges ranges;
    const auto heights = tile_heights(tile);
    const auto plain = check_selection(tile, nullptr, "rolling");
    check(plain.edges_checked > 0, "the eyes make areas of several levels meet");
    check(plain.worst_gap < 1e-3f, "no crack where the levels meet (worst " + std::to_string(plain.worst_gap) + " m)");

    // Exact levels: a node not split where its level draws the heights as
    // they are; no crack where it meets finer ones (1.5 cm the samples'
    // tolerance).
    {
        auto msts = msts_like_tile();
        constexpr std::uint32_t leaves = assets::terrain_cells / assets::terrain_leaf_cells;
        auto exact = cdlod_exact_levels(msts);
        check(exact[0] == cdlod_top, "a flat leaf exact at the top level (" + std::to_string(exact[0]) + ")");
        check(exact[6 * leaves + 5] >= 2, "an 8 m leaf exact at 8 m at least (" + std::to_string(exact[6 * leaves + 5]) + ")");
        check(exact[8 * leaves + 8] == 0 && exact[9 * leaves + 9] == 0, "the 2 m detail's leaves exact at 2 m only");
        const auto with = check_selection(msts, &exact, "exact");
        const auto without = check_selection(msts, nullptr, "8 m");
        check(with.edges_checked > 0, "exact nodes meet finer ones");
        check(with.worst_gap < 0.016f, "no crack beside an exact node (worst " + std::to_string(with.worst_gap) + " m)");
        std::cout << "exact levels: " << with.cells << " grid cells drawn of " << without.cells << '.' << std::endl;
        check(with.cells * 2 < without.cells, "exact levels draw fewer cells");
        // An edit: a sample raised in the flat leaf, worked out again; back, again.
        const auto at = static_cast<std::size_t>(11) * assets::terrain_samples + 11;
        const auto before = msts.heights[at];
        msts.heights[at] = static_cast<std::uint16_t>(before + 50);
        update_cdlod_exact_levels(msts, exact, 11, 11, 1, 1);
        check(exact[0] == 0 && exact[1] == cdlod_top, "a bump makes its leaf exact at 2 m only, not its neighbour");
        msts.heights[at] = before;
        update_cdlod_exact_levels(msts, exact, 11, 11, 1, 1);
        check(exact[0] == cdlod_top, "smoothed back, the leaf exact at the top again");
    }

    // Near the eye the finest level, far the coarsest.
    const auto near = select_cdlod(tile, {0.0, 64.0, 0.0}, ranges);
    check(std::any_of(near.begin(), near.end(), [](const CdlodArea& a) { return a.level == 0; }), "2 m round the eye");
    const auto far = select_cdlod(tile, {20000.0, 60.0, 0.0}, ranges);
    check(far.size() == 1 && far[0].level == cdlod_top && far[0].cell_count == cdlod_grid_cells, "one 32 m node far off");

    // The morph: a vertex at its level's range's end on the coarse level's
    // surface, inside the morph's start its own height.
    CdlodArea leaf{.level = 0, .column = 512, .row = 512, .first_cell = 0, .cell_count = cdlod_grid_cells};
    const glm::dvec3 far_eye{-1024.0 - ranges.range[0] * 4.0, 60.0, 0.0};
    const auto morphed = cdlod_vertex(heights, leaf, 1, 0, far_eye, ranges);
    const float coarse = (heights(512, 512) + heights(512, 514)) * 0.5f;
    check(std::abs(morphed.y - coarse) < 1e-4f, "an edge midpoint past the range on its ends' mean");
    const auto still = cdlod_vertex(heights, leaf, 1, 0, {0.0, 60.0, 0.0}, ranges);
    check(std::abs(still.y - heights(512, 513)) < 1e-4f, "within the morph's start its own height");
    // A cell's centre on the coarse cell's diagonal (the MSTS checkerboard).
    const auto centre = cdlod_vertex(heights, leaf, 1, 1, far_eye, ranges);
    const float diagonal = (heights(512, 512) + heights(514, 514)) * 0.5f; // coarse cell (0, 0): north-west to south-east
    check(std::abs(centre.y - diagonal) < 1e-4f, "a centre on its coarse cell's diagonal");
    const auto centre2 = cdlod_vertex(heights, leaf, 3, 1, far_eye, ranges);
    const float diagonal2 = (heights(512, 516) + heights(514, 514)) * 0.5f; // coarse cell (1, 0): north-east to south-west
    check(std::abs(centre2.y - diagonal2) < 1e-4f, "the next centre on the other diagonal");
}

// Tile (tile_x, 0) of one rolling ground (the samples a centimetre from
// a floor of 0: two tiles' shared edge the same samples in both).
[[nodiscard]] assets::TerrainTile rolling_at(const std::int32_t tile_x, const bool msts_like) {
    auto tile = assets::flat_terrain_tile(tile_x, 0, 0.0);
    tile.floor = 0.0;
    tile.step = 0.01;
    const auto ground = [&](const double x, const double z) {
        return 60.0 + 25.0 * std::sin(x / 157.0) * std::cos(z / 231.0) + 0.3 * std::sin(x * 0.7 + z * 1.3);
    };
    for (std::uint32_t r = 0; r < assets::terrain_samples; ++r) {
        for (std::uint32_t c = 0; c < assets::terrain_samples; ++c) {
            double h = 0.0;
            if (msts_like) {
                // On 8 m triangles (an MSTS tile made own), the 2 m samples between.
                const std::uint32_t r0 = (std::min)(r / 4 * 4, assets::terrain_cells - 4), c0 = (std::min)(c / 4 * 4, assets::terrain_cells - 4);
                const double fr = (r - r0) / 4.0, fc = (c - c0) / 4.0;
                const auto at = [&](const std::uint32_t rr, const std::uint32_t cc) {
                    return ground(tile_x * 2048.0 + cc * 2.0 - 1024.0, 1024.0 - rr * 2.0);
                };
                const double a = at(r0, c0), b = at(r0, c0 + 4), cc = at(r0 + 4, c0), d = at(r0 + 4, c0 + 4);
                if ((r0 / 4) % 2 == (c0 / 4) % 2) h = fc >= fr ? a + (b - a) * fc + (d - b) * fr : a + (cc - a) * fr + (d - cc) * fc;
                else h = fc + fr <= 1.0 ? a + (b - a) * fc + (cc - a) * fr : d + (cc - d) * (1.0 - fc) + (b - d) * (1.0 - fr);
            } else {
                h = ground(tile_x * 2048.0 + c * 2.0 - 1024.0, 1024.0 - r * 2.0);
            }
            tile.heights[static_cast<std::size_t>(r) * assets::terrain_samples + c] = static_cast<std::uint16_t>(std::lround(h / tile.step));
        }
    }
    assets::update_terrain_min_max(tile);
    return tile;
}

// An area's vertices on the tile's west (column 0) or east (column 1024)
// edge seen from `eye`: their rows and heights.
[[nodiscard]] std::map<std::uint32_t, float> edge_vertices(const std::vector<CdlodArea>& areas, const CdlodHeights& heights, const std::uint32_t column,
                                                           const glm::dvec3& eye, const CdlodRanges& ranges) {
    std::map<std::uint32_t, float> out;
    for (const auto& area : areas) {
        const auto s = area.step();
        const std::uint32_t side = area.cell_count == cdlod_grid_cells ? cdlod_grid : cdlod_grid / 2;
        std::uint32_t gx = 0, gy = 0;
        for (std::uint32_t bit = 0; bit < 8; ++bit) {
            gx |= ((area.first_cell >> (2 * bit)) & 1u) << bit;
            gy |= ((area.first_cell >> (2 * bit + 1)) & 1u) << bit;
        }
        std::uint32_t x = 0;
        if (area.column + gx * s == column) x = gx;
        else if (area.column + (gx + side) * s == column) x = gx + side;
        else continue;
        for (std::uint32_t y = gy; y <= gy + side; ++y) out[area.row + y * s] = cdlod_vertex(heights, area, x, y, eye, ranges).y;
    }
    return out;
}

// The worst gap between one side's edge vertices and the other side's
// edge (its vertices joined by straight lines).
[[nodiscard]] float edge_gap(const std::map<std::uint32_t, float>& from, const std::map<std::uint32_t, float>& onto) {
    float worst = 0.0f;
    for (const auto& [row, h] : from) {
        const auto high = onto.lower_bound(row);
        if (high == onto.end()) return 1e9f;
        float there = high->second;
        if (high->first != row) {
            if (high == onto.begin()) return 1e9f;
            const auto low = std::prev(high);
            const float t = static_cast<float>(row - low->first) / static_cast<float>(high->first - low->first);
            there = low->second + (high->second - low->second) * t;
        }
        worst = (std::max)(worst, std::abs(h - there));
    }
    return worst;
}

void neighbour_checks() {
    const CdlodRanges ranges;
    for (const bool msts_like : {false, true}) {
        auto west = rolling_at(0, false);
        const auto east = rolling_at(1, msts_like);
        // The edited tile's edge the MSTS one's (the editor writes both).
        for (std::uint32_t r = 0; r < assets::terrain_samples; ++r)
            west.heights[static_cast<std::size_t>(r) * assets::terrain_samples + assets::terrain_cells] =
                east.heights[static_cast<std::size_t>(r) * assets::terrain_samples];
        assets::update_terrain_min_max(west);
        bool same_edge = true;
        for (std::uint32_t r = 0; r < assets::terrain_samples; ++r)
            same_edge = same_edge && west.height(r, assets::terrain_cells) == east.height(r, 0);
        check(same_edge, "the two tiles share their edge's samples");
        // As the shader reads them: past a tile's edge the neighbour's.
        const auto sample = [&](const std::int64_t row, const std::int64_t column) {
            const auto r = static_cast<std::uint32_t>(std::clamp<std::int64_t>(row, 0, assets::terrain_cells));
            const auto c = std::clamp<std::int64_t>(column, 0, 2 * assets::terrain_cells);
            return c <= assets::terrain_cells ? static_cast<float>(west.height(r, static_cast<std::uint32_t>(c)))
                                              : static_cast<float>(east.height(r, static_cast<std::uint32_t>(c - assets::terrain_cells)));
        };
        const CdlodHeights west_heights = [&](const std::int64_t row, const std::int64_t column) { return sample(row, column); };
        const CdlodHeights east_heights = [&](const std::int64_t row, const std::int64_t column) { return sample(row, column + assets::terrain_cells); };
        const auto west_exact = cdlod_exact_levels(west), east_exact = cdlod_exact_levels(east);
        for (const bool exact : {false, true}) {
            float worst = 0.0f;
            std::size_t vertices = 0;
            std::set<std::pair<std::uint32_t, std::uint32_t>> levels; // west's, east's on the edge
            for (const auto& eye : std::vector<glm::dvec3>{{1024.0, 62.0, 0.0},   {900.0, 80.0, -700.0}, {1500.0, 70.0, 300.0}, {-300.0, 400.0, 250.0},
                                                           {3000.0, 100.0, 0.0},  {1024.0, 61.0, 1000.0}, {2600.0, 65.0, -900.0}, {517.3, 61.0, 333.9},
                                                           {-2500.0, 90.0, 0.0},  {1030.0, 300.0, -40.0}}) {
                const glm::dvec3 east_eye{eye.x - 2048.0, eye.y, eye.z};
                const auto west_areas = select_cdlod(west, eye, ranges, exact ? &west_exact : nullptr);
                const auto east_areas = select_cdlod(east, east_eye, ranges, exact ? &east_exact : nullptr);
                const auto a = edge_vertices(west_areas, west_heights, assets::terrain_cells, eye, ranges);
                const auto b = edge_vertices(east_areas, east_heights, 0, east_eye, ranges);
                vertices += a.size() + b.size();
                worst = (std::max)({worst, edge_gap(a, b), edge_gap(b, a)});
                for (const auto& area : west_areas)
                    for (const auto& other : east_areas)
                        if (area.column + 64u * area.step() >= assets::terrain_cells && other.column == 0) levels.insert({area.level, other.level});
            }
            const std::string what = std::string(msts_like ? "beside a tile made of MSTS's" : "beside a tile") + (exact ? ", exact levels" : "");
            check(vertices > 0 && worst < (exact ? 0.016f : 1e-3f), "no crack along the tiles' shared edge, " + what + " (worst " + std::to_string(worst) + " m)");
            check(levels.size() > 1, "the eyes make different levels meet along the edge, " + what);
            std::cout << "shared edge, " << what << ": " << vertices << " vertices, " << levels.size() << " pairs of levels, worst " << worst * 1000.0f
                      << " mm" << std::endl;
        }
    }
}

void grid_checks() {
    const auto vertices = cdlod_grid_vertices();
    const auto indices = cdlod_grid_indices();
    check(vertices.size() == static_cast<std::size_t>(cdlod_grid + 1) * (cdlod_grid + 1) * 2, "65 x 65 grid vertices");
    check(indices.size() == cdlod_grid_indices_count, "two triangles a cell");
    // A cell's six indices at its Morton number; its corners and the MSTS
    // diagonal by its parity.
    bool cells_ok = true;
    std::set<std::uint32_t> seen;
    for (std::uint32_t y = 0; y < cdlod_grid; ++y) {
        for (std::uint32_t x = 0; x < cdlod_grid; ++x) {
            const auto m = cdlod_morton(x, y);
            seen.insert(m);
            const std::uint16_t a = static_cast<std::uint16_t>(y * 65 + x), b = a + 1, c = a + 65, d = c + 1;
            const auto* cell = indices.data() + static_cast<std::size_t>(m) * 6;
            std::multiset<std::uint16_t> corners(cell, cell + 6);
            const bool nw_se = y % 2 == x % 2;
            // The diagonal's ends twice.
            cells_ok = cells_ok && corners.count(a) == (nw_se ? 2u : 1u) && corners.count(d) == (nw_se ? 2u : 1u)
                    && corners.count(b) == (nw_se ? 1u : 2u) && corners.count(c) == (nw_se ? 1u : 2u);
        }
    }
    check(cells_ok, "each cell its corners, the diagonal by the checkerboard");
    check(seen.size() == cdlod_grid_cells && *seen.rbegin() == cdlod_grid_cells - 1, "Morton numbers one a cell");
    // An aligned block of b x b cells one run.
    bool runs_ok = true;
    for (std::uint32_t b = 1; b <= cdlod_grid; b *= 2) {
        for (std::uint32_t by = 0; by < cdlod_grid; by += b) {
            for (std::uint32_t bx = 0; bx < cdlod_grid; bx += b) {
                const auto first = cdlod_morton(bx, by);
                for (std::uint32_t y = by; y < by + b; ++y) {
                    for (std::uint32_t x = bx; x < bx + b; ++x) {
                        const auto m = cdlod_morton(x, y);
                        runs_ok = runs_ok && m >= first && m < first + b * b;
                    }
                }
            }
        }
    }
    check(runs_ok, "an aligned block a run of the Morton order");
}

// A synthetic MSTS tile: 256 samples of 8 m, 16 x 16 patches, water in one.
[[nodiscard]] formats::TerrainTile msts_tile(const std::int32_t x, const std::int32_t z, std::mt19937& random) {
    formats::TerrainTile tile;
    tile.tile_x = x;
    tile.tile_z = z;
    tile.sample_count = 256;
    tile.sample_size = 8.0f;
    tile.sample_floor = 80.0f;
    tile.sample_scale = 0.01f;
    tile.heights.resize(256 * 256);
    for (auto& h : tile.heights) h = static_cast<std::uint16_t>(random() % 6000);
    tile.shaders.push_back({.name = "AlphaTerrain", .textures = {"grass.ace", "microtex.ace"}});
    tile.patches_per_side = 16;
    tile.patches.resize(256);
    for (auto& p : tile.patches) {
        p.du_dx = 1.0f / 16.0f;
        p.dv_dz = 1.0f / 16.0f;
    }
    tile.patches[3 * 16 + 5].flags = 0xC0;
    tile.water_heights = std::array<float, 4>{85.0f, 0.0f, 0.0f, 0.0f};
    return tile;
}

void conversion_checks() {
    std::mt19937 random(1211);
    std::map<std::pair<int, int>, formats::TerrainTile> tiles;
    for (int x = 0; x < 2; ++x) {
        for (int z = 0; z < 2; ++z) tiles.emplace(std::pair{x, z}, msts_tile(x, z, random));
    }
    const assets::HeightField msts([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        const auto found = tiles.find({x, z});
        if (found == tiles.end()) return nullptr;
        return std::make_shared<const assets::HeightGrid>(assets::height_grid(found->second));
    });
    auto own = assets::terrain_tile_from_msts(msts, tiles.at({0, 1}));
    own.tile_x = 0;
    own.tile_z = 1;
    check(own.heights.size() == static_cast<std::size_t>(assets::terrain_samples) * assets::terrain_samples, "an MSTS tile made 1025 x 1025");
    check(own.patches.size() == 256 && own.patches_per_side == 16 && own.patch_shaders.size() == 1, "its patches kept");
    check(own.water && own.water_at(3 * 64 + 10, 5 * 64 + 10) && !own.water_at(0, 0), "its water patch a water area");
    const auto own_grid = std::make_shared<const assets::HeightGrid>(assets::height_grid(own));
    const assets::HeightField own_field([&](const std::int32_t x, const std::int32_t z) -> std::shared_ptr<const assets::HeightGrid> {
        if (x == 0 && z == 1) return own_grid;
        const auto found = tiles.find({x, z});
        if (found == tiles.end()) return nullptr;
        return std::make_shared<const assets::HeightGrid>(assets::height_grid(found->second));
    });
    std::uniform_real_distribution<double> along(-1023.9, 1023.9);
    double worst = 0.0;
    for (int i = 0; i < 100000; ++i) {
        const double x = along(random), z = along(random);
        const auto a = msts.height(0, 1, x, z), b = own_field.height(0, 1, x, z);
        if (!a || !b) {
            worst = 1e9;
            continue;
        }
        worst = (std::max)(worst, static_cast<double>(std::abs(*a - *b)));
    }
    // A sample of 1 cm: within half of it (and the floats').
    check(worst < 0.006, "the own tile the ground MSTS draws (worst " + std::to_string(worst) + " m)");
    if (worst >= 0.006) {
        int shown = 0;
        for (std::uint32_t r = 0; r < assets::terrain_samples && shown < 6; ++r) {
            for (std::uint32_t c = 0; c < assets::terrain_samples && shown < 6; ++c) {
                const double x = (std::min)(c * 2.0 - 1024.0, 1024.0 - 1e-6), z = (std::max)(1024.0 - r * 2.0, -1024.0 + 1e-6);
                const auto a = msts.height(0, 1, x, z);
                const auto b = own_field.height(0, 1, x, z);
                if (!a || !b || std::abs(*a - own.height(r, c)) > 0.006f || std::abs(*b - own.height(r, c)) > 0.006f) {
                    std::cerr << "  sample " << r << ", " << c << ": MSTS " << (a ? *a : -1.0f) << ", own " << own.height(r, c) << ", own field "
                              << (b ? *b : -1.0f) << '\n';
                    ++shown;
                }
            }
        }
    }

    // Its mesh for the rays, the grass and the water.
    const auto mesh = renderer::build_own_tile_mesh(own);
    check(mesh.ok() && mesh.patches.size() == 256 && mesh.vertices.size() == 256u * 17 * 17, "the own tile's mesh: 16 x 16 patches of 17 x 17");
    check(mesh.patches[0].texture == "grass.ace" && mesh.patches[0].microtexture == "microtex.ace", "its patches' textures");
    check(mesh.water.size() == 6, "a water quad over its water patch");
    // The mesh's samples MSTS's (8 m apart).
    bool same = true;
    for (std::uint32_t v = 0; v < 17 && same; ++v) {
        const auto& vertex = mesh.vertices[v];
        // (The north edge is the next tile's in the field: just inside.)
        const auto h = msts.height(0, 1, vertex.position[0], (std::min)(static_cast<double>(vertex.position[2]), 1024.0 - 1e-3));
        same = h && std::abs(*h - vertex.position[1]) < 0.006f;
    }
    check(same, "the mesh's samples on the MSTS ground");

    // MSTS's names read back.
    bool names = true;
    for (const auto& [x, z] : std::vector<std::pair<int, int>>{{0, 0}, {-1, -1}, {16383, -16384}, {-6129, 14896}, {-12345, 4321}, {77, -9}}) {
        const auto name = formats::terrain_tile_name(x, z);
        const auto back = formats::terrain_tile_of_name(name + ".t");
        const auto raw = formats::terrain_tile_of_name("TILES/" + name + "_y.raw");
        names = names && back && back->first == x && back->second == z && raw && *raw == *back;
    }
    check(names, "MSTS tile names read back to their tiles");
    check(!formats::terrain_tile_of_name("w-000123+000456.w") && !formats::terrain_tile_of_name("-1234567x.t"), "other names none");
    // A world file's tile: its .w (any case), not its sounds' .ws beside it
    // (the converter made the sounds the tile's scene).
    const auto world = formats::parse_world_file_name("w-005161+014831.W");
    check(world && world->first == -5161 && world->second == 14831, "a world file's tile");
    check(!formats::parse_world_file_name("w-005161+014831.ws") && formats::parse_world_tile_name("w-005161+014831.ws"),
          "the sounds beside it no world file, their tile still read");
}

} // namespace

int main() {
    selection_checks();
    neighbour_checks();
    grid_checks();
    conversion_checks();
    std::cout << (failures ? "FAILED" : "terrain CDLOD: all checks passed") << '\n';
    return failures ? 1 : 0;
}
