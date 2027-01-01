// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The objects on the track and the track they stand on (docs/editor.md,
// stage 5; items.hpp): a track object's paths as lines along them, an
// attachment's place, the nearest place on the track to a point, and the
// attachment that keeps an object where it stands.

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <openrts/scene/scene.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/model.hpp>
#include <openrts/track/network.hpp>

namespace openrts::track {

// A path of a track object (TrackAttachment's `path`) in the route: its
// length and its pose `s` metres along it (clamped; the heading the way
// it runs). A line's track runs along the axis: `s` the axis's chainage,
// its pose the track's there.
struct TrackPathLine {
    double length = 0.0;
    std::function<TrackPose(double)> pose;
};
[[nodiscard]] std::size_t track_path_count(const scene::Object& track, const PieceSource& pieces);
[[nodiscard]] std::optional<TrackPathLine> track_path(const scene::Object& track, std::uint32_t path, const PieceSource& pieces);
// A Transform's copy a line can keep (a component is not copied).
[[nodiscard]] std::shared_ptr<const scene::Transform> transform_held(const scene::Transform& transform);
// A piece's path placed by a Transform.
[[nodiscard]] TrackPathLine piece_path_line(const TrackPieceDefinition& piece, std::uint32_t path, const scene::Transform& transform);

// An attachment's place: the track's pose there (heading the facing) and
// its object's position and rotation; `along` metres further along the
// path (a head's offset).
struct AttachedPlace {
    TrackPose track;
    glm::dvec3 position{0.0};
    glm::dquat rotation{1.0, 0.0, 0.0, 0.0};
};
[[nodiscard]] AttachedPlace attached_place(const TrackAttachment& attachment, const TrackPathLine& line, double along = 0.0);
[[nodiscard]] std::optional<AttachedPlace> attached_place(const scene::Scene& scene, const TrackAttachment& attachment, const PieceSource& pieces,
                                                          double along = 0.0);

// The attachment's offsets (side, sideways, height, ahead, turn) that put
// an object at `position` turned by `rotation`, its place on the track
// (track, path, distance, reversed) as given.
void attach_offsets(TrackAttachment& attachment, const TrackPose& at_path, const glm::dvec3& position, const glm::dquat& rotation);

// The place on a track object's path nearest to `position` in plan
// (within `reach` metres; `only`: that object alone).
struct TrackPlaceFound {
    scene::ObjectId track = 0;
    std::uint32_t path = 0;
    double distance = 0.0;
    double aside = 0.0; // m, in plan
    TrackPose pose;
};
[[nodiscard]] std::optional<TrackPlaceFound> nearest_track_place(const scene::Scene& scene, const PieceSource& pieces, const glm::dvec3& position,
                                                                 double reach, const scene::Object* only = nullptr);
[[nodiscard]] std::optional<TrackPlaceFound> nearest_on_path(const TrackPathLine& line, const glm::dvec3& position);

// Every track object's paths as lines, made once (a tool's cursor asks
// for the nearest place every frame): made again when the track changes.
struct TrackPathIndex {
    struct Entry {
        scene::ObjectId track = 0;
        std::uint32_t path = 0;
        TrackPathLine line;
        glm::dvec3 start{0.0};
    };
    std::vector<Entry> entries;
};
[[nodiscard]] TrackPathIndex index_track_paths(const scene::Scene& scene, const PieceSource& pieces);
[[nodiscard]] std::optional<TrackPlaceFound> nearest_track_place(const TrackPathIndex& index, const glm::dvec3& position, double reach);
// Every path's nearest place to `position` within `reach` metres in plan
// (the tracks abreast of a point: a speed post's), nearest first.
[[nodiscard]] std::vector<TrackPlaceFound> track_places_within(const TrackPathIndex& index, const glm::dvec3& position, double reach);
[[nodiscard]] std::vector<TrackPlaceFound> track_places_within(const scene::Scene& scene, const PieceSource& pieces, const glm::dvec3& position,
                                                               double reach);

// An attachment's place on the track (the component is not copied).
struct TrackSpot {
    scene::ObjectId track = 0;
    std::uint32_t path = 0;
    double distance = 0.0;
    bool operator==(const TrackSpot&) const = default;
};
[[nodiscard]] TrackSpot spot_of(const TrackAttachment& attachment) noexcept;
// A speed post's or level crossing's items moved with it, its attachment's
// place now `before`'s no more (the World does it once a step, from the
// step's start): those on its track and path then go with it, as far from
// it as they were (on
// its new path, the other way if that runs the other way); those on other
// tracks as far along theirs as the places nearest to it moved (within
// 50 m; farther, left where they are). Kept items stay. True: one moved.
bool move_items(scene::Object& object, const PieceSource& pieces, const TrackSpot& before);

// An object on the track (TrackAttachment) put where its attachment says,
// its scale kept; true when it moved (false also: no attachment, its track
// or path gone).
bool follow_track(scene::Object& object, const PieceSource& pieces);
// An object on the track moved by hand: its attachment worked out again so
// it stays where it stands, on the place of its own path nearest to it,
// or of another track's within `reach` metres when that is nearer; the
// way it faces kept (`reversed` turned when the new path runs the other
// way). False: no attachment, or no track for it.
bool reattach(scene::Object& object, const PieceSource& pieces, double reach);

} // namespace openrts::track
