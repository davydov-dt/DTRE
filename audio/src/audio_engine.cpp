// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/audio/audio_engine.hpp>

#include <openrts/core/profile.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <map>
#include <unordered_map>

#include <glm/geometric.hpp>

#include "echo_node.hpp"
#include "miniaudio_config.hpp"

namespace openrts::audio {

float doppler_pitch(const float receding_speed) noexcept {
    const float v = std::clamp(receding_speed, -90.0f, 90.0f);
    return speed_of_sound / (speed_of_sound + v);
}

float doppler_dead_zone(const float receding_speed) noexcept {
    // Nothing below 1 m/s, all of it from 3 m/s, a smoothstep between: the
    // speed given back grows with the speed in (v times a factor rising
    // from 0 to 1), so the pitch never jumps at the zone's edge.
    const float t = std::clamp((std::abs(receding_speed) - 1.0f) / 2.0f, 0.0f, 1.0f);
    return receding_speed * t * t * (3.0f - 2.0f * t);
}

namespace {

// A stream's samples as miniaudio reads them (the audio thread): a ring the
// main thread fills, silence while it waits for its first `prime` samples
// or has run dry.
struct Stream;
struct StreamSource {
    ma_data_source_base base; // first: miniaudio passes the source's address
    Stream* stream;
};
struct Stream {
    StreamSource source{};
    ma_pcm_rb ring{};
    ma_sound sound{};
    std::uint32_t rate{};
    std::size_t prime{};
    float volume = 1.0f; // as set (set_stream_volume)
    SoundCategory category = SoundCategory::voice_general;
    std::atomic<bool> playing{false};
    std::atomic<bool> ending{false};
};

ma_result stream_read(ma_data_source* source, void* out, const ma_uint64 count, ma_uint64* read) {
    auto& s = *static_cast<StreamSource*>(source)->stream;
    auto* samples = static_cast<float*>(out);
    ma_uint64 done = 0;
    const auto queued = ma_pcm_rb_available_read(&s.ring);
    if (!s.playing && (queued >= s.prime || (s.ending && queued > 0))) s.playing = true;
    if (s.playing) {
        while (done < count) {
            auto part = static_cast<ma_uint32>((std::min<ma_uint64>)(count - done, 4096));
            void* in = nullptr;
            if (ma_pcm_rb_acquire_read(&s.ring, &part, &in) != MA_SUCCESS || part == 0) break;
            std::memcpy(samples + done, in, part * sizeof(float));
            ma_pcm_rb_commit_read(&s.ring, part);
            done += part;
        }
        if (done < count) s.playing = false; // dry: waits for `prime` again
    }
    std::fill(samples + done, samples + count, 0.0f);
    if (read) *read = count;
    return MA_SUCCESS;
}

ma_result stream_seek(ma_data_source*, ma_uint64) { return MA_NOT_IMPLEMENTED; }

ma_result stream_format(ma_data_source* source, ma_format* format, ma_uint32* channels, ma_uint32* rate, ma_channel* map, const size_t map_size) {
    const auto& s = *static_cast<StreamSource*>(source)->stream;
    if (format) *format = ma_format_f32;
    if (channels) *channels = 1;
    if (rate) *rate = s.rate;
    if (map && map_size > 0) map[0] = MA_CHANNEL_MONO;
    return MA_SUCCESS;
}

ma_data_source_vtable stream_vtable = {stream_read, stream_seek, stream_format, nullptr, nullptr, nullptr, 0};

// A device with more than two channels (5.1, 7.1; PROBABLE: the 7.1 Windows
// shows a program while its spatial sound for headphones is on): the voices
// are mixed in stereo, as on a stereo device, and this node spreads the mix
// over the device's channels: the left side into every left channel, the
// right into every right one, half of each into the centre ones and the
// subwoofer.
//
// Without it miniaudio turns each voice into the device's channels by
// itself: a mono file into every channel at full level, a stereo file into
// the front and the side pairs alone, and nothing is panned. Every voice
// placed in space (mono, play) and every mono file came from 6 channels of
// a 5.1 device and 8 of a 7.1 one, the stereo files heard at the listener
// (a cab's motors, the Brakes library's КЛУБ and 395) from 4: those were
// 1.5 to 2 times quieter than the rest, and no direction was heard. The
// spread leaves a mono file where it was, in every channel at full level,
// and gives a stereo one the same. Not RTS: that plays everything through
// the front pair (PROBABLE: its DirectSound buffers have no 3-D, 0x4AA178).
class SpreadNode {
public:
    SpreadNode() = default;
    SpreadNode(const SpreadNode&) = delete;
    SpreadNode& operator=(const SpreadNode&) = delete;
    ~SpreadNode() {
        if (initialized_) ma_node_uninit(&body_.base, nullptr);
    }

