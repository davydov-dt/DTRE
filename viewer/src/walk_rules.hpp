// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// RTS's rules for the engineer on foot outside a cab (rts1.exe, static
// analysis; docs/reverse/walking.md): a passage along a trajectory
// (0x4352B0 sets it up, 0x435654 runs it each frame), a step on a car's
// outside (0x434444, mode 6) and a step among the world's objects' boxes
// on the ground (0x4322F0, mode 1). Coordinates are as the files write them
// (RTS keeps X negated in its own frame; the rules are the same).

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/shape_description.hpp>

namespace openrts::viewer {

// A passage: from where he stands to the trajectory's point nearest him,
// then point by point to its end (or its start, `reverse`), at the speed of
// the kind of the point he goes to (RTS 0x435654):
//   0 (and any other) the pace; 1 the pace, slowing in the last 0.3 of the
//   stretch; 2 speeding up in its first 0.4 and slowing in its last 0.3;
//   3 speeding up only; 4 "a jerk" (0.4 the pace, a burst at 0.75..0.9);
//   5 at once; 6 by the horizontal distance, at least twice the pace.
class Passage {
public:
    // `feet` and `points` in the frame he moves in.
    void start(std::vector<formats::TrajectoryPoint> points, const glm::vec3& feet, bool reverse);
    // Moves `feet` (his feet, not his eye) on; false once it has ended: then
    // his height is the last point's.
    bool step(glm::vec3& feet, float elapsed, float pace);
    [[nodiscard]] bool active() const noexcept { return active_; }
    [[nodiscard]] bool reverse() const noexcept { return reverse_; }
    void stop() noexcept { active_ = false; }
    // The frame's origin moved (scene passages: the climb onto a box).
    void shift(const glm::vec3& delta) noexcept;

private:
    std::vector<formats::TrajectoryPoint> points_;
    glm::vec3 start_{};
    int index_ = 0;
    bool reverse_ = false;
    bool active_ = false;
    float longest_ = 0.0f; // the stretch's length (RTS +504: the most it has been)
    float speed_ = -1.0f;  // m/s; < 0: not set yet (the pace)
};

// Where the engineer can step on a car's outside (RTS 0x434444): the place
// he steps to tested against the car's ESD_Exterior_Details, in its frame.
struct OutsideFooting {
    enum class Kind : std::uint8_t { none, plane, ledge, door };
    Kind kind = Kind::none;
    std::size_t index{};
    glm::vec3 at{}; // where he stands: at the plane's height, on the ledge, or (a door's plane) as he was
};
// `door_open`: an ExteriorDoor's state. A plane holds a point inside it
// (its corners sorted, 0x45B750) that is not more than 0.05 m under it: the
// first such plane, its height from y2 at the low Z by (y2 - y1) per its
// length along Z (RTS's own formula; every plane in the 2026-11 build is
// flat). Else a ledge's segment within 0.3 m (the last such); else an open
// door's InteriorPlane, as a plane.
[[nodiscard]] OutsideFooting outside_footing(const formats::ExteriorDetails& details,
                                             const std::function<bool(std::size_t)>& door_open, const glm::vec3& at);

// A world object's boxes, placed (its shape's frame -> the scene).
struct PlacedBoxes {
    const std::vector<formats::WalkBox>* boxes = nullptr;
    glm::mat4 transform{1.0f};
    glm::mat4 inverse{1.0f};
};
// What a step on the ground does among the objects' boxes (RTS 0x4322F0,
// mode 1; within 0.3 m of a box):
// - where his head would be inside a box, `to` is pushed out of it across
//   its nearer side (a wall, a roof);
// - feet on its top (within 0.3 m above it): he stands on it;
// - a top less than 0.4 Height above his feet: he steps onto it; from 0.4
//   to 0.9 Height: he climbs it, `climb` the three points of RTS's path
//   (half way up and up where he stands, then over to the place, scene
//   frame); higher, a wall: `to` pushed out across the side nearer his feet.
struct BoxStep {
    glm::vec3 to{};
    bool on_box = false;                          // to.y the top he stands on
    std::optional<std::vector<formats::TrajectoryPoint>> climb;
};
[[nodiscard]] BoxStep step_among_boxes(const std::vector<PlacedBoxes>& objects, const glm::vec3& from, const glm::vec3& to,
                                       float height);

// A box's eight corners in its shape's space, turned and moved as the step
// among the boxes takes it (the bounds shown by Ctrl+Num*,
// object_bounds.hpp): corner k has the high X when k & 1, the high Y when
// k & 2, the high Z when k & 4.
[[nodiscard]] std::array<glm::vec3, 8> box_corners(const formats::WalkBox& box);

// The way out through a cab's outer door (Connects to EXTERIOR) when he
// walks out of an open one (openRTS's, Engineer; RTS steps off a door's
// plane only to a place outside every InteriorArea, 0x4322F0). Without
// InteriorAreas: across the car's side when the door's point (its
// InteriorPlane's middle, else its Position) is 0.3 m off the middle, else
// along the car (`out` only). With them: the side (+-X, +-Z) where the
// doorway's floor (its plane, else the point) leaves the rooms soonest from
// its edge on that side, the along-or-across one when it is as near; the
// M62's DOOR_D, its floor written across the whole vestibule (X -1.366 ..
// 1.508), was taken for an end door and let him out into cab 2's nose,
// under the cab (testers 2026-12-13).
struct DoorwayOut {
    glm::vec3 out{0.0f, 0.0f, 1.0f}; // unit, along X or Z (cab frame)
    float edge_exit = 0.0f;          // from the floor's edge on that side to outside every room (0: past it)
    float exit = 0.0f;               // from the door's point the same way
    // The doorway reaches the rooms' outside: its edge at most
    // doorway_reach inside them (in the 2026-12 build 959 of 967 such doors
    // under 0.3 m, salons' to 0.13); a door further in leads to another
    // room whatever its Connects says (the M62's DOOR_C5 0.68 m, DOOR_C10
    // 1.25 m: the vestibules' doors to the engine room, MACHINE EXTERIOR):
    // nobody walks out through it, as in RTS.
    bool way_out = true;
};
inline constexpr float doorway_reach = 0.5f; // m
[[nodiscard]] DoorwayOut doorway_out(const std::vector<formats::CabArea>& areas, const formats::CabDoor& door);

// Whether a primitive of a world object (one walked by its surfaces: no
// ESD_Complex / ESD_Bounding_Box boxes) is no wall nor floor to walk on: a
// cut-out or blended one (BlendATex, BlendATexDiff) whose texture keeps less
// than formats::cut_out_lit_as_solid of its own triangles
// (formats::kept_inside, at RTS's cut-off: 0.3 alpha-tested, 0.9 blended).
// Trees' and bushes' crossed cards, grass, lattices and nets keep 0.05 to
// 0.68, glass nearly none: before, their invisible parts stopped him "almost
// everywhere" (testers 2026-12-13: stuck by a birch's cards and its grass on
// Uspensk). Opaque shaders (Tex, TexDiff), and a BlendATexDiff over a texture
// it keeps (houses, platforms and footbridges are often exported so: 0.85 to
// 1), stay surfaces. `uvs`: 6 a triangle (u, v of each corner); `rgba`:
// width x height texels of 4 bytes (level 0).
[[nodiscard]] bool see_through_for_walking(std::string_view shader, bool alpha_test, std::span<const float> uvs,
                                           std::uint32_t width, std::uint32_t height, std::span<const std::uint8_t> rgba);

} // namespace openrts::viewer
