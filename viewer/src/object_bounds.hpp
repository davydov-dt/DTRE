// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Ctrl+Num* (RTS's key for it): the world objects' bounds and the pickups'
// loading zones drawn over the scene, for checking a route.
// - The boxes of an object's .sd (ESD_Bounding_Box, or ESD_Complex's
//   turned and moved ESD_Complex_Box): the boxes the engineer on foot meets
//   (walk_rules.hpp), in the object's place; an object without them, its
//   model's box in another colour.
// - Each pickup's reach as the loading tests the cars (CargoView::zones):
//   each point with its number and where it lands on the track (a line to
//   the track and the stretch a car must stand on), a crane's area or round
//   reach; a point with no track within its reach ("not attached") and
//   points landing on one place of the track ("overlap") in warning colours.
// - A legend at the bottom of the picture.

#ifdef OPENRTS_HAS_WGPU
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/route_streamer.hpp>
#include <openrts/simulation/track_attach.hpp>
#include <openrts/simulation/track_network.hpp>

#include "cargo_view.hpp"
#include "viewer_scene.hpp"

namespace openrts::viewer {

class ObjectBoundsView {
public:
    explicit ObjectBoundsView(std::shared_ptr<const core::Vfs> vfs);

    // This frame's lines and labels for what is within `range` m of `eye`:
    // the boxes of `visible`'s objects (their .sd read a few a frame, kept),
    // the `zones` (CargoView::zones) with their points tied to `network`'s
    // track (none: not tied). `origin`: the scene's in route space.
    void collect(const std::vector<renderer::StreamedInstance>& visible, renderer::ModelLibrary& library,
                 const std::vector<PickupZone>& zones, simulation::TrackNetwork* network,
                 const formats::RoutePosition& origin, const glm::vec3& eye, float range, std::vector<WorldLine>& lines,
                 std::vector<WorldLabel>& labels);
    // The colours' legend over the bottom of the game's picture (ImGui), with
    // the last collect()'s counts.
    void draw_legend(float range) const;

private:
    // Where a pickup's point lands on the track, kept (looked up a few a
    // frame): the point in route space when it was, the reach and the
    // stretch asked, the places and the track either way of each.
    struct PointPlace {
        simulation::TrackPoint at;
        float side{}, along{};
        std::vector<simulation::TrackAttachment> attachments;
        std::vector<simulation::TrackStretch> stretches; // one per attachment
    };
    using PointKey = std::tuple<std::int32_t, std::int32_t, std::uint32_t, std::size_t>; // tile, UiD, point

    void add_boxes(const std::vector<renderer::StreamedInstance>& visible, renderer::ModelLibrary& library, const glm::vec3& eye,
                   float range, std::vector<WorldLine>& lines);
    void add_zone(const PickupZone& zone, simulation::TrackNetwork* network, const formats::RoutePosition& origin,
                  std::vector<WorldLine>& lines, std::vector<WorldLabel>& labels, std::size_t& lookups);
    // The kept place of a point, looked up again when it moved or its reach
    // changed; nullptr while it waits for its turn (`lookups` this frame).
    const PointPlace* place_of(const PointKey& key, const glm::vec3& point, const PickupZone& zone,
                               simulation::TrackNetwork& network, const formats::RoutePosition& origin, std::size_t& lookups);

    std::shared_ptr<const core::Vfs> vfs_;
    // A shape's .sd boxes by its path (null: none, its model's box drawn).
    std::unordered_map<std::string, std::shared_ptr<const std::vector<formats::WalkBox>>> boxes_;
    std::map<PointKey, PointPlace> places_;
    struct Counts {
        std::size_t sd_boxes{}, model_boxes{}, zones{}, loose_points{}, overlaps{};
    } counts_;
};

} // namespace openrts::viewer
#endif
