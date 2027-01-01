// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <iostream>

#include <openrts/audio/audio_engine.hpp>
#include "ui_text.hpp"

// The sound's output in the log: the device's rate and periods once, and,
// at most once a minute, that the mixing does not keep up (testers
// 2026-12-26: a player heard the radio in shreds, and no log told why).

namespace openrts::viewer {

inline void log_sound_output(const audio::AudioEngine& sound) {
    const auto out = sound.output();
    if (!out) return;
    std::cout << trf("sound: %s, the device at %u Hz, mixed at %u Hz, %u channels, %u periods of %.1f ms", out->system.c_str(), out->device_rate,
                     out->rate, out->channels, out->periods, out->rate ? out->period * 1000.0 / out->rate : 0.0)
              << '\n';
}

class SoundWatch {
public:
    // Each frame; `now` in seconds.
    void look(audio::AudioEngine& sound, const double now) {
        if (sound.paused()) stood_ = true;
        if (now < next_) return;
        next_ = now + 10.0;
        const auto load = sound.take_load();
        const bool whole = !stood_ && load.seconds > 5.0;
        stood_ = sound.paused();
        if (!whole || !sound.output() || load.mixed >= 0.9 * load.seconds || now < quiet_until_) return;
        quiet_until_ = now + 60.0;
        std::cout << trf("sound: the output does not keep up: %.1f s of sound in %.1f s; mixing takes %.1f ms (at most %.1f) for %.1f ms, voices heard %zu",
                         load.mixed, load.seconds, load.busy_ms, load.longest_ms, load.period_ms, sound.audible_voices())
                  << std::endl;
    }

private:
    double next_ = 0.0;
    double quiet_until_ = 0.0;
    bool stood_ = true; // the start: loading
};

} // namespace openrts::viewer
