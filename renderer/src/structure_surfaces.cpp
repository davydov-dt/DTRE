// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "structure_surfaces.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <numbers>
#include <utility>
#include <vector>

namespace openrts::renderer {

namespace {

using formats::AceRgbaImage;
using Stuff = formats::StructureStuff;

constexpr const char* made_from = "openrts-made/surface";

struct Look {
    const char* name;
    float metres[2]; // one picture: along uv
    int size;        // texels a side
    bool worn;       // it has a mask of wear
};
const Look& look_of(const Stuff stuff) {
    static constexpr Look looks[]{
        {"asphalt", {4.0f, 4.0f}, 1024, true}, {"slabs", {3.5f, 6.0f}, 1024, true},   {"gravel", {3.0f, 3.0f}, 1024, true},
        {"dirt", {4.0f, 4.0f}, 1024, true},    {"shoulder", {3.0f, 3.0f}, 1024, true}, {"paint", {2.0f, 2.0f}, 512, false},
        {"concrete", {3.0f, 3.0f}, 512, false}, {"planks", {3.0f, 1.6f}, 512, false},
        {"platform-asphalt", {4.0f, 4.0f}, 1024, true}, {"platform-slabs", {3.0f, 6.0f}, 1024, true}, {"paving", {2.0f, 2.0f}, 1024, true},
        {"edging", {3.0f, 3.0f}, 1024, false}, {"yellow", {2.0f, 2.0f}, 512, false}, {"tactile", {2.0f, 2.0f}, 1024, false},
        {"wall", {6.0f, 6.0f}, 1024, true}, {"steel", {1.0f, 1.0f}, 256, false},
        {"fence-panel", {4.0f, 2.5f}, 1024, true}, {"fence-mesh", {1.0f, 1.0f}, 1024, false},
        {"sheet-green", {3.0f, 3.0f}, 1024, true}, {"sheet-brown", {3.0f, 3.0f}, 1024, true}, {"sheet-grey", {3.0f, 3.0f}, 1024, true},
    };
    const auto i = static_cast<std::size_t>(stuff);
    return looks[i < std::size(looks) ? i : 0];
}

// ---- Noise without seams ----------------------------------------------------

std::uint32_t scrambled(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}
std::uint32_t cell_hash(const int x, const int y, const std::uint32_t seed) {
    return scrambled(static_cast<std::uint32_t>(x) * 0x9E3779B1u ^ scrambled(static_cast<std::uint32_t>(y) * 0x85EBCA77u ^ seed));
}
float unit(const std::uint32_t h) { return static_cast<float>(h >> 8) / 16777216.0f; }
int wrapped(const int x, const int n) {
    const int r = x % n;
    return r < 0 ? r + n : r;
}
float mixed(const float a, const float b, const float t) { return a + (b - a) * t; }
float stepped(const float from, const float to, const float x) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Even noise 0..1 over a picture of `nx` x `ny` cells, u and v in 0..1.
float noise(const float u, const float v, const int nx, const int ny, const std::uint32_t seed) {
    const float x = u * static_cast<float>(nx), y = v * static_cast<float>(ny);
    const float fx = std::floor(x), fy = std::floor(y);
    const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
    const float tx = x - fx, ty = y - fy;
    const float sx = tx * tx * (3.0f - 2.0f * tx), sy = ty * ty * (3.0f - 2.0f * ty);
    const auto at = [&](const int dx, const int dy) { return unit(cell_hash(wrapped(ix + dx, nx), wrapped(iy + dy, ny), seed)); };
    return mixed(mixed(at(0, 0), at(1, 0), sx), mixed(at(0, 1), at(1, 1), sx), sy);
}
// Several at once, each twice as fine and half as strong; about 0..1.
float cloud(const float u, const float v, const int nx, const int ny, const int octaves, const std::uint32_t seed) {
    float sum = 0.0f, share = 0.5f, all = 0.0f;
    for (int o = 0; o < octaves; ++o) {
        sum += share * noise(u, v, nx << o, ny << o, seed + static_cast<std::uint32_t>(o) * 101u);
        all += share;
        share *= 0.5f;
    }
    return sum / all;
}
// Stones: the nearest of a point a cell, the two distances in cells and
// which one it is.
struct Stone {
    float near = 9.0f, next = 9.0f;
    std::uint32_t which = 0;
};
Stone stones(const float u, const float v, const int nx, const int ny, const std::uint32_t seed) {
    const float x = u * static_cast<float>(nx), y = v * static_cast<float>(ny);
    const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
    Stone out;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            const auto h = cell_hash(wrapped(ix + dx, nx), wrapped(iy + dy, ny), seed);
            const float px = static_cast<float>(ix + dx) + unit(h) - x, py = static_cast<float>(iy + dy) + unit(scrambled(h ^ 0xA5A5A5A5u)) - y;
            const float d = px * px + py * py;
            if (d < out.near) out.next = out.near, out.near = d, out.which = h;
            else if (d < out.next) out.next = d;
        }
    out.near = std::sqrt(out.near);
    out.next = std::sqrt(out.next);
    return out;
}

// Small round pits: a share of the cells has one, 0..1 its depth there.
float pores(const float u, const float v, const int nx, const int ny, const float share, const std::uint32_t seed) {
    const auto s = stones(u, v, nx, ny, seed);
    if (unit(scrambled(s.which ^ 131u)) > share) return 0.0f;
    const float radius = 0.12f + 0.30f * unit(scrambled(s.which ^ 57u));
    return 1.0f - stepped(radius * 0.45f, radius, s.near);
}

// ---- A surface at a point -----------------------------------------------------

struct Texel {
    float r = 0.0f, g = 0.0f, b = 0.0f; // as shown (gamma 2.2), 0..1
    float height = 0.0f;                // m
    float roughness = 0.9f;
    float open = 1.0f; // the occlusion
    float alpha = 1.0f;
};
void grey(Texel& t, const float value, const float red = 1.0f, const float blue = 1.0f) {
    t.r = value * red;
    t.g = value;
    t.b = value * blue;
}
void tint(Texel& t, const float r, const float g, const float b, const float share) {
    t.r = mixed(t.r, r, share);
    t.g = mixed(t.g, g, share);
    t.b = mixed(t.b, b, share);
}

Texel asphalt(const float u, const float v) {
    Texel t;
    // Crushed stone some 8 to 12 mm in its binder, finer grain between.
    const auto coarse = stones(u, v, 340, 340, 11u);
    const auto fine = stones(u, v, 640, 640, 12u);
    const float tone = unit(scrambled(coarse.which));
    const float top = 1.0f - stepped(0.15f, 0.62f, coarse.near);
    const float grain = unit(scrambled(fine.which ^ 77u)) - 0.5f;
    const float broad = cloud(u, v, 3, 3, 4, 13u) - 0.5f;
    // Where the binder has worn out: rough, in ragged patches.
    const float pits = stepped(0.52f, 0.90f, cloud(u + 0.006f * fine.near, v, 22, 22, 5, 14u));
    float value = 0.372f + 0.10f * top * (tone - 0.25f) + 0.045f * grain + 0.05f * broad - 0.018f * pits * (0.4f + 0.6f * tone);
    // A pale stone here and there.
    if (tone > 0.93f) value += 0.10f * top;
    grey(t, value, 1.012f, 0.975f);
    t.height = 0.0016f * top * (0.4f + 0.6f * tone) - 0.0014f * pits + 0.0006f * broad;
    t.roughness = 0.93f - 0.10f * top - 0.06f * (broad + 0.5f);
    t.open = 1.0f - 0.10f * pits - 0.18f * (1.0f - top);
    return t;
}

Texel concrete_face(const float u, const float v, const std::uint32_t seed, const int cells) {
    Texel t;
    const float broad = cloud(u, v, cells, cells, 5, seed) - 0.5f;
    const float grain = noise(u, v, 400, 400, seed + 5u) - 0.5f;
    // The bubbles of its casting, the damp's stains.
    const float spots = (std::max)(pores(u, v, 170, 170, 0.10f, seed + 6u), 0.7f * pores(u, v, 420, 420, 0.13f, seed + 7u));
    const float stain = stepped(0.45f, 0.75f, cloud(u, v, 7, 7, 6, seed + 8u));
    grey(t, 0.60f + 0.10f * broad + 0.06f * grain - 0.12f * spots - 0.03f * stain, 1.015f, 0.945f);
    t.height = 0.0010f * broad + 0.0003f * grain - 0.0018f * spots;
    t.roughness = 0.90f - 0.08f * broad;
    t.open = 1.0f - 0.25f * spots;
    return t;
}

// Four slabs: two across, `wide` m each, two along, 3 m.
Texel slabs(const float u, const float v, const float wide) {
    const float x = u * 2.0f, y = v * 2.0f;
    const int ix = static_cast<int>(x) % 2, iy = static_cast<int>(y) % 2;
    const auto h = cell_hash(ix, iy, 21u);
    const float fx = (x - std::floor(x)) * wide, fy = (y - std::floor(y)) * 3.0f; // m in the slab
    auto t = concrete_face(u, v, 22u, 5);
    const float tone = 1.0f + 0.10f * (unit(h) - 0.5f);
    t.r *= tone, t.g *= tone, t.b *= tone * (1.0f - 0.02f * unit(scrambled(h)));
    // Ribs across, pressed when it was cast, worn off in places.
    const float worn = stepped(0.35f, 0.65f, cloud(u, v, 6, 6, 3, 23u));
    const float rib = std::sin(v * 2.0f * std::numbers::pi_v<float> * 120.0f);
    t.height += 0.0009f * rib * (1.0f - worn);
    const float shade = 1.0f + 0.025f * rib * (1.0f - worn);
    t.r *= shade, t.g *= shade, t.b *= shade;
    // The joints: from the slab's edges, broken here and there.
    const float edge = (std::min)({fx, wide - fx, fy, 3.0f - fy});
    const float broken = 0.010f + 0.022f * stepped(0.55f, 0.85f, cloud(u, v, 24, 40, 3, 24u));
    const float joint = 1.0f - stepped(broken, broken + 0.012f, edge);
    const float soil = 0.24f + 0.10f * noise(u, v, 200, 200, 25u);
    tint(t, soil * 1.08f, soil, soil * 0.80f, joint);
    const float green = joint * stepped(0.55f, 0.72f, cloud(u, v, 14, 14, 3, 26u));
    tint(t, 0.24f, 0.29f, 0.14f, green * 0.75f);
    t.height -= 0.014f * joint;
    t.open *= 1.0f - 0.45f * joint;
    t.roughness = mixed(t.roughness, 1.0f, joint);
    // The dirt that gathers by them.
    const float by = (1.0f - stepped(0.02f, 0.28f, edge)) * 0.30f * (0.5f + cloud(u, v, 12, 12, 3, 27u));
    tint(t, 0.40f, 0.37f, 0.31f, by);
    return t;
}

// Loose stone of some `cells` a side in the picture, over dust.
Texel gravel_of(const float u, const float v, const int cells, const std::uint32_t seed, const float dust_share) {
    Texel t;
    const auto big = stones(u, v, cells, cells, seed), small = stones(u, v, cells * 5 / 2, cells * 5 / 2, seed + 1u);
    const float broad = cloud(u, v, 4, 4, 4, seed + 2u);
    const bool shown = unit(scrambled(big.which ^ 5u)) > dust_share * (0.55f + 0.9f * broad);
    const float dome = std::sqrt((std::max)(0.0f, 1.0f - big.near * big.near * 2.2f)) * stepped(0.02f, 0.12f, big.next - big.near);
    const float tiny = std::sqrt((std::max)(0.0f, 1.0f - small.near * small.near * 2.0f)) * stepped(0.02f, 0.12f, small.next - small.near);
    const float tone_big = unit(scrambled(big.which ^ 9u)), tone_small = unit(scrambled(small.which ^ 9u));
    const float dust = 0.44f + 0.07f * (noise(u, v, 300, 300, seed + 3u) - 0.5f) + 0.08f * (broad - 0.5f);
    t.r = dust * 1.05f, t.g = dust * 0.98f, t.b = dust * 0.84f;
    t.height = 0.0f;
    const float on_small = tiny * (tone_small > 0.35f ? 1.0f : 0.0f);
    const float small_value = 0.36f + 0.24f * tone_small;
    tint(t, small_value * 1.02f, small_value, small_value * 0.93f, stepped(0.05f, 0.35f, on_small) * 0.85f);
    t.height += 0.004f * on_small;
    if (shown) {
        const float share = stepped(0.05f, 0.30f, dome);
        const float value = 0.37f + 0.27f * tone_big + 0.06f * (noise(u, v, 340, 340, seed + 4u) - 0.5f);
        const float warm = unit(scrambled(big.which ^ 21u));
        tint(t, value * (1.0f + 0.05f * warm), value, value * (1.0f - 0.10f * warm), share);
        t.height = mixed(t.height, 0.005f + 0.011f * dome, share);
    }
    t.open = 0.62f + 0.38f * stepped(0.0f, 0.010f, t.height);
    const float dark = 0.82f + 0.18f * t.open;
    t.r *= dark, t.g *= dark, t.b *= dark;
    t.roughness = 0.97f;
    return t;
}

Texel dirt(const float u, const float v) {
    Texel t;
    const float broad = cloud(u, v, 4, 4, 5, 41u), clods = cloud(u, v, 28, 28, 4, 42u), grain = noise(u, v, 420, 420, 43u) - 0.5f;
    const float value = 0.375f + 0.13f * (broad - 0.5f) + 0.12f * (clods - 0.5f) + 0.05f * grain;
    t.r = value * 1.14f, t.g = value * 0.98f, t.b = value * 0.76f;
    t.height = 0.012f * clods + 0.0012f * grain;
    // A stone now and then, dry cracks where it is even.
    // (Of any size and form: the cell's edges cut it.)
    for (const int cells : {40, 90, 190}) {
        const auto s = stones(u + 0.0018f * clods, v, cells, cells, 44u + static_cast<std::uint32_t>(cells));
        if (unit(scrambled(s.which)) < 0.90f) continue;
        const float big = 5.0f + 30.0f * unit(scrambled(s.which ^ 11u));
        const float dome = std::sqrt((std::max)(0.0f, 1.0f - s.near * s.near * big)) * stepped(0.0f, 0.10f, s.next - s.near);
        const float share = stepped(0.05f, 0.40f, dome) * 0.85f, stone = 0.38f + 0.18f * unit(scrambled(s.which ^ 3u));
        tint(t, stone * 1.05f, stone, stone * 0.88f, share);
        t.height += 0.40f / static_cast<float>(cells) * dome;
    }
    const float bent = 0.010f * (cloud(u, v, 30, 30, 3, 48u) - 0.5f);
    const auto plates = stones(u + bent, v - bent, 34, 34, 45u);
    const float crack = (1.0f - stepped(0.004f, 0.050f, plates.next - plates.near)) * stepped(0.50f, 0.66f, cloud(u, v, 3, 3, 4, 49u));
    t.height -= 0.004f * crack;
    tint(t, 0.24f, 0.19f, 0.14f, crack * 0.40f);
    t.open = 0.80f + 0.20f * stepped(0.002f, 0.010f, t.height);
    t.roughness = 0.97f;
    return t;
}

Texel paint(const float u, const float v) {
    // The asphalt under it, thick white over, gone where the wheels took it.
    const auto coarse = stones(u, v, 170, 170, 51u);
    const float top = 1.0f - stepped(0.15f, 0.62f, coarse.near);
    const float worn = cloud(u, v, 22, 22, 4, 52u) + 0.12f * (top - 0.5f) + 0.06f * (noise(u, v, 256, 256, 53u) - 0.5f);
    const float gone = stepped(0.63f, 0.76f, worn) * 0.80f;
    Texel t;
    const float white = 0.83f + 0.05f * (cloud(u, v, 5, 5, 4, 54u) - 0.5f) - 0.03f * (1.0f - top);
    grey(t, white, 1.0f, 0.965f);
    tint(t, 0.40f, 0.395f, 0.38f, gone);
    t.height = 0.0012f * top + 0.0016f * (1.0f - gone);
    t.roughness = mixed(0.62f, 0.92f, gone);
    t.open = 1.0f - 0.15f * (1.0f - top);
    return t;
}

// The deck's panels: along the rails (u) 3 m each, a steel angle at their ends.
Texel deck_concrete(const float u, const float v) {
    auto t = concrete_face(u, v, 61u, 4);
    t.r *= 0.90f, t.g *= 0.90f, t.b *= 0.90f;
    const float edge = (std::min)(u, 1.0f - u) * 3.0f;
    const float joint = 1.0f - stepped(0.008f, 0.014f, edge);
    const float steel = stepped(0.008f, 0.012f, edge) * (1.0f - stepped(0.046f, 0.050f, edge));
    const float rust = 0.29f + 0.10f * cloud(u, v, 30, 30, 3, 62u);
    tint(t, rust * 1.20f, rust * 0.88f, rust * 0.68f, steel * 0.9f);
    tint(t, 0.13f, 0.12f, 0.11f, joint);
    t.height -= 0.010f * joint;
    t.open *= 1.0f - 0.4f * joint;
    // Tyres' dark way over it.
    const float dark = 0.93f + 0.10f * (cloud(u, v, 3, 3, 3, 63u) - 0.5f);
    t.r *= dark, t.g *= dark, t.b *= dark;
    return t;
}

// Sleepers' timber along the rails: boards 0.2 m wide, tarred, grey with age.
Texel planks(const float u, const float v) {
    const float y = v * 8.0f;
    const int board = static_cast<int>(y) % 8;
    const auto h = cell_hash(board, 3, 71u);
    const float across = (y - std::floor(y)) * 0.2f; // m
    float along = u * 3.0f + unit(h) * 3.0f;
    along -= std::floor(along / 3.0f) * 3.0f;
    const float grain = cloud(u, v, 6, 96, 4, 72u + static_cast<std::uint32_t>(board)), fibre = noise(u, v, 24, 380, 73u);
    const float value = 0.30f + 0.10f * (unit(scrambled(h)) - 0.5f) + 0.13f * (grain - 0.5f) + 0.05f * (fibre - 0.5f);
    Texel t;
    t.r = value * 1.09f, t.g = value * 0.99f, t.b = value * 0.86f;
    const float gap = (std::max)(1.0f - stepped(0.004f, 0.009f, (std::min)(across, 0.2f - across)), 1.0f - stepped(0.004f, 0.010f, (std::min)(along, 3.0f - along)));
    // Split along the grain.
    const float split = stepped(0.80f, 0.90f, noise(u, v, 5, 130, 74u));
    tint(t, 0.08f, 0.07f, 0.06f, (std::max)(gap, split * 0.6f));
    t.height = 0.0018f * (fibre - 0.5f) + 0.002f * (grain - 0.5f) - 0.012f * gap - 0.004f * split;
    t.open = 1.0f - 0.45f * gap - 0.2f * split;
    t.roughness = 0.90f;
    return t;
}

// Paving stones 0.2 x 0.1 m in a running bond, of three greys.
Texel paving(const float u, const float v) {
    constexpr int rows = 20, columns = 10; // 2 m
    const float y = v * static_cast<float>(rows);
    const int row = static_cast<int>(y) % rows;
    const float x = u * static_cast<float>(columns) + (row % 2 ? 0.5f : 0.0f);
    const int column = wrapped(static_cast<int>(std::floor(x)), columns);
    const auto h = cell_hash(column, row, 201u);
    const float fx = (x - std::floor(x)) * 0.2f, fy = (y - std::floor(y)) * 0.1f; // m in the stone
    const float edge = (std::min)({fx, 0.2f - fx, fy, 0.1f - fy});
    const float pick = unit(h), tone = pick < 0.22f ? 0.43f : pick < 0.80f ? 0.50f : 0.56f;
    const float grain = noise(u, v, 460, 460, 202u) - 0.5f, sand = unit(scrambled(stones(u, v, 420, 420, 203u).which)) - 0.5f;
    const float broad = cloud(u, v, 4, 4, 4, 204u) - 0.5f;
    Texel t;
    grey(t, tone + 0.03f * (unit(scrambled(h ^ 7u)) - 0.5f) + 0.05f * grain + 0.05f * sand + 0.05f * broad, 1.01f, 0.965f);
    // Some have sunk or lean a little; their edges are rounded.
    const float lean = 0.0020f * ((unit(scrambled(h ^ 1u)) - 0.5f) * (fx / 0.1f - 1.0f) + (unit(scrambled(h ^ 2u)) - 0.5f) * (fy / 0.05f - 1.0f));
    const float joint = 1.0f - stepped(0.0016f, 0.0060f, edge);
    t.height = 0.0025f * (unit(scrambled(h ^ 3u)) - 0.5f) + lean + 0.0006f * sand - 0.0060f * joint;
    const float soil = 0.30f + 0.08f * noise(u, v, 300, 300, 205u);
    tint(t, soil * 1.06f, soil, soil * 0.84f, stepped(0.35f, 0.9f, joint) * 0.9f);
    const float green = joint * stepped(0.60f, 0.75f, cloud(u, v, 9, 9, 3, 206u));
    tint(t, 0.27f, 0.31f, 0.17f, green * 0.6f);
    t.roughness = mixed(0.88f, 1.0f, joint);
    t.open = 1.0f - 0.40f * joint;
    return t;
}

// The coping's stones: 1 m each along (v), a rounded edge towards the track
// (u 0), chipped there by the years.
Texel edging(const float u, const float v) {
    auto t = concrete_face(u, v, 211u, 5);
    const float y = v * 3.0f;
    const int stone = static_cast<int>(y) % 3;
    const auto h = cell_hash(stone, 1, 212u);
    const float along = y - std::floor(y), edge = (std::min)(along, 1.0f - along);
    const float tone = 1.08f + 0.10f * (unit(h) - 0.5f);
    t.r *= tone, t.g *= tone, t.b *= tone;
    const float joint = 1.0f - stepped(0.003f, 0.009f, edge);
    tint(t, 0.27f, 0.25f, 0.21f, joint * 0.9f);
    t.height -= 0.008f * joint;
    t.open *= 1.0f - 0.4f * joint;
    const float across = u * 3.0f; // m from the edge
    const float chips = (1.0f - stepped(0.0f, 0.05f, across)) * stepped(0.52f, 0.66f, cloud(u, v, 60, 60, 3, 213u));
    tint(t, 0.44f, 0.42f, 0.38f, chips * 0.8f);
    t.height -= 0.006f * chips;
    // Its pebbles where many feet went.
    const auto grain = stones(u, v, 260, 260, 214u);
    const float bare = stepped(0.46f, 0.70f, cloud(u, v, 9, 9, 4, 215u)) * (1.0f - stepped(0.2f, 0.45f, grain.near));
    const float pebble = 0.42f + 0.25f * unit(scrambled(grain.which));
    tint(t, pebble * 1.02f, pebble, pebble * 0.93f, bare * 0.55f);
    t.height += 0.0010f * bare;
    return t;
}

// Yellow paint as the white of the roads, worn by shoes.
Texel yellow(const float u, const float v) {
    auto t = paint(u, v);
    const float white = stepped(0.42f, 0.80f, t.g);
    const float shade = 0.94f + 0.12f * (cloud(u, v, 6, 6, 4, 221u) - 0.5f);
    t.r = mixed(t.r, 0.88f * shade, white), t.g = mixed(t.g, 0.68f * shade, white), t.b = mixed(t.b, 0.13f * shade, white);
    return t;
}

// Yellow tiles of 0.5 m with cones 5 mm high for the feet.
Texel tactile(const float u, const float v) {
    const float x = u * 4.0f, y = v * 4.0f;
    const auto h = cell_hash(static_cast<int>(x) % 4, static_cast<int>(y) % 4, 231u);
    const float fx = (x - std::floor(x)) * 0.5f, fy = (y - std::floor(y)) * 0.5f;
    const float edge = (std::min)({fx, 0.5f - fx, fy, 0.5f - fy});
    // Eight cones a side, every other row between the last one's.
    constexpr float pitch = 0.0625f;
    const float cx = std::fmod(fx, pitch) - pitch * 0.5f, cy = std::fmod(fy, pitch) - pitch * 0.5f;
    const float from = std::sqrt(cx * cx + cy * cy);
    const float cone = 1.0f - stepped(0.008f, 0.018f, from);
    const float broad = cloud(u, v, 5, 5, 5, 232u) - 0.5f, grain = noise(u, v, 420, 420, 233u) - 0.5f;
    const float tone = 0.93f + 0.10f * (unit(h) - 0.5f) + 0.16f * broad + 0.06f * grain;
    Texel t;
    t.r = 0.80f * tone, t.g = 0.62f * tone, t.b = 0.19f * tone;
    // Dirt lies between the cones, their tops are rubbed pale.
    tint(t, 0.40f, 0.35f, 0.25f, (1.0f - cone) * (0.18f + 0.35f * stepped(0.45f, 0.75f, cloud(u, v, 12, 12, 4, 234u))));
    tint(t, 0.86f, 0.74f, 0.42f, cone * 0.35f);
    const float joint = 1.0f - stepped(0.002f, 0.006f, edge);
    tint(t, 0.27f, 0.24f, 0.19f, joint * 0.9f);
    t.height = 0.005f * cone + 0.0004f * grain - 0.005f * joint;
    t.roughness = mixed(0.88f, 0.74f, cone);
    t.open = 1.0f - 0.35f * joint - 0.15f * (1.0f - cone) * (1.0f - stepped(0.018f, 0.028f, from));
    return t;
}

// Wall blocks 3 m long (v), their tops at u 0: cast in one piece, stained
// where the water runs down.
Texel wall_block(const float u, const float v) {
    auto t = concrete_face(u, v, 241u, 6);
    const float y = v * 2.0f;
    const auto h = cell_hash(static_cast<int>(y) % 2, 2, 242u);
    const float along = (y - std::floor(y)) * 3.0f, edge = (std::min)(along, 3.0f - along);
    const float tone = 0.93f + 0.09f * (unit(h) - 0.5f);
    t.r *= tone, t.g *= tone, t.b *= tone;
    const float down = u * 6.0f; // m
    const float streaks = stepped(0.50f, 0.78f, 0.6f * noise(0.0f, v, 1, 70, 243u) + 0.4f * noise(0.0f, v, 1, 190, 244u) + 0.10f * (cloud(u, v, 5, 30, 3, 245u) - 0.5f));
    tint(t, 0.33f, 0.31f, 0.27f, streaks * 0.40f * (1.0f - 0.5f * stepped(0.2f, 1.6f, down)));
    // The boards of its mould.
    const float board = std::fmod(down, 0.25f);
    const float seam = 1.0f - stepped(0.002f, 0.007f, (std::min)(board, 0.25f - board));
    t.height += 0.0012f * seam;
    t.r *= 1.0f - 0.05f * seam, t.g *= 1.0f - 0.05f * seam, t.b *= 1.0f - 0.05f * seam;
    const float joint = 1.0f - stepped(0.006f, 0.014f, edge);
    tint(t, 0.17f, 0.16f, 0.14f, joint);
    t.height -= 0.015f * joint;
    t.open *= 1.0f - 0.5f * joint;
    return t;
}

// Painted pipe, the paint gone in spots.
Texel steel(const float u, const float v) {
    const float broad = cloud(u, v, 4, 4, 4, 251u) - 0.5f, spots = stepped(0.68f, 0.78f, cloud(u, v, 14, 14, 4, 252u));
    Texel t;
    grey(t, 0.60f + 0.06f * broad, 0.97f, 1.03f);
    tint(t, 0.40f, 0.25f, 0.16f, spots * 0.8f);
    t.height = -0.0004f * spots;
    t.roughness = mixed(0.52f, 0.92f, spots);
    return t;
}

// A fence's concrete panel, all of it one picture: a frame round a field of
// low pyramids, whitewashed once.
Texel fence_panel(const float u, const float v) {
    auto t = concrete_face(u, v, 261u, 6);
    const float x = u * 4.0f, y = v * 2.5f;
    const float rim = (std::min)({x, 4.0f - x, y, 2.5f - y});
    constexpr float frame = 0.13f, across = (4.0f - 2.0f * frame) / 9.0f, high = (2.5f - 2.0f * frame) / 5.0f;
    const float px = (x - frame) / across, py = (y - frame) / high;
    const float ax = std::abs(px - std::floor(px) - 0.5f) * 2.0f, ay = std::abs(py - std::floor(py) - 0.5f) * 2.0f;
    const float inside = stepped(frame - 0.012f, frame + 0.012f, rim);
    // (Each with its four faces: as high as the farther way of the two.)
    const float peak = 1.0f - (std::max)(ax, ay);
    t.height += inside * (0.045f * peak - 0.030f);
    t.open *= mixed(1.0f, 0.72f + 0.28f * stepped(0.0f, 0.25f, peak), inside);
    // The whitewash, gone where the rain runs.
    const float streaks = 0.55f * noise(u, 0.0f, 60, 1, 262u) + 0.45f * noise(u, 0.0f, 170, 1, 263u);
    const float white = stepped(0.36f, 0.66f, cloud(u, v, 7, 5, 5, 264u) + 0.22f * (0.5f - streaks) + 0.08f);
    tint(t, 0.76f, 0.75f, 0.71f, 0.62f * white);
    const float runs = stepped(0.62f, 0.84f, streaks + 0.12f * (cloud(u, v, 30, 6, 3, 265u) - 0.5f));
    tint(t, 0.36f, 0.34f, 0.30f, 0.42f * runs * (1.0f - 0.35f * v));
    // What the light from above does with its faces, in the colour too: the
    // renderer that knows no relief shows them by it alone.
    const float upward = ay > ax ? (py - std::floor(py) < 0.5f ? 0.07f : -0.16f) : -0.05f;
    const float shade = (1.0f + upward * inside * stepped(0.0f, 0.06f, peak)) * mixed(1.0f, 0.90f + 0.10f * stepped(0.0f, 0.10f, peak), inside);
    t.r *= shade, t.g *= shade, t.b *= shade;
    const float edge = 1.0f - stepped(0.0f, 0.02f, rim);
    t.open *= 1.0f - 0.35f * edge;
    return t;
}

// Woven wire, zinc-plated: the picture's rest is not there.
Texel fence_mesh(const float u, const float v) {
    constexpr float lines = 14.0f, apart = 0.0505f; // m between two wires side by side
    Texel t;
    grey(t, 0.64f + 0.07f * (noise(u, v, 60, 60, 271u) - 0.5f), 0.985f, 1.02f);
    tint(t, 0.42f, 0.29f, 0.20f, 0.45f * stepped(0.62f, 0.80f, cloud(u, v, 5, 5, 4, 272u)));
    t.roughness = 0.62f;
    const auto wire = [&](const float x) {
        const float in = x * lines - std::floor(x * lines);
        return (std::min)(in, 1.0f - in) * apart;
    };
    const float a = wire(u + v), b = wire(u - v + 1.0f);
    // (Thicker than the wire is: a real one is lost in the picture ten metres off.)
    constexpr float half = 0.0028f, soft = 0.0011f;
    t.alpha = 1.0f - stepped(half - soft * 0.5f, half + soft, (std::min)(a, b));
    t.height = 0.0016f * (1.0f - stepped(0.0f, half + soft, (std::min)(a, b)));
    return t;
}

// Corrugated sheet, a wave of 15 cm: flat, sloped, flat, sloped (the mesh
// from near by has them itself and takes the flats' places alone).
Texel sheet(const float u, const float v, const float r, const float g, const float b, const std::uint32_t seed) {
    const float broad = cloud(u, v, 5, 4, 4, seed) - 0.5f, fine = noise(u, v, 240, 240, seed + 7u) - 0.5f;
    Texel t;
    const float tone = 1.0f + 0.10f * broad + 0.03f * fine;
    t.r = r * tone, t.g = g * tone, t.b = b * tone;
    const float in = u * 20.0f - std::floor(u * 20.0f);
    const float out_of = in < 0.25f ? 1.0f : in < 0.5f ? 1.0f - (in - 0.25f) * 4.0f : in < 0.75f ? 0.0f : (in - 0.75f) * 4.0f;
    t.height = 0.024f * out_of;
    t.open = 0.80f + 0.20f * stepped(0.0f, 0.6f, out_of);
    const float shade = in >= 0.25f && in < 0.5f ? 0.90f : in >= 0.75f ? 1.07f : 1.0f;
    t.r *= shade, t.g *= shade, t.b *= shade;
    // Faded and scratched here and there.
    const float faded = stepped(0.56f, 0.78f, cloud(u, v, 24, 3, 4, seed + 13u));
    tint(t, r * 1.25f + 0.05f, g * 1.25f + 0.05f, b * 1.25f + 0.05f, 0.35f * faded);
    const float rust = stepped(0.80f, 0.88f, cloud(u, v, 18, 18, 4, seed + 19u));
    tint(t, 0.34f, 0.20f, 0.12f, 0.6f * rust);
    t.roughness = mixed(mixed(0.46f, 0.60f, faded), 0.92f, rust);
    return t;
}

Texel texel_of(const Stuff stuff, const float u, const float v) {
    switch (stuff) {
    case Stuff::asphalt: return asphalt(u, v);
    case Stuff::slabs: return slabs(u, v, 1.75f);
    case Stuff::gravel: return gravel_of(u, v, 74, 31u, 0.35f);
    case Stuff::dirt: return dirt(u, v);
    case Stuff::shoulder: return gravel_of(u, v, 92, 35u, 0.75f);
    case Stuff::paint: return paint(u, v);
    case Stuff::concrete: return deck_concrete(u, v);
    case Stuff::planks: return planks(u, v);
    case Stuff::platform_asphalt: return asphalt(u, v);
    case Stuff::platform_slabs: return slabs(u, v, 1.5f);
    case Stuff::paving: return paving(u, v);
    case Stuff::edging: return edging(u, v);
    case Stuff::yellow: return yellow(u, v);
    case Stuff::tactile: return tactile(u, v);
    case Stuff::wall: return wall_block(u, v);
    case Stuff::steel: return steel(u, v);
    case Stuff::fence_panel: return fence_panel(u, v);
    case Stuff::fence_mesh: return fence_mesh(u, v);
    case Stuff::sheet_green: return sheet(u, v, 0.13f, 0.31f, 0.24f, 281u);
    case Stuff::sheet_brown: return sheet(u, v, 0.33f, 0.22f, 0.18f, 282u);
    case Stuff::sheet_grey: return sheet(u, v, 0.58f, 0.60f, 0.61f, 283u);
    }
    return {};
}

// ---- The wear -------------------------------------------------------------------

// Across 0..1, along 0..1 (64 m): each layer's weight.
struct Wear {
    float r = 0.0f, g = 0.0f, b = 0.0f;
};
float bump(const float x, const float at, const float wide) {
    const float d = (x - at) / wide;
    return std::exp(-d * d);
}
// Both wheels of both lanes (a road of one lane is the left half).
float ruts(const float x, const float wide) { return (std::min)(1.0f, bump(x, 0.125f, wide) + bump(x, 0.375f, wide) + bump(x, 0.625f, wide) + bump(x, 0.875f, wide)); }

Wear wear_of(const Stuff stuff, const float x, const float y) {
    Wear w;
    const float broad = cloud(x, y, 2, 16, 4, 81u), ragged = cloud(x, y, 10, 100, 4, 82u);
    const float edge = (std::min)(x, 1.0f - x);
    switch (stuff) {
    case Stuff::asphalt:
    case Stuff::slabs: {
        const float sway = 0.012f * (noise(0.5f, y, 1, 9, 83u) - 0.5f);
        w.r = ruts(x + sway, 0.052f) * (0.55f + 0.6f * broad) + 0.55f * (bump(x, 0.25f, 0.03f) + bump(x, 0.75f, 0.03f)) * stepped(0.35f, 0.65f, ragged);
        w.g = (1.0f - stepped(0.0f, 0.045f + 0.05f * ragged, edge)) * 0.95f + 0.30f * bump(x, 0.5f, 0.05f) * broad;
        if (stuff == Stuff::slabs) {
            w.b = 0.8f * stepped(0.62f, 0.80f, cloud(x, y, 5, 40, 4, 84u));
            break;
        }
        // Cracks: along the seam and wandering across, tarred; patches.
        const float wander = 0.035f * (cloud(0.3f, y, 1, 12, 4, 85u) - 0.5f);
        const float seam = (1.0f - stepped(0.0012f, 0.0040f, std::abs(x - 0.47f - wander))) * stepped(0.42f, 0.5f, noise(0.5f, y, 1, 7, 86u));
        const auto cells = stones(x + 0.05f * (ragged - 0.5f), y + 0.004f * (broad - 0.5f), 2, 11, 87u);
        const float net = (1.0f - stepped(0.004f, 0.014f, cells.next - cells.near)) * stepped(0.50f, 0.58f, broad);
        w.b = (std::max)(seam, net) * 0.75f;
        for (int k = 0; k < 7; ++k) {
            const auto h = cell_hash(k, 5, 88u);
            const float px = 0.12f + 0.76f * unit(h), py = (static_cast<float>(k) + 0.2f + 0.6f * unit(scrambled(h))) / 7.0f;
            const float hx = 0.06f + 0.10f * unit(scrambled(h ^ 1u)), hy = 0.006f + 0.022f * unit(scrambled(h ^ 2u));
            if (unit(scrambled(h ^ 3u)) < 0.60f) continue;
            const float in = (std::min)((hx - std::abs(x - px)) * 6.0f, (hy - std::abs(y - py)) * 64.0f); // m or so inside it
            w.b = (std::max)(w.b, 0.45f * stepped(0.0f, 0.05f, in + 0.03f * (ragged - 0.5f)));
        }
        break;
    }
    case Stuff::gravel: {
        const float sway = 0.02f * (noise(0.5f, y, 1, 9, 91u) - 0.5f);
        w.r = ruts(x + sway, 0.062f) * (0.65f + 0.5f * broad);
        w.g = (1.0f - stepped(0.0f, 0.08f + 0.10f * ragged, edge)) * stepped(0.35f, 0.6f, ragged);
        w.b = 0.75f * (bump(x + sway, 0.25f, 0.045f) + bump(x + sway, 0.75f, 0.045f) + 0.7f * bump(x, 0.5f, 0.05f)) * stepped(0.45f, 0.62f, ragged);
        break;
    }
    case Stuff::dirt: {
        const float sway = 0.02f * (noise(0.5f, y, 1, 11, 92u) - 0.5f);
        w.r = ruts(x + sway, 0.060f) * (0.7f + 0.5f * broad);
        const float middle = bump(x + sway, 0.25f, 0.060f) + bump(x + sway, 0.75f, 0.060f) + 0.9f * bump(x, 0.5f, 0.055f);
        const float sides = 1.0f - stepped(0.0f, 0.10f + 0.06f * ragged, edge);
        w.g = (std::min)(1.0f, middle + sides) * stepped(0.34f, 0.56f, ragged);
        // Puddles stand in the ruts.
        w.b = ruts(x + sway, 0.050f) * stepped(0.63f, 0.70f, cloud(x, y, 4, 26, 3, 93u));
        break;
    }
    case Stuff::shoulder: {
        // x: 0 at the carriageway, 1 where it goes down.
        w.r = (1.0f - stepped(0.02f, 0.30f + 0.25f * ragged, x)) * 0.8f;
        w.g = stepped(0.62f, 0.98f, x + 0.55f * (ragged - 0.5f)) * stepped(0.30f, 0.52f, cloud(x, y, 6, 180, 4, 94u));
        break;
    }
    case Stuff::platform_asphalt:
    case Stuff::platform_slabs:
    case Stuff::paving: {
        // x: 0 at the edge, 1 at the back. Trodden where people wait and
        // walk, dust and what the wind brings at the back, patches, stains.
        w.r = (0.55f + 0.7f * (ragged - 0.5f)) * stepped(0.10f, 0.35f, x) * (1.0f - stepped(0.55f, 0.95f, x));
        w.g = (std::min)(1.0f, stepped(0.72f, 1.0f, x + 0.35f * (ragged - 0.5f)) * 0.9f + 0.5f * stepped(0.60f, 0.78f, cloud(x, y, 3, 36, 4, 95u)));
        w.b = 0.9f * stepped(0.66f, 0.70f, cloud(x, y, 3, 30, 3, 96u));
        if (stuff == Stuff::platform_asphalt) {
            const auto cells = stones(x + 0.05f * (ragged - 0.5f), y + 0.004f * (broad - 0.5f), 2, 17, 97u);
            w.b = (std::max)(w.b * 0.7f, 0.75f * (1.0f - stepped(0.004f, 0.014f, cells.next - cells.near)) * stepped(0.50f, 0.58f, broad));
            for (int k = 0; k < 9; ++k) {
                const auto h = cell_hash(k, 7, 98u);
                const float px = 0.30f + 0.60f * unit(h), py = (static_cast<float>(k) + 0.2f + 0.6f * unit(scrambled(h))) / 9.0f;
                const float hx = 0.08f + 0.14f * unit(scrambled(h ^ 1u)), hy = 0.006f + 0.018f * unit(scrambled(h ^ 2u));
                if (unit(scrambled(h ^ 3u)) < 0.45f) continue;
                const float in = (std::min)((hx - std::abs(x - px)) * 4.0f, (hy - std::abs(y - py)) * 64.0f);
                w.b = (std::max)(w.b, 0.55f * stepped(0.0f, 0.05f, in + 0.03f * (ragged - 0.5f)));
            }
        }
        break;
    }
    case Stuff::sheet_green:
    case Stuff::sheet_brown:
    case Stuff::sheet_grey:
        // Dust, and soil splashed up from the ground.
        w.r = 0.25f + 0.5f * stepped(0.35f, 0.75f, cloud(x, y, 3, 60, 4, 291u));
        w.g = stepped(0.70f, 1.0f, x + 0.35f * (ragged - 0.5f));
        break;
    case Stuff::fence_panel:
    case Stuff::wall:
        // x: 0 at its top, 1 at the ground: the brakes' dust all over, soil
        // splashed up from the ground, moss where it stays damp.
        w.r = 0.35f + 0.5f * stepped(0.30f, 0.75f, cloud(x, y, 3, 60, 4, 99u));
        w.g = stepped(0.45f, 1.0f, x + 0.45f * (ragged - 0.5f));
        w.b = stepped(0.55f, 0.72f, cloud(x, y, 4, 50, 4, 100u)) * stepped(0.35f, 0.9f, x);
        break;
    default: break;
    }
    w.r = std::clamp(w.r, 0.0f, 1.0f);
    w.g = std::clamp(w.g, 0.0f, 1.0f);
    w.b = std::clamp(w.b, 0.0f, 1.0f);
    return w;
}

// Snow over the whole width and 64 m along: thick beside, thin where the
// wheels run.
float snow_of(const Stuff stuff, const float x, const float y) {
    const float ragged = cloud(x, y, 8, 80, 5, 101u);
    if (stuff == Stuff::shoulder) return std::clamp(0.80f + 0.35f * (ragged - 0.35f), 0.0f, 1.0f);
    // A platform is swept and trodden: thick at the back alone.
    if (stuff == Stuff::platform_asphalt || stuff == Stuff::platform_slabs || stuff == Stuff::paving)
        return std::clamp(0.18f + 0.80f * stepped(0.55f, 0.95f, x + 0.3f * (ragged - 0.5f)) + 0.9f * (ragged - 0.45f), 0.0f, 1.0f);
    // What the wind leaves on a wall, more by the ground.
    if (stuff == Stuff::wall || stuff >= Stuff::fence_panel) return std::clamp(0.9f * stepped(0.70f, 1.0f, x + 0.35f * (ragged - 0.5f)), 0.0f, 1.0f);
    const float sway = 0.015f * (noise(0.5f, y, 1, 9, 83u) - 0.5f);
    return std::clamp(0.92f - 0.75f * ruts(x + sway, 0.060f) + 0.45f * (ragged - 0.45f), 0.0f, 1.0f);
}

std::uint8_t byte(const float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); }

