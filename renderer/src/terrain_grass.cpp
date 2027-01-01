// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "terrain_grass.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>

#include <openrts/core/profile.hpp>
#include <openrts/renderer/forest_clearance.hpp>
#include <openrts/renderer/grass_blockers.hpp>

namespace openrts::renderer::detail {

namespace {

constexpr float cell_size = 4.0f;          // m: blades cached a cell at a time
constexpr float blades_per_square = 14.0f; // tufts of three // a square metre of the densest ground at density 1
constexpr double tile_size = 2048.0;
// The thread grows the nearest cells for about this long, then hands over
// what there is and looks where the eye is now.
constexpr double grow_budget_ms = 20.0;
constexpr std::size_t grow_at_least = 8;
// From the eye's place to the grass grown for it on the screen, about, s;
// how far ahead that takes it at most, m (a jump is no speed).
constexpr double hand_over_time = 0.1, most_ahead = 12.0;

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

std::optional<GrassGround> grass_ground(const TerrainTileMesh& mesh) {
    if (mesh.patches.empty() || mesh.vertices.empty()) return std::nullopt;
    GrassGround g;
    const auto patches = mesh.patches.size();
    g.patches_per_side = static_cast<std::uint32_t>(std::lround(std::sqrt(static_cast<double>(patches))));
    if (g.patches_per_side == 0 || g.patches_per_side * g.patches_per_side != patches) return std::nullopt;
    const auto per_patch = mesh.vertices.size() / patches;
    g.stride = static_cast<std::uint32_t>(std::lround(std::sqrt(static_cast<double>(per_patch))));
    if (g.stride < 2 || g.stride * g.stride != per_patch) return std::nullopt;
    g.sample_size = mesh.vertices[1].position[0] - mesh.vertices[0].position[0];
    g.half_extent = -mesh.vertices[0].position[0];
    if (g.sample_size <= 0.0f || g.half_extent <= 0.0f) return std::nullopt;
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
    return g;
}

void GrassField::add_tile(const std::int32_t tile_x, const std::int32_t tile_z, GrassGround ground) {
    const std::pair key{tile_x, tile_z};
    grounds_[key] = std::move(ground);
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
    // Most cells have no way nor box near: asked once, not for each tuft.
    const double middle_x = static_cast<double>(tile.first) * tile_size + mx, middle_z = static_cast<double>(tile.second) * tile_size + mz;
    const double way_reach = keep_off + 2.5 + 0.7072 * cell_size;
    const bool ways = axes && axes->nearest(middle_x, middle_z, way_reach) < way_reach;
    const double half = 0.5 * cell_size;
    const bool boxes = blockers && blockers->area_sum(middle_x - half, middle_z - half, middle_x + half, middle_z + half) != 0;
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
        if (boxes && blockers->covers(rx, rz)) continue; // under a platform, a building, a yard
        if (ways) {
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

bool GrassField::update(const GrassWish& wish, const double budget_ms) {
    const auto& [eye, ahead_x, ahead_z, season, weather, radius, density] = wish;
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
        const bool changed = !last_off_ || any_;
        last_off_ = true;
        any_ = false;
        pending_ = false;
        left_ = 0;
        instances_.clear();
        groups_.clear();
        return changed;
    }
    const bool was_off = last_off_;
    last_off_ = false;
    // Again when the eye moved a step, the reach or the tiles changed or
    // cells are left to grow.
    const auto& last = last_wish_.eye;
    const double moved = std::hypot((eye.tile_x - last.tile_x) * tile_size + (eye.x - last.x), (eye.tile_z - last.tile_z) * tile_size + (eye.z - last.z));
    if (built_ && !was_off && !pending_ && moved < grass_step(radius) && radius == last_wish_.radius) return false;
    last_wish_ = wish;
    built_ = true;
    // How far a place is from the eye's way ahead: what the eye is near to
    // when this field is seen, and what it is near to now.
    const double ahead2 = ahead_x * ahead_x + ahead_z * ahead_z;
    const auto distance2 = [&](const double dx, const double dz) {
        const double t = ahead2 > 0.0 ? std::clamp((dx * ahead_x + dz * ahead_z) / ahead2, 0.0, 1.0) : 0.0;
        const double x = dx - t * ahead_x, z = dz - t * ahead_z;
        return x * x + z * z;
    };
    const double reach = radius + std::sqrt(ahead2); // the box about the eye that holds them all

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
        if (std::abs(ex) > g.half_extent + reach || std::abs(ez) > g.half_extent + reach) continue;
        const auto cells_side = static_cast<std::int32_t>(std::lround(2.0f * g.half_extent / cell_size));
        const auto c0 = static_cast<std::int32_t>(std::floor((ex - reach + g.half_extent) / cell_size));
        const auto c1 = static_cast<std::int32_t>(std::floor((ex + reach + g.half_extent) / cell_size));
        const auto r0 = static_cast<std::int32_t>(std::floor((ez - reach + g.half_extent) / cell_size));
        const auto r1 = static_cast<std::int32_t>(std::floor((ez + reach + g.half_extent) / cell_size));
        for (auto cz = (std::max)(r0, 0); cz <= (std::min)(r1, cells_side - 1); ++cz) {
            for (auto cx = (std::max)(c0, 0); cx <= (std::min)(c1, cells_side - 1); ++cx) {
                const double dx = (cx + 0.5) * cell_size - g.half_extent - ex;
                const double dz = (cz + 0.5) * cell_size - g.half_extent - ez;
                const double d2 = distance2(dx, dz);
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
    // nearest first.
    std::vector<Seen*> short_of;
    for (auto& c : seen)
        if (!c.cell || !c.cell->known || c.cell->tried < wanted_tries(*c.cell, c.share)) short_of.push_back(&c);
    std::sort(short_of.begin(), short_of.end(), [](const Seen* a, const Seen* b) { return a->distance2 < b->distance2; });
    const auto grow_from = std::chrono::steady_clock::now();
    std::size_t grown = 0;
    for (auto* c : short_of) {
        if (grown >= grow_at_least
            && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - grow_from).count() > budget_ms)
            break;
        if (!c->cell) {
            c->cell = &cells_[c->key];
            c->cell->seen = stamp;
        }
        grow({std::get<0>(c->key), std::get<1>(c->key)}, *c->ground, std::get<2>(c->key), std::get<3>(c->key), *c->cell, c->share);
        ++grown;
    }
    left_ = short_of.size() - grown;
    pending_ = left_ > 0;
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
    any_ = !instances_.empty();
    if (static const bool trace = std::getenv("OPENRTS_GRASS_TRACE") != nullptr; trace) {
        std::cout << "grass: " << instances_.size() << " blades, " << groups_.size() << " groups, " << cells_.size() << " cells, "
                  << left_ << " of " << seen.size() << " left to grow, settings "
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

GrassGrower::GrassGrower() : thread_([this] { work(); }) {}

GrassGrower::~GrassGrower() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    thread_.join();
}

void GrassGrower::change(std::function<void(GrassField&)> what) {
    // The thread takes them up with the next wish, which they call for.
    const std::lock_guard lock(mutex_);
    changes_.push_back(std::move(what));
    changed_ = true;
}

void GrassGrower::set_settings(std::optional<formats::RouteGrass> settings) {
    change([settings = std::move(settings)](GrassField& field) mutable { field.set_settings(std::move(settings)); });
}

void GrassGrower::add_tile(const TerrainTileMesh& mesh) {
    auto ground = grass_ground(mesh);
    if (!ground) return;
    change([x = mesh.tile_x, z = mesh.tile_z, ground = std::move(*ground)](GrassField& field) mutable { field.add_tile(x, z, std::move(ground)); });
}

void GrassGrower::remove_tile(const std::int32_t tile_x, const std::int32_t tile_z) {
    change([tile_x, tile_z](GrassField& field) { field.remove_tile(tile_x, tile_z); });
}

bool GrassGrower::update(const formats::RoutePosition& eye, const rts::Season season, const rts::Weather weather, const float radius,
                         const float density, const double seconds) {
    const auto from = [&eye](const formats::RoutePosition& other) {
        return std::pair{(eye.tile_x - other.tile_x) * tile_size + (eye.x - other.x), (eye.tile_z - other.tile_z) * tile_size + (eye.z - other.z)};
    };
    // The eye's speed, over about a fifth of a second.
    if (asked_ && seconds > 0.0) {
        const auto [dx, dz] = from(last_eye_);
        const double take = (std::min)(seconds / 0.2, 1.0);
        if (std::hypot(dx, dz) > 50.0 + 200.0 * seconds) { // a jump
            speed_x_ = speed_z_ = 0.0;
        } else {
            speed_x_ += (dx / seconds - speed_x_) * take;
            speed_z_ += (dz / seconds - speed_z_) * take;
        }
    }
    last_eye_ = eye;

    const auto blockers = grass_blockers_generation();
    const bool off = density <= 0.0f;
    bool ask = !asked_ || changed_ || season != asked_->season || weather != asked_->weather || radius != asked_->radius
               || density != asked_->density || blockers != asked_blockers_;
    if (off && asked_ && asked_->density <= 0.0f) ask = changed_; // off and known to be: its tiles kept up alone
    if (!ask && !off) {
        const auto [dx, dz] = from(asked_->eye);
        ask = std::hypot(dx, dz) >= grass_step(radius);
    }
    if (ask) {
        GrassWish wish{.eye = eye,
                       .ahead_x = speed_x_ * hand_over_time,
                       .ahead_z = speed_z_ * hand_over_time,
                       .season = season,
                       .weather = weather,
                       .radius = radius,
                       .density = density};
        if (const double far = std::hypot(wish.ahead_x, wish.ahead_z); far > most_ahead) {
            wish.ahead_x *= most_ahead / far;
            wish.ahead_z *= most_ahead / far;
        }
        asked_ = wish;
        asked_blockers_ = blockers;
        changed_ = false;
        {
            const std::lock_guard lock(mutex_);
            wish_ = wish;
        }
        wake_.notify_one();
    }
    const std::lock_guard lock(mutex_);
    if (!ready_) return false;
    // The ones drawn till now go back, their memory with them.
    std::swap(instances_, ready_instances_);
    std::swap(groups_, ready_groups_);
    ready_ = false;
    return true;
}

void GrassGrower::settle() {
    std::unique_lock lock(mutex_);
    idle_.wait(lock, [this] { return !busy_ && !wish_; });
}

std::size_t GrassGrower::left() const {
    const std::lock_guard lock(mutex_);
    return left_;
}

void GrassGrower::work() {
    OPENRTS_THREAD_NAME("grass");
    std::optional<GrassWish> wish;
    std::vector<std::function<void(GrassField&)>> changes;
    std::unique_lock lock(mutex_);
    for (;;) {
        // Cells left to grow: on at once, for the newest wish.
        if (!field_.pending()) {
            busy_ = false;
            idle_.notify_all();
            wake_.wait(lock, [this] { return stopping_ || wish_; });
        }
        if (stopping_) return;
        busy_ = true;
        if (wish_) {
            wish = std::exchange(wish_, std::nullopt);
            changes.swap(changes_);
        }
        lock.unlock();
        for (auto& change : changes) change(field_);
        changes.clear();
        const bool fresh = field_.update(*wish, grow_budget_ms);
        lock.lock();
        left_ = field_.left();
        if (fresh) {
            std::swap(ready_instances_, field_.instances());
            std::swap(ready_groups_, field_.groups());
            ready_ = true;
        }
    }
}

} // namespace openrts::renderer::detail
