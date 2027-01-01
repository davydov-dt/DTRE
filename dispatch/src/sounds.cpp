// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A console's bells: when they ring and what they sound like (sounds.hpp).

#include <openrts/dispatch/sounds.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace openrts::dispatch {

namespace sg = signalling;

std::optional<ApproachBell> approach_bell(const sg::Infrastructure& in, const sg::State& st, const sg::StationId station) {
    if (station == sg::StationId::none) return std::nullopt;
    for (const auto id : in.at(station).signals) {
        const auto& g = in.at(id);
        if (g.kind != sg::SignalKind::entry) continue;
        for (const auto sec : g.approach)
            if (const auto* t = st.train_in(sec); t && t->dir == g.dir) return ApproachBell{id, t};
    }
    return std::nullopt;
}

ApproachWatch::Rings ApproachWatch::step(const sg::Infrastructure& in, const sg::State* st, const sg::StationId seat, const double now) {
    constexpr double forget_s = 5.0;
    if (seat != seat_) {
        seat_ = seat;
        coming_.clear();
        primed_ = false;
    }
    Rings rings;
    if (!st || seat == sg::StationId::none) return rings;
    for (const auto id : in.at(seat).signals) {
        const auto& g = in.at(id);
        if (g.kind != sg::SignalKind::entry) continue;
        for (const auto& t : st->trains) {
            if (t.dir != g.dir) continue;
            const bool on = std::any_of(t.sections.begin(), t.sections.end(),
                                        [&](const sg::SectionId sec) { return std::find(g.approach.begin(), g.approach.end(), sec) != g.approach.end(); });
            if (!on) continue;
            const bool home = std::find(t.sections.begin(), t.sections.end(), g.approach.front()) != t.sections.end();
            const auto known = std::find_if(coming_.begin(), coming_.end(), [&](const Coming& c) { return c.signal == id && c.train == t.id; });
            if (known != coming_.end()) {
                known->seen = now;
                if (home && !std::exchange(known->home, true)) rings.home = true;
            } else {
                coming_.push_back({id, t.id, now, home});
                if (primed_) (home ? rings.home : rings.approach) = true;
            }
        }
    }
    std::erase_if(coming_, [&](const Coming& c) { return now - c.seen > forget_s; });
    primed_ = true;
    return rings;
}

Bells calls_now(const sg::VoiceState& voice) {
    Bells b;
    b.dnc = voice.channel.incoming && !voice.channel.circular;
    b.circular = voice.channel.incoming && voice.channel.circular;
    for (const auto& n : voice.neighbours)
        if (n.incoming && n.call == sg::CallState::ringing) b.neighbour = true;
    return b;
}

namespace {

constexpr double pi = 3.14159265358979323846;

// A struck gong: partials of a small steel bell, each dying at its own rate.
struct Partial {
    double ratio, level, decay; // of the fundamental; 0..1; 1/s
};
constexpr Partial gong[] = {{1.0, 1.0, 9.0}, {2.0, 0.55, 12.0}, {2.76, 0.42, 16.0}, {5.4, 0.22, 26.0}, {8.93, 0.10, 40.0}};

void strike(std::vector<float>& out, const std::uint32_t rate, const double at_s, const double hz, const double level) {
    const auto first = static_cast<std::size_t>(at_s * rate);
    const auto count = static_cast<std::size_t>(0.6 * rate);
    for (std::size_t i = 0; i < count && first + i < out.size(); ++i) {
        const double t = static_cast<double>(i) / rate;
        double v = 0.0;
        for (const auto& p : gong) v += p.level * std::exp(-p.decay * t) * std::sin(2.0 * pi * hz * p.ratio * t);
        // The hammer's knock: a few milliseconds of it.
        v += 0.5 * std::exp(-900.0 * t) * std::sin(2.0 * pi * 180.0 * t);
        out[first + i] += static_cast<float>(level * v);
    }
}

void tone(std::vector<float>& out, const std::uint32_t rate, const double at_s, const double length_s, const double hz, const double level) {
    const auto first = static_cast<std::size_t>(at_s * rate);
    const auto count = static_cast<std::size_t>(length_s * rate);
    const double edge = 0.012; // s: no click at its ends
    for (std::size_t i = 0; i < count && first + i < out.size(); ++i) {
        const double t = static_cast<double>(i) / rate;
        const double fade = std::min({1.0, t / edge, (length_s - t) / edge});
        out[first + i] += static_cast<float>(level * fade * (std::sin(2.0 * pi * hz * t) + 0.18 * std::sin(2.0 * pi * hz * 2.0 * t)));
    }
}

} // namespace

