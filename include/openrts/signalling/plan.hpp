// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// An infrastructure built from station plans: each station as its diagram
// draws it (pieces of track by section on a grid, switches, signals), joined
// by stretches of block sections. The made-up line of the plan's screens is
// built this way for the simulator and the tests; the routes are found by
// walking the track from each signal, not written by hand.
//
// A stretch's sections drawn on a station's diagram are named «Л-<путь>-<n>»
// (towards the even end) and «Пр-<путь>-<n>», n counted from the station.

#include <openrts/signalling/infrastructure.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace openrts::signalling {

struct StationPlan {
    std::string name;
    double km = 0.0;       // its axis on the line
    double axis_x = 0.0;   // the grid's x of that axis
    double scale_m = 45.0; // metres per grid unit inside the station
    struct Piece {
        std::string section;
        double ax = 0.0, ay = 0.0, bx = 0.0, by = 0.0;
        int stretch_dir = 0; // a stretch's block section: the way it runs by default
    };
    struct Sw {
        std::string number;
        double x = 0.0, y = 0.0;   // its point
        double sx = 0.0, sy = 0.0; // a point on its stem
        double px = 0.0, py = 0.0; // on its plus way
        double mx = 0.0, my = 0.0; // on its minus way
    };
    struct Sig {
        std::string name;
        double x = 0.0, y = 0.0;
        int dir = +1;
        SignalKind kind = SignalKind::exit;
        bool wrong_track = false;
        std::string lenses;
    };
    std::vector<Piece> pieces; // cut at the switches' points
    std::vector<Sw> switches;
    std::vector<Sig> signals;
    std::vector<std::pair<std::string, std::string>> tracks; // a section and its track's number
};

struct StretchPlan {
    std::string name; // "Сосновка — Берёзово"
    std::string a;    // the even end's station; empty: the line's end
    std::string b;
    int middle = 1;          // block sections between the two stations' drawn ones
    double block_m = 1500.0; // a block's length where only one station is (the line's end)
    bool one_way = false;    // a one-way automatic block on its tracks (StretchTrack::one_way)
    bool semi_automatic = false; // a semi-automatic block on them (StretchTrack::semi_automatic)
};

struct LinePlan {
    std::vector<StationPlan> stations; // along the line, the even end first
    std::vector<StretchPlan> stretches;
};

struct BuildResult {
    std::shared_ptr<Infrastructure> infra;
    std::string error; // what is wrong with the plan
    [[nodiscard]] bool ok() const noexcept { return infra != nullptr; }
};

[[nodiscard]] BuildResult build(const LinePlan& plan);

} // namespace openrts::signalling
