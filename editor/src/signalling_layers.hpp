// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A station of the signalling drawn (docs/editor.md, "Signalling"): on its diagram, the dispatcher's (diagram/draw.hpp), and
// on the ground of the map, with the layers the window turns on: its sections, those occupied, what the chosen route
// hangs on.

#include "signalling_build.hpp"
#include "track_object_common.hpp"

#include <openrts/diagram/draw.hpp>
#include <openrts/signalling/route_line.hpp>

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <vector>

namespace openrts::editor {

struct SignallingLayers {
    bool sections = false; // each in a colour of its own, its name by it
    bool occupied = true;  // of a station tried out: red
    bool route = true;     // the chosen route, its flank switches, the sections that are to be free for it
    friend bool operator==(const SignallingLayers&, const SignallingLayers&) = default;
};
// What is drawn of it now.
struct SignallingLook {
    SignallingLayers layers;
    const std::set<signalling::SectionId>* occupied = nullptr;
    signalling::RouteId route = signalling::RouteId::none;
    signalling::SectionId section = signalling::SectionId::none; // the chosen one
};

// Where a route lies on a diagram (`shapes`: signalling::console_shapes), a run for each piece of it in one line.
[[nodiscard]] std::vector<diagram::RouteState> route_bands(const signalling::Infrastructure& in, const std::map<std::uint32_t, std::vector<diagram::Point>>& shapes, signalling::RouteId route);

// The station's diagram in `room`: whole, or scrolled where it would be too small. `over`: drawn over it. What was clicked.
std::optional<diagram::Pick> draw_station_diagram(const char* id, const diagram::Layout& layout, const diagram::LiveState& live, ImVec2 room,
                                                  const std::function<void(ImDrawList*, const diagram::Geometry&)>& over = {});

class SignallingGround {
public:
    void build(const SignallingResult& result, signalling::StationId station);
    void clear();
    // Over the Edit panel's picture.
    void draw(ImDrawList* list, const objects_common::Picture& picture, const SignallingLook& look) const;
    // What is occupied, over the route set and all else.
    void draw_occupied(ImDrawList* list, const objects_common::Picture& picture, const std::set<signalling::SectionId>& occupied) const;
    // Over the diagram drawn.
    void draw_on(ImDrawList* list, const diagram::Geometry& geometry, const std::map<std::uint32_t, std::vector<diagram::Point>>& shapes, const SignallingLook& look) const;
    // The middle of a route, of a section, on the ground.
    [[nodiscard]] std::optional<glm::dvec3> place_of(signalling::RouteId route) const;
    [[nodiscard]] std::optional<glm::dvec3> place_of(signalling::SectionId section) const;
    [[nodiscard]] double length_of(signalling::RouteId route) const; // m

private:
    std::shared_ptr<const signalling::RouteLine> line_;
    signalling::StationId station_ = signalling::StationId::none;
    std::map<std::uint32_t, std::vector<glm::dvec3>> edges_;   // by the graph's edge, from its a to its b
    std::map<signalling::SectionId, std::uint8_t> colour_;     // the station's, no two beside one another alike
};

} // namespace openrts::editor
