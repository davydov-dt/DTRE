// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The АРМ's sound on the computer's devices (openrts_audio: miniaudio and
// Opus, no WebGPU).
//
// The bells: the synthesized sounds of dispatch/sounds.hpp. The approach
// bell is played once for each train that comes; a selector's call is
// looped from when it begins to ring until it ends.
//
// The selector's voice, by the game's own voice path (audio/voice.hpp: the
// microphone, Opus at 48 kHz in 20 ms frames, a leveller at the listener):
// the microphone opens at the first talk and is read only while a talk
// button is held; the others' talks play as streams of the same mixer.
// While the button is held the others are not heard (the selector's
// loudspeaker is off under the pedal: no howl from one's own speakers).
//
// Without a device, or with --no-sound, nothing is opened and the console
// works silently; without a microphone it hears and cannot speak.

#include <openrts/dispatch/sounds.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace openrts::audio {
class AudioEngine;
struct AudioClip;
} // namespace openrts::audio

namespace openrts::arm {

class DeviceSound final : public dispatch::ConsoleSound {
public:
    // wanted: false with --no-sound.
    // device: false for a capture and a test: no device is opened (no microphone either), the mix goes nowhere (or to render()).
    explicit DeviceSound(bool wanted, bool device = true);
    ~DeviceSound() override;
    void play(const dispatch::Bells& bells, const dispatch::SoundSettings& settings) override;
    [[nodiscard]] bool device() const override;
    [[nodiscard]] std::string note() const override;
    std::vector<dispatch::VoicePacket> voice(bool talking, const std::vector<dispatch::VoicePacket>& in, const dispatch::SoundSettings& settings,
                                             double now) override;
    [[nodiscard]] dispatch::VoiceSound voice_sound() const override;
    void find_microphones() override;
    void test_tone(bool on) override;

    // Without a device: the next `frames` stereo frames of the mix.
    void render(float* out, std::uint64_t frames);
    // A test's microphone: samples as if it had caught them (48 kHz, mono).
    void feed_microphone(const float* samples, std::size_t count);
    // The talks heard now (a frame of each in the last half a second).
    [[nodiscard]] std::size_t talks() const;

private:
    struct Voice;
    bool wanted_ = true;
    bool real_ = true;
    std::unique_ptr<audio::AudioEngine> engine_;
    std::array<std::shared_ptr<const audio::AudioClip>, dispatch::bell_count> clips_;
    std::array<std::uint32_t, dispatch::bell_count> voices_{};
    std::unique_ptr<Voice> voice_;
};

} // namespace openrts::arm
