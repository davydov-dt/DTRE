// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Variant routes (вариантные маршруты; docs/native-signalling-implementation.md,
// "Variant routes"): the route table keeps up to three ways between the same
// two ends (routes.hpp), the best of them the main one. A dispatcher takes
// another one by its variant button, «В4»: a point on a piece of track that
// way runs over and a better one does not. He picks the start, the button (or
// several), the end.
//
// The buttons follow from the table alone: Infrastructure::finish() places
// them after the hash. A server and its consoles build the same table (the
// hash says so), so the same buttons under the same names; nothing of them is
// sent, written or hashed.

#include <openrts/signalling/commands.hpp>
#include <openrts/signalling/infrastructure.hpp>

#include <span>
#include <string>
#include <vector>

namespace openrts::signalling {

// Every station's buttons (Infrastructure::variants), each route's own
// (Route::buttons, Route::via) and the names of the ways that need one:
// "Н → 3П через В2". As few buttons as tell every way from the better ones
// between its ends: where one point does for several pairs of ends, it is one.
void place_variants(Infrastructure& infra);

// Two ways between the same two ends?
[[nodiscard]] bool same_ends(const Infrastructure& infra, const Route& a, const Route& b);
// A route's end as a command names it (Route::ends_at): the signal facing the train there, else the track
// it leads onto, else what lies past it.
[[nodiscard]] RouteEnd end_of(const Route& route);
// The other ways between a route's ends, the main one first.
[[nodiscard]] std::vector<RouteId> other_ways(const Infrastructure& infra, RouteId route);

// Does the route run over every button pressed? (Their order on a route is the train's, whichever way
// they were pressed.)
[[nodiscard]] bool runs_over(const Route& route, std::span<const VariantId> pressed);

// The route a dispatcher means by a start, the buttons pressed and an end (Infrastructure::find_route):
// the best of the ways over all of them. Null: there is none.
[[nodiscard]] const Route* find_route(const Infrastructure& infra, SignalId start, std::span<const VariantId> pressed, SignalId end_signal,
                                      SectionId end_section, RouteKind kind);

// The buttons that give another way after this start and those pressed, to an end where one is given:
// what a console lights. One that only the way taken anyway runs over is not among them.
[[nodiscard]] std::vector<VariantId> variants_ahead(const Infrastructure& infra, SignalId start, RouteKind kind,
                                                    std::span<const VariantId> pressed, SignalId end_signal = SignalId::none,
                                                    SectionId end_section = SectionId::none);

// "В2, В5".
[[nodiscard]] std::string variant_names(const Infrastructure& infra, std::span<const VariantId> buttons);
// A route's name without its buttons: "Н → 3П".
[[nodiscard]] std::string plain_name(const Infrastructure& infra, const Route& route);
// The name the route search gave it: place_variants() names a way anew from it.
[[nodiscard]] std::string found_name(const Infrastructure& infra, const Route& route);

} // namespace openrts::signalling
