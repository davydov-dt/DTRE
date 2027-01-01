// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/native_sky.hpp>
#include <openrts/renderer/gpu_pass_timer.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <future>
#include <string>
#include <utility>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>

namespace openrts::renderer {
namespace {

// The planet and its atmosphere (m, 1/m), as the shader has them. The air
// of the Earth's clear day (Hillaire 2020's values): the Atmosphere
// settings scale them (atmosphere_medium), the shader reads the result.
constexpr double planet = 6360000.0;
constexpr double atmosphere_top = 6460000.0;
constexpr double rayleigh[3]{5.802e-6, 13.558e-6, 33.1e-6};
constexpr double mie_scattering = 3.996e-6;
constexpr double mie_extinction = 4.40e-6;
constexpr double ozone[3]{0.650e-6, 1.881e-6, 0.085e-6};
// The channels' wavelengths over 550 nm: 680, 550, 440 nm (the Rayleigh
// coefficients' ratios, (680 / 440)^4 = 5.70).
constexpr double wavelength[3]{680.0 / 550.0, 1.0, 440.0 / 550.0};
// The volcanic layer's droplets (sulphate, about half a micrometre): their
// Angstrom exponent.
constexpr double volcanic_angstrom = 1.0;
constexpr double pi = 3.14159265358979323846;
constexpr int view_steps = 16;
constexpr int light_steps = 8;
// Any air but the Earth's: more steps, crowded near the point (16 towards
// the sun, 32 along the view out to 600 km): a thick haze low down and a
// thin layer high up fell between the even steps (the sun's light through
// a haze of 25 times the Earth's came out 0.46 where it is 0.23).
constexpr int fine_view_steps = 32;
constexpr int fine_light_steps = 16;
constexpr double view_reach = 300000.0;
constexpr double fine_view_reach = 600000.0;

struct DVec3 {
    double x, y, z;
};
DVec3 add(const DVec3& a, const DVec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
DVec3 scale(const DVec3& a, const double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(const DVec3& a, const DVec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double length(const DVec3& a) { return std::sqrt(dot(a, a)); }

// Where a ray meets a sphere round the planet's centre (near, far; -1 none).
std::array<double, 2> ray_sphere(const DVec3& origin, const DVec3& direction, const double radius) {
    const double b = dot(origin, direction);
    const double r = length(origin);
    const double c = (r - radius) * (r + radius);
    const double d = b * b - c;
    if (d < 0.0) return {-1.0, -1.0};
    const double s = std::sqrt(d);
    return {-b - s, -b + s};
}

// The air, the haze, the ozone and the volcanic layer at a height (shares
// of their peaks).
std::array<double, 4> densities(const double height, const AtmosphereMedium& air) {
    const double h = (std::max)(height, 0.0);
    double layer = 0.0; // none without a layer (the Earth's: not worked out)
    if (air.layer[1] > 0.0) {
        const double x = (h - air.layer_height) / volcanic_half_width;
        layer = x * x < 1.0 ? (1.0 - x * x) * (1.0 - x * x) : 0.0;
    }
    return {std::exp(-h / 8000.0), std::exp(-h / air.haze_height), (std::max)(0.0, 1.0 - std::abs(h - 25000.0) / 15000.0), layer};
}

std::array<double, 3> extinction(const double height, const AtmosphereMedium& air) {
    const auto d = densities(height, air);
    std::array<double, 3> e{};
    for (int i = 0; i < 3; ++i) e[i] = air.rayleigh[i] * d[0] + air.mie_extinction[i] * d[1] + air.ozone[i] * d[2] + air.layer[i] * d[3];
    return e;
}

std::array<double, 3> transmittance_from(const DVec3& point, const DVec3& to_sun, const AtmosphereMedium& air) {
    if (const auto ground = ray_sphere(point, to_sun, planet); ground[0] > 0.0) return {0.0, 0.0, 0.0};
    const double top = ray_sphere(point, to_sun, atmosphere_top)[1];
    std::array<double, 3> depth{};
    if (air.earth) {
        const double dt = top / light_steps;
        for (int k = 0; k < light_steps; ++k) {
            const auto q = add(point, scale(to_sun, (k + 0.5) * dt));
            const auto e = extinction(length(q) - planet, air);
            for (int i = 0; i < 3; ++i) depth[i] += e[i] * dt;
        }
    } else {
        for (int k = 0; k < fine_light_steps; ++k) {
            const double s0 = static_cast<double>(k) / fine_light_steps;
            const double s1 = static_cast<double>(k + 1) / fine_light_steps;
            const double dt = top * (s1 * s1 - s0 * s0);
            const auto q = add(point, scale(to_sun, top * 0.5 * (s0 * s0 + s1 * s1)));
            const auto e = extinction(length(q) - planet, air);
            for (int i = 0; i < 3; ++i) depth[i] += e[i] * dt;
        }
    }
    return {std::exp(-depth[0]), std::exp(-depth[1]), std::exp(-depth[2])};
}

DVec3 unit(const glm::vec3& v) {
    const auto n = glm::normalize(v);
    return {n.x, n.y, n.z};
}

// Smooth roll-off above 0.6 towards 1, as the scene's (water, terrain).
float shoulder(const float c) {
    constexpr float knee = 0.6f;
    constexpr float room = 1.0f - knee;
    return c > knee ? knee + room * (1.0f - std::exp(-(c - knee) / room)) : c;
}

} // namespace

Atmosphere clamped(const Atmosphere& air) {
    const auto hold = [](const float value, const AtmosphereRange range) { return std::clamp(value, range.low, range.high); };
    return {.air = hold(air.air, atmosphere_air_range),
            .haze = hold(air.haze, atmosphere_haze_range),
            .haze_height = hold(air.haze_height, atmosphere_haze_height_range),
            .particles = hold(air.particles, atmosphere_particles_range),
            .soot = hold(air.soot, atmosphere_soot_range),
            .ozone = hold(air.ozone, atmosphere_ozone_range),
            .volcanic = hold(air.volcanic, atmosphere_volcanic_range),
            .volcanic_height = hold(air.volcanic_height, atmosphere_volcanic_height_range)};
}

AtmosphereMedium atmosphere_medium(const Atmosphere& settings) {
    const auto work_out = [](const Atmosphere& air) {
        AtmosphereMedium medium;
        // The Earth's own settings give its coefficients exactly (times 1,
        // wavelength^-0), the sky as it always was.
        medium.earth = air == Atmosphere{};
        medium.haze_height = air.haze_height;
        medium.layer_height = air.volcanic_height;
        // The haze's albedo: the Earth's (its scattering as Hillaire's),
        // else what the soot leaves of its extinction.
        const bool earth_soot = air.soot == Atmosphere::earth_haze_absorption;
        // The layer's peak: its column (straight up) over its profile's,
        // 16/15 of the half width.
        const double layer_peak = static_cast<double>(air.volcanic) / (volcanic_half_width * 16.0 / 15.0);
        for (int i = 0; i < 3; ++i) {
            const double haze = static_cast<double>(air.haze) * std::pow(wavelength[i], -static_cast<double>(air.particles));
            medium.rayleigh[i] = rayleigh[i] * static_cast<double>(air.air);
            medium.mie_extinction[i] = mie_extinction * haze;
            medium.mie_scattering[i] = earth_soot ? mie_scattering * haze : mie_extinction * haze * (1.0 - static_cast<double>(air.soot));
            medium.ozone[i] = ozone[i] * static_cast<double>(air.ozone);
            medium.layer[i] = layer_peak * std::pow(wavelength[i], -volcanic_angstrom);
        }
        return medium;
    };
    // The Earth's (most calls, some 35 a frame): worked out once.
    if (settings == Atmosphere{}) {
        static const AtmosphereMedium earth = work_out(Atmosphere{});
        return earth;
    }
    return work_out(clamped(settings));
}

namespace {

// Haze: summer haze and dust, some 25 times the clear day's aerosol (an
// optical depth of about 0.17), mid-sized particles. Smoke: forest fires'
// (an optical depth near 1, small particles that redden, some soot).
// Volcano: a stratospheric layer of 0.1 at 20 km (Pinatubo's was 0.1 to 0.2
// in 1991-92). Mountain: the air at some 2.5 km (three quarters of it),
// next to no dust. Raspberry: not the Earth's: seven times its ozone (it
// takes green and orange, the long way at sunset most) under a volcanic
// layer high up (24 km, lit longest after sunset) and some small-particle
// haze: by day a lilac-blue sky, after sunset raspberry over a red horizon
// (chosen with ACES, whose curve turns a bright red orange: the sky's red
// had to come with blue, its green taken).
constexpr std::array<AtmospherePreset, atmosphere_preset_count> presets{{
    {"earth", Atmosphere{}},
    {"haze", Atmosphere{.haze = 25.0f, .haze_height = 1500.0f, .particles = 1.0f, .soot = 0.12f}},
    {"smoke", Atmosphere{.haze = 120.0f, .haze_height = 2500.0f, .particles = 1.8f, .soot = 0.25f}},
    {"volcano", Atmosphere{.volcanic = 0.10f, .volcanic_height = 20000.0f}},
    {"mountain", Atmosphere{.air = 0.75f, .haze = 0.2f}},
    {"raspberry", Atmosphere{.haze = 2.0f, .particles = 1.5f, .ozone = 7.0f, .volcanic = 0.18f, .volcanic_height = 24000.0f}},
}};

} // namespace

const AtmospherePreset& atmosphere_preset(const std::size_t index) {
    return presets[(std::min)(index, presets.size() - 1)];
}

std::size_t matching_atmosphere_preset(const Atmosphere& air) {
    for (std::size_t i = 0; i < presets.size(); ++i)
        if (presets[i].air == air) return i;
    return atmosphere_preset_count;
}

glm::vec3 atmosphere_transmittance(const float altitude, const glm::vec3& to_sun, const Atmosphere& settings) {
    const auto air = atmosphere_medium(settings);
    const auto t = transmittance_from({0.0, planet + (std::max)(altitude, 1.0f), 0.0}, unit(to_sun), air);
    return {static_cast<float>(t[0]), static_cast<float>(t[1]), static_cast<float>(t[2])};
}

glm::vec3 atmosphere_radiance(const float altitude, const glm::vec3& view_direction, const glm::vec3& to_sun_direction, const Atmosphere& settings) {
    const auto air = atmosphere_medium(settings);
    const DVec3 origin{0.0, planet + (std::max)(altitude, 1.0f), 0.0};
    const auto view = unit(view_direction);
    const auto sun = unit(to_sun_direction);
    double end = ray_sphere(origin, view, atmosphere_top)[1];
    if (const auto ground = ray_sphere(origin, view, planet); ground[0] > 0.0) end = ground[0];
    end = (std::min)(end, air.earth ? view_reach : fine_view_reach);
    const int steps = air.earth ? view_steps : fine_view_steps;
    const double mu = dot(view, sun);
    const double phase_r = 3.0 / (16.0 * pi) * (1.0 + mu * mu);
    constexpr double g = 0.8;
    const double phase_m = 3.0 / (8.0 * pi) * ((1.0 - g * g) * (1.0 + mu * mu)) / ((2.0 + g * g) * std::pow(1.0 + g * g - 2.0 * g * mu, 1.5));
    std::array<double, 3> light{}, through{1.0, 1.0, 1.0};
    // Samples crowded near the eye, where the air is densest: t = end * s^2.
    for (int k = 0; k < steps; ++k) {
        const double s0 = static_cast<double>(k) / steps;
        const double s1 = static_cast<double>(k + 1) / steps;
        const double t = end * 0.5 * (s0 * s0 + s1 * s1);
        const double dt = end * (s1 * s1 - s0 * s0);
        const auto q = add(origin, scale(view, t));
        const double h = length(q) - planet;
        const auto d = densities(h, air);
        const auto e = extinction(h, air);
        const auto sun_t = transmittance_from(q, sun, air);
        for (int i = 0; i < 3; ++i) {
            const double scatter = air.rayleigh[i] * d[0] * phase_r + (air.mie_scattering[i] * d[1] + air.layer[i] * d[3]) * phase_m;
            const double step = std::exp(-e[i] * dt);
            light[i] += through[i] * sun_t[i] * scatter * (1.0 - step) / (std::max)(e[i], 1e-12);
            through[i] *= step;
        }
    }
    return glm::vec3{static_cast<float>(light[0]), static_cast<float>(light[1]), static_cast<float>(light[2])} * native_sky_sun;
}

} // namespace openrts::renderer

#ifdef OPENRTS_HAS_WGPU
#include <openrts/renderer/depth.hpp>
#include "shader_code.hpp"
#include "shader_loops.hpp"

namespace openrts::renderer {
namespace {

// How overcast a cover is (0 .. 1 from 0.85 to 0.95: rain, snow, a storm):
// the sun taken by the clouds all over, not only where the map shows them.
float overcast_share(const float cover) {
    const float t = std::clamp((std::clamp(cover, 0.0f, 1.0f) - 0.85f) / 0.1f, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

constexpr std::uint64_t uniform_stride = 512;
constexpr std::uint32_t uniform_slots = 10; // the frame, six probe faces, the table, the clouds, a second view
constexpr std::uint32_t table_slot = 7;
constexpr std::uint32_t cloud_slot = 8;
constexpr std::uint32_t second_slot = 9;
// The clouds' texture: half the view's size each way, rgb their light, a
// the light they let through.
constexpr WGPUTextureFormat cloud_format = WGPUTextureFormat_RGBA16Float;
// A lightning flash's light on the clouds there, for a flash of 1.
constexpr WGPUTextureFormat flash_format = WGPUTextureFormat_R16Float;
// The flash's glow: over this many metres round it its light falls to 1 / e.
constexpr float flash_spread = 1500.0f;
// Its light on the clouds for a flash of 1 (the sky's linear scale, a sunlit
// white surface about 1).
constexpr float flash_scale = 0.6f;
// A new frame's share of the clouds' texture: about the last eight frames,
// each marched with its own jitter, so the steps' bands average out.
constexpr float cloud_history_weight = 0.12f;
constexpr std::uint32_t table_width = 256;
constexpr std::uint32_t table_height = 128;
constexpr WGPUTextureFormat table_format = WGPUTextureFormat_RGBA16Float;
constexpr std::uint32_t shape_size = 64;  // the clouds' shapes, tiling every 16384 m
constexpr std::uint32_t detail_size = 32; // their edges, every 2048 m
constexpr std::uint32_t weather_size = 128; // where they gather, every 65536 m
// The clouds' shadow map: 1024 x 1024 texels over 16 km (16 m each), the
// light let through; drawn every fourth frame (the clouds drift a few metres
// meanwhile, the map is read where it was drawn).
constexpr std::uint32_t cloud_shadow_size = 1024;
constexpr std::uint64_t cloud_shadow_every = 4;
constexpr float cloud_shadow_half = 8192.0f;
constexpr WGPUTextureFormat cloud_shadow_format = WGPUTextureFormat_R8Unorm;

struct SkyUniform {
    glm::mat4 inverse_view_projection{1.0f};
    float sun[4]{};            // xyz: towards the sun
    float eye[4]{};            // x: altitude (m), y: night (0..1), z: 1 drawn into a linear frame, w: the sun's light (native_sky_sun)
    float clouds[4]{};         // x: cover, y: base (m above sea), z: top, w: 1: the sky reads the clouds' texture
    float field[4]{};          // xy: the eye in the clouds' field (m, wraps at 65536), z: this frame's jitter (0..1), w: the clouds' history: the new frame's weight (1: none)
    float sun_at_clouds[4]{};  // rgb: sunlight at the clouds (linear, scaled)
    float ambient_top[4]{};    // rgb: sky light on their tops
    float ambient_bottom[4]{}; // rgb: light from below
    glm::mat4 previous_view_projection{1.0f}; // the clouds' last frame: directions -> clip
    float shadow[4]{}; // the clouds' shadow map: xy its middle from the eye (m), z its half width (m), w its sharpness
    float flash[4]{};       // a lightning flash: xyz its place (planet-centred, m), w 1 / its spread (0: none)
    float flash_light[4]{}; // rgb its light now (fs_sky), w the flash texture's history: the new frame's weight (1: none)
    // The air (atmosphere_medium, 1/m): rgb each part's coefficients.
    // w: 1 the Earth's (its pipelines: 8 even steps towards the sun, 16 a
    // view to 300 km), 0 another (fine_air: 16 crowded, 32 to 600 km).
    float air_rayleigh[4]{};
    float air_mie[4]{};      // rgb the haze's scattering, w its scale height (m)
    float air_mie_extinction[4]{}; // w: the volcanic layer's middle (m)
    float air_ozone[4]{};
    float air_layer[4]{};    // rgb the volcanic layer's at its peak
    // An overcast's light under it (linear, scaled), what the air shows past
    // the clouds' fade instead of the clear sky's; w: how overcast (0..1).
    float overcast[4]{};
    // NativeSkyFrame::ground_below: rgb the ground's light (linear, scaled),
    // w the eye's height over it (m; 0: not shown).
    float ground[4]{};
};
static_assert(sizeof(SkyUniform) <= uniform_stride);

[[nodiscard]] WGPUStringView wgsl_name(const char* name) {
    return {.data = name, .length = WGPU_STRLEN};
}

// Integer hashes for the noise (any good mix will do; fixed, so the sky is
// the same every run).
[[nodiscard]] std::uint32_t mix_bits(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

[[nodiscard]] float hash01(const int x, const int y, const int z, const std::uint32_t seed) {
    const auto h = mix_bits(static_cast<std::uint32_t>(x) * 0x8DA6B343u ^ static_cast<std::uint32_t>(y) * 0xD8163841u
                            ^ static_cast<std::uint32_t>(z) * 0xCB1AB31Fu ^ seed);
    return static_cast<float>(h & 0xFFFFFFu) / 16777216.0f;
}

[[nodiscard]] int wrap(const int v, const int period) {
    const int m = v % period;
    return m < 0 ? m + period : m;
}

// Gradient noise tiling every `period` lattice cells, about -1..1.
[[nodiscard]] float perlin(const float x, const float y, const float z, const int period, const std::uint32_t seed) {
    const int x0 = static_cast<int>(std::floor(x));
    const int y0 = static_cast<int>(std::floor(y));
    const int z0 = static_cast<int>(std::floor(z));
    const float fx = x - static_cast<float>(x0);
    const float fy = y - static_cast<float>(y0);
    const float fz = z - static_cast<float>(z0);
    const auto fade = [](const float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const auto corner = [&](const int dx, const int dy, const int dz) {
        const int cx = wrap(x0 + dx, period);
        const int cy = wrap(y0 + dy, period);
        const int cz = wrap(z0 + dz, period);
        // A gradient on the unit sphere from two hashes.
        const float u = hash01(cx, cy, cz, seed) * 2.0f - 1.0f;
        const float a = hash01(cx, cy, cz, seed ^ 0x9E3779B9u) * 6.2831853f;
        const float s = std::sqrt((std::max)(0.0f, 1.0f - u * u));
        return s * std::cos(a) * (fx - static_cast<float>(dx)) + s * std::sin(a) * (fy - static_cast<float>(dy)) + u * (fz - static_cast<float>(dz));
    };
    const float u = fade(fx), v = fade(fy), w = fade(fz);
    const auto lerp = [](const float a, const float b, const float t) { return a + (b - a) * t; };
    const float x00 = lerp(corner(0, 0, 0), corner(1, 0, 0), u);
    const float x10 = lerp(corner(0, 1, 0), corner(1, 1, 0), u);
    const float x01 = lerp(corner(0, 0, 1), corner(1, 0, 1), u);
    const float x11 = lerp(corner(0, 1, 1), corner(1, 1, 1), u);
    return lerp(lerp(x00, x10, v), lerp(x01, x11, v), w) * 1.6f;
}

// Cellular noise tiling every `cells`: 1 at a feature point, 0 a cell away.
[[nodiscard]] float worley(const float x, const float y, const float z, const int cells, const std::uint32_t seed) {
    const int x0 = static_cast<int>(std::floor(x));
    const int y0 = static_cast<int>(std::floor(y));
    const int z0 = static_cast<int>(std::floor(z));
    float nearest = 4.0f;
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const int cx = x0 + dx, cy = y0 + dy, cz = z0 + dz;
                const int hx = wrap(cx, cells), hy = wrap(cy, cells), hz = wrap(cz, cells);
                const float px = static_cast<float>(cx) + hash01(hx, hy, hz, seed);
                const float py = static_cast<float>(cy) + hash01(hx, hy, hz, seed ^ 0x68E31DA4u);
                const float pz = static_cast<float>(cz) + hash01(hx, hy, hz, seed ^ 0xB5297A4Du);
                const float d = (px - x) * (px - x) + (py - y) * (py - y) + (pz - z) * (pz - z);
                nearest = (std::min)(nearest, d);
            }
        }
    }
    return 1.0f - (std::min)(std::sqrt(nearest), 1.0f);
}

// Fills `size`^3 bytes, z slices on several threads.
template <typename Value>
[[nodiscard]] std::vector<std::uint8_t> volume(const std::uint32_t size, Value value) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size) * size * size);
    std::vector<std::future<void>> jobs;
    constexpr std::uint32_t parts = 8;
    for (std::uint32_t part = 0; part < parts; ++part) {
        jobs.push_back(std::async(std::launch::async, [&, part] {
            for (std::uint32_t z = part; z < size; z += parts) {
                for (std::uint32_t y = 0; y < size; ++y) {
                    for (std::uint32_t x = 0; x < size; ++x) {
                        const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
                        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
                        const float w = (static_cast<float>(z) + 0.5f) / static_cast<float>(size);
                        const float result = std::clamp(value(u, v, w), 0.0f, 1.0f);
                        bytes[(static_cast<std::size_t>(z) * size + y) * size + x] = static_cast<std::uint8_t>(std::lround(result * 255.0f));
                    }
                }
            }
        }));
    }
    for (auto& job : jobs) job.wait();
    return bytes;
}

// The clouds' shapes: billowing cells (Worley, three octaves) over a larger
// gradient noise, their contrast raised; about half above 0.5.
[[nodiscard]] float shape_value(const float u, const float v, const float w) {
    float fbm = 0.0f;
    float amplitude = 0.5f;
    for (int octave = 0; octave < 4; ++octave) {
        const int period = 4 << octave;
        fbm += amplitude * perlin(u * static_cast<float>(period), v * static_cast<float>(period), w * static_cast<float>(period), period, 0x1234u + octave);
        amplitude *= 0.5f;
    }
    const float smooth = fbm * 0.5f + 0.5f;
    const float cells = worley(u * 4.0f, v * 4.0f, w * 4.0f, 4, 0xA11u) * 0.625f + worley(u * 8.0f, v * 8.0f, w * 8.0f, 8, 0xB22u) * 0.25f
                        + worley(u * 16.0f, v * 16.0f, w * 16.0f, 16, 0xC33u) * 0.125f;
    const float shape = smooth * 0.55f + cells * 0.45f;
    return (shape - 0.5f) * 1.8f + 0.5f;
}

[[nodiscard]] float detail_value(const float u, const float v, const float w) {
    return worley(u * 4.0f, v * 4.0f, w * 4.0f, 4, 0xD44u) * 0.625f + worley(u * 8.0f, v * 8.0f, w * 8.0f, 8, 0xE55u) * 0.25f
           + worley(u * 16.0f, v * 16.0f, w * 16.0f, 16, 0xF66u) * 0.125f;
}

[[nodiscard]] std::vector<std::uint8_t> weather_bytes() {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(weather_size) * weather_size);
    for (std::uint32_t y = 0; y < weather_size; ++y) {
        for (std::uint32_t x = 0; x < weather_size; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(weather_size);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(weather_size);
            float fbm = 0.0f, amplitude = 0.5f;
            for (int octave = 0; octave < 3; ++octave) {
                const int period = 4 << octave;
                fbm += amplitude * perlin(u * static_cast<float>(period), v * static_cast<float>(period), 0.5f, period, 0x5EA7u + octave);
                amplitude *= 0.5f;
            }
            bytes[static_cast<std::size_t>(y) * weather_size + x] = static_cast<std::uint8_t>(std::lround(std::clamp(fbm * 0.7f + 0.5f, 0.0f, 1.0f) * 255.0f));
        }
    }
    return bytes;
}

[[nodiscard]] WGPUTexture make_texture(const WGPUDevice device, const WGPUTextureDimension dimension, const std::uint32_t size,
                                       const std::uint32_t depth, const WGPUTextureFormat format, const WGPUTextureUsage usage,
                                       const char* label) {
    const WGPUTextureDescriptor descriptor{
        .label = {.data = label, .length = WGPU_STRLEN},
        .usage = usage,
        .dimension = dimension,
        .size = {.width = size, .height = dimension == WGPUTextureDimension_3D ? size : depth, .depthOrArrayLayers = dimension == WGPUTextureDimension_3D ? depth : 1},
        .format = format,
        .mipLevelCount = 1,
        .sampleCount = 1,
    };
    return wgpuDeviceCreateTexture(device, &descriptor);
}

void write_bytes(const WGPUDevice device, const WGPUTexture texture, const std::vector<std::uint8_t>& bytes, const std::uint32_t width,
                 const std::uint32_t height, const std::uint32_t depth) {
    const auto queue = wgpuDeviceGetQueue(device);
    const WGPUTexelCopyTextureInfo target{.texture = texture, .mipLevel = 0, .origin = {}, .aspect = WGPUTextureAspect_All};
    const WGPUTexelCopyBufferLayout layout{.offset = 0, .bytesPerRow = width, .rowsPerImage = height};
    const WGPUExtent3D extent{.width = width, .height = height, .depthOrArrayLayers = depth};
    wgpuQueueWriteTexture(queue, &target, bytes.data(), bytes.size(), &layout, &extent);
    wgpuQueueRelease(queue);
}

} // namespace

struct NativeSky::Impl {
    WGPUDevice device = nullptr;
    WGPUBindGroupLayout table_layout = nullptr;
    WGPUBindGroupLayout sky_layout = nullptr;
    // Each for the Earth's air [0] and another [1] (the shader's fine_air).
    std::array<WGPURenderPipeline, 2> table_pipelines{};
    std::array<WGPURenderPipeline, 2> sky_pipelines{};
    WGPURenderPipeline cloud_pipeline = nullptr;
    WGPURenderPipeline shadow_pipeline = nullptr;
    WGPUTexture shadow_map = nullptr;
    WGPUTextureView shadow_view = nullptr;
    bool shadow_drawn = false; // drawn, and still good to read
    bool shadow_due = false;   // to be drawn this frame
    std::uint64_t shadow_frame = 0;   // the update() it was (last) drawn for
    glm::dvec2 eye_field{0.0};        // the eye in the clouds' field, not wrapped
    glm::dvec2 shadow_field{0.0};     // that when it was drawn
    glm::vec2 shadow_centre{0.0f};    // its middle from the eye then (m)
    glm::vec3 shadow_sun{0.0f, 1.0f, 0.0f};
    float shadow_sharpness = 0.0f;
    float shadow_above = 0.0f;        // the layer's middle above the eye now (m)
    float shadow_strength = 0.0f;
    WGPUBuffer uniforms = nullptr;
    WGPUTexture shape = nullptr, detail = nullptr, weather = nullptr, table = nullptr;
    WGPUTextureView shape_view = nullptr, detail_view = nullptr, weather_view = nullptr, table_view = nullptr;
    WGPUSampler noise_sampler = nullptr, table_sampler = nullptr, clamp_sampler = nullptr;
    WGPUBindGroup table_binding = nullptr;
    // The clouds' texture, two: one drawn each frame from the other. The
    // sky's bindings: [k] reads clouds[k].
    std::array<WGPUTexture, 2> clouds{};
    std::array<WGPUTextureView, 2> cloud_views{};
    // A flash's light on them, two alike (flash_format).
    std::array<WGPUTexture, 2> flashes{};
    std::array<WGPUTextureView, 2> flash_views{};
    std::uint64_t flash_id = 0;        // the strike lighting them this frame (0: none)
    std::uint64_t traced_flash = 0;    // the one render_clouds() last marched
    std::array<WGPUBindGroup, 2> sky_bindings{};
    std::uint32_t cloud_width = 0, cloud_height = 0;
    std::uint32_t cloud_current = 0;   // the one this frame's clouds are in
    bool clouds_this_frame = false;    // render_clouds() ran for this frame's view
    std::uint64_t frames = 0;          // update() calls
    std::uint64_t traced_at = ~0ull;   // the frame render_clouds() last ran in
    glm::mat4 traced_directions{1.0f}; // its view's directions -> clip
    glm::vec3 traced_sun{0.0f};
    glm::dvec2 traced_field{0.0};

