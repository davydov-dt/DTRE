// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The interlocking's infrastructure of a real route
// (docs/native-signalling-implementation.md, stage 1, "The derivation" steps
// 5, 7 and 8): the route's track (RouteTrack: the TDB's pieces, switches,
// signals) and its derived stations (RouteStations) as the graph the World
// runs on: nodes, edges with their true lengths, sections, switches,
// signals, stations and stretches. The routes are found on it by the same
// function as on a line drawn by hand (routes.hpp).
//
// Plain data in, plain data out: it links no simulation (the caller reads
// the track with openrts_signalling_derive).
//
// The odd direction. Every piece gets a way along the line: at a switch the
// stem runs one way and both branches the other; the way of the trains that
// «Н» signals serve is the odd one (+1). A wye's or a loop's leg that cannot
// keep this (a «twist») has a joint beside its switch where the direction
// turns: a route, a train and the interlocking go on over it, their way
// called the other one from there (Node::turns).
//
// The joints. A signal with a name is an insulated joint (signals within
// 3 m share one); so is a station's border. Where no signal stands, a joint
// is assumed at the fouling point: 50 m from a switch on a track that has a
// label, the middle between two switches. A long piece with no label (between
// two switches, a switch and a signal, a switch and a buffer) has its joints
// where the track's shape puts them: on a switch's branch 3.5 m past the
// place where the two branches' axes are 4.1 m apart, never nearer than 50 m;
// 50 m from a switch's points. Between them is a section with no switch, when
// it is 50 m long or more; a shorter piece is its switches' as before.
//
// The sections, named as the station diagrams' builder names them
// (diagram/builder.hpp), so that the author's file renames both alike:
// - «nСП»: a switch with its three ways up to the nearest joints;
// - «К<tdb>», of the throat (Section::plain): the part of a long piece with
//   no label past its switches' joints. Shunting routes run over it as over a
//   switch's section; cars standing there hold no switch;
// - «NП»: a station's track by its label («3П», «IП»); a second piece of it
//   behind a signal is «3П(2)»;
// - «<входной>П»: the track between an entry signal and the throat («НП»,
//   «ЧДП»); it is what a shunting move toward the stretch must not take
//   without a shunting signal (rules 5);
// - «К<tdb>», a track: any other one, by its TDB node;
// - a stretch's block sections next to a station, as its diagram's stubs:
//   «<входной>-1», «<входной>-2»; the ones between, «I/3» under the
//   stretch's name.
// A stretch is the track between two stations' borders with no switch on
// it, cut into blocks at its signals; its tracks are «I» (the odd one by
// default), «II», then «III»…

#include <openrts/signalling/derive_stations.hpp>
#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/routes.hpp>
#include <openrts/signalling/signalling_file.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace openrts::signalling {

// What the station diagrams' builder and the route's author name: the
// switches' numbers (no file of the route holds them; the diagram numbers
// them by the CIS rule) and the sections' names.
struct RouteNames {
    struct Station {
        std::map<std::uint32_t, std::string> switches;             // a TDB junction node: its number
        std::vector<std::pair<std::string, std::string>> sections; // a section's name here: the author's
    };
    std::map<std::string, Station> stations; // by the derivation's key (DerivedStation::key)
};

