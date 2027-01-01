// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/chainage.hpp>
#include <openrts/track/catenary.hpp>
#include <openrts/track/fence.hpp>
#include <openrts/track/platform_body.hpp>
#include <openrts/track/road.hpp>
#include <openrts/track/train_paths.hpp>

namespace openrts::track {

void describe(reflect::Type<TrackJoint>& type) {
    type.name("TrackJoint");
    type.field("object", &TrackJoint::object, {.label = "Joined object"});
    type.field("connector", &TrackJoint::connector, {.label = "Its connector"});
}

void describe(reflect::Type<TrackPiece>& type) {
    type.name("TrackPiece");
    type.field("piece", &TrackPiece::piece, {.label = "Library piece", .asset = "trackpiece"});
    type.field("msts_shape", &TrackPiece::msts_shape, {.label = "tsection.dat track shape"});
    type.field("joints", &TrackPiece::joints, {.label = "Joints by connector"});
    type.choice("use", &TrackPiece::use, {{TrackUse::main, "main_track"}, {TrackUse::station, "station_track"}}, {.label = "A main track or a station track"});
    type.field("mirrored", &TrackPiece::mirrored, {.label = "Mirrored (left for right)"});
    type.field("by_hand", &TrackPiece::by_hand, {.label = "Thrown by hand (a turnout)"});
}

void describe(reflect::Type<AlignmentPoint>& type) {
    type.name("AlignmentPoint");
    type.field("position", &AlignmentPoint::position, {.label = "Position (x, z)", .unit = "m"});
    type.field("radius", &AlignmentPoint::radius, {.label = "Radius", .unit = "m", .min = 0.0});
    type.field("transition_in", &AlignmentPoint::transition_in, {.label = "Transition in", .unit = "m", .min = 0.0});
    type.field("transition_out", &AlignmentPoint::transition_out, {.label = "Transition out", .unit = "m", .min = 0.0});
    type.field("cant", &AlignmentPoint::cant, {.label = "Cant", .unit = "mm", .min = 0.0});
}

void describe(reflect::Type<ProfilePoint>& type) {
    type.name("ProfilePoint");
    type.field("chainage", &ProfilePoint::chainage, {.label = "Chainage", .unit = "m"});
    type.field("height", &ProfilePoint::height, {.label = "Height", .unit = "m"});
    type.field("radius", &ProfilePoint::radius, {.label = "Vertical curve radius", .unit = "m", .min = 0.0});
}

void describe(reflect::Type<TrackAlignment>& type) {
    type.name("TrackAlignment");
    type.field("points", &TrackAlignment::points, {.label = "Intersection points"});
    type.field("profile", &TrackAlignment::profile, {.label = "Vertical profile"});
    type.field("start", &TrackAlignment::start, {.label = "Start joint"});
    type.field("end", &TrackAlignment::end, {.label = "End joint"});
    type.choice("use", &TrackAlignment::use, {{TrackUse::main, "main_track"}, {TrackUse::station, "station_track"}}, {.label = "A main track or a station track"});
}

void describe(reflect::Type<TrackFormula>& type) {
    type.name("TrackFormula");
    type.field("length", &TrackFormula::length, {.label = "Length", .unit = "m", .min = 0.1});
    type.field("by_radius", &TrackFormula::by_radius, {.label = "Curvature given as a radius"});
    type.field("curvature", &TrackFormula::curvature, {.label = "Curvature k(s), 1/m, or radius R(s), m (+ to the left)"});
    type.field("cant", &TrackFormula::cant, {.label = "Cant h(s)", .unit = "mm"});
    type.field("grade", &TrackFormula::grade, {.label = "Grade i(s) (empty: from the neighbours)", .unit = "‰"});
    type.field("grade_start", &TrackFormula::grade_start, {.label = "Grade at the start", .unit = "‰"});
    type.field("grade_end", &TrackFormula::grade_end, {.label = "Grade at the end", .unit = "‰"});
    type.field("preset", &TrackFormula::preset, {.label = "Preset"});
    type.field("start", &TrackFormula::start, {.label = "Start joint"});
    type.field("end", &TrackFormula::end, {.label = "End joint"});
    type.choice("use", &TrackFormula::use, {{TrackUse::main, "main_track"}, {TrackUse::station, "station_track"}}, {.label = "A main track or a station track"});
}

void describe(reflect::Type<BundleSpacing>& type) {
    type.name("BundleSpacing");
    type.field("chainage", &BundleSpacing::chainage, {.label = "From chainage", .unit = "m", .min = 0.0});
    type.field("gap_1", &BundleSpacing::gap_1, {.label = "Gap between tracks 1 and 2", .unit = "m", .min = 0.0});
    type.field("gap_2", &BundleSpacing::gap_2, {.label = "Gap between tracks 2 and 3", .unit = "m", .min = 0.0});
    type.field("gap_3", &BundleSpacing::gap_3, {.label = "Gap between tracks 3 and 4", .unit = "m", .min = 0.0});
    type.field("length", &BundleSpacing::length, {.label = "Changed over before it", .unit = "m", .min = 0.0});
    type.choice("change", &BundleSpacing::change, {{SpacingChange::arcs, "arcs"}, {SpacingChange::cosine, "cosine"}},
                {.label = "Changed by"});
}

void describe(reflect::Type<BundleTrack>& type) {
    type.name("BundleTrack");
    type.field("cant", &BundleTrack::cant, {.label = "Its own cant (none: the axis's)", .unit = "mm"});
    type.field("start", &BundleTrack::start, {.label = "Start joint"});
    type.field("end", &BundleTrack::end, {.label = "End joint"});
    type.choice("use", &BundleTrack::use, {{TrackUse::main, "main_track"}, {TrackUse::station, "station_track"}}, {.label = "A main track or a station track"});
}

void describe(reflect::Type<BundleCrossover>& type) {
    type.name("BundleCrossover");
    type.field("chainage", &BundleCrossover::chainage, {.label = "At chainage", .unit = "m", .min = 0.0});
    type.field("between", &BundleCrossover::between, {.label = "Between track and the next", .min = 1.0, .max = 3.0});
    type.field("msts_shape", &BundleCrossover::msts_shape, {.label = "tsection.dat track shape"});
}

void describe(reflect::Type<TrackBundle>& type) {
    type.name("TrackBundle");
    type.choice("axis", &TrackBundle::axis,
                {{BundleAxis::track_1, "track_1"},
                 {BundleAxis::track_2, "track_2"},
                 {BundleAxis::track_3, "track_3"},
                 {BundleAxis::track_4, "track_4"},
                 {BundleAxis::middle, "middle"}},
                {.label = "The axis"});
    type.field("tracks", &TrackBundle::tracks, {.label = "Tracks (from the left)"});
    type.field("spacing", &TrackBundle::spacing, {.label = "Spacing points"});
    type.field("crossovers", &TrackBundle::crossovers, {.label = "Crossovers"});
}

void describe(reflect::Type<TrackConversionNote>& type) {
    type.name("TrackConversionNote");
    type.choice("kind", &TrackConversionNote::kind,
                {{ConversionNoteKind::missing_object, "missing_object"},
                 {ConversionNoteKind::unknown_shape, "unknown_shape"},
                 {ConversionNoteKind::off_object, "off_object"}},
                {.label = "What the converter found"});
    type.field("tdb_node", &TrackConversionNote::tdb_node, {.label = "TDB node", .internal = true});
    type.field("uid", &TrackConversionNote::uid, {.label = "World object's UiD"});
    type.field("shape", &TrackConversionNote::shape, {.label = "tsection.dat track shape"});
    type.field("distance", &TrackConversionNote::distance, {.label = "Off its object's paths by", .unit = "m"});
}

void register_track_components(scene::Registry& registry) {
    registry.add<TrackPiece>();
    registry.add<TrackAlignment>();
    registry.add<TrackFormula>();
    registry.add<TrackBundle>();
    registry.add<TrackConversionNote>();
    register_track_item_components(registry);
    register_train_path_components(registry);
    register_catenary_components(registry);
    register_road_components(registry);
    register_platform_components(registry);
    register_fence_components(registry);
    register_chainage_components(registry);
}

} // namespace openrts::track
