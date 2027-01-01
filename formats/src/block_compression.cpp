// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/block_compression.hpp>

#include <openrts/core/load_budget.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstring>
#include <thread>

#include <openrts/formats/ace_writer.hpp>

#if defined(_M_X64) || defined(__SSE2__)
#define OPENRTS_BC7_SSE2
#include <emmintrin.h>
#endif

namespace openrts::formats {
namespace {

// BC7's index weights (of 64) for 2, 3 and 4 bits.
constexpr std::array<int, 4> weights2{0, 21, 43, 64};
constexpr std::array<int, 8> weights3{0, 9, 18, 27, 37, 46, 55, 64};
constexpr std::array<int, 16> weights4{0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

[[nodiscard]] int weight(const int bits, const int index) {
    return bits == 2 ? weights2[static_cast<std::size_t>(index)] : bits == 3 ? weights3[static_cast<std::size_t>(index)]
                                                                            : weights4[static_cast<std::size_t>(index)];
}

[[nodiscard]] int interpolate(const int a, const int b, const int w) {
    return ((64 - w) * a + w * b + 32) >> 6;
}

// BC7's modes (the D3D11 format's table).
struct Bc7Mode {
    int parts, partition_bits, rotation_bits, selection_bits, colour_bits, alpha_bits, endpoint_pbits, shared_pbits, index_bits, index2_bits;
};
constexpr std::array<Bc7Mode, 8> bc7_modes{{
    {3, 4, 0, 0, 4, 0, 1, 0, 3, 0},
    {2, 6, 0, 0, 6, 0, 0, 1, 3, 0},
    {3, 6, 0, 0, 5, 0, 0, 0, 2, 0},
    {2, 6, 0, 0, 7, 0, 1, 0, 2, 0},
    {1, 0, 2, 1, 5, 6, 0, 0, 2, 3},
    {1, 0, 2, 0, 7, 8, 0, 0, 2, 2},
    {1, 0, 0, 0, 7, 7, 1, 0, 4, 0},
    {2, 6, 0, 0, 5, 5, 1, 0, 2, 0},
}};

// Two parts: bit i of the mask is texel i's part.
constexpr std::array<std::uint16_t, 64> partitions2{
    0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000,
    0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE, 0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C,
    0xAAAA, 0xF0F0, 0x5A5A, 0x33CC, 0x3C3C, 0x55AA, 0x9696, 0xA55A, 0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x0660,
    0x0272, 0x04E4, 0x4E40, 0x2720, 0xC936, 0x936C, 0x39C6, 0x639C, 0x9336, 0x9CC6, 0x817E, 0xE718, 0xCCF0, 0x0FCC, 0x7744, 0xEE22};

// Three parts: texel i's part, row by row.
constexpr std::array<const char*, 64> partitions3{
    "0011001102212222", "0001001122112221", "0000200122112211", "0222002200110111", "0000000011221122", "0011001100220022",
    "0022002211111111", "0011001122112211", "0000000011112222", "0000111111112222", "0000111122222222", "0012001200120012",
    "0112011201120112", "0122012201220122", "0011011211221222", "0011200122002220", "0001001101121122", "0111001120012200",
    "0000112211221122", "0022002200221111", "0111011102220222", "0001000122212221", "0000001101220122", "0000110022102210",
    "0122012200110000", "0012001211222222", "0110122112210110", "0000011012211221", "0022110211020022", "0110011020022222",
    "0011012201220011", "0000200022112221", "0000000211221222", "0222002200120011", "0011001200220222", "0120012001200120",
    "0000111122220000", "0120120120120120", "0120201212010120", "0011220011220011", "0011112222000011", "0101010122222222",
    "0000000021212121", "0022112200221122", "0022001100220011", "0220122102201221", "0101222222220101", "0000212121212121",
    "0101010101012222", "0222011102220111", "0002111200021112", "0000211221122112", "0222011101110222", "0002111211120002",
    "0110011001102222", "0000000021122112", "0110011022222222", "0022001100110022", "0022112211220022", "0000000000002112",
    "0002000100020001", "0222122202221222", "0101222222222222", "0111201122012220"};

// The anchors: part 1 of two parts; parts 1 and 2 of three (part 0's is texel 0).
constexpr std::array<std::uint8_t, 64> anchors2{15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2,  8,  2,  2,  8,
                                                8,  15, 2,  8,  2,  2,  8,  8,  2,  2,  15, 15, 6,  8,  2,  8,  15, 15, 2,  8,  2,  2,
                                                2,  15, 15, 6,  6,  2,  6,  8,  15, 15, 2,  2,  15, 15, 15, 15, 15, 2,  2,  15};
constexpr std::array<std::uint8_t, 64> anchors3a{3,  3,  15, 15, 8, 3,  15, 15, 8,  8,  6,  6,  6,  5,  3, 3,  3,  3,  8,  15, 3,  3,
                                                 6,  10, 5,  8,  8, 6,  8,  5,  15, 15, 8,  15, 3,  5,  6, 10, 8,  15, 15, 3,  15, 5,
                                                 15, 15, 15, 15, 3, 15, 5,  5,  5,  8,  5,  10, 5,  10, 8, 13, 15, 12, 3,  3};
constexpr std::array<std::uint8_t, 64> anchors3b{15, 8,  8,  3,  15, 15, 3,  8,  15, 15, 15, 15, 15, 15, 15, 8,  15, 8,  15, 3,  15, 8,
                                                 15, 8,  3,  15, 6,  10, 15, 15, 10, 8,  15, 3,  15, 10, 10, 8,  9,  10, 6,  15, 8,  15,
                                                 3,  6,  6,  8,  15, 3,  15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3,  15, 15, 8};

struct BitReader {
    const std::uint8_t* block;
    int at = 0;
    std::uint32_t get(const int count) {
        std::uint32_t v = 0;
        for (int i = 0; i < count; ++i, ++at) v |= static_cast<std::uint32_t>((block[at >> 3] >> (at & 7)) & 1u) << i;
        return v;
    }
};

struct Bits {
    std::array<std::uint8_t, 16> bytes{};
    int at = 0;
    void put(const std::uint32_t value, const int count) {
        for (int i = 0; i < count; ++i, ++at) {
            if ((value >> i) & 1u) bytes[static_cast<std::size_t>(at >> 3)] |= static_cast<std::uint8_t>(1u << (at & 7));
        }
    }
};

void decode_bc7(const std::uint8_t* block, std::uint8_t* rgba) {
    const int mode = bc7_mode(block);
    if (mode >= 8) {
        std::memset(rgba, 0, 64);
        return;
    }
    const auto& m = bc7_modes[static_cast<std::size_t>(mode)];
    BitReader r{block};
    r.get(mode + 1);
    const int partition = static_cast<int>(r.get(m.partition_bits));
    const int rotation = static_cast<int>(r.get(m.rotation_bits));
    const int selection = static_cast<int>(r.get(m.selection_bits));
    const int ends = m.parts * 2;
    int e[6][4]{};
    for (int ch = 0; ch < 3; ++ch)
        for (int k = 0; k < ends; ++k) e[k][ch] = static_cast<int>(r.get(m.colour_bits));
    if (m.alpha_bits > 0)
        for (int k = 0; k < ends; ++k) e[k][3] = static_cast<int>(r.get(m.alpha_bits));
    int colour_bits = m.colour_bits, alpha_bits = m.alpha_bits;
    if (m.endpoint_pbits) {
        for (int k = 0; k < ends; ++k) {
            const int p = static_cast<int>(r.get(1));
            for (int ch = 0; ch < 4; ++ch) e[k][ch] = (e[k][ch] << 1) | p;
        }
        ++colour_bits;
        if (alpha_bits > 0) ++alpha_bits;
    }
    if (m.shared_pbits) {
        for (int s = 0; s < m.parts; ++s) {
            const int p = static_cast<int>(r.get(1));
            for (int k = s * 2; k < s * 2 + 2; ++k)
                for (int ch = 0; ch < 4; ++ch) e[k][ch] = (e[k][ch] << 1) | p;
        }
        ++colour_bits;
        if (alpha_bits > 0) ++alpha_bits;
    }
    // Widened to 8 bits: the top bits again below.
    for (int k = 0; k < ends; ++k) {
        for (int ch = 0; ch < 3; ++ch) e[k][ch] = (e[k][ch] << (8 - colour_bits)) | (e[k][ch] >> (2 * colour_bits - 8));
        e[k][3] = alpha_bits > 0 ? (e[k][3] << (8 - alpha_bits)) | (e[k][3] >> (2 * alpha_bits - 8)) : 255;
    }
    int primary[16]{}, secondary[16]{};
    for (int i = 0; i < 16; ++i) primary[i] = static_cast<int>(r.get(m.index_bits - (bc7_anchor(m.parts, partition, i) ? 1 : 0)));
    if (m.index2_bits > 0)
        for (int i = 0; i < 16; ++i) secondary[i] = static_cast<int>(r.get(m.index2_bits - (i == 0 ? 1 : 0)));
    for (int i = 0; i < 16; ++i) {
        const int part = bc7_part(m.parts, partition, i);
        const int* a = e[part * 2];
        const int* b = e[part * 2 + 1];
        int colour_w, alpha_w;
        if (m.index2_bits == 0) {
            colour_w = alpha_w = weight(m.index_bits, primary[i]);
        } else if (selection == 0) {
            colour_w = weight(m.index_bits, primary[i]);
            alpha_w = weight(m.index2_bits, secondary[i]);
        } else {
            colour_w = weight(m.index2_bits, secondary[i]);
            alpha_w = weight(m.index_bits, primary[i]);
        }
        std::uint8_t* p = rgba + i * 4;
        for (int ch = 0; ch < 3; ++ch) p[ch] = static_cast<std::uint8_t>(interpolate(a[ch], b[ch], colour_w));
        p[3] = static_cast<std::uint8_t>(interpolate(a[3], b[3], alpha_w));
        if (rotation != 0) std::swap(p[3], p[rotation - 1]);
    }
}

// BC1's colour (8 bytes): with `four` always the four-level palette (BC2, BC3).
void decode_colour(const std::uint8_t* block, const bool four, std::uint8_t* rgba) {
    const int c0 = block[0] | (block[1] << 8), c1 = block[2] | (block[3] << 8);
    const auto widen = [](const int c, int (&rgb)[3]) {
        const int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
        rgb[0] = (r << 3) | (r >> 2);
        rgb[1] = (g << 2) | (g >> 4);
        rgb[2] = (b << 3) | (b >> 2);
    };
    int a[3], b[3];
    widen(c0, a);
    widen(c1, b);
    int pal[4][4];
    for (int ch = 0; ch < 3; ++ch) {
        pal[0][ch] = a[ch];
        pal[1][ch] = b[ch];
        if (four || c0 > c1) {
            pal[2][ch] = (2 * a[ch] + b[ch] + 1) / 3;
            pal[3][ch] = (a[ch] + 2 * b[ch] + 1) / 3;
        } else {
            pal[2][ch] = (a[ch] + b[ch] + 1) / 2;
            pal[3][ch] = 0;
        }
    }
    pal[0][3] = pal[1][3] = pal[2][3] = 255;
    pal[3][3] = four || c0 > c1 ? 255 : 0;
    const std::uint32_t indices = block[4] | (block[5] << 8) | (block[6] << 16) | (static_cast<std::uint32_t>(block[7]) << 24);
    for (int i = 0; i < 16; ++i) {
        const auto k = (indices >> (2 * i)) & 3u;
        for (int ch = 0; ch < 4; ++ch) rgba[i * 4 + ch] = static_cast<std::uint8_t>(pal[k][ch]);
    }
}

// BC4 (8 bytes) into one channel of the texels.
void decode_bc4(const std::uint8_t* block, std::uint8_t* rgba, const int channel) {
    const int e0 = block[0], e1 = block[1];
    int pal[8];
    pal[0] = e0;
    pal[1] = e1;
    if (e0 > e1) {
        for (int k = 2; k < 8; ++k) pal[k] = ((8 - k) * e0 + (k - 1) * e1 + 3) / 7;
    } else {
        for (int k = 2; k < 6; ++k) pal[k] = ((6 - k) * e0 + (k - 1) * e1 + 2) / 5;
        pal[6] = 0;
        pal[7] = 255;
    }
    std::uint64_t bits = 0;
    for (int b = 0; b < 6; ++b) bits |= static_cast<std::uint64_t>(block[2 + b]) << (8 * b);
    for (int i = 0; i < 16; ++i) rgba[i * 4 + channel] = static_cast<std::uint8_t>(pal[(bits >> (3 * i)) & 7u]);
}

using Texels = std::array<std::array<int, 4>, 16>;

// ---- BC7 mode 6 -----------------------------------------------------------

struct Trial {
    std::array<int, 4> q0{}, q1{}; // 7-bit endpoints
    int p0 = 0, p1 = 0;            // their low bits
    std::array<std::uint8_t, 16> index{};
    long long error = LLONG_MAX;
};

void palette16(const int* c0, const int* c1, int out[16][4]) {
    for (int k = 0; k < 16; ++k)
        for (int ch = 0; ch < 4; ++ch) out[k][ch] = interpolate(c0[ch], c1[ch], weights4[static_cast<std::size_t>(k)]);
}

long long fit_indices(const Texels& px, const int pal[16][4], std::array<std::uint8_t, 16>& index) {
    long long total = 0;
    for (int i = 0; i < 16; ++i) {
        long long best = LLONG_MAX;
        int chosen = 0;
        for (int k = 0; k < 16; ++k) {
            long long e = 0;
            for (int ch = 0; ch < 4; ++ch) {
                const int d = px[i][ch] - pal[k][ch];
                e += d * d;
            }
            if (e < best) {
                best = e;
                chosen = k;
            }
        }
        index[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(chosen);
        total += best;
    }
    return total;
}

// Each texel's level from where it falls along the line between the two
// colours, it and the levels either side tried (the palette's rounding
// moves a level a little off the line).
long long fit_indices_on_line(const Texels& px, const int* c0, const int* c1, const int pal[16][4], std::array<std::uint8_t, 16>& index) {
    float d[4];
    float length2 = 0.0f;
    for (int ch = 0; ch < 4; ++ch) {
        d[ch] = static_cast<float>(c1[ch] - c0[ch]);
        length2 += d[ch] * d[ch];
    }
    if (length2 < 0.5f) return fit_indices(px, pal, index);
    const float scale = 15.0f / length2;
    long long total = 0;
    for (int i = 0; i < 16; ++i) {
        float t = 0.0f;
        for (int ch = 0; ch < 4; ++ch) t += static_cast<float>(px[i][ch] - c0[ch]) * d[ch];
        const int middle = std::clamp(static_cast<int>(std::lround(t * scale)), 0, 15);
        long long best = LLONG_MAX;
        int chosen = middle;
        for (int k = (std::max)(middle - 1, 0); k <= (std::min)(middle + 1, 15); ++k) {
            long long e = 0;
            for (int ch = 0; ch < 4; ++ch) {
                const int diff = px[i][ch] - pal[k][ch];
                e += diff * diff;
            }
            if (e < best) {
                best = e;
                chosen = k;
            }
        }
        index[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(chosen);
        total += best;
    }
    return total;
}

// The two colours a and b (0..255) in 7 bits and a low bit each, the four
// pairs of low bits tried: the best kept in `best`.
void try_endpoints(const float* a, const float* b, const Texels& px, Trial& best) {
    for (int p0 = 0; p0 < 2; ++p0) {
        for (int p1 = 0; p1 < 2; ++p1) {
            Trial t;
            t.p0 = p0;
            t.p1 = p1;
            int c0[4], c1[4];
            for (int ch = 0; ch < 4; ++ch) {
                t.q0[ch] = std::clamp(static_cast<int>(std::lround((a[ch] - static_cast<float>(p0)) * 0.5f)), 0, 127);
                t.q1[ch] = std::clamp(static_cast<int>(std::lround((b[ch] - static_cast<float>(p1)) * 0.5f)), 0, 127);
                c0[ch] = (t.q0[ch] << 1) | p0;
                c1[ch] = (t.q1[ch] << 1) | p1;
            }
            int pal[16][4];
            palette16(c0, c1, pal);
            t.error = fit_indices_on_line(px, c0, c1, pal, t.index);
            if (t.error < best.error) best = t;
        }
    }
}

std::array<std::uint8_t, 16> encode_mode6(const Texels& px) {
    // The line through the texels: their mean and principal axis.
    float mean[4]{};
    for (const auto& p : px)
        for (int ch = 0; ch < 4; ++ch) mean[ch] += static_cast<float>(p[ch]);
    for (float& m : mean) m /= 16.0f;
    float cov[4][4]{};
    int low[4] = {255, 255, 255, 255}, high[4] = {0, 0, 0, 0};
    for (const auto& p : px) {
        float d[4];
        for (int ch = 0; ch < 4; ++ch) {
            d[ch] = static_cast<float>(p[ch]) - mean[ch];
            low[ch] = (std::min)(low[ch], p[ch]);
            high[ch] = (std::max)(high[ch], p[ch]);
        }
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) cov[r][c] += d[r] * d[c];
    }
    float axis[4];
    for (int ch = 0; ch < 4; ++ch) axis[ch] = static_cast<float>(high[ch] - low[ch]);
    for (int it = 0; it < 8; ++it) {
        float next[4]{};
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) next[r] += cov[r][c] * axis[c];
        const float length = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2] + next[3] * next[3]);
        if (length < 1e-6f) break;
        for (int ch = 0; ch < 4; ++ch) axis[ch] = next[ch] / length;
    }
    float length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2] + axis[3] * axis[3]);
    if (length < 1e-6f) {
        axis[0] = axis[1] = axis[2] = 0.57735f;
        axis[3] = 0.0f;
        length = 1.0f;
    }
    for (float& v : axis) v /= length;
    float lo_t = 1e9f, hi_t = -1e9f;
    for (const auto& p : px) {
        float t = 0.0f;
        for (int ch = 0; ch < 4; ++ch) t += (static_cast<float>(p[ch]) - mean[ch]) * axis[ch];
        lo_t = (std::min)(lo_t, t);
        hi_t = (std::max)(hi_t, t);
    }
    float a[4], b[4];
    for (int ch = 0; ch < 4; ++ch) {
        a[ch] = std::clamp(mean[ch] + lo_t * axis[ch], 0.0f, 255.0f);
        b[ch] = std::clamp(mean[ch] + hi_t * axis[ch], 0.0f, 255.0f);
    }
    Trial best;
    try_endpoints(a, b, px, best);
    // The two colours refitted (least squares) to the levels the texels took.
    for (int pass = 0; pass < 2 && best.error > 0; ++pass) {
        float aa = 0.0f, ab = 0.0f, bb = 0.0f, ax[4]{}, bx[4]{};
        for (int i = 0; i < 16; ++i) {
            const float w = static_cast<float>(weights4[best.index[static_cast<std::size_t>(i)]]) / 64.0f;
            const float u = 1.0f - w;
            aa += u * u;
            ab += u * w;
            bb += w * w;
            for (int ch = 0; ch < 4; ++ch) {
                ax[ch] += u * static_cast<float>(px[i][ch]);
                bx[ch] += w * static_cast<float>(px[i][ch]);
            }
        }
        const float det = aa * bb - ab * ab;
        if (std::abs(det) < 1e-6f) break;
        float na[4], nb[4];
        for (int ch = 0; ch < 4; ++ch) {
            na[ch] = std::clamp((ax[ch] * bb - bx[ch] * ab) / det, 0.0f, 255.0f);
            nb[ch] = std::clamp((bx[ch] * aa - ax[ch] * ab) / det, 0.0f, 255.0f);
        }
        const long long before = best.error;
        try_endpoints(na, nb, px, best);
        if (best.error >= before) break;
    }
    // The first texel's index has no top bit: below 8, the colours swapped else.
    if (best.index[0] >= 8) {
        std::swap(best.q0, best.q1);
        std::swap(best.p0, best.p1);
        for (auto& i : best.index) i = static_cast<std::uint8_t>(15 - i);
    }
    Bits bits;
    bits.put(1u << 6, 7); // mode 6
    for (int ch = 0; ch < 4; ++ch) {
        bits.put(static_cast<std::uint32_t>(best.q0[ch]), 7);
        bits.put(static_cast<std::uint32_t>(best.q1[ch]), 7);
    }
    bits.put(static_cast<std::uint32_t>(best.p0), 1);
    bits.put(static_cast<std::uint32_t>(best.p1), 1);
    bits.put(best.index[0], 3);
    for (int i = 1; i < 16; ++i) bits.put(best.index[static_cast<std::size_t>(i)], 4);
    return bits.bytes;
}

