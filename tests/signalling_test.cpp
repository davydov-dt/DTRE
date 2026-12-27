// The interlocking (signalling/) on the simulator's line: routes found by
// walking the track, locking and release under a train, refusals, the cancel's
// time delay, responsible commands with their tokens, the invitation held by
// beats, a stretch's direction, the canonical form and its hash, the console's
// mirror kept by the session's messages, snapshots and the files' versions.

#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/chain.hpp>
#include <openrts/signalling/profile.hpp>
#include <openrts/signalling/session.hpp>
#include <openrts/signalling/sim/local_session.hpp>
#include <openrts/signalling/sim/recording.hpp>
#include <openrts/signalling/sim/room.hpp>
#include <openrts/signalling/sim/simulator.hpp>
#include <openrts/signalling/sim/timetable_line.hpp>
#include <openrts/signalling/wire.hpp>
#include <openrts/timetables/running.hpp>
#include <openrts/timetables/timetable.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace openrts::signalling;
namespace sim = openrts::signalling::sim;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

struct Rig {
    std::shared_ptr<const sim::Line> line;
    std::unique_ptr<sim::Simulator> sim;
    std::vector<Reply> replies;
    std::vector<JournalEntry> journal;
    std::vector<GraphEvent> graph;
    Actor dsp{sim::player_user, 1, Role::dsp};
    std::string station = "Берёзово"; // whose signals, sections and switches the short names are

    explicit Rig(std::shared_ptr<const sim::Line> l, sim::Scenario scenario = {}, std::string at = "Берёзово") : line(std::move(l)), station(std::move(at)) {
        if (scenario.controls.empty()) scenario.controls.push_back({station, Control::dsp, sim::player_user});
        sim = std::make_unique<sim::Simulator>(line, scenario);
    }

    [[nodiscard]] const Infrastructure& in() const { return sim->infra(); }
    [[nodiscard]] const State& st() const { return sim->world().state(); }

    void run(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            const auto& out = sim->step();
            replies.insert(replies.end(), out.world.replies.begin(), out.world.replies.end());
            journal.insert(journal.end(), out.world.journal.begin(), out.world.journal.end());
            graph.insert(graph.end(), out.graph.begin(), out.graph.end());
        }
    }

    Reply command(CommandBody body, const std::string& reason = {}, std::uint64_t confirm = 0, const Actor* as = nullptr) {
        const auto id = sim->submit(as ? *as : dsp, std::move(body), reason, confirm);
        run(1);
        for (const auto& r : replies)
            if (r.command == id) return r;
        check(false, "a command got no reply");
        return {};
    }

    [[nodiscard]] SignalId signal(const std::string& name) const { return in().signal(station + ":" + name); }
    [[nodiscard]] SectionId section(const std::string& name) const { return in().section(station + ":" + name); }
    [[nodiscard]] SwitchId sw(const std::string& number) const { return in().sw(station + ":" + number); }

    [[nodiscard]] SetRoute route(const std::string& from, const std::string& to_section, RouteKind kind = RouteKind::train) const {
        SetRoute r;
        r.start = signal(from);
        r.end.section = section(to_section);
        r.kind = kind;
        return r;
    }

    [[nodiscard]] std::string why(const Reply& r) const { return describe(r.reasons, in(), &st()); }
    [[nodiscard]] Aspect shown(const std::string& name) const { return st().signals[ix(signal(name))].shown; }
    [[nodiscard]] bool said(const std::string& part) const {
        for (const auto& e : journal)
            if (e.text.find(part) != std::string::npos) return true;
        return false;
    }
};

void dump(const sim::Line& line) {
    const auto& in = *line.infra;
    std::printf("nodes %zu, edges %zu, sections %zu, switches %zu, signals %zu, routes %zu, hash %s\n", in.nodes.size(), in.edges.size(),
                in.sections.size(), in.switches.size(), in.signals.size(), in.routes.size(), in.hash.c_str());
    for (const auto& s : in.stretches) {
        std::printf("stretch %s:", s.name.c_str());
        for (const auto& t : s.tracks) {
            std::printf(" [%s dir %d:", t.name.c_str(), t.normal_dir);
            for (const auto sec : t.sections) std::printf(" %s(%d m)", in.at(sec).key.c_str(), in.edges[in.at(sec).edges[0]].length_mm / 1000);
            std::printf("]");
        }
        std::printf("\n");
    }
    for (const auto& r : in.routes) {
        std::printf("%-34s %-8s", r.key.c_str(), r.cls == RouteClass::reception ? "recept" : r.cls == RouteClass::departure ? "depart" : "shunt");
        std::printf(" end %s next %s dest %s beyond %s%s%s |", r.end_signal == SignalId::none ? "-" : in.at(r.end_signal).name.c_str(),
                    r.next_signal == SignalId::none ? "-" : in.at(r.next_signal).name.c_str(),
                    r.destination == SectionId::none ? "-" : in.at(r.destination).name.c_str(),
                    r.beyond == SectionId::none ? "-" : in.at(r.beyond).name.c_str(), r.diverging ? " div" : "", r.wrong_track ? " wrong" : "");
        for (const auto s : r.sections) std::printf(" %s", in.at(s).name.c_str());
        std::printf(" |");
        for (const auto& w : r.switches) std::printf(" %s%s%s", in.at(w.sw).number.c_str(), w.minus ? "-" : "+", w.flank ? "f" : "");
        std::printf("\n");
    }
}

// --- The line

void test_line(const std::shared_ptr<const sim::Line>& line) {
    const auto& in = *line->infra;
    check(in.stations.size() == 4, "four stations");
    check(in.stretches.size() == 5, "five stretches: three between the stations and the line's two ends");
    for (const char* key : {"Берёзово:Н-IП", "Берёзово:Н-3П", "Берёзово:Н-6П", "Берёзово:Ч-IIП", "Берёзово:НД-IIП", "Берёзово:ЧД-5П"})
        check(in.route(key) != RouteId::none, std::string("a reception route is found: ") + key);
    const auto r = in.route("Берёзово:Н-3П");
    if (r != RouteId::none) {
        const auto& route = in.at(r);
        check(route.diverging, "Н → 3П runs over a switch's minus way");
        check(route.track_end && in.at(route.destination).name == "3П", "Н → 3П ends on track 3");
        check(route.end_signal != SignalId::none && in.at(route.end_signal).name == "Ч3", "its end is clicked at Ч3");
        check(route.next_signal != SignalId::none && in.at(route.next_signal).name == "Н3", "the next signal is Н3");
    }
    // A crossover's two switches are a pair.
    const auto s1 = in.sw("Берёзово:1"), s3 = in.sw("Берёзово:3");
    check(s1 != SwitchId::none && s3 != SwitchId::none && in.at(s1).pair == s3 && in.at(s3).pair == s1, "switches 1 and 3 are one crossover");
    int departures = 0, shunting = 0;
    for (const auto id : in.stations[ix(in.station("Берёзово"))].routes) {
        departures += in.at(id).cls == RouteClass::departure;
        shunting += in.at(id).kind == RouteKind::shunting;
    }
    check(departures >= 12, "departures from every track both ways, got " + std::to_string(departures));
    check(shunting >= 4, "shunting routes, got " + std::to_string(shunting));
}

// --- A route under a train

void test_route(const std::shared_ptr<const sim::Line>& line) {
    sim::Scenario scenario;
    scenario.trains.push_back({"301", 0, +1, 0, "", 300, 80, {}, false});
    Rig rig(line, scenario);
    rig.run(5);
    auto reply = rig.command(rig.route("Н", "IП"));
    check(reply.outcome == Outcome::done, "Н → IП is set: " + rig.why(reply));
    check(rig.st().sections[ix(rig.section("9СП"))].locked_by == reply.instance, "9СП is locked in it");
    rig.run(30);
    check(rig.shown("Н") == Aspect::yellow, "Н is open with one yellow (НI is closed)");
    const auto* inst = rig.st().instance(reply.instance);
    check(inst && inst->phase == Phase::open, "the route is open");
    // The train comes from Сосновка, takes the route and stands on track I.
    bool closed = false;
    for (int i = 0; i < 9000 && !closed; ++i) {
        rig.run(1);
        closed = rig.st().sections[ix(rig.section("НП"))].occupancy == Occupancy::occupied;
    }
    check(closed, "the train reached Берёзово");
    rig.run(3);
    check(rig.shown("Н") == Aspect::red, "Н closed behind the train's head");
    rig.run(1500);
    check(rig.st().instance(reply.instance) == nullptr, "the route has ended after the train");
    check(rig.st().sections[ix(rig.section("9СП"))].locked_by == RouteInstanceId::none, "9СП is released");
    check(rig.st().sections[ix(rig.section("IП"))].occupancy == Occupancy::occupied, "the train stands on track I");
    check(rig.sim->trains().size() == 1 && rig.sim->trains()[0].speed_mm_s == 0, "and does not move: НI is closed");
    // On to Липовая.
    reply = rig.command(rig.route("НI", "Пр-I-1"));
    check(reply.outcome == Outcome::done, "НI → Липовая is set: " + rig.why(reply));
    rig.run(30);
    check(rig.shown("НI") == Aspect::green || rig.shown("НI") == Aspect::yellow, "НI is open");
    rig.run(1200);
    check(rig.st().sections[ix(rig.section("IП"))].occupancy == Occupancy::free, "the train has left track I");
    bool arrived = false, departed = false;
    for (const auto& g : rig.graph) {
        arrived = arrived || (g.kind == GraphEvent::Kind::arrived && g.station == rig.in().station("Берёзово") && g.track == "I");
        departed = departed || (g.kind == GraphEvent::Kind::departed && g.station == rig.in().station("Берёзово"));
    }
    check(arrived && departed, "the train graph has its arrival on track I and its departure");
    check(rig.said("301"), "the journal names the train");
}

// --- The aspects by РУ-56-2018 (rules 7; the pages are the document's)

void test_aspects(const std::shared_ptr<const sim::Line>& line) {
    const auto name = [](const Aspect a) { return std::to_string(static_cast<int>(a)); };
    const auto set = [](Rig& rig, const std::string& from, const std::string& to) {
        const auto reply = rig.command(rig.route(from, to));
        check(reply.outcome == Outcome::done, from + " → " + to + " is set: " + rig.why(reply));
        rig.run(40);
    };
    // The block signal before the entry signal Н.
    const auto before = [](const Rig& rig, const std::string& entry) {
        for (std::size_t i = 0; i < rig.in().signals.size(); ++i) {
            const auto& g = rig.in().signals[i];
            if (g.kind == SignalKind::block && !g.als_only && g.next == rig.signal(entry)) return static_cast<SignalId>(i);
        }
        return SignalId::none;
    };
    const auto turn = [](Rig& rig, const std::string& stretch_name, const std::string& track_name) {
        const auto stretch = rig.in().stretch(stretch_name);
        std::uint8_t track = 0;
        for (std::size_t i = 0; i < rig.in().at(stretch).tracks.size(); ++i)
            if (rig.in().at(stretch).tracks[i].name == track_name) track = static_cast<std::uint8_t>(i);
        const auto reply = rig.command(ChangeDirection{stretch, track});
        check(reply.outcome == Outcome::done, "the direction of " + stretch_name + ", track " + track_name + ", is asked: " + rig.why(reply));
        rig.run(100);
    };
    {
        // Reception and passing by the main track (p. 13): one yellow; the green.
        Rig rig(line);
        rig.run(5);
        const auto pre = before(rig, "Н");
        check(pre != SignalId::none, "a block signal stands before Н");
        if (pre == SignalId::none) return;
        check(rig.st().signals[ix(pre)].shown == Aspect::yellow, "before the closed Н it shows one yellow");
        set(rig, "Н", "IП");
        check(rig.shown("Н") == Aspect::yellow, "reception on the main track: one yellow");
        check(rig.st().signals[ix(pre)].shown == Aspect::green, "and the green before it");
        set(rig, "НI", "Пр-I-1");
        check(rig.shown("НI") == Aspect::green && rig.shown("Н") == Aspect::green, "passing by the main track: the green on НI and on Н");
    }
    {
        // Reception on a side track (p. 13): two yellows, and the yellow flashing before the entry signal.
        // Passing by a side track: two yellows, the upper one flashing; the exit signal of a side
        // track has one light for its departure over the switch's minus (pp. 13, 21).
        Rig rig(line);
        rig.run(5);
        const auto pre = before(rig, "Н");
        set(rig, "Н", "3П");
        check(rig.shown("Н") == Aspect::two_yellow, "reception on a side track: two yellows");
        check(rig.st().signals[ix(pre)].shown == Aspect::yellow_flashing, "the block signal before Н: one yellow flashing, it shows " + name(rig.st().signals[ix(pre)].shown));
        set(rig, "Н3", "Пр-I-1");
        check(rig.shown("Н3") == Aspect::green, "the exit signal of side track 3 over the minus: the green, not two yellows; it shows " + name(rig.shown("Н3")));
        check(rig.shown("Н") == Aspect::two_yellow_flashing, "passing by a side track: two yellows, the upper one flashing");
        check(rig.st().signals[ix(pre)].shown == Aspect::yellow_flashing, "and still the yellow flashing before Н");
        // The first block past the station occupied: one yellow on the side track's exit signal.
        Rig near(line);
        near.run(5);
        near.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:Пр-I-2", true});
        near.run(2);
        set(near, "Н5", "Пр-I-1");
        check(near.shown("Н5") == Aspect::yellow, "one block free: one yellow on Н5, it shows " + name(near.shown("Н5")));
    }
    {
        // The exit signal of a main track over the minus (p. 21): two yellows, the upper one flashing with
        // two blocks free; and the signal before it, open by the straight way, shows the yellow flashing
        // (p. 13: «пропуск по IП», the exit by the variant route).
        Rig rig(line);
        rig.run(5);
        set(rig, "НII", "Пр-I-1");
        check(rig.shown("НII") == Aspect::two_yellow_flashing, "НII from main track II over the minus: two yellows, the upper one flashing; it shows " + name(rig.shown("НII")));
        set(rig, "НД", "IIП");
        check(rig.shown("НД") == Aspect::yellow_flashing, "НД by the straight way before it: one yellow flashing; it shows " + name(rig.shown("НД")));
        Rig near(line);
        near.run(5);
        near.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:Пр-I-2", true});
        near.run(2);
        set(near, "НII", "Пр-I-1");
        check(near.shown("НII") == Aspect::two_yellow, "one block free: two yellows on НII");
    }
    {
        // A departure onto the wrong track, by the cab signal (3.2.4, p. 7; pp. 14, 21): the lunar white
        // beside the yellow or the green; from a side track one light and the white, from a main track
        // over the minus two yellows and the white.
        Rig rig(line);
        rig.run(5);
        turn(rig, "Берёзово — Липовая", "II");
        set(rig, "НII", "Пр-II-1");
        check(rig.shown("НII") == Aspect::green_white, "НII straight onto the wrong track: the green and the lunar white; it shows " + name(rig.shown("НII")));
        rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:Пр-II-2", true});
        rig.run(5);
        check(rig.shown("НII") == Aspect::yellow_white, "one block free: one yellow and the lunar white; it shows " + name(rig.shown("НII")));
        Rig side(line);
        side.run(5);
        turn(side, "Берёзово — Липовая", "II");
        set(side, "Н4", "Пр-II-1");
        check(side.shown("Н4") == Aspect::green_white, "Н4 of a side track onto the wrong track: the green and the lunar white; it shows " + name(side.shown("Н4")));
        Rig west(line);
        west.run(5);
        turn(west, "Сосновка — Берёзово", "I");
        set(west, "ЧII", "Л-I-1");
        check(west.shown("ЧII") == Aspect::two_yellow_flashing_white,
              "ЧII from main track II over the minus onto the wrong track: two yellows, the upper one flashing, and the lunar white; it shows " + name(west.shown("ЧII")));
        // The entry signal before it (the document's note * to pp. 14 and 21 leaves this to a change of the rules
        // of operation): as before any exit signal with two yellows.
        set(west, "Ч", "IIП");
        check(west.shown("Ч") == Aspect::yellow_flashing, "Ч before it: one yellow flashing; it shows " + name(west.shown("Ч")));
        // The simulator's train goes by them.
        sim::Scenario scenario;
        scenario.trains.push_back({"2402", 1, -1, 0, "Берёзово:IIП", 300, 70, {}, false});
        Rig run(line, scenario);
        run.run(5);
        turn(run, "Сосновка — Берёзово", "I");
        set(run, "ЧII", "Л-I-1");
        bool out = false;
        for (int i = 0; i < 6000 && !out; ++i) {
            run.run(1);
            out = run.st().sections[ix(run.section("Л-I-1"))].occupancy == Occupancy::occupied;
        }
        check(out, "a train leaves by the exit signal with the lunar white");
    }
    {
        // Every departure of the line from a side track onto the right track (pp. 13, 21: «пропуск по 3П», Н3):
        // the green with two blocks free or more, one yellow with one, whatever the way over the switches;
        // never a flashing light, never two yellows. (The dispatchers among the testers: «если впереди свободен
        // хотя бы один блок-участок, выходной горит жёлтым, при двух и более — зелёным».)
        std::size_t seen = 0;
        sim::Scenario all;
        for (const auto& station : line->infra->stations) all.controls.push_back({station.name, Control::dsp, sim::player_user});
        for (std::size_t i = 0; i < line->infra->routes.size(); ++i) {
            const auto& r = line->infra->routes[i];
            if (r.kind != RouteKind::train || r.cls != RouteClass::departure || r.wrong_track) continue;
            const auto& g = line->infra->at(r.start);
            if (g.behind == SectionId::none) continue;
            const auto& track = line->infra->at(g.behind).track;
            if (track.empty() || track.find_first_of("IVX") == 0) continue;
            ++seen;
            check(!two_yellows(*line->infra, r), r.key + ": no two yellows for a side track's departure");
            check(r.next_signal != SignalId::none && line->infra->at(r.next_signal).kind == SignalKind::block, r.key + ": the next signal is the stretch's first block signal");
            if (r.next_signal == SignalId::none) continue;
            SetRoute ask;
            ask.start = r.start;
            ask.kind = RouteKind::train;
            ask.route = static_cast<RouteId>(i);
            // Two blocks free or more.
            Rig rig(line, all);
            rig.run(5);
            const auto reply = rig.command(ask);
            check(reply.outcome == Outcome::done, r.key + " is set: " + rig.why(reply));
            rig.run(60);
            auto shown = rig.st().signals[ix(r.start)].shown;
            check(shown == Aspect::green, r.key + ": the exit signal of side track " + track + " shows the green with the stretch free; it shows " + name(shown));
            // One block free: the block past the first block signal is occupied.
            const auto second = line->infra->at(r.next_signal).ahead;
            check(second != SectionId::none, r.key + ": a block lies past the first block signal");
            if (second == SectionId::none) continue;
            rig.sim->act({sim::SimAction::Kind::false_occupancy, line->infra->at(second).key, true});
            rig.run(5);
            shown = rig.st().signals[ix(r.start)].shown;
            check(shown == Aspect::yellow, r.key + ": one block free: one yellow; it shows " + name(shown));
            rig.sim->act({sim::SimAction::Kind::false_occupancy, line->infra->at(second).key, false});
            rig.run(5);
            shown = rig.st().signals[ix(r.start)].shown;
            check(shown == Aspect::green, r.key + ": the second block free again: the green; it shows " + name(shown));
        }
        check(seen == 15, "the line has 15 departures from side tracks onto the right track: " + std::to_string(seen));
    }
    {
        // The next station's entry signal open onto a side track (two yellows): the block signal before it shows
        // the yellow flashing (p. 13), and the exit signals of this station, side track or main, show what the
        // blocks before them say: the green.
        sim::Scenario all;
        for (const auto& station : line->infra->stations) all.controls.push_back({station.name, Control::dsp, sim::player_user});
        for (const std::string exit : {"Н3", "Н4", "НI"}) {
            Rig rig(line, all);
            rig.run(5);
            const auto entry = rig.in().signal("Липовая:Н");
            SetRoute in;
            in.start = entry;
            in.end.section = rig.in().section("Липовая:3П");
            in.kind = RouteKind::train;
            const auto reply = rig.command(in);
            check(reply.outcome == Outcome::done, "Липовая: Н → 3П is set: " + rig.why(reply));
            rig.run(60);
            check(rig.st().signals[ix(entry)].shown == Aspect::two_yellow, "Липовая's Н onto side track 3: two yellows");
            SignalId pre = SignalId::none;
            for (std::size_t i = 0; i < rig.in().signals.size(); ++i)
                if (rig.in().signals[i].kind == SignalKind::block && rig.in().signals[i].next == entry) pre = static_cast<SignalId>(i);
            check(pre != SignalId::none && rig.st().signals[ix(pre)].shown == Aspect::yellow_flashing, "the block signal before it: one yellow flashing");
            set(rig, exit, "Пр-I-1");
            check(rig.shown(exit) == Aspect::green,
                  "Берёзово's " + exit + " with the next station's entry signal open onto a side track: the green; it shows " + name(rig.shown(exit)));
        }
    }
    {
        // The picture: a signal that can show two yellows has two yellow lenses (p. 13: Н1 and Н2 there), a side
        // track's exit signal one (Н3 there); with one lens «два жёлтых, верхний мигающий» was drawn as one
        // yellow flashing.
        const auto& in = *line->infra;
        const auto yellows = [](const std::string& lenses) {
            std::size_t n = 0;
            for (auto at = lenses.find("Ж"); at != std::string::npos; at = lenses.find("Ж", at + 1)) ++n;
            return n;
        };
        for (const auto* key : {"Берёзово:НII", "Берёзово:ЧII", "Сосновка:НII", "Липовая:ЧII"})
            check(yellows(lenses_shown(in, in.signal(key))) == 2, std::string(key) + " of a main track with a way over the minus is drawn with two yellow lenses: " + lenses_shown(in, in.signal(key)));
        check(lenses_shown(in, in.signal("Берёзово:НII")) == "ЗЖКЖБ", "the second yellow lens is below the red: " + lenses_shown(in, in.signal("Берёзово:НII")));
        for (const auto* key : {"Берёзово:Н3", "Берёзово:Н4", "Берёзово:Ч4", "Берёзово:Н5", "Берёзово:Н6", "Берёзово:НI", "Сосновка:Н3"})
            check(lenses_shown(in, in.signal(key)) == in.at(in.signal(key)).lenses && yellows(lenses_shown(in, in.signal(key))) == 1,
                  std::string(key) + " keeps its one yellow lens: " + lenses_shown(in, in.signal(key)));
        check(lenses_shown(in, in.signal("Берёзово:Н")) == in.at(in.signal("Берёзово:Н")).lenses, "an entry signal has its two yellow lenses already");
        check(lenses_shown(in, in.signal("Берёзово:М1")) == in.at(in.signal("Берёзово:М1")).lenses, "a shunting signal is as it was");
    }
    {
        // No invitation for a departure onto the wrong track (3.2.4, p. 7; 9.2, p. 11); onto the right one it is asked as before.
        Rig rig(line);
        rig.run(5);
        Invitation ask;
        ask.signal = rig.signal("НII");
        ask.end.section = rig.section("Пр-II-1");
        const auto wrong = rig.command(ask);
        check(wrong.outcome == Outcome::refused && !wrong.reasons.empty() && wrong.reasons.front().code == ReasonCode::invitation_wrong_track,
              "the invitation at НII onto the wrong track is refused: " + rig.why(wrong));
        ask.signal = rig.signal("НI");
        ask.end.section = rig.section("Пр-I-1");
        const auto right = rig.command(ask);
        check(right.outcome == Outcome::needs_confirmation, "the invitation at НI onto the right track is asked: " + rig.why(right));
        // Rules 8 (9.2, p. 11): an exit signal's invitation only onto a double-track stretch with an automatic block.
        // The same line with no block's border on that track of the stretch (a semi-automatic block): refused, and
        // the entry signal's invitation of the same station is asked as before.
        const auto track = rig.in().at(rig.section("Пр-I-1"));
        check(track.stretch != StretchId::none, "Пр-I-1 is a stretch's section");
        if (track.stretch != StretchId::none) {
            auto bare = std::make_shared<Infrastructure>(rig.in());
            auto& signals = bare->stretches[ix(track.stretch)].tracks[track.stretch_track].signals;
            const auto blocks = std::erase_if(signals, [&](const SignalId id) { return bare->at(id).kind == SignalKind::block; });
            check(blocks != 0, "the stretch's track had block signals");
            bare->finish();
            auto other = std::make_shared<sim::Line>(*line);
            other->infra = bare;
            Rig semi(other);
            semi.run(5);
            Invitation out;
            out.signal = semi.signal("НI");
            out.end.section = semi.section("Пр-I-1");
            const auto refused = semi.command(out);
            check(refused.outcome == Outcome::refused && !refused.reasons.empty() && refused.reasons.front().code == ReasonCode::invitation_no_block,
                  "the invitation at exit signal НI onto a stretch with no automatic block is refused: " + semi.why(refused));
            check(!describe(refused.reasons, semi.in(), &semi.st()).empty(), "and the refusal has its words");
            Invitation in_;
            in_.signal = semi.signal("Н");
            in_.end.section = semi.section("3П");
            const auto entry = semi.command(in_);
            check(entry.outcome == Outcome::needs_confirmation, "the entry signal's invitation there is asked as before: " + semi.why(entry));
        }
    }
    {
        // Rules 16: the invitation is a lunar-white light, so a mast without that lens has none. The additional
        // entry signal НД as a real one is (yellow, red, yellow): refused at once with its own reason, nothing
        // locked; the entry signal Н beside it keeps its invitation; lenses nobody wrote refuse nothing.
        const auto& in = *line->infra;
        const auto nd = in.signal("Берёзово:НД");
        check(nd != SignalId::none && in.at(nd).wrong_track && !in.at(nd).lenses.empty() && invitation_light(in.at(nd)),
              "the trainer's НД has its lenses, a white one among them");
        check(invitation_light(in.at(in.signal("Берёзово:Н"))) && invitation_light(in.at(in.signal("Берёзово:НI"))),
              "an entry signal and an exit signal with the white have the invitation's light");
        check(!invitation_light(Signal{.lenses = "ЖКЖ"}) && !invitation_light(Signal{.lenses = "ЖЗК"}) && invitation_light(Signal{.lenses = "ЗЖКБ"}) &&
                  invitation_light(Signal{}),
              "no white lens: no light; with it, or with no lenses written: the light");
        RouteEnd nd_end;
        for (const auto id : in.routes_from(nd))
            if (in.at(id).kind == RouteKind::train && nd_end.section == SectionId::none) nd_end.section = in.at(id).destination;
        check(nd_end.section != SectionId::none, "a train route starts at НД");
        const auto lit = [&](const std::string& lenses) {
            auto changed = std::make_shared<Infrastructure>(in);
            changed->signals[ix(nd)].lenses = lenses;
            changed->finish();
            check(changed->hash == in.hash, "the lenses are not of the infrastructure's hash");
            auto other = std::make_shared<sim::Line>(*line);
            other->infra = changed;
            return other;
        };
        {
            Rig rig(line);
            rig.run(5);
            const auto asked = rig.command(Invitation{nd, nd_end, false});
            check(asked.outcome == Outcome::needs_confirmation, "НД with the white lens: the invitation is asked as before: " + rig.why(asked));
        }
        {
            Rig rig(lit("ЖКЖ"));
            rig.run(5);
            const auto refused = rig.command(Invitation{nd, nd_end, false});
            check(refused.outcome == Outcome::refused && refused.reasons.size() == 1 && refused.reasons.front().code == ReasonCode::invitation_no_light &&
                      refused.reasons.front().subject == ref(nd),
                  "НД with no white lens: the invitation is refused: " + rig.why(refused));
            check(describe(refused.reasons, rig.in(), &rig.st()).find("НД") != std::string::npos, "the refusal names the signal: " + rig.why(refused));
            check(rig.st().from_signal(rig.in(), nd) == nullptr && rig.st().signals[ix(nd)].shown == Aspect::red,
                  "nothing is locked, the signal stays red");
            check(rig.said(describe(refused.reasons, rig.in(), &rig.st())), "the refusal is a line of the journal with the same reason");
            // With the reason given and a token too: no way round the window.
            const auto forced = rig.command(Invitation{nd, nd_end, false}, "неисправность светофора", 12345);
            check(forced.outcome == Outcome::refused && !forced.reasons.empty() && forced.reasons.front().code == ReasonCode::invitation_no_light,
                  "nor with a confirmation: " + rig.why(forced));
            // The button held with no invitation there: as before, nothing to hold.
            const auto held = rig.command(Invitation{nd, nd_end, true});
            check(held.outcome == Outcome::refused && !held.reasons.empty() && held.reasons.front().code == ReasonCode::no_route_from,
                  "a hold with no invitation set is refused as it was: " + rig.why(held));
            // The entry signal Н keeps its invitation, and the train route from НД is set as before.
            Invitation entry;
            entry.signal = rig.signal("Н");
            entry.end.section = rig.section("3П");
            const auto asked = rig.command(entry);
            check(asked.outcome == Outcome::needs_confirmation, "the entry signal Н there is asked as before: " + rig.why(asked));
            SetRoute train;
            train.start = nd;
            train.end = nd_end;
            train.kind = RouteKind::train;
            const auto set_ = rig.command(train);
            check(set_.outcome == Outcome::done, "the train route from НД is set as before: " + rig.why(set_));
        }
        {
            Rig rig(lit(""));
            rig.run(5);
            const auto asked = rig.command(Invitation{nd, nd_end, false});
            check(asked.outcome == Outcome::needs_confirmation, "lenses not written: the invitation is not refused by a guess: " + rig.why(asked));
        }
    }
    {
        // The names of the new aspects are written and read.
        for (const auto a : {Aspect::yellow_flashing, Aspect::yellow_white, Aspect::green_white, Aspect::two_yellow_white, Aspect::two_yellow_flashing_white,
                             Aspect::three_yellow}) {
            check(train_aspect(a), "a train goes by aspect " + name(a));
            check(a == Aspect::yellow_flashing || with_white(a) == a, "the white is not added twice");
        }
        check(with_white(Aspect::red) == Aspect::red && with_white(Aspect::green) == Aspect::green_white && !train_aspect(Aspect::invitation) && !train_aspect(Aspect::white),
              "red stays red; the invitation and the shunting white are no train aspects");
    }
}

// --- Refusals