struct RouteBuildOptions {
    double fouling_m = 50.0; // from a switch to the joint assumed on its way
    // A long piece of a throat with no label: its part past the switches' joints is a section of its own from
    // this length on (0: never), a locomotive with a couple of cars. Its joint on a branch stands post_m past
    // the place where the branches' axes are spacing_m apart (the fouling post's: simulation/diamonds.hpp).
    double plain_m = 50.0;
    double spacing_m = 4.1;
    double post_m = 3.5;
    double joint_m = 3.0;    // signals this close stand at one joint
    double block_end_m = 100.0; // a head this far from a joint between two blocks still ends the block there
    // The diamond crossings (RouteTrack::diamonds): over one only one route at a time (Infrastructure::
    // crossings). Off: none (only for comparing).
    bool diamonds = true;
    // The stretches a route's corrections name (route_corrections.hpp, "Сосновка — Берёзово", either way round): with a
    // semi-automatic block, or with an automatic one whatever their masts say.
    std::vector<std::string> semi_automatic, automatic;
    // ... and with an automatic block of four aspects, or of three, however many of their masts light a yellow and a
    // green together.
    std::vector<std::string> four_aspect, three_aspect;
    // The four-aspect block (АБ-4): on the stretches found or named so a passing signal whose mast can do it shows one
    // yellow and one green while two blocks are free (Infrastructure::four_aspect). Off: such stretches are only counted
    // (RouteReport::block_masts) and show the green, as before; to turn on once the developer says so.
    bool four_aspects = false;
    // The joints that do not clear (Infrastructure::tight; rules 28): a route needs what is past such a joint free. The
    // station's tracks among them too: off, for where a route's author stands an exit signal too near its switch, a
    // train that waits at it would shut the next track for as long as it stands.
    bool tight = true;
    bool tight_tracks = false;
    // What the map's author says of the stretches (signalling_file.hpp, AuthorEdits::stretches), after the corrections: it
    // is his map. Null: nothing.
    const std::map<std::string, AuthorEdits::Stretch>* author_stretches = nullptr;
    // Every way with up to two crossovers more than the best one (dispatchers among the testers, 2026-12-27:
    // Ведмидивка's Н5 by 30-24-22-20, Краснодар-1's НМ5БП by 122-100, buttons with no way behind them); the
    // most between two ends of the installed routes is 36.
    RouteSearch search{.max_edges = 400, .max_variants = 64, .variant_slack = 4, .max_visits = 64, .max_crossover_mm = 150000, .open_ends = true};
};

// What ties the graph to the game's track: where a train's place (a TDB
// vector node and metres along it) is among the edges, each switch's
// junction, each signal's TDB items.
struct RouteBinding {
    struct Span {
        std::uint32_t edge = 0;
        double from = 0.0, to = 0.0; // metres along the TDB node
        bool forward = true;         // the edge's a is at `from`
    };
    std::map<std::uint32_t, std::vector<Span>> pieces;    // by TDB vector node, along it
    std::vector<std::uint32_t> switch_junction;           // by SwitchId: its TDB junction node
    // By SwitchId: the TDB vector nodes its plus and its minus way run onto
    // (the game's junction names its branches by them).
    std::vector<std::array<std::uint32_t, 2>> switch_ways;
    std::vector<std::vector<std::uint32_t>> signal_items; // by SignalId: its TDB signal items (none: made here)
    std::vector<StationId> stations;                      // by the derivation's station: its id (none: left out)

    // The edge at a place; no_edge off the graph.
    [[nodiscard]] std::uint32_t edge_at(std::uint32_t tdb_node, double offset) const;
};

// What a stretch is by itself, and what the map's author made of it (RouteReport::stretch_natures, by StretchId).
struct StretchNature {
    BlockType block = BlockType::ab3; // by its masts, or by a correction
    bool block_known = false;         // something says so; else it is what openRTS takes it for
    bool one_sided = false;           // of its tracks each has masts one way alone, the way it runs by default
    bool masts = false;               // it has a mast at all
    std::string author_name;          // as the author's file writes it; empty: it says nothing of the stretch
    std::optional<AuthorEdits::Block> block_edit;
    std::optional<AuthorEdits::OneWay> one_way_edit;
    bool block_conflict = false, one_way_conflict = false; // the edit was made over another value: it is not taken
    [[nodiscard]] BlockType block_now() const { return block_edit && !block_conflict ? block_edit->set : block; }
    [[nodiscard]] bool one_way_now() const { return one_way_edit && !one_way_conflict && one_way_edit->set; }
};

