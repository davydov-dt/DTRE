// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where a car goes to be worked next (docs/cargo.md, "Destinations"): kept
// by the car, chosen when it appears and again once it is worked, or set by
// hand. The same state gives the same choice.

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>

#include <openrts/industry/industries.hpp>

namespace openrts::industry {

struct Destination {
    Action action = Action::none; // none: it goes nowhere
    std::string industry;         // Industry::key; empty with "unload": no place but the one that loaded it
    bool by_hand = false;         // set by the host or the dispatcher; none by hand: left out until given back
    bool loaded = false;          // with leave: as it was sent there, loaded or empty
    [[nodiscard]] bool operator==(const Destination&) const = default;
};

// What is to be done with the car next: an empty one is loaded, a loaded one
// unloaded. One being loaded stays so until it is full (bulk: no room or
// weight left; cargo objects: the first of them, a crane knows no "full");
// one being unloaded until it is empty.
[[nodiscard]] Action next_action(const simulation::CarCargo& cargo, const formats::CargoKinds& kinds, Action now);

// Cars going to each industry (by its place in Industries::all). The
// caller leaves out the car's own train: its alike cars go to one place.
using Assigned = std::span<const std::uint32_t>;

// The nearest along the track of those that suit it best; of those no
// farther than `tie_distance` past it, the one with the fewest cars going
// there, then the nearer. To be loaded: first of those whose cargo another
// place of the route unloads (Suitable::onward), or the car would go no
// farther. Not one named for another cargo (Fit::other), nor one `skip` says.
inline constexpr double tie_distance = 200.0; // m
[[nodiscard]] std::optional<Suitable> choose(const Industries& industries, const CarSpec& car, Action action, const std::optional<TrackPlace>& from,
                                             Assigned assigned, const std::function<bool(std::size_t)>& skip = {});

struct CarState {
    const simulation::CarCargo* cargo = nullptr;
    std::optional<TrackPlace> place;
    Destination now;
    bool freight = false; // a freight car, whether or not the game knows what it carries
};
// One of so many, for the choice at random; empty: the nearest.
using Random = std::function<std::size_t(std::size_t)>;
// The car's destination by its state: the one it has while that work is not
// done, else the next. nullopt: as it is. A car just worked does not get the
// place it was worked at, nor any it stands at (a terminal loads and
// unloads); one loaded with no other place to unload it keeps that ("unload"
// without an industry), or the next look would send it back. A cargo that cannot be
// read (no `cargo`) leaves what was set by hand.
// A freight car nothing more can be done with goes off the map by the nearest
// exit, where the route has any; set by hand, to its exit whatever is done
// with it on the way. `random`: a car just worked goes to any of the places
// that can work it or off the map by any exit.
[[nodiscard]] std::optional<Destination> next_destination(const Industries& industries, const formats::CargoKinds& kinds,
                                                          const std::vector<formats::CargoObject>& objects, const CarState& car, Assigned assigned,
                                                          const Random& random = {});

} // namespace openrts::industry