// ---- The pictures, each made once ------------------------------------------------

constexpr int wear_width = 256, wear_length = 2048;

using Made = std::shared_ptr<const formats::AceDecodeResult>;
struct Pictures {
    std::shared_ptr<const AceRgbaImage> colour, snowy;
    Made normal, orm, wear, snow;
};

Made made(AceRgbaImage&& image) {
    auto result = std::make_shared<formats::AceDecodeResult>();
    image.mips = formats::build_rgba_mipmaps(image.width, image.height, image.pixels);
    result->image = std::move(image);
    return result;
}

std::vector<Texel> texels_of(const Stuff stuff) {
    const int n = look_of(stuff).size;
    std::vector<Texel> texels(static_cast<std::size_t>(n) * static_cast<std::size_t>(n));
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
            texels[static_cast<std::size_t>(y * n + x)] =
                texel_of(stuff, (static_cast<float>(x) + 0.5f) / static_cast<float>(n), (static_cast<float>(y) + 0.5f) / static_cast<float>(n));
    return texels;
}

template <typename F> AceRgbaImage picture_of(const int width, const int height, const F& at) {
    AceRgbaImage image;
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    image.pixels.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 255);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) at(x, y, &image.pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4]);
    return image;
}

AceRgbaImage colour_picture(const std::vector<Texel>& texels, const int n) {
    return picture_of(n, n, [&](const int x, const int y, std::uint8_t* c) {
        const auto& t = texels[static_cast<std::size_t>(y * n + x)];
        c[0] = byte(t.r), c[1] = byte(t.g), c[2] = byte(t.b), c[3] = byte(t.alpha);
    });
}

