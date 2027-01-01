// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// How a train runs, as a timetable counts it (docs/timetables.md, "Running
// times"): a simple model of a train's own strength and of the way before
// it, in whole numbers (millimetres, millimetres a second, ticks of 0.1 s),
// so that the trainer's engine (signalling/sim/simulator.cpp) moves a train
// by the very functions the running times are counted with, and both give
// the same numbers on every machine.
//
// The model: a train gathers speed at its starting acceleration until its
// power no longer gives that much (power / mass / speed), loses some to the
// running resistance (growing with the speed's square) and to the grade
// (9.8 mm/s² a per mille), brakes at one service rate helped or hindered by
// the grade, keeps to the limits of the way (a lower one from its head on, a
// higher one once its whole length has passed) and slows down in time for a
// lower limit or a stop ahead.

#include <openrts/timetables/timetable.hpp>

#include <cstdint>
#include <limits>
#include <vector>

namespace openrts::timetables {

inline constexpr int ticks_per_second = 10;

// 60 km/h is 16667 mm/s.
[[nodiscard]] constexpr std::int32_t mm_s_of_kmh(const int kmh) noexcept {
    return kmh * 2500 / 9;
}
[[nodiscard]] constexpr int kmh_of_mm_s(const std::int32_t mm_s) noexcept {
    return static_cast<int>((static_cast<std::int64_t>(mm_s) * 9 + 1250) / 2500);
}

struct Dynamics {
    std::int32_t vmax_mm_s = 22222;    // its own greatest speed
    std::int32_t accel_mm_s2 = 300;    // the most it gathers speed at (from a stand)
    std::int32_t brake_mm_s2 = 700;    // its service braking on the level
    std::int32_t power_w_t = 0;        // its power at the wheels by its mass, W a tonne; 0: as much as it takes (no limit)
    std::int32_t resist_mm_s2 = 0;     // the running resistance at a walk
    std::int32_t resist100_mm_s2 = 0;  // and what 100 km/h adds to it (it grows with the speed's square)
    friend bool operator==(const Dynamics&, const Dynamics&) = default;
};

// A category's train with what the timetable says of this one (its greatest
// speed, its mass and power where both are known or its cars tell).
[[nodiscard]] Dynamics dynamics_of(Category category, const Composition& composition = {});
// A category's usual length, where a train says none, m.
[[nodiscard]] std::int32_t usual_length_m(Category category, const Composition& composition = {}) noexcept;
// And its usual mass (what dynamics_of counts with), t.
[[nodiscard]] std::int32_t usual_mass_t(Category category, const Composition& composition = {}) noexcept;

// What it can gather at this speed on this grade, mm/s²; below zero: it
// loses speed even at full power. `grade_ppm`: millionths, + rising the way
// it runs (1 per mille is 1000).
[[nodiscard]] std::int32_t acceleration(const Dynamics& dynamics, std::int32_t v_mm_s, std::int32_t grade_ppm) noexcept;
// Its braking on this grade, mm/s² (never under 50).
[[nodiscard]] std::int32_t braking(const Dynamics& dynamics, std::int32_t grade_ppm) noexcept;
// The braking its driver counts on when he slows down in time for a lower limit or a stop: four
// fifths of that, in whole steps of a tick. The rest is his reserve: the grade ahead may be steeper
// than the one under the train, and the speed is whole millimetres a tick.
[[nodiscard]] std::int32_t planned_braking(const Dynamics& dynamics, std::int32_t grade_ppm) noexcept;
// The speed it may have now to be down to `to_mm_s` after `distance_mm`.
[[nodiscard]] std::int32_t speed_for(std::int64_t distance_mm, std::int32_t to_mm_s, std::int32_t brake_mm_s2) noexcept;
// And how far it runs braking from one speed to another.
[[nodiscard]] std::int64_t braking_distance(std::int32_t from_mm_s, std::int32_t to_mm_s, std::int32_t brake_mm_s2) noexcept;

inline constexpr std::int32_t no_cap = std::numeric_limits<std::int32_t>::max();

// What the driver sees in one tick.
struct Drive {
    std::int32_t limit_mm_s = 0;   // the limit in force over the train's length; 0: none but its own
    std::int32_t grade_ppm = 0;    // the mean grade under it
    std::int32_t cap_mm_s = no_cap; // the most it may run at now for what is ahead (speed_for of a stop or a lower limit)
};
// The speed after one tick: it brakes down to what it may run at, else gathers what it can.
[[nodiscard]] std::int32_t next_speed(const Dynamics& dynamics, std::int32_t v_mm_s, const Drive& drive) noexcept;

// The way before a train as a line of numbers: the limits and the grades
// from a place on, in the order of travel.
struct PathProfile {
    struct Limit {
        std::int64_t at_mm = 0;
        std::int32_t mm_s = 0; // 0: none
    };
    struct Grade {
        std::int64_t at_mm = 0;
        std::int32_t ppm = 0;
    };
    std::int64_t length_mm = 0;
    std::vector<Limit> limits; // by at_mm
    std::vector<Grade> grades;

