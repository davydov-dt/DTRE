// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// How a cut rolls down a hump (docs/native-signalling-implementation.md, "Automatic braking"): over the way's own slopes
// and curves (HumpGround::Way), each car where it is, against its own running resistance as the game has it, braked by
// the retarders the way the automation works them. One reckoning for all of it: how fast a cut may leave a retarder to
// come to the cars before it as it should, when it is at each switch, where it stops.

#include <openrts/signalling/hump.hpp>
#include <openrts/signalling/hump_ground.hpp>

#include <limits>
#include <span>
#include <vector>

namespace openrts::signalling {

// The share of its force a retarder brakes with, in quarters; 0: it lies. `now`: the one it has; J/kg: what is too much
// of the cut's, what the retarder may yet take from it at its greatest. It is raised as late as it can be, with half of
// that in hand: a long cut runs over it and is braked by its last cars, evenly to the end.
[[nodiscard]] double hump_grade(double now, double need, double takes);

// Places are metres along the way, the cut's by its lower end; speeds m/s; what is of its motion is by a kilogram.
class HumpRun {
public:
    // For the places from `from` on.
    HumpRun(const HumpGround::Way& way, std::span<const HumpCars::Car> cars, double from);

    [[nodiscard]] double length() const { return length_; }
    [[nodiscard]] double mass() const { return mass_; } // kg
    [[nodiscard]] bool empty() const { return empty_; } // every car of it
    // Of Way::brakes: where the cut is when its first car begins to be braked, when it has its centre over the retarder
    // and when its last car is braked no more.
    [[nodiscard]] double enter(std::size_t brake) const { return over_[brake].enter; }
    [[nodiscard]] double upon(std::size_t brake) const { return over_[brake].upon; }
    [[nodiscard]] double leave(std::size_t brake) const { return over_[brake].leave; }
    [[nodiscard]] double gives(double from, double to) const; // J/kg by the slope, less what the curves take
    [[nodiscard]] double drag(double speed) const;            // m/s² lost by rolling
    [[nodiscard]] double takes(std::size_t brake, double from, double to) const; // J/kg, at its greatest
    [[nodiscard]] double braked(std::size_t brake, double at) const;             // m/s², at its greatest
    // The speed at `from` that comes to `to` at `speed`, unbraked. `runs_away`: it comes faster than that whatever it has.
    [[nodiscard]] double speed_for(double from, double to, double speed, bool* runs_away = nullptr) const;

    // What a retarder is to leave a cut with by a place on the way.
    struct Goal {
        double place = 0.0;
        double speed = -1.0; // below zero: it does not brake
        bool rest = false;   // it stops the cut and holds it
    };
    struct Trace {
        double from = 0.0;
        std::vector<float> time; // s, when it is at each whole metre after `from`
        double stop = 0.0;       // where it has stopped, or was seen last
        bool stands = false;     // ... stopped
        double speed = 0.0;      // at the end
        // When it is at a place; 0: it is past it, infinity: it never comes there.
        [[nodiscard]] double at(double place) const;
    };
    // `goals`, `shares` (of the retarders' greatest force): by Way::brakes. It goes no farther than `wall`.
    [[nodiscard]] Trace roll(double from, double speed, std::span<const Goal> goals, std::span<const double> shares, double wall = std::numeric_limits<double>::infinity()) const;
    // Of a goal, at a place before it: J/kg to be taken from the cut.
    [[nodiscard]] double need(const Goal& goal, double at, double speed) const;

private:
    struct Over {
        double enter = 0.0, upon = 0.0, leave = 0.0;
    };
    [[nodiscard]] double along(const std::vector<double>& sums, double at) const;
    double base_ = 0.0, end_ = 0.0;
    double length_ = 0.0, mass_ = 0.0;
    bool empty_ = true;
    std::array<double, HumpCars::Car::drags> drag_{};
    std::vector<Over> over_;                  // by Way::brakes
    std::vector<double> pulled_;              // each metre from `base_`: J/kg since there
    std::vector<std::vector<float>> brakes_;  // by Way::brakes, each metre: m/s²
    std::vector<std::vector<double>> taken_;  // ... J/kg since `base_`
};

} // namespace openrts::signalling
