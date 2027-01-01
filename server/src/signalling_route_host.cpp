// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The interlocking on the server's own route (include/openrts/server/signalling_route_host.hpp).

#include <openrts/server/signalling_route_host.hpp>

#include "signalling_cases.hpp"
#include "signalling_history.hpp"
#include "signalling_lights.hpp"

#include <openrts/server/signalling_compare.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/etsng/etsng.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/net/v2/signalling.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/server/train_sheets.hpp>
#include <openrts/signalling/case_file.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/chain.hpp>
#include <openrts/signalling/coding.hpp>
#include <openrts/signalling/crossing_watch.hpp>
#include <openrts/signalling/explain.hpp>
#include <openrts/signalling/group_signals.hpp>
#include <openrts/signalling/hump_ground.hpp>
#include <openrts/signalling/occupancy.hpp>
#include <openrts/signalling/review.hpp>
#include <openrts/signalling/route_line.hpp>
#include <openrts/signalling/sim/room.hpp>
#include <openrts/signalling/variants.hpp>
#include <openrts/signalling/way.hpp>
#include <openrts/signalling/world.hpp>
#include <openrts/simulation/crossings.hpp>
#include <openrts/simulation/train_route.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <ctime>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>

namespace openrts::server {

namespace sg = signalling;
namespace sim = signalling::sim;
using ui::tr;
using ui::trf;

namespace {

constexpr double day_s = 86400.0;
constexpr double tick_s = 0.1;        // the World's tick, of game time
constexpr int ticks_a_step = 20;      // no more in one step of the server: a long step does not run the line after it
constexpr std::uint32_t no_branch = 0xFFFFFFFFu;
constexpr double seat_kept_s = 60.0;  // a seat waits that long for its console to come back
constexpr double people_period_s = 0.5;
constexpr double crossings_period_s = 0.2; // of game time: the level crossings looked at
constexpr std::uint64_t direction_again = 50; // ticks: a stretch's direction a way waits for is asked again

[[nodiscard]] bool permissive(const sg::Aspect a) {
    return a != sg::Aspect::red && a != sg::Aspect::blue && a != sg::Aspect::off;
}

[[nodiscard]] double ms_since(const std::chrono::steady_clock::time_point from) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}

} // namespace

struct SignallingRouteHost::Impl : GameServer::RouteSystem {
    GameServer& game;
    simulation::TrackNetwork& network;
    simulation::SignalSystem* signals = nullptr;
    std::filesystem::path data;

    std::string route; // its folder's name

    std::shared_ptr<const sg::RouteLine> line;
    // The line as the consoles take it, and its room: the interlocking (the room's simulator
    // keeps the World, its field given here), the seats, each console's session.
    std::shared_ptr<const sim::Line> console_line;
    std::unique_ptr<sim::Room> room;
    // The last minutes of the line; the World tells it of all that comes to it.
    std::unique_ptr<SignallingHistory> history;
    bool history_on = true;
    // The cases people report, and what else is made of the history beside the step: who waits for each.
    std::unique_ptr<SignallingCases> cases;
    struct CaseWaits {
        enum class Who : std::uint8_t { server, console, player };
        Who who = Who::server;
        std::uint32_t user = 0;
        std::string what; // the signal, for the journal and a player's answer
    };
    std::map<std::uint64_t, CaseWaits> case_waits;
    std::uint64_t case_ticket = 0;
    std::string corrections_hash; // of the route's file of corrections
    // The route's signals beside the interlocking's; null: not compared. After the room: it looks at its World.
    std::unique_ptr<SignallingCompare> comparison;
    // The zones the map's signalling file names: their signals lit by the interlocking (null: no file, no zone).
    std::unique_ptr<SignallingLights> lights;
    // The hump signals lit by the interlocking where no zone has them: the map's own script knows no light a ДСПГ asks for.
    std::unique_ptr<SignallingLights> hump_lights;
    std::vector<std::shared_ptr<const sg::HumpGround>> grounds; // of the line's humps
    // What is coded in the rails there, and the sections it says it of: those of the zones openRTS lights, 0 the others.
    std::unique_ptr<sg::Coding> coding;
    std::vector<char> coded_sections;
    std::vector<GameServer::TrainRails> rails; // the trains' ends on them, as told
    std::unique_ptr<sg::OccupancyBuilder> occupancy;
    sg::Field field;
    std::vector<sim::LineTrain> trains;
    std::map<std::uint32_t, double> train_speeds; // m/s, of `trains`
    std::map<std::uint32_t, sg::SignalId> pushed; // the trains that have come up a hump under its lit signal, that one
    std::vector<std::uint32_t> tail_first;        // those that run with their first car behind
    std::map<std::uint32_t, std::vector<sim::TrainWork>> works; // by train: where its cars go
    TrainSheets sheets; // the trains' cars and locomotives, for the consoles' cards
    std::map<std::string, std::string> station_codes; // the ЕСР codes on the platforms' markers and of the map's author, by sg::station_key
    std::map<std::uint32_t, std::size_t> sheet_cars; // by train: how many cars it had when `sheets` looked at it last
    double sheets_at = -1.0; // when they all were, seconds after the session's start
    double clock = 0.0, people_at = 0.0; // real seconds
    std::map<std::uint32_t, double> gone; // a console's user who went: when
    std::uint64_t sent = 0, sent_bytes = 0, taken = 0;
    std::string consoles_note; // why the consoles get no line; empty: they do
    // The game's handler of the consoles' messages outlives the host by a moment as the session goes.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    std::vector<sg::TrainPlace> places;
    // The level crossings with no place on the interlocking's graph, for the consoles: the game's rule closes
    // them. Null: it has them all.
    std::unique_ptr<sg::CrossingWatch> crossings;
    std::vector<std::uint8_t> crossings_told; // each one's state for the players
    std::vector<simulation::CrossingTrain> crossing_trains;
    double crossings_s = 0.0; // game time since `crossings` was looked at
    double pending_s = 0.0;     // game time not yet ticked
    std::int64_t start_s = 0;   // the game's clock at tick 0
    double built_ms = 0.0;

    // A switch and the game's junction.
    struct Point {
        std::uint32_t junction = 0;
        std::uint32_t plus = no_branch, minus = no_branch; // the junction's branches
        bool locked_here = false; // locked in the game by this host
        bool stuck = false;       // the game would not take the interlocking's position: no control
        bool trailed = false;     // run through: no control until the train is off it
        bool on_hump = false;     // thrown between two cuts
        std::uint64_t asked = 0;  // the throw asked for the game's change: its command
        [[nodiscard]] bool bound() const { return plus != no_branch && minus != no_branch; }
    };
    std::vector<Point> points;
    // A signal and its RTS unit.
    struct Lamp {
        std::optional<std::uint32_t> unit;
        std::uint8_t opened = 0; // by this host: 1 the unit open, 2 an aspect held (the white, the invitation)
        bool pinned = false;     // open in the interlocking, its unit held at the dispatcher's own pick
    };
    std::vector<Lamp> lamps;
    std::size_t lamps_bound = 0, points_bound = 0;
    // The game's train signals on the ways of the train routes that the interlocking has no signal
    // for (find_unnamed): by RouteId, their units. And those a route has open.
    std::vector<std::vector<std::uint32_t>> on_way;
    std::size_t on_ways = 0;
    struct AlongOpen {
        sg::RouteInstanceId route = sg::RouteInstanceId::none;
        std::uint32_t unit = 0;
    };
    std::vector<AlongOpen> along_open;
    // The map console's picks: a signal by its item of the track database, a switch by its junction.
    std::map<std::uint32_t, std::function<void(std::uint32_t, std::string)>> local; // the consoles attached by hand (the tests')
    std::map<std::uint32_t, sg::SignalId> by_item;
    std::map<std::uint32_t, sg::SwitchId> by_junction;
    std::vector<char> edge_taken, section_taken;
    std::vector<std::vector<std::pair<std::uint32_t, sg::RouteBinding::Span>>> edge_pieces; // by edge: the game's track under it
    std::vector<sg::SignalId> signals_changed;

    std::map<std::uint64_t, std::string> asked; // the server's console's commands not yet answered: what they were

    // One route system (GameServer::RouteSystem): the server's own ways and what the interlocking
    // was asked for each. A way's route asked and not yet answered is `pending`; answered, it is an
    // instance of the interlocking's. A way given up before the answer came: its command is an
    // `orphan`, the route is cancelled as its answer comes.
    struct WayAsked {
        std::string label;                                           // «поезд 2001» / «маршрут № 3»
        std::vector<std::pair<std::uint64_t, sg::RouteId>> pending;  // the command, its route
        std::vector<sg::RouteInstanceId> instances;
        std::vector<sg::RouteInstanceId> shared; // stood already when it was asked: another way's, a dispatcher's
    };
    std::map<std::uint32_t, WayAsked> ways;
    std::map<std::uint64_t, std::uint32_t> way_commands; // a route's command: its way
    std::set<std::uint64_t> orphans;
    // A stretch's track a way's departure waits for the direction of: asked again while it waits.
    struct Turn {
        sg::StretchId stretch = sg::StretchId::none;
        std::uint8_t track = 0;
        std::int8_t dir = +1;
        std::uint32_t way = 0;
        std::uint64_t again = 0; // the tick to ask at
    };
    std::vector<Turn> turns;
    std::set<std::uint32_t> units_owned;
    // Who asks the ways now (GameServer::RouteOrigin); empty: the server itself.
    std::string origin;
    bool applying = false; // this host sets the game's junction: not a throw to ask of itself
    std::uint64_t steps = 0, ticks = 0, uncertain = 0;
    double step_ms_sum = 0.0, step_ms_max = 0.0;

    Impl(GameServer& g, simulation::TrackNetwork& n) : game(g), network(n) {}

    [[nodiscard]] const sg::Infrastructure& infra() const { return *line->infra; }
    [[nodiscard]] const sg::World& world() const { return room->simulator().world(); }
    [[nodiscard]] const sg::State& state() const { return world().state(); }

    // The game's switch as the interlocking names it; nothing: on neither of its two ways.
    [[nodiscard]] std::optional<bool> game_minus(const Point& p) const {
        const auto* j = network.junction(p.junction);
        if (!j || !p.bound()) return std::nullopt;
        if (j->selected == p.minus) return true;
        if (j->selected == p.plus) return false;
        return std::nullopt;
    }
    bool set_game(Point& p, const bool minus) {
        std::string error;
        applying = true;
        const bool ok = game.set_junction(p.junction, minus ? p.minus : p.plus, std::nullopt, error, p.on_hump);
        applying = false;
        return ok;
    }

    void bind() {
        const auto& in = infra();
        const auto& b = line->binding;
        points.assign(in.switches.size(), {});
        for (std::size_t i = 0; i < in.switches.size() && i < b.switch_junction.size(); ++i) {
            auto& p = points[i];
            p.junction = b.switch_junction[i];
            const auto branches = sg::switch_branches(network, b, i);
            if (!branches) continue;
            p.plus = (*branches)[0];
            p.minus = (*branches)[1];
            ++points_bound;
            by_junction.emplace(p.junction, static_cast<sg::SwitchId>(i));
            // The points lie where the game has them (a trap switch goes to its normal position by itself in a minute).
            if (const auto minus = game_minus(p)) room->simulator().set_switch(static_cast<sg::SwitchId>(i), *minus);
        }
        for (const auto& h : in.humps)
            for (const auto& t : h.tracks)
                for (const auto& w : t.way) points[ix(w.sw)].on_hump = true;
        lamps.assign(in.signals.size(), {});
        for (std::size_t i = 0; i < in.signals.size() && i < b.signal_items.size(); ++i)
            if (in.signals[i].station != sg::StationId::none)
                for (const auto item : b.signal_items[i]) by_item.emplace(item, static_cast<sg::SignalId>(i));
        if (signals && signals->dispatched()) {
            for (std::size_t i = 0; i < in.signals.size() && i < b.signal_items.size(); ++i) {
                const auto& s = in.signals[i];
                // The automatic block's stay their scripts'.
                if (s.kind == sg::SignalKind::block || s.als_only || s.station == sg::StationId::none) continue;
                for (const auto item : b.signal_items[i]) {
                    if (const auto unit = signals->unit_of_item(item)) {
                        lamps[i].unit = unit;
                        units_owned.insert(*unit);
                        ++lamps_bound;
                        break;
                    }
                }
            }
        }
        find_unnamed();
        edge_taken.assign(in.edges.size(), 0);
        section_taken.assign(in.sections.size(), 0);
        edge_pieces.assign(in.edges.size(), {});
        for (const auto& [node, pieces] : line->binding.pieces)
            for (const auto& p : pieces)
                if (p.edge < edge_pieces.size()) edge_pieces[p.edge].emplace_back(node, p);
    }

    // A train signal without a name stands on some routes' ways: on Kuban the cab signal's board
    // (T_Head_ALSO, no lamps) at the station's border where a stretch without masts begins, manual in
    // the route database. The interlocking leaves such a one out, so its departure opened the exit
    // signal alone and the block behind it had the code of a closed signal, КЖ (testers 2026-12-26:
    // Староминская-Тимашевская to Албаши; seven such places on Kuban). A train route opens them with
    // its own signal. Only those on the route's locked edges, facing its way; not a mast's second unit
    // beside a signal the interlocking has (it would light a closed one).
    void find_unnamed() {
        on_way.assign(infra().routes.size(), {});
        on_ways = 0;
        if (!signals || !signals->dispatched()) return;
        const auto& in = infra();
        const auto& b = line->binding;
        constexpr double beside_m = 10.0;
        std::set<std::uint32_t> known;
        for (const auto& items : b.signal_items)
            for (const auto item : items)
                if (const auto unit = signals->unit_of_item(item)) known.insert(*unit);
        const auto& heads = signals->heads();
        std::map<std::pair<std::uint32_t, bool>, std::vector<double>> known_at;
        for (const auto& h : heads) {
            const auto unit = h.placed ? signals->unit_of_item(h.track_item) : std::nullopt;
            if (unit && known.contains(*unit)) known_at[{h.node, h.forward}].push_back(h.offset);
        }
        std::map<std::pair<std::uint32_t, std::int8_t>, std::vector<std::uint32_t>> by_edge; // the edge and the way it faces
        std::set<std::uint32_t> found;
        for (const auto& h : heads) {
            if (!h.placed || !h.type || h.type->function != formats::SignalFunction::normal) continue;
            // A train's: its type can tell it to go on (not a shunting signal's red and white, a stop or a way marker).
            if (std::none_of(h.type->aspects.begin(), h.type->aspects.end(), [](const auto& a) { return a.aspect >= formats::SignalAspect::approach_1; })) continue;
            const auto unit = signals->unit_of_item(h.track_item);
            if (!unit || known.contains(*unit) || found.contains(*unit)) continue;
            const auto pieces = b.pieces.find(h.node);
            if (pieces == b.pieces.end()) continue;
            const auto span = std::find_if(pieces->second.begin(), pieces->second.end(),
                                           [&](const sg::RouteBinding::Span& s) { return h.offset >= s.from && h.offset <= s.to; });
            if (span == pieces->second.end()) continue;
            const auto beside = known_at.find({h.node, h.forward});
            if (beside != known_at.end() && std::any_of(beside->second.begin(), beside->second.end(), [&](const double at) { return std::abs(at - h.offset) < beside_m; })) continue;
            found.insert(*unit);
            by_edge[{span->edge, span->forward == h.forward ? std::int8_t{+1} : std::int8_t{-1}}].push_back(*unit);
        }
        std::set<std::uint32_t> used;
        for (std::size_t r = 0; r < in.routes.size(); ++r) {
            const auto& route = in.routes[r];
            if (route.kind != sg::RouteKind::train) continue;
            for (std::size_t i = 0; i < route.path.size(); ++i)
                if (const auto it = by_edge.find({route.path[i], static_cast<std::int8_t>(route.dir_at(i))}); it != by_edge.end()) {
                    on_way[r].insert(on_way[r].end(), it->second.begin(), it->second.end());
                    used.insert(it->second.begin(), it->second.end());
                }
        }
        on_ways = used.size();
    }

    // They open with the route's signal and stay open till the train's head is past them (their units
    // close by themselves) or the route is given up; the route's own signal closes long before that.
    void open_along(const sg::SignalId signal) {
        const auto* inst = state().from_signal(infra(), signal);
        if (!inst) return;
        for (const auto unit : on_way[ix(inst->route)]) {
            if (signals->unit_mode(unit) != simulation::UnitMode::manual || signals->unit_pinned(unit)) continue;
            signals->set_unit_mode(unit, simulation::UnitMode::open);
            along_open.push_back({inst->id, unit});
        }
    }
    void close_along() {
        std::erase_if(along_open, [&](const AlongOpen& a) {
            const auto* inst = state().instance(a.route);
            if (inst && inst->phase != sg::Phase::cancelling && inst->phase != sg::Phase::ended && inst->phase != sg::Phase::refused) return false;
            if (signals->unit_mode(a.unit) == simulation::UnitMode::open) signals->set_unit_mode(a.unit, simulation::UnitMode::manual);
            return true;
        });
    }