    SkyUniform frame{};
    glm::dvec2 drift{0.0};
    glm::dvec2 field{0.0};
    glm::vec3 to_sun{0.0f, 1.0f, 0.0f};
    glm::vec3 horizon{0.6f};
    FogRing fog_ring;
    glm::vec3 sun_tint{1.0f}; // the player's air's over the Earth's (sun_tint())
    glm::vec3 sky_tint{1.0f};

    // The air's light as update() measures it on the CPU (linear): the sun
    // at the clouds' middle, the sky above them, the sun on the ground, the
    // horizon's sum (8 ways), the fog ring's colours, the scene's tints.
    struct AirLight {
        glm::vec3 sun_light{0.0f}, above{0.0f}, ground_sun{0.0f}, horizon{0.0f};
        std::array<glm::vec3, FogRing::count> ring{};
        glm::vec3 sun_tint{1.0f}, sky_tint{1.0f};
    };
    // A player's air takes 32 x 16 steps a way, some 50 ways: half a
    // millisecond a frame. It is kept while the air is the same, the sun
    // has turned less than a tenth of a degree and the eye and the clouds'
    // middle have moved less than 20 m. The Earth's, some 25 us, is measured
    // once any of them has moved at all, but by a hair's breadth at most
    // every 4 ms: a frame rate past 250 measured the same light again.
    AirLight air_light;
    std::chrono::steady_clock::time_point air_light_at{};
    bool air_light_kept = false;
    Atmosphere air_light_air;
    glm::vec3 air_light_sun{0.0f};
    float air_light_altitude = 0.0f, air_light_middle = 0.0f;

