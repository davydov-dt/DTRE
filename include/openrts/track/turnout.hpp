// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A turnout made by its parameters (docs/editor.md stage 5, part 5): an
// own piece of the library (track/library.hpp) worked out from the frog's
// mark, the switch curve's radius, the lengths and the gauge, for the
// turnouts no ready piece is there for (Russian ones among them: their
// sets are their authors', none are in the repository).
//
// In the piece's frame (x right, z ahead), a turnout diverging to the
// right (a left one is its mirror image):
// - the straight route from the toe (the stock rails' joint, the piece's
//   start) on along z;
// - the diverging route: a straight `front` metres to the switch's point,
//   the switch curve of `radius` (on the track's axis) turning by the
//   frog's angle atan(1/mark), a straight to the frog's centre and on
//   `tail` metres past it;
// - the frog's centre where the diverging track's left rail crosses the
//   straight track's right rail (their working edges `gauge` apart): its
//   axis S(1 + cos a)/2 off the straight's there, which gives the straight
//   from the curve's end to the frog (none possible: the curve runs past
//   the frog, an error);
// - the straight route runs `tail` metres past the frog's centre too;
// - the clearance (the fouling point, MSTS's ClearanceDist): where the
//   diverging track's axis is `spacing` metres off the straight's, its
//   straight run on past the piece.

#include <optional>
#include <string>
#include <string_view>

#include <openrts/reflect/reflect.hpp>
#include <openrts/track/piece.hpp>

namespace openrts::track {

struct TurnoutParameters;
void describe(reflect::Type<TurnoutParameters>& type);

struct TurnoutParameters {
    std::string name;
    double mark = 11.0;    // the frog's mark 1/N: N
    double radius = 300.0; // m: the switch curve's, on the track's axis
    double front = 3.0;    // m: from the toe to the switch's point
    double tail = 4.0;     // m: past the frog's centre, on both routes
    double gauge = 1.520;  // m
    double spacing = 4.1;  // m between the tracks' axes at the fouling point
    bool left = false;     // diverging to the left
    bool operator==(const TurnoutParameters&) const = default;
};

struct TurnoutDesign {
    double angle = 0.0;       // radians: the frog's
    double curve = 0.0;       // m: the switch curve's length
    double insert = 0.0;      // m: the straight from the curve's end to the frog's centre
    double theoretical = 0.0; // m: from the switch's point to the frog's centre, along the straight
    double length = 0.0;      // m: the straight route (the piece's length)
    double diverging = 0.0;   // m: the diverging route
    double offset = 0.0;      // m: the diverging route's end off the straight's axis
    double clearance = 0.0;   // m from the toe: the fouling point
};

// Its geometry; `error` (English, one of a few fixed texts the interface
// translates) empty when it can be made.
[[nodiscard]] TurnoutDesign turnout_design(const TurnoutParameters& parameters, std::string& error);
// The piece: connectors 0 the toe, 1 the straight route's end, 2 the
// diverging one's; path 0 the straight (the main route), 1 the diverging.
[[nodiscard]] TrackPieceDefinition turnout_piece(const TurnoutParameters& parameters, std::string& error);
// The piece's file (save_piece's) with the parameters it was made of
// (`turnout`, beside `piece`), read back by turnout_parameters (none: not
// a turnout made by parameters, or not a piece file).
[[nodiscard]] std::string save_turnout_piece(const TrackPieceDefinition& piece, const TurnoutParameters& parameters);
[[nodiscard]] std::optional<TurnoutParameters> turnout_parameters(std::string_view text);
// A file name for it (ASCII: "turnout_1-11_R300_right").
[[nodiscard]] std::string turnout_file_stem(const TurnoutParameters& parameters);

} // namespace openrts::track