    // The hump signals no zone of the map's file has.
    void light_humps(const std::vector<sg::SignallingZone>& zones) {
        if (!signals || !signals->dispatched()) return;
        sg::SignallingZone own;
        own.name = "hump";
        for (const auto& hump : infra().humps)
            for (const auto& a : hump.approaches)
                if (std::none_of(zones.begin(), zones.end(), [&](const sg::SignallingZone& z) { return std::find(z.signals.begin(), z.signals.end(), a.signal) != z.signals.end(); }))
                    own.signals.push_back(a.signal);
        if (own.signals.empty()) return;
        std::sort(own.signals.begin(), own.signals.end());
        hump_lights = std::make_unique<SignallingLights>(world(), line->binding, *signals, std::vector<sg::SignallingZone>{std::move(own)},
                                                         [this](const std::string& text) { game.log_line(trf("signalling: %s", text.c_str())); });
        hump_lights->set(0, true);
    }

    void say(const sg::StationId station, const std::string& text) {
        if (station != sg::StationId::none) game.log_line(trf("signalling, %s: %s", infra().at(station).name.c_str(), text.c_str()));
        else game.log_line(trf("signalling: %s", text.c_str()));
    }

    // What a cancel of a route takes, by name: of a compound route those after it too.
    std::string cancelled(const sg::RouteInstanceId id) const {
        const auto& state = world().state();
        sg::RouteChain routes;
        for (const auto one : state.cancelled_with(id)) routes.push_back(state.instance(one)->route);
        return sg::chain_name(infra(), routes);
    }

    std::uint64_t submit(sg::CommandBody body, std::string what = {}) {
        const auto id = room->simulator().submit(sg::Actor{0, 0, sg::Role::server, {}}, std::move(body));
        if (!what.empty()) asked.emplace(id, std::move(what));
        return id;
    }

    // 1: what the game has, for the next ticks.
    void read_field() {
        const auto& in = infra();
        places.clear();
        trains.clear();
        train_speeds.clear();
        tail_first.clear();
        crossing_trains.clear();
        uncertain = 0;
        for (const auto& t : game.train_places()) {
            sim::LineTrain row;
            row.id = t.id;
            if (t.number != 0) row.number = std::to_string(t.number);
            row.who = t.by_server ? sim::LineTrain::Who::server : !t.driver.empty() ? sim::LineTrain::Who::player : sim::LineTrain::Who::nobody;
            if (!t.by_server) row.driver = t.driver;
            row.state = t.silent ? sim::LineTrain::State::unknown : t.stands ? sim::LineTrain::State::stands : sim::LineTrain::State::runs;
            row.speed_kmh = static_cast<std::int32_t>(std::lround(t.speed * 3.6));
            row.length_m = static_cast<std::int32_t>(std::lround(t.length));
            row.mass_t = static_cast<std::int32_t>(std::lround(t.mass / 1000.0));
            row.axles = static_cast<std::int32_t>(t.axles);
            row.cars = static_cast<std::int32_t>(t.cars);
            row.engines = static_cast<std::int32_t>(t.engines);
            row.loco = t.loco;
            if (const auto it = works.find(t.id); it != works.end()) row.works = it->second;
            trains.push_back(std::move(row));
            train_speeds[t.id] = t.speed;
            if (t.rear_first) tail_first.push_back(t.id);
            if (crossings && !t.spans.empty()) {
                const auto& tail = t.spans.front();
                const auto& head = t.spans.back();
                crossing_trains.push_back({.id = t.id,
                                           .speed = static_cast<float>(t.stands ? 0.0 : t.rear_first ? -t.speed : t.speed),
                                           .length = t.length,
                                           .front = simulation::CrossingTrain::End{head.node, head.forward ? head.high : head.low, head.forward},
                                           .rear = simulation::CrossingTrain::End{tail.node, tail.forward ? tail.low : tail.high, tail.forward}});
            }
            sg::TrainPlace p;
            p.train = static_cast<sg::TrainId>(t.id);
            if (t.number != 0) p.number = std::to_string(t.number);
            p.kind = sg::train_kind_of_number(t.number, t.subtype == 1 ? std::uint8_t{0} : t.subtype == 2 ? std::uint8_t{1} : std::uint8_t{4});
            p.standing = t.stands;
            p.rear_first = t.rear_first;
            p.certain = !t.silent;
            if (t.silent) ++uncertain;
            p.spans.reserve(t.spans.size());
            for (const auto& s : t.spans) p.spans.push_back({s.node, s.low, s.high, s.forward});
            trains.back().kind = p.kind;
            places.push_back(std::move(p));
        }
        occupancy->build(places, field);
        // Each train's place and way, as the field has it (its extents come in the places' order; a
        // train off the line's track has none).
        for (const auto& e : field.extents)
            for (auto& row : trains)
                if (row.id == static_cast<std::uint64_t>(e.train)) {
                    row.dir = e.dir;
                    if (e.edges.empty()) continue;
                    row.section = in.edges[e.edges.front()].section;
                    row.at_mm = e.at_mm;
                }
        room->set_trains(trains);
        std::fill(edge_taken.begin(), edge_taken.end(), char{0});
        std::fill(section_taken.begin(), section_taken.end(), char{0});
        for (const auto& e : field.extents)
            for (const auto edge : e.edges) {
                edge_taken[edge] = 1;
                section_taken[ix(in.edges[edge].section)] = 1;
            }
        field.thrown.clear();
        field.run_through.clear();
        field.no_control.clear();
        const auto& st = state();
        for (std::size_t i = 0; i < points.size(); ++i) {
            auto& p = points[i];
            if (!p.bound()) continue;
            const auto id = static_cast<sg::SwitchId>(i);
            const auto& sw = in.switches[i];
            const auto& s = st.switches[i];
            const bool under_train = sw.section != sg::SectionId::none && section_taken[ix(sw.section)] != 0;
            if (p.trailed && !under_train) p.trailed = false; // the train is off it: its control is back, where the wheels left it
            if (p.trailed) field.run_through.push_back(id);
            if (p.stuck) field.no_control.push_back(id);
            const auto now = game_minus(p);
            if (!now || p.asked != 0 || p.stuck || s.position == sg::Position::moving) continue;
            if (*now == s.minus) continue;
            // The game has it the other way: not the interlocking's doing.
            const auto way = *now ? sw.minus : sw.plus;
            if (under_train && way < edge_taken.size() && edge_taken[way] != 0) {
                // A train on the way it now leads to: run through.
                if (!p.trailed) {
                    p.trailed = true;
                    field.run_through.push_back(id);
                }
                field.thrown.emplace_back(id, *now);
            } else if (under_train) {
                // Thrown under a train (the game's switch going back to its rest behind a tail): it stays.
                (void)set_game(p, s.minus);
            } else {
                p.asked = submit(sg::ThrowSwitch{id, *now, false});
            }
        }
    }

    // The cars on each hump and its tracks (signalling/hump.hpp), from the field just read.
    void read_humps() {
        const auto& in = infra();
        for (std::size_t h = 0; h < in.humps.size(); ++h) {
            const auto& hump = in.humps[h];
            const auto mine = [&](const sg::SectionId sec) {
                return std::binary_search(hump.sections.begin(), hump.sections.end(), sec) ||
                       std::any_of(hump.approaches.begin(), hump.approaches.end(), [&](const sg::Hump::Approach& a) { return a.section == sec; });
            };
            sg::HumpCars cars;
            std::vector<double> on_track(hump.tracks.size(), 0.0), metres(hump.tracks.size(), 0.0);
            for (const auto& e : field.extents) {
                if (e.edges.empty() || std::none_of(e.edges.begin(), e.edges.end(), [&](const std::uint32_t edge) { return mine(in.edges[edge].section); })) continue;
                const auto row = std::find_if(trains.begin(), trains.end(), [&](const sim::LineTrain& t) { return t.id == static_cast<std::uint64_t>(e.train); });
                const auto* body = game.train_body(static_cast<std::uint32_t>(e.train));
                if (row == trains.end() || !body || body->cars().empty()) continue;
                const bool rear_first = std::find(tail_first.begin(), tail_first.end(), static_cast<std::uint32_t>(e.train)) != tail_first.end();
                const bool ahead = e.dir == hump.dir; // its leading end is the one farther down
                sg::HumpCars::Body b;
                b.lead = (ahead != rear_first ? body->cars().front() : body->cars().back()).id.value;
                b.standing = e.standing;
                b.engine = row->engines > 0;
                b.cars = std::max(0, row->cars - row->engines);
                b.speed_kmh = row->speed_kmh;
                if (h < grounds.size()) {
                    std::vector<sg::HumpGround::Lie> under;
                    for (std::size_t i = 0; i < e.edges.size(); ++i) {
                        const auto k = ahead ? i : e.edges.size() - 1 - i;
                        if (k < e.covers.size()) under.push_back({e.edges[k], std::min(e.covers[k][0], e.covers[k][1]), std::max(e.covers[k][0], e.covers[k][1])});
                        else under.push_back({e.edges[k], 0, in.edges[e.edges[k]].length_mm});
                    }
                    const auto half = [](const simulation::CarState& car) { return static_cast<std::int32_t>(std::lround(car.definition ? car.definition->length * 500.0f : 0.0f)); };
                    const auto& first = body->cars().front();
                    const auto& last = body->cars().back();
                    b.reaches = grounds[h]->reaches(under, half(ahead != rear_first ? first : last), half(ahead != rear_first ? last : first));
                    if (const auto it = train_speeds.find(static_cast<std::uint32_t>(e.train)); it != train_speeds.end()) b.speed = ahead ? it->second : -it->second;
                    b.front = {under.front().edge, hump.dir > 0 ? under.front().high : under.front().low};
                    b.tail = {under.back().edge, hump.dir > 0 ? under.back().low : under.back().high};
                    const auto& list = body->cars();
                    for (std::size_t i = 0; i < list.size() && b.wagons.size() < hump_wagons; ++i) {
                        const auto& car = list[ahead != rear_first ? i : list.size() - 1 - i];
                        if (!car.definition || car.definition->engine) break;
                        b.wagons.push_back(running_of(*car.definition, car));
                    }
                }
                double covered = 0.0;
                std::vector<std::pair<std::size_t, double>> here;
                for (std::size_t i = 0; i < e.edges.size(); ++i) {
                    const auto k = ahead ? i : e.edges.size() - 1 - i;
                    const auto sec = in.edges[e.edges[k]].section;
                    const double length = k < e.covers.size() ? std::abs(e.covers[k][1] - e.covers[k][0]) : in.edges[e.edges[k]].length_mm;
                    covered += length;
                    for (std::size_t t = 0; t < hump.tracks.size(); ++t) {
                        if (hump.tracks[t].section != sec) continue;
                        here.emplace_back(t, length);
                        const auto& edges = in.at(sec).edges;
                        const auto place = std::find(edges.begin(), edges.end(), e.edges[k]);
                        if (place == edges.end()) continue;
                        const auto fives = [](const std::int32_t mm) { return static_cast<std::int32_t>(std::lround(mm / 5000.0)) * 5; };
                        const auto a = k < e.covers.size() ? std::min(e.covers[k][0], e.covers[k][1]) : 0;
                        const auto to = k < e.covers.size() ? std::max(e.covers[k][0], e.covers[k][1]) : in.edges[e.edges[k]].length_mm;
                        cars.lying.push_back({.track = static_cast<std::uint16_t>(t),
                                              .edge = static_cast<std::uint16_t>(place - edges.begin()),
                                              .from = fives(a),
                                              .to = std::max(fives(to), fives(a) + 5),
                                              .rolling = !e.standing});
                    }
                    if (std::find(b.sections.begin(), b.sections.end(), sec) == b.sections.end()) b.sections.push_back(sec);
                }
                for (const auto& [t, length] : here) {
                    if (covered > 0.0) on_track[t] += static_cast<double>(b.cars) * length / covered;
                    if (row->cars > 0) metres[t] += length / 1000.0 * b.cars / row->cars; // without the locomotives
                }
                cars.bodies.push_back(std::move(b));
            }
            for (const auto n : on_track) cars.on_track.push_back(static_cast<std::int32_t>(std::lround(n)));
            for (const auto n : metres) cars.metres.push_back(static_cast<std::int32_t>(std::lround(n)));
            room->set_hump_cars(h, std::move(cars));
        }
    }

    // A car on a hump: how it runs, as the game reckons it. An empty one is told by what an axle of it bears.
    static constexpr std::size_t hump_wagons = 80; // of a train, from its end down the hump
    [[nodiscard]] static sg::HumpCars::Car running_of(const formats::WagonDefinition& wagon, const simulation::CarState& state) {
        sg::HumpCars::Car car{.mass = std::max(1.0f, wagon.mass), .length = wagon.length};
        car.wheelbase = (state.bogie_ahead > 0.0f ? state.bogie_ahead : wagon.length * 0.35f) + (state.bogie_behind > 0.0f ? state.bogie_behind : wagon.length * 0.35f);
        const int axles = wagon.wheels >= 8 ? wagon.wheels / 2 : wagon.wheels > 0 ? wagon.wheels : 4; // as train_places counts them
        car.empty = car.mass <= 7500.0f * static_cast<float>(axles);
        for (std::size_t v = 0; v < car.drag.size(); ++v) car.drag[v] = simulation::running_resistance(wagon, static_cast<float>(v));
        return car;
    }

    void ground_humps() {
        if (infra().humps.empty()) return;
        const auto retarders = sg::retarder_places(network, infra(), line->binding);
        struct Lies {
            std::uint32_t node = 0;
            sg::RouteBinding::Span span;
        };
        std::unordered_map<std::uint32_t, Lies> lies; // by edge
        for (const auto& [node, spans] : line->binding.pieces)
            for (const auto& s : spans) lies.emplace(s.edge, Lies{node, s});
        // The height as the cars have it, by the game's g; a curve takes 7 N·m/kg by its radius (simulation::Train::step).
        const auto shape = [&](const std::uint32_t edge, const std::int32_t at) -> sg::HumpGround::Shape {
            const auto it = lies.find(edge);
            if (it == lies.end()) return {};
            const auto& s = it->second.span;
            const double share = static_cast<double>(at) / std::max(1, infra().edges[edge].length_mm);
            const simulation::TrackTraveller place(network, it->second.node, s.from + (s.to - s.from) * (s.forward ? share : 1.0 - share), true);
            sg::HumpGround::Shape out{.height = static_cast<float>(10.0 * place.pose().y), .curve = 0.0f};
            if (const auto* node = network.node(place.node()); node && place.section() < node->sections.size())
                if (const auto* definition = node->sections[place.section()].definition; definition && definition->curved && definition->radius > 0.0) out.curve = static_cast<float>(7.0 / definition->radius);
            return out;
        };
        const auto held = [&](const sg::SwitchId sw) {
            const auto* node = ix(sw) < points.size() ? network.node(points[ix(sw)].junction) : nullptr;
            return node && node->shape ? static_cast<double>(node->shape->clearance_distance) : 0.0;
        };
        for (std::size_t h = 0; h < infra().humps.size(); ++h) {
            grounds.push_back(std::make_shared<const sg::HumpGround>(infra(), infra().humps[h], retarders, shape, held));
            room->set_hump_ground(h, grounds.back());
        }
    }

    // The codes of the humps' stations: their printed sheets have them.
    void code_humps() {
        for (std::size_t h = 0; h < infra().humps.size(); ++h)
            if (const auto it = station_codes.find(sg::station_key(infra().at(infra().humps[h].station).name)); it != station_codes.end()) room->set_hump_code(h, it->second);
    }

