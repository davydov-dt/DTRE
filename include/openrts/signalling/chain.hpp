// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Compound train routes (docs/native-signalling-implementation.md, "Compound
// routes"): from a signal to an end past the first train signal, by routes of
// the table one after another. Each ends where the next one's signal stands.
// The interlocking picks the way here and the consoles light the far ends.

#include <openrts/signalling/infrastructure.hpp>

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace openrts::signalling {

// The most routes one after another in a compound one.
inline constexpr std::size_t chain_limit = 8;

// The routes of one compound route, in the train's order.
using RouteChain = std::vector<RouteId>;

// The ways from `start` to an end (a signal or a section, the other none) by
// two routes or more, the best first: the fewest switches on the minus, then
// the shortest. Not more than `most` of them; `usable`: only by the routes it
// says yes to; `through`: only over all these variant buttons (variants.hpp),
// each on any of the routes.
[[nodiscard]] std::vector<RouteChain> find_chains(const Infrastructure& infra, SignalId start, SignalId end_signal, SectionId end_section,
                                                  std::size_t most = 64, const std::function<bool(RouteId)>& usable = {},
                                                  std::span<const VariantId> through = {});

// Is it such a way to that end: train routes of one station, each from the
// signal the one before ends at, and they can stand together?
[[nodiscard]] bool is_chain(const Infrastructure& infra, std::span<const RouteId> chain, SignalId start, SignalId end_signal, SectionId end_section);

// The last routes of all such ways from a signal: their ends are the far ends. `through`: as above.
[[nodiscard]] std::vector<RouteId> far_routes(const Infrastructure& infra, SignalId start, std::span<const VariantId> through = {});

// The variant buttons with which such a way from the signal is another one: over them and the ones
// pressed there is a way set together (variants_ahead, past the first signal).
[[nodiscard]] std::vector<VariantId> far_variants(const Infrastructure& infra, SignalId start, std::span<const VariantId> pressed);

// "Н → 3П via НМ1"; of one route: its own name.
[[nodiscard]] std::string chain_name(const Infrastructure& infra, std::span<const RouteId> chain);

} // namespace openrts::signalling
