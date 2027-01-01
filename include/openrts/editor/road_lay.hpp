// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A road laid on the ground (docs/editor.md, "Roads"): what the editor
// works out for a track::TrackRoad when it is drawn, moved or something
// under it changes - the tracks it crosses, the roads it joins, its heights
// - and the ground brought to it. No window, no World: the scene and the
// ground's samples in, the road's fields and the samples' new heights out
// (RoadTools writes them as a step's part).

#include <openrts/editor/platform_lay.hpp>
#include <openrts/editor/terrain_edit.hpp>
#include <openrts/editor/track_ground.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/road.hpp>

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace openrts::editor {

// The road's axis lies this far over the ground it was laid on.
inline constexpr double road_lift = 0.15; // m
// The ground's slopes beside it, m out for each metre up or down.
inline constexpr double road_ground_slope = 1.5;

// The object's turn and size into its points (its Transform then only a
// place): a road's heights are its own, it is never tilted.
void settle_road(scene::Object& road);

// The roads it joins found anew, nothing else: which of two that meet joins
// the other, before they are laid.
void join_road(scene::Object& road, const scene::Scene& scene);
// Its crossings, joins and levels anew, from the track (`tracks`, the
// route's metres), the scene's other roads and `ground`. The road of two
// that is laid joins the other, unless that one has joined it before.
void lay_road(scene::Object& road, const scene::Scene& scene, const track::TrackPathIndex& tracks, const SampleReader& ground);
// Whether laying it would find other crossings or joins than it has (the
// track or another road was moved under it).
[[nodiscard]] bool road_stale(const scene::Object& road, const scene::Scene& scene, const track::TrackPathIndex& tracks, const SampleReader& ground);
// Whether a change of a road's fields is one its laying depends on (its
// line, its width...; not its material or its marking).
[[nodiscard]] bool road_lies_otherwise(const track::RoadFields& before, const track::RoadFields& after);

// The ground brought to a laid road; `ground` as it is without it. The
// scene's platforms are left as they stand.
[[nodiscard]] TrackGround ground_to_road(const scene::Object& road, const scene::Scene& scene, const track::TrackPathIndex& tracks, const SampleReader& ground,
                                         std::span<const PlatformBed> platforms = {});

// A sample a road (a platform) changed: its height before and after.
struct RoadGroundSample {
    std::int64_t column = 0, row = 0;
    float before = 0.0f, after = 0.0f;
};

// The ground while roads and platforms are laid on it: the terrain's samples under those
// given here.
class RoadGroundWork {
public:
    explicit RoadGroundWork(SampleReader terrain) : terrain_(std::move(terrain)) {}
    [[nodiscard]] std::optional<double> sample(std::int64_t column, std::int64_t row) const;
    [[nodiscard]] SampleReader reader() const {
        return [this](const std::int64_t column, const std::int64_t row) { return sample(column, row); };
    }
    // The samples a road changed as they were before it, where nothing has
    // changed them since.
    void take_away(std::span<const RoadGroundSample> of_road);
    // A road's ground put; what it changed.
    std::vector<RoadGroundSample> put(const TrackGround& ground);
    // Everything that is not as the terrain has it.
    [[nodiscard]] std::vector<GroundSample> samples() const;

private:
    [[nodiscard]] static std::int64_t key_of(std::int64_t column, std::int64_t row) noexcept { return (column << 32) ^ (row & 0xFFFFFFFFll); }
    SampleReader terrain_;
    std::unordered_map<std::int64_t, GroundSample> given_;
};

} // namespace openrts::editor