// Under snow as the RTS path has it: most of it white, the surface through
// where it stands out.
AceRgbaImage snowy_picture(const std::vector<Texel>& texels, const int n) {
    return picture_of(n, n, [&](const int x, const int y, std::uint8_t* s) {
        const auto& t = texels[static_cast<std::size_t>(y * n + x)];
        const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(n), v = (static_cast<float>(y) + 0.5f) / static_cast<float>(n);
        const float lies = 0.82f * stepped(0.22f, 0.50f, cloud(u, v, 5, 5, 5, 111u) + 0.25f * (1.0f - t.open));
        const float white = 0.88f + 0.06f * (noise(u, v, 200, 200, 112u) - 0.5f);
        s[0] = byte(mixed(t.r, white * 0.985f, lies)), s[1] = byte(mixed(t.g, white * 0.995f, lies)), s[2] = byte(mixed(t.b, white * 1.02f, lies)), s[3] = byte(t.alpha);
    });
}

AceRgbaImage normal_picture(const std::vector<Texel>& texels, const Look& look) {
    const int n = look.size;
    const float metres_x = look.metres[0] / static_cast<float>(n), metres_y = look.metres[1] / static_cast<float>(n);
    return picture_of(n, n, [&](const int x, const int y, std::uint8_t* m) {
        const auto height = [&](const int dx, const int dy) { return texels[static_cast<std::size_t>(wrapped(y + dy, n) * n + wrapped(x + dx, n))].height; };
        const float sx = (height(1, 0) - height(-1, 0)) / (2.0f * metres_x), sy = (height(0, 1) - height(0, -1)) / (2.0f * metres_y);
        // Its green up the picture.
        const float length = std::sqrt(sx * sx + sy * sy + 1.0f);
        m[0] = byte(-sx / length * 0.5f + 0.5f), m[1] = byte(sy / length * 0.5f + 0.5f), m[2] = byte(0.5f / length + 0.5f);
    });
}

