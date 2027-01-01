// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <unordered_map>
#include <vector>

#include <openrts/formats/route_database.hpp>
#include <openrts/simulation/milepost.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train_route.hpp>

// openRTS's КЛУБ-У electronic map (ЭК), its first version
// (docs/brakes-dll-replacement.md, "openRTS's electronic map").
// The real КЛУБ-У does not know which track the train is on: the driver
// enters the track number and the map gives the target, the signal of that
// track, and the distance to it, whatever way the switches lie (a wrong
// number: the distance to the entered track's signal). Brakes.dll's КЛУБ has
// no map: a number entered only turns its "ЭК" on, the target always the next
// signal as the switches stand.
//
// The map is the route database's (.rtsdb): its station tracks (RoutePoints
// of PointType 2, named by their number: "3", "1А", "2БП") from one end to
// the other, and the stations' ends at the lines (PointType 1, flag 2: where
// a station's entry signals stand). From the train's front the map's way is
// the way to the nearest track of the entered number ahead (all branches
// looked at), then on through the switches' MainRoute; the target is the
// first train signal (a NORMAL head) along it. Without such a track ahead
// the ЭК goes on along MainRoute while the train is on the entered track's
// way (out of its station onto the line); a track other than the main ones
// (1, 2: the line's track of the number then, below) leaves it ("без ЭК")
// past the first signal on past its own along its way (past its route
// signal НМ3 the exit Н1 after the crossover, past its exit Н3 the first
// block signal; the train on another track: past the first block signal,
// its station's other signals passed on, and once the entered track
// abreast is behind the target that block signal, not another park's track
// of the number; testers, 2026-11-21), the entry signal of a station
// without the entered track too, and with no station of the route having
// the number at all. It
// comes back by itself before the entry signal of another station with the
// track (the entry its target; where the entries are not known, one train
// signal or none before the track). Track 99: "без ЭК" (the instructions' way into it).
// The ЭК takes a track whose way turns off MainRoute (a side track) only
// in front of the signal the turn lies beyond (testers, 2026-11-21: an
// entry Н with a route signal НМ past it and the switches past НМ: "без
// ЭК" up to НМ); once taken it keeps it as above.
// The front on another track of a station that has the entered one (at its
// platform, the switches set for the train's own): the entered track's
// signal the train's way all the same, as the real КЛУБ-У's by its
// coordinate (testers, 2026-11-20), measured from the point of that track
// abreast of the front; so too in its throat past its entry signal, once
// the entered track is no more ahead. On the line (testers, 2026-11-21) the
// lines' tracks carry the numbers of the station main tracks (1, 2) they go
// on from (along MainRoute, not where a side track joins one; testers
// 2026-12-23: a single line's 1 whatever its stations', a double line's
// track whose block signals, named by digits alone, are of one parity the
// number of that parity, odd 1 and even 2, and so too a track with such
// signals no station's way reaches along MainRoute): the front on one
// with another number entered takes the next train signal of the entered
// one's abreast that faces the way most of its node's do (its block
// signals, with their backs to the train on a double line), measured from
// its point abreast. A single line (no line track of another number beside
// it) is run both ways: there the signals facing the train alone, its
// signals' way not looked at (testers 2026-12-23).
// A main track's number entered on a stretch without that track (2 on a
// single line, whose track is 1; testers 2026-12-25): there as a side
// track's, up to the first signal past its own track's at the station
// left, "без ЭК" from it, and on again from the signal before the next
// station's entry (EkState::without_track). In the stations as before.
// At a station with the route database's table of routes (2026-12-05, the
// testers' rules) the way is its routes instead, park by park from where
// the train comes in, whatever way the switches lie: onto a track of the
// entered number, else the default (even 2, odd 1), then out onto the line
// (update(): table_update). Above 2 the ЭК is on from the last signal before
// the entered track's route signal (or entry) up to the first signal past
// the track's own exit; numbers 1 and 2 throughout (but on a stretch
// without the track, above). Out of a station whose
// lines lead to more than one neighbour (the corrections' branches, testers
// 2026-12-23) by the line to its main one, К1 onto the next (update()).
// Not yet: crossings, К280 / К282.
namespace openrts::core {
class Vfs;
}