    // What the humps ask of the game: the retarders' force, the coupling after a cut opened past the crest.
    void work_humps() {
        for (const auto& b : room->take_braked()) {
            std::string error;
            if (!game.set_retarder(b.retarder, -1, static_cast<float>(b.percent), error)) game.log_line(trf("signalling: %s", error.c_str()));
        }
        for (const auto& u : room->take_uncouples()) uncouple(u);
        push_trains();
    }
    // A train the server drives (TRAFFIC) goes up to a hump as fast as its signal says and stands as soon as that is
    // closed: it is a long way to the signal from the crest. One a player drives goes as he drives it.
    void push_trains() {
        const auto& in = infra();
        std::map<std::uint32_t, sg::SignalId> now;
        for (const auto& hump : in.humps)
            for (const auto& e : field.extents) {
                if (e.edges.empty() || e.dir != hump.dir) continue;
                const auto id = static_cast<std::uint32_t>(e.train);
                const auto on = [&](const sg::Hump::Approach& a) {
                    return std::any_of(e.edges.begin(), e.edges.end(), [&](const std::uint32_t edge) {
                        const auto sec = in.edges[edge].section;
                        return sec != sg::SectionId::none && (sec == a.section || std::find(a.sections.begin(), a.sections.end(), sec) != a.sections.end());
                    });
                };
                const auto row = std::find_if(trains.begin(), trains.end(), [&](const sim::LineTrain& t) { return t.id == static_cast<std::uint64_t>(e.train); });
                if (row == trains.end() || row->engines == 0) continue;
                // The approach tracks meet before the crest, and a train there is on both: it goes by the signal that is lit.
                const auto shown = [&](const sg::Hump::Approach& a) { return state().signals[ix(a.signal)].shown; };
                const auto lit = std::find_if(hump.approaches.begin(), hump.approaches.end(), [&](const sg::Hump::Approach& a) { return sg::hump_light(shown(a)) != 0 && on(a); });
                if (lit != hump.approaches.end()) {
                    if (sg::hump_light(shown(*lit)) == sg::Hump::back) continue;
                    const auto speed = sg::hump_push(hump, shown(*lit));
                    now.emplace(id, lit->signal);
                    game.hump_speed(id, speed > 0 ? std::optional(static_cast<float>(speed) / 36.0f) : std::nullopt, hump.push_even);
                } else if (const auto under = pushed.find(id); under != pushed.end() && std::any_of(hump.approaches.begin(), hump.approaches.end(), [&](const sg::Hump::Approach& a) { return a.signal == under->second && on(a); })) {
                    now.insert(*under);
                    game.hump_speed(id, 0.0f);
                }
            }
        for (const auto& [id, signal] : pushed)
            if (!now.contains(id)) game.hump_speed(id, std::nullopt);
        pushed = std::move(now);
    }
    void uncouple(const sim::Room::Uncouple& u) {
        for (const auto& t : trains) {
            const auto id = static_cast<std::uint32_t>(t.id);
            const auto* body = game.train_body(id);
            if (!body || body->cars().size() < 2) continue;
            const auto& cars = body->cars();
            const bool front = cars.front().id.value == u.what.lead, back = cars.back().id.value == u.what.lead;
            const auto count = static_cast<std::size_t>(u.what.cars);
            if ((!front && !back) || count >= cars.size()) continue;
            // The last car of the cut stands on the fall to the yard already: it rolls away by itself.
            const auto centres = body->car_centres();
            const auto last = front ? count - 1 : cars.size() - count;
            if (last >= centres.size()) return;
            auto at = centres[last]; // it faces the train's front
            if (!front) at.reverse();
            auto down = at, up = at;
            (void)down.move(5.0);
            (void)up.move(-5.0);
            if (up.pose().y - down.pose().y < 0.08) return;
            std::string error;
            if (!game.cut(id, static_cast<std::uint32_t>(front ? count : cars.size() - count), error, front)) {
                game.log_line(trf("signalling: %s", error.c_str()));
                return;
            }
            for (const auto& part : game.train_places())
                if (const auto* cut = game.train_body(part.id);
                    cut && !cut->cars().empty() && (cut->cars().front().id.value == u.what.lead || cut->cars().back().id.value == u.what.lead))
                    game.let_roll(part.id);
            return;
        }
    }

    // 3: the game follows the interlocking.
    void write_game() {
        const auto& in = infra();
        const auto& st = state();
        for (std::size_t i = 0; i < points.size(); ++i) {
            auto& p = points[i];
            if (!p.bound()) continue;
            const auto& s = st.switches[i];
            const bool hold = s.locked_by != sg::RouteInstanceId::none || s.blocked;
            if (hold != p.locked_here) {
                std::string error;
                // One the dispatcher locked himself stays his.
                if (hold && game.junction_locked(p.junction)) {
                } else if (game.set_junction(p.junction, std::nullopt, hold, error)) {
                    p.locked_here = hold;
                }
            }
            if (p.trailed || p.asked != 0 || (s.position != sg::Position::plus && s.position != sg::Position::minus && !p.stuck)) continue;
            const auto now = game_minus(p);
            if (now && *now == s.minus) {
                p.stuck = false;
                continue;
            }
            const bool was = p.stuck;
            p.stuck = !set_game(p, s.minus);
            if (p.stuck && !was)
                say(in.switches[i].station, trf("switch %s: the game's track does not take its position (junction %u is held there): no control",
                                                in.switches[i].number.c_str(), static_cast<unsigned>(p.junction)));
        }
        if (!signals) return;
        // The lamps first: a route indicator beside them runs its script as its unit opens, and looks at them.
        if (lights) lights->light();
        if (hump_lights) hump_lights->light();
        close_along();
        // A pick released while the route still has its signal open: the unit opens now.
        for (std::size_t i = 0; i < lamps.size(); ++i)
            if (lamps[i].pinned && !signals->unit_pinned(*lamps[i].unit)) signals_changed.push_back(static_cast<sg::SignalId>(i));
        std::sort(signals_changed.begin(), signals_changed.end());
        signals_changed.erase(std::unique(signals_changed.begin(), signals_changed.end()), signals_changed.end());
        for (const auto id : signals_changed) {
            const auto shown = st.signals[ix(id)].shown;
            if (permissive(shown) && shown != sg::Aspect::white && shown != sg::Aspect::invitation) open_along(id);
            auto& lamp = lamps[ix(id)];
            if (!lamp.unit) continue;
            const auto unit = *lamp.unit;
            const auto mode = signals->unit_mode(unit);
            const bool was_pinned = std::exchange(lamp.pinned, false);
            if (permissive(shown)) {
                // The dispatcher's own pick of an aspect stays, and the journal says so (a tester,
                // 2026-12-27: the route set, its signal red in the game and nothing told why).
                if (signals->unit_pinned(unit)) {
                    lamp.pinned = true;
                    if (!was_pinned)
                        say(in.signals[ix(id)].station,
                            trf("signal %s: the game holds the aspect the dispatcher picked for it by hand, the route opens it once that is released (signal %u close)",
                                in.signals[ix(id)].name.c_str(), static_cast<unsigned>(line->binding.signal_items[ix(id)].front())));
                    continue;
                }
                // A unit open or automatic already shows its own.
                if (mode != simulation::UnitMode::manual) continue;
                if (shown == sg::Aspect::white) {
                    signals->hold_aspect(unit, formats::SignalAspect::restricting, false);
                    lamp.opened = 2;
                } else if (in.signals[ix(id)].inward) {
                    // Its green whatever its script would look for: the track ends past it.
                    signals->hold_aspect(unit, formats::SignalAspect::clear_2, false);
                    lamp.opened = 2;
                } else if (shown == sg::Aspect::invitation) {
                    signals->hold_aspect(unit, formats::SignalAspect::stop_and_proceed, false);
                    lamp.opened = 2;
                } else {
                    signals->set_unit_mode(unit, simulation::UnitMode::open);
                    lamp.opened = 1;
                }
            } else {
                if (lamp.opened == 1 && mode == simulation::UnitMode::open) signals->set_unit_mode(unit, simulation::UnitMode::manual);
                if (lamp.opened == 2 && mode == simulation::UnitMode::manual && !signals->unit_pinned(unit))
                    signals->set_unit_mode(unit, simulation::UnitMode::manual);
                lamp.opened = 0;
            }
        }
        signals_changed.clear();
    }

    void take_output() {
        const auto& in = infra();
        const auto& out = room->simulator().last().world;
        for (const auto& e : room->simulator().last().graph)
            if (e.hand == 0 && e.station != sg::StationId::none) sheets.event(e, in.at(e.station).name);
        for (const auto id : out.changes.signals) signals_changed.push_back(id);
        for (const auto& e : out.journal) say(e.station, e.text);
        for (const auto& r : out.replies) {
            // A throw asked for the game's change of a switch.
            for (std::size_t i = 0; i < points.size(); ++i) {
                auto& p = points[i];
                if (p.asked == 0 || p.asked != r.command) continue;
                p.asked = 0;
                if (r.outcome == sg::Outcome::done) continue;
                // Refused: the game's switch goes back. Where the game holds it its own way (an older
                // route of the server's over it), the interlocking has no control of it until it lets go.
                const auto& s = state().switches[i];
                if (set_game(p, s.minus)) {
                    say(in.switches[i].station, trf("switch %s was thrown in the game and is put back: %s", in.switches[i].number.c_str(),
                                                    sg::describe(r.reasons, in, &state()).c_str()));
                } else {
                    p.stuck = true;
                    say(in.switches[i].station, trf("switch %s: the game's track does not take its position (junction %u is held there): no control",
                                                    in.switches[i].number.c_str(), static_cast<unsigned>(p.junction)));
                }
            }
            way_answer(r);
            const auto it = asked.find(r.command);
            if (it == asked.end()) continue;
            const auto why = sg::describe(r.reasons, in, &state());
            switch (r.outcome) {
            case sg::Outcome::done: game.log_line(trf("signalling: %s: done", it->second.c_str())); break;
            case sg::Outcome::queued:
            case sg::Outcome::waiting: game.log_line(trf("signalling: %s: waits (%s)", it->second.c_str(), why.c_str())); break;
            case sg::Outcome::needs_confirmation:
                game.log_line(trf("signalling: %s: a responsible command, the server's console gives none (%s)", it->second.c_str(), why.c_str()));
                break;
            case sg::Outcome::refused: game.log_line(trf("signalling: %s: refused (%s)", it->second.c_str(), why.c_str())); break;
            }
            asked.erase(it);
        }
    }

    // --- One route system: the server's own ways asked of the interlocking

    [[nodiscard]] bool owns_junction(const std::uint32_t node) const override { return by_junction.contains(node); }
    [[nodiscard]] bool owns_unit(const std::uint32_t unit) const override { return units_owned.contains(unit); }

    [[nodiscard]] std::string way_label(const std::uint32_t way) const {
        return way >= 0xF0000000u ? trf("route No. %u (no train)", static_cast<unsigned>(way - 0xF0000000u)) : trf("train %u", static_cast<unsigned>(way));
    }
    [[nodiscard]] bool live(const sg::RouteInstanceId id) const { return state().instance(id) != nullptr; }

    void set_origin(std::string who) override { origin = std::move(who); }
    [[nodiscard]] bool track_taken(const std::vector<Stretch>& track) const override {
        const auto& in = infra();
        const auto& st = state();
        sg::TrainPlace place;
        // From its rear end, as the trains' places are.
        for (auto it = track.rbegin(); it != track.rend(); ++it) place.spans.push_back({it->node, it->low, it->high, it->forward});
        const auto under = occupancy->extent(place);
        return std::any_of(under.edges.begin(), under.edges.end(), [&](const std::uint32_t edge) {
            const auto section = in.edges[edge].section;
            if (section == sg::SectionId::none) return false;
            const auto& s = st.sections[ix(section)];
            return s.locked_by != sg::RouteInstanceId::none || s.occupancy != sg::Occupancy::free || s.blocked || s.closed;
        });
    }
    // Who asked a way's routes, for the consoles' queue (SetRoute::source): «сервер: поезд № 2001»,
    // «игрок … с карты (поезд № 2001)», «мод … (маршрут № 3 без поезда)».
    [[nodiscard]] std::string way_source(const std::uint32_t way) const {
        std::string what;
        if (way >= 0xF0000000u) {
            what = trf("route No. %u without a train", static_cast<unsigned>(way - 0xF0000000u));
        } else {
            const auto it = std::find_if(trains.begin(), trains.end(), [&](const sim::LineTrain& t) { return t.id == way; });
            what = it != trains.end() && !it->number.empty() ? trf("train No. %s", it->number.c_str()) : trf("train %u", static_cast<unsigned>(way));
        }
        return origin.empty() ? trf("server: %s", what.c_str()) : origin + " (" + what + ")";
    }

    // The same words of a player without his name (game_server.cpp gives them: «игрок … с карты»): for a case.
    [[nodiscard]] static std::string nameless(const std::string& source) {
        const auto shape = trf("player %s from the map", "\x01");
        const auto at = shape.find('\x01');
        if (at == std::string::npos || source.compare(0, at, shape, 0, at) != 0) return source;
        const auto after = shape.substr(at + 1);
        const auto rest = after.empty() ? std::string::npos : source.rfind(after); // the last: a name may have the words too
        const auto before = shape.substr(0, at > 0 && shape[at - 1] == ' ' ? at - 1 : at);
        return rest == std::string::npos || rest < at ? before : before + source.substr(rest);
    }

    // Locked and not given up: a train on one runs it to its end.
    [[nodiscard]] static bool stands(const sg::RouteInstance& inst) {
        return inst.phase == sg::Phase::locked_preliminary || inst.phase == sg::Phase::locked_full || inst.phase == sg::Phase::throwing ||
               inst.phase == sg::Phase::open || inst.phase == sg::Phase::closed_by_train;
    }
    // ... and a train coming to its signal will have it: no train has used it.
    [[nodiscard]] static bool ahead_of(const sg::RouteInstance& inst) { return stands(inst) && inst.phase != sg::Phase::closed_by_train; }

    [[nodiscard]] std::vector<Standing> standing_routes() const override {
        const auto& in = infra();
        const auto& st = state();
        std::set<sg::RouteInstanceId> of_ways;
        for (const auto& [_, way] : ways) of_ways.insert(way.instances.begin(), way.instances.end());
        std::vector<Standing> out;
        for (const auto& inst : st.routes) {
            if ((!stands(inst) && inst.phase != sg::Phase::cancelling) || of_ways.contains(inst.id)) continue;
            const auto& r = in.at(inst.route);
            Standing s{.id = static_cast<std::uint32_t>(ix(inst.id)), .kind = r.kind == sg::RouteKind::shunting ? GameServer::RouteKind::shunting
                                                                              : inst.invitation                  ? GameServer::RouteKind::invitation
                                                                                                                 : GameServer::RouteKind::train};
            s.label = trf("%s, %s (interlocking)", in.at(r.station).name.c_str(), sg::title_of(in, inst.route, inst.from).c_str());
            double at = 0.0;
            const auto over = [&](const std::uint32_t edge, const int dir) {
                const auto section = in.edges[edge].section;
                if (section == sg::SectionId::none || st.sections[ix(section)].locked_by != inst.id) return;
                if (s.train == 0)
                    if (const auto* on = st.train_in(section)) s.train = static_cast<std::uint32_t>(on->id);
                for (const auto& [node, piece] : edge_pieces[edge]) {
                    const bool forward = piece.forward == (dir > 0);
                    s.leg.spans.push_back({.node = node, .forward = forward, .from = forward ? piece.from : piece.to, .to = forward ? piece.to : piece.from, .start = at});
                    at += piece.to - piece.from;
                }
            };
            if (const auto* lead = sg::lead_of(in, inst)) // from a group signal's track: that way first
                for (std::size_t i = 0; i < lead->path.size(); ++i) over(lead->path[i], sg::dir_over(in, *lead, i));
            for (std::size_t i = 0; i < r.path.size(); ++i) over(r.path[i], r.dir_at(i));
            // No train on it yet: the one whose own way was laid over it since.
            if (s.train == 0)
                for (const auto& [id, way] : ways)
                    if (id < 0xF0000000u && std::find(way.shared.begin(), way.shared.end(), inst.id) != way.shared.end()) s.train = id;
            if (!s.leg.spans.empty()) out.push_back(std::move(s));
        }
        return out;
    }
    [[nodiscard]] Stands stands_over(const simulation::RouteLeg& leg) const override {
        Stands out;
        const auto& in = infra();
        const auto& st = state();
        std::vector<sg::WaySpan> spans;
        spans.reserve(leg.spans.size());
        for (const auto& s : leg.spans) spans.push_back({s.node, s.from, s.to});
        const auto way = sg::way_over(in, line->binding, spans, sg::RouteKind::train, false);
        out.on_line = way.on_line();
        std::vector<sg::RouteId> standing;
        for (const auto& inst : st.routes)
            if (ahead_of(inst) && in.at(inst.route).kind == sg::RouteKind::train) standing.push_back(inst.route);
        for (const auto route : sg::standing_over(in, way, standing)) {
            out.whole = true;
            const auto inst = std::find_if(st.routes.begin(), st.routes.end(), [&](const sg::RouteInstance& i) { return i.route == route && ahead_of(i); });
            bool of_way = false;
            for (const auto& [id, w] : ways) {
                const bool set = std::find(w.instances.begin(), w.instances.end(), inst->id) != w.instances.end();
                if (!set && std::find(w.shared.begin(), w.shared.end(), inst->id) == w.shared.end()) continue;
                of_way = of_way || set;
                out.ways.push_back(id);
            }
            out.consoles = out.consoles || !of_way;
        }
        return out;
    }
    bool cancel_standing(const std::uint32_t id, std::string& result) override {
        const auto* inst = state().instance(static_cast<sg::RouteInstanceId>(id));
        if (!inst) {
            result = tr("the interlocking has no such route now");
            return false;
        }
        const auto& in = infra();
        const auto& r = in.at(inst->route);
        const auto name = in.at(r.station).name + ", " + r.name;
        if (inst->entered()) {
            result = trf("%s: a train is on it, it is let go behind the train; what is left of it is released artificially at the DSP's console", name.c_str());
            return false;
        }
        (void)submit(sg::CancelRoute{inst->id}, trf("%s, the cancel of route %s", in.at(r.station).name.c_str(), r.name.c_str()));
        result = trf("%s, the cancel of route %s: asked", in.at(r.station).name.c_str(), r.name.c_str());
        return true;
    }

