// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "radio_call.hpp"

#include <cmath>
#include <vector>

#include "ui_text.hpp"

namespace openrts::viewer {
namespace {

constexpr std::uint32_t tone_rate = 44100;
constexpr double pi = 3.14159265358979323846;

} // namespace

std::string radio_caller_text(const net::v2::RadioCall& c, const bool channel) {
    if (channel) return radio_caller_text(c) + " " + (c.channel == net::RadioChannel::station ? tr("(station channel)") : tr("(train channel)"));
    if (c.dispatcher) return trf("Calling: dispatcher %s", c.nick.c_str());
    std::string train = c.number != 0 ? std::to_string(c.number) : c.train_name;
    if (c.number != 0 && !c.train_name.empty()) train += " (" + c.train_name + ")";
    if (train.empty() && c.train != 0) train = std::to_string(c.train);
    return train.empty() ? trf("Calling: %s", c.nick.c_str()) : trf("Calling: %s, train %s", c.nick.c_str(), train.c_str());
}

std::shared_ptr<const audio::AudioClip> make_radio_call_tone() {
    // The two tones one after the other, the phase running on across the
    // change (no click); 10 ms in and out at each end.
    struct Part {
        double hz, seconds;
    };
    constexpr Part parts[] = {{1400.0, 0.5}, {900.0, 0.4}};
    constexpr std::size_t part_count = sizeof parts / sizeof parts[0];
    const auto ramp = static_cast<std::size_t>(0.01 * tone_rate);
    std::vector<float> out;
    double phase = 0.0;
    for (std::size_t p = 0; p < part_count; ++p) {
        const auto n = static_cast<std::size_t>(parts[p].seconds * tone_rate);
        for (std::size_t i = 0; i < n; ++i) {
            float envelope = 1.0f;
            if (p == 0 && i < ramp) envelope = static_cast<float>(i) / static_cast<float>(ramp);
            if (p + 1 == part_count && n - i <= ramp) envelope = static_cast<float>(n - i) / static_cast<float>(ramp);
            out.push_back(0.7f * envelope * static_cast<float>(std::sin(phase)));
            phase += 2.0 * pi * parts[p].hz / tone_rate;
            if (phase > 2.0 * pi) phase -= 2.0 * pi;
        }
    }
    auto clip = std::make_shared<audio::AudioClip>();
    clip->channels = 1;
    clip->sample_rate = tone_rate;
    clip->frames = out.size();
    clip->samples = std::move(out);
    return clip;
}

std::shared_ptr<const audio::AudioClip> radio_call_sound(const std::shared_ptr<const core::Vfs>& vfs, std::string* from) {
    if (from) from->clear();
    if (vfs) {
        const auto load = [&](const core::VirtualPath& path) -> std::shared_ptr<const audio::AudioClip> {
            if (!vfs->exists(path)) return nullptr;
            std::string error;
            auto clip = audio::load_clip(*vfs, path, &error);
            if (!clip || clip->frames == 0) return nullptr;
            if (from) *from = path.str();
            return clip;
        };
        // A mod's first.
        if (const auto mod = core::VirtualPath::parse("SOUND/OPENRTS/RADIO/radio_call.wav"))
            if (auto clip = load(*mod)) return clip;
        // The locomotives' radio station: the first locomotive folder (in
        // the index's order) with the "ДСП" button's tone in its sounds;
        // every one has the same file.
        if (const auto trainset = core::VirtualPath::parse("TRAINS/TRAINSET")) {
            for (const auto& entry : vfs->list(*trainset)) {
                if (!entry.directory) continue;
                const auto path = entry.path.resolve("sound/tchm_dcp.wav");
                if (!path) continue;
                if (auto clip = load(*path)) return clip;
            }
        }
    }
    return make_radio_call_tone();
}

} // namespace openrts::viewer
