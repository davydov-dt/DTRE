// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include <glm/vec3.hpp>

#include <openrts/audio/sound_instance.hpp>

namespace openrts::audio {

// Sound output through a miniaudio engine on the default playback device.
// Each voice is a miniaudio sound node reading a decoded clip in place; the
// node graph is where later effects (spatial audio) attach.
//
// Scene coordinates are MSTS (left-handed); positions are mirrored in X for
// miniaudio's right-handed space, as the renderer mirrors the camera.
// Volume follows the scripts' curves only: miniaudio distance attenuation is
// off, spatialisation gives direction.
struct AudioEngineOptions {
    // Voices heard at once. The silent ones held (AudioEngine::set) take no
    // place: a big station's standing cars hold hundreds of looping voices
    // within their scripts' 500 m, unheard.
    std::uint32_t max_voices = 1024;
    // All voices, held ones too: only against voices never let go.
    std::uint32_t max_held_voices = 8192;
    // Without a device the engine is rendered with render(): tests, offline mixing.
    bool device = true;
    std::uint32_t channels = 2;       // offline only
    std::uint32_t sample_rate = 48000; // offline only
    // The rate mixed at, at most (a device's own rate below it is kept).
    // Every voice is resampled to it, so a device set to 192 kHz had cost
    // four times what a 48 kHz one does; no sound of RTS is above 48 kHz.
    // Windows turns the mix into the device's rate, once.
    std::uint32_t most_rate = 48000;
};

// Distance (m) up to which positional voices play at full volume; beyond it
// they fall off as reference / distance. openRTS choice: RTS places no sound
// (docs/sound.md), its rolling stock fades only by its scripts' curves.
inline constexpr float positional_reference_distance = 15.0f;

// How far a voice placed in space is panned (openRTS: RTS pans nothing):
// straight ahead or behind both sides at full level, as RTS plays every
// sound; fully to one side the other side at 1 - pan_depth.
inline constexpr float pan_depth = 0.7f;

// The Doppler factor on a sound's pitch for the speed (m/s) its distance to
// the listener grows at (negative: it comes closer): c / (c + v), the speed
// held within +-90 m/s.
inline constexpr float speed_of_sound = 343.0f;
[[nodiscard]] float doppler_pitch(float receding_speed) noexcept;
// The dead zone (openRTS): a receding speed below 1 m/s counts as none, from
// 3 m/s as it is, smoothly between (a few tenths of a per cent of pitch
// wavering from a camera's sway or a curve's angles are not heard as a
// Doppler shift; testers 2026-12-19).
[[nodiscard]] float doppler_dead_zone(float receding_speed) noexcept;

class AudioEngine final : public VoiceSink {
public:
    explicit AudioEngine(const AudioEngineOptions& options = {});
    ~AudioEngine() override;
    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    [[nodiscard]] bool ok() const noexcept;
    [[nodiscard]] const std::string& error() const noexcept;

