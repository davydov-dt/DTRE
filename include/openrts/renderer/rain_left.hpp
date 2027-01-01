// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What the rain leaves on the ground (openRTS's own; the wet surfaces,
// wet_places.hpp): a function of the rain gone by, so whoever knows the
// weather's clock has the same.

#include <algorithm>

namespace openrts::renderer {

struct RainLeft {
    float wet = 0.0f;     // the surfaces' film, 0..1
    float puddles = 0.0f; // how full the puddles stand, 0..1
};
// So far back must one look for what is left now (s).
inline constexpr double rain_left_reach = 4.0 * 3600.0;
// The same after `seconds` more of rain (0 none .. 1 heavy): wet through
// within three minutes of a heavy rain, some ten of a drizzle, dry two hours
// after it; the puddles fill in twelve minutes and stand for four hours.
[[nodiscard]] inline RainLeft after_rain(RainLeft before, const float rain, const float seconds) noexcept {
    const float falls = std::clamp(rain, 0.0f, 1.0f);
    if (falls > 0.0f) {
        before.wet += (0.3f + 0.7f * falls) * seconds / 180.0f;
        before.puddles += falls * seconds / 720.0f;
    } else {
        before.wet -= seconds / 7200.0f;
        before.puddles -= seconds / static_cast<float>(rain_left_reach);
    }
    before.wet = std::clamp(before.wet, 0.0f, 1.0f);
    before.puddles = std::clamp(before.puddles, 0.0f, 1.0f);
    return before;
}

} // namespace openrts::renderer