struct RouteReport {
    std::size_t nodes = 0, edges = 0, sections = 0, switches = 0, signals = 0, routes = 0, stations = 0, stretches = 0;
    std::size_t track_sections = 0, switch_sections = 0, block_sections = 0;
    std::size_t plain_sections = 0;    // of a throat, with no switch (Section::plain)
    std::size_t signals_named = 0;     // the track's signals with a name and a function
    std::size_t signals_unnamed = 0;   // left out: no name (a logical head, a marker)
    std::size_t signals_other = 0;     // left out: a name, no function found
    std::size_t signals_repeaters = 0; // left out: a repeater inside a station («ПНI», «НЧ1»)
    std::size_t signals_doubled = 0;   // left out: a second one the same way at one joint
    std::size_t signals_made = 0;      // made here: a block's border against the stretch's direction
    std::size_t signals_through = 0;   // on the stretches, made or the route's: the game has no block's end there
    std::size_t semi_automatic = 0;    // the stretches' tracks with a semi-automatic block
    std::size_t four_aspect = 0;       // ... with a four-aspect block, turned on or not
    // The masts of an automatic block on a stretch's track: how many light a yellow and a green together.
    struct BlockMasts {
        StretchId stretch = StretchId::none;
        std::uint8_t track = 0;
        std::size_t masts = 0, yellow_green = 0;
        bool four_aspect = false; // by them, or by the corrections
    };
    std::vector<BlockMasts> block_masts;
    std::vector<std::string> unknown_stretches; // the corrections' that the route has not
    std::vector<StretchNature> stretch_natures;      // by StretchId
    std::vector<std::string> author_stretches_gone;  // the author's that the route has not, as he wrote them
    std::size_t signals_off_station = 0; // an exit, route or shunting signal outside every station: it stands, no route starts at it
    std::size_t renamed_signals = 0;   // a second «М1» of a station: «М1(2)»
    std::size_t twists = 0;            // ways the direction turns on (a wye, a loop)
    std::size_t twists_by_names = 0;   // loops whose turn the «Н» and «Ч» signals moved (Builder::turn_by_names)
    std::size_t orientation_classes = 0; // parts of the track nothing ties the directions of
    std::size_t bad_junctions = 0;     // a junction without its three ways: no switch made
    std::size_t traps = 0;             // trap switches (Switch::trap)
    std::size_t works_switches = 0;    // past a station's access cuts, thrown on foot: no switch made (RouteStations::works)
    std::size_t slot_errors = 0;       // more than two ways from a point one way: an edge left unjoined
    std::size_t switches_off_station = 0; // outside every area: given to the nearest station
    std::size_t chains_stray = 0;         // runs of blocks ending at such a switch: no stretch's
    std::size_t chains_joined = 0;        // runs of blocks joined through such switches the straight way
    std::size_t chains_looped = 0;        // runs of blocks from a place back to itself: no stretch's
    std::size_t switches_unnumbered = 0;  // no number given: «с<tdb>»
    std::size_t stations_empty = 0;    // derived, with no track in their area: left out
    std::size_t borders_unsignalled = 0; // a station's border with no entry signal
    std::size_t borders_joined = 0;    // two stations with no stretch between (their areas touch)
    std::size_t areas_trimmed = 0;     // an area reaching past its station's entry signal: cut at the signal
    std::size_t stretch_tracks = 0;
    std::size_t renames_applied = 0, renames_lost = 0;
    // Diamond crossings: in the interlocking, and left out (a track of one is not on the graph).
    std::size_t diamonds = 0, diamonds_left_out = 0;
    // The joints with a signal nearer to a switch than its two ways are clear of one another, on either way of it.
    struct TightJoint {
        SwitchId sw = SwitchId::none;
        bool minus = false;                  // the way of the switch it stands on
        SectionId section = SectionId::none; // past it
        double joint_m = 0.0, clear_m = 0.0; // from the switch: the joint; where the two ways are clear (150: not nearer)
        std::string signals;                 // at the joint
        bool taken = false;                  // the interlocking looks at it (Infrastructure::tight)
    };
    std::vector<TightJoint> tight_joints;
    double total_km = 0.0;
    RouteSearchReport search;
    std::vector<std::string> notes; // in the interface's language
};

struct RouteBuildResult {
    std::shared_ptr<Infrastructure> infra;
    RouteBinding binding;
    RouteReport report;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return infra != nullptr; }
};

[[nodiscard]] RouteBuildResult build_route(const RouteTrack& track, const RouteStations& stations, const RouteNames& names = {},
                                           const RouteBuildOptions& options = {});

} // namespace openrts::signalling