    [[nodiscard]] std::vector<std::pair<std::uint32_t, std::uint32_t>> standing_ahead(const simulation::TrackLocation& from) const override {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
        const auto& in = infra();
        const auto& st = state();
        const auto pieces = line->binding.pieces.find(from.node);
        if (pieces == line->binding.pieces.end()) return out;
        const auto span = std::find_if(pieces->second.begin(), pieces->second.end(),
                                       [&](const sg::RouteBinding::Span& s) { return from.offset >= s.from && from.offset <= s.to; });
        if (span == pieces->second.end()) return out;
        auto edge = span->edge;
        int dir = span->forward == from.forward ? +1 : -1; // over `edge`
        // Along a route from its edge `at` on: its switches as it holds them; the edge left at.
        const auto follow = [&](const sg::Route& r, const std::size_t at) {
            for (std::size_t i = at; i + 1 < r.path.size(); ++i) {
                const auto sw = in.nodes[in.far_node(r.path[i], r.dir_at(i))].sw;
                if (sw == sg::SwitchId::none || !points[ix(sw)].bound()) continue;
                const auto& def = in.at(sw);
                const bool minus = r.path[i] == def.minus || r.path[i + 1] == def.minus;
                out.emplace_back(points[ix(sw)].junction, minus ? points[ix(sw)].minus : points[ix(sw)].plus);
            }
            dir = r.dir_at(r.path.size() - 1);
            return r.path.back();
        };
        for (const auto& inst : st.routes) {
            const auto& r = in.at(inst.route);
            if (!stands(inst)) continue;
            const auto at = std::find(r.path.begin(), r.path.end(), edge);
            if (at == r.path.end() || r.dir_at(static_cast<std::size_t>(at - r.path.begin())) != dir) continue;
            edge = follow(r, static_cast<std::size_t>(at - r.path.begin()));
            break;
        }
        // On from signal to signal, over plain joints between them, while routes stand.
        for (std::size_t n = 0; n < in.edges.size(); ++n) {
            const auto node = in.far_node(edge, dir);
            if (const auto sig = in.signal_at(node, dir); sig != sg::SignalId::none) {
                const auto* inst = st.from_signal(in, sig);
                if (inst && stands(*inst) && !in.at(inst->route).path.empty()) {
                    edge = follow(in.at(inst->route), 0);
                    continue;
                }
            }
            if (in.nodes[node].sw != sg::SwitchId::none) break;
            const auto next = in.ways(node, dir, edge)[0];
            if (next == sg::no_edge) break;
            edge = next;
        }
        return out;
    }

    // What the interlocking would be asked for the way, and what it would answer now.
    struct Looked {
        Answer answer;
        sg::Way way;
        std::vector<char> ask;   // by step: to be asked (not standing already, not in place)
        std::vector<sg::RouteInstanceId> shared; // the routes along it that stand already
        std::vector<Turn> turns; // the directions its departures wait for
    };
    [[nodiscard]] Looked look(const std::uint32_t id, const simulation::RouteLeg& leg, const GameServer::RouteKind kind, const bool from_signal) const {
        Looked l;
        auto& a = l.answer;
        const auto& in = infra();
        const auto& st = state();
        std::vector<sg::WaySpan> spans;
        spans.reserve(leg.spans.size());
        for (const auto& s : leg.spans) spans.push_back({s.node, s.from, s.to});
        const bool shunting = kind == GameServer::RouteKind::shunting;
        std::vector<sg::RouteId> standing;
        for (const auto& inst : st.routes)
            if (stands(inst)) standing.push_back(inst.route);
        l.way = sg::way_over(in, line->binding, spans, shunting ? sg::RouteKind::shunting : sg::RouteKind::train, from_signal, standing);
        const auto& w = l.way;
        l.ask.assign(w.steps.size(), 0);
        if (!w.on_line()) {
            a.ok = true; // not the interlocking's track
            return l;
        }
        if (w.broken) {
            a.text = tr("the interlocking has no way here: the track is cut for its routes at this place");
            return l;
        }
        if (w.no_route != sg::SignalId::none) {
            const auto& s = in.at(w.no_route);
            std::string others;
            std::size_t count = 0;
            for (const auto rid : in.routes_from(w.no_route)) {
                const auto& r = in.at(rid);
                if ((r.kind == sg::RouteKind::shunting) != shunting || r.beyond_entry) continue;
                if (++count > 6) continue;
                others += (others.empty() ? "" : "; ") + r.name;
            }
            if (count > 6) others += trf(" and %zu more", count - 6);
            const auto station = s.station != sg::StationId::none ? in.at(s.station).name : std::string();
            if (!shunting) {
                const auto other = sg::way_over(in, line->binding, spans, sg::RouteKind::shunting, from_signal, standing);
                a.as_shunting = other.on_line() && !other.broken && other.no_route == sg::SignalId::none;
            }
            if (count == 0)
                a.text = shunting ? trf("the interlocking has no shunting route from signal %s (%s): give the order as a train route, or by the switches",
                                        s.name.c_str(), station.c_str())
                                  : trf("the interlocking has no train route from signal %s (%s): give it as a shunting order", s.name.c_str(), station.c_str());
            else
                a.text = trf("the interlocking has no route from signal %s (%s) along this way; from it: %s", s.name.c_str(), station.c_str(), others.c_str());
            return l;
        }
        for (const auto& step : w.steps)
            if (step.route == sg::RouteId::none) ++a.switches;
            else if (step.route != w.under) ++a.routes;
        if (kind == GameServer::RouteKind::invitation && a.routes != 0) {
            a.text = tr("a reception by the invitation signal is a responsible command of the interlocking: it is given at a dispatcher's console");
            return l;
        }
        const auto mine = ways.find(id);
        std::string names, hard, waiting;
        for (std::size_t i = 0; i < w.steps.size(); ++i) {
            const auto& step = w.steps[i];
            if (step.route != sg::RouteId::none) {
                const auto& r = in.at(step.route);
                names += (names.empty() ? "" : ", ") + r.name;
                if (step.route == w.under) continue; // the train is on it
                // Standing from this signal already (a train before this one took the same way, a
                // dispatcher set it, this way asked it before): shared, not asked again. Not one another
                // train is running over, nor one being cancelled: its signal will not open for this train.
                if (const auto* other = st.from_signal(in, r.start); other && other->route == step.route && ahead_of(*other)) {
                    l.shared.push_back(other->id);
                    continue;
                }
                if (mine != ways.end() &&
                    std::any_of(mine->second.pending.begin(), mine->second.pending.end(), [&](const auto& p) { return p.second == step.route; }))
                    continue;
                l.ask[i] = 1;
                sg::SetRoute ask;
                ask.start = r.start;
                ask.kind = r.kind;
                ask.route = step.route;
                const auto preview = world().preview(ask);
                std::vector<sg::Reason> stop, wait;
                for (const auto& reason : preview.reasons) {
                    (reason.waits ? wait : stop).push_back(reason);
                    if (reason.code == sg::ReasonCode::section_occupied && a.block == 0) a.block = 2;
                    if ((reason.code == sg::ReasonCode::stretch_direction || reason.code == sg::ReasonCode::no_consent) && r.stretch != sg::StretchId::none)
                        l.turns.push_back({r.stretch, r.stretch_track, static_cast<std::int8_t>(r.end_dir()), id, 0});
                }
                if (!stop.empty()) hard += (hard.empty() ? "" : "; ") + trf("route %s: %s", r.name.c_str(), sg::describe(stop, in, &st).c_str());
                if (!wait.empty()) waiting += (waiting.empty() ? "" : "; ") + trf("route %s: %s", r.name.c_str(), sg::describe(wait, in, &st).c_str());
            } else {
                const auto& def = in.at(step.sw);
                const auto& s = st.switches[ix(step.sw)];
                if (s.minus == step.minus) continue; // in place, or going there
                l.ask[i] = 1;
                const auto to = step.minus ? tr("minus") : tr("plus");
                std::string why;
                if (const auto* inst = st.instance(s.locked_by)) why = trf("it is locked in route %s", in.at(inst->route).name.c_str());
                else if (s.blocked) why = tr("it is blocked");
                else if (s.run_through) why = tr("it was run through");
                else if (def.section != sg::SectionId::none && st.sections[ix(def.section)].occupancy != sg::Occupancy::free) {
                    why = tr("its section is occupied");
                    if (a.block == 0) a.block = 2;
                }
                if (!why.empty()) hard += (hard.empty() ? "" : "; ") + trf("switch %s to %s: %s", def.number.c_str(), to, why.c_str());
            }
        }
        if (!hard.empty()) {
            if (a.block == 0) a.block = 1;
            a.text = trf("the interlocking: %s", hard.c_str());
            return l;
        }
        a.ok = true;
        a.block = 0;
        a.waits = !waiting.empty();
        if (names.empty() && a.switches == 0) a.text = tr("the interlocking: no signal and no switch on the way");
        else if (names.empty()) a.text = trf("the interlocking: no route on the way, %zu switches thrown by themselves (not locked)", a.switches);
        else if (a.switches == 0) a.text = trf("the interlocking: %s", names.c_str());
        else a.text = trf("the interlocking: %s; %zu switches outside the routes thrown by themselves (not locked)", names.c_str(), a.switches);
        if (a.waits) a.text += trf("; waits in the queue (%s)", waiting.c_str());
        return l;
    }

    [[nodiscard]] Answer look_way(const std::uint32_t way, const simulation::RouteLeg& leg, const GameServer::RouteKind kind,
                                  const bool from_signal) const override {
        return look(way, leg, kind, from_signal).answer;
    }

    // A stretch's direction asked for a way's departure: when the track is free and nothing leaves onto it the other way.
    void ask_turn(Turn& t) {
        const auto& in = infra();
        const auto& st = state();
        t.again = ticks + direction_again;
        const auto& track = st.stretches[ix(t.stretch)][t.track];
        const bool semi = in.at(t.stretch).tracks[t.track].semi_automatic;
        if (semi ? track.taken() || track.asked != 0 || track.consent_for(t.dir) : track.dir == t.dir || track.asked != 0 || track.changing_until != 0) return;
        if (in.at(t.stretch).tracks[t.track].one_way) return;
        for (const auto sec : in.at(t.stretch).tracks[t.track].sections)
            if (st.sections[ix(sec)].occupancy != sg::Occupancy::free) return;
        for (const auto& inst : st.routes) {
            const auto& r = in.at(inst.route);
            if (inst.phase != sg::Phase::waiting && r.cls == sg::RouteClass::departure && r.stretch == t.stretch && r.stretch_track == t.track) return;
        }
        if (semi) {
            (void)submit(sg::SendBlockSignal{t.stretch, t.track, t.dir > 0 ? in.at(t.stretch).a : in.at(t.stretch).b, sg::BlockSignal::ask},
                         trf("%s, the neighbour's consent for its route", way_label(t.way).c_str()));
            return;
        }
        (void)submit(sg::ChangeDirection{t.stretch, t.track},
                     trf("%s, the direction of the stretch for its route", way_label(t.way).c_str()));
    }

    Answer set_way(const std::uint32_t id, const simulation::RouteLeg& leg, const GameServer::RouteKind kind, const bool from_signal) override {
        auto l = look(id, leg, kind, from_signal);
        if (!l.answer.ok) return l.answer;
        if (!l.way.on_line()) {
            // Off the interlocking's track now: nothing of the earlier way is wanted.
            drop_way(id);
            return l.answer;
        }
        const auto& in = infra();
        const auto label = way_label(id);
        auto& mine = ways[id];
        mine.label = label;
        // What the way's earlier asking set and this one does not keep is cancelled.
        const auto wanted = [&](const sg::RouteId route) {
            return std::any_of(l.way.steps.begin(), l.way.steps.end(), [&](const sg::Way::Step& s) { return s.route == route; });
        };
        for (const auto inst : mine.instances) {
            const auto* i = state().instance(inst);
            if (i && !wanted(i->route)) let_go(id, label, *i);
        }
        std::erase_if(mine.instances, [&](const sg::RouteInstanceId inst) {
            const auto* i = state().instance(inst);
            return !i || !wanted(i->route);
        });
        mine.shared = l.shared;
        std::erase_if(mine.shared, [&](const sg::RouteInstanceId inst) {
            return std::find(mine.instances.begin(), mine.instances.end(), inst) != mine.instances.end();
        });
        std::erase_if(mine.pending, [&](const auto& p) {
            if (wanted(p.second)) return false;
            orphans.insert(p.first);
            way_commands.erase(p.first);
            return true;
        });
        // The directions first: a departure asked after its stretch's turn waits for it in the queue.
        std::erase_if(turns, [&](const Turn& t) { return t.way == id; });
        for (auto& t : l.turns) {
            ask_turn(t);
            turns.push_back(t);
        }
        for (std::size_t i = 0; i < l.way.steps.size(); ++i) {
            if (!l.ask[i]) continue;
            const auto& step = l.way.steps[i];
            if (step.route != sg::RouteId::none) {
                const auto& r = in.at(step.route);
                sg::SetRoute ask;
                ask.start = r.start;
                ask.kind = r.kind;
                ask.route = step.route;
                ask.source = way_source(id);
                const auto command = submit(ask, trf("%s, route %s", label.c_str(), r.name.c_str()));
                mine.pending.emplace_back(command, step.route);
                way_commands.emplace(command, id);
            } else {
                (void)submit(sg::ThrowSwitch{step.sw, step.minus, false},
                             trf("%s, switch %s to %s", label.c_str(), in.at(step.sw).number.c_str(), step.minus ? tr("minus") : tr("plus")));
            }
        }
        return l.answer;
    }

    void cancel_way(const std::uint32_t id) override {
        const auto it = ways.find(id);
        if (it == ways.end()) return;
        const auto& in = infra();
        for (const auto inst : it->second.instances)
            if (const auto* i = state().instance(inst))
                (void)submit(sg::CancelRoute{inst}, trf("%s, the cancel of route %s", it->second.label.c_str(), in.at(i->route).name.c_str()));
        for (const auto& [command, _] : it->second.pending) {
            orphans.insert(command);
            way_commands.erase(command);
        }
        std::erase_if(turns, [&](const Turn& t) { return t.way == id; });
        ways.erase(it);
    }

    // A route a way no longer wants: another way that shares it has it now, else it is cancelled. One its
    // train is on is freed behind the train.
    void let_go(const std::uint32_t id, const std::string& label, const sg::RouteInstance& inst) {
        if (inst.entered()) return;
        for (auto& [other, way] : ways)
            if (other != id && std::erase(way.shared, inst.id) != 0) {
                way.instances.push_back(inst.id);
                return;
            }
        (void)submit(sg::CancelRoute{inst.id}, trf("%s, the cancel of route %s", label.c_str(), infra().at(inst.route).name.c_str()));
    }

    // The train has run its way or left it by another one: the routes it has not come to would stand locked
    // for ever, nobody's (testers 2026-12-26, a station's throat held by two of them for half an hour).
    void drop_way(const std::uint32_t id) {
        const auto it = ways.find(id);
        if (it == ways.end()) return;
        const auto way = std::move(it->second);
        ways.erase(it);
        for (const auto inst : way.instances)
            if (const auto* i = state().instance(inst)) let_go(id, way.label, *i);
        for (const auto& [command, _] : way.pending) {
            orphans.insert(command);
            way_commands.erase(command);
        }
        std::erase_if(turns, [&](const Turn& t) { return t.way == id; });
    }
    void end_way(const std::uint32_t id) override { drop_way(id); }

    [[nodiscard]] std::optional<std::string> throw_junction(const std::uint32_t node, const std::uint32_t branch) override {
        if (applying) return std::nullopt;
        const auto it = by_junction.find(node);
        if (it == by_junction.end()) return std::nullopt;
        const auto& in = infra();
        const auto& p = points[ix(it->second)];
        if (branch != p.plus && branch != p.minus) return std::nullopt;
        const bool minus = branch == p.minus;
        const auto& def = in.at(it->second);
        const auto& s = state().switches[ix(it->second)];
        const auto station = def.station != sg::StationId::none ? in.at(def.station).name : std::string();
        if (const auto* inst = state().instance(s.locked_by))
            return trf("switch %s (%s) is locked in route %s of the interlocking", def.number.c_str(), station.c_str(), in.at(inst->route).name.c_str());
        if (s.blocked) return trf("switch %s (%s) is blocked at the interlocking", def.number.c_str(), station.c_str());
        if (def.section != sg::SectionId::none && state().sections[ix(def.section)].occupancy != sg::Occupancy::free)
            return trf("switch %s (%s): its section is occupied", def.number.c_str(), station.c_str());
        if (s.minus != minus)
            (void)submit(sg::ThrowSwitch{it->second, minus, false}, trf("%s, switch %s to %s", station.c_str(), def.number.c_str(), minus ? tr("minus") : tr("plus")));
        return std::string();
    }

