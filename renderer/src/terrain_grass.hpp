// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own grass (not RTS's, docs/grass.md): blades of grass grown on
// the ground near the eye, each a few triangles the vertex shader bends
// (terrain.wgsl, vs_grass), coloured by the ground texture under its root.
// Where it grows: a route's .rtst (its ground textures with grass, the
// seasons without it), else on any ground whose texture is green enough
// (the shader looks); never on the tracks and roads (their axes, the
// forests' clearance) nor in winter or snow.
// Internal to openrts_renderer.

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <openrts/formats/route_grass.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/renderer/terrain_renderer.hpp>

namespace openrts::renderer {
class GrassBlockers;
}

namespace openrts::renderer::detail {

struct GrassInstance {
    float position[3]{}; // in its tile, as the tile's vertices
    float height{};      // m
    float uv[2]{};       // the ground texture's at the root
    float seed{};        // fraction: 0..1; whole part: its share's place, 0..1023 (grass_share)
    float width{};       // m at the root
};

// The grass thins out with distance (docs/grass.md): every tuft within a
// fifth of the reach, from there a share falling as 1/distance, the kept
// ones wider so the ground stays as covered. The near grass is denser by
// as much as the far loses, the tufts drawn about as many as before
// (r0 = reach/5: r0 (2 reach - r0) against reach^2). The shader does the
// same (vs_grass); a tuft past its share shrinks away there, no pop.
inline constexpr float grass_near_share = 0.2f;
inline constexpr float grass_near_boost = 1.0f / (grass_near_share * (2.0f - grass_near_share));
[[nodiscard]] inline float grass_share(const float distance, const float reach) noexcept {
    const float near = grass_near_share * reach > 1.0f ? grass_near_share * reach : 1.0f;
    return distance <= near ? 1.0f : near / distance;
}
static_assert(sizeof(GrassInstance) == 32);

struct GrassGroup {
    std::pair<std::int32_t, std::int32_t> tile;
    std::size_t patch{}; // TerrainTileMesh::patches
    std::uint32_t first{}, count{};
    bool test_colour = true; // its ground not in the .rtst: the shader looks at its colour
};

// A tile's ground as the grass needs it.
struct GrassGround {
    std::uint32_t patches_per_side{}, stride{}; // patches a side; vertices a patch's side
    float sample_size{}, half_extent{};
    std::vector<float> heights;          // the tile's vertices' y
    std::vector<float> uvs;              // their uv, two each
    std::vector<std::string> textures;   // the patches' texture names, lower case
};
// None: no ground to grow on.
[[nodiscard]] std::optional<GrassGround> grass_ground(const TerrainTileMesh& mesh);

// Where the eye is and what is asked for.
struct GrassWish {
    formats::RoutePosition eye;
    // How far the eye gets before what grows now is seen, m: the grass
    // there grows as well.
    double ahead_x = 0.0, ahead_z = 0.0;
    rts::Season season = rts::Season::summer;
    rts::Weather weather = rts::Weather::clear;
    float radius = 0.0f, density = 0.0f;
};
// How far the eye moves before the field is built again, m (a fortieth of
// the reach past 80 m: the far cells' shares change little).
[[nodiscard]] inline double grass_step(const float radius) noexcept {
    return radius > 80.0f ? 0.025 * static_cast<double>(radius) : 2.0;
}

class GrassField {
public:
    // The route's .rtst (none: the shader's colour test).
    void set_settings(std::optional<formats::RouteGrass> settings);
    void add_tile(std::int32_t tile_x, std::int32_t tile_z, GrassGround ground);
    void remove_tile(std::int32_t tile_x, std::int32_t tile_z);
    // The blades within the reach of the eye, the cells still to grow for
    // about `budget_ms`; true when they changed.
    bool update(const GrassWish& wish, double budget_ms);
    // Cells left to grow at the next update.
    [[nodiscard]] bool pending() const noexcept { return pending_; }
    [[nodiscard]] std::size_t left() const noexcept { return left_; }
    [[nodiscard]] std::vector<GrassInstance>& instances() noexcept { return instances_; }
    [[nodiscard]] std::vector<GrassGroup>& groups() noexcept { return groups_; }

private:
    using Ground = GrassGround;
    struct Cell {
        std::size_t patch{};
        bool test_colour = true;
        bool known = false;       // patch, test_colour and full worked out
        std::uint32_t full = 0;   // the tufts tried at the full share
        std::uint32_t tried = 0;  // tried so far (the nearer, the more)
        std::uint32_t seen = 0;   // the last update() that wanted it
        std::vector<GrassInstance> blades; // in the order tried
    };
    using CellKey = std::tuple<std::int32_t, std::int32_t, std::int32_t, std::int32_t>;
    struct CellKeyHash {
        std::size_t operator()(const CellKey& k) const noexcept {
            std::uint64_t h = 0x9E3779B97F4A7C15ull;
            for (const auto v : {std::get<0>(k), std::get<1>(k), std::get<2>(k), std::get<3>(k)})
                h = (h ^ static_cast<std::uint32_t>(v)) * 0x100000001B3ull + (h >> 29);
            return static_cast<std::size_t>(h);
        }
    };
    // The cell's tufts tried up to `share` of its full count (more of them
    // as the eye comes nearer; the ones tried stay).
    void grow(const std::pair<std::int32_t, std::int32_t>& tile, const Ground& ground, std::int32_t cx, std::int32_t cz, Cell& cell,
              float share) const;
    [[nodiscard]] static std::uint32_t wanted_tries(const Cell& cell, float share) noexcept;

