// The interlocking on the server's own route (server/src/signalling_route_host.cpp,
// --signalling-route) with the game's files: Kuban's line built at the start, the
// switches where the game has them; a reception asked at the server's console opens
// the RTS signal, a TRAFFIC train the server drives runs in by it, the signal closes
// behind its head and the route is released behind its tail; a switch thrown in the
// game is a throw asked of the interlocking, one it holds is put back.
//
//   openrts_signalling_server_test <game folder>
//   openrts_signalling_server_test <game folder> <route> [<stretch>]   the stretches' report (stretch_report)

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/net/packages.hpp>
#include <openrts/server/console.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/server/signalling_route_host.hpp>
#include <openrts/server/transport.hpp>
#include <openrts/signalling/chain.hpp>
#include <openrts/signalling/route_line.hpp>
#include <openrts/signalling/sim/remote.hpp>
#include <openrts/signalling/sim/room.hpp>
#include <openrts/signalling/variants.hpp>
#include <openrts/signalling/way.hpp>
#include <openrts/signalling/wire.hpp>
#include <openrts/signalling/world.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/ui/station_route_text.hpp>
#include <openrts/ui/text.hpp>

#include "freight_on_route.hpp"
#include "test_temp.hpp"

namespace {

using namespace openrts;
namespace sg = openrts::signalling;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

[[nodiscard]] bool permissive_now(const sg::State& state, const sg::SignalId signal) {
    const auto shown = state.signals[ix(signal)].shown;
    return shown != sg::Aspect::red && shown != sg::Aspect::blue && shown != sg::Aspect::off;
}

struct Recorder final : server::Transport {
    void send(server::ConnectionId, net::Bytes) override {}
    void send_message(server::ConnectionId, std::uint32_t, net::Bytes) override {}
    void close(server::ConnectionId) override {}
};

struct Rig {
    server::GameServer& game;
    server::SignallingRouteHost& host;
    double now = 0.0;
    std::vector<std::string> log;
    void step(const double dt = 0.05) {
        game.tick(now += dt);
        host.step(dt);
        for (auto& line : game.take_log()) log.push_back(std::move(line));
    }
    void run(const double seconds) {
        for (double t = 0.0; t < seconds; t += 0.05) step();
    }
    [[nodiscard]] bool logged(const std::string& part, const std::size_t from = 0) const {
        for (std::size_t i = from; i < log.size(); ++i)
            if (log[i].find(part) != std::string::npos) return true;
        return false;
    }
};

// A dispatcher's console as openrts-arm keeps it (dispatch/src/client.cpp), without its windows and
// without the network: the host's own hooks carry its messages.
struct Cable {
    std::deque<std::pair<std::uint32_t, std::string>> to_server, to_console;
    bool up = true;
};

class CableWire final : public sg::sim::Wire {
public:
    explicit CableWire(Cable& cable) : cable_(cable) {}
    [[nodiscard]] bool up() const override { return cable_.up; }
    void send(const sg::wire::Type type, std::string text) override { cable_.to_server.emplace_back(static_cast<std::uint32_t>(type), std::move(text)); }
    [[nodiscard]] bool receive(std::uint32_t& type, std::string& text) override {
        if (cable_.to_console.empty()) return false;
        type = cable_.to_console.front().first;
        text = std::move(cable_.to_console.front().second);
        cable_.to_console.pop_front();
        return true;
    }

private:
    Cable& cable_;
};

struct Console {
    std::uint32_t user = 0;
    std::string name;
    Cable cable;
    sg::sim::RemoteLink link;
    std::uint64_t serial = 0;
    sg::Mirror mirror;
    std::vector<sg::Reply> replies;
    std::vector<sg::JournalEntry> journal;

    Console(const std::uint32_t u, std::string n) : user(u), name(std::move(n)), link(std::make_unique<CableWire>(cable)) {}

