// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <span>
#include <string>

#include <openrts/tape/report.hpp>

// The reports of the tapes handed in (docs/tape.md, "Handed in for
// decoding") drawn into the current ImGui window, the same in the server's
// window and in the driver's game.
namespace openrts::tape {

// A tape handed in, as the lists show it.
struct HandedTape {
    std::uint32_t id{};
    std::string driver;
    std::string when; // when it came, "30.12 14:02"
    std::uint32_t train_number{};
    const TapeReport* report = nullptr;
};

// The figures, the verdict and the findings: violations and remarks, with
// `all` the facts too. The table takes `height` (0: what is left).
void draw_report(const TapeReport& report, bool& all, float height = 0.0f);

// The tapes, the first of the span on top, and the chosen one's report
// under them. `chosen`: its id, 0 none.
void draw_handed_tapes(std::span<const HandedTape> tapes, std::uint32_t& chosen, bool& all);

} // namespace openrts::tape
