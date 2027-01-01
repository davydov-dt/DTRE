// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <openrts/simulation/tape.hpp>

// The track's profile under a tape (docs/tape.md, "The profile"): every
// line of a tape, RTS's own as openRTS's, has where the recorded car's
// front stood (fields 11-15: the tile and x, y, z in it, MSTS's axes).
// That height is the track's own (the car rides its sections, each of one
// grade), so the grades come from the tape itself: no route, no track
// database, no RTS installation needed. The heights along the path the
// coordinates trace, a line a second, cut into stretches of one grade (the
// regime map's elements).
namespace openrts::tape {

struct ProfileElement {
    std::size_t first{}, last{}; // the tape's lines it spans
    double length{};             // m along the track
    double grade{};              // per mille: + rising the way the train went
};

struct TapeProfile {
    enum class Status : std::uint8_t {
        ok,
        empty,          // no lines
        no_coordinates, // every line at 0, 0 in tile 0, 0 (no position written)
        not_moved,      // the train did not move
    };
    Status status = Status::empty;
    std::vector<float> height;     // per line, m (the car front's y)
    std::vector<float> grade;      // per line, per mille: its element's (NaN: none, a jump)
    std::vector<ProfileElement> elements;
    float least_height{}, most_height{};
};

// Tolerances: the heights' precision in the line is 0.01 m.
inline constexpr double profile_height_tolerance = 0.04; // m off the straight before a grade changes
inline constexpr double profile_grade_join = 0.3;        // per mille: neighbours closer are one element
inline constexpr double profile_shortest = 60.0;         // m: a shorter stretch joins its neighbour
// Positions further apart than this in a second are a jump (the train
// placed elsewhere), not a way travelled: the profile breaks there.
inline constexpr double profile_jump = 150.0; // m above what the speeds allow

[[nodiscard]] TapeProfile tape_profile(const std::vector<simulation::TapeRecord>& records);

} // namespace openrts::tape
