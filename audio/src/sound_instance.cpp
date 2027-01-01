// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/audio/sound_instance.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <limits>
#include <mutex>
#include <optional>
#include <vector>

namespace openrts::audio {

using formats::SoundActionKind;
using formats::SoundTriggerKind;

namespace {

// The StartLoopRelease attacks started lately by the instances with a
// random loop phase: their clip, their car (set_random_loop_phase), when.
struct AttackStart {
    const AudioClip* clip = nullptr;
    std::uint64_t car = 0;
    std::chrono::steady_clock::time_point at;
};
std::mutex attack_mutex;
std::vector<AttackStart> attack_starts;

// Whether another car started `clip` within the last tenth of a second (two
// sections' engines in one frame); this start is noted either way.
bool another_car_started(const AudioClip* clip, const std::uint64_t car) {
    const auto now = std::chrono::steady_clock::now();
    const std::lock_guard lock(attack_mutex);
    std::erase_if(attack_starts, [&](const AttackStart& s) { return now - s.at > std::chrono::milliseconds(100); });
    const bool found = std::any_of(attack_starts.begin(), attack_starts.end(),
                                   [&](const AttackStart& s) { return s.clip == clip && s.car != car; });
    attack_starts.push_back({clip, car, now});
    return found;
}

// A loop let go in its attack (a horn tapped): the last place of the part
// after its region where it is as loud as at frame `at` (within 3 dB, over
// 20 ms), the region's end when it is nowhere so loud. None: no such part,
// or a longer one than a horn's or a whistle's (a machine running down), or
// nothing heard yet.
std::optional<std::uint64_t> place_as_loud(const AudioClip& clip, const std::uint64_t at) {
    const std::uint64_t channels = clip.channels, rate = clip.sample_rate;
    if (!clip.has_loop() || channels == 0 || rate == 0 || at == 0 || at >= clip.loop_start || clip.loop_end >= clip.frames
        || clip.samples.size() < clip.frames * channels || clip.frames - clip.loop_end > 4 * rate)
        return std::nullopt;
    const auto window = (std::max<std::uint64_t>)(rate / 50, 1);
    const auto power = [&](const std::uint64_t from, const std::uint64_t to) {
        double sum = 0.0;
        for (auto i = from * channels; i < to * channels; ++i) sum += static_cast<double>(clip.samples[i]) * clip.samples[i];
        return to > from ? sum / static_cast<double>((to - from) * channels) : 0.0;
    };
    const double now = power(at > window ? at - window : 0, at);
    if (now <= 1e-10) return std::nullopt;
    const auto step = (std::max<std::uint64_t>)(window / 4, 1);
    for (auto end = clip.frames; end >= clip.loop_end + window; end -= step)
        if (power(end - window, end) >= 0.5 * now) return end - window;
    return clip.loop_end;
}

} // namespace

float evaluate_curve(const formats::SoundCurve& curve, const float x) {
    const auto& points = curve.points;
    if (points.empty()) return 1.0f;
    if (x <= points.front().first) return points.front().second;
    for (std::size_t i = 1; i < points.size(); ++i) {
        const auto& [x1, y1] = points[i];
        if (x <= x1) {
            const auto& [x0, y0] = points[i - 1];
            if (x1 <= x0) return y1;
            return y0 + (y1 - y0) * (x - x0) / (x1 - x0);
        }
    }
    return points.back().second;
}

float attenuation_gain(const formats::SoundAttenuation& attenuation, const float distance, const float deactivation) {
    const float d = (std::max)(distance, 0.0f);
    const float d1 = attenuation.scale, d2 = attenuation.distance;
    if (attenuation.type == 1) {
        const float half = d1 == 0.0f ? 0.5f : 0.5f / d1;
        if (d2 <= 0.0f) return 1.0f;
        return d <= d2 ? 1.0f - half * d / d2 : half * d2 / d;
    }
    if (attenuation.type == 2) return d2 > 0.0f ? (std::max)(d1 - d / d2, 0.0f) : 0.0f;
    float knee = 50.0f;
    if (deactivation != 0.0f && deactivation < 250.0f) knee = 0.004f * deactivation * 50.0f;
    if (knee <= 0.0f) return 1.0f;
    return 0.5f * (d <= knee ? 2.0f - d / knee : knee / d);
}

struct SoundInstance::Stream {
    struct Voice {
        VoiceId id{};
        float volume = 1.0f; // Volume_Min_Max pick
        std::shared_ptr<const AudioClip> clip;
        float fade_in = 0.0f;   // seconds to full volume after start
        float fade_out = 0.0f;  // seconds from full to silent after release
        float age = 0.0f;
        float released = -1.0f; // age when released with a fade, else < 0
        std::uint64_t start_frame = 0; // where a loop began in its clip
        std::string file;              // for the trace
        bool told = false;             // the trace has the volume it started at
        bool region = false;           // looping its clip's loop region (StartLoopRelease with cue points)
        // A PlayOneShot of several files selected in order (RTS 0x4A8C00,
        // 0x4A7C64): its files one after another, the stream busy till the
        // last has played; the action and the next file, the voice's space.
        const formats::SoundAction* chain = nullptr;
        std::size_t next_file = 0;
        VoiceSpace space = VoiceSpace::flat;

        // Fade factor at the current age; 0 once a fade-out has ended.
        [[nodiscard]] float fade() const {
            float factor = fade_in > 0.0f ? (std::min)(age / fade_in, 1.0f) : 1.0f;
            if (released >= 0.0f) factor *= (std::max)(1.0f - (age - released) / fade_out, 0.0f);
            return factor;
        }
    };