// ---- BC7 mode 5 -----------------------------------------------------------

// How far a block's texels are from what it decodes to: a texel's colour by
// how opaque it is (a clear one's barely shows, drawn or blended), its
// alpha twice an opaque colour's channel (where the edge of a leaf falls).
long long block_error(const Texels& px, const std::uint8_t* rgba) {
    long long total = 0;
    for (int i = 0; i < 16; ++i) {
        const long long w = px[i][3] + 8;
        for (int ch = 0; ch < 3; ++ch) {
            const long long d = px[i][ch] - rgba[i * 4 + ch];
            total += w * d * d;
        }
        const long long d = px[i][3] - rgba[i * 4 + 3];
        total += 526 * d * d;
    }
    return total;
}

// A 7-bit endpoint as BC7 widens it to 8 bits (no low bit of its own).
int widen7(const int q) {
    return (q << 1) | (q >> 6);
}

// Mode 5: the colour on a line of its own (7-bit ends, 4 levels), the
// alpha on another (8-bit ends, 4 levels), no rotation.
std::array<std::uint8_t, 16> encode_mode5(const Texels& px) {
    // The colour's line through the texels, each by how opaque it is.
    float w8[16];
    float total = 0.0f, mean[3]{};
    for (int i = 0; i < 16; ++i) {
        w8[i] = static_cast<float>(px[i][3] + 8);
        total += w8[i];
        for (int ch = 0; ch < 3; ++ch) mean[ch] += w8[i] * static_cast<float>(px[i][ch]);
    }
    for (float& m : mean) m /= total;
    float cov[3][3]{};
    int low[3] = {255, 255, 255}, high[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        float d[3];
        for (int ch = 0; ch < 3; ++ch) {
            d[ch] = static_cast<float>(px[i][ch]) - mean[ch];
            low[ch] = (std::min)(low[ch], px[i][ch]);
            high[ch] = (std::max)(high[ch], px[i][ch]);
        }
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) cov[r][c] += w8[i] * d[r] * d[c];
    }
    float axis[3];
    for (int ch = 0; ch < 3; ++ch) axis[ch] = static_cast<float>(high[ch] - low[ch]);
    for (int it = 0; it < 8; ++it) {
        float next[3]{};
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) next[r] += cov[r][c] * axis[c];
        const float length = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);
        if (length < 1e-6f) break;
        for (int ch = 0; ch < 3; ++ch) axis[ch] = next[ch] / length;
    }
    float length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    if (length < 1e-6f) {
        axis[0] = axis[1] = axis[2] = 0.57735f;
        length = 1.0f;
    }
    for (float& v : axis) v /= length;
    // The line's ends over the texels that show (alpha 16 and up; all if none).
    float lo_t = 1e9f, hi_t = -1e9f;
    bool any = false;
    for (int pass = 0; pass < 2 && !any; ++pass) {
        for (int i = 0; i < 16; ++i) {
            if (pass == 0 && px[i][3] < 16) continue;
            float t = 0.0f;
            for (int ch = 0; ch < 3; ++ch) t += (static_cast<float>(px[i][ch]) - mean[ch]) * axis[ch];
            lo_t = (std::min)(lo_t, t);
            hi_t = (std::max)(hi_t, t);
            any = true;
        }
    }
    struct Colour {
        int q0[3]{}, q1[3]{};
        std::array<std::uint8_t, 16> index{};
        long long error = LLONG_MAX;
    };
    const auto fit = [&](const float* a, const float* b) {
        Colour c;
        int e0[3], e1[3];
        for (int ch = 0; ch < 3; ++ch) {
            c.q0[ch] = std::clamp(static_cast<int>(std::lround(a[ch] * 127.0f / 255.0f)), 0, 127);
            c.q1[ch] = std::clamp(static_cast<int>(std::lround(b[ch] * 127.0f / 255.0f)), 0, 127);
            e0[ch] = widen7(c.q0[ch]);
            e1[ch] = widen7(c.q1[ch]);
        }
        int pal[4][3];
        for (int k = 0; k < 4; ++k)
            for (int ch = 0; ch < 3; ++ch) pal[k][ch] = interpolate(e0[ch], e1[ch], weights2[static_cast<std::size_t>(k)]);
        c.error = 0;
        for (int i = 0; i < 16; ++i) {
            long long best = LLONG_MAX;
            int chosen = 0;
            for (int k = 0; k < 4; ++k) {
                long long e = 0;
                for (int ch = 0; ch < 3; ++ch) {
                    const int d = px[i][ch] - pal[k][ch];
                    e += d * d;
                }
                if (e < best) {
                    best = e;
                    chosen = k;
                }
            }
            c.index[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(chosen);
            c.error += static_cast<long long>(w8[i]) * best;
        }
        return c;
    };
    float a[3], b[3];
    for (int ch = 0; ch < 3; ++ch) {
        a[ch] = std::clamp(mean[ch] + lo_t * axis[ch], 0.0f, 255.0f);
        b[ch] = std::clamp(mean[ch] + hi_t * axis[ch], 0.0f, 255.0f);
    }
    Colour best = fit(a, b);
    // The two colours refitted (weighted least squares) to the levels taken.
    for (int pass = 0; pass < 2 && best.error > 0; ++pass) {
        float aa = 0.0f, ab = 0.0f, bb = 0.0f, ax[3]{}, bx[3]{};
        for (int i = 0; i < 16; ++i) {
            const float w = static_cast<float>(weights2[best.index[static_cast<std::size_t>(i)]]) / 64.0f;
            const float u = 1.0f - w;
            aa += w8[i] * u * u;
            ab += w8[i] * u * w;
            bb += w8[i] * w * w;
            for (int ch = 0; ch < 3; ++ch) {
                ax[ch] += w8[i] * u * static_cast<float>(px[i][ch]);
                bx[ch] += w8[i] * w * static_cast<float>(px[i][ch]);
            }
        }
        const float det = aa * bb - ab * ab;
        if (std::abs(det) < 1e-3f) break;
        float na[3], nb[3];
        for (int ch = 0; ch < 3; ++ch) {
            na[ch] = std::clamp((ax[ch] * bb - bx[ch] * ab) / det, 0.0f, 255.0f);
            nb[ch] = std::clamp((bx[ch] * aa - ax[ch] * ab) / det, 0.0f, 255.0f);
        }
        const auto trial = fit(na, nb);
        if (trial.error >= best.error) break;
        best = trial;
    }
    // The alpha: its least and most, 4 levels between.
    int a0 = 255, a1 = 0;
    for (const auto& p : px) {
        a0 = (std::min)(a0, p[3]);
        a1 = (std::max)(a1, p[3]);
    }
    std::array<std::uint8_t, 16> alpha_index{};
    {
        int pal[4];
        for (int k = 0; k < 4; ++k) pal[k] = interpolate(a0, a1, weights2[static_cast<std::size_t>(k)]);
        for (int i = 0; i < 16; ++i) {
            int chosen = 0;
            for (int k = 1; k < 4; ++k)
                if (std::abs(px[i][3] - pal[k]) < std::abs(px[i][3] - pal[chosen])) chosen = k;
            alpha_index[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(chosen);
        }
    }
    // Each first index has no top bit: below 2, the ends swapped else.
    if (best.index[0] >= 2) {
        std::swap(best.q0, best.q1);
        for (auto& i : best.index) i = static_cast<std::uint8_t>(3 - i);
    }
    if (alpha_index[0] >= 2) {
        std::swap(a0, a1);
        for (auto& i : alpha_index) i = static_cast<std::uint8_t>(3 - i);
    }
    Bits bits;
    bits.put(1u << 5, 6); // mode 5
    bits.put(0, 2);       // no rotation
    for (int ch = 0; ch < 3; ++ch) {
        bits.put(static_cast<std::uint32_t>(best.q0[ch]), 7);
        bits.put(static_cast<std::uint32_t>(best.q1[ch]), 7);
    }
    bits.put(static_cast<std::uint32_t>(a0), 8);
    bits.put(static_cast<std::uint32_t>(a1), 8);
    bits.put(best.index[0], 1);
    for (int i = 1; i < 16; ++i) bits.put(best.index[static_cast<std::size_t>(i)], 2);
    bits.put(alpha_index[0], 1);
    for (int i = 1; i < 16; ++i) bits.put(alpha_index[static_cast<std::size_t>(i)], 2);
    return bits.bytes;
}

// The block in BC7: mode 6, or mode 5 where the alpha varies and it comes nearer.
std::array<std::uint8_t, 16> encode_bc7_block(const Texels& px) {
    auto block = encode_mode6(px);
    int lowest = 255, highest = 0;
    for (const auto& p : px) {
        lowest = (std::min)(lowest, p[3]);
        highest = (std::max)(highest, p[3]);
    }
    if (lowest == highest) return block;
    const auto other = encode_mode5(px);
    std::uint8_t six[64], five[64];
    decode_bc7(other.data(), five);
    decode_bc7(block.data(), six);
    return block_error(px, five) < block_error(px, six) ? other : block;
}

// ---- BC7's encoder with SSE2 ---------------------------------------------

#ifdef OPENRTS_BC7_SSE2

// The encoder above four or eight texels at a time (SSE2: every x64
// processor has it). Every float operation is the plain code's, in its order,
// or one known to be exact (sums of the texels' whole numbers), so the
// blocks are the same to the bit: the textures' cache on the disk stays good
// (tests/bc7_test.cpp compares the two).

// A block's 16 texels a channel at a time.
struct Block {
    __m128i channel[4][2]; // int16, 8 texels each
    __m128i rg[4], ba[4];  // int16 pairs, 4 texels each (_mm_madd_epi16)
    int sum[4]{};
    bool alpha_varies = false;
};

[[nodiscard]] int sum_of(const __m128i v) {
    const __m128i two = _mm_add_epi32(v, _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 0, 3, 2)));
    return _mm_cvtsi128_si32(_mm_add_epi32(two, _mm_shuffle_epi32(two, _MM_SHUFFLE(2, 3, 0, 1))));
}

