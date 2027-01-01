// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The track scene built into the track database the game runs on
// (docs/editor.md, stage 4, part 6): TrackNetwork, the traveller, the
// signals and the paths read it as they read an RTS route's .tdb.
//
// - The network: each piece's paths (a turnout's toe, where two or more of
//   its paths meet, a junction node), each alignment, formula and line's
//   track one path; paths joined through the joints (both ways) run on as
//   one vector node from a junction or a free end (an end node) to the
//   next. A line's crossovers are pieces of their own inside it.
// - The sections: a piece's its TrackShape's (tsection.dat) in the order
//   the node runs it (an arc run backwards is the route's own section of
//   the opposite angle when the library has none); an alignment's
//   straights and arcs as they are, its transitions, a formula's and a
//   line track's curve as arcs within half a millimetre (biarcs between
//   its samples); heights by RTS's rule, a grade per section (its start's
//   height and the drop along its chord), sections split where that rule
//   would leave the profile by more than 5 mm. The route's own sections
//   are numbered past every section the library has.
// - The numbers stay from build to build (TrackIds, Scenes/track_ids.json5):
//   a vector node by its two ends (object and connector), a junction and
//   an end by theirs; a number once given is never given to another. A
//   converted route (its RTS .tdb given) keeps the TDB's numbers where its
//   chains of world objects are still there, and the TDB's items (their
//   ids too): on a node of the same length where they were, else put
//   again by their place on the track within a metre (a signal's direction
//   turned with its track), else left off the track (an issue).
// - A converted route's vector node whose objects still lie where its TDB
//   had them (each section start within the MSTS sections' imprecision,
//   0.2 m, the same way) keeps the TDB's own sections, and a junction or
//   end there its UiD: the paths, activities and signals find the track
//   as RTS did. Moved track is written as laid.
// - Every object's place (tile, UiD) is placements.hpp's, so the TDB's
//   sections and junctions name the objects the game shows.
// - An own piece (track/library.hpp) or a mirrored one is a TrackShape of
//   the route's own tsection.dat (numbered past every shape the library
//   has, its number kept in TrackIds; its paths' sections the route's
//   own), so its junction has a shape and its main route.
// - The objects on the track (items.hpp, stage 5): each signal head a
//   SignalItem where its attachment puts it (the node, the offset, the
//   direction its facing gives), the TDB's item as it was where it stayed
//   (the same node, within a centimetre); a head with no number, or a
//   copy's, a new one (kept in TrackIds). The kinds the scene holds
//   (TrackItemsOwned) come from it alone, the others from the TDB.

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/convert.hpp>
#include <openrts/track/network.hpp>

