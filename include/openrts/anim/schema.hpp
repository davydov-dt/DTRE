// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The kinds of nodes and links of an animation graph (docs/animation.md)
// as a graph's schema: an editor's lists and forms, and the checks of a
// file, come from it.

#include <openrts/graph/schema.hpp>

namespace openrts::anim {

inline constexpr std::string_view graph_kind = "animation";
// A model's graph lies beside it: MAN.glb, MAN.animgraph.json5.
inline constexpr std::string_view graph_extension = ".animgraph.json5";

[[nodiscard]] const graph::Schema& graph_schema();

} // namespace openrts::anim