// By `mask`: a where it is set, b elsewhere.
[[nodiscard]] __m128i choose(const __m128i mask, const __m128i a, const __m128i b) {
    return _mm_or_si128(_mm_and_si128(mask, a), _mm_andnot_si128(mask, b));
}
[[nodiscard]] __m128 choose(const __m128 mask, const __m128 a, const __m128 b) {
    return _mm_or_ps(_mm_and_ps(mask, a), _mm_andnot_ps(mask, b));
}

// std::lround of values from 0 (below it: 0), half up: the whole part and
// one more from a remainder of a half on (both exact).
[[nodiscard]] __m128i round_up_from_zero(__m128 v) {
    v = _mm_max_ps(v, _mm_setzero_ps());
    const __m128i whole = _mm_cvttps_epi32(v);
    const __m128 rest = _mm_sub_ps(v, _mm_cvtepi32_ps(whole));
    return _mm_sub_epi32(whole, _mm_castps_si128(_mm_cmpge_ps(rest, _mm_set1_ps(0.5f))));
}

[[nodiscard]] __m128 clamp_byte(const __m128 v) {
    return _mm_min_ps(_mm_max_ps(v, _mm_setzero_ps()), _mm_set1_ps(255.0f));
}

void load_block(const __m128i* rows, Block& block) {
    const __m128i low = _mm_set1_epi32(0xFF), one = _mm_set1_epi16(1);
    for (int h = 0; h < 2; ++h) {
        const __m128i a = rows[h * 2], b = rows[h * 2 + 1];
        block.channel[0][h] = _mm_packs_epi32(_mm_and_si128(a, low), _mm_and_si128(b, low));
        block.channel[1][h] = _mm_packs_epi32(_mm_and_si128(_mm_srli_epi32(a, 8), low), _mm_and_si128(_mm_srli_epi32(b, 8), low));
        block.channel[2][h] = _mm_packs_epi32(_mm_and_si128(_mm_srli_epi32(a, 16), low), _mm_and_si128(_mm_srli_epi32(b, 16), low));
        block.channel[3][h] = _mm_packs_epi32(_mm_srli_epi32(a, 24), _mm_srli_epi32(b, 24));
        block.rg[h * 2] = _mm_unpacklo_epi16(block.channel[0][h], block.channel[1][h]);
        block.rg[h * 2 + 1] = _mm_unpackhi_epi16(block.channel[0][h], block.channel[1][h]);
        block.ba[h * 2] = _mm_unpacklo_epi16(block.channel[2][h], block.channel[3][h]);
        block.ba[h * 2 + 1] = _mm_unpackhi_epi16(block.channel[2][h], block.channel[3][h]);
    }
    for (int ch = 0; ch < 4; ++ch) block.sum[ch] = sum_of(_mm_madd_epi16(_mm_add_epi16(block.channel[ch][0], block.channel[ch][1]), one));
    const __m128i first = _mm_shufflelo_epi16(block.channel[3][0], 0);
    const __m128i same = _mm_and_si128(_mm_cmpeq_epi16(block.channel[3][0], _mm_unpacklo_epi64(first, first)),
                                       _mm_cmpeq_epi16(block.channel[3][1], _mm_unpacklo_epi64(first, first)));
    block.alpha_varies = _mm_movemask_epi8(same) != 0xFFFF;
}

