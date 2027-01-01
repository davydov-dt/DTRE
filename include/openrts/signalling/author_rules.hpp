// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The author's edits of routes and tracks and his bans (signalling_file.hpp, AuthorEdits), named there by what a person
// calls them, found on a line: AuthorRules, by the line's own numbers. An edit the map has changed under is not taken;
// what of it is so now goes among the problems, which the map editor asks him about (author.hpp) and a server writes down.

#include <openrts/signalling/signalling_file.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::signalling {

struct AuthorProblem {
    enum class Kind : std::uint8_t {
        route_gone,    // there is no such route
        route_changed, // openRTS derives another speed, another flank switch than the edit stood in for
        track_gone,
        track_changed, // ... coded, or not
        ban_gone,      // it names what is not on the line, or could never let go
    };
    Kind kind = Kind::route_gone;
    std::string name; // the edit's, as the file has it: "Титаровка:Н-3П", "Титаровка:3"; a ban's: its text
    std::string text; // what of it is so now
    std::int32_t ban = -1; // in AuthorEdits::bans
    StationId station = StationId::none;
    RouteId route = RouteId::none;
    SectionId section = SectionId::none;
    friend bool operator==(const AuthorProblem&, const AuthorProblem&) = default;
};
struct AuthorOnLine {
    AuthorRules rules;
    std::vector<AuthorProblem> problems;
};
// `side_tracks`: the file's own `coding.side_tracks`: what a track is coded by without an edit.
[[nodiscard]] AuthorOnLine author_rules(const AuthorEdits& edits, const Infrastructure& in, bool side_tracks = false);
// The stations whose switches the edits name: their diagrams give those their numbers.
[[nodiscard]] std::vector<std::string> stations_named(const AuthorEdits& edits);

// A route's own switches as they lie for it: "7+ 9-" (AuthorEdits::Route::way).
[[nodiscard]] std::string way_text(const Infrastructure& in, RouteId route);
// ... for an edit that names the route: empty where no other leads between its ends.
[[nodiscard]] std::string way_needed(const Infrastructure& in, RouteId route);
// By its name, and by its way where one is given: among the routes from the same signal, when the name's own is another now.
[[nodiscard]] RouteId named_route(const Infrastructure& in, std::string_view key, std::string_view way);
// The speed past a route's signal as its lights say it, km/h: two yellows, a shunting move. None: they set no limit.
[[nodiscard]] std::optional<int> derived_speed(const Infrastructure& in, RouteId route);
// Has what openRTS derives changed under an edit? Not where it is what the author set.
template <class T, class Edit> [[nodiscard]] bool changed_under(const std::optional<Edit>& edit, const T& now) {
    return edit && edit->was && *edit->was != now && edit->set != now;
}

} // namespace openrts::signalling