AceRgbaImage orm_picture(const std::vector<Texel>& texels, const int n) {
    return picture_of(n, n, [&](const int x, const int y, std::uint8_t* o) {
        const auto& t = texels[static_cast<std::size_t>(y * n + x)];
        o[0] = byte(t.open), o[1] = byte(t.roughness), o[2] = 0;
    });
}

AceRgbaImage wear_picture(const Stuff stuff, const bool snow) {
    return picture_of(wear_width, wear_length, [&](const int x, const int y, std::uint8_t* p) {
        const float u = (static_cast<float>(x) + 0.5f) / wear_width, v = (static_cast<float>(y) + 0.5f) / wear_length;
        if (snow) {
            const float white = 0.90f + 0.05f * (cloud(u, v, 12, 200, 3, 121u) - 0.5f);
            p[0] = byte(white * 0.985f), p[1] = byte(white * 0.995f), p[2] = byte(white * 1.01f), p[3] = byte(snow_of(stuff, u, v));
        } else {
            const auto w = wear_of(stuff, u, v);
            p[0] = byte(w.r), p[1] = byte(w.g), p[2] = byte(w.b);
        }
    });
}

// Kept for the run: every piece of road asks for them, and working one out
// takes some 0.1 s.
std::mutex pictures_mutex;
std::map<Stuff, Pictures> all_pictures;

