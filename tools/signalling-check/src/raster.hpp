// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// ImGui's draw data rasterised in software: a picture of a diagram with no
// window and no GPU (openrts-signalling --png).

#include <openrts/diagram/draw.hpp>
#include <openrts/diagram/layout.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace openrts::tools {

struct Picture {
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgba;
};

// The layout drawn as the ДСП's console draws it (yscale 1.22, no block
// signals), fitted into width × height; view: a part of it (a park); state: what
// is told of it now (none: all free, the signals at red).
[[nodiscard]] Picture draw_layout(const diagram::Layout& layout, int width, int height, const std::optional<std::array<double, 4>>& view = {},
                                  const std::string& caption = {}, const diagram::LiveState& state = {});

} // namespace openrts::tools