// The least and the most of a channel's 16 texels.
void range_of(const __m128i (&channel)[2], int& low, int& high) {
    __m128i lo = _mm_min_epi16(channel[0], channel[1]), hi = _mm_max_epi16(channel[0], channel[1]);
    lo = _mm_min_epi16(lo, _mm_shuffle_epi32(lo, _MM_SHUFFLE(1, 0, 3, 2)));
    hi = _mm_max_epi16(hi, _mm_shuffle_epi32(hi, _MM_SHUFFLE(1, 0, 3, 2)));
    lo = _mm_min_epi16(lo, _mm_shufflelo_epi16(lo, _MM_SHUFFLE(1, 0, 3, 2)));
    hi = _mm_max_epi16(hi, _mm_shufflelo_epi16(hi, _MM_SHUFFLE(1, 0, 3, 2)));
    lo = _mm_min_epi16(lo, _mm_shufflelo_epi16(lo, _MM_SHUFFLE(2, 3, 0, 1)));
    hi = _mm_max_epi16(hi, _mm_shufflelo_epi16(hi, _MM_SHUFFLE(2, 3, 0, 1)));
    low = _mm_extract_epi16(lo, 0);
    high = _mm_extract_epi16(hi, 0);
}

// A block's 16 texels of a channel as floats, four at a time.
[[nodiscard]] __m128 floats_of(const __m128i (&channel)[2], const int four) {
    const __m128i v = channel[four >> 1], zero = _mm_setzero_si128();
    return _mm_cvtepi32_ps((four & 1) ? _mm_unpackhi_epi16(v, zero) : _mm_unpacklo_epi16(v, zero));
}

// The covariance's sums (of 16 texels) by row and column, the texels' order kept.
void covariance_of(const Block& block, const float* mean, float (&cov)[4][4]) {
    // By whole numbers: 16 times the sum is 16 Σpq − Σp Σq. While the sums
    // of the squares stay below 65536, no sum of the plain code's
    // (multiples of 1 / 256) needs more than a float's 24 bits: it is exact,
    // and this is it.
    int whole[4][4];
    bool exact = true;
    for (int r = 0; r < 4; ++r) {
        for (int c = r; c < 4; ++c) {
            const int products = sum_of(_mm_add_epi32(_mm_madd_epi16(block.channel[r][0], block.channel[c][0]),
                                                      _mm_madd_epi16(block.channel[r][1], block.channel[c][1])));
            whole[r][c] = 16 * products - block.sum[r] * block.sum[c];
        }
        exact &= whole[r][r] < (65536 << 4);
    }
    if (exact) {
        for (int r = 0; r < 4; ++r)
            for (int c = r; c < 4; ++c) cov[r][c] = cov[c][r] = static_cast<float>(whole[r][c]) / 16.0f;
        return;
    }
    const __m128 m = _mm_loadu_ps(mean);
    __m128 sums[4] = {_mm_setzero_ps(), _mm_setzero_ps(), _mm_setzero_ps(), _mm_setzero_ps()};
    for (int four = 0; four < 4; ++four) {
        __m128 texel[4] = {floats_of(block.channel[0], four), floats_of(block.channel[1], four), floats_of(block.channel[2], four),
                           floats_of(block.channel[3], four)};
        _MM_TRANSPOSE4_PS(texel[0], texel[1], texel[2], texel[3]);
        for (const __m128 p : texel) {
            const __m128 d = _mm_sub_ps(p, m);
            sums[0] = _mm_add_ps(sums[0], _mm_mul_ps(_mm_shuffle_ps(d, d, _MM_SHUFFLE(0, 0, 0, 0)), d));
            sums[1] = _mm_add_ps(sums[1], _mm_mul_ps(_mm_shuffle_ps(d, d, _MM_SHUFFLE(1, 1, 1, 1)), d));
            sums[2] = _mm_add_ps(sums[2], _mm_mul_ps(_mm_shuffle_ps(d, d, _MM_SHUFFLE(2, 2, 2, 2)), d));
            sums[3] = _mm_add_ps(sums[3], _mm_mul_ps(_mm_shuffle_ps(d, d, _MM_SHUFFLE(3, 3, 3, 3)), d));
        }
    }
    for (int r = 0; r < 4; ++r) _mm_storeu_ps(cov[r], sums[r]);
}

// The principal axes of four blocks at once ([channel][block]): the power
// iteration of encode_mode6.
struct Axes {
    float cov[4][4][4];
    float axis[4][4];
};

void find_axes(Axes& four) {
    __m128 cov[4][4], axis[4];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) cov[r][c] = _mm_loadu_ps(four.cov[r][c]);
        axis[r] = _mm_loadu_ps(four.axis[r]);
    }
    const __m128 least = _mm_set1_ps(1e-6f);
    for (int it = 0; it < 8; ++it) {
        __m128 next[4];
        for (int r = 0; r < 4; ++r) {
            next[r] = _mm_mul_ps(cov[r][0], axis[0]);
            for (int c = 1; c < 4; ++c) next[r] = _mm_add_ps(next[r], _mm_mul_ps(cov[r][c], axis[c]));
        }
        __m128 length = _mm_mul_ps(next[0], next[0]);
        for (int r = 1; r < 4; ++r) length = _mm_add_ps(length, _mm_mul_ps(next[r], next[r]));
        length = _mm_sqrt_ps(length);
        // A block that stops here keeps its axis; so do its next rounds.
        const __m128 stop = _mm_cmplt_ps(length, least);
        __m128 same = _mm_cmpeq_ps(length, length);
        for (int r = 0; r < 4; ++r) {
            const __m128 turned = choose(stop, axis[r], _mm_div_ps(next[r], length));
            same = _mm_and_ps(same, _mm_cmpeq_ps(turned, axis[r]));
            axis[r] = turned;
        }
        if (_mm_movemask_ps(same) == 15) break; // the rounds left would find it again
    }
    __m128 length = _mm_mul_ps(axis[0], axis[0]);
    for (int r = 1; r < 4; ++r) length = _mm_add_ps(length, _mm_mul_ps(axis[r], axis[r]));
    length = _mm_sqrt_ps(length);
    const __m128 none = _mm_cmplt_ps(length, least);
    const __m128 grey = _mm_set1_ps(0.57735f);
    length = choose(none, _mm_set1_ps(1.0f), length);
    for (int r = 0; r < 4; ++r) {
        axis[r] = _mm_div_ps(choose(none, r < 3 ? grey : _mm_setzero_ps(), axis[r]), length);
        _mm_storeu_ps(four.axis[r], axis[r]);
    }
}

// BC7's 4-bit weights of eight indices: (64 k + 7) / 15.
[[nodiscard]] __m128i weights_of(const __m128i index) {
    return _mm_mulhi_epu16(_mm_add_epi16(_mm_slli_epi16(index, 6), _mm_set1_epi16(7)), _mm_set1_epi16(4370));
}

// A line between two colours of 8 bits.
struct Line {
    __m128i base[4], step[4]; // a channel's level: (base + weight * step) >> 6
    int c0[4], c1[4];
};

[[nodiscard]] Line line_of(const int* c0, const int* c1) {
    Line line;
    for (int ch = 0; ch < 4; ++ch) {
        line.c0[ch] = c0[ch];
        line.c1[ch] = c1[ch];
        line.base[ch] = _mm_set1_epi16(static_cast<short>(64 * c0[ch] + 32));
        line.step[ch] = _mm_set1_epi16(static_cast<short>(c1[ch] - c0[ch]));
    }
    return line;
}

// How far 8 texels of a channel are from their levels.
[[nodiscard]] __m128i from_level(const Block& block, const Line& line, const int ch, const int h, const __m128i weight) {
    const __m128i level = _mm_srli_epi16(_mm_add_epi16(line.base[ch], _mm_mullo_epi16(line.step[ch], weight)), 6);
    return _mm_sub_epi16(block.channel[ch][h], level);
}