    // The listener (the camera): where, facing what, and how fast it moves,
    // m/s of game time (the car it rides with: the cab's, the car view's,
    // the train followed; zero for a free camera or a man on the ground).
    // Put 30 m away at once or its velocity changed by 5 m/s at once (a
    // camera switched): the voices' Doppler smoothing starts over.
    void set_listener(const glm::vec3& position, const glm::vec3& forward, const glm::vec3& velocity = glm::vec3{0.0f});
    void set_volume(float volume);
    [[nodiscard]] float volume() const noexcept; // as set, without the background's factor
    // The mixer (openRTS): a category's volume, a factor on its voices and
    // streams under the master volume (set_volume); 1 as they are, up to 4
    // (the voice chat's over a loud cab).
    void set_category_volume(SoundCategory category, float volume);
    [[nodiscard]] float category_volume(SoundCategory category) const noexcept;
    // Every category but the voice chat's at this factor (1: as they are):
    // the train, the weather, the world lowered while someone talks (the
    // voice chat sets it, smoothed; testers 2026-12-12: the dispatcher at
    // 300 % still lost under a diesel).
    void set_ducking(float factor);
    void set_category(VoiceId voice, SoundCategory category) override;
    // A factor on the volume while the game's window is in the background
    // (the viewer's "Sound in the background"): 1 plays on as in front.
    void set_background_gain(float gain);
    // Frames the output has taken since it started (a device's clock).
    [[nodiscard]] std::uint64_t played_frames() const noexcept;
    // Stops the output (every voice holds where it is) or starts it again.
    void set_paused(bool paused);
    [[nodiscard]] bool paused() const noexcept;
    // Releases finished voices; call once per frame.
    void update();
    // openRTS (beyond RTS, the "Doppler effect" sound setting): a voice
    // placed in space comes higher while its distance to the listener
    // shrinks, lower while it grows (doppler_pitch).
    void set_doppler(bool on) noexcept { doppler_ = on; }
    void set_with_listener(VoiceId voice, bool on) override;
    // The shift goes by the source's velocity against the listener's along
    // the line between them (both from the simulation, game time: neither
    // the frames' times nor a camera's sway change it), through the dead
    // zone, smoothed over 0.1 s; a new voice starts at its own at once. A
    // voice never given a velocity has one from its positions.
    void set_velocity(VoiceId voice, const glm::vec3& velocity) override;
    // The smoothing of every voice starts over (a camera switched).
    void reset_doppler() noexcept;
    // The Doppler factor on the voice's pitch at its last set (1: none).
    [[nodiscard]] float doppler_of(VoiceId voice) const;
    [[nodiscard]] bool doppler() const noexcept { return doppler_; }
    // openRTS (the "Echo" sound setting): how much the voices placed in
    // space reverberate, 0 none .. 1 deep in a tunnel (EchoNode); eased.
    void set_echo(float amount) noexcept;
    [[nodiscard]] float echo() const noexcept;
    void seek(VoiceId voice, std::uint64_t frame) override;
    [[nodiscard]] std::optional<std::uint64_t> cursor(VoiceId voice) const override;
    [[nodiscard]] std::size_t active_voices() const noexcept;
    // The voices the mixer plays (not held silent): max_voices of them.
    [[nodiscard]] std::size_t audible_voices() const noexcept;
    // Offline engines: mixes `frames` interleaved float frames into `out`.
    void render(float* out, std::uint64_t frames);
    // Offline engines (the viewer's --sound-offline): mixes so many seconds
    // and keeps the output's level (output_level), so that the voices play
    // on and end as with a device, nothing heard. With a device: nothing.
    void advance(double seconds);
    // The last advance's output, all channels: its RMS and its peak (0..1+).
    struct OutputLevel {
        float rms = 0.0f;
        float peak = 0.0f;
        std::uint64_t frames = 0; // mixed by advance since the start
    };
    [[nodiscard]] OutputLevel output_level() const noexcept;
    // The device's output as opened (offline engines: none).
    struct Output {
        std::string system;            // WASAPI, ...
        std::uint32_t device_rate = 0; // the device's own, Hz
        std::uint32_t rate = 0;        // mixed at, Hz
        std::uint32_t channels = 0;
        std::uint32_t period = 0;      // frames mixed at once, at `rate`
        std::uint32_t periods = 0;     // held by the device
    };
    [[nodiscard]] std::optional<Output> output() const;
    // How the output has kept up since the last call: less sound mixed than
    // time went by is heard as a voice in shreds.
    struct Load {
        double seconds = 0.0;    // of time
        double mixed = 0.0;      // of sound
        double busy_ms = 0.0;    // a period's mixing, the mean
        double longest_ms = 0.0; // the longest
        double period_ms = 0.0;  // what a period plays
    };
    [[nodiscard]] Load take_load();
    // The volume the mixer plays a voice at now: its own (set: v^1.5)
    // times its category's (and the ducking), before the master volume;
    // -1 when there is no such voice.
    [[nodiscard]] float voice_volume(VoiceId voice) const;
    // The master volume as heard: set_volume's times the background's factor.
    [[nodiscard]] float master_volume() const noexcept { return volume_ * background_gain_; }

    // Streams (the voice chat's talks, audio/voice.hpp): mono samples at
    // `rate` pushed as they come, played flat in the mix (not placed, no
    // echo). A stream waits until `prime` samples are in before it plays,
    // and again whenever it runs dry, unless its talk is ending
    // (end_stream: what it has plays out). 0: none (no sound).
    using StreamId = std::uint32_t;
    StreamId open_stream(std::uint32_t rate, std::size_t prime);
    // false: no room (more than two seconds behind): the samples are dropped.
    bool push_stream(StreamId stream, const float* samples, std::size_t count);
    void end_stream(StreamId stream, bool ending);
    // Whether it plays now, not waiting for its `prime`.
    [[nodiscard]] bool stream_playing(StreamId stream) const;
    void set_stream_volume(StreamId stream, float volume);
    // Its category in the mixer: voice_general until set.
    void set_stream_category(StreamId stream, SoundCategory category);
    // A stream placed in space (a voice heard directly, not by radio; call
    // after set_stream_volume and as the listener moves): panned by its
    // side; none: flat. Its loudness is the caller's (the chat's goes by the
    // server's distance: the place it has lags a moving speaker).
    void set_stream_place(StreamId stream, const std::optional<glm::vec3>& position);
    [[nodiscard]] std::size_t stream_queued(StreamId stream) const;
    void close_stream(StreamId stream);

    VoiceId play(std::shared_ptr<const AudioClip> clip, VoicePlayback playback, VoiceSpace space) override;
    void release(VoiceId voice) override;
    void stop(VoiceId voice) override;
    // A looping voice set silent is held where it is (the mixer skips it:
    // silent voices had cost as much as playing ones; nor does it take a
    // place of max_voices) and goes on from there once it is heard again,
    // when a place is free (else it waits, silent); a one-shot plays on.
    void set(VoiceId voice, float volume, float pitch, const glm::vec3& position) override;
    [[nodiscard]] bool playing(VoiceId voice) const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool paused_ = false;
    bool doppler_ = false;
    float volume_ = 1.0f;
    float background_gain_ = 1.0f;
};

} // namespace openrts::audio