void make_colour(const Stuff stuff, Pictures& out) {
    if (out.colour) return;
    const auto texels = texels_of(stuff);
    out.colour = std::make_shared<const AceRgbaImage>(colour_picture(texels, look_of(stuff).size));
    if (!all_material_maps()) return;
    out.normal = made(normal_picture(texels, look_of(stuff)));
    out.orm = made(orm_picture(texels, look_of(stuff).size));
}

std::string map_name(const Stuff stuff, const char* what) { return std::string(look_of(stuff).name) + "." + what; }

} // namespace

std::array<float, 2> surface_size(const Stuff stuff) noexcept { return {look_of(stuff).metres[0], look_of(stuff).metres[1]}; }

std::string surface_name(const Stuff stuff) { return std::string("openrts-") + look_of(stuff).name; }

SurfacePicture surface_colour(const Stuff stuff, const bool snow) {
    const std::lock_guard lock(pictures_mutex);
    auto& pictures = all_pictures[stuff];
    if (snow) {
        if (!pictures.snowy) pictures.snowy = std::make_shared<const AceRgbaImage>(snowy_picture(texels_of(stuff), look_of(stuff).size));
        return {surface_name(stuff) + "-snow", pictures.snowy};
    }
    make_colour(stuff, pictures);
    return {surface_name(stuff), pictures.colour};
}

