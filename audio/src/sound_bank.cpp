// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/audio/sound_bank.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <optional>

#include <openrts/formats/sound.hpp>
#include <openrts/ui/text.hpp>

#include "miniaudio_config.hpp"

namespace openrts::audio {
namespace {

[[nodiscard]] std::uint32_t u32(const std::string_view bytes, const std::size_t offset) {
    std::uint32_t value = 0;
    if (offset + 4 <= bytes.size()) std::memcpy(&value, bytes.data() + offset, 4);
    return value;
}

// Loop region from the RIFF chunks: the first `smpl` loop (end inclusive),
// else the span between the first two `cue ` points.
void read_loop(const std::string_view bytes, AudioClip& clip) {
    if (bytes.size() < 12 || bytes.substr(0, 4) != "RIFF" || bytes.substr(8, 4) != "WAVE") return;
    std::vector<std::uint64_t> cues;
    for (std::size_t offset = 12; offset + 8 <= bytes.size();) {
        const auto id = bytes.substr(offset, 4);
        const std::size_t size = u32(bytes, offset + 4);
        const std::size_t body = offset + 8;
        if (id == "smpl" && size >= 36 && u32(bytes, body + 28) > 0 && body + 36 + 24 <= bytes.size()) {
            const auto start = u32(bytes, body + 36 + 8);
            const auto end = u32(bytes, body + 36 + 12);
            if (end > start) {
                clip.loop_start = start;
                clip.loop_end = static_cast<std::uint64_t>(end) + 1;
                break;
            }
        } else if (id == "cue " && size >= 4) {
            const auto count = u32(bytes, body);
            for (std::uint32_t i = 0; i < count && body + 4 + (i + 1) * 24 <= bytes.size(); ++i) {
                cues.push_back(u32(bytes, body + 4 + i * 24 + 20));
            }
        }
        offset = body + size + (size & 1);
    }
    if (!clip.has_loop() && cues.size() >= 2) {
        std::sort(cues.begin(), cues.end());
        clip.loop_start = cues[0];
        clip.loop_end = cues[1];
    }
    if (clip.loop_end > clip.frames) clip.loop_end = clip.frames;
    if (clip.loop_start >= clip.loop_end) clip.loop_start = clip.loop_end = 0;
}

[[nodiscard]] std::uint16_t u16(const std::string_view bytes, const std::size_t offset) {
    std::uint16_t value = 0;
    if (offset + 2 <= bytes.size()) std::memcpy(&value, bytes.data() + offset, 2);
    return value;
}

[[nodiscard]] std::string le32(const std::uint32_t v) { return std::string(reinterpret_cast<const char*>(&v), 4); }

// A RIFF WAVE file's chunks as they are found, whatever their order (a
// `LIST` before `fmt `, a `fact`, a `smpl` after the data): the `fmt `
// chunk's body, the `fact` chunk's, and the data's bytes, cut at the file's
// end (a writer that never went back to fill in the size leaves 0 or
// 0xFFFFFFFF there, or more than there is).
struct RiffWave {
    std::string_view format, fact, data;
    bool data_size_wrong = false;
};
[[nodiscard]] std::optional<RiffWave> read_riff_wave(const std::string_view bytes) {
    if (bytes.size() < 12 || bytes.substr(0, 4) != "RIFF" || bytes.substr(8, 4) != "WAVE") return std::nullopt;
    RiffWave out;
    for (std::size_t offset = 12; offset + 8 <= bytes.size();) {
        const auto id = bytes.substr(offset, 4);
        std::size_t size = u32(bytes, offset + 4);
        const std::size_t body = offset + 8;
        const std::size_t left = bytes.size() - body;
        if (id == "data") {
            if (size == 0 || size > left) {
                out.data_size_wrong = true;
                size = left;
            }
            out.data = bytes.substr(body, size);
        } else if (size > left) {
            size = left;
        }
        if (id == "fmt ") out.format = bytes.substr(body, size);
        else if (id == "fact") out.fact = bytes.substr(body, size);
        offset = body + size + (size & 1);
    }
    return out;
}

// The format tag's name for a message ("0x0160").
[[nodiscard]] std::string format_tag_name(const std::uint16_t tag) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%04X", static_cast<unsigned>(tag));
    return text;
}

// Decodes with miniaudio, as `encoding` says (unknown: it tries each).
[[nodiscard]] std::shared_ptr<AudioClip> miniaudio_decode(const std::string_view bytes, const ma_encoding_format encoding) {
    auto config = ma_decoder_config_init(ma_format_f32, 0, 0);
    config.encodingFormat = encoding;
    ma_decoder decoder;
    if (ma_decoder_init_memory(bytes.data(), bytes.size(), &config, &decoder) != MA_SUCCESS) return nullptr;
    auto clip = std::make_shared<AudioClip>();
    clip->channels = decoder.outputChannels;
    clip->sample_rate = decoder.outputSampleRate;
    ma_uint64 length = 0;
    if (ma_decoder_get_length_in_pcm_frames(&decoder, &length) == MA_SUCCESS && length > 0) {
        clip->samples.resize(static_cast<std::size_t>(length) * clip->channels);
        ma_uint64 read = 0;
        ma_decoder_read_pcm_frames(&decoder, clip->samples.data(), length, &read);
        clip->frames = read;
    } else {
        // Length unknown: read in blocks.
        std::vector<float> block(4096 * static_cast<std::size_t>(clip->channels));
        for (;;) {
            ma_uint64 read = 0;
            if (ma_decoder_read_pcm_frames(&decoder, block.data(), 4096, &read) != MA_SUCCESS || read == 0) break;
            clip->samples.insert(clip->samples.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(read * clip->channels));
            clip->frames += read;
        }
    }
    ma_decoder_uninit(&decoder);
    clip->samples.resize(static_cast<std::size_t>(clip->frames) * clip->channels);
    return clip;
}

} // namespace

