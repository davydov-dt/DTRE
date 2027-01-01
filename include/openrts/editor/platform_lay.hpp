// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The ground brought to a platform (docs/editor.md, "Platforms"): flat under
// it and a step behind it, its slopes from there; the tracks, the roads and
// the other platforms by it are neither buried nor undercut. Worked out here
// alone, as a road's (road_lay.hpp); RoadTools writes it as a step's part.

#include <openrts/editor/track_ground.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/platform_body.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace openrts::editor {

// Where a platform stands: its line, and as far as its ramps and stairs go.
struct PlatformBed {
    scene::ObjectId id = 0;
    std::shared_ptr<const track::PlatformLine> line;
    double first = 0.0, last = 0.0; // along it
    // Another when the ground under it is to be another.
    [[nodiscard]] std::uint64_t key() const noexcept;
};
// The scene's platforms standing on a track.
[[nodiscard]] std::vector<PlatformBed> platform_beds(const scene::Scene& scene, const track::PieceSource& pieces);

// Lines along the platforms (all but `but`) as something kept in
// ground_to_track; `raise` over the ground they stand on.
void keep_platforms(std::vector<TrackGroundLine>& lines, std::span<const PlatformBed> platforms, scene::ObjectId but, double raise);

// `ground` as it is without the platform.
[[nodiscard]] TrackGround ground_to_platform(const PlatformBed& platform, std::span<const PlatformBed> platforms, const scene::Scene& scene,
                                             const track::TrackPathIndex& tracks, const SampleReader& ground);

} // namespace openrts::editor
