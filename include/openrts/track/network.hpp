// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The track scene's network (docs/editor.md, stage 4): each track object's
// connectors in the route's metres and the joints holding them; joining
// two connectors (both sides' joints) and parting them; how well two
// connectors meet.

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include <openrts/scene/scene.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/model.hpp>
#include <openrts/track/piece.hpp>

namespace openrts::track {

// A TrackPiece's definition (its library file's, or its tsection.dat
// TrackShape's); null: not known (its connectors not counted).
using PieceSource = std::function<std::shared_ptr<const TrackPieceDefinition>(const TrackPiece& piece)>;
// `source` with TrackPiece::mirrored: a mirrored piece's definition the
// mirror of its own (each made once, thread-safe).
[[nodiscard]] PieceSource with_mirroring(PieceSource source);

// One connector of a track object: its place and its neighbour (none: a
// free end).
struct NetworkConnector {
    scene::ObjectId object = 0;
    std::uint32_t index = 0;
    Connector connector;
    TrackJoint joint;
};

// An object's connectors: a piece's in its definition's order, an
// alignment's or a formula's start (0) and end (1), a line's (TrackBundle)
// each track's start (2n) and end (2n + 1); none for other objects (nor
// for a formula with a mistake).
[[nodiscard]] std::vector<NetworkConnector> object_connectors(const scene::Object& object, const PieceSource& pieces);
// Every track object's, in the scene's order.
[[nodiscard]] std::vector<NetworkConnector> track_connectors(const scene::Scene& scene, const PieceSource& pieces);

// The joint of an object's connector to change (a piece's list grown to
// it); null: not a track object, or an alignment's connector past 1.
[[nodiscard]] TrackJoint* joint_of(scene::Object& object, std::uint32_t index);
[[nodiscard]] const TrackJoint* joint_of(const scene::Object& object, std::uint32_t index);
// Each joint set to the other; false: a connector not there.
bool join(scene::Object& a, std::uint32_t a_index, scene::Object& b, std::uint32_t b_index);
// A connector made free, and its neighbour's joint back to it (`scene`
// holding it).
void unjoin(scene::Scene& scene, scene::Object& object, std::uint32_t index);

// How two connectors meet: the gap (m), the kink (how far their headings
// are from facing each other, radians), the grades' difference (rise per
// metre, the one's going out against the other's coming in), the jump of
// curvature (1/m) and of cant (mm) across it.
struct JointFit {
    double gap = 0.0;
    double kink = 0.0;
    double grade = 0.0;
    double curvature = 0.0;
    double cant = 0.0;
};
[[nodiscard]] JointFit joint_fit(const Connector& a, const Connector& b);
// Within the checks' limits: 1 mm and 0.01 degrees.
[[nodiscard]] bool fits(const JointFit& fit);

} // namespace openrts::track