std::shared_ptr<const AudioClip> decode_clip(const std::string_view bytes, std::string* error) {
    const auto fail = [&](const std::string& message) -> std::shared_ptr<const AudioClip> {
        if (error) *error = message;
        return nullptr;
    };
    if (bytes.empty()) return fail(ui::tr("the file is empty"));
    // A WAV: its chunks read here first (docs/sound.md), so that any WAV a
    // voice pack may use plays or says why not: PCM 8/16/24/32 bits, float
    // 32/64, A-law, µ-law, IMA and MS ADPCM through miniaudio; an MP3 in a
    // WAV (format 0x0055, as some editors save it) by its MP3 data; the
    // chunks in any order; a data size never filled in.
    std::shared_ptr<AudioClip> clip;
    if (const auto wave = read_riff_wave(bytes)) {
        if (wave->format.size() < 16) return fail(ui::tr("a WAV without its format (no fmt chunk)"));
        if (wave->data.empty()) return fail(ui::tr("a WAV without sound data (no data chunk, or it is empty)"));
        std::uint16_t tag = u16(wave->format, 0);
        if (tag == 0xFFFE && wave->format.size() >= 26) tag = u16(wave->format, 24); // WAVE_FORMAT_EXTENSIBLE: its subformat
        const std::uint16_t channels = u16(wave->format, 2);
        const std::uint16_t bits = u16(wave->format, 14);
        if (channels == 0) return fail(ui::tr("a WAV with 0 channels in its format"));
        if (tag == 0x0055 || tag == 0x0050) {
            // MPEG audio inside a WAV: its data is an MP3 (or MP2) stream.
            clip = miniaudio_decode(wave->data, ma_encoding_format_mp3);
            if (!clip) return fail(ui::tr("an MP3 inside a WAV (format 0x0055) whose MP3 data cannot be read"));
        } else if (tag == 1 || tag == 3 || tag == 6 || tag == 7 || tag == 2 || tag == 0x11) {
            if ((tag == 1 && bits != 8 && bits != 16 && bits != 24 && bits != 32) || (tag == 3 && bits != 32 && bits != 64))
                return fail(ui::trf("a WAV of %u bits a sample, which is not read (8, 16, 24 or 32 bits; float 32 or 64)",
                                    static_cast<unsigned>(bits)));
            // Written out again plainly for miniaudio (format, fact, data
            // with its real size, in that order): the data size not filled
            // in, the data before the format, chunks it would stop at.
            {
                std::string plain = "WAVE";
                plain += "fmt " + le32(static_cast<std::uint32_t>(wave->format.size())) + std::string(wave->format);
                if (wave->format.size() & 1) plain += '\0';
                if (!wave->fact.empty()) {
                    plain += "fact" + le32(static_cast<std::uint32_t>(wave->fact.size())) + std::string(wave->fact);
                    if (wave->fact.size() & 1) plain += '\0';
                }
                plain += "data" + le32(static_cast<std::uint32_t>(wave->data.size())) + std::string(wave->data);
                plain = "RIFF" + le32(static_cast<std::uint32_t>(plain.size())) + plain;
                clip = miniaudio_decode(plain, ma_encoding_format_wav);
            }
            if (!clip) return fail(ui::trf("a WAV of format %s that cannot be read (damaged?)", format_tag_name(tag).c_str()));
        } else {
            return fail(ui::trf("a WAV of format %s, which is not read: save it as PCM 16 bits (or OGG, MP3, FLAC)",
                                format_tag_name(tag).c_str()));
        }
    } else {
        clip = miniaudio_decode(bytes, ma_encoding_format_unknown);
        if (!clip) return fail(ui::tr("not a sound file openRTS reads (WAV, OGG, MP3, FLAC), or a damaged one"));
    }
    if (clip->frames == 0 || clip->channels == 0) return fail(ui::tr("the sound file has no samples"));
    read_loop(bytes, *clip);
    return clip;
}