    // A way's route answered: it is the way's instance now; its way gone meanwhile, it is cancelled.
    void way_answer(const sg::Reply& r) {
        if (orphans.erase(r.command) != 0) {
            if (r.instance != sg::RouteInstanceId::none && r.outcome != sg::Outcome::refused) (void)submit(sg::CancelRoute{r.instance});
            return;
        }
        const auto it = way_commands.find(r.command);
        if (it == way_commands.end()) return;
        const auto way = ways.find(it->second);
        way_commands.erase(it);
        if (way == ways.end()) return;
        std::erase_if(way->second.pending, [&](const auto& p) { return p.first == r.command; });
        if (r.instance != sg::RouteInstanceId::none && r.outcome != sg::Outcome::refused) way->second.instances.push_back(r.instance);
    }

    // The directions the ways' departures still wait for.
    void step_ways() {
        const auto& st = state();
        std::erase_if(turns, [&](const Turn& t) {
            const auto& track = st.stretches[ix(t.stretch)][t.track];
            return !ways.contains(t.way) || (infra().at(t.stretch).tracks[t.track].semi_automatic ? track.consent_for(t.dir) : track.dir == t.dir);
        });
        for (auto& t : turns)
            if (ticks >= t.again) ask_turn(t);
    }

    // The line's clock is the server's game time. It counts by the ticks from `start_s`, so that moves
    // when the time was set (a command, the console's slider, a mod) or went further than the ticks did
    // (a speed the ticks do not keep up with, a long stop): the timers go by the ticks and stay as they
    // are. Under a second nothing is moved. Until 2026-12-26 it was the time the server started with, and
    // the consoles showed 12:00 after `time 18:30` (testers).
    void follow_clock() {
        const double now = static_cast<double>(start_s) + static_cast<double>(state().tick) * tick_s + pending_s;
        const double off = std::remainder(game.time_of_day() - now, day_s); // the short way over midnight
        if (std::abs(off) < 1.0) return;
        constexpr auto day = static_cast<std::int64_t>(day_s);
        start_s = ((start_s + std::llround(off)) % day + day) % day;
        room->simulator().set_start_s(start_s);
        if (history) history->kept().clock(start_s);
    }

    // After read_field: the level crossings off the graph by the trains' places, `seconds` of game time after
    // the last look.
    void look_at_crossings(const double seconds) {
        crossings_s += seconds;
        if (!crossings || crossings_s < crossings_period_s) return;
        crossings->step(crossing_trains, std::exchange(crossings_s, 0.0));
    }

    // After the ticks: how every crossing is now, to the players and to the consoles of before level 9 (the
    // others have the interlocking's in its state).
    void tell_crossings() {
        const auto& roads = state().road_crossings;
        if (roads.empty()) return;
        diagram::CrossingStates states;
        crossings_told.assign(roads.size(), 0);
        for (std::size_t i = 0; i < roads.size(); ++i) {
            if (infra().road_crossings[i].places.empty()) {
                if (!crossings) continue;
                if (const auto it = crossings->states().find(static_cast<int>(i)); it != crossings->states().end()) states.insert(*it);
                continue;
            }
            if (roads[i].state == sg::RoadState::open) continue;
            const bool closed = roads[i].state == sg::RoadState::closed;
            states.emplace(static_cast<int>(i), closed ? diagram::CrossingState::closed : diagram::CrossingState::closing);
            crossings_told[i] = closed ? 2 : 1;
        }
        room->set_crossings(std::move(states));
        game.level_crossings_now(crossings_told);
    }

    // The sections of the zones openRTS lights, after their lights went over.
    void find_coded_sections() {
        coded_sections.clear();
        sg::CodedLine told;
        if (!lights || !coding) return room->set_coding(std::move(told));
        const auto& in = infra();
        const auto take = [&](const std::vector<sg::SectionId>& sections) {
            coded_sections.resize(in.sections.size(), 0);
            for (const auto s : sections) coded_sections[ix(s)] = 1;
        };
        for (const auto& z : lights->zones()) {
            if (!z.on) continue;
            for (const auto id : z.zone.stations) take(in.at(id).sections);
            for (const auto& [stretch, track] : z.zone.tracks) take(in.at(stretch).tracks[track].sections);
        }
        for (std::size_t i = 0; i < coded_sections.size(); ++i)
            if (coded_sections[i]) told.sections.push_back(static_cast<sg::SectionId>(i));
        if (!told.sections.empty()) told.settings = coding->settings;
        room->set_coding(std::move(told));
    }
    // The code under one end of a train, its way there facing away from it (`span`: the last piece of track under it).
    [[nodiscard]] simulation::RailCode rail_code(const sg::TrainPlace::Span& span, const bool rear) const {
        const auto pieces = line->binding.pieces.find(span.node);
        if (pieces == line->binding.pieces.end()) return {};
        const bool up = span.forward != rear; // the end looks along the node
        // A hair's breadth inside the train: an end that lies on a joint is not past it, as OccupancyBuilder has it.
        constexpr double touch = 0.01;
        const double offset = up ? (std::max)(span.low, span.high - touch) : (std::min)(span.high, span.low + touch);
        const auto& in = infra();
        for (const auto& piece : pieces->second) {
            if (offset < piece.from || offset > piece.to) continue;
            const auto section = in.edges[piece.edge].section;
            if (section == sg::SectionId::none || coded_sections[ix(section)] == 0) return {};
            const int dir = piece.forward == up ? +1 : -1;
            const auto code = coding->code(state(), section, dir);
            if (!code.given) return {};
            simulation::RailCode out{.given = true, .code = static_cast<simulation::TrackCode>(code.code)};
            if (code.ahead != sg::SignalId::none && in.at(code.ahead).als_only) {
                const double along = piece.to > piece.from ? (offset - piece.from) / (piece.to - piece.from) : 0.5;
                const auto at = std::llround((piece.forward ? along : 1.0 - along) * static_cast<double>(in.edges[piece.edge].length_mm));
                const auto way = coding->distance_mm(state(), piece.edge, at, dir, code.ahead);
                if (way >= 0) out.border = static_cast<float>(static_cast<double>(way) / 1000.0);
            }
            return out;
        }
        return {};
    }
    // `signalling codes`: under the trains' ends; of a station: of each of its sections that is coded now.
    [[nodiscard]] std::string codes_text(const sg::StationId of = sg::StationId::none) const {
        if (coded_sections.empty()) return tr("the codes in the rails are the map's: openRTS lights no zone");
        const auto& in = infra();
        std::string text;
        const auto line_of = [&](const std::string& who, const sg::SectionId s, const int dir) {
            const auto code = coding->code(state(), s, dir);
            text += "\n  " + who + in.at(s).key + ": " + sg::code_words(in, *coding, state(), s, code).summary;
        };
        if (of != sg::StationId::none) {
            for (const auto s : in.at(of).sections)
                if (coded_sections[ix(s)])
                    if (const int way = coding->way(state(), s); way != 0) line_of({}, s, way);
            return trf("the codes in the rails, station %s:", in.at(of).name.c_str()) + (text.empty() ? std::string("\n  ") + tr("no trains and no routes") : text);
        }
        for (const auto& t : state().trains) {
            if (t.sections.empty()) continue;
            const auto head = t.sections.front();
            if (coded_sections[ix(head)] && t.dir != 0) line_of((t.number.empty() ? std::to_string(static_cast<std::uint64_t>(t.id)) : t.number) + " · ", head, t.dir);
        }
        return std::string(tr("the codes in the rails under the trains' heads:")) + (text.empty() ? std::string("\n  ") + tr("no trains there") : text);
    }
    // After the ticks: the codes under the trains' ends in the zones openRTS lights.
    void tell_codes() {
        const bool had = !rails.empty();
        rails.clear();
        if (!coded_sections.empty())
            for (const auto& p : places) {
                if (p.spans.empty()) continue;
                const simulation::RailCodes codes{.front = rail_code(p.spans.back(), false), .rear = rail_code(p.spans.front(), true)};
                if (codes.front.given || codes.rear.given) rails.push_back({static_cast<std::uint32_t>(p.train), codes});
            }
        if (had || !rails.empty()) game.rail_codes_now(rails);
    }

    void step(const double real_seconds) {
        const auto began = std::chrono::steady_clock::now();
        if (!game.paused()) pending_s += real_seconds * static_cast<double>(game.clock_speed());
        // A long stop of the server (a debugger, a save) is not run after.
        pending_s = (std::min)(pending_s, tick_s * ticks_a_step);
        // The line's time is the game's: the consoles are told how it runs, none of them runs it.
        room->set_clock(static_cast<int>((std::max)(std::lround(game.clock_speed()), 1L)), game.paused());
        follow_clock();
        if (pending_s >= tick_s) {
            read_field();
            if (lights) lights->see(field.seen);
            if (!infra().humps.empty()) read_humps();
            look_at_crossings((std::min)(std::floor(pending_s / tick_s), static_cast<double>(ticks_a_step)) * tick_s);
            look_at_sheets((std::min)(std::floor(pending_s / tick_s), static_cast<double>(ticks_a_step)) * tick_s);
            for (int n = 0; n < ticks_a_step && pending_s >= tick_s; ++n) {
                pending_s -= tick_s;
                room->simulator().set_field(field);
                room->step();
                ++ticks;
                take_output();
                // A throw or a run-through is told once.
                field.thrown.clear();
            }
            if (!infra().humps.empty()) work_humps();
            tell_crossings();
            tell_codes();
            step_ways();
            write_game();
            if (history && history_on) history->look();
            if (comparison) comparison->look(start_s);
        } else if (room->step_wanted()) {
            // A seat taken or left while the game stands takes its tick.
            read_field();
            if (lights) lights->see(field.seen);
            room->simulator().set_field(field);
            if (!infra().humps.empty()) read_humps();
            room->step();
            if (!infra().humps.empty()) work_humps();
            ++ticks;
            take_output();
            write_game();
        } else {
            // What the consoles asked meanwhile is answered.
            room->advance(0.0);
        }
        consoles(real_seconds);
        answer_cases();
        ++steps;
        const double ms = ms_since(began);
        step_ms_sum += ms;
        step_ms_max = (std::max)(step_ms_max, ms);
    }

    // The consoles: who came and went, what the room has to send, the numbers the ДНЦs gave.
    void message(const std::uint32_t user, const std::uint32_t type, const net::ByteView body) {
        const auto text = net::v2::decode_signalling(body);
        if (!text) {
            game.log_line(trf("signalling: a message %u from user %u does not read", static_cast<unsigned>(type), static_cast<unsigned>(user)));
            return;
        }
        ++taken;
        if (!room->has(user)) {
            if (user >= sim::dnc_bot_user) {
                game.log_line(trf("signalling: user %u cannot sit at a console: the number is a bot's", static_cast<unsigned>(user)));
                return;
            }
            std::string name;
            for (const auto& u : game.users())
                if (u.id == user) name = u.nick;
            room->enter(user, std::move(name));
        }
        gone.erase(user);
        room->receive(user, type, *text);
    }

    // Where the trains' cars go (docs/cargo.md, "Destinations"), for the
    // consoles' list: a moment behind the server's own.
    void look_at_works() {
        works.clear();
        if (!game.has_destinations()) return;
        for (const auto& t : game.trains()) {
            std::vector<sim::TrainWork> rows;
            for (const auto& g : game.cars_going(t.id))
                rows.push_back({.action = static_cast<std::uint8_t>(g.action), .name = g.name, .tracks = g.tracks, .cars = static_cast<std::int32_t>(g.cars),
                                .by_hand = g.by_hand});
            if (!rows.empty()) works.emplace(t.id, std::move(rows));
        }
    }

    // A console's word on them: the places that suit a train's cars, an order.
    void destinations(const sim::Room::DestinationAsked& asked) {
        using What = sim::DestinationAsk::What;
        const auto train = static_cast<std::uint32_t>(asked.ask.train);
        sim::DestinationOffer offer{.train = asked.ask.train};
        if (asked.ask.what != What::places) {
            using Order = GameServer::DestinationOrder;
            const Order order{.what = asked.ask.what == What::send      ? Order::What::place
                                      : asked.ask.what == What::nowhere ? Order::What::nowhere
                                                                        : Order::What::by_itself,
                              .place = asked.ask.place,
                              .action = static_cast<industry::Action>(asked.ask.action)};
            (void)game.order_destination(train, order, asked.name, offer.error);
            look_at_works();
        }
        for (const auto& p : game.places_for_cars(train))
            offer.places.push_back({.key = p.key,
                                    .name = p.name,
                                    .tracks = p.tracks,
                                    .purpose = p.purpose,
                                    .action = static_cast<std::uint8_t>(p.action),
                                    .other_cargo = p.fit == industry::Fit::other,
                                    .km = std::round(p.distance / 100.0) / 10.0,
                                    .cars = static_cast<std::int32_t>(p.cars),
                                    .going = static_cast<std::int32_t>(p.going)});
        room->offer(asked.user, offer);
    }

    // Seconds after the session's start, by the line's ticks.
    [[nodiscard]] double session_s() const { return static_cast<double>(state().tick) * tick_s; }

    // The trains' locomotives and what they have run in `seconds` of the game's time (`trains` as just read).
    void look_at_sheets(const double seconds) {
        const double now = session_s();
        const bool all = sheets_at < 0.0 || now - sheets_at >= 1.0 || now < sheets_at;
        if (all) sheets_at = now;
        for (const auto& t : trains) {
            const auto id = static_cast<std::uint32_t>(t.id);
            auto& cars = sheet_cars[id];
            if (all || cars != static_cast<std::size_t>(t.cars)) {
                const auto numbers = game.car_numbers(id);
                const auto definitions = game.car_definitions(id);
                if (numbers.size() == definitions.size() && !numbers.empty()) {
                    std::vector<std::uint64_t> locos;
                    for (std::size_t i = 0; i < numbers.size(); ++i)
                        if (definitions[i] && definitions[i]->engine) locos.push_back(numbers[i]);
                    sheets.look(t.id, t.number, locos, now);
                    cars = numbers.size();
                }
            }
            if (t.state == sim::LineTrain::State::runs) sheets.ran(t.id, train_speeds[id] * seconds);
        }
        if (!all) return;
        std::erase_if(sheet_cars, [&](const auto& s) { return std::none_of(trains.begin(), trains.end(), [&](const sim::LineTrain& t) { return t.id == s.first; }); });
        sheets.forget(now);
    }

    // A train's cars from its head, with all the game knows of each.
    [[nodiscard]] std::vector<TrainSheets::Car> cars_of(const std::uint32_t train) const {
        const auto numbers = game.car_numbers(train);
        const auto definitions = game.car_definitions(train);
        const auto names = game.car_names(train);
        const auto loads = game.car_loads(train);
        std::vector<TrainSheets::Car> cars;
        if (numbers.size() != definitions.size() || numbers.size() != names.size()) return cars;
        for (std::size_t i = 0; i < numbers.size(); ++i) {
            TrainSheets::Car car{.id = numbers[i], .definition = definitions[i], .file = names[i]};
            if (i < loads.size())
                for (const auto& load : loads[i]) {
                    const bool unnamed = load.cargo == IndustryStats::unnamed_cargo;
                    car.loads.push_back({.cargo = load.cargo, .name = unnamed ? std::string() : game.cargo_name(load.cargo), .mass_kg = load.mass_kg, .own = load.own});
                }
            if (game.has_destinations())
                for (const auto& going : game.cars_going(train, static_cast<std::uint32_t>(i))) {
                    if (going.action == industry::Action::none) continue;
                    car.destination = going.name;
                    car.tracks = going.tracks;
                    // Off the map: a destination like a station, no work there to note.
                    car.action = going.action == industry::Action::leave ? std::uint8_t{0} : static_cast<std::uint8_t>(going.action);
                }
            cars.push_back(std::move(car));
        }
        const auto it = std::find(tail_first.begin(), tail_first.end(), train);
        if (it != tail_first.end()) std::reverse(cars.begin(), cars.end());
        return cars;
    }

