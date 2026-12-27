// The listener's reserve (audio/voice_playout.hpp, 2026-12-27) on drawn
// patterns of the frames' arrival: an even link, 5 % of the frames lost and
// brought back by the datagrams after them, frames in bunches, a hang of
// 300 ms, frames out of order. A stream as the mixer has it is played
// 10 ms at a time while the main loop comes 60 times a second; the figures
// beside the ones of the listener before (60 ms, fixed, a missing frame made
// up at once) are printed.

#include <openrts/audio/voice_playout.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace audio = openrts::audio;

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (condition) return;
    ++failures;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
}

// Something like speech: words of 0.3 to 0.9 s with pauses of 0.15 to
// 0.45 s between them, a little noise under it all; its Opus frames.
std::vector<std::vector<std::uint8_t>> speech(const std::size_t frames) {
    std::mt19937 random(7);
    std::uniform_real_distribution<float> any(0.0f, 1.0f);
    audio::VoiceEncoder encoder;
    std::vector<std::vector<std::uint8_t>> out;
    float samples[audio::voice_frame];
    double phase = 0.0, level = 0.0, pitch = 120.0;
    int left = 25;
    bool word = true;
    for (std::size_t f = 0; f < frames; ++f) {
        if (--left <= 0) {
            word = !word;
            left = static_cast<int>(word ? 15 + any(random) * 30 : 8 + any(random) * 15);
            pitch = 95.0 + any(random) * 70.0;
        }
        for (auto& s : samples) {
            level += ((word ? 1.0 : 0.0) - level) * 0.002;
            phase += pitch / audio::voice_rate;
            double v = 0.0;
            for (int h = 1; h <= 12; ++h) v += std::sin(2.0 * 3.14159265358979 * phase * h) / h;
            s = static_cast<float>(level * 0.12 * v) + (any(random) - 0.5f) * 0.003f;
        }
        out.push_back(encoder.encode(samples));
    }
    return out;
}

struct Arrival {
    double at{}; // s
    std::uint16_t sequence{};
    bool restored = false;
};

// The mixer's stream (audio_engine.cpp, stream_read), its samples known by their frame.
struct Stream {
    std::deque<std::pair<int, bool>> frames; // sequence, made up
    std::size_t taken = 0;                   // of the first one
    std::size_t prime = audio::voice_frame * 3;
    bool playing = false, ending = false;
    [[nodiscard]] std::size_t queued() const { return frames.size() * audio::voice_frame - taken; }
};

struct Listener {
    std::function<void(const Arrival&, double)> came;
    std::function<void(Stream&, double)> look; // the main loop's frame
};

struct Heard {
    std::uint32_t lost{}, restored{};
    int dry_ms = 0;         // silence within the talk, from its first sound to its last
    int dry_late_ms = 0;    // of it from the 3rd second on
    double delay_mean = 0;  // mouth to ear without the way itself, ms
    double delay_end = 0;   // of the last second
    int reserve_ms = 60;
};

