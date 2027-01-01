// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// ZDSimulator routes: the files a route folder keeps,
// read as they are. The geometry built from them (side tracks off the main
// ones) is the converter's (tools/zds-convert).

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::formats {

// ZDS axes, metres: x across the route, y along it, z up.
struct ZdsPoint {
    double x{}, y{}, z{};
};

// One element of a main track (route1.trk / route2.trk): about 100 m, a
// curve split into shorter ones; both tracks numbered from the route's
// start (track 2's trains run towards the lower numbers).
struct ZdsTrackElement {
    ZdsPoint begin, end;
    std::int32_t previous = -1, next = -1; // the file's 1-based numbers; -1 / -2: none
    std::string command;                   // the turnout / radius column (m:, n:x, 2-2, 1+22, -2000, ...)
    std::int32_t voltage{};                // 0, 3 (kV DC) or 25 (kV AC); negative: poles on the left
    std::int64_t ordinate{};               // the railway coordinate (picket), m
};

// A side track (branch_tracks1/2.dat): from a point of the main track the
// track goes over to `offset` metres across (+ to the right of the way
// its trains run, ZDS's -7.47: the other main track) within about 100 m,
// keeps it to the next point, and so on; an offset 0 ends it on the main.
struct ZdsBranchPoint {
    std::int32_t element{}; // 0-based, in the main track's numbering
    double offset{};
    std::string signal;     // the signal's liter at this point, if any
    std::string special;
};

// A shunting signal of a side track ("sh_sig element offset liter" after
// it; PROBABLE: it stands on that side track by the element, the offset
// column is 0 in every route seen).
struct ZdsShuntingSignal {
    std::int32_t element{}; // 0-based
    double offset{};
    std::string liter;
};

struct ZdsBranch {
    std::string comment; // the ';' line before it (the station's note)
    std::vector<ZdsBranchPoint> points;
    std::vector<ZdsShuntingSignal> shunting;
};

// svetofor1/2.dat: a signal at the start of an element.
struct ZdsSignal {
    std::int32_t element{}; // 0-based
    std::string type;       // ab_line, ab_entr, ab_exit, ab_rout, ab_shnt, empty_line (enter / route as entr / rout)
    std::string liter;
    std::string flag;
    std::string model;      // the signal model, when given
};

// speeds1/2.dat: elements from .. to (0-based, in the way the track's
// trains run: track 2's from the higher number), a limit and an optional
// note (a station's name); ends past the route are cut to it.
struct ZdsSpeed {
    std::int32_t from{}, to{};
    double kmh{};
    std::string note;
};

// start_kilometers(_<language>).dat: a station and its elements on track 1
// and track 2 (0-based). The electric trains' list,
// start_kilometers_EMU_<language>.dat, has the stopping points too (з.п.,
// о.п.; the EMU scenarios' [timetable] stops at them): those are `stop`.
// A point the scenarios' trains stop at that no list has (their
// [timetable]s, scenaries/<language>/*.sc1 and *.sc2; most of the Steam
// routes have no EMU list) is a stopping point too, `timetable`.
struct ZdsStation {
    std::string name;
    std::int32_t forward{}, backward{};
    bool stop = false;
    bool timetable = false;
};

struct ZdsRoute {
    std::string name;
    std::array<std::vector<ZdsTrackElement>, 2> tracks;
    std::array<std::vector<ZdsBranch>, 2> branches;
    std::array<std::vector<ZdsSignal>, 2> signals;
    std::array<std::vector<ZdsSpeed>, 2> speeds;
    std::vector<ZdsStation> stations;
    std::vector<std::string> warnings; // lines skipped and the like
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

// Reads the route in `folder` (its route1.trk and the files beside it).
// Station names in `language` when the route has them per language
// (start_kilometers_Russian.dat), else start_kilometers.dat; the stopping
// points from the EMU list in the same way and then from the scenarios'
// timetables (the language's folder, else Russian, Ukrainian, English,
// any), sorted in among them.
[[nodiscard]] ZdsRoute load_zds_route(const std::filesystem::path& folder, std::string_view language = "Russian");

// A ZDS text file's bytes as UTF-8: the Steam release writes UTF-8, the
// older routes cp1251.
[[nodiscard]] std::string zds_text(std::string_view bytes);

} // namespace openrts::formats
