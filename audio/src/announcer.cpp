// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/audio/announcer.hpp>

#include <functional>

#include <algorithm>
#include <cmath>
#include <utility>

#include <glm/vec3.hpp>

#include <openrts/ui/text.hpp>

namespace openrts::audio {

void Announcer::say(const std::vector<core::VirtualPath>& files) {
    queue_.insert(queue_.end(), files.begin(), files.end());
}

std::vector<std::string> Announcer::take_problems() {
    return std::exchange(problems_, {});
}

void Announcer::stop(AudioEngine& sound) {
    if (playing_) sound.stop(playing_);
    playing_ = 0;
    queue_.clear();
}

void Announcer::update(AudioEngine& sound, SoundBank& bank) {
    if (playing_ && sound.playing(playing_)) return;
    if (playing_) {
        sound.release(playing_);
        playing_ = 0;
    }
    while (!queue_.empty()) {
        const auto file = queue_.front();
        queue_.pop_front();
        const auto key = file.str();
        const bool told = told_.contains(key);
        std::string error;
        const auto clip = bank.get(file, error);
        if (!clip) {
            ++failed_;
            if (!told) {
                told_.insert(key);
                problems_.push_back(ui::trf("the file %s is not heard: %s", key.c_str(), error.c_str()));
            }
            continue;
        }
        float peak = 0.0f;
        double sum = 0.0;
        for (const float s : clip->samples) {
            peak = (std::max)(peak, std::abs(s));
            sum += static_cast<double>(s) * s;
        }
        const float rms = clip->samples.empty() ? 0.0f : static_cast<float>(std::sqrt(sum / static_cast<double>(clip->samples.size())));
        // A file of silence plays (its length counts) but is told: "heard
        // nothing" would be the file's.
        if (peak < 1.0e-4f && !told) {
            told_.insert(key);
            problems_.push_back(ui::trf("the file %s is silent: all its samples are 0", key.c_str()));
        }
        // Through the speaker (its numbers above are the file's own).
        std::shared_ptr<const AudioClip> heard = clip;
        if (speaker_ != SpeakerWear::clean)
            if (auto filtered = speaker_filter(*clip, speaker_, static_cast<std::uint32_t>(std::hash<std::string>{}(key)))) heard = std::move(filtered);
        playing_ = sound.play(heard, VoicePlayback::once, VoiceSpace::flat);
        if (!playing_) {
            ++failed_;
            if (!told_.contains(key + "#voice")) {
                told_.insert(key + "#voice");
                problems_.push_back(sound.ok() ? ui::trf("the file %s is not heard: no voice free in the game's sound (%zu playing)", key.c_str(),
                                                         sound.audible_voices())
                                               : ui::trf("the file %s is not heard: the game has no sound output", key.c_str()));
            }
            continue;
        }
        // Its category first, then its volume: a voice starts silent until set.
        sound.set_category(playing_, category_);
        sound.set(playing_, volume_, 1.0f, glm::vec3(0.0f));
        ++started_;
        last_ = {.file = file,
                 .voice = playing_,
                 .frames = clip->frames,
                 .rate = clip->sample_rate,
                 .channels = clip->channels,
                 .peak = peak,
                 .rms = rms,
                 .mixed = sound.voice_volume(playing_),
                 .master = sound.master_volume()};
        break;
    }
}

} // namespace openrts::audio