formats::MaterialPatch surface_material(const Stuff stuff) {
    formats::MaterialPatch patch;
    const auto map = [&](const char* what, const std::uint8_t uv) { return formats::MaterialMap{map_name(stuff, what), made_from, uv}; };
    patch.roughness = 1.0f; // times the map's
    patch.orm = map("orm", 0);
    patch.normal = map("normal", 0);
    patch.normal_strength = 1.0f;
    const auto layer = [&](const char* name, const formats::MaskChannel channel, const std::array<float, 3>& colour, const formats::LayerBlend blend,
                           const float roughness, const float strength) {
        if (!patch.layers) patch.layers.emplace();
        patch.layers->push_back({.name = name, .channel = channel, .colour = colour, .blend = blend, .roughness = roughness, .metallic = {}, .strength = strength});
    };
    using enum formats::MaskChannel;
    using formats::LayerBlend;
    switch (stuff) {
    case Stuff::asphalt:
        layer("ruts", r, {0.72f, 0.72f, 0.74f}, LayerBlend::multiply, 0.74f, 0.75f);
        layer("dust", g, {0.25f, 0.205f, 0.145f}, LayerBlend::mix, 0.97f, 0.55f);
        layer("patches", b, {0.040f, 0.040f, 0.043f}, LayerBlend::mix, 0.84f, 0.85f);
        break;
    case Stuff::slabs:
        layer("ruts", r, {0.70f, 0.69f, 0.67f}, LayerBlend::multiply, 0.78f, 0.70f);
        layer("dust", g, {0.27f, 0.22f, 0.155f}, LayerBlend::mix, 0.97f, 0.60f);
        layer("stains", b, {0.60f, 0.58f, 0.54f}, LayerBlend::multiply, 0.85f, 0.70f);
        break;
    case Stuff::gravel:
        layer("ruts", r, {0.300f, 0.272f, 0.225f}, LayerBlend::mix, 0.93f, 0.62f);
        layer("soil", g, {0.150f, 0.122f, 0.080f}, LayerBlend::mix, 1.0f, 0.70f);
        layer("grass", b, {0.105f, 0.125f, 0.045f}, LayerBlend::mix, 1.0f, 0.65f);
        break;
    case Stuff::dirt:
        layer("ruts", r, {0.215f, 0.170f, 0.112f}, LayerBlend::mix, 0.90f, 0.60f);
        layer("grass", g, {0.095f, 0.125f, 0.040f}, LayerBlend::mix, 1.0f, 0.85f);
        layer("wet", b, {0.42f, 0.40f, 0.37f}, LayerBlend::multiply, 0.22f, 0.95f);
        break;
    case Stuff::shoulder:
        layer("dust", r, {0.240f, 0.212f, 0.165f}, LayerBlend::mix, 0.97f, 0.55f);
        layer("grass", g, {0.095f, 0.122f, 0.042f}, LayerBlend::mix, 1.0f, 0.85f);
        break;
    case Stuff::platform_asphalt:
        layer("trodden", r, {0.80f, 0.79f, 0.78f}, LayerBlend::multiply, 0.80f, 0.70f);
        layer("dust", g, {0.25f, 0.21f, 0.155f}, LayerBlend::mix, 0.97f, 0.45f);
        layer("patches", b, {0.044f, 0.044f, 0.047f}, LayerBlend::mix, 0.86f, 0.70f);
        break;
    case Stuff::platform_slabs:
    case Stuff::paving:
        layer("trodden", r, {0.84f, 0.83f, 0.82f}, LayerBlend::multiply, 0.78f, 0.60f);
        layer("dust", g, {0.27f, 0.22f, 0.155f}, LayerBlend::mix, 0.97f, 0.42f);
        layer("stains", b, {0.66f, 0.64f, 0.60f}, LayerBlend::multiply, 0.86f, 0.70f);
        break;
    case Stuff::sheet_green:
    case Stuff::sheet_brown:
    case Stuff::sheet_grey:
        layer("dust", r, {0.30f, 0.27f, 0.22f}, LayerBlend::mix, 0.90f, 0.20f);
        layer("soil", g, {0.155f, 0.128f, 0.092f}, LayerBlend::mix, 1.0f, 0.55f);
        break;
    case Stuff::fence_panel:
    case Stuff::wall:
        layer("brake dust", r, {0.72f, 0.64f, 0.56f}, LayerBlend::multiply, 0.95f, 0.55f);
        layer("soil", g, {0.155f, 0.128f, 0.092f}, LayerBlend::mix, 1.0f, 0.60f);
        layer("moss", b, {0.100f, 0.115f, 0.055f}, LayerBlend::mix, 1.0f, 0.45f);
        break;
    default: break;
    }
    // (The lines and the decks lie under the asphalt's snow.)
    const bool of_platform = stuff == Stuff::edging || stuff == Stuff::yellow || stuff == Stuff::tactile || stuff == Stuff::steel || stuff == Stuff::fence_mesh;
    patch.snow = look_of(stuff).worn ? map("snow", 1) : formats::MaterialMap{map_name(of_platform ? Stuff::platform_asphalt : Stuff::asphalt, "snow"), made_from, 1};
    if (look_of(stuff).worn) patch.mask = map("wear", 1);
    return patch;
}