    void release_clouds() {
        for (auto*& group : sky_bindings) {
            if (group) wgpuBindGroupRelease(group);
            group = nullptr;
        }
        for (auto*& view : cloud_views) {
            if (view) wgpuTextureViewRelease(view);
            view = nullptr;
        }
        for (auto*& texture : clouds) {
            if (texture) wgpuTextureRelease(texture);
            texture = nullptr;
        }
        for (auto*& view : flash_views) {
            if (view) wgpuTextureViewRelease(view);
            view = nullptr;
        }
        for (auto*& texture : flashes) {
            if (texture) wgpuTextureRelease(texture);
            texture = nullptr;
        }
        cloud_width = cloud_height = 0;
    }

    // The clouds' textures at a size, and the sky's bindings reading them.
    [[nodiscard]] bool make_clouds(std::uint32_t width, std::uint32_t height);

    ~Impl() {
        release_clouds();
        if (table_binding) wgpuBindGroupRelease(table_binding);
        if (shadow_view) wgpuTextureViewRelease(shadow_view);
        if (shadow_map) wgpuTextureRelease(shadow_map);
        if (shadow_pipeline) wgpuRenderPipelineRelease(shadow_pipeline);
        for (auto* view : {shape_view, detail_view, weather_view, table_view}) {
            if (view) wgpuTextureViewRelease(view);
        }
        for (auto* texture : {shape, detail, weather, table}) {
            if (texture) wgpuTextureRelease(texture);
        }
        for (auto* sampler : {noise_sampler, table_sampler, clamp_sampler}) {
            if (sampler) wgpuSamplerRelease(sampler);
        }
        if (uniforms) wgpuBufferRelease(uniforms);
        for (auto* pipeline : {table_pipelines[0], table_pipelines[1], sky_pipelines[0], sky_pipelines[1], cloud_pipeline}) {
            if (pipeline) wgpuRenderPipelineRelease(pipeline);
        }
        for (auto* layout : {table_layout, sky_layout}) {
            if (layout) wgpuBindGroupLayoutRelease(layout);
        }
    }