    // Into `graph`: stereo in, `channels` out to `out`, placed as `map`
    // says (the device's; null: miniaudio's own for that many channels).
    bool init(ma_node_graph* graph, ma_node* out, const ma_uint32 channels, const ma_channel* map) {
        if (!graph || !out || channels < 2 || channels > MA_MAX_CHANNELS) return false;
        body_.channels = channels;
        // A map without a left or a right channel (a blank one) is no map:
        // miniaudio's own then.
        const auto place = [&](const ma_channel* by) {
            bool lefts = false, rights = false;
            for (ma_uint32 c = 0; c < channels; ++c) {
                body_.side[c] = side_of(ma_channel_map_get_channel(by, channels, c));
                lefts = lefts || body_.side[c] == left;
                rights = rights || body_.side[c] == right;
            }
            return lefts && rights;
        };
        if (!place(map)) place(nullptr);
        static ma_node_vtable vtable = {&SpreadNode::on_process, nullptr, 1, 1, 0};
        auto config = ma_node_config_init();
        config.vtable = &vtable;
        const ma_uint32 stereo = 2;
        config.pInputChannels = &stereo;
        config.pOutputChannels = &body_.channels;
        if (ma_node_init(graph, &config, nullptr, &body_.base) != MA_SUCCESS) return false;
        initialized_ = true;
        if (ma_node_attach_output_bus(&body_.base, 0, out, 0) != MA_SUCCESS) {
            ma_node_uninit(&body_.base, nullptr);
            initialized_ = false;
        }
        return initialized_;
    }
    [[nodiscard]] ma_node* node() noexcept { return initialized_ ? &body_.base : nullptr; }

private:
    // What a channel plays: nothing, the left side, the right, half of each.
    enum Side : std::uint8_t { none, left, right, both };
    static Side side_of(const ma_channel position) {
        switch (position) {
        case MA_CHANNEL_NONE:
            return none;
        case MA_CHANNEL_FRONT_LEFT:
        case MA_CHANNEL_BACK_LEFT:
        case MA_CHANNEL_SIDE_LEFT:
        case MA_CHANNEL_FRONT_LEFT_CENTER:
        case MA_CHANNEL_TOP_FRONT_LEFT:
        case MA_CHANNEL_TOP_BACK_LEFT:
            return left;
        case MA_CHANNEL_FRONT_RIGHT:
        case MA_CHANNEL_BACK_RIGHT:
        case MA_CHANNEL_SIDE_RIGHT:
        case MA_CHANNEL_FRONT_RIGHT_CENTER:
        case MA_CHANNEL_TOP_FRONT_RIGHT:
        case MA_CHANNEL_TOP_BACK_RIGHT:
            return right;
        default: // the centre ones, the subwoofer, the ones without a place
            return both;
        }
    }
    struct Body {
        ma_node_base base; // first: miniaudio's node
        ma_uint32 channels = 2;
        std::array<std::uint8_t, MA_MAX_CHANNELS> side{};
    };
    static void on_process(ma_node* node, const float** in, ma_uint32* frames_in, float** out, ma_uint32* frames_out) {
        (void)frames_in;
        const auto& body = *reinterpret_cast<const Body*>(node); // its ma_node_base first
        const std::size_t channels = body.channels;
        const float* from = in[0];
        float* to = out[0];
        const std::size_t frames = *frames_out;
        for (std::size_t f = 0; f < frames; ++f) {
            const float l = from[f * 2];
            const float r = from[f * 2 + 1];
            const float sides[4] = {0.0f, l, r, 0.5f * (l + r)};
            for (std::size_t c = 0; c < channels; ++c) to[f * channels + c] = sides[body.side[c]];
        }
    }

    Body body_{};
    bool initialized_ = false;
};

} // namespace

struct AudioEngine::Impl {
    std::map<std::uint32_t, std::unique_ptr<Stream>> streams;
    std::uint32_t next_stream = 1;
    struct Voice {
        std::shared_ptr<const AudioClip> clip;
        ma_audio_buffer buffer{};
        ma_sound sound{};
        bool loops = false; // looping, not released
        bool held = false;  // stopped while silent (set)
        VoiceSpace space = VoiceSpace::flat;
        // Doppler (docs/sound.md): the source's velocity, m/s of game time,
        // in miniaudio's space (X mirrored) as set_velocity gave it; a voice
        // never given one (a mod's sound on a car) by its own positions,
        // their last and when (the engine's clock), smoothed.
        glm::vec3 velocity{0.0f};
        bool velocity_given = false;
        glm::vec3 last_position{0.0f};
        double position_time = -1.0;
        // The speed its distance to the listener grows at (dead zone
        // applied), smoothed over a tenth of a second; started over for a
        // new voice and when the listener jumped (listener_epoch).
        float receding = 0.0f;
        double receding_time = -1.0;
        std::uint32_t epoch = 0;
        float doppler = 1.0f;       // the factor on its pitch now
        bool with_listener = false; // VoiceSink::set_with_listener: no Doppler
        SoundCategory category = SoundCategory::surroundings;
        float gain = 0.0f; // its own, before its category's volume (set)
    };
    // The mixer: each category's volume (set_category_volume), the others
    // than the voices' lowered while a voice is heard (set_ducking).
    std::array<float, sound_category_count> mix{};
    float ducking = 1.0f;
    [[nodiscard]] static bool voice_category(const SoundCategory category) {
        return category == SoundCategory::voice_general || category == SoundCategory::voice_dispatcher ||
               category == SoundCategory::voice_nearby;
    }
    [[nodiscard]] float mix_of(const SoundCategory category) const {
        return mix[static_cast<std::size_t>(category)] * (voice_category(category) ? 1.0f : ducking);
    }
    // The listener in miniaudio's axes (X mirrored), and its right.
    glm::vec3 listener{0.0f};
    glm::vec3 right{1.0f, 0.0f, 0.0f};
    // The listener's velocity (miniaudio's space) and a count bumped when
    // it jumped: put elsewhere, or a camera riding with something else (the
    // voices' Doppler smoothing starts over).
    glm::vec3 listener_velocity{0.0f};
    bool listener_set = false;
    std::uint32_t listener_epoch = 0;

