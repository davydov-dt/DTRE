// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// An MSTS route's track as the track scene (docs/editor.md, stage 4, "The
// converter"): the TDB, tsection.dat and the TrackObj / Dyntrack
// placements become TrackPieces and TrackAlignments with their joints, in
// Scenes/track.scene.json5.
//
// - A TrackObj the TDB refers to: a TrackPiece of its TrackShape
//   (piece_from_msts), placed as the world file places it.
// - A Dyntrack, or TDB sections whose world object is missing, whose
//   shape is unknown or whose ends are not at the object's connectors
//   (over half a metre off): a TrackAlignment through those sections (an
//   intersection point per arc, at most 90 degrees each; heights by the
//   sections' starts, a grade per section as RTS has it).
// - Joints from the TDB's topology: between the objects one after another
//   along a vector node, and across its pins (a junction's object, the
//   vector node's object at that end); each at the connector nearest the
//   TDB's point, not joined when the two are over half a metre apart. An
//   end node: a free end.
//
// - The world signals (stage 5, items.hpp): each a TrackSignal object
//   (its Model, MstsLink, Transform as the world file has them), on the
//   track object and path its first head's TDB item lies on (the item's
//   node, offset and direction; its place from there the object's), each
//   head's item along that path from it; a head whose item lies elsewhere,
//   or on no node, kept as the TDB has it. The scene then holds the
//   signal items (TrackItemsOwned).
// - The world speed posts likewise: each a TrackSpeedPost object on the
//   track object and path its first item lies on, facing the trains its
//   angle is for; each item on the object and path its own TDB item lies
//   on (one on each track the post is for); the values the post's (its
//   first item's), an item's own where they differ (its trains' flags,
//   else all of them). The scene then holds the speed post items too.
//
// The TDB itself goes on driving the game till the track is built from
// the scene (stage 4's building).

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include <openrts/formats/route_world.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/items.hpp>

namespace openrts::track {

// A world object by its world file's tile and UiD.
using WorldKey = std::tuple<std::int32_t, std::int32_t, std::uint32_t>;

enum class ConversionIssueKind : std::uint8_t {
    missing_object, // the TDB's sections name a world object that is not there: an alignment made
    unknown_shape,  // a TrackObj's TrackShape is not in tsection.dat: an alignment made
    joint_taken,    // a connector the TDB joins twice: the second link left out
    off_object,     // the TDB's sections lie off their TrackObj's paths (`distance` m): an alignment made
    joint_apart,    // the TDB links two ends `distance` m apart (over half a metre): not joined
};

struct ConversionIssue {
    ConversionIssueKind kind = ConversionIssueKind::missing_object;
    std::uint32_t node = 0;   // the TDB node
    WorldKey object{};        // the world object's tile and UiD
    std::uint32_t shape = 0;  // unknown_shape: its index
    double distance = 0.0;    // off_object, joint_apart
};

struct TrackConversion {
    std::unique_ptr<scene::Scene> scene;
    std::size_t pieces = 0, alignments = 0;
    std::size_t joints = 0;    // pairs of connectors joined
    std::size_t free_ends = 0; // connectors with no joint
    // TrackObj / Dyntrack the TDB does not refer to: left in their tiles.
    std::size_t unused_objects = 0;
    // The joined connectors' distances apart (m).
    double gap_median = 0.0, gap_max = 0.0;
    // The signals made, their heads on the track, kept as the TDB has them;
    // the heads given a way from their link (SignalHead::route); the heads
    // whose RTS link names a switch not ahead of them (their trains do not
    // reach it along the TDB within 10 km: the link stays as RTS's while the
    // head is not moved, the build works none out from its way).
    std::size_t signals = 0, signal_heads = 0, signal_heads_kept = 0, signal_ways = 0, signal_links_not_ahead = 0;
    // Of the signals (each way its own), those given what `units` says of them.
    std::size_t signal_units = 0;
    // The speed posts made, their items on the track, kept as the TDB has
    // them, with values of their own (not the post's).
    std::size_t speed_posts = 0, speed_post_items = 0, speed_post_items_kept = 0, speed_post_items_own = 0;
    // The platforms and sidings made (a pair of the TDB's items each, a lone
    // item one), those kept as the TDB has them.
    std::size_t platforms = 0, sidings = 0, spans_kept = 0;
    // The level crossings made, their items on the track, kept; the TDB's
    // items no world crossing names (an object each, no model).
    std::size_t crossings = 0, crossing_items = 0, crossing_items_kept = 0, crossing_items_alone = 0;
    std::vector<ConversionIssue> issues;
};

// `objects`: the route's TrackObj and Dyntrack placements by their world
// file's tile and UiD; `signals` its Signal, Speedpost and LevelCr
// placements likewise (none: they stay in their tiles, the TDB's items with
// them, platforms and sidings too). `units`: what the route database says of
// the signals, by TDB item (project::RouteSignalUnits::by_item).
[[nodiscard]] TrackConversion track_scene_from_msts(const formats::TrackDatabase& tdb, const formats::TrackSectionLibrary& sections,
                                                    const std::map<WorldKey, formats::WorldObjectPlacement>& objects,
                                                    const std::map<WorldKey, formats::WorldObjectPlacement>& signals = {},
                                                    const std::map<std::uint32_t, SignalUnit>& units = {});

// A placement's Transform in the route's metres (the rotation the file's
// QDirection conjugated, as the tiles' scenes have it).
void place(scene::Transform& transform, const formats::WorldObjectPlacement& placement);

} // namespace openrts::track
