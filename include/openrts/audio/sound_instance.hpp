// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <random>
#include <span>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/audio/sound_bank.hpp>
#include <openrts/formats/sound.hpp>

namespace openrts::audio {

using VoiceId = std::uint32_t;

enum class VoicePlayback : std::uint8_t {
    once,        // play to the end
    loop,        // loop the whole clip
    loop_region, // play into the clip's loop region and loop it (whole clip when it has none)
};

// How a voice is placed: flat (weather, environment), panned by direction
// only (world sounds: their scripts carry distance curves), or positional
// with distance rolloff (rolling stock: scripts rely on the engine's 3D
// attenuation, as RTS with DirectSound 3D buffers).
enum class VoiceSpace : std::uint8_t { flat, panned, positional };

// The sound mixer's categories (openRTS; the "Sound" settings, testers
// 2026-12-11: the dispatcher's voice lost under a running diesel): every
// voice and voice-chat stream is in one, heard at its category's volume
// times the master volume.
enum class SoundCategory : std::uint8_t {
    own_train,        // the train the player drives: its cars, its cab
    other_trains,     // every other train
    weather,          // rain, snow
    surroundings,     // the world's sounds: .ws sources, crossings, loading
    voice_general,    // the voice chat on the radio
    voice_dispatcher, // the voice chat: the dispatcher's
    voice_nearby,     // the voice chat: a player heard directly, aloud or a radio next to us
};
inline constexpr std::size_t sound_category_count = 7;
// The category of a script's sounds by whom it plays for (the trains' are
// set by the caller: which one is the player's changes).
[[nodiscard]] SoundCategory sound_category_of(formats::SoundOwner owner) noexcept;

// Where sound scripts send their voices: the miniaudio engine, or a recorder
// in tests. Positions are in scene coordinates.
class VoiceSink {
public:
    virtual ~VoiceSink() = default;
    // Returns 0 when the voice could not be started.
    virtual VoiceId play(std::shared_ptr<const AudioClip> clip, VoicePlayback playback, VoiceSpace space) = 0;
    // Leaves the loop: the voice plays to the end of its clip and finishes.
    virtual void release(VoiceId voice) = 0;
    virtual void stop(VoiceId voice) = 0;
    // volume 0..; pitch 1 = the clip's own rate.
    virtual void set(VoiceId voice, float volume, float pitch, const glm::vec3& position) = 0;
    [[nodiscard]] virtual bool playing(VoiceId voice) const = 0;
    // Moves a voice to `frame` of its clip (a looped voice starting
    // elsewhere than at its beginning).
    virtual void seek(VoiceId voice, std::uint64_t frame) {
        (void)voice;
        (void)frame;
    }
    // The frame of its clip a voice is at (RTS: the buffer's play cursor);
    // nullopt when the sink cannot tell.
    [[nodiscard]] virtual std::optional<std::uint64_t> cursor(VoiceId voice) const {
        (void)voice;
        return std::nullopt;
    }
    // The mixer's category the voice is heard in (SoundCategory).
    virtual void set_category(VoiceId voice, SoundCategory category) {
        (void)voice;
        (void)category;
    }
    // The voice rides with the listener (SoundInputs::with_listener): no
    // Doppler shift for it.
    virtual void set_with_listener(VoiceId voice, bool on) {
        (void)voice;
        (void)on;
    }
    // How fast the voice's source moves, m/s of game time, scene
    // coordinates (SoundInputs::velocity): its Doppler shift is reckoned
    // from it and the listener's (AudioEngine::set_listener), not from the
    // frames' distances.
    virtual void set_velocity(VoiceId voice, const glm::vec3& velocity) {
        (void)voice;
        (void)velocity;
    }
};

enum class SoundCamera : std::uint8_t { external, cab, passenger };

// One SoundSources point of the group as the listener hears it (RTS
// 0x44B6B4): its volume times the share of it that reaches the listener's
// room, and its distance from the listener, m.
struct SoundSourceLevel {
    float level = 1.0f;
    float distance = 0.0f;
};

// The trigger pairs' states as RTS keeps them for RTSIsSMSTriggerOn
// (SMSObject::PairedFlags, 0x4A87C8): bit p of `on` / `known` for pair p.
struct TriggerPairState {
    std::array<std::uint32_t, 4> on{}, known{};
};

// What a sound object reacts to in one update.
struct SoundInputs {
    std::array<float, formats::sound_variable_count> variables{};
    SoundCamera camera = SoundCamera::external;
    glm::vec3 position{}; // of the sound source, scene coordinates
    std::span<const std::uint32_t> discrete;    // trigger codes since the last update
    std::span<const formats::SoundEvent> events; // events since the last update
    // Every voice's volume times this: the share of the sound that gets into
    // the listener's room (RTS 0x44AB7C with 0x5143DC; docs/sound.md).
    float gain = 1.0f;
    // The head out of a window: streams without AllowStreamOnWindowCamera
    // are silent (RTS 0x4A78A0, sound object flag 0x200).
    bool window = false;
    // The group's SoundSources, by index; empty: streams play at their own
    // volume. A stream with Sources plays at the loudest of its points, each
    // through the stream's Attenuation over its distance (0x44B6B4).
    std::span<const SoundSourceLevel> sources;
    // Heard at the listener (the cab's own script, a library sound in the
    // car): its voices are not placed. RTS places no sound at all (buffers
    // without pan or 3-D, 0x4AA178); a source at the listener's head, a
    // frame's travel away from it while the train moves, would be panned
    // and lose up to half its power by turns (miniaudio's spatializer).
    bool at_listener = false;
    // The source rides with the listener (the train he is in): its voices
    // get no Doppler shift. The distance to them changes only by the
    // frames' noise, and a pitch a percent off by turns put the same horn
    // or loop from the car's outside script out of step with the cab's own
    // (a flanger, testers 2026-12-05).
    bool with_listener = false;
    // The source's velocity, m/s of game time, scene coordinates (a car's:
    // its heading times its speed from the simulation; zero: standing).
    // The Doppler shift goes by it, so neither the frames' times nor the
    // time's acceleration change it (testers 2026-12-19).
    glm::vec3 velocity{};
    // RTS sound object flag 0x20 (.ws sources and level crossings, 0x41B6D0
    // and 0x4210D9): every stream fades with the distance variable by its
    // Attenuation, the default rule when it has none (0x4A7764), unless its
    // volume curve is controlled by the distance (0x4A78A0).
    bool fades_with_distance = false;
    // Night or day for ORTSDay_Trigger / ORTSNight_Trigger (openRTS); none:
    // the caller does not tell, neither fires.
    std::optional<bool> night;

