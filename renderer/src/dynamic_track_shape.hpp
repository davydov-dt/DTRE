// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// MSTS / RTS dynamic track (world `Dyntrack` objects): track laid by its own
// sections, straights and arcs, with no shape file. RTS draws it by bending
// a piece of track along them: GLOBAL/SHAPES/dyntrack.s, whose .sd gives
// ESD_Dyntrack ( ShapeLength ( 20 ) CurveSubdivision ( 5 ) ): the piece is
// 20 m long along +z and is cut every 5 m to follow a curve. openRTS does
// the same; the bent model is an ordinary model then (materials, shadows,
// rays). Internal to openrts_renderer.

#include <openrts/assets/model.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/shape_binary.hpp>

namespace openrts::renderer {

// The path a dynamic track is loaded by, as if it were a shape:
// `<world file stem>.<UiD>.dyntrack` next to the world file.
[[nodiscard]] std::optional<core::VirtualPath> dynamic_track_shape_path(const core::VirtualPath& world_file, std::uint32_t uid);

// The piece of track RTS bends (GLOBAL/SHAPES/dyntrack.s).
[[nodiscard]] core::VirtualPath dynamic_track_template();

// The sections of the dynamic track `path` names (from its world file).
struct DynamicTrackObject {
    std::vector<formats::DynamicTrackSection> sections;
    // openRTS's own: laid along a curve instead (formats::TrackCurve).
    std::shared_ptr<const formats::TrackCurve> curve;
    core::VirtualPath world_file;
    std::string error;
};
[[nodiscard]] DynamicTrackObject find_dynamic_track(const core::Vfs& vfs, const core::VirtualPath& path);

// `piece` (the template, its nearest level) laid along `sections` from the
// object's origin, the track running along +z, + angles to the right (+x),
// as the track database's sections go (simulation/track_geometry.cpp). The
// piece is `length` m long along +z; it is repeated along the track, the
// last one cut where the track ends, and cut across every `subdivision` m
// to bend. One node; the piece's textures and primitive states as they are.
[[nodiscard]] assets::Model bend_dynamic_track(const assets::Model& piece, const std::vector<formats::DynamicTrackSection>& sections,
                                               float length, float subdivision);
// The same along a sampled curve (the editor's track: clothoids, grades,
// cant), its samples' places from the object's origin.
[[nodiscard]] assets::Model bend_track_curve(const assets::Model& piece, const formats::TrackCurve& curve, float length, float subdivision);

} // namespace openrts::renderer