    // A console's card of a train: its cars or its locomotives asked, or something written for them.
    void papers(const sim::Room::PapersAsked& asked) {
        using What = sg::PapersAsk::What;
        const auto& ask = asked.ask;
        auto cars = cars_of(static_cast<std::uint32_t>(ask.train));
        std::string error;
        if (ask.writes()) {
            // A cargo the game knows, of loaded cars nobody or somebody has
            // named it on: theirs from now on, not words over it (cargo.md,
            // "The loaded file's own cargo").
            auto words = ask;
            name_by_code(words);
            if (ask.what == What::write_cars && ask.field == sg::CarField::cargo) {
                // By a code: the kinds it is of, those of the cars that take them.
                std::vector<std::string> cargoes{words.text};
                if (!words.code.empty()) {
                    const auto kinds = etsng::kinds_of_code(words.code);
                    cargoes.assign(kinds.begin(), kinds.end());
                }
                for (const auto& cargo : cargoes) {
                    if (words.ids.empty()) break;
                    const auto named = game.name_own_cargo(static_cast<std::uint32_t>(ask.train), words.ids, cargo);
                    if (named.empty()) continue;
                    auto off = ask;
                    off.ids = named;
                    off.text.clear();
                    error = sheets.write(off, cars, session_s());
                    std::erase_if(words.ids, [&](const std::uint64_t id) { return std::find(named.begin(), named.end(), id) != named.end(); });
                    cars = cars_of(static_cast<std::uint32_t>(ask.train));
                }
            }
            if (!words.ids.empty() || ask.ids.empty()) error = sheets.write(words, cars, session_s());
            const auto train = static_cast<unsigned long long>(ask.train);
            if (!error.empty()) game.log_line(trf("signalling: %s: not written for train %llu (%s)", asked.name.c_str(), train, error.c_str()));
            else if (ask.what == What::write_ends)
                game.log_line(trf("signalling: %s: train %llu goes from «%s» to «%s»", asked.name.c_str(), train, ask.from.c_str(), ask.to.c_str()));
            else
                game.log_line(trf("signalling: %s: train %llu, cars %zu: «%s» written", asked.name.c_str(), train, ask.ids.size(),
                                  (words.code.empty() ? words.text : words.code + " " + words.text).c_str()));
        }
        sg::TrainPapers answer;
        if (ask.what == What::locos || ask.what == What::write_depot) {
            std::vector<TrainSheets::Loco> locos;
            for (const auto& car : cars)
                if (car.definition && car.definition->engine)
                    locos.push_back({car.id, car.definition->display_name.empty() ? car.definition->name : car.definition->display_name});
            answer = sheets.locos(ask.train, locos);
        } else {
            answer = sheets.cars(ask.train, cars);
            for (auto& car : answer.cars)
                if (const auto it = station_codes.find(sg::station_key(car.destination)); it != station_codes.end()) car.station_code = it->second;
        }
        answer.revision = papers_revision(answer);
        answer.same = !ask.writes() && ask.seen == answer.revision;
        answer.error = std::move(error);
        room->tell(asked.user, answer);
    }

    void consoles(const double real_seconds) {
        clock += real_seconds;
        if (clock - people_at >= people_period_s) {
            people_at = clock;
            room->set_voice(game.voice());
            look_at_works();
            const auto users = game.users();
            for (const auto& person : room->people()) {
                const auto it = std::find_if(users.begin(), users.end(), [&](const UserSummary& u) { return u.id == person.user; });
                if (local.contains(person.user) || (it != users.end() && it->connected)) {
                    gone.erase(person.user);
                    continue;
                }
                // A console without a seat leaves at once; a seat waits for its person.
                const auto [at, fresh] = gone.try_emplace(person.user, clock);
                if (!person.seated) {
                    room->leave(person.user);
                    gone.erase(person.user);
                } else if (fresh) {
                    game.log_line(trf("signalling: the console of %s is gone; its seat is kept for %d s", person.name.c_str(), static_cast<int>(seat_kept_s)));
                } else if (clock - at->second >= seat_kept_s) {
                    game.log_line(trf("signalling: %s has not come back in %d s, the seat is free", person.name.c_str(), static_cast<int>(seat_kept_s)));
                    room->leave(person.user);
                    gone.erase(person.user);
                }
            }
        }
        for (auto& given : room->take_numbers()) {
            const auto number = static_cast<std::uint32_t>(std::strtoul(given.ask.number.c_str(), nullptr, 10));
            std::string error;
            if (number == 0 || given.ask.number.find_first_not_of("0123456789") != std::string::npos) error = tr("a train's number is digits");
            else (void)game.set_number(static_cast<std::uint32_t>(given.ask.train), number, error);
            if (error.empty())
                game.log_line(trf("signalling: DNC %s gives train %llu the number %u", given.name.c_str(), static_cast<unsigned long long>(given.ask.train),
                                  static_cast<unsigned>(number)));
            else
                game.log_line(trf("signalling: DNC %s: the number %s is not given to train %llu (%s)", given.name.c_str(), given.ask.number.c_str(),
                                  static_cast<unsigned long long>(given.ask.train), error.c_str()));
        }
        for (const auto& asked : room->take_destination_asks()) destinations(asked);
        for (const auto& asked : room->take_papers_asks()) papers(asked);
        for (const auto& asked : room->take_case_asks()) case_asked(asked);
        for (auto& o : room->take()) {
            ++sent;
            sent_bytes += o.text.size();
            if (const auto it = local.find(o.user); it != local.end()) it->second(static_cast<std::uint32_t>(o.type), std::move(o.text));
            else (void)game.send_signalling_message(o.user, static_cast<std::uint32_t>(o.type), net::v2::encode_signalling(o.text));
        }
        for (auto& l : room->take_log()) game.log_line(std::move(l));
    }

    // The seats, for the server's console.
    [[nodiscard]] std::string seats() const {
        const auto& in = infra();
        const auto people = room->people();
        std::string answer = trf("the consoles on the line: %zu; messages out %llu (%.1f kB), in %llu", people.size(), static_cast<unsigned long long>(sent),
                                 static_cast<double>(sent_bytes) / 1000.0, static_cast<unsigned long long>(taken));
        if (!consoles_note.empty()) answer += '\n' + consoles_note;
        for (const auto& p : people) {
            answer += '\n';
            std::string seat;
            if (!p.seated) {
                seat = trf("  %s: no seat", p.name.c_str());
            } else if (p.role == sg::Role::dnc) {
                std::string sections;
                for (const auto& s : p.sections) sections += (sections.empty() ? "" : ", ") + s;
                seat = trf("  %s: the DNC of %s", p.name.c_str(), sections.c_str());
            } else {
                seat = trf("  %s: the DSP of %s", p.name.c_str(), in.at(p.station).name.c_str());
            }
            if (const auto it = gone.find(p.user); it != gone.end())
                seat += trf(" (the console is gone, the seat waits %d s more)", static_cast<int>((std::max)(0.0, seat_kept_s - (clock - it->second))));
            answer += seat;
        }
        return answer;
    }

    // The console's words.
    [[nodiscard]] sg::StationId station_of(const std::string& word) const {
        const auto& in = infra();
        if (!word.empty() && std::all_of(word.begin(), word.end(), [](const unsigned char c) { return c >= '0' && c <= '9'; })) {
            const auto n = static_cast<std::size_t>(std::strtoull(word.c_str(), nullptr, 10));
            // A number that is a station's name too (none on the routes seen) is the name.
            if (in.station(word) == sg::StationId::none) return n >= 1 && n <= in.stations.size() ? static_cast<sg::StationId>(n - 1) : sg::StationId::none;
        }
        const auto folded = core::fold_case(word);
        sg::StationId found = sg::StationId::none;
        std::size_t begins = 0;
        for (std::size_t i = 0; i < in.stations.size(); ++i) {
            const auto name = core::fold_case(in.stations[i].name);
            if (name == folded) return static_cast<sg::StationId>(i);
            if (name.starts_with(folded)) {
                found = static_cast<sg::StationId>(i);
                ++begins;
            }
        }
        return begins == 1 ? found : sg::StationId::none;
    }

    [[nodiscard]] std::string status() const {
        const auto& in = infra();
        const auto& st = state();
        std::size_t set = 0, waiting = 0, locked = 0, lost = 0, open = 0;
        for (const auto& r : st.routes) (r.phase == sg::Phase::waiting ? waiting : set) += 1;
        for (const auto& s : st.switches) {
            if (s.locked_by != sg::RouteInstanceId::none) ++locked;
            if (s.position == sg::Position::lost) ++lost;
        }
        for (std::size_t i = 0; i < st.signals.size(); ++i)
            if (in.signals[i].kind != sg::SignalKind::block && !in.signals[i].als_only && permissive(st.signals[i].shown)) ++open;
        return trf("the interlocking on the route: %zu stations, %zu routes; game time %s (tick %llu); trains on it %zu, of them %llu not "
                   "known where; routes set %zu, waiting %zu; switches locked %zu, without control %zu; signals open %zu; a step takes "
                   "%.3f ms (the longest %.2f ms)",
                   in.stations.size(), in.table_routes(), sg::clock_text(st.tick, start_s).c_str(), static_cast<unsigned long long>(st.tick),
                   st.trains.size(), static_cast<unsigned long long>(uncertain), set, waiting, locked, lost, open,
                   steps ? step_ms_sum / static_cast<double>(steps) : 0.0, step_ms_max);
    }

    [[nodiscard]] std::string snapshot() {
        const std::time_t at = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &at);
#else
        localtime_r(&at, &local);
#endif
        char name[48];
        std::strftime(name, sizeof name, "snapshot-%Y%m%d-%H%M%S.json5", &local);
        const auto folder = data / "signalling";
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        const auto file = folder / name;
        std::ofstream f(file, std::ios::binary);
        const auto text = sg::world_snapshot(world(), start_s);
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!f) return trf("the interlocking's snapshot is not written: %s", core::path_text(file).c_str());
        return trf("the interlocking's snapshot: %s (%.1f kB)", core::path_text(file).c_str(), static_cast<double>(text.size()) / 1000.0);
    }

    // --- The cases of wrong signals (docs/server.md, "A wrong signal reported")

    // The line's last minutes with what stands at `signal` now (none: the history alone).
    [[nodiscard]] sg::SignalCase make_case(const sg::SignalId signal, const char* from, const sg::CaseAsk& ask) const {
        const auto& in = infra();
        sg::SignalCase one;
        auto& h = one.head;
        const std::time_t at = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &at);
#else
        localtime_r(&at, &local);
