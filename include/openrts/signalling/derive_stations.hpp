// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The derivation's step 4 (docs/native-signalling-implementation.md, "The
// derivation"; stage 1a): a route's track as the station diagrams need it
// (RouteTrack: the TDB's pieces with their shapes, switches, ends, signals
// with their names, functions and lenses) and its stations, their tracks and
// parks (RouteStations) from the track labels, the platforms and the route
// database (`.rtsdb`). Plain data: the diagram's builder (diagram/) reads it
// without linking the simulation; route_track() and derive_stations() are
// in openrts_signalling_derive.
//
// The sources, as the research of 2026-12-13 found them (V-rts-assets §5):
// - a siding item named «<станция> п.<путь> (<парк или назначение>)» labels a
//   station's track; «(… парк …)» names its park; a station's name may be
//   cut short with a dot («Староминская-Тимаш.»), or prefixed by an
//   organisation («ТЧ-1 Успенская-II»: the depot is a park of the station);
// - a siding named «%n …» is a mark for САУТ (a bridge, a neutral section),
//   never a station or a track; «о.п. …» platforms are stops, not stations;
// - a platform names its station and its track («Краснодар-1 п.1АП»);
// - the route database's RoutePoints: tracks (type 2) by station and number,
//   entries of neighbours (type 1, «Ч Албаши»); its signal units give the
//   signals' names and functions (UnitFlags 1 and 5: entry, 4: block);
// - its station routes («ЧМ1 => 1БП путь [три желтых]») mark in their names
//   the receptions whose signal shows three yellows.
// A station's area runs from its tracks through the switches up to its
// entry signals (the cuts to the stretches); where a side has no entry
// signal it stops at 4 km past its last track or where another station's
// area begins.

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::simulation {
class TrackNetwork;
}
namespace openrts::formats {
struct RouteDatabase;
}

namespace openrts::signalling {

inline constexpr std::uint32_t no_piece = 0xFFFFFFFFu;

enum class SignalFunction : std::uint8_t { entry, exit, route, shunt, block, other };

[[nodiscard]] const char* to_string(SignalFunction function) noexcept;

struct RouteTrack {
    // A junction (a switch) or an end (a buffer stop or the route's end).
    struct Node {
        std::uint32_t tdb = 0; // TDB node index
        bool junction = false;
        double x = 0.0, z = 0.0; // metres from the route's origin (east, north)
        // A junction: its stem, its plus (normal: the shape's MainRoute, else
        // the straighter way) and its minus piece; an end: its piece. A piece
        // joined at both its ends appears twice.
        std::uint32_t pieces[3] = {no_piece, no_piece, no_piece};
        std::uint8_t count = 0;
        bool by_hand = false; // a switch thrown on foot (its track shape is a ManualJunctionShape)
        bool gentle = false;  // its side branch is a gentle one (1/18 and flatter: simulation::switch_speed)
        // A trap switch (route_corrections.hpp): which of its pieces, 1 or 2, is the short dead end its normal
        // position leads into; 0: an ordinary one. Its pieces stay as the track's shape has them.
        std::uint8_t trap = 0;
        // Where its switch stands in the world (a junction's key with its number).
        std::int32_t tile_x = 0, tile_z = 0;
        std::uint32_t uid = 0;
    };
    // A TDB vector node between two nodes, a (its start) to b (its end).
    struct Piece {
        std::uint32_t tdb = 0;
        std::uint32_t a = 0, b = 0; // node indices (into nodes)
        double length = 0.0;        // metres
        // Its shape, metres from the route's origin, every ~10 m and at each
        // section's start, a to b; with `offsets` along the piece.
        std::vector<std::array<double, 2>> line;
        std::vector<double> offsets;
    };
    // One mast at a place facing one way (its TDB signal items).
    struct Signal {
        std::uint32_t piece = 0;
        double offset = 0.0; // metres from the piece's a
        int dir = +1;        // +1: its trains run a → b
        std::string name;    // its «литера» from the route database; may be empty
        SignalFunction function = SignalFunction::other;
        std::string lenses;  // top to bottom: Ж З К Б С (yellow, green, red, lunar white, blue)
        bool wrong_track = false; // an entry from the wrong track (НД, ЧД)
        std::uint32_t unit_flags = 0;
        std::vector<std::uint32_t> items; // TDB signal items
        // Does one of the game's own blocks end at it: a head of SIGFN_NORMAL (mark_block_ends, by the
        // route's sigcfg; route_line.hpp)? Named or not.
        enum class BlockEnd : std::uint8_t { unknown, yes, no };
        BlockEnd block_end = BlockEnd::unknown;
        // A head of it lights one yellow and one green together (mark_yellow_green, by the route's sigcfg): a mast of a
        // four-aspect block.
        bool yellow_green = false;
        // Where `lenses` says nothing (the head's name is not one of RTS's): the colours of its NORMAL heads' lamps by the
        // route's sigcfg, each once, in no order. For the author's questions alone: nothing is derived of it.
        std::string lamps;
    };
    // A siding's or a platform's stretch of track: its text, its pieces.
    struct Span {
        std::uint32_t piece = 0;
        double from = 0.0, to = 0.0; // metres along the piece, from <= to
    };
    struct Mark {
        enum class Kind : std::uint8_t { siding, platform };
        Kind kind = Kind::siding;
        std::string text;    // as written
        std::string station; // a platform's station
        std::vector<Span> spans;
        std::uint32_t item = 0; // its first TDB item
    };