    [[nodiscard]] float& operator[](formats::SoundVariable variable) {
        return variables[static_cast<std::size_t>(variable)];
    }
};

// Runs one ScalabiltyGroup of a sound script: activation, triggers, curves,
// loops and one-shots. Semantics: docs/sound.md.
class SoundInstance {
public:
    using ClipLookup = std::function<std::shared_ptr<const AudioClip>(const std::string& file)>;

    SoundInstance(std::shared_ptr<const formats::SoundScript> script, const formats::SoundGroup& group,
                  formats::SoundOwner owner, ClipLookup clips, std::uint32_t seed);
    SoundInstance(const SoundInstance&) = delete;
    SoundInstance& operator=(const SoundInstance&) = delete;
    SoundInstance(SoundInstance&&) noexcept;
    SoundInstance& operator=(SoundInstance&&) noexcept;
    ~SoundInstance();

    void update(float dt, const SoundInputs& inputs, VoiceSink& sink);
    // Stops every voice (deactivation, unloading). As RTS (0x4A9CF4), the
    // loop each stream was playing is remembered with its position and
    // starts again there when the group activates again (0x4A9BA8).
    void stop(VoiceSink& sink);
    // Off for the caller's reason (a SingleWagon library's sound with the
    // camera out of its car, the F3 view's copy of it with the camera
    // back in the cab): stopped as by a deactivation, and the codes that
    // come meanwhile kept for the next activation, as an inactive group
    // keeps them (catch_up). Until 2026-12-05 they were dropped: an ЭПК
    // whistle started in one view and released in the other went on for
    // ever where it had started (testers: the ЭП20's БЛОК outside).
    void hold(std::span<const std::uint32_t> codes, VoiceSink& sink);
    // Fetches every clip the group can play, so the first update does not
    // decode files while voices already started elsewhere keep playing (one
    // car of a train running ahead of the others).
    void preload();
    // StartLoop voices (whole-clip loops) begin at a random frame instead of
    // the first: the same loop on many cars of a train does not add up in
    // phase (one loud point, comb filtering). openRTS choice; RTS starts its
    // buffers at 0 (PROBABLE, docs/sound.md).
    // StartLoopRelease attacks begin up to a quarter of a second in only when
    // another car (`car`: the car's sounds share it; 0 this instance alone)
    // started the same clip in the same tenth of a second.
    void set_random_loop_phase(bool on, std::uint64_t car = 0) noexcept {
        random_loop_phase_ = on;
        loop_phase_car_ = car;
    }
    // Logs what the streams do (starts, ignored starts, restarts, dropped
    // one-shots, releases and jumps, the group going on and off) to stderr,
    // each line starting with `label` (OPENRTS_SOUND_TRACE in the viewer).
    void set_trace(std::string label) { trace_ = std::move(label); }
    // The mixer's category of its voices (at first by its owner,
    // sound_category_of): those playing move to it at the next update.
    void set_category(SoundCategory category) noexcept { category_ = category; }
    [[nodiscard]] SoundCategory category() const noexcept { return category_; }