    void write_slot(const std::uint32_t slot) const {
        const auto queue = wgpuDeviceGetQueue(device);
        wgpuQueueWriteBuffer(queue, uniforms, slot * uniform_stride, &frame, sizeof(frame));
        wgpuQueueRelease(queue);
    }
};

bool NativeSky::Impl::make_clouds(const std::uint32_t width, const std::uint32_t height) {
    release_clouds();
    for (std::size_t k = 0; k < clouds.size(); ++k) {
        const WGPUTextureDescriptor descriptor{
            .label = {.data = "sky-clouds", .length = WGPU_STRLEN},
            .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment,
            .dimension = WGPUTextureDimension_2D,
            .size = {.width = width, .height = height, .depthOrArrayLayers = 1},
            .format = cloud_format,
            .mipLevelCount = 1,
            .sampleCount = 1,
        };
        clouds[k] = wgpuDeviceCreateTexture(device, &descriptor);
        if (!clouds[k]) return false;
        cloud_views[k] = wgpuTextureCreateView(clouds[k], nullptr);
        auto flash_descriptor = descriptor;
        flash_descriptor.label = {.data = "sky-cloud-flash", .length = WGPU_STRLEN};
        flash_descriptor.format = flash_format;
        flashes[k] = wgpuDeviceCreateTexture(device, &flash_descriptor);
        if (!flashes[k]) return false;
        flash_views[k] = wgpuTextureCreateView(flashes[k], nullptr);
    }
    for (std::size_t k = 0; k < sky_bindings.size(); ++k) {
        std::array<WGPUBindGroupEntry, 10> entries{};
        entries[0] = {.binding = 0, .buffer = uniforms, .offset = 0, .size = sizeof(SkyUniform)};
        entries[1].binding = 1;
        entries[1].textureView = shape_view;
        entries[2].binding = 2;
        entries[2].textureView = detail_view;
        entries[3].binding = 3;
        entries[3].textureView = weather_view;
        entries[4].binding = 4;
        entries[4].sampler = noise_sampler;
        entries[5].binding = 5;
        entries[5].textureView = table_view;
        entries[6].binding = 6;
        entries[6].sampler = table_sampler;
        entries[7].binding = 7;
        entries[7].textureView = cloud_views[k];
        entries[8].binding = 8;
        entries[8].sampler = clamp_sampler;
        entries[9].binding = 9;
        entries[9].textureView = flash_views[k];
        const WGPUBindGroupDescriptor descriptor{.layout = sky_layout, .entryCount = entries.size(), .entries = entries.data()};
        sky_bindings[k] = wgpuDeviceCreateBindGroup(device, &descriptor);
        if (!sky_bindings[k]) return false;
    }
    cloud_width = width;
    cloud_height = height;
    return true;
}

NativeSky::NativeSky(const WGPUDevice device, const WGPUTextureFormat target_format) : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.device = device;

    // The noise, made once (a few tenths of a second, on several threads).
    const auto shape_bytes = volume(shape_size, shape_value);
    const auto detail_bytes = volume(detail_size, detail_value);
    const auto weather = weather_bytes();
    constexpr auto sampled = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    impl.shape = make_texture(device, WGPUTextureDimension_3D, shape_size, shape_size, WGPUTextureFormat_R8Unorm, sampled, "sky-cloud-shapes");
    impl.detail = make_texture(device, WGPUTextureDimension_3D, detail_size, detail_size, WGPUTextureFormat_R8Unorm, sampled, "sky-cloud-detail");
    impl.weather = make_texture(device, WGPUTextureDimension_2D, weather_size, weather_size, WGPUTextureFormat_R8Unorm, sampled, "sky-cloud-cover");
    impl.table = make_texture(device, WGPUTextureDimension_2D, table_width, table_height, table_format,
                              WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment, "sky-atmosphere");
    if (!impl.shape || !impl.detail || !impl.weather || !impl.table) return;
    write_bytes(device, impl.shape, shape_bytes, shape_size, shape_size, shape_size);
    write_bytes(device, impl.detail, detail_bytes, detail_size, detail_size, detail_size);
    write_bytes(device, impl.weather, weather, weather_size, weather_size, 1);
    impl.shape_view = wgpuTextureCreateView(impl.shape, nullptr);
    impl.detail_view = wgpuTextureCreateView(impl.detail, nullptr);
    impl.weather_view = wgpuTextureCreateView(impl.weather, nullptr);
    impl.table_view = wgpuTextureCreateView(impl.table, nullptr);

    const WGPUSamplerDescriptor noise_sampler{
        .addressModeU = WGPUAddressMode_Repeat,
        .addressModeV = WGPUAddressMode_Repeat,
        .addressModeW = WGPUAddressMode_Repeat,
        .magFilter = WGPUFilterMode_Linear,
        .minFilter = WGPUFilterMode_Linear,
        .mipmapFilter = WGPUMipmapFilterMode_Nearest,
        .lodMaxClamp = 1.0f,
        .maxAnisotropy = 1,
    };
    impl.noise_sampler = wgpuDeviceCreateSampler(device, &noise_sampler);
    const WGPUSamplerDescriptor table_sampler{
        .addressModeU = WGPUAddressMode_Repeat,
        .addressModeV = WGPUAddressMode_ClampToEdge,
        .addressModeW = WGPUAddressMode_ClampToEdge,
        .magFilter = WGPUFilterMode_Linear,
        .minFilter = WGPUFilterMode_Linear,
        .mipmapFilter = WGPUMipmapFilterMode_Nearest,
        .lodMaxClamp = 1.0f,
        .maxAnisotropy = 1,
    };
    impl.table_sampler = wgpuDeviceCreateSampler(device, &table_sampler);
    const WGPUSamplerDescriptor clamp_sampler{
        .addressModeU = WGPUAddressMode_ClampToEdge,
        .addressModeV = WGPUAddressMode_ClampToEdge,
        .addressModeW = WGPUAddressMode_ClampToEdge,
        .magFilter = WGPUFilterMode_Linear,
        .minFilter = WGPUFilterMode_Linear,
        .mipmapFilter = WGPUMipmapFilterMode_Nearest,
        .lodMaxClamp = 1.0f,
        .maxAnisotropy = 1,
    };
    impl.clamp_sampler = wgpuDeviceCreateSampler(device, &clamp_sampler);