namespace openrts::simulation {

class SignalSystem;
class StationRoutes;

// A train signal (a NORMAL head) the map knows: where it stands and the way
// it faces (trains running that way on the node approach it).
struct MapSignal {
    std::uint32_t object{}; // SignalSystem object
    std::uint32_t node{};
    double offset{};
    bool forward = true;
    std::string name; // its route database unit's (empty: not known)
};

// A shunting signal by its name ("литера"): М and digits (М36, М46; not a
// route signal: ЧМ2В, НМ10). Routes describe some as train signals (a
// NORMAL head); the КЛУБ-У's map has no shunting signals (testers
// 2026-11-26: a distance shown to an М signal). Left out of the map.
[[nodiscard]] bool shunting_signal_name(std::string_view name);

// The route database's unit of each TDB signal item (-1 none), whose name
// the КЛУБ, the ALSN and the map show: as RTS hangs them on the items
// (formats::rts_signal_units: the item's own place), and then a unit no
// item stands at taken by the item rts_server.exe moves 20 m (a signal
// facing the other way at a place shared with one before it on its node,
// rts_moved_place) when it stands at that moved place, as the dispatcher's
// console writes such a signal's unit (testers 2026-12-09, Novokuznetsk:
// back-to-back block signals named "1+УКСПС" .. "4+УКСПС" 20 m off, none
// in the КЛУБ's line).
// Read alone (a node's geometry): a moved place past its node's end is
// not looked for.
[[nodiscard]] std::vector<std::int32_t> signal_units_by_item(const TrackNetwork& network, const formats::RouteDatabase& database);

// The map's train signals: the placed NORMAL heads of `signals`, one a
// signal object, but those the route database names as shunting signals
// (`item_unit`: its signal unit by TDB item, signal_units_by_item).
[[nodiscard]] std::vector<MapSignal> map_signals(const SignalSystem& signals, std::span<const std::int32_t> item_unit,
                                                 const formats::RouteDatabase& database);

// A station track of the map.
struct MapTrack {
    std::string station;
    std::string name;
    std::uint32_t number{}; // the name's leading digits (1 .. 98)
    // Its park: the capital letter after the number ("7Г", "3А", "1ГЛ": Г,
    // А, Г), empty none ("1", "17", "6н" / "6ч" the halves of a track).
    std::string park;
    struct Span {
        std::uint32_t node{};
        double from{}, to{}; // offsets along the node, from <= to
        bool forward = true; // from the track's first end to its second the offset grows
    };
    std::vector<Span> spans;
};

// What the map keeps of a КЛУБ's ЭК between steps.
struct EkState {
    std::uint32_t number{};     // the track number it is for (another: started afresh)
    bool started = false;
    bool matched = false;       // the ЭК mode
    bool latched_off = false;   // left the entered track's way: back only near another station with it
    std::string left_at;        // the station it was left at
    // A number other than the main tracks' (1, 2) entered, past a track's
    // signal leaving a station: the station; "без ЭК" from the next block
    // signal passed, or (`leaving_own`: past the entered track's own) from
    // the next signal of any kind.
    std::string leaving;
    bool leaving_own = false;
    // The station whose track of the number the train has passed abreast
    // (its signals behind): the target the first block signal along the
    // train's way from then, not another park's track of the number.
    std::string done_at;
    // The station with the entered track the front is in: past its entry
    // signal, or on one of its tracks, until it passes a track's signal.
    std::string inside;

    // The ЭК by the station routes' table (ElectronicMap: "The table's
    // way"): whether it is in use, the route it takes the train to run on
    // (ElectronicMap::routes(); a parallel one the train runs abreast of
    // too), the routes it plans from it (`chain`, the first `route`), the
    // front's metres along `route` (< 0 before its start), the train's
    // direction (1 even, -1 odd, 0 not known) and, past a station's routes,
    // the signal on the line its own track's "ЭК" ends at.
    bool table = false;
    std::optional<std::size_t> route;
    std::vector<std::size_t> chain;
    double along{};
    int parity = 0;
    std::optional<std::uint32_t> exit_until;
    // "Без ЭК" by all that, the number a track of the station the train is at:
    // the way onto that track from abreast of it (one at the most; the map
    // answers by it meanwhile), and where none was found the last time: not
    // looked for again there. ElectronicMap::abreast_of_number.
    std::vector<EkState> abreast;
    std::optional<TrackLocation> abreast_none;
    bool unled = false; // "без ЭК" for a side track the last time
    // Past the entered track's own signal, short of the next one (rule
    // 13): that next signal and the number, kept when another number is
    // entered; the number entered again, the ЭК up to that signal once
    // more (testers 2026-12-09, Рзд. Ейский: 3, then 1 or 2 before 8, then
    // 3 again was "без ЭК"). Gone once that signal is passed. `chain`: the
    // routes it was found on, the entered track's, taken up again with it:
    // the train may stand on another track, short of that one's signal
    // (testers 2026-12-28, Внуково: on 1 at НI, abreast past Н3, 3 entered
    // twice showed НI).
    struct LeftExit {
        std::uint32_t object{};
        std::uint32_t number{};
        std::vector<std::size_t> chain;
    };
    std::optional<LeftExit> left_exit;
    // A main track's number (2) entered and the train on a stretch without
    // that track, past the first signal past the last station's own one:
    // "без ЭК" up to the signal before the next station's (testers
    // 2026-12-25).
    bool without_track = false;

    // К1 (the КЛУБ-У's command at a fork, EkCorrections::branches; testers
    // 2026-12-23): the station whose lines it chose among and the neighbour
    // chosen (none: the station's main line); the К1s entered since the
    // last step (the caller adds them, update() takes or refuses each); the
    // last route out of such a station the table's way planned
    // (ElectronicMap::routes()), for К1 within its reach past the exit.
    // Kept when a number is entered afresh.
    std::string branch_station, branch_to;
    std::uint32_t branch_requests{};
    std::optional<std::size_t> branch_departure;
    // Past the exit of such a station (testers 2026-12-31): the ЭК keeps to
    // the line it leads by up to the next station the train comes to, the
    // train itself on another of the station's lines (К1 forgotten, or
    // entered in vain) or not; going over to another line by itself it left
    // К1 without a meaning. `branch_past`: the train's metres past the exit
    // of `branch_departure` (< 0 short of it; none: not out of such a
    // station); `beside`: the train not on that line itself, the place on it
    // as far from the exit, which the map then takes for the train's;
    // `front`: the train's at the last step.
    std::optional<double> branch_past;
    std::optional<TrackLocation> beside, front;
    // The kilometres at `beside` (the caller's: the КЛУБ shows them with its
    // signals while the ЭК keeps to that line, and the tape has them).
    MilepostState milepost;

