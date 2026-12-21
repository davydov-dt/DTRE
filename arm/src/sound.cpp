// The АРМ's sound on the computer's devices (sound.hpp).

#include "sound.hpp"

#include <openrts/audio/audio_engine.hpp>
#include <openrts/audio/voice.hpp>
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
constexpr std::size_t talk_prime = audio::voice_frame * 3;   // a talk starts when 60 ms of it are in
constexpr std::size_t talk_preroll = audio::voice_frame * 3; // and with the 60 ms before the button
constexpr std::size_t talks_most = 5;                        // talks mixed at once (the game's voice has as many)
constexpr double talk_quiet = 0.5;                           // s without a frame: the talk has ended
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
        std::unique_ptr<audio::VoiceDecoder> decoder;
        audio::VoiceLeveler leveler;
        std::uint16_t next = 0;
        bool ended = true;
        double heard = 0.0;
        std::uint32_t frames = 0, lost = 0; // of the talk that goes on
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
    clips_ = {clip_of(dispatch::Bell::approach), clip_of(dispatch::Bell::neighbour), clip_of(dispatch::Bell::dnc), clip_of(dispatch::Bell::circular)};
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
    // The approach bell: one burst for a train that has come, played to its end.
    const bool heard = settings.on && settings.volume > 0.0f;
    if (voices_[0] != 0 && (!heard || !engine_->playing(voices_[0]))) {
        if (!heard) engine_->stop(voices_[0]);
        voices_[0] = 0;
    }
    if (bells.approach && heard) {
        // Another train while the bell of the one before still rings: its bell from the start.
        if (voices_[0] != 0) engine_->stop(voices_[0]);
        voices_[0] = engine_->play(clips_[0], audio::VoicePlayback::once, audio::VoiceSpace::flat);
    }
    if (voices_[0] != 0) engine_->set(voices_[0], settings.volume, 1.0f, {});
    // The selector's calls: each rings while it is there.
    const bool ring[dispatch::bell_count] = {false, bells.neighbour, bells.dnc, bells.circular};
    for (std::size_t i = 1; i < dispatch::bell_count; ++i) {
        const bool want = settings.on && settings.volume > 0.0f && ring[i];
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
    return static_cast<std::size_t>(std::count_if(voice_->talks.begin(), voice_->talks.end(), [](const auto& item) { return !item.second.ended; }));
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

    // --- Hearing. Under one's own button the others play on in silence: their talks go on where they are.
    const bool hear = device() && settings.on;
    const bool deaf = v.talking || talking;
    float samples[audio::voice_frame];
    const auto put = [&](Voice::Talk& t) {
        if (deaf) {
            std::fill(std::begin(samples), std::end(samples), 0.0f);
        } else {
            t.leveler.process(samples, audio::voice_frame);
            audio::plain_voice(samples, audio::voice_frame);
        }
        engine_->push_stream(t.stream, samples, audio::voice_frame);
    };
    // A talk's end for the log: who, how long, how much of it was lost on the way.
    const auto over = [&](const std::uint32_t speaker, Voice::Talk& t) {
        std::cout << trf("selector's voice: a talk of user %u is over, %.1f s (%u frames lost)", static_cast<unsigned>(speaker), t.frames * 0.02,
                         static_cast<unsigned>(t.lost))
                  << std::endl;
        t.ended = true;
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
                // A talk that has played out makes room; else the new one is not heard.
                if (v.talks.size() >= talks_most) {
                    const auto idle = std::find_if(v.talks.begin(), v.talks.end(),
                                                   [&](const auto& item) { return item.second.ended && engine_->stream_queued(item.second.stream) == 0; });
                    if (idle == v.talks.end()) continue;
                    engine_->close_stream(idle->second.stream);
                    v.talks.erase(idle);
                }
                Voice::Talk t;
                t.stream = engine_->open_stream(audio::voice_rate, talk_prime);
                if (t.stream == 0) continue;
                t.decoder = std::make_unique<audio::VoiceDecoder>();
                it = v.talks.emplace(f.speaker, std::move(t)).first;
            }
            auto& t = it->second;
            if (t.ended) {
                if (f.last) continue;
                // A new talk.
                t.ended = false;
                t.next = f.sequence;
                t.frames = t.lost = 0;
                engine_->end_stream(t.stream, false);
            }
            t.heard = now;
            const auto gap = static_cast<std::uint16_t>(f.sequence - t.next);
            if (gap >= 0x8000) continue; // older than one played (UDP's order)
            // Frames lost on the way: made up, the last of them from this one's correction.
            const int lost = (std::min)(static_cast<int>(gap), 3);
            t.lost += gap;
            for (int i = 0; i < lost; ++i) {
                t.decoder->conceal(i + 1 == lost && !f.opus.empty() ? &f.opus : nullptr, samples);
                put(t);
            }
            if (!f.opus.empty() && t.decoder->decode(f.opus, samples)) {
                put(t);
                ++t.frames;
            }
            t.next = static_cast<std::uint16_t>(f.sequence + 1);
            if (f.last) {
                engine_->end_stream(t.stream, true);
                over(f.speaker, t);
            }
        }
        for (auto it = v.talks.begin(); it != v.talks.end();) {
            auto& t = it->second;
            // Its end did not come (the speaker left the talk, the frame was lost): it plays out.
            if (!t.ended && now - t.heard > talk_quiet) {
                engine_->end_stream(t.stream, true);
                over(it->first, t);
            }
            if (t.ended && now - t.heard > 10.0 && engine_->stream_queued(t.stream) == 0) {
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
