// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <memory>

#include <openrts/audio/sound_bank.hpp>

namespace openrts::audio {

// A cheap loudspeaker a recording is heard through: the САВПЭ's announcements
// in a car's salon (2026-12-21, testers: "the farting, worn-out speaker").
// Its narrow band (no lows, no highs, the cone's honk), its amplifier
// driven into distortion, the mains hum and the hiss; worn out, the cone
// rattling on the loud parts and a loose contact dropping the sound now and
// then. A playback effect only: the files are not changed.
enum class SpeakerWear : int {
    clean = 0,  // as the file is
    worn = 1,   // a car's speaker: narrow, a little overdriven, hum and hiss
    broken = 2, // worn out: narrower, rattling, crackling, dropping out
};

// The clip as heard through that speaker: mono, the same rate and length;
// its level about the file's (rms), peaks under 0.95. `seed`: the hiss's,
// the rattle's and the drop-outs' randomness (the same for the same file).
// Null for SpeakerWear::clean or an empty clip (play the file itself).
[[nodiscard]] std::shared_ptr<const AudioClip> speaker_filter(const AudioClip& clip, SpeakerWear wear, std::uint32_t seed);

} // namespace openrts::audio
