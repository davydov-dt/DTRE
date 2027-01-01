// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <openrts/core/vfs.hpp>

namespace openrts::audio {

// A decoded sound file: interleaved 32-bit float frames at the file's own
// rate and channel count.
struct AudioClip {
    std::vector<float> samples;
    std::uint32_t channels{};
    std::uint32_t sample_rate{};
    std::uint64_t frames{};
    // Loop region in frames, [loop_start, loop_end); empty when the file has
    // none. Taken from the first `smpl` loop, else the first two cue points.
    std::uint64_t loop_start{};
    std::uint64_t loop_end{};

    [[nodiscard]] bool has_loop() const noexcept { return loop_end > loop_start; }
};

// Decodes a WAV (or another format miniaudio reads: OGG, MP3, FLAC) from
// memory. Any WAV a sound pack may bring: PCM 8/16/24/32 bits, float 32/64,
// A-law, µ-law, IMA and MS ADPCM, an MP3 inside a WAV (format 0x0055), the
// chunks in any order (a `LIST` before `fmt `), a data size never filled in
// (0 or past the end: the rest of the file). `error` gets why one is not
// read, in the player's language.
[[nodiscard]] std::shared_ptr<const AudioClip> decode_clip(std::string_view bytes, std::string* error = nullptr);
[[nodiscard]] std::shared_ptr<const AudioClip> load_clip(const core::Vfs& vfs, const core::VirtualPath& file,
                                                         std::string* error = nullptr);

// The sound file a script's `File ( "name" )` plays: the first existing
// candidate (formats::sound_file_candidates). A compressed file with the same
// name next to it (.ogg, .flac, .mp3) is preferred, so content can ship WAV
// for MSTS/RTS and a smaller file for openRTS without changing the script.
[[nodiscard]] std::optional<core::VirtualPath> find_sound_file(const core::Vfs& vfs, const core::VirtualPath& script,
                                                               std::string_view name);

// Clips by virtual path, decoded on first use and kept while referenced or
// until clear(). Failed loads are remembered, so a missing file is reported once.
class SoundBank {
public:
    explicit SoundBank(std::shared_ptr<const core::Vfs> vfs) : vfs_(std::move(vfs)) {}

    // A file that cannot be read or decoded: told in the log once ("звук
    // '<file>': <why>").
    [[nodiscard]] std::shared_ptr<const AudioClip> get(const core::VirtualPath& file);
    // The same, nothing told: `error` gets why (each time it is asked), the
    // caller tells it in its own words.
    [[nodiscard]] std::shared_ptr<const AudioClip> get(const core::VirtualPath& file, std::string& error);
    void clear() {
        clips_.clear();
        errors_.clear();
    }
    [[nodiscard]] std::size_t size() const noexcept { return clips_.size(); }

private:
    std::shared_ptr<const core::Vfs> vfs_;
    std::unordered_map<std::string, std::shared_ptr<const AudioClip>> clips_;
    std::unordered_map<std::string, std::string> errors_; // why a file failed
};

} // namespace openrts::audio
