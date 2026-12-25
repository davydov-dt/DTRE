// The САВПЭ's loudspeaker (audio/speaker_filter.hpp): clean leaves the file;
// a car's speaker and a worn-out one keep the voice band and cut the lows
// and the highs, keep the file's level and length, hold the peaks, and give
// the same sound for the same seed.

#include <openrts/audio/speaker_filter.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <cstdio>
#include <vector>

namespace {

using openrts::audio::AudioClip;
using openrts::audio::SpeakerWear;

int failures = 0;

void check(const bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    if (!ok) ++failures;
}

AudioClip tone(const double hz, const std::uint32_t rate = 22050, const std::uint32_t channels = 1, const double seconds = 1.0) {
    AudioClip clip;
    clip.channels = channels;
    clip.sample_rate = rate;
    clip.frames = static_cast<std::uint64_t>(seconds * rate);
    clip.samples.resize(static_cast<std::size_t>(clip.frames) * channels);
    for (std::size_t f = 0; f < clip.frames; ++f)
        for (std::uint32_t c = 0; c < channels; ++c)
            clip.samples[f * channels + c] = static_cast<float>(0.3 * std::sin(2.0 * 3.14159265358979323846 * hz * static_cast<double>(f) / rate));
    return clip;
}

double rms(const std::vector<float>& samples) {
    double sum = 0.0;
    for (const float s : samples) sum += static_cast<double>(s) * s;
    return samples.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(samples.size()));
}

// The level of one frequency in a clip (a single-bin transform).
double level_at(const AudioClip& clip, const double hz) {
    double re = 0.0, im = 0.0;
    for (std::size_t f = 0; f < clip.frames; ++f) {
        const double w = 2.0 * 3.14159265358979323846 * hz * static_cast<double>(f) / clip.sample_rate;
        re += clip.samples[f] * std::cos(w);
        im += clip.samples[f] * std::sin(w);
    }
    return 2.0 * std::sqrt(re * re + im * im) / static_cast<double>(clip.frames);
}

} // namespace

// A 16-bit PCM WAV (to listen to a voice through the speakers: the test's
// tool mode below).
bool read_wav(const char* path, AudioClip& clip) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::vector<unsigned char> d;
    unsigned char buffer[65536];
    for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) d.insert(d.end(), buffer, buffer + n);
    std::fclose(f);
    const auto u16 = [&](std::size_t at) { return static_cast<unsigned>(d[at] | (d[at + 1] << 8)); };
    const auto u32 = [&](std::size_t at) { return static_cast<unsigned>(u16(at) | (u16(at + 2) << 16)); };
    if (d.size() < 12) return false;
    unsigned bits = 0;
    for (std::size_t i = 12; i + 8 <= d.size();) {
        const unsigned size = u32(i + 4);
        if (d[i] == 'f' && d[i + 1] == 'm' && d[i + 2] == 't') {
            clip.channels = u16(i + 10);
            clip.sample_rate = u32(i + 12);
            bits = u16(i + 22);
        } else if (d[i] == 'd' && d[i + 1] == 'a' && d[i + 2] == 't' && d[i + 3] == 'a' && bits == 16 && clip.channels > 0) {
            const std::size_t count = (std::min<std::size_t>)(size, d.size() - i - 8) / 2;
            clip.samples.resize(count);
            for (std::size_t k = 0; k < count; ++k) clip.samples[k] = static_cast<float>(static_cast<std::int16_t>(u16(i + 8 + k * 2))) / 32768.0f;
            clip.frames = count / clip.channels;
            return true;
        }
        i += 8 + size + (size & 1u);
    }
    return false;
}

bool write_wav(const std::string& path, const AudioClip& clip) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const auto put32 = [&](std::uint32_t v) { std::fwrite(&v, 4, 1, f); };
    const auto put16 = [&](std::uint16_t v) { std::fwrite(&v, 2, 1, f); };
    const auto bytes = static_cast<std::uint32_t>(clip.samples.size() * 2);
    std::fwrite("RIFF", 1, 4, f);
    put32(36 + bytes);
    std::fwrite("WAVEfmt ", 1, 8, f);
    put32(16);
    put16(1);
    put16(static_cast<std::uint16_t>(clip.channels));
    put32(clip.sample_rate);
    put32(clip.sample_rate * clip.channels * 2);
    put16(static_cast<std::uint16_t>(clip.channels * 2));
    put16(16);
    std::fwrite("data", 1, 4, f);
    put32(bytes);
    for (const float s : clip.samples) put16(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(std::clamp(s, -1.0f, 1.0f) * 32767.0f))));
    std::fclose(f);
    return true;
}

