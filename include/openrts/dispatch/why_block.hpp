// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// "Why does it show that" in a console's windows (signalling/explain.hpp): the conclusion in a line, and under it,
// opened by a click, every condition with its mark. The same in a signal's card and in the review of a case.

#include <openrts/dispatch/blocks.hpp>
#include <openrts/signalling/explain.hpp>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::dispatch {

struct WhyShown {
    bool open = false;                                           // the conditions are unfolded
    std::optional<signalling::ObjectRef> object;                 // the line whose object is marked on the diagram
    std::function<bool(const signalling::ObjectRef&)> can_show;  // the diagram has it; none: no line is clicked
};
// Its actions: why_toggle, and why_show with the object (why_object reads it back).
inline constexpr std::string_view why_toggle = "desk.why";
inline constexpr std::string_view why_show = "desk.show:";
inline constexpr std::string_view why_game_toggle = "desk.why.game";
// The conclusion with the conditions under it; `before` of it, `action`: what a click on it asks.
[[nodiscard]] Node why_node(const signalling::Explanation& explanation, const WhyShown& shown, const std::string& before, std::string action);
[[nodiscard]] std::vector<Block> why_blocks(const signalling::Explanation& explanation, const WhyShown& shown);
// ... and the same of a signal lit by its map's script: what is known of it.
[[nodiscard]] Block why_block(const signalling::GameExplanation& explanation, bool open);
[[nodiscard]] std::optional<signalling::ObjectRef> why_object(std::string_view action);

} // namespace openrts::dispatch