    ma_engine engine{};
    bool initialized = false;
    // Without a device (advance): the mix rendered into `scratch`, its level kept.
    bool offline = false;
    double advance_carry = 0.0;
    std::vector<float> scratch;
    OutputLevel level;
    // The outside voices (placed in space) through a group, then the echo
    // (openRTS) to the output.
    ma_sound_group outside{};
    EchoNode echo;
    bool outside_ready = false;
    // A device with more than two channels: the voices mixed in stereo,
    // the mix spread over its channels (SpreadNode). `bus`: the channels a
    // voice, a stream and the echo come out with (0: the engine's own, a
    // mono or stereo device, no node).
    SpreadNode spread;
    ma_uint32 bus = 0;
    std::string error;
    std::uint32_t max_voices = 1024;
    std::uint32_t max_held_voices = 8192;
    std::size_t audible = 0; // voices not held
    VoiceId next_id = 1;
    std::unordered_map<VoiceId, std::unique_ptr<Voice>> voices;
    // Mono copies of stereo clips for the voices placed in space, by clip.
    std::map<const AudioClip*, std::pair<std::weak_ptr<const AudioClip>, std::shared_ptr<const AudioClip>>> mono;

    std::shared_ptr<const AudioClip> mono_of(const std::shared_ptr<const AudioClip>& clip) {
        if (!clip || clip->channels <= 1) return clip;
        auto& entry = mono[clip.get()];
        if (entry.second && !entry.first.expired()) return entry.second;
        auto copy = std::make_shared<AudioClip>();
        copy->channels = 1;
        copy->sample_rate = clip->sample_rate;
        copy->frames = clip->frames;
        copy->loop_start = clip->loop_start;
        copy->loop_end = clip->loop_end;
        copy->samples.resize(static_cast<std::size_t>(clip->frames));
        const auto channels = clip->channels;
        for (std::size_t f = 0; f < copy->samples.size(); ++f) {
            float sum = 0.0f;
            for (std::uint32_t c = 0; c < channels; ++c) sum += clip->samples[f * channels + c];
            copy->samples[f] = sum / static_cast<float>(channels);
        }
        entry = {clip, copy};
        // Forget the copies of clips no longer held.
        std::erase_if(mono, [](const auto& item) { return item.second.first.expired(); });
        return copy;
    }

    // The output's thread: a period mixed, and how long that took (take_load).
    std::uint32_t device_rate = 0;
    std::atomic<std::uint64_t> mixed_frames{0}, mixes{0}, mixing_ns{0}, longest_ns{0};
    std::chrono::steady_clock::time_point load_since = std::chrono::steady_clock::now();

    static void mix_period(ma_device* device, void* out, const void*, const ma_uint32 frames) {
        auto* engine = static_cast<ma_engine*>(device->pUserData);
        auto& impl = *static_cast<Impl*>(engine->pProcessUserData);
        const auto began = std::chrono::steady_clock::now();
        ma_engine_read_pcm_frames(engine, out, frames, nullptr);
        const auto took = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - began).count());
        impl.mixed_frames.fetch_add(frames, std::memory_order_relaxed);
        impl.mixes.fetch_add(1, std::memory_order_relaxed);
        impl.mixing_ns.fetch_add(took, std::memory_order_relaxed);
        if (took > impl.longest_ns.load(std::memory_order_relaxed)) impl.longest_ns.store(took, std::memory_order_relaxed);
    }

    void destroy(Voice& voice) {
        ma_sound_uninit(&voice.sound);
        ma_audio_buffer_uninit(&voice.buffer);
    }

    // Destroys a voice and frees its place.
    std::unordered_map<VoiceId, std::unique_ptr<Voice>>::iterator remove(std::unordered_map<VoiceId, std::unique_ptr<Voice>>::iterator it) {
        if (!it->second->held) --audible;
        destroy(*it->second);
        return voices.erase(it);
    }
};

