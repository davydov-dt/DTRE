// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's corrections of a route's stations for the interlocking
// (docs/native-signalling-implementation.md, "Trap switches"): what the route's
// own files do not say. GLOBAL/OPENRTS/SIGNALLING/<route folder>.json5, from
// openRTS's own pack (packs/signalling), the route's pack or a mod:
//
//   { trap_switches: { "<station>": ["<tile x>,<tile z>,<uid>"] },
//     ordinary_switches: { "<station>": ["<tile x>,<tile z>,<uid>"] },
//     semi_automatic_block: ["<station> — <station>"],
//     automatic_block: ["<station> — <station>"],
//     four_aspect_block: ["<station> — <station>"],
//     three_aspect_block: ["<station> — <station>"],
//     humps: { "<station>": { … } },
//     group_signals: { "<station>": ["<signal>"] } }
//
// A trap switch («сбрасывающая стрелка», «улавливающий тупик»): its normal
// position leads into a short dead end, away from the main tracks. The map has
// it as an ordinary switch with a dead end on one side (a tester, 2026-12-29).
// They are found on every map by find_trap_switches; the file names one the
// rule does not see, and one that is no trap after all. Each is named by its
// junction's object in the world, as the diagrams' layout files have it
// (`place`): a switch's number is the diagram's own.
//
// A stretch's block, automatic or semi-automatic, is found by the masts between
// the stations (route_infrastructure.cpp, semi_automatic); the file has the last
// word on one the masts do not tell. So is a block of four aspects told from one of
// three (four_aspects there; RouteBuildOptions::four_aspects turns such blocks on).
//
// `humps`: the stations with a hump yard; what of it the map does not tell (hump_data.hpp).
// `group_signals`: the masts that stand for several tracks with none of their own (group_signals.hpp).

#include <openrts/signalling/derive_stations.hpp>
#include <openrts/signalling/group_signals.hpp>
#include <openrts/signalling/hump_data.hpp>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::core {
class Vfs;
}

namespace openrts::signalling {

struct RouteCorrections {
    struct Place {
        std::int32_t tile_x = 0, tile_z = 0;
        std::uint32_t uid = 0;
        friend bool operator==(const Place&, const Place&) = default;
    };
    // By station: the name is for the reader and the notes.
    std::map<std::string, std::vector<Place>> trap_switches;
    std::map<std::string, std::vector<Place>> ordinary_switches; // not trap ones, whatever the rule says
    std::vector<std::string> semi_automatic_block; // the stretches, "Сосновка — Берёзово"
    std::vector<std::string> automatic_block;
    std::vector<std::string> four_aspect_block, three_aspect_block;
    std::map<std::string, HumpFile> humps; // the stations with a hump yard (hump_data.hpp)
    GroupFile group_signals;               // (group_signals.hpp)
    std::string hash; // of the file's text; empty: no file
    [[nodiscard]] bool empty() const noexcept {
        return trap_switches.empty() && ordinary_switches.empty() && semi_automatic_block.empty() && automatic_block.empty() &&
               four_aspect_block.empty() && three_aspect_block.empty() && humps.empty() && group_signals.empty();
    }
};

// A dead end longer than this, metres, is a track of its own, no trap's.
inline constexpr double longest_trap = 150.0;
// No car stands in one so short: no track for loading or for standing.
inline constexpr double bare_trap = 30.0;

// The file's text read; none, `error` set, when it is not such a file.
[[nodiscard]] std::optional<RouteCorrections> parse_route_corrections(std::string_view text, std::string* error = nullptr);
// The file's path for route folder `route` ("ROUTES/Pavlovsk_RTS" or its name alone).
[[nodiscard]] std::string route_corrections_path(std::string_view route);
// Route `route`'s file in `vfs`; empty without one. `notes`: why it is not read.
[[nodiscard]] RouteCorrections load_route_corrections(const core::Vfs& vfs, std::string_view route, std::vector<std::string>* notes = nullptr);
// Marks the switches it names on the track (RouteTrack::Node::trap): one whose one way is a dead end with no named
// signal, no longer than longest_trap. What is not so on this map is said, one line each, and left as it is.
[[nodiscard]] std::vector<std::string> mark_trap_switches(RouteTrack& track, const RouteCorrections& corrections);
// Marks the others the track itself tells (the dispatchers among the testers, 2026-12-30: a dead end with no signal out
// of it is a safety one). Of a station's switches, not thrown on foot, with a named signal toward its stem (else no
// route could throw it), whose one way is a dead end as above:
//  - labelled a safety or a catch one («предохр.», «улавл.», «сбрасыв.»);
//  - or with no label and no longer than bare_trap;
//  - or with no label and longer, the other way joining another switch's branch within 150 m, no signal between.
// One with another label is a track cars are worked on; two switches whose ways on are one track, each with its dead end,
// only lay that track aside. What `corrections` calls ordinary stays so.
[[nodiscard]] std::vector<std::string> find_trap_switches(RouteTrack& track, const RouteStations& stations, const RouteCorrections& corrections);

} // namespace openrts::signalling