std::shared_ptr<const AudioClip> load_clip(const core::Vfs& vfs, const core::VirtualPath& file, std::string* error) {
    std::string read_error;
    const auto bytes = vfs.read(file, &read_error);
    if (!bytes) {
        if (error) *error = read_error;
        return nullptr;
    }
    return decode_clip(*bytes, error);
}

std::optional<core::VirtualPath> find_sound_file(const core::Vfs& vfs, const core::VirtualPath& script,
                                                const std::string_view name) {
    for (const auto& candidate : formats::sound_file_candidates(script, name)) {
        const auto text = candidate.str();
        const auto dot = text.find_last_of('.');
        const auto slash = text.find_last_of('/');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
            const auto stem = text.substr(0, dot);
            for (const char* extension : {".ogg", ".flac", ".mp3"}) {
                const auto variant = core::VirtualPath::parse(stem + extension);
                if (variant && !(*variant == candidate) && vfs.exists(*variant)) return variant;
            }
        }
        if (vfs.exists(candidate)) return candidate;
    }
    return std::nullopt;
}

std::shared_ptr<const AudioClip> SoundBank::get(const core::VirtualPath& file) {
    if (const auto it = clips_.find(file.key()); it != clips_.end()) return it->second;
    std::string error;
    auto clip = get(file, error);
    if (!clip) std::cout << ui::trf("sound '%s': %s", file.str().c_str(), error.c_str()) << '\n';
    return clip;
}

std::shared_ptr<const AudioClip> SoundBank::get(const core::VirtualPath& file, std::string& error) {
    if (const auto it = clips_.find(file.key()); it != clips_.end()) {
        if (!it->second)
            if (const auto why = errors_.find(file.key()); why != errors_.end()) error = why->second;
        return it->second;
    }
    auto clip = load_clip(*vfs_, file, &error);
    if (!clip) errors_[file.key()] = error;
    clips_.emplace(file.key(), clip);
    return clip;
}

} // namespace openrts::audio
