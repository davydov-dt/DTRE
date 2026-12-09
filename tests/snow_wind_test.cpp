// The air round the eye for the snow (snow_wind.hpp, renderer::snow_wind_volume):
// the wind near the ground, where the volume and the shelters' map stand and
// when the map is drawn again, how much snow each bogie throws up a step, and
// how strong the drifting snow is.

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <openrts/renderer/snow_wind.hpp>
#include <openrts/renderer/weather_particles.hpp>

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::printf("FAILED: %s\n", what.c_str());
        ++failures;
    }
}

} // namespace

int main() {
    using namespace openrts::renderer;

    // The wind near the ground: none at it, about half at half a metre, the
    // whole at 10 m, rising all the way, at most 1.15.
    check(wind_near_ground(0.0f) == 0.0f, "no wind at the ground");
    check(wind_near_ground(-3.0f) == 0.0f, "no wind below it");
    check(std::abs(wind_near_ground(0.5f) - 0.494f) < 0.01f, "about half at half a metre");
    check(std::abs(wind_near_ground(10.0f) - 1.0f) < 1e-5f, "the weather's at 10 m");
    check(wind_near_ground(1000.0f) <= 1.15f + 1e-6f, "at most 1.15 high up");
    {
        float last = -1.0f;
        bool rising = true;
        for (float z = 0.0f; z < 30.0f; z += 0.25f) {
            const float w = wind_near_ground(z);
            if (w < last) rising = false;
            last = w;
        }
        check(rising, "rising with the height");
    }

    // A cell's place in the volume's texture: within 0 .. n-1, the same for
    // cells a whole volume apart.
    check(wrap_cell(-1, 64) == 63 && wrap_cell(64, 64) == 0 && wrap_cell(-65, 64) == 63 && wrap_cell(5, 32) == 5, "cells wrap");
    for (int c = -300; c < 300; ++c)
        if (wrap_cell(c, 64) != wrap_cell(c + 64, 64) || wrap_cell(c, 64) < 0 || wrap_cell(c, 64) >= 64) check(false, "wrap " + std::to_string(c));

    // The volume round the eye: the eye's cell within it, 12 cells below it.
    for (const glm::dvec3 eye : {glm::dvec3{0.5, 0.5, 0.5}, glm::dvec3{-1234.7, 87.2, 99999.9}, glm::dvec3{-0.01, -0.01, -0.01}}) {
        const auto low = wind_window(eye);
        const glm::ivec3 cell{static_cast<int>(std::floor(eye.x)), static_cast<int>(std::floor(eye.y)), static_cast<int>(std::floor(eye.z))};
        check(cell.x - low.x == wind_cells_x / 2 && cell.z - low.z == wind_cells_z / 2, "the eye in the volume's middle");
        check(cell.y - low.y == wind_cells_below, "12 cells below the eye");
    }

    // The shelters' map: its centre on whole texels; drawn again when none,
    // 12 m away, another reach or 3 s on, not otherwise.
    {
        const float half = cover_half(30.0f);
        check(half == 46.0f, "half its side: the reach and 16 m");
        check(cover_half(5.0f) == 34.0f && cover_half(500.0f) == 76.0f, "the reach kept within 18 .. 60");
        const double texel = 2.0 * half / cover_size;
        const auto centre = cover_centre({123.456, -77.7}, half);
        check(std::abs(centre.x / texel - std::round(centre.x / texel)) < 1e-6 && std::abs(centre.y / texel - std::round(centre.y / texel)) < 1e-6,
              "the centre on whole texels");
        check(std::abs(centre.x - 123.456) <= texel * 0.5 + 1e-9 && std::abs(centre.y + 77.7) <= texel * 0.5 + 1e-9, "the centre at the eye");
        CoverPlace cover{};
        check(cover_stale(cover, {0.0, 0.0}, half, 0.0), "none yet: drawn");
        cover = {.centre = {0.0, 0.0}, .half = half, .time = 10.0, .valid = true};
        check(!cover_stale(cover, {5.0, 5.0}, half, 11.0), "near and soon: kept");
        check(cover_stale(cover, {10.0, 10.0}, half, 11.0), "14 m away: drawn again");
        check(cover_stale(cover, {0.0, 0.0}, half, 13.5), "3.5 s on: drawn again");
        check(cover_stale(cover, {0.0, 0.0}, half + 4.0f, 11.0), "another reach: drawn again");
        check(cover_stale(cover, {0.0, 0.0}, half, 5.0), "the clock gone back: drawn again");
    }

    // The snow thrown up: rate × strength × the step from each, the fraction
    // carried on, at most `most` in all (the nearest first).
    {
        SnowDustAccount account;
        std::vector<SnowDustEmitter> emitters(2);
        emitters[0].key = 1;
        emitters[0].strength = 1.0f;
        emitters[1].key = 2;
        emitters[1].strength = 0.5f;
        std::uint32_t first = 0, second = 0;
        for (int k = 0; k < 60; ++k) {
            const auto counts = account.step(emitters, 1.0f / 60.0f, 100.0f, 100000u);
            first += counts[0];
            second += counts[1];
        }
        check(first == 100 || first == 99, "100 a second at full strength (" + std::to_string(first) + ")");
        check(second == 50 || second == 49, "50 at half (" + std::to_string(second) + ")");
        const auto capped = account.step(emitters, 1.0f, 100.0f, 120u);
        check(capped[0] == 100 && capped[1] == 20, "the nearest first within the most");
        const auto none = account.step(emitters, 0.0f, 100.0f, 120u);
        check(none[0] == 0 && none[1] == 0, "none in no time");
        emitters[0].strength = 0.0f;
        const auto still = account.step(emitters, 1.0f, 100.0f, 1000u);
        check(still[0] == 0, "none at no strength");
    }

    // The drifting snow: from 4 m/s of wind, fully from 11, as much as the
    // snow lying; none in rain or without the air round the eye.
    {
        WeatherParticles w;
        w.volume = true;
        w.snow_cover = 1.0f;
        w.wind = {3.0f, 0.0f, 0.0f};
        check(WeatherParticleRenderer::drift_strength(w) == 0.0f, "none at 3 m/s");
        w.wind = {0.0f, 0.0f, 7.5f};
        check(std::abs(WeatherParticleRenderer::drift_strength(w) - 0.5f) < 1e-5f, "half at 7.5 m/s");
        w.wind = {20.0f, 0.0f, 0.0f};
        check(WeatherParticleRenderer::drift_strength(w) == 1.0f, "whole at 20 m/s");
        w.snow_cover = 0.4f;
        check(std::abs(WeatherParticleRenderer::drift_strength(w) - 0.4f) < 1e-5f, "as much as the snow lying");
        w.amount = 1.0f;
        w.snow = false;
        check(WeatherParticleRenderer::drift_strength(w) == 0.0f, "none in rain");
        w.snow = true;
        check(WeatherParticleRenderer::drift_strength(w) > 0.0f, "some in a snowfall");
        w.volume = false;
        check(WeatherParticleRenderer::drift_strength(w) == 0.0f, "none without the air round the eye");
    }

    if (failures == 0) std::printf("snow wind: ok\n");
    return failures == 0 ? 0 : 1;
}
