// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/audio/voice.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

#include <opus.h>

#include "miniaudio_config.hpp"

namespace openrts::audio {

// --- Opus.

VoiceEncoder::VoiceEncoder() {
    int error = 0;
    auto* encoder = opus_encoder_create(static_cast<opus_int32>(voice_rate), 1, OPUS_APPLICATION_VOIP, &error);
    if (error != OPUS_OK || !encoder) return;
    opus_encoder_ctl(encoder, OPUS_SET_BITRATE(24000));
    opus_encoder_ctl(encoder, OPUS_SET_COMPLEXITY(5));
    opus_encoder_ctl(encoder, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    opus_encoder_ctl(encoder, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(encoder, OPUS_SET_PACKET_LOSS_PERC(5));
    state_ = encoder;
}

VoiceEncoder::~VoiceEncoder() {
    if (state_) opus_encoder_destroy(static_cast<OpusEncoder*>(state_));
}

std::vector<std::uint8_t> VoiceEncoder::encode(const float* samples) {
    if (!state_) return {};
    std::vector<std::uint8_t> out(400);
    const auto size = opus_encode_float(static_cast<OpusEncoder*>(state_), samples, static_cast<int>(voice_frame), out.data(),
                                        static_cast<opus_int32>(out.size()));
    if (size <= 0) return {};
    out.resize(static_cast<std::size_t>(size));
    return out;
}

void VoiceEncoder::reset() {
    if (state_) opus_encoder_ctl(static_cast<OpusEncoder*>(state_), OPUS_RESET_STATE);
}

VoiceDecoder::VoiceDecoder() {
    int error = 0;
    auto* decoder = opus_decoder_create(static_cast<opus_int32>(voice_rate), 1, &error);
    if (error == OPUS_OK) state_ = decoder;
}

VoiceDecoder::~VoiceDecoder() {
    if (state_) opus_decoder_destroy(static_cast<OpusDecoder*>(state_));
}

bool VoiceDecoder::decode(const std::vector<std::uint8_t>& opus, float* samples) {
    if (!state_ || opus.empty()) return false;
    const auto got = opus_decode_float(static_cast<OpusDecoder*>(state_), opus.data(), static_cast<opus_int32>(opus.size()), samples,
                                       static_cast<int>(voice_frame), 0);
    if (got != static_cast<int>(voice_frame)) {
        std::fill_n(samples, voice_frame, 0.0f);
        return false;
    }
    return true;
}

void VoiceDecoder::conceal(const std::vector<std::uint8_t>* next, float* samples) {
    std::fill_n(samples, voice_frame, 0.0f);
    if (!state_) return;
    auto* decoder = static_cast<OpusDecoder*>(state_);
    if (next && !next->empty()) {
        opus_decode_float(decoder, next->data(), static_cast<opus_int32>(next->size()), samples, static_cast<int>(voice_frame), 1);
    } else {
        opus_decode_float(decoder, nullptr, 0, samples, static_cast<int>(voice_frame), 0);
    }
}

// --- The microphone.

struct Microphone::Impl {
    ma_context context{};
    bool context_ready = false;
    ma_device device{};
    bool device_ready = false;
    ma_pcm_rb ring{};
    bool ring_ready = false;

    // The device's thread: what it took into the ring (when full, the
    // newest is dropped: nobody reads it).
    static void taken(ma_device* device, void*, const void* input, ma_uint32 frames) {
        auto* ring = static_cast<ma_pcm_rb*>(device->pUserData);
        const auto* in = static_cast<const float*>(input);
        while (frames > 0) {
            ma_uint32 room = frames;
            void* out = nullptr;
            if (ma_pcm_rb_acquire_write(ring, &room, &out) != MA_SUCCESS || room == 0) return;
            std::memcpy(out, in, room * sizeof(float));
            ma_pcm_rb_commit_write(ring, room);
            in += room;
            frames -= room;
        }
    }
};

Microphone::Microphone() : impl_(std::make_unique<Impl>()) {}

Microphone::~Microphone() { close(); }

std::vector<std::string> Microphone::devices() {
    std::vector<std::string> names;
    ma_context context;
    if (ma_context_init(nullptr, 0, nullptr, &context) != MA_SUCCESS) return names;
    ma_device_info* playback = nullptr;
    ma_device_info* capture = nullptr;
    ma_uint32 playback_count = 0, capture_count = 0;
    if (ma_context_get_devices(&context, &playback, &playback_count, &capture, &capture_count) == MA_SUCCESS) {
        for (ma_uint32 i = 0; i < capture_count; ++i) names.emplace_back(capture[i].name);
    }
    ma_context_uninit(&context);
    return names;
}

bool Microphone::open(const std::string& name) {
    close();
    auto& impl = *impl_;
    if (ma_pcm_rb_init(ma_format_f32, 1, voice_rate * 2, nullptr, nullptr, &impl.ring) != MA_SUCCESS) {
        error_ = "no memory for the microphone";
        return false;
    }
    impl.ring_ready = true;
    if (ma_context_init(nullptr, 0, nullptr, &impl.context) != MA_SUCCESS) {
        error_ = "no sound system";
        close();
        return false;
    }
    impl.context_ready = true;
    std::optional<ma_device_id> chosen;
    if (!name.empty()) {
        ma_device_info* playback = nullptr;
        ma_device_info* capture = nullptr;
        ma_uint32 playback_count = 0, capture_count = 0;
        if (ma_context_get_devices(&impl.context, &playback, &playback_count, &capture, &capture_count) == MA_SUCCESS) {
            for (ma_uint32 i = 0; i < capture_count; ++i) {
                if (name == capture[i].name) chosen = capture[i].id;
            }
        }
    }
    auto config = ma_device_config_init(ma_device_type_capture);
    config.capture.format = ma_format_f32;
    config.capture.channels = 1;
    config.capture.pDeviceID = chosen ? &*chosen : nullptr;
    config.sampleRate = voice_rate;
    config.periodSizeInMilliseconds = 10;
    config.dataCallback = &Impl::taken;
    config.pUserData = &impl.ring;
    if (ma_device_init(&impl.context, &config, &impl.device) != MA_SUCCESS) {
        error_ = "no microphone";
        close();
        return false;
    }
    impl.device_ready = true;
    if (ma_device_start(&impl.device) != MA_SUCCESS) {
        error_ = "the microphone does not start";
        close();
        return false;
    }
    error_.clear();
    return true;
}

void Microphone::close() {
    auto& impl = *impl_;
    if (impl.device_ready) ma_device_uninit(&impl.device);
    impl.device_ready = false;
    if (impl.context_ready) ma_context_uninit(&impl.context);
    impl.context_ready = false;
    if (impl.ring_ready) ma_pcm_rb_uninit(&impl.ring);
    impl.ring_ready = false;
}

bool Microphone::opened() const noexcept { return impl_->device_ready; }

std::size_t Microphone::available() const {
    return impl_->ring_ready ? ma_pcm_rb_available_read(&impl_->ring) : 0;
}

std::size_t Microphone::read(float* samples, const std::size_t most) {
    auto& impl = *impl_;
    if (!impl.ring_ready) return 0;
    std::size_t done = 0;
    while (done < most) {
        auto count = static_cast<ma_uint32>((std::min<std::size_t>)(most - done, 1u << 16));
        void* in = nullptr;
        if (ma_pcm_rb_acquire_read(&impl.ring, &count, &in) != MA_SUCCESS || count == 0) break;
        std::memcpy(samples + done, in, count * sizeof(float));
        ma_pcm_rb_commit_read(&impl.ring, count);
        done += count;
    }
    return done;
}

void Microphone::drop() {
    std::vector<float> sink(4096);
    while (read(sink.data(), sink.size()) == sink.size()) {
    }
}

// --- The radio.

namespace {

struct Coefficients {
    float b0, b1, b2, a1, a2;
};

// The RBJ cookbook's second-order filters at voice_rate.
Coefficients band_edge(const float frequency, const bool high, const double q = 0.7071) {
    const double w = 2.0 * std::numbers::pi * frequency / voice_rate;
    const double alpha = std::sin(w) / (2.0 * q);
    const double c = std::cos(w);
    const double a0 = 1.0 + alpha;
    const double b0 = high ? (1.0 + c) / 2.0 : (1.0 - c) / 2.0;
    const double b1 = high ? -(1.0 + c) : 1.0 - c;
    return {static_cast<float>(b0 / a0), static_cast<float>(b1 / a0), static_cast<float>(b0 / a0), static_cast<float>(-2.0 * c / a0),
            static_cast<float>((1.0 - alpha) / a0)};
}

void set(auto& filter, const Coefficients& k) {
    filter.b0 = k.b0;
    filter.b1 = k.b1;
    filter.b2 = k.b2;
    filter.a1 = k.a1;
    filter.a2 = k.a2;
}

// The 8 kHz step: six samples at voice_rate to one; its low pass a
// fourth-order Butterworth at 4 kHz (two biquads, their Q's), as
// miniaudio's linear resampler has it by default.
constexpr int narrow_step = static_cast<int>(voice_rate / 8000);
constexpr float narrow_edge = 4000.0f;
constexpr double butterworth_q1 = 0.5412, butterworth_q2 = 1.3066;

// A radio's limiter: a soft voice as it is, a loud one held below 0.87.
constexpr float limiter_drive = 1.5f;
float limit(const float x) { return std::tanh(limiter_drive * x) / limiter_drive * 1.3f; }
// The voice's own gain into the radio (and a voice not through it).
constexpr float voice_drive = 1.4f;

} // namespace

float RadioVoice::Biquad::run(const float x) {
    const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1;
    x1 = x;
    y2 = y1;
    y1 = y;
    return y;
}

RadioVoice::RadioVoice(const std::uint32_t seed) : random_(seed == 0 ? 1 : seed) {
    set(high_, band_edge(300.0f, true));
    set(low_, band_edge(3000.0f, false));
    set(low2_, band_edge(3400.0f, false));
    for (auto* filter : {&down_a_, &up_a_}) set(*filter, band_edge(narrow_edge, false, butterworth_q1));
    for (auto* filter : {&down_b_, &up_b_}) set(*filter, band_edge(narrow_edge, false, butterworth_q2));
}

float RadioVoice::noise() { return noise_(random_); }

float RadioVoice::narrow(const float x) {
    // Down: the low pass, then every sixth sample held (8 kHz); what lies
    // above 4 kHz the low pass leaves folds back below it.
    const float filtered = down_b_.run(down_a_.run(x));
    if (phase_ == 0) {
        before_ = held_;
        held_ = filtered;
    }
    // Up: straight lines between the held samples (one 8 kHz sample
    // behind), the low pass again.
    const float line = before_ + (held_ - before_) * (static_cast<float>(phase_) / narrow_step);
    phase_ = (phase_ + 1) % narrow_step;
    return up_b_.run(up_a_.run(line));
}

void RadioVoice::process(float* samples, const std::size_t count, const float signal, const bool radio) {
    if (!radio) return;
    const float weak = std::clamp(1.0f - signal, 0.0f, 1.0f);
    // The hiss: barely there near, plain at the reach.
    float hiss = 0.004f + 0.06f * std::pow(weak, 1.5f);
    // Near the reach the signal drops out now and then for 20..60 ms.
    if (fade_left_ <= 0 && signal < 0.3f) {
        std::uniform_real_distribution<float> chance(0.0f, 1.0f);
        if (chance(random_) < (0.3f - signal) * 0.25f) fade_left_ = static_cast<int>(voice_frame) * (1 + static_cast<int>(random_() % 3));
    }
    for (std::size_t i = 0; i < count; ++i) {
        float voice = narrow(samples[i]) * voice_drive;
        float h = hiss;
        if (fade_left_ > 0) {
            --fade_left_;
            voice *= 0.15f;
            h *= 2.0f;
        }
        const float x = voice + h * noise();
        samples[i] = limit(low2_.run(low_.run(high_.run(x))));
    }
}

std::vector<float> RadioVoice::squelch_tail(const float signal) {
    // About 130 ms of the squelch's noise, falling away (FM train radios).
    const std::size_t count = voice_rate * 13 / 100;
    std::vector<float> out(count);
    const float level = 0.10f + 0.06f * std::clamp(1.0f - signal, 0.0f, 1.0f);
    for (std::size_t i = 0; i < count; ++i) {
        const float t = static_cast<float>(i) / voice_rate;
        const float envelope = (std::min)(1.0f, t / 0.005f) * std::exp(-t / 0.045f);
        out[i] = limit(low2_.run(low_.run(high_.run(narrow(level * envelope * noise())))));
    }
    return out;
}

void VoiceLeveler::process(float* samples, const std::size_t count) {
    if (count == 0) return;
    // The speech's RMS wanted (into the radio's drive and limiter: its
    // peaks then near the limiter's ceiling), the gain's bounds, the level
    // below which it is a pause or hiss.
    constexpr float target = 0.12f;
    constexpr float most = 6.0f, least = 0.5f;
    constexpr float pause = 0.004f;
    double sum = 0.0;
    for (std::size_t i = 0; i < count; ++i) sum += static_cast<double>(samples[i]) * samples[i];
    const float rms = static_cast<float>(std::sqrt(sum / static_cast<double>(count)));
    if (rms > pause) {
        // Up fast (a loud word held at once), down slowly (the quiet end of
        // a sentence not raised into the noise).
        level_ = level_ <= 0.0f ? rms : level_ + (rms - level_) * (rms > level_ ? 0.5f : 0.08f);
    }
    const float wanted = level_ > 0.0f ? std::clamp(target / level_, least, most) : 1.0f;
    const float next = gain_ + (wanted - gain_) * 0.35f;
    // The step spread over the frame: no click.
    for (std::size_t i = 0; i < count; ++i) {
        const float g = gain_ + (next - gain_) * static_cast<float>(i + 1) / static_cast<float>(count);
        samples[i] *= g;
    }
    gain_ = next;
}

void plain_voice(float* samples, const std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) samples[i] = limit(samples[i] * voice_drive);
}

float voice_peak(const float* samples, const std::size_t count) {
    float peak = 0.0f;
    for (std::size_t i = 0; i < count; ++i) peak = (std::max)(peak, std::abs(samples[i]));
    return (std::min)(peak, 1.0f);
}

} // namespace openrts::audio