AudioEngine::AudioEngine(const AudioEngineOptions& options) : impl_(std::make_unique<Impl>()) {
    impl_->mix.fill(1.0f);
    impl_->max_voices = options.max_voices;
    impl_->max_held_voices = (std::max)(options.max_held_voices, options.max_voices);
    auto config = ma_engine_config_init();
    config.listenerCount = 1;
    if (!options.device) {
        config.noDevice = MA_TRUE;
        config.channels = options.channels;
        config.sampleRate = options.sample_rate;
    } else {
        config.dataCallback = &Impl::mix_period;
        config.pProcessUserData = impl_.get();
    }
    auto opened = ma_engine_init(&config, &impl_->engine);
    if (opened == MA_SUCCESS && options.device) {
        impl_->device_rate = ma_engine_get_sample_rate(&impl_->engine);
        // Opened at the device's own rate; above most_rate, again at that.
        if (options.most_rate != 0 && impl_->device_rate > options.most_rate) {
            ma_engine_uninit(&impl_->engine);
            config.sampleRate = options.most_rate;
            opened = ma_engine_init(&config, &impl_->engine);
            if (opened != MA_SUCCESS) {
                config.sampleRate = 0;
                opened = ma_engine_init(&config, &impl_->engine);
            }
        }
    }
    if (opened != MA_SUCCESS) {
        impl_->error = "no audio playback device";
        return;
    }
    impl_->initialized = true;
    impl_->offline = !options.device;
    ma_engine_listener_set_world_up(&impl_->engine, 0, 0.0f, 1.0f, 0.0f);
    auto* graph = ma_engine_get_node_graph(&impl_->engine);
    auto* endpoint = ma_engine_get_endpoint(&impl_->engine);
    const auto channels = ma_engine_get_channels(&impl_->engine);
    // More than two channels: mixed in stereo, spread over them as the
    // device places them.
    if (channels > 2) {
        const auto* device = ma_engine_get_device(&impl_->engine);
        const ma_channel* map = device && device->playback.channels == channels ? device->playback.channelMap : nullptr;
        if (impl_->spread.init(graph, endpoint, channels, map)) impl_->bus = 2;
    }
    auto group = ma_sound_group_config_init_2(&impl_->engine);
    group.flags = MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT; // to the echo, below
    group.channelsIn = impl_->bus;
    group.channelsOut = impl_->bus;
    if (ma_sound_group_init_ex(&impl_->engine, &group, &impl_->outside) == MA_SUCCESS) {
        ma_sound_group_set_spatialization_enabled(&impl_->outside, MA_FALSE); // a group at the origin: no pan, no falloff
        if (impl_->echo.init(graph, impl_->bus ? impl_->spread.node() : endpoint, impl_->bus ? impl_->bus : channels,
                             ma_engine_get_sample_rate(&impl_->engine))) {
            ma_node_attach_output_bus(&impl_->outside, 0, impl_->echo.node(), 0);
            impl_->outside_ready = true;
        } else {
            ma_sound_group_uninit(&impl_->outside);
        }
    }
}

AudioEngine::~AudioEngine() {
    if (!impl_->initialized) return;
    while (!impl_->streams.empty()) close_stream(impl_->streams.begin()->first);
    for (auto& [_, voice] : impl_->voices) impl_->destroy(*voice);
    impl_->voices.clear();
    if (impl_->outside_ready) ma_sound_group_uninit(&impl_->outside);
    ma_engine_uninit(&impl_->engine);
}

bool AudioEngine::ok() const noexcept {
    return impl_->initialized;
}

const std::string& AudioEngine::error() const noexcept {
    return impl_->error;
}

void AudioEngine::set_listener(const glm::vec3& position, const glm::vec3& forward, const glm::vec3& velocity) {
    if (!ok()) return;
    ma_engine_listener_set_position(&impl_->engine, 0, -position.x, position.y, position.z);
    ma_engine_listener_set_direction(&impl_->engine, 0, -forward.x, forward.y, forward.z);
    const glm::vec3 place{-position.x, position.y, position.z};
    const glm::vec3 moving{-velocity.x, velocity.y, velocity.z};
    // Put elsewhere (30 m at once: a camera switched, a jump to a train) or
    // riding with something else (5 m/s at once: the camera taken off the
    // train or put on another): the smoothing starts over.
    if (impl_->listener_set && (glm::length(place - impl_->listener) > 30.0f || glm::length(moving - impl_->listener_velocity) > 5.0f))
        ++impl_->listener_epoch;
    impl_->listener_set = true;
    impl_->listener_velocity = moving;
    impl_->listener = place;
    // miniaudio's right: the direction across the world's up.
    const glm::vec3 across = glm::cross(glm::vec3{-forward.x, forward.y, forward.z}, glm::vec3{0.0f, 1.0f, 0.0f});
    if (glm::length(across) > 1e-4f) impl_->right = glm::normalize(across);
}

void AudioEngine::set_paused(const bool paused) {
    if (!ok() || paused == paused_) return;
    paused_ = paused;
    if (paused) ma_engine_stop(&impl_->engine);
    else ma_engine_start(&impl_->engine);
}

bool AudioEngine::paused() const noexcept { return paused_; }

void AudioEngine::set_volume(const float volume) {
    volume_ = volume;
    if (ok()) ma_engine_set_volume(&impl_->engine, volume_ * background_gain_);
}

float AudioEngine::volume() const noexcept {
    return ok() ? volume_ : 0.0f;
}

void AudioEngine::set_background_gain(const float gain) {
    if (gain == background_gain_) return;
    background_gain_ = gain;
    if (ok()) ma_engine_set_volume(&impl_->engine, volume_ * background_gain_);
}

void AudioEngine::set_echo(const float amount) noexcept {
    impl_->echo.set_amount(amount);
}

float AudioEngine::echo() const noexcept {
    return impl_->echo.amount();
}

std::uint64_t AudioEngine::played_frames() const noexcept {
    return ok() ? ma_engine_get_time_in_pcm_frames(&impl_->engine) : 0;
}

