// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "graphics_quality.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

#include <openrts/renderer/scene_effects.hpp>

namespace openrts::viewer {
namespace {

struct RowText {
    const char* label;
    bool new_renderer;
    std::array<const char*, 6> names;
    std::array<const char*, 6> about;
    int count;
};

// The levels follow the presets' steps (apply_graphics_preset): Low, Medium,
// High, Ultra, Burning watts.
const RowText rows[quality_row_count] = {
    {"Renderer",
     false,
     {"As in RTS", "openRTS"},
     {"The picture as RTS draws it: the fastest; openRTS's shadows, soft shade and lamps do not work.",
      "openRTS's light: the sun's shadows, soft shade in the corners, the lamps, ray tracing."},
     2},
    {"Texture quality",
     false,
     {"Low", "Medium", "High", "Max."},
     {"Textures up to 256 texels a side: the least video memory, blurred up close.", "Textures up to 512 texels a side.",
      "Textures up to 1024 texels a side.", "As the route's and the trains' files have them: the sharpest, the most video memory."},
     4},
    {"Shadow quality",
     true,
     {"Off", "Low", "Medium", "High", "Ultra"},
     {"No shadows of the sun.", "Shadows up to 150 m, coarse; none in the cab.", "Shadows up to 250 m, and in the cab.",
      "Shadows up to 500 m, sharper far off.", "Shadows up to 1000 m: the heaviest for the video card."},
     5},
    {"Shader quality",
     false,
     {"Low", "Medium", "High", "Ultra", "Max."},
     {"Walls, stones and sleepers flat, as in RTS.", "Brick, stone and sleepers in relief up to 20 m.", "In relief up to 30 m.",
      "In relief up to 50 m.", "In relief up to 80 m."},
     5},
    {"Ambient occlusion (AO)",
     true,
     {"Off", "Lighter", "Full"},
     {"No soft shade in corners and gaps.", "Soft shade in corners and gaps, coarser but faster.",
      "Soft shade in corners, gaps and under the cars."},
     3},
    {"Lamps",
     true,
     {"Low", "Medium", "High", "Ultra", "Max."},
     {"Up to 8 lamps light one place, no shadows, the signals do not light the track.", "Up to 16 lamps, the nearest one's shadow.", "Up to 24 lamps, shadows of the 3 nearest.",
      "Up to 32 lamps, shadows of 8.", "Up to 64 lamps, shadows of 8: big stations at night."},
     5},
    {"Effects",
     true,
     {"Low", "Medium", "High", "Max."},
     {"No cloud shadows, no mist.", "Cloud shadows run over the ground; mist by night and in damp weather.", "And the sun's rays through the clouds.",
      "And the lamps' light in the misty air."},
     4},
    {"Draw distance",
     false,
     {"1200 m", "1500 m", "1800 m", "2500 m", "4000 m"},
     {"The world seen up to 1200 m: the lightest for the processor.", "The world seen up to 1500 m.", "The world seen up to 1800 m.",
      "The world seen up to 2500 m.", "The world seen up to 4000 m: heavy for the processor."},
     5},
    {"Grass",
     false,
     {"Off", "Little", "Some", "Much", "Very much", "Max."},
     {"No grass.", "Sparse grass up to 60 m.", "Sparse grass up to 90 m.", "Grass up to 120 m.", "Thicker, up to 160 m.",
      "Thicker, up to 200 m."},
     6},
    {"People on the platforms",
     false,
     {"No people", "Few", "Many"},
     {"Empty platforms.", "A few people waiting at each platform.", "Crowded platforms."},
     3},
    {"Side mirrors",
     false,
     {"Off", "Ordinary", "Detailed"},
     {"The trains' mirrors reflect nothing.", "The mirrors near you reflect the train and the track.",
      "Sharper, farther to see, and from farther off."},
     3},
    {"Ray tracing",
     true,
     {"Off", "Shadows", "Shadows and light", "Everything"},
     {"No ray tracing.", "Exact sun shadows by rays. Needs an NVIDIA RTX or a Radeon RX 6000 or newer.",
      "And the sky's light and the light thrown back by the ground and the walls.", "And reflections in shiny things. Very heavy."},
     4},
};

const RowText& text(const QualityRow row) noexcept { return rows[static_cast<std::size_t>(row)]; }

int clamp_level(const QualityRow row, const int level) noexcept { return std::clamp(level, 0, text(row).count - 1); }

// The step nearest to `value`.
template <std::size_t N>
int nearest(const float value, const std::array<float, N>& steps) noexcept {
    int best = 0;
    for (int i = 1; i < static_cast<int>(N); ++i)
        if (std::abs(value - steps[static_cast<std::size_t>(i)]) < std::abs(value - steps[static_cast<std::size_t>(best)])) best = i;
    return best;
}

constexpr std::array<float, 5> draw_distances{1200.0f, 1500.0f, 1800.0f, 2500.0f, 4000.0f};
// Sparser and farther (2026-12-20, the developer's look: 0.25 to 120 m,
// about 0.3 ms on an RTX 4070 Ti SUPER). The near fifth of the reach is
// 2.78 times as dense as the setting (terrain_grass.hpp): 0.25 there is the
// old 0.7. The cost goes as density x reach squared.
constexpr std::array<float, 5> grass_densities{0.15f, 0.2f, 0.25f, 0.3f, 0.35f};
constexpr std::array<float, 5> grass_reaches{60.0f, 90.0f, 120.0f, 160.0f, 200.0f};

} // namespace

const char* quality_row_label(const QualityRow row) noexcept { return text(row).label; }

int quality_level_count(const QualityRow row) noexcept { return text(row).count; }

const char* quality_level_name(const QualityRow row, const int level) noexcept {
    return text(row).names[static_cast<std::size_t>(clamp_level(row, level))];
}

const char* quality_level_about(const QualityRow row, const int level) noexcept {
    return text(row).about[static_cast<std::size_t>(clamp_level(row, level))];
}

bool quality_row_new_renderer(const QualityRow row) noexcept { return text(row).new_renderer; }

int quality_level(const GraphicsSettings& s, const QualityRow row) noexcept {
    const auto& e = s.effects;
    switch (row) {
    case QualityRow::renderer: return s.experimental ? 1 : 0;
    case QualityRow::textures: return 3 - std::clamp(s.texture_size, 0, 3);
    case QualityRow::shadows:
        if (!e.shadows) return 0;
        return e.shadow_distance <= 175.0f ? 1 : e.shadow_distance <= 375.0f ? 2 : e.shadow_distance <= 750.0f ? 3 : 4;
    case QualityRow::shaders:
        if (!e.parallax) return 0;
        return e.parallax_distance <= 25.0f ? 1 : e.parallax_distance <= 40.0f ? 2 : e.parallax_distance <= 65.0f ? 3 : 4;
    case QualityRow::occlusion: return !e.ambient_occlusion ? 0 : e.occlusion_low ? 1 : 2;
    case QualityRow::lamps:
        return e.lamps_per_cluster <= 12 ? 0 : e.lamps_per_cluster <= 20 ? 1 : e.lamps_per_cluster <= 28 ? 2 : e.lamps_per_cluster <= 48 ? 3 : 4;
    case QualityRow::effects: return !s.cloud_shadows ? 0 : !e.light_shafts ? 1 : e.lamp_air ? 3 : 2;
    case QualityRow::draw_distance: return nearest(s.world_draw_distance, draw_distances);
    case QualityRow::grass: return s.grass ? 1 + nearest(s.grass_reach, grass_reaches) : 0;
    case QualityRow::people: return platform_people_shown(s.platform_people, s.experimental);
    case QualityRow::mirrors: return side_mirrors_shown(s.side_mirrors, s.experimental);
    case QualityRow::rays:
        if (e.ray_reflections) return 3;
        if (e.ray_sky > 0 || e.ray_bounce) return 2;
        return e.ray_shadows ? 1 : 0;
    }
    return 0;
}

void set_quality_level(GraphicsSettings& s, const QualityRow row, int level) {
    level = clamp_level(row, level);
    auto& e = s.effects;
    switch (row) {
    case QualityRow::renderer: s.experimental = level == 1; break;
    case QualityRow::textures: s.texture_size = 3 - level; break;
    case QualityRow::shadows: {
        e.shadows = level > 0;
        if (level == 0) break;
        static constexpr float distance[] = {150.0f, 250.0f, 500.0f, 1000.0f};
        static constexpr std::uint32_t map[] = {1024, 2048, 4096, 4096};
        static constexpr std::uint32_t cascades[] = {2, 3, 4, 4};
        const auto i = static_cast<std::size_t>(level - 1);
        e.shadow_distance = distance[i];
        e.shadow_map_size = map[i];
        e.shadow_cascades = cascades[i];
        e.cab_shadows = level > 1;
        break;
    }
    case QualityRow::shaders: {
        e.parallax = level > 0;
        static constexpr float distance[] = {20.0f, 30.0f, 50.0f, 80.0f};
        if (level > 0) e.parallax_distance = distance[level - 1];
        break;
    }
    case QualityRow::occlusion:
        e.ambient_occlusion = level > 0;
        if (level > 0) e.occlusion_low = level == 1;
        break;
    case QualityRow::lamps: {
        static constexpr std::uint32_t lamps[] = {8, 16, 24, 32, 64};
        static constexpr std::uint32_t shadows[] = {0, 1, 3, renderer::SceneEffects::max_lamp_shadows, renderer::SceneEffects::max_lamp_shadows};
        e.lamps_per_cluster = lamps[level];
        e.lamp_shadows = shadows[level];
        e.signal_lamps = level > 0;
        break;
    }
    case QualityRow::effects:
        s.cloud_shadows = level > 0;
        e.light_shafts = level > 1;
        e.lamp_air = level > 2;
        if (level == 0) e.mist = 0.0f;
        else if (e.mist <= 0.0f) e.mist = 1.0f;
        // The first level is Medium's (dry) and High's (wet) alike: as chosen.
        if (level != 1) e.wet_surfaces = e.puddles = level > 1;
        break;
    case QualityRow::draw_distance: s.world_draw_distance = draw_distances[static_cast<std::size_t>(level)]; break;
    case QualityRow::grass:
        s.grass = level > 0;
        if (level > 0) {
            s.grass_density = grass_densities[static_cast<std::size_t>(level - 1)];
            s.grass_reach = grass_reaches[static_cast<std::size_t>(level - 1)];
        }
        break;
    case QualityRow::people:
        // The renderer's own choice stays a default, and goes with the renderer.
        s.platform_people = level == platform_people_shown(-1, s.experimental) ? -1 : level;
        break;
    case QualityRow::mirrors: s.side_mirrors = level == side_mirrors_shown(-1, s.experimental) ? -1 : level; break;
    case QualityRow::rays:
        e.ray_shadows = level >= 1;
        e.ray_sky = level >= 2 ? 2u : 0u;
        e.ray_bounce = level >= 2;
        e.ray_reflections = level >= 3;
        if (level >= 2) {
            e.ray_sky_reach = 100.0f;
            e.ray_bounce_strength = 1.0f;
            e.ray_bounce_world = true;
        }
        break;
    }
}

} // namespace openrts::viewer
