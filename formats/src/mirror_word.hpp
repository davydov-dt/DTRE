// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// ORTSMirror ( "node" x y z not ): a mirror of a car said by hand
// (formats::CarMirror), read out of a file's searched text.

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <utility>

#include <openrts/formats/rolling_stock.hpp>

#include "rts_text.hpp"

namespace openrts::formats::detail {

inline constexpr std::string_view mirror_word = "ORTSMirror";

[[nodiscard]] inline std::optional<CarMirror> read_mirror(const std::string_view lower, const TextRange block) {
    CarMirror one;
    one.node = rts_token(lower, block.begin, block.end);
    if (one.node.empty()) return std::nullopt;
    std::array<float, 3> at{};
    std::size_t numbers = 0;
    for (auto next = rts_next(lower, block.begin, block.end); next < block.end; next = rts_next(lower, next, block.end)) {
        const auto word = rts_token(lower, next, block.end);
        if (word == "not") {
            one.mirror = false;
        } else if (numbers < at.size()) {
            const double value = rts_atof(word);
            at[numbers++] = std::isfinite(value) ? static_cast<float>(std::clamp(value, -1000.0, 1000.0)) : 0.0f;
        }
    }
    if (numbers == at.size()) one.at = at;
    return one;
}

} // namespace openrts::formats::detail
