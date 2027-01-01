// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <vector>

#include <openrts/audio/audio_engine.hpp>
#include <openrts/audio/voice.hpp>

// One speaker's talks where they are heard, between the network and the
// mixer's stream they play from: the game's radio and the АРМ's selector
// alike (openRTS's own, 2026-12-27; docs/net.md, "The listener's reserve").
//
// The frames come numbered, each once (net::VoiceCollector), late, bunched
// and out of order; those in their turn go to the stream at once, one that
// is missing is waited for while the stream has something to play, then
// made up by Opus. The reserve is how late a frame may come and still have
// its place: a talk begins to play so much after its frames begin to come,
// and again after the stream has run dry. It follows the link: 60 ms on an
// even one, up to 240 ms, raised by the first frame later than it allows,
// lowered by a step in 5 s once 10 s went without need of it. A talk that
// plays gets a greater reserve where a frame is missing anyway (made up,
// and still waited for) and in the speech's pauses, 20 ms at a time; a
// lesser one, and what a stalled link's burst left waiting, by every other
// quiet frame of a pause left out.
namespace openrts::audio {

class VoicePlayout {
public:
    static constexpr int least_reserve = 3; // frames of 20 ms
    static constexpr int most_reserve = 12;
    // The mixer's stream for it (AudioEngine::open_stream) waits for no more
    // of its own: the reserve is kept here.
    static constexpr std::size_t stream_prime = voice_frame;
    // A speaker silent for so long (s) is forgotten, his reserve with him: it
    // is at its least by then.
    static constexpr double remembered = 60.0;

    // The stream it fills, as the mixer has it now.
    struct Stream {
        std::size_t queued{}; // samples waiting in it
        bool playing = false; // false: it ran dry
    };
    // The next 20 ms handed out: which frame of the talk they are; or made
    // up, in its place or to wait for it.
    struct Piece {
        std::uint16_t sequence{};
        bool made_up = false;
    };
    // This talk's frames (the last one's, once it is over): played as they
    // came; of them out of a repeat; never come, or too late; left out to
    // catch up.
    struct Count {
        std::uint32_t frames{}, restored{}, lost{}, left_out{};
    };

    // A new talk: its frames numbered anew. The reserve stays the speaker's.
    void begin(double now);
    // A frame of the talk (none goes on: a talk begins with it).
    void put(std::uint16_t sequence, std::vector<std::uint8_t> opus, bool restored, double now);
    // The talk's end, its number: what came plays out.
    void end(std::uint16_t sequence);
    // The same where the end itself did not come.
    void cut();
    // The next 20 ms (voice_frame samples) for the stream; nothing: enough
    // is in it, or a frame is waited for. To be asked till then, each main
    // loop's frame.
    std::optional<Piece> next(const Stream& stream, double now, float* samples);

    // All of it with the mixer's stream: the frames through
    // `heard` (the radio's sound, the leveller: voice_frame samples in
    // place) into it, the talk's end. True once, when a talk is over.
    bool feed(AudioEngine& engine, AudioEngine::StreamId stream, double now, const std::function<void(float*)>& heard);

    // A talk is on (its end not come, or not handed out yet).
    [[nodiscard]] bool going() const noexcept { return going_; }
    // Nothing came for half a second, or the talk is over: the stream plays
    // out what it has.
    [[nodiscard]] bool quiet(const double now) const noexcept { return !going_ || now - heard_ > stalled_after; }
    [[nodiscard]] const Count& count() const noexcept { return count_; }
    // What a talk waits for before it plays, now: frames, and ms for the log.
    [[nodiscard]] int reserve() const noexcept;
    [[nodiscard]] int reserve_ms() const noexcept { return reserve() * 20; }

private:
    struct Waiting {
        std::vector<std::uint8_t> opus;
        bool restored = false;
    };
    static constexpr double stalled_after = 0.5; // s without a frame: the stream plays out
    static constexpr double gone_after = 2.0;    // ... and the talk is over, its end lost

    [[nodiscard]] std::int64_t place(std::uint16_t sequence);
    void measure(std::int64_t at, double now);
    void settle(double now);
    void look(const Stream& stream, double now);
    [[nodiscard]] double wanted() const noexcept;
    [[nodiscard]] double ahead(const Stream& stream, double now) const noexcept;
    [[nodiscard]] bool pause(const float* samples);

    VoiceDecoder decoder_;
    std::map<std::int64_t, Waiting> waiting_; // by its place in the talk
    std::int64_t newest_ = 0, next_ = 0;      // places; next_: the first not handed out
    std::optional<std::int64_t> end_;
    bool going_ = false, over_ = false;
    bool placed_ = false, started_ = false;   // a frame came; one was handed out
    bool held_ = true;                        // the stream is dry: till the reserve is there
    double heard_ = -1.0e9;
    Count count_;

    // The reserve wanted (s) and when it was last needed; the talk's
    // earliest arrival against its numbers, over the last 5 to 10 s.
    double need_ = least_reserve * 0.02;
    double needed_at_ = -1.0e9;
    double earliest_[2] = {1.0e18, 1.0e18};
    double earliest_since_ = 0.0;
    double put_at_ = 1.0e18, put_latest_ = 0.0; // the frames that came together, the latest of them
    // The main loop: when it last asked, the longest between two asks (falling).
    double asked_ = -1.0e9, between_ = 0.017;
    // The speech's level (its loud frames'), for its pauses.
    float loud_ = 0.0f;
    bool left_out_ = false; // the frame before this one
    bool longer_ = false;   // the pause's frame is followed by one more
};

} // namespace openrts::audio