    [[nodiscard]] std::int32_t limit_at(std::int64_t mm) const noexcept;
    // The lowest limit over a train's length (0: none).
    [[nodiscard]] std::int32_t limit_over(std::int64_t tail_mm, std::int64_t head_mm) const noexcept;
    // The mean grade under it.
    [[nodiscard]] std::int32_t grade_over(std::int64_t tail_mm, std::int64_t head_mm) const noexcept;
    // The most a train at `head_mm` running at `v_mm_s` may run at for the lower limits ahead.
    [[nodiscard]] std::int32_t cap_ahead(std::int64_t head_mm, std::int32_t v_mm_s, std::int32_t brake_mm_s2) const noexcept;
    // The steepest rise and fall, the lowest and the highest limit (0: none anywhere) between two places.
    struct Summary {
        std::int32_t rise_ppm = 0, fall_ppm = 0;
        std::int32_t least_mm_s = 0, most_mm_s = 0;
    };
    [[nodiscard]] Summary summary(std::int64_t from_mm, std::int64_t to_mm) const noexcept;
    // Joined to its end (the next part of the way).
    void append(const PathProfile& next);
};

// A run of the train's head from one place of the path to another.
struct Run {
    std::int64_t from_mm = 0;
    std::int64_t to_mm = 0;
    std::int32_t length_mm = 0;
    bool from_stop = false;       // it starts from a stand at `from_mm`
    bool to_stop = false;         // and stands at `to_mm`
    std::int32_t entry_mm_s = -1; // not from a stand: its speed at `from_mm` (-1: what it may run at there)
};
struct RunResult {
    std::int32_t ticks = 0;      // of 0.1 s
    std::int32_t top_mm_s = 0;   // the greatest speed it had
    std::int32_t least_mm_s = 0; // the least, once it had gathered its first 10 km/h
    std::int32_t exit_mm_s = 0;  // its speed at `to_mm`
    bool stalled = false;        // it cannot get there: the grade is more than it can take
    [[nodiscard]] std::int32_t seconds() const noexcept { return (ticks + ticks_per_second - 1) / ticks_per_second; }
};
[[nodiscard]] RunResult run(const PathProfile& path, const Dynamics& dynamics, const Run& run);

// A stretch's running time for a train: from one place to the other at
// speed, and what a start from a stand and a stop add. 0 run: it stalls.
struct RunNorm {
    std::int32_t run_s = 0;
    std::int32_t start_s = 0;
    std::int32_t stop_s = 0;
    friend bool operator==(const RunNorm&, const RunNorm&) = default;
};
[[nodiscard]] RunNorm run_norm(const PathProfile& path, const Dynamics& dynamics, std::int64_t from_mm, std::int64_t to_mm, std::int32_t length_mm);

} // namespace openrts::timetables
