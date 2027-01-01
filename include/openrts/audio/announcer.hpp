// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <set>
#include <string>
#include <vector>

#include <openrts/audio/audio_engine.hpp>
#include <openrts/audio/sound_bank.hpp>
#include <openrts/audio/speaker_filter.hpp>
#include <openrts/core/virtual_path.hpp>

namespace openrts::audio {

// Sound files said one after another where the listener is (flat, as a
// cab's speaker heard in the cab): the САВПЭ's announcements (docs/savpe.md).
// Each file at a volume (1: full, as RTS plays its scripts' streams of
// volume 1 and more) in a mixer category. A voice starts silent in the
// engine until it is given its volume (AudioEngine::set): before
// 2026-12-20 the САВПЭ's never was, and every announcement the log named
// was played at volume 0 (testers: "nothing heard all the way").
//
// What it cannot say it tells once a file, in the player's language
// (`problems`): a file that cannot be read or decoded and why, a file of
// silence, no voice free in the game's sound.
class Announcer {
public:
    // The files of one announcement, queued after what is being said.
    void say(const std::vector<core::VirtualPath>& files);
    // What waits dropped; the file heard plays to its end.
    void clear() noexcept { queue_.clear(); }
    // One frame: the next file once the one heard is over.
    void update(AudioEngine& sound, SoundBank& bank);
    // Silenced at once, what waits dropped.
    void stop(AudioEngine& sound);

    void set_volume(float volume) noexcept { volume_ = volume; }
    void set_category(SoundCategory category) noexcept { category_ = category; }
    // The loudspeaker the files are heard through (speaker_filter.hpp),
    // from the next file on.
    void set_speaker(SpeakerWear wear) noexcept { speaker_ = wear; }
    [[nodiscard]] float volume() const noexcept { return volume_; }

    [[nodiscard]] bool busy() const noexcept { return playing_ != 0 || !queue_.empty(); }
    [[nodiscard]] VoiceId voice() const noexcept { return playing_; }
    [[nodiscard]] std::size_t waiting() const noexcept { return queue_.size(); }

    // What was started, for the log's trace and the tests.
    struct Started {
        core::VirtualPath file;
        VoiceId voice{};
        std::uint64_t frames{};
        std::uint32_t rate{}, channels{};
        float peak{};       // the file's loudest sample, 0..1
        float rms{};        // the file's level
        float mixed{};      // the volume the mixer plays it at (AudioEngine::voice_volume)
        float master{};     // the master volume
    };
    [[nodiscard]] std::size_t started() const noexcept { return started_; }
    [[nodiscard]] std::size_t failed() const noexcept { return failed_; }
    [[nodiscard]] const Started& last_started() const noexcept { return last_; }
    // The lines it has to tell since the last call (each a whole line,
    // translated); the caller writes them to the log.
    [[nodiscard]] std::vector<std::string> take_problems();

private:
    std::deque<core::VirtualPath> queue_;
    VoiceId playing_{};
    float volume_ = 1.0f;
    SoundCategory category_ = SoundCategory::own_train;
    SpeakerWear speaker_ = SpeakerWear::clean;
    std::size_t started_ = 0, failed_ = 0;
    Started last_;
    std::set<std::string> told_; // the files already told about
    std::vector<std::string> problems_;
};

} // namespace openrts::audio
