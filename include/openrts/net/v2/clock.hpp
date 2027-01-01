// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>

// One clock for a game (docs/net-protocol-v2.md item 5, step 2; docs/net.md,
// "The world and the clock"): the server's. Its clock is its steady clock
// in microseconds, the one its pongs answer by; the motion of every train
// carries the server's time of the place it gives (openrts_train_motion's
// last field), so every client draws every train on one time line, from the
// first sample, without guessing each sender's clock for itself.
namespace openrts::net::v2 {

// What a client knows of the server's clock: none yet (no pong back), or
// the offset it uses (the server's clock minus its own, µs), half the best
// round trip (the best pong's middle is at most so far from the truth, the
// offset used at most twice that while it eases to it) and from how many
// pongs.
struct ClockReading {
    bool ready = false;
    std::int64_t offset_us{};
    std::uint64_t error_us{};
    std::size_t samples{};
};

// The server's clock as a client sees it. Every pong is a sample: the ping
// left at `sent` (our clock), the server answered at `answered` (its clock),
// the pong came back at `back` (ours). The server's clock read `answered`
// somewhere between the two, at their middle when the way there took as
// long as the way back: off by at most half the round trip. Of the last
// samples the one with the shortest round trip says it best (a ping held up
// behind other bytes only lengthens its round trip). The offset used:
// the first sample's at once; then moved at once into what the best sample
// allows (its middle plus or minus half its round trip) when it lies
// outside, and within that eased to its middle at most `ease_per_s` a
// second, so the trains drawn by it never jump.
class ServerClock {
public:
    static constexpr std::size_t window = 8;          // samples kept (a ping every 2 s: 16 s)
    static constexpr std::int64_t ease_per_s = 500;   // µs a second
    static constexpr std::uint64_t worst_round_trip = 10'000'000; // a sample over 10 s is no sample

    // A pong: false when it says nothing (came back before it left, or too late).
    bool sample(std::uint64_t sent_us, std::uint64_t answered_us, std::uint64_t back_us);
    [[nodiscard]] bool ready() const noexcept { return ready_; }
    // The server's clock minus ours, as used (µs).
    [[nodiscard]] std::int64_t offset_us() const noexcept { return offset_; }
    // The best sample's own offset and half its round trip: how far that
    // can be from the truth (none when the way there and back are alike);
    // the offset used lies within that much of it.
    [[nodiscard]] std::int64_t best_offset_us() const noexcept;
    [[nodiscard]] std::uint64_t error_us() const noexcept;
    [[nodiscard]] std::size_t samples() const noexcept { return samples_.size(); }
    [[nodiscard]] ClockReading reading() const noexcept { return {ready_, offset_, error_us(), samples_.size()}; }
    [[nodiscard]] std::uint64_t to_server(std::uint64_t ours_us) const noexcept {
        return static_cast<std::uint64_t>(static_cast<std::int64_t>(ours_us) + offset_);
    }
    [[nodiscard]] std::uint64_t to_ours(std::uint64_t server_us) const noexcept {
        return static_cast<std::uint64_t>(static_cast<std::int64_t>(server_us) - offset_);
    }

private:
    struct Sample {
        std::uint64_t at{};        // when it came back (ours)
        std::int64_t offset{};     // the server's minus ours at the middle
        std::uint64_t round_trip{};
    };
    [[nodiscard]] const Sample* best() const noexcept;
    std::deque<Sample> samples_;
    bool ready_ = false;
    std::int64_t offset_ = 0;
    std::uint64_t eased_at_ = 0;
};

// A sender's own clock put on ours (the server's, for the motion it
// relays): the sender's times are exact among themselves (its physics'
// steps), only where they lie on our clock is not known. The earliest
// arrival seen says it (the least delay of the way), let rise 0.1 ms a
// second for the two clocks' drift; the base used eases to it at most 2 ms
// a second, so the spacing of the samples stays the sender's. The same
// estimate each openRTS client made for every other player's train before
// step 2 (net::RemoteMotion's FastClock in the viewer), made once now, on
// the server.
class SenderClock {
public:
    // A sample its sender timed `sent_ms` (its clock in ms, wrapping), that
    // arrived at `arrived_us` (ours): its time on our clock (µs). One older
    // than the last (by UDP) is placed without moving the estimate.
    [[nodiscard]] std::uint64_t place(std::uint32_t sent_ms, std::uint64_t arrived_us);
    // The base used (ours minus the sender's at its samples, µs) and how late
    // the last sample came against it.
    [[nodiscard]] std::int64_t base_us() const noexcept { return base_; }
    [[nodiscard]] std::int64_t late_us() const noexcept { return late_; }

private:
    bool set_ = false;
    std::uint32_t last_ms_ = 0;
    std::int64_t sent_us_ = 0; // the sender's clock unwrapped (µs)
    std::int64_t least_ = 0;
    std::int64_t base_ = 0;
    std::int64_t late_ = 0;
    std::uint64_t heard_us_ = 0; // ours, the last arrival
};

} // namespace openrts::net::v2
