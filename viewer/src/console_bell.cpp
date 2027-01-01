// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "console_bell.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace openrts::viewer {
namespace {

constexpr std::uint32_t bell_rate = 44100;
constexpr double pi = 3.14159265358979323846;

// An electric bell's rings, each of `ringing` s of strikes begun every
// `every` s, the gong dying away after the last one; `pitch` of the small gong's.
std::shared_ptr<const audio::AudioClip> make_bell(const std::uint32_t seed, const double pitch, const int rings, const double ringing, const double every,
                                                  const double dying) {
    // The gong's modes (a small steel bell's, not tuned: inharmonic), each a
    // two-pole resonator struck by the hammer: its frequency, loudness and
    // how long it rings (s, to 1/e).
    struct Mode {
        double hz, gain, decay;
        double y1 = 0.0, y2 = 0.0;
    };
    std::array<Mode, 4> modes{{{1460.0, 1.0, 0.35}, {3110.0, 0.55, 0.20}, {4950.0, 0.35, 0.12}, {7240.0, 0.20, 0.07}}};
    for (auto& m : modes) m.hz *= pitch;
    const double length = (rings - 1) * every + ringing + dying;
    constexpr double strike = 1.0 / 22.0;
    const auto n = static_cast<std::size_t>(length * bell_rate);
    std::vector<float> out(n, 0.0f);
    std::uint32_t state = seed * 2654435761u + 7u;
    const auto noise = [&] {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) / static_cast<float>(1u << 24) * 2.0f - 1.0f;
    };
    // The strikes, a little uneven as an armature's.
    std::vector<std::size_t> strikes;
    for (int ring = 0; ring < rings; ++ring)
        for (double t = 0.0; t < ringing;) {
            strikes.push_back(static_cast<std::size_t>((ring * every + t) * bell_rate));
            t += strike * (1.0 + 0.06 * noise());
        }
    std::size_t next = 0;
    std::size_t since = n; // samples since the last strike
    for (std::size_t i = 0; i < n; ++i) {
        if (next < strikes.size() && strikes[next] == i) {
            ++next;
            since = 0;
        }
        // The hammer's blow: a millisecond of noise into the modes; its
        // click itself, quieter.
        const float blow = since < 44 ? noise() * (1.0f - static_cast<float>(since) / 44.0f) : 0.0f;
        float sample = blow * 0.15f;
        for (auto& m : modes) {
            const double r = std::exp(-1.0 / (m.decay * bell_rate));
            const double w = 2.0 * pi * m.hz / bell_rate;
            const double y = 2.0 * r * std::cos(w) * m.y1 - r * r * m.y2 + blow * m.gain;
            m.y2 = m.y1;
            m.y1 = y;
            sample += static_cast<float>(y) * 0.05f;
        }
        ++since;
        out[i] = sample;
    }
    // The end faded in 20 ms (no click as the clip stops).
    const auto fade = static_cast<std::size_t>(0.02 * bell_rate);
    for (std::size_t i = 0; i < fade && i < n; ++i) out[n - 1 - i] *= static_cast<float>(i) / static_cast<float>(fade);
    float peak = 1e-6f;
    for (const float s : out) peak = (std::max)(peak, std::abs(s));
    for (float& s : out) s = s / peak * 0.8f;
    auto clip = std::make_shared<audio::AudioClip>();
    clip->channels = 1;
    clip->sample_rate = bell_rate;
    clip->frames = out.size();
    clip->samples = std::move(out);
    return clip;
}

} // namespace

// Half a second of strikes (testers: a bell of 0.5 s).
std::shared_ptr<const audio::AudioClip> make_approach_bell(const std::uint32_t seed) {
    return make_bell(seed, 1.0, 1, 0.5, 0.5, 0.12);
}

std::shared_ptr<const audio::AudioClip> make_home_bell(const std::uint32_t seed) {
    return make_bell(seed, 0.62, 3, 0.2, 0.42, 0.2);
}

} // namespace openrts::viewer