    [[nodiscard]] bool active() const noexcept { return active_; }
    // The whole state as a network sends it (RTS 0x463A): per stream the
    // trigger whose loop plays, + 1 (0 none), with the stream's Volume and
    // trigger count.
    struct StreamState {
        std::uint32_t current{};
        float volume = 1.0f;
        std::uint32_t triggers{};
    };
    [[nodiscard]] std::vector<StreamState> stream_states() const;
    // A stream's state as a scenario reads it (SMSStream, RTS's
    // activity_WagonStateVariables): the trigger that last started a sound
    // in it, + 1, while a sound of it plays (a one-shot too); 0 when silent.
    [[nodiscard]] std::uint32_t stream_sounding(std::size_t stream) const;
    // Another client's whole state: a stream with a current trigger plays
    // it at the next active update (RTS 0x4A8C00 restarts the stream on it;
    // an inactive object keeps it for when it wakes).
    void restore(const std::vector<std::uint32_t>& current);
    // Another client's state set right (openRTS's openrts_car_view,
    // 2026-11-29): per stream its trigger + 1, 0 silent, `leave` as it is.
    // Unlike restore, a stream the owner has silent is stopped: a release
    // missed (the train beyond 3 km then, its DLL frozen) left a horn
    // sounding for ever.
    static constexpr std::uint32_t leave = 0xFFFFFFFFu;
    void sync(const std::vector<std::uint32_t>& current);
    // The trigger pairs' states; none before the object's first pair code
    // (RTS allocates PairedFlags then).
    [[nodiscard]] std::optional<TriggerPairState> trigger_pairs() const;
    // The discrete codes the last update let through its trigger pairs (the
    // codes queued while it was off too, at its activation): what a network
    // game sends of this object. A DLL that posts a pair's On code every step
    // while the pair is on has it sent once, as rts1.exe (its ED9M sent 27
    // codes in 10 s where openRTS sent every one, 600).
    [[nodiscard]] const std::vector<std::uint32_t>& passed() const noexcept { return passed_; }
    [[nodiscard]] std::size_t voices() const noexcept;
    [[nodiscard]] const formats::SoundGroup& group() const noexcept { return *group_; }

private:
    struct Stream;
    // update() without the streams' audible marks, set after it.
    void update_streams(float dt, const SoundInputs& raw_inputs, VoiceSink& sink);
    void activate(const SoundInputs& inputs, VoiceSink& sink);
    void fire(Stream& stream, std::size_t trigger, float volume, const SoundInputs& inputs, VoiceSink& sink);
    // The codes through the trigger pairs (their states kept): those that pass.
    [[nodiscard]] std::vector<std::uint32_t> pass_pairs(const std::vector<std::uint32_t>& incoming);
    // Codes (and the PostTrigger codes waiting) through the pairs into the
    // queue an inactive object keeps (RTS: 96 entries).
    // Returns the codes that passed the pairs.
    std::vector<std::uint32_t> queue_codes(std::span<const std::uint32_t> codes);
    // An inactive group's update: its codes queued, then the variable
    // triggers its values crossed since the last update (crossings()).
    // Its codes are passed() as they come (the network sends them then,
    // RTS 0x424488), not at the activation: until 2026-12-07 another
    // player heard the ЧМЭ2's prelube and start when its engineer stepped
    // out of the cab, long after.
    void follow_off(const SoundInputs& inputs);
    // The variable triggers (but Distance's) the values crossed since the
    // group last saw them, into the queue after the codes as states to take
    // at the activation (RTS 0x4A8284 runs an object's variable triggers
    // after its codes; for one that is off 0x4A8C00 takes their states
    // only). Until 2026-12-07 an inactive group did not follow its
    // variables: the ЧМЭ2 started from the cab, its exterior start loop
    // (code 193, let go at Variable4 past 190) went on for ever when the
    // engineer stepped out, its idle loops (Variable4 past 190) silent
    // (testers).
    void crossings(const SoundInputs& inputs);
    // The queue held within its sizes: 96 codes (RTS), 192 crossings; the
    // oldest go first.
    void trim_queue();
    // Each code to the running streams' enabled discrete triggers.
    void run_codes(const std::vector<std::uint32_t>& codes, const SoundInputs& inputs, VoiceSink& sink);
    // The codes queued while inactive, at the activation: as states only
    // (catching_up_), then each stream's loop as they left it.
    void catch_up(const SoundInputs& inputs, VoiceSink& sink);
    [[nodiscard]] bool camera_listed(const formats::SoundActivation& activation, SoundCamera camera) const;

