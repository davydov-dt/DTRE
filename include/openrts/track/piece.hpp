// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A library piece (docs/editor.md, stage 4): ready geometry, the file
// <name>.trackpiece.json5 ({format: "openrts.trackpiece", version: 1,
// piece: {...}}), or one made of a tsection.dat TrackShape. In the piece's
// own metres, MSTS's frame (x right, z ahead, y up; headings in degrees,
// positive to the right).
//
// - connectors: where track joins it, each with the heading out of the
//   piece there;
// - paths: from a connector to a connector, each from its start and
//   heading by straights, arcs and clothoids (a TrackShape's paths, its
//   sections in order);
// - the main route (the path a turnout's straight is), the clearance (m
//   from the toe the fouling point is), the model and the blades' frames.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/formats/track_sections.hpp>
#include <openrts/reflect/reflect.hpp>
#include <openrts/track/geometry.hpp>

namespace openrts::track {

struct PieceConnector;
struct PieceElement;
struct PiecePath;
struct TrackPieceDefinition;
void describe(reflect::Type<PieceConnector>& type);
void describe(reflect::Type<PieceElement>& type);
void describe(reflect::Type<PiecePath>& type);
void describe(reflect::Type<TrackPieceDefinition>& type);

struct PieceConnector {
    glm::vec3 position{0.0f};
    float heading = 0.0f; // degrees, out of the piece
    bool operator==(const PieceConnector&) const = default;
};

// A straight (`length`, a skewed one's `skew` degrees as tsection.dat's),
// an arc (`radius`, `angle` degrees, positive to the right) or a clothoid
// (`length`, its curvature at both ends, 1/m, positive to the right).
struct PieceElement {
    ElementKind kind = ElementKind::straight;
    float length = 0.0f;
    float radius = 0.0f;
    float angle = 0.0f;
    float curvature_start = 0.0f;
    float curvature_end = 0.0f;
    float skew = 0.0f;
    bool operator==(const PieceElement&) const = default;

    [[nodiscard]] Element element() const;
};

struct PiecePath {
    glm::vec3 start{0.0f};
    float heading = 0.0f; // degrees
    std::vector<PieceElement> elements;
    // The connectors it runs between.
    std::uint32_t from = 0;
    std::uint32_t to = 0;
    bool operator==(const PiecePath&) const = default;
};

struct TrackPieceDefinition {
    std::string name;
    float gauge = 1.435f; // m
    std::vector<PieceConnector> connectors;
    std::vector<PiecePath> paths;
    std::optional<std::uint32_t> main_route;
    float clearance = 0.0f; // m
    reflect::AssetPath model;
    // The blades' animation frames for the straight and the diverging
    // route (none: as MSTS's switches, the model's own keys).
    std::optional<float> straight_frame;
    std::optional<float> diverging_frame;
    // A turnout thrown by hand (MSTS's ManualJunctionShape): on foot in a
    // scenario and on a server only these are; in a free run any.
    bool by_hand = false;
    bool operator==(const TrackPieceDefinition&) const = default;
};

// A path's pose `s` metres along it (clamped), in the piece's plane; its
// length; its end.
[[nodiscard]] double path_length(const PiecePath& path);
[[nodiscard]] PlanPose path_pose(const PiecePath& path, double s);
// Its curvature there, 1/m, positive to the right (at an element's end the
// element's own).
[[nodiscard]] double path_curvature(const PiecePath& path, double s);

// A TrackShape as a piece: its paths, the connectors at their ends (ends
// within 1 cm and 1 degree one connector: a turnout's toe), the main route,
// the clearance, the model (the shape's file name), thrown by hand or not.
// Empty `error`: made.
[[nodiscard]] TrackPieceDefinition piece_from_msts(const formats::TrackShapeDefinition& shape,
                                                   const formats::TrackSectionLibrary& sections, std::string& error);

// The piece's mirror image across its own z axis (x and the headings,
// the arcs' and clothoids' turns, the skews the other way; its connectors
// and paths in the same order): TrackPiece::mirrored.
[[nodiscard]] TrackPieceDefinition mirror_piece(const TrackPieceDefinition& piece);

[[nodiscard]] std::string save_piece(const TrackPieceDefinition& piece);
struct PieceLoad {
    TrackPieceDefinition piece;
    std::string error;                // not read
    std::vector<std::string> issues;  // read, with these values left out
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};
[[nodiscard]] PieceLoad load_piece(std::string_view text);

} // namespace openrts::track
