#pragma once

// openRTS's own grass (not RTS's, docs/grass.md): blades of grass grown on
// the ground near the eye, each a few triangles the vertex shader bends
// (terrain.wgsl, vs_grass), coloured by the ground texture under its root.
// Where it grows: a route's .rtst (its ground textures with grass, the
// seasons without it), else on any ground whose texture is green enough
// (the shader looks); never on the tracks and roads (their axes, the
// forests' clearance) nor in winter or snow.
// Internal to openrts_renderer.

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <optional>
#include <string>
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

class GrassField {
public:
    // The route's .rtst (none: the shader's colour test).
    void set_settings(std::optional<formats::RouteGrass> settings);
    [[nodiscard]] bool has_settings() const noexcept { return settings_.has_value(); }
    void add_tile(const TerrainTileMesh& mesh);
    void remove_tile(std::int32_t tile_x, std::int32_t tile_z);
    // The blades within `radius` m of the eye; true when they changed.
    bool update(const formats::RoutePosition& eye, rts::Season season, rts::Weather weather, float radius, float density);
    [[nodiscard]] const std::vector<GrassInstance>& instances() const noexcept { return instances_; }
    [[nodiscard]] const std::vector<GrassGroup>& groups() const noexcept { return groups_; }

private:
    struct Ground {
        std::uint32_t patches_per_side{}, stride{}; // patches a side; vertices a patch's side
        float sample_size{}, half_extent{};
        std::vector<float> heights;          // the tile's vertices' y
        std::vector<float> uvs;              // their uv, two each
        std::vector<std::string> textures;   // the patches' texture names, lower case
    };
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
    std::vector<GrassInstance> instances_;
    std::vector<GrassGroup> groups_;
    formats::RoutePosition last_eye_{};
    bool built_ = false;
    int last_season_ = -1;
    bool last_off_ = false;
    float last_density_ = -1.0f;
    float density_ = 1.0f;
    bool flowers_ = true;
    std::uint64_t last_blockers_ = 0;
    std::shared_ptr<const GrassBlockers> blockers_; // the ones the cells grew with
    bool pending_ = false;                          // cells left to grow next frame
    float flower_share_ = 1.0f;
};

} // namespace openrts::renderer::detail
