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
#include <openrts/signalling/route_line.hpp>
#include <openrts/signalling/sim/remote.hpp>
#include <openrts/signalling/sim/room.hpp>
#include <openrts/signalling/way.hpp>
#include <openrts/signalling/wire.hpp>
#include <openrts/signalling/world.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/ui/text.hpp>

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

        const auto answer = host->command({"signalling", "route", name, sig.name, in.at(r.destination).name});
        std::cout << "signalling server: " << answer << '\n';
        rig.run(2.5);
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
                for (int n = 0; n < 12000 && !released; ++n) {
                    rig.step();
                    const auto& now = host->world().state();
                    if (!entered && now.sections[ix(first_section)].occupancy == sg::Occupancy::occupied) entered = true;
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
