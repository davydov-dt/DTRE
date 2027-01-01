// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/audio/speaker_filter.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace openrts::audio {
namespace {

constexpr double pi = 3.14159265358979323846;

// A second-order section (the usual audio-EQ formulas), transposed direct
// form II.
struct Biquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;
    double run(const double x) {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

Biquad normalised(const double b0, const double b1, const double b2, const double a0, const double a1, const double a2) {
    Biquad q;
    q.b0 = b0 / a0;
    q.b1 = b1 / a0;
    q.b2 = b2 / a0;
    q.a1 = a1 / a0;
    q.a2 = a2 / a0;
    return q;
}

Biquad high_pass(const double rate, const double hz, const double q) {
    const double w = 2.0 * pi * hz / rate, c = std::cos(w), alpha = std::sin(w) / (2.0 * q);
    return normalised((1.0 + c) / 2.0, -(1.0 + c), (1.0 + c) / 2.0, 1.0 + alpha, -2.0 * c, 1.0 - alpha);
}

Biquad low_pass(const double rate, const double hz, const double q) {
    const double w = 2.0 * pi * hz / rate, c = std::cos(w), alpha = std::sin(w) / (2.0 * q);
    return normalised((1.0 - c) / 2.0, 1.0 - c, (1.0 - c) / 2.0, 1.0 + alpha, -2.0 * c, 1.0 - alpha);
}

Biquad peak(const double rate, const double hz, const double q, const double db) {
    const double a = std::pow(10.0, db / 40.0), w = 2.0 * pi * hz / rate, c = std::cos(w), alpha = std::sin(w) / (2.0 * q);
    return normalised(1.0 + alpha * a, -2.0 * c, 1.0 - alpha * a, 1.0 + alpha / a, -2.0 * c, 1.0 - alpha / a);
}

struct Random {
    std::uint32_t state;
    std::uint32_t next() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    double unit() { return static_cast<double>(next() >> 8) * (1.0 / 16777216.0); } // [0, 1)
    double signed_unit() { return unit() * 2.0 - 1.0; }
};

struct Params {
    double pre_cut;                  // Hz: the rumble cut before the amplifier
    double low_cut;                  // Hz: the cone's lowest
    double high_cut;                 // Hz: its highest
    double honk_hz, honk_q, honk_db; // the cone's resonance
    double drive;                    // into the amplifier's clipping
    double bias;                     // its asymmetry: one side clips first (the "farting")
    double hum;                      // the mains hum, of full scale
    double hiss;                     // the amplifier's hiss
    double rattle;                   // the cone rattling on the loud parts
    double drops_per_second;         // a loose contact
    // A cheap weak amplifier (2026-12-21, testers: "a cheap weak amplifier
    // punching through, as if it had no ground"):
    double sag;   // its supply sagging on the loud parts: the rails come down by so much (0 = a strong one)
    double punch; // punching through: crackling while a peak is cut at its rail
    double buzz;  // no ground: the mains buzz out of the cone, of the voice's rms, louder as it draws
};

Params params_of(const SpeakerWear wear) {
    // Worn out: a harder overload all along (cut flat, the cone past its
    // travel) was tried 2026-12-21 and found too much by testers; the voice
    // stays as then, only the loud parts punch through.
    if (wear == SpeakerWear::broken)
        return {200.0, 520.0, 2600.0, 1150.0, 2.2, 9.0, 7.0, 0.35, 0.010, 0.012, 0.45, 0.6, 0.4, 1.0, 0.12};
    return {150.0, 360.0, 3400.0, 1700.0, 1.2, 5.0, 2.6, 0.12, 0.003, 0.004, 0.0, 0.0, 0.0, 0.0, 0.0};
}

} // namespace

std::shared_ptr<const AudioClip> speaker_filter(const AudioClip& clip, const SpeakerWear wear, const std::uint32_t seed) {
    if (wear == SpeakerWear::clean || clip.frames == 0 || clip.channels == 0 || clip.sample_rate == 0) return nullptr;
    const auto frames = static_cast<std::size_t>(clip.frames);
    const std::size_t channels = clip.channels;
    if (clip.samples.size() < frames * channels) return nullptr;
    const auto p = params_of(wear);
    const double rate = clip.sample_rate;
    const double top = rate * 0.45; // the filters kept under the file's own top (an 8 kHz voice)

    // Mono, and the file's own level.
    std::vector<double> voice(frames);
    double sum_in = 0.0;
    for (std::size_t f = 0; f < frames; ++f) {
        double s = 0.0;
        for (std::size_t c = 0; c < channels; ++c) s += clip.samples[f * channels + c];
        voice[f] = s / static_cast<double>(channels);
        sum_in += voice[f] * voice[f];
    }
    const double rms_in = std::sqrt(sum_in / static_cast<double>(frames));

    Biquad pre = high_pass(rate, (std::min)(p.pre_cut, top * 0.5), 0.707);
    const Biquad cone_low = high_pass(rate, (std::min)(p.low_cut, top * 0.6), 0.707);
    const Biquad cone_honk = peak(rate, (std::min)(p.honk_hz, top * 0.8), p.honk_q, p.honk_db);
    const Biquad cone_high = low_pass(rate, (std::min)(p.high_cut, top), 0.707);
    Biquad low1 = cone_low, low2 = cone_low, honk = cone_honk, high1 = cone_high, high2 = cone_high;
    Random random{seed | 1u};

    // The voice's envelope (the rattle follows it) and the drop-outs' gate.
    double envelope = 0.0;
    const double attack = 1.0 - std::exp(-1.0 / (0.005 * rate)), release = 1.0 - std::exp(-1.0 / (0.08 * rate));
    // The weak amplifier: how loud this file's loud parts are (its envelope's
    // 95th percentile over the voiced frames), so its supply sags on the
    // loudest parts of any file; the sag (0..1) per frame for the buzz.
    double loud = 1.0;
    if (p.sag > 0.0) {
        Biquad scan = pre;
        std::vector<double> levels(frames);
        double e = 0.0, highest = 0.0;
        for (std::size_t f = 0; f < frames; ++f) {
            const double level = std::abs(scan.run(voice[f]));
            e += (level - e) * (level > e ? attack : release);
            levels[f] = e;
            highest = (std::max)(highest, e);
        }
        std::vector<double> voiced;
        for (const double l : levels)
            if (l > highest * 0.1) voiced.push_back(l);
        if (!voiced.empty()) {
            const auto at = voiced.begin() + static_cast<std::ptrdiff_t>(voiced.size() * 95 / 100);
            std::nth_element(voiced.begin(), at, voiced.end());
            loud = (std::max)(*at, 1e-6);
        }
    }
    std::vector<double> sagged(frames, 0.0);
    double sag = 0.0, punched = 0.0;
    std::size_t next_crack = 0;
    const double sag_in = 1.0 - std::exp(-1.0 / (0.02 * rate)), sag_out = 1.0 - std::exp(-1.0 / (0.3 * rate));
    const double punch_fade = std::exp(-1.0 / (0.03 * rate));
    std::size_t drop_left = 0;
    double gate = 1.0;
    const double gate_step = 1.0 / (0.002 * rate); // 2 ms in and out

    std::vector<double> out(frames);
    for (std::size_t f = 0; f < frames; ++f) {
        const double t = static_cast<double>(f) / rate;
        const double x = pre.run(voice[f]);
        const double level = std::abs(x);
        envelope += (level - envelope) * (level > envelope ? attack : release);
        // The amplifier: driven, one side clipping first.
        double y = std::tanh(x * p.drive + p.bias) - std::tanh(p.bias);
        // A weak one: its supply sags on the loud parts and the rails come
        // down; a peak past them is cut flat and punches through, crackling.
        if (p.sag > 0.0) {
            const double want = std::clamp((envelope / loud - 0.5) / 0.7, 0.0, 1.0);
            sag += (want - sag) * (want > sag ? sag_in : sag_out);
            sagged[f] = sag;
            const double up = 0.62 * (1.0 - p.sag * sag), down = 1.15 * (1.0 - p.sag * sag);
            const double rail = y > 0.0 ? up : down;
            if (std::abs(y) > rail) {
                punched = (std::max)(punched, (std::abs(y) - rail) / rail);
                y = y > 0.0 ? up : -down;
            }
            punched *= punch_fade;
            if (punched > 0.02 && f >= next_crack) {
                y += random.signed_unit() * p.punch * (std::min)(punched, 1.0) * 0.8;
                next_crack = f + 1 + static_cast<std::size_t>((0.0008 + 0.004 * random.unit()) * rate);
            }
        }
        // The cone rattling on the loud parts: a buzz under the voice.
        if (p.rattle > 0.0 && envelope > 0.08) {
            const double buzz = std::fmod(t * 97.0, 1.0) < 0.5 ? 1.0 : -1.0;
            y += p.rattle * (envelope - 0.08) * 4.0 * buzz * (0.6 + 0.4 * random.unit());
        }
        // The cone: no lows, no highs, its honk.
        y = high2.run(high1.run(honk.run(low2.run(low1.run(y)))));
        // A loose contact: now and then the sound drops for 15-60 ms, crackling.
        if (p.drops_per_second > 0.0) {
            if (drop_left == 0 && random.unit() < p.drops_per_second / rate)
                drop_left = static_cast<std::size_t>((0.015 + 0.045 * random.unit()) * rate);
            const double want = drop_left > 0 ? 0.05 : 1.0;
            if (drop_left > 0) --drop_left;
            gate += std::clamp(want - gate, -gate_step, gate_step);
            if (gate < 0.98 && gate > 0.06 && random.unit() < 0.02) y += random.signed_unit() * 0.3;
            y *= gate;
        }
        out[f] = y;
    }
    // The level as the file's, then the hum and the hiss on top.
    double sum_out = 0.0;
    for (const double y : out) sum_out += y * y;
    const double rms_out = std::sqrt(sum_out / static_cast<double>(frames));
    // At most 4 times up: a file of rumble or hiss alone stays quiet.
    const double gain = rms_out > 1e-9 ? (std::min)(rms_in / rms_out, 4.0) : 0.0;
    Biquad hiss_shape = low_pass(rate, (std::min)(6000.0, top), 0.707);
    // No ground: the rectifier's 100 Hz spikes and a 50 Hz imbalance, out of
    // the cone (its band, so a buzz, not a low hum), louder as the amplifier
    // draws on the loud parts.
    std::vector<double> buzz;
    if (p.buzz > 0.0) {
        buzz.resize(frames);
        Biquad b_low1 = cone_low, b_low2 = cone_low, b_honk = cone_honk, b_high1 = cone_high, b_high2 = cone_high;
        double sum = 0.0;
        for (std::size_t f = 0; f < frames; ++f) {
            const double t = static_cast<double>(f) / rate;
            const double phase = std::fmod(t * 100.0, 1.0), off = (std::min)(phase, 1.0 - phase) / 0.03;
            const double raw = (std::exp(-off * off) - 0.053 + 0.35 * std::sin(2.0 * pi * 50.0 * t)) * (1.0 + 1.5 * sagged[f]);
            buzz[f] = b_high2.run(b_high1.run(b_honk.run(b_low2.run(b_low1.run(raw)))));
            sum += buzz[f] * buzz[f];
        }
        const double rms = std::sqrt(sum / static_cast<double>(frames));
        const double scale = rms > 1e-12 ? p.buzz * (std::max)(rms_in, 0.02) / rms : 0.0;
        for (double& b : buzz) b *= scale;
    }
    auto made = std::make_shared<AudioClip>();
    made->channels = 1;
    made->sample_rate = clip.sample_rate;
    made->frames = clip.frames;
    made->samples.resize(frames);
    for (std::size_t f = 0; f < frames; ++f) {
        const double t = static_cast<double>(f) / rate;
        const double hum =
            p.hum * (std::sin(2.0 * pi * 100.0 * t) + 0.6 * std::sin(2.0 * pi * 150.0 * t) + 0.4 * std::sin(2.0 * pi * 200.0 * t));
        const double hiss = p.hiss * hiss_shape.run(random.signed_unit());
        double y = out[f] * gain + hum + hiss + (buzz.empty() ? 0.0 : buzz[f]);
        // Peaks held under 0.95, softly.
        if (std::abs(y) > 0.8) y = (y > 0.0 ? 1.0 : -1.0) * (0.8 + 0.15 * std::tanh((std::abs(y) - 0.8) / 0.15));
        made->samples[f] = static_cast<float>(y);
    }
    return made;
}

} // namespace openrts::audio