void test_refusals(const std::shared_ptr<const sim::Line>& line) {
    Rig rig(line);
    rig.run(2);
    auto first = rig.command(rig.route("Н", "3П"));
    check(first.outcome == Outcome::done, "Н → 3П is set: " + rig.why(first));
    // The same throat: Ч3 towards Сосновка runs over the same sections. From the console it is refused
    // with its reason (rules 11: the «Игровые» rules too); the server's own route waits in the queue.
    const Actor server{0, 0, Role::server};
    auto reply = rig.command(rig.route("ЧI", "Л-I-1"));
    check(reply.outcome == Outcome::refused && reply.instance == RouteInstanceId::none && !reply.reasons.empty() &&
              reply.reasons[0].code == ReasonCode::section_locked,
          "a console's route over locked sections is refused («Игровые»): " + rig.why(reply));
    check(rig.why(reply).find("9СП") != std::string::npos || rig.why(reply).find("1СП") != std::string::npos,
          "and says which section: " + rig.why(reply));
    check(std::none_of(rig.st().routes.begin(), rig.st().routes.end(), [](const RouteInstance& r) { return r.phase == Phase::waiting; }),
          "nothing of it is left in the queue");
    reply = rig.command(rig.route("ЧI", "Л-I-1"), {}, 0, &server);
    check(reply.outcome == Outcome::queued, "the server's route over locked sections waits in the queue");
    check(rig.why(reply).find("9СП") != std::string::npos || rig.why(reply).find("1СП") != std::string::npos,
          "and says which section: " + rig.why(reply));
    // The same start signal again: no queue for that.
    reply = rig.command(rig.route("Н", "IП"));
    check(reply.outcome == Outcome::refused, "a second route from Н is refused");
    // A «double click»: the route that waits in the queue asked again (the testers, 2026-12-18). It is not
    // queued twice: when the train had left by the first one, the second locked and opened its signal for nobody.
    {
        const auto waiting = [&] {
            int n = 0;
            for (const auto& inst : rig.st().routes)
                if (inst.phase == Phase::waiting) ++n;
            return n;
        };
        check(waiting() == 1, "one route waits in the queue");
        reply = rig.command(rig.route("ЧI", "Л-I-1"), {}, 0, &server);
        check(reply.outcome == Outcome::refused && reply.reasons.size() == 1 && reply.reasons[0].code == ReasonCode::route_already_queued,
              "the route asked a second time while it waits is refused: " + rig.why(reply));
        check(rig.why(reply).find("уже в очереди") != std::string::npos, "and says that it is in the queue already: " + rig.why(reply));
        check(waiting() == 1, "the queue still has it once");
        // Set a second time it is refused as set already (a rule of the first version).
        reply = rig.command(rig.route("Н", "3П"));
        check(reply.outcome == Outcome::refused && !reply.reasons.empty() && reply.reasons[0].code == ReasonCode::route_already_set,
              "the route asked again while it is set is refused: " + rig.why(reply));
        // The one in the queue cancelled: it may be asked anew.
        RouteInstanceId queued = RouteInstanceId::none;
        for (const auto& inst : rig.st().routes)
            if (inst.phase == Phase::waiting) queued = inst.id;
        // The station's ДСП takes the server's route out of the queue: it is his station.
        reply = rig.command(CancelRoute{queued});
        rig.run(2);
        check(reply.outcome == Outcome::done && waiting() == 0, "the queued route is cancelled by the station's ДСП: " + rig.why(reply));
        reply = rig.command(rig.route("ЧI", "Л-I-1"), {}, 0, &server);
        check(reply.outcome == Outcome::queued && waiting() == 1, "and is taken into the queue again: " + rig.why(reply));
    }
    // No such route.
    SetRoute nowhere;
    nowhere.start = rig.signal("Н");
    nowhere.end.section = rig.section("7П");
    reply = rig.command(nowhere);
    check(reply.outcome == Outcome::refused && !reply.reasons.empty() && reply.reasons[0].code == ReasonCode::no_path, "no route from Н to the dead end");
    // Not his station.
    Actor other{77, 2, Role::dsp};
    reply = rig.command(rig.route("Ч", "IIП"), {}, 0, &other);
    check(reply.outcome == Outcome::refused && reply.reasons[0].code == ReasonCode::not_your_station, "another ДСП cannot set Берёзово's routes");
    check(rig.said("Отказ") || rig.said("отказ"), "the refusal is a line of the journal");
    // «Профессиональные»: no queue.
    sim::Scenario pro;
    pro.professional = true;
    Rig strict(line, pro);
    strict.run(2);
    (void)strict.command(strict.route("Н", "3П"));
    reply = strict.command(strict.route("ЧI", "Л-I-1"));
    check(reply.outcome == Outcome::refused, "«Профессиональные»: a route that would wait is refused");
    // A blocked switch in the other position.
    Rig blocked(line);
    blocked.run(2);
    (void)blocked.command(Block{ref(blocked.sw("9")), true});
    reply = blocked.command(blocked.route("Н", "3П"));
    check(reply.outcome == Outcome::refused && blocked.why(reply).find("9") != std::string::npos, "a blocked switch refuses the route: " + blocked.why(reply));
}

// --- The cancel's time delay

void test_cancel(const std::shared_ptr<const sim::Line>& line) {
    Rig rig(line);
    rig.run(2);
    auto set = rig.command(rig.route("Н", "IП"));
    rig.run(30);
    check(rig.shown("Н") != Aspect::red, "Н is open");
    auto reply = rig.command(CancelRoute{set.instance});
    check(reply.outcome == Outcome::done, "the cancel is taken");
    check(rig.shown("Н") == Aspect::red, "the signal closes at once");
    rig.run(30);
    check(rig.st().instance(set.instance) != nullptr, "the approach is free: still locked after 3 s");
    rig.run(15);
    check(rig.st().instance(set.instance) == nullptr, "and released after 4 s");

    // With a train on the approach: 3 minutes.
    sim::Scenario scenario;
    scenario.trains.push_back({"301", 0, +1, 0, "", 300, 80, {}, false});
    Rig busy(line, scenario);
    busy.run(2);
    set = busy.command(busy.route("Н", "IП"));
    const auto approach = busy.in().at(busy.signal("Н")).approach;
    check(!approach.empty(), "Н has its approach sections");
    bool near_signal = false;
    for (int i = 0; i < 9000 && !near_signal; ++i) {
        busy.run(1);
        near_signal = !approach.empty() && busy.st().sections[ix(approach.front())].occupancy == Occupancy::occupied;
    }
    check(near_signal, "the train is on the approach to Н");
    reply = busy.command(CancelRoute{set.instance});
    check(reply.outcome == Outcome::done, "the cancel is taken with the train near");
    busy.run(1700);
    const auto* inst = busy.st().instance(set.instance);
    check(inst && inst->phase == Phase::cancelling, "170 s later the route is still locked: the delay is 3 minutes");
    check(busy.sim->trains().size() == 1 && busy.sim->trains()[0].speed_mm_s == 0, "the train stands at the closed Н");
    check(busy.st().sections[ix(busy.section("НП"))].occupancy == Occupancy::free, "and has not passed it");
    busy.run(120);
    check(busy.st().instance(set.instance) == nullptr, "after 3 minutes it is released");
    check(busy.said("3 мин"), "the journal names the delay");

    // The server's setting without the delay (testers, 2026-12-26): a train near or not, 4 s.
    scenario.quick_release = true;
    Rig quick(line, scenario);
    quick.run(2);
    set = quick.command(quick.route("Н", "IП"));
    near_signal = false;
    for (int i = 0; i < 9000 && !near_signal; ++i) {
        quick.run(1);
        near_signal = !approach.empty() && quick.st().sections[ix(approach.front())].occupancy == Occupancy::occupied;
    }
    reply = quick.command(CancelRoute{set.instance});
    check(near_signal && reply.outcome == Outcome::done && quick.shown("Н") == Aspect::red, "without the delay: the cancel is taken, Н closes");
    quick.run(30);
    check(quick.st().instance(set.instance) != nullptr, "without the delay: still locked after 3 s");
    quick.run(15);
    check(quick.st().instance(set.instance) == nullptr, "without the delay: released after 4 s with the train at the signal");
}

// --- Responsible commands

void test_responsible(const std::shared_ptr<const sim::Line>& line) {
    Rig rig(line);
    rig.run(2);
    const auto set = rig.command(rig.route("Н", "3П"));
    rig.run(30);
    ArtificialRelease release;
    release.sections = {rig.section("9СП"), rig.section("11СП")};
    // The first step: what will happen, and a token.
    auto first = rig.command(release);
    check(first.outcome == Outcome::needs_confirmation && first.confirm_token != 0, "the first step asks for a confirmation");
    check(rig.why(first).find("3 мин") != std::string::npos, "and says the delay: " + rig.why(first));
    // No reason given: refused.
    auto second = rig.command(release, "", first.confirm_token);
    check(second.outcome == Outcome::refused && second.reasons[0].code == ReasonCode::needs_reason, "a responsible command needs its reason");
    // A token of another command.
    ArtificialRelease other;
    other.sections = {rig.section("1СП")};
    second = rig.command(other, "проверка", first.confirm_token);
    check(second.outcome == Outcome::refused && second.reasons[0].code == ReasonCode::token_invalid, "a token does not fit another command");
    // The state changes between the two steps: asked again.
    first = rig.command(release);
    rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:9СП", true});
    rig.run(2);
    second = rig.command(release, "ложная занятость 9СП", first.confirm_token);
    check(second.outcome == Outcome::needs_confirmation && !second.reasons.empty() && second.reasons[0].code == ReasonCode::state_changed,
          "the state changed between the steps: confirm again");
    second = rig.command(release, "ложная занятость 9СП", second.confirm_token);
    check(second.outcome == Outcome::done, "the second step does it: " + rig.why(second));
    check(rig.st().responsible_count(rig.in().station("Берёзово")) == 1, "the counter of responsible commands is 1");
    check(rig.st().sections[ix(rig.section("9СП"))].release_at != 0, "9СП is being released");
    rig.run(1790);
    check(rig.st().sections[ix(rig.section("11СП"))].locked_by != RouteInstanceId::none, "179 s: 11СП still locked");
    rig.run(20);
    check(rig.st().sections[ix(rig.section("11СП"))].locked_by == RouteInstanceId::none, "3 minutes: released");
    check(rig.st().sections[ix(rig.section("1СП"))].locked_by == set.instance, "the sections not named stay locked");
    // The token dies in 30 s.
    ArtificialRelease rest;
    rest.sections = {rig.section("1СП")};
    first = rig.command(rest);
    rig.run(310);
    second = rig.command(rest, "поздно", first.confirm_token);
    check(second.outcome == Outcome::refused && second.reasons[0].code == ReasonCode::token_invalid, "a token is good for 30 s");

    // An auxiliary throw under a false occupancy.
    Rig aux(line);
    aux.run(2);
    aux.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:9СП", true});
    aux.run(2);
    auto reply = aux.command(ThrowSwitch{aux.sw("9"), true, false});
    check(reply.outcome == Outcome::refused && reply.reasons[0].code == ReasonCode::switch_occupied, "a throw under an occupied section is refused");
    first = aux.command(ThrowSwitch{aux.sw("9"), true, true});
    check(first.outcome == Outcome::needs_confirmation, "the auxiliary throw is a responsible command");
    reply = aux.command(ThrowSwitch{aux.sw("9"), true, true}, "ложная занятость", first.confirm_token);
    check(reply.outcome == Outcome::done, "and throws: " + aux.why(reply));
    aux.run(15);
    check(aux.st().switches[ix(aux.sw("9"))].position == Position::minus, "switch 9 is in minus after 1 s");
}

// The testers (2026-12-24, rules 15): a train longer than its receiving track stands with its tail in the
// throat, its route is not released behind it, and a shunting route onto that track from the other end is
// refused for the hostile route: that is right. Taken apart by the artificial release, the route was still
// counted as hostile while any one section of it was left locked, though it held the track no more.
// Rules 17 (testers, 2026-12-26): a train that has come in and stands short of its track's end holds what
// is still locked of its route, not the entry signal: a route from the same signal to another track is set
// as soon as the throat is free, and its aspect and cancel are the new route's.
void test_used_route_frees_signal(const std::shared_ptr<const sim::Line>& line) {
    const auto& in = *line->infra;
    std::size_t pairs = 0, set = 0, already = 0;
    bool told = false;
    for (const auto start : in.stations[ix(in.station("Берёзово"))].signals)
        for (const auto first : in.routes_from(start))
            for (const auto second : in.routes_from(start)) {
                const auto& a = in.at(first);
                const auto& b = in.at(second);
                if (first == second || a.kind != RouteKind::train || b.kind != RouteKind::train || a.beyond_entry || b.beyond_entry || !a.via.empty() || !b.via.empty()) continue;
                std::size_t p = 0;
                while (p < a.sections.size() && p < b.sections.size() && a.sections[p] == b.sections[p]) ++p;
                // The way they part, and at least one section more of the first before its last.
                if (p == 0 || p >= b.sections.size() || p + 1 >= a.sections.size()) continue;
                ++pairs;
                World world(line->infra, game_settings(), 7);
                world.set_control(a.station, Control::dsp, 1);
                Field field;
                TickOutput out;
                std::uint64_t next_id = 1;
                const auto run = [&](int ticks) {
                    for (int i = 0; i < ticks; ++i) world.tick(field, out);
                };
                const auto ask = [&](CommandBody body) {
                    Command c;
                    c.id = next_id++;
                    c.actor = Actor{1, 1, Role::dsp};
                    c.body = std::move(body);
                    world.submit(c);
                    world.tick(field, out);
                    return out.replies.empty() ? Reply{} : out.replies[0];
                };
                const auto request = [&](const RouteId id) {
                    SetRoute r;
                    r.start = start;
                    r.kind = RouteKind::train;
                    r.route = id;
                    r.end.section = in.at(id).destination;
                    return r;
                };
                const auto stand_on = [&](const std::vector<SectionId>& sections) {
                    TrainExtent t;
                    t.train = static_cast<TrainId>(5);
                    t.number = "2117";
                    t.dir = a.dir;
                    t.standing = true;
                    for (auto it = a.path.rbegin(); it != a.path.rend(); ++it)
                        if (std::find(sections.begin(), sections.end(), in.edges[*it].section) != sections.end()) t.edges.push_back(*it);
                    field.extents = {t};
                };
                run(2);
                const auto one = ask(request(first));
                if (one.outcome != Outcome::done) continue;
                run(40);
                // It runs in, section by section, and stops with its tail just past the parting.
                for (std::size_t i = 0; i <= p; ++i) {
                    stand_on(i == 0 ? std::vector{a.sections[0]} : std::vector{a.sections[i], a.sections[i - 1]});
                    run(2);
                }
                const auto held = ask(request(second));
                check(held.outcome == Outcome::refused && !held.reasons.empty() && held.reasons[0].code != ReasonCode::route_already_set,
                      a.key + ", then " + b.key + ": with the tail in the throat it is refused for the section, not for the signal: " +
                          describe(held.reasons, in, &world.state()));
                stand_on({a.sections[p]});
                run(2);
                const auto* used = world.state().instance(one.instance);
                if (!used || used->phase != Phase::closed_by_train) continue; // the whole of it is released already
                const auto two = ask(request(second));
                already += !two.reasons.empty() && two.reasons[0].code == ReasonCode::route_already_set;
                if (two.outcome != Outcome::done) continue; // the train stands on what the second needs
                ++set;
                run(40);
                const auto* standing = world.state().from_signal(in, start);
                check(standing && standing->id == two.instance && world.state().instance(one.instance) != nullptr,
                      b.key + " stands from the signal, " + a.key + " under its train");
                check(train_aspect(world.state().signals[ix(start)].shown), b.key + ": the signal is open by it");
                // The reopening is the new route's: the used one is not made whole again under its train.
                (void)ask(Reopen{start});
                const auto* old = world.state().instance(one.instance);
                check(old && old->phase == Phase::closed_by_train && old->progress[0] == 2, a.key + " stays as its train has left it");
                (void)ask(CancelRoute{two.instance});
                run(60);
                check(world.state().instance(two.instance) == nullptr && world.state().instance(one.instance) != nullptr,
                      "the cancel takes " + b.key + " and leaves the used route");
                // Asked again while its cancel runs: refused for the sections, not as set already.
                if (!told) {
                    told = true;
                    const auto again = ask(request(second));
                    run(40);
                    (void)ask(CancelRoute{again.instance});
                    const auto meanwhile = ask(request(second));
                    check(meanwhile.outcome == Outcome::refused && !meanwhile.reasons.empty() && meanwhile.reasons[0].code == ReasonCode::section_locked,
                          "a route asked while the one from its signal is being cancelled: " + describe(meanwhile.reasons, in, &world.state()));
                }
            }
    std::printf("used routes: %zu pairs from one signal, %zu set past the standing train, %zu refused for the signal\n", pairs, set, already);
    check(pairs > 0 && set > 0 && already == 0, "a used route keeps no signal shut");
}

void test_released_route(const std::shared_ptr<const sim::Line>& line) {
    const auto lock_of = [](const Rig& rig, const std::string& name) { return rig.st().sections[ix(rig.section(name))].locked_by; };
    const auto occupied = [](const Rig& rig, const std::string& name) {
        return rig.st().sections[ix(rig.section(name))].occupancy == Occupancy::occupied;
    };
    const auto hostile = [](const Reply& reply) {
        return reply.outcome == Outcome::refused && reply.instance == RouteInstanceId::none && !reply.reasons.empty() &&
               reply.reasons[0].code == ReasonCode::conflicting_route;
    };
    // Both steps of the responsible command and its time delay.
    const auto release = [](Rig& rig, const std::string& name) {
        ArtificialRelease ir;
        ir.sections = {rig.section(name)};
        auto reply = rig.command(ir);
        if (reply.outcome == Outcome::needs_confirmation) reply = rig.command(ir, "маршрут не разомкнулся за поездом", reply.confirm_token);
        check(reply.outcome == Outcome::done, "the artificial release of " + name + " is taken: " + rig.why(reply));
        rig.run(1810);
    };
    {
        sim::Scenario scenario;
        scenario.trains.push_back({"2501", 1, +1, 0, "", 1500, 80, {}, false});
        Rig rig(line, scenario);
        rig.run(5);
        const auto set = rig.command(rig.route("Н", "IП"));
        check(set.outcome == Outcome::done, "Н → IП is set before 2501: " + rig.why(set));
        bool stands = false;
        for (int i = 0; i < 15000 && !stands; ++i) {
            rig.run(1);
            stands = occupied(rig, "IП") && rig.sim->trains().size() == 1 && rig.sim->trains()[0].speed_mm_s == 0;
        }
        check(stands && occupied(rig, "9СП") && occupied(rig, "1СП") && !occupied(rig, "НП"), "2501 stands on track I with its tail in the throat, on 1СП");
        check(lock_of(rig, "НП") == RouteInstanceId::none && lock_of(rig, "1СП") == set.instance && lock_of(rig, "9СП") == set.instance &&
                  lock_of(rig, "IП") == set.instance,
              "its route is released behind it as far as 1СП and stands under it");
        const auto into = rig.route("М2", "IП", RouteKind::shunting);
        auto reply = rig.command(into);
        check(hostile(reply), "with the route locked the shunting М2 → IП from the other end is refused, a hostile route: " + rig.why(reply));
        // A section of the throat released, the track not: the route is hostile as before.
        release(rig, "9СП");
        check(lock_of(rig, "9СП") == RouteInstanceId::none && lock_of(rig, "IП") == set.instance, "9СП is released, track I is still the route's");
        reply = rig.command(into);
        check(hostile(reply), "with the track still locked М2 → IП is refused all the same: " + rig.why(reply));
        // The track as well. 1СП is left, as a piece of the throat was in the testers' snapshot.
        release(rig, "IП");
        check(lock_of(rig, "IП") == RouteInstanceId::none && lock_of(rig, "1СП") == set.instance && rig.st().instance(set.instance) != nullptr,
              "track I is released, 1СП alone is left of the route");
        const auto move = rig.command(into);
        check(move.outcome == Outcome::done, "the route holds the track no more: М2 → IП onto the occupied track is set: " + rig.why(move));
        rig.run(40);
        check(rig.shown("М2") == Aspect::white, "and М2 is open with the lunar white");
        check(lock_of(rig, "IП") == move.instance && lock_of(rig, "10СП") == move.instance && lock_of(rig, "1СП") == set.instance,
              "the track is locked in the shunting route, 1СП in the old one");
        // What is left of the old route still holds its own: nothing is set over 1СП.
        reply = rig.command(rig.route("М3", "3П", RouteKind::shunting));
        check(reply.outcome == Outcome::refused && !reply.reasons.empty() && reply.reasons[0].code == ReasonCode::section_locked,
              "М3 → 3П over the locked 1СП is refused: " + rig.why(reply));
        // The move called off, 2501 goes on: 1СП is let go behind it and the old route is over.
        reply = rig.command(CancelRoute{move.instance});
        check(reply.outcome == Outcome::done, "М2 → IП is cancelled: " + rig.why(reply));
        rig.run(700);
        check(lock_of(rig, "IП") == RouteInstanceId::none, "and lets the track go");
        reply = rig.command(rig.route("НI", "Пр-I-1"));
        check(reply.outcome == Outcome::done, "НI → Липовая is set before 2501: " + rig.why(reply));
        bool over = false;
        for (int i = 0; i < 6000 && !over; ++i) {
            rig.run(1);
            over = rig.st().instance(set.instance) == nullptr;
        }
        check(over && lock_of(rig, "1СП") == RouteInstanceId::none, "1СП is released behind 2501 and the old route is over");
    }
    {
        // The signal is open only while its whole way is locked: the artificial release of a section no train
        // has come to yet closes it at once, and it is not opened again without that section.
        Rig rig(line);
        rig.run(2);
        const auto set = rig.command(rig.route("Н", "3П"));
        rig.run(30);
        check(set.outcome == Outcome::done && rig.shown("Н") == Aspect::two_yellow, "Н is open onto track 3 with two yellows");
        ArtificialRelease ir;
        ir.sections = {rig.section("9СП")};
        auto reply = rig.command(ir);
        check(rig.shown("Н") == Aspect::two_yellow, "asked and not confirmed yet, the release leaves Н open");
        reply = rig.command(ir, "проверка", reply.confirm_token);
        check(reply.outcome == Outcome::done, "the release of 9СП is confirmed: " + rig.why(reply));
        rig.run(1);
        check(rig.shown("Н") == Aspect::red && rig.said("Сигнал Н закрылся: секция 9СП уже размыкается"), "Н closes as the release begins, not at its end");
        reply = rig.command(Reopen{rig.signal("Н")});
        rig.run(5);
        check(rig.shown("Н") == Aspect::red, "it does not open again while 9СП is being released");
        rig.run(1810);
        check(lock_of(rig, "9СП") == RouteInstanceId::none && lock_of(rig, "1СП") == set.instance, "9СП is released, 1СП is still the route's");
        reply = rig.command(Reopen{rig.signal("Н")});
        rig.run(5);
        check(rig.shown("Н") == Aspect::red, "nor after it: 9СП is not locked");
        reply = rig.command(CancelRoute{set.instance});
        check(reply.outcome == Outcome::done, "the rest of the route is cancelled: " + rig.why(reply));
        rig.run(100);
        reply = rig.command(rig.route("Н", "3П"));
        rig.run(30);
        check(reply.outcome == Outcome::done && rig.shown("Н") == Aspect::two_yellow, "and set anew it opens Н: " + rig.why(reply));
    }
    {
        // No train has come by the route yet: with its track released it may still bring one there, so it
        // stays hostile until it is cancelled.
        Rig rig(line);
        rig.run(2);
        const auto set = rig.command(rig.route("Н", "IП"));
        check(set.outcome == Outcome::done, "Н → IП is set with no train: " + rig.why(set));
        rig.run(30);
        release(rig, "IП");
        check(lock_of(rig, "IП") == RouteInstanceId::none && lock_of(rig, "9СП") == set.instance, "track I alone is released of it");
        const auto into = rig.route("М2", "IП", RouteKind::shunting);
        auto reply = rig.command(into);
        check(hostile(reply), "М2 → IП is refused while a train may come by Н: " + rig.why(reply));
        reply = rig.command(CancelRoute{set.instance});
        check(reply.outcome == Outcome::done, "Н → IП is cancelled: " + rig.why(reply));
        rig.run(100);
        reply = rig.command(into);
        check(reply.outcome == Outcome::done, "and М2 → IП is set: " + rig.why(reply));
    }
    {
        // A shunting route closed by a false occupancy, no move gone by it: its signal may be opened again,
        // so it stays hostile too.
        Rig rig(line);
        rig.run(5);
        const auto set = rig.command(rig.route("М1", "4П", RouteKind::shunting));
        check(set.outcome == Outcome::done, "М1 → 4П is set: " + rig.why(set));
        rig.run(40);
        rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:3СП", true});
        rig.run(3);
        rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:3СП", false});
        rig.run(3);
        const auto* inst = rig.st().instance(set.instance);
        check(inst && inst->phase == Phase::closed_by_train, "the false occupancy of 3СП has closed М1");
        release(rig, "4П");
        check(lock_of(rig, "4П") == RouteInstanceId::none && lock_of(rig, "5СП") == set.instance, "track 4 alone is released of it");
        auto reply = rig.command(rig.route("М6", "4П", RouteKind::shunting));
        check(hostile(reply), "М6 → 4П from the other end is refused: " + rig.why(reply));
        reply = rig.command(Reopen{rig.signal("М1")});
        check(reply.outcome == Outcome::done, "for М1 may be opened again: " + rig.why(reply));
    }
    {
        // A shunting move stands before its open signal and the route's first section is released artificially:
        // not released behind the move, so the signal closes and stays closed, asked during the delay or after it.
        sim::Scenario scenario;
        scenario.trains = {{"М5", 3, -1, 0, "Берёзово:5П", 40, 40, {}, false}};
        Rig rig(line, scenario);
        rig.sim->act({sim::SimAction::Kind::hold_train, "", true, LampFault::none, {}, "М5"});
        rig.run(5);
        SetRoute out;
        out.start = rig.signal("Ч5");
        out.end.signal = rig.signal("М3");
        out.kind = RouteKind::shunting;
        const auto set = rig.command(out);
        check(set.outcome == Outcome::done, "Ч5 → за М3 is set before М5: " + rig.why(set));
        rig.run(60);
        check(rig.shown("Ч5") == Aspect::white && occupied(rig, "5П"), "Ч5 is open with the lunar white, М5 stands before it");
        const auto& first = rig.in().at(rig.in().at(rig.st().instance(set.instance)->route).sections.front()).name;
        ArtificialRelease ir;
        ir.sections = {rig.section(first)};
        auto reply = rig.command(ir);
        if (reply.outcome == Outcome::needs_confirmation) reply = rig.command(ir, "проверка", reply.confirm_token);
        check(reply.outcome == Outcome::done, "the release of " + first + " is taken: " + rig.why(reply));
        rig.run(5);
        check(rig.shown("Ч5") != Aspect::white, "Ч5 closes as the release begins");
        (void)rig.command(Reopen{rig.signal("Ч5")});
        rig.run(1810);
        check(lock_of(rig, first) == RouteInstanceId::none && rig.st().instance(set.instance) != nullptr, first + " is released, the rest is the route's");
        check(rig.shown("Ч5") != Aspect::white, "asked during the delay, Ч5 does not open when it runs out");
        (void)rig.command(Reopen{rig.signal("Ч5")});
        rig.run(60);
        check(rig.shown("Ч5") != Aspect::white, "nor asked after it: " + first + " is not locked");
        reply = rig.command(CancelRoute{set.instance});
        check(reply.outcome == Outcome::done, "no train has come onto the route: it is cancelled: " + rig.why(reply));
        rig.run(700);
        const auto again = rig.command(out);
        rig.run(60);
        check(again.outcome == Outcome::done && rig.shown("Ч5") == Aspect::white, "cancelled and set anew the route opens Ч5: " + rig.why(again));
    }
}

// --- The invitation

void test_invitation(const std::shared_ptr<const sim::Line>& line) {
    sim::Scenario scenario;
    scenario.trains.push_back({"301", 0, +1, 0, "", 300, 80, {}, false});
    Rig rig(line, scenario);
    rig.run(2);
    rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:9СП", true});
    rig.run(2);
    auto reply = rig.command(rig.route("Н", "IП"));
    check(reply.outcome != Outcome::done, "the route does not lock over an occupied section");
    if (reply.instance != RouteInstanceId::none) (void)rig.command(CancelRoute{reply.instance});
    Invitation ask;
    ask.signal = rig.signal("Н");
    ask.end.section = rig.section("IП");
    const auto first = rig.command(ask);
    check(first.outcome == Outcome::needs_confirmation, "the invitation is a responsible command: " + rig.why(first));
    reply = rig.command(ask, "ложная занятость 9СП", first.confirm_token);
    check(reply.outcome == Outcome::done, "the route is locked for it: " + rig.why(reply));
    rig.run(20);
    check(rig.shown("Н") == Aspect::red, "not lit without the held button");
    Invitation beat = ask;
    beat.held = true;
    bool lit = false, passed = false;
    for (int i = 0; i < 9000 && !passed; ++i) {
        if (i % 3 == 0) (void)rig.sim->submit(rig.dsp, beat);
        rig.run(1);
        lit = lit || rig.shown("Н") == Aspect::invitation;
        passed = rig.st().sections[ix(rig.section("НП"))].occupancy == Occupancy::occupied;
    }
    check(lit, "lit while the button is held");
    check(passed, "the train passes Н on the invitation");
    rig.run(10);
    check(rig.shown("Н") == Aspect::red, "out when the button is let go");
    check(rig.st().responsible_count(rig.in().station("Берёзово")) == 1, "counted once");
}

// --- A stretch's direction

void test_direction(const std::shared_ptr<const sim::Line>& line) {
    Rig rig(line);
    rig.run(2);
    const auto stretch = rig.in().stretch("Берёзово — Липовая");
    check(stretch != StretchId::none, "the stretch Берёзово — Липовая");
    std::uint8_t track = 0;
    for (std::size_t i = 0; i < rig.in().at(stretch).tracks.size(); ++i)
        if (rig.in().at(stretch).tracks[i].name == "II") track = static_cast<std::uint8_t>(i);
    check(rig.st().stretches[ix(stretch)][track].dir == -1, "track II runs the even way by default");
    // A departure onto the wrong track wants the direction first: a console's is refused with that
    // reason (rules 11), the server's own waits for the direction in the queue.
    SetRoute wrong = rig.route("НII", "Пр-II-1");
    auto reply = rig.command(wrong);
    check(reply.outcome == Outcome::refused && !reply.reasons.empty() && reply.reasons[0].code == ReasonCode::stretch_direction,
          "НII by track II from the console is refused for the stretch's direction: " + rig.why(reply));
    const Actor server{0, 0, Role::server};
    reply = rig.command(wrong, {}, 0, &server);
    check(reply.outcome == Outcome::queued && !reply.reasons.empty() && reply.reasons[0].code == ReasonCode::stretch_direction,
          "the server's НII by track II waits for the stretch's direction: " + rig.why(reply));
    // Берёзово will send: it asks; Липовая has nobody, the consent is its own.
    reply = rig.command(ChangeDirection{stretch, track});
    check(reply.outcome == Outcome::done, "the change is asked: " + rig.why(reply));
    check(rig.st().stretches[ix(stretch)][track].changing_until != 0, "the lamps flash");
    rig.run(50);
    check(rig.st().stretches[ix(stretch)][track].dir == -1, "5 s: not yet");
    rig.run(20);
    check(rig.st().stretches[ix(stretch)][track].dir == +1, "7 s: the direction is changed");
    rig.run(40);
    const auto* inst = rig.st().from_signal(rig.in(), rig.signal("НII"));
    check(inst && inst->phase == Phase::open, "the waiting departure has locked and opened");
    // Occupied: no change.
    Rig busy(line);
    busy.run(2);
    busy.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:Пр-II-2", true});
    busy.run(2);
    reply = busy.command(ChangeDirection{stretch, track});
    check(reply.outcome == Outcome::refused && reply.reasons[0].code == ReasonCode::stretch_occupied, "an occupied stretch does not change its direction");
}

// --- Control of a station

void test_control(const std::shared_ptr<const sim::Line>& line) {
    sim::Scenario scenario;
    scenario.controls.push_back({"Липовая", Control::dc, 0}); // so that Берёзово starts with nobody
    Rig rig(line, scenario);
    rig.run(2);
    const auto station = rig.in().station("Берёзово");
    auto reply = rig.command(rig.route("Н", "IП"));
    check(reply.outcome == Outcome::refused, "nobody's station: the ДСП cannot set its routes yet");
    // No ДНЦ on the line: the server gives the directive itself.
    reply = rig.command(RequestControl{station, true});
    check(reply.outcome == Outcome::done, "the request is taken: " + rig.why(reply));
    check(rig.st().stations[ix(station)].directive && rig.st().stations[ix(station)].directive_by_server, "the server's own directive waits");
    check(rig.st().stations[ix(station)].control == Control::nobody, "not his until he accepts");
    reply = rig.command(AcceptControl{station, true});
    check(reply.outcome == Outcome::done && rig.st().stations[ix(station)].control == Control::dsp, "«Принять»: the station is his");
    // With a ДНЦ (the bot): the request waits for him.
    scenario.dnc_bot = true;
    Rig with(line, scenario);
    with.run(2);
    reply = with.command(RequestControl{station, true});
    check(with.st().stations[ix(station)].request_user == sim::player_user && !with.st().stations[ix(station)].directive, "the request is with the ДНЦ");
    with.run(40);
    check(with.st().stations[ix(station)].directive, "the ДНЦ (a bot) has given the directive");
    reply = with.command(AcceptControl{station, true});
    check(with.st().stations[ix(station)].control == Control::dsp && with.st().stations[ix(station)].user == sim::player_user, "accepted");
}

// --- The automation and the faults

void test_automation(const std::shared_ptr<const sim::Line>& line) {
    sim::Scenario scenario;
    scenario.controls.push_back({"Сосновка", Control::nobody, 0});
    scenario.trains.push_back({"301", 0, +1, 0, "", 300, 100, {}, false});
    scenario.trains.push_back({"2402", 1, -1, 20, "", 600, 70, {}, false});
    Rig rig(line, scenario);
    bool left_odd = false, left_even = false;
    for (int i = 0; i < 30000 && !(left_odd && left_even); ++i) {
        rig.run(1);
        for (const auto& g : rig.graph)
            if (g.kind == GraphEvent::Kind::left) (g.dir > 0 ? left_odd : left_even) = true;
        rig.graph.clear();
    }
    check(left_odd && left_even, "with nobody at the stations both trains run the whole line by the automation's routes");
    int passed = 0;
    for (const auto& e : rig.journal) passed += e.text.find("открыт") != std::string::npos;
    check(passed >= 8, "the signals opened for them, lines: " + std::to_string(passed));

    // A burnt red lamp, a lost switch, a run-through.
    Rig faults(line);
    faults.run(2);
    faults.sim->act({sim::SimAction::Kind::lamp_fault, "Берёзово:Н", true, LampFault::red});
    faults.sim->act({sim::SimAction::Kind::switch_control, "Берёзово:9", true});
    faults.run(2);
    check(faults.shown("Н") == Aspect::off, "Н with its red lamp burnt is dark");
    check(faults.st().switches[ix(faults.sw("9"))].position == Position::lost, "switch 9 has no control");
    auto reply = faults.command(faults.route("Н", "IП"));
    check(reply.outcome == Outcome::refused && faults.why(reply).find("9") != std::string::npos, "no route over it: " + faults.why(reply));
    faults.sim->act({sim::SimAction::Kind::switch_control, "Берёзово:9", false});
    faults.sim->act({sim::SimAction::Kind::run_through, "Берёзово:1", true});
    faults.run(2);
    check(faults.st().switches[ix(faults.sw("9"))].position == Position::plus, "the control is back");
    check(faults.st().switches[ix(faults.sw("1"))].run_through, "switch 1 is run through");
    faults.sim->act({sim::SimAction::Kind::repair_switch, "Берёзово:1", true});
    faults.run(2);
    check(!faults.st().switches[ix(faults.sw("1"))].run_through && faults.st().switches[ix(faults.sw("1"))].position != Position::lost, "and repaired");
}