#endif
        char made[32];
        std::strftime(made, sizeof made, "%Y-%m-%d %H:%M:%S", &local);
        h.made = made;
        h.tick = state().tick;
        h.time = sg::clock_text(h.tick, start_s);
        h.route = route;
        h.infra = in.hash;
        h.roads = sg::roads_hash(in);
        h.corrections = corrections_hash;
        h.program = "openRTS " + core::version_text();
        h.rules = sg::rules_version;
        h.from = from;
        h.words = ask.words;
        h.expected = ask.expected;
        if (signal != sg::SignalId::none) {
            const auto& s = in.at(signal);
            const auto native = state().signals[ix(signal)].shown;
            h.signal = s.key;
            h.name = s.name;
            h.station = s.station != sg::StationId::none ? in.at(s.station).name : s.stretch != sg::StretchId::none ? in.at(s.stretch).name : std::string();
            h.native = std::string(sg::aspect_key(native));
            if (const auto* masts = history->masts()) {
                RouteMasts::Mast bare{.id = signal}; // of a signal the map has no mast for
                const auto* mast = history->mast(signal);
                const auto picture = mast ? masts->picture(*mast) : sg::MastLights{};
                if (mast) h.game = sg::lights_key(picture);
                one.card = sg::canon::object();
                masts->put_place(one.card, mast ? *mast : bare);
                masts->put_sides(one.card, mast ? *mast : bare, picture, native);
            }
        }
        one.history = history->kept().record();
        sg::change_sources(one.history, nameless);
        return one;
    }

    // Written down beside the step; the answer is why it is not even begun. `person`: whose limit it counts to, a
    // name that goes nowhere; the server's own console has none.
    [[nodiscard]] std::string report_case(const CaseWaits& waits, const char* from, const sg::CaseAsk& ask, const std::string& person = {}) {
        const auto signal = ask.signal.empty() ? sg::SignalId::none : infra().signal(ask.signal);
        if (!ask.signal.empty() && signal == sg::SignalId::none) return trf("«%s» is not on this line", ask.signal.c_str());
        if (!person.empty())
            if (auto why = cases->may_report(person, clock); !why.empty()) return why;
        auto one = make_case(signal, from, ask);
        auto kept = waits;
        kept.what = one.head.station.empty() ? one.head.name : one.head.station + ", " + one.head.name;
        case_waits.emplace(++case_ticket, std::move(kept));
        cases->report(case_ticket, std::move(one));
        return {};
    }

    void case_asked(const sim::Room::CaseAsked& asked) {
        using What = sg::CaseAsk::What;
        CaseWaits waits{.who = CaseWaits::Who::console, .user = asked.user};
        std::string why;
        if (asked.ask.what == What::report) {
            why = report_case(waits, "console", asked.ask, "console " + asked.name);
        } else if (asked.ask.what == What::list) {
            case_waits.emplace(++case_ticket, waits);
            cases->list(case_ticket);
        } else if (why = cases->may_look("console " + asked.name, clock); why.empty()) {
            case_waits.emplace(++case_ticket, waits);
            if (asked.ask.what == What::open) cases->open(case_ticket, asked.ask.file);
            else cases->history(case_ticket, make_case(sg::SignalId::none, "console", {}));
        }
        if (!why.empty()) room->tell(asked.user, sg::CaseAnswer{.what = asked.ask.what, .error = why, .file = asked.ask.file});
    }

    // A player's: his signal by its item of the track database. One the interlocking does not know is written too.
    void player_report(const std::uint32_t user, const net::v2::SignalReport& report) {
        std::string name;
        for (const auto& u : game.users())
            if (u.id == user) name = u.nick;
        auto id = sg::SignalId::none;
        if (const auto it = by_item.find(report.item); it != by_item.end()) id = it->second;
        const auto unit = signals ? signals->unit_of_item(report.item) : std::nullopt;
        if (id == sg::SignalId::none && unit && history->masts()) id = history->masts()->signal_of(*unit);
        sg::CaseAsk ask{.words = sg::case_words(report.words), .expected = sg::aspect_from(report.expected) ? report.expected : std::string()};
        if (id != sg::SignalId::none) ask.signal = infra().at(id).key;
        else ask.words = sg::case_words(trf("(a signal openRTS does not know, item %u of the map) ", static_cast<unsigned>(report.item)) + ask.words);
        const auto why = report_case({.who = CaseWaits::Who::player, .user = user}, "player", ask, "player " + name);
        if (!why.empty()) (void)game.answer_signal_report(user, {.state = net::v2::SignalAnswer::State::refused, .text = why});
    }

    // What the cases' thread has done meanwhile.
    void answer_cases() {
        for (auto& done : cases->take()) {
            const auto it = case_waits.find(done.ticket);
            if (it == case_waits.end()) continue;
            const auto waits = std::move(it->second);
            case_waits.erase(it);
            auto& a = done.answer;
            using What = sg::CaseAsk::What;
            if (a.what == What::report) {
                if (a.error.empty())
                    game.log_line(trf("signalling: a wrong signal is reported: %s; %s (%.1f MB in %.0f ms)", waits.what.empty() ? tr("the line's history") : waits.what.c_str(),
                                      a.file.c_str(), static_cast<double>(done.bytes) / 1048576.0, done.ms));
                else
                    game.log_line(trf("signalling: a wrong signal is reported (%s) and not written: %s", waits.what.c_str(), a.error.c_str()));
            }
            if (waits.who == CaseWaits::Who::console) {
                room->tell(waits.user, a);
            } else if (waits.who == CaseWaits::Who::player) {
                using State = net::v2::SignalAnswer::State;
                (void)game.answer_signal_report(waits.user, {.state = a.error.empty() ? State::taken : State::refused, .text = a.error.empty() ? waits.what : a.error});
            } else if (a.what == What::list) {
                game.log_line(trf("the cases of wrong signals: %zu", a.cases.size()));
                for (std::size_t i = 0; i < a.cases.size() && i < 30; ++i) {
                    const auto& h = a.cases[i];
                    const auto native = sg::aspect_from(h.native);
                    game.log_line(trf("  %s: %s, %s, %s; the route %s, openRTS %s; «%s»", h.file.c_str(), h.time.c_str(), h.station.c_str(), h.name.c_str(),
                                      h.game.empty() ? "-" : sg::lights_text(sg::lights_from(h.game)).c_str(), native ? sg::aspect_text(*native).c_str() : "-", h.words.c_str()));
                }
            } else if (a.what == What::history && !a.text.empty()) {
                game.log_line(a.text);
            }
        }
    }

    // The route's own signals beside the interlocking's (signalling_compare.hpp).
    [[nodiscard]] std::string compare(const bool on) {
        if (!on) {
            if (!comparison) return tr("the two signallings are not compared");
            comparison->finish();
            const auto text = comparison->status();
            comparison.reset();
            return text + '\n' + tr("the comparison is over");
        }
        if (comparison) return comparison->status();
        if (!signals || !signals->dispatched())
            return tr("the interlocking on the route: the route's signals are not the server's to run, the game's signals stay as they are");
        comparison = std::make_unique<SignallingCompare>(world(), line->binding, *signals, data / "signalling", route, SignallingCompare::Options{});
        if (history) comparison->listen([this](const sg::HistoryCase& one) { history->kept().seen(one); });
        return trf("the route's signals and the interlocking's are compared: %zu signals; the journal of the differences: %s",
                   comparison->totals().signals, core::path_text(comparison->journal()).c_str());
    }

    // Why the interlocking has it so and, where the map's own script lights it, what that one goes by.
    [[nodiscard]] std::string why_text(const sg::SignalId id) const {
        std::string text = sg::signal_full_name(infra(), id) + "\n" + sg::explain_text(world().explain(id));
        const auto& items = line->binding.signal_items;
        if (signals && ix(id) < items.size() && !items[ix(id)].empty())
            if (const auto script = script_why(*signals, items[ix(id)].front())) text += "\n" + sg::explain_text(*script);
        return text;
    }

    // «Огни: сигнализация карты / openRTS»: of one zone (its number from 1), or of all.
    [[nodiscard]] std::string light_zones(const bool ours, const std::optional<std::size_t> one) {
        if (!lights) return tr("the map has no zones of openRTS's signals (ROUTES/<route>/signalling.json5): its own signalling lights all of them");
        std::string answer;
        for (std::size_t i = 0; i < lights->zones().size(); ++i) {
            if (one && *one != i + 1) continue;
            const auto& z = lights->zones()[i];
            const auto line = [&](const std::string& text) { answer += (answer.empty() ? "" : "\n") + text; };
            const auto who = ours ? "openRTS" : tr("the map's signalling");
            if (z.on == ours) {
                line(trf("zone «%s»: its lights are lit by: %s, as before", z.zone.name.c_str(), who));
            } else if (const auto why = lights->busy(i); !why.empty()) {
                line(trf("zone «%s»: the lights do not go over now: %s", z.zone.name.c_str(), why.c_str()));
            } else {
                lights->set(i, ours);
                line(trf("zone «%s»: its lights are lit by: %s", z.zone.name.c_str(), who));
            }
        }
        find_coded_sections();
        return answer.empty() ? trf("there is no zone %zu; there are %zu", one.value_or(0), lights->zones().size()) : answer;
    }

    [[nodiscard]] std::string command(const std::vector<std::string>& words) {
        const auto& in = infra();
        const auto& st = state();
        const auto word = words.size() > 1 ? core::fold_case(words[1]) : std::string();
        const auto help = [] {
            return std::string(tr("signalling [stations | trains | routes <station> [<signal>] | route <station> <signal> <end> [shunt] [В1 …] | cancel <station> "
                                  "<signal> | switch <station> <number> plus|minus | seats | free <name> | auto <station>|all on|off | far <station>|all on|off | snapshot | history [check] | why <station> <signal> | case <station> <signal> [words] | cases | compare [on|off|report] | lights [map|openrts [<zone>] | check] | codes [<station>] | base]: "
                                  "the interlocking on the route; a station by its name, its beginning or its number in `signalling stations`"));
        };
        if (word.empty()) return status();
        if (word == "snapshot") return snapshot();
        if (word == "compare") {
            const auto what = words.size() > 2 ? core::fold_case(words[2]) : std::string();
            if (what == "on" || what == "off") return compare(what == "on");
            if (what == "report") return comparison ? comparison->report() : std::string(tr("the two signallings are not compared"));
            if (!what.empty()) return help();
            return comparison ? comparison->status() : std::string(tr("the two signallings are not compared"));
        }
        if (word == "lights") {
            const auto what = words.size() > 2 ? core::fold_case(words[2]) : std::string();
            if (what == "map" || what == "openrts") {
                std::optional<std::size_t> one;
                if (words.size() > 3) {
                    std::size_t n = 0;
                    const auto& w = words[3];
                    if (const auto r = std::from_chars(w.data(), w.data() + w.size(), n); r.ec != std::errc{} || r.ptr != w.data() + w.size()) return help();
                    one = n;
                }
                return light_zones(what == "openrts", one);
            }
            if (!what.empty() && what != "check") return help();
            if (!lights) return light_zones(true, {});
            if (what.empty()) return lights->status();
            const auto list = lights->unreachable();
            auto answer = trf("lights the zones' masts cannot show: %zu", list.size());
            for (const auto& one : list) answer += "\n  " + one;
            return answer;
        }
        if (word == "codes") {
            if (words.size() < 3) return codes_text();
            const auto id = station_of(words[2]);
            return id == sg::StationId::none ? trf("no station «%s» on the line (signalling stations lists them)", words[2].c_str()) : codes_text(id);
        }
        if (word == "history") {
            if (!history) return tr("the line's history is not kept");
            const auto what = words.size() > 2 ? core::fold_case(words[2]) : std::string();
            if (what.empty()) return history->status();
            if (what != "check") return help();
            case_waits.emplace(++case_ticket, CaseWaits{});
            cases->run(case_ticket, [record = history->kept().record()] { return repeat_text(record); });
            return tr("the line's history is played again beside the server; the answer comes in the journal");
        }
        if (word == "cases") {
            case_waits.emplace(++case_ticket, CaseWaits{});
            cases->list(case_ticket);
            return trf("the cases of wrong signals: %s; the list comes in the journal", core::path_text(cases->folder()).c_str());
        }
        if (word == "seats") return seats();
        if (word == "free" && words.size() >= 3) {
            for (const auto& p : room->people()) {
                if (core::fold_case(p.name) != core::fold_case(words[2])) continue;
                if (!room->free_seat(p.user)) return trf("%s has no seat on the line", p.name.c_str());
                game.log_line(trf("signalling: the server frees the seat of %s", p.name.c_str()));
                return trf("the seat of %s is free", p.name.c_str());
            }
            return trf("no console of «%s» on the line (signalling seats lists them)", words[2].c_str());
        }
        if (word == "auto" && words.size() >= 4) {
            const auto to = core::fold_case(words[3]);
            if (to != "on" && to != "off") return help();
            const bool on = to == "on";
            if (core::fold_case(words[2]) == "all") {
                for (std::size_t i = 0; i < in.stations.size(); ++i) room->simulator().set_automation(static_cast<sg::StationId>(i), on);
                return on ? std::string(tr("the automation sets the routes of every station nobody holds")) : std::string(tr("the automation sets no routes"));
            }
            const auto id = station_of(words[2]);
            if (id == sg::StationId::none) return trf("no station «%s» on the line (signalling stations lists them)", words[2].c_str());
            room->simulator().set_automation(id, on);
            return on ? trf("station %s: the automation sets its routes while nobody holds it", in.at(id).name.c_str())
                      : trf("station %s: the automation sets no routes", in.at(id).name.c_str());
        }
        if (word == "far" && words.size() >= 4) {
            const auto to = core::fold_case(words[3]);
            if (to != "on" && to != "off") return help();
            const bool all = core::fold_case(words[2]) == "all";
            const auto id = all ? sg::StationId::none : station_of(words[2]);
            if (!all && id == sg::StationId::none) return trf("no station «%s» on the line (signalling stations lists them)", words[2].c_str());
            sim::SimAction action;
            action.kind = sim::SimAction::Kind::compound;
            action.on = to == "on";
            for (std::size_t i = 0; i < in.stations.size(); ++i) {
                if ((!all && static_cast<sg::StationId>(i) != id) || st.stations[i].compound == action.on) continue;
                action.object = in.stations[i].name;
                room->simulator().act(action);
            }
            if (all) return action.on ? std::string(tr("routes to a far signal are on at every station")) : std::string(tr("routes to a far signal are off"));
            return action.on ? trf("station %s: routes to a far signal are on", in.at(id).name.c_str())
                             : trf("station %s: routes to a far signal are off", in.at(id).name.c_str());
        }
        if (word == "stations") {
            std::string answer;
            for (std::size_t i = 0; i < in.stations.size(); ++i) {
                const auto& s = in.stations[i];
                std::size_t routes = 0, set = 0;
                for (const auto& r : in.routes)
                    if (r.station == static_cast<sg::StationId>(i) && !r.beyond_entry) ++routes;
                for (const auto& r : st.routes)
                    if (in.at(r.route).station == static_cast<sg::StationId>(i)) ++set;
                const auto control = st.stations[i].control;
                if (!answer.empty()) answer += '\n';
                answer += trf("%zu. %s: %zu switches, %zu signals, %zu routes (set %zu); %s", i + 1, s.name.c_str(), s.switches.size(), s.signals.size(), routes,
                              set, control == sg::Control::dsp ? tr("a DSP holds it") : control == sg::Control::dc ? tr("the DNC holds it") : tr("nobody holds it"));
                if (room->simulator().automation(static_cast<sg::StationId>(i))) answer += tr(", the automation sets its routes");
                if (st.stations[i].compound) answer += tr(", routes to a far signal");
            }
            return answer;
        }
        if (word == "trains") {
            std::string answer = trf("trains on the line: %zu", st.trains.size());
            for (const auto& t : st.trains) {
                std::string where;
                for (std::size_t k = 0; k < t.sections.size() && k < 4; ++k) {
                    const auto& s = in.at(t.sections[k]);
                    where += (where.empty() ? "" : ", ") + (s.station != sg::StationId::none ? in.at(s.station).name + " " + s.name : s.name);
                }
                if (t.sections.size() > 4) where += ", …";
                answer += '\n';
                answer += trf("  train %llu%s%s: %s, %s; %s", static_cast<unsigned long long>(t.id), t.number.empty() ? "" : " № ", t.number.c_str(),
                              t.dir > 0 ? tr("odd direction") : tr("even direction"), t.standing ? tr("stands") : tr("runs"), where.c_str());
            }
            return answer;
        }
        if (words.size() < 3) return help();
        const auto station = station_of(words[2]);
        if (station == sg::StationId::none) return trf("no station «%s» on the line (signalling stations lists them)", words[2].c_str());
        const auto& name = in.at(station).name;
        const auto signal_of = [&](const std::string& w) { return in.signal(name + ":" + w); };
        if (word == "routes") {
            std::string answer;
            if (words.size() > 3) {
                const auto signal = signal_of(words[3]);
                if (signal == sg::SignalId::none) return trf("station %s has no signal «%s»", name.c_str(), words[3].c_str());
                const auto routes = in.routes_from(signal);
                answer = trf("%s, from %s: %zu routes", name.c_str(), words[3].c_str(), routes.size());
                std::size_t shown = 0;
                for (const auto id : routes) {
                    if (shown++ == 60) {
                        answer += '\n' + std::string(tr("  …"));
                        break;
                    }
                    const auto& r = in.at(id);
                    answer += '\n';
                    answer += trf("  %s (%s)", r.name.c_str(), r.kind == sg::RouteKind::shunting ? tr("shunting") : tr("a train route"));
                }
                return answer;
            }
            std::string starts;
            std::size_t count = 0;
            for (const auto signal : in.at(station).signals) {
                const auto n = in.routes_from(signal).size();
                if (n == 0) continue;
                count += n;
                starts += (starts.empty() ? "" : ", ") + in.at(signal).name + " " + std::to_string(n);
            }
            return trf("%s: %zu routes, by their first signal: %s", name.c_str(), count, starts.c_str());
        }
        if (word == "route" && words.size() >= 5) {
            const auto start = signal_of(words[3]);
            if (start == sg::SignalId::none) return trf("station %s has no signal «%s»", name.c_str(), words[3].c_str());
            sg::SetRoute ask;
            ask.start = start;
            // After the end: the station's variant buttons (another way than the main one), or any word, a shunting route.
            std::vector<sg::VariantId> through;
            for (std::size_t w = 5; w < words.size(); ++w) {
                auto button = sg::VariantId::none;
                for (std::size_t v = 0; v < in.variants.size(); ++v)
                    if (in.variants[v].station == station && core::fold_case(in.variants[v].name) == core::fold_case(words[w])) button = static_cast<sg::VariantId>(v);
                if (button != sg::VariantId::none) through.push_back(button);
                else ask.kind = sg::RouteKind::shunting;
            }
            const auto end_signal = signal_of(words[4]);
            const auto end_section = in.section(name + ":" + words[4]);
            if (end_signal != sg::SignalId::none && in.find_route(start, end_signal, sg::SectionId::none, ask.kind)) ask.end.signal = end_signal;
            else if (end_section != sg::SectionId::none) ask.end.section = end_section;
            else if (end_signal != sg::SignalId::none) ask.end.signal = end_signal;
            else return trf("station %s has neither a signal nor a section «%s»", name.c_str(), words[4].c_str());
            if (!through.empty()) {
                const auto* r = sg::find_route(in, start, through, ask.end.signal, ask.end.section, ask.kind);
                if (!r) return trf("%s: no route from %s to %s via %s", name.c_str(), words[3].c_str(), words[4].c_str(), sg::variant_names(in, through).c_str());
                ask.route = static_cast<sg::RouteId>(r - in.routes.data());
            }
            auto preview = world().preview(ask);
            if (preview.route == sg::RouteId::none && ask.kind == sg::RouteKind::train && st.stations[ix(station)].compound) {
                // Past the first train signal: the routes to it and on from it, together.
                ask.compound = true;
                preview = world().preview(ask);
                ask.chain = preview.chain;
            }
            if (preview.route == sg::RouteId::none) return trf("%s: %s", name.c_str(), sg::describe(preview.reasons, in, &st).c_str());
            const auto route = ask.compound ? sg::chain_name(in, preview.chain) : in.at(preview.route).name;
            ask.source = tr("the server's console");
            (void)submit(ask, trf("%s, route %s", name.c_str(), route.c_str()));
            if (preview.reasons.empty()) return trf("%s, route %s: asked, nothing stands against it", name.c_str(), route.c_str());
            return trf("%s, route %s: asked; now against it: %s", name.c_str(), route.c_str(), sg::describe(preview.reasons, in, &st).c_str());
        }
        if (word == "why" && words.size() >= 4) {
            // The station's own, or the block signals of that name on the stretches at it.
            std::vector<sg::SignalId> found;
            if (const auto own = signal_of(words[3]); own != sg::SignalId::none) found.push_back(own);
            else
                for (std::size_t i = 0; i < in.signals.size(); ++i) {
                    const auto& s = in.signals[i];
                    if (s.stretch == sg::StretchId::none || s.name != words[3]) continue;
                    if (const auto& stretch = in.at(s.stretch); stretch.a == station || stretch.b == station) found.push_back(static_cast<sg::SignalId>(i));
                }
            if (found.empty()) return trf("station %s has no signal «%s»", name.c_str(), words[3].c_str());
            std::string answer;
            for (const auto id : found) answer += (answer.empty() ? "" : "\n") + why_text(id);
            return answer;
        }
        if (word == "case" && words.size() >= 4) {
            const auto signal = signal_of(words[3]);
            if (signal == sg::SignalId::none) return trf("station %s has no signal «%s»", name.c_str(), words[3].c_str());
            std::string said;
            for (std::size_t w = 4; w < words.size(); ++w) said += (w == 4 ? "" : " ") + words[w];
            if (auto why = report_case({}, "server", {.signal = in.at(signal).key, .words = said}); !why.empty()) return why;
            return trf("%s, signal %s: the case is being written, the answer comes in the journal", name.c_str(), words[3].c_str());
        }
        if (word == "cancel" && words.size() >= 4) {
            const auto start = signal_of(words[3]);
            if (start == sg::SignalId::none) return trf("station %s has no signal «%s»", name.c_str(), words[3].c_str());
            const sg::RouteInstance* found = st.from_signal(in, start);
            if (!found)
                for (const auto& r : st.routes)
                    if (in.at(r.route).start == start) found = &r;
            if (!found) return trf("%s: no route is set from signal %s", name.c_str(), words[3].c_str());
            const auto route = cancelled(found->id);
            (void)submit(sg::CancelRoute{found->id}, trf("%s, the cancel of route %s", name.c_str(), route.c_str()));
            return trf("%s, the cancel of route %s: asked", name.c_str(), route.c_str());
        }
        if (word == "switch" && words.size() >= 5) {
            const auto sw = in.sw(name + ":" + words[3]);
            if (sw == sg::SwitchId::none) return trf("station %s has no switch «%s»", name.c_str(), words[3].c_str());
            const auto to = core::fold_case(words[4]);
            if (to != "plus" && to != "minus" && to != "+" && to != "-") return help();
            const bool minus = to == "minus" || to == "-";
            (void)submit(sg::ThrowSwitch{sw, minus, false}, trf("%s, switch %s to %s", name.c_str(), words[3].c_str(), minus ? tr("minus") : tr("plus")));
            return trf("%s, switch %s to %s: asked", name.c_str(), words[3].c_str(), minus ? tr("minus") : tr("plus"));
        }
        return help();
    }
};

// The request that names a route of the table (the main one of its ends).
static sg::SetRoute request_of(const sg::Route& r) {
    sg::SetRoute ask;
    ask.start = r.start;
    ask.kind = r.kind;
    if (r.cls == sg::RouteClass::departure) ask.end.section = r.beyond;
    else if (r.to_signal()) ask.end.signal = r.next_signal;
    else if (r.behind_signal || r.destination == sg::SectionId::none) ask.end.signal = r.end_signal != sg::SignalId::none ? r.end_signal : r.next_signal;
    else ask.end.section = r.destination;
    if (ask.end.signal == sg::SignalId::none && ask.end.section == sg::SectionId::none) ask.end.section = r.beyond;
    return ask;
}

