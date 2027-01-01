// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A line's speeds and grades (docs/native-signalling-implementation.md, "The
// trainer on a real route"): by each edge of the interlocking's graph, the
// speed limits in force along it each way for passenger and for freight
// trains, and the grades. The interlocking itself needs none of it, so it is
// no part of the infrastructure and of its hash: the trainer's trains run by
// it (sim/simulator.cpp, a scenario with `dynamics`), and the running times
// of a route's timetable are counted from it (sim/timetable_line.hpp).
//
// Plain data: a real route's is read from its track database
// (route_profile.hpp), a test builds its own.

#include <openrts/core/json5.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace openrts::signalling {

struct LineProfile {
    // A value from a place of the edge on: millimetres from the edge's a.
    struct Step {
        std::int32_t at_mm = 0;
        std::int32_t value = 0;
        friend bool operator==(const Step&, const Step&) = default;
    };
    struct Edge {
        // [0: the odd way, 1: the even one][0: passenger trains, 1: freight trains]: mm/s; 0: no limit.
        std::array<std::array<std::vector<Step>, 2>, 2> limits;
        // Millionths rising from a to b (1 per mille is 1000).
        std::vector<Step> grades;
        friend bool operator==(const Edge&, const Edge&) = default;
    };
    std::vector<Edge> edges; // by the graph's edge
    std::string hash;        // of the text below; a recording names it

    [[nodiscard]] bool empty() const noexcept { return edges.empty(); }

    // A train's kind (sim::TrainPlan::kind) as the limits know it: a passenger or a suburban train
    // obeys the passenger trains' limits, a freight one the freight trains', any other both.
    struct Classes {
        std::uint8_t first = 0, last = 1;
    };
    [[nodiscard]] static Classes classes(std::uint8_t train_kind) noexcept;

    // The lowest limit over a part of an edge, mm/s (0: none). `dir`: the way the train runs.
    [[nodiscard]] std::int32_t limit_over(std::uint32_t edge, std::int64_t from_mm, std::int64_t to_mm, int dir, std::uint8_t train_kind) const noexcept;
    // The rise over a part of an edge from a towards b: millionths times millimetres.
    [[nodiscard]] std::int64_t rise_over(std::uint32_t edge, std::int64_t from_mm, std::int64_t to_mm) const noexcept;
    // The parts of an edge's limits in the order a train running `dir` meets them from `from_mm` on (a
    // place of the edge; the part it is in comes first): f(millimetres from `from_mm` to the part's near
    // end, never below 0; the limit there).
    template <class F> void limits_ahead(std::uint32_t edge, std::int64_t from_mm, std::int32_t length_mm, int dir, std::uint8_t train_kind, F&& f) const {
        if (edge >= edges.size()) return;
        const auto cls = classes(train_kind);
        for (std::uint8_t c = cls.first; c <= cls.last; ++c) {
            const auto& steps = edges[edge].limits[dir > 0 ? 0 : 1][c];
            if (dir > 0) {
                for (std::size_t i = 0; i < steps.size(); ++i) {
                    const std::int64_t end = i + 1 < steps.size() ? steps[i + 1].at_mm : length_mm;
                    if (end <= from_mm) continue;
                    f(std::max<std::int64_t>(0, steps[i].at_mm - from_mm), steps[i].value);
                }
            } else {
                for (std::size_t i = steps.size(); i-- > 0;) {
                    const std::int64_t end = i + 1 < steps.size() ? steps[i + 1].at_mm : length_mm;
                    if (steps[i].at_mm >= from_mm) continue;
                    f(std::max<std::int64_t>(0, from_mm - end), steps[i].value);
                }
            }
        }
    }

    // Each list in order, no two neighbours alike, and the hash.
    void finish();
};

[[nodiscard]] core::json5::Value profile_value(const LineProfile& profile);

} // namespace openrts::signalling