void AudioEngine::update() {
    OPENRTS_ZONE("audio");
    for (auto it = impl_->voices.begin(); it != impl_->voices.end();) {
        if (ma_sound_at_end(&it->second->sound)) {
            it = impl_->remove(it);
        } else {
            ++it;
        }
    }
    // OPENRTS_DOPPLER_TRACE=1 (automated runs): once a second of the output's
    // clock, the listener's speed and the Doppler factors of the voices
    // heard, by category (the player's train, the others, the world).
    static const bool trace = std::getenv("OPENRTS_DOPPLER_TRACE") != nullptr;
    if (trace && ok()) {
        const double now = static_cast<double>(ma_engine_get_time_in_pcm_frames(&impl_->engine)) /
                           static_cast<double>((std::max)(ma_engine_get_sample_rate(&impl_->engine), 1u));
        static double next = 0.0;
        if (now >= next) {
            next = now + 1.0;
            std::array<float, 3> low{2.0f, 2.0f, 2.0f}, high{0.0f, 0.0f, 0.0f};
            std::array<int, 3> count{};
            for (const auto& [id, voice] : impl_->voices) {
                if (voice->space == VoiceSpace::flat || voice->held || voice->gain <= 0.0f) continue;
                const std::size_t k = voice->category == SoundCategory::own_train ? 0 : voice->category == SoundCategory::other_trains ? 1 : 2;
                low[k] = (std::min)(low[k], voice->doppler);
                high[k] = (std::max)(high[k], voice->doppler);
                ++count[k];
            }
            std::fprintf(stderr, "[doppler] %.1f s listener %.2f m/s own %d %.4f..%.4f others %d %.4f..%.4f world %d %.4f..%.4f\n", now,
                         glm::length(impl_->listener_velocity), count[0], count[0] ? low[0] : 1.0f, count[0] ? high[0] : 1.0f, count[1],
                         count[1] ? low[1] : 1.0f, count[1] ? high[1] : 1.0f, count[2], count[2] ? low[2] : 1.0f, count[2] ? high[2] : 1.0f);
        }
    }
}

void AudioEngine::render(float* out, const std::uint64_t frames) {
    if (ok()) ma_engine_read_pcm_frames(&impl_->engine, out, frames, nullptr);
}

void AudioEngine::advance(const double seconds) {
    if (!ok() || !impl_->offline || seconds <= 0.0) return;
    const auto rate = ma_engine_get_sample_rate(&impl_->engine);
    const auto channels = (std::max)(ma_engine_get_channels(&impl_->engine), 1u);
    // Whole frames, the rest carried to the next call (the clock exact).
    impl_->advance_carry += seconds * rate;
    const auto frames = static_cast<std::uint64_t>((std::min)(impl_->advance_carry, static_cast<double>(rate))); // a second at most
    impl_->advance_carry -= static_cast<double>(frames);
    if (impl_->advance_carry > rate) impl_->advance_carry = 0.0;
    if (frames == 0) return;
    impl_->scratch.resize(static_cast<std::size_t>(frames) * channels);
    render(impl_->scratch.data(), frames);
    double sum = 0.0;
    float peak = 0.0f;
    for (const float s : impl_->scratch) {
        sum += static_cast<double>(s) * s;
        peak = (std::max)(peak, std::abs(s));
    }
    impl_->level.rms = static_cast<float>(std::sqrt(sum / static_cast<double>(impl_->scratch.size())));
    impl_->level.peak = peak;
    impl_->level.frames += frames;
}

AudioEngine::OutputLevel AudioEngine::output_level() const noexcept {
    return impl_->level;
}

std::optional<AudioEngine::Output> AudioEngine::output() const {
    if (!ok() || impl_->offline) return std::nullopt;
    const auto* device = ma_engine_get_device(&impl_->engine);
    if (!device) return std::nullopt;
    Output out;
    if (device->pContext) out.system = ma_get_backend_name(device->pContext->backend);
    out.device_rate = impl_->device_rate;
    out.rate = ma_engine_get_sample_rate(&impl_->engine);
    out.channels = device->playback.internalChannels;
    // The device's frames, at the rate it was opened with.
    const auto rate = (std::max)(device->playback.internalSampleRate, 1u);
    out.period = static_cast<std::uint32_t>(static_cast<std::uint64_t>(device->playback.internalPeriodSizeInFrames) * out.rate / rate);
    out.periods = device->playback.internalPeriods;
    return out;
}

AudioEngine::Load AudioEngine::take_load() {
    Load out;
    const auto now = std::chrono::steady_clock::now();
    out.seconds = std::chrono::duration<double>(now - impl_->load_since).count();
    impl_->load_since = now;
    const auto frames = impl_->mixed_frames.exchange(0, std::memory_order_relaxed);
    const auto mixes = impl_->mixes.exchange(0, std::memory_order_relaxed);
    const auto busy = impl_->mixing_ns.exchange(0, std::memory_order_relaxed);
    const auto longest = impl_->longest_ns.exchange(0, std::memory_order_relaxed);
    if (!ok() || mixes == 0) return out;
    out.mixed = static_cast<double>(frames) / (std::max)(ma_engine_get_sample_rate(&impl_->engine), 1u);
    out.busy_ms = static_cast<double>(busy) / static_cast<double>(mixes) * 1e-6;
    out.longest_ms = static_cast<double>(longest) * 1e-6;
    out.period_ms = out.mixed / static_cast<double>(mixes) * 1e3;
    return out;
}

