// The interlocking on the server's own route (include/openrts/server/signalling_route_host.hpp).

#include <openrts/server/signalling_route_host.hpp>

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/net/v2/signalling.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/occupancy.hpp>
#include <openrts/signalling/route_line.hpp>
#include <openrts/signalling/sim/room.hpp>
#include <openrts/signalling/way.hpp>
#include <openrts/signalling/world.hpp>
#include <openrts/simulation/train_route.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <fstream>
#include <map>
#include <optional>
#include <set>

namespace openrts::server {

namespace sg = signalling;
namespace sim = signalling::sim;
using ui::tr;
using ui::trf;

namespace {

constexpr double tick_s = 0.1;        // the World's tick, of game time
constexpr int ticks_a_step = 20;      // no more in one step of the server: a long step does not run the line after it
constexpr std::uint32_t no_branch = 0xFFFFFFFFu;
constexpr double seat_kept_s = 60.0;  // a seat waits that long for its console to come back
constexpr double people_period_s = 0.5;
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

    std::shared_ptr<const sg::RouteLine> line;
    // The line as the consoles take it, and its room: the interlocking (the room's simulator
    // keeps the World, its field given here), the seats, each console's session.
    std::shared_ptr<const sim::Line> console_line;
    std::unique_ptr<sim::Room> room;
    std::unique_ptr<sg::OccupancyBuilder> occupancy;
    sg::Field field;
    std::vector<sim::LineTrain> trains;
    double clock = 0.0, people_at = 0.0; // real seconds
    std::map<std::uint32_t, double> gone; // a console's user who went: when
    std::uint64_t sent = 0, sent_bytes = 0, taken = 0;
    std::string consoles_note; // why the consoles get no line; empty: they do
    // The game's handler of the consoles' messages outlives the host by a moment as the session goes.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    std::vector<sg::TrainPlace> places;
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
        std::uint64_t asked = 0;  // the throw asked for the game's change: its command
        [[nodiscard]] bool bound() const { return plus != no_branch && minus != no_branch; }
    };
    std::vector<Point> points;
    // A signal and its RTS unit.
    struct Lamp {
        std::optional<std::uint32_t> unit;
        std::uint8_t opened = 0; // by this host: 1 the unit open, 2 an aspect held (the white, the invitation)
    };
    std::vector<Lamp> lamps;
    std::size_t lamps_bound = 0, points_bound = 0;
    // The map console's picks: a signal by its item of the track database, a switch by its junction.
    std::map<std::uint32_t, std::function<void(std::uint32_t, std::string)>> local; // the consoles attached by hand (the tests')
    std::map<std::uint32_t, sg::SignalId> by_item;
    std::map<std::uint32_t, sg::SwitchId> by_junction;
    std::vector<char> edge_taken, section_taken;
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
        const bool ok = game.set_junction(p.junction, minus ? p.minus : p.plus, std::nullopt, error);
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
            const auto* node = network.node(p.junction);
            if (!node || node->kind != formats::TrackNodeKind::junction || i >= b.switch_ways.size()) continue;
            const auto& ways = b.switch_ways[i];
            // A way joined to the junction by both its ends names no branch.
            if (ways[0] == ways[1]) continue;
            for (std::size_t k = 1; k < node->pins.size(); ++k) {
                if (node->pins[k].node == ways[0]) p.plus = static_cast<std::uint32_t>(k - 1);
                if (node->pins[k].node == ways[1]) p.minus = static_cast<std::uint32_t>(k - 1);
            }
            if (!p.bound()) continue;
            ++points_bound;
            by_junction.emplace(p.junction, static_cast<sg::SwitchId>(i));
            // The points lie where the game has them.
            if (const auto minus = game_minus(p)) room->simulator().set_switch(static_cast<sg::SwitchId>(i), *minus);
        }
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
        edge_taken.assign(in.edges.size(), 0);
        section_taken.assign(in.sections.size(), 0);
    }

    void say(const sg::StationId station, const std::string& text) {
        if (station != sg::StationId::none) game.log_line(trf("signalling, %s: %s", infra().at(station).name.c_str(), text.c_str()));
        else game.log_line(trf("signalling: %s", text.c_str()));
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
            trains.push_back(std::move(row));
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
                    if (!e.edges.empty()) row.section = in.edges[e.edges.front()].section;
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
        std::sort(signals_changed.begin(), signals_changed.end());
        signals_changed.erase(std::unique(signals_changed.begin(), signals_changed.end()), signals_changed.end());
        for (const auto id : signals_changed) {
            auto& lamp = lamps[ix(id)];
            if (!lamp.unit) continue;
            const auto unit = *lamp.unit;
            const auto shown = st.signals[ix(id)].shown;
            const auto mode = signals->unit_mode(unit);
            if (permissive(shown)) {
                // The dispatcher's own pick of an aspect stays; a unit open or automatic already shows its own.
                if (signals->unit_pinned(unit) || mode != simulation::UnitMode::manual) continue;
                if (shown == sg::Aspect::white) {
                    signals->hold_aspect(unit, formats::SignalAspect::restricting, false);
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

    // What the interlocking would be asked for the way, and what it would answer now.
    struct Looked {
        Answer answer;
        sg::Way way;
        std::vector<char> ask;   // by step: to be asked (not standing already, not in place)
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
        l.way = sg::way_over(in, line->binding, spans, shunting ? sg::RouteKind::shunting : sg::RouteKind::train, from_signal);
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
                const auto other = sg::way_over(in, line->binding, spans, sg::RouteKind::shunting, from_signal);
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
        for (const auto& step : w.steps) (step.route != sg::RouteId::none ? a.routes : a.switches) += 1;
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
                // Standing from this signal already (a train before this one took the same way, a
                // dispatcher set it, this way asked it before): shared, not asked again.
                if (const auto* other = st.from_signal(in, r.start); other && other->route == step.route) continue;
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
                    if (reason.code == sg::ReasonCode::stretch_direction && r.stretch != sg::StretchId::none)
                        l.turns.push_back({r.stretch, r.stretch_track, r.dir, id, 0});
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
        if (a.routes == 0 && a.switches == 0) a.text = tr("the interlocking: no signal and no switch on the way");
        else if (a.routes == 0) a.text = trf("the interlocking: no route on the way, %zu switches thrown by themselves (not locked)", a.switches);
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
        if (track.dir == t.dir || track.asked != 0 || track.changing_until != 0) return;
        if (in.at(t.stretch).tracks[t.track].one_way) return;
        for (const auto sec : in.at(t.stretch).tracks[t.track].sections)
            if (st.sections[ix(sec)].occupancy != sg::Occupancy::free) return;
        for (const auto& inst : st.routes) {
            const auto& r = in.at(inst.route);
            if (inst.phase != sg::Phase::waiting && r.cls == sg::RouteClass::departure && r.stretch == t.stretch && r.stretch_track == t.track) return;
        }
        (void)submit(sg::ChangeDirection{t.stretch, t.track},
                     trf("%s, the direction of the stretch for its route", way_label(t.way).c_str()));
    }

    Answer set_way(const std::uint32_t id, const simulation::RouteLeg& leg, const GameServer::RouteKind kind, const bool from_signal) override {
        auto l = look(id, leg, kind, from_signal);
        if (!l.answer.ok || !l.way.on_line()) return l.answer;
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
            if (i && !wanted(i->route)) (void)submit(sg::CancelRoute{inst}, trf("%s, the cancel of route %s", label.c_str(), in.at(i->route).name.c_str()));
        }
        std::erase_if(mine.instances, [&](const sg::RouteInstanceId inst) {
            const auto* i = state().instance(inst);
            return !i || !wanted(i->route);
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

    void end_way(const std::uint32_t id) override {
        const auto it = ways.find(id);
        if (it == ways.end()) return;
        for (const auto& [command, _] : it->second.pending) way_commands.erase(command);
        std::erase_if(turns, [&](const Turn& t) { return t.way == id; });
        ways.erase(it);
    }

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
        std::erase_if(turns, [&](const Turn& t) { return !ways.contains(t.way) || st.stretches[ix(t.stretch)][t.track].dir == t.dir; });
        for (auto& t : turns)
            if (ticks >= t.again) ask_turn(t);
    }

    void step(const double real_seconds) {
        const auto began = std::chrono::steady_clock::now();
        if (!game.paused()) pending_s += real_seconds * static_cast<double>(game.clock_speed());
        // A long stop of the server (a debugger, a save) is not run after.
        pending_s = (std::min)(pending_s, tick_s * ticks_a_step);
        // The line's time is the game's: the consoles are told how it runs, none of them runs it.
        room->set_clock(static_cast<int>(std::clamp(std::lround(game.clock_speed()), 1L, 10L)), game.paused());
        if (pending_s >= tick_s) {
            read_field();
            for (int n = 0; n < ticks_a_step && pending_s >= tick_s; ++n) {
                pending_s -= tick_s;
                room->simulator().set_field(field);
                room->step();
                ++ticks;
                take_output();
                // A throw or a run-through is told once.
                field.thrown.clear();
            }
            step_ways();
            write_game();
        } else if (room->step_wanted()) {
            // A seat taken or left while the game stands takes its tick.
            read_field();
            room->simulator().set_field(field);
            room->step();
            ++ticks;
            take_output();
            write_game();
        } else {
            // What the consoles asked meanwhile is answered.
            room->advance(0.0);
        }
        consoles(real_seconds);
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

    void consoles(const double real_seconds) {
        clock += real_seconds;
        if (clock - people_at >= people_period_s) {
            people_at = clock;
            room->set_voice(game.voice());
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
        namespace canon = sg::canon;
        auto v = canon::object();
        canon::put(v, "format", canon::number(sg::format_version));
        canon::put(v, "rules", canon::number(sg::rules_version));
        canon::put(v, "infra", canon::text(infra().hash));
        canon::put(v, "time", canon::text(sg::clock_text(state().tick, start_s)));
        canon::put(v, "world", world().save());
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
        const auto text = sg::canonical_text(v);
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!f) return trf("the interlocking's snapshot is not written: %s", core::path_text(file).c_str());
        return trf("the interlocking's snapshot: %s (%.1f kB)", core::path_text(file).c_str(), static_cast<double>(text.size()) / 1000.0);
    }

    [[nodiscard]] std::string command(const std::vector<std::string>& words) {
        const auto& in = infra();
        const auto& st = state();
        const auto word = words.size() > 1 ? core::fold_case(words[1]) : std::string();
        const auto help = [] {
            return std::string(tr("signalling [stations | trains | routes <station> [<signal>] | route <station> <signal> <end> [shunt] | cancel <station> "
                                  "<signal> | switch <station> <number> plus|minus | seats | free <name> | auto <station>|all on|off | snapshot]: "
                                  "the interlocking on the route; a station by its name, its beginning or its number in `signalling stations`"));
        };
        if (word.empty()) return status();
        if (word == "snapshot") return snapshot();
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
            ask.kind = words.size() > 5 ? sg::RouteKind::shunting : sg::RouteKind::train;
            const auto end_signal = signal_of(words[4]);
            const auto end_section = in.section(name + ":" + words[4]);
            if (end_signal != sg::SignalId::none && in.find_route(start, end_signal, sg::SectionId::none, ask.kind)) ask.end.signal = end_signal;
            else if (end_section != sg::SectionId::none) ask.end.section = end_section;
            else if (end_signal != sg::SignalId::none) ask.end.signal = end_signal;
            else return trf("station %s has neither a signal nor a section «%s»", name.c_str(), words[4].c_str());
            const auto preview = world().preview(ask);
            if (preview.route == sg::RouteId::none) return trf("%s: %s", name.c_str(), sg::describe(preview.reasons, in, &st).c_str());
            const auto& r = in.at(preview.route);
            ask.source = tr("the server's console");
            (void)submit(ask, trf("%s, route %s", name.c_str(), r.name.c_str()));
            if (preview.reasons.empty()) return trf("%s, route %s: asked, nothing stands against it", name.c_str(), r.name.c_str());
            return trf("%s, route %s: asked; now against it: %s", name.c_str(), r.name.c_str(), sg::describe(preview.reasons, in, &st).c_str());
        }
        if (word == "cancel" && words.size() >= 4) {
            const auto start = signal_of(words[3]);
            if (start == sg::SignalId::none) return trf("station %s has no signal «%s»", name.c_str(), words[3].c_str());
            const sg::RouteInstance* found = st.from_signal(in, start);
            if (!found)
                for (const auto& r : st.routes)
                    if (in.at(r.route).start == start) found = &r;
            if (!found) return trf("%s: no route is set from signal %s", name.c_str(), words[3].c_str());
            const auto& r = in.at(found->route);
            (void)submit(sg::CancelRoute{found->id}, trf("%s, the cancel of route %s", name.c_str(), r.name.c_str()));
            return trf("%s, the cancel of route %s: asked", name.c_str(), r.name.c_str());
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
    const auto& r = in.at(found->route);
    (void)impl_->submit(sg::CancelRoute{found->id}, trf("%s, the cancel of route %s", station.c_str(), r.name.c_str()));
    return trf("%s, the cancel of route %s: asked", station.c_str(), r.name.c_str());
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
                                                               std::vector<std::string>& lines) {
    const auto began = std::chrono::steady_clock::now();
    auto built = sg::build_route_line(network, database);
    if (!built.ok()) {
        error = trf("the interlocking on the route: %s", built.error.c_str());
        return nullptr;
    }
    std::unique_ptr<SignallingRouteHost> host(new SignallingRouteHost());
    host->impl_ = std::make_unique<Impl>(game, network);
    auto& impl = *host->impl_;
    impl.signals = signals;
    impl.data = data;
    impl.line = built.line;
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
    impl.console_line = console_line;
    impl.room = std::make_unique<sim::Room>(impl.console_line, sim::Room::Options{.trainer = false, .outside = true, .voice = game.voice()});
    // The selector's voice: the room says who hears a console's microphone.
    game.set_selector_hears([self = host->impl_.get(), alive = impl.alive](const std::uint32_t user) {
        return *alive ? self->room->hears(user) : std::vector<std::uint32_t>{};
    });
    impl.occupancy = std::make_unique<sg::OccupancyBuilder>(in, impl.line->binding);
    impl.start_s = console_line->scenario.start_s;
    impl.bind();
    game.set_route_system(host->impl_.get());
    game.set_signalling_handler([self = host->impl_.get(), alive = impl.alive](const std::uint32_t user, const std::uint32_t type, const net::ByteView body) {
        if (*alive) self->message(user, type, body);
    });
    impl.built_ms = ms_since(began);
    lines.push_back(trf("the interlocking on the route: %zu stations, %zu routes, %zu switches (%zu on the game's junctions), %zu signals (%zu "
                        "open and close the game's); built in %.0f ms",
                        in.stations.size(), in.table_routes(), in.switches.size(), impl.points_bound, in.signals.size(), impl.lamps_bound, impl.built_ms));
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

std::size_t SignallingRouteHost::switches_bound() const noexcept {
    return impl_->points_bound;
}

std::size_t SignallingRouteHost::signals_bound() const noexcept {
    return impl_->lamps_bound;
}

std::pair<double, double> SignallingRouteHost::step_ms() const noexcept {
    return {impl_->steps ? impl_->step_ms_sum / static_cast<double>(impl_->steps) : 0.0, impl_->step_ms_max};
}

} // namespace openrts::server
