// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The terrain height under a point, as openRTS's terrain mesh has it, for the
// shapes RTS builds on the ground (transfers, forests): the route's MSTS
// tiles through assets::HeightField (its rule: each 2x2 block of samples
// fanned round its odd-odd centre, a cell's diagonal alternating in a
// checkerboard, so a transfer lies on what is drawn). Internal to
// openrts_renderer.

#include <utility>

#include <openrts/assets/height_field.hpp>
#include <openrts/core/vfs.hpp>

namespace openrts::renderer {

class TerrainHeights : public assets::HeightField {
public:
    TerrainHeights(const core::Vfs& vfs, core::VirtualPath tiles) : HeightField(msts_tiles(vfs, std::move(tiles))) {}
};

} // namespace openrts::renderer