float AudioEngine::voice_volume(const VoiceId id) const {
    const auto it = impl_->voices.find(id);
    if (it == impl_->voices.end()) return -1.0f;
    return ma_sound_get_volume(&it->second->sound);
}

std::size_t AudioEngine::active_voices() const noexcept {
    return impl_->voices.size();
}

std::size_t AudioEngine::audible_voices() const noexcept {
    return impl_->audible;
}

AudioEngine::StreamId AudioEngine::open_stream(const std::uint32_t rate, const std::size_t prime) {
    if (!ok() || rate == 0) return 0;
    auto stream = std::make_unique<Stream>();
    auto& s = *stream;
    s.rate = rate;
    s.prime = prime;
    s.source.stream = &s;
    auto config = ma_data_source_config_init();
    config.vtable = &stream_vtable;
    if (ma_data_source_init(&config, &s.source.base) != MA_SUCCESS) return 0;
    if (ma_pcm_rb_init(ma_format_f32, 1, rate * 2, nullptr, nullptr, &s.ring) != MA_SUCCESS) {
        ma_data_source_uninit(&s.source.base);
        return 0;
    }
    auto sound = ma_sound_config_init_2(&impl_->engine);
    sound.pDataSource = &s.source;
    sound.flags = MA_SOUND_FLAG_NO_SPATIALIZATION;
    sound.channelsOut = impl_->bus;
    sound.pInitialAttachment = impl_->spread.node(); // none: the engine's endpoint
    if (ma_sound_init_ex(&impl_->engine, &sound, &s.sound) != MA_SUCCESS) {
        ma_pcm_rb_uninit(&s.ring);
        ma_data_source_uninit(&s.source.base);
        return 0;
    }
    ma_sound_start(&s.sound);
    const auto id = impl_->next_stream++;
    impl_->streams.emplace(id, std::move(stream));
    return id;
}

bool AudioEngine::push_stream(const StreamId id, const float* samples, const std::size_t count) {
    const auto it = impl_->streams.find(id);
    if (it == impl_->streams.end()) return false;
    auto& ring = it->second->ring;
    std::size_t done = 0;
    while (done < count) {
        auto room = static_cast<ma_uint32>((std::min<std::size_t>)(count - done, 1u << 16));
        void* out = nullptr;
        if (ma_pcm_rb_acquire_write(&ring, &room, &out) != MA_SUCCESS || room == 0) return false;
        std::memcpy(out, samples + done, room * sizeof(float));
        ma_pcm_rb_commit_write(&ring, room);
        done += room;
    }
    return true;
}

bool AudioEngine::stream_playing(const StreamId id) const {
    const auto it = impl_->streams.find(id);
    return it != impl_->streams.end() && it->second->playing;
}

void AudioEngine::end_stream(const StreamId id, const bool ending) {
    if (const auto it = impl_->streams.find(id); it != impl_->streams.end()) it->second->ending = ending;
}

void AudioEngine::set_stream_volume(const StreamId id, const float volume) {
    if (const auto it = impl_->streams.find(id); it != impl_->streams.end()) {
        it->second->volume = (std::max)(volume, 0.0f);
        ma_sound_set_volume(&it->second->sound, it->second->volume * impl_->mix_of(it->second->category));
    }
}

void AudioEngine::set_stream_place(const StreamId id, const std::optional<glm::vec3>& position) {
    const auto it = impl_->streams.find(id);
    if (it == impl_->streams.end()) return;
    auto& s = *it->second;
    float pan = 0.0f;
    if (position) {
        // As the voices placed in space (set): panned by its side.
        const glm::vec3 away = glm::vec3{-position->x, position->y, position->z} - impl_->listener;
        const float distance = glm::length(away);
        if (distance > 1e-3f) pan = std::clamp(glm::dot(away / distance, impl_->right) * pan_depth, -1.0f, 1.0f);
    }
    ma_sound_set_volume(&s.sound, s.volume * impl_->mix_of(s.category));
    ma_sound_set_pan(&s.sound, pan);
}

void AudioEngine::set_stream_category(const StreamId id, const SoundCategory category) {
    if (const auto it = impl_->streams.find(id); it != impl_->streams.end()) {
        it->second->category = category;
        ma_sound_set_volume(&it->second->sound, it->second->volume * impl_->mix_of(category));
    }
}

void AudioEngine::set_category(const VoiceId id, const SoundCategory category) {
    if (const auto it = impl_->voices.find(id); it != impl_->voices.end()) {
        it->second->category = category;
        ma_sound_set_volume(&it->second->sound, it->second->gain * impl_->mix_of(category));
    }
}

void AudioEngine::set_category_volume(const SoundCategory category, const float volume) {
    const auto index = static_cast<std::size_t>(category);
    if (index >= sound_category_count) return;
    impl_->mix[index] = (std::max)(volume, 0.0f);
    for (auto& [_, voice] : impl_->voices)
        if (voice->category == category) ma_sound_set_volume(&voice->sound, voice->gain * impl_->mix_of(category));
    for (auto& [_, stream] : impl_->streams)
        if (stream->category == category) ma_sound_set_volume(&stream->sound, stream->volume * impl_->mix_of(category));
}