// The squares of 8 texels' distances, 4 a register.
void squares(const Block& block, const Line& line, const int h, const __m128i weight, __m128i (&error)[2]) {
    const __m128i r = from_level(block, line, 0, h, weight), g = from_level(block, line, 1, h, weight);
    const __m128i b = from_level(block, line, 2, h, weight), a = from_level(block, line, 3, h, weight);
    const __m128i rg0 = _mm_unpacklo_epi16(r, g), rg1 = _mm_unpackhi_epi16(r, g);
    const __m128i ba0 = _mm_unpacklo_epi16(b, a), ba1 = _mm_unpackhi_epi16(b, a);
    error[0] = _mm_add_epi32(_mm_madd_epi16(rg0, rg0), _mm_madd_epi16(ba0, ba0));
    error[1] = _mm_add_epi32(_mm_madd_epi16(rg1, rg1), _mm_madd_epi16(ba1, ba1));
}

struct Fit {
    __m128i index[2]; // int16, 8 texels each
    int error = INT_MAX;
};

// fit_indices_on_line: each texel's level from where it falls along the
// line, and the ones either side.
[[nodiscard]] Fit fit_line(const Block& block, const int* c0, const int* c1) {
    Fit fit;
    fit.error = 0;
    int d[4], length2 = 0, start = 0;
    for (int ch = 0; ch < 4; ++ch) {
        d[ch] = c1[ch] - c0[ch];
        length2 += d[ch] * d[ch];
        start += c0[ch] * d[ch];
    }
    const Line line = line_of(c0, c1);
    __m128i total = _mm_setzero_si128();
    if (length2 == 0) { // one colour: every level is it, the first taken
        fit.index[0] = fit.index[1] = _mm_setzero_si128();
        for (int h = 0; h < 2; ++h) {
            __m128i error[2];
            squares(block, line, h, _mm_setzero_si128(), error);
            total = _mm_add_epi32(total, _mm_add_epi32(error[0], error[1]));
        }
        fit.error = sum_of(total);
        return fit;
    }
    const __m128 scale = _mm_set1_ps(15.0f / static_cast<float>(length2));
    const __m128i drg = _mm_unpacklo_epi16(line.step[0], line.step[1]), dba = _mm_unpacklo_epi16(line.step[2], line.step[3]);
    const __m128i from = _mm_set1_epi32(start);
    const __m128i one = _mm_set1_epi16(1), top = _mm_set1_epi16(15), most = _mm_set1_epi32(INT_MAX);
    for (int h = 0; h < 2; ++h) {
        __m128i near4[2];
        for (int q = 0; q < 2; ++q) {
            const int k = h * 2 + q;
            const __m128i t = _mm_sub_epi32(_mm_add_epi32(_mm_madd_epi16(block.rg[k], drg), _mm_madd_epi16(block.ba[k], dba)), from);
            near4[q] = round_up_from_zero(_mm_mul_ps(_mm_cvtepi32_ps(t), scale));
        }
        const __m128i middle = _mm_min_epi16(_mm_packs_epi32(near4[0], near4[1]), top);
        // The level below (none under 0), the middle one, the one above
        // (none over 15): the first of the nearest.
        __m128i best[2], error[2];
        __m128i chosen = _mm_sub_epi16(middle, one);
        squares(block, line, h, weights_of(chosen), best);
        const __m128i no_below = _mm_cmpeq_epi16(middle, _mm_setzero_si128());
        best[0] = choose(_mm_unpacklo_epi16(no_below, no_below), most, best[0]);
        best[1] = choose(_mm_unpackhi_epi16(no_below, no_below), most, best[1]);
        const auto take = [&](const __m128i level) {
            const __m128i nearer0 = _mm_cmplt_epi32(error[0], best[0]), nearer1 = _mm_cmplt_epi32(error[1], best[1]);
            best[0] = choose(nearer0, error[0], best[0]);
            best[1] = choose(nearer1, error[1], best[1]);
            chosen = choose(_mm_packs_epi32(nearer0, nearer1), level, chosen);
        };
        squares(block, line, h, weights_of(middle), error);
        take(middle);
        const __m128i above = _mm_add_epi16(middle, one);
        squares(block, line, h, weights_of(above), error);
        const __m128i no_above = _mm_cmpeq_epi16(middle, top);
        error[0] = choose(_mm_unpacklo_epi16(no_above, no_above), most, error[0]);
        error[1] = choose(_mm_unpackhi_epi16(no_above, no_above), most, error[1]);
        take(above);
        fit.index[h] = chosen;
        total = _mm_add_epi32(total, _mm_add_epi32(best[0], best[1]));
    }
    fit.error = sum_of(total);
    return fit;
}

// A block's best mode 6 so far.
struct Mode6 {
    int c0[4]{}, c1[4]{}; // 8 bits: 7 and the low bit
    Fit fit;
    // The lines tried: one tried again comes no nearer.
    std::uint64_t tried[12];
    int count = 0;
};

// try_endpoints.
void try_line(const Block& block, const __m128 a, const __m128 b, Mode6& best) {
    int ends[2][2][4]; // [end][low bit][channel]
    const __m128 end[2] = {a, b};
    for (int e = 0; e < 2; ++e) {
        for (int p = 0; p < 2; ++p) {
            const __m128i top = _mm_set1_epi32(127);
            __m128i q = round_up_from_zero(_mm_mul_ps(_mm_sub_ps(end[e], _mm_set1_ps(static_cast<float>(p))), _mm_set1_ps(0.5f)));
            q = choose(_mm_cmpgt_epi32(q, top), top, q);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(ends[e][p]), _mm_or_si128(_mm_slli_epi32(q, 1), _mm_set1_epi32(p)));
        }
    }
    const auto bytes = [](const int* c) {
        return static_cast<std::uint32_t>(c[0]) | static_cast<std::uint32_t>(c[1]) << 8 | static_cast<std::uint32_t>(c[2]) << 16 |
               static_cast<std::uint32_t>(c[3]) << 24;
    };
    for (int p0 = 0; p0 < 2; ++p0) {
        for (int p1 = 0; p1 < 2; ++p1) {
            const int* c0 = ends[0][p0];
            const int* c1 = ends[1][p1];
            const auto key = static_cast<std::uint64_t>(bytes(c0)) << 32 | bytes(c1);
            bool again = false;
            for (int k = 0; k < best.count; ++k) again |= best.tried[k] == key;
            if (again) continue;
            best.tried[best.count++] = key;
            const Fit fit = fit_line(block, c0, c1);
            if (fit.error >= best.fit.error) continue;
            best.fit = fit;
            std::memcpy(best.c0, c0, sizeof best.c0);
            std::memcpy(best.c1, c1, sizeof best.c1);
        }
    }
}

// encode_mode6 from its axis on.
void fit_mode6(const Block& block, const float* mean4, const float* axis4, Mode6& best) {
    const __m128 mean = _mm_loadu_ps(mean4), axis = _mm_loadu_ps(axis4);
    __m128 low = _mm_set1_ps(1e9f), high = _mm_set1_ps(-1e9f);
    for (int four = 0; four < 4; ++four) {
        __m128 t = _mm_setzero_ps();
        for (int ch = 0; ch < 4; ++ch)
            t = _mm_add_ps(t, _mm_mul_ps(_mm_sub_ps(floats_of(block.channel[ch], four), _mm_set1_ps(mean4[ch])), _mm_set1_ps(axis4[ch])));
        low = _mm_min_ps(low, t);
        high = _mm_max_ps(high, t);
    }
    low = _mm_min_ps(low, _mm_movehl_ps(low, low));
    high = _mm_max_ps(high, _mm_movehl_ps(high, high));
    low = _mm_min_ps(low, _mm_shuffle_ps(low, low, _MM_SHUFFLE(1, 1, 1, 1)));
    high = _mm_max_ps(high, _mm_shuffle_ps(high, high, _MM_SHUFFLE(1, 1, 1, 1)));
    low = _mm_shuffle_ps(low, low, 0);
    high = _mm_shuffle_ps(high, high, 0);
    try_line(block, clamp_byte(_mm_add_ps(mean, _mm_mul_ps(low, axis))), clamp_byte(_mm_add_ps(mean, _mm_mul_ps(high, axis))), best);
    // The two colours refitted (least squares) to the levels the texels
    // took. The sums are whole numbers of 1 / 64 and 1 / 4096, exact.
    for (int pass = 0; pass < 2 && best.fit.error > 0; ++pass) {
        const __m128i w0 = weights_of(best.fit.index[0]), w1 = weights_of(best.fit.index[1]);
        const int sum_w = sum_of(_mm_madd_epi16(_mm_add_epi16(w0, w1), _mm_set1_epi16(1)));
        const int sum_ww = sum_of(_mm_add_epi32(_mm_madd_epi16(w0, w0), _mm_madd_epi16(w1, w1)));
        const float aa = static_cast<float>(65536 - 128 * sum_w + sum_ww) / 4096.0f;
        const float ab = static_cast<float>(64 * sum_w - sum_ww) / 4096.0f;
        const float bb = static_cast<float>(sum_ww) / 4096.0f;
        const float det = aa * bb - ab * ab;
        if (std::abs(det) < 1e-6f) break;
        float ax[4], bx[4];
        for (int ch = 0; ch < 4; ++ch) {
            const int by_w = sum_of(_mm_add_epi32(_mm_madd_epi16(w0, block.channel[ch][0]), _mm_madd_epi16(w1, block.channel[ch][1])));
            bx[ch] = static_cast<float>(by_w) / 64.0f;
            ax[ch] = static_cast<float>(64 * block.sum[ch] - by_w) / 64.0f;
        }
        const __m128 vax = _mm_loadu_ps(ax), vbx = _mm_loadu_ps(bx), over = _mm_set1_ps(det);
        const __m128 mixed = _mm_set1_ps(ab);
        const __m128 na = _mm_div_ps(_mm_sub_ps(_mm_mul_ps(vax, _mm_set1_ps(bb)), _mm_mul_ps(vbx, mixed)), over);
        const __m128 nb = _mm_div_ps(_mm_sub_ps(_mm_mul_ps(vbx, _mm_set1_ps(aa)), _mm_mul_ps(vax, mixed)), over);
        const int before = best.fit.error;
        try_line(block, clamp_byte(na), clamp_byte(nb), best);
        if (best.fit.error >= before) break;
    }
}