    // A diamond crossing (simulation/diamonds.hpp): two pieces crossing at grade with no switch. Each
    // side: where the other's centre line crosses it and the span of it that fouls the other (metres
    // from its a, cut at its ends). The interlocking makes both spans one section.
    struct Diamond {
        std::uint32_t piece[2] = {no_piece, no_piece};
        double at[2]{}, from[2]{}, to[2]{};
        double angle_deg = 0.0;
        bool items = false; // the track database's CrossoverItems name it
    };

    std::vector<Node> nodes;
    std::vector<Piece> pieces;
    std::vector<Signal> signals;
    std::vector<Mark> marks;
    std::vector<Diamond> diamonds;
    std::vector<std::string> notes; // what was odd (a junction with three branches, a mark with no other end)

    // A piece's point at `offset` (metres from a), on its line.
    [[nodiscard]] std::array<double, 2> point(const std::uint32_t piece, const double offset) const {
        const auto& p = pieces[piece];
        if (p.line.empty()) return {0.0, 0.0};
        if (p.line.size() == 1 || offset <= p.offsets.front()) return p.line.front();
        for (std::size_t i = 1; i < p.line.size(); ++i) {
            if (offset <= p.offsets[i] || i + 1 == p.line.size()) {
                const double l = p.offsets[i] - p.offsets[i - 1];
                double t = l > 0.0 ? (offset - p.offsets[i - 1]) / l : 0.0;
                t = t < 0.0 ? 0.0 : t > 1.0 ? 1.0 : t;
                return {p.line[i - 1][0] + (p.line[i][0] - p.line[i - 1][0]) * t, p.line[i - 1][1] + (p.line[i][1] - p.line[i - 1][1]) * t};
            }
        }
        return p.line.back();
    }
};

// A station's track: its number (from a label, a platform or the route
// database; «3П» and «1АП» as «3» and «1А»), its purpose and park as written.
struct StationTrack {
    std::string number;
    std::string purpose;
    std::string park;
    bool main = false;     // I, II, IА…: a main track
    bool platform = false; // has a platform
    std::vector<RouteTrack::Span> spans;
    std::vector<std::string> sources; // "label", "platform", "rtsdb"
    std::vector<std::uint32_t> points; // the route database's points it is, of those RouteStations::three_yellows names
    // The signals a station route of the database takes a train onto it from («НМ32 => 14 путь»), by their names.
    std::vector<std::string> received_from;
};

// Where a station's area ends: at an entry signal, or at its limit.
struct StationCut {
    std::uint32_t piece = 0;
    double at = 0.0;   // metres along the piece
    int inward = +1;   // +1: the station lies toward the piece's b
    int signal = -1;   // the entry signal there (RouteTrack::signals), -1 none
    bool own = true;   // the signal is the station's own entry (faces into it)
    std::string beyond; // the station past it, found by walking on; empty: none (the route's end)
    // The two places' areas meet here with no entry signal on either side: a way to a works or a depot,
    // not a stretch (no direction, no consent; a dispatcher among the testers, 2026-12-28). Or a works
    // (RouteStations::works): `beyond` its name, perhaps empty.
    bool access = false;
    // The switch of the works the station ends before, though none of the works' other ones is so near: thrown on foot,
    // on no console, its number not another switch's (a RouteTrack node; no_piece: none).
    std::uint32_t left_out = no_piece;
};

struct DerivedStation {
    std::string name; // as the labels or platforms write it, else the route database
    std::string key;  // normalised (case, Latin look-alikes): what files name
    std::vector<std::string> spellings;
    std::vector<StationTrack> tracks;
    std::vector<std::string> parks; // in the order first met
    std::vector<RouteTrack::Span> area;
    std::vector<StationCut> cuts;
    // Its parks' junctions out on the line (RouteTrack nodes): its area keeps the switch, the line
    // through it is a stretch's track (testers 2026-12-21).
    std::vector<std::uint32_t> line_junctions;
    bool from_labels = false, from_platforms = false, from_rtsdb = false;
    std::size_t signals = 0; // named signals in its area
};

// A station route the database's author marked «[три желтых]»: from one track onto another, each by its point
// (StationTrack::points; a point that is no station's track has none, and the mark means nothing).
struct ThreeYellowsMark {
    std::uint32_t from = 0;
    std::uint32_t to = 0;
};

// The tracks past a station's access cuts with no signal of their own: a works, a depot, an army unit
// («п/п Мебельный комбинат», Pavlovsk). No console of its own and nothing on the station's one: the station's
// ДСП answers for it, and every switch there is thrown on foot, a ManualJunctionShape or not (the dispatchers
// among the testers, 2026-12-29: «Все эти подъездные пути отходят от станции Немцово, значит и руководит ими
// ДСП Немцово, пусть даже их на схеме у него и нет»).
struct StationWorks {
    std::string name;    // as its cuts' `beyond`; empty: nobody named it on the map
    std::string station; // the station it is reached from
    std::vector<RouteTrack::Span> area;
    std::vector<std::uint32_t> switches; // RouteTrack nodes
};

// Its name on the station's diagram and in the routes: «п/п» for one nobody named, and one under the station's own name
// («Немцово В/Ч 38765») as the others are, «п/п В/Ч 38765».
[[nodiscard]] std::string works_title(const std::string& name, const std::string& station);

struct RouteStations {
    std::vector<DerivedStation> stations;
    std::vector<StationWorks> works;
    std::vector<ThreeYellowsMark> three_yellows;
    // What did not become a station's track: the labels not «<станция> п.<путь>»
    // (and not САУТ marks), and the stations with no track found.
    std::vector<std::string> unparsed;
    std::vector<std::string> notes;
    std::size_t saut_marks = 0;  // sidings «%n …»
    std::size_t stops = 0;       // «о.п.» platforms
    std::size_t labels = 0;      // sidings read as tracks
    std::size_t platforms = 0;   // platforms read as tracks
    std::size_t rtsdb_tracks = 0;

