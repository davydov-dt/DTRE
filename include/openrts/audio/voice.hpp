// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

// The voice chat's sound (openRTS's own, 2026-12-06; docs/net.md, "Chat and
// voice"): the microphone, the Opus codec, and the radio's sound of a voice
// heard over the train radio. The network carries 20 ms Opus frames of
// 48 kHz mono (net/voice.hpp); the mixing is the listener's (AudioEngine's
// streams), at most net::voice_channels talks at once.
namespace openrts::audio {

inline constexpr std::uint32_t voice_rate = 48000;
inline constexpr std::size_t voice_frame = 960; // 20 ms

// Opus for speech (OPUS_APPLICATION_VOIP), 24 kbit/s, with its in-band
// error correction for frames lost by UDP.
class VoiceEncoder {
public:
    VoiceEncoder();
    ~VoiceEncoder();
    VoiceEncoder(const VoiceEncoder&) = delete;
    VoiceEncoder& operator=(const VoiceEncoder&) = delete;
    [[nodiscard]] bool ok() const noexcept { return state_ != nullptr; }
    // One frame of voice_frame samples (-1..1) to Opus bytes; empty on failure.
    [[nodiscard]] std::vector<std::uint8_t> encode(const float* samples);
    // A new talk: the encoder starts afresh.
    void reset();

private:
    void* state_ = nullptr;
};

class VoiceDecoder {
public:
    VoiceDecoder();
    ~VoiceDecoder();
    VoiceDecoder(const VoiceDecoder&) = delete;
    VoiceDecoder& operator=(const VoiceDecoder&) = delete;
    [[nodiscard]] bool ok() const noexcept { return state_ != nullptr; }
    // A frame into voice_frame samples; false when it is not Opus.
    bool decode(const std::vector<std::uint8_t>& opus, float* samples);
    // A lost frame: from the next one's correction data (`next`), else made
    // up from the last ones (Opus's concealment).
    void conceal(const std::vector<std::uint8_t>* next, float* samples);

private:
    void* state_ = nullptr;
};

// The microphone (a capture device through miniaudio, 48 kHz mono): what it
// takes is kept (two seconds at most) until read.
class Microphone {
public:
    Microphone();
    ~Microphone();
    Microphone(const Microphone&) = delete;
    Microphone& operator=(const Microphone&) = delete;
    // The capture devices' names (the system's default first is not marked).
    [[nodiscard]] static std::vector<std::string> devices();
    // Opens the device of that name (empty or not found: the system's
    // default); false with error() when there is none.
    bool open(const std::string& device);
    void close();
    [[nodiscard]] bool opened() const noexcept;
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    // The samples taken since the last read, at most `most`.
    std::size_t read(float* samples, std::size_t most);
    [[nodiscard]] std::size_t available() const;
    // Everything taken so far thrown away (a talk starts from now).
    void drop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string error_;
};

// A voice as the train radio gives it (the listener's, per talk): taken
// down to 8 kHz and back first (2026-12-06, as the user's TeamSpeak radio
// plugin did it: a low pass at 4 kHz, every sixth sample, linear back up,
// the low pass again: the narrow line's fold-back and grit), then the band
// of a radio (300..3000 Hz), its limiter, a hiss growing as the signal
// weakens (`signal` 1 at the speaker's place .. 0 at the reach), the signal
// failing now and then near the reach, and the squelch's burst when the
// talk ends. Off (`radio` false) the voice comes through as it is.
class RadioVoice {
public:
    explicit RadioVoice(std::uint32_t seed = 1);
    // One frame in place.
    void process(float* samples, std::size_t count, float signal, bool radio);
    // The squelch's burst at the end of a talk: `count` samples of noise.
    [[nodiscard]] std::vector<float> squelch_tail(float signal);

private:
    struct Biquad {
        float b0{}, b1{}, b2{}, a1{}, a2{};
        float x1{}, x2{}, y1{}, y2{};
        float run(float x);
    };
    Biquad high_, low_, low2_;
    // The 8 kHz step: a fourth-order low pass at 4 kHz before and after (two
    // biquads each), the sample held and the one before it (8 kHz), where in
    // the six 48 kHz samples between them.
    Biquad down_a_, down_b_, up_a_, up_b_;
    float held_ = 0.0f, before_ = 0.0f;
    int phase_ = 0;
    float narrow(float x);
    std::minstd_rand random_;
    std::uniform_real_distribution<float> noise_{-1.0f, 1.0f};
    int fade_left_ = 0; // samples of a drop-out left
    float noise();
};

// A voice brought to one loudness where it is heard (testers 2026-12-12: a
// dispatcher at 300 % still lost under a diesel; a quiet microphone the
// rest): its level followed over a few hundred ms, quiet speech raised up to
// 6 times, loud speech lowered, the pauses (below a noise floor) leaving the
// gain as it is. Before the radio (its limiter holds the peaks).
class VoiceLeveler {
public:
    // One frame in place.
    void process(float* samples, std::size_t count);
    [[nodiscard]] float gain() const noexcept { return gain_; }

private:
    float level_ = 0.0f; // the speech's RMS, followed (0: none heard yet)
    float gain_ = 1.0f;
};

// A voice not through the radio (heard directly, or the radio's sound off):
// as loud as the radio gives it near (its gain and limiter), its full band
// (testers 2026-12-07: as it was, it came well below the radio's).
void plain_voice(float* samples, std::size_t count);

// The level (0..1) of some samples: their peak, for the microphone's meter.
[[nodiscard]] float voice_peak(const float* samples, std::size_t count);

} // namespace openrts::audio
