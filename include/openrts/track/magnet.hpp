// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The magnet (docs/editor.md, stage 4): a piece being placed, or an
// alignment's end being drawn, lands exactly on a free connector near it:
// its place, its heading (facing the connector), its grade. A piece facing
// the wrong way turns half a turn about its connector; a turnout takes the
// connector (toe, straight or diverging heel) that moves it least.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <openrts/track/model.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/piece.hpp>

namespace openrts::track {

struct MagnetSettings {
    bool on = true;
    double radius = 1.5;         // m
    double radius_pixels = 12.0; // or this many of the screen's pixels, the larger
    double angle = 15.0;         // degrees a heading may turn to land (or half a turn more)
};

// What the magnet may land on: a free connector.
struct MagnetTarget {
    Connector connector;
    scene::ObjectId object = 0;
    std::uint32_t index = 0;
};
// The free connectors as targets, `except`'s left out (the object moved).
[[nodiscard]] std::vector<MagnetTarget> free_targets(std::span<const NetworkConnector> connectors, scene::ObjectId except = 0);

// Where a piece stands: its origin and its rotation (as a Transform's).
struct PiecePlacement {
    glm::dvec3 position{0.0};
    glm::dquat rotation{1.0, 0.0, 0.0, 0.0};
};
// Level, its +z along `heading` (radians from north towards east).
[[nodiscard]] PiecePlacement piece_at(const glm::dvec3& position, double heading);
// The heading its +z runs along.
[[nodiscard]] double placement_heading(const glm::dquat& rotation);
// The piece with its connector `own` exactly on `target`, facing it: the
// heading half a turn from the target's, the grade the target's going on.
[[nodiscard]] PiecePlacement piece_on_connector(const TrackPieceDefinition& piece, std::uint32_t own, const Connector& target);

struct PieceSnap {
    PiecePlacement placement;
    std::uint32_t own = 0;     // the piece's connector that landed
    std::size_t target = 0;    // the target's index
    double distance = 0.0;     // how far its connector was, in plan (m)
    double turn = 0.0;         // how far its heading turned (radians), a turn round's half turn not counted
    bool turned_round = false; // half a turn about its connector
};
// The piece where the cursor puts it (`at`), landed: of its connectors
// near a target (within the radius, or `metres_per_pixel` times the
// pixels) and its heading within the angle (or within it of half a turn),
// the one moving it least. None: nothing near, or the magnet off.
[[nodiscard]] std::optional<PieceSnap> snap_piece(const TrackPieceDefinition& piece, const PiecePlacement& at,
                                                  std::span<const MagnetTarget> targets, const MagnetSettings& settings, double metres_per_pixel);
// A point (an alignment's end): the nearest target within reach, in plan.
[[nodiscard]] std::optional<std::size_t> snap_point(const glm::dvec3& point, std::span<const MagnetTarget> targets, const MagnetSettings& settings,
                                                    double metres_per_pixel);

} // namespace openrts::track
