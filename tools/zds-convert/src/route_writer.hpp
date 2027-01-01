// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A ZDSimulator route written as an RTS route (stage 2a: its two main
// tracks). Each ZDS element becomes a biarc through its two points (one
// circular arc or straight, or two arcs, meeting the neighbours' headings),
// laid in the route's own tsection.dat as dynamic track sections; the track
// database holds the tracks, the world files a Dyntrack an element, a path a
// track starts a train on. No turnouts, ground or scenery yet.
//
// ZDS's frame (x right of the way the route runs, y along it, z up) is
// MSTS's x, z and y; a map object's AngleZ is the MSTS heading in degrees
// (clockwise from +y), its AngleX the track database's pitch (+ downhill).

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/formats/zds_route.hpp>
#include <openrts/track/sections.hpp>

#include "layout.hpp"
#include "signal_set.hpp"

namespace openrts::zds {

// One section of the fitted line, its start in MSTS axes (metres from the
// origin tile's centre): track/sections.hpp's.
using track::FittedSection;

// One ZDS element: the sections from its start point to its end point.
struct FittedElement {
    std::vector<FittedSection> sections;
};

// What an element's command column makes it: ZDS lays a straight (0, m:,
// ---) as a chord, a curve (its radius, + to the left: 1000, -2000) as
// chords of an arc that leaves and meets the straights beside it at their
// heading; the rest (2-22, n:0/0: turnouts' marks) taken as they come.
enum class ElementKind { straight, curve, other };
[[nodiscard]] ElementKind element_kind(const std::string& command);

// The sections of a main track's chain of points (ZDS axes: x right, y
// along, z up), an element between each two points, `kinds` one an element
// (empty: every one `other`). The tangent where elements meet: a
// straight's own heading beside it, the circle through three points
// between curves; two straights keep a kink under 0.2 degrees.
[[nodiscard]] std::vector<FittedElement> fit_track(const std::vector<glm::dvec3>& zds_points, const std::vector<ElementKind>& kinds = {});

// A point `along` metres into the fitted line (MSTS axes): position and heading.
using track::LinePoint;
[[nodiscard]] LinePoint point_along(const std::vector<FittedElement>& line, double along);

// An object of the scenery (scenery.hpp): a shape of the route's SHAPES at a
// place (MSTS axes, metres from the origin tile's centre), turned.
struct SceneryPlacement {
    std::string shape; // its file name (x.s)
    glm::dvec3 position{};
    double heading{}; // radians, clockwise from +z
    double pitch{};   // radians, + down the way it faces
    std::string source;  // its name in route1.map, lower case
    std::string caption; // its caption there (a signal's liter)
};

struct RouteWriteOptions {
    std::filesystem::path routes_folder; // ROUTES of an RTS installation or of a mod folder
    std::string route_id;                // the route's folder and file name
    std::string name;                    // shown in the menu
    std::int32_t origin_tile_x = -4963;  // the tile ZDS's (0, 0) is the centre of: Kyiv by MSTS's
    std::int32_t origin_tile_z = 14872;  // map (location.hpp)
    std::uint32_t first_section = 42000; // the route's own section and path numbers, past GLOBAL's (RTS's ends at 40063)
    bool dynamic_track = true;           // draw the tracks with RTS's dyntrack (until ZDS's own models are converted)
    // An installed RTS route whose sky and weather the route takes: its
    // ENVFILES copied in, its .trk's Environment block (empty: none).
    std::filesystem::path environment_from;
    // The scenery's objects, written as Static objects (none: nullptr).
    const std::vector<SceneryPlacement>* scenery = nullptr;
    // Folders of ROUTES the route mounts (ORTSAddMountRoutePath: the game's
    // library converted once, ZDS_General) for the shapes its objects name.
    std::vector<std::string> mount_routes;
    // The track's items: ZDS's main-track signals as this set's (copied into
    // the route by the caller; nullptr: none), standing where ZDS's own
    // signal model with that liter stands (that model left out of the
    // scenery); its speeds as speed posts; its stations as platforms.
    const SignalSet* signals = nullptr;
    bool speed_posts = true;
    bool platforms = true;
    // The electrification from ZDS's current (electrification.hpp): false
    // where the route's folder has the player's own (RTS's editor's).
    bool electrification = true;
};

struct WrittenRoute {
    std::filesystem::path folder;
    std::size_t sections{}, paths{}, nodes{}, world_files{}, objects{};
    std::size_t junctions{}; // where track 2 leaves or joins track 1
    std::size_t statics{};   // the scenery's objects
    // The track's items: signals (those standing at ZDS's own model of
    // theirs), speed posts, platforms (a pair of items each).
    std::size_t signals{}, signals_at_models{}, speed_posts{}, platforms{};
    std::size_t closed_signals{}; // the scenery's signal models lit closed
    // The signals' liters on their masts: a Static a signal (liter_plates),
    // the shapes they name (signal_set.hpp's write_liter_plates makes them).
    std::size_t liter_plates{};
    std::map<std::string, LiterPlate> plates;
    // The signs on masts (the pre-entry stripes): a Static each, their
    // shapes (write_signal_signs makes them).
    std::size_t signs{};
    std::map<std::string, SignalSign> sign_shapes;
    std::size_t kilometre_posts{}; // the КЛУБ's coordinate: posts by the .trk's pickets, no sign
    // The electrification written: substations (an electrosection each),
    // track nodes with a wire, the kinds of current.
    std::size_t substations{}, electrified_nodes{};
    bool ac = false, dc = false;
    std::vector<std::string> notes;
    std::string error;
};

[[nodiscard]] WrittenRoute write_route(const formats::ZdsRoute& route, const Layout& layout, const RouteWriteOptions& options);

} // namespace openrts::zds