    // The number entered is the own one of the corrections' line the train
    // is on (EkCorrections::lines, its index); kept off it up to the first
    // signal passed. `number` is the line's inner code then.
    std::optional<std::size_t> line;
};

// What a К1 came to (EkTarget::branch).
enum class EkBranch : std::uint8_t {
    none,     // no К1 this step
    taken,    // the ЭК onto the line to EkTarget::branch_to
    ek_off,   // "без ЭК": not taken
    no_fork,  // no station of the corrections' branches on the ЭК's way
    too_far,  // past the station's reach beyond its exit
    one_line, // its lines this way lead to one neighbour
};

// An object on the ЭК's way (way_objects): a track item of the TDB or a
// switch passed.
struct EkWayObject {
    double distance{};      // m from the front along the way
    std::int32_t item = -1; // TrackDatabase::items index, -1 a switch
};

struct EkTarget {
    bool matched = false;    // the ЭК mode (false: "без ЭК")
    bool has_target = false; // a train signal ahead along the map's way
    std::uint32_t object{};  // the target's SignalSystem object
    double distance{};       // m from the front along the map's way
    std::int32_t unit = -1;  // its route database unit (set by the caller, for its name)
    // It stands with its back to the train: the entered track's signal for
    // the trains the other way, its sign entered wrong (ElectronicMap::
    // other_way).
    bool back = false;
    // The limits along the map's way (set by the caller from EkWay, in the
    // ЭК mode): the speed posts' and the switches' it takes off the
    // straight, (m/s, m from the front), nearest first; `turns` the
    // switches alone (m from the front). Empty `way_known`: none found,
    // the train's own way's limits stand.
    bool way_known = false;
    std::vector<std::pair<float, double>> limits;
    std::vector<std::pair<double, float>> turns; // (m, m/s)
    // The objects along the same way for the КЛУБ's object line (set by the
    // caller while the line shows them): `objects_known` once the way is.
    bool objects_known = false;
    std::vector<EkWayObject> objects;
    // The train's kilometres along the line the ЭК keeps to, another than
    // the train's (set by the caller from EkState::beside); none: its own.
    std::optional<MilepostState> milepost;
    // К1 this step (EkState::branch_requests), the last one's answer;
    // taken: the neighbour the ЭК leads to now; too_far: the metres past
    // the exit and the station's reach.
    EkBranch branch = EkBranch::none;
    std::string branch_to;
    double branch_past{}, branch_reach{};
};

// A switch taken off the straight: 40 km/h, the route's data give a switch
// no speed of its own (testers 2026-11-26); by its shape's side branch
// (tsection.dat): radius 600 m and more 80 (1/18), 1100 m and more 120
// (1/22). Each + 3 km/h, as the routes' speed posts give their limits
// (43, 63, 103: testers 2026-11-29). No lower one: the 25 of an English
// switch by "Slip" in the shape's name came also where there was none.
inline constexpr float switch_turn_speed = 43.0f / 3.6f; // m/s
[[nodiscard]] float switch_speed(const formats::TrackShapeDefinition* shape, const formats::TrackSectionLibrary& sections) noexcept;

// The map's way from the front to the entered track and on through it
// (testers 2026-11-26: the КЛУБ's limits from the entered track's way, not
// the train's): its parts in order and the switches it takes off the
// straight (MainRoute): a facing one onto its other branch, a trailing one
// from it (off a side track on to the main).
struct EkWay {
    struct Part {
        std::uint32_t node{};
        bool forward = true;
        double entry{}, exit{}; // offsets along the node: from where the way comes on to where it leaves
        double distance{};      // m from the front at `entry`
    };
    struct Turn {
        double distance{}; // m from the front
        float speed = switch_turn_speed; // m/s (switch_speed)
    };
    std::vector<Part> parts;
    std::vector<Turn> turns;
};

// The objects along the ЭК's way up to `reach` m from the front, nearest
// first: the track items but the signals, and every switch passed, straight
// or not (testers 2026-12-28: the КЛУБ's object line by the entered track,
// not by the train's).
[[nodiscard]] std::vector<EkWayObject> way_objects(const EkWay& way, const TrackNetwork& network, double reach);

// A station route of the route database's table (StationRoutes: made in
// rts_server.exe's «Маршруты поездов», the server's dispatcher sets them)
// as the map knows it: its way laid on the track through the switches its
// path lists, each at its branch, whatever way they lie; the train signals
// along it and the switches it passes off the straight. Testers 2026-12-04:
// the ЭК's way to the entered track to be its station's route to it, not
// the switches' as they lie (table_update, 2026-12-05).
struct MapRoute {
    std::size_t route{};       // StationRoutes::routes() index
    bool reverse = false;      // run from its end point to its start
    std::size_t alternative{}; // its laid paths by priority, 0 the first
    std::string station, name;
    std::string from, to; // its route points' names, the way it runs
    // The map's station tracks (ElectronicMap::tracks()) at its ends.
    std::optional<std::size_t> from_track, to_track;
    bool from_line = false, to_line = false; // an end leading onto a stretch (its point's flag 2)
    bool main_track = false;                 // the route's «Главный путь»
    bool shunting = false;                   // a shunting route («Маневровый»)
    double length{};
    struct Signal {
        std::uint32_t object{}; // MapSignal::object
        double distance{};      // m from its start
    };
    // Facing its way, in order; the last may stand up to end_reach past
    // its end (a track's exit signal past the track's point).
    std::vector<Signal> signals;
    static constexpr double end_reach = 30.0;
    struct Turn {
        double distance{};               // m from its start
        float speed = switch_turn_speed; // m/s (as the ЭК's: switch_speed by the path taken)
        bool facing = true;
    };
    std::vector<Turn> turns; // the switches passed off a straight path
    RouteLeg leg;            // the way
    // The trains' direction it is for, by its name's first letter (its first
    // signal's literal: Ч even, Н odd; the other run from its end): 1 even,
    // -1 odd, 0 not known (named by a track).
    int parity = 0;
    bool to_wrong_way = false; // ends at a line end of «Неправильный путь»
    // Ending on a line: the stations the line from its end leads to (on
    // along every branch, the first other station's line end, entry signal
    // or track met on each, within line_carry), nearest first (the К1's
    // neighbours, EkCorrections::branches).
    std::vector<std::string> toward;
    // Its ends: world metres and the way it runs there (TrackPoint heading,
    // radians). The routes going on from its end point the way it ran on.
    double start_x{}, start_z{}, start_heading{};
    double end_x{}, end_z{}, end_heading{};
};

// A route's ЭК corrections (docs/brakes-dll-replacement.md, "A route's ЭК
// corrections", testers 2026-12-23): GLOBAL/OPENRTS/EK/<route folder>.json5.
// `stations`: the station tracks (by name) a number entered leads along at
// that station instead of its tracks of the number; `codes`: a number
// entered (101) standing for another (1) on the line and at the stations
// listing nothing for it. `branches` (testers 2026-12-23): a station whose
// lines lead to more than one neighbour (by their names in the route
// database, MapRoute::toward): the ЭК leaves it by the line to its main one
// (one a side), К1 within `reach` metres past the exit onto the next of
// the others that way, round to the main one again. `lines` (testers
// 2026-12-28): a line's own number, for one whose stations' main tracks
// change between 1 and 2 (1-2-1-2 to be entered all the way): on the
// stretches between its `stations` (neighbours, in order) and at them on
// the way to the next one the number stands for `track` (1 or 2) as a code
// does; before that go a station's own list of `stations` for it and its
// own tracks of that number (2 for the stretches' 1 at a station with a
// track 2: that track); off the line it is any track's number. A code that
// means the number (111 for 11) goes along the line too.
struct EkCorrections {
    std::map<std::uint32_t, std::uint32_t> codes;
    std::map<std::string, std::map<std::uint32_t, std::vector<std::string>>> stations;
    struct Branches {
        static constexpr double default_reach = 1000.0; // m
        std::vector<std::string> main, others;
        double reach = default_reach;
    };
    std::map<std::string, Branches> branches;
    struct Line {
        std::uint32_t number{}; // 1..127 but 99
        std::uint32_t track{};
        std::vector<std::string> stations;
    };
    std::vector<Line> lines;
};
// The file's text read; none, `error` set, when it is not such a file.
[[nodiscard]] std::optional<EkCorrections> parse_ek_corrections(std::string_view text, std::string* error = nullptr);
// The file's path for route folder `route` ("ROUTES/Chernyshevsk_RTS" or
// its name alone).
[[nodiscard]] std::string ek_corrections_path(std::string_view route);
class ElectronicMap;
// Route `route`'s corrections file in `vfs` taken by `map`; what is to be
// said of it (taken, not read, its tracks not on the map), one line each,
// nothing without the file.
std::vector<std::string> load_ek_corrections(ElectronicMap& map, const core::Vfs& vfs, std::string_view route);

class ElectronicMap {
public:
    ElectronicMap() = default;
    // The route database's station tracks and station ends placed on the
    // network (each end within 10 m of a track), and the train signals.
    // `table`: its station routes already laid on that network (the
    // server's), else laid here (some 1.5 s on Kievskij_hod's 3653).
    ElectronicMap(const TrackNetwork& network, const formats::RouteDatabase& database, std::vector<MapSignal> signals,
                  const StationRoutes* table = nullptr);