std::optional<SignallingRouteHost::MapSignal> SignallingRouteHost::map_signal(const std::uint32_t item) const {
    const auto it = impl_->by_item.find(item);
    if (it == impl_->by_item.end()) return std::nullopt;
    const auto& in = impl_->infra();
    const auto& st = impl_->world().state();
    const auto& s = in.at(it->second);
    MapSignal menu;
    const auto* inst = st.from_signal(in, it->second);
    menu.title = in.at(s.station).name + ", " + s.name;
    if (inst) menu.set = in.at(inst->route).name;
    std::set<sg::RouteId> seen;
    for (const auto id : in.routes_from(it->second)) {
        // Several ways between the same ends: the one a request for those ends gives.
        const auto preview = impl_->world().preview(request_of(in.at(id)));
        if (preview.route == sg::RouteId::none || !seen.insert(preview.route).second) continue;
        const auto& r = in.at(preview.route);
        menu.routes.push_back(MapRoute{r.name, static_cast<std::uint32_t>(ix(preview.route)), r.kind == sg::RouteKind::shunting});
    }
    return menu;
}

std::optional<sg::Explanation> SignallingRouteHost::map_why(const std::uint32_t item) const {
    const auto& items = impl_->line->binding.signal_items;
    for (std::size_t i = 0; i < items.size() && i < impl_->infra().signals.size(); ++i)
        if (std::find(items[i].begin(), items[i].end(), item) != items[i].end()) return impl_->world().explain(static_cast<sg::SignalId>(i));
    return std::nullopt;
}

std::string SignallingRouteHost::map_route(const std::uint32_t route) {
    const auto& in = impl_->infra();
    if (route >= in.table_routes()) return {};
    const auto& r = in.routes[route];
    auto ask = request_of(r);
    ask.source = tr("the server's map");
    const auto preview = impl_->world().preview(ask);
    const auto& station = in.at(r.station).name;
    (void)impl_->submit(ask, trf("%s, route %s", station.c_str(), r.name.c_str()));
    if (preview.reasons.empty()) return trf("%s, route %s: asked, nothing stands against it", station.c_str(), r.name.c_str());
    return trf("%s, route %s: asked; now against it: %s", station.c_str(), r.name.c_str(),
               sg::describe(preview.reasons, in, &impl_->world().state()).c_str());
}

std::string SignallingRouteHost::map_cancel(const std::uint32_t item) {
    const auto it = impl_->by_item.find(item);
    if (it == impl_->by_item.end()) return {};
    const auto& in = impl_->infra();
    const auto& st = impl_->world().state();
    const sg::RouteInstance* found = st.from_signal(in, it->second);
    if (!found)
        for (const auto& r : st.routes)
            if (in.at(r.route).start == it->second) found = &r;
    const auto& station = in.at(in.at(it->second).station).name;
    if (!found) return trf("%s: no route is set from signal %s", station.c_str(), in.at(it->second).name.c_str());
    const auto route = impl_->cancelled(found->id);
    (void)impl_->submit(sg::CancelRoute{found->id}, trf("%s, the cancel of route %s", station.c_str(), route.c_str()));
    return trf("%s, the cancel of route %s: asked", station.c_str(), route.c_str());
}

std::optional<SignallingRouteHost::MapSwitch> SignallingRouteHost::map_switch(const std::uint32_t node) const {
    const auto it = impl_->by_junction.find(node);
    if (it == impl_->by_junction.end()) return std::nullopt;
    const auto& in = impl_->infra();
    const auto& st = impl_->world().state();
    const auto& def = in.at(it->second);
    const auto& s = st.switches[ix(it->second)];
    MapSwitch menu;
    menu.minus = s.minus;
    const char* position = s.position == sg::Position::lost ? tr("no control (a switch)") : s.position == sg::Position::moving ? tr("is being thrown")
                           : s.minus ? tr("minus") : tr("plus");
    const auto* inst = st.instance(s.locked_by);
    menu.title = inst ? trf("%s, switch %s: %s, locked in route %s", in.at(def.station).name.c_str(), def.number.c_str(), position, in.at(inst->route).name.c_str())
                      : trf("%s, switch %s: %s", in.at(def.station).name.c_str(), def.number.c_str(), position);
    return menu;
}

std::string SignallingRouteHost::map_throw(const std::uint32_t node, const bool minus) {
    const auto it = impl_->by_junction.find(node);
    if (it == impl_->by_junction.end()) return {};
    const auto& in = impl_->infra();
    const auto& def = in.at(it->second);
    const auto& station = in.at(def.station).name;
    (void)impl_->submit(sg::ThrowSwitch{it->second, minus, false}, trf("%s, switch %s to %s", station.c_str(), def.number.c_str(), minus ? tr("minus") : tr("plus")));
    return trf("%s, switch %s to %s: asked", station.c_str(), def.number.c_str(), minus ? tr("minus") : tr("plus"));
}

void SignallingRouteHost::attach_console(const std::uint32_t user, const std::string& name, std::function<void(std::uint32_t, std::string)> out) {
    impl_->local[user] = std::move(out);
    impl_->gone.erase(user);
    if (!impl_->room->has(user)) impl_->room->enter(user, name);
}

void SignallingRouteHost::console_says(const std::uint32_t user, const std::uint32_t type, const std::string& text) {
    if (!impl_->local.contains(user)) return;
    ++impl_->taken;
    impl_->room->receive(user, type, text);
}

void SignallingRouteHost::detach_console(const std::uint32_t user) {
    impl_->local.erase(user);
}

SignallingRouteHost::SignallingRouteHost() = default;
// The game is not touched as the host goes: the session takes it down with the game (the locks it
// put on the game's switches go with the game's track).
SignallingRouteHost::~SignallingRouteHost() {
    if (!impl_) return;
    *impl_->alive = false;
    impl_->game.set_route_system(nullptr);
}

std::unique_ptr<SignallingRouteHost> SignallingRouteHost::start(GameServer& game, simulation::TrackNetwork& network, simulation::SignalSystem* signals,
                                                               const formats::RouteDatabase& database, const std::string& route,
                                                               const std::filesystem::path& data, std::string& error,
                                                               std::vector<std::string>& lines, const simulation::Electrification* wire,
                                                               const std::vector<formats::WorldObjectPlacement>* world, const float route_limit,
                                                               const sg::RouteCorrections* corrections, const sg::LineExtras& extras) {
    const auto began = std::chrono::steady_clock::now();
    // With the route's sigcfg: a white lens the heads' type names do not say is added to the signal's
    // letters (the invitation is asked only where the mast has one, rules 16).
    // With its electrification: the consoles hatch the tracks that have no wire. With the world's LevelCr
    // objects: they show the level crossings.
    auto built = sg::build_route_line(network, database, {}, {}, signals ? &signals->config() : nullptr, wire, world, route_limit,
                                      corrections ? *corrections : sg::RouteCorrections{}, extras);
    if (!built.ok()) {
        error = trf("the interlocking on the route: %s", built.error.c_str());
        return nullptr;
    }
    std::unique_ptr<SignallingRouteHost> host(new SignallingRouteHost());
    host->impl_ = std::make_unique<Impl>(game, network);
    auto& impl = *host->impl_;
    impl.signals = signals;
    impl.data = data;
    impl.route = route;
    impl.line = built.line;
    for (const auto& item : network.database().items)
        if (!item.station_code.empty()) impl.station_codes.try_emplace(sg::station_key(item.station), formats::station_code_figures(item.station_code));
    const auto& in = impl.infra();
    // The line as the consoles take it: the same texts a console will read are read here first.
    // What they give is the line the room keeps; where they do not give the same graph (a fault
    // of the program) the interlocking runs on and the consoles are told there is no line for them.
    auto files = sg::console_files(*impl.line, route, core::fold_case(route), sg::RouteBuildOptions{}.search);
    sim::LineFiles line_files;
    line_files.main = files.main;
    line_files.texts = std::move(files.texts);
    std::size_t bytes = 0;
    for (const auto& [name, text] : line_files.texts) bytes += text.size();
    auto console_line = std::make_shared<sim::Line>();
    console_line->name = route;
    console_line->file = "line";
    console_line->route = core::fold_case(route);
    if (auto loaded = sim::load_line(line_files); loaded.ok() && loaded.line->infra->hash == in.hash) {
        *console_line = *loaded.line;
    } else {
        impl.consoles_note = loaded.ok() ? std::string(tr("the consoles get no line: its texts give another graph when read back"))
                                         : trf("the consoles get no line: %s", loaded.error.c_str());
        for (const auto& s : in.stations) console_line->stations.push_back({s.name, static_cast<double>(s.at_mm) / 1e6, {}});
        console_line->sections.push_back({route, {}});
        for (std::size_t i = 0; i < in.stations.size(); ++i) console_line->sections.front().stations.push_back(static_cast<sg::StationId>(i));
        console_line->files = std::make_shared<const sim::LineFiles>();
    }
    // The ids of the binding are this graph's.
    console_line->infra = impl.line->infra;
    console_line->scenario = {};
    console_line->scenario.start_s = static_cast<std::int64_t>(game.time_of_day());
    console_line->scenario.quick_release = !game.release_delay();
    impl.console_line = console_line;
    impl.room = std::make_unique<sim::Room>(impl.console_line, sim::Room::Options{.trainer = false, .outside = true, .voice = game.voice()});
    // The selector's voice: the room says who hears a console's microphone.
    game.set_selector_hears([self = host->impl_.get(), alive = impl.alive](const std::uint32_t user) {
        return *alive ? self->room->hears(user) : std::vector<std::uint32_t>{};
    });
    impl.occupancy = std::make_unique<sg::OccupancyBuilder>(in, impl.line->binding);
    if (world && !in.road_crossings.empty()) {
        // A player's game knows a crossing by the track items its objects name.
        std::vector<std::vector<std::uint32_t>> items(in.road_crossings.size());
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (in.road_crossings[i].places.empty()) continue;
            for (const auto n : impl.line->crossings[i].objects)
                if (n < world->size()) items[i].insert(items[i].end(), (*world)[n].rail_items.begin(), (*world)[n].rail_items.end());
        }
        if (std::any_of(in.road_crossings.begin(), in.road_crossings.end(), [](const sg::RoadCrossing& c) { return c.places.empty(); }))
            impl.crossings = std::make_unique<sg::CrossingWatch>(network, impl.line->crossings, *world, route_limit);
        game.set_level_crossings(std::move(items));
    }
    impl.start_s = console_line->scenario.start_s;
    impl.bind();
    impl.light_humps({});
    impl.code_humps();
    impl.ground_humps();
    impl.history = std::make_unique<SignallingHistory>(impl.world(), impl.line->binding, signals && signals->dispatched() ? signals : nullptr, impl.start_s);
    impl.room->simulator().set_watcher(&impl.history->kept());
    impl.corrections_hash = corrections ? corrections->hash : std::string();
    impl.cases = std::make_unique<SignallingCases>(data / "signalling" / "cases", SignallingCases::Options{});
    game.set_signal_reports([self = host->impl_.get(), alive = impl.alive](const std::uint32_t user, const net::v2::SignalReport& report) {
        if (*alive) self->player_report(user, report);
    });
    game.set_route_system(host->impl_.get());
    game.set_signalling_handler([self = host->impl_.get(), alive = impl.alive](const std::uint32_t user, const std::uint32_t type, const net::ByteView body) {
        if (*alive) self->message(user, type, body);
    });
    impl.built_ms = ms_since(began);
    lines.push_back(trf("the interlocking on the route: %zu stations, %zu routes, %zu switches (%zu on the game's junctions), %zu signals (%zu "
                        "open and close the game's); built in %.0f ms",
                        in.stations.size(), in.table_routes(), in.switches.size(), impl.points_bound, in.signals.size(), impl.lamps_bound, impl.built_ms));
    for (const auto& note : impl.line->correction_notes) lines.push_back(trf("the interlocking on the route: %s", note.c_str()));
    if (impl.line->report.traps != 0)
        lines.push_back(trf("the interlocking on the route: %zu trap switches: they stand into their dead ends and go back there by themselves", impl.line->report.traps));
    if (impl.on_ways != 0)
        lines.push_back(trf("the interlocking on the route: %zu train signals of the game without a name stand on its routes: they open and close with them", impl.on_ways));
    if (!signals || !signals->dispatched())
        lines.push_back(tr("the interlocking on the route: the route's signals are not the server's to run, the game's signals stay as they are"));
    if (impl.consoles_note.empty())
        lines.push_back(trf("the interlocking on the route: the consoles' line is %.0f kB of texts; diagrams of %zu stations (%zu without one), %zu "
                            "pieces of track on them (%zu off the graph), %zu signals (%zu the interlocking does not know are not drawn)",
                            static_cast<double>(bytes) / 1000.0, in.stations.size() - files.stations_without, files.stations_without, files.pieces,
                            files.pieces_unbound, files.signals, files.signals_dropped));
    else
        lines.push_back(trf("the interlocking on the route: %s", impl.consoles_note.c_str()));
    return host;
}

void SignallingRouteHost::step(const double real_seconds) {
    impl_->step(real_seconds);
}

std::string SignallingRouteHost::command(const std::vector<std::string>& words) {
    return impl_->command(words);
}

void SignallingRouteHost::set_zones(const sg::SignallingFile& file, const bool ours, std::vector<std::string>& lines) {
    auto& impl = *impl_;
    impl.lights.reset();
    impl.hump_lights.reset();
    impl.coding.reset();
    impl.find_coded_sections();
    // His codes of the stations, over those of the platforms' markers.
    for (const auto& [station, code] : file.esr) impl.station_codes.insert_or_assign(sg::station_key(station), formats::station_code_figures(code));
    impl.code_humps();
    std::vector<std::string> notes;
    auto zones = sg::resolve_zones(file, impl.infra(), notes);
    auto coded = sg::coding_settings(file, impl.infra(), sg::CodingTable::built_in()->settings(), notes);
    for (const auto& note : notes) lines.push_back(trf("signalling.json5: %s", note.c_str()));
    impl.light_humps(zones);
    if (zones.empty()) return;
    if (!impl.signals || !impl.signals->dispatched()) {
        lines.push_back(tr("signalling.json5: the route's signals are not the server's to run, the zones are left to the map"));
        return;
    }
    impl.lights = std::make_unique<SignallingLights>(impl.world(), impl.line->binding, *impl.signals, std::move(zones),
                                                     [&impl](const std::string& text) { impl.game.log_line(trf("signalling: %s", text.c_str())); });
    if (ours)
        for (std::size_t i = 0; i < impl.lights->zones().size(); ++i) impl.lights->set(i, true);
    impl.coding = std::make_unique<sg::Coding>(impl.infra(), impl.world().aspects());
    impl.coding->settings = std::move(coded);
    impl.find_coded_sections();
    lines.push_back(impl.lights->status());
}

std::string SignallingRouteHost::light_zones(const bool ours, const std::optional<std::size_t> zone) {
    return impl_->light_zones(ours, zone);
}

const SignallingLights* SignallingRouteHost::lights() const noexcept {
    return impl_->lights.get();
}

const signalling::RouteLine& SignallingRouteHost::line() const noexcept {
    return *impl_->line;
}

const signalling::World& SignallingRouteHost::world() const noexcept {
    return impl_->world();
}

signalling::sim::Room& SignallingRouteHost::room() noexcept {
    return *impl_->room;
}

double SignallingRouteHost::build_ms() const noexcept {
    return impl_->built_ms;
}

std::optional<SignallingRouteHost::Junction> SignallingRouteHost::junction_of(const std::uint32_t sw) const {
    if (sw >= impl_->points.size() || !impl_->points[sw].bound()) return std::nullopt;
    const auto& p = impl_->points[sw];
    return Junction{p.junction, p.plus, p.minus};
}

std::optional<std::uint32_t> SignallingRouteHost::unit_of(const std::uint32_t signal) const {
    return signal < impl_->lamps.size() ? impl_->lamps[signal].unit : std::nullopt;
}

std::vector<std::uint32_t> SignallingRouteHost::units_along(const std::uint32_t route) const {
    return route < impl_->on_way.size() ? impl_->on_way[route] : std::vector<std::uint32_t>{};
}

std::size_t SignallingRouteHost::switches_bound() const noexcept {
    return impl_->points_bound;
}

std::size_t SignallingRouteHost::signals_bound() const noexcept {
    return impl_->lamps_bound;
}

std::string SignallingRouteHost::compare(const bool on) {
    return impl_->compare(on);
}

const SignallingCompare* SignallingRouteHost::comparison() const noexcept {
    return impl_->comparison.get();
}

const signalling::History& SignallingRouteHost::history() const noexcept {
    return impl_->history->kept();
}

void SignallingRouteHost::keep_history(const bool on) {
    impl_->history_on = on;
    impl_->room->simulator().set_watcher(on ? &impl_->history->kept() : nullptr);
}

std::pair<double, double> SignallingRouteHost::step_ms() const noexcept {
    return {impl_->steps ? impl_->step_ms_sum / static_cast<double>(impl_->steps) : 0.0, impl_->step_ms_max};
}

} // namespace openrts::server
