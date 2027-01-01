// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The sound mixer (openRTS; the user's and testers' 2026-12-11: the
// dispatcher's voice lost under a running diesel): a volume per category of
// sounds (audio::SoundCategory) under the master volume, kept between runs
// ("mixer_<key>" in the viewer's state). The launcher's form, the settings'
// "Sound" and the voice chat's settings show the same values.

#include <span>

#include <openrts/audio/audio_engine.hpp>

namespace openrts::viewer {

struct MixerChannel {
    audio::SoundCategory category{};
    const char* key = "";   // remembered as "mixer_<key>"
    const char* label = ""; // tr() key: what it holds, in the label
    int max_percent = 100;  // the voice chat's up to 400 %
    bool voice = false;     // one of the voice chat's
};
[[nodiscard]] std::span<const MixerChannel> mixer_channels();

// A category's volume (1: as it is), as remembered.
[[nodiscard]] float mixer_volume(audio::SoundCategory category);
// Sets and remembers it, and gives it to `sound` when there is one.
void set_mixer_volume(audio::SoundCategory category, float volume, audio::AudioEngine* sound = nullptr);
// Every category's volume to the engine (at its start).
void apply_sound_mixer(audio::AudioEngine& sound);

// One channel's slider in percent, its id only (the caller puts the label):
// `width` as ImGui's SetNextItemWidth (0: ImGui's own). True when it changed.
bool mixer_slider(const MixerChannel& channel, audio::AudioEngine* sound, float width);
// The other sounds' factor while a voice is heard (AudioEngine::set_ducking):
// 1 none, as remembered ("mixer_voice_ducking", 0.4 at first).
[[nodiscard]] float voice_ducking();
void set_voice_ducking(float factor);

// All channels (voice_only: the voice chat's three) and the ducking, each
// its label above its slider, wrapped at the window's edge.
void draw_sound_mixer(audio::AudioEngine* sound, bool voice_only, float width);

} // namespace openrts::viewer