    [[nodiscard]] bool empty() const noexcept { return tracks_.empty(); }
    // A route's ЭК corrections taken: their tracks found by station and
    // name, those not on the map noted (`notes`, one line each).
    void set_corrections(const EkCorrections& corrections, std::vector<std::string>* notes = nullptr);
    // The line track's number of vector node `node` (0: none, or more
    // than one led onto it).
    [[nodiscard]] std::uint32_t line_number(std::uint32_t node) const;
    // Whether line node `node` is a single line's (single_reach).
    [[nodiscard]] bool single_line(const std::uint32_t node) const { return single_lines_.contains(node); }
    // Whether line node `node` is a stretch of one track trains run both
    // ways on: a single line's whose block signals and entries face both
    // ways. single_line() alone may be a track of a double line too: the
    // other one farther off than single_reach, or with no number.
    [[nodiscard]] bool one_track_line(const std::uint32_t node) const { return one_track_lines_.contains(node); }
    // A line node two stations' tracks led different numbers onto (its
    // number 0): the first number and station, then the other's.
    struct LineConflict {
        std::uint32_t node{};
        std::uint32_t number{}, other{};
        std::string station, other_station;
    };
    [[nodiscard]] const std::vector<LineConflict>& line_conflicts() const noexcept { return line_conflicts_; }
    [[nodiscard]] const std::vector<MapTrack>& tracks() const noexcept { return tracks_; }
    // The map's track of `object` (the signal at its end or on it), else none.
    [[nodiscard]] const MapTrack* track_of(std::uint32_t object) const;
    // The station routes laid (MapRoute): each way a route runs (both but
    // a one-way route's) by each of its paths laid that way.
    [[nodiscard]] const std::vector<MapRoute>& routes() const noexcept { return routes_; }
    // How many routes the table has (laid or not).
    [[nodiscard]] std::size_t table_routes() const noexcept { return table_routes_; }
    // The routes ending at / starting from station track `track`
    // (tracks()), their first paths first.
    [[nodiscard]] std::vector<const MapRoute*> routes_into(std::size_t track) const;
    [[nodiscard]] std::vector<const MapRoute*> routes_out_of(std::size_t track) const;