void put_mode6(const Mode6& best, std::uint8_t* out) {
    // The first texel's index has no top bit: below 8, the colours swapped else.
    __m128i i0 = best.fit.index[0], i1 = best.fit.index[1];
    const int *c0 = best.c0, *c1 = best.c1;
    if (_mm_extract_epi16(i0, 0) >= 8) {
        std::swap(c0, c1);
        i0 = _mm_sub_epi16(_mm_set1_epi16(15), i0);
        i1 = _mm_sub_epi16(_mm_set1_epi16(15), i1);
    }
    std::uint64_t low = 1u << 6; // mode 6
    for (int ch = 0; ch < 4; ++ch)
        low |= static_cast<std::uint64_t>(c0[ch] >> 1) << (7 + 14 * ch) | static_cast<std::uint64_t>(c1[ch] >> 1) << (14 + 14 * ch);
    low |= static_cast<std::uint64_t>(c0[0] & 1) << 63;
    // The indices, 4 bits each; the first, of 3 bits, after the last low bit.
    const __m128i bytes = _mm_packus_epi16(i0, i1);
    const __m128i pairs = _mm_and_si128(_mm_or_si128(bytes, _mm_srli_epi16(bytes, 4)), _mm_set1_epi16(0xFF));
    std::uint64_t high;
    _mm_storel_epi64(reinterpret_cast<__m128i*>(&high), _mm_packus_epi16(pairs, pairs));
    high = (high & ~std::uint64_t{15}) | (high & 7) << 1 | static_cast<std::uint64_t>(c1[0] & 1);
    std::memcpy(out, &low, 8);
    std::memcpy(out + 8, &high, 8);
}

// Four texels' products with their weights (below 2^15 each) summed: the
// errors take up to 18 bits.
[[nodiscard]] std::int64_t weighted_sum(const __m128i error, const __m128i weight) {
    const __m128i even = _mm_mul_epu32(error, weight), odd = _mm_mul_epu32(_mm_srli_epi64(error, 32), _mm_srli_epi64(weight, 32));
    const __m128i two = _mm_add_epi64(even, odd);
    std::int64_t parts[2];
    _mm_storeu_si128(reinterpret_cast<__m128i*>(parts), two);
    return parts[0] + parts[1];
}

// The texels' weights in block_error and in mode 5's fit: alpha + 8, 32 bits.
struct AlphaWeights {
    __m128i of[4];
};

[[nodiscard]] AlphaWeights alpha_weights(const Block& block) {
    AlphaWeights w;
    const __m128i zero = _mm_setzero_si128(), eight = _mm_set1_epi16(8);
    for (int h = 0; h < 2; ++h) {
        const __m128i v = _mm_add_epi16(block.channel[3][h], eight);
        w.of[h * 2] = _mm_unpacklo_epi16(v, zero);
        w.of[h * 2 + 1] = _mm_unpackhi_epi16(v, zero);
    }
    return w;
}

// block_error of mode 6's block, its levels known.
[[nodiscard]] std::int64_t mode6_error(const Block& block, const AlphaWeights& weights, const Mode6& best) {
    const Line line = line_of(best.c0, best.c1);
    const __m128i zero = _mm_setzero_si128();
    std::int64_t total = 0;
    __m128i alpha = zero;
    for (int h = 0; h < 2; ++h) {
        const __m128i w = weights_of(best.fit.index[h]);
        const __m128i r = from_level(block, line, 0, h, w), g = from_level(block, line, 1, h, w);
        const __m128i b = from_level(block, line, 2, h, w), a = from_level(block, line, 3, h, w);
        const __m128i rg0 = _mm_unpacklo_epi16(r, g), rg1 = _mm_unpackhi_epi16(r, g);
        const __m128i b0 = _mm_unpacklo_epi16(b, zero), b1 = _mm_unpackhi_epi16(b, zero);
        total += weighted_sum(_mm_add_epi32(_mm_madd_epi16(rg0, rg0), _mm_madd_epi16(b0, b0)), weights.of[h * 2]);
        total += weighted_sum(_mm_add_epi32(_mm_madd_epi16(rg1, rg1), _mm_madd_epi16(b1, b1)), weights.of[h * 2 + 1]);
        alpha = _mm_add_epi32(alpha, _mm_madd_epi16(a, a));
    }
    return total + std::int64_t{526} * sum_of(alpha);
}

// Mode 5's colour: its ends (7 bits), each texel's level (int16) and the
// error weighted by how opaque each texel is.
struct Mode5Colour {
    __m128i index[2];
    std::int64_t error = LLONG_MAX;
    int q0[3]{}, q1[3]{};
};

[[nodiscard]] Mode5Colour fit_mode5(const Block& block, const AlphaWeights& weights, const __m128 a, const __m128 b) {
    Mode5Colour c;
    const __m128 to7 = _mm_set1_ps(127.0f), of8 = _mm_set1_ps(255.0f);
    alignas(16) int q0[4], q1[4];
    _mm_store_si128(reinterpret_cast<__m128i*>(q0), round_up_from_zero(_mm_div_ps(_mm_mul_ps(a, to7), of8)));
    _mm_store_si128(reinterpret_cast<__m128i*>(q1), round_up_from_zero(_mm_div_ps(_mm_mul_ps(b, to7), of8)));
    int level[4][3];
    for (int ch = 0; ch < 3; ++ch) {
        c.q0[ch] = (std::min)(q0[ch], 127);
        c.q1[ch] = (std::min)(q1[ch], 127);
        const int e0 = widen7(c.q0[ch]), e1 = widen7(c.q1[ch]);
        for (int k = 0; k < 4; ++k) level[k][ch] = interpolate(e0, e1, weights2[static_cast<std::size_t>(k)]);
    }
    c.error = 0;
    const __m128i zero = _mm_setzero_si128();
    for (int h = 0; h < 2; ++h) {
        __m128i best0 = zero, best1 = zero, chosen = zero;
        for (int k = 0; k < 4; ++k) {
            const __m128i r = _mm_sub_epi16(block.channel[0][h], _mm_set1_epi16(static_cast<short>(level[k][0])));
            const __m128i g = _mm_sub_epi16(block.channel[1][h], _mm_set1_epi16(static_cast<short>(level[k][1])));
            const __m128i bl = _mm_sub_epi16(block.channel[2][h], _mm_set1_epi16(static_cast<short>(level[k][2])));
            const __m128i rg0 = _mm_unpacklo_epi16(r, g), rg1 = _mm_unpackhi_epi16(r, g);
            const __m128i b0 = _mm_unpacklo_epi16(bl, zero), b1 = _mm_unpackhi_epi16(bl, zero);
            const __m128i e0 = _mm_add_epi32(_mm_madd_epi16(rg0, rg0), _mm_madd_epi16(b0, b0));
            const __m128i e1 = _mm_add_epi32(_mm_madd_epi16(rg1, rg1), _mm_madd_epi16(b1, b1));
            if (k == 0) {
                best0 = e0;
                best1 = e1;
                continue;
            }
            const __m128i nearer0 = _mm_cmplt_epi32(e0, best0), nearer1 = _mm_cmplt_epi32(e1, best1);
            best0 = choose(nearer0, e0, best0);
            best1 = choose(nearer1, e1, best1);
            chosen = choose(_mm_packs_epi32(nearer0, nearer1), _mm_set1_epi16(static_cast<short>(k)), chosen);
        }
        c.index[h] = chosen;
        c.error += weighted_sum(best0, weights.of[h * 2]) + weighted_sum(best1, weights.of[h * 2 + 1]);
    }
    return c;
}