// --- A train by the wrong track (request 2026-12-20-2, rules 13)
//
// A tester at the ДСП console: a train sent by the wrong track of a double-track stretch got no
// green over the free stretch while the automation set the routes, until the dispatcher drew it a
// route to the next station's entry signal by hand. The wrong way of such a track has no masts
// (it is run by the cab signal: made borders), and the game's cab signal reads the next signal
// facing the train, the entry signal from the wrong track at the far end. The automation set its
// reception only two blocks before it (its approach). Now it is set for a train on any block of
// that track coming its way, and as soon as the departure onto the track is set at the other end.

void test_wrong_track_reception(const std::shared_ptr<const sim::Line>& line) {
    // Берёзово (the person) sends 2003 to Липовая (nobody: the automation) by track II, the even one.
    sim::Scenario scenario;
    scenario.trains.push_back({"2003", 1, +1, 0, "Берёзово:IIП", 400, 70, {}, false});
    Rig rig(line, scenario);
    rig.run(2);
    const auto stretch = rig.in().stretch("Берёзово — Липовая");
    check(stretch != StretchId::none, "the stretch Берёзово — Липовая");
    if (stretch == StretchId::none) return;
    std::uint8_t track = 0;
    for (std::size_t i = 0; i < rig.in().at(stretch).tracks.size(); ++i)
        if (rig.in().at(stretch).tracks[i].name == "II") track = static_cast<std::uint8_t>(i);
    const auto& two = rig.in().at(stretch).tracks[track];
    const auto entry = rig.in().signal("Липовая:НД");
    check(entry != SignalId::none && rig.in().at(entry).wrong_track, "Липовая's НД is the entry signal from the wrong track II");
    if (entry == SignalId::none) return;
    // Its way by the wrong track has no masts: the made borders of the cab signal.
    bool masts = false;
    for (const auto id : two.signals) masts = masts || (rig.in().at(id).dir > 0 && !rig.in().at(id).als_only);
    check(!masts, "track II has no block signal for the odd way: a train there runs by its cab signal");
    const auto reception = [&]() { return rig.st().from_signal(rig.in(), entry); };

    auto reply = rig.command(ChangeDirection{stretch, track});
    check(reply.outcome == Outcome::done, "Берёзово turns track II: " + rig.why(reply));
    rig.run(70);
    check(rig.st().stretches[ix(stretch)][track].dir == +1, "track II runs to Липовая");
    // It sends now: the one to turn it back is the other end, and the refusal says so.
    reply = rig.command(ChangeDirection{stretch, track});
    check(reply.outcome == Outcome::refused && reply.reasons.size() == 1 && reply.reasons.front().code == ReasonCode::sends_already &&
              reply.reasons.front().by == ref(rig.in().station("Липовая")),
          "asked by the station that sends: refused, Липовая changes it: " + rig.why(reply));
    rig.run(30);
    check(reception() == nullptr, "nothing comes by track II yet: no reception at НД");
    reply = rig.command(rig.route("НII", "Пр-II-1"));
    check(reply.outcome == Outcome::done, "the departure НII by the wrong track is set: " + rig.why(reply));
    rig.run(15);
    // The train still stands at Берёзово: the reception at the far end is set already.
    bool on_stretch = false;
    for (const auto sec : two.sections) on_stretch = on_stretch || rig.st().sections[ix(sec)].occupancy != Occupancy::free;
    check(!on_stretch, "2003 has not left Берёзово yet");
    const auto* set = reception();
    check(set != nullptr && set->by.role == Role::automation, "Липовая's automation sets the reception at НД for the train coming by the wrong track at once");
    // The cab signal's last border before НД: green with НД open, not the yellow of a closed one.
    SignalId last = SignalId::none;
    for (const auto id : two.signals)
        if (rig.in().at(id).dir > 0 && rig.in().at(id).next == entry) last = id;
    check(last != SignalId::none, "the odd way's last border before НД");
    rig.run(30);
    if (last != SignalId::none) {
        const auto shown = rig.st().signals[ix(last)].shown;
        check(shown == Aspect::green || shown == Aspect::yellow_flashing,
              "the border before НД shows a proceed over the free track, not the yellow of a closed НД: " + std::to_string(static_cast<int>(shown)));
    }
    // The train runs the whole stretch and is never stopped on it.
    bool stood = false, arrived = false;
    for (int i = 0; i < 6000 && !arrived; ++i) {
        rig.run(1);
        for (const auto& t : rig.st().trains) {
            if (t.number != "2003" || t.sections.empty()) continue;
            const auto& head = rig.in().at(t.sections.front());
            if (head.stretch == stretch && t.standing) stood = true;
            if (head.station == rig.in().station("Липовая") && head.stretch == StretchId::none) arrived = true;
        }
    }
    check(arrived, "2003 comes into Липовая by the wrong track");
    check(!stood, "and is not stopped on the free stretch");

    // A train put on the wrong track running to Липовая against the stretch's direction (the direction
    // cannot turn under it): its reception is set from any block of the track, not only the last two.
    sim::Scenario placed;
    placed.trains.push_back({"2005", 1, +1, 0, "Берёзово — Липовая:II:3", 400, 70, {}, false});
    Rig there(line, placed);
    there.run(5);
    // Липовая's own departure by auto working onto track II stands in its way: no train has come to
    // it, it gives way (its cancel takes its 4 s), and the reception is set.
    check(there.st().from_signal(there.in(), there.in().signal("Липовая:ЧII")) != nullptr, "Липовая's through departure ЧII onto track II stands");
    there.run(80);
    check(there.st().from_signal(there.in(), there.in().signal("Липовая:ЧII")) == nullptr, "and gives way to the train coming in by track II");
    check(there.st().stretches[ix(stretch)][track].dir == -1, "track II still runs the even way");
    const auto* got = there.st().from_signal(there.in(), entry);
    check(got != nullptr, "the automation receives at НД the train on the third block of the wrong track");

    // One running away from Липовая by track II, the right way for it: no reception at НД.
    sim::Scenario away;
    away.trains.push_back({"2004", 1, -1, 0, "Берёзово — Липовая:II:4", 400, 70, {}, false});
    Rig back(line, away);
    back.run(25);
    check(back.st().from_signal(back.in(), entry) == nullptr, "a train running away from НД by track II gets no reception there");

    // The server's line: its automation runs the stations the server names, the trains are the game's
    // (the field). A player's train on the wrong track's third block, running to Липовая.
    sim::Scenario none;
    none.controls.push_back({"Берёзово", Control::nobody, 0});
    sim::Simulator server(line, none);
    server.set_outside();
    server.set_automation(server.infra().station("Липовая"), true);
    Field field;
    TrainExtent player;
    player.train = static_cast<TrainId>(77);
    player.number = "2007";
    player.kind = 1;
    player.dir = +1;
    const auto third = server.infra().section("Берёзово — Липовая:II:3");
    check(third != SectionId::none, "the third block of track II");
    if (third == SectionId::none) return;
    for (auto it = server.infra().at(third).edges.rbegin(); it != server.infra().at(third).edges.rend(); ++it) player.edges.push_back(*it);
    field.extents.push_back(player);
    for (int i = 0; i < 90; ++i) {
        server.set_field(field);
        (void)server.step();
    }
    check(server.world().state().from_signal(server.infra(), entry) != nullptr,
          "on a server's line the automation receives at НД a player's train three blocks off on the wrong track");
    // A station the server does not hand to the automation keeps what was set.
    sim::Simulator idle(line, none);
    idle.set_outside();
    for (int i = 0; i < 90; ++i) {
        idle.set_field(field);
        (void)idle.step();
    }
    check(idle.world().state().from_signal(idle.infra(), entry) == nullptr, "where the server gives the automation nothing, nothing is set");
}

// --- A direction asked back only for a train (rules 14)
//
// The developer's decision on 2026-12-20: the automation asks for a stretch's track back only when a
// train of its station waits to depart onto it; never twice while a request stands; a person's word
// stands (his change of the direction for 5 minutes or until a train has gone over the track, his
// refusal for 5 minutes); with trains waiting on both sides of a track both ways run on, the one that
// has waited longer goes first once the track is free.

std::uint8_t track_named(const Infrastructure& in, const StretchId stretch, const std::string& name) {
    for (std::size_t i = 0; i < in.at(stretch).tracks.size(); ++i)
        if (in.at(stretch).tracks[i].name == name) return static_cast<std::uint8_t>(i);
    return 0;
}

void test_ask_back_for_a_train(const std::shared_ptr<const sim::Line>& line) {
    // Берёзово (the person) turns track II and sends 2003 by it at 160 km/h; Липовая (nobody) has no
    // train of its own for track II.
    {
        sim::Scenario scenario;
        scenario.trains.push_back({"2003", 0, +1, 0, "Берёзово:IIП", 400, 160, {}, false});
        Rig rig(line, scenario);
        rig.run(2);
        const auto stretch = rig.in().stretch("Берёзово — Липовая");
        const auto track = track_named(rig.in(), stretch, "II");
        const auto t = [&]() -> const StretchTrackState& { return rig.st().stretches[ix(stretch)][track]; };
        auto reply = rig.command(ChangeDirection{stretch, track});
        check(reply.outcome == Outcome::done, "Берёзово turns track II: " + rig.why(reply));
        rig.run(80);
        check(t().dir == +1 && t().asked == 0, "track II runs to Липовая and nobody asks it back: Липовая has no train for it");
        reply = rig.command(rig.route("НII", "Пр-II-1"));
        check(reply.outcome == Outcome::done, "2003 is sent by the wrong track: " + rig.why(reply));
        bool on = false, left = false;
        for (int i = 0; i < 6000 && !left; ++i) {
            rig.run(1);
            bool busy = false;
            for (const auto sec : rig.in().at(stretch).tracks[track].sections) busy = busy || rig.st().sections[ix(sec)].occupancy != Occupancy::free;
            on = on || busy;
            left = on && !busy;
        }
        check(left, "2003 has run the stretch and left it");
        rig.run(6000); // ten minutes
        check(t().dir == +1 && t().asked == 0, "ten minutes on track II still runs to Липовая, no request: no train needs it (rules 13: asked back at once)");
    }

    // A train of Липовая waits for track II: asked back once, refused by the person, asked again five
    // minutes later, given.
    {
        sim::Scenario scenario;
        scenario.trains.push_back({"2003", 0, +1, 0, "Берёзово:IIП", 400, 160, {}, false});
        scenario.trains.push_back({"2004", 1, -1, 40, "Липовая:IIП", 400, 70, {}, false});
        Rig rig(line, scenario);
        rig.run(2);
        const auto stretch = rig.in().stretch("Берёзово — Липовая");
        const auto track = track_named(rig.in(), stretch, "II");
        const auto t = [&]() -> const StretchTrackState& { return rig.st().stretches[ix(stretch)][track]; };
        const auto turned_at = rig.sim->tick();
        (void)rig.command(ChangeDirection{stretch, track});
        rig.run(80);
        (void)rig.command(rig.route("НII", "Пр-II-1"));
        // 2004 stands at ЧII from 40 s (2003 is received on track 4); the track is busy with 2003.
        Tick freed = 0, asked = 0;
        bool on = false;
        for (int i = 0; i < 8000 && asked == 0; ++i) {
            rig.run(1);
            bool busy = false;
            for (const auto sec : rig.in().at(stretch).tracks[track].sections) busy = busy || rig.st().sections[ix(sec)].occupancy != Occupancy::free;
            on = on || busy;
            if (on && !busy && freed == 0) freed = rig.sim->tick();
            if (t().asked != 0 && t().changing_until == 0) asked = rig.sim->tick();
            if (busy) check(t().asked == 0, "nothing is asked while 2003 is on the track");
        }
        check(freed != 0 && asked != 0 && asked >= freed && asked - freed <= 20,
              "Липовая asks for track II as soon as 2003 has left it, for 2004: freed " + std::to_string(freed) + ", asked " + std::to_string(asked));
        check(freed - turned_at < 3000, "within five minutes of the person's change: it stood only until a train had gone over the track");
        int changes = 0;
        for (const auto& e : rig.journal) changes += e.text.find("Смена направления") != std::string::npos || e.text.find("Change of direction") != std::string::npos;
        rig.run(300);
        int again = 0;
        for (const auto& e : rig.journal) again += e.text.find("Смена направления") != std::string::npos || e.text.find("Change of direction") != std::string::npos;
        check(again == changes, "the request stands: not asked again while it waits");
        auto reply = rig.command(GiveConsent{stretch, track, false});
        check(reply.outcome == Outcome::done && t().asked == 0, "the person refuses: " + rig.why(reply));
        const auto refused = rig.sim->tick();
        Tick next = 0;
        for (int i = 0; i < 3600 && next == 0; ++i) {
            rig.run(1);
            if (t().asked != 0 && t().changing_until == 0) next = rig.sim->tick();
        }
        check(next != 0 && next - refused >= 3000 && next - refused <= 3020,
              "after the refusal Липовая asks again five minutes later (rules 11 to 13: a minute): " + std::to_string(next - refused) + " ticks");
        reply = rig.command(GiveConsent{stretch, track, true});
        check(reply.outcome == Outcome::done, "the person gives the consent: " + rig.why(reply));
        rig.run(100);
        check(t().dir == -1, "track II runs to Берёзово again");
        rig.run(100);
        const auto* go = rig.st().from_signal(rig.in(), rig.in().signal("Липовая:ЧII"));
        check(go != nullptr && rig.in().at(go->route).cls == RouteClass::departure, "and 2004 has its departure from ЧII by it");
    }

    // A person's change stands five minutes when no train goes over the track: Липовая's train waits
    // from the start, the request comes only then.
    {
        sim::Scenario scenario;
        scenario.trains.push_back({"2004", 1, -1, 30, "Липовая:4П", 400, 70, {}, false});
        Rig rig(line, scenario);
        rig.run(2);
        const auto stretch = rig.in().stretch("Берёзово — Липовая");
        const auto track = track_named(rig.in(), stretch, "II");
        const auto t = [&]() -> const StretchTrackState& { return rig.st().stretches[ix(stretch)][track]; };
        const auto turned_at = rig.sim->tick();
        auto reply = rig.command(ChangeDirection{stretch, track});
        check(reply.outcome == Outcome::done, "Берёзово turns the free track II: " + rig.why(reply));
        // The hold and the wait are the simulator's state: a snapshot carries them.
        rig.run(400);
        std::string error;
        const auto copy = sim::Simulator::restore(line, rig.sim->snapshot(), error);
        check(copy && error.empty() && copy->hash() == rig.sim->hash(), "a snapshot with a person's hold and a waiting train restores to the same hash: " + error);
        if (copy) {
            const auto canon = copy->state_text();
            check(canon.find("hand_holds") != std::string::npos && canon.find("waits") != std::string::npos, "the snapshot names the hold and the wait");
        }
        Tick asked = 0;
        for (int i = 0; i < 3600 && asked == 0; ++i) {
            rig.run(1);
            if (t().asked != 0 && t().changing_until == 0) asked = rig.sim->tick();
        }
        check(asked != 0 && asked - turned_at >= 3000 && asked - turned_at <= 3020,
              "with 2004 waiting from 30 s, Липовая asks for track II five minutes after the person turned it: " + std::to_string(asked - turned_at) + " ticks");
    }
}

// The same rules on a single track both ways run on, in a whole line (dynamics): a line of two passing
// stations made from the trainer's one with track II taken off the stretches.
std::shared_ptr<const sim::Line> single_track_line() {
    std::ifstream file(OPENRTS_SOURCE_DIR "/arm/demo/sim-passing.layout.json5", std::ios::binary);
    std::string layout((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    // A checkout with CRLF line ends (CI's Windows runner, 2026-12-21): the lines below are matched with LF.
    std::erase(layout, '\r');
    bool ok = !layout.empty();
    const auto cut = [&](const std::string& line_text) {
        const auto at = layout.find(line_text);
        if (at == std::string::npos) {
            ok = false;
            return;
        }
        layout.erase(at, line_text.size());
    };
    const auto swap = [&](const std::string& from, const std::string& to) {
        const auto at = layout.find(from);
        if (at == std::string::npos) {
            ok = false;
            return;
        }
        layout.replace(at, from.size(), to);
    };
    cut("    {section: \"Л-II-2\", a: [-2.5, 2], b: [0, 2], stretch: -1},\n");
    cut("    {section: \"Л-II-1\", a: [0, 2], b: [2.5, 2], stretch: -1},\n");
    cut("    {section: \"Пр-II-1\", a: [41.5, 2], b: [44, 2], stretch: -1},\n");
    cut("    {section: \"Пр-II-2\", a: [44, 2], b: [46.5, 2], stretch: -1},\n");
    cut("    {name: \"НД\", at: [2.5, 2], dir: +1, kind: \"entry\", wrong_track: true},\n");
    cut("    {name: \"Ч\", at: [41.5, 2], dir: -1, kind: \"entry\"},\n");
    swap("{name: \"ЧД\", at: [41.5, 0], dir: -1, kind: \"entry\", wrong_track: true}", "{name: \"Ч\", at: [41.5, 0], dir: -1, kind: \"entry\"}");
    swap("{name: \"2\", at: [0, 2], dir: -1, kind: \"block\"}", "{name: \"2\", at: [0, 0], dir: -1, kind: \"block\"}");
    swap("{name: \"4\", at: [44, 2], dir: -1, kind: \"block\"}", "{name: \"4\", at: [44, 0], dir: -1, kind: \"block\"}");
    cut("    {stretch: \"left\", track: \"II\", at: [-2, 2], normal: -1},\n");
    cut("    {stretch: \"right\", track: \"II\", at: [46, 2], normal: -1},\n");
    check(ok, "the single-track station is made from the passing station's layout");
    if (!ok) return nullptr;
    sim::LineFiles files;
    files.main = "single-track.json5";
    files.texts.push_back({"single-track.json5", R"({
  name: "Ясеневая — Рябиновая",
  stations: [
    {name: "Ясеневая", km: 0.0, layout: "single.layout.json5", axis: 22},
    {name: "Рябиновая", km: 8.0, layout: "single.layout.json5", axis: 22},
  ],
  stretches: [
    {name: "подход к Ясеневой", b: "Ясеневая", block_m: 1200},
    {name: "Ясеневая — Рябиновая", a: "Ясеневая", b: "Рябиновая", middle: 2},
    {name: "подход к Рябиновой", a: "Рябиновая", block_m: 1200},
  ],
  scenario: {start: "08:00", seed: 1, rules: "game"},
})"});
    files.texts.push_back({"single.layout.json5", layout});
    auto loaded = sim::load_line(std::move(files));
    check(loaded.ok(), "the single-track line loads: " + loaded.error);
    return loaded.line;
}

void test_single_track_turns(const std::shared_ptr<const sim::Line>& line) {
    if (!line) return;
    const auto& in = *line->infra;
    const auto stretch = in.stretch("Ясеневая — Рябиновая");
    check(stretch != StretchId::none && in.at(stretch).tracks.size() == 1, "Ясеневая — Рябиновая is one track");
    if (stretch == StretchId::none || in.at(stretch).tracks.size() != 1) return;
    // Nobody at either station. 2001 and 2002 wait from the start, each at its side; 2003 comes to
    // Ясеневая a minute later. The track runs to Рябиновая (its normal way): 2001 goes first (a tie,
    // the normal way first), then 2002, which has waited longer than 2003 (rules 1 to 13: 2003 followed
    // 2001 by the same way, and 2002 waited for the last of them).
    const auto run_order = [&](const bool late_third) {
        sim::Scenario scenario;
        scenario.dynamics = true;
        scenario.controls.push_back({"Ясеневая", Control::nobody, 0});
        scenario.trains.push_back({"2001", 1, +1, 0, "Ясеневая:IП", 300, 80, {}, false});
        scenario.trains.push_back({"2002", 1, -1, 0, "Рябиновая:IП", 300, 80, {}, false});
        scenario.trains.push_back({"2003", 1, +1, late_third ? 60u : 0u, "Ясеневая:3П", 300, 80, {}, false});
        Rig rig(line, scenario, "Ясеневая");
        std::vector<std::string> order;
        for (int i = 0; i < 40000 && order.size() < 3; ++i) {
            rig.run(1);
            for (const auto sec : rig.in().at(stretch).tracks[0].sections)
                if (const auto* t = rig.st().train_in(sec); t && std::find(order.begin(), order.end(), t->number) == order.end()) order.push_back(t->number);
        }
        std::string text;
        for (const auto& n : order) text += (text.empty() ? "" : ", ") + n;
        return text;
    };
    const auto order = run_order(true);
    check(order == "2001, 2002, 2003", "on the single track the train that waited longer goes first once it is free: " + order);
    // All three waiting from the start: the normal way's two first, then the other way's.
    const auto ties = run_order(false);
    check(ties == "2001, 2003, 2002" || ties == "2003, 2001, 2002", "waiting as long, the track's normal way goes first: " + ties);
}

// --- The canonical form

void test_canonical(const std::shared_ptr<const sim::Line>& line) {
    // The same things done in another order within one tick: the same state.
    const auto build = [&](bool reversed) {
        auto rig = std::make_unique<Rig>(line);
        rig->run(2);
        std::vector<CommandBody> commands = {Block{ref(rig->section("3П")), true}, Block{ref(rig->sw("5")), true}, Block{ref(rig->signal("Ч")), true},
                                             CloseTrack{rig->section("5П"), true}};
        std::vector<sim::SimAction> actions = {{sim::SimAction::Kind::false_occupancy, "Берёзово:НП", true},
                                               {sim::SimAction::Kind::false_occupancy, "Берёзово:12СП", true},
                                               {sim::SimAction::Kind::switch_control, "Берёзово:7", true},
                                               {sim::SimAction::Kind::switch_control, "Берёзово:2", true},
                                               {sim::SimAction::Kind::lamp_fault, "Берёзово:Ч", true, LampFault::permissive},
                                               {sim::SimAction::Kind::lamp_fault, "Берёзово:НI", true, LampFault::red}};
        if (reversed) {
            std::reverse(commands.begin(), commands.end());
            std::reverse(actions.begin(), actions.end());
        }
        for (auto& a : actions) rig->sim->act(a);
        for (auto& c : commands) (void)rig->sim->submit(rig->dsp, c);
        rig->run(3);
        return rig;
    };
    const auto a = build(false), b = build(true);
    check(a->sim->world().state() == b->sim->world().state(), "another order of the same commands: the same state");
    check(state_hash(a->st(), a->in()) == state_hash(b->st(), b->in()), "and the same hash of the interlocking");
    // The simulator's own sets are filled in another order, and the journal differs: the hash does not care.
    check(a->sim->hash() == b->sim->hash(), "and of the whole simulator");
    check(a->sim->state_text() == b->sim->state_text(), "byte for byte");

    // The state through its canonical form and back.
    Rig rig(line);
    rig.run(2);
    (void)rig.command(rig.route("Н", "3П"));
    (void)rig.command(rig.route("ЧI", "Л-I-1"));
    (void)rig.command(Block{ref(rig.section("4П")), true});
    rig.run(7);
    const auto value = state_value(rig.st(), rig.in());
    const auto text = canonical_text(value);
    const auto parsed = openrts::core::json5::parse(text);
    check(parsed.ok(), "the canonical text is JSON5: " + parsed.error);
    State back;
    const auto error = parsed.ok() ? state_from(*parsed.value, rig.in(), back) : std::string("-");
    check(error.empty(), "and reads back: " + error);
    check(back == rig.st(), "to the same state");
    check(canonical_text(state_value(back, rig.in())) == text, "and writes the same text");
    check(text.find("0x") == std::string::npos && text.find("e+") == std::string::npos, "whole numbers only");
    // A change of anything changes the hash.
    State other = back;
    other.switches[ix(rig.sw("14"))].blocked = true;
    check(state_hash(other, rig.in()) != state_hash(back, rig.in()), "one blocked switch: another hash");
}

// --- The session's mirror

void test_mirror(const std::shared_ptr<const sim::Line>& line) {
    Rig rig(line, line->scenario);
    sim::LocalSession session(*rig.sim, Role::dsp, rig.in().station("Берёзово"));
    Mirror mirror;
    mirror.infra = line->infra;
    int digests = 0, resyncs = 0, snapshots = 0;
    bool link = true;
    std::vector<Reply> replies;
    const auto pump = [&] {
        std::vector<Message> messages;
        session.poll(messages);
        for (auto& m : messages) {
            if (const auto* s = std::get_if<Snapshot>(&m)) {
                mirror.apply(*s);
                ++snapshots;
            } else if (const auto* c = std::get_if<Changes>(&m)) {
                if (!mirror.apply(*c)) {
                    ++resyncs;
                    session.resync();
                }
            } else if (const auto* d = std::get_if<Digest>(&m)) {
                ++digests;
                if (!mirror.check(*d)) {
                    ++resyncs;
                    session.resync();
                }
            } else if (const auto* l = std::get_if<Link>(&m)) {
                link = l->up;
            } else if (const auto* r = std::get_if<Reply>(&m)) {
                replies.push_back(*r);
            }
        }
    };
    const auto run = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) {
            session.on_step(rig.sim->step());
            pump();
        }
    };
    pump();
    check(mirror.valid && snapshots == 1, "the session starts with one snapshot");
    const auto id = session.send(rig.route("Н", "IП"));
    check(id != 0, "a command goes");
    run(600);
    check(!replies.empty() && replies[0].command == id && replies[0].outcome == Outcome::done, "and its reply comes back");
    check(resyncs == 0 && snapshots == 1, "no resync was needed");
    check(digests >= 10, "digests came every 5 s, got " + std::to_string(digests));
    mirror.state.tick = rig.st().tick;
    check(mirror.state == rig.st(), "the mirror kept by the changes is the server's state");
    // The link is lost: nothing comes, nothing goes; then a new snapshot.
    rig.sim->act({sim::SimAction::Kind::link, "", false});
    run(5);
    check(!link && !session.connected(), "the console sees the link lost");
    check(session.send(rig.route("Ч", "IIП")) == 0, "no command goes without the link");
    const auto stale = mirror.state;
    run(300);
    check(mirror.state == stale, "the mirror stands still");
    rig.sim->act({sim::SimAction::Kind::link, "", true});
    run(5);
    check(link && snapshots == 2, "the link is back: a new snapshot");
    mirror.state.tick = rig.st().tick;
    check(mirror.state == rig.st(), "and the mirror is the server's state again");
    // A broken copy is found by the next digest.
    mirror.state.sections[ix(rig.section("4П"))].blocked = true;
    run(60);
    check(resyncs == 1 && mirror.mismatches == 1, "a digest that does not match asks for a resync");
    mirror.state.tick = rig.st().tick;
    check(mirror.valid && mirror.state == rig.st(), "and the snapshot mends the copy");
}

// --- Snapshots, recordings, versions

void test_snapshot(const std::shared_ptr<const sim::Line>& line) {
    Rig rig(line, line->scenario);
    rig.run(200);
    (void)rig.command(rig.route("Н", "3П"));
    rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:4П", true});
    rig.sim->act({sim::SimAction::Kind::lamp_fault, "Берёзово:Ч", true, LampFault::permissive});
    rig.run(400);
    const auto text = sim::write_snapshot(*rig.sim);
    std::string error;
    auto copy = sim::read_snapshot(text, line, error);
    check(copy != nullptr, "a snapshot reads back: " + error);
    if (!copy) return;
    check(copy->hash() == rig.sim->hash(), "to the same state");
    check(sim::write_snapshot(*copy) == text, "and writes the same file");
    // Both go on the same way.
    const auto same = [&](sim::Simulator& s) {
        (void)s.submit(rig.dsp, rig.route("Ч", "IIП"));
        for (int i = 0; i < 3000; ++i) (void)s.step();
        return s.hash();
    };
    check(same(*rig.sim) == same(*copy), "the original and the copy run on to the same state");
    // A recording made after the snapshot starts from it.
    const auto recording = sim::make_recording(*copy, "from a snapshot");
    check(recording.start.find("snapshot") != nullptr && recording.inputs.size() == 1, "a recording from a snapshot carries it and what came after");
    const auto file = sim::write_recording(recording, *copy);
    const auto read = sim::read_recording(file, *line);
    check(read.ok(), "it reads: " + read.error);
    if (read.ok()) {
        const auto result = sim::replay(*read.recording, line);
        check(result.ok() && result.matches, "and plays to the same hash: " + result.error);
    }
    // Another line's snapshot is refused in words.
    std::string broken = text;
    const auto at = broken.find(line->infra->hash);
    if (at != std::string::npos) broken[at] = broken[at] == '0' ? '1' : '0';
    copy = sim::read_snapshot(broken, line, error);
    check(!copy && !error.empty(), "a snapshot of another track is refused: " + error);
}

// --- A shunting move ends where its route does