    // This step's target for track `number` from the front at `offset` on
    // vector node `node` facing `forward`; `passed`: the train signals the
    // front passed this step (as the switches lie). `network`: the one the
    // map was made on (its junctions' MainRoute). The К1s of
    // EkState::branch_requests taken or refused first (EkTarget::branch).
    EkTarget update(EkState& state, const TrackNetwork& network, std::uint32_t node, double offset, bool forward,
                    std::uint32_t number, std::span<const std::uint32_t> passed) const;
    // The target while the entered track's sign is wrong (klub_sign_back();
    // testers 2026-12-28, as the real КЛУБ-У's till it puts the sign right:
    // an even train coming onto 3 entered as ПР has Н3, not Ч3): `target`,
    // update()'s this step, with the entered track's signal for the trains
    // the other way in its place, its back to the train. In a station the
    // one at the track's start as the train comes onto it; on the line the
    // nearest one ahead along the map's way, up to that one of the next
    // station with the track. None ahead (passed already, "без ЭК"):
    // `target` as it is. `state` as update() left it, not changed.
    [[nodiscard]] EkTarget other_way(const EkState& state, const TrackNetwork& network, std::uint32_t node, double offset, bool forward,
                                     std::uint32_t number, EkTarget target) const;
    // The forks of the corrections taken (EkCorrections::branches, the
    // stations on the map).
    [[nodiscard]] const std::map<std::string, EkCorrections::Branches>& branches() const noexcept { return branches_; }

    // The way to the nearest track `number` within the horizon and `beyond`
    // m on past it along MainRoute (empty: no such track ahead).
    [[nodiscard]] EkWay way(const TrackNetwork& network, std::uint32_t node, double offset, bool forward, std::uint32_t number,
                            double beyond = 1500.0) const;
    // The way of the ЭК as update() left `state`: by the table its planned
    // routes from the front (and `beyond` m on past their end along
    // MainRoute), else as above. With the main tracks 1 and 2 entered no
    // switch limits (testers 2026-12-08).
    [[nodiscard]] EkWay way(const EkState& state, const TrackNetwork& network, std::uint32_t node, double offset, bool forward,
                            std::uint32_t number, double beyond = 1500.0) const;
    // Whether a station has routes in the table (the ЭК takes its way by them).
    [[nodiscard]] bool table_station(const std::string& station) const { return table_stations_.contains(station); }

    // A station track's number: its name's leading digits (1 .. 98), else 0.
    [[nodiscard]] static std::uint32_t track_number(std::string_view name);
    // Its park letter (MapTrack::park).
    [[nodiscard]] static std::string track_park(std::string_view name);