    std::optional<formats::RouteGrass> settings_;
    std::map<std::pair<std::int32_t, std::int32_t>, Ground> grounds_;
    // A hash map (2026-12-20: a tree took ~2 ms an update at 120 m's
    // reach, its 3 000 cells looked up three times).
    std::unordered_map<CellKey, Cell, CellKeyHash> cells_;
    std::uint32_t update_count_ = 0;
    std::vector<GrassInstance> instances_; // the last update's; the one who draws them may take them away
    std::vector<GrassGroup> groups_;
    GrassWish last_wish_{};
    bool built_ = false;
    bool any_ = false; // the last update's had blades
    int last_season_ = -1;
    bool last_off_ = false;
    float last_density_ = -1.0f;
    float density_ = 1.0f;
    bool flowers_ = true;
    std::uint64_t last_blockers_ = 0;
    std::shared_ptr<const GrassBlockers> blockers_; // the ones the cells grew with
    bool pending_ = false;                          // cells left to grow at the next update
    std::size_t left_ = 0;                          // how many
    float flower_share_ = 1.0f;
};

// The field grown and built by a thread of its own (2026-12-28; testers: at
// speed the grass did not grow in time). Till then the frame did it, a
// millisecond a frame: at density 1 and 160 km/h a fifth of the cells in
// reach were never caught up, at density 2 and 200 m four fifths, and the
// frame paid 2.5-4 ms for it. The frame now says where the eye is and takes
// what is ready.
class GrassGrower {
public:
    GrassGrower();
    ~GrassGrower();
    GrassGrower(const GrassGrower&) = delete;
    GrassGrower& operator=(const GrassGrower&) = delete;

    void set_settings(std::optional<formats::RouteGrass> settings);
    void add_tile(const TerrainTileMesh& mesh);
    void remove_tile(std::int32_t tile_x, std::int32_t tile_z);
    // Once a frame, `seconds` since the last: what the eye needs asked for,
    // what has grown taken; true when instances() and groups() are new.
    bool update(const formats::RoutePosition& eye, rts::Season season, rts::Weather weather, float radius, float density, double seconds);
    [[nodiscard]] const std::vector<GrassInstance>& instances() const noexcept { return instances_; }
    [[nodiscard]] const std::vector<GrassGroup>& groups() const noexcept { return groups_; }
    // Waits till all that was asked for has grown; the next update() takes
    // it (the tests).
    void settle();
    // Cells in reach not grown yet, as the thread last left them.
    [[nodiscard]] std::size_t left() const;

private:
    void work();
    void change(std::function<void(GrassField&)> what);

    // The frame's side.
    std::optional<GrassWish> asked_;
    formats::RoutePosition last_eye_{};
    double speed_x_ = 0.0, speed_z_ = 0.0; // the eye's, m/s, smoothed
    std::uint64_t asked_blockers_ = 0;
    bool changed_ = true; // the ground or the settings since the last wish
    std::vector<GrassInstance> instances_;
    std::vector<GrassGroup> groups_;

    // Between the two, under the mutex.
    mutable std::mutex mutex_;
    std::condition_variable wake_, idle_;
    std::vector<std::function<void(GrassField&)>> changes_;
    std::optional<GrassWish> wish_;
    std::vector<GrassInstance> ready_instances_;
    std::vector<GrassGroup> ready_groups_;
    bool ready_ = false, busy_ = false, stopping_ = false;
    std::size_t left_ = 0;

    // The thread's alone.
    GrassField field_;
    std::thread thread_; // last: it runs from the constructor on
};

} // namespace openrts::renderer::detail