namespace openrts::track {

// The numbers given: by key ("v <port>/<path> <port>/<path>": a vector
// node by its ends and the paths it leaves them by, else by one of them
// when the track beyond the other changed; "j <port>": a junction by its
// toe; "e <node> start|end", "e j<junction>": an end by the node it ends
// or the junction whose trunk it stands for; a port "<object
// id>[/<part>]:<connector>"), and the next new one.
// The route's own TrackShapes (own and mirrored pieces) by their piece's
// key ("<file>", "shape <n> mirrored", "<file> mirrored", a turnout thrown
// by hand by its object's word with " by hand" after them), and the next
// new one: kept too, as the tiles' TrackObj copies name shapes by number.
// The items' numbers the build gave (heads with none, or a copy's), by the
// head's key (items.hpp), and the next new one.
struct TrackIds {
    std::map<std::string, std::uint32_t> nodes;
    std::uint32_t next = 1;
    std::map<std::string, std::uint32_t> shapes;
    std::uint32_t next_shape = 0;
    std::map<std::string, std::uint32_t> items;
    std::uint32_t next_item = 0;
    bool operator==(const TrackIds&) const = default;
};
inline constexpr const char* track_ids_file_name = "track_ids.json5";
[[nodiscard]] std::string save_track_ids(const TrackIds& ids);
[[nodiscard]] std::optional<TrackIds> load_track_ids(std::string_view text, std::string& error);

enum class TrackBuildIssueKind : std::uint8_t {
    unknown_piece,    // a piece's definition not known: left out
    loop,             // a closed ring with no junction or end: left out
    junctions_joined, // two junctions' toes joined straight: an end each
    item_moved,       // a converted route's item put again by its place
    item_lost,        // an item whose track is gone: left off the track
    item_off_track,   // an object on the track whose track is not built: its item left off it
    head_way_not_found, // a new or moved head's way (SignalHead::route) not ahead of it: its links left as they were
    span_past_node,   // a platform or siding longer than its track node runs on: its last end at the node's end
    signal_unit,      // a signal's name or flags the .rtsdb cannot have (project/signal_units.hpp)
    route_point,      // a route point or station route of the .rtsdb the track has left (the same)
};
// `message` English with "%s" for `arguments` (the interface translates it).
struct TrackBuildIssue {
    TrackBuildIssueKind kind = TrackBuildIssueKind::unknown_piece;
    std::string message;
    std::vector<std::string> arguments;
    glm::dvec3 position{0.0};
    std::vector<scene::ObjectId> objects;
    std::uint32_t item = 0;
};
[[nodiscard]] std::string track_build_issue_message(const TrackBuildIssue& issue);

struct TrackBuildInput {
    const scene::Scene* scene = nullptr;
    PieceSource pieces;
    // GLOBAL's tsection.dat with the route's own over it.
    const formats::TrackSectionLibrary* sections = nullptr;
    // A converted route's TDB: its numbers and its items.
    const formats::TrackDatabase* original = nullptr;
    TrackIds ids;
};

struct TrackBuildStats {
    std::size_t vector_nodes = 0, junctions = 0, ends = 0;
    std::size_t sections = 0, own_sections = 0, own_shapes = 0;
    std::size_t geometry_kept = 0; // a converted route's vector nodes written with its TDB's sections (unmoved)
    std::size_t numbers_kept = 0, numbers_original = 0, numbers_new = 0;
    std::size_t items = 0, items_kept = 0, items_moved = 0, items_lost = 0;
    // The scene's: placed (those where the TDB had them), given a new
    // number, off the track; the owned kinds' TDB items no head names.
    std::size_t scene_items = 0, scene_items_same = 0, scene_items_new = 0, scene_items_off = 0, items_dropped = 0;
    // Heads with a way (SignalHead::route): links worked out for the new
    // and moved ones; of those left where the TDB has them, how many have
    // the link the build would work out (the converter's ways checked), and
    // how many of those it would find no link for (their way not ahead).
    std::size_t head_links = 0, head_links_kept = 0, head_links_kept_same = 0, head_links_kept_unreached = 0, head_ways_lost = 0;
    double fit_deviation = 0.0; // m: the arcs' farthest from the curves they lay
};

// Where a scene object lies in the database: a stretch of a vector node
// (from `start` to `end` metres along it), or a junction (`start`, `end`
// 0). The track map's clicks find the objects by them.
struct TrackSpan {
    std::uint32_t node = 0;
    double start = 0.0, end = 0.0;
    scene::ObjectId object = 0;
};

struct BuiltTrack {
    formats::TrackDatabase database;
    // The route's own sections (and own pieces' shapes) as tsection.dat
    // text ("TrackSections ( ... )", "TrackShapes ( ... )"): the library
    // the database needs is `sections` with these over it.
    std::string sections_text;
    std::vector<TrackSpan> spans; // by node, along it
    // Every signal head's item number, by its object and sub-object, and
    // every speed post item's, by its object and its index.
    std::map<std::pair<scene::ObjectId, std::uint32_t>, std::uint32_t> item_numbers;
    // The ways a signal head may name (SignalHead::route, route_path): each
    // switch's branch track next to its junction, by its object and path,
    // with the junctions and branches it is (a crossover's track may be two).
    std::map<std::pair<scene::ObjectId, std::uint32_t>, std::vector<std::pair<std::uint32_t, std::uint32_t>>> switch_ways;
    TrackIds ids;
    TrackBuildStats stats;
    std::vector<TrackBuildIssue> issues;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};
[[nodiscard]] BuiltTrack build_track(const TrackBuildInput& input);

// The built numbers into the scene's heads (the built scene, so the game's
// placements name the items); the heads changed.
std::size_t number_track_items(scene::Scene& scene, const BuiltTrack& built);

// The library's TrackShapes as pieces (each made once, thread-safe).
[[nodiscard]] PieceSource msts_piece_source(std::shared_ptr<const formats::TrackSectionLibrary> sections);

// The world objects (tile, UiD) a TDB's sections lie on: a converted
// route's TrackObj and Dyntrack, which its track scene stands for (the
// tiles' copies are not shown, deleted pieces stay gone).
[[nodiscard]] std::set<WorldKey> track_database_objects(const formats::TrackDatabase& database);

// The built track as a route's files: its .tdb and its tsection.dat (the
// route's own as it was, `route_sections` its bytes (may be empty), with
// the build's new sections after it), UTF-16 as RTS's are.
struct RouteTrackFiles {
    std::string database;
    std::string sections;
};
[[nodiscard]] RouteTrackFiles route_track_files(const BuiltTrack& built, std::string_view route_sections);

} // namespace openrts::track
