// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The side mirrors of a car's model: which flat faces of it are their glass
// (docs/car-editor.md, "Side mirrors"). A content's shape has no word for them;
// what they are is found by the name of the part and by its form, the same
// for every train. What that gets wrong a car's companion says by hand
// (formats::CarMirror).

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/assets/model.hpp>
#include <openrts/formats/rolling_stock.hpp>

namespace openrts::assets {

// A mirror's glass. It moves with its node: the points are in the node's own
// space, the rest in the model's, at rest.
struct MirrorFace {
    std::int32_t node = -1; // Model::nodes, -1 the model itself
    std::string name;       // that node's
    std::vector<std::array<float, 3>> points; // triangles, three points each
    std::array<float, 3> centre{}, normal{};  // the way it looks, unit
    float area{};           // m2
    // The rest of its part (its housing and arm) is no bigger than a mirror
    // is: from inside the cab, where the car's outside is not drawn, the
    // node is drawn for it. False: the glass alone.
    bool own_node = true;
};

// A part called a mirror: "mirror", "zerkalo" and the like, in any letters'
// case, after whatever a tool put before it.
[[nodiscard]] bool mirror_name(std::string_view node);

// The mirrors of `model`'s nearest level: the flat pieces of the nodes called
// so (or of the nodes under them) of a mirror's size that look back along the
// car from its side, near its end, at a cab window's height; where two lie
// one over the other, the outer one. Whole halves of a body called a mirror
// for being mirrored are left out by their size. Then the marks: what a
// companion says is one, or is not.
[[nodiscard]] std::vector<MirrorFace> mirror_faces(const Model& model, std::span<const formats::CarMirror> marks = {});

// A mirror's node may hold more than its mirrors: the 2ЭС6's "cabzerk" has the
// outer wipers and the handrails as well, and from the cab, which has wipers of
// its own, both were seen (testers 2027-01-01). Of each node of `faces` drawn
// for its mirrors (MirrorFace::own_node) what does not hang together with a
// glass goes to a node of its own, the last ones of the model: it hangs on that
// node, still to it, and is called after it with `mirror_rest` at the end. The
// nodes' numbers stay as they were. Returns how many were made.
std::size_t part_mirrors(Model& model, std::span<const MirrorFace> faces);
inline constexpr std::string_view mirror_rest = "#rest";
// The node `node` was parted from (part_mirrors); -1: it is one of the shape's own.
[[nodiscard]] std::int32_t mirror_rest_of(const Model& model, std::int32_t node);

// The flat face of `node` nearest to `at` (the model's space, at rest), any
// size and way: what the car editor marks at a click. Empty points: none
// within half a metre.
[[nodiscard]] MirrorFace flat_face(const Model& model, std::int32_t node, const std::array<float, 3>& at);

} // namespace openrts::assets
