// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/tape/analysis.hpp>
#include <openrts/tape/train_kind.hpp>

// A tape decoded (docs/tape.md, "Handed in for decoding"): its figures and
// the findings of the automatic analysis as they are shown, in words. The
// server makes it of a tape handed in and tells it the driver and the
// dispatchers' consoles; it crosses the network as its text.
namespace openrts::tape {

struct ReportFinding {
    Severity weight = Severity::note;
    std::int32_t clock = -1; // the game's, s into the day
    std::string place;       // place_text
    std::string rule;        // its title
    std::string value;       // with its unit
    std::string text;
};

// At most so many findings told; those left out are counted. Violations
// and remarks before facts when there are more.
inline constexpr std::size_t report_findings_most = 300;

struct TapeReport {
    std::string tape;             // its file's name
    std::uint32_t train_number{}; // 0: none on the tape
    TrainKind kind = TrainKind::unknown;
    bool journal = false;         // it has its brake journal
    std::int32_t begun = -1, ended = -1; // the game's clock
    double distance{};            // m
    std::uint32_t seconds{};      // of the game's
    double top_speed{};           // km/h
    std::uint32_t stops{};
    std::uint32_t violations{}, remarks{}; // of all the findings
    std::uint32_t left_out{};     // findings not among those below
    std::vector<ReportFinding> findings; // in the tape's order
};

// Reads the tape (and its journal) and runs the rules over it. Nothing and
// why when it cannot be read or holds no line.
[[nodiscard]] std::optional<TapeReport> decode_tape(const std::filesystem::path& tape, const std::vector<Rule>& rules, std::string& error);

[[nodiscard]] std::string report_text(const TapeReport& report); // JSON5
// The error; empty when `out` is the report.
[[nodiscard]] std::string report_from(std::string_view text, TapeReport& out);

// "23.4 km, 0:41:10, 96 km/h at most, stops: 2".
[[nodiscard]] std::string report_figures(const TapeReport& report);
// "violations: 2, remarks: 1", or that there are none.
[[nodiscard]] std::string report_verdict(const TapeReport& report);

// "30.12 14:02": when a tape came (the clock, s since 1970), by this computer's.
[[nodiscard]] std::string received_text(std::int64_t received);

} // namespace openrts::tape