void AudioEngine::set_ducking(const float factor) {
    const float value = std::clamp(factor, 0.0f, 1.0f);
    if (std::abs(value - impl_->ducking) < 1e-4f) return;
    impl_->ducking = value;
    for (auto& [_, voice] : impl_->voices)
        if (!Impl::voice_category(voice->category)) ma_sound_set_volume(&voice->sound, voice->gain * impl_->mix_of(voice->category));
    for (auto& [_, stream] : impl_->streams)
        if (!Impl::voice_category(stream->category)) ma_sound_set_volume(&stream->sound, stream->volume * impl_->mix_of(stream->category));
}

float AudioEngine::category_volume(const SoundCategory category) const noexcept {
    const auto index = static_cast<std::size_t>(category);
    return index < sound_category_count ? impl_->mix[index] : 1.0f;
}

std::size_t AudioEngine::stream_queued(const StreamId id) const {
    const auto it = impl_->streams.find(id);
    return it == impl_->streams.end() ? 0 : ma_pcm_rb_available_read(&it->second->ring);
}

void AudioEngine::close_stream(const StreamId id) {
    const auto it = impl_->streams.find(id);
    if (it == impl_->streams.end()) return;
    auto& s = *it->second;
    ma_sound_uninit(&s.sound);
    ma_pcm_rb_uninit(&s.ring);
    ma_data_source_uninit(&s.source.base);
    impl_->streams.erase(it);
}

VoiceId AudioEngine::play(std::shared_ptr<const AudioClip> clip, const VoicePlayback playback, const VoiceSpace space) {
    // The places are the heard voices' (held silent ones take none).
    if (!ok() || !clip || clip->frames == 0 || impl_->audible >= impl_->max_voices || impl_->voices.size() >= impl_->max_held_voices) {
        return 0;
    }
    auto voice = std::make_unique<Impl::Voice>();
    // A voice placed in space plays a stereo file as mono (openRTS: RTS
    // places no sound at all, docs/sound.md); miniaudio pans a stereo
    // source's channels only weakly, and a crossing's stereo bell sounded
    // as if inside the head.
    voice->clip = space == VoiceSpace::flat ? std::move(clip) : impl_->mono_of(clip);
    const auto& data = *voice->clip;
    auto config = ma_audio_buffer_config_init(ma_format_f32, data.channels, data.frames, data.samples.data(), nullptr);
    config.sampleRate = data.sample_rate;
    if (ma_audio_buffer_init(&config, &voice->buffer) != MA_SUCCESS) return 0;
    if (playback == VoicePlayback::loop_region && data.has_loop()) {
        ma_data_source_set_loop_point_in_pcm_frames(&voice->buffer, data.loop_start, data.loop_end);
    }
    ma_sound_group* group = space != VoiceSpace::flat && impl_->outside_ready ? &impl_->outside : nullptr;
    auto sound = ma_sound_config_init_2(&impl_->engine);
    sound.pDataSource = &voice->buffer;
    sound.channelsOut = impl_->bus;
    sound.pInitialAttachment = group ? static_cast<ma_node*>(group) : impl_->spread.node(); // none: the engine's endpoint
    if (ma_sound_init_ex(&impl_->engine, &sound, &voice->sound) != MA_SUCCESS) {
        ma_audio_buffer_uninit(&voice->buffer);
        return 0;
    }
    ma_sound_set_looping(&voice->sound, playback != VoicePlayback::once);
    voice->loops = playback != VoicePlayback::once;
    voice->space = space;
    // Panned and positional voices are panned here (set), not by
    // miniaudio's spatializer: that gives a sound straight ahead half its
    // level on each side (6 dB down), so every sound outside was quieter
    // than the cab's own (heard at the listener, unpanned), and quieter than
    // RTS, which places no sound at all.
    ma_sound_set_spatialization_enabled(&voice->sound, MA_FALSE);
    ma_sound_set_pan_mode(&voice->sound, ma_pan_mode_balance);
    ma_sound_set_volume(&voice->sound, 0.0f);
    ma_sound_start(&voice->sound);
    const auto id = impl_->next_id++;
    impl_->voices.emplace(id, std::move(voice));
    ++impl_->audible;
    return id;
}

void AudioEngine::release(const VoiceId id) {
    if (const auto it = impl_->voices.find(id); it != impl_->voices.end()) {
        // A held loop would wait for ever to play out, unheard: it ends now.
        if (it->second->held) {
            impl_->remove(it);
            return;
        }
        ma_sound_set_looping(&it->second->sound, false);
        it->second->loops = false;
    }
}

void AudioEngine::set_with_listener(const VoiceId id, const bool on) {
    if (const auto it = impl_->voices.find(id); it != impl_->voices.end()) it->second->with_listener = on;
}

void AudioEngine::set_velocity(const VoiceId id, const glm::vec3& velocity) {
    if (const auto it = impl_->voices.find(id); it != impl_->voices.end()) {
        it->second->velocity = {-velocity.x, velocity.y, velocity.z};
        it->second->velocity_given = true;
    }
}

void AudioEngine::reset_doppler() noexcept {
    ++impl_->listener_epoch;
}

float AudioEngine::doppler_of(const VoiceId id) const {
    const auto it = impl_->voices.find(id);
    return it != impl_->voices.end() ? it->second->doppler : 1.0f;
}

