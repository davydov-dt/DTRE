// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The АРМ's sound on the computer's devices (sound.hpp).

#include "sound.hpp"

#include <openrts/audio/audio_engine.hpp>
#include <openrts/audio/voice.hpp>
#include <openrts/audio/voice_playout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>

namespace openrts::arm {

using ui::tr;
using ui::trf;

namespace {

constexpr std::uint32_t rate = 48000;
constexpr std::size_t talk_preroll = audio::voice_frame * 3; // a talk starts with the 60 ms before the button
constexpr std::size_t talks_most = 5;                        // talks mixed at once (the game's voice has as many)
constexpr double talk_hold = 0.2;                            // s the microphone goes on after the button

std::shared_ptr<const audio::AudioClip> clip_of(const dispatch::Bell bell) {
    auto clip = std::make_shared<audio::AudioClip>();
    clip->samples = dispatch::bell_samples(bell, rate);
    clip->channels = 1;
    clip->sample_rate = rate;
    clip->frames = clip->samples.size();
    return clip;
}

} // namespace

struct DeviceSound::Voice {
    // Hearing: a talk of each speaker.
    struct Talk {
        audio::AudioEngine::StreamId stream = 0;
        std::unique_ptr<audio::VoicePlayout> playout; // evened out against the link (voice_playout.hpp)
        audio::VoiceLeveler leveler;
        double heard = 0.0;
    };
    std::map<std::uint32_t, Talk> talks;