    const WGPUBufferDescriptor buffer{.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = uniform_stride * uniform_slots};
    impl.uniforms = wgpuDeviceCreateBuffer(device, &buffer);

    // Layouts: the table reads the uniform only; the sky the noise and the table too.
    WGPUBindGroupLayoutEntry uniform_entry{};
    uniform_entry.binding = 0;
    uniform_entry.visibility = WGPUShaderStage_Fragment;
    uniform_entry.buffer.type = WGPUBufferBindingType_Uniform;
    uniform_entry.buffer.hasDynamicOffset = true;
    uniform_entry.buffer.minBindingSize = sizeof(SkyUniform);
    {
        const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = 1, .entries = &uniform_entry};
        impl.table_layout = wgpuDeviceCreateBindGroupLayout(device, &descriptor);
    }
    {
        std::array<WGPUBindGroupLayoutEntry, 10> entries{};
        entries[0] = uniform_entry;
        const auto texture = [&](const std::uint32_t binding, const WGPUTextureViewDimension dimension) {
            entries[binding].binding = binding;
            entries[binding].visibility = WGPUShaderStage_Fragment;
            entries[binding].texture.sampleType = WGPUTextureSampleType_Float;
            entries[binding].texture.viewDimension = dimension;
        };
        texture(1, WGPUTextureViewDimension_3D);
        texture(2, WGPUTextureViewDimension_3D);
        texture(3, WGPUTextureViewDimension_2D);
        entries[4].binding = 4;
        entries[4].visibility = WGPUShaderStage_Fragment;
        entries[4].sampler.type = WGPUSamplerBindingType_Filtering;
        texture(5, WGPUTextureViewDimension_2D);
        entries[6].binding = 6;
        entries[6].visibility = WGPUShaderStage_Fragment;
        entries[6].sampler.type = WGPUSamplerBindingType_Filtering;
        texture(7, WGPUTextureViewDimension_2D);
        entries[8].binding = 8;
        entries[8].visibility = WGPUShaderStage_Fragment;
        entries[8].sampler.type = WGPUSamplerBindingType_Filtering;
        texture(9, WGPUTextureViewDimension_2D);
        const WGPUBindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
        impl.sky_layout = wgpuDeviceCreateBindGroupLayout(device, &descriptor);
    }
    {
        const WGPUBindGroupEntry entry{.binding = 0, .buffer = impl.uniforms, .offset = 0, .size = sizeof(SkyUniform)};
        const WGPUBindGroupDescriptor descriptor{.layout = impl.table_layout, .entryCount = 1, .entries = &entry};
        impl.table_binding = wgpuDeviceCreateBindGroup(device, &descriptor);
    }
    if (!impl.make_clouds(1, 1)) impl.release_clouds();

    const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = wgsl_name(detail::shader_code("sky/native_sky"))};
    const WGPUShaderModuleDescriptor module_descriptor{.nextInChain = &source.chain};
    const auto shader = detail::create_own_shader_module(device, &module_descriptor);

    // The table: one triangle over it, no depth, single sample. For the
    // Earth's air and for another (fine_air: the player's Atmosphere).
    for (int fine = 0; fine < 2; ++fine) {
        const WGPUPipelineLayoutDescriptor layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &impl.table_layout};
        const auto layout = wgpuDeviceCreatePipelineLayout(device, &layout_descriptor);
        const WGPUColorTargetState target{.format = table_format, .writeMask = WGPUColorWriteMask_All};
        const WGPUConstantEntry fine_air{.key = wgsl_name("fine_air"), .value = static_cast<double>(fine)};
        const WGPUFragmentState fragment{.module = shader,
                                         .entryPoint = wgsl_name("fs_table"),
                                         .constantCount = 1,
                                         .constants = &fine_air,
                                         .targetCount = 1,
                                         .targets = &target};
        const WGPURenderPipelineDescriptor descriptor{
            .layout = layout,
            .vertex = {.module = shader, .entryPoint = wgsl_name("vs_table")},
            .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
            .multisample = {.count = 1, .mask = ~0u, .alphaToCoverageEnabled = false},
            .fragment = &fragment,
        };
        impl.table_pipelines[fine] = wgpuDeviceCreateRenderPipeline(device, &descriptor);
        wgpuPipelineLayoutRelease(layout);
    }
    // The sky: where the depth is still the far plane's (reversed Z: 0), no
    // writes. For the Earth's air and another (its sun's disc through it).
    for (int fine = 0; fine < 2; ++fine) {
        const WGPUPipelineLayoutDescriptor layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &impl.sky_layout};
        const auto layout = wgpuDeviceCreatePipelineLayout(device, &layout_descriptor);
        constexpr WGPUStencilFaceState keep{
            .compare = WGPUCompareFunction_Always,
            .failOp = WGPUStencilOperation_Keep,
            .depthFailOp = WGPUStencilOperation_Keep,
            .passOp = WGPUStencilOperation_Keep,
        };
        const WGPUDepthStencilState depth{
            .format = depth_format,
            .depthWriteEnabled = WGPUOptionalBool_False,
            .depthCompare = WGPUCompareFunction_Equal,
            .stencilFront = keep,
            .stencilBack = keep,
            .stencilReadMask = ~0u,
            .stencilWriteMask = ~0u,
        };
        // Over the satellites drawn before it (the moon): they keep what
        // the clouds let through (the sky's alpha); their target's alpha kept.
        const WGPUBlendState over_satellites{
            .color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_SrcAlpha},
            .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_Zero, .dstFactor = WGPUBlendFactor_One},
        };
        const WGPUColorTargetState target{.format = target_format, .blend = &over_satellites, .writeMask = WGPUColorWriteMask_All};
        const std::array<WGPUConstantEntry, 2> constants{{
            {.key = wgsl_name("hdr_output"), .value = scene_hdr() ? 1.0 : 0.0},
            {.key = wgsl_name("fine_air"), .value = static_cast<double>(fine)},
        }};
        const WGPUFragmentState fragment{.module = shader,
                                         .entryPoint = wgsl_name("fs_sky"),
                                         .constantCount = constants.size(),
                                         .constants = constants.data(),
                                         .targetCount = 1,
                                         .targets = &target};
        const WGPURenderPipelineDescriptor descriptor{
            .layout = layout,
            .vertex = {.module = shader, .entryPoint = wgsl_name("vs_sky")},
            .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
            .depthStencil = &depth,
            .multisample = scene_multisample(),
            .fragment = &fragment,
        };
        impl.sky_pipelines[fine] = wgpuDeviceCreateRenderPipeline(device, &descriptor);
        wgpuPipelineLayoutRelease(layout);
    }
    // The clouds' texture: one triangle over it, no depth, single sample.
    {
        const WGPUPipelineLayoutDescriptor layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &impl.sky_layout};
        const auto layout = wgpuDeviceCreatePipelineLayout(device, &layout_descriptor);
        const std::array<WGPUColorTargetState, 2> targets{{
            {.format = cloud_format, .writeMask = WGPUColorWriteMask_All},
            {.format = flash_format, .writeMask = WGPUColorWriteMask_All},
        }};
        const WGPUFragmentState fragment{
            .module = shader, .entryPoint = wgsl_name("fs_clouds"), .targetCount = targets.size(), .targets = targets.data()};
        const WGPURenderPipelineDescriptor descriptor{
            .layout = layout,
            .vertex = {.module = shader, .entryPoint = wgsl_name("vs_sky")},
            .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
            .multisample = {.count = 1, .mask = ~0u, .alphaToCoverageEnabled = false},
            .fragment = &fragment,
        };
        impl.cloud_pipeline = wgpuDeviceCreateRenderPipeline(device, &descriptor);
        wgpuPipelineLayoutRelease(layout);
    }
    // The clouds' shadow map: one triangle over it, no depth, single sample.
    impl.shadow_map = make_texture(device, WGPUTextureDimension_2D, cloud_shadow_size, cloud_shadow_size, cloud_shadow_format,
                                   WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopyDst,
                                   "sky-cloud-shadow");
    if (impl.shadow_map) {
        // Lit until first drawn (a texture starts at 0: all in shadow).
        write_bytes(device, impl.shadow_map, std::vector<std::uint8_t>(std::size_t{cloud_shadow_size} * cloud_shadow_size, 255),
                    cloud_shadow_size, cloud_shadow_size, 1);
        impl.shadow_view = wgpuTextureCreateView(impl.shadow_map, nullptr);
        const WGPUPipelineLayoutDescriptor layout_descriptor{.bindGroupLayoutCount = 1, .bindGroupLayouts = &impl.sky_layout};
        const auto layout = wgpuDeviceCreatePipelineLayout(device, &layout_descriptor);
        const WGPUColorTargetState target{.format = cloud_shadow_format, .writeMask = WGPUColorWriteMask_All};
        const WGPUFragmentState fragment{.module = shader, .entryPoint = wgsl_name("fs_cloud_shadow"), .targetCount = 1, .targets = &target};
        const WGPURenderPipelineDescriptor descriptor{
            .layout = layout,
            .vertex = {.module = shader, .entryPoint = wgsl_name("vs_table")},
            .primitive = {.topology = WGPUPrimitiveTopology_TriangleList},
            .multisample = {.count = 1, .mask = ~0u, .alphaToCoverageEnabled = false},
            .fragment = &fragment,
        };
        impl.shadow_pipeline = wgpuDeviceCreateRenderPipeline(device, &descriptor);
        wgpuPipelineLayoutRelease(layout);
    }
    wgpuShaderModuleRelease(shader);
}

