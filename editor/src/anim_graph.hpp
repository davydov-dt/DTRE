// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Animation graphs (docs/animation.md) in the graph window: the first kind
// it has (graph_kind.hpp). A model with bones is beside the graph: its
// clips and its bones are the names the properties may have, the graph is
// checked against it, and it plays the graph as it is edited.

#include "graph_kind.hpp"

namespace openrts::editor {

[[nodiscard]] GraphKind animation_graph_kind();

} // namespace openrts::editor