// Mode 5 of a block (encode_mode5) where it comes nearer than `six`
// (block_error of the mode 6 one): into `out`, true.
bool put_mode5_if_nearer(const Block& block, const std::int64_t six, const AlphaWeights& weights, std::uint8_t* out) {
    // The alpha first: alone further than mode 6 is, no colour helps.
    int a0, a1;
    range_of(block.channel[3], a0, a1);
    __m128i alpha_index[2];
    std::int64_t alpha_error;
    {
        __m128i total = _mm_setzero_si128();
        for (int h = 0; h < 2; ++h) {
            const auto away = [&](const int k) {
                const __m128i level = _mm_set1_epi16(static_cast<short>(interpolate(a0, a1, weights2[static_cast<std::size_t>(k)])));
                return _mm_max_epi16(_mm_sub_epi16(block.channel[3][h], level), _mm_sub_epi16(level, block.channel[3][h]));
            };
            __m128i best = away(0), chosen = _mm_setzero_si128();
            for (int k = 1; k < 4; ++k) {
                const __m128i other = away(k), nearer = _mm_cmplt_epi16(other, best);
                best = _mm_min_epi16(best, other);
                chosen = choose(nearer, _mm_set1_epi16(static_cast<short>(k)), chosen);
            }
            alpha_index[h] = chosen;
            total = _mm_add_epi32(total, _mm_madd_epi16(best, best));
        }
        alpha_error = std::int64_t{526} * sum_of(total);
    }
    if (alpha_error >= six) return false;
    // The colour's line through the texels, each by how opaque it is.
    alignas(16) float texel[16][4];
    alignas(16) float w8[16];
    for (int four = 0; four < 4; ++four) {
        __m128 p[4] = {floats_of(block.channel[0], four), floats_of(block.channel[1], four), floats_of(block.channel[2], four), _mm_setzero_ps()};
        _MM_TRANSPOSE4_PS(p[0], p[1], p[2], p[3]);
        for (int i = 0; i < 4; ++i) _mm_store_ps(texel[four * 4 + i], p[i]);
        _mm_store_ps(w8 + four * 4, _mm_cvtepi32_ps(weights.of[four]));
    }
    __m128 total = _mm_setzero_ps(), mean = _mm_setzero_ps();
    for (int i = 0; i < 16; ++i) {
        const __m128 w = _mm_set1_ps(w8[i]);
        total = _mm_add_ps(total, w);
        mean = _mm_add_ps(mean, _mm_mul_ps(w, _mm_load_ps(texel[i])));
    }
    mean = _mm_div_ps(mean, total);
    __m128 cov[3] = {_mm_setzero_ps(), _mm_setzero_ps(), _mm_setzero_ps()};
    for (int i = 0; i < 16; ++i) {
        const __m128 d = _mm_sub_ps(_mm_load_ps(texel[i]), mean), wd = _mm_mul_ps(_mm_set1_ps(w8[i]), d);
        cov[0] = _mm_add_ps(cov[0], _mm_mul_ps(_mm_shuffle_ps(wd, wd, _MM_SHUFFLE(0, 0, 0, 0)), d));
        cov[1] = _mm_add_ps(cov[1], _mm_mul_ps(_mm_shuffle_ps(wd, wd, _MM_SHUFFLE(1, 1, 1, 1)), d));
        cov[2] = _mm_add_ps(cov[2], _mm_mul_ps(_mm_shuffle_ps(wd, wd, _MM_SHUFFLE(2, 2, 2, 2)), d));
    }
    __m128 column[4] = {cov[0], cov[1], cov[2], _mm_setzero_ps()};
    _MM_TRANSPOSE4_PS(column[0], column[1], column[2], column[3]);
    int low[3], high[3];
    for (int ch = 0; ch < 3; ++ch) range_of(block.channel[ch], low[ch], high[ch]);
    __m128 axis = _mm_setr_ps(static_cast<float>(high[0] - low[0]), static_cast<float>(high[1] - low[1]), static_cast<float>(high[2] - low[2]), 0.0f);
    const auto length_of = [](const __m128 v) {
        const __m128 s = _mm_mul_ps(v, v);
        const __m128 xy = _mm_add_ss(s, _mm_shuffle_ps(s, s, _MM_SHUFFLE(1, 1, 1, 1)));
        return _mm_cvtss_f32(_mm_sqrt_ss(_mm_add_ss(xy, _mm_movehl_ps(s, s))));
    };
    for (int it = 0; it < 8; ++it) {
        __m128 next = _mm_mul_ps(column[0], _mm_shuffle_ps(axis, axis, _MM_SHUFFLE(0, 0, 0, 0)));
        next = _mm_add_ps(next, _mm_mul_ps(column[1], _mm_shuffle_ps(axis, axis, _MM_SHUFFLE(1, 1, 1, 1))));
        next = _mm_add_ps(next, _mm_mul_ps(column[2], _mm_shuffle_ps(axis, axis, _MM_SHUFFLE(2, 2, 2, 2))));
        const float length = length_of(next);
        if (length < 1e-6f) break;
        const __m128 turned = _mm_div_ps(next, _mm_set1_ps(length));
        const bool same = (_mm_movemask_ps(_mm_cmpeq_ps(turned, axis)) & 7) == 7;
        axis = turned;
        if (same) break;
    }
    float length = length_of(axis);
    if (length < 1e-6f) {
        axis = _mm_setr_ps(0.57735f, 0.57735f, 0.57735f, 0.0f);
        length = 1.0f;
    }
    axis = _mm_div_ps(axis, _mm_set1_ps(length));
    // The line's ends over the texels that show (alpha 16 and up; all if none).
    alignas(16) float mean3[4], axis3[4];
    _mm_store_ps(mean3, mean);
    _mm_store_ps(axis3, axis);
    __m128 least = _mm_set1_ps(1e9f), most = _mm_set1_ps(-1e9f);
    const __m128 shows = a1 >= 16 ? _mm_set1_ps(24.0f) : _mm_setzero_ps(); // alpha + 8
    for (int four = 0; four < 4; ++four) {
        __m128 t = _mm_setzero_ps();
        for (int ch = 0; ch < 3; ++ch)
            t = _mm_add_ps(t, _mm_mul_ps(_mm_sub_ps(floats_of(block.channel[ch], four), _mm_set1_ps(mean3[ch])), _mm_set1_ps(axis3[ch])));
        const __m128 counts = _mm_cmpge_ps(_mm_load_ps(w8 + four * 4), shows);
        least = _mm_min_ps(least, choose(counts, t, least));
        most = _mm_max_ps(most, choose(counts, t, most));
    }
    least = _mm_min_ps(least, _mm_movehl_ps(least, least));
    most = _mm_max_ps(most, _mm_movehl_ps(most, most));
    least = _mm_min_ps(least, _mm_shuffle_ps(least, least, _MM_SHUFFLE(1, 1, 1, 1)));
    most = _mm_max_ps(most, _mm_shuffle_ps(most, most, _MM_SHUFFLE(1, 1, 1, 1)));
    least = _mm_shuffle_ps(least, least, 0);
    most = _mm_shuffle_ps(most, most, 0);
    Mode5Colour best = fit_mode5(block, weights, clamp_byte(_mm_add_ps(mean, _mm_mul_ps(least, axis))), clamp_byte(_mm_add_ps(mean, _mm_mul_ps(most, axis))));
    // The two colours refitted (weighted least squares) to the levels taken.
    for (int pass = 0; pass < 2 && best.error > 0; ++pass) {
        alignas(16) std::int16_t index[16];
        _mm_store_si128(reinterpret_cast<__m128i*>(index), best.index[0]);
        _mm_store_si128(reinterpret_cast<__m128i*>(index + 8), best.index[1]);
        float aa = 0.0f, ab = 0.0f, bb = 0.0f;
        __m128 ax = _mm_setzero_ps(), bx = _mm_setzero_ps();
        for (int i = 0; i < 16; ++i) {
            const float w = static_cast<float>(weights2[static_cast<std::size_t>(index[i])]) / 64.0f;
            const float u = 1.0f - w;
            aa += w8[i] * u * u;
            ab += w8[i] * u * w;
            bb += w8[i] * w * w;
            ax = _mm_add_ps(ax, _mm_mul_ps(_mm_set1_ps(w8[i] * u), _mm_load_ps(texel[i])));
            bx = _mm_add_ps(bx, _mm_mul_ps(_mm_set1_ps(w8[i] * w), _mm_load_ps(texel[i])));
        }
        const float det = aa * bb - ab * ab;
        if (std::abs(det) < 1e-3f) break;
        const __m128 over = _mm_set1_ps(det), mixed = _mm_set1_ps(ab);
        const __m128 na = _mm_div_ps(_mm_sub_ps(_mm_mul_ps(ax, _mm_set1_ps(bb)), _mm_mul_ps(bx, mixed)), over);
        const __m128 nb = _mm_div_ps(_mm_sub_ps(_mm_mul_ps(bx, _mm_set1_ps(aa)), _mm_mul_ps(ax, mixed)), over);
        const auto trial = fit_mode5(block, weights, clamp_byte(na), clamp_byte(nb));
        if (trial.error >= best.error) break;
        best = trial;
    }
    if (best.error + alpha_error >= six) return false;
    // Each first index has no top bit: below 2, the ends swapped else.
    const __m128i three = _mm_set1_epi16(3);
    if (_mm_extract_epi16(best.index[0], 0) >= 2) {
        std::swap(best.q0, best.q1);
        for (auto& i : best.index) i = _mm_sub_epi16(three, i);
    }
    if (_mm_extract_epi16(alpha_index[0], 0) >= 2) {
        std::swap(a0, a1);
        for (auto& i : alpha_index) i = _mm_sub_epi16(three, i);
    }
    Bits bits;
    bits.put(1u << 5, 6); // mode 5
    bits.put(0, 2);       // no rotation
    for (int ch = 0; ch < 3; ++ch) {
        bits.put(static_cast<std::uint32_t>(best.q0[ch]), 7);
        bits.put(static_cast<std::uint32_t>(best.q1[ch]), 7);
    }
    bits.put(static_cast<std::uint32_t>(a0), 8);
    bits.put(static_cast<std::uint32_t>(a1), 8);
    const __m128i* const lists[2] = {best.index, alpha_index};
    for (const auto* list : lists) {
        alignas(16) std::int16_t index[16];
        _mm_store_si128(reinterpret_cast<__m128i*>(index), list[0]);
        _mm_store_si128(reinterpret_cast<__m128i*>(index + 8), list[1]);
        bits.put(static_cast<std::uint32_t>(index[0]), 1);
        for (int i = 1; i < 16; ++i) bits.put(static_cast<std::uint32_t>(index[i]), 2);
    }
    std::memcpy(out, bits.bytes.data(), 16);
    return true;
}

// A row of blocks: `texels` gives block n's four rows of texels.
template <class TexelsOf>
void encode_bc7_row(const std::uint32_t blocks, const TexelsOf& texels, std::uint8_t* out) {
    Block four[4];
    Axes axes;
    float mean[4][4];
    std::uint32_t at[4];
    int waiting = 0;
    const auto finish = [&] {
        for (int n = waiting; n < 4; ++n) { // lanes left over: nothing in them
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) axes.cov[r][c][n] = 0.0f;
                axes.axis[r][n] = 0.0f;
            }
        }
        find_axes(axes);
        for (int n = 0; n < waiting; ++n) {
            const float axis[4] = {axes.axis[0][n], axes.axis[1][n], axes.axis[2][n], axes.axis[3][n]};
            Mode6 best;
            fit_mode6(four[n], mean[n], axis, best);
            auto* block = out + static_cast<std::size_t>(at[n]) * 16;
            if (four[n].alpha_varies) {
                const auto weights = alpha_weights(four[n]);
                if (put_mode5_if_nearer(four[n], mode6_error(four[n], weights, best), weights, block)) continue;
            }
            put_mode6(best, block);
        }
        waiting = 0;
    };
    // A block of the same texels as the one before it (a texture's empty
    // parts) is that one's.
    std::vector<std::uint32_t> repeats;
    __m128i rows[4], before[4]{};
    for (std::uint32_t n = 0; n < blocks; ++n) {
        texels(n, rows);
        if (n > 0) {
            __m128i same = _mm_cmpeq_epi8(rows[0], before[0]);
            for (int y = 1; y < 4; ++y) same = _mm_and_si128(same, _mm_cmpeq_epi8(rows[y], before[y]));
            if (_mm_movemask_epi8(same) == 0xFFFF) {
                repeats.push_back(n);
                continue;
            }
        }
        for (int y = 0; y < 4; ++y) before[y] = rows[y];
        auto& block = four[waiting];
        load_block(rows, block);
        float cov[4][4];
        for (int ch = 0; ch < 4; ++ch) {
            mean[waiting][ch] = static_cast<float>(block.sum[ch]) / 16.0f;
            int low, high;
            range_of(block.channel[ch], low, high);
            axes.axis[ch][waiting] = static_cast<float>(high - low);
        }
        covariance_of(block, mean[waiting], cov);
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) axes.cov[r][c][waiting] = cov[r][c];
        at[waiting] = n;
        if (++waiting == 4) finish();
    }
    if (waiting > 0) finish();
    for (const auto n : repeats) std::memcpy(out + static_cast<std::size_t>(n) * 16, out + (static_cast<std::size_t>(n) - 1) * 16, 16);
}

#endif // OPENRTS_BC7_SSE2

// ---- BC4, BC1's colour, BC2 / BC3 ---------------------------------------

// One channel's 8 bits between its least and most in 8 levels.
void encode_bc4(const int* value, std::uint8_t* out) {
    int lo = 255, hi = 0;
    for (int i = 0; i < 16; ++i) {
        lo = (std::min)(lo, value[i]);
        hi = (std::max)(hi, value[i]);
    }
    out[0] = static_cast<std::uint8_t>(hi);
    out[1] = static_cast<std::uint8_t>(lo);
    std::uint64_t bits = 0;
    if (hi > lo) {
        int pal[8];
        pal[0] = hi;
        pal[1] = lo;
        for (int k = 2; k < 8; ++k) pal[k] = ((8 - k) * hi + (k - 1) * lo + 3) / 7;
        for (int i = 0; i < 16; ++i) {
            int chosen = 0;
            for (int k = 1; k < 8; ++k)
                if (std::abs(value[i] - pal[k]) < std::abs(value[i] - pal[chosen])) chosen = k;
            bits |= static_cast<std::uint64_t>(chosen) << (3 * i);
        }
    }
    for (int b = 0; b < 6; ++b) out[2 + b] = static_cast<std::uint8_t>(bits >> (8 * b));
}