    // How far the map's way is looked along, m.
    static constexpr double horizon = 10000.0;
    // A line track's number carried at most this far from its station, m.
    static constexpr double line_carry = 40000.0;
    // A line track of the number entered taken at most this far aside, m.
    static constexpr double line_reach = 200.0;
    // A station end's entry from the other line track taken at most this
    // far from the train's own, m (Игнатово's Ч and ЧД).
    static constexpr double line_entry_reach = 300.0;
    // A line track with no other line track this near it, m, along most of
    // its node: a single line, run both ways.
    static constexpr double single_reach = 25.0;
    // A route's end taken as leading onto the stretch that begins at most
    // this far on, m (the short nodes between).
    static constexpr double stretch_lead = 500.0;

private:
    struct Signal {
        std::uint32_t object{};
        double offset{};
        bool forward = true;
    };
    struct SpanRef {
        std::size_t track{};
        double from{}, to{};
    };
    struct Found {
        bool found = false;
        bool has_target = false;
        std::uint32_t object{};
        double distance{};
        std::size_t signals_before{}; // train signals before the entered track
        // Train signals before the way first turns off MainRoute (a facing
        // junction's other branch) on to the track; 0 where it does not.
        std::size_t signals_before_turn{};
        std::size_t track{};          // the entered track's the way leads onto (tracks_)
        bool passed = false;          // abreast(): the nearest track of the number behind the front
        // along_main(): where the target lies, the way the train runs there
        // (a signal with its back to the train: its place the other way).
        std::uint32_t at_node{};
        double at_offset{};
        bool at_forward = true;
    };
    [[nodiscard]] Found search(const TrackNetwork& network, std::uint32_t node, double offset, bool forward,
                               std::uint32_t number) const;
    // The first train signal along MainRoute from (node, offset, forward),
    // `already` metres on, within the horizon. `against`: on a line track
    // the train runs against the way of (its signals' way known), that way's
    // block signals with their backs to the train and a station's entry
    // facing it (`line_way`'s); elsewhere those facing the train.
    [[nodiscard]] Found along_main(const TrackNetwork& network, std::uint32_t node, double offset, bool forward, double already,
                                   bool strictly_ahead, bool line_way = false, bool as_set = false, bool against = false) const;
    // The front at (node, forward) on a line track against its signals' way.
    [[nodiscard]] bool against_line(std::uint32_t node, bool forward) const;
    // The station track whose span holds (node, offset), else none.
    [[nodiscard]] std::optional<std::size_t> track_at(std::uint32_t node, double offset) const;
    // Track `number` of `station`: its first train signal the way the front
    // at (node, offset, forward) runs, from its point abreast of the front.
    [[nodiscard]] Found abreast(const TrackNetwork& network, std::uint32_t node, double offset, bool forward, const std::string& station,
                                std::uint32_t number, const std::string* park = nullptr) const;
    // `station`'s park `park` has a track `number` (the main ones, 1 and 2:
    // its unlettered tracks too).
    [[nodiscard]] bool in_park(const std::string& station, const std::string& park, std::uint32_t number) const;
    // Line track `number` abreast of the front (within line_reach): its
    // next train signal the way the front runs (`along_main`'s `line_way`:
    // facing as most of its node's signals do, either way on a node where
    // as many face each way, and an entry facing the train; past the line
    // (a station) facing the train; its back to the train only a block
    // signal, no station track's or entry).
    [[nodiscard]] Found line_abreast(const TrackNetwork& network, std::uint32_t node, double offset, bool forward,
                                     std::uint32_t number) const;
    // The place abreast on that line track (at_node, at_offset, at_forward
    // the way the front runs; `distance` the metres up to where it begins),
    // `found` false: none within line_reach.
    [[nodiscard]] Found line_beside(const TrackNetwork& network, std::uint32_t node, double offset, bool forward,
                                    std::uint32_t number) const;
    // The first train signal along MainRoute from (node, offset, forward)
    // that is not `station`'s (its tracks' signals, its entries): the first
    // block signal leaving it, else the next station's entry.
    [[nodiscard]] Found first_block(const TrackNetwork& network, std::uint32_t node, double offset, bool forward,
                                    const std::string& station) const;

    // update() but the К1s: `replan`, a К1 taken (the table's way planned
    // again from the start of the route the train is on).
    [[nodiscard]] EkTarget follow(EkState& state, const TrackNetwork& network, std::uint32_t node, double offset, bool forward,
                                  std::uint32_t number, std::span<const std::uint32_t> passed, bool replan) const;
    // One К1 (EkState::branch_requests): taken (EkState::branch_station,
    // branch_to set) or why not; `out` gets the answer.
    [[nodiscard]] bool branch_command(EkState& state, const TrackNetwork& network, std::uint32_t node, double offset, std::uint32_t number,
                                      EkTarget& out) const;
    // Past a fork station's exit (EkState::branch_past): the train's way
    // since the last step taken, at another station its own place again; and,
    // `turned` (a К1 taken) the route out planned again, the place the map
    // takes for the train's: `at` and the train signals passed, `met`, left
    // as they are or put on the ЭК's line.
    void past_fork(EkState& state, const TrackNetwork& network, const TrackLocation& front, std::uint32_t entered,
                   std::span<const std::uint32_t> passed, double& moved) const;
    void keep_to_line(EkState& state, const TrackNetwork& network, TrackLocation& at, std::uint32_t number, double moved, bool turned,
                      std::vector<std::uint32_t>& met) const;
    // The place `to` m along route `r`, past its end on along MainRoute; the
    // train signals from `from` m on up to there added to `met`. None: the
    // track ends before.
    [[nodiscard]] std::optional<TrackLocation> out_along(const TrackNetwork& network, const MapRoute& r, double from, double to,
                                                         std::vector<std::uint32_t>& met) const;
    // Metres from route `r`'s start to its exit: the last signal along it of
    // its station's tracks, else its first signal, else its start.
    [[nodiscard]] double exit_along(const MapRoute& r) const;
    // The front's metres past the exit of `departure`, a route of `state`'s chain.
    [[nodiscard]] double past_exit(const EkState& state, std::size_t departure) const;
    // The route out onto the line among the table's way's routes of the
    // station its first one is of, that station one of the corrections'
    // branches; else none.
    [[nodiscard]] std::optional<std::size_t> departure_in_chain(const EkState& state) const;
    // Of `from` (routes from one point), those out onto a line toward the
    // neighbour chosen at their station (EkCorrections::branches: К1's in
    // `state`, else its main ones) and those onto its tracks; all where the
    // station has no such entry or none of them leads there. On a line of
    // the corrections (EkState::line) its neighbours there go before the
    // main ones.
    [[nodiscard]] std::vector<std::size_t> toward_chosen(const std::vector<std::size_t>& from, const EkState* state) const;