NativeSky::~NativeSky() = default;

bool NativeSky::ready() const noexcept {
    return impl_ && impl_->table_pipelines[0] && impl_->table_pipelines[1] && impl_->sky_pipelines[0] && impl_->sky_pipelines[1]
        && impl_->cloud_pipeline && impl_->sky_bindings[0]
        && impl_->sky_bindings[1] && impl_->table_binding && impl_->uniforms;
}

void NativeSky::update(const NativeSkyFrame& input) {
    auto& impl = *impl_;
    const auto to_sun = glm::normalize(input.to_sun);
    const float altitude = (std::max)(input.altitude, 1.0f);
    impl.drift += glm::dvec2{input.wind} * static_cast<double>(input.elapsed);
    // The clouds' field wraps at 65536 m (every noise tiles within it).
    const auto field = glm::mod(input.eye_route + impl.drift, glm::dvec2{65536.0});
    impl.field = field;
    impl.to_sun = to_sun;
    ++impl.frames;
    // The layer: cumulus from 1.5 km above sea, or 1 km above the eye's
    // ground where the route lies high.
    // Under a thunderstorm lower and twice as thick.
    const float storm = std::clamp(input.storm, 0.0f, 1.0f);
    const float base = (std::max)(1500.0f - 400.0f * storm, altitude + 600.0f - 100.0f * storm);
    const float top = base + 2200.0f + 2200.0f * storm;
    const float night = 1.0f - glm::smoothstep(-0.12f, 0.02f, to_sun.y);

    auto& f = impl.frame;
    f.sun[0] = to_sun.x;
    f.sun[1] = to_sun.y;
    f.sun[2] = to_sun.z;
    f.eye[0] = altitude;
    f.eye[1] = night;
    f.eye[3] = native_sky_sun;
    f.clouds[0] = std::clamp(input.coverage, 0.0f, 1.0f);
    f.clouds[1] = base;
    f.clouds[2] = top;
    // The shadow map's square: round the point where the sun's way from the
    // eye's own ground meets the layer's middle, so the land round the eye
    // falls near its middle at any sun height. Faded in as the sun rises.
    // Drawn every fourth frame, at once when the sun turns, the eye jumps or
    // the sharpness changes; read in between where it was drawn.
    {
        const float rise = (std::max)(to_sun.y, 0.05f);
        const float above = (base + top) * 0.5f - altitude;
        const float sharpness = std::clamp(cloud_shadow_sharpness(), 1.0f, 10.0f);
        impl.eye_field = input.eye_route + impl.drift;
        impl.shadow_above = above;
        impl.shadow_strength = std::clamp((to_sun.y - 0.02f) / 0.10f, 0.0f, 1.0f);
        if (!cloud_shadows() || impl.shadow_strength <= 0.0f) impl.shadow_drawn = false;
        impl.shadow_due = !impl.shadow_drawn || impl.frames - impl.shadow_frame >= cloud_shadow_every
                          || glm::dot(to_sun, impl.shadow_sun) < 0.99999f || glm::length(impl.eye_field - impl.shadow_field) > 300.0
                          || sharpness != impl.shadow_sharpness;
        if (impl.shadow_due) {
            impl.shadow_frame = impl.frames;
            impl.shadow_field = impl.eye_field;
            impl.shadow_centre = glm::vec2{to_sun.x, to_sun.z} * (above / rise);
            impl.shadow_sun = to_sun;
            impl.shadow_sharpness = sharpness;
        }
        f.shadow[0] = impl.shadow_centre.x;
        f.shadow[1] = impl.shadow_centre.y;
        f.shadow[2] = cloud_shadow_half;
        f.shadow[3] = impl.shadow_sharpness;
    }
    f.field[0] = static_cast<float>(field.x);
    f.field[1] = static_cast<float>(field.y);
    // Each frame's samples shifted on by the golden ratio's fraction.
    f.field[2] = static_cast<float>(std::fmod(static_cast<double>(impl.frames) * 0.6180339887498949, 1.0));

    // The air: the player's Atmosphere (the Earth's by default), its
    // coefficients for the shader.
    const auto air = clamped(atmosphere());
    const auto medium = atmosphere_medium(air);
    for (int i = 0; i < 3; ++i) {
        f.air_rayleigh[i] = static_cast<float>(medium.rayleigh[i]);
        f.air_mie[i] = static_cast<float>(medium.mie_scattering[i]);
        f.air_mie_extinction[i] = static_cast<float>(medium.mie_extinction[i]);
        f.air_ozone[i] = static_cast<float>(medium.ozone[i]);
        f.air_layer[i] = static_cast<float>(medium.layer[i]);
    }
    f.air_rayleigh[3] = medium.earth ? 1.0f : 0.0f;
    f.air_mie[3] = static_cast<float>(medium.haze_height);
    f.air_mie_extinction[3] = static_cast<float>(medium.layer_height);

    // The air's light, measured (Impl::AirLight; a player's air's kept while
    // nothing has moved much). The clouds' light: the sun through the air
    // above their middle, the sky above them (its average over the upper
    // half), the ground below (a fifth of the sun on it, lit by the sky
    // too). The horizon's average 2 degrees up; the fog ring's colours (the
    // horizon half a degree up at the ring's angles from the sun's way);
    // the scene's tints.
    const float middle = (base + top) * 0.5f;
    glm::vec2 way{to_sun.x, to_sun.z};
    way = glm::length(way) > 1e-4f ? glm::normalize(way) : glm::vec2{0.0f, 1.0f};
    const auto measure = [&] {
        Impl::AirLight m;
        m.sun_light = atmosphere_transmittance(middle, to_sun, air) * native_sky_sun;
        int count = 0;
        for (const float elevation : {15.0f, 45.0f, 80.0f}) {
            for (int k = 0; k < 4; ++k) {
                const float a = glm::radians(45.0f + 90.0f * static_cast<float>(k));
                const float e = glm::radians(elevation);
                m.above += atmosphere_radiance(middle, {std::cos(e) * std::sin(a), std::sin(e), std::cos(e) * std::cos(a)}, to_sun, air);
                ++count;
            }
        }
        m.above /= static_cast<float>(count);
        m.ground_sun = atmosphere_transmittance(altitude, to_sun, air) * native_sky_sun * (std::max)(to_sun.y, 0.0f);
        for (int k = 0; k < 8; ++k) {
            const float a = glm::radians(22.5f + 45.0f * static_cast<float>(k));
            const float e = glm::radians(2.0f);
            m.horizon += atmosphere_radiance(altitude, {std::cos(e) * std::sin(a), std::sin(e), std::cos(e) * std::cos(a)}, to_sun, air);
        }
        const float up = glm::radians(0.5f);
        for (std::size_t i = 0; i < FogRing::count; ++i) {
            const float a = fog_ring_angle(i);
            const glm::vec2 d{way.x * std::cos(a) - way.y * std::sin(a), way.x * std::sin(a) + way.y * std::cos(a)};
            const glm::vec3 view{std::cos(up) * d.x, std::sin(up), std::cos(up) * d.y};
            m.ring[i] = atmosphere_radiance(altitude, view, to_sun, air);
        }
        // The scene's light follows the air: RTS's sun and sky colours light
        // the land, the player's air over the Earth's scales them (the sun
        // through it, the sky's light on a surface facing up). For a sun at
        // least 2 degrees up (lower the two are tiny and their ratio wild),
        // within 0 .. 2, and as they are at night (the moon's light).
        if (!medium.earth) {
            glm::vec3 raised = to_sun;
            if (raised.y < 0.035f) {
                const glm::vec2 flat{raised.x, raised.z};
                const glm::vec2 along = glm::length(flat) > 1e-4f ? glm::normalize(flat) : glm::vec2{0.0f, 1.0f};
                raised = glm::vec3{along.x * 0.99939f, 0.035f, along.y * 0.99939f};
            }
            const auto mine = atmosphere_transmittance(altitude, raised, air);
            const auto earth = atmosphere_transmittance(altitude, raised);
            glm::vec3 sky_mine{0.0f}, sky_earth{0.0f};
            for (const float elevation : {20.0f, 60.0f}) {
                for (int k = 0; k < 4; ++k) {
                    const float a = glm::radians(45.0f + 90.0f * static_cast<float>(k));
                    const float e = glm::radians(elevation);
                    const glm::vec3 view{std::cos(e) * std::sin(a), std::sin(e), std::cos(e) * std::cos(a)};
                    sky_mine += atmosphere_radiance(altitude, view, raised, air) * std::sin(e);
                    sky_earth += atmosphere_radiance(altitude, view, raised) * std::sin(e);
                }
            }
            const float day = 1.0f - night;
            for (int i = 0; i < 3; ++i) {
                const float sun_ratio = std::clamp(mine[i] / (std::max)(earth[i], 1e-4f), 0.0f, 2.0f);
                const float sky_ratio = std::clamp(sky_mine[i] / (std::max)(sky_earth[i], 1e-5f), 0.0f, 2.0f);
                m.sun_tint[i] = 1.0f + (sun_ratio - 1.0f) * day;
                m.sky_tint[i] = 1.0f + (sky_ratio - 1.0f) * day;
            }
        }
        return m;
    };
    if (medium.earth) {
        const auto now = std::chrono::steady_clock::now();
        const bool same = impl.air_light_kept && impl.air_light_air == air && impl.air_light_sun == to_sun
                          && impl.air_light_altitude == altitude && impl.air_light_middle == middle;
        const bool near_by = impl.air_light_kept && impl.air_light_air == air && glm::dot(impl.air_light_sun, to_sun) > 0.99999998f
                             && std::abs(impl.air_light_altitude - altitude) < 1.0f && std::abs(impl.air_light_middle - middle) < 1.0f;
        if (!same && (!near_by || now - impl.air_light_at >= std::chrono::milliseconds(4))) {
            impl.air_light = measure();
            impl.air_light_kept = true;
            impl.air_light_air = air;
            impl.air_light_sun = to_sun;
            impl.air_light_altitude = altitude;
            impl.air_light_middle = middle;
            impl.air_light_at = now;
        }
    } else if (!impl.air_light_kept || !(impl.air_light_air == air) || glm::dot(impl.air_light_sun, to_sun) < 0.9999985f ||
               std::abs(impl.air_light_altitude - altitude) > 20.0f || std::abs(impl.air_light_middle - middle) > 20.0f) {
        impl.air_light = measure();
        impl.air_light_kept = true;
        impl.air_light_air = air;
        impl.air_light_sun = to_sun;
        impl.air_light_altitude = altitude;
        impl.air_light_middle = middle;
    }
    const auto& measured = impl.air_light;
    const auto& sun_light = measured.sun_light;
    const auto& above = measured.above;
    const auto& ground_sun = measured.ground_sun;
    const glm::vec3 night_glow = glm::vec3{0.004f, 0.006f, 0.012f} * night;
    // An overcast's light under it: what lights its haze, its falling snow
    // and the land's end, and what the air past its clouds' fade shows
    // (fs_sky). Not the clear sky's horizon: towards a low sun that is its
    // glow, orange and some thirty times the cloud deck's light, and at a
    // snowy sunrise everything (the haze, the trees and the snow lying
    // through it) went orange (testers 2026-12-20). A thick deck lets
    // through about a third of the light on its top, diffuse and as grey
    // as that light: the sun's (its colour, by how high it stands: a low
    // sun's is little) and the clear sky's above it (blue), so grey and
    // bright at noon, dim and grey-blue at sunrise; a storm's darker.
    const float overcast = overcast_share(input.coverage);
    const glm::vec3 overcast_light = (sun_light * (std::max)(to_sun.y, 0.0f) / 3.14159265f + above) * 0.35f * (1.0f - 0.65f * storm);
    for (int i = 0; i < 3; ++i) f.overcast[i] = overcast_light[i];
    f.overcast[3] = overcast;
    // Under a storm the land below is in its shadow: little light from
    // below. Under an overcast the land is lit by the light through the
    // deck, not by the sun (a fifth of it thrown back).
    auto ground = ground_sun * 0.2f / 3.14159265f;
    if (overcast > 0.0f) ground += (overcast_light * 0.2f - ground) * overcast;
    const auto below = (ground + above * 0.3f) * 0.5f * (1.0f - 0.65f * storm);
    // Bare earth: about as a new project's ground with no material, warmer.
    const auto earth = (ground + above * 0.2f) * (1.0f - 0.65f * storm) * glm::vec3{0.15f, 0.14f, 0.12f} + night_glow * 0.2f;
    for (int i = 0; i < 3; ++i) f.ground[i] = earth[i];
    f.ground[3] = (std::max)(input.ground_below, 0.0f);
    // A low sun reaches an overcast deck only through tens of kilometres of
    // it (the march towards the sun sees the first 2.6 km, and lit its thin
    // base red from the side at sunrise): its light on the clouds fades with
    // it below some 15 degrees, as far as it is overcast.
    const float side_lit = 1.0f - overcast * (1.0f - glm::smoothstep(0.0f, 0.25f, to_sun.y));
    for (int i = 0; i < 3; ++i) {
        f.sun_at_clouds[i] = sun_light[i] * side_lit;
        f.ambient_top[i] = above[i] + night_glow[i];
        f.ambient_bottom[i] = below[i] + night_glow[i];
    }

    // A lightning flash: where it is in the planet-centred frame (the eye
    // over its centre), its light now.
    impl.flash_id = input.flash_id;
    if (input.flash_id != 0) {
        f.flash[0] = input.flash_at.x;
        f.flash[1] = static_cast<float>(planet) + input.flash_at.y;
        f.flash[2] = input.flash_at.z;
        f.flash[3] = 1.0f / flash_spread;
        const auto light = lightning_colour * (std::max)(input.flash, 0.0f) * flash_scale;
        f.flash_light[0] = light.x;
        f.flash_light[1] = light.y;
        f.flash_light[2] = light.z;
    } else {
        for (int i = 0; i < 4; ++i) f.flash[i] = f.flash_light[i] = 0.0f;
    }
    f.flash_light[3] = 1.0f;

    // Display encoded as the sky is drawn (the HDR frame: no soft clip).
    const bool hdr = scene_hdr();
    const auto display = [hdr](const glm::vec3& linear) {
        glm::vec3 result;
        for (int i = 0; i < 3; ++i) {
            const float c = (std::max)(linear[i], 0.0f);
            result[i] = std::pow(hdr ? c : shoulder(c), 1.0f / 2.2f);
        }
        return result;
    };

    // The overcast's light (above) as the fog takes it.
    const glm::vec3 overcast_display = display(overcast_light + night_glow);

    // The horizon's average colour: RTS's fog colour while this sky is
    // drawn (what has no direction: the clear colour, the water's sky).
    impl.horizon = display(measured.horizon / 8.0f + night_glow);
    if (overcast > 0.0f) impl.horizon += (overcast_display - impl.horizon) * overcast;

    // The fog's colour by direction (FogRing): the horizon half a degree up
    // (what a long way through the air turns to; the sky below it is that
    // too, fs_sky) at the ring's angles from the sun's way.
    impl.fog_ring.on = true;
    impl.fog_ring.sun = way;
    for (std::size_t i = 0; i < FogRing::count; ++i) impl.fog_ring.colours[i] = display(measured.ring[i] + night_glow);
    // Overcast: the clear sky's glow towards the sun (its forward scatter)
    // is not seen under the layer (testers 2026-12-05: with snow the trees
    // towards a low sun glowed orange); the haze all round takes the
    // overcast's own light (above), as far as it is overcast.
    if (overcast > 0.0f) {
        for (auto& c : impl.fog_ring.colours) c += (overcast_display - c) * overcast;
    }
    // A haze thicker than the Earth's clear air (the Atmosphere): its
    // extinction near the ground over the Earth's, at 550 nm, added to the
    // aerial perspective's (which is several times the Earth's air's, for
    // the look); a clearer one takes some off.
    impl.fog_ring.haze = medium.earth ? 0.0f
                                      : static_cast<float>(medium.rayleigh[1] + medium.mie_extinction[1] - rayleigh[1] - mie_extinction);

    // The scene's light follows the air (measured above: 1 for the Earth's).
    impl.sun_tint = measured.sun_tint;
    impl.sky_tint = measured.sky_tint;
}