    [[nodiscard]] const DerivedStation* find(std::string_view name) const;
};

// A station's name as files and commands compare it: case folded, Cyrillic
// and Latin look-alikes as one, spaces collapsed.
[[nodiscard]] std::string station_key(std::string_view name);
// Its key without what only the spelling adds: the place's kind before the
// name («рзд.», «разъезд», «ст.», «станция», «о.п.»), spaces round a hyphen
// and between a number and «км», a Latin letter typed for the Cyrillic one in
// a Cyrillic word. Two places of one core whose areas meet with no entry
// signal between are one station (derive_stations).
[[nodiscard]] std::string station_name_core(std::string_view name);

// The route's track, from its network and route database.
[[nodiscard]] RouteTrack route_track(const simulation::TrackNetwork& network, const formats::RouteDatabase& database);
// Its stations, tracks and parks.
[[nodiscard]] RouteStations derive_stations(const RouteTrack& track, const simulation::TrackNetwork& network,
                                            const formats::RouteDatabase& database);
// The switches of its works (RouteStations::works), by their track database nodes, sorted: thrown on foot, on no
// console.
[[nodiscard]] std::vector<std::uint32_t> works_switches(const simulation::TrackNetwork& network, const formats::RouteDatabase& database);

} // namespace openrts::signalling