// Plays the arrivals; the frame `n` was said at n * 20 ms.
Heard play(std::vector<Arrival> arrivals, Listener listener, Stream& stream, const double length) {
    std::stable_sort(arrivals.begin(), arrivals.end(), [](const Arrival& a, const Arrival& b) { return a.at < b.at; });
    Heard out;
    std::size_t next = 0;
    double loop_at = 0.0, last_sound = -1.0, first_sound = -1.0;
    double sum = 0.0, sum_end = 0.0;
    int counted = 0, counted_end = 0;
    std::vector<double> dry;
    for (int ms = 0; ms < static_cast<int>(length * 1000.0); ++ms) {
        const double t = ms / 1000.0;
        if (t >= loop_at) {
            loop_at += 1.0 / 60.0;
            for (; next < arrivals.size() && arrivals[next].at <= t; ++next) listener.came(arrivals[next], t);
            listener.look(stream, t);
        }
        if (ms % 10 != 0) continue;
        // The sound card takes 10 ms.
        std::size_t wanted = audio::voice_rate / 100;
        const auto queued = stream.queued();
        if (!stream.playing && (queued >= stream.prime || (stream.ending && queued > 0))) stream.playing = true;
        while (stream.playing && wanted > 0 && !stream.frames.empty()) {
            if (stream.taken == 0 && !stream.frames.front().second) {
                const double delay = (t - stream.frames.front().first * 0.02) * 1000.0;
                sum += delay;
                ++counted;
                if (t > length - 2.0) {
                    sum_end += delay;
                    ++counted_end;
                }
            }
            const auto part = (std::min)(wanted, audio::voice_frame - stream.taken);
            stream.taken += part;
            wanted -= part;
            if (stream.taken == audio::voice_frame) {
                stream.taken = 0;
                stream.frames.pop_front();
            }
            last_sound = t;
            if (first_sound < 0.0) first_sound = t;
        }
        if (wanted > 0) {
            stream.playing = false;
            if (first_sound >= 0.0) dry.push_back(t);
        }
    }
    for (const double t : dry) {
        if (t >= last_sound) break;
        out.dry_ms += 10;
        if (t >= 3.0) out.dry_late_ms += 10;
    }
    out.delay_mean = counted > 0 ? sum / counted : 0.0;
    out.delay_end = counted_end > 0 ? sum_end / counted_end : 0.0;
    return out;
}

// The listener as it was until 2026-12-27.
struct Before {
    int next = 0;
    std::uint32_t lost = 0;
    std::vector<Arrival> waiting;
    Listener make() {
        return {[this](const Arrival& a, double) {
                    if (!a.restored) waiting.push_back(a);
                },
                [this](Stream& stream, double) {
                    for (const auto& a : waiting) {
                        const int gap = a.sequence - next;
                        if (gap < 0) continue;
                        lost += static_cast<std::uint32_t>(gap);
                        for (int i = (std::min)(gap, 3); i > 0; --i) stream.frames.emplace_back(a.sequence - i, true);
                        stream.frames.emplace_back(a.sequence, false);
                        next = a.sequence + 1;
                    }
                    waiting.clear();
                }};
    }
};

struct Now {
    audio::VoicePlayout playout;
    const std::vector<std::vector<std::uint8_t>>& opus;
    explicit Now(const std::vector<std::vector<std::uint8_t>>& frames) : opus(frames) {}
    Listener make() {
        return {[this](const Arrival& a, const double now) { playout.put(a.sequence, opus[a.sequence % opus.size()], a.restored, now); },
                [this](Stream& stream, const double now) {
                    float samples[audio::voice_frame];
                    stream.prime = audio::VoicePlayout::stream_prime;
                    stream.ending = playout.quiet(now);
                    while (const auto piece = playout.next({stream.queued(), stream.playing}, now, samples))
                        stream.frames.emplace_back(piece->sequence, piece->made_up);
                }};
    }
};

struct Both {
    Heard before, now;
};

Both both(const std::string& name, const std::vector<Arrival>& arrivals, const std::vector<std::vector<std::uint8_t>>& opus, const double length) {
    Both out;
    {
        Before listener;
        Stream stream;
        out.before = play(arrivals, listener.make(), stream, length);
        out.before.lost = listener.lost;
    }
    {
        Now listener(opus);
        Stream stream;
        out.now = play(arrivals, listener.make(), stream, length);
        out.now.lost = listener.playout.count().lost;
        out.now.restored = listener.playout.count().restored;
        out.now.reserve_ms = listener.playout.reserve_ms();
        check(listener.playout.count().frames + out.now.lost >= opus.size() - 1, name + ": every frame accounted for");
    }
    const auto line = [&](const char* when, const Heard& h) {
        std::printf("  %-34s %-7s lost %3u, restored %3u, silence %4d ms (%d after 3 s), delay %3.0f ms, at the end %3.0f, reserve %d ms\n", name.c_str(), when,
                    h.lost, h.restored, h.dry_ms, h.dry_late_ms, h.delay_mean, h.delay_end, h.reserve_ms);
    };
    line("before", out.before);
    line("now", out.now);
    return out;
}

} // namespace

