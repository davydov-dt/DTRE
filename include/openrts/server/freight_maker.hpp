// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A freight train for a place of the route, made from what is installed
// (docs/server.md, "Points where trains appear"): cars some industry of the
// route works and the track leads to, each with where it goes, and an engine
// at their head that runs on the route's line and pulls them loaded. By the
// files alone: no names of trains, cars or routes. Reads the consist it
// chooses and looks at every other: for a thread of its own.

#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <openrts/industry/load.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/simulation/electrification.hpp>
#include <openrts/simulation/track_network.hpp>

namespace openrts::server {

// The line as an engine for the route is chosen by it: a copy, for the
// dispatcher may switch the sections meanwhile.
struct FreightLine {
    simulation::Electrification::Mode mode = simulation::Electrification::Mode::none;
    simulation::LineSupply supply; // single_type: the whole route's
    struct Piece {
        double from{}, to{}; // m along the node
        bool wire = false;
        std::optional<simulation::LineSupply> live; // none: a neutral insert, a section switched off
    };
    std::vector<std::vector<Piece>> nodes; // sections: by vector node
    [[nodiscard]] static FreightLine of(const simulation::Electrification& line, const simulation::TrackNetwork& network);
};

struct FreightOrder {
    industry::TrackPlace from;        // where the train's front will stand
    double room{};                    // m, the whole train's
    std::string consists;             // cars only of the consists whose folder or name has this text (case ignored); empty: any
    std::string industry;             // only the cars this one works (Industry::key), all sent there; empty: any
    std::vector<std::uint32_t> going; // the cars going to each industry already (by its place in Industries::all)
    std::uint32_t seed = 1;
    FreightLine line;
};

struct FreightTrain {
    std::vector<formats::ConsistEntry> entries; // the engine first
    std::vector<std::string> destinations;      // by entry: industry::destination_line, empty for the engine
    float max_velocity{};                       // m/s, 0: none given
    std::string cars, engine;                   // the consists they are from
    double length{};                            // m
    double mass{};                              // t, as they stand
};

// Why there is none, the furthest it got.
enum class NoFreight : std::uint8_t {
    none,
    no_industries, // the route has none
    no_consists,   // no installed freight consist, or none with the text asked for
    no_cars,       // none of their cars suits an industry the track leads to
    no_engine,     // no installed engine that runs on this line and pulls a car of them
    no_room,       // the track takes no engine with a car
};

struct FreightAnswer {
    std::optional<FreightTrain> train;
    NoFreight why = NoFreight::none;
};

// What is installed: ServerRoute's summaries; `load` reads one's file.
struct FreightStock {
    const std::vector<ServerRoute::ConsistSummary>* consists = nullptr;
    const std::vector<ServerRoute::Vehicle>* vehicles = nullptr;
    std::function<formats::ConsistDefinition(const std::string& path)> load;
};

// The same order over the same stock gives the same train.
[[nodiscard]] FreightAnswer make_freight(const FreightStock& stock, const industry::RouteIndustries& industries,
                                         const simulation::TrackNetwork& network, const FreightOrder& order);

} // namespace openrts::server