// The testers (2026-12-18): М5 sent by Ч5 → НП ran on behind the entry signal Н, out onto track I of the
// stretch against a train, and there was no signal to bring it back. The dispatchers among them: a
// shunting route to the entry signal is not set at all; a shunting signal stands at the throat's boundary,
// the move ends behind it and comes back by it, and an occupied stretch does not refuse the route: the
// driver keeps inside the station (rules 4 and 5).
void test_shunting_end(const std::shared_ptr<const sim::Line>& line) {
    const auto with_m5 = [](const std::int8_t dir) {
        sim::Scenario scenario;
        scenario.trains = {{"М5", 3, static_cast<std::int8_t>(dir), 0, "Берёзово:5П", 40, 40, {}, false}};
        return scenario;
    };
    const auto train = [](const Rig& rig, const std::string& number) -> const sim::Train* {
        for (const auto& t : rig.sim->trains())
            if (t.number == number) return &t;
        return nullptr;
    };
    const auto m5 = [&](const Rig& rig) { return train(rig, "М5"); };
    const auto head = [](const Rig& rig, const sim::Train& t) -> const Section& { return rig.in().at(rig.in().edges[t.edges.front()].section); };
    // Runs until the train has moved and stands again; says whether it was ever on a stretch.
    const auto run_to_stand = [&](Rig& rig, bool& outside, const int limit = 12000) {
        bool moved = false;
        for (int i = 0; i < limit; ++i) {
            rig.run(1);
            const auto* t = m5(rig);
            if (!t) return false; // it has left the line
            for (const auto e : t->edges)
                if (rig.in().at(rig.in().edges[e].section).stretch != StretchId::none) outside = true;
            moved = moved || t->speed_mm_s > 0;
            if (moved && t->speed_mm_s == 0) return true;
        }
        return false;
    };
    const auto locked = [](const Rig& rig, const std::string& name) { return rig.st().sections[ix(rig.section(name))].locked_by != RouteInstanceId::none; };
    const auto behind = [](const Rig& rig, const std::string& from, const std::string& signal) {
        SetRoute r;
        r.start = rig.signal(from);
        r.end.signal = rig.signal(signal);
        r.kind = RouteKind::shunting;
        return r;
    };
    {
        // The table, every station of the line: toward a stretch a shunting route ends behind a shunting
        // signal that faces into the station, and nowhere else.
        const auto& in = *line->infra;
        int ends = 0;
        for (const auto& r : in.routes) {
            if (r.kind != RouteKind::shunting || r.beyond_entry) continue;
            bool to_border = false;
            if (r.destination != SectionId::none)
                for (const auto e : in.at(r.destination).edges)
                    for (const auto node : {in.edges[e].a, in.edges[e].b}) {
                        const auto* out = in.out(node, r.dir);
                        to_border = to_border || (out[0] != no_edge && in.at(in.edges[out[0]].section).kind == SectionKind::block);
                    }
            check(to_border == r.behind_signal, r.key + ": only a move toward a stretch ends behind a signal");
            if (!r.behind_signal) continue;
            ++ends;
            const bool by_signal = r.end_signal != SignalId::none && in.at(r.end_signal).kind == SignalKind::shunt && in.at(r.end_signal).dir == -r.dir;
            check(by_signal, r.key + ": it ends behind a shunting signal that brings the move back");
            if (by_signal) check(r.name.find("за " + in.at(r.end_signal).name) != std::string::npos, r.key + ": it is named by that signal");
            for (const auto sec : r.sections) check(in.at(sec).stretch == StretchId::none && sec != r.destination, r.key + ": it locks the throat only");
        }
        check(ends >= 4 * 4, "every throat of the four stations has its ends toward the stretch, got " + std::to_string(ends));
        for (const char* key : {"Берёзово:Ч5-за М3 м", "Берёзово:Ч6-за М1 м", "Берёзово:Н5-за М2 м", "Берёзово:Н6-за М6 м", "Сосновка:ЧI-за М3 м",
                                "Кедровая:НII-за М4 м"})
            check(in.route(key) != RouteId::none, std::string("a shunting route behind the boundary's signal is found: ") + key);
        for (const char* key : {"Берёзово:Ч5-НП м", "Берёзово:Ч6-НДП м", "Берёзово:Н5-ЧДП м", "Берёзово:Н6-ЧП м", "Сосновка:ЧI-НП м"})
            check(in.route(key) == RouteId::none, std::string("no shunting route is named by the section before the entry signal: ") + key);
        // And back by the same signal.
        for (const char* key : {"Берёзово:М3-5П м", "Берёзово:М6-6П м", "Липовая:М1-IIП м", "Липовая:М2-3П м"})
            check(in.route(key) != RouteId::none, std::string("the boundary's signal brings the move back: ") + key);
    }
    {
        // A shunting route onto НП is not set: the section before the entry signal is no route's end.
        Rig rig(line, with_m5(-1));
        rig.run(5);
        const auto reply = rig.command(rig.route("Ч5", "НП", RouteKind::shunting));
        check(reply.outcome == Outcome::refused, "the shunting route Ч5 → НП is refused");
        check(reply.reasons.size() == 1 && reply.reasons.front().code == ReasonCode::no_path, "for there is no such route: " + rig.why(reply));
        bool asked = false; // set or waiting in the queue
        for (const auto& inst : rig.st().routes) asked = asked || rig.in().at(inst.route).start == rig.signal("Ч5");
        check(!asked && !locked(rig, "11СП") && !locked(rig, "1СП"), "nothing is locked and nothing is queued");
        rig.run(600);
        check(m5(rig) && head(rig, *m5(rig)).name == "5П" && m5(rig)->speed_mm_s == 0, "and М5 stays on track 5");
        // The same to the other three: НДП, ЧП, ЧДП.
        for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{{"Ч6", "НДП"}, {"Н6", "ЧП"}, {"Н5", "ЧДП"}}) {
            const auto other = rig.command(rig.route(from, to, RouteKind::shunting));
            check(other.outcome == Outcome::refused && !other.reasons.empty() && other.reasons.front().code == ReasonCode::no_path,
                  "the shunting route " + from + " → " + to + " is refused: " + rig.why(other));
        }
    }
    {
        // Where the boundary has no shunting signal the table has no such route at all: the same line
        // with М3 taken out of Берёзово.
        auto files = *line->files;
        bool cut = false;
        for (auto& [name, text] : files.texts) {
            if (name != "berezovo.layout.json5") continue;
            const auto at = text.find("{name: \"М3\"");
            const auto end = at == std::string::npos ? at : text.find('\n', at);
            if (end == std::string::npos) continue;
            text.erase(at, end - at);
            cut = true;
        }
        const auto bare = sim::load_line(std::move(files));
        check(cut && bare.ok(), "the line without М3 is built: " + bare.error);
        if (bare.ok()) {
            const auto& in = *bare.line->infra;
            const auto np = in.section("Берёзово:НП");
            bool any = false;
            for (const auto& r : in.routes) any = any || (r.kind == RouteKind::shunting && !r.beyond_entry && (r.destination == np || r.beyond == np));
            check(!any, "with no shunting signal before НП no shunting route leads onto it");
            check(in.route("Берёзово:Ч6-за М1 м") != RouteId::none, "and the other boundary keeps its own");
        }
    }
    {
        // To the new shunting signal М3 it is set: М5 goes behind it, stands before the entry signal Н.
        Rig rig(line, with_m5(-1));
        rig.run(5);
        const auto reply = rig.command(behind(rig, "Ч5", "М3"));
        check(reply.outcome == Outcome::done, "the shunting route Ч5 → за М3 is set: " + rig.why(reply));
        check(rig.said("Ч5 → за М3"), "and the journal names it by the signal");
        bool outside = false;
        const bool stood = run_to_stand(rig, outside);
        const auto* t = m5(rig);
        check(stood && t, "М5 runs by Ч5 → за М3 and stands");
        if (!t) return;
        check(head(rig, *t).name == "НП", "the shunting М5 by Ч5 → за М3 stands on НП, before Н: it is on " + head(rig, *t).name);
        check(!outside, "and never is on the stretch");
        check(!locked(rig, "11СП") && !locked(rig, "9СП") && !locked(rig, "1СП"), "the route is used and released behind it");
        // Right behind М3, its tail 3 m past the signal's joint (rules 7), not at the far end of НП by Н.
        check(t->edges.size() == 1 && t->head_mm >= 42500 && t->head_mm <= 43300,
              "it stands right behind М3: its head " + std::to_string(t->head_mm) + " mm into НП");
        // It stays there: no signal and no route lead it on, whatever its way.
        outside = false;
        const auto here = m5(rig)->head_mm;
        (void)run_to_stand(rig, outside, 1500);
        check(!outside && head(rig, *m5(rig)).name == "НП" && m5(rig)->head_mm - here < 1000 && m5(rig)->speed_mm_s == 0, "left alone it stands on НП");
        // Turned round it waits at М3 (blue), and by М3 → 5П it comes back into the station.
        rig.sim->act({sim::SimAction::Kind::reverse_train, "", true, LampFault::none, {}, "М5"});
        outside = false;
        (void)run_to_stand(rig, outside, 1500);
        rig.run(600);
        check(!outside && m5(rig)->dir == +1 && head(rig, *m5(rig)).name == "НП" && m5(rig)->speed_mm_s == 0,
              "turned round with no route it does not run into the throat: it is on " + head(rig, *m5(rig)).name);
        check(rig.shown("М3") == Aspect::blue, "М3 is blue before it");
        const auto back = rig.command(rig.route("М3", "5П", RouteKind::shunting));
        check(back.outcome == Outcome::done, "the shunting route М3 → 5П is set: " + rig.why(back));
        bool white = false;
        for (int i = 0; i < 100 && !white; ++i) {
            rig.run(1);
            white = rig.shown("М3") == Aspect::white;
        }
        check(white, "М3 shows lunar white");
        check(run_to_stand(rig, outside) && head(rig, *m5(rig)).name == "5П" && !outside, "and by М3 → 5П it comes back onto track 5: it is on " + head(rig, *m5(rig)).name);
    }
    {
        // The testers (2026-12-19, rules 7): М5 sent behind М3 was stopped by hand («Стоять») as soon as
        // its mark stood on НП, 3 m of its tail still before М3, on 1СП; turned round, its head stood on
        // 1СП before the signal, the route Ч5 → за М3 stayed «занят поездом» and no route from М3 could
        // be set. Held there, the move first pulls its tail clear of the signal.
        const auto under = [&](const Rig& rig) {
            std::string names;
            for (const auto e : m5(rig)->edges) {
                const auto& name = rig.in().at(rig.in().edges[e].section).name;
                if (names.find(name) == std::string::npos) names += (names.empty() ? "" : ", ") + name;
            }
            return names;
        };
        const auto hold = [](Rig& rig, const bool on) { rig.sim->act({sim::SimAction::Kind::hold_train, "", on, LampFault::none, {}, "М5"}); };
        Rig rig(line, with_m5(-1));
        rig.run(5);
        check(rig.command(behind(rig, "Ч5", "М3")).outcome == Outcome::done, "the shunting route Ч5 → за М3 is set");
        // Held in the throat, far from the signal: it stands at once, as before.
        bool in_throat = false;
        for (int i = 0; i < 12000 && !in_throat; ++i) {
            rig.run(1);
            in_throat = m5(rig) && head(rig, *m5(rig)).name == "9СП";
        }
        check(in_throat, "М5 is in the throat");
        hold(rig, true);
        rig.run(2);
        check(m5(rig)->speed_mm_s == 0 && head(rig, *m5(rig)).name == "9СП", "held in the throat it stands at once");
        hold(rig, false);
        // Held with its head 37 m into НП, as the testers did.
        bool astride = false;
        for (int i = 0; i < 12000 && !astride; ++i) {
            rig.run(1);
            astride = m5(rig) && head(rig, *m5(rig)).name == "НП" && m5(rig)->head_mm >= 36900;
        }
        check(astride && under(rig) == "НП, 1СП", "М5 is across М3: its head on НП, its tail on 1СП");
        hold(rig, true);
        rig.run(1);
        check(rig.said("М3") && m5(rig)->speed_mm_s > 0, "held there it goes on, and the journal says that it will stand behind М3");
        bool stood = false;
        for (int i = 0; i < 600 && !stood; ++i) {
            rig.run(1);
            stood = m5(rig)->speed_mm_s == 0;
        }
        check(stood && under(rig) == "НП" && m5(rig)->head_mm >= 42500 && m5(rig)->head_mm <= 43300 && m5(rig)->held,
              "and stands held with its whole length behind М3: it is on " + under(rig) + ", its head " + std::to_string(m5(rig)->head_mm) + " mm into НП");
        rig.run(20);
        check(rig.st().sections[ix(rig.section("1СП"))].occupancy == Occupancy::free && !locked(rig, "1СП"), "1СП is free and the route is released behind it");
        // Held again where it stands: nothing moves.
        hold(rig, false);
        hold(rig, true);
        const auto here = m5(rig)->head_mm;
        rig.run(100);
        check(m5(rig)->head_mm == here && m5(rig)->speed_mm_s == 0, "held again it does not move");
        // Turned round, twice and once more: it keeps its place, its head before М3 on НП.
        for (int i = 0; i < 3; ++i) {
            rig.sim->act({sim::SimAction::Kind::reverse_train, "", true, LampFault::none, {}, "М5"});
            rig.run(12);
        }
        check(m5(rig)->dir == +1 && under(rig) == "НП" && rig.shown("М3") == Aspect::blue, "turned round it stands on НП before the blue М3: it is on " + under(rig));
        const auto back = rig.command(rig.route("М3", "5П", RouteKind::shunting));
        check(back.outcome == Outcome::done, "and the shunting route М3 → 5П is set at once: " + rig.why(back));
        hold(rig, false);
        bool outside = false;
        check(run_to_stand(rig, outside) && head(rig, *m5(rig)).name == "5П" && !outside, "by М3 → 5П it comes back onto track 5: it is on " + under(rig));
    }
    {
        // The testers (2026-12-18, rules 6): М5 sent behind М1 stood 15 m before the entry signal's joint
        // with its tail still before М1, on 3СП, and no route from М1 could bring it back. It stands
        // with its whole length behind the signal where the section has room for it. НДП is 157.5 m here:
        // a move of 150 m stood with 7.5 m of its tail on 3СП.
        const auto on_track_6 = [](const int length_m) {
            sim::Scenario scenario;
            scenario.trains = {{"М5", 3, -1, 0, "Берёзово:6П", length_m, 40, {}, false}};
            return scenario;
        };
        const auto sections_under = [&](const Rig& rig) {
            std::string names;
            for (const auto e : m5(rig)->edges) {
                const auto& name = rig.in().at(rig.in().edges[e].section).name;
                if (names.find(name) == std::string::npos) names += (names.empty() ? "" : ", ") + name;
            }
            return names;
        };
        Rig rig(line, on_track_6(150));
        rig.run(5);
        const auto reply = rig.command(behind(rig, "Ч6", "М1"));
        check(reply.outcome == Outcome::done, "the shunting route Ч6 → за М1 is set: " + rig.why(reply));
        bool outside = false;
        check(run_to_stand(rig, outside) && m5(rig) && !outside, "М5 runs by Ч6 → за М1 and stands, never on the stretch");
        if (!m5(rig)) return;
        check(sections_under(rig) == "НДП", "the whole of М5 stands behind М1, on НДП: it is on " + sections_under(rig));
        rig.run(20);
        check(rig.st().sections[ix(rig.section("3СП"))].occupancy == Occupancy::free && !locked(rig, "3СП"), "3СП is free and released behind it");
        rig.sim->act({sim::SimAction::Kind::reverse_train, "", true, LampFault::none, {}, "М5"});
        rig.run(20);
        const auto back = rig.command(rig.route("М1", "6П", RouteKind::shunting));
        check(back.outcome == Outcome::done, "the shunting route М1 → 6П is set at once: " + rig.why(back));
        outside = false;
        check(run_to_stand(rig, outside) && head(rig, *m5(rig)).name == "6П" && !outside, "and by М1 → 6П it comes back onto track 6: it is on " + sections_under(rig));
        // A train longer than the section behind the signal: it stands at the route's end, 2 m before the
        // entry signal's joint, its tail in the throat for all to see; the route back waits for 3СП.
        Rig long_rig(line, on_track_6(170));
        long_rig.run(5);
        check(long_rig.command(behind(long_rig, "Ч6", "М1")).outcome == Outcome::done, "the route Ч6 → за М1 is set for a long move");
        outside = false;
        check(run_to_stand(long_rig, outside) && m5(long_rig) && !outside, "the long move stands, never on the stretch");
        if (!m5(long_rig)) return;
        const auto& front = long_rig.in().edges[m5(long_rig)->edges.front()];
        check(sections_under(long_rig) == "НДП, 3СП", "a move longer than НДП stands on НДП and 3СП: it is on " + sections_under(long_rig));
        const auto to_joint = front.length_mm - m5(long_rig)->head_mm;
        check(to_joint >= 2000 && to_joint < 2500, "its head 2 m before the joint of the entry signal (" + std::to_string(to_joint) + " mm)");
        long_rig.sim->act({sim::SimAction::Kind::reverse_train, "", true, LampFault::none, {}, "М5"});
        long_rig.run(20);
        check(long_rig.command(long_rig.route("М1", "6П", RouteKind::shunting)).outcome != Outcome::done, "and no route from М1 locks while its tail is on 3СП");
    }
    {
        // A train on the approach, before the closed Н: the route behind М3 is set all the same (the
        // dispatchers: an occupied stretch does not refuse it), and the move stands before the boundary.
        auto scenario = with_m5(-1);
        scenario.trains.push_back({"2401", 1, +1, 0, "Берёзово:Л-I-1", 300, 70, {}, false});
        Rig rig(line, scenario);
        rig.run(5);
        const auto approach = rig.in().at(rig.signal("Н")).approach;
        check(!approach.empty() && rig.st().sections[ix(approach.front())].occupancy != Occupancy::free, "2401 stands on the approach to Н");
        const auto reply = rig.command(behind(rig, "Ч5", "М3"));
        check(reply.outcome == Outcome::done, "with the approach occupied the shunting route Ч5 → за М3 is set at once: " + rig.why(reply));
        bool outside = false;
        const bool stood = run_to_stand(rig, outside);
        const auto* t = m5(rig);
        check(stood && t && head(rig, *t).name == "НП" && !outside,
              "М5 stands on НП, before the station's boundary" + std::string(t ? ": it is on " + head(rig, *t).name : ": it has left the line"));
        const auto* freight = train(rig, "2401");
        check(freight && head(rig, *freight).name == "Л-I-1" && rig.shown("Н") == Aspect::red, "and 2401 stands before the red Н");
        // The reception waits for НП: under the move it is not given.
        const auto reception = rig.command(rig.route("Н", "IП"));
        check(reception.outcome != Outcome::done, "the reception Н → IП is not set over the move on НП");
    }
    {
        // The other throat: Н5 → за М2, behind the wrong-track entry signal ЧД; Н6 → за М6, the new one of ЧП.
        Rig rig(line, with_m5(+1));
        rig.run(5);
        const auto reply = rig.command(behind(rig, "Н5", "М2"));
        check(reply.outcome == Outcome::done, "the shunting route Н5 → за М2 is set: " + rig.why(reply));
        bool outside = false;
        const bool stood = run_to_stand(rig, outside);
        const auto* t = m5(rig);
        check(stood && t && head(rig, *t).name == "ЧДП" && !outside,
              "the shunting М5 by Н5 → за М2 stands on ЧДП, inside the station" + std::string(t ? ": it is on " + head(rig, *t).name : ": it has left the line"));
        const auto other = rig.command(behind(rig, "Н6", "М6"));
        check(other.outcome == Outcome::done, "the shunting route Н6 → за М6 is set: " + rig.why(other));
    }
    {
        // A dead end and a track: as before, at the end and at the signal that faces it.
        Rig rig(line, with_m5(+1));
        rig.run(5);
        (void)rig.command(rig.route("Н5", "7П", RouteKind::shunting));
        bool outside = false;
        check(run_to_stand(rig, outside) && head(rig, *m5(rig)).name == "7П" && !outside, "the shunting М5 by Н5 → 7П stands in the dead end");
        rig.sim->act({sim::SimAction::Kind::reverse_train, "", true, LampFault::none, {}, "М5"});
        rig.run(5);
        const auto back = rig.command(rig.route("М4", "5П", RouteKind::shunting));
        check(back.outcome == Outcome::done, "the shunting route М4 → 5П is set: " + rig.why(back));
        check(run_to_stand(rig, outside) && head(rig, *m5(rig)).name == "5П" && !outside, "and by М4 → 5П it comes back onto track 5, to its signal Ч5");
    }
}

// --- A shunting move turned back on its way (rules 16)

// The testers (2026-12-26): a move sent past a signal facing it goes back by that signal, and what is left of
// its route stayed locked until released artificially. The demo station with such a signal in the throat, М8 at
// the joint of 9СП and 11СП: М5 runs from 5П by Ч5 → за М3 past М8, stands on 9СП and goes back by М8 → 3П.
void test_turned_back(const std::shared_ptr<const sim::Line>& line) {
    using K = sim::SimAction::Kind;
    auto files = *line->files;
    bool put = false;
    for (auto& [name, text] : files.texts) {
        if (name != "berezovo.layout.json5") continue;
        const auto at = text.find("{name: \"М3\"");
        if (at == std::string::npos) continue;
        text.insert(at, "{name: \"М8\", at: [12, -1], dir: +1, kind: \"shunt\"},\n    ");
        put = true;
    }
    const auto with = sim::load_line(std::move(files));
    check(put && with.ok(), "the line with М8 in the throat is built: " + with.error);
    if (!with.ok()) return;
    const auto lock_of = [](const Rig& rig, const char* name) { return rig.st().sections[ix(rig.section(name))].locked_by; };
    const auto occupied = [](const Rig& rig, const char* name) { return rig.st().sections[ix(rig.section(name))].occupancy != Occupancy::free; };
    // М5 past М8, held there and turned round; the route it came by.
    const auto past = [&](Rig& rig) {
        rig.run(5);
        SetRoute out;
        out.start = rig.signal("Ч5");
        out.end.signal = rig.signal("М3");
        out.kind = RouteKind::shunting;
        const auto set = rig.command(out);
        check(set.outcome == Outcome::done, "Ч5 → за М3 past М8 is set: " + rig.why(set));
        const auto in_throat = [&] { return occupied(rig, "9СП") && !occupied(rig, "11СП"); };
        for (int i = 0; i < 12000 && !in_throat(); ++i) rig.run(1);
        rig.sim->act({K::hold_train, "", true, LampFault::none, {}, "М5"});
        for (int i = 0; i < 3000 && rig.sim->trains().front().speed_mm_s != 0; ++i) rig.run(1);
        rig.run(100); // the release behind it
        check(in_throat() && occupied(rig, "9СП") && !occupied(rig, "1СП"), "М5 stands on 9СП, its tail past М8");
        check(lock_of(rig, "11СП") == RouteInstanceId::none && lock_of(rig, "9СП") == set.instance && lock_of(rig, "1СП") == set.instance &&
                  lock_of(rig, "НП") == set.instance,
              "its route is released behind it and stands under it and before it");
        rig.sim->act({K::reverse_train, "", true, LampFault::none, {}, "М5"});
        rig.sim->act({K::hold_train, "", false, LampFault::none, {}, "М5"});
        rig.run(50);
        check(rig.st().instance(set.instance) != nullptr && lock_of(rig, "1СП") == set.instance, "turned round it still holds its route");
        return set.instance;
    };
    {
        Rig rig(with.line, [] {
            sim::Scenario s;
            s.trains = {{"М5", 3, -1, 0, "Берёзово:5П", 40, 15, {}, false}};
            return s;
        }());
        const auto came = past(rig);
        const auto back = rig.command(rig.route("М8", "3П", RouteKind::shunting));
        check(back.outcome == Outcome::done, "М8 → 3П is set for the way back: " + rig.why(back));
        bool early = false;
        for (int i = 0; i < 6000 && occupied(rig, "9СП"); ++i) {
            rig.run(1);
            early = early || (occupied(rig, "9СП") && lock_of(rig, "1СП") != came);
        }
        check(!early, "nothing is released while the move is still before М8");
        rig.run(3);
        check(rig.st().instance(came) == nullptr && lock_of(rig, "9СП") == RouteInstanceId::none && lock_of(rig, "1СП") == RouteInstanceId::none &&
                  lock_of(rig, "НП") == RouteInstanceId::none,
              "gone by М8, the move lets the rest of Ч5 → за М3 go: 9СП, 1СП and НП");
        check(rig.said("ушёл обратно по светофору М8"), "and the journal says so");
        check(rig.st().instance(back.instance) != nullptr && lock_of(rig, "11СП") == back.instance, "the route it goes by is its own as before");
        const auto next = rig.command(rig.route("М3", "IП", RouteKind::shunting));
        check(next.outcome == Outcome::done, "and the throat is free for another route at once: " + rig.why(next));
    }
    {
        // Cars left standing past the signal (here a false occupancy): the route waits for them.
        Rig rig(with.line, [] {
            sim::Scenario s;
            s.trains = {{"М5", 3, -1, 0, "Берёзово:5П", 40, 15, {}, false}};
            return s;
        }());
        const auto came = past(rig);
        rig.sim->act({K::false_occupancy, "Берёзово:9СП", true});
        const auto back = rig.command(rig.route("М8", "3П", RouteKind::shunting));
        check(back.outcome == Outcome::done, "М8 → 3П is set: " + rig.why(back));
        for (int i = 0; i < 9000 && !(occupied(rig, "3П") && !occupied(rig, "11СП")); ++i) rig.run(1);
        check(occupied(rig, "3П") && !occupied(rig, "11СП"), "М5 is on track 3");
        check(rig.st().instance(came) != nullptr && lock_of(rig, "9СП") == came && lock_of(rig, "1СП") == came,
              "with 9СП occupied the route stays locked");
    }
}

// --- Two moves behind one signal, and the driver's order there (rules 15)

// The testers (2026-12-24, Краснодар-1): an engine sent behind М3 stood right behind the signal (rules 7), a
// second one sent after it stood before it with the signal at its back, on the throat's section, though the
// section behind М3 is 200 m long; and «Проехать 3 ваг. и встать» did not move the first one on. НП here is
// 117 m long, М3 at its joint with 1СП.
void test_room_behind(const std::shared_ptr<const sim::Line>& line) {
    using K = sim::SimAction::Kind;
    const auto unit = [](const char* number, const char* track, const int length_m, const int cars = 0) {
        sim::TrainPlan plan;
        plan.number = number;
        plan.kind = 3;
        plan.dir = -1;
        plan.where = std::string("Берёзово:") + track;
        plan.length_m = length_m;
        plan.speed_kmh = 40;
        plan.cars = cars;
        return plan;
    };
    const auto train = [](const Rig& rig, const char* number) -> const sim::Train* {
        for (const auto& t : rig.sim->trains())
            if (t.number == number) return &t;
        return nullptr;
    };
    const auto head = [&](const Rig& rig, const char* number) {
        const auto* t = train(rig, number);
        return t ? t->head_mm : -1;
    };
    // It stands with all its length on the section.
    const auto stands_on = [&](const Rig& rig, const char* number, const char* name) {
        const auto* t = train(rig, number);
        return t && t->speed_mm_s == 0 && std::all_of(t->edges.begin(), t->edges.end(), [&](std::uint32_t e) { return rig.in().edges[e].section == rig.section(name); });
    };
    const auto word = [](Rig& rig, const K kind, const char* number, const bool on = true) {
        sim::SimAction a;
        a.kind = kind;
        a.number = number;
        a.on = on;
        rig.sim->act(a);
        rig.run(1);
    };
    const auto order = [](Rig& rig, const char* number, const int cars) {
        sim::SimAction a;
        a.kind = K::order_train;
        a.number = number;
        a.cars = cars;
        rig.sim->act(a);
        rig.run(1);
    };
    const auto wait = [](Rig& rig, const int ticks, const auto& done) {
        for (int i = 0; i < ticks; ++i) {
            if (done()) return true;
            rig.run(1);
        }
        return done();
    };
    const auto released = [](const Rig& rig) {
        const auto& s = rig.st().sections[ix(rig.section("1СП"))];
        return s.occupancy == Occupancy::free && s.locked_by == RouteInstanceId::none;
    };
    const auto send = [](Rig& rig, const char* from) {
        SetRoute r;
        r.start = rig.signal(from);
        r.end.signal = rig.signal("М3");
        r.kind = RouteKind::shunting;
        const auto reply = rig.command(r);
        check(reply.outcome == Outcome::done, std::string("the shunting route ") + from + " → за М3 is set: " + rig.why(reply));
    };
    for (const bool dynamics : {false, true}) {
        const std::string how = dynamics ? " (by its own strength)" : "";
        {
            // Nobody after it and no order: right behind М3, and it stays there. A second one sent after it: it
            // runs on by that one's 40 m and 10 m more, and both stand behind М3 with all their length.
            sim::Scenario scenario;
            scenario.dynamics = dynamics;
            scenario.trains = {unit("М5", "5П", 40), unit("М6", "3П", 40)};
            Rig rig(line, scenario);
            rig.run(5);
            send(rig, "Ч5");
            check(wait(rig, 12000, [&] { return stands_on(rig, "М5", "НП") && released(rig); }), "М5 stands behind М3" + how);
            rig.run(300);
            check(stands_on(rig, "М5", "НП") && head(rig, "М5") >= 42500 && head(rig, "М5") <= 43300,
                  "alone it stands right behind the signal: its head " + std::to_string(head(rig, "М5")) + " mm into НП" + how);
            check(!rig.said("проезжает дальше"), "and makes room for nobody" + how);
            send(rig, "Ч3");
            check(wait(rig, 12000, [&] { return stands_on(rig, "М6", "НП") && stands_on(rig, "М5", "НП") && released(rig); }),
                  "М6 sent after it stands behind М3 with all its length, its route released" + how);
            check(rig.said("поезд М5 проезжает дальше, чтобы за ним встал М6"), "the protocol says why М5 has moved" + how);
            check(head(rig, "М5") >= 92400 && head(rig, "М5") <= 93300, "М5 has left М6's length and 10 m: its head " + std::to_string(head(rig, "М5")) + " mm into НП" + how);
            check(head(rig, "М6") >= 42400 && head(rig, "М6") <= 43300, "М6 stands right behind М3: its head " + std::to_string(head(rig, "М6")) + " mm into НП" + how);
            // The second one goes back by М3; the first stays where it is.
            const auto here = head(rig, "М5");
            word(rig, K::reverse_train, "М6");
            const auto back = rig.command(rig.route("М3", "3П", RouteKind::shunting));
            check(back.outcome == Outcome::done, "the shunting route М3 → 3П is set: " + rig.why(back));
            check(wait(rig, 12000, [&] { return stands_on(rig, "М6", "3П"); }), "М6 comes back onto track 3 by М3" + how);
            check(head(rig, "М5") == here && stands_on(rig, "М5", "НП"), "and М5 stays where it stood" + how);
        }
        {
            // Held, the first one makes no room: the second stands before it, the signal behind the first at its
            // nose, its route locked. The order then runs the first one on, and the second comes in.
            sim::Scenario scenario;
            scenario.dynamics = dynamics;
            scenario.trains = {unit("М5", "5П", 40), unit("М6", "3П", 40)};
            Rig rig(line, scenario);
            rig.run(5);
            send(rig, "Ч5");
            check(wait(rig, 12000, [&] { return stands_on(rig, "М5", "НП") && released(rig); }), "М5 stands behind М3" + how);
            word(rig, K::hold_train, "М5");
            rig.run(20); // by its own strength it rolls its last millimetres
            const auto from = head(rig, "М5");
            send(rig, "Ч3");
            check(wait(rig, 12000, [&] { return rig.said("поезд М6 остановился перед поездом М5"); }), "М6 stops before М5, held" + how);
            rig.run(50);
            check(head(rig, "М5") == from && !stands_on(rig, "М6", "НП") && !released(rig), "М5 has not moved, and М6 has no room behind М3: М5 from " + std::to_string(from) + " to " + std::to_string(head(rig, "М5")) + " mm, М6 at " + std::to_string(head(rig, "М6")) + " mm" + how);
            // A locomotive alone has no cars: 14 m each.
            order(rig, "М5", 3);
            check(wait(rig, 1200, [&] { return rig.said("поезд М5 проехал, сколько было сказано, и стоит"); }), "the order runs М5 on past its place behind the signal" + how);
            const auto run = head(rig, "М5") - from;
            const auto* m5 = train(rig, "М5");
            check(m5 && m5->held && m5->order_mm == 0 && run >= 42000 - 300 && run <= 42000, "42 m on, and it stands held (" + std::to_string(run) + " mm)" + how);
            check(wait(rig, 3000, [&] { return stands_on(rig, "М6", "НП") && released(rig); }), "and М6 stands behind М3 too, its route released" + how);
            // Told to run farther than its way lets it: to 15 m before the entry signal's joint, the rest of the
            // order waits; and one given there is answered.
            check(!rig.said("некуда ехать"), "an order it can run is not said to wait" + how);
            order(rig, "М5", 3);
            check(wait(rig, 1200, [&] { return head(rig, "М5") > 100000 && stands_on(rig, "М5", "НП"); }), "the next order runs it on to the end of its way" + how);
            m5 = train(rig, "М5");
            check(m5 && head(rig, "М5") <= 102000 && m5->order_mm > 0, "where it stands inside the station, the rest of the order left: its head " + std::to_string(head(rig, "М5")) + " mm into НП" + how);
            order(rig, "М5", 1);
            check(rig.said("поезду М5 пока некуда ехать: приказ ждёт"), "with nowhere to run its driver says that the order waits" + how);
            rig.run(100);
            check(stands_on(rig, "М5", "НП") && head(rig, "М5") <= 102000, "and it does not run out onto the stretch" + how);
        }
        {
            // An engine with two cars, 16 m each: its own cars are counted.
            sim::Scenario scenario;
            scenario.dynamics = dynamics;
            scenario.trains = {unit("М5", "5П", 52, 2)};
            Rig rig(line, scenario);
            rig.run(5);
            send(rig, "Ч5");
            check(wait(rig, 12000, [&] { return stands_on(rig, "М5", "НП") && released(rig); }), "М5 with two cars stands behind М3" + how);
            const auto from = head(rig, "М5");
            order(rig, "М5", 2);
            check(wait(rig, 1200, [&] { return rig.said("поезд М5 проехал, сколько было сказано, и стоит"); }), "the order runs the engine with its cars on" + how);
            const auto run = head(rig, "М5") - from;
            check(run >= 32000 - 300 && run <= 32000, "two cars of its own on (" + std::to_string(run) + " mm)" + how);
        }
    }
    {
        // No room for both: the first goes as far as the section lets it, 2 m before the entry signal's joint, and
        // the second stands 10 m before it, its tail in the throat.
        sim::Scenario scenario;
        scenario.trains = {unit("М5", "5П", 40), unit("М6", "3П", 100)};
        Rig rig(line, scenario);
        rig.run(5);
        send(rig, "Ч5");
        check(wait(rig, 12000, [&] { return stands_on(rig, "М5", "НП") && released(rig); }), "М5 stands behind М3");
        send(rig, "Ч3");
        check(wait(rig, 12000, [&] { return rig.said("поезд М6 остановился перед поездом М5"); }), "a long М6 stops before М5");
        rig.run(600);
        const auto* m5 = train(rig, "М5");
        const auto to_joint = m5 ? rig.in().edges[m5->edges.front()].length_mm - m5->head_mm : 0;
        check(stands_on(rig, "М5", "НП") && to_joint >= 2000 && to_joint < 2500, "М5 has run on to 2 m before the joint (" + std::to_string(to_joint) + " mm)");
        check(!stands_on(rig, "М6", "НП") && !released(rig), "and М6, longer than what is left, stands with its tail in the throat");
    }
}

// --- A timetable's stop: on the receiving track, never in the throat

