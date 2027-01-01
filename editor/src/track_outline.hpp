// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The chosen tracks over the Edit picture (docs/editor.md 3.1): each along
// its own ballast, a line at either edge and one across each end, where the
// other objects have their model's box (a curve's would be the whole field
// it bends through). Of a line of several tracks and of a switch the edges
// all round; far off, where both edges are one line of the picture, the
// axis alone.

#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/attach.hpp>

#include <imgui.h>

#include <glm/vec3.hpp>

#include <cstdint>
#include <map>
#include <vector>

namespace openrts::editor {

// A track's edges in the route's metres.
struct TrackEdges {
    struct Path {
        std::vector<glm::dvec3> axis, left, right; // as many of each
        // Whether an edge is drawn from point i to i + 1 (not in the ballast of another path of the track).
        std::vector<std::uint8_t> left_shown, right_shown;
        bool start_shown = true, end_shown = true; // the lines across
    };
    std::vector<Path> paths;
};
// Points as close as the curve asks: none more than some 3 cm off it.
[[nodiscard]] TrackEdges track_edges(const scene::Object& track, const track::PieceSource& pieces);

class TrackOutline {
public:
    // The chosen ones and those in the chosen groups, the active one over the rest.
    void draw(World& world, const EditCamera& camera, ImVec2 pos, ImVec2 size);

private:
    std::map<ObjectKey, TrackEdges> edges_;
    std::uint64_t revision_ = 0;
    const World* world_ = nullptr;
    std::vector<ImVec2> line_; // of the picture, kept
};

} // namespace openrts::editor