void AudioEngine::stop(const VoiceId id) {
    if (const auto it = impl_->voices.find(id); it != impl_->voices.end()) impl_->remove(it);
}

void AudioEngine::set(const VoiceId id, const float volume, const float pitch, const glm::vec3& position) {
    const auto it = impl_->voices.find(id);
    if (it == impl_->voices.end()) return;
    auto& voice = *it->second;
    auto& sound = voice.sound;
    const bool silent = volume <= 1e-4f;
    if (voice.loops && silent && !voice.held) {
        ma_sound_stop(&sound); // held at its frame, not rewound
        voice.held = true;
        --impl_->audible;
    } else if (voice.held && !silent && impl_->audible < impl_->max_voices) {
        ma_sound_start(&sound);
        voice.held = false;
        ++impl_->audible;
    }
    // RTS's volume law (0x4A78A0, CONFIRMED): 3000 * log10(v) hundredths of
    // a dB to DirectSound, at most 0 dB: an amplitude of v^1.5, 1 from v = 1
    // up.
    float gain = volume >= 1.0f ? 1.0f : volume > 0.0f ? std::pow(volume, 1.5f) : 0.0f;
    float pan = 0.0f;
    float doppler = 1.0f;
    if (voice.space != VoiceSpace::flat) {
        const glm::vec3 here{-position.x, position.y, position.z};
        const glm::vec3 away = here - impl_->listener;
        const float distance = glm::length(away);
        // The output's own clock (the samples played): it stops while the
        // output is paused and runs with the sound heard, not the frames.
        const double now = static_cast<double>(ma_engine_get_time_in_pcm_frames(&impl_->engine)) /
                           static_cast<double>((std::max)(ma_engine_get_sample_rate(&impl_->engine), 1u));
        // The source's velocity: as given (a car's, from the simulation); a
        // voice never given one by its own positions, set to set (a jump
        // over 150 m/s: put elsewhere, standing from there).
        glm::vec3 source = voice.velocity;
        if (!voice.velocity_given) {
            const double dt = now - voice.position_time;
            if (voice.position_time < 0.0 || dt >= 0.5) {
                voice.velocity = glm::vec3{0.0f};
                voice.last_position = here;
                voice.position_time = now;
            } else if (dt > 1e-4) { // the clock moved on (it goes by the output's periods)
                const glm::vec3 seen = (here - voice.last_position) / static_cast<float>(dt);
                if (glm::length(seen) > 150.0f) {
                    voice.velocity = glm::vec3{0.0f};
                } else {
                    voice.velocity += (seen - voice.velocity) * static_cast<float>(std::min(1.0, dt / 0.3));
                }
                voice.last_position = here;
                voice.position_time = now;
            }
            source = voice.velocity;
        }
        // How fast the distance grows: the velocities' difference along the
        // line from the listener (Doppler by the sound's way: what the
        // simulation moves, not the frames' noise), with the dead zone.
        const float along = distance > 1e-3f ? glm::dot(source - impl_->listener_velocity, away / distance) : 0.0f;
        const float target = doppler_dead_zone(along);
        const double dt = now - voice.receding_time;
        if (voice.receding_time < 0.0 || voice.epoch != impl_->listener_epoch || dt >= 0.5) {
            voice.receding = target;
            voice.receding_time = now;
        } else if (dt > 0.0) {
            voice.receding += (target - voice.receding) * static_cast<float>(std::min(1.0, dt / 0.1));
            voice.receding_time = now;
        }
        voice.epoch = impl_->listener_epoch;
        if (doppler_ && !voice.with_listener) doppler = doppler_pitch(voice.receding);
        if (distance > 1e-3f) pan = std::clamp(glm::dot(away / distance, impl_->right) * pan_depth, -1.0f, 1.0f);
        // Positional voices fall off as reference / distance beyond it.
        if (voice.space == VoiceSpace::positional && distance > positional_reference_distance) {
            gain *= positional_reference_distance / distance;
        }
    }
    voice.gain = gain;
    ma_sound_set_volume(&sound, gain * impl_->mix_of(voice.category));
    ma_sound_set_pan(&sound, pan);
    voice.doppler = doppler;
    ma_sound_set_pitch(&sound, pitch * doppler);
}

void AudioEngine::seek(const VoiceId id, const std::uint64_t frame) {
    const auto it = impl_->voices.find(id);
    if (it == impl_->voices.end() || !it->second->clip || it->second->clip->frames == 0) return;
    ma_sound_seek_to_pcm_frame(&it->second->sound, frame % it->second->clip->frames);
}

std::optional<std::uint64_t> AudioEngine::cursor(const VoiceId id) const {
    const auto it = impl_->voices.find(id);
    if (it == impl_->voices.end()) return std::nullopt;
    ma_uint64 frame = 0;
    if (ma_sound_get_cursor_in_pcm_frames(&it->second->sound, &frame) != MA_SUCCESS) return std::nullopt;
    return static_cast<std::uint64_t>(frame);
}

bool AudioEngine::playing(const VoiceId id) const {
    const auto it = impl_->voices.find(id);
    return it != impl_->voices.end() && !ma_sound_at_end(&it->second->sound);
}

} // namespace openrts::audio