// --- «Выезд за входной»: a shunting move out past an entry signal

void test_beyond_entry(const std::shared_ptr<const sim::Line>& line) {
    // The line as it is: М3 stands before Н, a shunting route leads behind it; the way on to Н is kept as well,
    // for a move that goes out past the entry signal. The table and its hash are what they were.
    {
        Rig rig(line);
        rig.run(2);
        const auto& in = rig.in();
        const auto* way = in.beyond_route(rig.signal("Ч5"), rig.signal("Н"));
        const auto* behind = in.find_route(rig.signal("Ч5"), rig.signal("М3"), SectionId::none, RouteKind::shunting);
        check(way != nullptr && behind != nullptr && way->path == behind->path, "with М3 before Н the way out past Н is the way of the route behind М3");
        for (std::size_t i = 0; i < in.routes.size(); ++i)
            check(in.routes[i].beyond_entry == (i >= in.table_routes()), "the ways out stand after the table");
        const auto reply = rig.command(ShuntBeyond{rig.signal("Ч5"), rig.signal("ЧД")});
        check(reply.outcome == Outcome::refused && !reply.reasons.empty() && reply.reasons.front().code == ReasonCode::no_path,
              "where no way leads the command is refused: " + rig.why(reply));
    }
    // The same line with М3 taken out: no shunting route leads to НП, the way out past Н is the command's.
    auto files = *line->files;
    for (auto& [name, text] : files.texts) {
        if (name != "berezovo.layout.json5") continue;
        const auto at = text.find("{name: \"М3\"");
        const auto end = at == std::string::npos ? at : text.find('\n', at);
        if (end != std::string::npos) text.erase(at, end - at);
    }
    const auto bare = sim::load_line(std::move(files));
    check(bare.ok(), "the line without М3 is built: " + bare.error);
    if (!bare.ok()) return;
    const auto with_m5 = [](const int dir = -1) {
        sim::Scenario scenario;
        scenario.trains = {{"М5", 3, static_cast<std::int8_t>(dir), 0, "Берёзово:5П", 40, 40, {}, false}};
        return scenario;
    };
    const auto m5 = [](const Rig& rig) -> const sim::Train* {
        for (const auto& t : rig.sim->trains())
            if (t.number == "М5") return &t;
        return nullptr;
    };
    const auto head = [](const Rig& rig, const sim::Train& t) -> const Section& { return rig.in().at(rig.in().edges[t.edges.front()].section); };
    const auto run_to_stand = [&](Rig& rig, const int limit = 20000) {
        bool moved = false;
        for (int i = 0; i < limit; ++i) {
            rig.run(1);
            const auto* t = m5(rig);
            if (!t) return false;
            moved = moved || t->speed_mm_s > 0;
            if (moved && t->speed_mm_s == 0) return true;
        }
        return false;
    };
    const auto has = [](const Reply& reply, ReasonCode code) {
        return std::any_of(reply.reasons.begin(), reply.reasons.end(), [&](const Reason& r) { return r.code == code; });
    };
    {
        Rig rig(bare.line, with_m5());
        rig.run(5);
        const auto& in = rig.in();
        const auto start = rig.signal("Ч5"), entry = rig.signal("Н");
        const auto* way = in.beyond_route(start, entry);
        check(way != nullptr, "without М3 the table keeps the way Ч5 → за Н");
        if (!way) return;
        const auto way_id = static_cast<RouteId>(way - in.routes.data());
        check(ix(way_id) >= in.table_routes() && in.route(way->key) == way_id, "it stands after the table and has its key: " + way->key);
        check(way->destination == rig.section("НП") && way->kind == RouteKind::shunting, "it leads to НП, as a shunting move");
        bool listed = false;
        for (const auto id : in.routes_from(start)) listed = listed || in.at(id).beyond_entry;
        for (const auto id : in.at(in.station("Берёзово")).routes) listed = listed || in.at(id).beyond_entry;
        check(!listed, "and is no route of the signal or of the station: a route's command cannot set it");
        const auto plain = rig.command(rig.route("Ч5", "НП", RouteKind::shunting));
        check(plain.outcome == Outcome::refused && has(plain, ReasonCode::no_path), "the shunting route Ч5 → НП is still refused: " + rig.why(plain));

        const auto past = in.at(entry).behind;
        check(past != SectionId::none && in.at(past).stretch != StretchId::none, "past Н a stretch's track begins");
        const auto stretch = in.at(past).stretch;
        const auto track = in.at(past).stretch_track;
        const auto departures = [&](const Rig& r) {
            int n = 0;
            for (const auto& inst : r.st().routes) {
                const auto& o = r.in().at(inst.route);
                if (inst.phase != Phase::waiting && inst.phase != Phase::cancelling && o.cls == RouteClass::departure && o.stretch == stretch && o.stretch_track == track) ++n;
            }
            return n;
        };
        rig.run(100);
        const int before = departures(rig);

        // The two steps of a responsible command.
        const ShuntBeyond out{start, entry};
        auto first = rig.command(out);
        check(first.outcome == Outcome::needs_confirmation && first.confirm_token != 0 && has(first, ReasonCode::will_take_staff),
              "the first step says what will happen and asks for a confirmation: " + rig.why(first));
        auto second = rig.command(out, "", first.confirm_token);
        check(second.outcome == Outcome::refused && has(second, ReasonCode::needs_reason), "it needs its reason");
        first = rig.command(out);
        second = rig.command(out, "состав не помещается до входного", first.confirm_token);
        check(second.outcome == Outcome::done && second.instance != RouteInstanceId::none, "the second step permits it (no DNC, nobody at Сосновка: the server consents): " + rig.why(second));
        check(rig.said("Ключ-жезл") && rig.said("изъят") && rig.said("никого нет"), "the journal has the key-staff withdrawn and the server's consents");
        const auto id = second.instance;
        check(rig.st().responsible_count(in.station("Берёзово")) == 1, "the counter of responsible commands is 1");
        check(rig.st().instance(id) && rig.st().instance(id)->permitted_at != 0, "the permission keeps its time");
        bool white = false;
        for (int i = 0; i < 200 && !white; ++i) {
            rig.run(1);
            white = rig.shown("Ч5") == Aspect::white;
        }
        check(white, "Ч5 shows lunar white");
        check(departures(rig) == 0, "no departure onto that track of the stretch stands any more");
        const auto again = rig.command(out);
        check(again.outcome == Outcome::refused && has(again, ReasonCode::beyond_permitted), "a second one past the same signal is refused: " + rig.why(again));
        const auto turn = rig.command(ChangeDirection{stretch, track});
        check(turn.outcome == Outcome::refused && has(turn, ReasonCode::beyond_permitted), "the track's direction is not changed meanwhile: " + rig.why(turn));

        // The move goes out; its way is released behind it; the permission stands.
        check(run_to_stand(rig), "М5 runs out and stands");
        const auto* t = m5(rig);
        if (!t) return;
        check(head(rig, *t).stretch == stretch, "it stands past Н, on the stretch's track: on " + head(rig, *t).name);
        const auto* inst = rig.st().instance(id);
        check(inst && inst->phase == Phase::beyond, "the permission stands once the move is out");
        bool locked = false;
        for (const auto sec : way->sections) locked = locked || rig.st().sections[ix(sec)].locked_by != RouteInstanceId::none;
        check(!locked && rig.st().from_signal(in, start) == nullptr, "its way is released, Ч5 is free for another route");
        check(rig.shown("Ч5") != Aspect::white, "and Ч5 is closed");
        rig.run(300);
        check(departures(rig) == 0, "while it stands the automation sets no departure onto that track");
        // A train of the neighbour is not let onto that track.
        for (const auto& o : in.routes) {
            if (o.cls != RouteClass::departure || o.stretch != stretch || o.stretch_track != track || o.dir == way->dir) continue;
            SetRoute dep;
            dep.start = o.start;
            dep.end.section = o.beyond;
            dep.queue_if_waiting = false;
            const Actor server{0, 0, Role::server};
            const auto reply = rig.command(dep, {}, 0, &server);
            check(reply.outcome == Outcome::refused && has(reply, ReasonCode::beyond_permitted), "a departure " + o.key + " is refused: " + rig.why(reply));
            break;
        }
        auto cancel = rig.command(CancelRoute{id});
        check(cancel.outcome == Outcome::refused && has(cancel, ReasonCode::beyond_not_back), "it is not given back while the move is out: " + rig.why(cancel));

        // Back by a reception from Н, as a train; then the permission is given back.
        rig.sim->act({sim::SimAction::Kind::reverse_train, "", true, LampFault::none, {}, "М5"});
        rig.sim->act({sim::SimAction::Kind::shunting_train, "", false, LampFault::none, {}, "М5"});
        rig.run(5);
        const auto back = rig.command(rig.route("Н", "5П"));
        check(back.outcome == Outcome::done, "the reception Н → 5П is set for it: " + rig.why(back));
        check(run_to_stand(rig) && m5(rig) && head(rig, *m5(rig)).name == "5П", "and it comes back onto track 5");
        rig.run(50);
        cancel = rig.command(CancelRoute{id});
        check(cancel.outcome == Outcome::done, "the permission is given back: " + rig.why(cancel));
        check(rig.st().instance(id) == nullptr && rig.said("окончены") && rig.said("вставлен"), "it is gone, the key-staff is back, and the journal has it");
        rig.run(600);
        check(departures(rig) == before, "and the track is the trains' again (" + std::to_string(departures(rig)) + " of " + std::to_string(before) + " departures)");
        // What the world keeps is read back the same.
        State copy;
        const auto parsed = openrts::core::json5::parse(canonical_text(state_value(rig.st(), in)));
        check(parsed.ok() && state_from(*parsed.value, in, copy).empty() && copy == rig.st(), "the state after it is read back the same");
    }
    {
        // With a ДНЦ on the line the permission waits for his consent.
        Rig rig(bare.line, with_m5());
        rig.run(5);
        sim::SimAction seat;
        seat.kind = sim::SimAction::Kind::dnc;
        seat.object = "player";
        rig.sim->act(seat);
        rig.run(2);
        const ShuntBeyond out{rig.signal("Ч5"), rig.signal("Н")};
        const auto first = rig.command(out);
        const auto asked = rig.command(out, "манёвры", first.confirm_token);
        check(asked.outcome == Outcome::queued && has(asked, ReasonCode::beyond_consent), "with a DNC it waits for his consent: " + rig.why(asked));
        const auto id = asked.instance;
        rig.run(100);
        check(rig.shown("Ч5") != Aspect::white && rig.st().instance(id) && rig.st().instance(id)->consent_wanted, "and nothing is locked until he gives it");
        check(rig.st().sections[ix(rig.section("11СП"))].locked_by == RouteInstanceId::none, "the throat is free meanwhile");
        const auto own = rig.command(ConsentBeyond{id, true});
        check(own.outcome == Outcome::refused, "the DSP cannot consent to his own request");
        // The world's snapshot keeps the waiting request.
        {
            State copy;
            const auto parsed = openrts::core::json5::parse(canonical_text(state_value(rig.st(), rig.in())));
            check(parsed.ok() && state_from(*parsed.value, rig.in(), copy).empty() && copy == rig.st(), "a waiting request is read back the same");
        }
        const Actor dnc{sim::player_user, 1, Role::dnc};
        const auto yes = rig.command(ConsentBeyond{id, true}, {}, 0, &dnc);
        check(yes.outcome == Outcome::done, "the DNC consents: " + rig.why(yes));
        bool white = false;
        for (int i = 0; i < 200 && !white; ++i) {
            rig.run(1);
            white = rig.shown("Ч5") == Aspect::white;
        }
        check(white, "and Ч5 shows lunar white");
        // Cancelled before the move went: an ordinary cancel of a route.
        const auto cancel = rig.command(CancelRoute{id});
        check(cancel.outcome == Outcome::done, "it is cancelled before the move went: " + rig.why(cancel));
        rig.run(700);
        check(rig.st().instance(id) == nullptr && rig.shown("Ч5") != Aspect::white, "and is gone after the delay");
        // Asked again and refused by the ДНЦ.
        const auto f2 = rig.command(out);
        const auto a2 = rig.command(out, "манёвры", f2.confirm_token);
        const auto no = rig.command(ConsentBeyond{a2.instance, false}, {}, 0, &dnc);
        check(a2.outcome == Outcome::queued && no.outcome == Outcome::done && rig.st().instance(a2.instance) == nullptr, "a refusal of the DNC takes the request away");
    }
    {
        // By the right track of a double-track stretch (out past ЧД, onto the track that runs from Берёзово to Липовая): the
        // ДСП's word, an ordinary command; it is over by itself when the move is back.
        Rig rig(bare.line, with_m5(+1));
        rig.run(5);
        const auto& in = rig.in();
        const auto start = rig.signal("Н5"), entry = rig.signal("ЧД");
        const auto* way = in.beyond_route(start, entry);
        check(way != nullptr, "a way leads from Н5 out past ЧД");
        if (!way) return;
        check(beyond_kind(in, rig.st(), entry) == BeyondKind::verbal && beyond_kind(in, rig.st(), rig.signal("Н")) == BeyondKind::staff,
              "past ЧД the right track: a word; past Н the wrong one with a two-way block: the key-staff");
        check(beyond_neighbour(in, entry) == in.station("Липовая"), "the stretch leads to Липовая");
        const ShuntBeyond out{start, entry};
        check(!responsible(out, in, rig.st()) && responsible(ShuntBeyond{rig.signal("Ч5"), rig.signal("Н")}, in, rig.st()),
              "the word is no responsible command, the key-staff is one");
        const auto reply = rig.command(out);
        check(reply.outcome == Outcome::done && reply.instance != RouteInstanceId::none, "one step, no reason: " + rig.why(reply));
        check(rig.st().responsible_count(in.station("Берёзово")) == 0 && rig.said("устное разрешение ДСП"),
              "no responsible command is counted; the journal has the DSP's word");
        check(rig.said("никого нет") && !rig.said("люч-жезл"), "nobody at Липовая, no DNC: the server's consents are in the journal; no key-staff");
        const auto id = reply.instance;
        const auto past = in.at(entry).behind;
        const Actor server{0, 0, Role::server};
        const auto turn = rig.command(ChangeDirection{in.at(past).stretch, in.at(past).stretch_track}, {}, 0, &server);
        check(turn.outcome == Outcome::refused && has(turn, ReasonCode::beyond_permitted), "the track's direction is not changed meanwhile: " + rig.why(turn));
        check(run_to_stand(rig), "М5 runs out and stands");
        check(rig.st().instance(id) && rig.st().instance(id)->phase == Phase::beyond, "the permission stands while the move is out");
        rig.sim->act({sim::SimAction::Kind::reverse_train, "", true, LampFault::none, {}, "М5"});
        rig.sim->act({sim::SimAction::Kind::shunting_train, "", false, LampFault::none, {}, "М5"});
        rig.run(5);
        const auto back = rig.command(rig.route("ЧД", "5П"));
        check(back.outcome == Outcome::done, "the reception ЧД → 5П is set for it: " + rig.why(back));
        check(run_to_stand(rig) && m5(rig) && head(rig, *m5(rig)).name == "5П", "and it comes back onto track 5");
        rig.run(50);
        check(rig.st().instance(id) == nullptr && rig.said("вернулся"), "back inside, the permission is over by itself");
        // The track turned round, it is the right one no more: the key-staff.
        State turned = rig.st();
        auto& way_now = turned.stretches[ix(in.at(past).stretch)][in.at(past).stretch_track].dir;
        way_now = static_cast<std::int8_t>(-way_now);
        check(beyond_kind(in, turned, entry) == BeyondKind::staff, "turned toward Берёзово, that track is let out onto with the key-staff");
        // A single track: the key-staff whatever the direction.
        Infrastructure single = in;
        single.stretches[ix(in.at(past).stretch)].tracks.resize(1);
        State fresh = rig.st();
        fresh.stretches[ix(in.at(past).stretch)].resize(1);
        fresh.stretches[ix(in.at(past).stretch)][0].dir = static_cast<std::int8_t>(-in.at(entry).dir);
        const auto only = in.at(past).stretch_track == 0 ? entry : rig.signal("Ч");
        check(beyond_kind(single, fresh, only) == BeyondKind::staff, "on a single-track stretch a move goes out with the key-staff");
    }
    {
        // The consent of the ДСП of the station the stretch leads to.
        auto scenario = with_m5();
        scenario.controls = {{"Берёзово", Control::dsp, sim::player_user}, {"Липовая", Control::dsp, 77}, {"Сосновка", Control::dsp, 78}};
        Rig rig(bare.line, scenario);
        rig.run(5);
        const auto& in = rig.in();
        const ShuntBeyond out{rig.signal("Н5"), rig.signal("ЧД")};
        const auto asked = rig.command(out);
        check(asked.outcome == Outcome::queued && has(asked, ReasonCode::beyond_consent) && rig.st().instance(asked.instance) &&
                  rig.st().instance(asked.instance)->consent_missing == 2,
              "with a DSP at Липовая it waits for his consent: " + rig.why(asked));
        check(rig.shown("Н5") != Aspect::white, "and nothing is locked until he gives it");
        const auto own = rig.command(ConsentBeyond{asked.instance, true});
        check(own.outcome == Outcome::refused, "the DSP who asks cannot give it himself");
        const Actor neighbour{77, 1, Role::dsp};
        const auto yes = rig.command(ConsentBeyond{asked.instance, true}, {}, 0, &neighbour);
        check(yes.outcome == Outcome::done && rig.said("ДСП станции Липовая согласен"), "the DSP of Липовая consents: " + rig.why(yes));
        bool white = false;
        for (int i = 0; i < 200 && !white; ++i) {
            rig.run(1);
            white = rig.shown("Н5") == Aspect::white;
        }
        check(white, "and Н5 shows lunar white");
        // Both consents with a ДНЦ on the line; a refusal of the neighbour takes the request away.
        sim::SimAction seat;
        seat.kind = sim::SimAction::Kind::dnc;
        seat.object = "player";
        rig.sim->act(seat);
        rig.run(2);
        const ShuntBeyond other{rig.signal("Ч5"), rig.signal("Н")};
        const auto f = rig.command(other);
        const auto both = rig.command(other, "манёвры", f.confirm_token);
        check(both.outcome == Outcome::queued && rig.st().instance(both.instance) && rig.st().instance(both.instance)->consent_missing == 3,
              "with a DNC and a DSP at Сосновка it waits for both: " + rig.why(both));
        const Actor dnc{sim::player_user, 1, Role::dnc};
        const auto first = rig.command(ConsentBeyond{both.instance, true}, {}, 0, &dnc);
        check(first.outcome == Outcome::done && rig.st().instance(both.instance) && rig.st().instance(both.instance)->consent_missing == 2,
              "the DNC's consent given, the neighbour's is still waited for");
        const Actor west{78, 1, Role::dsp};
        const auto no = rig.command(ConsentBeyond{both.instance, false}, {}, 0, &west);
        check(no.outcome == Outcome::done && rig.st().instance(both.instance) == nullptr, "the neighbour's refusal takes the request away");
    }
    {
        // A one-way automatic block (the line's file says so of the stretch): by the wrong track it is the telephone
        // and a ДУ-50 form, not done yet; by the right one the word, as ever.
        auto one_way = *bare.line->files;
        for (auto& [name, text] : one_way.texts) {
            const std::string was = "{name: \"Сосновка — Берёзово\", a: \"Сосновка\", b: \"Берёзово\", middle: 1,";
            if (const auto at = text.find(was); at != std::string::npos)
                text.replace(at, was.size(), "{name: \"Сосновка — Берёзово\", a: \"Сосновка\", b: \"Берёзово\", middle: 1, one_way: true,");
        }
        const auto loaded = sim::load_line(std::move(one_way));
        check(loaded.ok(), "the line with a one-way block is built: " + loaded.error);
        if (!loaded.ok()) return;
        check(loaded.line->infra->hash != bare.line->infra->hash, "a one-way block is another line by its hash");
        Rig rig(loaded.line, with_m5());
        rig.run(5);
        const auto& in = rig.in();
        check(beyond_kind(in, rig.st(), rig.signal("Н")) == BeyondKind::phone && beyond_kind(in, rig.st(), rig.signal("НД")) == BeyondKind::verbal,
              "past Н the wrong track with a one-way block: the telephone; past НД the right one: a word");
        const auto phone = rig.command(ShuntBeyond{rig.signal("Ч5"), rig.signal("Н")});
        check(phone.outcome == Outcome::refused && has(phone, ReasonCode::beyond_phone) && rig.why(phone).find("ДУ-50") != std::string::npos,
              "it is refused with the reason in words: " + rig.why(phone));
        const auto past = in.at(rig.signal("Н")).behind;
        const Actor server{0, 0, Role::server};
        const auto turn = rig.command(ChangeDirection{in.at(past).stretch, in.at(past).stretch_track}, {}, 0, &server);
        check(turn.outcome == Outcome::refused && has(turn, ReasonCode::stretch_one_way), "a one-way block's direction is not changed: " + rig.why(turn));
        // (no way leads from track 5 to НД on this station; the right track's word is checked at the other throat above)
        // The consoles of a real line read the flag from the infrastructure's text.
        State copy;
        const auto parsed = openrts::core::json5::parse(canonical_text(state_value(rig.st(), in)));
        check(parsed.ok() && state_from(*parsed.value, in, copy).empty() && copy == rig.st(), "the state with a word's permission is read back the same");
    }
    {
        // The command's canonical form.
        Rig rig(bare.line);
        Command c;
        c.id = 7;
        c.actor = rig.dsp;
        c.body = ShuntBeyond{rig.signal("Ч5"), rig.signal("Н")};
        c.reason = "проверка";
        Command back;
        check(command_from(command_value(c, rig.in()), rig.in(), back).empty() && std::holds_alternative<ShuntBeyond>(back.body) &&
                  std::get<ShuntBeyond>(back.body).start == rig.signal("Ч5") && std::get<ShuntBeyond>(back.body).entry == rig.signal("Н"),
              "the command is written and read back");
    }
}

// The line's own timetable under the automation: a passenger and a suburban train each way.
// The section behind an entry signal is a track by its kind as well; a train once stood there
// for its passengers and then ran past the platform.
void test_timetable_stops(const std::shared_ptr<const sim::Line>& line) {
    sim::Scenario scenario = line->scenario;
    scenario.controls = {{"Берёзово", Control::nobody, 0}};
    Rig rig(line, scenario);
    const auto& in = rig.in();
    std::map<std::string, std::set<std::string>> stood; // a train's number: the stations it stood at for its timetable
    std::map<std::string, std::size_t> wanted;
    for (const auto& plan : scenario.trains)
        if (!plan.stops.empty()) wanted[plan.number] = plan.stops.size();
    check(wanted.count("301") && wanted.count("6301") && wanted.count("302") && wanted.count("6302"),
          "the line's timetable has the passenger 301, 302 and the suburban 6301, 6302 with stops");
    int wrong = 0;
    std::string where_wrong;
    for (int i = 0; i < 30000; ++i) {
        rig.run(1);
        for (const auto& t : rig.sim->trains()) {
            if (!t.dwelling || t.edges.empty()) continue;
            const auto& section = in.at(in.edges[t.edges.front()].section);
            // Odd trains are received on I, even ones on II: the tracks with the platforms.
            const bool right = section.station != StationId::none && section.track == (t.dir > 0 ? "I" : "II");
            if (right) {
                stood[t.number].insert(in.at(section.station).name);
            } else if (wrong++ == 0) {
                where_wrong = t.number + " stands for its timetable in " + section.key;
            }
        }
        if (i > 3000 && stood["6302"].size() == 4 && stood["6301"].size() == 4 && stood["301"].size() == 1 && stood["302"].size() == 1) {
            bool still = false; // a stop is being made yet
            for (const auto& t : rig.sim->trains()) still = still || t.dwelling;
            if (!still) break;
        }
    }
    check(wrong == 0, "a timetable's stop is made on a receiving track only: " + where_wrong);
    check(stood["301"] == std::set<std::string>{"Берёзово"}, "301 stood at Берёзово on track I");
    check(stood["302"] == std::set<std::string>{"Берёзово"}, "302 stood at Берёзово on track II");
    check(stood["6301"].size() == 4, "6301 stood at all four stations on track I, at " + std::to_string(stood["6301"].size()));
    check(stood["6302"].size() == 4, "6302 stood at all four stations on track II, at " + std::to_string(stood["6302"].size()));
    // And the train graph has each of these stops as an arrival on that track.
    int arrivals = 0;
    for (const auto& g : rig.graph)
        if (g.kind == GraphEvent::Kind::arrived && g.number == "6301" && g.track == "I") ++arrivals;
    check(arrivals >= 4, "the graph has 6301's four arrivals on track I, got " + std::to_string(arrivals));
}

void test_versions(const std::shared_ptr<const sim::Line>& line) {
    Rig rig(line);
    rig.run(3);
    (void)rig.command(rig.route("Н", "IП"));
    rig.run(50);
    const auto file = sim::write_recording(sim::make_recording(*rig.sim, "versions"), *rig.sim);
    const auto with_format = [&](const std::string& number) {
        std::string text = file;
        const std::string now_format = "format: " + std::to_string(format_version);
        const auto at = text.find(now_format);
        check(at != std::string::npos, "the file says its format");
        if (at != std::string::npos) text.replace(at, now_format.size(), "format: " + number);
        return text;
    };
    // Format 1 (the builds before the cars): the same file, read with a note.
    {
        const auto old = sim::read_recording(with_format("1"), *line);
        check(old.ok() && !old.notes.empty(), "a recording of format 1 reads with a note: " + old.error);
        if (old.ok()) {
            const auto played = sim::replay(*old.recording, line);
            check(played.ok() && played.matches, "and plays to its hash");
        }
    }
    auto read = sim::read_recording(with_format("99"), *line);
    check(!read.ok() && read.error.find("99") != std::string::npos, "a newer format is refused in words: " + read.error);
    read = sim::read_recording(with_format("0"), *line);
    check(!read.ok() && !read.error.empty(), "an older format with no migration is refused in words: " + read.error);
    read = sim::read_recording("{ nonsense", *line);
    check(!read.ok() && !read.error.empty(), "a broken file is refused in words: " + read.error);
    read = sim::read_recording("{format: 1, rules: 1}", *line);
    check(!read.ok() && !read.error.empty(), "a file of another line is refused in words: " + read.error);
    // An explicit migration brings an old file up.
    auto parsed = openrts::core::json5::parse(with_format("0"));
    check(parsed.ok(), "the file parses");
    if (parsed.ok()) {
        std::vector<sim::Migration> table;
        table.push_back({0, [](openrts::core::json5::Value& root) {
                             for (auto& [key, value] : root.members)
                                 if (key == "title") value.string += " (migrated)";
                             return std::string();
                         }});
        std::vector<std::string> notes;
        auto root = *parsed.value;
        const auto error = sim::migrate(root, 1, table, &notes);
        check(error.empty() && notes.size() == 1, "a migration from format 0 runs: " + error);
        check(canon::integer(root.find("format")) == 1 && canon::string(root.find("title")) == "versions (migrated)", "and sets the format");
        table[0].apply = [](openrts::core::json5::Value&) { return std::string("no way"); };
        root = *parsed.value;
        check(!sim::migrate(root, 1, table).empty(), "a migration that cannot is a line, not a crash");
    }
    // Older rules: read, with a note.
    std::string old_rules = file;
    const std::string now_rules = "rules: " + std::to_string(rules_version);
    const auto at = old_rules.find(now_rules);
    check(at != std::string::npos, "the recording names today's rules");
    if (at != std::string::npos) old_rules.replace(at, now_rules.size(), "rules: " + std::to_string(rules_version - 1));
    read = sim::read_recording(old_rules, *line);
    check(read.ok() && !read.notes.empty(), "a recording of older rules reads with a note");
    // A recording plays to its hash, twice.
    read = sim::read_recording(file, *line);
    check(read.ok(), "the recording reads: " + read.error);
    if (read.ok()) {
        const auto one = sim::replay(*read.recording, line), two = sim::replay(*read.recording, line);
        check(one.ok() && one.matches && two.hash == one.hash, "and plays to its hash every time");
        check(sim::write_recording(sim::make_recording(*one.sim, "versions"), *one.sim) == file, "the played session saves the same file");
    }
}