void NativeSky::render_table(const WGPUCommandEncoder encoder) {
    if (!ready()) return;
    auto& impl = *impl_;
    impl.write_slot(table_slot);
    const WGPURenderPassColorAttachment colour{
        .view = impl.table_view,
        .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
        .loadOp = WGPULoadOp_Clear,
        .storeOp = WGPUStoreOp_Store,
        .clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 1.0},
    };
    const auto timestamps = render_pass_timestamps(GpuPass::sky_table);
    const WGPURenderPassDescriptor descriptor{
        .colorAttachmentCount = 1, .colorAttachments = &colour, .timestampWrites = timestamps ? &*timestamps : nullptr};
    const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
    const std::uint32_t offset = table_slot * static_cast<std::uint32_t>(uniform_stride);
    wgpuRenderPassEncoderSetPipeline(pass, impl.table_pipelines[impl.frame.air_rayleigh[3] > 0.5f ? 0 : 1]);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, impl.table_binding, 1, &offset);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}

void NativeSky::render_clouds(const WGPUCommandEncoder encoder, const glm::mat4& projection, const glm::mat4& view,
                              const std::uint32_t width, const std::uint32_t height) {
    if (!ready() || width == 0 || height == 0) return;
    auto& impl = *impl_;
    const std::uint32_t w = (width + 1) / 2;
    const std::uint32_t h = (height + 1) / 2;
    // The last frames' clouds count only when they were the frame just
    // before, at this size, under nearly the same sun, the eye not jumped.
    bool fresh = impl.traced_at + 1 != impl.frames;
    if (w != impl.cloud_width || h != impl.cloud_height) {
        if (!impl.make_clouds(w, h)) {
            // Back to a size that works; the sky marches its clouds itself.
            if (!impl.make_clouds(1, 1)) impl.release_clouds();
            return;
        }
        fresh = true;
    }
    if (glm::dot(impl.to_sun, impl.traced_sun) < 0.99996f || glm::length(impl.field - impl.traced_field) > 300.0) fresh = true;

    // Directions only: the view's rotation.
    const auto directions = projection * glm::mat4{glm::mat3{view}};
    impl.cloud_current ^= 1u;
    impl.frame.inverse_view_projection = glm::inverse(directions);
    impl.frame.previous_view_projection = impl.traced_directions;
    impl.frame.field[3] = fresh ? 1.0f : cloud_history_weight;
    // The flash's glow builds up while it is the same strike.
    impl.frame.flash_light[3] = fresh || impl.flash_id == 0 || impl.flash_id != impl.traced_flash ? 1.0f : cloud_history_weight;
    impl.frame.clouds[3] = 0.0f;
    impl.write_slot(cloud_slot);
    impl.frame.field[3] = 1.0f;
    impl.frame.flash_light[3] = 1.0f;

    const std::array<WGPURenderPassColorAttachment, 2> colour{{
        {
            .view = impl.cloud_views[impl.cloud_current],
            .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
            .loadOp = WGPULoadOp_Clear,
            .storeOp = WGPUStoreOp_Store,
            .clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 1.0},
        },
        {
            .view = impl.flash_views[impl.cloud_current],
            .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
            .loadOp = WGPULoadOp_Clear,
            .storeOp = WGPUStoreOp_Store,
            .clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 1.0},
        },
    }};
    const auto timestamps = render_pass_timestamps(GpuPass::clouds);
    const WGPURenderPassDescriptor descriptor{
        .colorAttachmentCount = colour.size(), .colorAttachments = colour.data(), .timestampWrites = timestamps ? &*timestamps : nullptr};
    const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
    const std::uint32_t offset = cloud_slot * static_cast<std::uint32_t>(uniform_stride);
    wgpuRenderPassEncoderSetPipeline(pass, impl.cloud_pipeline);
    // Reading the other texture: the last frames' clouds.
    wgpuRenderPassEncoderSetBindGroup(pass, 0, impl.sky_bindings[impl.cloud_current ^ 1u], 1, &offset);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);

    // The clouds' shadow on the ground, for this frame's main pass.
    if (impl.shadow_pipeline && impl.shadow_due && cloud_shadows() && impl.shadow_strength > 0.0f) {
        const WGPURenderPassColorAttachment target{
            .view = impl.shadow_view,
            .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
            .loadOp = WGPULoadOp_Clear,
            .storeOp = WGPUStoreOp_Store,
            .clearValue = {.r = 1.0, .g = 0.0, .b = 0.0, .a = 1.0},
        };
        const auto shadow_timestamps = render_pass_timestamps(GpuPass::cloud_shadows);
        const WGPURenderPassDescriptor shadow_descriptor{
            .colorAttachmentCount = 1, .colorAttachments = &target, .timestampWrites = shadow_timestamps ? &*shadow_timestamps : nullptr};
        const auto shadow_pass = wgpuCommandEncoderBeginRenderPass(encoder, &shadow_descriptor);
        wgpuRenderPassEncoderSetPipeline(shadow_pass, impl.shadow_pipeline);
        wgpuRenderPassEncoderSetBindGroup(shadow_pass, 0, impl.sky_bindings[impl.cloud_current], 1, &offset);
        wgpuRenderPassEncoderDraw(shadow_pass, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(shadow_pass);
        wgpuRenderPassEncoderRelease(shadow_pass);
        impl.shadow_drawn = true;
        impl.shadow_due = false;
    }

    impl.traced_at = impl.frames;
    impl.traced_flash = impl.flash_id;
    impl.traced_directions = directions;
    impl.traced_sun = impl.to_sun;
    impl.traced_field = impl.field;
    impl.clouds_this_frame = true;
}