    std::shared_ptr<const formats::SoundScript> script_;
    const formats::SoundGroup* group_;
    ClipLookup clips_;
    std::mt19937 random_;
    std::vector<Stream> streams_;
    formats::SoundOwner owner_;
    std::array<float, formats::sound_variable_count> previous_{};
    bool has_previous_ = false;
    std::vector<std::int8_t> pair_state_; // DiscreteTriggerPairs: -1 not known yet, 0 off, 1 on
    bool pairs_seen_ = false;             // a pair code came (RTS: PairedFlags allocated)
    std::vector<std::uint32_t> posted_; // PostTrigger codes for the next update
    std::vector<std::uint32_t> passed_; // passed(): the last update's codes through the pairs
    // SetVariableValue / IncreaseVariableValue: replace the input from then on.
    std::array<std::optional<float>, formats::sound_variable_count> overrides_{};
    bool active_ = false;
    bool activated_once_ = false; // Initial_Triggers fire on the first activation only
    // The time of day the ORTSDay / ORTSNight triggers last fired for (none yet).
    std::optional<bool> night_fired_;
    // Discrete codes that came while inactive: RTS keeps them in the object's
    // 96-entry queue and runs them at its next active update; openRTS takes
    // only the states they leave (catch_up).
    std::vector<std::uint32_t> queued_;
    // In queued_, a variable trigger crossed while off: this bit, the
    // stream << 16, the trigger (crossings()).
    static constexpr std::uint32_t crossed_mark = 0x80000000u;
    // The variables as the group last saw them while off (from the last
    // active update when it went off); none before its first update.
    std::array<float, formats::sound_variable_count> off_previous_{};
    bool off_tracked_ = false;
    bool catching_up_ = false; // fire(): states only, no sound
    bool activating_ = false;  // fire() from activate(): the loops found going on
    float activated_at_ = -1.0e9f; // clock_ when the group last came on
    std::vector<std::uint32_t> restore_; // restore(): per stream, trigger + 1
    std::vector<std::uint32_t> sync_;    // sync(): per stream, trigger + 1, 0 silent, leave
    bool random_loop_phase_ = false;
    std::uint64_t loop_phase_car_ = 0; // set_random_loop_phase's car
    std::string trace_; // set_trace: empty, none
    SoundCategory category_ = SoundCategory::surroundings;
    SoundCategory voices_category_ = SoundCategory::surroundings; // the one its playing voices were put in
    float clock_ = 0.0f; // s of updates, for the trace
    void note(std::size_t stream, const std::string& what) const;
};

// Value of a curve at `x`: linear between points, clamped at the ends.
[[nodiscard]] float evaluate_curve(const formats::SoundCurve& curve, float x);

// A stream's Attenuation ( D1 D2 type ) at `distance` m (RTS 0x4A7764):
// type 1 falls from 1 to 0.5 / D1 at D2, then as D2 / distance; type 2 is
// D1 - distance / D2 down to 0; any other type halves at 50 m (or at a fifth
// of `deactivation` when that is below 250 m) and falls as 1 / distance
// beyond.
[[nodiscard]] float attenuation_gain(const formats::SoundAttenuation& attenuation, float distance,
                                     float deactivation = 0.0f);

} // namespace openrts::audio
