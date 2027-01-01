// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The marks a dispatcher puts on the train graph (ГИД; session.hpp,
// GraphMark): what the server takes from a console and what it refuses, and
// the texts both of them say about a mark (docs/native-signalling-
// implementation.md, "Possessions, warnings and marks by hand").
//
// Who may:
//   text        any ДСП or ДНЦ of the line; taken off by its author or by a
//               ДНЦ of that part of the line;
//   possession  a ДНЦ: at a station of his sections, on a stretch one end of
//   warning     which is his (as his consents on a stretch); the same ДНЦ ends
//               them before their time and takes them off;
//   hand        the ДСП of that station or its ДНЦ, only where the automatic
//               mark did not come: a train's arrival, departure or passing is
//               marked once a visit. Put again, the last stands; an automatic
//               one that comes after all takes its place.
// An administrator and the server may everything. Each of the last three goes
// into the journal: put, changed, ended, taken off.

#include <openrts/signalling/session.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace openrts::signalling {

// Marks of a dispatcher's that stand on the graph at once, of each kind.
inline constexpr std::size_t graph_marks_limit = 500;
// A warning's speeds, km/h.
inline constexpr std::uint32_t warning_speed_least = 5;
inline constexpr std::uint32_t warning_speed_most = 200;

// A place along the line as a dispatcher names it: the kilometre and its
// picket (100 m). Kilometre 1 is the line's first one, its pickets are 1 to
// 10. Counted along the line (Station::at_mm), not read from its posts.
struct KmPk {
    std::int64_t km = 1;
    int pk = 1;
    friend bool operator==(const KmPk&, const KmPk&) = default;
};
[[nodiscard]] KmPk km_pk(std::int64_t at_mm) noexcept;
[[nodiscard]] std::int64_t km_pk_begin(KmPk place) noexcept; // where the picket begins, mm along the line
[[nodiscard]] std::int64_t km_pk_end(KmPk place) noexcept;
// "12 км 3 пк".
[[nodiscard]] std::string km_pk_text(KmPk place);
// A warning's place: "12 км 3 пк – 13 км 1 пк", one picket by itself.
[[nodiscard]] std::string warning_span_text(const GraphMark& mark);
// What a warning may name on that place (a stretch's track or a station).
[[nodiscard]] std::pair<std::int64_t, std::int64_t> place_span(const Infrastructure& infra, const ObjectRef& where, StationId station);

// The place of a possession or of a warning: "Берёзово — Липовая, II путь",
// "Берёзово, пути 3, 5"; of any other mark: its station and track.
[[nodiscard]] std::string mark_place(const GraphMark& mark, const Infrastructure& infra);
// "ДСП Берёзово (Иван)", "ДНЦ (Пётр)", "сервер".
[[nodiscard]] std::string mark_author(const GraphMark& mark, const Infrastructure& infra);
// "прибытие", "отправление", "проследование".
[[nodiscard]] const char* event_name(GraphEvent::Kind kind);
// A possession or a warning whose time is over.
[[nodiscard]] inline bool mark_over(const GraphMark& mark, const Tick now) noexcept { return mark.until != 0 && mark.until <= now; }

// May this seat put such a mark there, end it, take it off? (`station`: a
// ДСП's own.) The console asks it for its buttons, the server for its answer.
[[nodiscard]] bool may_put(const GraphMark& mark, const Infrastructure& infra, const Actor& who, StationId station);
[[nodiscard]] bool may_take(const GraphMark& mark, const Infrastructure& infra, const Actor& who, StationId station);

// The graph as the server has it, for the answers below.
struct GraphBook {
    const Infrastructure& infra;
    const State& state;
    const std::vector<GraphMark>& marks;   // those that stand
    const std::vector<GraphEvent>& events; // what the trains did, in order
    std::int64_t start_s = 0;
};
struct MarkAnswer {
    std::string refused;               // why not (empty: done)
    std::vector<GraphMark> written;    // as they are now: a new one has no id yet
    std::vector<JournalEntry> journal; // their ticks are the caller's
};
// A console's ask: a new mark (id 0), one ended now (its id), one taken off (its id, `removed`).
[[nodiscard]] MarkAnswer ask_mark(const GraphBook& book, const GraphMark& ask, const Actor& from, const std::string& author, StationId station);
// After the automatic events of a tick (in `book` already): the marks by hand they take the place of.
[[nodiscard]] MarkAnswer automatic_came(const GraphBook& book, const std::vector<GraphEvent>& came);

// The warnings that lie on a train's way (the indices of `marks`, in the
// order it comes to them): those of the stretch it is on, on its track, that
// its tail has not run over yet; then, station by station the way it runs,
// those of the stations and of each stretch's tracks that run its way now. As
// far as `last` (its plan's end; none: the line's). A station's warning on
// tracks of its own counts until the train stands on another of its tracks.
[[nodiscard]] std::vector<std::size_t> warnings_ahead(const Infrastructure& infra, const State& state, const TrainMark& train, const std::vector<GraphMark>& marks,
                                                      StationId last = StationId::none);

// What the trains did with the marks by hand among it, each in its train's
// order (GraphEvent::hand: the mark's id). A mark later than its train's
// "left the line" says the train was only lost there: that event goes.
[[nodiscard]] std::vector<GraphEvent> with_hand_marks(const std::vector<GraphEvent>& events, const std::vector<GraphMark>& marks);

} // namespace openrts::signalling
