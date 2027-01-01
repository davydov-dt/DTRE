// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Recordings and snapshots of a simulator's session
// (docs/signalling-recordings.md). A recording is what the session started
// from (a scenario or a snapshot), every command and every action of the
// simulator's menu with its tick and its place among that tick's, and the
// tick and the state's hash it ended in. Played again on the same line it
// gives the same state byte for byte: a dispatcher saves one, a developer
// puts the file into tests/data/signalling and it is a regression test.
//
// Both files carry the format's version and the version of the model's
// rules. An older format is read through explicit migrations, one per
// version; where there is none the answer is a line saying so, not a crash.

#include <openrts/core/json5.hpp>
#include <openrts/signalling/sim/simulator.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::signalling::sim {

struct Recording {
    int format = 0;
    int rules = 0;
    std::string title;
    std::string line;  // the line's file name
    std::string infra; // its infrastructure's hash
    core::json5::Value start; // {scenario: …} or {snapshot: …}
    std::vector<Input> inputs; // by tick, then by n
    Tick end_tick = 0;
    std::string end_hash;
    core::json5::Value end_state; // the canonical state at the end (to show what changed)
};

// Everything the simulator has been given since it started, ending now.
[[nodiscard]] Recording make_recording(const Simulator& sim, std::string title = {});
// The file's text.
[[nodiscard]] std::string write_recording(const Recording& recording, const Simulator& sim);
[[nodiscard]] std::string write_recording(const Recording& recording, const Infrastructure& infra, std::int64_t start_s);

struct ReadResult {
    std::optional<Recording> recording;
    std::string error;              // why it cannot be read, in the interface's language
    std::vector<std::string> notes; // the migrations it went through, an older rules' version
    [[nodiscard]] bool ok() const noexcept { return recording.has_value(); }
};
[[nodiscard]] ReadResult read_recording(std::string_view text, const Line& line);

struct ReplayResult {
    std::string error; // it could not be played
    Tick tick = 0;
    std::string hash;
    bool matches = false;           // the hash is the recording's
    std::unique_ptr<Simulator> sim; // as it ended
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};
// on_step: called after every tick (to print the journal of what happens).
[[nodiscard]] ReplayResult replay(const Recording& recording, std::shared_ptr<const Line> line,
                                  const std::function<void(const Simulator&, const StepOutput&)>& on_step = {});

// The simulator's start from a recording's (or a snapshot file's) start.
[[nodiscard]] std::unique_ptr<Simulator> start_from(const core::json5::Value& start, std::shared_ptr<const Line> line, std::string& error);

// A snapshot's file and back.
[[nodiscard]] std::string write_snapshot(const Simulator& sim);
[[nodiscard]] std::unique_ptr<Simulator> read_snapshot(std::string_view text, std::shared_ptr<const Line> line, std::string& error);

// The lines of two canonical texts that differ: "- " what was, "+ " what is.
[[nodiscard]] std::vector<std::string> state_difference(const std::string& before, const std::string& after, std::size_t limit = 40);

// --- Versions

// One step of a file's format: from `from` to `from + 1`, changing the parsed
// file in place; it returns what stops it, or nothing.
struct Migration {
    int from = 0;
    std::function<std::string(core::json5::Value&)> apply;
};
// The steps this program knows, for recordings and for snapshots.
[[nodiscard]] const std::vector<Migration>& recording_migrations();
[[nodiscard]] const std::vector<Migration>& snapshot_migrations();
// Brings a parsed file to `current` by the table's steps and sets its
// `format`; the answer is empty, or the line that says why it cannot.
[[nodiscard]] std::string migrate(core::json5::Value& root, int current, const std::vector<Migration>& table, std::vector<std::string>* notes = nullptr);

} // namespace openrts::signalling::sim
