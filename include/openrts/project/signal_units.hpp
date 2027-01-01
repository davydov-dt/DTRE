// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The signals' own data in the route database (.rtsdb): its SignalUnits
// (docs/reverse/dispatcher.md, "Signal names"; docs/editor.md, 2026-12-28).
// - The converter takes each unit to its signal (TrackSignal::unit) as the
//   game finds it: simulation::rts_object_units, the same index first, else
//   the place within 0.2 m, a named one within 3 m.
// - The build writes them back into the project's own .rtsdb (Content's): a
//   unit goes with its signal (its TDB item), so a moved signal keeps its
//   name at its new place; a new signal gets a unit, a removed one's goes.
//   What the scene does not tell stays as the project's .rtsdb has it: a
//   project from before says nothing and loses nothing. The rest of the file
//   (route points, station routes, segments, what openRTS does not know) is
//   byte for byte the project's, and with nothing changed the whole file is.
//   Without a .rtsdb one is written once a signal has something to say.
// - Route points and station routes lie on the track, not on signals: they
//   stay where they are. route_point_issues tells those the track has left.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <openrts/formats/route_database.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/track/build.hpp>
#include <openrts/track/items.hpp>

namespace openrts::project {

struct Project;
struct TrackInputs;

// How they are written (part of the track scene's key).
inline constexpr std::uint32_t signal_units_rule_version = 1;

// The project's .rtsdb as the game would choose it (formats::
// route_database_file: the RouteID's, else the first there is); none there:
// the name a new one gets.
struct SignalDatabaseFile {
    std::string name;
    bool there = false;
    std::string bytes;
    std::string error; // it is there and does not read
};
[[nodiscard]] SignalDatabaseFile project_signal_database(const Project& project, const std::string& track_database_name);
// A source (as in the route: "x.rtsdb") that may change it.
[[nodiscard]] bool signal_database_source(std::string_view in_route);

// A route's units on its own track: by TDB signal item what its unit says.
struct RouteSignalUnits {
    formats::RouteDatabase database;
    simulation::RtsObjectUnits on;             // on the track's signal objects
    std::map<std::uint32_t, std::size_t> unit; // by item: its unit (the database's index)
    std::size_t matched = 0, named = 0, named_matched = 0;
    // As the scene keeps them, everything told.
    [[nodiscard]] std::map<std::uint32_t, track::SignalUnit> by_item() const;
};
[[nodiscard]] RouteSignalUnits route_signal_units(simulation::TrackNetwork& network, formats::RouteDatabase database);
// The project's own (Content's .tdb and .rtsdb); null when one is not there.
[[nodiscard]] std::shared_ptr<const RouteSignalUnits> original_signal_units(const TrackInputs& inputs);

// What a signal's way has, whole: what the scene tells, else its unit in the
// project's .rtsdb (`original`, may be null), else RTS's own (no name, 0, STOP).
[[nodiscard]] track::SignalUnit signal_unit_values(const track::TrackSignal& signal, bool back, const RouteSignalUnits* original);
inline constexpr const char* default_unit_aspect = "STOP";
// Does the scene tell of a signal what RTS would not take by itself?
[[nodiscard]] bool tells_signal_units(const scene::Scene& scene);

// What the scene tells, by the built track's items.
struct SceneSignalUnits {
    struct One {
        track::SignalUnit unit;
        scene::ObjectId object = 0;
    };
    std::multimap<std::uint32_t, One> by_item;
    bool told = false; // tells_signal_units
};
[[nodiscard]] SceneSignalUnits scene_signal_units(const scene::Scene& scene, const track::BuiltTrack& built);

struct BuiltSignalUnits {
    std::string bytes; // the .rtsdb; "" none to write
    // The units: as they were, changed (moved among them), new, gone with
    // their signals, on no signal (kept).
    std::size_t same = 0, changed = 0, added = 0, removed = 0, loose = 0;
    std::vector<track::TrackBuildIssue> issues;
};
// `network`: the built track's (built_track_network).
[[nodiscard]] BuiltSignalUnits build_signal_units(const SceneSignalUnits& scene, const TrackInputs& inputs, simulation::TrackNetwork& network,
                                                  const RouteSignalUnits* original);

// The route points and station routes the built track has left (they were on
// the project's own), and the points beside a signal that was moved away.
[[nodiscard]] std::vector<track::TrackBuildIssue> route_point_issues(const TrackInputs& inputs, const track::BuiltTrack& built,
                                                                     const simulation::TrackNetwork& network, const RouteSignalUnits& original);

// All there is to say of the signals' names: what the build says of them,
// the route points, and two signals of a station with one name (the stations
// as signalling::derive_stations finds them). On a big route some seconds:
// it takes copies, for a thread of its own; `cancel` set: it ends soon with
// what it has.
[[nodiscard]] std::vector<track::TrackBuildIssue> check_signal_units(const SceneSignalUnits& scene, const TrackInputs& inputs,
                                                                     const track::BuiltTrack& built, const std::atomic<bool>* cancel = nullptr);

} // namespace openrts::project
