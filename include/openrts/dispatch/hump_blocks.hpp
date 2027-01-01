// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The hump yard as the field of a block console («блочный пульт»): equal square cells, a piece of track in each, every
// switch, signal and retarder in a cell of its own. Worked out from the hump's diagram (hump_layout.hpp) by one rule
// for any hump: the rows are the diagram's, the columns whole numbers, the longest ways from the left to the tracks and
// from the right back to them; a way changes its row only aslant, a cell on and a row over, through the cells' corner.
//
// What comes out is a diagram again, its points in the middles of the cells: the console's clicks, routes and trains
// go by it as by the other one. No ImGui here; the drawing is hump_block_desk.cpp.

#include <openrts/dispatch/hump_layout.hpp>
#include <openrts/signalling/hump.hpp>
#include <openrts/signalling/state.hpp>

#include <cstdint>
#include <set>
#include <utility>
#include <vector>

namespace openrts::dispatch {

struct HumpBlocks {
    HumpDiagram diagram;

    // Half of a way through a cell: from its middle to the side or the corner where the next cell begins, or back.
    struct Slot {
        int column = 0, row = 0;
        diagram::Point middle, side;
        signalling::SectionId section = signalling::SectionId::none;
        std::uint32_t edge = signalling::no_edge;
        double from = 0.0, to = 1.0;                           // the share of the edge it is, along the edge
        signalling::SwitchId sw = signalling::SwitchId::none;  // in this switch's cell,
        diagram::Branch branch = diagram::Branch::stem;        // ... which way of it
        int chain = -1;                                        // of diagram.chains; -1: past the borders
    };
    std::vector<Slot> slots;

    enum class Kind : std::uint8_t { track, switch_, signal, brake };
    struct Cell { // with something of its own in it
        int column = 0, row = 0;
        Kind kind = Kind::track;
        signalling::SwitchId sw = signalling::SwitchId::none;
        signalling::SignalId signal = signalling::SignalId::none;
        std::size_t brake = 0; // of Hump::brakes
    };
    std::vector<Cell> cells;

    int left = 0, right = 0, bottom = 0, top = 0; // the field's cells, the last ones too
    // The cells where two things lie one over the other; two ways that cross aslant are not among them. Empty for any
    // hump whose tracks can be drawn side by side.
    std::set<std::pair<int, int>> clashes;
};

// What a slot shows.
enum class BlockLight : std::uint8_t {
    dark,
    route,    // white: free on a cut's way, or in a route
    occupied, // red
    unknown,  // nothing is known of the section
};
// Of every slot, by HumpBlocks::slots. A section with a switch is lit where the switch lies; a track of the yard
// where its cars stand (HumpView::lying); a cut's way as far as the first switch not thrown for it yet.
[[nodiscard]] std::vector<BlockLight> hump_lights(const HumpBlocks& field, const signalling::Infrastructure& in, const signalling::Hump& hump,
                                                  const signalling::State& state, const signalling::HumpView& view);

[[nodiscard]] HumpBlocks hump_blocks(const signalling::Infrastructure& in, const signalling::Hump& hump, const diagram::Layout& station);

} // namespace openrts::dispatch
