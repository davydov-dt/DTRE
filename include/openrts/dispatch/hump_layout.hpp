// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The diagram of a hump yard for the console of its duty officer (hump_desk.hpp; docs/native-signalling-
// implementation.md, "The hump"), worked out from the graph (signalling::Hump), whatever the hump: the approach
// tracks in the middle on the left, the bunches above and below them, each track of the yard a row of its own, the
// throat past the tracks on the right to its first signals. A diagram of the same kind as a station's
// (diagram/layout.hpp), drawn and clicked as one; the station's own says which track lies over which and which way
// the cars roll. No ImGui here.

#include <openrts/diagram/layout.hpp>
#include <openrts/signalling/infrastructure.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <vector>

namespace openrts::dispatch {

struct HumpDiagram {
    diagram::Layout layout;
    // Where the graph's edges lie on it, from their a to their b (sim::StationView::shapes' like).
    std::map<std::uint32_t, std::vector<diagram::Point>> shapes;
    std::vector<diagram::Point> brakes; // the retarders, by Hump::brakes
    std::vector<diagram::Point> tracks; // over each of Hump::tracks, right of its number: where its cars are counted
    double left = 0.0, right = 0.0;     // the borders of the hump's console, columns
    double top = 0.0, bottom = 0.0;     // ... rows

    // Where a cut on that section is drawn on its way to a track (of Hump::tracks; none: anywhere there).
    [[nodiscard]] std::optional<diagram::Point> place(signalling::SectionId section, std::optional<std::size_t> track) const;

    struct Part { // a section's piece between two switches
        signalling::SectionId section = signalling::SectionId::none;
        std::vector<bool> tracks; // of Hump::tracks: those a cut comes to over it
        diagram::Point middle;
    };
    std::vector<Part> parts;

    // What it is made of, for another drawing of the same (hump_blocks.hpp): the graph between the places that
    // matter (nodes: the switches, the signals, the ends), those places' rows.
    struct Chain {
        std::uint32_t from = 0, to = 0;   // the way the cars roll
        std::vector<std::uint32_t> edges; // in that order
        int yard = -1;                    // a piece of a level track, the yard's or beside them: its number here
        int track = -1;                   // ... of Hump::tracks
        std::vector<bool> tracks;         // of Hump::tracks: those a cut comes to over it
        std::vector<std::size_t> brakes;  // on it, of Hump::brakes
    };
    std::vector<Chain> chains;
    std::map<std::uint32_t, double> rows;
    std::set<std::uint32_t> beyond; // the nodes from the tracks' far ends on
    std::set<std::uint32_t> inside; // the hump's edges
    bool leftwards = false;         // the cars roll to the left
};

[[nodiscard]] HumpDiagram hump_diagram(const signalling::Infrastructure& in, const signalling::Hump& hump, const diagram::Layout& station);

} // namespace openrts::dispatch
