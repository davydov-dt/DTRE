// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A car's lamps behind their glass (openRTS). RTS draws a lamp's glow at its
// Position, after the car's glass and depth-tested against it (the light loop
// of 0x408574, docs/reverse/shape-rendering.md); the glass (BlendATexDiff)
// writes depth. Where the Position lies behind the lamp's own pane (the
// ЭП1М's headlight: 9 to 12 cm) the glow is seen only through the samples
// the glass leaves out, RTS's "4x MSAA +Alpha". Without MSAA (the TAA, DLSS)
// the glass wrote every pixel and the headlight went dark, its glow seen past
// the hood's edge alone (testers 2026-12-27). So the quad goes a centimetre
// in front of such a pane, as a signal's does (SignalView::lens_front).

#include <span>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

namespace openrts::renderer {

// A pane farther in front of the lamp than this is not the lamp's own, m.
inline constexpr float lamp_pane_reach = 0.15f;
// How far in front of its pane a lamp is drawn, m.
inline constexpr float lamp_pane_gap = 0.01f;

// How far forward (m, along its +Z, where it shines) a lamp's quad goes to be
// drawn in front of its pane; 0: no pane over its middle, it stays. `panes`:
// the shape's glass, three points a triangle, in the space `lamp` places the
// quad in; `half_size`: half the quad's side, m. A slanting pane is cleared
// over the whole quad, within the reach.
[[nodiscard]] float lamp_ahead_of_panes(std::span<const glm::vec3> panes, const glm::mat4& lamp, float half_size) noexcept;

} // namespace openrts::renderer