int main() {
    const std::size_t frames = 500; // 10 s
    const auto opus = speech(frames);
    const double length = frames * 0.02 + 1.0;
    std::mt19937 random(2026);
    const auto jitter = [&](const double most) { return std::uniform_real_distribution<double>(0.0, most)(random); };
    const auto number = [](const std::size_t n) { return static_cast<std::uint16_t>(n); };

    std::vector<Arrival> even;
    for (std::size_t n = 0; n < frames; ++n) even.push_back({n * 0.02 + 0.03 + jitter(0.004), number(n)});
    const auto a = both("an even link", even, opus, length);
    check(a.now.lost == 0 && a.now.dry_ms == 0 && a.now.reserve_ms == 60, "even: nothing lost, no silence, 60 ms as before");
    check(a.now.delay_mean < a.before.delay_mean + 5.0, "even: heard no later than before");

    // 5 % lost, singly and by two; each back with the next datagram that came.
    {
        std::vector<Arrival> some;
        std::vector<bool> gone(frames, false);
        for (std::size_t n = 1; n + 3 < frames; ++n)
            if (!gone[n - 1] && jitter(1.0) < 0.037) {
                gone[n] = true;
                if (jitter(1.0) < 0.35) gone[++n] = true;
            }
        std::uint32_t dropped = 0;
        for (std::size_t n = 0; n < frames; ++n) {
            dropped += gone[n] ? 1 : 0;
            const std::size_t by = gone[n] ? (gone[n + 1] ? n + 2 : n + 1) : n;
            some.push_back({even[by].at, number(n), gone[n]});
        }
        const auto b = both("5 % lost, repeated", some, opus, length);
        check(dropped > 15 && b.before.lost == dropped, "losses: the listener before made them all up");
        check(b.now.lost == 0 && b.now.restored == dropped && b.now.dry_ms == 0, "losses: all back in their turn, no silence");
        check(b.now.delay_mean < 130.0, "losses: heard within 130 ms");
        // The same losses with an older server: made up as before, none twice.
        std::vector<Arrival> alone;
        for (std::size_t n = 0; n < frames; ++n)
            if (!gone[n]) alone.push_back(even[n]);
        const auto c = both("5 % lost, not repeated", alone, opus, length);
        check(c.now.lost == dropped && c.now.dry_ms == 0, "losses without repeats: made up, no silence");
    }

    // Six at a time every 120 ms.
    {
        std::vector<Arrival> bunches;
        for (std::size_t n = 0; n < frames; ++n) bunches.push_back({(n / 6 + 1) * 0.12 + 0.03, number(n)});
        const auto d = both("bunches of six (120 ms)", bunches, opus, length);
        check(d.now.lost == 0 && d.now.dry_late_ms == 0, "bunches: after the first ones no silence");
        check(d.now.reserve_ms >= 120 && d.now.reserve_ms <= 240, "bunches: the reserve raised to the bunch's length");
        check(d.now.dry_ms <= d.before.dry_ms, "bunches: no more silence than before");
    }

    // The link hangs 0.3 s in the 4th second, then all that waited comes.
    {
        std::vector<Arrival> hang;
        for (std::size_t n = 0; n < frames; ++n) {
            const double at = even[n].at;
            hang.push_back({at >= 4.0 && at < 4.3 ? 4.3 + n * 1e-6 : at, number(n)});
        }
        const auto e = both("a hang of 300 ms", hang, opus, length);
        check(e.now.lost == 0, "hang: nothing lost");
        check(e.now.dry_ms <= 300, "hang: silence for the hang alone");
        check(e.now.reserve_ms == 240, "hang: the reserve at its most");
        check(e.now.delay_end < e.before.delay_end - 15.0, "hang: caught up in the pauses");
    }

    // Every tenth frame 45 ms late, after the two said after it.
    {
        std::vector<Arrival> mixed;
        for (std::size_t n = 0; n < frames; ++n) mixed.push_back({even[n].at + (n % 10 == 5 ? 0.045 : 0.0), number(n)});
        const auto f = both("every tenth 45 ms late", mixed, opus, length);
        check(f.before.lost == 50, "order: the listener before lost each late one");
        check(f.now.lost <= 3 && f.now.dry_late_ms == 0, "order: put in their places (the first ones raise the reserve)");
    }

    // The reserve is the speaker's: kept for the next talk, down by a step
    // in 5 s once 10 s went without need of it.
    {
        audio::VoicePlayout playout;
        for (int n = 0; n < 50; ++n) playout.put(number(n), opus[n], false, n * 0.02);
        playout.put(50, opus[50], false, 1.3); // 0.3 s late
        check(playout.reserve_ms() == 240, "reserve: raised at once by one late frame");
        playout.end(51);
        float samples[audio::voice_frame];
        while (playout.next({}, 1.3, samples)) {
        }
        check(!playout.going() && playout.count().frames == 51 && playout.count().lost == 0, "the end: all of it handed out");
        playout.begin(9.0);
        check(playout.reserve_ms() == 240, "reserve: the same speaker's next talk begins with it");
        playout.begin(17.5);
        check(playout.reserve_ms() == 200, "reserve: two steps down 16 s later");
        playout.begin(70.0);
        check(playout.reserve_ms() == 60, "reserve: at its least within a minute");
    }

    // The next talk in the same main loop's frame as the last of the one before.
    {
        audio::VoicePlayout playout;
        for (int n = 0; n < 50; ++n) playout.put(number(n), opus[n], false, n * 0.02);
        playout.cut();
        playout.begin(49 * 0.02);
        playout.put(0, opus[0], false, 49 * 0.02);
        check(playout.reserve_ms() == 60, "reserve: two talks' frames are not measured against each other");
    }

    // The end lost: played out after half a second, over after two.
    {
        audio::VoicePlayout playout;
        Stream stream;
        float samples[audio::voice_frame];
        playout.put(0, opus[0], false, 0.0);
        check(!playout.next({}, 0.0, samples), "a talk waits for its reserve");
        check(playout.next({}, 0.05, samples).has_value() && !playout.next({960, false}, 0.05, samples), "a frame, and no more of them");
        check(playout.going() && !playout.quiet(0.4) && playout.quiet(0.6), "no end: played out after half a second");
        (void)playout.next({0, false}, 1.0, samples);
        check(playout.going(), "no end: it may go on for two seconds (a stalled link)");
        (void)playout.next({0, false}, 2.1, samples);
        check(!playout.going() && playout.count().lost == 0, "no end: then it is over");
    }

    // The numbers wrap in a long talk; a hole longer than three frames is cut to three.
    {
        audio::VoicePlayout playout;
        float samples[audio::voice_frame];
        playout.put(65535, opus[0], false, 0.0);
        playout.put(0, opus[1], false, 0.02);
        playout.put(10, opus[2], false, 0.3);
        std::vector<audio::VoicePlayout::Piece> pieces;
        playout.end(11);
        while (const auto piece = playout.next({}, 0.3, samples)) pieces.push_back(*piece);
        check(pieces.size() == 6 && pieces[0].sequence == 65535 && pieces[1].sequence == 0 && pieces[2].made_up && pieces[4].sequence == 9 && pieces[5].sequence == 10,
              "the numbers wrap; of a hole of nine three frames are made up");
        check(playout.count().lost == 9 && playout.count().frames == 3, "... and nine counted lost");
    }

    // Seconds behind (a link that stood long): no more than one second waits.
    {
        std::vector<Arrival> stood;
        for (std::size_t n = 0; n < frames; ++n) stood.push_back({(std::max)(even[n].at, even[n].at > 3.0 ? 5.0 + n * 1e-6 : 0.0), number(n)});
        const auto g = both("a hang of 2 s", stood, opus, length);
        check(g.now.delay_end < 1100.0, "a long hang: at most a second behind");
        check(g.now.delay_end < g.before.delay_end, "a long hang: less behind than before");
    }

    if (failures != 0) {
        std::fprintf(stderr, "%d failed\n", failures);
        return 1;
    }
    std::printf("voice playout: ok\n");
    return 0;
}