// The dispatchers among the testers (2026-12-19), from the ПТЭ and the ИДП: for a train's reception route the
// switches must stand as the route wants and have their control, and the receiving track with every section
// of the route must be free. A route that does not meet it is not locked and its signal is not opened; onto
// an occupied track a train is received by the invitation alone. A console's route is refused under both
// sets of rules (rules 11); the server's own is kept in the queue with nothing locked and nothing thrown.
void test_reception_rule(const std::shared_ptr<const sim::Line>& line) {
    const Actor server{0, 0, Role::server};
    const auto untouched = [](const Rig& rig, const std::string& what) {
        for (const char* name : {"НП", "1СП", "9СП", "11СП", "3П"})
            check(rig.st().sections[ix(rig.section(name))].locked_by == RouteInstanceId::none, what + ": section " + name + " is not locked");
        for (const char* number : {"1", "9", "11"}) {
            const auto& w = rig.st().switches[ix(rig.sw(number))];
            check(w.locked_by == RouteInstanceId::none && !w.minus && w.position == Position::plus, what + ": switch " + number + " is neither locked nor thrown");
        }
        check(rig.shown("Н") == Aspect::red, what + ": Н is closed");
    };
    for (const char* busy : {"3П", "11СП", "НП"}) {
        const std::string name = busy;
        // The server's own route waits in the queue, nothing of it locked or thrown, the signal closed.
        Rig rig(line);
        rig.run(2);
        rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:" + name, true});
        rig.run(2);
        // «Игровые», from the console: refused as under the «Профессиональные» rules, nothing touched.
        const auto by_hand = rig.command(rig.route("Н", "3П"));
        check(by_hand.outcome == Outcome::refused && by_hand.instance == RouteInstanceId::none && !by_hand.reasons.empty() &&
                  by_hand.reasons[0].code == ReasonCode::section_occupied,
              "«Игровые»: Н → 3П from the console with " + name + " occupied is refused: " + rig.why(by_hand));
        rig.run(20);
        check(rig.st().from_signal(rig.in(), rig.signal("Н")) == nullptr &&
                  std::none_of(rig.st().routes.begin(), rig.st().routes.end(), [](const RouteInstance& r) { return r.phase == Phase::waiting; }),
              "no route is left of it, in the queue either");
        untouched(rig, "refused under the «Игровые» rules with " + name + " occupied");
        const auto asked = rig.command(rig.route("Н", "3П"), {}, 0, &server);
        check(asked.outcome == Outcome::queued && !asked.reasons.empty() && asked.reasons[0].code == ReasonCode::section_occupied,
              "the server's Н → 3П with " + name + " occupied waits in the queue: " + rig.why(asked));
        rig.run(300);
        const auto* waiting = rig.st().instance(asked.instance);
        check(waiting && waiting->phase == Phase::waiting && !waiting->signal_open, "it stays in the queue while " + name + " is occupied");
        untouched(rig, "in the queue with " + name + " occupied");
        // Free again: the route is locked, the switches go, the signal opens when they have their control.
        rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:" + name, false});
        rig.run(2);
        check(rig.st().sections[ix(rig.section("9СП"))].locked_by == asked.instance && rig.shown("Н") == Aspect::red,
              "with " + name + " free the route is locked, the signal still closed while the switches go");
        rig.run(80);
        check(rig.shown("Н") != Aspect::red && rig.st().switches[ix(rig.sw("9"))].position == Position::minus, "and Н opens once switch 9 stands in the minus with its control");
        // «Профессиональные»: refused, nothing touched.
        sim::Scenario pro;
        pro.professional = true;
        Rig strict(line, pro);
        strict.run(2);
        strict.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:" + name, true});
        strict.run(2);
        const auto refused = strict.command(strict.route("Н", "3П"));
        check(refused.outcome == Outcome::refused && refused.instance == RouteInstanceId::none && !refused.reasons.empty() &&
                  refused.reasons[0].code == ReasonCode::section_occupied,
              "«Профессиональные»: Н → 3П with " + name + " occupied is refused: " + strict.why(refused));
        strict.run(100);
        check(strict.st().from_signal(strict.in(), strict.signal("Н")) == nullptr, "no route is left of it");
        untouched(strict, "refused with " + name + " occupied");
        if (name != "3П") continue;
        // Onto the occupied track: by the invitation alone.
        Invitation ask;
        ask.signal = strict.signal("Н");
        ask.end.section = strict.section("3П");
        const auto first = strict.command(ask);
        check(first.outcome == Outcome::needs_confirmation, "the invitation onto the occupied track asks for a confirmation: " + strict.why(first));
        const auto given = strict.command(ask, "приём на занятый путь", first.confirm_token);
        check(given.outcome == Outcome::done, "and is given: " + strict.why(given));
        strict.run(80);
        check(strict.st().sections[ix(strict.section("9СП"))].locked_by == given.instance && strict.shown("Н") == Aspect::red,
              "its route is locked, the signal's own lights stay closed");
    }
    for (const bool professional : {false, true}) {
        // A switch of the route with no control: refused under either rules, with no queue.
        sim::Scenario scenario;
        scenario.professional = professional;
        Rig rig(line, scenario);
        rig.run(2);
        rig.sim->act({sim::SimAction::Kind::switch_control, "Берёзово:9", true});
        rig.run(2);
        const auto refused = rig.command(rig.route("Н", "3П"));
        check(refused.outcome == Outcome::refused && !refused.reasons.empty() && refused.reasons[0].code == ReasonCode::switch_no_control,
              "a switch with no control refuses the reception: " + rig.why(refused));
        check(rig.st().from_signal(rig.in(), rig.signal("Н")) == nullptr && rig.st().sections[ix(rig.section("1СП"))].locked_by == RouteInstanceId::none &&
                  rig.shown("Н") == Aspect::red,
              "nothing is locked, Н is closed");
        // The control comes back: the route is set; lost again under the open signal: the signal closes.
        rig.sim->act({sim::SimAction::Kind::switch_control, "Берёзово:9", false});
        rig.run(2);
        const auto set = rig.command(rig.route("Н", "3П"));
        check(set.outcome == Outcome::done, "with the control back the route is set: " + rig.why(set));
        rig.run(80);
        check(rig.shown("Н") != Aspect::red, "Н is open");
        rig.sim->act({sim::SimAction::Kind::switch_control, "Берёзово:9", true});
        rig.run(3);
        check(rig.shown("Н") == Aspect::red, "switch 9 loses its control: Н closes");
        // The receiving track occupied under the open signal: the signal closes too.
        Rig other(line, scenario);
        other.run(2);
        (void)other.command(other.route("Н", "3П"));
        other.run(80);
        check(other.shown("Н") != Aspect::red, "Н is open onto the free track 3");
        other.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:3П", true});
        other.run(3);
        check(other.shown("Н") == Aspect::red, "track 3 becomes occupied: Н closes");
    }
    {
        // A departure: its sections in the station free the same way.
        sim::Scenario pro;
        pro.professional = true;
        Rig rig(line, pro);
        rig.run(2);
        rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:10СП", true});
        rig.run(2);
        const auto refused = rig.command(rig.route("Н3", "Пр-I-1"));
        check(refused.outcome == Outcome::refused && !refused.reasons.empty() && refused.reasons[0].code == ReasonCode::section_occupied,
              "a departure Н3 over the occupied 10СП is refused: " + rig.why(refused));
    }
    for (const bool professional : {false, true}) {
        // The first block section past the exit signal occupied: the departure is not locked at all (rules
        // 10; the dispatchers among the testers: «не должен замыкаться»). Before, it was locked and its
        // signal waited closed. From a console it is refused under both sets of rules; the server's own
        // waits under both.
        sim::Scenario scenario;
        scenario.professional = professional;
        Rig rig(line, scenario);
        rig.run(2);
        rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:Пр-I-1", true});
        rig.run(2);
        const std::string rules = professional ? "«Профессиональные»" : "«Игровые»";
        const auto refused = rig.command(rig.route("Н3", "Пр-I-1"));
        const auto untouched = [&](const std::string& what) {
            for (const char* name : {"12СП", "10СП", "2СП", "ЧДП"})
                check(rig.st().sections[ix(rig.section(name))].locked_by == RouteInstanceId::none, what + ": section " + name + " is not locked");
            const auto& w = rig.st().switches[ix(rig.sw("12"))];
            check(w.locked_by == RouteInstanceId::none && !w.minus, what + ": switch 12 is neither locked nor thrown");
            check(rig.shown("Н3") == Aspect::red, what + ": Н3 is closed");
        };
        check(refused.outcome == Outcome::refused && refused.instance == RouteInstanceId::none && !refused.reasons.empty() &&
                  refused.reasons[0].code == ReasonCode::block_occupied,
              rules + ": a console's departure onto an occupied first block section is refused: " + rig.why(refused));
        rig.run(100);
        untouched(rules + ": refused with the first block section occupied");
        const auto asked = rig.command(rig.route("Н3", "Пр-I-1"), {}, 0, &server);
        check(asked.outcome == Outcome::queued && !asked.reasons.empty() && asked.reasons[0].code == ReasonCode::block_occupied,
              rules + ": the server's departure onto an occupied first block section waits in the queue: " + rig.why(asked));
        rig.run(300);
        untouched("in the queue with the first block section occupied");
        rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:Пр-I-1", false});
        rig.run(3);
        check(rig.st().sections[ix(rig.section("10СП"))].locked_by == asked.instance, "the block section free: the departure is locked");
        rig.run(80);
        check(rig.shown("Н3") != Aspect::red, "and Н3 opens");
        // Occupied again under the open signal: the signal closes, the route stays locked (as any open route).
        rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:Пр-I-1", true});
        rig.run(3);
        check(rig.shown("Н3") == Aspect::red && rig.st().sections[ix(rig.section("10СП"))].locked_by == asked.instance,
              "the block section occupied under the open signal: Н3 closes");
        if (professional) continue;
        // An exit signal's invitation is given onto the occupied block section.
        Rig other(line, scenario);
        other.run(2);
        other.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:Пр-I-1", true});
        other.run(2);
        Invitation ask;
        ask.signal = other.signal("Н3");
        ask.end.section = other.section("Пр-I-1");
        const auto first = other.command(ask);
        check(first.outcome == Outcome::needs_confirmation, "the invitation at Н3 onto the occupied block section asks for a confirmation: " + other.why(first));
        const auto given = other.command(ask, "ложная занятость первого блок-участка", first.confirm_token);
        check(given.outcome == Outcome::done, "and is given: " + other.why(given));
    }
}

// The dispatchers among the testers (2026-12-19): a shunting route should lock its last section too, the
// dead end 7 and any other (rules 9), an occupied one too (rules 10: «на занятый путь с замыканием пути»).
// Locked with the route and let go when the move is in it or the route is cancelled; onto an occupied one
// the route is set as onto any occupied track, and the section is locked the same.
// The queue (rules 11): a console's route is refused, never queued; what waits there is the server's own,
// a station's automation's, auto working's and «Выезд за входной»'s. A route that waits holds nothing, every
// condition of its preparation is checked again before it is locked, it says who asked it, and the one who
// controls the station takes it out.
void test_queue_rules(const std::shared_ptr<const sim::Line>& line) {
    const Actor server{0, 0, Role::server};
    const auto fault = [](Rig& rig, sim::SimAction::Kind kind, const std::string& what, bool on) {
        rig.sim->act({kind, "Берёзово:" + what, on});
        rig.run(2);
    };
    const auto untouched = [](const Rig& rig, const std::string& what) {
        for (const char* name : {"НП", "1СП", "9СП", "11СП", "3П"})
            check(rig.st().sections[ix(rig.section(name))].locked_by == RouteInstanceId::none, what + ": section " + name + " is not locked");
        for (const char* number : {"1", "9", "11"}) {
            const auto& w = rig.st().switches[ix(rig.sw(number))];
            check(w.locked_by == RouteInstanceId::none && !w.minus, what + ": switch " + number + " is neither locked nor thrown");
        }
        check(rig.shown("Н") == Aspect::red, what + ": Н is closed");
    };
    for (const bool professional : {false, true}) {
        const std::string rules = professional ? "«Профессиональные»: " : "«Игровые»: ";
        sim::Scenario scenario;
        scenario.professional = professional;
        Rig rig(line, scenario);
        rig.run(2);
        fault(rig, sim::SimAction::Kind::false_occupancy, "3П", true);
        // The server's route with its words; a console's words are not kept.
        SetRoute ask = rig.route("Н", "3П");
        ask.source = "сервер: поезд № 2001";
        const auto asked = rig.command(ask, {}, 0, &server);
        const auto* inst = rig.st().instance(asked.instance);
        check(asked.outcome == Outcome::queued && inst && inst->phase == Phase::waiting && inst->source == ask.source && inst->by.role == Role::server,
              rules + "the server's route waits in the queue and says who asked it: " + rig.why(asked));
        untouched(rig, rules + "the server's route in the queue");
        // It holds nothing: the ДСП sets a route across its way past it (a shunting one from ЧI behind М3).
        SetRoute across;
        across.start = rig.signal("ЧI");
        across.end.signal = rig.signal("М3");
        across.kind = RouteKind::shunting;
        across.source = "не сервер";
        const auto set = rig.command(across);
        check(set.outcome == Outcome::done && rig.st().instance(set.instance) && rig.st().instance(set.instance)->source.empty(),
              rules + "the ДСП's route across the waiting one is set, his command's words are not kept: " + rig.why(set));
        rig.run(80);
        check(rig.shown("ЧI") != Aspect::red, rules + "and ЧI opens");
        // Its track is free now: everything is checked again, and it waits for the sections of the ДСП's route.
        fault(rig, sim::SimAction::Kind::false_occupancy, "3П", false);
        rig.run(20);
        inst = rig.st().instance(asked.instance);
        check(inst && inst->phase == Phase::waiting && inst->why.code == ReasonCode::section_locked,
              rules + "the track free, the waiting route is not locked over another's sections");
        check(rig.st().sections[ix(rig.section("11СП"))].locked_by == RouteInstanceId::none &&
                  rig.st().sections[ix(rig.section("3П"))].locked_by == RouteInstanceId::none && !rig.st().switches[ix(rig.sw("9"))].minus &&
                  rig.shown("Н") == Aspect::red,
              rules + "and still holds nothing: 11СП and 3П free of it, switch 9 not thrown, Н closed");
        // The ДСП's route goes, a switch of the waiting one has lost its control meanwhile: it is not locked.
        fault(rig, sim::SimAction::Kind::switch_control, "9", true);
        (void)rig.command(CancelRoute{set.instance});
        for (int i = 0; i < 3000 && rig.st().instance(set.instance); ++i) rig.run(1);
        rig.run(5);
        check(rig.st().instance(set.instance) == nullptr, rules + "the ДСП's route is cancelled and released");
        inst = rig.st().instance(asked.instance);
        check(inst && inst->phase == Phase::waiting && inst->why.code == ReasonCode::switch_no_control,
              rules + "its sections free, the waiting route is not locked over a switch with no control");
        untouched(rig, rules + "waiting for the switch's control");
        // The control back: now it is locked, its switches go, its signal opens.
        fault(rig, sim::SimAction::Kind::switch_control, "9", false);
        rig.run(3);
        check(rig.st().sections[ix(rig.section("9СП"))].locked_by == asked.instance && rig.shown("Н") == Aspect::red,
              rules + "every condition met: the route is locked, the signal closed while the switches go");
        rig.run(80);
        check(rig.shown("Н") != Aspect::red && rig.st().switches[ix(rig.sw("9"))].position == Position::minus, rules + "and Н opens");
    }
    {
        // Who takes a waiting route out: the one who controls its station.
        Rig rig(line);
        rig.run(2);
        fault(rig, sim::SimAction::Kind::false_occupancy, "3П", true);
        const auto asked = rig.command(rig.route("Н", "3П"), {}, 0, &server);
        check(asked.outcome == Outcome::queued, "the server's route waits: " + rig.why(asked));
        const Actor other{sim::player_user + 7, 2, Role::dsp};
        auto reply = rig.command(CancelRoute{asked.instance}, {}, 0, &other);
        check(reply.outcome == Outcome::refused && !reply.reasons.empty() && reply.reasons[0].code == ReasonCode::not_your_station,
              "a ДСП of another station does not take it out: " + rig.why(reply));
        const Actor dnc{sim::player_user, 1, Role::dnc};
        reply = rig.command(CancelRoute{asked.instance}, {}, 0, &dnc);
        check(reply.outcome == Outcome::refused, "nor the ДНЦ while the station is its ДСП's: " + rig.why(reply));
        check(rig.st().instance(asked.instance) != nullptr, "it still waits");
        reply = rig.command(CancelRoute{asked.instance});
        rig.run(2);
        check(reply.outcome == Outcome::done && rig.st().instance(asked.instance) == nullptr, "the station's ДСП takes it out: " + rig.why(reply));
        check(rig.said("снят из очереди"), "and the protocol says so");
        // A station under the ДНЦ's control: his own route is refused, the server's waits, he takes it out.
        sim::Scenario central;
        central.controls.push_back({"Берёзово", Control::dc, 0});
        Rig dc(line, central);
        dc.run(2);
        dc.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:3П", true});
        dc.run(2);
        reply = dc.command(dc.route("Н", "3П"), {}, 0, &dnc);
        check(reply.outcome == Outcome::refused && !reply.reasons.empty() && reply.reasons[0].code == ReasonCode::section_occupied,
              "the ДНЦ's route onto an occupied track is refused: " + dc.why(reply));
        const auto waits = dc.command(dc.route("Н", "3П"), {}, 0, &server);
        check(waits.outcome == Outcome::queued, "the server's waits there: " + dc.why(waits));
        reply = dc.command(CancelRoute{waits.instance}, {}, 0, &dnc);
        dc.run(2);
        check(reply.outcome == Outcome::done && dc.st().instance(waits.instance) == nullptr, "the ДНЦ who controls the station takes it out: " + dc.why(reply));
    }
    for (const bool professional : {false, true}) {
        // A station's automation may wait under both sets of rules (the trainer's own asks only what can be
        // locked at once), and so does auto working: its next instance waits for the train before it to clear.
        sim::Scenario scenario;
        scenario.professional = professional;
        scenario.controls.push_back({"Липовая", Control::dc, 0}); // Берёзово: nobody's, the automation's
        Rig rig(line, scenario);
        rig.run(2);
        rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:Пр-I-1", true});
        rig.run(2);
        const Actor automation{0, 0, Role::automation};
        const auto asked = rig.command(rig.route("Н3", "Пр-I-1"), {}, 0, &automation);
        check(asked.outcome == Outcome::queued && rig.st().instance(asked.instance) && rig.st().instance(asked.instance)->phase == Phase::waiting,
              std::string(professional ? "«Профессиональные»" : "«Игровые»") + ": the automation's route waits in the queue: " + rig.why(asked));
        sim::Scenario run;
        run.professional = professional;
        run.trains.push_back({"301", 0, +1, 0, "", 300, 80, {}, false});
        Rig own(line, run);
        own.run(2);
        SetRoute through = own.route("Н", "IП");
        through.auto_working = true;
        const auto first = own.command(through);
        check(first.outcome == Outcome::done, "Н → IП with auto working is set: " + own.why(first));
        const RouteInstance* next = nullptr;
        for (int i = 0; i < 9000 && !next; ++i) {
            own.run(1);
            for (const auto& r : own.st().routes)
                if (r.phase == Phase::waiting && r.auto_working && r.series == first.instance && r.id != first.instance) next = &r;
        }
        check(next != nullptr, "the train has used the route: auto working's next instance waits in the queue");
        if (next) {
            const auto id = next->id;
            check(own.shown("Н") == Aspect::red && own.st().sections[ix(own.section("НП"))].locked_by != id &&
                      own.st().sections[ix(own.section("1СП"))].locked_by != id,
                  "it holds nothing while the train is on its way: Н closed, its sections not locked by it");
            // The train leaves the station: the instance is locked and Н opens again.
            bool open = false;
            bool asked_out = false;
            for (int i = 0; i < 9000 && !open; ++i) {
                own.run(1);
                if (!asked_out && own.st().from_signal(own.in(), own.signal("НI")) == nullptr && !own.sim->trains().empty() &&
                    own.sim->trains()[0].speed_mm_s == 0) {
                    asked_out = own.command(own.route("НI", "Пр-I-1")).outcome == Outcome::done;
                }
                const auto* again = own.st().instance(id);
                open = again && again->phase == Phase::open;
            }
            check(open, "the way free again, auto working's instance is locked and opens Н");
        }
    }
    {
        // The words of a route's source in the canonical form, and what a console of an older level gets.
        Rig rig(line);
        rig.run(2);
        SetRoute ask = rig.route("Н", "3П");
        ask.source = "игрок Вася с карты (поезд № 2001)";
        const auto asked = rig.command(ask, {}, 0, &server);
        check(asked.outcome == Outcome::done && rig.st().instance(asked.instance) && rig.st().instance(asked.instance)->source == ask.source,
              "a set route keeps its source too");
        State back;
        const auto error = state_from(state_value(rig.st(), rig.in()), rig.in(), back);
        check(error.empty() && back == rig.st(), "the state with a source reads back the same: " + error);
        State older = rig.st();
        for_level(3, older);
        check(older.instance(asked.instance) && older.instance(asked.instance)->source.empty(), "a console of level 3 gets the route without its source");
        State newer = rig.st();
        for_level(console_level, newer);
        check(newer == rig.st(), "a console of today's level gets the state as it is");
        Command command;
        command.id = 7;
        command.actor = server;
        command.body = ask;
        Command read;
        const auto bad = command_from(command_value(command, rig.in()), rig.in(), read);
        check(bad.empty() && std::holds_alternative<SetRoute>(read.body) && std::get<SetRoute>(read.body).source == ask.source,
              "a command's source reads back: " + bad);
    }
}

void test_dead_end(const std::shared_ptr<const sim::Line>& line) {
    const auto& in = *line->infra;
    const auto lock_of = [](const Rig& rig, const std::string& name) { return rig.st().sections[ix(rig.section(name))].locked_by; };
    // The table: every shunting route either leads onto a section it locks with its own (a track, the place
    // behind a shunting signal: that section's edges are its tail), or ends at a signal facing the move with
    // its last section among its own; a train route has no such tail.
    std::size_t onto = 0, behind = 0, at_signal = 0;
    for (const auto& r : in.routes) {
        if (r.beyond_entry) continue;
        if (r.kind != RouteKind::shunting) {
            check(!r.locks_destination() && r.tail.empty(), r.key + ": a train route locks what it did");
            continue;
        }
        if (!r.locks_destination()) {
            ++at_signal;
            check(r.destination == SectionId::none && !r.sections.empty() && r.tail.empty(), r.key + ": a route to a signal has its last section among its own");
            continue;
        }
        ++(r.behind_signal ? behind : onto);
        check(!r.tail.empty(), r.key + ": the section it leads onto has edges past the route's own");
        for (const auto e : r.tail) check(in.edges[e].section == r.destination, r.key + ": the tail is that section's own edges");
        check(std::find(r.sections.begin(), r.sections.end(), r.destination) == r.sections.end(), r.key + ": that section is not among the route's own");
    }
    check(onto > 0 && behind > 0, "the line has shunting routes onto tracks (" + std::to_string(onto) + ") and behind signals (" + std::to_string(behind) + ")");
    std::printf("signalling: shunting routes: %zu onto a track, %zu behind a signal, %zu to a signal facing the move\n", onto, behind, at_signal);
    const auto* into = in.find_route(in.signal("Берёзово:Н5"), SignalId::none, in.section("Берёзово:7П"), RouteKind::shunting);
    check(into && !into->tail.empty(), "Н5 → 7П has the dead end's edges");
    if (into && !into->tail.empty()) {
        const auto* out = in.out(in.far_node(into->tail.back(), into->dir), into->dir);
        check(out[0] == no_edge && out[1] == no_edge, "Н5 → 7П: they end at the buffer");
    }
    {
        // Onto a track of the station, free: the track is locked with the throat; a reception onto it is not
        // set meanwhile; the cancel lets both go.
        Rig rig(line);
        rig.run(5);
        const auto set = rig.command(rig.route("М1", "4П", RouteKind::shunting));
        check(set.outcome == Outcome::done, "М1 → 4П is set: " + rig.why(set));
        rig.run(40);
        check(rig.shown("М1") == Aspect::white, "М1 is open with the lunar white");
        check(lock_of(rig, "7СП") == set.instance && lock_of(rig, "4П") == set.instance, "the throat and track 4 are locked in the route");
        const auto reception = rig.command(rig.route("Ч", "4П"));
        check(reception.outcome != Outcome::done, "a reception Ч → 4П from the other end is not set meanwhile");
        if (reception.instance != RouteInstanceId::none) (void)rig.command(CancelRoute{reception.instance});
        const auto cancel = rig.command(CancelRoute{set.instance});
        check(cancel.outcome == Outcome::done, "the route is cancelled: " + rig.why(cancel));
        rig.run(700);
        check(lock_of(rig, "7СП") == RouteInstanceId::none && lock_of(rig, "4П") == RouteInstanceId::none, "after the cancel the throat and track 4 are free of it");
        // Occupied: set as before, and the track is locked too (rules 10): a second move onto it from the
        // other throat is not set meanwhile; the cancel lets it go, still occupied.
        rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:4П", true});
        rig.run(5);
        const auto again = rig.command(rig.route("М1", "4П", RouteKind::shunting));
        check(again.outcome == Outcome::done, "М1 → 4П onto the occupied track is set: " + rig.why(again));
        rig.run(40);
        check(rig.shown("М1") == Aspect::white, "М1 is open onto the occupied track");
        check(lock_of(rig, "7СП") == again.instance && lock_of(rig, "4П") == again.instance, "the throat and the occupied track are locked in the route");
        const auto other = rig.command(rig.route("М6", "4П", RouteKind::shunting));
        check(other.outcome != Outcome::done, "a second move М6 → 4П from the other throat is not set meanwhile");
        if (other.instance != RouteInstanceId::none) (void)rig.command(CancelRoute{other.instance});
        const auto drop = rig.command(CancelRoute{again.instance});
        check(drop.outcome == Outcome::done, "the route onto the occupied track is cancelled: " + rig.why(drop));
        rig.run(700);
        check(lock_of(rig, "4П") == RouteInstanceId::none && rig.st().sections[ix(rig.section("4П"))].occupancy == Occupancy::occupied,
              "after the cancel the track is free of the route and still occupied");
        // The artificial release lets the occupied track go as well.
        const auto third = rig.command(rig.route("М1", "4П", RouteKind::shunting));
        check(third.outcome == Outcome::done, "М1 → 4П is set again: " + rig.why(third));
        rig.run(40);
        ArtificialRelease ir;
        ir.sections = {rig.section("4П")};
        auto released = rig.command(ir);
        if (released.outcome == Outcome::needs_confirmation) released = rig.command(ir, "маневровый на занятый путь не состоялся", released.confirm_token);
        check(released.outcome == Outcome::done, "the artificial release of the occupied track is taken: " + rig.why(released));
        rig.run(2000);
        check(lock_of(rig, "4П") == RouteInstanceId::none, "and the track is let go after its time delay");
    }
    {
        // Behind a shunting signal of the throat's boundary: the section behind it is locked with the route.
        Rig rig(line);
        rig.run(5);
        SetRoute ask;
        ask.start = rig.signal("Ч4");
        ask.end.signal = rig.signal("М1");
        ask.kind = RouteKind::shunting;
        const auto set = rig.command(ask);
        check(set.outcome == Outcome::done, "Ч4 → за М1 is set: " + rig.why(set));
        rig.run(40);
        check(lock_of(rig, "3СП") == set.instance && lock_of(rig, "НДП") == set.instance, "the throat and the section behind М1 are locked in the route");
        const auto cancel = rig.command(CancelRoute{set.instance});
        check(cancel.outcome == Outcome::done, "it is cancelled: " + rig.why(cancel));
        rig.run(700);
        check(lock_of(rig, "НДП") == RouteInstanceId::none, "after the cancel the section behind М1 is free of it");
    }
    {
        // A move runs behind the signal: the section stays locked while its tail is in the throat, and is let
        // go with the route when the whole move stands behind the signal.
        sim::Scenario scenario;
        scenario.trains = {{"М5", 3, -1, 0, "Берёзово:5П", 40, 40, {}, false}};
        Rig rig(line, scenario);
        rig.run(5);
        SetRoute ask;
        ask.start = rig.signal("Ч5");
        ask.end.signal = rig.signal("М3");
        ask.kind = RouteKind::shunting;
        const auto set = rig.command(ask);
        check(set.outcome == Outcome::done, "Ч5 → за М3 is set before М5: " + rig.why(set));
        bool in_throat = false, kept = true, over = false;
        for (int i = 0; i < 9000 && !over; ++i) {
            rig.run(1);
            const bool throat = rig.st().sections[ix(rig.section("1СП"))].occupancy == Occupancy::occupied;
            if (throat) {
                in_throat = true;
                kept = kept && lock_of(rig, "НП") == set.instance;
            }
            over = in_throat && rig.st().instance(set.instance) == nullptr;
        }
        check(in_throat && kept, "while М5 is in the throat the section behind М3 stays locked in its route");
        check(over && rig.st().sections[ix(rig.section("НП"))].occupancy == Occupancy::occupied, "М5 stands behind М3 and the route is used and released");
        check(lock_of(rig, "НП") == RouteInstanceId::none, "the section behind М3 is let go with the route");
    }
    {
        // Into the dead end, free: locked with the route, let go with its cancel.
        Rig rig(line);
        rig.run(5);
        const auto set = rig.command(rig.route("Н5", "7П", RouteKind::shunting));
        check(set.outcome == Outcome::done, "Н5 → 7П is set: " + rig.why(set));
        rig.run(40);
        check(rig.shown("Н5") == Aspect::white, "Н5 is open with the lunar white");
        check(lock_of(rig, "14СП") == set.instance, "its throat section 14СП is locked");
        check(lock_of(rig, "7П") == set.instance, "the dead end's section 7П is locked in the route");
        // Nothing else takes the dead end meanwhile: the way out of it is the same throat.
        const auto back = rig.command(rig.route("М4", "5П", RouteKind::shunting));
        check(back.outcome != Outcome::done, "М4 → 5П against it is not set");
        if (back.instance != RouteInstanceId::none) (void)rig.command(CancelRoute{back.instance}); // it waited in the queue
        const auto cancel = rig.command(CancelRoute{set.instance});
        check(cancel.outcome == Outcome::done, "the route is cancelled: " + rig.why(cancel));
        rig.run(700);
        check(lock_of(rig, "14СП") == RouteInstanceId::none && lock_of(rig, "7П") == RouteInstanceId::none, "after the cancel 14СП and 7П are free of it");
    }
    {
        // Occupied: the route is set as onto any occupied track; the dead end is locked too (rules 10).
        Rig rig(line);
        rig.run(5);
        rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:7П", true});
        rig.run(5);
        const auto set = rig.command(rig.route("Н5", "7П", RouteKind::shunting));
        check(set.outcome == Outcome::done, "Н5 → 7П onto the occupied dead end is set: " + rig.why(set));
        rig.run(40);
        check(rig.shown("Н5") == Aspect::white, "Н5 is open onto the occupied dead end");
        check(lock_of(rig, "14СП") == set.instance && lock_of(rig, "7П") == set.instance, "14СП and the occupied dead end are locked in the route");
    }
    for (const bool occupied : {false, true}) {
        // A move runs in: the dead end, free or occupied, stays locked while its tail is in the throat, and
        // is let go with the route when the whole move stands in the dead end.
        sim::Scenario scenario;
        scenario.trains = {{"М5", 3, +1, 0, "Берёзово:5П", 40, 40, {}, false}};
        Rig rig(line, scenario);
        if (occupied) rig.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:7П", true});
        rig.run(5);
        const auto set = rig.command(rig.route("Н5", "7П", RouteKind::shunting));
        check(set.outcome == Outcome::done, "Н5 → 7П is set before М5: " + rig.why(set));
        bool in_throat = false, kept = true, over = false;
        for (int i = 0; i < 6000 && !over; ++i) {
            rig.run(1);
            const bool throat = rig.st().sections[ix(rig.section("14СП"))].occupancy == Occupancy::occupied;
            if (throat) {
                in_throat = true;
                kept = kept && lock_of(rig, "7П") == set.instance;
            }
            over = in_throat && !throat && rig.st().sections[ix(rig.section("7П"))].occupancy == Occupancy::occupied && rig.st().instance(set.instance) == nullptr;
        }
        check(in_throat && kept, "while М5 is in the throat the dead end stays locked in its route");
        check(over, "М5 stands in the dead end and the route is used and released");
        check(lock_of(rig, "7П") == RouteInstanceId::none && lock_of(rig, "14СП") == RouteInstanceId::none, "the dead end and the throat are let go behind it");
        check(rig.said("7"), "the journal names the route");
    }
}