bool made_map(const formats::MaterialMap& map) noexcept { return map.from == made_from; }

std::shared_ptr<const formats::AceDecodeResult> make_surface_map(const MaterialMapKind kind, const formats::Material& material) {
    const auto& map = kind == MaterialMapKind::orm      ? material.orm
                      : kind == MaterialMapKind::normal ? material.normal
                      : kind == MaterialMapKind::mask   ? material.mask
                      : kind == MaterialMapKind::snow   ? material.snow
                                                        : material.base_color;
    if (!map || !made_map(*map)) return nullptr;
    const auto dot = map->path.find('.');
    const auto name = map->path.substr(0, dot), what = dot == std::string::npos ? std::string() : map->path.substr(dot + 1);
    for (int i = 0; i <= static_cast<int>(Stuff::sheet_grey); ++i) {
        const auto stuff = static_cast<Stuff>(i);
        if (name != look_of(stuff).name) continue;
        const std::lock_guard lock(pictures_mutex);
        auto& pictures = all_pictures[stuff];
        if (what == "wear" || what == "snow") {
            auto& picture = what == "snow" ? pictures.snow : pictures.wear;
            if (!picture) picture = made(wear_picture(stuff, what == "snow"));
            return picture;
        }
        if (!pictures.normal || !pictures.orm) {
            const auto texels = texels_of(stuff);
            pictures.normal = made(normal_picture(texels, look_of(stuff)));
            pictures.orm = made(orm_picture(texels, look_of(stuff).size));
        }
        return what == "orm" ? pictures.orm : pictures.normal;
    }
    auto result = std::make_shared<formats::AceDecodeResult>();
    result->error = map->path + ": no such surface";
    return result;
}

} // namespace openrts::renderer