int main(int argc, char** argv) {
    // The tool: openrts_speaker_filter_test <in.wav> <out prefix> writes
    // <prefix>_car.wav and <prefix>_worn.wav, to listen to.
    if (argc >= 3) {
        AudioClip in;
        if (!read_wav(argv[1], in)) {
            std::printf("not a 16-bit PCM WAV: %s\n", argv[1]);
            return 1;
        }
        for (const auto& [wear, suffix] : {std::pair{SpeakerWear::worn, "_car.wav"}, std::pair{SpeakerWear::broken, "_worn.wav"}}) {
            const auto out = openrts::audio::speaker_filter(in, wear, 7);
            const auto path = std::string(argv[2]) + suffix;
            std::printf("%s: %s\n", path.c_str(), out && write_wav(path, *out) ? "written" : "FAILED");
        }
        return 0;
    }
    const auto voice = tone(1200.0);
    check(openrts::audio::speaker_filter(voice, SpeakerWear::clean, 1) == nullptr, "clean: the file itself is played");
    check(openrts::audio::speaker_filter(AudioClip{}, SpeakerWear::worn, 1) == nullptr, "an empty clip: nothing made");

    for (const auto wear : {SpeakerWear::worn, SpeakerWear::broken}) {
        const char* name = wear == SpeakerWear::worn ? "car speaker" : "worn out";
        std::printf("-- %s\n", name);
        const auto heard = openrts::audio::speaker_filter(voice, wear, 7);
        check(heard && heard->channels == 1 && heard->frames == voice.frames && heard->sample_rate == voice.sample_rate,
              "mono, the same length and rate");
        if (!heard) continue;
        const double in = rms(voice.samples), out = rms(heard->samples);
        std::printf("   rms in %.3f, out %.3f\n", in, out);
        check(out > in * 0.6 && out < in * 1.6, "about the file's level");
        float peak = 0.0f;
        for (const float s : heard->samples) peak = (std::max)(peak, std::abs(s));
        check(peak <= 0.95f, "peaks under 0.95");
        // The band: three tones of one level in one file; the low and the
        // high come out far weaker than the voice's middle.
        AudioClip mix = tone(1200.0);
        const auto low_tone = tone(120.0), high_tone = tone(7000.0);
        for (std::size_t i = 0; i < mix.samples.size(); ++i) mix.samples[i] = 0.5f * (mix.samples[i] + low_tone.samples[i] + high_tone.samples[i]);
        const auto mixed = openrts::audio::speaker_filter(mix, wear, 7);
        if (mixed) {
            const double mid_level = level_at(*mixed, 1200.0), low_level = level_at(*mixed, 120.0), high_level = level_at(*mixed, 7000.0);
            std::printf("   of one file: 1200 Hz %.4f, 120 Hz %.4f, 7000 Hz %.4f\n", mid_level, low_level, high_level);
            check(low_level < mid_level * 0.15, "the lows cut");
            check(high_level < mid_level * 0.15, "the highs cut");
        } else {
            check(false, "the three tones made");
        }
        // The same seed, the same sound.
        const auto again = openrts::audio::speaker_filter(voice, wear, 7);
        check(again && again->samples == heard->samples, "the same seed: the same sound");
        // A stereo file at 8 kHz (old voices): still made, nothing past its top.
        const auto narrow = openrts::audio::speaker_filter(tone(1000.0, 8000, 2), wear, 3);
        bool finite = narrow != nullptr;
        if (narrow)
            for (const float s : narrow->samples) finite = finite && std::isfinite(s);
        check(finite && narrow->channels == 1, "an 8 kHz stereo file: mono, no NaN");
    }
    // A file of rumble alone: not blown up to the file's level (at most 4 times).
    {
        const auto low = openrts::audio::speaker_filter(tone(60.0), SpeakerWear::worn, 7);
        const double kept = low ? level_at(*low, 60.0) : 1.0;
        std::printf("-- 60 Hz alone through a car's speaker: %.4f of 0.3\n", kept);
        check(kept < 0.3 * 0.25, "a rumble stays quiet");
    }
    std::printf(failures ? "FAILED\n" : "all ok\n");
    return failures ? 1 : 0;
}
