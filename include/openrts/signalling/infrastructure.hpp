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
enum class RoadId : std::uint32_t { none = 0xFFFFFFFFu };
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
    // The odd direction turns here: on a wye or a loop it cannot agree with itself all the way round, and at
    // one joint beside a switch both pieces run out of the node (or both into it). A move goes on over such a
    // joint, its way called the other one from there. Found by find_turns(): not written, not in the hash.
    bool turns = false;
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
    // A block of no stretch, the tracks of a works past a station's access cut (StationWorks): the works' name as the
    // station's diagram has it («п/п Мебельный комбинат»), empty for any other section. Its switches are none of the
    // interlocking's.
    std::string access;
    // A part of a throat past its switches' fouling points («К4102», бесстрелочный участок): a route
    // runs over it as over a switch's section, cars standing on it hold no switch.
    [[nodiscard]] bool plain() const noexcept { return kind == SectionKind::switch_area && switches.empty(); }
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
    // A trap switch («сбрасывающая», «СС»; route_corrections.hpp): its plus, the normal position, leads into a
    // short dead end that stops what runs out toward the main tracks. No route goes there, and the interlocking
    // puts it back by itself (Settings::trap_return). Its minus is then the way on, which may well be the straight
    // one of its track: over it a train does not turn off (Infrastructure::diverges).
    bool trap = false;
    bool straight_minus = false;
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
    // No block ends at it (Infrastructure::through): it stands dark, the block runs on past it.
    bool through = false;
    // It lets a move onto a depot's or a park's tracks and is no exit signal: a mast of a green and a red with
    // no way on for a train past it (Pavlovsk's П1 to П11 of Околицы, Д3 to Д12 of the depot at Сеченово). No
    // train route starts from it or comes to it; a shunting route onto the track past it opens it, with its
    // green (rules 21). Found with the routes.
    bool inward = false;
    // A block signal's block: the sections up to the next signal a block ends at, and that signal.
    // Found by finish(); where every joint has such a signal, `ahead` and `next`.
    std::vector<SectionId> block;
    SignalId block_next = SignalId::none;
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
    bool track_end = false;              // the last section is the receiving track (but see to_signal)
    SectionId destination = SectionId::none; // the track it leads onto (locked or not)
    SectionId beyond = SectionId::none;      // the first section past the locked ones
    StretchId stretch = StretchId::none;     // a departure's
    std::uint8_t stretch_track = 0;
    std::int8_t dir = +1; // at its signal
    // The places of its path past which the direction turns (Node::turns; the last edge: past its end). Most
    // routes have none. Found by finish(), as `tail`.
    std::vector<std::uint32_t> turns;
    // The way it runs over an edge of its path (then of its tail), and past its end: on the track it leads
    // onto, on the stretch it departs to.
    [[nodiscard]] int dir_at(std::size_t place) const {
        int d = dir;
        for (const auto t : turns)
            if (t < place) d = -d;
        return d;
    }
    [[nodiscard]] int end_dir() const { return dir_at(path.size()); }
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
    // A reception up to a signal that stands right behind a switch: the last section is that switch's, let go
    // when the train has left it and not before; `destination` is the station's track before the switch, where
    // most of the train stands, or none. Asked for and named by the signal («НД → НМ2А»; rules 21).
    [[nodiscard]] bool to_signal() const {
        return kind == RouteKind::train && track_end && !sections.empty() && sections.back() != destination;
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
    // A departure's first block: the sections past the locked ones up to the next signal a block ends at,
    // and that signal (Signal::block; where every joint has one, `beyond` and `next_signal`). Any other
    // route: none, and its next_signal.
    std::vector<SectionId> block;
    SignalId block_signal = SignalId::none;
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

// A level crossing (переезд), or a pedestrian one with signals for those who walk (road_crossings.cpp has the
// rules; a dispatcher among the testers, 2026-12-28). A station's is closed and opened by its ДСП's directives
// and by the routes over it; a stretch's closes by itself.
struct RoadCrossing {
    struct Place {
        std::uint32_t edge = no_edge;
        std::int32_t at_mm = 0; // along it, from its a
    };
    std::string name;                    // by the sections it lies over, "2СП, 4СП", or by the signals beside it
    StationId station = StationId::none; // whose it is; none: a stretch's
    std::int32_t notice_mm = 0;          // how far before it a train has to be told of: as the game's own rule counts it
    std::vector<Place> places;           // on each track; none: off the graph, nothing is known of it
};

// A route over a level crossing, and by which of its sections: past the last of them, a shunting route's
// destination (Route::locks_destination).
struct RoadPass {
    RoadId road = RoadId::none;
    std::uint32_t section = 0;
};

// A reception onto a part of a track, up to the signal that divides the track (маршрутно-разделительный):
// `signal` shows three yellows for it (rules 18; docs/native-signalling.md, "Route-dividing signals").
struct DividedReception {
    SignalId signal = SignalId::none;
    SectionId part = SectionId::none; // where it ends
};

// A track trains come onto one way and stop at its far end, though neither a red light nor a buffer stands there:
// the route's database has such a station route (RouteSearch::open_ends).
struct OpenTrack {
    SectionId track = SectionId::none;
    std::int8_t dir = +1; // the trains' way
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
    // The signals between two sections of a stretch at which no block ends: the builder puts one at every
    // joint, each way, and the game has none of its own there (a switch on the stretch, the other way's
    // signal, a barrier signal at a crossing). The game's own signals look past such a place, up to the
    // next one of theirs, so the block does too. Not in the hash: a console takes the aspects from the server.
    std::vector<SignalId> through;
    // Read before the routes are found; the routes themselves are in the hash.
    std::vector<OpenTrack> open_tracks;
    // The level crossings, in the order the consoles' diagrams number them (diagram::LevelCrossing::id). Not in
    // the hash: a console before rules 22 does not read them, it is told their states another way.
    std::vector<RoadCrossing> road_crossings;
    std::vector<VariantPoint> variants; // by station, each station's from В1; from the routes, not in the hash

    [[nodiscard]] const Section& at(SectionId id) const { return sections[ix(id)]; }
    [[nodiscard]] const Switch& at(SwitchId id) const { return switches[ix(id)]; }
    [[nodiscard]] const Signal& at(SignalId id) const { return signals[ix(id)]; }
    [[nodiscard]] const Route& at(RouteId id) const { return routes[ix(id)]; }
    [[nodiscard]] const Station& at(StationId id) const { return stations[ix(id)]; }
    [[nodiscard]] const Stretch& at(StretchId id) const { return stretches[ix(id)]; }
    [[nodiscard]] const RoadCrossing& at(RoadId id) const { return road_crossings[ix(id)]; }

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
    // The edges a move running `dir` goes on by from a node it has come to over `came` (no_edge: it begins
    // there). Where the direction turns (Node::turns) `dir` is turned, and the way on is the other piece.
    [[nodiscard]] std::array<std::uint32_t, 2> ways(std::uint32_t node, int& dir, std::uint32_t came) const {
        const auto* o = out(node, dir);
        if (!nodes[node].turns || came == no_edge) return {o[0], o[1]};
        dir = -dir;
        o = out(node, dir);
        return {o[0] == came ? o[1] : o[0], no_edge};
    }
    // Route::turns of a path that begins running `dir`.
    [[nodiscard]] std::vector<std::uint32_t> turns_along(const std::vector<std::uint32_t>& path, int dir) const;
    // Finds Node::turns; find_routes() and finish() call it.
    void find_turns();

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
    // The level crossings it runs over, in the train's order (the same).
    [[nodiscard]] std::span<const RoadPass> roads_of(RouteId id) const;
    // Does a train turn off at a switch set so: over its minus, but for a trap switch whose minus is the straight way.
    [[nodiscard]] bool diverges(const SwitchId id, const bool minus) const { return minus != switches[ix(id)].straight_minus; }
    // How many switches of its path a route turns off at.
    [[nodiscard]] std::uint32_t diverging_of(const Route& route) const;
    // Sets road_crossings on an infrastructure finished already: they change neither its routes nor its hash.
    void set_road_crossings(std::vector<RoadCrossing> crossings);

    // Fills the lookups and the hash; the builder calls it last.
    void finish();

private:
    void find_blocks(); // Signal::through, block and block_next, Route::block and block_signal
    void find_roads();
    std::map<std::string, std::uint32_t, std::less<>> section_keys_, switch_keys_, signal_keys_, route_keys_, station_keys_,
        stretch_keys_;
    std::map<std::uint64_t, SignalId> signals_at_;
    std::vector<std::uint32_t> routes_from_; // by signal: where its routes begin in routes_by_start_
    std::vector<RouteId> routes_by_start_;
    std::vector<std::vector<CrossingPass>> crossings_of_; // by route
    std::vector<std::vector<RoadPass>> roads_of_;         // by route; empty: the line has no level crossings
};

// The route's signal shows two yellows for it (the upper one flashing with the next signal open): a
// train route over a switch's minus, but not a departure from a side track, whose exit signal has one
// yellow and the green for that way too (РУ-56-2018, pp. 13, 21). Its mast's lenses come before both
// (rules 19): two yellows and no green one open with the two yellows whatever the way (an additional
// entry signal «Ж К Ж», Краснодар-1's НII), a mast with no yellow lens never does.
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
