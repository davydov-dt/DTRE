#pragma once

// Every pickup a route's world places, for whoever needs them all at once
// (the industries, docs/cargo.md, "Destinations"; the game's own loading
// takes them from the scene round the camera, viewer/src/cargo_view.cpp, by
// the same rules): a world Pickup by its own fields (MSTS), any other
// object by its model's ESD_Pickup_Object, the rates of its .openrts side
// file over it.

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/cargo.hpp>
#include <openrts/formats/route_world.hpp>

namespace openrts::assets {

struct RoutePickup {
    std::int32_t tile_x{}, tile_z{}; // its world file's tile
    std::uint32_t uid{};             // and UiD: with them it is told apart
    core::VirtualPath shape;         // its model; empty: not found
    formats::RoutePosition position;
    std::array<float, 4> rotation{0.0f, 0.0f, 0.0f, 1.0f}; // QDirection, as written
    std::array<float, 3> scale{1.0f, 1.0f, 1.0f};
    formats::PickupDescription description;

    // A point of its model's space (a PickupPoint) in the world, the way
    // the game draws the object (renderer::placement_transform). The tile
    // is the object's; the coordinates may run past its edge.
    [[nodiscard]] formats::RoutePosition place(const std::array<float, 3>& point) const;
};

// Gathers them tile by tile, so a walk over the route's world made for
// something else (the server's signals) finds the pickups on the way.
class PickupWalk {
public:
    // `vfs` must outlive it.
    PickupWalk(const core::Vfs& vfs, const core::VirtualPath& route);
    void add(const formats::WorldTile& tile);
    // What it found, by tile and UiD.
    [[nodiscard]] std::vector<RoutePickup> take();

private:
    struct Shape {
        core::VirtualPath path;
        std::optional<formats::PickupDescription> pickup;
    };
    const Shape& shape(const std::string& name);

    const core::Vfs& vfs_;
    std::string route_name_;
    std::map<std::string, Shape> shapes_; // by name, lower case
    std::vector<RoutePickup> found_;
};

// The whole route's (every world tile read: a second or two on a large one).
[[nodiscard]] std::vector<RoutePickup> route_pickups(const core::Vfs& vfs, const core::VirtualPath& route);

} // namespace openrts::assets