// BC1's colour block of the texels (alpha left out: four levels; with
// `punch_through` a texel under 128 the transparent entry).
void encode_colour(const Texels& px, const bool punch_through, std::uint8_t* out) {
    std::uint8_t tile[16][4];
    for (int i = 0; i < 16; ++i)
        for (int ch = 0; ch < 4; ++ch) tile[i][ch] = static_cast<std::uint8_t>(punch_through || ch < 3 ? px[i][ch] : 255);
    const auto block = encode_dxt1_block(tile, punch_through);
    std::memcpy(out, block.data(), 8);
}

// An image's rows of 4 x 4 blocks, `bytes` a block, each row by
// `encode(row, its blocks)`, on `threads`.
template <class Encode>
std::vector<std::uint8_t> encode_rows(const std::uint32_t width, const std::uint32_t height, const std::uint8_t* rgba, unsigned threads,
                                      const std::size_t bytes, const Encode& encode) {
    const std::uint32_t bx = (width + 3) / 4, by = (height + 3) / 4;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(bx) * by * bytes);
    if (width == 0 || height == 0 || !rgba) return out;
    // 0: as many as the loading threads' budget has free beside this job
    // (core::LoadHelpers; the machine's under OPENRTS_LOAD_THREADS=legacy).
    // A thread for every 1024 blocks at most: a small level is encoded
    // sooner than another thread starts.
    const auto worth = static_cast<std::uint32_t>((std::min<std::size_t>)(static_cast<std::size_t>(bx) * by / 1024 + 1, by));
    const core::LoadHelpers helpers((std::min)(threads != 0 ? threads : worth, worth));
    threads = (std::min)(helpers.threads(), worth);
    std::atomic<std::uint32_t> next{0};
    const auto work = [&] {
        for (std::uint32_t row = next++; row < by; row = next++) encode(row, &out[static_cast<std::size_t>(row) * bx * bytes]);
    };
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads; ++t) pool.emplace_back(work);
    work();
    for (auto& t : pool) t.join();
    return out;
}

// The same, a block's texels by `encode` into its bytes.
template <class Encode>
std::vector<std::uint8_t> encode_each(const std::uint32_t width, const std::uint32_t height, const std::uint8_t* rgba, const unsigned threads,
                                      const std::size_t bytes, const Encode& encode) {
    return encode_rows(width, height, rgba, threads, bytes, [&](const std::uint32_t row, std::uint8_t* out) {
        for (std::uint32_t col = 0; col < (width + 3) / 4; ++col) {
            Texels px{};
            for (std::uint32_t i = 0; i < 16; ++i) {
                const auto x = (std::min)(col * 4 + i % 4, width - 1);
                const auto y = (std::min)(row * 4 + i / 4, height - 1);
                const auto* p = rgba + (static_cast<std::size_t>(y) * width + x) * 4;
                for (int ch = 0; ch < 4; ++ch) px[i][static_cast<std::size_t>(ch)] = p[ch];
            }
            encode(px, out + col * bytes);
        }
    });
}

} // namespace

std::string_view block_format_name(const BlockFormat format) noexcept {
    switch (format) {
    case BlockFormat::bc1: return "BC1 (DXT1)";
    case BlockFormat::bc2: return "BC2 (DXT3)";
    case BlockFormat::bc3: return "BC3 (DXT5)";
    case BlockFormat::bc4: return "BC4";
    case BlockFormat::bc5: return "BC5";
    case BlockFormat::bc7: return "BC7";
    }
    return "?";
}

int bc7_mode(const std::uint8_t* block) noexcept {
    int mode = 0;
    while (mode < 8 && !(block[0] & (1u << mode))) ++mode;
    return mode;
}

int bc7_part(const int parts, const int partition, const int texel) noexcept {
    if (parts == 2) return (partitions2[static_cast<std::size_t>(partition & 63)] >> texel) & 1;
    if (parts == 3) return partitions3[static_cast<std::size_t>(partition & 63)][texel] - '0';
    return 0;
}

bool bc7_anchor(const int parts, const int partition, const int texel) noexcept {
    if (texel == 0) return true;
    const auto p = static_cast<std::size_t>(partition & 63);
    if (parts == 2) return texel == anchors2[p];
    if (parts == 3) return texel == anchors3a[p] || texel == anchors3b[p];
    return false;
}

void decode_block(const BlockFormat format, const std::uint8_t* block, std::uint8_t* rgba) {
    switch (format) {
    case BlockFormat::bc1: decode_colour(block, false, rgba); return;
    case BlockFormat::bc2:
        decode_colour(block + 8, true, rgba);
        for (int i = 0; i < 16; ++i) {
            const int a = (block[i / 2] >> ((i & 1) * 4)) & 15;
            rgba[i * 4 + 3] = static_cast<std::uint8_t>(a * 17);
        }
        return;
    case BlockFormat::bc3:
        decode_colour(block + 8, true, rgba);
        decode_bc4(block, rgba, 3);
        return;
    case BlockFormat::bc4:
        for (int i = 0; i < 16; ++i) {
            rgba[i * 4 + 1] = rgba[i * 4 + 2] = 0;
            rgba[i * 4 + 3] = 255;
        }
        decode_bc4(block, rgba, 0);
        return;
    case BlockFormat::bc5:
        for (int i = 0; i < 16; ++i) {
            rgba[i * 4 + 2] = 0;
            rgba[i * 4 + 3] = 255;
        }
        decode_bc4(block, rgba, 0);
        decode_bc4(block + 8, rgba, 1);
        return;
    case BlockFormat::bc7: decode_bc7(block, rgba); return;
    }
}

std::vector<std::uint8_t> decode_blocks(const BlockFormat format, const std::uint32_t width, const std::uint32_t height,
                                        const std::uint8_t* blocks, const std::size_t size) {
    if (width == 0 || height == 0 || !blocks || size != level_block_bytes(format, width, height)) return {};
    std::vector<std::uint8_t> out(static_cast<std::size_t>(width) * height * 4);
    const std::uint32_t bx = (width + 3) / 4, by = (height + 3) / 4;
    const auto bytes = block_bytes(format);
    std::uint8_t texels[64];
    for (std::uint32_t row = 0; row < by; ++row) {
        for (std::uint32_t col = 0; col < bx; ++col) {
            decode_block(format, blocks + (static_cast<std::size_t>(row) * bx + col) * bytes, texels);
            for (std::uint32_t i = 0; i < 16; ++i) {
                const auto x = col * 4 + i % 4, y = row * 4 + i / 4;
                if (x >= width || y >= height) continue;
                std::memcpy(&out[(static_cast<std::size_t>(y) * width + x) * 4], &texels[i * 4], 4);
            }
        }
    }
    return out;
}

std::vector<std::uint8_t> encode_bc7_plain(const std::uint32_t width, const std::uint32_t height, const std::uint8_t* rgba, const unsigned threads) {
    return encode_each(width, height, rgba, threads, 16, [](const Texels& px, std::uint8_t* out) {
        const auto block = encode_bc7_block(px);
        std::memcpy(out, block.data(), 16);
    });
}

std::vector<std::uint8_t> encode_blocks(const BlockFormat format, const std::uint32_t width, const std::uint32_t height, const std::uint8_t* rgba,
                                        const unsigned threads) {
    const auto bytes = block_bytes(format);
    switch (format) {
    case BlockFormat::bc1:
        return encode_each(width, height, rgba, threads, bytes, [](const Texels& px, std::uint8_t* out) {
            bool clear = false;
            for (const auto& p : px) clear |= p[3] < 128;
            encode_colour(px, clear, out);
        });
    case BlockFormat::bc2:
        return encode_each(width, height, rgba, threads, bytes, [](const Texels& px, std::uint8_t* out) {
            std::memset(out, 0, 8);
            for (int i = 0; i < 16; ++i) {
                const int a = (px[i][3] * 15 + 127) / 255;
                out[i / 2] = static_cast<std::uint8_t>(out[i / 2] | (a << ((i & 1) * 4)));
            }
            encode_colour(px, false, out + 8);
        });
    case BlockFormat::bc3:
        return encode_each(width, height, rgba, threads, bytes, [](const Texels& px, std::uint8_t* out) {
            int alpha[16];
            for (int i = 0; i < 16; ++i) alpha[i] = px[i][3];
            encode_bc4(alpha, out);
            encode_colour(px, false, out + 8);
        });
    case BlockFormat::bc4:
        return encode_each(width, height, rgba, threads, bytes, [](const Texels& px, std::uint8_t* out) {
            int value[16];
            for (int i = 0; i < 16; ++i) value[i] = px[i][0];
            encode_bc4(value, out);
        });
    case BlockFormat::bc5:
        return encode_each(width, height, rgba, threads, bytes, [](const Texels& px, std::uint8_t* out) {
            int value[16];
            for (int ch = 0; ch < 2; ++ch) {
                for (int i = 0; i < 16; ++i) value[i] = px[i][static_cast<std::size_t>(ch)];
                encode_bc4(value, out + 8 * ch);
            }
        });
    case BlockFormat::bc7:
#ifdef OPENRTS_BC7_SSE2
        return encode_rows(width, height, rgba, threads, bytes, [&](const std::uint32_t row, std::uint8_t* out) {
            encode_bc7_row((width + 3) / 4, [&](const std::uint32_t col, __m128i* rows) {
                for (std::uint32_t y = 0; y < 4; ++y) {
                    const auto* line = rgba + static_cast<std::size_t>((std::min)(row * 4 + y, height - 1)) * width * 4;
                    if (col * 4 + 4 <= width) {
                        rows[y] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(line + static_cast<std::size_t>(col) * 16));
                        continue;
                    }
                    std::uint8_t texels[16];
                    for (std::uint32_t x = 0; x < 4; ++x)
                        std::memcpy(texels + x * 4, line + static_cast<std::size_t>((std::min)(col * 4 + x, width - 1)) * 4, 4);
                    rows[y] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(texels));
                }
            }, out);
        });
#else
        return encode_bc7_plain(width, height, rgba, threads);
#endif
    }
    return {};
}

} // namespace openrts::formats