    const formats::SoundStream* definition = nullptr;
    bool running = true; // EnableStream / DisableStream / SuspendStream
    std::vector<bool> enabled;
    std::vector<float> countdown;      // random triggers: seconds
    std::vector<std::size_t> sequence; // next file of sequential selections, per trigger
    Voice loop;
    std::vector<Voice> one_shots;
    // The stream's volume (RTS stream state +36): its Volume at the start,
    // replaced by SetStreamVolume and by a random trigger's Volume_Min_Max
    // (0x4A8284, 0x4A7C64), times the curve (0x4A78A0).
    float volume = 1.0f;
    // The trigger whose StartLoop / StartLoopRelease is this stream's loop
    // (RTS: the stream state's current trigger and its flag bit 0), and,
    // after a deactivation, the frame to resume the loop at.
    std::optional<std::size_t> current;
    std::optional<std::uint64_t> resume_frame;
    // The trigger that last fired, and whether a sound of the stream plays
    // (stream_sounding: a scenario's SMSStream).
    std::optional<std::size_t> sounding;
    bool audible = false;
};

SoundCategory sound_category_of(const formats::SoundOwner owner) noexcept {
    switch (owner) {
    case formats::SoundOwner::environment: return SoundCategory::weather;
    case formats::SoundOwner::player_train: return SoundCategory::own_train;
    case formats::SoundOwner::train:
    case formats::SoundOwner::car: return SoundCategory::other_trains;
    case formats::SoundOwner::world: break;
    }
    return SoundCategory::surroundings;
}

SoundInstance::SoundInstance(std::shared_ptr<const formats::SoundScript> script, const formats::SoundGroup& group,
                             const formats::SoundOwner owner, ClipLookup clips, const std::uint32_t seed)
    : script_(std::move(script)), group_(&group), clips_(std::move(clips)), random_(seed), owner_(owner) {
    for (const auto& definition : group.streams) {
        Stream stream;
        stream.definition = &definition;
        stream.enabled.assign(definition.triggers.size(), true);
        stream.countdown.assign(definition.triggers.size(), 0.0f);
        stream.sequence.assign(definition.triggers.size(), 0);
        streams_.push_back(std::move(stream));
    }
    pair_state_.assign(group.trigger_pairs.size(), -1);
    category_ = voices_category_ = sound_category_of(owner);
}

SoundInstance::SoundInstance(SoundInstance&&) noexcept = default;
SoundInstance& SoundInstance::operator=(SoundInstance&&) noexcept = default;
SoundInstance::~SoundInstance() = default;

std::uint32_t SoundInstance::stream_sounding(const std::size_t stream) const {
    if (stream >= streams_.size()) return 0;
    const auto& s = streams_[stream];
    return s.audible && s.sounding ? static_cast<std::uint32_t>(*s.sounding) + 1u : 0u;
}

std::vector<SoundInstance::StreamState> SoundInstance::stream_states() const {
    std::vector<StreamState> out;
    out.reserve(streams_.size());
    for (const auto& stream : streams_) {
        StreamState s;
        s.current = stream.current ? static_cast<std::uint32_t>(*stream.current) + 1u : 0u;
        s.volume = stream.definition->volume;
        s.triggers = static_cast<std::uint32_t>(stream.definition->triggers.size());
        out.push_back(s);
    }
    return out;
}

void SoundInstance::restore(const std::vector<std::uint32_t>& current) {
    restore_ = current;
}

void SoundInstance::sync(const std::vector<std::uint32_t>& current) {
    sync_ = current;
}

std::size_t SoundInstance::voices() const noexcept {
    std::size_t count = 0;
    for (const auto& stream : streams_) count += stream.one_shots.size() + (stream.loop.id ? 1 : 0);
    return count;
}

bool SoundInstance::camera_listed(const formats::SoundActivation& activation, const SoundCamera camera) const {
    switch (camera) {
    case SoundCamera::cab:
        return activation.cab_camera;
    case SoundCamera::passenger:
        return activation.passenger_camera;
    case SoundCamera::external:
        return activation.external_camera;
    }
    return false;
}

std::optional<TriggerPairState> SoundInstance::trigger_pairs() const {
    if (!pairs_seen_) return std::nullopt;
    TriggerPairState out;
    for (std::size_t p = 0; p < pair_state_.size() && p < 128; ++p) {
        if (pair_state_[p] < 0) continue;
        const std::uint32_t bit = 1u << (p & 31);
        out.known[p >> 5] |= bit;
        if (pair_state_[p] == 1) out.on[p >> 5] |= bit;
    }
    return out;
}

void SoundInstance::stop(VoiceSink& sink) {
    for (auto& stream : streams_) {
        // A playing loop is remembered with its position (RTS 0x4A9A84 keeps
        // the current trigger of a looping stream and stores the buffer
        // position); anything else is forgotten.
        stream.resume_frame.reset();
        if (stream.loop.id && stream.current && sink.playing(stream.loop.id) && stream.loop.clip &&
            stream.loop.clip->frames > 0) {
            const auto played = static_cast<std::uint64_t>(stream.loop.age * static_cast<float>(stream.loop.clip->sample_rate));
            const auto& clip = *stream.loop.clip;
            const std::uint64_t at = stream.loop.start_frame + played;
            // A StartLoopRelease past its start goes round its loop region,
            // not the whole file: taken round the file it came back in its
            // start part, which played again when the group came on (the
            // ChS7's fans starting anew on coming back into the cab from
            // the outside view, testers 2026-11-23).
            if (stream.loop.region && clip.has_loop() && at >= clip.loop_end)
                stream.resume_frame = clip.loop_start + (at - clip.loop_start) % (clip.loop_end - clip.loop_start);
            else
                stream.resume_frame = at % clip.frames;
        } else {
            stream.current.reset();
        }
        if (stream.loop.id) sink.stop(stream.loop.id);
        for (const auto& voice : stream.one_shots) sink.stop(voice.id);
        stream.loop = {};
        stream.one_shots.clear();
    }
    active_ = false;
    // The crossings while off count from what the variable triggers last
    // saw (crossings()).
    off_previous_ = previous_;
    off_tracked_ = has_previous_;
    has_previous_ = false;
}

std::vector<std::uint32_t> SoundInstance::queue_codes(const std::span<const std::uint32_t> codes) {
    std::vector<std::uint32_t> incoming(codes.begin(), codes.end());
    incoming.insert(incoming.end(), posted_.begin(), posted_.end());
    posted_.clear();
    const auto kept = pass_pairs(incoming);
    queued_.insert(queued_.end(), kept.begin(), kept.end());
    trim_queue();
    return kept;
}

void SoundInstance::follow_off(const SoundInputs& inputs) {
    const auto kept = queue_codes(inputs.discrete);
    passed_.insert(passed_.end(), kept.begin(), kept.end());
    crossings(inputs);
}

void SoundInstance::crossings(const SoundInputs& inputs) {
    if (off_tracked_) {
        for (std::size_t s = 0; s < streams_.size() && s < 0x8000; ++s) {
            const auto& triggers = streams_[s].definition->triggers;
            for (std::size_t i = 0; i < triggers.size() && i < 0x10000; ++i) {
                const auto& trigger = triggers[i];
                // Distance: the activation takes it as from outside.
                if (trigger.kind != SoundTriggerKind::variable || trigger.variable == formats::SoundVariable::unknown ||
                    trigger.variable == formats::SoundVariable::distance)
                    continue;
                const auto index = static_cast<std::size_t>(trigger.variable);
                const float previous = off_previous_[index];
                const float current = inputs.variables[index];
                const bool crossed = trigger.increase ? previous < trigger.threshold && current >= trigger.threshold
                                                      : previous > trigger.threshold && current <= trigger.threshold;
                if (crossed) queued_.push_back(crossed_mark | static_cast<std::uint32_t>(s << 16) | static_cast<std::uint32_t>(i));
            }
        }
        trim_queue();
    }
    off_previous_ = inputs.variables;
    off_tracked_ = true;
}

void SoundInstance::trim_queue() {
    for (const bool crossing : {false, true}) {
        const auto ours = [&](const std::uint32_t entry) { return ((entry & crossed_mark) != 0) == crossing; };
        auto extra = static_cast<std::ptrdiff_t>(std::count_if(queued_.begin(), queued_.end(), ours)) - (crossing ? 192 : 96);
        for (auto it = queued_.begin(); extra > 0 && it != queued_.end();) {
            if (ours(*it)) {
                it = queued_.erase(it);
                --extra;
            } else {
                ++it;
            }
        }
    }
}

void SoundInstance::hold(const std::span<const std::uint32_t> codes, VoiceSink& sink) {
    if (active_) {
        if (!trace_.empty()) note(SIZE_MAX, "group off (held by its owner)");
        stop(sink);
    }
    // Only the codes this group hears (a discrete trigger's, a pair's): a
    // DLL's library posting its other codes every step pushed the
    // whistle's Off out of the 96 places within two seconds. Not so for
    // an inactive group (update): its passed codes go over the network,
    // where the other client may pick another group of the script.
    std::vector<std::uint32_t> heard;
    for (const auto code : codes) {
        bool listened = false;
        for (const auto& stream : streams_) {
            for (const auto& trigger : stream.definition->triggers)
                if (trigger.kind == SoundTriggerKind::discrete && trigger.code == code) listened = true;
            if (listened) break;
        }
        for (const auto& pair : group_->trigger_pairs) {
            if (listened) break;
            for (const auto* list : {&pair.on, &pair.off, &pair.halt})
                if (std::find(list->begin(), list->end(), code) != list->end()) listened = true;
        }
        if (listened) heard.push_back(code);
    }
    (void)queue_codes(heard);
}

void SoundInstance::activate(const SoundInputs& inputs, VoiceSink& sink) {
    active_ = true;
    activating_ = true;
    activated_at_ = clock_;
    struct Done {
        bool& flag;
        ~Done() { flag = false; }
    } done{activating_};
    if (!trace_.empty()) note(SIZE_MAX, activated_once_ ? "group on again" : "group on");
    // openRTS (RTS 0x4A9BA8 waits a random trigger's minimum delay again,
    // its first activation a whole delay): a random trigger comes in part
    // of its way through a delay, as if the group had played all along. A
    // wagon's run is random one-shots every 1 to 5 s
    // (evfr_tanker.sms): the cars near a camera put at the train's end
    // (F3) were silent a second or more (2026-11-28).
    const auto mid_delay = [&](const formats::SoundTrigger& trigger) {
        std::uniform_real_distribution<float> pick(0.0f, (std::max)(trigger.minimum, trigger.maximum));
        return pick(random_);
    };
    if (activated_once_) {
        // Again: the loops that played when the group went off start where
        // they were; trigger and stream states stay as they were.
        for (auto& stream : streams_) {
            const auto& triggers = stream.definition->triggers;
            for (std::size_t i = 0; i < triggers.size(); ++i) {
                if (triggers[i].kind == SoundTriggerKind::random) stream.countdown[i] = mid_delay(triggers[i]);
            }
        }
        catch_up(inputs, sink);
        // Day turned to night (or back) while it was off: a stream last on an
        // ORTSDay / ORTSNight trigger waits for the one of the time now
        // (update_streams), not its old one again.
        const bool time_changed = inputs.night && night_fired_ != inputs.night;
        for (auto& stream : streams_) {
            const auto& triggers = stream.definition->triggers;
            if (stream.current && *stream.current < triggers.size()
                && !(time_changed && triggers[*stream.current].kind == SoundTriggerKind::time_of_day)) {
                fire(stream, *stream.current, 1.0f, inputs, sink);
            }
            stream.resume_frame.reset();
        }
        return;
    }
    activated_once_ = true;
    for (auto& stream : streams_) {
        std::fill(stream.enabled.begin(), stream.enabled.end(), true);
        stream.running = true;
        stream.volume = stream.definition->volume;
        const auto& triggers = stream.definition->triggers;
        for (std::size_t i = 0; i < triggers.size(); ++i) {
            if (triggers[i].kind == SoundTriggerKind::random) {
                stream.countdown[i] = mid_delay(triggers[i]);
            } else {
                std::uniform_real_distribution<float> pick(triggers[i].minimum, (std::max)(triggers[i].minimum, triggers[i].maximum));
                stream.countdown[i] = pick(random_);
            }
        }
    }
    for (auto& stream : streams_) {
        const auto& triggers = stream.definition->triggers;
        for (std::size_t i = 0; i < triggers.size(); ++i) {
            if (triggers[i].kind == SoundTriggerKind::initial) fire(stream, i, 1.0f, inputs, sink);
        }
    }
    // The codes that came before: an initial loop they released stops, one
    // they started begins.
    std::vector<std::optional<std::size_t>> started(streams_.size());
    for (std::size_t s = 0; s < streams_.size(); ++s) started[s] = streams_[s].current;
    catch_up(inputs, sink);
    for (std::size_t s = 0; s < streams_.size(); ++s) {
        auto& stream = streams_[s];
        if (stream.current == started[s]) continue;
        if (stream.loop.id) sink.stop(stream.loop.id);
        stream.loop = {};
        if (stream.current && *stream.current < stream.definition->triggers.size()) {
            const auto index = *stream.current;
            stream.current.reset();
            fire(stream, index, 1.0f, inputs, sink);
        }
    }
}

// The codes that came while the object was off (the camera elsewhere, out
// of reach): RTS runs them all at the next active update (0x4A8284), so a
// horn blown in the cab sounded outside when the engineer stepped out,
// however long after. openRTS takes their states only: a loop they
// started is on, one they released off, triggers and streams enabled or
// not, volumes and variables set; a one-shot is not played.
void SoundInstance::catch_up(const SoundInputs& inputs, VoiceSink& sink) {
    std::vector<std::uint32_t> incoming = std::move(queued_);
    queued_.clear();
    if (incoming.empty() && posted_.empty()) return;
    if (!trace_.empty()) {
        const auto crossed = std::count_if(incoming.begin(), incoming.end(), [](const std::uint32_t e) { return (e & crossed_mark) != 0; });
        note(SIZE_MAX, std::to_string(incoming.size() - static_cast<std::size_t>(crossed)) + " codes and " + std::to_string(crossed) +
                           " variable triggers crossed while off: their states only");
    }
    catching_up_ = true;
    // PostTrigger codes they make follow, a few rounds at most. The queued
    // ones went through the pairs already (update_streams).
    for (int round = 0; round < 8 && (!incoming.empty() || !posted_.empty()); ++round) {
        auto codes = round == 0 ? std::move(incoming) : std::vector<std::uint32_t>{};
        incoming.clear();
        const auto posted = pass_pairs(posted_);
        posted_.clear();
        codes.insert(codes.end(), posted.begin(), posted.end());
        // The queued codes were passed when they came (follow_off); the
        // ones they post now go too.
        passed_.insert(passed_.end(), posted.begin(), posted.end());
        run_codes(codes, inputs, sink);
        incoming.clear();
    }
    catching_up_ = false;
}

std::vector<std::uint32_t> SoundInstance::pass_pairs(const std::vector<std::uint32_t>& incoming) {
    std::vector<std::uint32_t> codes;
    const auto listed = [](const std::vector<std::uint32_t>& list, const std::uint32_t code) {
        return std::find(list.begin(), list.end(), code) != list.end();
    };
    for (const auto code : incoming) {
        bool pass = true;
        for (std::size_t p = 0; p < group_->trigger_pairs.size() && pass; ++p) {
            const auto& pair = group_->trigger_pairs[p];
            const bool kept = p < 128;
            auto& state = pair_state_[p];
            if (listed(pair.on, code)) {
                if (kept && state == 1) {
                    pass = false;
                } else {
                    if (kept) state = 1;
                    pairs_seen_ = true;
                }
            } else if (listed(pair.off, code)) {
                if (kept && state == 0) {
                    pass = false;
                } else {
                    if (kept) state = 0;
                    pairs_seen_ = true;
                }
            } else if (listed(pair.halt, code)) {
                if (kept && pairs_seen_) state = 0;
            }
        }
        if (pass) codes.push_back(code);
    }
    return codes;
}

void SoundInstance::run_codes(const std::vector<std::uint32_t>& codes, const SoundInputs& inputs, VoiceSink& sink) {
    if (codes.empty()) return;
    // In the codes' order (RTS runs its queue so): a fan's Off then On left
    // it off when its Off trigger came after its On in the stream.
    for (const auto code : codes) {
        if ((code & crossed_mark) != 0) {
            // A variable trigger crossed while the group was off (crossings()).
            const std::size_t s = (code & ~crossed_mark) >> 16;
            const std::size_t i = code & 0xFFFFu;
            if (s < streams_.size() && streams_[s].running && i < streams_[s].enabled.size() && streams_[s].enabled[i])
                fire(streams_[s], i, 1.0f, inputs, sink);
            continue;
        }
        for (auto& stream : streams_) {
            if (!stream.running) continue;
            const auto& triggers = stream.definition->triggers;
            for (std::size_t i = 0; i < triggers.size(); ++i) {
                if (stream.enabled[i] && triggers[i].kind == SoundTriggerKind::discrete && code == triggers[i].code)
                    fire(stream, i, 1.0f, inputs, sink);
            }
        }
    }
}

void SoundInstance::note(const std::size_t stream, const std::string& what) const {
    if (trace_.empty()) return;
    // With the wall clock (steady), to line up with other traces.
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (stream == SIZE_MAX) {
        std::fprintf(stderr, "[sound %8.2f wall %.3f] %s: %s\n", clock_, wall, trace_.c_str(), what.c_str());
    } else {
        std::fprintf(stderr, "[sound %8.2f wall %.3f] %s stream %zu: %s\n", clock_, wall, trace_.c_str(), stream + 1, what.c_str());
    }
}

void SoundInstance::preload() {
    for (const auto& stream : streams_) {
        for (const auto& trigger : stream.definition->triggers) {
            for (const auto& action : trigger.actions) {
                for (const auto& file : action.files) (void)clips_(file.name);
            }
        }
    }
}

void SoundInstance::fire(Stream& stream, const std::size_t index, const float volume, const SoundInputs& inputs,
                         VoiceSink& sink) {
    const auto& trigger = stream.definition->triggers[index];
    stream.sounding = index;
    // Weather and environment sounds have no position; rolling stock fades
    // with distance.
    const auto space = owner_ == formats::SoundOwner::environment || inputs.at_listener ? VoiceSpace::flat
        : owner_ == formats::SoundOwner::train || owner_ == formats::SoundOwner::player_train ||
                owner_ == formats::SoundOwner::car
            ? VoiceSpace::positional
                                                                                             : VoiceSpace::panned;
    const auto start = [&](const formats::SoundAction& action, const VoicePlayback playback) -> Stream::Voice {
        if (action.files.empty()) return {};
        std::size_t choice = 0;
        if (action.selection == formats::SoundSelection::sequential && playback == VoicePlayback::once) {
            // RTS (0x4A8C00 case 2): a one-shot in order starts at its first
            // file; the others follow it (update_streams).
            choice = 0;
        } else if (action.selection == formats::SoundSelection::sequential) {
            choice = stream.sequence[index]++ % action.files.size();
        } else {
            choice = std::uniform_int_distribution<std::size_t>(0, action.files.size() - 1)(random_);
        }
        auto clip = clips_(action.files[choice].name);
        if (!clip) return {};
        const auto id = sink.play(clip, playback, space);
        if (!id) return {};
        sink.set_category(id, category_);
        std::uint64_t start_frame = 0;
        if (playback != VoicePlayback::once && stream.resume_frame && clip->frames > 1) {
            start_frame = *stream.resume_frame % clip->frames; // a loop going on after a deactivation
            sink.seek(id, start_frame);
        } else if (playback == VoicePlayback::loop && random_loop_phase_ && clip->frames > 1) {
            start_frame = std::uniform_int_distribution<std::uint64_t>(0, clip->frames - 1)(random_);
            sink.seek(id, start_frame);
        } else if (playback == VoicePlayback::loop_region && random_loop_phase_ && clip->has_loop()
                   && (activating_ || clock_ - activated_at_ < 1.0f)) {
            // A loop with a region found going on when the group comes on,
            // or in its first second (a DLL's variables start it a frame or
            // two later): the train placed with its engines running, the
            // camera come near. Somewhere in its region, past its start. The 2ТЭ116's
            // two sections' x-diesel.wav, started in one frame at frame 0,
            // played in step and, their revolutions a little apart, swept
            // like a flanger (testers 2026-11-28).
            start_frame = std::uniform_int_distribution<std::uint64_t>(clip->loop_start, clip->loop_end - 1)(random_);
            sink.seek(id, start_frame);
        } else if (playback == VoicePlayback::loop_region && random_loop_phase_ && clip->has_loop() && clip->sample_rate > 0
                   && another_car_started(clip.get(), loop_phase_car_ ? loop_phase_car_ : reinterpret_cast<std::uintptr_t>(this))) {
            // Started by its trigger (an engine started) just after another
            // car started the same: its attack, from a point up to a quarter
            // of a second in (not past the region's start), so two sections
            // started in one frame do not play in step (the flanger above).
            // Alone (a horn, a whistle) from its start: from up to a quarter
            // of a second in, the cab's horn (no random phase) and the same
            // from the outside set were heard twice, and late (testers
            // 2026-11-30).
            const auto most = (std::min)(clip->loop_start, static_cast<std::uint64_t>(clip->sample_rate / 4));
            if (most > 0) {
                start_frame = std::uniform_int_distribution<std::uint64_t>(0, most)(random_);
                sink.seek(id, start_frame);
            }
        }
        // Its Doppler from its first set: riding with the listener or not,
        // and its car's velocity (a voice set without them began with a
        // shift glided off over a tenth of a second).
        sink.set_with_listener(id, inputs.with_listener);
        sink.set_velocity(id, inputs.velocity);
        sink.set(id, 0.0f, 1.0f, inputs.position); // real values follow in this update
        const bool region = playback == VoicePlayback::loop_region && clip->has_loop();
        // Fade brings a started loop in; a one-shot starts at its volume
        // (rts1.exe 0x4A8C00: PlayOneShot sets no fade timer, StartLoop and
        // StartLoopRelease do). The ЭД9М's doors, PlayOneShot with Fade ( 2.0 ),
        // swelled for two seconds (testers 2026-11-18).
        const float fade_in = playback == VoicePlayback::once ? 0.0f : action.fade;
        return {.id = id, .volume = volume, .clip = std::move(clip), .fade_in = fade_in, .start_frame = start_frame,
                .file = action.files[choice].name, .region = region};
    };
    const auto here = static_cast<std::size_t>(&stream - streams_.data());
    const auto name = [&](const formats::SoundAction& action) {
        return action.files.empty() ? std::string("(no file)") : action.files.front().name;
    };
    // A stream has one sound buffer (RTS 0x4A8C00): it is busy while that
    // plays, its loop or anything else (a one-shot, a released loop playing
    // out).
    const auto looping = [&] { return stream.loop.id && sink.playing(stream.loop.id); };
    const auto busy = [&] {
        return looping()
            || std::any_of(stream.one_shots.begin(), stream.one_shots.end(), [&](const Stream::Voice& v) { return sink.playing(v.id); });
    };
    const auto stop_all = [&] {
        if (stream.loop.id) sink.stop(stream.loop.id);
        for (const auto& voice : stream.one_shots) sink.stop(voice.id);
        stream.loop = {};
        stream.one_shots.clear();
    };

    for (const auto& action : trigger.actions) {
        if (catching_up_) {
            // States only (catch_up): a one-shot is past, a loop is marked to
            // start or not; the rest below has no sound of its own.
            if (action.kind == SoundActionKind::play_one_shot) continue;
            if (action.kind == SoundActionKind::start_loop || action.kind == SoundActionKind::start_loop_release) {
                stream.current = index;
                continue;
            }
            if (action.kind == SoundActionKind::release_loop_release
                || action.kind == SoundActionKind::release_loop_release_with_jump) {
                stream.current.reset();
                continue;
            }
        }
        switch (action.kind) {
        case SoundActionKind::play_one_shot:
            // Not while the stream plays something.
            if (busy()) {
                if (!trace_.empty()) note(here, "one-shot " + name(action) + " dropped: the stream is busy");
                break;
            }
            stop_all();
            if (auto voice = start(action, VoicePlayback::once); voice.id) {
                if (!trace_.empty()) note(here, "one-shot " + voice.file);
                // Several files in order: one after another (the САВПЭ's
                // "next stop", the station, "the doors are closing"; until
                // 2026-11-28 one a trigger: the names were lost, testers).
                if (action.selection == formats::SoundSelection::sequential && action.files.size() > 1) {
                    voice.chain = &action;
                    voice.next_file = 1;
                    voice.space = space;
                }
                stream.one_shots.push_back(std::move(voice));
            }
            break;
        case SoundActionKind::start_loop:
        case SoundActionKind::start_loop_release:
            // A looping loop goes on; anything else playing stops and the loop starts anew.
            if (looping()) {
                if (!trace_.empty()) note(here, "start " + name(action) + " ignored: " + stream.loop.file + " loops");
                break;
            }
            if (!trace_.empty() && busy()) note(here, "start " + name(action) + ": stops what plays out");
            stop_all();
            stream.loop = start(action, action.kind == SoundActionKind::start_loop ? VoicePlayback::loop
                                                                                    : VoicePlayback::loop_region);
            stream.current = index;
            if (!trace_.empty()) note(here, "loop " + stream.loop.file + (stream.loop.region ? " (region)" : "") + (stream.loop.start_frame ? " from frame " + std::to_string(stream.loop.start_frame) : std::string{}));
            break;
        case SoundActionKind::release_loop_release:
        case SoundActionKind::release_loop_release_with_jump: {
            // What the stream plays: its loop, else a one-shot or a released loop.
            Stream::Voice* voice = stream.loop.id ? &stream.loop : nullptr;
            for (auto& v : stream.one_shots)
                if (!voice && sink.playing(v.id)) voice = &v;
            if (!voice) {
                if (!trace_.empty()) note(here, "release: nothing plays");
                break;
            }
            if (!sink.playing(voice->id)) {
                // A loop not heard now (still starting, or its voice taken
                // for a while) is let go all the same: left, it played on
                // till its key was pressed again (testers 2026-11-26: the
                // whistle and the horn pressed together stuck on).
                stream.current.reset();
                if (voice == &stream.loop && stream.loop.id) {
                    sink.stop(stream.loop.id);
                    stream.loop = {};
                }
                if (!trace_.empty()) note(here, "release: nothing heard, the loop stopped");
                break;
            }
            stream.current.reset();
            const bool jump = action.kind == SoundActionKind::release_loop_release_with_jump;
            bool gone = false;
            std::optional<std::uint64_t> to; // a jump: the frame it goes on from; none: from where it is
            if (jump && voice->clip && voice->clip->frames > 0) {
                // WithJump (RTS 0x4A8C00 case 6): from (length - the place
                // reached), as much of the end as was played of the start,
                // but not before a loop region's start; on to the end of the
                // file. Only a loop started inside its region (RTS: the loop
                // alone, the group come on again) plays on from where it is.
                // Until 2026-12-01 every loop with a region did: a horn
                // tapped (the ЭР9П's tifon.wav, its region 0.49-1.42 s of
                // 1.78 s) sounded 1.7 s, in RTS a moment (testers).
                // Let go in its loop region, never past the region's end:
                // the part after the loop plays whole (docs/sound.md). The
                // 2ЭС4К's Tifon.wav (region 0.12-0.48 s, then 1.46 s of
                // horn and its decay) landed in its last half second, 13-20
                // dB under the horn: cut off at the release, where RTS plays
                // it out (testers 2026-12-20). Let go in its attack: from as
                // loud a place of that part, never later than RTS's. The
                // ЭП2Д's x_tifon.wav (attack 0.28 s, 0.63 s after the loop)
                // tapped for 0.2 s went on 23 dB quieter, cut off; its cab's
                // end is a file of its own (testers 2026-12-28).
                const auto& clip = *voice->clip;
                const auto frames = clip.frames;
                const bool region = voice->region && clip.has_loop();
                std::uint64_t at = 0;
                if (const auto c = sink.cursor(voice->id)) {
                    at = *c;
                } else {
                    at = voice->start_frame + static_cast<std::uint64_t>(voice->age * static_cast<float>(clip.sample_rate));
                    // Still looping: round its region, as the voice goes.
                    if (region && voice == &stream.loop && at >= clip.loop_end)
                        at = clip.loop_start + (at - clip.loop_start) % (clip.loop_end - clip.loop_start);
                }
                at %= frames;
                const bool loop_alone = region && voice->start_frame >= clip.loop_start;
                if (!loop_alone) {
                    auto from = frames - at;
                    if (region) {
                        from = (std::max)(from, clip.loop_start);
                        if (at >= clip.loop_start && at < clip.loop_end) from = (std::min)(from, clip.loop_end);
                        if (const auto place = from > clip.loop_end ? place_as_loud(clip, at) : std::nullopt) from = (std::min)(from, *place);
                    }
                    if (from + 1 >= frames) {
                        gone = true; // nothing left to play: started and released in one go
                    } else {
                        to = from;
                    }
                }
                if (!trace_.empty()) {
                    note(static_cast<std::size_t>(&stream - streams_.data()),
                         "jump " + voice->file + " at frame " + std::to_string(at) + " of " + std::to_string(frames)
                             + (gone ? ": nothing left, stopped" : to ? ": from " + std::to_string(*to) : ": on to the end"));
                }
            } else if (!trace_.empty()) {
                note(static_cast<std::size_t>(&stream - streams_.data()), "release " + voice->file);
            }
            if (gone) {
                sink.stop(voice->id);
                if (voice == &stream.loop) {
                    stream.loop = {};
                } else {
                    std::erase_if(stream.one_shots, [&](const Stream::Voice& v) { return v.id == voice->id; });
                }
                break;
            }
            if (action.fade > 0.0f) {
                // Fade out, then stop (a loop let go without a jump keeps
                // looping meanwhile).
                voice->fade_out = action.fade;
                voice->released = voice->age;
            }
            if (action.fade <= 0.0f || jump) {
                // The current pass plays to the end (a one-shot: no change).
                // After a jump the rest of the file plays once, fading or
                // not (RTS 0x4A8C00 case 6 plays the new buffer once): left
                // looping, a jump to the region's end went back into it.
                sink.release(voice->id);
            }
            // The jump after the release: the output's thread takes a seek
            // at its next read, and a voice still looping there wraps from
            // its region's end back to the region's start.
            if (to) sink.seek(voice->id, *to);
            if (voice == &stream.loop) {
                stream.one_shots.push_back(std::move(stream.loop));
                stream.loop = {};
            }
            break;
        }
        case SoundActionKind::set_stream_volume:
            stream.volume = action.value;
            break;
        case SoundActionKind::enable_trigger:
        case SoundActionKind::disable_trigger:
            if (action.index >= 1 && action.index <= stream.enabled.size()) {
                const auto target = action.index - 1;
                const bool enable = action.kind == SoundActionKind::enable_trigger;
                const auto& targeted = stream.definition->triggers[target];
                if (enable && !stream.enabled[target]) {
                    std::uniform_real_distribution<float> pick(targeted.minimum, (std::max)(targeted.minimum, targeted.maximum));
                    stream.countdown[target] = pick(random_);
                }
                stream.enabled[target] = enable;
            }
            break;
        case SoundActionKind::halt_playback:
            stream.current.reset();
            if (stream.loop.id) sink.stop(stream.loop.id);
            for (const auto& voice : stream.one_shots) sink.stop(voice.id);
            stream.loop = {};
            stream.one_shots.clear();
            break;
        case SoundActionKind::enable_stream:
        case SoundActionKind::disable_stream:
        case SoundActionKind::suspend_stream:
            if (action.index >= 1 && action.index <= streams_.size()) {
                auto& target = streams_[action.index - 1];
                target.running = action.kind == SoundActionKind::enable_stream;
                if (action.kind == SoundActionKind::disable_stream) {
                    target.current.reset();
                    if (target.loop.id) sink.stop(target.loop.id);
                    for (const auto& voice : target.one_shots) sink.stop(voice.id);
                    target.loop = {};
                    target.one_shots.clear();
                }
            }
            break;
        case SoundActionKind::post_trigger:
            posted_.push_back(action.index);
            break;
        case SoundActionKind::set_variable:
        case SoundActionKind::increase_variable:
            if (action.variable != formats::SoundVariable::unknown) {
                auto& value = overrides_[static_cast<std::size_t>(action.variable)];
                const auto base = value ? *value : inputs.variables[static_cast<std::size_t>(action.variable)];
                value = action.kind == SoundActionKind::set_variable ? action.value : base + action.value;
            }
            break;
        case SoundActionKind::none:
            break;
        }
    }
}

void SoundInstance::update(const float dt, const SoundInputs& raw_inputs, VoiceSink& sink) {
    passed_.clear();
    // Another category (the player now drives another train): the voices
    // playing move to it.
    if (voices_category_ != category_) {
        for (auto& stream : streams_) {
            if (stream.loop.id) sink.set_category(stream.loop.id, category_);
            for (const auto& voice : stream.one_shots)
                if (voice.id) sink.set_category(voice.id, category_);
        }
        voices_category_ = category_;
    }
    update_streams(dt, raw_inputs, sink);
    for (auto& stream : streams_) {
        bool playing = stream.loop.id && sink.playing(stream.loop.id);
        for (const auto& voice : stream.one_shots) playing = playing || (voice.id && sink.playing(voice.id));
        stream.audible = playing;
    }
}

void SoundInstance::update_streams(const float dt, const SoundInputs& raw_inputs, VoiceSink& sink) {
    clock_ += dt;
    using formats::SoundVariable;
    auto inputs = raw_inputs;
    for (std::size_t i = 0; i < overrides_.size(); ++i) {
        if (overrides_[i]) inputs.variables[i] = *overrides_[i];
    }
    const auto distance = inputs.variables[static_cast<std::size_t>(SoundVariable::distance)];
    // RTS defaults (0x4DD0EC): activation 500 m; deactivation 550 m, or the
    // activation distance + 50 when Deactivation has no Distance. Environment
    // sounds have no distances.
    const auto& activation = group_->activation;
    const auto& deactivation = group_->deactivation;
    const bool distances = owner_ != formats::SoundOwner::environment;
    const float activate_within = activation.distance.value_or(500.0f);
    const float deactivate_beyond =
        deactivation.present ? deactivation.distance.value_or(activate_within + 50.0f) : 550.0f;
    // A camera listed in both blocks keeps the sound active (RTS clears its
    // deactivation flag).
    const bool camera_deactivates =
        camera_listed(deactivation, inputs.camera) && !camera_listed(activation, inputs.camera);
    if (!active_) {
        const bool any_camera = !activation.cab_camera && !activation.external_camera && !activation.passenger_camera;
        const bool camera = any_camera || camera_listed(activation, inputs.camera);
        // Deactivation wins: with a deactivation distance below the
        // activation one (mdd_ed4m-engMotor.sms: 1000 / 300 m) a group
        // between the two would otherwise start and stop on alternate
        // updates, restarting its loops. RTS's runtime test is not traced;
        // its sounds do not stutter there (PROBABLE).
        if (!camera || (distances && (distance > activate_within || distance > deactivate_beyond))) {
            // Codes wait in the queue (RTS: 96 entries) for the next
            // activation, through the trigger pairs first: a DLL posting its
            // pairs' On codes every step (the ВЛ60ПК's fans, 200..211) filled
            // the queue with repeats in seconds, and a fan started in the cab
            // was gone from it when the engineer stepped out (testers
            // 2026-11-25: no fans outside after turning them off and on).
            // The variable triggers crossed meanwhile follow them.
            follow_off(inputs);
            return;
        }
        crossings(inputs);
        activate(inputs, sink);
    // openRTS: an active group whose deactivation distance is not beyond
    // its activation one goes off a little past it (5 %, at least 2 m). The ЭР9П's motor cars (50 / 50 m) stood
    // at the edge: their TED came and went every few frames as the camera
    // swayed (testers 2026-11-24). RTS tests the same distance every frame
    // (0x44AB7C) without a margin.
    } else if (camera_deactivates || (distances && distance > deactivate_beyond + (deactivate_beyond <= activate_within ? (std::max)(2.0f, 0.05f * deactivate_beyond) : 0.0f))) {
        if (!trace_.empty()) {
            char text[96];
            std::snprintf(text, sizeof text, "group off (%s, distance %.1f m)", camera_deactivates ? "camera" : "distance", distance);
            note(SIZE_MAX, text);
        }
        stop(sink);
        // This update's codes and crossings wait as the next ones will.
        follow_off(inputs);
        return;
    }

    // A whole state from the network: each stream on its current trigger.
    if (!restore_.empty()) {
        for (std::size_t s = 0; s < streams_.size() && s < restore_.size(); ++s) {
            auto& stream = streams_[s];
            const auto current = restore_[s];
            if (current == 0 || current > stream.definition->triggers.size()) continue;
            if (stream.current && *stream.current == current - 1u && stream.loop.id && sink.playing(stream.loop.id)) continue;
            fire(stream, current - 1u, 1.0f, inputs, sink);
        }
        restore_.clear();
    }
    if (!sync_.empty()) {
        for (std::size_t s = 0; s < streams_.size() && s < sync_.size(); ++s) {
            auto& stream = streams_[s];
            const auto want = sync_[s];
            if (want == leave) continue;
            if (want == 0) {
                if (!stream.current) continue;
                if (!trace_.empty()) note(s, "silent as the owner's: stopped");
                if (stream.loop.id) sink.stop(stream.loop.id);
                stream.loop = {};
                stream.current.reset();
                continue;
            }
            if (want > stream.definition->triggers.size()) continue;
            if (stream.current && *stream.current == want - 1u && stream.loop.id && sink.playing(stream.loop.id)) continue;
            if (!trace_.empty()) note(s, "as the owner's: trigger " + std::to_string(want));
            fire(stream, want - 1u, 1.0f, inputs, sink);
        }
        sync_.clear();
    }

    // Discrete codes through the trigger pairs (RTS 0x4A87C8): an On code
    // is dropped while its pair is known to be on, an Off code while it is
    // known to be off; before a pair's first code both pass. A Halt code
    // sets its pair off once the object has had a pair code. Pairs past the
    // 128th keep no state.
    std::vector<std::uint32_t> incoming = std::move(queued_);
    queued_.clear();
    // Crossings are taken at the activation only (catch_up).
    std::erase_if(incoming, [](const std::uint32_t e) { return (e & crossed_mark) != 0; });
    incoming.insert(incoming.end(), inputs.discrete.begin(), inputs.discrete.end());
    incoming.insert(incoming.end(), posted_.begin(), posted_.end());
    posted_.clear();
    const auto codes = pass_pairs(incoming);
    passed_.insert(passed_.end(), codes.begin(), codes.end());

    // ORTSDay_Trigger / ORTSNight_Trigger (openRTS): once the sound is on,
    // the one of the time now; then each time day or night comes.
    if (inputs.night && night_fired_ != inputs.night) {
        night_fired_ = inputs.night;
        if (!trace_.empty()) note(SIZE_MAX, *inputs.night ? "night" : "day");
        for (auto& stream : streams_) {
            if (!stream.running) continue;
            const auto& triggers = stream.definition->triggers;
            for (std::size_t i = 0; i < triggers.size(); ++i) {
                if (stream.enabled[i] && triggers[i].kind == SoundTriggerKind::time_of_day && triggers[i].night == *inputs.night)
                    fire(stream, i, 1.0f, inputs, sink);
            }
        }
    }

    for (auto& stream : streams_) {
        if (!stream.running) continue;
        const auto& triggers = stream.definition->triggers;
        for (std::size_t i = 0; i < triggers.size(); ++i) {
            if (!stream.enabled[i]) continue;
            const auto& trigger = triggers[i];
            switch (trigger.kind) {
            case SoundTriggerKind::unknown:
            case SoundTriggerKind::initial:
            case SoundTriggerKind::time_of_day:
                break;
            case SoundTriggerKind::discrete:
                for (const auto code : codes) {
                    if (code == trigger.code) fire(stream, i, 1.0f, inputs, sink);
                }
                break;
            case SoundTriggerKind::event:
                for (const auto event : inputs.events) {
                    if (event == trigger.event) fire(stream, i, 1.0f, inputs, sink);
                }
                break;
            case SoundTriggerKind::variable: {
                if (trigger.variable == SoundVariable::unknown) break;
                const auto index = static_cast<std::size_t>(trigger.variable);
                const auto current = inputs.variables[index];
                // First update after activation: Distance is evaluated as if
                // the listener came from beyond the threshold, so a source
                // the camera appears next to starts at once. Other variables
                // start from their current value (no spurious one-shots).
                const bool from_outside = !has_previous_ && trigger.variable == SoundVariable::distance;
                // Speed the same way from standing: a group that comes on with
                // the train already running (the engineer into the cab on the
                // move, the second section's cab) starts the loops its
                // Speed_Inc_Past triggers would have started, not its
                // one-shots (testers 2026-11-23: the ChS7's 3СЛ-2М, Speed_Inc_Past
                // 1.38 StartLoop, stayed silent on the move).
                const bool from_standing = !has_previous_ && trigger.variable == SoundVariable::speed && trigger.increase &&
                                           std::none_of(trigger.actions.begin(), trigger.actions.end(), [](const formats::SoundAction& a) {
                                               return a.kind == SoundActionKind::play_one_shot;
                                           });
                const auto previous = from_outside ? (trigger.increase ? -std::numeric_limits<float>::infinity()
                                                                       : std::numeric_limits<float>::infinity())
                    : from_standing ? 0.0f
                    : has_previous_ ? previous_[index]
                                    : current;
                const bool crossed = trigger.increase ? previous < trigger.threshold && current >= trigger.threshold
                                                      : previous > trigger.threshold && current <= trigger.threshold;
                if (crossed) fire(stream, i, 1.0f, inputs, sink);
                break;
            }
            case SoundTriggerKind::random: {
                stream.countdown[i] -= dt;
                if (stream.countdown[i] > 0.0f) break;
                std::uniform_real_distribution<float> pick(trigger.minimum, (std::max)(trigger.minimum, trigger.maximum));
                stream.countdown[i] = (std::max)(pick(random_), 0.05f);
                std::uniform_real_distribution<float> volume(trigger.volume_minimum,
                                                             (std::max)(trigger.volume_minimum, trigger.volume_maximum));
                stream.volume = volume(random_);
                fire(stream, i, 1.0f, inputs, sink);
                break;
            }
            }
        }
    }
    previous_ = inputs.variables;
    has_previous_ = true;

    // Voice parameters from the curves.
    for (auto& stream : streams_) {
        const auto& definition = *stream.definition;
        const auto curve_input = [&](const formats::SoundCurve& curve) {
            return curve.control == SoundVariable::unknown ? 0.0f
                                                           : inputs.variables[static_cast<std::size_t>(curve.control)];
        };
        float volume = group_->volume * stream.volume * inputs.gain;
        if (definition.volume_curve) volume *= evaluate_curve(*definition.volume_curve, curve_input(*definition.volume_curve));
        // The head out of a window silences the streams not allowed there.
        if (inputs.window && !definition.allow_on_window_camera) volume = 0.0f;
        // World objects fade with distance (object flag 0x20, 0x4A78A0); a
        // stream without Attenuation takes the default rule (type 0).
        if (inputs.fades_with_distance
            && !(definition.volume_curve && definition.volume_curve->control == SoundVariable::distance)) {
            const auto rule = definition.attenuation.value_or(formats::SoundAttenuation{.type = 0});
            volume *= attenuation_gain(rule, inputs.variables[static_cast<std::size_t>(SoundVariable::distance)], deactivate_beyond);
        }
        // Sources: the loudest of the stream's points as heard (0x44B6B4). A
        // stream naming a point the group lacks has none (0x4DD0EC throws
        // while reading it, docs/sound.md).
        if (!definition.sources.empty() && !inputs.sources.empty()) {
            const bool valid = std::all_of(definition.sources.begin(), definition.sources.end(),
                                           [&](const std::uint32_t k) { return k < inputs.sources.size(); });
            if (valid) {
                float loudest = 0.0f;
                for (const auto k : definition.sources) {
                    const auto& point = inputs.sources[k];
                    float level = point.level;
                    if (definition.attenuation) level *= attenuation_gain(*definition.attenuation, point.distance, deactivate_beyond);
                    loudest = (std::max)(loudest, level);
                }
                volume *= loudest;
            }
        }
        const auto frequency = definition.frequency_curve
            ? std::optional(evaluate_curve(*definition.frequency_curve, curve_input(*definition.frequency_curve)))
            : std::nullopt;
        const auto apply = [&](Stream::Voice& voice) {
            voice.age += dt;
            const float pitch = frequency && voice.clip && voice.clip->sample_rate > 0
                ? *frequency / static_cast<float>(voice.clip->sample_rate)
                : 1.0f;
            sink.set_with_listener(voice.id, inputs.with_listener);
            sink.set_velocity(voice.id, inputs.velocity);
            sink.set(voice.id, (std::max)(volume * voice.volume * voice.fade(), 0.0f), (std::max)(pitch, 0.01f),
                     inputs.position);
            // The trace: the volume a voice starts at, before its fade, and
            // what it is made of (the group's, the stream's with its curve
            // and sources, the share heard); the mixer plays it at v^1.5,
            // from 1 up in full (AudioEngine::set).
            if (!trace_.empty() && !voice.told) {
                voice.told = true;
                const float v = (std::max)(volume * voice.volume, 0.0f);
                const float heard = group_->volume * inputs.gain;
                char text[200];
                std::snprintf(text, sizeof text, "%s at volume %.3f (group %.2f, heard %.2f, stream %.3f): %.1f dB", voice.file.c_str(), v,
                              group_->volume, inputs.gain, heard > 0.0f ? v / heard : 0.0f,
                              v >= 1.0f ? 0.0f : v > 0.0f ? 30.0f * std::log10(v) : -100.0f);
                note(static_cast<std::size_t>(&stream - streams_.data()), text);
            }
        };
        if (stream.loop.id) {
            if (sink.playing(stream.loop.id)) {
                apply(stream.loop);
            } else {
                if (!trace_.empty()) note(static_cast<std::size_t>(&stream - streams_.data()), "loop " + stream.loop.file + " ended");
                stream.loop = {};
            }
        }
        // A one-shot's next file in order once it has played (RTS
        // 0x4A7C64): the stream stays busy; a file that is missing ends it.
        for (auto& voice : stream.one_shots) {
            if (!voice.chain || voice.released >= 0.0f || sink.playing(voice.id)) continue;
            while (voice.next_file < voice.chain->files.size()) {
                const auto& file = voice.chain->files[voice.next_file++];
                auto clip = clips_(file.name);
                if (!clip) continue;
                const auto id = sink.play(clip, VoicePlayback::once, voice.space);
                if (!id) break;
                sink.set_with_listener(id, inputs.with_listener);
                sink.set_velocity(id, inputs.velocity);
                sink.set(id, 0.0f, 1.0f, inputs.position);
                voice.id = id;
                voice.clip = std::move(clip);
                voice.file = file.name;
                voice.age = 0.0f;
                voice.fade_in = 0.0f;
                voice.told = false;
                if (!trace_.empty()) note(static_cast<std::size_t>(&stream - streams_.data()), "one-shot then " + voice.file);
                break;
            }
        }
        std::erase_if(stream.one_shots, [&](const Stream::Voice& voice) {
            const bool faded = voice.released >= 0.0f && voice.fade() <= 0.0f;
            if (faded) sink.stop(voice.id);
            return faded || !sink.playing(voice.id);
        });
        for (auto& voice : stream.one_shots) apply(voice);
    }
}

} // namespace openrts::audio