    void attach(server::SignallingRouteHost& host) {
        host.attach_console(user, name, [this](const std::uint32_t type, std::string text) { cable.to_console.emplace_back(type, std::move(text)); });
    }
    void pump(server::SignallingRouteHost& host) {
        while (!cable.to_server.empty()) {
            host.console_says(user, cable.to_server.front().first, cable.to_server.front().second);
            cable.to_server.pop_front();
        }
        link.pump();
        auto* session = link.session();
        if (link.serial() != serial) {
            serial = link.serial();
            mirror = {};
            if (session) mirror.infra = session->hello().infra;
        }
        if (!session) return;
        std::vector<sg::Message> messages;
        session->poll(messages);
        bool resync = false;
        for (auto& message : messages) {
            if (auto* m = std::get_if<sg::Snapshot>(&message)) {
                mirror.apply(*m);
                resync = false;
            } else if (auto* c = std::get_if<sg::Changes>(&message)) {
                if (!mirror.apply(*c)) resync = true;
            } else if (auto* d = std::get_if<sg::Digest>(&message)) {
                if (!mirror.check(*d)) resync = true;
            } else if (auto* r = std::get_if<sg::Reply>(&message)) {
                replies.push_back(std::move(*r));
            } else if (auto* j = std::get_if<sg::JournalEntry>(&message)) {
                journal.push_back(std::move(*j));
            }
        }
        if (resync) session->resync();
    }
    [[nodiscard]] const sg::Reply* reply_to(const std::uint64_t id) const {
        for (const auto& r : replies)
            if (r.command == id) return &r;
        return nullptr;
    }
};

// A reception from an entry signal whose switches lie its way already, onto a track.
struct Pick {
    sg::StationId station = sg::StationId::none;
    sg::SignalId signal = sg::SignalId::none;
    sg::RouteId route = sg::RouteId::none;
    const simulation::SignalHead* head = nullptr;
    std::uint32_t unit = 0;
};

std::vector<Pick> picks(const server::SignallingRouteHost& host, const simulation::SignalSystem& signals) {
    const auto& line = host.line();
    const auto& in = *line.infra;
    const auto& st = host.world().state();
    std::vector<Pick> out;
    for (const std::string name : {"Брюховецкая", "Новоминская", "Деревянковка", "Каневская", "Титаровка", "Витаминкомбинат", "Албаши"}) {
        const auto station = in.station(name);
        if (station == sg::StationId::none) continue;
        for (const auto signal : in.at(station).signals) {
            const auto& s = in.at(signal);
            if (s.kind != sg::SignalKind::entry || s.wrong_track) continue;
            const auto unit = host.unit_of(static_cast<std::uint32_t>(ix(signal)));
            if (!unit || signals.unit_mode(*unit) != simulation::UnitMode::manual || signals.unit_pinned(*unit)) continue;
            const simulation::SignalHead* head = nullptr;
            for (const auto item : line.binding.signal_items[ix(signal)])
                for (const auto& h : signals.heads())
                    if (h.placed && h.track_item == item && !head) head = &h;
            if (!head) continue;
            for (const auto id : in.routes_from(signal)) {
                const auto& r = in.at(id);
                if (r.kind != sg::RouteKind::train || !r.track_end || r.switches.empty()) continue;
                bool lies = true;
                for (const auto& w : r.switches) lies = lies && st.switches[ix(w.sw)].minus == w.minus && host.junction_of(static_cast<std::uint32_t>(ix(w.sw)));
                if (!lies) continue;
                out.push_back({station, signal, id, head, *unit});
                break;
            }
        }
    }
    return out;
}

void run(const std::filesystem::path& root) {
    std::string error;
    const auto data = openrts::tests::test_temp_folder("openrts_signalling_server_test");
    struct Clean {
        std::filesystem::path folder;
        ~Clean() {
            std::error_code e;
            std::filesystem::remove_all(folder, e);
        }
    } clean{data};
    auto route = server::ServerRoute::load(root, "kuban_rts", error, data);
    if (!route || !route->signals()) {
        std::cout << "signalling server: Kuban_RTS not installed (" << error << "), skipped\n";
        return;
    }
    Recorder rec;
    server::ServerOptions options;
    options.route_id = "kuban_rts";
    options.counts = route->counts();
    options.consoles = true;
    server::GameServer game(rec, options, route->network(), route->signals());
    game.set_content(&route->vfs(), route->route_path(), &route->route_database());
    game.set_station_routes(&route->station_routes());
    auto& network = route->network();
    auto& signals = *route->signals();

    std::vector<std::string> lines;
    auto host = server::SignallingRouteHost::start(game, network, &signals, route->route_database(), "Kuban_RTS", data, error, lines);
    check(host != nullptr, "the interlocking starts on Kuban: " + error);
    if (!host) return;
    for (const auto& l : lines) std::cout << "signalling server: " << l << '\n';
    const auto& in = *host->line().infra;
    // By the machine's clock, so with room for the load: 0.8 s alone, and the test runs beside seven
    // others of ctest -j 8 and whatever else is built meanwhile (it failed once at the old bound of 2 s).
    // The bound is for a build that has gone wrong by an order.
    check(host->build_ms() < 8000.0, "the line builds in seconds at the start (" + std::to_string(host->build_ms()) + " ms)");
    check(host->switches_bound() == in.switches.size(),
          "every switch has its junction and its two branches (" + std::to_string(host->switches_bound()) + " of " + std::to_string(in.switches.size()) + ")");
    check(host->signals_bound() > 300, "the stations' signals have their units (" + std::to_string(host->signals_bound()) + ")");
    {
        // The world's switches lie where the game's do.
        std::size_t same = 0, minus = 0;
        for (std::size_t i = 0; i < in.switches.size(); ++i) {
            const auto j = host->junction_of(static_cast<std::uint32_t>(i));
            const auto* state = j ? network.junction(j->node) : nullptr;
            if (!state) continue;
            const auto& s = host->world().state().switches[i];
            if ((state->selected == j->minus) == s.minus) ++same;
            if (s.minus) ++minus;
        }
        check(same == host->switches_bound(), "the interlocking starts with the switches where the game has them");
        std::cout << "signalling server: switches in minus at the start: " << minus << '\n';
    }
    {
        std::size_t manual = 0, automatic = 0, open = 0;
        for (std::size_t i = 0; i < in.signals.size(); ++i) {
            const auto unit = host->unit_of(static_cast<std::uint32_t>(i));
            if (!unit) continue;
            const auto mode = signals.unit_mode(*unit);
            (mode == simulation::UnitMode::manual ? manual : mode == simulation::UnitMode::automatic ? automatic : open) += 1;
        }
        std::cout << "signalling server: the stations' signals by the route database's defaults: manual (closed) " << manual << ", automatic block " << automatic
                  << ", open " << open << '\n';
    }

    Rig rig{game, *host};
    rig.step();
    rig.run(1.0);
    check(host->world().state().trains.empty(), "no train: no section occupied");

    const auto candidates = picks(*host, signals);
    check(!candidates.empty(), "a reception whose switches lie its way from a closed entry signal is found");
    bool ran = false;
    std::size_t tried = 0;
    std::optional<Pick> ran_pick;
    simulation::TrackLocation ran_place{};
    for (const auto& pick : candidates) {
        if (ran || tried >= 4) break;
        const auto& r = in.at(pick.route);
        const auto& name = in.at(pick.station).name;
        const auto& sig = in.at(pick.signal);
        // 1.2 km before the signal along the line, facing it.
        simulation::TrackTraveller back(network, pick.head->node, pick.head->offset, !pick.head->forward);
        if (!back.move(1200.0).ok()) continue;
        const std::uint32_t number = sig.dir > 0 ? 6001 : 6002;
        auto made = server::train_on_path(*route, "ED9M-0032 8 vag", "Краснодар-1 п.4 (платф) - Староминская п.3 (платф)", number, error);
        const auto added = made ? game.add_train(std::move(*made), error) : std::nullopt;
        if (!added) {
            std::cout << "signalling server: the test's train is not made (" << error << "), the run skipped\n";
            break;
        }
        std::uint32_t id = *added;
        const auto moved = server::replace_train(game, *route, *added, simulation::TrackLocation{back.node(), back.offset(), !back.forward()}, std::nullopt, &id);
        ++tried;
        // For a run by hand: place "<consist>" <node> <offset> forward|back at the server's console.
        std::cout << "signalling server: " << name << " " << sig.name << ": the train is put at node " << back.node() << ", offset " << back.offset()
                  << (!back.forward() ? " forward" : " back") << '\n';
        rig.run(0.5);
        const auto& st = host->world().state();
        const auto* mark = [&]() -> const sg::TrainMark* {
            for (const auto& t : host->world().state().trains)
                if (t.id == static_cast<sg::TrainId>(id)) return &t;
            return nullptr;
        }();
        if (!mark) {
            std::cout << "signalling server: " << name << " " << sig.name << ": the train put 1.2 km before it is not on the graph (" << moved << "), next\n";
            game.remove_train(id, error);
            continue;
        }
        check(mark->number == std::to_string(number) && mark->kind == 2, "the console sees the train by its number, a suburban one");
        check(mark->dir == sig.dir, "running the signal's way (" + std::to_string(mark->dir) + ")");
        check(st.signals[ix(pick.signal)].shown == sg::Aspect::red && signals.unit_mode(pick.unit) == simulation::UnitMode::manual,
              name + ": " + sig.name + " is closed with no route, in the interlocking and in the game");

        // A place past the signal where the server could put a train of its own (spawn_points.hpp).
        using Why = server::GameServer::PlaceCheck::Why;
        std::optional<simulation::TrackLocation> spot;
        for (double ahead = 60.0; ahead < 600.0 && !spot; ahead += 20.0) {
            simulation::TrackTraveller on(network, pick.head->node, pick.head->offset, pick.head->forward);
            if (!on.move(ahead).ok()) break;
            if (game.check_place(on.node(), on.offset(), on.forward(), 40.0).why == Why::free) spot = simulation::TrackLocation{on.node(), on.offset(), on.forward()};
        }
        check(spot.has_value(), "past the signal, no route yet: a train may be put there");

        const auto answer = host->command({"signalling", "route", name, sig.name, in.at(r.destination).name});
        std::cout << "signalling server: " << answer << '\n';
        rig.run(2.5);
        check(!spot || game.check_place(spot->node, spot->offset, spot->forward, 40.0).why != Why::free, "on the interlocking's route none is put");
        check(permissive_now(host->world().state(), pick.signal), name + ": " + r.name + " is set and " + sig.name + " is open in the interlocking");
        check(signals.unit_mode(pick.unit) == simulation::UnitMode::open, "and its unit is open in the game (RTS's open: its scripts light it)");
        std::string not_held;
        for (const auto& w : r.switches) {
            const auto j = host->junction_of(static_cast<std::uint32_t>(ix(w.sw)));
            const bool held = host->world().state().switches[ix(w.sw)].locked_by != sg::RouteInstanceId::none;
            const bool ok = j && game.junction_locked(j->node) == held && (network.junction(j->node)->selected == (w.minus ? j->minus : j->plus));
            if (!ok || (!w.flank && !held)) not_held += " " + in.at(w.sw).number + (w.flank ? " (flank)" : "") + (held ? " held" : " free");
        }
        check(not_held.empty(), "the route's switches lie its way in the game, and those it holds are locked there:" + not_held);
        check(rig.logged("done"), "the server's journal says the route is set");

        if (!(game.set_kind(id, 2, error) && game.traffic_go(id, true, error))) {
            std::cout << "signalling server: the train does not go (" << error << ")\n";
            game.remove_train(id, error);
            continue;
        }
        bool entered = false, closed = false, released = false;
        double entered_at = 0.0, released_at = 0.0;
        const double began = rig.now;
        for (int step = 0; step < 12000 && !released; ++step) {
            rig.step();
            const auto& now = host->world().state();
            if (!entered && now.sections[ix(r.sections.front())].occupancy == sg::Occupancy::occupied) {
                entered = true;
                entered_at = rig.now - began;
            }
            if (entered && !closed && now.signals[ix(pick.signal)].shown == sg::Aspect::red && signals.unit_mode(pick.unit) != simulation::UnitMode::open) closed = true;
            if (entered && now.from_signal(in, pick.signal) == nullptr) {
                released = true;
                released_at = rig.now - began;
            }
        }
        std::string where;
        for (const auto& t : host->world().state().trains)
            if (t.id == static_cast<sg::TrainId>(id))
                for (const auto s : t.sections) where += (where.empty() ? "" : ", ") + in.at(s).name;
        std::cout << "signalling server: " << name << ", " << r.name << ": the train entered after " << entered_at << " s, the route was released after "
                  << released_at << " s; the train is on " << where << '\n';
        if (!entered) {
            // The train's own path led it elsewhere, or it never came: another signal.
            std::cout << "signalling server: the train did not come onto the route, next\n";
            (void)host->command({"signalling", "cancel", name, sig.name});
            game.remove_train(id, error);
            rig.run(8.0);
            continue;
        }
        ran = true;
        ran_pick = pick;
        ran_place = simulation::TrackLocation{back.node(), back.offset(), !back.forward()};
        check(closed, sig.name + " closes behind the train's head, in the interlocking and in the game");
        check(released, "the route is used and released behind the train");
        check(rig.logged("is used and released"), "the journal says so");
        bool unlocked = true;
        for (const auto& w : r.switches) {
            const auto j = host->junction_of(static_cast<std::uint32_t>(ix(w.sw)));
            unlocked = unlocked && j && !game.junction_locked(j->node);
        }
        check(unlocked, "its switches are unlocked in the game");
        const auto trains = host->command({"signalling", "trains"});
        check(trains.find(std::to_string(number)) != std::string::npos, "signalling trains names the train: " + trains);
        game.remove_train(id, error);
        rig.run(1.0);
        check(host->world().state().trains.empty(), "the train removed: its sections are free");
        check(!spot || game.check_place(spot->node, spot->offset, spot->forward, 40.0).why == Why::free, "the route gone, a train may be put there again");
        // The train graph on a real line: the events are found from the sections the train took.
        {
            const auto& log = host->room().simulator().graph_log();
            int mine = 0, appeared = 0, left = 0, at_station = 0;
            bool ordered = true;
            sg::Tick last = 0;
            for (const auto& e : log) {
                if (e.train != static_cast<sg::TrainId>(id)) continue;
                ++mine;
                ordered = ordered && e.tick >= last && e.number == std::to_string(number);
                last = e.tick;
                appeared += e.kind == sg::GraphEvent::Kind::appeared ? 1 : 0;
                left += e.kind == sg::GraphEvent::Kind::left ? 1 : 0;
                at_station += e.station == pick.station ? 1 : 0;
            }
            std::cout << "signalling server: the graph has " << mine << " events of the train, " << at_station << " at " << name << '\n';
            check(appeared == 1 && left == 1 && ordered, "the graph has the train: it appeared, and left when it was removed, in the order of time");
            check(at_station >= 1, "and an event at " + name + " (an arrival or a passing)");
        }
    }
    check(ran, "a train ran in by a route set at the server's console (" + std::to_string(tried) + " tried)");

    // The game's train signals on a route's way that the interlocking has no signal for: on Kuban the
    // cab signal's boards at the borders of the stations, manual. They open with the exit signal, the
    // block behind it has a code that lets the train go, and close with the route (testers 2026-12-26).
    {
        std::map<std::uint32_t, sg::RouteId> by_unit; // a route of each: the first that can be set now
        std::set<std::uint32_t> boards;
        for (std::size_t i = 0; i < in.routes.size(); ++i)
            for (const auto unit : host->units_along(static_cast<std::uint32_t>(i))) {
                boards.insert(unit);
                check(in.routes[i].kind == sg::RouteKind::train, "only a train route opens them");
                if (by_unit.contains(unit)) continue;
                sg::SetRoute ask;
                ask.start = in.routes[i].start;
                ask.kind = in.routes[i].kind;
                ask.route = static_cast<sg::RouteId>(i);
                if (host->unit_of(static_cast<std::uint32_t>(ix(ask.start))) && host->world().preview(ask).reasons.empty()) by_unit.emplace(unit, ask.route);
            }
        std::cout << "signalling server: " << boards.size() << " signals without a name on the routes' ways, " << by_unit.size() << " tried\n";
        check(boards.size() == 7, "the boards at the borders of Kuban's stations are found (" + std::to_string(boards.size()) + ")");
        check(by_unit.size() == boards.size(), "and each has a route that can be set");
        bool driven = false;
        for (const auto& [unit, id] : by_unit) {
            const auto& r = in.at(id);
            const auto& name = in.at(r.station).name;
            const auto what = name + ", " + r.name;
            const auto exit = *host->unit_of(static_cast<std::uint32_t>(ix(r.start)));
            check(signals.unit_mode(unit) == simulation::UnitMode::manual && signals.unit_aspect(unit) <= formats::SignalAspect::stop_and_proceed, what + ": the board is closed with no route");
            (void)host->map_route(static_cast<std::uint32_t>(ix(id)));
            rig.run(14.0);
            check(permissive_now(host->world().state(), r.start) && signals.unit_mode(exit) == simulation::UnitMode::open, what + ": the exit signal is open");
            check(signals.unit_mode(unit) == simulation::UnitMode::open && signals.unit_aspect(unit) >= formats::SignalAspect::approach_1,
                  what + ": and the board with it (aspect " + std::to_string(static_cast<int>(signals.unit_aspect(unit))) + ")");
            // A train leaves by the first of them: its exit signal closes at its head, the board stays open till the head is there.
            if (!driven) {
                driven = true;
                const auto& at = signals.heads()[signals.unit_heads(exit).front()];
                simulation::TrackTraveller back(network, at.node, at.offset, !at.forward);
                auto made = back.move(40.0).ok() ? server::train_on_path(*route, "ED9M-0032 8 vag", "Краснодар-1 п.4 (платф) - Староминская п.3 (платф)", 6101, error) : std::nullopt;
                const auto added = made ? game.add_train(std::move(*made), error) : std::nullopt;
                check(added.has_value(), "the train that leaves is made: " + error);
                std::uint32_t train = added.value_or(0);
                if (added) (void)server::replace_train(game, *route, *added, simulation::TrackLocation{back.node(), back.offset(), !back.forward()}, std::nullopt, &train);
                rig.run(0.5);
                check(game.set_kind(train, 2, error) && game.traffic_go(train, true, error), "it goes: " + error);
                bool closed = false, between = true, passed = false, released = false;
                for (int step = 0; step < 12000 && !(passed && released); ++step) {
                    rig.step();
                    closed = closed || signals.unit_mode(exit) == simulation::UnitMode::manual;
                    if (closed && !passed && signals.unit_mode(unit) == simulation::UnitMode::manual) {
                        passed = true;
                        // Closed by the head at it, not by the route.
                        between = host->world().state().from_signal(in, r.start) != nullptr;
                    }
                    released = released || (passed && host->world().state().from_signal(in, r.start) == nullptr);
                }
                check(closed && passed && between, what + ": the exit signal closes at the train's head, the board later, when the head has come to it");
                check(released, what + ": the route is released behind the train");
                game.remove_train(train, error);
                rig.run(2.0);
            } else {
                (void)host->map_cancel(signals.unit_items(exit).front());
                rig.run(8.0);
            }
            check(host->world().state().from_signal(in, r.start) == nullptr, what + ": the route is gone");
            check(signals.unit_mode(unit) == simulation::UnitMode::manual && signals.unit_aspect(unit) <= formats::SignalAspect::stop_and_proceed, what + ": the board is closed again");
        }
        check(driven, "a train left past a board");
    }

    // Another way than the main one by its variant button (signalling/variants.hpp), at the same console:
    // the route set is that way, and the game's switches lie by it.
    {
        const sg::Route* way = nullptr;
        sg::RouteId way_id = sg::RouteId::none;
        for (std::size_t i = 0; i < in.table_routes() && !way; ++i) {
            const auto& r = in.routes[i];
            if (r.kind != sg::RouteKind::train || r.via.empty() || r.end_signal == sg::SignalId::none) continue;
            sg::SetRoute ask{r.start, sg::end_of(r), r.kind, true, false};
            ask.route = static_cast<sg::RouteId>(i);
            const bool bound = std::all_of(r.switches.begin(), r.switches.end(), [&](const sg::SwitchSetting& w) { return host->junction_of(static_cast<std::uint32_t>(ix(w.sw))).has_value(); });
            if (!bound || !host->world().preview(ask).reasons.empty()) continue;
            way = &r;
            way_id = ask.route;
        }
        check(way != nullptr, "Kuban has a train route with a variant button that can be set");
        if (way) {
            const auto& name = in.at(way->station).name;
            std::vector<std::string> words{"signalling", "route", name, in.at(way->start).name, in.at(way->end_signal).name};
            for (const auto b : way->via) words.push_back(in.variants[ix(b)].name);
            const auto answer = host->command(words);
            std::cout << "signalling server: " << name << ": " << answer << '\n';
            rig.run(4.0);
            const auto* inst = host->world().state().from_signal(in, way->start);
            check(inst && inst->route == way_id, name + ": " + way->name + " is the way set (" + (inst ? in.at(inst->route).name : std::string("none")) + ")");
            bool lie = true;
            for (const auto& w : way->switches) {
                const auto j = host->junction_of(static_cast<std::uint32_t>(ix(w.sw)));
                lie = lie && network.junction(j->node)->selected == (w.minus ? j->minus : j->plus);
            }
            check(lie, "the game's switches lie by the way through " + sg::variant_names(in, way->via));
            (void)host->command({"signalling", "cancel", name, in.at(way->start).name});
            rig.run(8.0);
            check(host->world().state().from_signal(in, way->start) == nullptr, "and it is cancelled");
        }
    }

    // The same from a dispatcher's console: the line's texts, the trains, a seat, the station taken the
    // game's way, the route, the train, the release; the seat kept for its person and freed.
    if (ran_pick) {
        const auto& pick = *ran_pick;
        const auto& r = in.at(pick.route);
        const auto& sig = in.at(pick.signal);
        const auto& name = in.at(pick.station).name;
        Console dsp(21, "Иванова");
        dsp.attach(*host);
        const auto talk = [&](const double seconds, Console* other = nullptr) {
            for (double t = 0.0; t < seconds; t += 0.05) {
                dsp.pump(*host);
                if (other) other->pump(*host);
                rig.step();
                dsp.pump(*host);
                if (other) other->pump(*host);
            }
        };
        talk(1.0);
        const auto line = dsp.link.line();
        check(line != nullptr && dsp.link.error().empty(), "the console gets the line and builds it: " + dsp.link.error());
        if (!line) return;
        check(line->route == "kuban_rts" && line->name == "Kuban_RTS" && line->infra->hash == in.hash,
              "it is Kuban's, the server's own graph (route «" + line->route + "», " + line->infra->hash + " and " + in.hash + ")");
        check(line->stations.size() == in.stations.size(), "with a diagram for every station (" + std::to_string(line->stations.size()) + ")");
        // The nodes' places grow along the line: the order of the trains on one track goes by them. (A few of
        // the ladders' switch sections have theirs from the other end of the station.)
        const auto wrong = std::count_if(in.edges.begin(), in.edges.end(), [&](const sg::Edge& e) {
            return e.section != sg::SectionId::none && in.at(e.section).kind != sg::SectionKind::switch_area && in.nodes[e.b].at_mm < in.nodes[e.a].at_mm;
        });
        check(wrong == 0, "along every track the place grows from an edge's a to its b (" + std::to_string(wrong) + " edges the other way)");
        check(!dsp.link.trainer_open(), "the trainer's menu is not the console's on a real line");
        check(dsp.link.trains().empty(), "no train on the server: the console's list is empty");

        const std::uint32_t number = sig.dir > 0 ? 6003 : 6004;
        auto made = server::train_on_path(*route, "ED9M-0032 8 vag", "Краснодар-1 п.4 (платф) - Староминская п.3 (платф)", number, error);
        const auto added = made ? game.add_train(std::move(*made), error) : std::nullopt;
        check(added.has_value(), "the console's train is made: " + error);
        if (!added) return;
        std::uint32_t id = *added;
        (void)server::replace_train(game, *route, *added, ran_place, std::nullopt, &id);
        talk(1.5);
        const auto listed = [&]() -> const sg::sim::LineTrain* {
            for (const auto& t : dsp.link.trains())
                if (t.number == std::to_string(number)) return &t;
            return nullptr;
        };
        check(listed() != nullptr, "the console's list has the train by its number");
        if (const auto* t = listed()) {
            check(t->state == sg::sim::LineTrain::State::stands && t->section != sg::SectionId::none && t->dir == sig.dir,
                  "it stands on the approach, running the signal's way");
            check(t->who != sg::sim::LineTrain::Who::player, "and no player drives it");
            check(t->at_mm.has_value(), "the list says where it is along the line");
            // What the train is made of, for its card: the game's own figures.
            check(t->length_m > 20 && t->mass_t > 20 && t->cars >= 1 && t->axles >= 4 * t->cars && t->engines >= 1 && t->engines <= t->cars && !t->loco.empty(),
                  "the list says what the train is made of: its length, mass, vehicles, axles and locomotive");
            std::printf("signalling server: train %u: %d m, %d t, %d vehicles (%d with traction), %d axles, %s\n", number, t->length_m, t->mass_t, t->cars,
                        t->engines, t->axles, t->loco.c_str());
        }

        sg::wire::SeatAsk seat;
        seat.role = sg::Role::dsp;
        seat.station = pick.station;
        dsp.link.ask_seat(seat);
        talk(1.0);
        auto* session = dsp.link.session();
        check(session != nullptr, "the seat of " + name + "'s DSP is taken: " + dsp.link.seat_refusal());
        if (!session) return;
        check(dsp.mirror.valid, "the seat's state has come");
        sg::SetRoute ask;
        ask.start = pick.signal;
        ask.end.section = r.destination;
        auto sent = session->send(ask, {}, 0);
        talk(1.0);
        const auto* reply = dsp.reply_to(sent);
        check(reply && reply->outcome == sg::Outcome::refused && !reply->reasons.empty() && reply->reasons.front().code == sg::ReasonCode::not_your_station,
              "a seat is not the station yet: the route is refused");
        // The game's way: the request, the server's directive (no ДНЦ), «Принять».
        (void)session->send(sg::RequestControl{pick.station, true}, {}, 0);
        talk(1.0);
        check(host->world().state().stations[ix(pick.station)].directive, "with no DNC the server gives the directive itself");
        (void)session->send(sg::AcceptControl{pick.station, true}, {}, 0);
        talk(1.0);
        {
            const auto& s = host->world().state().stations[ix(pick.station)];
            check(s.control == sg::Control::dsp && s.user == 21, "the station is the console's");
        }
        sent = session->send(ask, {}, 0);
        talk(2.5);
        reply = dsp.reply_to(sent);
        check(reply && reply->outcome == sg::Outcome::done, "the route " + r.name + " is set from the console" +
                                                               (reply ? ": " + sg::describe(reply->reasons, in, &host->world().state()) : std::string()));
        check(permissive_now(host->world().state(), pick.signal) && signals.unit_mode(pick.unit) == simulation::UnitMode::open,
              sig.name + " is open in the interlocking and in the game");
        check(dsp.mirror.valid && permissive_now(dsp.mirror.state, pick.signal), "and on the console's diagram");
        // The maps show it too, those of the dispatchers who sit at no such console (testers 2026-12-26).
        const auto on_maps = [&]() -> std::optional<server::GameServer::FreeRouteSummary> {
            for (auto& f : game.free_routes())
                if (f.label.find(r.name) != std::string::npos && f.label.find(name) != std::string::npos) return std::move(f);
            return std::nullopt;
        };
        {
            const auto shown = on_maps();
            double metres = 0.0;
            for (const auto edge : r.path)
                for (const auto& [node, pieces] : host->line().binding.pieces)
                    for (const auto& p : pieces)
                        if (p.edge == edge) metres += p.to - p.from;
            check(shown && shown->number > net::console_standing_route_base && shown->train == 0 && std::abs(shown->leg.length() - metres) < 0.1,
                  "the console's route is on every map: " + (shown ? shown->label + ", " + std::to_string(shown->leg.length()) + " m" : std::string("no")));
        }
        check(game.set_kind(id, 2, error) && game.traffic_go(id, true, error), "the train goes: " + error);
        bool entered = false, released = false, ran_seen = false;
        for (int step = 0; step < 12000 && !released; ++step) {
            talk(0.05);
            const auto& now = host->world().state();
            entered = entered || now.sections[ix(r.sections.front())].occupancy == sg::Occupancy::occupied;
            if (const auto* t = listed()) ran_seen = ran_seen || (t->state == sg::sim::LineTrain::State::runs && t->who == sg::sim::LineTrain::Who::server);
            released = entered && now.from_signal(in, pick.signal) == nullptr;
        }
        check(entered && released, "the train runs in by the console's route and the route is released");
        check(!on_maps(), "and it is off the maps");
        check(ran_seen, "the console's list said it runs, driven by the server");
        talk(1.5);
        check(dsp.mirror.valid && dsp.mirror.state.from_signal(*line->infra, pick.signal) == nullptr && !permissive_now(dsp.mirror.state, pick.signal),
              "the console sees the signal closed and the route gone");
        bool on_track = false;
        if (dsp.mirror.valid)
            for (const auto& t : dsp.mirror.state.trains)
                if (t.number == std::to_string(number))
                    for (const auto sec : t.sections) on_track = on_track || sec == r.destination;
        check(on_track, "and the train on the track it was received onto");

        // A number is the ДНЦ's to give.
        dsp.link.give_number(sg::sim::NumberAsk{id, "6010"});
        talk(1.0);
        check(rig.logged("the DNC's to give") && listed() != nullptr, "a DSP's console gives a train no number");
        Console dnc(22, "Петров");
        dnc.attach(*host);
        talk(1.0, &dnc);
        // Where the cars go (docs/cargo.md, "Destinations"): a freight train
        // more; a console without a seat has no say, the seated ДСП has.
        game.set_industries(route->industries());
        std::string freight_name;
        const auto freight = freight_on_route::add(game, *route, 2002, freight_name);
        check(freight.has_value(), "a freight train: " + freight_name);
        if (freight) {
            talk(3.0, &dnc);
            const auto works = [&]() -> std::vector<sg::sim::TrainWork> {
                for (const auto& t : dsp.link.trains())
                    if (t.id == *freight) return t.works;
                return {};
            };
            check(!works().empty() && works()[0].action != 0 && !works()[0].name.empty() && !works()[0].by_hand, "the console's list says where the train's cars go");
            using Ask = sg::sim::DestinationAsk;
            dnc.link.ask_destinations({.train = *freight, .what = Ask::What::nowhere});
            talk(1.0, &dnc);
            check(rig.logged("for a DSP or a DNC to set") && !works().empty() && works()[0].action != 0 && !dnc.link.destinations(), "a console without a seat changes nothing");
            dsp.link.ask_destinations({.train = *freight});
            talk(1.0, &dnc);
            const auto offer = dsp.link.destinations();
            check(offer && offer->train == *freight && offer->places.size() > 1 && offer->error.empty(), "the DSP is given the places that suit");
            if (offer && offer->places.size() > 1) {
                const auto& to = offer->places.back();
                std::cout << "signalling server: " << freight_name << ": " << offer->places.size() << " places, sent to " << to.key << '\n';
                dsp.link.ask_destinations({.train = *freight, .what = Ask::What::send, .place = to.key, .action = to.action});
                talk(1.5, &dnc);
                bool sent_there = false;
                for (const auto& w : works()) sent_there = sent_there || (w.by_hand && w.name == to.name && w.action == to.action && w.cars == to.cars);
                check(sent_there && dsp.link.destinations() && dsp.link.destinations()->error.empty(), "his order is carried out, and the list says so");
                dsp.link.ask_destinations({.train = *freight, .what = Ask::What::send, .place = "нет такого", .action = 1});
                talk(1.5, &dnc);
                check(dsp.link.destinations() && !dsp.link.destinations()->error.empty(), "an order for no such place: refused, in words");
            }
            // Its cars for the dispatcher's card (signalling/train_papers.hpp).
            using What = sg::PapersAsk::What;
            (void)dsp.link.take_papers();
            dsp.link.ask_papers({.train = *freight, .what = What::cars});
            talk(1.0, &dnc);
            auto told = dsp.link.take_papers();
            check(told.size() == 1 && told[0].train == *freight && told[0].cars.size() == game.car_numbers(*freight).size() && !told[0].same, "the DSP is told the train's cars");
            if (told.size() == 1 && told[0].cars.size() > 3) {
                const auto was = told[0];
                int kinds = 0, tares = 0, going = 0;
                for (const auto& c : was.cars) {
                    kinds += c.kind.empty() ? 0 : 1;
                    tares += c.tare_kg > 0 ? 1 : 0;
                    going += c.destination.empty() ? 0 : 1;
                }
                std::cout << "signalling server: " << freight_name << ": " << was.cars.size() << " cars, of a known kind " << kinds << ", of a known tare " << tares << ", with a destination " << going
                          << "; the second: " << was.cars[1].name << ", " << was.cars[1].kind << ", " << was.cars[1].tare_kg << " + " << was.cars[1].load_kg << " kg\n";
                check(kinds > 0 && tares > 0 && going > 0, "with their kinds, their tare and where they go");
                dsp.link.ask_papers({.train = *freight, .what = What::cars, .seen = was.revision});
                talk(1.0, &dnc);
                told = dsp.link.take_papers();
                check(told.size() == 1 && told[0].same && told[0].cars.empty() && told[0].revision == was.revision, "nothing new: only that is said");
                const sg::PapersAsk write{.train = *freight, .what = What::write_cars, .ids = {was.cars[2].id, was.cars[3].id}, .field = sg::CarField::consignee, .text = "Завод"};
                dnc.link.ask_papers(write);
                talk(1.0, &dnc);
                check(rig.logged("for a DSP or a DNC to write of") && dnc.link.take_papers().empty(), "a console without a seat writes nothing");
                dsp.link.ask_papers(write);
                dsp.link.ask_papers({.train = *freight, .what = What::write_ends, .from = "А", .to = "Б"});
                talk(1.0, &dnc);
                told = dsp.link.take_papers();
                check(told.size() == 2 && told.back().error.empty() && told.back().cars.size() == was.cars.size() && told.back().cars[2].consignee == "Завод" &&
                          told.back().cars[3].consignee == "Завод" && told.back().cars[1].consignee.empty() && told.back().from == "А" && told.back().to == "Б",
                      "the seated DSP's words are written and told back");
            }
            // The train that ran in: what its locomotive has run in the session. It has come to the
            // station once the graph has its arrival (a stand of some seconds).
            for (int n = 0; n < 300; ++n) {
                dsp.link.ask_papers({.train = id, .what = What::locos});
                talk(1.0, &dnc);
                told = dsp.link.take_papers();
                if (told.size() == 1 && !told[0].locos.empty() && !told[0].locos[0].trips.empty() && !told[0].locos[0].trips.back().to.empty()) break;
            }
            check(told.size() == 1 && !told[0].locos.empty() && told[0].locos[0].metres > 100 && !told[0].locos[0].trips.empty() && !told[0].locos[0].trips.back().to.empty(),
                  "its locomotive's run, to the station it came to");
            if (told.size() == 1 && !told[0].locos.empty() && !told[0].locos[0].trips.empty()) {
                const auto& l = told[0].locos[0];
                const auto& t = l.trips.back();
                std::cout << "signalling server: " << l.name << " has run " << l.metres << " m; train " << t.number << ", «" << t.from << "» to «" << t.to << "», " << t.metres << " m\n";
            }
            check(game.remove_train(*freight, error), "the freight train off: " + error);
            talk(1.0, &dnc);
        }
        sg::wire::SeatAsk chair;
        chair.role = sg::Role::dnc;
        for (const auto& section : line->sections) chair.sections.push_back(section.name);
        dnc.link.ask_seat(chair);
        talk(1.0, &dnc);
        check(dnc.link.session() != nullptr, "the DNC's seat is taken: " + dnc.link.seat_refusal());
        dnc.link.give_number(sg::sim::NumberAsk{id, "6010"});
        talk(1.5, &dnc);
        bool renumbered = false;
        for (const auto& t : dsp.link.trains()) renumbered = renumbered || t.number == "6010";
        check(rig.logged("gives train") && renumbered, "the DNC gives the train its number, and every console sees it");
        const auto seats = host->command({"signalling", "seats"});
        std::cout << "signalling server: " << seats << '\n';
        check(seats.find("Иванова") != std::string::npos && seats.find("Петров") != std::string::npos, "signalling seats names both");
        // The server's console frees a seat.
        const auto freed = host->command({"signalling", "free", "Петров"});
        talk(1.0, &dnc);
        bool dnc_seated = false, dsp_seated = false;
        for (const auto& p : host->room().people()) {
            if (p.user == 22) dnc_seated = p.seated;
            if (p.user == 21) dsp_seated = p.seated;
        }
        check(!dnc_seated && dsp_seated, "signalling free takes the DNC's seat and no other: " + freed);
        host->detach_console(22);

        // The console's link is lost: the seat waits a minute for its person.
        host->detach_console(21);
        rig.run(3.0);
        check(rig.logged("its seat is kept"), "the console gone, its seat is kept");
        check(host->world().state().stations[ix(pick.station)].control == sg::Control::dsp, "and the station stays its DSP's meanwhile");
        dsp.attach(*host);
        // Back, the console asks for its seat again, as openrts-arm does: the station it holds stays its own.
        dsp.link.ask_seat(seat);
        talk(2.0);
        {
            const auto& s = host->world().state().stations[ix(pick.station)];
            check(dsp.link.session() != nullptr && s.control == sg::Control::dsp && s.user == 21, "back on its seat, the console still holds the station");
        }
        rig.run(62.0);
        check(!rig.logged("has not come back"), "back within the minute, the seat is still his");
        host->detach_console(21);
        rig.run(63.0);
        bool still = false;
        for (const auto& p : host->room().people()) still = still || p.user == 21;
        check(rig.logged("has not come back") && !still, "gone for more than a minute, the seat is free");
        check(host->world().state().stations[ix(pick.station)].control != sg::Control::dsp, "and the station is nobody's DSP's");
        game.remove_train(id, error);
        rig.run(1.0);

        // The server's map console: at the game's signal and junction it gives the same commands.
        const auto& items = host->line().binding.signal_items[ix(pick.signal)];
        check(!items.empty() && host->map_signal(items.front()).has_value(), "the map console knows the game's signal of " + sig.name);
        check(!host->map_signal(0xfffffff0u).has_value() && !host->map_switch(0xfffffff0u).has_value(), "and nothing at what is not the interlocking's");
        if (!items.empty() && host->map_signal(items.front())) {
            const auto item = items.front();
            const auto menu = *host->map_signal(item);
            std::optional<std::uint32_t> same;
            for (const auto& m : menu.routes) {
                const auto& mr = in.routes[m.route];
                if (mr.start == pick.signal && mr.destination == r.destination && mr.kind == r.kind) same = m.route;
            }
            check(menu.set.empty() && same.has_value(), "its menu lists the routes from " + sig.name + " (" + std::to_string(menu.routes.size()) + "), none set");
            if (same) {
                const auto& mr = in.routes[*same];
                const auto said = host->map_route(*same);
                rig.run(8.0);
                std::cout << "signalling server: the map console: " << said << '\n';
                check(permissive_now(host->world().state(), pick.signal) && signals.unit_mode(pick.unit) == simulation::UnitMode::open,
                      "a route from the map console's menu opens the signal in the interlocking and in the game");
                const auto now = host->map_signal(item);
                check(now && now->set == mr.name, "the menu names the route that is set");
                // Cancelled from any map by its number, and set again.
                std::string cancel_said;
                for (const auto& f : game.free_routes())
                    if (f.number > net::console_standing_route_base && f.label.find(mr.name) != std::string::npos)
                        check(game.cancel_free_route(f.number, cancel_said), "it is cancelled from a map: " + cancel_said);
                rig.run(8.0);
                check(!cancel_said.empty() && host->world().state().from_signal(in, pick.signal) == nullptr, "and gone: " + cancel_said);
                (void)host->map_route(*same);
                rig.run(8.0);
                // A switch of the route: the menu says what holds it, and a throw from the map is refused as anyone's.
                std::optional<std::uint32_t> held;
                for (const auto& w : mr.switches)
                    if (!held && !w.flank && host->junction_of(static_cast<std::uint32_t>(ix(w.sw)))) held = static_cast<std::uint32_t>(ix(w.sw));
                if (held) {
                    const auto node = host->junction_of(*held)->node;
                    const auto sw = host->map_switch(node);
                    const bool was = host->world().state().switches[*held].minus;
                    check(sw && sw->minus == was && sw->title.find(mr.name) != std::string::npos, "a switch's line names the route that locks it: " + (sw ? sw->title : std::string()));
                    (void)host->map_throw(node, !was);
                    rig.run(3.0);
                    check(host->world().state().switches[*held].minus == was, "a switch locked in a route is not thrown from the map");
                    std::cout << "signalling server: the map console: " << host->map_cancel(item) << '\n';
                    rig.run(8.0);
                    check(host->world().state().from_signal(in, pick.signal) == nullptr && !permissive_now(host->world().state(), pick.signal) &&
                              signals.unit_mode(pick.unit) != simulation::UnitMode::open,
                          "the cancel from the map console ends the route and closes the signal");
                    const auto junction = *host->junction_of(*held);
                    std::cout << "signalling server: the map console: " << host->map_throw(node, !was) << '\n';
                    rig.run(6.0);
                    const auto& s = host->world().state().switches[*held];
                    check(s.minus == !was && network.junction(node)->selected == (was ? junction.plus : junction.minus),
                          "free again, it is thrown from the map: in the interlocking and in the game");
                    (void)host->map_throw(node, was);
                    rig.run(6.0);
                    check(host->world().state().switches[*held].minus == was, "and back");
                } else {
                    (void)host->map_cancel(item);
                    rig.run(8.0);
                }
            }
        }
    }

    // One route system: the server's own routes (the console's `route`, a route without a train) ask the
    // interlocking for their way; the server holds none of its switches and opens none of its signals.
    if (ran_pick) {
        const auto& pick = *ran_pick;
        const auto& r = in.at(pick.route);
        const auto& sig = in.at(pick.signal);
        const auto& name = in.at(pick.station).name;
        const auto stop = r.next_signal != sg::SignalId::none ? r.next_signal : r.end_signal;
        const auto& binding = host->line().binding;
        const std::vector<std::uint32_t> start_items = binding.signal_items[ix(pick.signal)];
        const std::vector<std::uint32_t> stop_items = stop != sg::SignalId::none ? binding.signal_items[ix(stop)] : std::vector<std::uint32_t>{};
        check(!stop_items.empty() && !start_items.empty(), "one system: the reception's two signals stand in the game");
        const std::uint32_t number = sig.dir > 0 ? 6005 : 6006;
        auto made = server::train_on_path(*route, "ED9M-0032 8 vag", "Краснодар-1 п.4 (платф) - Староминская п.3 (платф)", number, error);
        const auto added = made ? game.add_train(std::move(*made), error) : std::nullopt;
        check(added.has_value(), "one system: the train is made: " + error);
        if (added && !stop_items.empty() && !start_items.empty()) {
            std::uint32_t id = *added;
            (void)server::replace_train(game, *route, *added, ran_place, std::nullopt, &id);
            rig.run(1.0);
            const auto standing = [&] { return host->world().state().from_signal(in, pick.signal); };
            check(standing() == nullptr && !permissive_now(host->world().state(), pick.signal), "one system: no route from " + sig.name + " before");
            std::string result;
            const bool set = game.set_route(id, {stop_items}, result);
            std::cout << "signalling server: " << result << '\n';
            check(set && result.find("the interlocking: ") != std::string::npos, "the console's route of a train is asked of the interlocking: " + result);
            rig.run(2.5);
            const auto* inst = standing();
            check(inst != nullptr && in.at(inst->route).destination == r.destination,
                  "its reception stands in the interlocking from " + sig.name + (inst ? ": " + in.at(inst->route).name : std::string()));
            // Who asked it, for the consoles' queue: the server itself, with its train.
            const std::string by_server = openrts::ui::trf("server: %s", "");
            check(inst != nullptr && inst->by.role == sg::Role::server && inst->source.rfind(by_server, 0) == 0 && inst->source.size() > by_server.size(),
                  "the route says the server asked it for its train: " + (inst ? inst->source : std::string()));
            check(permissive_now(host->world().state(), pick.signal) && signals.unit_mode(pick.unit) == simulation::UnitMode::open,
                  "the signal is open in the interlocking and in the game");
            bool own = false;
            for (const auto node : game.route_junctions(id)) own = own || host->map_switch(node).has_value();
            check(!own && game.route_leg(id).has_value(), "the server keeps the way itself and holds none of the interlocking's switches");
            if (inst)
                for (const auto& w : in.at(inst->route).switches) {
                    const auto j = host->junction_of(static_cast<std::uint32_t>(ix(w.sw)));
                    if (!w.flank && j) check(game.junction_locked(j->node), "a switch of the route is locked in the game by the interlocking");
                }
            // The same way asked again changes nothing: one instance, the same.
            const auto first = inst ? inst->id : sg::RouteInstanceId::none;
            check(game.set_route(id, {stop_items}, result), "the same route asked again: " + result);
            rig.run(1.0);
            check(standing() != nullptr && standing()->id == first, "the route asked twice stands once");
            // Given up: the interlocking cancels it its own way (the train on the approach: with its time delay).
            check(game.cancel_route(id, error), "the route is cancelled at the server: " + error);
            rig.run(1.0);
            check(!permissive_now(host->world().state(), pick.signal) && signals.unit_mode(pick.unit) != simulation::UnitMode::open,
                  "the signal closes at once, in the interlocking and in the game");
            bool gone = false;
            for (int n = 0; n < 4200 && !gone; ++n) {
                rig.step();
                gone = standing() == nullptr;
            }
            check(gone && !game.route_leg(id).has_value(), "and the route is released in the interlocking's time");
            // Set again, the train runs in by it. Asked for somebody this time (a mod, a player from his
            // map): the route names him.
            {
                const server::GameServer::RouteOrigin origin(game, "мод проверка");
                check(game.set_route(id, {stop_items}, result), "set again: " + result);
            }
            rig.run(2.5);
            check(permissive_now(host->world().state(), pick.signal), "open again");
            check(standing() != nullptr && standing()->source.rfind("мод проверка (", 0) == 0,
                  "the route asked for a mod names the mod: " + (standing() ? standing()->source : std::string()));
            bool entered = false, released = false;
            if (game.set_kind(id, 2, error) && game.traffic_go(id, true, error)) {
                const auto* now_inst = standing();
                const auto first_section = now_inst ? in.at(now_inst->route).sections.front() : r.sections.front();
                const auto running = now_inst ? now_inst->id : sg::RouteInstanceId::none;
                const auto running_route = now_inst ? now_inst->route : pick.route; // now_inst goes with the state's next step
                bool again = false;
                for (int n = 0; n < 12000 && !released; ++n) {
                    rig.step();
                    const auto& now = host->world().state();
                    if (!entered && now.sections[ix(first_section)].occupancy == sg::Occupancy::occupied) entered = true;
                    if (entered && !again) {
                        // In the throat, past the signal: the way asked again is the rest of the route it
                        // runs, a train's still, whatever shunting signals stand along it.
                        again = true;
                        const bool kept = game.set_route(id, {stop_items}, result);
                        check(kept && result.find("the interlocking: " + in.at(running_route).name) != std::string::npos,
                              "a route asked for a train that runs one goes on along it: " + result);
                        rig.run(1.0);
                        const auto* same = host->world().state().from_signal(in, pick.signal);
                        check(same && same->id == running, "and the route under it is not given up");
                    }
                    if (entered && now.from_signal(in, pick.signal) == nullptr) released = true;
                }
                check(entered && released, "the train runs in by the server's route and the interlocking releases it behind the train");
            } else {
                std::cout << "signalling server: the train does not go (" << error << ")\n";
            }
            game.remove_train(id, error);
            rig.run(1.0);
            // A route without a train, from the signal.
            const auto free_number = game.set_free_route(start_items, {stop_items}, server::GameServer::RouteKind::train, result);
            std::cout << "signalling server: " << result << '\n';
            check(free_number.has_value() && result.find("the interlocking: ") != std::string::npos, "a route without a train is asked of the interlocking: " + result);
            rig.run(2.5);
            check(standing() != nullptr && permissive_now(host->world().state(), pick.signal), "it stands from " + sig.name + " and the signal is open");
            if (free_number) check(game.cancel_free_route(*free_number, result), "it is cancelled: " + result);
            bool freed = false;
            for (int n = 0; n < 400 && !freed; ++n) {
                rig.step();
                freed = standing() == nullptr;
            }
            check(freed, "and gone from the interlocking (no train near: in seconds)");
            // A shunting order past an entry signal has no route in the table: refused with the interlocking's words.
            auto shunter = server::train_on_path(*route, "ED9M-0032 8 vag", "Краснодар-1 п.4 (платф) - Староминская п.3 (платф)", number + 2, error);
            const auto second = shunter ? game.add_train(std::move(*shunter), error) : std::nullopt;
            if (second) {
                std::uint32_t sid = *second;
                (void)server::replace_train(game, *route, *second, ran_place, std::nullopt, &sid);
                rig.run(1.0);
                const bool shunt = game.set_route(sid, {stop_items}, result, server::GameServer::RouteKind::shunting);
                check(!shunt && result.find("no shunting route from signal " + sig.name) != std::string::npos && standing() == nullptr,
                      "a shunting order past the entry signal is refused, nothing set: " + result);
                game.remove_train(sid, error);
                rig.run(1.0);
            }
            (void)name;
        }
    }
    // Testers, 2026-12-26: a train's route is not dropped when the train rolls back a little from where it was
    // laid, and the routes set for it are cancelled when it leaves that way by another one (before: they stood
    // locked, nobody's, half a station shut by them till a dispatcher cancelled each by hand).
    if (ran_pick) {
        const auto& pick = *ran_pick;
        const auto& sig = in.at(pick.signal);
        const auto& binding = host->line().binding;
        const auto& r = in.at(pick.route);
        const auto stop = r.next_signal != sg::SignalId::none ? r.next_signal : r.end_signal;
        auto made = server::train_on_path(*route, "ED9M-0032 8 vag", "Краснодар-1 п.4 (платф) - Староминская п.3 (платф)", sig.dir > 0 ? 6011u : 6012u, error);
        const auto added = made ? game.add_train(std::move(*made), error) : std::nullopt;
        check(added.has_value(), "left ways: the train is made: " + error);
        if (added) {
            std::uint32_t id = *added;
            (void)server::replace_train(game, *route, *added, ran_place, std::nullopt, &id);
            rig.run(1.0);
            // Its route lies behind it, from its rear end, into the next station that way: run forward it moves back from the route.
            std::string result;
            const sg::RouteInstance* behind = nullptr;
            for (const auto& other : in.routes) {
                if (other.beyond_entry || other.kind != sg::RouteKind::train || other.cls != sg::RouteClass::reception || other.dir != -sig.dir ||
                    other.station == pick.station || other.next_signal == sg::SignalId::none || in.at(other.start).station == sg::StationId::none)
                    continue;
                const auto& items = binding.signal_items[ix(other.next_signal)];
                if (items.empty()) continue;
                const auto head = std::find_if(signals.heads().begin(), signals.heads().end(), [&](const auto& h) { return h.placed && h.track_item == items.front(); });
                if (head == signals.heads().end()) continue;
                if (!game.lay_route_to(id, simulation::TrackLocation{head->node, head->offset, head->forward}, true, result)) continue;
                rig.run(1.0);
                behind = host->world().state().from_signal(in, other.start);
                const auto leg = game.route_leg(id);
                if (behind && !behind->entered() && leg && leg->length() < 40000.0) break;
                behind = nullptr;
                (void)game.cancel_route(id, error);
                rig.run(5.0);
            }
            check(behind != nullptr, "left ways: a route behind the train is laid from its rear end: " + result);
            if (behind) {
                const auto held = behind->id;
                std::cout << "signalling server: left ways: " << result << '\n';
                const auto free_number = game.set_free_route(binding.signal_items[ix(pick.signal)], {binding.signal_items[ix(stop)]}, server::GameServer::RouteKind::train, result);
                check(free_number.has_value() && game.set_kind(id, 2, error) && game.traffic_go(id, true, error), "left ways: the train goes the other way: " + result + error);
                const auto from = game.train_end(id, true);
                double moved = 0.0;
                for (int n = 0; n < 2000 && moved < 20.0; ++n) {
                    rig.step();
                    if (const auto now = game.train_end(id, true); from && now && now->node == from->node) moved = std::abs(now->offset - from->offset);
                }
                check(moved >= 20.0 && game.route_leg(id).has_value() && host->world().state().instance(held) != nullptr,
                      "left ways: 20 m back from where its route begins the train has it still");
                bool left = false;
                for (int n = 0; n < 12000 && !left; ++n) {
                    rig.step();
                    left = !game.route_leg(id).has_value();
                }
                check(left, "left ways: gone onto another track, the train has it no more");
                rig.run(8.0);
                check(host->world().state().instance(held) == nullptr, "left ways: and what was locked for it is cancelled");
                std::size_t forgotten = 0;
                for (const auto& inst : host->world().state().routes) forgotten += inst.entered() ? 0u : 1u;
                check(forgotten == 0, "left ways: no route is left that no train comes by (" + std::to_string(forgotten) + ")");
            }
            game.remove_train(id, error);
            rig.run(1.0);
        }
    }
    // Testers, 2026-12-27: a ДСП sets a route from the АРМ, a dispatcher at the map sees its station route
    // marked and goes on from it: the list from the end of the last of those that stand, one click for all of
    // them, and nothing is asked of the interlocking twice.
    if (ran_pick) {
        using By = server::GameServer::StandsBy;
        const auto& pick = *ran_pick;
        const auto& sig = in.at(pick.signal);
        const auto& binding = host->line().binding;
        const auto& station_routes = route->station_routes();
        game.set_station_routes(&station_routes);
        auto made = server::train_on_path(*route, "ED9M-0032 8 vag", "Краснодар-1 п.4 (платф) - Староминская п.3 (платф)", sig.dir > 0 ? 6021u : 6022u, error);
        const auto added = made ? game.add_train(std::move(*made), error) : std::nullopt;
        check(added.has_value(), "station routes set: the train is made: " + error);
        if (added) {
            std::uint32_t id = *added;
            (void)server::replace_train(game, *route, *added, ran_place, std::nullopt, &id);
            (void)game.set_kind(id, 2, error);
            rig.run(1.0);
            // The table's one route along a station route's way; none: several, or not the table's.
            const auto one_route = [&](const net::ConsoleRouteChoice& c) {
                const auto* leg = station_routes.leg_of(*station_routes.route(c.route), c.reverse);
                std::vector<sg::WaySpan> spans;
                for (const auto& s : leg->spans) spans.push_back({s.node, s.from, s.to});
                const auto w = sg::way_over(in, binding, spans, sg::RouteKind::train, true);
                return w.steps.size() == 1 && w.no_route == sg::SignalId::none && !w.broken ? w.steps[0].route : sg::RouteId::none;
            };
            const auto mark_of = [&](const net::ConsoleRouteChoice& c) -> unsigned {
                for (const auto& other : game.next_routes(id, false).routes)
                    if (other.route == c.route && other.reverse == c.reverse) return other.standing;
                return 99;
            };
            const auto standing_from = [&](const sg::RouteId rid) { return host->world().state().from_signal(in, in.at(rid).start); };
            const auto gone = [&](const sg::RouteId rid) {
                for (int n = 0; n < 5000 && standing_from(rid); ++n) rig.step();
                return standing_from(rid) == nullptr;
            };
            // Where a station route's way ends.
            const auto end_of = [&](const net::ConsoleRouteChoice& c) {
                const auto* leg = station_routes.leg_of(*station_routes.route(c.route), c.reverse);
                return leg->at(leg->length());
            };
            const auto same_end = [&](const net::ConsoleRouteChoice& a, const net::ConsoleRouteChoice& b) {
                const auto x = end_of(a), y = end_of(b);
                return x && y && x->node == y->node && std::abs(x->offset - y->offset) < 1.0;
            };
            const auto before = game.next_routes(id, false);
            check(before.found && !before.routes.empty() && before.chain.empty() && net::encode_console_standing(before).empty(),
                  "station routes set: none stands, the list is as ever and no word of it is sent");
            std::optional<net::ConsoleRouteChoice> first;
            for (const auto& c : before.routes)
                if (const auto rid = one_route(c); !first && rid != sg::RouteId::none && in.at(rid).start == pick.signal && in.at(rid).track_end) first = c;
            check(first.has_value(), "station routes set: a reception from " + sig.name + " is among the train's (" + std::to_string(before.routes.size()) + ")");
            if (first) {
                const auto reception = one_route(*first);
                (void)host->map_route(static_cast<std::uint32_t>(ix(reception)));
                rig.run(8.0);
                const auto* inst = standing_from(reception);
                check(inst && permissive_now(host->world().state(), pick.signal), "station routes set: the ДСП's route stands: " + in.at(reception).name);
                const auto reception_id = inst ? inst->id : sg::RouteInstanceId::none;
                auto next = game.next_routes(id, false);
                check(mark_of(*first) == static_cast<unsigned>(By::console) && next.chain.size() == 1 && next.chain[0].route == first->route && next.chain[0].standing == 1 &&
                          next.routes.size() == before.routes.size(),
                      "station routes set: its station route is marked as set from the АРМ, the list has all it had");
                check(!next.onward.empty() && !net::encode_console_standing(next).empty(), "station routes set: the routes on from its end (" + std::to_string(next.onward.size()) + ")");
                for (const auto& f : game.free_routes())
                    if (f.number > net::console_standing_route_base) check(f.train == 0, "station routes set: no train has it yet: " + f.label);
                // A train behind this one: the mark is there, but the route is for the first of them.
                std::uint32_t second = 0;
                if (const auto tail = game.train_end(id, true)) {
                    simulation::TrackTraveller back(network, tail->node, tail->offset, tail->forward);
                    auto other = server::train_on_path(*route, "ED9M-0032 8 vag", "Краснодар-1 п.4 (платф) - Староминская п.3 (платф)", sig.dir > 0 ? 6023u : 6024u, error);
                    const auto other_id = other ? game.add_train(std::move(*other), error) : std::nullopt;
                    if (other_id && back.move(200.0).ok()) {
                        second = *other_id;
                        (void)server::replace_train(game, *route, *other_id, simulation::TrackLocation{back.node(), back.offset(), !back.forward()}, std::nullopt, &second);
                        rig.run(0.5);
                        const auto theirs = game.next_routes(second, false);
                        const auto same = std::find_if(theirs.routes.begin(), theirs.routes.end(), [&](const auto& c) { return c.route == first->route && c.reverse == first->reverse; });
                        check(same != theirs.routes.end() && same->standing == 1 && theirs.chain.empty(),
                              "station routes set: a train behind the first one sees the mark, its list does not go on from there");
                    }
                }
                // The next one too: a departure from that track.
                std::optional<net::ConsoleRouteChoice> then;
                for (const auto& c : next.onward)
                    if (const auto rid = one_route(c); !then && rid != sg::RouteId::none && in.at(rid).cls == sg::RouteClass::departure && !in.at(rid).wrong_track) then = c;
                check(then.has_value(), "station routes set: a departure is among those on from there");
                if (then) {
                    const auto departure = one_route(*then);
                    (void)host->map_route(static_cast<std::uint32_t>(ix(departure)));
                    rig.run(8.0);
                    check(standing_from(departure) != nullptr, "station routes set: the departure stands: " + in.at(departure).name);
                    // The two, or the route database's one for both (a passage through the station).
                    next = game.next_routes(id, false);
                    check(!next.chain.empty() && next.chain.size() <= 2 && same_end(next.chain.back(), *then) && !next.onward.empty(),
                          "station routes set: both of them, the list on from the departure's end (" + std::to_string(next.chain.size()) + ")");
                    // And one at the next station.
                    std::vector<sg::RouteId> set_there_by_dsp{reception, departure};
                    std::optional<net::ConsoleRouteChoice> further;
                    for (const auto& c : next.onward)
                        if (const auto rid = one_route(c); !further && rid != sg::RouteId::none && in.at(rid).track_end && in.at(rid).station != in.at(reception).station &&
                                                           !in.at(rid).wrong_track && standing_from(rid) == nullptr)
                            further = c;
                    check(further.has_value(), "station routes set: a reception at the next station is among those on from there");
                    if (further) {
                        set_there_by_dsp.push_back(one_route(*further));
                        (void)host->map_route(static_cast<std::uint32_t>(ix(set_there_by_dsp.back())));
                        rig.run(8.0);
                        const auto had = next.chain.size();
                        next = game.next_routes(id, false);
                        check(standing_from(set_there_by_dsp.back()) && next.chain.size() == had + 1 && same_end(next.chain.back(), *further) &&
                                  std::all_of(next.chain.begin(), next.chain.end(), [](const auto& c) { return c.standing == 1; }),
                              "station routes set: the next station's one after them (" + std::to_string(next.chain.size()) + ")");
                    }
                    bool quit = false;
                    const auto said = server::run_command(game, *route, "next " + std::to_string(id), quit);
                    std::cout << "signalling server: " << said;
                    check(said.find(std::to_string(next.chain.back().route) + " (") != std::string::npos && said.find(openrts::ui::standing_route_words(1)) != std::string::npos,
                          "station routes set: the console's `next` names them");
                    // Both by one click, and one more from the end of them.
                    std::optional<net::ConsoleRouteChoice> third;
                    for (const auto& c : next.onward)
                        if (const auto rid = one_route(c); !third && rid != sg::RouteId::none && !in.at(rid).wrong_track && standing_from(rid) == nullptr) third = c;
                    std::vector<server::GameServer::SegmentRequest> asked;
                    for (const auto& c : next.chain) asked.push_back({.train = id, .route = c.route, .reverse = c.reverse, .reversed = next.rear_first});
                    if (third) asked.push_back({.train = id, .route = third->route, .reverse = third->reverse, .reversed = next.rear_first});
                    const auto log_from = rig.log.size();
                    check(game.add_segments(asked, error).has_value(), "station routes set: queued by one click: " + error);
                    rig.run(3.0);
                    const auto segments = game.segments();
                    check(segments.size() == asked.size() && std::all_of(segments.begin(), segments.end(), [](const auto& s) { return s.state == 1; }),
                          "station routes set: they are the train's, set at once" + (segments.empty() ? std::string() : ": " + segments.back().waits));
                    check(standing_from(reception) && standing_from(reception)->id == reception_id && !rig.logged("cancel", log_from),
                          "station routes set: the ДСП's routes stand as they stood, none asked again");
                    std::size_t mine = 0;
                    for (const auto& f : game.free_routes()) mine += f.number > net::console_standing_route_base && f.train == id ? 1u : 0u;
                    check(mine == set_there_by_dsp.size(), "station routes set: the maps say whose the ДСП's are now (" + std::to_string(mine) + ")");
                    const auto chain_before = next.chain.size();
                    next = game.next_routes(id, false);
                    check(next.after != 0 && next.chain.empty(), "station routes set: the list goes on from the queue's end");
                    if (second) {
                        const auto theirs = game.next_routes(second, false);
                        check(std::none_of(theirs.routes.begin(), theirs.routes.end(), [](const auto& c) { return c.standing != 0; }), "station routes set: another train's now, no mark for the second");
                    }
                    if (third)
                        check(standing_from(one_route(*third)) != nullptr || rig.logged("waits", log_from), "station routes set: the one after them is asked of the interlocking: " + in.at(one_route(*third)).name);
                    // Given back: the ДСП's stay his.
                    for (auto s = segments.rbegin(); s != segments.rend(); ++s) check(game.cancel_segment(s->id, error), "station routes set: a segment cancelled: " + error);
                    rig.run(1.0);
                    check(standing_from(reception) && standing_from(reception)->id == reception_id && standing_from(departure) && game.next_routes(id, false).chain.size() == chain_before,
                          "station routes set: the segments cancelled, the ДСП's routes stand still");
                    std::string result;
                    for (const auto& f : game.free_routes())
                        if (f.number > net::console_standing_route_base) (void)game.cancel_free_route(f.number, result);
                    check(std::all_of(set_there_by_dsp.rbegin(), set_there_by_dsp.rend(), gone), "station routes set: the ДСП's cancelled");
                }
                if (second) (void)game.remove_train(second, error);
                rig.run(1.0);
                check(mark_of(*first) == 0 && game.next_routes(id, false).chain.empty(), "station routes set: gone, no mark");
                // One without a train set on a map, then the train's own.
                const auto& r = in.at(reception);
                const auto stop = r.next_signal != sg::SignalId::none ? r.next_signal : r.end_signal;
                std::string result;
                const auto number = game.set_free_route(binding.signal_items[ix(pick.signal)], {binding.signal_items[ix(stop)]}, server::GameServer::RouteKind::train, result);
                rig.run(3.0);
                next = game.next_routes(id, false);
                const auto set_there = [&](const By by) {
                    return next.chain.size() == 1 && next.chain[0].standing == static_cast<unsigned>(by) && standing_from(one_route(next.chain[0])) != nullptr;
                };
                check(number && set_there(By::map), "station routes set: one without a train, set on a map, is marked so: " + result);
                if (number && !next.chain.empty()) {
                    const auto made_one = game.add_segment({.train = id, .route = next.chain[0].route, .reverse = next.chain[0].reverse, .reversed = next.rear_first}, error);
                    rig.run(1.0);
                    check(made_one && game.segments().size() == 1 && game.segments()[0].state == 1 && game.free_routes().size() == 1 && game.free_routes()[0].train == id,
                          "station routes set: taken by the train: " + error);
                    if (made_one) (void)game.cancel_segment(*made_one, error);
                }
                if (number) (void)game.cancel_free_route(*number, result);
                check(gone(reception), "station routes set: the map's route cancelled: " + result);
                rig.run(1.0);
                check(game.set_route(id, {binding.signal_items[ix(stop)]}, result), "station routes set: the train's own route: " + result);
                rig.run(3.0);
                next = game.next_routes(id, false);
                check(set_there(By::train), "station routes set: the train's own route is marked so");
                if (!next.chain.empty()) {
                    const auto* own = standing_from(one_route(next.chain[0]));
                    const auto own_id = own ? own->id : sg::RouteInstanceId::none;
                    const auto made_one = game.add_segment({.train = id, .route = next.chain[0].route, .reverse = next.chain[0].reverse, .reversed = next.rear_first}, error);
                    rig.run(1.0);
                    check(made_one && game.segments().size() == 1 && game.segments()[0].state == 1 && standing_from(one_route(next.chain[0])) &&
                              standing_from(one_route(next.chain[0]))->id == own_id,
                          "station routes set: a segment over it changes nothing: " + error);
                    // And the train runs in by it, the segment gone behind it.
                    bool on = false, past = false;
                    if (game.traffic_go(id, true, error))
                        for (int n = 0; n < 14000 && !past; ++n) {
                            rig.step();
                            on = on || (!game.segments().empty() && game.segments()[0].state == 3);
                            past = on && standing_from(one_route(next.chain[0])) == nullptr;
                        }
                    check(on && past, "station routes set: the train runs in by it" + error);
                }
            }
            game.remove_train(id, error);
            rig.run(1.0);
        }
    }
    // The .rtsdb station routes (the segments' ways) as the interlocking's routes: how many of them the table covers.
    {
        const auto& station_routes = route->station_routes();
        const auto& binding = host->line().binding;
        std::size_t legs = 0, off = 0, routed = 0, switches_only = 0, shunting_only = 0, no_route = 0, broken = 0;
        std::map<std::string, std::size_t> missing;
        for (const auto& p : station_routes.paths())
            for (const auto* leg : {p.forward ? &*p.forward : nullptr, p.backward ? &*p.backward : nullptr}) {
                if (!leg) continue;
                ++legs;
                std::vector<sg::WaySpan> spans;
                for (const auto& s : leg->spans) spans.push_back({s.node, s.from, s.to});
                const auto w = sg::way_over(in, binding, spans, sg::RouteKind::train, true);
                if (!w.on_line()) ++off;
                else if (w.broken) ++broken;
                else if (w.no_route != sg::SignalId::none) {
                    const auto s = sg::way_over(in, binding, spans, sg::RouteKind::shunting, true);
                    if (s.no_route == sg::SignalId::none && !s.broken) ++shunting_only;
                    else {
                        ++no_route;
                        const auto& g = in.at(w.no_route);
                        ++missing[in.at(g.station).name + " " + g.name];
                    }
                } else if (std::any_of(w.steps.begin(), w.steps.end(), [](const sg::Way::Step& s) { return s.route != sg::RouteId::none; })) ++routed;
                else ++switches_only;
            }
        std::cout << "signalling server: the route database's station paths as the interlocking's routes: " << legs << " ways (both directions), " << routed
                  << " by the table's train routes, " << shunting_only << " by its shunting routes only, " << switches_only
                  << " with no signal on the way (switches alone), " << no_route << " with a signal no route leaves along the way, " << broken
                  << " broken, " << off << " off the line\n";
        check(legs == 0 || (routed + shunting_only + switches_only) * 100 >= (legs - off) * 95,
              "the table has routes along at least 95 of 100 of the route database's station paths");
        // Rules 9: what a shunting route's last section is on this route.
        std::size_t onto = 0, behind = 0, at_signal = 0, no_tail = 0;
        for (const auto& r : in.routes) {
            if (r.beyond_entry || r.kind != sg::RouteKind::shunting) continue;
            if (!r.locks_destination()) ++at_signal;
            else {
                ++(r.behind_signal ? behind : onto);
                if (r.tail.empty()) ++no_tail;
            }
        }
        std::cout << "signalling server: shunting routes: " << onto << " onto a track, " << behind << " behind a signal of the throat's boundary, " << at_signal
                  << " to a signal facing the move (the last section among their own); " << no_tail << " whose last section has no edges past the route\n";
        std::vector<std::pair<std::size_t, std::string>> worst;
        for (const auto& [key, count] : missing) worst.emplace_back(count, key);
        std::sort(worst.rbegin(), worst.rend());
        for (std::size_t i = 0; i < worst.size() && i < 12; ++i) std::cout << "signalling server:   no route along the way from " << worst[i].second << ": " << worst[i].first << '\n';
    }

    // A switch thrown in the game.
    {
        const auto& st = host->world().state();
        std::optional<std::size_t> found;
        for (std::size_t i = 0; i < in.switches.size() && !found; ++i) {
            const auto& sw = in.switches[i];
            if (in.at(sw.station).name != "Новоминская" || !host->junction_of(static_cast<std::uint32_t>(i))) continue;
            if (st.switches[i].locked_by != sg::RouteInstanceId::none || st.sections[ix(sw.section)].occupancy != sg::Occupancy::free) continue;
            if (sw.pair != sg::SwitchId::none) continue;
            found = i;
        }
        check(found.has_value(), "a free switch of Новоминская is found");
        if (found) {
            const auto i = *found;
            const auto j = *host->junction_of(static_cast<std::uint32_t>(i));
            const bool was = host->world().state().switches[i].minus;
            check(game.set_junction(j.node, was ? j.plus : j.minus, std::nullopt, error), "the game throws it: " + error);
            rig.run(2.0);
            const auto& s = host->world().state().switches[i];
            check(s.minus == !was && (s.position == sg::Position::plus || s.position == sg::Position::minus),
                  "a free switch thrown in the game: the interlocking throws its own after it");
            check(network.junction(j.node)->selected == (was ? j.plus : j.minus), "and the game's stays thrown");
            // Blocked at the server's console… the server's console has no block yet: a route holds one instead.
            const auto station = in.at(in.switches[i].station).name;
            const sg::Route* over = nullptr;
            for (const auto& r : in.routes) {
                if (in.at(r.station).name != station || r.kind != sg::RouteKind::train || !r.track_end || in.at(r.start).kind != sg::SignalKind::entry) continue;
                if (std::any_of(r.switches.begin(), r.switches.end(), [&](const sg::SwitchSetting& w) { return ix(w.sw) == i; })) {
                    over = &r;
                    break;
                }
            }
            check(over != nullptr, "a reception over that switch is found");
            if (over) {
                const auto from = rig.log.size();
                std::cout << "signalling server: " << host->command({"signalling", "route", station, in.at(over->start).name, in.at(over->destination).name}) << '\n';
                rig.run(4.0);
                const auto& held = host->world().state().switches[i];
                check(held.locked_by != sg::RouteInstanceId::none && game.junction_locked(j.node), "the route over it holds it, in the game too");
                const bool lies = held.minus;
                // One route system: the server's console asks the interlocking, and a switch locked in a route is refused there.
                check(!game.set_junction(j.node, lies ? j.plus : j.minus, std::nullopt, error) && error.find("is locked in route") != std::string::npos,
                      "the game's console is refused the held switch, with the route's name: " + error);
                check(network.junction(j.node)->selected == (lies ? j.minus : j.plus), "and nothing moved");
                // Thrown on the track past the server's commands (a player's throw the lock did not stop, an older way of the server's): put back.
                check(network.throw_junction(j.node, lies ? j.plus : j.minus), "the track's own throw");
                rig.run(1.0);
                check(network.junction(j.node)->selected == (lies ? j.minus : j.plus), "a switch the interlocking holds, thrown in the game, is put back");
                check(host->world().state().switches[i].minus == lies, "and the interlocking's has not moved");
                check(rig.logged("is put back", from), "the journal says why");
                std::cout << "signalling server: " << host->command({"signalling", "cancel", station, in.at(over->start).name}) << '\n';
                rig.run(6.0);
                check(host->world().state().switches[i].locked_by == sg::RouteInstanceId::none && !game.junction_locked(j.node),
                      "the route cancelled: the switch is free in the interlocking and in the game");
            }
        }
    }
    {
        // The line's time is the server's game time: ten ticks a second of it, none while the game is paused.
        const auto before = host->world().state().tick;
        rig.run(3.0);
        const auto ticked = host->world().state().tick - before;
        check(ticked >= 29 && ticked <= 31, "three seconds of the game are thirty ticks (" + std::to_string(ticked) + ")");
        game.set_clock(4.0f, game.season());
        const auto fast = host->world().state().tick;
        rig.run(1.0);
        const auto ran_fast = host->world().state().tick - fast;
        check(ran_fast >= 38 && ran_fast <= 42, "at the game's speed ×4 a second is forty ticks (" + std::to_string(ran_fast) + ")");
        game.set_clock(1.0f, game.season());
        game.set_paused(true);
        const auto paused = host->world().state().tick;
        rig.run(1.0);
        check(host->world().state().tick == paused, "the game paused: the interlocking's time stands");
        game.set_paused(false);
        // Its clock is the server's too: set at the server, run faster than the ticks go, over midnight. Until
        // 2026-12-26 it stayed at the time the server had started with (testers).
        const auto clock = [&] {
            return static_cast<double>(host->room().simulator().start_s()) + static_cast<double>(host->world().state().tick) / sg::ticks_per_second;
        };
        const auto behind = [&] { return std::abs(std::remainder(game.time_of_day() - clock(), 86400.0)); };
        game.set_time(18.5 * 3600.0);
        const auto at_set = host->world().state().tick;
        rig.run(1.0);
        check(behind() < 1.5, "the time set at the server: the line's clock is it (" + sg::clock_text(host->world().state().tick, host->room().simulator().start_s()) + ")");
        check(host->world().state().tick - at_set <= 11, "and no tick more was made for it");
        check(host->command({"signalling"}).find("18:30:0") != std::string::npos, "the server's console says that time");
        game.set_clock(60.0f, game.season());
        double most = 0.0;
        for (int i = 0; i < 10; ++i) {
            rig.run(0.5);
            most = std::max(most, behind());
        }
        check(most < 5.0, "at ×60 the clock keeps up with the server's (" + std::to_string(most) + " s off at most)");
        check(host->room().speed() == 60, "and the consoles are told that speed");
        game.set_clock(1.0f, game.season());
        game.set_time(86398.0);
        rig.run(4.0);
        const auto start_s = host->room().simulator().start_s();
        check(behind() < 1.5 && game.time_of_day() < 10.0 && start_s >= 0 && start_s < 86400, "over midnight they stay together");
        check(sg::clock_text(host->world().state().tick, start_s).starts_with("00:00:0"), "00:00 and some seconds");
        game.set_time(12.0 * 3600.0);
        rig.run(0.5);
        check(behind() < 1.5, "and back to noon");
    }
    {
        // A route past the first train signal (chain.hpp), at the server's console: only where the station's
        // setting is on; its pieces are set together and taken off together.
        const auto& st = host->world().state();
        const sg::Route* last = nullptr;
        std::string station, start, end;
        for (const auto& s : in.stations) {
            for (const auto from : s.signals) {
                for (const auto id : last ? std::vector<sg::RouteId>{} : sg::far_routes(in, from)) {
                    const auto& r = in.at(id);
                    if (r.destination == sg::SectionId::none || in.find_route(from, sg::SignalId::none, r.destination, sg::RouteKind::train)) continue;
                    const auto ways = sg::find_chains(in, from, sg::SignalId::none, r.destination);
                    const bool free = !ways.empty() && std::all_of(ways.front().begin(), ways.front().end(), [&](const sg::RouteId piece) {
                        return std::all_of(in.at(piece).sections.begin(), in.at(piece).sections.end(), [&](const sg::SectionId section) {
                            return st.sections[ix(section)].occupancy == sg::Occupancy::free && st.sections[ix(section)].locked_by == sg::RouteInstanceId::none;
                        });
                    });
                    if (!free) continue;
                    last = &r;
                    station = s.name;
                    start = in.at(from).name;
                    end = in.at(r.destination).name;
                    break;
                }
            }
        }
        check(last != nullptr, "a station with a track past a train signal is found");
        if (last) {
            const auto held = st.routes.size();
            const auto off = host->command({"signalling", "route", station, start, end});
            rig.run(1.0);
            check(st.routes.size() == held, "the setting is off: no route is set: " + off);
            std::cout << "signalling server: " << off << '\n' << "signalling server: " << host->command({"signalling", "far", station, "on"}) << '\n';
            rig.run(1.0);
            check(host->command({"signalling", "stations"}).find(openrts::ui::tr(", routes to a far signal")) != std::string::npos, "the list of stations says it is on");
            std::cout << "signalling server: " << host->command({"signalling", "route", station, start, end}) << '\n';
            rig.run(12.0);
            const auto first = std::find_if(st.routes.begin(), st.routes.end(), [&](const sg::RouteInstance& r) { return in.at(r.route).start == in.signal(station + ":" + start); });
            check(first != st.routes.end() && st.chain(first->id).size() >= 2, "its pieces are set together");
            if (first != st.routes.end()) {
                bool open = true;
                for (const auto id : st.chain(first->id)) open = open && st.instance(id)->signal_open;
                check(open, "their signals are open");
            }
            std::cout << "signalling server: " << host->command({"signalling", "cancel", station, start}) << '\n';
            rig.run(6.0);
            check(st.routes.size() == held, "one cancel takes all of them off");
            std::cout << "signalling server: " << host->command({"signalling", "far", station, "off"}) << '\n';
            rig.run(1.0);
            check(!st.stations[ix(in.station(station))].compound, "and the setting is off again");
        }
    }
    std::cout << "signalling server: " << host->command({"signalling"}) << '\n';
    const auto snapshot = host->command({"signalling", "snapshot"});
    check(snapshot.find("snapshot-") != std::string::npos, "the snapshot is written: " + snapshot);
    const auto [mean, longest] = host->step_ms();
    std::cout << "signalling server: a step of the interlocking " << mean << " ms on average, " << longest << " ms the longest\n";
    check(mean < 1.0, "the interlocking's step takes under a millisecond on average");
}

// A route's stretches as the game runs them (`openrts_signalling_server_test <game folder> <route>
// [<part of a stretch's name>]`): each track's block signals along its normal way and against it,
// with their units' modes from the route database (automatic block, open, manual) and the borders
// the line made where no mast stands (a way run by the cab signal); for the stretches named, each
// signal and the entry signals at the ends of each track with their routes. Found with it
// (request 2026-12-20-2): Novokuznetsk's Томусинская — Тальжино, track II has no mast for the odd
// way, so a train sent there by the wrong track has Тальжино's НД as the next signal it sees.
void stretch_report(const std::filesystem::path& root, const std::string& route_id, const std::string& only) {
    std::string error;
    const auto data = openrts::tests::test_temp_folder("openrts_signalling_server_test_stretches");
    auto route = server::ServerRoute::load(root, route_id, error, data);
    if (!route || !route->signals()) {
        std::cout << "stretches: " << route_id << " not loaded (" << error << ")\n";
        return;
    }
    Recorder rec;
    server::ServerOptions options;
    options.route_id = route_id;
    options.counts = route->counts();
    options.consoles = true;
    server::GameServer game(rec, options, route->network(), route->signals());
    game.set_content(&route->vfs(), route->route_path(), &route->route_database());
    game.set_station_routes(&route->station_routes());
    auto& signals = *route->signals();
    std::vector<std::string> lines;
    auto host = server::SignallingRouteHost::start(game, route->network(), &signals, route->route_database(), route_id, data, error, lines);
    if (!host) {
        std::cout << "stretches: no interlocking: " << error << '\n';
        return;
    }
    const auto& line = host->line();
    const auto& in = *line.infra;
    std::size_t counts[2][4]{}; // along/against; automatic, open, manual, no unit
    for (std::size_t s = 0; s < in.stretches.size(); ++s) {
        const auto& stretch = in.stretches[s];
        const bool shown = !only.empty() && stretch.name.find(only) != std::string::npos;
        if (shown) std::cout << "stretch " << s << " " << stretch.name << '\n';
        for (std::size_t k = 0; k < stretch.tracks.size(); ++k) {
            const auto& track = stretch.tracks[k];
            if (shown) std::cout << "  track " << track.name << " normal " << int(track.normal_dir) << (track.one_way ? " one way" : "") << ", "
                                 << track.sections.size() << " blocks\n";
            for (const auto id : track.signals) {
                const auto& g = in.at(id);
                if (g.kind != sg::SignalKind::block) continue;
                const int side = g.dir == track.normal_dir ? 0 : 1;
                std::optional<std::uint32_t> unit;
                for (const auto item : line.binding.signal_items[ix(id)])
                    if (!unit) unit = signals.unit_of_item(item);
                const int kind = g.als_only ? 3 : !unit ? 3 : signals.unit_mode(*unit) == simulation::UnitMode::automatic ? 0
                                                    : signals.unit_mode(*unit) == simulation::UnitMode::open             ? 1
                                                                                                                         : 2;
                if (!g.als_only) ++counts[side][kind];
                if (shown)
                    std::cout << "    " << (side == 0 ? "along  " : "against") << " dir " << int(g.dir) << " " << g.key << " '" << g.name << "'"
                              << (g.als_only ? " (made: no mast)" : "") << " unit " << (unit ? std::to_string(*unit) : "-") << " mode "
                              << (kind == 0 ? "automatic" : kind == 1 ? "open" : kind == 2 ? "manual" : "-") << '\n';
            }
            if (shown)
                for (std::size_t i = 0; i < in.signals.size(); ++i) {
                    const auto& g = in.signals[i];
                    if (g.kind != sg::SignalKind::entry || g.approach.empty()) continue;
                    if (std::find(track.sections.begin(), track.sections.end(), g.approach.front()) == track.sections.end()) continue;
                    std::cout << "    entry " << g.key << " dir " << int(g.dir) << (g.wrong_track ? " wrong track" : "") << " unit "
                              << (host->unit_of(static_cast<std::uint32_t>(i)) ? std::to_string(*host->unit_of(static_cast<std::uint32_t>(i))) : "-")
                              << ", next " << (g.next != sg::SignalId::none ? in.at(g.next).key : "-") << ", routes:";
                    for (const auto r : in.routes_from(static_cast<sg::SignalId>(i)))
                        std::cout << " " << in.at(r).name << (in.at(r).diverging ? "(div)" : "");
                    std::cout << '\n';
                }
        }
    }
    std::cout << "stretches of " << route_id << ": " << in.stretches.size() << "; block signals along the normal way: automatic " << counts[0][0]
              << ", open " << counts[0][1] << ", manual " << counts[0][2] << ", no unit " << counts[0][3] << "; against it: automatic " << counts[1][0]
              << ", open " << counts[1][1] << ", manual " << counts[1][2] << ", no unit " << counts[1][3] << '\n';
}

} // namespace

int main(int argc, char** argv) {
    ui::set_ui_language(ui::UiLanguage::english);
    if (argc < 2) {
        std::cout << "signalling server: no game folder given, skipped\n";
        return 0;
    }
    if (argc >= 3) {
        core::Utf8CommandLine command_line(argc, argv);
        core::utf8_console();
        stretch_report(std::filesystem::path(argv[1]), argv[2], argc >= 4 ? argv[3] : "");
        return 0;
    }
    run(std::filesystem::path(argv[1]));
    if (failures == 0) std::cout << "signalling server: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
