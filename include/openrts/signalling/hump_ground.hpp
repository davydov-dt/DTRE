// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where a hump's retarders are to the cars coming down to them (signalling/hump.hpp, HumpCars::Reach): how far each is
// yet, or how far the cars are over it. Along the line's graph, whichever way the switches between lie: a hump's
// tracks part down the slope, so back up it a retarder has one way to every place above. And the hump's ways down to its
// tracks with their slopes and curves, metre by metre: what a cut runs over (signalling/hump_run.hpp).

#include <openrts/signalling/hump.hpp>
#include <openrts/signalling/hump_data.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace openrts::signalling {

class HumpGround {
public:
    // Of the retarders those of the hump's brakes are taken, each point of one: RetarderPlace::reach_mm of track before
    // it and after it a car's centre is braked on.
    // `shape`: the ground at a place of an edge, mm from its a; without it there are no ways.
    struct Shape {
        float height = 0.0f; // J/kg: the game's g by the metres
        float curve = 0.0f;  // m/s² a car loses in the curve there
    };
    using Shapes = std::function<Shape(std::uint32_t edge, std::int32_t at)>;
    // `held`: m past a switch's points its train must have gone for the game to throw it; the switch's section may be
    // free before that.
    using Held = std::function<double(SwitchId sw)>;
    HumpGround(const Infrastructure& in, const Hump& hump, std::span<const RetarderPlace> retarders, const Shapes& shape = {}, const Held& held = {});

    // From an approach track to a track of the yard. Metres down it from the head switch, those before it below zero:
    // the same place has the same number on every way from one approach.
    struct Way {
        struct Point { // of a retarder
            double at = 0.0, full = 0.0, reach = 0.0;
            float force = 0.0f;
        };
        struct Brake {
            std::uint16_t brake = 0; // of Hump::brakes
            std::vector<Point> points;
        };
        struct Span {
            double from = 0.0, to = 0.0;
        };
        std::uint16_t approach = 0, track = 0;
        std::vector<std::pair<std::uint32_t, double>> edges; // each with where it begins
        double begin = 0.0, end = 0.0;                       // `end`: the track's
        double track_from = 0.0;                             // where the track begins
        std::vector<float> height, curve;                    // Shape each metre from `begin` on
        std::vector<Span> switches;                          // of Hump::Track::way, the section of each (or as far as it is held)
        std::vector<Brake> brakes;                           // down the slope
    };
    [[nodiscard]] const std::vector<Way>& ways() const { return ways_; }
    // A place of an edge, mm from its a, on the way; none: the way does not run there.
    [[nodiscard]] std::optional<double> place(const Way& way, std::uint32_t edge, std::int32_t at) const;

    struct Lie { // a piece of track cars stand on, mm from the edge's a
        std::uint32_t edge = no_edge;
        std::int32_t low = 0, high = 0;
    };
    // For cars coupled together that lie on `under`, the piece farthest down the slope first; `first` and `last`: from
    // the ends of them to the centres of the first and the last one, mm.
    [[nodiscard]] std::vector<HumpCars::Reach> reaches(std::span<const Lie> under, std::int32_t first, std::int32_t last) const;

private:
    struct Point {
        std::uint16_t brake = 0;
        std::uint32_t edge = no_edge;
        std::int32_t at = 0; // down the slope along it
        std::int32_t reach = 0, full = 0;
        float force = 0.0f;
        std::unordered_map<std::uint32_t, std::int64_t> above; // the edges up the slope: from their lower end to the point
    };
    const Infrastructure& in_;
    std::int8_t dir_;
    std::vector<Point> points_; // by brake
    std::vector<Way> ways_;
};

} // namespace openrts::signalling