    // The table's way (update(): table_update; none: not by the table here,
    // the search above). `before`: the route the ЭК had when the number
    // was entered afresh (planned again from its start).
    [[nodiscard]] std::optional<EkTarget> table_update(EkState& state, const TrackNetwork& network, std::uint32_t node, double offset,
                                                       bool forward, std::uint32_t number, std::span<const std::uint32_t> passed,
                                                       std::optional<std::size_t> before) const;
    // The routes from route point `name` of `station` (the table's, not
    // shunting, each by its first path) starting the way `heading` runs.
    [[nodiscard]] std::vector<std::size_t> routes_from(const std::string& station, const std::string& name, double heading) const;
    // Of `candidates` (from one point), the one the ЭК takes for `number`:
    // onto a track of the number (the nearest park's), else by default the
    // even trains' 2, the odd ones' 1 (`parity`), from `track`'s park's track
    // of that number if not from it, else out onto the line (toward_chosen
    // by `state`'s К1).
    [[nodiscard]] std::optional<std::size_t> pick(const std::vector<std::size_t>& candidates, std::uint32_t number, int parity,
                                                  std::optional<std::size_t> track, double heading, const EkState* state = nullptr) const;
    // The trains' direction the routes are for (their parities' sum's sign).
    [[nodiscard]] int parity_of(const std::vector<std::size_t>& routes) const;
    // The line track's number (line_number()) at route `r`'s start or its
    // end, 0 if none there.
    [[nodiscard]] std::uint32_t route_line(const MapRoute& r, bool end) const;
    // A stretch without main track `number` (line_of): line node `node` is
    // one of one track, of another number; route `r` ends at such a one;
    // and the front on a line with that track, under it or abreast.
    [[nodiscard]] bool stretch_lacks(std::uint32_t node, std::uint32_t number) const;
    [[nodiscard]] bool out_onto_lacking(const TrackNetwork& network, const MapRoute& r, std::uint32_t number) const;
    [[nodiscard]] bool stretch_has(const TrackNetwork& network, std::uint32_t node, double offset, bool forward, std::uint32_t number) const;
    // The front's metres along `route`: on its way, else abreast of it
    // (within 150 m, running its way; a little past its ends), else none.
    // `hint`: about where (looked at first); `behind`: how far before its
    // start abreast it may be (m).
    [[nodiscard]] std::optional<double> along_route(const MapRoute& route, const TrackNetwork& network, std::uint32_t node, double offset,
                                                    bool forward, std::optional<double> hint = std::nullopt, double behind = 2.0) const;
    // The routes from where the front is abreast of the nearest one leading
    // onto its station's track of the number entered (or out along it, its
    // own signal still ahead), as EkState::abreast; false:
    // there is none, or the number is in two parks beside.
    bool abreast_of_number(EkState& state, const TrackNetwork& network, std::uint32_t node, double offset, bool forward, std::uint32_t number) const;
    // The ЭК's routes from route point `name` of `station` the way `heading`
    // runs (pick() each, park by park): up to the entered track and the
    // route out of its last park, else out of the station (or as far as
    // there are routes).
    [[nodiscard]] std::vector<std::size_t> plan(const std::string& station, const std::string& name, double heading, std::uint32_t number,
                                                int parity, const EkState* state = nullptr) const;
    // Metres from route `a`'s start to `b`'s (b going on from a's end; some
    // start back on a's track: Краснодар-1's ЧМ1БП => 1А путь 248 m before
    // its signal).
    [[nodiscard]] double join(const MapRoute& a, const MapRoute& b) const;
    // The front's metres along routes planned before, from the first one's
    // start: on one of them or abreast of it, else none.
    [[nodiscard]] std::optional<double> along_chain(const std::vector<std::size_t>& chain, const TrackNetwork& network, std::uint32_t node,
                                                    double offset, bool forward) const;
    // The routes whose ways hold the front (running their way): the one
    // whose first signal the front passed last, else the one it came on last.
    struct OnRoute {
        std::size_t route{};
        double along{};
    };
    [[nodiscard]] std::optional<OnRoute> on_routes(std::uint32_t node, double offset, bool forward) const;
    // Along the train's way (the junctions as set, or MainRoute) from (node,
    // offset, forward), `already` m on: the parts, the train signals facing
    // it and the switches passed off the straight, up to `limit` m or up to
    // `stop` (a place on the way, met running its way: `stopped` its metres).
    struct Walk {
        std::vector<EkWay::Part> parts;
        std::vector<std::pair<std::uint32_t, double>> signals; // object, m
        std::vector<EkWay::Turn> turns;
        std::optional<double> stopped;
    };
    [[nodiscard]] Walk walk(const TrackNetwork& network, std::uint32_t node, double offset, bool forward, double already, double limit,
                            const TrackLocation* stop, bool as_set) const;
    // The first route start ahead along the train's way (the junctions as
    // set), within the horizon: the routes from it the way the train runs
    // and the metres to it; `other`: a station track without the table met
    // first (or the front on one).
    struct Starts {
        std::vector<std::size_t> routes;
        double distance{};
        bool other = false;
    };
    [[nodiscard]] Starts starts_ahead(const TrackNetwork& network, std::uint32_t node, double offset, bool forward) const;