std::vector<float> bell_samples(const Bell bell, const std::uint32_t rate) {
    const double period = 4.0; // s: the ringing, then a pause
    std::vector<float> out(static_cast<std::size_t>(period * rate), 0.0f);
    switch (bell) {
    case Bell::approach:
        // An electric bell: its hammer beats one gong 14 times a second, for a second and a half. Played once for a train.
        for (int k = 0; k < 21; ++k) strike(out, rate, 0.02 + k / 14.0, 1180.0, 0.20);
        break;
    case Bell::home:
        // The same hammer on a larger, lower gong, in three short rings: the train is at the entry signal next.
        for (int ring = 0; ring < 3; ++ring)
            for (int k = 0; k < 5; ++k) strike(out, rate, 0.02 + ring * 0.6 + k / 14.0, 790.0, 0.22);
        break;
    case Bell::neighbour:
        // A telephone: the hammer swings between two gongs 25 times a second, a second of it.
        for (int k = 0; k < 25; ++k) strike(out, rate, 0.02 + k / 25.0, k % 2 == 0 ? 1480.0 : 1760.0, 0.16);
        break;
    case Bell::dnc:
        // The selector's tone call: two tones one after the other, twice.
        for (int k = 0; k < 2; ++k) {
            tone(out, rate, 0.05 + k * 0.9, 0.4, 428.0, 0.30);
            tone(out, rate, 0.05 + k * 0.9 + 0.42, 0.4, 632.0, 0.30);
        }
        break;
    case Bell::circular:
        // The circular: three tones going up, each longer than a call's, once.
        tone(out, rate, 0.05, 0.7, 428.0, 0.30);
        tone(out, rate, 0.80, 0.7, 532.0, 0.30);
        tone(out, rate, 1.55, 0.9, 632.0, 0.30);
        break;
    }
    // The gongs die out before the period's end; what is left is taken to silence, and the peak kept under 1.
    const std::size_t tail = static_cast<std::size_t>(0.05 * rate);
    float peak = 0.0f;
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (out.size() - i <= tail) out[i] *= static_cast<float>(out.size() - i - 1) / static_cast<float>(tail);
        peak = std::max(peak, std::abs(out[i]));
    }
    if (peak > 0.9f)
        for (auto& v : out) v *= 0.9f / peak;
    return out;
}

std::string sound_settings_text(const SoundSettings& s) {
    char text[128];
    std::snprintf(text, sizeof text, "sound=%d\nvolume=%d\nvoice_volume=%d\nmicrophone_gain=%d\n", s.on ? 1 : 0,
                  static_cast<int>(std::lround(std::clamp(s.volume, 0.0f, 1.0f) * 100.0f)),
                  static_cast<int>(std::lround(std::clamp(s.voice_volume, 0.0f, 2.0f) * 100.0f)),
                  static_cast<int>(std::lround(std::clamp(s.microphone_gain, 0.0f, 3.0f) * 100.0f)));
    // The microphone's name last: one line, as the system gives it.
    std::string name = s.microphone;
    std::replace(name.begin(), name.end(), '\n', ' ');
    std::replace(name.begin(), name.end(), '\r', ' ');
    return std::string(text) + "microphone=" + name + "\n";
}

SoundSettings sound_settings_from(const std::string_view text) {
    SoundSettings s;
    std::size_t at = 0;
    while (at < text.size()) {
        const auto end = std::min(text.find('\n', at), text.size());
        auto line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const auto eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const auto key = line.substr(0, eq);
        const int value = std::atoi(std::string(line.substr(eq + 1)).c_str());
        if (key == "sound") s.on = value != 0;
        else if (key == "volume") s.volume = static_cast<float>(std::clamp(value, 0, 100)) / 100.0f;
        else if (key == "voice_volume") s.voice_volume = static_cast<float>(std::clamp(value, 0, 200)) / 100.0f;
        else if (key == "microphone_gain") s.microphone_gain = static_cast<float>(std::clamp(value, 0, 300)) / 100.0f;
        else if (key == "microphone") s.microphone = std::string(line.substr(eq + 1));
    }
    return s;
}

} // namespace openrts::dispatch