void NativeSky::render(const WGPURenderPassEncoder pass, const glm::mat4& projection, const glm::mat4& view, const std::uint32_t slot) {
    if (!ready() || slot >= table_slot) return;
    auto& impl = *impl_;
    // Directions only: the view's rotation.
    impl.frame.inverse_view_projection = glm::inverse(projection * glm::mat4{glm::mat3{view}});
    // The frame's view reads the clouds render_clouds() drew for it; the
    // probe's faces march their own.
    const bool from_texture = slot == frame_slot && impl.clouds_this_frame;
    impl.frame.clouds[3] = from_texture ? 1.0f : 0.0f;
    // The frame in its encoding; the water's probe stays gamma 2.2.
    impl.frame.eye[2] = slot == frame_slot && frame_linear() ? 1.0f : 0.0f;
    // A probe's face marches its clouds with the samples where they are, not
    // moved on each frame: nothing blends its frames together as the view's
    // clouds are (fs_clouds), so the moved samples' noise came back new at
    // each of a face's draws, and the sky's reflections on glossy paint and
    // on water flickered with it (2026-11-17). Kept still, the noise stays
    // put and the reflections' blur hides it.
    const float moved = impl.frame.field[2];
    if (slot != frame_slot) impl.frame.field[2] = 0.0f;
    // The bare ground is the picture's only: the probe's light as the game's.
    const float bare = std::exchange(impl.frame.ground[3], slot == frame_slot ? impl.frame.ground[3] : 0.0f);
    impl.write_slot(slot);
    impl.frame.ground[3] = bare;
    impl.frame.field[2] = moved;
    impl.frame.clouds[3] = 0.0f;
    impl.frame.eye[2] = 0.0f;
    if (slot == frame_slot) impl.clouds_this_frame = false;
    const std::uint32_t offset = slot * static_cast<std::uint32_t>(uniform_stride);
    wgpuRenderPassEncoderSetPipeline(pass, impl.sky_pipelines[impl.frame.air_rayleigh[3] > 0.5f ? 0 : 1]);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, impl.sky_bindings[impl.cloud_current], 1, &offset);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
}

void NativeSky::render_second(const WGPURenderPassEncoder pass, const glm::mat4& projection, const glm::mat4& view) {
    if (!ready()) return;
    auto& impl = *impl_;
    const auto kept = impl.frame;
    impl.frame.inverse_view_projection = glm::inverse(projection * glm::mat4{glm::mat3{view}});
    impl.frame.clouds[3] = 0.0f;
    impl.frame.eye[2] = frame_linear() ? 1.0f : 0.0f;
    impl.frame.field[2] = 0.0f;
    impl.write_slot(second_slot);
    impl.frame = kept;
    const std::uint32_t offset = second_slot * static_cast<std::uint32_t>(uniform_stride);
    wgpuRenderPassEncoderSetPipeline(pass, impl.sky_pipelines[impl.frame.air_rayleigh[3] > 0.5f ? 0 : 1]);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, impl.sky_bindings[impl.cloud_current], 1, &offset);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
}

CloudShadow NativeSky::cloud_shadow() const noexcept {
    if (!impl_ || !impl_->shadow_view) return {};
    const auto& impl = *impl_;
    // Drawn this frame (it is due: render_clouds() draws it before the main
    // pass), or before and read where it was drawn: the eye and the clouds
    // have moved on in the field since.
    const bool usable = impl.shadow_drawn || impl.shadow_due;
    // An overcast sky (cover 0.85 .. 0.95: rain, snow, a storm) lets next to
    // no sun through: its clouds take nearly all, not the setting's share
    // (85 %: the 15 % left drew the window frames' shadows sharp on a cab's
    // desk in the rain, testers 2026-11-26), and with the clouds' shadows
    // off the cover itself dims the sun.
    const float cover = std::clamp(impl.frame.clouds[0], 0.0f, 1.0f);
    const float overcast = overcast_share(cover);
    const float set = std::clamp(cloud_shadow_darkness(), 0.0f, 1.0f);
    const float darkness = set + (0.97f - set) * (std::max)(overcast, 0.0f) * (set < 0.97f ? 1.0f : 0.0f);
    const float weight = usable && cloud_shadows() ? impl.shadow_strength : 0.0f;
    // Overcast, also between the clouds the map shows: the sun dimmed all over.
    const float through = 1.0f - 0.95f * overcast;
    const float strength = weight * darkness * through;
    // A low sun's way runs under kilometres of the layer: through its
    // clouds, as many as it covers, each taking `darkness` of it.
    const float low = cloud_shadows() ? 1.0f - darkness * cover : 1.0f - 0.95f * overcast;
    const glm::dvec2 moved = impl.eye_field - impl.shadow_field;
    // The edge band: half of 1 / sqrt(sharpness) either side of a half let
    // through (sharpness 1: the whole range, 3: 0.21..0.79, 10: 0.34..0.66).
    const float band = 0.5f / std::sqrt((std::max)(impl.shadow_sharpness, 1.0f));
    return {.map = impl.shadow_view,
            .area = {impl.shadow_centre.x - static_cast<float>(moved.x), impl.shadow_centre.y - static_cast<float>(moved.y), cloud_shadow_half,
                     impl.shadow_above},
            .sun = glm::vec4{impl.shadow_sun, strength},
            .edge = {0.5f - band, 0.5f + band},
            .low_sun = (1.0f - weight) * low + weight * through};
}

float NativeSky::cloud_base() const noexcept {
    return impl_ ? impl_->frame.clouds[1] : 1500.0f;
}

float NativeSky::cloud_top() const noexcept {
    return impl_ ? impl_->frame.clouds[2] : 3700.0f;
}

FogRing NativeSky::fog_ring() const noexcept {
    return impl_ ? impl_->fog_ring : FogRing{};
}

glm::vec3 NativeSky::horizon_colour() const noexcept {
    return impl_ ? impl_->horizon : glm::vec3{0.6f};
}

glm::vec3 NativeSky::sun_tint() const noexcept {
    return impl_ ? impl_->sun_tint : glm::vec3{1.0f};
}

glm::vec3 NativeSky::sky_tint() const noexcept {
    return impl_ ? impl_->sky_tint : glm::vec3{1.0f};
}

} // namespace openrts::renderer
#endif
