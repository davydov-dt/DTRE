// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Thin wires without ripple (openRTS's own; docs/experimental-effects.md,
// "Thin wires"). A contact wire, a dropper, a power line or a railing's bar
// is thinner than a pixel a few tens of metres off: each pixel's samples hit
// it or miss it, and the TAA's or DLSS's jitter moves which do, so it
// ripples, crawls and breaks into dashes, which the frames' history cannot
// hold (testers 2026-12-20).
//
// Here such parts are found when a model is made: long thin prisms and strips
// (a triangle with one short edge and two long ones, a "sliver"), each
// cross-section a ring of points about the wire's axis. Each of their
// vertices keeps its way out from the axis and the ring's radius. The model
// shader pushes the ring out to at least a pixel's width at its distance and
// blends it by the real width's share of the drawn one (its own pipelines,
// after the opaque models and the sky; ModelRenderer::set_thin_wires), so a
// far wire is a faint, whole line, as light as it is thin. The share by the
// samples kept (alpha to coverage) came in quarters at MSAA 4x and as noise
// without MSAA, the screen's: with the view moving it flickered more than
// the wires as they were.
//
// Where it is kept: in the vertices' two colours, which the draws of a model
// with wires read for nothing else (their light material is none of
// HalfBright, vertex colour and FullBright, the only ones that read them);
// the draw says so by bit 16 of its layer_data's w (thin_wire_draw_bit).

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <openrts/assets/model.hpp>

namespace openrts::renderer {

// A draw whose vertices' colours carry the wires (Draw::layer_data.w).
inline constexpr std::uint32_t thin_wire_draw_bit = 1u << 16;

// What counts as a wire (metres in the shape's space).
struct ThinWireLimits {
    float widest = 0.12f;       // a sliver's short edge at most (a ring's width across)
    float longest_ratio = 8.0f; // its other edges at least this many times the short one
    float least_length = 0.25f; // and at least this long
    float radius = 0.05f;       // a ring's radius at most (a rail's head and foot, a railing's bar)
    std::size_t ring_points = 16; // a ring's points at most
};

struct ThinWires {
    // By the model's draw: 1 its vertices' colours carry the wires.
    std::vector<std::uint8_t> draws;
    // By vertex (empty without wires): its colours replaced (a vertex of a
    // draw with wires), and the colours: colour1 the way out from the axis'
    // x, y; colour2 its z and the ring's radius (half floats, low first;
    // radius 0: not on a wire).
    std::vector<std::uint8_t> replaced;
    std::vector<std::array<std::uint32_t, 2>> colours;
    std::size_t wire_vertices = 0; // vertices on a wire
    std::size_t rings = 0;         // cross-sections found
    [[nodiscard]] bool any() const noexcept { return wire_vertices > 0; }
};

// The model's thin wires: per distance level and node (a draw's vertices in
// its node's space), the points merged by place.
[[nodiscard]] ThinWires find_thin_wires(const assets::Model& model, const ThinWireLimits& limits = {});

// A vertex's colours for its way out from the axis and its ring's radius, and
// back (the shaders' unpack2x16float).
[[nodiscard]] std::array<std::uint32_t, 2> pack_thin_wire(const std::array<float, 3>& out, float radius) noexcept;
[[nodiscard]] std::array<float, 4> unpack_thin_wire(const std::array<std::uint32_t, 2>& colours) noexcept;

// The half width a wire is drawn at least, per metre of its depth from the
// eye: `pixels` wide on a frame `height` pixels high with the projection's
// [1][1] (1 / tan of half the vertical field of view). 0 off.
[[nodiscard]] float thin_wire_half_width(float projection_y, float height, float pixels = 1.0f) noexcept;

} // namespace openrts::renderer