    std::vector<MapTrack> tracks_;
    std::vector<MapRoute> routes_;
    std::size_t table_routes_{};
    std::unordered_map<std::uint32_t, std::vector<Signal>> signals_; // by node, by offset
    std::unordered_map<std::uint32_t, std::vector<SpanRef>> spans_;  // by node
    std::unordered_map<std::uint32_t, std::size_t> signal_track_;    // object -> track
    std::unordered_map<std::uint32_t, MapSignal> signal_place_;      // object -> where it stands
    std::unordered_map<std::uint32_t, std::string> signal_entry_;    // object -> the station it enters
    std::set<std::pair<std::string, std::uint32_t>> station_numbers_;
    std::set<std::tuple<std::string, std::string, std::uint32_t>> park_numbers_; // station, park, number
    std::set<std::uint32_t> numbers_;
    // EkCorrections: the codes, and a station's tracks a number entered
    // leads along (station, number entered -> tracks_ indices).
    std::map<std::uint32_t, std::uint32_t> codes_;
    std::map<std::pair<std::string, std::uint32_t>, std::set<std::size_t>> corrected_;
    std::map<std::string, EkCorrections::Branches> branches_; // station -> its forks
    // The lines between neighbouring stations as the routes out onto them
    // find them (MapRoute::toward): (from, to) -> the parts of the nodes
    // from the one's line ends up to the other, every way that leads there.
    struct NodePart {
        std::uint32_t node{};
        double from{}, to{}; // from <= to
    };
    std::map<std::pair<std::string, std::string>, std::vector<NodePart>> stretches_;
    // The corrections' lines taken: the number entered, the code it is on
    // the line (past any that can be entered; in codes_ and, by the
    // station's list, in corrected_), each station's neighbours on it; and
    // where a train is on it: its stretches either way, its stations'
    // routes and tracks the way that leads on to a neighbour.
    struct OwnLine {
        std::uint32_t number{};
        std::uint32_t code{};
        std::map<std::string, std::vector<std::string>> neighbours;
    };
    static constexpr std::uint32_t line_codes = 1000;
    std::vector<OwnLine> own_lines_;
    struct LinePlace {
        std::size_t line{};
        double from{}, to{};
        bool forward = true, back = true; // the ways along the node it is for
    };
    std::unordered_map<std::uint32_t, std::vector<LinePlace>> line_places_; // by node
    // `code_of`: `line` is another's by a code that means its number, this.
    void take_line(const EkCorrections::Line& line, std::vector<std::string>* notes, std::uint32_t code_of = 0);
    // The line of own number `entered` the front is on, running on along it.
    [[nodiscard]] std::optional<std::size_t> own_line_at(std::uint32_t node, double offset, bool forward, std::uint32_t entered) const;
    // The number the ЭК goes by for `entered`: the code of the line `state`
    // is on, else itself.
    [[nodiscard]] std::uint32_t entered_as(const EkState& state, std::uint32_t entered) const;
    // A number entered as the lines and the main tracks' rules take it (a
    // code's number, else itself).
    [[nodiscard]] std::uint32_t line_of(std::uint32_t entered) const;
    // Whether station track `t` is one number `entered` leads along: a
    // correction's, else one of the number.
    [[nodiscard]] bool answers(std::size_t t, std::uint32_t entered) const;
    [[nodiscard]] bool station_has(const std::string& station, std::uint32_t entered) const;
    // A number the ЭК takes (0 and 99 on, but codes, not).
    [[nodiscard]] bool takes(std::uint32_t entered) const;
    // The lines' tracks: vector node -> number (0: more than one), and
    // their points every 10 m by 64 m cells.
    struct LinePoint {
        std::uint32_t node{};
        double offset{};
    };
    std::unordered_map<std::uint32_t, std::uint32_t> line_numbers_;
    std::vector<LineConflict> line_conflicts_;
    std::unordered_map<std::uint32_t, int> line_ways_; // line node -> its signals' way: 1 forward, -1 back (most of them)
    std::unordered_map<std::uint32_t, bool> single_lines_; // line nodes of a single line (single_reach), true
    std::set<std::uint32_t> one_track_lines_;              // those of them one_track_line() says
    std::unordered_map<std::uint64_t, std::vector<LinePoint>> line_cells_;
    // The table's routes (first paths, not shunting): by their start point
    // (station, name), by the nodes their ways cross, by the node they start
    // on; the stations that have them.
    std::map<std::pair<std::string, std::string>, std::vector<std::size_t>> from_point_;
    std::unordered_map<std::uint32_t, std::vector<std::size_t>> route_nodes_;
    std::unordered_map<std::uint32_t, std::vector<std::size_t>> start_nodes_;
    std::set<std::string> table_stations_;
};

} // namespace openrts::simulation
