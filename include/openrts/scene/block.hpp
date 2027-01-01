// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A block (docs/scene.md, "Blocks"): a solid of the editor's own, the place
// inside all its faces, so always convex. A cube, a plane, a wedge, a
// cylinder and a ball are blocks (docs/editor.md, "Figures"), and so is
// whatever the Block tool draws, cuts and joins ("Blocks"): one kind of data
// for all of them. Each face has a material of the project and says how the
// picture lies on it, in metres: a block made larger shows more of the
// picture, not a stretched one.
//
// A curved side is one round face, not its many flat ones: it stands for a
// ring of chords (a cylinder), or a net of them (a ball), lit as the curve
// is. So a cylinder's file is three lines whatever its number of sides, and
// it stays a cylinder through moves, sizes and cuts.
//
// The faces are the block; its corners and edges are worked out from them
// (block_geometry). The build makes ordinary models of the blocks
// (assets/block_model.hpp), the game knows nothing of them.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <openrts/scene/scene.hpp>

namespace openrts::scene {

struct Block;
struct BlockFace;
struct BlockRound;
void describe(reflect::Type<BlockFace>& type);
void describe(reflect::Type<BlockRound>& type);
void describe(reflect::Type<Block>& type);

// How a face looks: the material and how its picture lies.
struct BlockLook {
    AssetPath material;    // of Content ("Materials/brick.material.json5"); "": plain
    glm::dvec2 step{1.0};  // m: across and up, what one picture covers
    glm::dvec2 shift{0.0}; // m: the picture moved right and up over the face
    double turn = 0.0;     // degrees, counterclockwise as one looks at the face
    [[nodiscard]] bool same_look(const BlockLook& other) const;
};

// A flat one: the block is on the side its normal points away from,
// normal · p <= distance (the object's metres).
struct BlockFace : BlockLook {
    glm::dvec3 normal{0.0, 1.0, 0.0};
    double distance = 0.0;
    reflect::TypeInfo::Unknown unknown;
};

// A round one: a ball's, or a cylinder's along the axis whose radius is 0
// (it has no end there: flat faces close it).
struct BlockRound : BlockLook {
    glm::dvec3 centre{0.0};
    glm::dvec3 radius{0.5, 0.0, 0.5};
    std::uint32_t sides = 24; // round it; a ball has half as many up
    bool smooth = true;       // lit as the curve; false: each side flat
    reflect::TypeInfo::Unknown unknown;
};

struct BlockShape {
    std::vector<BlockFace> faces;
    std::vector<BlockRound> rounds;
    // The place the pictures are measured from, so that they stay where they
    // are when the block's origin moves, and run on from one block to the
    // next of the same grid.
    glm::dvec3 anchor{0.0};
};
struct Block final : ComponentOf<Block>, BlockShape {};

inline constexpr std::uint32_t least_round_sides = 3;
inline constexpr std::uint32_t most_cylinder_sides = 64;
inline constexpr std::uint32_t most_ball_sides = 48;
inline constexpr double least_block_size = 0.001; // m
inline constexpr double most_block_size = 1000.0; // m
inline constexpr std::size_t most_block_faces = 128;

// The faces by one number: the flat ones, then the round ones.
[[nodiscard]] inline std::size_t face_count(const BlockShape& block) noexcept { return block.faces.size() + block.rounds.size(); }
[[nodiscard]] BlockLook* face_look(BlockShape& block, std::size_t face) noexcept;
[[nodiscard]] const BlockLook* face_look(const BlockShape& block, std::size_t face) noexcept;
[[nodiscard]] bool face_is_round(const BlockShape& block, std::size_t face) noexcept;
[[nodiscard]] inline bool is_ball(const BlockRound& round) noexcept { return round.radius.x > 0.0 && round.radius.y > 0.0 && round.radius.z > 0.0; }

// Its corners, edges and faces.
struct BlockGeometry {
    struct Face {
        std::uint32_t face = 0;           // the block's
        bool round = false;
        std::uint32_t side = 0, ring = 0; // which chord of a round one
        glm::dvec3 normal{0.0};           // out of the block
        double distance = 0.0;
        std::vector<std::uint32_t> corners; // of `points`, in their order round it (cross(b - a, c - a) along the normal)
    };
    struct Edge {
        std::uint32_t a = 0, b = 0;        // of `points`
        std::uint32_t left = 0, right = 0; // of `faces`
    };
    std::vector<glm::dvec3> points;
    std::vector<Face> faces; // those there is something of
    std::vector<Edge> edges;
    glm::dvec3 low{0.0}, high{0.0};
    bool open = false; // it has no end somewhere
    [[nodiscard]] bool ok() const noexcept { return !open && faces.size() >= 4; }
    [[nodiscard]] glm::dvec3 size() const noexcept { return high - low; }
    // Whether anything is left of the block's face.
    [[nodiscard]] bool has(std::size_t face) const noexcept;
};
[[nodiscard]] BlockGeometry block_geometry(const BlockShape& block);

// The picture's place at a point of a face: across and down, in pictures
// (as a model's uv). `part`: the block_geometry face it is on.
[[nodiscard]] glm::dvec2 block_uv(const BlockShape& block, const BlockGeometry::Face& part, const glm::dvec3& point);
// The light's normal there: a smooth round face's own.
[[nodiscard]] glm::dvec3 block_normal(const BlockShape& block, const BlockGeometry::Face& part, const glm::dvec3& point);
// Right and up on a flat face as one looks at it (its picture's, not turned).
void face_axes(const glm::dvec3& normal, glm::dvec3& right, glm::dvec3& up);
// What a face takes of its picture, right and up (m), from the block's
// anchor: its low and its high corner, the picture not turned.
[[nodiscard]] std::optional<std::pair<glm::dvec2, glm::dvec2>> face_extent(const BlockShape& block, const BlockGeometry& geometry, std::size_t face);
// Its picture laid once (`times` along each way) over the whole face: the
// step and the shift.
bool fit_face(BlockShape& block, const BlockGeometry& geometry, std::size_t face, const glm::dvec2& times = {1.0, 1.0});

// The figures: the middle of the bottom at the origin, the sizes in metres;
// every face plain, the pictures from the low corner.
[[nodiscard]] BlockShape box_block(const glm::dvec3& size);
// Slopes up towards +z: its back wall at +z.
[[nodiscard]] BlockShape wedge_block(const glm::dvec3& size);
[[nodiscard]] BlockShape cylinder_block(const glm::dvec3& size, std::uint32_t sides = 24);
[[nodiscard]] BlockShape ball_block(const glm::dvec3& size, std::uint32_t sides = 24);
inline constexpr double plane_thickness = 0.02; // m
enum class Figure : std::uint8_t { box, plane, wedge, cylinder, ball };
[[nodiscard]] BlockShape figure_block(Figure figure, const glm::dvec3& size, std::uint32_t sides = 24);
// Which of them a block is by its faces, whatever it was made as.
[[nodiscard]] std::optional<Figure> figure_of(const BlockShape& block);
// One look for every face.
void set_look(BlockShape& block, const BlockLook& look);

// Why a change may not be: the block stays as it was.
enum class BlockRefusal : std::uint8_t {
    none,
    gone,   // nothing would be left of the block, or of the face held
    hollow, // it would bend inwards
    round,  // a round face has no corners to move: its sides made flat first
    many,   // more faces than a block may have
    size,   // smaller or larger than a block may be
};

// The block moved in its object's space (its origin put elsewhere).
void move_block(BlockShape& block, const glm::dvec3& by);
// Every size times `factor` from `about`; the pictures keep their metres,
// measured from the anchor as it is, or moved with the rest.
void scale_block(BlockShape& block, const glm::dvec3& about, const glm::dvec3& factor, bool with_anchor);
// Its size made `size`, from the middle of its bottom.
[[nodiscard]] BlockRefusal resize_block(BlockShape& block, const glm::dvec3& size);
// The faces there is nothing of taken out.
void prune_block(BlockShape& block);

// A face moved out (in: less than 0) along its normal; a round one: its
// radius made larger by that.
[[nodiscard]] BlockRefusal move_face(BlockShape& block, std::size_t face, double by);
// Corners moved (each of block_geometry's points, where it is now): the
// faces round them follow, bent ones become several. Refused when a corner
// would end up inside. Flat faces only.
[[nodiscard]] BlockRefusal move_corners(BlockShape& block, const BlockGeometry& geometry, std::span<const glm::dvec3> points);
// The round faces made their flat sides, looking the same.
[[nodiscard]] BlockRefusal flatten_rounds(BlockShape& block);
// What is on the inner side of a plane (normal · p <= distance), the new
// face looking as `look`.
[[nodiscard]] std::optional<BlockShape> cut_block(const BlockShape& block, const glm::dvec3& normal, double distance, const BlockLook& look);
// A new block on a flat face, as high as `height`, its sides straight up.
[[nodiscard]] std::optional<BlockShape> extrude_face(const BlockShape& block, const BlockGeometry& geometry, std::size_t face, double height);
// The walls of the block made hollow, `thickness` thick, inside its faces;
// no wall at the faces of `open`. Empty: nothing would be hollow.
[[nodiscard]] std::vector<BlockShape> hollow_block(const BlockShape& block, double thickness, std::span<const std::size_t> open = {});

// Where a ray (its direction of any length) meets the block.
struct BlockHit {
    std::uint32_t part = 0; // of BlockGeometry::faces
    double at = 0.0;        // along the ray, in its directions
};
[[nodiscard]] std::optional<BlockHit> ray_block(const BlockGeometry& geometry, const glm::dvec3& from, const glm::dvec3& direction);

} // namespace openrts::scene
