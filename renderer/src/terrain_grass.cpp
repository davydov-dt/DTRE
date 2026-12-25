#include "terrain_grass.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>

#include <openrts/renderer/forest_clearance.hpp>
#include <openrts/renderer/grass_blockers.hpp>

namespace openrts::renderer::detail {

namespace {

constexpr float cell_size = 4.0f;          // m: blades cached a cell at a time
constexpr float blades_per_square = 14.0f; // tufts of three // a square metre of the densest ground at density 1
constexpr double tile_size = 2048.0;
// The cells grown in one update at most for about this long, the nearest
// first; the rest in the next frames. A whole field (about 900 cells at
// 64 m) took 5 ms in one frame.
constexpr double grow_budget_ms = 1.0;
constexpr std::size_t grow_at_least = 8;

std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// A small hash: three integers to 0..1.
float hash01(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    std::uint32_t h = a * 0x8DA6B343u ^ b * 0xD8163841u ^ c * 0xCB1AB31Fu;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return static_cast<float>(h & 0xFFFFFFu) / 16777216.0f;
}

// Clumps: smooth value noise over the route, 0..1, about `scale` m across.
float clump(const double x, const double z, const double scale) {
    const double gx = x / scale, gz = z / scale;
    const auto ix = static_cast<std::int64_t>(std::floor(gx)), iz = static_cast<std::int64_t>(std::floor(gz));
    auto fx = static_cast<float>(gx - static_cast<double>(ix)), fz = static_cast<float>(gz - static_cast<double>(iz));
    fx = fx * fx * (3.0f - 2.0f * fx);
    fz = fz * fz * (3.0f - 2.0f * fz);
    const auto at = [](const std::int64_t a, const std::int64_t b) {
        return hash01(static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(b), 0x51u);
    };
    const float top = at(ix, iz) * (1.0f - fx) + at(ix + 1, iz) * fx;
    const float bottom = at(ix, iz + 1) * (1.0f - fx) + at(ix + 1, iz + 1) * fx;
    return top * (1.0f - fz) + bottom * fz;
}

} // namespace

void GrassField::set_settings(std::optional<formats::RouteGrass> settings) {
    settings_ = std::move(settings);
    cells_.clear();
    built_ = false;
}

void GrassField::add_tile(const TerrainTileMesh& mesh) {
    if (mesh.patches.empty() || mesh.vertices.empty()) return;
    Ground g;
    const auto patches = mesh.patches.size();
    g.patches_per_side = static_cast<std::uint32_t>(std::lround(std::sqrt(static_cast<double>(patches))));
    if (g.patches_per_side == 0 || g.patches_per_side * g.patches_per_side != patches) return;
    const auto per_patch = mesh.vertices.size() / patches;
    g.stride = static_cast<std::uint32_t>(std::lround(std::sqrt(static_cast<double>(per_patch))));
    if (g.stride < 2 || g.stride * g.stride != per_patch) return;
    g.sample_size = mesh.vertices[1].position[0] - mesh.vertices[0].position[0];
    g.half_extent = -mesh.vertices[0].position[0];
    if (g.sample_size <= 0.0f || g.half_extent <= 0.0f) return;
    g.heights.reserve(mesh.vertices.size());
    g.uvs.reserve(mesh.vertices.size() * 2);
    for (const auto& v : mesh.vertices) {
        g.heights.push_back(v.position[1]);
        g.uvs.push_back(v.uv[0]);
        g.uvs.push_back(v.uv[1]);
    }
    for (const auto& p : mesh.patches) {
        auto name = p.texture;
        const auto slash = name.find_last_of("/\\");
        if (slash != std::string::npos) name = name.substr(slash + 1);
        g.textures.push_back(lower(name));
    }
    const std::pair key{mesh.tile_x, mesh.tile_z};
    grounds_[key] = std::move(g);
    std::erase_if(cells_, [&](const auto& entry) { return std::get<0>(entry.first) == key.first && std::get<1>(entry.first) == key.second; });
    built_ = false;
}

void GrassField::remove_tile(const std::int32_t tile_x, const std::int32_t tile_z) {
    grounds_.erase({tile_x, tile_z});
    std::erase_if(cells_, [&](const auto& entry) { return std::get<0>(entry.first) == tile_x && std::get<1>(entry.first) == tile_z; });
    built_ = false;
}

std::uint32_t GrassField::wanted_tries(const Cell& cell, const float share) noexcept {
    return (std::min)(cell.full, static_cast<std::uint32_t>(std::ceil(static_cast<float>(cell.full) * std::clamp(share, 0.0f, 1.0f))));
}

void GrassField::grow(const std::pair<std::int32_t, std::int32_t>& tile, const Ground& g, const std::int32_t cx, const std::int32_t cz,
                      Cell& cell, const float share) const {
    cell.known = true;
    const auto spp = g.stride - 1;
    const float patch_size = static_cast<float>(spp) * g.sample_size;
    // The cell's middle: which patch.
    const float mx = (static_cast<float>(cx) + 0.5f) * cell_size - g.half_extent;
    const float mz = (static_cast<float>(cz) + 0.5f) * cell_size - g.half_extent;
    const auto pc = static_cast<std::int32_t>(std::floor((mx + g.half_extent) / patch_size));
    const auto pr = static_cast<std::int32_t>(std::floor((g.half_extent - mz) / patch_size));
    if (pc < 0 || pr < 0 || pc >= static_cast<std::int32_t>(g.patches_per_side) || pr >= static_cast<std::int32_t>(g.patches_per_side)) return;
    cell.patch = static_cast<std::size_t>(pr) * g.patches_per_side + static_cast<std::size_t>(pc);
    // The .rtst's ground (its density and height), else any ground the
    // shader finds green (Kuban's .rtst names its embankments alone).
    // Taller since 2026-12-20 (0.45 m, the .rtst's x 0.3: testers found it
    // lost in the ground).
    float density = 1.0f, height = 0.6f;
    cell.test_colour = true;
    if (settings_) {
        const auto found = settings_->grounds.find(g.textures[cell.patch]);
        if (found != settings_->grounds.end()) {
            density = std::clamp(found->second.density / 2.5f, 0.2f, 1.2f);
            height = std::clamp(found->second.height * 0.4f, 0.3f, 1.1f);
            cell.test_colour = false;
        }
    }
    cell.full = static_cast<std::uint32_t>((std::max)(0.0f, blades_per_square * density * density_ * grass_near_boost * cell_size * cell_size));
    const auto count = static_cast<int>(wanted_tries(cell, share));
    if (count <= static_cast<int>(cell.tried)) return;
    const auto base = static_cast<std::size_t>(cell.patch) * g.stride * g.stride;
    const auto axes = forest_clearance_axes();
    const auto& blockers = blockers_;
    const float keep_off = settings_ && settings_->from_track > 0.0f ? (std::max)(settings_->from_track - 3.0f, 0.8f) : 1.2f;
    const auto ux = static_cast<std::uint32_t>(cx) * 7919u + static_cast<std::uint32_t>(tile.first) * 104729u;
    const auto uz = static_cast<std::uint32_t>(cz) * 6151u + static_cast<std::uint32_t>(tile.second) * 130363u;
    const auto first = static_cast<int>(cell.tried);
    cell.tried = static_cast<std::uint32_t>(count);
    cell.blades.reserve(static_cast<std::size_t>(count));
    for (int k = first; k < count; ++k) {
        const auto kk = static_cast<std::uint32_t>(k);
        const float x = (static_cast<float>(cx) + hash01(ux, uz, kk * 3u)) * cell_size - g.half_extent;
        const float z = (static_cast<float>(cz) + hash01(ux, uz, kk * 3u + 1u)) * cell_size - g.half_extent;
        // The sample square in the patch, and where in it.
        const float col = (x + g.half_extent) / g.sample_size - static_cast<float>(pc) * static_cast<float>(spp);
        const float row = (g.half_extent - z) / g.sample_size - static_cast<float>(pr) * static_cast<float>(spp);
        const auto j = static_cast<std::uint32_t>(std::clamp(static_cast<int>(col), 0, static_cast<int>(spp) - 1));
        const auto i = static_cast<std::uint32_t>(std::clamp(static_cast<int>(row), 0, static_cast<int>(spp) - 1));
        const float fx = std::clamp(col - static_cast<float>(j), 0.0f, 1.0f);
        const float fz = std::clamp(row - static_cast<float>(i), 0.0f, 1.0f);
        const auto a = base + i * g.stride + j, b = a + 1, c = a + g.stride, d = c + 1;
        if (d >= g.heights.size()) continue;
        const auto lerp2 = [&](const float va, const float vb, const float vc, const float vd) {
            return (va * (1.0f - fx) + vb * fx) * (1.0f - fz) + (vc * (1.0f - fx) + vd * fx) * fz;
        };
        const double rx = static_cast<double>(tile.first) * tile_size + x;
        const double rz = static_cast<double>(tile.second) * tile_size + z;
        // Off the ways, and short at the ballast's edge, taller away from it.
        float edge = 1.0f;
        if (blockers && blockers->covers(rx, rz)) continue; // under a platform, a building, a yard
        if (axes) {
            const auto near = axes->nearest(rx, rz, keep_off + 2.5f);
            if (near < keep_off) continue;
            edge = 0.3f + 0.7f * std::clamp(static_cast<float>(near - keep_off) / 2.5f, 0.0f, 1.0f);
        }
        // Clumps and bare spots, tall and short tufts: no even wall.
        const float big = clump(rx, rz, 7.0), small = clump(rx + 500.0, rz - 300.0, 1.8);
        const float lush = big * 0.65f + small * 0.35f;
        if (lush < 0.25f + 0.35f * hash01(ux + 3u, uz, kk)) continue;
        GrassInstance blade;
        blade.position[0] = x;
        blade.position[1] = lerp2(g.heights[a], g.heights[b], g.heights[c], g.heights[d]) - 0.02f;
        blade.position[2] = z;
        blade.uv[0] = lerp2(g.uvs[a * 2], g.uvs[b * 2], g.uvs[c * 2], g.uvs[d * 2]);
        blade.uv[1] = lerp2(g.uvs[a * 2 + 1], g.uvs[b * 2 + 1], g.uvs[c * 2 + 1], g.uvs[d * 2 + 1]);
        // Its place among the cell's tries: the share it is drawn within.
        const float place = std::floor((std::min)(1023.0f, (static_cast<float>(k) + 0.5f) / static_cast<float>(cell.full) * 1024.0f));
        blade.seed = place + hash01(ux, uz, kk * 3u + 2u);
        const float r = hash01(uz, ux, kk);
        blade.height = height * edge * (0.25f + 1.1f * lush) * (0.5f + 0.7f * r * r);
        blade.width = 0.02f + 0.02f * hash01(ux + 17u, uz, kk);
        // Flowers in spring and summer, in the lush clumps.
        if (flowers_ && hash01(ux + 29u, uz, kk) < 0.06f * small * small * flower_share_) {
            blade.width = -0.006f;
            blade.height = height * (0.9f + 0.5f * r);
        }
        cell.blades.push_back(blade);
    }
}

bool GrassField::update(const formats::RoutePosition& eye, const rts::Season season, const rts::Weather weather, const float radius,
                        const float density) {
    // Winter, snow lying or falling, a season the route has none in, or off.
    const int season_index = static_cast<int>(season);
    bool off = density <= 0.0f || season == rts::Season::winter || weather == rts::Weather::snow;
    if (settings_ && settings_->no_grass_seasons.contains(season_index)) off = true;
    if (season_index != last_season_ || std::abs(density - last_density_) > 1e-3f) {
        cells_.clear();
        built_ = false;
    }
    // New blockers (objects placed or their models loaded round the eye):
    // only the cells whose ground they changed grow again. Till 2026-12-20
    // the whole field did, for every model loaded: 5 ms frames in a row.
    if (const auto blockers_now = grass_blockers_generation(); blockers_now != last_blockers_) {
        last_blockers_ = blockers_now;
        auto fresh = grass_blockers();
        if (fresh != blockers_) {
            std::erase_if(cells_, [&](const auto& entry) {
                const auto& [tx, tz, cx, cz] = entry.first;
                const auto ground = grounds_.find({tx, tz});
                if (ground == grounds_.end()) return true;
                const double x0 = tx * tile_size + cx * static_cast<double>(cell_size) - ground->second.half_extent;
                const double z0 = tz * tile_size + cz * static_cast<double>(cell_size) - ground->second.half_extent;
                const auto sum = [&](const std::shared_ptr<const GrassBlockers>& b) {
                    return b ? b->area_sum(x0, z0, x0 + cell_size, z0 + cell_size) : std::uint64_t{0};
                };
                return sum(blockers_) != sum(fresh);
            });
            blockers_ = std::move(fresh);
            built_ = false;
        }
    }
    last_season_ = season_index;
    last_density_ = density;
    density_ = density;
    flowers_ = season == rts::Season::spring || season == rts::Season::summer;
    if (off) {
        const bool changed = !last_off_ || !instances_.empty();
        last_off_ = true;
        instances_.clear();
        groups_.clear();
        return changed;
    }
    const bool was_off = last_off_;
    last_off_ = false;
    // Again when the eye moved 2 m (a fortieth of the reach past 80 m: the
    // far cells' shares change little), the tiles changed or cells are left
    // to grow.
    const double moved = std::hypot((eye.tile_x - last_eye_.tile_x) * tile_size + (eye.x - last_eye_.x),
                                    (eye.tile_z - last_eye_.tile_z) * tile_size + (eye.z - last_eye_.z));
    if (built_ && !was_off && !pending_ && moved < (std::max)(2.0, 0.025 * static_cast<double>(radius))) return false;
    last_eye_ = eye;
    built_ = true;

    struct Seen {
        double distance2;
        CellKey key;
        const Ground* ground;
        float share; // of the cell's tufts, at its nearest point
        Cell* cell;  // null till grown
    };
    std::vector<Seen> seen;
    seen.reserve(static_cast<std::size_t>(3.2 * (radius + cell_size) * (radius + cell_size) / (cell_size * cell_size)) + 16);
    const std::uint32_t stamp = ++update_count_;
    for (const auto& [key, g] : grounds_) {
        const double ex = (eye.tile_x - key.first) * tile_size + eye.x;
        const double ez = (eye.tile_z - key.second) * tile_size + eye.z;
        if (std::abs(ex) > g.half_extent + radius || std::abs(ez) > g.half_extent + radius) continue;
        const auto cells_side = static_cast<std::int32_t>(std::lround(2.0f * g.half_extent / cell_size));
        const auto c0 = static_cast<std::int32_t>(std::floor((ex - radius + g.half_extent) / cell_size));
        const auto c1 = static_cast<std::int32_t>(std::floor((ex + radius + g.half_extent) / cell_size));
        const auto r0 = static_cast<std::int32_t>(std::floor((ez - radius + g.half_extent) / cell_size));
        const auto r1 = static_cast<std::int32_t>(std::floor((ez + radius + g.half_extent) / cell_size));
        for (auto cz = (std::max)(r0, 0); cz <= (std::min)(r1, cells_side - 1); ++cz) {
            for (auto cx = (std::max)(c0, 0); cx <= (std::min)(c1, cells_side - 1); ++cx) {
                const double dx = (cx + 0.5) * cell_size - g.half_extent - ex;
                const double dz = (cz + 0.5) * cell_size - g.half_extent - ez;
                const double d2 = dx * dx + dz * dz;
                if (d2 > (radius + cell_size) * (radius + cell_size)) continue;
                const CellKey ck{key.first, key.second, cx, cz};
                const auto nearest = (std::max)(0.0, std::sqrt(d2) - 0.7072 * cell_size);
                Cell* cell = nullptr;
                if (const auto it = cells_.find(ck); it != cells_.end()) {
                    cell = &it->second;
                    cell->seen = stamp;
                }
                seen.push_back({d2, ck, &g, grass_share(static_cast<float>(nearest), radius), cell});
            }
        }
    }
    // The cells short of their share (new, or the eye came nearer), the
    // nearest first, for about a millisecond.
    std::vector<Seen*> short_of;
    for (auto& c : seen)
        if (!c.cell || !c.cell->known || c.cell->tried < wanted_tries(*c.cell, c.share)) short_of.push_back(&c);
    std::sort(short_of.begin(), short_of.end(), [](const Seen* a, const Seen* b) { return a->distance2 < b->distance2; });
    const auto grow_from = std::chrono::steady_clock::now();
    std::size_t grown = 0;
    for (auto* c : short_of) {
        if (grown >= grow_at_least
            && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - grow_from).count() > grow_budget_ms)
            break;
        if (!c->cell) {
            c->cell = &cells_[c->key];
            c->cell->seen = stamp;
        }
        grow({std::get<0>(c->key), std::get<1>(c->key)}, *c->ground, std::get<2>(c->key), std::get<3>(c->key), *c->cell, c->share);
        ++grown;
    }
    pending_ = grown < short_of.size();
    // Each cell's tufts within its share (they are in the order tried, their
    // places rising).
    // (Sorted by tile, patch and colour test, not a map of lists: 2026-12-20.)
    struct Taken {
        std::int32_t tile_x, tile_z;
        std::size_t patch;
        bool test_colour;
        const Cell* cell;
        std::size_t count;
    };
    std::vector<Taken> taken;
    taken.reserve(seen.size());
    std::size_t blade_count = 0;
    for (const auto& c : seen) {
        if (!c.cell || c.cell->blades.empty()) continue;
        const auto& blades = c.cell->blades;
        const float limit = c.share * 1024.0f;
        const auto end = std::partition_point(blades.begin(), blades.end(), [&](const GrassInstance& b) { return std::floor(b.seed) < limit; });
        const auto count = static_cast<std::size_t>(end - blades.begin());
        if (count == 0) continue;
        taken.push_back({std::get<0>(c.key), std::get<1>(c.key), c.cell->patch, c.cell->test_colour, c.cell, count});
        blade_count += count;
    }
    std::sort(taken.begin(), taken.end(), [](const Taken& a, const Taken& b) {
        return std::tie(a.tile_x, a.tile_z, a.patch, a.test_colour) < std::tie(b.tile_x, b.tile_z, b.patch, b.test_colour);
    });
    // Cells well out of reach dropped.
    if (cells_.size() > seen.size() * 2 + 256) std::erase_if(cells_, [&](const auto& entry) { return entry.second.seen != stamp; });
    instances_.clear();
    instances_.reserve(blade_count);
    groups_.clear();
    for (std::size_t i = 0; i < taken.size();) {
        const auto& head = taken[i];
        GrassGroup group{.tile = {head.tile_x, head.tile_z},
                         .patch = head.patch,
                         .first = static_cast<std::uint32_t>(instances_.size()),
                         .test_colour = head.test_colour};
        for (; i < taken.size() && taken[i].tile_x == head.tile_x && taken[i].tile_z == head.tile_z && taken[i].patch == head.patch
               && taken[i].test_colour == head.test_colour;
             ++i)
            instances_.insert(instances_.end(), taken[i].cell->blades.begin(), taken[i].cell->blades.begin() + static_cast<std::ptrdiff_t>(taken[i].count));
        group.count = static_cast<std::uint32_t>(instances_.size()) - group.first;
        if (group.count > 0) groups_.push_back(group);
    }
    if (static const bool trace = std::getenv("OPENRTS_GRASS_TRACE") != nullptr; trace) {
        std::cout << "grass: " << instances_.size() << " blades, " << groups_.size() << " groups, " << cells_.size() << " cells, "
                  << short_of.size() - grown << " of " << seen.size() << " left to grow, settings "
                  << (settings_ ? settings_->grounds.size() : 0) << " grounds, blockers " << (grass_blockers() ? grass_blockers()->size() : 0) << std::endl;
        static int told = 0;
        if (told++ < 2) {
            for (const auto& [k, g] : grounds_) {
                for (std::size_t p = 0; p < g.textures.size() && p < 6; ++p) std::cout << "  ground texture '" << g.textures[p] << "'" << std::endl;
                break;
            }
            if (settings_) for (const auto& [name, _] : settings_->grounds) std::cout << "  rtst ground '" << name << "'" << std::endl;
        }
    }
    return true;
}

} // namespace openrts::renderer::detail
