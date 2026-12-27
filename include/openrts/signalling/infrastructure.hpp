#pragma once

// The interlocking's infrastructure (docs/native-signalling-implementation.md,
// "The infrastructure"): the track as a graph, its sections, switches,
// signals and routes, stations and stretches. Immutable after it is built.
//
// It is built from station plans (plan.hpp): the made-up line Сосновка —
// Берёзово — Липовая — Кедровая of the plan's screens, for the simulator and
// the tests; or from a route's track database and its derived stations
// (route_infrastructure.hpp). Both fill the same structures, and one function
// finds the routes of either (routes.hpp).
//
// The model runs on a fixed tick (ticks_per_second) and on whole numbers
// (millimetres, ticks): the same commands on the same state give the same
// state bit for bit, on any machine.

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::signalling {

inline constexpr int ticks_per_second = 10; // 0.1 s of game time
using Tick = std::uint64_t;

enum class SectionId : std::uint32_t { none = 0xFFFFFFFFu };
enum class SwitchId : std::uint32_t { none = 0xFFFFFFFFu };
enum class SignalId : std::uint32_t { none = 0xFFFFFFFFu };
enum class RouteId : std::uint32_t { none = 0xFFFFFFFFu };
enum class VariantId : std::uint32_t { none = 0xFFFFFFFFu };
enum class StationId : std::uint16_t { none = 0xFFFFu };
enum class StretchId : std::uint16_t { none = 0xFFFFu };
enum class TrainId : std::uint64_t { none = 0 };
inline constexpr std::uint32_t no_edge = 0xFFFFFFFFu;

template <class Id> [[nodiscard]] constexpr std::size_t ix(Id id) noexcept {
    return static_cast<std::size_t>(id);
}

// A point of the track graph: a joint, a switch's point, a track's end.
// The odd direction (+1: the trains of odd numbers, left to right on the
// diagrams) leaves it by `odd` edges, the even one by `even` edges; two on a
// side: a switch facing that way.
struct Node {
    StationId station = StationId::none; // whose diagram it is on
    double x = 0.0;                      // there, in the diagram's grid
    double y = 0.0;
    std::int64_t at_mm = 0; // along the line (for the train graph)
    std::uint32_t odd[2] = {no_edge, no_edge};
    std::uint32_t even[2] = {no_edge, no_edge};
    SwitchId sw = SwitchId::none;
};

// A piece of track between two nodes, a → b in the odd direction.
struct Edge {
    std::uint32_t a = 0;
    std::uint32_t b = 0;
    std::int32_t length_mm = 0;
    SectionId section = SectionId::none;
};

enum class SectionKind : std::uint8_t { track, switch_area, block };

struct Section {
    std::string key;  // "Берёзово:9СП": what files and commands name
    std::string name; // "9СП"
    SectionKind kind = SectionKind::track;
    std::vector<std::uint32_t> edges;
    std::vector<SwitchId> switches;
    StationId station = StationId::none; // whose console shows it
    StretchId stretch = StretchId::none;
    std::uint8_t stretch_track = 0;
    std::string track; // a station track's number ("I", "3"), empty otherwise
    // Other keys it answers to: a stretch's block next to two stations is on both their diagrams,
    // under each one's name for it.
    std::vector<std::string> also;
};

struct Switch {
    std::string key;
    std::string number;
    std::uint32_t node = 0;
    std::uint32_t stem = no_edge;
    std::uint32_t plus = no_edge;
    std::uint32_t minus = no_edge;
    SectionId section = SectionId::none;
    SwitchId pair = SwitchId::none; // the other switch of its crossover: thrown together
    StationId station = StationId::none;
};

enum class SignalKind : std::uint8_t { entry, exit, block, shunt, route };

struct Signal {
    std::string key;
    std::string name;
    std::uint32_t node = 0;
    std::int8_t dir = +1; // the way its trains run
    SignalKind kind = SignalKind::exit;
    bool wrong_track = false; // an entry from the wrong track (НД, ЧД)
    bool als_only = false;    // no mast: a block's border for trains running by the cab signal
    std::string lenses;
    StationId station = StationId::none;
    StretchId stretch = StretchId::none;
    std::uint8_t stretch_track = 0;
    SectionId ahead = SectionId::none;  // the first section past it
    SectionId behind = SectionId::none; // the section before it
    std::vector<SectionId> approach;    // before it, the nearest first
    SignalId next = SignalId::none;     // a block signal's: the next train signal the same way
};

enum class RouteKind : std::uint8_t { train, shunting };
enum class RouteClass : std::uint8_t { reception, departure, shunting };

struct SwitchSetting {
    SwitchId sw = SwitchId::none;
    bool minus = false;
    bool flank = false; // not on the path: the crossover's other switch, kept away
};

struct Route {
    std::string key;  // "Берёзово:Н-3П"
    std::string name; // "Н → 3П"; a way that is not the main one between its ends, with its buttons: "Н → 3П через В2"
    RouteKind kind = RouteKind::train;
    RouteClass cls = RouteClass::reception;
    StationId station = StationId::none;
    SignalId start = SignalId::none;
    // What the dispatcher clicks as its end: the signal facing it where it
    // ends (Ч onto track I ends at НI), or none; and the same way's signal
    // there (a reception's exit signal, a departure's first block signal).
    SignalId end_signal = SignalId::none;
    SignalId next_signal = SignalId::none;
    std::vector<SectionId> sections;     // locked, in the train's order
    std::vector<SwitchSetting> switches; // the path's, then the flank ones
    std::vector<std::uint32_t> path;     // its edges in order (the locked ones)
    bool track_end = false;              // the last section is the receiving track
    SectionId destination = SectionId::none; // the track it leads onto (locked or not)
    SectionId beyond = SectionId::none;      // the first section past the locked ones
    StretchId stretch = StretchId::none;     // a departure's
    std::uint8_t stretch_track = 0;
    std::int8_t dir = +1;
    bool diverging = false; // over a switch's minus: two yellows
    bool wrong_track = false;
    bool dead_end = false;
    // A shunting route's last section is locked with it (rules 9). Where the route ends at a signal
    // facing the move that section is one of `sections`. Where it leads onto a track or behind a
    // shunting signal of the throat's boundary (destination) it is that section: locked with the
    // route's own when it is free, and let go with the route's last section, when the whole move has
    // left the throat for it, or with the route's cancel. Onto an occupied one the route is set as
    // before, the section not locked. Not the ways out past an entry signal (beyond_entry).
    [[nodiscard]] bool locks_destination() const {
        return kind == RouteKind::shunting && destination != SectionId::none && !track_end && !beyond_entry;
    }
    // Is a signal or a section (the other none) its end, as a dispatcher picks it?
    [[nodiscard]] bool ends_at(SignalId signal, SectionId section) const;
    // ... and that section's edges past the route's own, in the move's order, for the route's band on
    // a diagram: to the track's far end, the buffer of a dead end. Found by finish(), not written
    // and not in the hash.
    std::vector<std::uint32_t> tail;
    // A shunting move toward a stretch: it ends behind end_signal, the shunting signal of the throat's
    // boundary that brings it back, on the section before the entry signal (destination). It is picked
    // and named by that signal ("Ч5 → за М3"), never by the section.
    bool behind_signal = false;
    // The way of a shunting move out past an entry signal, where no shunting signal of the throat's
    // boundary would bring it back (rules 5 leave no route there): not a route to set, the path the
    // responsible «Выезд за входной» locks (commands.hpp, ShuntBeyond). end_signal: that entry
    // signal; destination: the track before it. These stand after every route of the table, are no
    // station's and no signal's routes (routes_from), and are not in the infrastructure's hash:
    // what was there before them keeps its numbers and its hash.
    bool beyond_entry = false;
    // The variant buttons (VariantPoint) the route runs over, in the train's order; those of them that
    // tell it from every better way between its ends: none on the main one. Found by finish(), as `tail`.
    std::vector<VariantId> buttons;
    std::vector<VariantId> via;
    // Its signal shows three yellows while the one at its end is closed (Infrastructure::three_yellows, which
    // finish() sets it from).
    bool three_yellows = false;
};

// A variant button (вариантная кнопка, «В4») on a station's diagram: a dispatcher picks it between a
// route's start and its end for a way that is not the main one (variants.hpp). It stands on a piece of
// track that way runs over and a better one does not. Found by finish() from the routes: not written, not
// sent and not in the hash.
struct VariantPoint {
    std::string name;
    StationId station = StationId::none;
    std::uint32_t edge = no_edge;
};

struct Track {
    std::string number;
    SectionId section = SectionId::none;
};

struct Station {
    std::string name;
    std::vector<SectionId> sections;
    std::vector<SwitchId> switches;
    std::vector<SignalId> signals;
    std::vector<RouteId> routes;
    std::vector<Track> tracks;
    StretchId left = StretchId::none; // towards the even end
    StretchId right = StretchId::none;
    std::int64_t at_mm = 0; // its axis on the line

    // A block post (блокпост, «Путевой пост 1009 км»; docs/native-signalling-implementation.md):
    // switches and its own signals, no track of its own, a stretch each side. Trains pass it.
    [[nodiscard]] bool block_post() const noexcept {
        return tracks.empty() && !switches.empty() && left != StretchId::none && right != StretchId::none;
    }
};

struct StretchTrack {
    std::string name;                // "I", "II"
    std::int8_t normal_dir = +1;     // the way it runs by default
    // A one-way automatic block (односторонняя АБ): the track's direction is not changed. A line's file says
    // so of a stretch (`one_way: true`); in the hash only where set, so the lines written before keep theirs.
    bool one_way = false;
    std::vector<SectionId> sections; // a → b
    std::vector<SignalId> signals;   // all on it
};

struct Stretch {
    std::string name;              // "Сосновка — Берёзово"
    StationId a = StationId::none; // the even end's station (none: the line's end)
    StationId b = StationId::none;
    std::vector<StretchTrack> tracks;
};

// A diamond crossing (глухое пересечение; simulation/diamonds.hpp, docs/native-signalling-
// implementation.md "Diamonds"): two tracks crossing at grade with no switch between them. Each side:
// the edges of one track that foul the other (where the other's axis is nearer than 4.1 m; the
// builder cuts the track at those ends). Over it goes one route at a time: a route over one side
// waits (a console's is refused) while a route over the other still locks its section there, and
// its signal stays closed while a train is on the other side. The sections stay as they are: a
// scissors crossover's straight ways still take two routes at once.
struct Crossing {
    std::array<std::vector<std::uint32_t>, 2> sides;
};

// A route over a side of a diamond crossing: its sections there.
struct CrossingPass {
    std::uint32_t crossing = 0;
    std::uint8_t side = 0;
    std::vector<SectionId> sections;
};

// A reception onto a part of a track, up to the signal that divides the track (маршрутно-разделительный):
// `signal` shows three yellows for it (rules 18; docs/native-signalling.md, "Route-dividing signals").
struct DividedReception {
    SignalId signal = SignalId::none;
    SectionId part = SectionId::none; // where it ends
};

struct Infrastructure {
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    std::vector<Section> sections;
    std::vector<Switch> switches;
    std::vector<Signal> signals;
    std::vector<Route> routes;
    std::vector<Station> stations;
    std::vector<Stretch> stretches;
    std::vector<Crossing> crossings;
    std::string hash; // of everything above; a recording and a login check it
    // The receptions with three yellows. Not in the hash: a console before rules 18 does not read them, and its
    // login would be refused; it is shown two yellows instead (session.hpp, level 7).
    std::vector<DividedReception> three_yellows;
    std::vector<VariantPoint> variants; // by station, each station's from В1; from the routes, not in the hash

    [[nodiscard]] const Section& at(SectionId id) const { return sections[ix(id)]; }
    [[nodiscard]] const Switch& at(SwitchId id) const { return switches[ix(id)]; }
    [[nodiscard]] const Signal& at(SignalId id) const { return signals[ix(id)]; }
    [[nodiscard]] const Route& at(RouteId id) const { return routes[ix(id)]; }
    [[nodiscard]] const Station& at(StationId id) const { return stations[ix(id)]; }
    [[nodiscard]] const Stretch& at(StretchId id) const { return stretches[ix(id)]; }

    // By key ("Берёзово:Н"); none when there is none.
    [[nodiscard]] SectionId section(std::string_view key) const;
    [[nodiscard]] SwitchId sw(std::string_view key) const;
    [[nodiscard]] SignalId signal(std::string_view key) const;
    [[nodiscard]] RouteId route(std::string_view key) const;
    [[nodiscard]] StationId station(std::string_view name) const;
    [[nodiscard]] StretchId stretch(std::string_view name) const;

    // The signal at a node for trains running `dir`; none when there is none.
    [[nodiscard]] SignalId signal_at(std::uint32_t node, int dir) const;
    // The edges leaving a node in a direction (no_edge where there is none).
    [[nodiscard]] const std::uint32_t* out(std::uint32_t node, int dir) const {
        return dir > 0 ? nodes[node].odd : nodes[node].even;
    }
    [[nodiscard]] std::uint32_t far_node(std::uint32_t edge, int dir) const { return dir > 0 ? edges[edge].b : edges[edge].a; }

    // The routes that start at a signal, in the table's order (the main way between two ends
    // before its variants).
    [[nodiscard]] std::span<const RouteId> routes_from(SignalId start) const;
    // The route a dispatcher means by a start and an end (a signal or a section; the other none):
    // of several ways the main one, with the fewest switches on the minus. Null when there is none.
    // The interlocking and the consoles both find it here.
    [[nodiscard]] const Route* find_route(SignalId start, SignalId end_signal, SectionId end_section, RouteKind kind) const;
    // The way out past entry signal `entry` from `start` (Route::beyond_entry); null: none.
    [[nodiscard]] const Route* beyond_route(SignalId start, SignalId entry) const;
    // Every start such a way out past `entry` has.
    [[nodiscard]] std::vector<SignalId> beyond_starts(SignalId entry) const;
    // How many routes the table has without those ways (they stand after it).
    [[nodiscard]] std::size_t table_routes() const;
    // The diamond crossings a route runs over (finish() finds them on its path).
    [[nodiscard]] std::span<const CrossingPass> crossings_of(RouteId id) const;

    // Fills the lookups and the hash; the builder calls it last.
    void finish();

private:
    std::map<std::string, std::uint32_t, std::less<>> section_keys_, switch_keys_, signal_keys_, route_keys_, station_keys_,
        stretch_keys_;
    std::map<std::uint64_t, SignalId> signals_at_;
    std::vector<std::uint32_t> routes_from_; // by signal: where its routes begin in routes_by_start_
    std::vector<RouteId> routes_by_start_;
    std::vector<std::vector<CrossingPass>> crossings_of_; // by route
};

// The route's signal shows two yellows for it (the upper one flashing with the next signal open): a
// train route over a switch's minus, but not a departure from a side track, whose exit signal has one
// yellow and the green for that way too (РУ-56-2018, pp. 13, 21).
[[nodiscard]] bool two_yellows(const Infrastructure& in, const Route& route);

// The lenses a signal's picture needs, top to bottom: its own, and a second yellow below the red where
// some route of it shows two yellows and its own set has one (РУ-56-2018, p. 13: the exit signals of
// main tracks have two yellow lenses, a side track's has one). Without it «два жёлтых, верхний
// мигающий» is drawn as one yellow flashing, which no exit signal shows. So with a third yellow where
// some route of it shows three.
[[nodiscard]] std::string lenses_shown(const Infrastructure& in, SignalId signal);

// The signal has a light for the invitation (rules 16): a lunar-white lens on its mast, an entry
// signal's own one or the white of an exit or a route signal's shunting indication, which flashes for
// it. An additional entry signal from the wrong track often has none (yellow, red, yellow). Lenses not
// written (a line that gives none): taken as there, nothing is refused by a guess.
[[nodiscard]] bool invitation_light(const Signal& signal);

} // namespace openrts::signalling