    // Talking.
    audio::Microphone microphone;
    std::string opened;     // the device's name the microphone was opened with
    bool tried = false;     // an opening was tried with `opened`
    bool failed = false;
    std::vector<std::string> names;
    bool listed = false;
    audio::VoiceEncoder encoder;
    std::vector<float> captured;
    bool fed = false; // a test's microphone
    bool tone = false; // ... its tone (test_tone)
    double tone_at = -1.0;
    std::uint64_t tone_phase = 0;
    double now = 0.0; // the last frame's (talks())
    bool talking = false;
    std::uint16_t sequence = 0;
    double hold_until = 0.0;
    float level = 0.0f;
};

DeviceSound::DeviceSound(const bool wanted, const bool device) : wanted_(wanted), real_(device), voice_(std::make_unique<Voice>()) {
    if (!wanted_) return;
    audio::AudioEngineOptions options;
    options.device = device;
    options.max_voices = 8;
    options.max_held_voices = 16;
    engine_ = std::make_unique<audio::AudioEngine>(options);
    if (!engine_->ok()) return;
    clips_ = {clip_of(dispatch::Bell::approach), clip_of(dispatch::Bell::neighbour), clip_of(dispatch::Bell::dnc), clip_of(dispatch::Bell::circular),
              clip_of(dispatch::Bell::home)};
}

DeviceSound::~DeviceSound() = default;

void DeviceSound::render(float* out, const std::uint64_t frames) {
    if (engine_) engine_->render(out, frames);
}

bool DeviceSound::device() const {
    return engine_ && engine_->ok();
}

std::string DeviceSound::note() const {
    if (device()) return {};
    return wanted_ ? tr("Sound: no sound device, the console works silently") : tr("Sound: switched off by --no-sound");
}

void DeviceSound::play(const dispatch::Bells& bells, const dispatch::SoundSettings& settings) {
    if (!device()) return;
    // The approach's two bells: one burst for a train that has come, played to its end.
    const bool heard = settings.on && settings.volume > 0.0f;
    const auto once = [&](const dispatch::Bell bell, const bool came) {
        const auto b = static_cast<std::size_t>(bell);
        if (voices_[b] != 0 && (!heard || !engine_->playing(voices_[b]))) {
            if (!heard) engine_->stop(voices_[b]);
            voices_[b] = 0;
        }
        if (came && heard) {
            // Another train while the bell of the one before still rings: its bell from the start.
            if (voices_[b] != 0) engine_->stop(voices_[b]);
            voices_[b] = engine_->play(clips_[b], audio::VoicePlayback::once, audio::VoiceSpace::flat);
        }
        if (voices_[b] != 0) engine_->set(voices_[b], settings.volume, 1.0f, {});
    };
    once(dispatch::Bell::approach, bells.approach);
    once(dispatch::Bell::home, bells.home);
    // The selector's calls: each rings while it is there.
    for (const auto& [bell, ring] : {std::pair{dispatch::Bell::neighbour, bells.neighbour}, std::pair{dispatch::Bell::dnc, bells.dnc},
                                     std::pair{dispatch::Bell::circular, bells.circular}}) {
        const auto i = static_cast<std::size_t>(bell);
        const bool want = heard && ring;
        if (want && voices_[i] == 0) voices_[i] = engine_->play(clips_[i], audio::VoicePlayback::loop, audio::VoiceSpace::flat);
        if (!want && voices_[i] != 0) {
            engine_->stop(voices_[i]);
            voices_[i] = 0;
        }
        if (voices_[i] != 0) engine_->set(voices_[i], settings.volume, 1.0f, {});
    }
    engine_->update();
}

// --- The selector's voice

void DeviceSound::find_microphones() {
    auto& v = *voice_;
    v.names = wanted_ && real_ ? audio::Microphone::devices() : std::vector<std::string>{};
    v.listed = true;
    // Another try with what is there now.
    v.tried = v.failed = false;
}

void DeviceSound::test_tone(const bool on) {
    voice_->tone = on;
    voice_->tone_at = -1.0;
    if (on) voice_->fed = true;
}

void DeviceSound::feed_microphone(const float* samples, const std::size_t count) {
    voice_->fed = true;
    voice_->captured.insert(voice_->captured.end(), samples, samples + count);
}

std::size_t DeviceSound::talks() const {
    return static_cast<std::size_t>(std::count_if(voice_->talks.begin(), voice_->talks.end(), [&](const auto& item) { return !item.second.playout->quiet(voice_->now); }));
}

dispatch::VoiceSound DeviceSound::voice_sound() const {
    const auto& v = *voice_;
    dispatch::VoiceSound s;
    s.hears = device();
    s.microphones = v.names;
    s.level = v.level;
    if (!wanted_) {
        s.note = tr("The sound is switched off by --no-sound: no voice on the selector");
    } else if (v.fed) {
        s.speaks = true;
    } else if (!real_) {
        s.note = tr("A capture opens no microphone");
    } else if (v.listed && v.names.empty()) {
        s.note = tr("No microphone: you hear the selector, you cannot speak");
    } else if (v.failed) {
        s.note = tr("The microphone did not open: you hear the selector, you cannot speak");
    } else {
        s.speaks = true;
    }
    return s;
}

std::vector<dispatch::VoicePacket> DeviceSound::voice(const bool talking, const std::vector<dispatch::VoicePacket>& in, const dispatch::SoundSettings& settings,
                                                      const double now) {
    auto& v = *voice_;
    std::vector<dispatch::VoicePacket> out;
    if (!wanted_) return out;
    if (!v.listed) find_microphones();
    v.now = now;

    // --- Hearing. Under one's own button the others play on in silence: their talks go on where they are.
    const bool hear = device() && settings.on;
    const bool deaf = v.talking || talking;
    float samples[audio::voice_frame];
    // What came of a talk into its stream; when it is over, its line in the log: who, how long, how much
    // of it was lost on the way.
    const auto play = [&](const std::uint32_t speaker, Voice::Talk& t) {
        const bool over = t.playout->feed(*engine_, t.stream, now, [&](float* heard) {
            if (deaf) {
                std::fill(heard, heard + audio::voice_frame, 0.0f);
            } else {
                t.leveler.process(heard, audio::voice_frame);
                audio::plain_voice(heard, audio::voice_frame);
            }
        });
        if (!over) return;
        const auto& count = t.playout->count();
        std::cout << trf("selector's voice: a talk of user %u is over, %.1f s (%u frames lost)", static_cast<unsigned>(speaker), count.frames * 0.02,
                         static_cast<unsigned>(count.lost))
                  << trf("; %u frames restored, reserve %d ms", static_cast<unsigned>(count.restored), t.playout->reserve_ms()) << std::endl;
    };
    if (!hear) {
        for (auto& [speaker, t] : v.talks)
            if (engine_ && t.stream != 0) engine_->close_stream(t.stream);
        v.talks.clear();
    } else {
        for (const auto& f : in) {
            auto it = v.talks.find(f.speaker);
            if (it == v.talks.end()) {
                if (f.last || f.opus.empty()) continue;
                // The talk that has played out longest ago makes room; else the new one is not heard.
                if (v.talks.size() >= talks_most) {
                    auto idle = v.talks.end();
                    for (auto other = v.talks.begin(); other != v.talks.end(); ++other) {
                        if (other->second.playout->going() || engine_->stream_queued(other->second.stream) != 0) continue;
                        if (idle == v.talks.end() || other->second.heard < idle->second.heard) idle = other;
                    }
                    if (idle == v.talks.end()) continue;
                    engine_->close_stream(idle->second.stream);
                    v.talks.erase(idle);
                }
                Voice::Talk t;
                t.stream = engine_->open_stream(audio::voice_rate, audio::VoicePlayout::stream_prime);
                if (t.stream == 0) continue;
                t.playout = std::make_unique<audio::VoicePlayout>();
                it = v.talks.emplace(f.speaker, std::move(t)).first;
            }
            auto& t = it->second;
            if (f.last && !t.playout->going()) continue;
            if (f.begins) {
                // The end of the talk before it was lost: that one plays out.
                if (t.playout->going()) {
                    t.playout->cut();
                    play(f.speaker, t);
                }
                t.playout->begin(now);
            }
            t.heard = now;
            t.playout->put(f.sequence, f.opus, f.restored, now);
            if (f.last) {
                t.playout->end(f.sequence);
                play(f.speaker, t);
            }
        }
        for (auto it = v.talks.begin(); it != v.talks.end();) {
            auto& t = it->second;
            play(it->first, t);
            // Silent for a while: his place is another's, his link's reserve forgotten.
            if (!t.playout->going() && now - t.heard > audio::VoicePlayout::remembered && engine_->stream_queued(t.stream) == 0) {
                engine_->close_stream(t.stream);
                it = v.talks.erase(it);
                continue;
            }
            engine_->set_stream_volume(t.stream, std::clamp(settings.voice_volume, 0.0f, 2.0f));
            ++it;
        }
        engine_->update();
    }

    // --- Talking. The microphone opens at the first talk and stays open; nothing of it goes out but under the button.
    if (real_ && !v.fed) {
        if (v.tried && v.opened != settings.microphone) {
            // Another microphone chosen.
            v.microphone.close();
            v.tried = v.failed = false;
            v.captured.clear();
        }
        if (talking && !v.tried) {
            v.tried = true;
            v.opened = settings.microphone;
            v.failed = !v.microphone.open(settings.microphone);
        }
        if (v.microphone.opened()) {
            const auto at = v.captured.size();
            v.captured.resize(at + v.microphone.available());
            v.captured.resize(at + v.microphone.read(v.captured.data() + at, v.captured.size() - at));
        }
    }
    if (v.tone) {
        // The script's tone: its samples since the last frame.
        if (v.tone_at < 0.0) v.tone_at = now;
        const auto count = static_cast<std::size_t>((std::min)(now - v.tone_at, 0.5) * audio::voice_rate);
        v.tone_at += static_cast<double>(count) / audio::voice_rate;
        for (std::size_t i = 0; i < count; ++i, ++v.tone_phase)
            v.captured.push_back(0.3f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(v.tone_phase) / audio::voice_rate)));
    }
    const bool can = v.fed || v.microphone.opened();
    const float gain = std::clamp(settings.microphone_gain, 0.0f, 3.0f);
    if (talking && can) {
        if (!v.talking) {
            v.talking = true;
            v.sequence = 0;
            v.encoder.reset();
        }
        v.hold_until = now + talk_hold;
    }
    if (!v.talking) {
        v.level = 0.0f;
        // The last 60 ms kept: a talk starts with them.
        if (v.captured.size() > talk_preroll) v.captured.erase(v.captured.begin(), v.captured.end() - static_cast<std::ptrdiff_t>(talk_preroll));
        return out;
    }
    std::size_t used = 0;
    while (v.captured.size() - used >= audio::voice_frame) {
        for (std::size_t i = 0; i < audio::voice_frame; ++i) samples[i] = std::clamp(v.captured[used + i] * gain, -1.0f, 1.0f);
        used += audio::voice_frame;
        v.level = (std::max)(v.level * 0.8f, (std::min)(audio::voice_peak(samples, audio::voice_frame), 1.0f));
        auto opus = v.encoder.encode(samples);
        if (opus.empty()) continue;
        out.push_back({0, v.sequence++, false, std::move(opus)});
    }
    v.captured.erase(v.captured.begin(), v.captured.begin() + static_cast<std::ptrdiff_t>(used));
    if (!talking && now >= v.hold_until) {
        std::cout << trf("selector's voice: you talked %.1f s", v.sequence * 0.02) << std::endl;
        out.push_back({0, v.sequence++, true, {}});
        v.talking = false;
    }
    return out;
}

} // namespace openrts::arm
