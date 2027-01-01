// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <optional>
#include <string>
#include <vector>

#include <openrts/net/v2/messages.hpp>
#include <openrts/tape/report.hpp>

namespace openrts::viewer {

// "A tape in a network game" (docs/tape.md, "Handed in for decoding"): one
// is kept by itself while the player drives (TrainView::keep_tape); on by
// default, remembered ("network_tape"). It goes nowhere without his word.
[[nodiscard]] bool network_tape();
void set_network_tape(bool on);

// The driver's side of handing a tape in to the server (server/tape_desk.hpp
// is the other): the tapes finished in this game, one packed on a thread
// (tape/archive.hpp), sent in pieces, each when the server has answered the
// one before, and what the server found on it; the window that asks at the
// trip's end and shows all this. A connection that broke meanwhile: sent
// from the start once it is back.
class TapeHandIn {
public:
    enum class Stage : std::uint8_t { ready, packing, sending, decoding, decoded, refused };
    struct Tape {
        std::filesystem::path file;
        double way{}; // m
        Stage stage = Stage::ready;
        std::string why;         // refused: why
        tape::TapeReport report; // decoded
        bool shown = false;      // offered in the window already
        // On its way.
        struct Packed {
            std::string bytes, error;
        };
        std::future<Packed> packing;
        std::string bytes;
        std::uint32_t id{}; // of this sending, 0 none yet
        std::uint64_t next{};
        bool waits = false;
        double asked_at{};
    };
    using Send = std::function<bool(const net::v2::TapePart& part)>;

    // A tape finished: he may hand it in.
    void add(const std::filesystem::path& file, double way);
    // His word: packed and sent (again, when the server refused it).
    void hand_in(const std::filesystem::path& file);
    // Each frame. `linked`: a server that takes tapes is there.
    void step(double now, bool linked, const Send& send);
    void answer(const net::v2::TapeAnswer& answer, double now);

    [[nodiscard]] const std::vector<Tape>& tapes() const noexcept { return tapes_; }
    // What is on its way: 0..1 of it sent.
    [[nodiscard]] static float sent(const Tape& tape) noexcept;
    // Its stage in words: "being sent: 40 %", "violations: 2", ...
    [[nodiscard]] static std::string stage_text(const Tape& tape);

    void open() noexcept { open_ = true; }
    // The window; `trip_over`: he has no train now, so it opens by itself
    // for a tape not offered yet. The tape he asked to see on its paper.
    std::optional<std::filesystem::path> draw(bool linked, bool trip_over);

private:
    [[nodiscard]] Tape* of(const std::filesystem::path& file);
    std::vector<Tape> tapes_; // the oldest first
    std::uint32_t last_id_ = 0;
    double send_at_ = 0.0;
    bool open_ = false;
    bool facts_ = false;
};

} // namespace openrts::viewer