// The trainer's second line (arm/demo/sim-yard.json5): the district station Кленовая with its yards,
// the headshunt and the dead ends; a move from one sorting track to another by the headshunt; the
// file's own morning with a bot at the station.
void test_yard() {
    const auto loaded = sim::load_line(std::filesystem::path(OPENRTS_SOURCE_DIR "/arm/demo/sim-yard.json5"));
    check(loaded.ok(), "the line with the district station reads: " + loaded.error);
    if (!loaded.ok()) return;
    const auto& line = loaded.line;
    const auto& in = *line->infra;
    const std::string at = "Кленовая";
    const auto station = in.station(at);
    check(in.stations.size() == 3 && station != StationId::none, "three stations, Кленовая among them");
    if (station == StationId::none) return;
    const auto sig = [&](const char* name) { return in.signal(at + ":" + name); };
    const auto sec = [&](const char* name) { return in.section(at + ":" + name); };
    const auto shunt = [&](const char* from, const char* to) {
        return in.find_route(sig(from), SignalId::none, sec(to), RouteKind::shunting);
    };
    std::size_t switches = 0;
    for (const auto& sw : in.switches) switches += sw.station == station ? 1 : 0;
    check(switches == 26, "Кленовая has 26 switches (" + std::to_string(switches) + ")");
    // A train is received from either end onto every track of the yards, and leaves from each of them.
    for (const char* track : {"IП", "IIП", "3П", "4П", "5П", "6П", "7П", "9П", "11П"}) {
        for (const char* entry : {"Н", "Ч"})
            check(in.find_route(sig(entry), SignalId::none, sec(track), RouteKind::train) != nullptr, std::string(entry) + " → " + track + " is in the table");
    }
    std::size_t departures = 0;
    for (const auto id : in.at(station).routes) departures += in.at(id).cls == RouteClass::departure && !in.at(id).wrong_track ? 1 : 0;
    check(departures == 18, "a departure by the right track from each of the nine tracks, both ways (" + std::to_string(departures) + ")");
    // The headshunt serves the lower tracks (5, 7, 9, 11) and no others; the locomotive dead end the upper
    // ones (4, 6); the goods yard's dead ends the lower tracks from the even throat.
    for (const char* track : {"5П", "7П", "9П", "11П"}) {
        check(shunt("М7", track) != nullptr, std::string("the headshunt: М7 → ") + track);
        check(shunt("М6", track) != nullptr && shunt("М8", track) != nullptr, std::string("the goods yard: М6, М8 → ") + track);
    }
    for (const char* exit : {"Ч5", "Ч7", "Ч9", "Ч11"}) check(shunt(exit, "13П") != nullptr, std::string(exit) + " → the headshunt 13");
    for (const char* exit : {"Н5", "Н7", "Н9", "Н11"})
        check(shunt(exit, "15П") != nullptr && shunt(exit, "17П") != nullptr, std::string(exit) + " → the goods yard's 15 and 17");
    check(shunt("М7", "3П") == nullptr && shunt("М7", "IП") == nullptr, "the headshunt does not lead onto track 3 or the main track");
    check(shunt("М5", "4П") != nullptr && shunt("М5", "6П") != nullptr && shunt("Ч4", "8П") != nullptr && shunt("Ч6", "8П") != nullptr,
          "the locomotive dead end 8 and tracks 4, 6");
    for (const auto& [from, to] : {std::pair{"Ч7", "13П"}, std::pair{"Ч4", "8П"}, std::pair{"Н5", "15П"}, std::pair{"Н7", "17П"}}) {
        const auto* r = shunt(from, to);
        if (!r || r->tail.empty()) {
            check(false, std::string(from) + " → " + to + " has the dead end's edges");
            continue;
        }
        const auto* out = in.out(in.far_node(r->tail.back(), r->dir), r->dir);
        check(out[0] == no_edge && out[1] == no_edge, std::string(from) + " → " + to + ": the track ends at a buffer");
    }
    // The scenario of the file: the three shunting units stand where it says.
    check(line->scenario.trains.size() >= 10, "the file's morning has its trains");
    const auto occupied = [](const Rig& rig, const char* name) { return rig.st().sections[ix(rig.section(name))].occupancy == Occupancy::occupied; };
    const auto locked = [](const Rig& rig, const char* name) { return rig.st().sections[ix(rig.section(name))].locked_by != RouteInstanceId::none; };
    const auto stands = [](const Rig& rig, const char* number) {
        for (const auto& t : rig.sim->trains())
            if (t.number == number) return t.speed_mm_s == 0;
        return false;
    };
    {
        // From track 7 to track 11 by the headshunt: Ч7 → 13, the unit turns round, М7 → 11.
        sim::Scenario scenario;
        scenario.controls.push_back({at, Control::dsp, sim::player_user});
        sim::TrainPlan unit;
        unit.number = "М51";
        unit.kind = 3;
        unit.dir = -1;
        unit.where = at + ":7П";
        unit.length_m = 200;
        unit.speed_kmh = 40;
        scenario.trains.push_back(unit);
        Rig rig(line, scenario, at);
        rig.run(5);
        check(occupied(rig, "7П"), "М51 stands on track 7");
        const auto out = rig.command(rig.route("Ч7", "13П", RouteKind::shunting));
        check(out.outcome == Outcome::done, "Ч7 → 13 is set: " + rig.why(out));
        rig.run(40);
        check(rig.shown("Ч7") == Aspect::white, "Ч7 is open with the lunar white");
        check(locked(rig, "13П"), "the headshunt is locked in the route");
        bool there = false;
        for (int i = 0; i < 9000 && !there; ++i) {
            rig.run(1);
            there = occupied(rig, "13П") && !occupied(rig, "7П") && !occupied(rig, "19СП") && rig.st().instance(out.instance) == nullptr && stands(rig, "М51");
        }
        check(there, "М51 stands on the headshunt, the route is used and released");
        check(!locked(rig, "19СП") && !locked(rig, "21СП") && !locked(rig, "23СП") && !locked(rig, "13П"), "the throat and the headshunt are let go");
        rig.sim->act({sim::SimAction::Kind::reverse_train, "", true, LampFault::none, {}, "М51"});
        rig.run(2);
        const auto back = rig.command(rig.route("М7", "11П", RouteKind::shunting));
        check(back.outcome == Outcome::done, "М7 → 11 is set: " + rig.why(back));
        // A reception onto the locked track is not set meanwhile.
        const auto refused = rig.command(rig.route("Н", "11П"));
        check(refused.outcome == Outcome::refused, "Н → 11 is refused while the shunting route holds the track");
        there = false;
        for (int i = 0; i < 9000 && !there; ++i) {
            rig.run(1);
            there = occupied(rig, "11П") && !occupied(rig, "13П") && !occupied(rig, "25СП") && rig.st().instance(back.instance) == nullptr && stands(rig, "М51");
        }
        check(there, "М51 stands on track 11 and the headshunt is free");
        check(!locked(rig, "11П") && !locked(rig, "25СП"), "track 11 and the throat are let go behind it");
    }
    {
        // The formed train of the file leaves track 9 by the person's hand: Н9 → the stretch to Ивовая.
        sim::Scenario scenario;
        scenario.controls.push_back({at, Control::dsp, sim::player_user});
        for (const auto& plan : line->scenario.trains)
            if (plan.number == "2003") scenario.trains.push_back(plan);
        check(scenario.trains.size() == 1, "the file has train 2003");
        Rig rig(line, scenario, at);
        rig.run(5);
        check(occupied(rig, "9П"), "2003 stands on track 9");
        const auto set = rig.command(rig.route("Н9", "Пр-I-1"));
        check(set.outcome == Outcome::done, "Н9 → Ивовая is set: " + rig.why(set));
        bool gone = false;
        for (int i = 0; i < 30000 && !gone; ++i) {
            rig.run(1);
            gone = rig.sim->trains().empty();
        }
        check(gone, "2003 leaves the station and the line");
        check(!occupied(rig, "9П") && !locked(rig, "26СП") && !locked(rig, "2СП"), "track 9 and the even throat are free behind it");
    }
    {
        // The file's morning with a bot at Кленовая: every train of the timetable is led through and
        // leaves the line; the shunting units stay where they stood. (A bot keeps the through routes
        // of the main tracks set and sends nothing from a side track: 2003 is the person's.)
        sim::Scenario scenario = line->scenario;
        scenario.controls.clear();
        scenario.controls.push_back({at, Control::dsp, sim::dsp_bot_user + 1});
        std::erase_if(scenario.trains, [](const sim::TrainPlan& plan) { return plan.number == "2003"; });
        Rig rig(line, scenario, at);
        rig.run(5);
        check(occupied(rig, "13П") && occupied(rig, "15П") && occupied(rig, "8П"),
              "the morning starts with the units on the headshunt, in the goods yard and the dead end 8");
        rig.run(60000);
        std::string left;
        for (const auto& t : rig.sim->trains())
            if (t.kind != 3) left += " " + t.number;
        check(left.empty(), "every train of the morning has left the line (still there:" + left + ")");
        check(rig.sim->trains().size() == 4, "the three shunting units and the cars of track 17 are where they stood");
        check(occupied(rig, "13П") && occupied(rig, "15П") && occupied(rig, "8П") && occupied(rig, "17П"),
              "on the headshunt, in the goods yard and in the dead end 8");
    }
    std::printf("signalling: the district station: %zu routes, hash %s\n", in.at(station).routes.size(), in.hash.c_str());
}

// Compound routes (chain.hpp, SetRoute::compound): a station of two parks one after another, with route
// signals between them (НМ1, НМ3; ЧМ1, ЧМ3) and a scissors of two crossovers in the middle throat, on a
// single-track line.
std::shared_ptr<const sim::Line> two_parks_line() {
    sim::LineFiles files;
    files.main = "two-parks.json5";
    files.texts.push_back({"two-parks.json5", R"({
  name: "Парковая",
  stations: [{name: "Парковая", km: 0.0, layout: "two-parks.layout.json5", axis: 24}],
  stretches: [
    {name: "подход слева", b: "Парковая", block_m: 1200},
    {name: "подход справа", a: "Парковая", block_m: 1200},
  ],
  scenario: {start: "08:00", seed: 1, rules: "game"},
})"});
    files.texts.push_back({"two-parks.layout.json5", R"({
  station: "Парковая",
  view: [-3, -5, 51, 4],
  tracks: [
    {section: "Л-I-2", a: [-2.5, 0], b: [0, 0], stretch: +1},
    {section: "Л-I-1", a: [0, 0], b: [2.5, 0], stretch: +1},
    {section: "НП", a: [2.5, 0], b: [5, 0]},
    {section: "1СП", a: [5, 0], b: [10, 0]},
    {section: "1СП", a: [7, 0], b: [9, -2]},
    {section: "1СП", a: [9, -2], b: [10, -2]},
    {section: "IП", a: [10, 0], b: [20, 0]},
    {section: "3П", a: [10, -2], b: [20, -2]},
    {section: "11СП", a: [20, 0], b: [24, 0]},
    {section: "11СП", a: [21, 0], b: [22, -1]},
    {section: "13СП", a: [20, -2], b: [24, -2]},
    {section: "13СП", a: [22, -1], b: [23, -2]},
    {section: "17СП", a: [24, 0], b: [28, 0]},
    {section: "17СП", a: [26, -1], b: [27, 0]},
    {section: "15СП", a: [24, -2], b: [28, -2]},
    {section: "15СП", a: [25, -2], b: [26, -1]},
    {section: "IАП", a: [28, 0], b: [38, 0]},
    {section: "3АП", a: [28, -2], b: [38, -2]},
    {section: "2СП", a: [38, 0], b: [43, 0]},
    {section: "2СП", a: [39, -2], b: [41, 0]},
    {section: "2СП", a: [38, -2], b: [39, -2]},
    {section: "ЧП", a: [43, 0], b: [45.5, 0]},
    {section: "Пр-I-1", a: [45.5, 0], b: [48, 0], stretch: +1},
    {section: "Пр-I-2", a: [48, 0], b: [50.5, 0], stretch: +1},
  ],
  switches: [
    {number: "1", at: [7, 0], stem: [6, 0], plus: [8, 0], minus: [8, -1]},
    {number: "11", at: [21, 0], stem: [20, 0], plus: [22, 0], minus: [22, -1]},
    {number: "13", at: [23, -2], stem: [24, -2], plus: [22, -2], minus: [22, -1]},
    {number: "15", at: [25, -2], stem: [24, -2], plus: [26, -2], minus: [26, -1]},
    {number: "17", at: [27, 0], stem: [28, 0], plus: [26, 0], minus: [26, -1]},
    {number: "2", at: [41, 0], stem: [42, 0], plus: [40, 0], minus: [40, -1]},
  ],
  signals: [
    {name: "1", at: [0, 0], dir: +1, kind: "block"},
    {name: "Н", at: [2.5, 0], dir: +1, kind: "entry"},
    {name: "ЧI", at: [10, 0], dir: -1, kind: "exit"},
    {name: "Ч3", at: [10, -2], dir: -1, kind: "exit"},
    {name: "НМ1", at: [20, 0], dir: +1, kind: "route"},
    {name: "НМ3", at: [20, -2], dir: +1, kind: "route"},
    {name: "ЧМ1", at: [28, 0], dir: -1, kind: "route"},
    {name: "ЧМ3", at: [28, -2], dir: -1, kind: "route"},
    {name: "НI", at: [38, 0], dir: +1, kind: "exit"},
    {name: "Н3", at: [38, -2], dir: +1, kind: "exit"},
    {name: "Ч", at: [45.5, 0], dir: -1, kind: "entry"},
    {name: "2", at: [48, 0], dir: -1, kind: "block"},
  ],
  track_labels: [
    {text: "I", at: [13, 0], section: "IП"},
    {text: "3", at: [13, -2], section: "3П"},
    {text: "IА", at: [31, 0], section: "IАП"},
    {text: "3А", at: [31, -2], section: "3АП"},
  ],
  section_labels: [],
  platforms: [],
  stretch_ends: [],
  direction_marks: [],
  routes: [],
})"});
    auto loaded = sim::load_line(std::move(files));
    check(loaded.ok(), "the line with two parks loads: " + loaded.error);
    return loaded.line;
}

void test_compound(const std::shared_ptr<const sim::Line>& line) {
    if (!line) return;
    const std::string at = "Парковая";
    const auto far = [](const Rig& rig, const std::string& from, const std::string& to) {
        auto r = rig.route(from, to);
        r.compound = true;
        return r;
    };
    const auto names = [](const Infrastructure& in, const RouteChain& chain) {
        std::string text;
        for (const auto id : chain) text += (text.empty() ? "" : " + ") + in.at(id).name;
        return text;
    };
    const auto with = [&] {
        sim::Scenario scenario;
        scenario.controls.push_back({at, Control::dsp, sim::player_user});
        scenario.compound.push_back(at);
        return scenario;
    };
    const auto occupy = [&](Rig& rig, const std::string& section, bool on) {
        rig.sim->act({sim::SimAction::Kind::false_occupancy, at + ":" + section, on});
        rig.run(2);
    };
    const auto held = [](const Rig& rig) {
        std::size_t n = 0;
        for (const auto& s : rig.st().sections) n += s.locked_by != RouteInstanceId::none ? 1 : 0;
        for (const auto& s : rig.st().switches) n += s.locked_by != RouteInstanceId::none || s.position == Position::moving ? 1 : 0;
        return n;
    };
    const Actor server{0, 0, Role::server};
    // The ways: the fewest switches on the minus first, no single route among them.
    {
        Rig rig(line, with(), at);
        const auto& in = rig.in();
        const auto to = [&](const char* from, const char* section) { return find_chains(in, rig.signal(from), SignalId::none, rig.section(section)); };
        auto ways = to("Н", "3АП");
        check(ways.size() == 2 && names(in, ways[0]) == "Н → 3П + НМ3 → 3АП" && names(in, ways[1]) == "Н → IП + НМ1 → 3АП",
              "Н → 3АП: by track 3 first, then by track I: " + (ways.empty() ? std::string("none") : names(in, ways[0])));
        ways = to("Н", "Пр-I-1");
        check(!ways.empty() && names(in, ways[0]) == "Н → IП + НМ1 → IАП + НI → перегон", "Н → the stretch: three routes by the main tracks: " + (ways.empty() ? std::string("none") : names(in, ways[0])));
        for (const auto& way : ways) check(is_chain(in, way, rig.signal("Н"), SignalId::none, rig.section("Пр-I-1")), "every way found is one: " + names(in, way));
        check(to("Н", "IП").empty(), "a track one route leads to is no far end");
        check(to("НI", "Пр-I-1").empty() && far_routes(in, rig.signal("НI")).empty(), "from the last signal nothing goes on");
        // The same ends by a signal clicked: the one facing the train at the end.
        check(find_chains(in, rig.signal("Н"), rig.signal("ЧМ3"), SectionId::none) == to("Н", "3АП"), "the end by its signal: the same ways");
        std::set<std::string> ends;
        for (const auto id : far_routes(in, rig.signal("Н"))) ends.insert(in.at(id).name);
        const std::set<std::string> wanted{"НМ1 → IАП", "НМ1 → 3АП", "НМ3 → IАП", "НМ3 → 3АП", "НI → перегон", "Н3 → перегон"};
        check(ends == wanted, "the far ends from Н: " + std::to_string(ends.size()));
        if (!ways.empty()) {
            check(chain_name(in, ways[0]) == "Н → перегон через НМ1, НI", "its name: " + chain_name(in, ways[0]));
            RouteChain broken{ways[0][0], ways[0][2]};
            check(!is_chain(in, broken, rig.signal("Н"), SignalId::none, rig.section("Пр-I-1")), "a chain with a gap is none");
            check(!is_chain(in, ways[0], rig.signal("Н"), SignalId::none, rig.section("3АП")), "nor one to another end");
        }
    }
    // The setting off: everything as before, and a compound route is refused.
    {
        Rig rig(line, {}, at);
        rig.run(2);
        const auto plain = rig.command(rig.route("Н", "Пр-I-1"));
        check(plain.outcome == Outcome::refused && plain.reasons.size() == 1 && plain.reasons[0].code == ReasonCode::no_path, "a far end without the setting: no route, as before");
        const auto asked = rig.command(far(rig, "Н", "Пр-I-1"));
        check(asked.outcome == Outcome::refused && asked.reasons.size() == 1 && asked.reasons[0].code == ReasonCode::compound_off, "a compound one: " + rig.why(asked));
        check(rig.st().routes.empty() && held(rig) == 0, "nothing is set");
        (void)rig.command(rig.route("Н", "IП"));
        rig.run(20);
        const auto text = rig.sim->state_text();
        check(text.find("compound") == std::string::npos && text.find("next:") == std::string::npos, "nothing of it is written in the state");
        const auto scenario = canonical_text(sim::scenario_value(sim::Scenario{}));
        check(scenario.find("compound") == std::string::npos, "nor in a scenario");
        // With the setting a far end given plainly is still no route, a near one is set as before.
        Rig on(line, with(), at);
        on.run(2);
        check(on.command(on.route("Н", "Пр-I-1")).outcome == Outcome::refused, "the setting on: a plain command to a far end is refused as before");
        const auto near = on.command(on.route("Н", "IП"));
        const auto* inst = on.st().instance(near.instance);
        check(near.outcome == Outcome::done && inst && inst->next == RouteInstanceId::none && on.st().routes.size() == 1, "a near one is one route");
    }
    // Three routes by one command: locked in one tick, the signals from the far one, Н green at once.
    for (const bool professional : {false, true}) {
        auto scenario = with();
        scenario.professional = professional;
        Rig rig(line, scenario, at);
        rig.run(2);
        // The far throat has a switch to throw, the near ones have none.
        (void)rig.command(ThrowSwitch{rig.sw("2"), true, false});
        rig.run(60);
        const auto ask = far(rig, "Н", "Пр-I-1");
        const auto preview = rig.sim->world().preview(ask);
        check(preview.reasons.empty() && names(rig.in(), preview.chain) == "Н → IП + НМ1 → IАП + НI → перегон" && preview.route == preview.chain.front(),
              "the preview tells the whole way: " + names(rig.in(), preview.chain));
        const auto set = rig.command(ask);
        check(set.outcome == Outcome::done, "Н → the stretch is set: " + rig.why(set));
        const auto ids = rig.st().chain(set.instance);
        check(ids.size() == 3 && rig.st().routes.size() == 3, "three routes, linked");
        if (ids.size() != 3) continue;
        check(rig.in().at(rig.st().instance(ids[0])->route).start == rig.signal("Н") && rig.in().at(rig.st().instance(ids[2])->route).start == rig.signal("НI"),
              "in the train's order");
        for (const char* name : {"НП", "1СП", "IП", "11СП", "17СП", "IАП", "2СП", "ЧП"})
            check(rig.st().sections[ix(rig.section(name))].locked_by != RouteInstanceId::none, std::string(name) + " is locked at once");
        std::map<std::string, int> opened;
        Aspect first = Aspect::red;
        for (int i = 0; i < 100; ++i) {
            rig.run(1);
            for (const char* name : {"Н", "НМ1", "НI"})
                if (rig.shown(name) != Aspect::red && !opened.contains(name)) {
                    opened[name] = i;
                    if (name == std::string("Н")) first = rig.shown(name);
                }
        }
        check(opened.size() == 3 && opened["НI"] <= opened["НМ1"] && opened["НМ1"] <= opened["Н"], "the signals open from the far one to the near one");
        check(first == Aspect::green, "Н shows the green at once, not a yellow first");
        check(rig.said("Маршрут Н → перегон через НМ1, НI"), "the journal has the whole route in one line");
        // One cancel of its start: all three.
        const auto cancelled = rig.command(CancelRoute{set.instance});
        check(cancelled.outcome == Outcome::done, "the cancel at Н: " + rig.why(cancelled));
        for (const auto id : ids) check(rig.st().instance(id) && rig.st().instance(id)->phase == Phase::cancelling, "each of the three is being cancelled");
        for (const char* name : {"Н", "НМ1", "НI"}) check(rig.shown(name) == Aspect::red, std::string(name) + " is closed at once");
        rig.run(static_cast<int>(rig.sim->world().settings().cancel_free) + 3);
        check(rig.st().routes.empty() && held(rig) == 0, "after the time delay everything is free");
    }
    // The best way is taken: the one that is free.
    {
        Rig rig(line, with(), at);
        rig.run(2);
        occupy(rig, "3П", true);
        const auto other = rig.sim->world().preview(far(rig, "Н", "3АП"));
        check(other.reasons.empty() && names(rig.in(), other.chain) == "Н → IП + НМ1 → 3АП", "track 3 occupied: by track I: " + names(rig.in(), other.chain));
        // As the console asks: the way it was shown.
        auto ask = far(rig, "Н", "3АП");
        ask.chain = other.chain;
        occupy(rig, "3П", false);
        const auto set = rig.command(ask);
        check(set.outcome == Outcome::done && rig.in().at(rig.st().instance(set.instance)->route).name == "Н → IП", "the way confirmed is the way set, a better one free or not");
        // Two switches of it go: the lit signals wait for them, the near one with the right aspect.
        Aspect first = Aspect::red;
        for (int i = 0; i < 60 && first == Aspect::red; ++i) {
            rig.run(1);
            first = rig.shown("Н");
        }
        // НМ1 is open with two yellows, so Н warns of it with the yellow flashing.
        check(rig.shown("НМ1") == Aspect::two_yellow && first == Aspect::yellow_flashing, "Н opens knowing НМ1's two yellows");
    }
    // All or nothing: the middle occupied, hostile, or its switch without control.
    {
        Rig rig(line, with(), at);
        rig.run(2);
        auto ask = far(rig, "Н", "Пр-I-1");
        ask.chain = find_chains(rig.in(), rig.signal("Н"), SignalId::none, rig.section("Пр-I-1")).front();
        occupy(rig, "IАП", true);
        auto refused = rig.command(ask);
        check(refused.outcome == Outcome::refused && rig.st().routes.empty() && held(rig) == 0, "the middle occupied: nothing is set");
        check(rig.why(refused) == "маршрут НМ1 → IАП: секция IАП занята", "the refusal names the route and why: " + rig.why(refused));
        // Without the way named, the other tracks take the train round it.
        const auto round = rig.sim->world().preview(far(rig, "Н", "Пр-I-1"));
        check(round.reasons.empty() && std::none_of(round.chain.begin(), round.chain.end(),
                                                    [&](RouteId id) { return rig.in().at(id).destination == rig.section("IАП"); }),
              "the interlocking's own choice goes round track IА: " + names(rig.in(), round.chain));
        // The far throat occupied: no way is free, and the best one says why.
        occupy(rig, "2СП", true);
        occupy(rig, "IАП", false);
        refused = rig.command(far(rig, "Н", "Пр-I-1"));
        check(refused.outcome == Outcome::refused && rig.why(refused) == "маршрут НI → перегон: секция 2СП занята" && rig.st().routes.empty(),
              "the far throat occupied: " + rig.why(refused));
        occupy(rig, "2СП", false);
        // A reception from the other side onto the middle track.
        const auto hostile = rig.command(rig.route("Ч", "IАП"));
        check(hostile.outcome == Outcome::done || hostile.reasons.size() > 0, "Ч → IАП is asked");
        if (hostile.outcome == Outcome::done) {
            rig.run(30);
            const auto before = rig.st().routes.size();
            refused = rig.command(ask);
            check(refused.outcome == Outcome::refused && rig.st().routes.size() == before && rig.why(refused).find("маршрут НМ1 → IАП: ") != std::string::npos,
                  "a hostile route over the middle: " + rig.why(refused));
            check(rig.st().sections[ix(rig.section("НП"))].locked_by == RouteInstanceId::none, "the near route is not locked either");
        }
        // The far route set already, by hand: the refusal names it once.
        {
            Rig own(line, with(), at);
            own.run(2);
            check(own.command(own.route("НI", "Пр-I-1")).outcome == Outcome::done, "НI → the stretch is set by hand");
            own.run(10);
            const auto held_by_hand = own.command(far(own, "Н", "Пр-I-1"));
            check(held_by_hand.outcome == Outcome::refused && own.st().routes.size() == 1 && own.why(held_by_hand) == "маршрут НI → перегон уже задан от сигнала НI",
                  "the far route set by hand: " + own.why(held_by_hand));
        }
        // Shunting and auto working have no compound routes.
        auto odd = far(rig, "НМ1", "Пр-I-1");
        odd.auto_working = true;
        check(rig.command(odd).reasons.front().code == ReasonCode::not_built, "no auto working for it");
        odd = far(rig, "НМ1", "Пр-I-1");
        odd.kind = RouteKind::shunting;
        check(rig.command(odd).reasons.front().code == ReasonCode::not_built, "no shunting one");
    }
    // The cancel from a middle signal: that route and the ones after it; the one before stays.
    {
        Rig rig(line, with(), at);
        rig.run(2);
        const auto set = rig.command(far(rig, "Н", "Пр-I-1"));
        rig.run(40);
        const auto ids = rig.st().chain(set.instance);
        check(ids.size() == 3 && rig.shown("Н") == Aspect::green, "set again");
        if (ids.size() == 3) {
            check(describe(CommandBody{CancelRoute{ids[1]}}, rig.in(), rig.st()) == "Отмена маршрута НМ1 → перегон через НI",
                  "the cancel names what goes: " + describe(CommandBody{CancelRoute{ids[1]}}, rig.in(), rig.st()));
            (void)rig.command(CancelRoute{ids[1]});
            check(rig.shown("НМ1") == Aspect::red && rig.shown("НI") == Aspect::red && rig.shown("Н") == Aspect::yellow, "НМ1 and НI are closed, Н warns of it");
            rig.run(static_cast<int>(rig.sim->world().settings().cancel_free) + 3);
            const auto* near = rig.st().instance(ids[0]);
            check(rig.st().routes.size() == 1 && near && near->next == RouteInstanceId::none && near->phase == Phase::open, "the near route stands alone");
        }
    }
    // Under a train: the used one is the train's, the rest is cancelled by its own signal and its own delay.
    {
        auto scenario = with();
        sim::TrainPlan train;
        train.number = "2001";
        train.kind = 1;
        train.dir = +1;
        train.at_s = 1;
        train.length_m = 200;
        train.speed_kmh = 60;
        scenario.trains.push_back(train);
        Rig rig(line, scenario, at);
        rig.run(2);
        const auto set = rig.command(far(rig, "Н", "Пр-I-1"));
        const auto ids = rig.st().chain(set.instance);
        const auto occupied = [&](const char* name) { return rig.st().sections[ix(rig.section(name))].occupancy == Occupancy::occupied; };
        for (int i = 0; i < 12000 && !occupied("1СП"); ++i) rig.run(1);
        check(occupied("1СП") && ids.size() == 3, "the train is in the near throat");
        if (ids.size() == 3) {
            const auto refused = rig.command(CancelRoute{ids[0]});
            check(refused.outcome == Outcome::refused && refused.reasons.front().code == ReasonCode::route_in_use, "the route under the train is not cancelled: " + rig.why(refused));
            for (int i = 0; i < 12000 && !occupied("IП"); ++i) rig.run(1);
            check(rig.st().instance(ids[1]) && rig.st().instance(ids[1])->phase == Phase::open, "the train before НМ1, НМ1 open");
            const auto rest = rig.command(CancelRoute{ids[1]});
            check(rest.outcome == Outcome::done, "the rest is cancelled by НМ1: " + rig.why(rest));
            const auto* middle = rig.st().instance(ids[1]);
            const auto* last = rig.st().instance(ids[2]);
            const auto& settings = rig.sim->world().settings();
            check(middle && last && middle->timer_until == rig.st().tick + settings.cancel_train && last->timer_until == rig.st().tick + settings.cancel_free,
                  "each with the time delay of its own approach");
        }
    }
    // The whole way run through: the pieces go one after another, nothing is left.
    {
        auto scenario = with();
        sim::TrainPlan train;
        train.number = "2003";
        train.kind = 1;
        train.dir = +1;
        train.at_s = 1;
        train.length_m = 200;
        train.speed_kmh = 60;
        scenario.trains.push_back(train);
        Rig rig(line, scenario, at);
        rig.run(2);
        check(rig.command(far(rig, "Н", "Пр-I-1")).outcome == Outcome::done, "set for the train");
        bool gone = false, linked = true;
        for (int i = 0; i < 30000 && !gone; ++i) {
            rig.run(1);
            for (const auto& inst : rig.st().routes) linked = linked && (inst.next == RouteInstanceId::none || rig.st().instance(inst.next));
            gone = rig.sim->trains().empty() && rig.sim->waiting().empty();
        }
        check(gone && linked, "the train has gone through; no link leads to a route that has ended");
        check(rig.st().routes.empty() && held(rig) == 0, "everything is released behind it");
    }
    // The queue: the server's command waits whole, in one piece, and is set whole.
    {
        Rig rig(line, with(), at);
        rig.run(2);
        occupy(rig, "2СП", true);
        auto ask = far(rig, "Н", "Пр-I-1");
        ask.source = "сервер: поезд № 2001";
        const auto asked = rig.command(ask, {}, 0, &server);
        auto ids = rig.st().chain(asked.instance);
        check(asked.outcome == Outcome::queued && ids.size() == 3 && held(rig) == 0, "the server's compound route waits, nothing of it is locked: " + rig.why(asked));
        for (const auto id : ids) {
            const auto* inst = rig.st().instance(id);
            check(inst && inst->phase == Phase::waiting && inst->source == ask.source && describe(inst->why, rig.in(), &rig.st()) == "маршрут НI → перегон: секция 2СП занята",
                  "each of its routes waits for the same");
        }
        const auto twice = rig.command(ask, {}, 0, &server);
        check(twice.outcome == Outcome::refused && twice.reasons.back().code == ReasonCode::route_already_queued, "it is not queued twice: " + rig.why(twice));
        // Taken out of the queue by its first route: all of it.
        (void)rig.command(CancelRoute{asked.instance}, {}, 0, &server);
        check(rig.st().routes.empty(), "its first route taken out of the queue takes all of them");
        const auto again = rig.command(ask, {}, 0, &server);
        ids = rig.st().chain(again.instance);
        occupy(rig, "2СП", false);
        rig.run(1);
        bool locked = ids.size() == 3;
        for (const auto id : ids) locked = locked && rig.st().instance(id) && rig.st().instance(id)->phase != Phase::waiting;
        check(locked, "the throat free: all three are locked together");
        rig.run(40);
        check(rig.shown("Н") == Aspect::green, "and Н opens green");
        // A person's command is not queued (rules 11).
        Rig own(line, with(), at);
        own.run(2);
        occupy(own, "2СП", true);
        check(own.command(far(own, "Н", "Пр-I-1")).outcome == Outcome::refused && own.st().routes.empty(), "a console's one is refused, not queued");
    }
    // A session with it is recorded and played again to its hash; a snapshot in the middle reads back.
    {
        Rig rig(line, {}, at);
        rig.run(3);
        sim::SimAction on;
        on.kind = sim::SimAction::Kind::compound;
        on.object = at;
        rig.sim->act(on);
        rig.run(2);
        check(rig.st().stations[ix(rig.in().station(at))].compound, "the trainer's action sets it");
        auto ask = far(rig, "Н", "Пр-I-1");
        ask.chain = rig.sim->world().preview(ask).chain;
        check(rig.command(ask).outcome == Outcome::done, "a compound route in a recorded session");
        rig.run(5);
        const auto value = state_value(rig.st(), rig.in());
        State back;
        const auto error = state_from(value, rig.in(), back);
        check(error.empty() && back == rig.st(), "the state with its links reads back: " + error);
        rig.run(60);
        const auto text = sim::write_recording(sim::make_recording(*rig.sim, "compound"), *rig.sim);
        const auto read = sim::read_recording(text, *line);
        check(read.ok(), "the recording reads: " + read.error);
        if (read.ok()) {
            const auto played = sim::replay(*read.recording, line);
            check(played.ok() && played.matches, "and plays to its hash");
        }
    }
    // An older console (level 5): the routes one each by itself, no setting, its hash right. One of level 6
    // (before the three yellows of level 7) has the compound route whole.
    for (const int level : {5, 6, console_level}) {
        Rig rig(line, with(), at);
        sim::SeatOf seat;
        seat.user = sim::player_user;
        seat.session = 1;
        seat.level = level;
        sim::LocalSession session(*rig.sim, Role::dsp, rig.in().station(at), std::move(seat));
        Mirror mirror;
        mirror.infra = line->infra;
        std::vector<Reply> replies;
        int digests = 0;
        const auto run = [&](int ticks) {
            for (int i = 0; i < ticks; ++i) {
                session.on_step(rig.sim->step());
                std::vector<Message> messages;
                session.poll(messages);
                for (auto& m : messages) {
                    if (const auto* s = std::get_if<Snapshot>(&m)) mirror.apply(*s);
                    else if (const auto* c = std::get_if<Changes>(&m)) check(mirror.apply(*c), "the changes follow one another");
                    else if (const auto* d = std::get_if<Digest>(&m)) {
                        ++digests;
                        check(mirror.check(*d), "the console's copy agrees with the server's hash (level " + std::to_string(level) + ")");
                    } else if (const auto* r = std::get_if<Reply>(&m)) replies.push_back(*r);
                }
            }
        };
        run(2);
        const auto set = rig.sim->submit(server, far(rig, "Н", "Пр-I-1"));
        (void)set;
        run(120);
        const bool today = level >= 6;
        const bool linked = std::any_of(mirror.state.routes.begin(), mirror.state.routes.end(), [](const RouteInstance& r) { return r.next != RouteInstanceId::none; });
        check(mirror.valid && mirror.state.routes.size() == 3 && linked == today && mirror.state.stations[0].compound == today && digests > 0,
              (today ? "a console has the compound route (level " : "an older console has three routes and nothing of the rest (level ") + std::to_string(level) + ")");
        // Its cancel at Н takes the others with it: the rule is the server's.
        for (const auto& inst : mirror.state.routes)
            if (rig.in().at(inst.route).start == rig.signal("Н")) (void)session.send(CancelRoute{inst.id});
        run(80);
        check(rig.st().routes.empty() && mirror.valid && mirror.state.routes.empty(), "a cancel at Н from it cancels all three");
    }
    // The wire: the command and the preview's answer there and back.
    {
        Rig rig(line, with(), at);
        auto ask = far(rig, "Н", "Пр-I-1");
        ask.chain = find_chains(rig.in(), ask.start, SignalId::none, ask.end.section).front();
        Command command, back;
        command.body = ask;
        const auto error = command_from(command_value(command, rig.in()), rig.in(), back);
        const auto* got = std::get_if<SetRoute>(&back.body);
        check(error.empty() && got && got->compound && got->chain == ask.chain, "the command reads back: " + error);
        command.body = rig.route("Н", "IП");
        const auto plain = canonical_text(command_value(command, rig.in()));
        check(plain.find("compound") == std::string::npos && plain.find("chain") == std::string::npos, "a plain command is written as before");
        PreviewAnswer answer{7, ask.chain.front(), {Reason{ReasonCode::section_occupied, ref(rig.section("IАП")), {}, -1, true, ask.chain[1]}}, ask.chain};
        wire::Type type{};
        std::string text;
        Message there;
        check(wire::encode(Message{answer}, rig.in(), type, text), "the answer is a message");
        const auto wrong = wire::decode(type, text, rig.in(), there);
        const auto* same = std::get_if<PreviewAnswer>(&there);
        check(wrong.empty() && same && same->chain == answer.chain && same->reasons == answer.reasons, "and reads back with its way: " + wrong);
    }
}

// Rules 18: the three yellows of a reception onto a part of a track, up to the signal that divides it
// (Infrastructure::three_yellows). On the line with two parks, Н → IП marked: straight, НМ1 at its end.
void test_three_yellows(const std::shared_ptr<const sim::Line>& plain) {
    if (!plain) return;
    const std::string at = "Парковая";
    auto infra = std::make_shared<Infrastructure>(*plain->infra);
    infra->three_yellows.push_back({infra->signal(at + ":Н"), infra->section(at + ":IП")});
    infra->finish();
    check(infra->hash == plain->infra->hash, "the mark is not in the line's hash: an older console takes the line");
    auto marked = std::make_shared<sim::Line>(*plain);
    marked->infra = infra;
    const std::shared_ptr<const sim::Line> line = marked;
    for (const auto& r : infra->routes)
        check(r.three_yellows == (r.kind == RouteKind::train && r.start == infra->signal(at + ":Н") && r.destination == infra->section(at + ":IП")),
              "the mark is on its routes alone: " + r.name);
    SignalId pre = SignalId::none;
    for (std::size_t i = 0; i < infra->signals.size(); ++i)
        if (infra->signals[i].kind == SignalKind::block && !infra->signals[i].als_only && infra->signals[i].next == infra->signal(at + ":Н")) pre = static_cast<SignalId>(i);
    check(pre != SignalId::none, "a block signal stands before Н");
    if (pre == SignalId::none) return;
    const auto before = [&](const Rig& rig) { return rig.st().signals[ix(pre)].shown; };
    {
        // The line without the mark: one yellow, as rules 17 have it.
        Rig rig(plain, {}, at);
        rig.run(2);
        (void)rig.command(rig.route("Н", "IП"));
        rig.run(60);
        check(rig.shown("Н") == Aspect::yellow && before(rig) == Aspect::green, "no mark: one yellow straight, the green before it");
    }
    {
        Rig rig(line, {}, at);
        rig.run(2);
        const auto set = rig.command(rig.route("Н", "IП"));
        check(set.outcome == Outcome::done, "Н → IП is set: " + rig.why(set));
        rig.run(60);
        check(rig.shown("Н") == Aspect::three_yellow, "up to the closed НМ1: three yellows, the way straight or not");
        check(before(rig) == Aspect::yellow_flashing, "the signal before it: the yellow flashing");
        check(rig.said("три жёлтых"), "the journal says so");
        State back;
        const auto error = state_from(state_value(rig.st(), rig.in()), rig.in(), back);
        check(error.empty() && back == rig.st(), "the state with it reads back: " + error);
        // НМ1 opens: what a straight reception shows; it closes: the three yellows again.
        const auto on = rig.command(rig.route("НМ1", "IАП"));
        rig.run(60);
        check(rig.shown("НМ1") == Aspect::yellow && rig.shown("Н") == Aspect::green && before(rig) == Aspect::green, "НМ1 open: the green on Н, as before");
        (void)rig.command(CancelRoute{on.instance});
        rig.run(1);
        check(rig.shown("НМ1") == Aspect::red && rig.shown("Н") == Aspect::three_yellow, "НМ1 closed: three yellows again");
    }
    {
        Rig rig(line, {}, at);
        rig.run(2);
        (void)rig.command(rig.route("Н", "3П"));
        rig.run(60);
        check(rig.shown("Н") == Aspect::two_yellow, "onto a track the mark does not name: two yellows, a route signal at its end or not");
    }
    // The consoles by their level: before level 7 two yellows, every digest right.
    check(state_level == 7 && for_level(6, Aspect::three_yellow) == Aspect::two_yellow && for_level(1, Aspect::three_yellow) == Aspect::two_yellow &&
              for_level(7, Aspect::three_yellow) == Aspect::three_yellow,
          "the three yellows are words of level 7");
    for (const int level : {1, 5, 6, console_level}) {
        Rig rig(line, {}, at);
        sim::SeatOf seat;
        seat.user = sim::player_user;
        seat.session = 1;
        seat.level = level;
        sim::LocalSession session(*rig.sim, Role::dsp, rig.in().station(at), std::move(seat));
        Mirror mirror;
        mirror.infra = plain->infra; // an older console has the line without the mark
        int digests = 0;
        const auto run = [&](int ticks) {
            for (int i = 0; i < ticks; ++i) {
                session.on_step(rig.sim->step());
                std::vector<Message> messages;
                session.poll(messages);
                for (auto& m : messages) {
                    if (const auto* s = std::get_if<Snapshot>(&m)) mirror.apply(*s);
                    else if (const auto* c = std::get_if<Changes>(&m)) check(mirror.apply(*c), "the changes follow one another");
                    else if (const auto* d = std::get_if<Digest>(&m)) {
                        ++digests;
                        check(mirror.check(*d), "the copy agrees with the server's hash (level " + std::to_string(level) + ")");
                    }
                }
            }
        };
        run(2);
        (void)session.send(rig.route("Н", "IП"));
        run(120);
        const auto shown = mirror.state.signals[ix(rig.signal("Н"))].shown;
        check(mirror.valid && digests > 0 && rig.shown("Н") == Aspect::three_yellow && shown == (level >= 7 ? Aspect::three_yellow : Aspect::two_yellow),
              level >= 7 ? "this program's console has three yellows" : "an older console has two (level " + std::to_string(level) + ")");
    }
    // The lenses its picture needs: a third yellow where the mast's own set has fewer.
    {
        auto lit = std::make_shared<Infrastructure>(*infra);
        const auto id = lit->signal(at + ":Н");
        const auto lenses = [&](const std::string& own) {
            lit->signals[ix(id)].lenses = own;
            return lenses_shown(*lit, id);
        };
        check(lenses("ЖЖКЖ") == "ЖЖКЖ" && lenses("ЖЗКЖ") == "ЖЗКЖЖ" && lenses("ЖЗК") == "ЖЗКЖЖ" && lenses("").empty(), "three yellow lenses where the route shows them");
        lit->three_yellows.clear();
        lit->finish();
        check(lenses("ЖЗК") == "ЖЗКЖ" && lenses("ЖЗКЖ") == "ЖЗКЖ", "without the mark two, as before (Н → 3П is over a minus)");
    }
}

// Cars (rules 12, format 2): left standing by a train, stood before by a move, coupled to, taken to
// another track by the headshunt and left there.
void test_cars() {
    const auto loaded = sim::load_line(std::filesystem::path(OPENRTS_SOURCE_DIR "/arm/demo/sim-yard.json5"));
    check(loaded.ok(), "the line with the district station reads: " + loaded.error);
    if (!loaded.ok()) return;
    const auto& line = loaded.line;
    const std::string at = "Кленовая";
    using K = sim::SimAction::Kind;
    const auto train = [](const Rig& rig, const char* number) -> const sim::Train* {
        for (const auto& t : rig.sim->trains())
            if (t.number == number) return &t;
        return nullptr;
    };
    const auto occupied = [](const Rig& rig, const char* name) { return rig.st().sections[ix(rig.section(name))].occupancy == Occupancy::occupied; };
    const auto stands_on = [&](const Rig& rig, const char* number, const char* name) {
        const auto* t = train(rig, number);
        return t && t->speed_mm_s == 0 && rig.in().edges[t->edges.front()].section == rig.section(name) &&
               rig.in().edges[t->edges.back()].section == rig.section(name);
    };
    const auto uncouple = [](Rig& rig, const char* number, int cars, int side) {
        sim::SimAction a;
        a.kind = K::uncouple_train;
        a.number = number;
        a.cars = cars;
        a.side = static_cast<std::int8_t>(side);
        rig.sim->act(a);
        rig.run(1);
    };
    const auto word = [](Rig& rig, K kind, const char* number, bool on = true) {
        sim::SimAction a;
        a.kind = kind;
        a.number = number;
        a.on = on;
        rig.sim->act(a);
        rig.run(1);
    };
    const auto wait = [](Rig& rig, int ticks, const auto& done) {
        for (int i = 0; i < ticks; ++i) {
            if (done()) return true;
            rig.run(1);
        }
        return done();
    };
    {
        sim::Scenario scenario;
        scenario.controls.push_back({at, Control::dsp, sim::player_user});
        for (const auto& plan : line->scenario.trains)
            if (plan.number == "2003" || plan.number == "М51") scenario.trains.push_back(plan);
        check(scenario.trains.size() == 2, "the file has 2003 and М51");
        // Tasks: the train gone; the cars on track 11 and track 9 free (asked by a second after the start:
        // late); the unit back on the headshunt, counted only after that; ten cars standing on track 9.
        check(line->scenario.tasks.size() == 5, "the file's morning has its five tasks");
        {
            sim::Task gone, moved, home, left;
            gone.text = "t1";
            gone.gone = "2003";
            moved.text = "t2";
            moved.cars_on = at + ":11П";
            moved.cars = 10;
            moved.free = at + ":9П";
            moved.by_s = scenario.start_s + 1;
            home.text = "t3";
            home.train = "М51";
            home.train_on = at + ":13П";
            home.after = 2;
            left.text = "t4";
            left.cars_on = at + ":9П";
            left.cars = 10;
            scenario.tasks = {gone, moved, home, left};
        }
        Rig rig(line, scenario, at);
        rig.run(5);
        check(rig.sim->tasks().size() == 4 && rig.sim->tasks_done() == std::vector<Tick>(4, 0),
              "no task is done at the start (the unit stands on the headshunt, but its task waits for the second)");
        const auto* t = train(rig, "2003");
        check(t && t->cars == 41 && t->ahead == 0 && t->cars_mm == 580000 && t->loco, "2003 stands on track 9 with 41 cars behind its locomotive");
        // What cannot be done is said, and nothing changes.
        uncouple(rig, "2003", 50, -1);
        check(rig.said("с этого конца 41 ваг., а не 50"), "more cars than it has are not uncoupled");
        uncouple(rig, "2003", 5, +1);
        check(rig.said("с этого конца нет вагонов"), "nor cars from the locomotive's end");
        check(rig.sim->trains().size() == 2, "the trains are as they were");
        // The ten at its tail stay on the track.
        uncouple(rig, "2003", 10, -1);
        t = train(rig, "2003");
        const auto* cut = train(rig, "В1");
        check(cut && !cut->loco && cut->cars == 10 && cut->length_mm == 141460 && cut->cars_mm == cut->length_mm, "ten cars stand as В1");
        check(t && t->cars == 31 && t->length_mm == 600000 - 141460 && t->cars_mm == 580000 - 141460, "2003 has 31 cars left");
        check(rig.said("отцеплено 10 ваг. слева, они стоят как В1"), "and the protocol says so");
        rig.run(2);
        const auto* mark = rig.st().train_in(rig.section("9П"));
        check(mark != nullptr && rig.st().trains.size() == 3, "the interlocking sees three: the train, the cars, the unit");
        for (const auto& m : rig.st().trains)
            if (m.number == "В1") check(m.dir == 0 && m.kind == 3 && m.standing, "the cars run no way");
        word(rig, K::hold_train, "В1");
        word(rig, K::reverse_train, "В1");
        check(rig.said("вагоны В1 стоят без локомотива: команды им не даются"), "cars obey no command");
        // The train leaves, the cars hold the track.
        const auto set = rig.command(rig.route("Н9", "Пр-I-1"));
        check(set.outcome == Outcome::done, "Н9 → Ивовая is set: " + rig.why(set));
        check(wait(rig, 30000, [&] { return train(rig, "2003") == nullptr; }), "2003 leaves the line with its 31 cars");
        check(occupied(rig, "9П") && rig.sim->trains().size() == 2, "track 9 stays occupied by the cars");
        const auto refused = rig.command(rig.route("Н", "9П"));
        check(refused.outcome == Outcome::refused, "and no train is received onto it");
        // The unit comes for them from the headshunt: a shunting route onto the occupied track, a stop 10 m
        // before the cars.
        const auto in9 = rig.command(rig.route("М7", "9П", RouteKind::shunting));
        check(in9.outcome == Outcome::done, "М7 → 9 is set onto the occupied track: " + rig.why(in9));
        check(wait(rig, 9000, [&] { return stands_on(rig, "М51", "9П") && rig.st().instance(in9.instance) == nullptr; }),
              "М51 stands on track 9, its route used and released");
        const auto* unit = train(rig, "М51");
        cut = train(rig, "В1");
        if (unit && cut && unit->edges.front() == cut->edges.back() && unit->dir == cut->dir) {
            const auto gap = static_cast<std::int64_t>(cut->head_mm) - cut->length_mm - unit->head_mm;
            check(gap >= 10000 && gap <= 10400, "10 m before the cars (" + std::to_string(gap) + " mm)");
        } else {
            check(false, "М51 and the cars are on one piece of track 9");
        }
        check(rig.said("поезд М51 остановился перед вагонами В1: до них 10 м"), "the shunter reports the stop before the cars");
        rig.run(100);
        check(stands_on(rig, "М51", "9П") && rig.sim->trains().size() == 2, "and it stands there until told to couple");
        // «Прицепка».
        word(rig, K::couple_train, "М51");
        check(wait(rig, 600, [&] { return rig.sim->trains().size() == 1; }), "told to couple, it runs up and the two are one train");
        unit = train(rig, "М51");
        check(unit && unit->cars == 10 && unit->ahead == 10 && unit->length_mm == 40000 + 141460 && !unit->coupling && unit->speed_mm_s == 0,
              "М51 with ten cars before it");
        check(rig.said("поезд М51 сцеплен с вагонами В1: в составе теперь 10 ваг."), "the protocol says so");
        // A snapshot with cars comes back the same.
        {
            const auto text = sim::write_snapshot(*rig.sim);
            std::string error;
            const auto copy = sim::read_snapshot(text, line, error);
            check(copy != nullptr && copy->hash() == rig.sim->hash() && sim::write_snapshot(*copy) == text, "a snapshot with cars restores to the same state: " + error);
        }
        // To the headshunt, round, and onto track 11.
        word(rig, K::reverse_train, "М51");
        unit = train(rig, "М51");
        check(unit && unit->dir == -1 && unit->ahead == 0, "turned round, the cars are behind the locomotive");
        const auto out = rig.command(rig.route("Ч9", "13П", RouteKind::shunting));
        check(out.outcome == Outcome::done, "Ч9 → 13 is set: " + rig.why(out));
        check(wait(rig, 12000, [&] { return stands_on(rig, "М51", "13П") && !occupied(rig, "9П") && rig.st().instance(out.instance) == nullptr; }),
              "the unit pulls the ten cars onto the headshunt, track 9 is free");
        word(rig, K::reverse_train, "М51");
        const auto in11 = rig.command(rig.route("М7", "11П", RouteKind::shunting));
        check(in11.outcome == Outcome::done, "М7 → 11 is set: " + rig.why(in11));
        check(wait(rig, 12000, [&] { return stands_on(rig, "М51", "11П") && !occupied(rig, "13П") && rig.st().instance(in11.instance) == nullptr; }),
              "and pushes them onto track 11");
        // A moving train is not uncoupled; a standing one leaves the cars and cannot run on over them.
        uncouple(rig, "М51", 10, +1);
        cut = train(rig, "В2");
        unit = train(rig, "М51");
        check(cut && cut->cars == 10 && cut->length_mm == 141460 && unit && unit->cars == 0 && unit->length_mm == 40000, "the ten cars stand on track 11 as В2");
        const auto head = unit ? unit->head_mm : 0;
        rig.run(100);
        unit = train(rig, "М51");
        check(unit && unit->head_mm == head && unit->speed_mm_s == 0, "the unit stands at them");
        word(rig, K::reverse_train, "М51");
        const auto home = rig.command(rig.route("Ч11", "13П", RouteKind::shunting));
        check(home.outcome == Outcome::done, "Ч11 → 13 is set: " + rig.why(home));
        check(wait(rig, 12000, [&] { return stands_on(rig, "М51", "13П") && rig.st().instance(home.instance) == nullptr; }), "the unit goes back to the headshunt");
        check(occupied(rig, "11П") && !occupied(rig, "9П") && rig.sim->trains().size() == 2, "the cars are on track 11, track 9 is free");
        {
            const auto& done = rig.sim->tasks_done();
            check(done[0] != 0 && done[1] != 0 && done[2] != 0 && done[3] != 0, "the four tasks are done");
            check(done[3] < done[0] && done[0] < done[1] && done[1] < done[2], "in the order of the work: the cars left, the train gone, the cars moved, the unit home");
            check(rig.said("задание 4 выполнено: t4") && rig.said("задание 1 выполнено: t1") && rig.said("задание 3 выполнено: t3"), "the protocol says each");
            check(rig.said("задание 2 выполнено позже срока: t2"), "and a task done after its time is said to be late");
            const auto state = sim::trainer_state(*rig.sim);
            sim::TrainerState back;
            const auto error = sim::trainer_from(sim::trainer_text(state, rig.in()), rig.in(), back);
            check(error.empty() && back.tasks == state.tasks && back.tasks.size() == 4 && back.tasks[1].done == done[1], "the tasks reach a console as they are: " + error);
        }
        // The session is a recording of the format in force (the cars came with format 2) and plays to its hash.
        const auto file = sim::write_recording(sim::make_recording(*rig.sim, "cars"), *rig.sim);
        check(file.find("format: " + std::to_string(format_version)) != std::string::npos && file.find("\"uncouple\"") != std::string::npos &&
                  file.find("\"couple\"") != std::string::npos,
              "the recording is of the format in force and has the cars' actions");
        const auto read = sim::read_recording(file, *line);
        check(read.ok(), "the recording reads: " + read.error);
        if (read.ok()) {
            const auto played = sim::replay(*read.recording, line);
            check(played.ok() && played.matches, "and plays to its hash");
        }
    }
    {
        // Another train is a wall too: the unit told to couple stands at it and does not take it.
        sim::Scenario scenario;
        scenario.controls.push_back({at, Control::dsp, sim::player_user});
        for (const auto& plan : line->scenario.trains)
            if (plan.number == "М51") scenario.trains.push_back(plan);
        sim::TrainPlan other;
        other.number = "М54";
        other.kind = 3;
        other.dir = +1;
        other.where = at + ":7П";
        other.length_m = 60;
        other.speed_kmh = 40;
        other.held = true;
        scenario.trains.push_back(other);
        Rig rig(line, scenario, at);
        rig.run(5);
        word(rig, K::couple_train, "М51");
        const auto in7 = rig.command(rig.route("М7", "7П", RouteKind::shunting));
        check(in7.outcome == Outcome::done, "М7 → 7 is set onto the track of М54: " + rig.why(in7));
        check(wait(rig, 9000, [&] { return stands_on(rig, "М51", "7П") && rig.said("у того свой локомотив"); }), "М51 runs up to М54 and is told why it does not couple");
        const auto* unit = train(rig, "М51");
        check(rig.sim->trains().size() == 2 && unit && !unit->coupling && unit->cars == 0, "the two stay two trains");
    }
    {
        // The driver's order: so many cars on and stand. М51 on the headshunt, turned to its buffer.
        sim::Scenario scenario;
        scenario.controls.push_back({at, Control::dsp, sim::player_user});
        for (const auto& plan : line->scenario.trains)
            if (plan.number == "М51") scenario.trains.push_back(plan);
        Rig rig(line, scenario, at);
        rig.run(5);
        word(rig, K::hold_train, "М51");
        word(rig, K::reverse_train, "М51");
        const auto* unit = train(rig, "М51");
        const auto from = unit ? unit->head_mm : 0;
        const auto order = [&](int cars) {
            sim::SimAction a;
            a.kind = K::order_train;
            a.number = "М51";
            a.cars = cars;
            rig.sim->act(a);
            rig.run(1);
        };
        order(5);
        unit = train(rig, "М51");
        check(unit && !unit->held && unit->order_mm > 0, "the order lets the held unit go");
        check(wait(rig, 1200, [&] { return rig.said("поезд М51 проехал, сколько было сказано, и стоит"); }), "it runs five cars on and reports");
        unit = train(rig, "М51");
        const auto run = unit && unit->edges.size() == 1 ? unit->head_mm - from : 0;
        check(unit && unit->held && unit->speed_mm_s == 0 && unit->order_mm == 0 && run >= 70000 - 300 && run <= 70000,
              "70 m on, and it stands held (" + std::to_string(run) + " mm)");
        // An order called off: it stands where the signals and the track's end stop it, not held.
        order(40);
        order(0);
        unit = train(rig, "М51");
        check(unit && unit->order_mm == 0 && !unit->held, "an order called off leaves the unit free");
        order(3);
        rig.run(20);
        std::string error;
        const auto copy = sim::read_snapshot(sim::write_snapshot(*rig.sim), line, error);
        check(copy != nullptr && copy->hash() == rig.sim->hash(), "a snapshot with an order under way restores to the same state: " + error);
    }
    std::printf("signalling: cars: left standing, coupled to, moved by the headshunt; the driver's order\n");
}

} // namespace

// Format 3: a scenario with `dynamics` runs its trains as trains (the line's speed limits and grades,
// each train's own strength), by a timetable's times (sim/timetable_line.hpp).
void test_dynamics(const std::shared_ptr<const sim::Line>& base) {
    namespace tt = openrts::timetables;
    const auto& in = *base->infra;
    // The line with speeds and grades of its own: 40 km/h over the middle block of Берёзово — Липовая's
    // odd track, the whole stretch rising 8 per mille the odd way.
    auto own = std::make_shared<sim::Line>(*base);
    auto profile = std::make_shared<LineProfile>();
    profile->edges.resize(in.edges.size());
    const auto slow = in.section("Берёзово — Липовая:I:3");
    check(slow != SectionId::none, "the line has the block Берёзово — Липовая:I:3");
    const std::int32_t forty = tt::mm_s_of_kmh(40);
    for (const auto e : in.at(slow).edges)
        for (auto& way : profile->edges[e].limits)
            for (auto& steps : way) steps.push_back({0, forty});
    const auto stretch = in.stretch("Берёзово — Липовая");
    for (const auto& track : in.at(stretch).tracks)
        for (const auto section : track.sections)
            for (const auto e : in.at(section).edges) profile->edges[e].grades.push_back({0, 8000});
    profile->finish();
    check(!profile->hash.empty(), "a profile has its hash");
    own->profile = profile;
    const std::shared_ptr<const sim::Line> line = own;

    // The line as the timetables see it: the file's own running times.
    std::vector<sim::DataIssue> issues;
    const auto model = sim::line_model(*line, &issues);
    check(model.stations.size() == 4 && model.stretches.size() == 3, "the timetables' line has the four stations");
    check(model.stretches[0].norms[0][0].run_s == 300 && model.stretches[0].norms[1][1].run_s == 420, "its running times are the line's file's");
    check(std::none_of(issues.begin(), issues.end(), [](const sim::DataIssue& i) { return i.serious; }), "the trainer's line lacks nothing serious");

    // A timetable's trains as the trainer's plans.
    tt::Timetable timetable;
    tt::Train through; // from the line's end, a stop at Берёзово, its run ends at Липовая
    through.number = "6001";
    through.calls = {{"Сосновка", "", -1, 8 * 3600 + 600, tt::CallKind::pass, 0, {}},
                     {"Берёзово", "", 8 * 3600 + 1020, 8 * 3600 + 1200, tt::CallKind::passenger, 30, {}},
                     {"Липовая", "", 8 * 3600 + 1800, -1, tt::CallKind::passenger, 0, {}}};
    tt::Train starts; // stands at Берёзово and leaves it the even way
    starts.number = "2002";
    starts.calls = {{"Берёзово", "", -1, 8 * 3600 + 900, tt::CallKind::technical, 0, {}}, {"Сосновка", "", -1, 8 * 3600 + 1500, tt::CallKind::pass, 0, {}}};
    tt::Train early; // before the session
    early.number = "2004";
    early.calls = {{"Кедровая", "", -1, 7 * 3600, tt::CallKind::pass, 0, {}}, {"Сосновка", "", -1, 7 * 3600 + 1800, tt::CallKind::pass, 0, {}}};
    timetable.trains = {through, starts, early};
    std::vector<std::string> notes;
    const auto plans = sim::plans_of(*line, model, timetable, 8 * 3600, &notes);
    check(plans.size() == 2 && notes.size() == 1 && notes[0].find("2004") != std::string::npos, "a train that left before the session is told of and not run");
    const auto plan_of = [&](const std::string& number) {
        for (const auto& p : plans)
            if (p.number == number) return p;
        return sim::TrainPlan{};
    };
    const auto p6001 = plan_of("6001"), p2002 = plan_of("2002");
    check(p6001.kind == 2 && p6001.dir == +1 && p6001.where.empty() && p6001.at_s > 300 && p6001.at_s < 600,
          "6001 comes from the line's end in time for Сосновка: at " + std::to_string(p6001.at_s) + " s");
    check(p6001.stops.size() == 3 && p6001.stops[0].pass && p6001.stops[1].arrive_s == 1020 && p6001.stops[1].depart_s == 1200 && p6001.stops[2].end,
          "its stops carry the timetable's times, the last one ends its run");
    check(p2002.kind == 1 && p2002.dir == -1 && !p2002.where.empty() && p2002.at_s == 600 && p2002.stops[0].depart_s == 900,
          "2002 stands on a track of Берёзово five minutes before it leaves: " + p2002.where);
    check(sim::planned_times(*line, p6001).size() == 3 && sim::planned_times(*line, p6001)[1].arrival_s == 1020, "the card's plan is the timetable's own times");

    // The scenario there and back.
    sim::Scenario scenario;
    scenario.start_s = 8 * 3600;
    scenario.dynamics = true;
    scenario.profile = profile->hash;
    scenario.controls = {{"Берёзово", Control::nobody, 0}};
    scenario.trains = plans;
    {
        sim::Scenario back;
        const auto error = sim::scenario_from(sim::scenario_value(scenario), back);
        check(error.empty() && back.dynamics && back.profile == scenario.profile && back.trains == scenario.trains, "a scenario of format 3 reads back whole: " + error);
    }
    // A freight train of its own through the slow block.
    sim::TrainPlan freight;
    freight.number = "2001";
    freight.kind = 1;
    freight.dir = +1;
    freight.at_s = 5;
    freight.length_m = 650;
    freight.speed_kmh = 80;
    scenario.trains.insert(scenario.trains.begin(), freight);

    Rig rig(line, scenario);
    check(rig.sim->dynamics(), "the session runs its trains as trains");
    std::int32_t fastest = 0, in_slow = 0, on_rise = 0, on_level = 0;
    int over = 0;
    std::string over_at;
    bool gone_6001 = false, ended = false;
    Tick left_berezovo = 0, left_2002 = 0;
    for (int i = 0; i < 26000; ++i) {
        rig.run(1);
        for (const auto& t : rig.sim->trains()) {
            const auto under = rig.sim->under(t);
            if (under.limit_mm_s > 0 && t.speed_mm_s > under.limit_mm_s + 60 && over++ == 0)
                over_at = t.number + " at " + std::to_string(t.speed_mm_s) + " under " + std::to_string(under.limit_mm_s);
            if (t.number != "2001") continue;
            fastest = std::max(fastest, t.speed_mm_s);
            if (under.limit_mm_s == forty) in_slow = std::max(in_slow, t.speed_mm_s);
            // Its steady speed on the rise and before it.
            const auto& section = rig.in().at(rig.in().edges[t.edges.front()].section);
            if (section.key == "Берёзово — Липовая:I:4") on_rise = std::max(on_rise, t.speed_mm_s);
            if (section.key == "Сосновка — Берёзово:I:3") on_level = std::max(on_level, t.speed_mm_s);
        }
    }
    for (const auto& g : rig.graph) {
        if (g.number == "6001" && g.kind == GraphEvent::Kind::departed && g.station == rig.in().station("Берёзово")) left_berezovo = g.tick;
        if (g.number == "2002" && g.kind == GraphEvent::Kind::departed) left_2002 = left_2002 == 0 ? g.tick : left_2002;
        if (g.number == "6001" && g.kind == GraphEvent::Kind::left && g.station == rig.in().station("Липовая")) ended = true;
    }
    gone_6001 = std::none_of(rig.sim->trains().begin(), rig.sim->trains().end(), [](const sim::Train& t) { return t.number == "6001"; });
    std::printf("  dynamics: 2001 at most %d mm/s, %d in the slow block, %d on the rise against %d before it; 6001 came at %d s, left Берёзово at tick %lld; 2002 (%s) left at tick %lld\n",
                fastest, in_slow, on_rise, on_level, p6001.at_s, static_cast<long long>(left_berezovo), p2002.where.c_str(), static_cast<long long>(left_2002));
    check(over == 0, "no train runs over the limit in force over its length: " + over_at);
    check(in_slow > 0 && in_slow <= forty + 60, "2001 ran the slow block at its 40 km/h: " + std::to_string(in_slow) + " mm/s");
    check(fastest > tt::mm_s_of_kmh(70) && fastest <= tt::mm_s_of_kmh(80), "and its 80 km/h elsewhere: " + std::to_string(fastest) + " mm/s");
    check(on_level > 0 && on_rise > 0 && on_rise < on_level, "a freight train is slower on the rise of 8 per mille (" + std::to_string(on_rise) + " against " +
                                                                 std::to_string(on_level) + " mm/s)");
    check(left_berezovo >= 1200 * 10 && left_berezovo < 1260 * 10, "6001 left Берёзово at its timetable's time, not before: tick " + std::to_string(left_berezovo));
    check(left_2002 >= 900 * 10, "2002 stood until its departure: tick " + std::to_string(left_2002));
    check(ended && gone_6001, "6001 ended its run at Липовая and was taken off the line");
    check(rig.said("6001") , "the journal tells of the train taken off");
    // The state with the trains' own dynamics: through a snapshot, and refused on another profile.
    std::string error;
    const auto copy = sim::Simulator::restore(line, rig.sim->snapshot(), error);
    check(copy != nullptr && copy->hash() == rig.sim->hash(), "a session with dynamics restores to the same state: " + error);
    const auto refused = sim::Simulator::restore(base, rig.sim->snapshot(), error);
    check(refused == nullptr && !error.empty(), "a snapshot made with speeds and grades is refused on the line without them");
    // A recording of it plays to its hash, and not on the line without the profile.
    const auto text = sim::write_recording(sim::make_recording(*rig.sim, "dynamics"), *rig.sim);
    check(text.find("dynamics: true") != std::string::npos && text.find(profile->hash) != std::string::npos, "the recording names its dynamics and its profile");
    const auto read = sim::read_recording(text, *line);
    check(read.recording.has_value(), "the recording reads: " + read.error);
    if (read.recording) {
        const auto played = sim::replay(*read.recording, line);
        check(played.matches, "the recording with dynamics plays to its hash: " + played.error);
        const auto elsewhere = sim::replay(*read.recording, base);
        check(!elsewhere.matches && !elsewhere.error.empty(), "and is refused on the line without its speeds and grades");
    }
}

int main(int argc, char** argv) {
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::russian);
    const auto loaded = sim::load_line(std::filesystem::path(OPENRTS_SOURCE_DIR "/arm/demo/sim-line.json5"));
    check(loaded.ok(), "the simulator's line reads: " + loaded.error);
    if (!loaded.ok()) return 1;
    if (argc > 1 && std::strcmp(argv[1], "--dump") == 0) {
        // --dump [a line's file]: the trainer's first line, or the one named.
        if (argc > 2) {
            const auto other = sim::load_line(std::filesystem::path(reinterpret_cast<const char8_t*>(argv[2])));
            check(other.ok(), "the line reads: " + other.error);
            if (other.ok()) dump(*other.line);
            return other.ok() ? 0 : 1;
        }
        dump(*loaded.line);
        return 0;
    }
    test_line(loaded.line);
    test_route(loaded.line);
    test_aspects(loaded.line);
    test_refusals(loaded.line);
    test_cancel(loaded.line);
    test_responsible(loaded.line);
    test_released_route(loaded.line);
    test_used_route_frees_signal(loaded.line);
    test_invitation(loaded.line);
    test_direction(loaded.line);
    test_control(loaded.line);
    test_automation(loaded.line);
    test_wrong_track_reception(loaded.line);
    test_ask_back_for_a_train(loaded.line);
    test_single_track_turns(single_track_line());
    test_shunting_end(loaded.line);
    test_turned_back(loaded.line);
    test_room_behind(loaded.line);
    test_dead_end(loaded.line);
    test_reception_rule(loaded.line);
    test_queue_rules(loaded.line);
    test_yard();
    test_compound(two_parks_line());
    test_three_yellows(two_parks_line());
    test_cars();
    test_beyond_entry(loaded.line);
    test_timetable_stops(loaded.line);
    test_dynamics(loaded.line);
    test_canonical(loaded.line);
    test_mirror(loaded.line);
    test_snapshot(loaded.line);
    test_versions(loaded.line);
    if (failures == 0) std::printf("signalling: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
