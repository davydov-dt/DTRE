// The train graph's own writer (signalling/sim/graph_watch.hpp) and its marks
// (signalling/session.hpp, GraphMark), on the trainer's line:
//   - the line's running times read from its file;
//   - a train held before a closed entry signal gets its mark, and the mark
//     its end when the signal opens; its stretch's running time is then over
//     the norm, and that is marked too; a line without norms marks no time;
//   - a real line's events, found from the sections the trains occupy;
//   - text marks through a server's room: every console sees them, with the
//     author; who may take one off; a console that comes late gets the marks
//     and what the trains did before it came;
//   - possessions, warnings and a train's marks by hand (graph_marks.hpp):
//     who may put, end and take them off, what is refused, the journal, a
//     late console, a console and a server of an older build, a recording
//     that is the same with them and without.

#include <openrts/signalling/graph_marks.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/sim/local_session.hpp>
#include <openrts/signalling/sim/recording.hpp>
#include <openrts/signalling/sim/remote.hpp>
#include <openrts/signalling/sim/room.hpp>
#include <openrts/signalling/sim/simulator.hpp>
#include <openrts/signalling/wire.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <variant>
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

constexpr int tps = ticks_per_second;

// The trainer's line with its scenario changed: the trains given, every station the automation's
// save those named.
sim::Scenario scenario_of(const sim::Line& line, std::vector<sim::TrainPlan> trains, const std::vector<std::string>& mine = {}) {
    sim::Scenario s = line.scenario;
    s.trains = std::move(trains);
    s.controls.clear();
    for (const auto& name : mine) s.controls.push_back({name, Control::dsp, sim::player_user});
    return s;
}

sim::TrainPlan train(const char* number, const std::uint8_t kind, const int dir, const std::uint32_t at_s, const int speed,
                     std::vector<sim::TrainPlan::Stop> stops = {}) {
    sim::TrainPlan t;
    t.number = number;
    t.kind = kind;
    t.dir = static_cast<std::int8_t>(dir);
    t.at_s = at_s;
    t.speed_kmh = speed;
    t.length_m = kind == 1 ? 650 : 300;
    t.stops = std::move(stops);
    return t;
}

// The times between the stations' events of each train, as the watch takes them (--times: what the
// line's norms were chosen from).
void print_times(const std::shared_ptr<const sim::Line>& line) {
    std::vector<sim::TrainPlan> trains{
        train("301", 0, +1, 5, 100),   train("302", 0, -1, 5, 100),   train("2401", 1, +1, 400, 70),
        train("2402", 1, -1, 400, 70), train("6301", 2, +1, 900, 80), train("6302", 2, -1, 900, 80),
    };
    sim::Simulator simulator(line, scenario_of(*line, trains));
    const auto& in = simulator.infra();
    std::map<TrainId, std::pair<StationId, Tick>> from;
    for (int i = 0; i < 2400 * tps; ++i)
        for (const auto& e : simulator.step().graph) {
            if (e.station == StationId::none) continue;
            const auto [it, first] = from.try_emplace(e.train, e.station, e.tick);
            if (!first && it->second.first != e.station)
                std::printf("  %s kind %d: %s -> %s %lld s\n", e.number.c_str(), e.train_kind, in.at(it->second.first).name.c_str(),
                            in.at(e.station).name.c_str(), static_cast<long long>((e.tick - it->second.second) / tps));
            it->second = {e.station, e.tick};
        }
}

// The line with its file's text changed.
std::shared_ptr<const sim::Line> line_with(const std::filesystem::path& file, const std::string& from, const std::string& to, std::string* error = nullptr) {
    std::string why;
    auto files = sim::read_line_files(file, why);
    for (auto& [name, text] : files.texts)
        if (name == files.main) {
            const auto at = text.find(from);
            check(at != std::string::npos, "the line's file has «" + from + "»");
            if (at != std::string::npos) text.replace(at, from.size(), to);
        }
    auto loaded = sim::load_line(std::move(files));
    if (error) *error = loaded.error;
    return loaded.line;
}

void test_norms(const std::shared_ptr<const sim::Line>& line, const std::filesystem::path& file) {
    const auto& in = *line->infra;
    const auto sb = in.stretch("Сосновка — Берёзово");
    const auto bl = in.stretch("Берёзово — Липовая");
    check(line->running.size() == in.stretches.size(), "the trainer's line gives running times");
    check(line->run_norm(sb, 0, +1, false, false) == 300 && line->run_norm(sb, 1, -1, false, false) == 420 && line->run_norm(bl, 2, +1, true, true) == 420,
          "the norms are the file's, by the kind");
    check(line->run_norm(sb, 3, +1, false, false) == 0 && line->run_norm(sb, 4, -1, false, false) == 0, "a kind left out has no norm");
    check(line->run_norm(in.stretch("подход к Сосновке"), 1, +1, false, false) == 0, "a stretch without running times has none");
    check(line->run_norm(sb, 1, 0, false, false) == 0, "no way, no norm");

    // The other forms: a pair for the two ways, and the times of a start and a stop.
    const auto other = line_with(file, "running: {passenger: 300, freight: 420, suburban: 360}",
                                 "running: {passenger: [300, 330], freight: {run: [420, 450], start: 90, stop: 60}}");
    check(other != nullptr, "the other forms of the running times read");
    if (other) {
        check(other->run_norm(sb, 0, +1, true, true) == 300 && other->run_norm(sb, 0, -1, false, false) == 330, "a pair is the odd way and the even way");
        check(other->run_norm(sb, 1, +1, false, false) == 420 && other->run_norm(sb, 1, -1, true, false) == 540 && other->run_norm(sb, 1, -1, true, true) == 600,
              "a start and a stop add their times");
        check(other->run_norm(sb, 2, +1, false, false) == 0, "suburban is left out there");
        check(other->infra->hash == in.hash, "the running times are no part of the infrastructure's hash");
    }
    std::string error;
    const auto wrong = line_with(file, "{name: \"Сосновка — Берёзово\", a:", "{name: \"Сосновка — Дубки\", running: {freight: 100}}, {name: \"Сосновка — Берёзово\", a:", &error);
    check(wrong == nullptr && error.find("Дубки") != std::string::npos, "running times for a stretch the line has not are refused: " + error);
}

struct Marks {
    std::vector<GraphMark> live;
    std::vector<GraphMark> all; // as they came
    void take(const GraphMark& m) {
        all.push_back(m);
        const auto it = std::find_if(live.begin(), live.end(), [&](const GraphMark& o) { return o.id == m.id; });
        if (m.removed) {
            if (it != live.end()) live.erase(it);
        } else if (it != live.end()) {
            *it = m;
        } else {
            live.push_back(m);
        }
    }
    [[nodiscard]] const GraphMark* of(const GraphMark::Kind kind) const {
        for (const auto& m : live)
            if (m.kind == kind) return &m;
        return nullptr;
    }
    [[nodiscard]] int count(const GraphMark::Kind kind) const {
        return static_cast<int>(std::count_if(live.begin(), live.end(), [&](const GraphMark& m) { return m.kind == kind; }));
    }
};

// A freight train comes to Берёзово, which is the player's and sets nothing: it stands before the
// entry signal Ч; then the route is set.
void test_held(const std::shared_ptr<const sim::Line>& line, const bool norms) {
    const std::string tag = norms ? "" : " (a line without norms)";
    sim::Simulator simulator(line, scenario_of(*line, {train("2402", 1, -1, 5, 70)}, {"Берёзово"}));
    const auto& in = simulator.infra();
    const auto berezovo = in.station("Берёзово");
    const auto entry = in.signal("Берёзово:Ч");
    check(entry != SignalId::none && in.at(entry).kind == SignalKind::entry, "Берёзово has the entry signal Ч");
    Marks marks;
    std::vector<GraphEvent> events;
    const auto run = [&](const int ticks) {
        for (int i = 0; i < ticks; ++i) {
            const auto& out = simulator.step();
            for (const auto& m : out.marks) marks.take(m);
            for (const auto& e : out.graph) events.push_back(e);
        }
    };
    // Until it stands.
    Tick stopped = 0;
    for (int i = 0; i < 1500 * tps && stopped == 0; ++i) {
        run(1);
        for (const auto& t : simulator.world().state().trains)
            if (t.standing && !t.sections.empty() && t.sections.front() == in.at(entry).behind) stopped = simulator.tick();
    }
    check(stopped != 0, "the train stands before Ч" + tag);
    check(marks.live.empty(), "no mark while it has stood for less than ten seconds" + tag);
    run(8 * tps);
    check(marks.count(GraphMark::Kind::held) == 0, "nor after eight" + tag);
    run(3 * tps);
    const GraphMark* held = marks.of(GraphMark::Kind::held);
    check(held != nullptr, "ten seconds before the closed entry signal: the mark is written" + tag);
    if (!held) return;
    const GraphMark first = *held;
    check(first.text == "Ч" && first.number == "2402" && first.until == 0 && first.from.role == Role::server, "it names the signal and the train, and has no end yet");
    check(first.tick >= stopped - 2 && first.tick <= stopped + 1, "it stands at the moment the train stopped");
    check(first.station == StationId::none && first.at_mm > in.at(berezovo).at_mm, "its place is on the stretch, before the station");
    const auto stop_event = std::find_if(events.begin(), events.end(), [](const GraphEvent& e) { return e.kind == GraphEvent::Kind::arrived && e.station == StationId::none; });
    check(stop_event != events.end() && stop_event->at_mm == first.at_mm && stop_event->tick == first.tick, "the same point as the stop on the train's thread");
    check(simulator.marks().size() == 1 && simulator.mark_log().size() == 1, "the simulator keeps it");
    run(120 * tps);
    check(marks.all.size() == 1, "nothing more is written while it stands");

    // The route: the signal opens, the train goes on to track II and stands there (no exit route).
    SetRoute route;
    route.start = entry;
    route.end.section = in.section("Берёзово:IIП");
    (void)simulator.submit(Actor{sim::player_user, 1, Role::dsp, {}}, route);
    run(5 * tps);
    held = marks.of(GraphMark::Kind::held);
    check(held && held->id == first.id && held->until != 0 && held->until > first.tick + 120 * tps, "the signal opened: the mark has its end" + tag);
    check(marks.count(GraphMark::Kind::held) == 1, "and is still one mark");
    run(400 * tps);
    const bool arrived = std::any_of(events.begin(), events.end(), [&](const GraphEvent& e) { return e.kind == GraphEvent::Kind::arrived && e.station == berezovo; });
    check(arrived, "the train has arrived at Берёзово" + tag);
    const GraphMark* over = marks.of(GraphMark::Kind::overtime);
    if (!norms) {
        check(over == nullptr, "a line without norms marks no running time");
        return;
    }
    check(over != nullptr, "the run from Липовая took minutes more than the norm: it is marked");
    if (!over) return;
    check(over->number == "2402" && over->station == berezovo && over->text == "Берёзово — Липовая" && over->norm == 480, "the mark is at the arrival, with the stretch and the norm");
    check(over->seconds >= over->norm + 120 && over->from.role == Role::server, "and with the time the train took: " + std::to_string(over->seconds) + " s");
    check(marks.count(GraphMark::Kind::overtime) == 1, "one mark for the one stretch (Кедровая — Липовая was run in its time)");
}

// Every station the automation's and the trains far from one another: nothing stands in a train's
// way, no mark is written (the stops of a timetable are no delay).
void test_clear_run(const std::shared_ptr<const sim::Line>& line) {
    const std::vector<sim::TrainPlan::Stop> every{{"Сосновка", 30}, {"Берёзово", 45}, {"Липовая", 30}, {"Кедровая", 30}};
    std::vector<sim::TrainPlan> trains{
        train("301", 0, +1, 5, 100, {{"Берёзово", 60}}), train("2402", 1, -1, 5, 70), train("6301", 2, +1, 700, 80, every),
        train("302", 0, -1, 700, 100, {{"Берёзово", 60}}), train("2401", 1, +1, 1500, 70), train("6302", 2, -1, 1500, 80, {every.rbegin(), every.rend()}),
    };
    sim::Simulator simulator(line, scenario_of(*line, trains));
    int marks = 0, events = 0;
    for (int i = 0; i < 3600 * tps; ++i) {
        const auto& out = simulator.step();
        marks += static_cast<int>(out.marks.size());
        events += static_cast<int>(out.graph.size());
        for (const auto& m : out.marks)
            std::fprintf(stderr, "  a mark: kind %d, %s, %s, %u s against %u\n", static_cast<int>(m.kind), m.number.c_str(), m.text.c_str(), m.seconds, m.norm);
    }
    check(events > 50 && simulator.trains().empty(), "six trains have run the line");
    check(marks == 0, "trains with nothing in their way get no mark: " + std::to_string(marks));
    check(simulator.graph_log().size() == static_cast<std::size_t>(events) && simulator.graph_dropped() == 0, "the simulator's log has every event");
}

// The «Расписание» block of a train's card (signalling/schedule.hpp): a train's normative graph from
// its plan and the line's running times, and its rows: what it did at each station against that.
void test_schedule(const std::shared_ptr<const sim::Line>& line, const bool print) {
    const auto& in = *line->infra;
    const auto sosnovka = in.station("Сосновка"), berezovo = in.station("Берёзово"), lipovaya = in.station("Липовая"), kedrovaya = in.station("Кедровая");
    const std::int64_t start_s = line->scenario.start_s;
    const auto show = [&](const char* what, const std::vector<ScheduleRow>& rows) {
        if (!print) return;
        std::printf("%s\n", what);
        for (const auto& r : rows)
            std::printf("  %-10s track %-3s arr %5lld (%s) dep %5lld%s (%s) plan %5d / %5d marks %zu\n", in.at(r.station).name.c_str(), r.track.c_str(),
                        static_cast<long long>(r.arrival_s), r.arrival_late_min ? std::to_string(*r.arrival_late_min).c_str() : "-",
                        static_cast<long long>(r.departure_s), r.passed ? " pass" : "", r.departure_late_min ? std::to_string(*r.departure_late_min).c_str() : "-",
                        r.plan_arrival_s, r.plan_departure_s, r.marks.size());
    };
    {
        // A suburban train with two stops and nothing in its way.
        const auto plan = train("6301", 2, +1, 5, 80, {{"Берёзово", 45}, {"Липовая", 30}});
        const auto planned = sim::planned_times(*line, plan);
        check(planned.size() == 4 && planned[0].station == sosnovka && planned[1].station == berezovo && planned[2].station == lipovaya &&
                  planned[3].station == kedrovaya,
              "the normative graph has the line's four stations in the train's order");
        if (planned.size() != 4) return;
        check(planned[0].arrival_s == -1 && planned[0].departure_s > 5 && planned[0].departure_s < 200, "Сосновка is passed, soon after the train appears");
        check(planned[1].arrival_s == planned[0].departure_s + 360 && planned[1].departure_s == planned[1].arrival_s + 45,
              "Берёзово: the stretch's running time of its kind after Сосновка, then the stop's 45 s");
        check(planned[2].arrival_s == planned[1].departure_s + 420 && planned[2].departure_s == planned[2].arrival_s + 30, "Липовая the same way");
        check(planned[3].arrival_s == -1 && planned[3].departure_s == planned[2].departure_s + 420, "Кедровая is passed");
        check(sim::planned_times(*line, train("М5", 3, +1, 0, 40)).empty(), "a shunting unit has no normative graph");
        // A train that stands at a station from the start leaves it at its time.
        auto standing = train("2403", 1, +1, 120, 70);
        standing.where = "Берёзово:3П";
        const auto from = sim::planned_times(*line, standing);
        check(from.size() == 3 && from[0].station == berezovo && from[0].arrival_s == -1 && from[0].departure_s == 120 && from[1].station == lipovaya &&
                  from[1].departure_s == 120 + 480,
              "a train standing at Берёзово is planned to leave it at its time and to run on by the norms");

        sim::Simulator simulator(line, scenario_of(*line, {plan}));
        check(simulator.plans().size() == 1 && simulator.plans()[0].number == "6301", "the simulator keeps the plans it was given");
        // Half-way: at Берёзово, the rest of the plan follows with nothing done.
        TrainId id = TrainId::none;
        for (int i = 0; i < 520 * tps; ++i)
            for (const auto& e : simulator.step().graph) id = e.train;
        auto rows = schedule_rows(in, std::span<const GraphEvent>(simulator.graph_log()), simulator.marks(), id, planned, start_s);
        show("6301 at 520 s", rows);
        check(rows.size() == 4 && rows[0].station == sosnovka && rows[1].station == berezovo && rows[2].station == lipovaya && rows[3].station == kedrovaya,
              "a row a station, the ones not reached yet too");
        if (rows.size() == 4) {
            check(rows[0].passed && rows[0].arrival_s < 0 && rows[0].departure_s > 0 && rows[0].departure_late_min, "Сосновка: passed without a stop, with its deviation");
            check(rows[2].arrival_s < 0 && rows[2].departure_s < 0 && !rows[2].arrival_late_min && rows[2].plan_arrival_s == planned[2].arrival_s,
                  "Липовая: nothing done yet, the plan alone");
        }
        for (int i = 0; i < 1900 * tps; ++i) (void)simulator.step();
        rows = schedule_rows(in, std::span<const GraphEvent>(simulator.graph_log()), simulator.marks(), id, planned, start_s);
        show("6301 at the end", rows);
        check(rows.size() == 4, "four rows when it has run the line");
        if (rows.size() == 4) {
            check(!rows[1].passed && rows[1].arrival_s > 0 && rows[1].departure_s >= rows[1].arrival_s + 45 && !rows[1].track.empty(),
                  "Берёзово: an arrival, a departure after the stop, the track");
            check(rows[3].passed && rows[3].departure_s > rows[2].departure_s, "Кедровая: passed");
            for (const auto& r : rows) {
                check(r.marks.empty(), "no marks on a clear run");
                check(r.departure_late_min && *r.departure_late_min >= -2 && *r.departure_late_min <= 1,
                      in.at(r.station).name + ": with nothing in its way the train is within a minute or two of its normative graph");
                // The deviation is the difference of the clock's minutes, as a console shows the two times.
                if (r.departure_late_min)
                    check(*r.departure_late_min == static_cast<int>((start_s + r.departure_s) / 60 - (start_s + r.plan_departure_s) / 60), "the deviation is of the shown minutes");
            }
        }
        // Without a plan (a real route): the stations it was at, no plan, no deviation.
        const auto bare = schedule_rows(in, std::span<const GraphEvent>(simulator.graph_log()), simulator.marks(), id, {}, start_s);
        check(bare.size() == 4 && bare[1].plan_arrival_s == -1 && !bare[1].arrival_late_min && !bare[1].departure_late_min && bare[1].arrival_s == rows[1].arrival_s,
              "with no normative graph the rows have what the train did and nothing else");
    }
    {
        // A freight train held before Берёзово's entry signal: late there, with the marks in its row's notes.
        const auto plan = train("2402", 1, -1, 5, 70);
        const auto planned = sim::planned_times(*line, plan);
        sim::Simulator simulator(line, scenario_of(*line, {plan}, {"Берёзово"}));
        TrainId id = TrainId::none;
        const auto run = [&](const int ticks) {
            for (int i = 0; i < ticks; ++i)
                for (const auto& e : simulator.step().graph) id = e.train;
        };
        run(1500 * tps);
        SetRoute route;
        route.start = in.signal("Берёзово:Ч");
        route.end.section = in.section("Берёзово:IIП");
        (void)simulator.submit(Actor{sim::player_user, 1, Role::dsp, {}}, route);
        run(500 * tps);
        const auto rows = schedule_rows(in, std::span<const GraphEvent>(simulator.graph_log()), simulator.marks(), id, planned, start_s);
        show("2402 held before Ч", rows);
        const auto at = std::find_if(rows.begin(), rows.end(), [&](const ScheduleRow& r) { return r.station == berezovo; });
        check(at != rows.end() && at->arrival_s > 0, "the held train has its row at Берёзово with the arrival");
        if (at != rows.end()) {
            bool held = false, over = false;
            for (const auto m : at->marks) {
                held = held || simulator.marks()[m].kind == GraphMark::Kind::held;
                over = over || simulator.marks()[m].kind == GraphMark::Kind::overtime;
            }
            check(held && over, "its notes are the marks of that station: held before Ч, and the stretch's time over the norm");
            check(at->plan_arrival_s == -1 && at->plan_departure_s > 0 && at->arrival_late_min && *at->arrival_late_min >= 5 && !at->passed && at->departure_s < 0,
                  "it was planned to pass and stands there: its arrival is minutes after the planned passing");
            check(std::count_if(rows.begin(), rows.end(), [&](const ScheduleRow& r) { return r.station == berezovo; }) == 1, "one row for the one visit");
        }
        for (const auto& r : rows)
            if (r.station == lipovaya) check(r.marks.empty() && r.departure_late_min && *r.departure_late_min <= 1, "at Липовая it was still on time, with no notes");
    }
}

// A real line: the trains are not the simulator's, only the sections they occupy come.
void test_outside(const std::shared_ptr<const sim::Line>& line) {
    sim::Simulator simulator(line, scenario_of(*line, {}));
    simulator.set_outside();
    const auto& in = simulator.infra();
    // A way along the odd track from the line's even end: edge after edge, the first of each node's.
    std::vector<std::uint32_t> way;
    {
        const auto& approach = in.at(in.stretch("подход к Сосновке"));
        std::uint32_t edge = in.at(approach.tracks.front().sections.front()).edges.front();
        for (const auto& track : approach.tracks)
            if (track.normal_dir > 0) edge = in.at(track.sections.front()).edges.front();
        for (int i = 0; i < 200; ++i) {
            way.push_back(edge);
            const auto* next = in.out(in.far_node(edge, +1), +1);
            const auto to = next[0] != static_cast<std::uint32_t>(-1) ? next[0] : next[1];
            if (to == static_cast<std::uint32_t>(-1)) break;
            edge = to;
        }
    }
    const auto section = [&](const std::size_t i) -> const Section& { return in.at(in.edges[way[i]].section); };
    // Where on the way: the block before Сосновка's entry signal, a track of Сосновка, a track of Берёзово.
    const auto sosnovka = in.station("Сосновка");
    const auto berezovo = in.station("Берёзово");
    std::size_t before_entry = way.size(), stop = way.size(), end = way.size();
    for (std::size_t i = 0; i < way.size(); ++i) {
        const auto& sec = section(i);
        if (before_entry == way.size() && i + 1 < way.size() && sec.stretch != StretchId::none && section(i + 1).stretch == StretchId::none) before_entry = i;
        if (stop == way.size() && sec.kind == SectionKind::track && sec.station == sosnovka && sec.stretch == StretchId::none) stop = i;
        if (end == way.size() && sec.kind == SectionKind::track && sec.station == berezovo && sec.stretch == StretchId::none) end = i;
    }
    check(before_entry < stop && stop < end && end < way.size(), "the way runs over Сосновка to Берёзово");
    if (end >= way.size()) return;

    const TrainId id = static_cast<TrainId>(7);
    Marks marks;
    std::vector<GraphEvent> events;
    const auto step = [&](const std::size_t at, const bool standing, const int ticks, const bool there = true) {
        for (int i = 0; i < ticks; ++i) {
            Field field;
            if (there) {
                TrainExtent e;
                e.train = id;
                e.number = "2001";
                e.kind = 1;
                e.dir = +1;
                e.standing = standing;
                e.edges = {way[at]};
                field.extents.push_back(std::move(e));
            }
            simulator.set_field(std::move(field));
            const auto& out = simulator.step();
            for (const auto& m : out.marks) marks.take(m);
            for (const auto& e : out.graph) events.push_back(e);
        }
    };
    using K = GraphEvent::Kind;
    const auto count = [&](const K kind, const StationId station) {
        return static_cast<int>(std::count_if(events.begin(), events.end(), [&](const GraphEvent& e) { return e.kind == kind && e.station == station; }));
    };
    std::size_t at = 0;
    for (; at < before_entry; ++at) step(at, false, 3 * tps);
    check(!events.empty() && events.front().kind == K::appeared && events.front().number == "2001" && events.front().train == id, "a train seen for the first time has appeared");
    // It stands before the closed entry signal of Сосновка (nothing sets a route here).
    step(before_entry, false, 2 * tps);
    const Tick stood = simulator.tick();
    step(before_entry, true, 2 * tps);
    check(count(K::arrived, StationId::none) == 0, "two seconds of standing are no stop yet");
    step(before_entry, true, 6 * tps);
    check(count(K::arrived, StationId::none) == 1, "three seconds are: it has arrived at a place of the stretch");
    const auto stop_event = std::find_if(events.begin(), events.end(), [](const GraphEvent& e) { return e.kind == K::arrived; });
    check(stop_event != events.end() && stop_event->tick >= stood && stop_event->tick <= stood + 2, "written from the moment it stopped");
    check(marks.live.empty(), "no mark before ten seconds");
    step(before_entry, true, 4 * tps);
    const GraphMark* held = marks.of(GraphMark::Kind::held);
    check(held && held->number == "2001" && held->until == 0 && held->tick == stop_event->tick && held->at_mm == stop_event->at_mm,
          "held before the closed entry signal: the mark at the thread's stop");
    check(held && in.signal("Сосновка:" + held->text) != SignalId::none && in.at(in.signal("Сосновка:" + held->text)).kind == SignalKind::entry, "it names Сосновка's entry signal");
    // It pulls up to the signal and stands again: the same wait, the mark goes on.
    step(before_entry, false, 1 * tps);
    check(count(K::departed, StationId::none) == 1, "the train moves: its departure is written");
    step(before_entry, true, 2 * tps);
    held = marks.of(GraphMark::Kind::held);
    check(held && held->until == 0 && marks.all.size() == 1, "pulling up before the same closed signal is the same wait: the mark goes on");
    // Its head is past the section (here it runs by the closed signal): the mark has its end.
    step(before_entry + 1, false, 1 * tps);
    held = marks.of(GraphMark::Kind::held);
    check(held && held->until != 0 && marks.count(GraphMark::Kind::held) == 1, "the head has gone on: the mark has its end");
    // On to a track of Сосновка: a stop there.
    for (at = before_entry + 2; at < stop; ++at) step(at, false, 2 * tps);
    step(stop, false, 2 * tps);
    step(stop, true, 30 * tps);
    check(count(K::arrived, sosnovka) == 1, "a stop on a station's track is an arrival at the station");
    step(stop, false, 2 * tps);
    check(count(K::departed, sosnovka) == 1, "and a departure from it");
    // Over the stretch and through Берёзово without a stop.
    for (at = stop + 1; at < way.size() && (at <= end || section(at).stretch == StretchId::none); ++at) step(at, false, 2 * tps);
    check(at < way.size(), "the way goes on past Берёзово");
    step(std::min(at, way.size() - 1), false, 2 * tps);
    check(count(K::passed, sosnovka) == 0, "a station where the train stopped is not passed");
    check(count(K::passed, berezovo) == 1, "a station run through is passed");
    check(count(K::passed, StationId::none) >= 1, "a block signal passed on the stretch is a point of it");
    check(count(K::arrived, berezovo) == 0, "no arrival where it did not stand");
    // It is gone.
    step(0, false, 2, false);
    check(!events.empty() && events.back().kind == K::left && events.back().train == id, "a train no more on the track has left");
    bool ordered = true;
    for (std::size_t i = 1; i < events.size(); ++i) ordered = ordered && events[i].tick >= events[i - 1].tick;
    check(ordered, "its events go in the order of their time");
    check(marks.count(GraphMark::Kind::overtime) == 0, "a kind of train that stood between two stations is over its norm only where the line has one");
}

// A server's room: three consoles.
struct Net {
    std::shared_ptr<const sim::Line> line;
    sim::Room room;
    struct Seat {
        Marks marks;
        std::vector<GraphEvent> events;
        std::vector<JournalEntry> journal;
        bool seated = false;
        int server_level = 0;
    };
    std::map<std::uint32_t, Seat> seats;

    explicit Net(std::shared_ptr<const sim::Line> l) : line(l), room(std::move(l), sim::Room::Options{true}) {}
    [[nodiscard]] const Infrastructure& in() const { return *line->infra; }

    void pump() {
        room.advance(0.0);
        for (auto& o : room.take()) {
            auto& seat = seats[o.user];
            if (o.type == wire::Type::seated) {
                seat.seated = true;
                wire::Seated answer;
                check(wire::seated_from(o.text, in(), answer).empty(), "the seat's answer reads");
                seat.server_level = answer.level;
            }
            if (o.type != wire::Type::mark && o.type != wire::Type::graph && o.type != wire::Type::journal) continue;
            Message message;
            const auto error = wire::decode(o.type, o.text, in(), message);
            check(error.empty(), "a message reads: " + error);
            if (auto* m = std::get_if<GraphMark>(&message)) seat.marks.take(*m);
            else if (auto* g = std::get_if<GraphEvent>(&message)) seat.events.push_back(*g);
            else if (auto* j = std::get_if<JournalEntry>(&message)) seat.journal.push_back(*j);
        }
    }
    void come(const std::uint32_t user, const std::string& name, const wire::SeatAsk& ask, const std::string& join = wire::join_text()) {
        room.enter(user, name);
        room.receive(user, static_cast<std::uint32_t>(wire::Type::join), join);
        pump();
        room.receive(user, static_cast<std::uint32_t>(wire::Type::seat), wire::seat_text(ask, in()));
        pump();
        pump();
        check(seats[user].seated, name + " is seated");
    }
    void mark(const std::uint32_t user, const GraphMark& m) {
        wire::Type type{};
        std::string text;
        wire::encode(wire::Ask{m}, in(), type, text);
        check(type == wire::Type::mark_ask, "a mark's ask is its own message");
        room.receive(user, static_cast<std::uint32_t>(type), text);
        pump();
    }
    void run(const int ticks) {
        for (int i = 0; i < ticks; ++i) {
            room.step();
            pump();
        }
    }
    [[nodiscard]] int refusals(const std::uint32_t user) {
        return static_cast<int>(std::count_if(seats[user].journal.begin(), seats[user].journal.end(), [](const JournalEntry& e) { return e.kind == JournalKind::refusal; }));
    }
};

void test_text_marks(const std::shared_ptr<const sim::Line>& line) {
    Net net(line);
    const auto& in = net.in();
    const auto berezovo = in.station("Берёзово");
    const auto lipovaya = in.station("Липовая");
    wire::SeatAsk dsp_b, dsp_l, dnc;
    dsp_b.station = berezovo;
    dsp_l.station = lipovaya;
    dnc.role = Role::dnc;
    dnc.sections = {line->name};
    net.come(11, "Иванов", dsp_b);
    net.come(12, "Петров", dsp_l);
    net.run(60 * tps);

    // The time stands; the mark is put all the same, and both see it at once.
    net.room.set_clock(1, true);
    GraphMark ask;
    ask.tick = 300;
    ask.station = berezovo;
    ask.track = "3";
    ask.number = "2402";
    ask.text = "  ждёт локомотив\tс Липовой  ";
    ask.kind = GraphMark::Kind::overtime; // a console may ask for a text mark only
    ask.seconds = 999;
    ask.from.role = Role::server;
    ask.author = "Сервер";
    net.mark(11, ask);
    for (const std::uint32_t user : {11u, 12u}) {
        const auto& live = net.seats[user].marks.live;
        check(live.size() == 1, "user " + std::to_string(user) + " sees the mark");
        if (live.size() != 1) return;
        const auto& m = live.front();
        check(m.id != 0 && m.kind == GraphMark::Kind::text && m.seconds == 0 && m.tick == 300 && m.station == berezovo && m.track == "3" && m.number == "2402",
              "it is a text mark at the point asked");
        check(m.text == "ждёт локомотив с Липовой", "its words are one clean line: «" + m.text + "»");
        check(m.from.user == 11 && m.from.role == Role::dsp && m.author == "Иванов" && m.from.districts == std::vector<StationId>{berezovo},
              "written by the ДСП of Берёзово, Иванов, whatever the ask said");
        check(m.written == net.room.simulator().tick(), "with the time it was written");
    }
    const auto first = net.seats[11].marks.live.front().id;

    // A mark on a stretch; words too long are cut at a whole character; no words, no mark.
    GraphMark far;
    far.tick = 900;
    far.at_mm = 12'000'000;
    far.text = std::string(150, 'a');
    for (int i = 0; i < 100; ++i) far.text += "я";
    net.mark(12, far);
    // 200 characters: the 150 Latin ones and 50 Russian ones of two bytes each.
    check(net.seats[11].marks.live.size() == 2 && graph_mark_text_limit == 200 && net.seats[11].marks.live.back().text.size() == 250 &&
              net.seats[11].marks.live.back().station == StationId::none && net.seats[11].marks.live.back().at_mm == 12'000'000,
          "a mark on a stretch, its words cut to the limit");
    const auto second = net.seats[11].marks.live.back().id;
    // Bytes that are no characters are left out: they counted for none, and a mark could be as long as a message.
    GraphMark broken;
    broken.tick = 901;
    broken.at_mm = 12'000'000;
    broken.text = "а" + std::string(9000, '\x80') + "\xFF\xC0\xAFб\xE2\x82";
    net.mark(12, broken);
    check(net.seats[11].marks.live.size() == 3 && net.seats[11].marks.live.back().text == "аб", "a mark's broken characters are left out");
    GraphMark gone = net.seats[11].marks.live.back();
    gone.removed = true;
    net.mark(12, gone);
    check(net.seats[11].marks.live.size() == 2, "and it is taken off");
    GraphMark empty;
    empty.text = "   ";
    net.mark(12, empty);
    check(net.seats[12].marks.live.size() == 2 && net.refusals(12) == 1 && net.refusals(11) == 0, "a mark without words is refused, and only its author is told");

    // Who takes a mark off: not another ДСП; its author; the ДНЦ.
    GraphMark off;
    off.removed = true;
    off.id = first;
    net.mark(12, off);
    check(net.seats[11].marks.live.size() == 2 && net.refusals(12) == 2, "another ДСП does not take it off");
    net.mark(11, off);
    check(net.seats[11].marks.live.size() == 1 && net.seats[12].marks.live.size() == 1 && net.seats[12].marks.live.front().id == second, "its author does, and both see it gone");
    net.mark(11, off);
    check(net.refusals(11) == 0, "taking off what is gone is no error");

    // A console that comes late: the marks that stand and what the trains did before it came.
    net.room.set_clock(1, false);
    net.run(30 * tps);
    net.come(13, "Сидоров", dnc);
    check(net.seats[13].marks.live.size() == 1 && net.seats[13].marks.live.front().id == second && net.seats[13].marks.all.size() == 1, "the ДНЦ who came late has the mark that stands, and only it");
    check(!net.seats[11].events.empty() && net.seats[13].events.size() == net.seats[11].events.size(), "and the trains' events from the line's start: " +
                                                                                                         std::to_string(net.seats[13].events.size()) + " of " +
                                                                                                         std::to_string(net.seats[11].events.size()));
    off.id = second;
    net.mark(13, off);
    check(net.seats[11].marks.live.empty() && net.seats[12].marks.live.empty() && net.seats[13].marks.live.empty(), "the ДНЦ takes another's mark off");

    // The marks written by themselves reach every console too (Берёзово sets no route here: its ДСП is asleep).
    net.run(1200 * tps);
    const auto held = net.seats[12].marks.count(GraphMark::Kind::held);
    check(held >= 1 && net.seats[11].marks.count(GraphMark::Kind::held) == held && net.seats[13].marks.count(GraphMark::Kind::held) == held,
          "a train held before a closed entry signal is marked for every console: " + std::to_string(held));
    if (const auto* m = net.seats[12].marks.of(GraphMark::Kind::held)) {
        off.id = m->id;
        net.mark(12, off);
        check(net.seats[12].marks.count(GraphMark::Kind::held) == held, "a ДСП does not take off a mark written by itself");
        net.mark(13, off);
        check(net.seats[12].marks.count(GraphMark::Kind::held) == held - 1, "the ДНЦ does");
    }

    // Through the wire and back.
    GraphMark whole;
    whole.id = 42;
    whole.kind = GraphMark::Kind::held;
    whole.tick = 1200;
    whole.until = 1900;
    whole.train = static_cast<TrainId>(5);
    whole.number = "2402";
    whole.station = lipovaya;
    whole.track = "II";
    whole.at_mm = 16'500'000;
    whole.text = "Ч";
    whole.seconds = 700;
    whole.norm = 480;
    whole.from = Actor{12, 0, Role::dnc, {berezovo}};
    whole.author = "Петров";
    whole.written = 1300;
    whole.removed = true;
    wire::Type type{};
    std::string text;
    check(wire::encode(Message{whole}, in, type, text) && type == wire::Type::mark, "a mark is a message of its own");
    Message back;
    check(wire::decode(type, text, in, back).empty() && std::get_if<GraphMark>(&back) && *std::get_if<GraphMark>(&back) == whole, "and comes back the same");
}

// The last line of a console's journal that says `words`.
const JournalEntry* said(const Net::Seat& seat, const std::string& words) {
    for (auto it = seat.journal.rbegin(); it != seat.journal.rend(); ++it)
        if (it->text.find(words) != std::string::npos) return &*it;
    return nullptr;
}

void test_places(const std::shared_ptr<const sim::Line>& line) {
    const auto& in = *line->infra;
    check(km_pk(0) == KmPk{1, 1} && km_pk(99'999) == KmPk{1, 1} && km_pk(100'000) == KmPk{1, 2} && km_pk(999'999) == KmPk{1, 10} && km_pk(12'345'678) == KmPk{13, 4},
          "a kilometre has ten pickets, the first is 1");
    check(km_pk(-1) == KmPk{0, 10} && km_pk(-1'000'000) == KmPk{0, 1}, "and before the line's zero they go on");
    for (const std::int64_t at : {-1'250'000LL, 0LL, 12'345'678LL}) check(km_pk_begin(km_pk(at)) <= at && at < km_pk_end(km_pk(at)), "a place is in its picket");
    GraphMark w;
    w.kind = GraphMark::Kind::warning;
    w.at_mm = km_pk_begin({12, 3});
    w.to_mm = km_pk_end({12, 3});
    const auto one = warning_span_text(w);
    w.to_mm = km_pk_end({13, 1});
    check(one == km_pk_text({12, 3}) && warning_span_text(w) == km_pk_text({12, 3}) + " – " + km_pk_text({13, 1}), "a warning's place by its pickets: " + warning_span_text(w));
    const auto [least, most] = place_span(in, ref(in.stretch("Берёзово — Липовая"), 0), StationId::none);
    check(least == 7'400'000 && most == 16'600'000, "a stretch's warnings go from its station's axis to the other's, by whole pickets");
}

// The ДНЦ's possessions and warnings through a server's room.
void test_works(const std::shared_ptr<const sim::Line>& line) {
    Net net(line);
    const auto& in = net.in();
    const auto berezovo = in.station("Берёзово");
    const auto stretch = in.stretch("Берёзово — Липовая");
    std::uint8_t second = 0;
    for (std::size_t i = 0; i < in.at(stretch).tracks.size(); ++i)
        if (in.at(stretch).tracks[i].name == "II") second = static_cast<std::uint8_t>(i);
    wire::SeatAsk dsp, dnc, old_seat;
    dsp.station = berezovo;
    dnc.role = Role::dnc;
    dnc.sections = {line->name};
    old_seat.station = in.station("Липовая");
    net.come(11, "Иванов", dsp);
    net.come(12, "Петров", dnc);
    net.come(13, "Старый", old_seat, wire::join_text(4)); // a console of the builds before
    check(net.seats[11].server_level == console_level && console_level == 8, "the server says its level");
    net.run(60 * tps);
    const Tick now = net.room.simulator().tick();

    GraphMark ask;
    ask.kind = GraphMark::Kind::possession;
    ask.where = ref(stretch, second);
    ask.tick = now + 10 * 60 * tps;
    ask.until = now + 55 * 60 * tps;
    ask.text = " замена\tрельсов ";
    ask.author = "Сервер";
    ask.from.role = Role::server;
    net.mark(11, ask);
    check(net.seats[11].marks.live.empty() && net.refusals(11) == 1 && net.refusals(12) == 0, "a ДСП puts no possession, and only he is told");
    net.mark(12, ask);
    for (const std::uint32_t user : {11u, 12u}) {
        const auto* m = net.seats[user].marks.of(GraphMark::Kind::possession);
        check(m && m->id != 0 && m->where == ref(stretch, second) && m->station == StationId::none && m->tick == ask.tick && m->until == ask.until && m->planned == 0,
              "user " + std::to_string(user) + " sees the possession of track II where and when it was asked");
        check(m && m->text == "замена рельсов" && m->author == "Петров" && m->from.role == Role::dnc && m->from.user == 12 && m->written == now, "with the words, who put it and when");
        check(m && mark_place(*m, in).find("Берёзово — Липовая") != std::string::npos && mark_place(*m, in).find("II") != std::string::npos, "its place in words: " + (m ? mark_place(*m, in) : ""));
    }
    net.run(1);
    const auto* line_said = said(net.seats[11], "замена рельсов");
    check(line_said && line_said->role == Role::dnc && line_said->user == 12 && line_said->station == StationId::none && line_said->tick > now, "the journal of every console has it, by the ДНЦ");
    const auto first = net.seats[12].marks.live.front().id;

    // A station's tracks, several at once, in the station's order.
    GraphMark tracks;
    tracks.kind = GraphMark::Kind::possession;
    tracks.station = berezovo;
    tracks.tracks = {"5", "3", "3"};
    tracks.tick = now;
    tracks.until = now + 20 * 60 * tps;
    net.mark(12, tracks);
    const auto second_id = net.seats[12].marks.live.back().id;
    {
        auto got = net.seats[11].marks.live.back().tracks;
        std::vector<std::string> order;
        for (const auto& t : in.at(berezovo).tracks)
            if (t.number == "3" || t.number == "5") order.push_back(t.number);
        check(second_id != first && got == order && got.size() == 2, "a possession of tracks 3 and 5 of Берёзово, once each");
    }

    // What is refused.
    const auto refused = [&](GraphMark m, const std::string& what) {
        const int before = net.refusals(12);
        const auto standing = net.seats[12].marks.live.size();
        net.mark(12, m);
        check(net.refusals(12) == before + 1 && net.seats[12].marks.live.size() == standing, "refused: " + what);
    };
    {
        auto bad = tracks;
        bad.tracks = {"99"};
        refused(bad, "a track the station has not");
        bad = tracks;
        bad.until = 0;
        refused(bad, "a possession without its end");
        bad = tracks;
        bad.until = bad.tick;
        refused(bad, "an end that is not after the beginning");
        bad = tracks;
        bad.tick = 1;
        bad.until = 2;
        refused(bad, "a possession of the past");
        bad = tracks;
        bad.station = StationId::none;
        refused(bad, "no place at all");
        bad = ask;
        bad.where = ref(in.stretch("подход к Сосновке"), 0);
        refused(bad, "a line's end has no place on the graph");
        bad = ask;
        bad.where.track = 9; // no console can even write it: asked of the graph itself
        const auto& sim = net.room.simulator();
        const GraphBook book{in, sim.world().state(), sim.marks(), sim.graph_log(), sim.start_s()};
        Actor petrov;
        petrov.role = Role::dnc;
        petrov.user = 12;
        check(!ask_mark(book, bad, petrov, "Петров", StationId::none).refused.empty(), "refused: a track the stretch has not");
    }

    // Warnings: the place by pickets, the speed, until it is ended.
    GraphMark slow;
    slow.kind = GraphMark::Kind::warning;
    slow.where = ref(stretch, 0);
    slow.at_mm = km_pk_begin({12, 3});
    slow.to_mm = km_pk_end({12, 6});
    slow.speed_kmh = 40;
    slow.tick = now;
    slow.text = "просадка пути";
    net.mark(12, slow);
    const auto* w = net.seats[11].marks.of(GraphMark::Kind::warning);
    check(w && w->speed_kmh == 40 && w->at_mm == slow.at_mm && w->to_mm == slow.to_mm && w->until == 0 && w->text == "просадка пути", "a warning goes to every console");
    const auto slow_id = w ? w->id : 0;
    net.mark(11, slow);
    check(net.refusals(11) == 2, "a ДСП puts no warning");
    {
        auto bad = slow;
        bad.speed_kmh = 0;
        refused(bad, "a warning without a speed");
        bad.speed_kmh = 500;
        refused(bad, "a speed no train has");
        bad = slow;
        bad.to_mm = km_pk_end({25, 1});
        refused(bad, "a place past the stretch's end");
        auto turned = slow;
        std::swap(turned.at_mm, turned.to_mm);
        turned.until = now + 60 * 60 * tps;
        net.mark(12, turned);
        const auto& m = net.seats[12].marks.live.back();
        check(m.kind == GraphMark::Kind::warning && m.at_mm == slow.at_mm && m.to_mm == slow.to_mm && m.until == turned.until, "its ends may come the other way round");
        GraphMark at_station;
        at_station.kind = GraphMark::Kind::warning;
        at_station.station = berezovo;
        at_station.tracks = {"3"};
        at_station.at_mm = in.at(berezovo).at_mm;
        at_station.to_mm = at_station.at_mm + 100'000;
        at_station.speed_kmh = 25;
        at_station.tick = now;
        net.mark(12, at_station);
        check(net.seats[12].marks.live.back().station == berezovo && net.seats[12].marks.live.back().speed_kmh == 25, "a warning on a station's track");
    }

    // The console of the builds before: none of it, and nothing it cannot read.
    check(net.seats[13].marks.all.empty() && net.seats[13].seated, "a console of level 4 gets no mark it has no words for");
    GraphMark words;
    words.station = berezovo;
    words.text = "слова";
    net.mark(13, words);
    check(net.seats[13].marks.live.size() == 1 && net.seats[13].marks.live.front().kind == GraphMark::Kind::text, "the text marks it knows come and go as before");
    check(said(net.seats[13], "замена рельсов") != nullptr, "and its journal says what was put");

    // Ended early, by its id alone.
    GraphMark end;
    end.kind = GraphMark::Kind::possession;
    end.id = first;
    net.mark(12, end);
    check(net.refusals(12) > 0 && net.seats[12].marks.of(GraphMark::Kind::possession)->until == ask.until, "one that has not begun is not ended: it is taken off");
    net.run(5 * 60 * tps);
    end.id = second_id;
    const int before = net.refusals(11);
    net.mark(11, end);
    check(net.refusals(11) == before + 1, "a ДСП does not end a possession");
    net.mark(12, end);
    const auto of_id = [&](const std::uint32_t user, const std::uint64_t id) -> const GraphMark* {
        for (const auto& m : net.seats[user].marks.live)
            if (m.id == id) return &m;
        return nullptr;
    };
    const Tick ended = net.room.simulator().tick();
    for (const std::uint32_t user : {11u, 12u}) {
        const auto* m = of_id(user, second_id);
        check(m && m->until == ended && m->planned == tracks.until && m->tick == tracks.tick && mark_over(*m, ended), "ended early: its end is now, the planned one is kept");
    }
    net.run(1);
    check(said(net.seats[11], "Берёзово") != nullptr, "the journal says it");
    const auto count = net.seats[12].marks.all.size();
    net.mark(12, end);
    check(net.seats[12].marks.all.size() == count, "ended once: again changes nothing");
    end.kind = GraphMark::Kind::warning;
    end.id = slow_id;
    net.mark(12, end);
    check(of_id(11, slow_id) && of_id(11, slow_id)->until == ended + 1 && of_id(11, slow_id)->planned == 0, "a warning without an end is ended the same way");

    // A console that comes late sees the same graph.
    wire::SeatAsk late;
    late.station = in.station("Кедровая");
    net.come(14, "Поздний", late);
    check(net.seats[14].marks.live == net.seats[12].marks.live && net.seats[14].marks.all.size() == net.seats[12].marks.live.size(), "a console that comes late has every mark as it is now");

    // Taken off.
    GraphMark off;
    off.removed = true;
    off.id = first;
    net.mark(11, off);
    check(of_id(12, first) != nullptr, "a ДСП takes no possession off");
    net.mark(12, off);
    check(!of_id(12, first) && !of_id(11, first) && !of_id(14, first), "the ДНЦ does, for every console");

    // They close no track: the interlocking has not heard of them.
    const auto& state = net.room.simulator().world().state();
    bool open = true;
    for (const auto section : in.at(berezovo).sections) open = open && !state.sections[ix(section)].closed;
    check(open, "a possession closes no track in the interlocking");

    // A server of the builds before says no level: the console asks it nothing it has no words for.
    wire::Seated seated;
    check(wire::seated_from("{ok: true, name: \"x\"}", in, seated).empty() && seated.level == 4, "a server that says no level is of the builds before");
    Hello hello;
    hello.level = seated.level;
    check(!hello.knows(5) && Hello{}.knows(5), "and the console knows it");

    // Through the wire and back, and a word of a build to come.
    GraphMark whole = slow;
    whole.kind = GraphMark::Kind::warning;
    whole.id = 7;
    whole.tracks = {"3", "5"};
    whole.planned = 900;
    whole.event = GraphEvent::Kind::departed;
    wire::Type type{};
    std::string text;
    Message back;
    check(wire::encode(Message{whole}, in, type, text) && wire::decode(type, text, in, back).empty() && *std::get_if<GraphMark>(&back) == whole, "a warning comes over the wire whole");
    check(!wire::decode(wire::Type::mark, "{id: 3, kind: \"parade\", tick: 5}", in, back).empty(), "a kind of a build to come is not read as another");
    check(wire::decode(wire::Type::mark, "{id: 3, kind: \"text\", text: \"a\", glory: [1, {x: 2}]}", in, back).empty() && std::get_if<GraphMark>(&back)->text == "a",
          "a field of a build to come is passed by");
}

// Who may, by the sections (graph_marks.hpp).
void test_mark_rights(const std::shared_ptr<const sim::Line>& line) {
    const auto& in = *line->infra;
    const auto a = in.station("Сосновка"), b = in.station("Берёзово"), c = in.station("Липовая"), d = in.station("Кедровая");
    GraphMark on_stretch, at_station, hand;
    on_stretch.kind = GraphMark::Kind::possession;
    on_stretch.where = ref(in.stretch("Берёзово — Липовая"), 0);
    at_station.kind = GraphMark::Kind::warning;
    at_station.station = b;
    hand.kind = GraphMark::Kind::hand;
    hand.station = b;
    const Actor west{1, 0, Role::dnc, {a, b}}, east{2, 0, Role::dnc, {c, d}}, far{3, 0, Role::dnc, {d}}, dsp{4, 0, Role::dsp, {b}}, other{5, 0, Role::dsp, {c}};
    const Actor admin{6, 0, Role::admin, {}}, bot{7, 0, Role::automation, {}};
    check(may_put(on_stretch, in, west, StationId::none) && may_put(on_stretch, in, east, StationId::none) && !may_put(on_stretch, in, far, StationId::none),
          "a stretch is a ДНЦ's whose section has either end of it");
    check(may_put(at_station, in, west, StationId::none) && !may_put(at_station, in, east, StationId::none) && may_put(at_station, in, admin, StationId::none),
          "a station is its own ДНЦ's, and an administrator's");
    check(!may_put(on_stretch, in, dsp, b) && !may_put(at_station, in, dsp, b) && !may_put(at_station, in, bot, b), "no ДСП and no automation puts them");
    check(may_take(at_station, in, west, StationId::none) && !may_take(at_station, in, east, StationId::none) && !may_take(at_station, in, dsp, b), "and the same ДНЦ takes them off");
    check(may_put(hand, in, dsp, b) && !may_put(hand, in, other, c) && may_put(hand, in, west, StationId::none) && !may_put(hand, in, east, StationId::none),
          "a train's mark by hand is the station's ДСП's or its ДНЦ's");
}

// The warnings on a train's way (graph_marks.hpp, warnings_ahead).
void test_warnings_ahead(const std::shared_ptr<const sim::Line>& line) {
    sim::Simulator simulator(line, scenario_of(*line, {}));
    const auto& in = simulator.infra();
    State state = simulator.world().state();
    state.tick = 1000;
    const auto a = in.station("Сосновка"), b = in.station("Берёзово"), d = in.station("Кедровая");
    const auto ab = in.stretch("Сосновка — Берёзово"), bc = in.stretch("Берёзово — Липовая");
    const auto track = [&](const StretchId id, const std::string& name) {
        for (std::size_t i = 0; i < in.at(id).tracks.size(); ++i)
            if (in.at(id).tracks[i].name == name) return static_cast<std::uint8_t>(i);
        return std::uint8_t{0};
    };
    std::vector<GraphMark> marks;
    const auto warn = [&](const ObjectRef where, const StationId station, std::vector<std::string> tracks, const std::int64_t from, const std::int64_t to, const Tick until = 0) {
        GraphMark m;
        m.kind = GraphMark::Kind::warning;
        m.id = marks.size() + 1;
        m.where = where;
        m.station = station;
        m.tracks = std::move(tracks);
        m.at_mm = from;
        m.to_mm = to;
        m.speed_kmh = 40;
        m.until = until;
        marks.push_back(std::move(m));
    };
    warn(ref(bc, track(bc, "I")), StationId::none, {}, 12'000'000, 12'500'000);  // 1
    warn(ref(bc, track(bc, "II")), StationId::none, {}, 13'000'000, 13'500'000); // 2: the even track
    warn(ref(ab, track(ab, "I")), StationId::none, {}, 3'000'000, 3'200'000);    // 3
    warn(ObjectRef{}, b, {"3"}, 7'300'000, 7'500'000);                           // 4: a track of Берёзово
    warn(ref(bc, track(bc, "I")), StationId::none, {}, 10'000'000, 10'100'000);  // 5: nearer than the first
    warn(ref(bc, track(bc, "I")), StationId::none, {}, 11'000'000, 11'100'000, 900); // 6: over
    const auto section = [&](const std::string& key) { return in.section(key); };
    const auto on_stretch = [&](const StretchId id, const std::string& name, const std::int64_t at) {
        for (const auto s : in.at(id).tracks[track(id, name)].sections)
            for (const auto e : in.at(s).edges) {
                const auto x = in.nodes[in.edges[e].a].at_mm, y = in.nodes[in.edges[e].b].at_mm;
                if (std::min(x, y) <= at && at <= std::max(x, y)) return s;
            }
        return SectionId::none;
    };
    TrainMark train;
    train.id = static_cast<TrainId>(1);
    const auto ids = [&](const std::int8_t dir, const SectionId at, const StationId last = StationId::none) {
        train.dir = dir;
        train.sections = {at};
        std::string text;
        for (const auto i : warnings_ahead(in, state, train, marks, last)) text += std::to_string(marks[i].id) + " ";
        return text;
    };
    const auto near_a = on_stretch(ab, "I", 1'500'000);
    check(near_a != SectionId::none, "a section of the first stretch");
    check(ids(+1, near_a) == "3 4 5 1 ", "an odd train from Сосновка has those of the odd tracks before it, in their order: " + ids(+1, near_a));
    check(ids(+1, near_a, b) == "3 4 ", "no farther than its plan's last station");
    check(ids(+1, on_stretch(bc, "I", 15'500'000)).empty(), "none it has run over");
    check(ids(+1, on_stretch(bc, "I", 12'200'000)) == "1 " || ids(+1, on_stretch(bc, "I", 12'200'000)) == "5 1 ", "one it is on is still its own: " + ids(+1, on_stretch(bc, "I", 12'200'000)));
    check(ids(-1, on_stretch(bc, "II", 15'500'000)) == "2 4 ", "an even train has the even track's: " + ids(-1, on_stretch(bc, "II", 15'500'000)));
    check(ids(+1, section("Берёзово:3П")) == "4 5 1 " && ids(+1, section("Берёзово:5П")) == "5 1 ", "at a station: its own track's, not another's: " + ids(+1, section("Берёзово:5П")));
    check(ids(0, near_a).empty(), "a train that has no way yet has none");
    // Along the wrong track: the direction the track has now says which.
    state.stretches[ix(bc)][track(bc, "I")].dir = -1;
    state.stretches[ix(bc)][track(bc, "II")].dir = +1;
    check(ids(+1, near_a) == "3 4 2 ", "with the directions changed it is the other track's: " + ids(+1, near_a));
    (void)a;
    (void)d;
}

// A train's marks by hand: what the rules take, over a book of events written here.
void test_hand_rules(const std::shared_ptr<const sim::Line>& line) {
    const auto& in = *line->infra;
    const auto a = in.station("Сосновка"), b = in.station("Берёзово"), c = in.station("Липовая");
    using K = GraphEvent::Kind;
    const auto event = [&](const K kind, const StationId station, const Tick tick) {
        GraphEvent e;
        e.kind = kind;
        e.tick = tick;
        e.train = static_cast<TrainId>(5);
        e.number = "2001";
        e.train_kind = 1;
        e.dir = +1;
        e.station = station;
        return e;
    };
    State state;
    state.tick = 10000;
    std::vector<GraphMark> marks;
    // Passed Сосновка, nothing at Берёзово, stood at Липовая.
    std::vector<GraphEvent> events{event(K::appeared, StationId::none, 0), event(K::passed, a, 1000), event(K::arrived, c, 5000), event(K::departed, c, 6000)};
    const GraphBook book{in, state, marks, events, 43200};
    const Actor dsp{4, 0, Role::dsp, {b}}, dnc{9, 0, Role::dnc, {}};
    std::uint64_t next = 1;
    const auto put = [&](const K kind, const StationId station, const Tick tick, const Actor& who, const StationId seat) {
        GraphMark m;
        m.kind = GraphMark::Kind::hand;
        m.train = static_cast<TrainId>(5);
        m.station = station;
        m.event = kind;
        m.tick = tick;
        auto answer = ask_mark(book, m, who, "Иванов", seat);
        for (auto& w : answer.written) {
            if (w.id == 0) w.id = next++;
            const auto it = std::find_if(marks.begin(), marks.end(), [&](const GraphMark& o) { return o.id == w.id; });
            if (it != marks.end()) *it = w;
            else marks.push_back(w);
        }
        return answer;
    };
    auto got = put(K::arrived, b, 3000, dsp, b);
    check(got.refused.empty() && marks.size() == 1 && marks[0].number == "2001" && marks[0].author == "Иванов" && marks[0].from.districts == std::vector<StationId>{b} &&
              got.journal.size() == 1 && got.journal[0].station == b && got.journal[0].text.find("2001") != std::string::npos,
          "an arrival the automaton did not mark is put, with the train's number, who put it and a line of the journal: " + got.refused);
    got = put(K::arrived, b, 3100, dnc, StationId::none);
    check(got.refused.empty() && marks.size() == 1 && marks[0].tick == 3100 && marks[0].from.role == Role::dnc && got.journal.size() == 1, "put again, the last stands, and the journal has both");
    check(!put(K::passed, b, 3200, dsp, b).refused.empty() && marks.size() == 1, "a train that arrived did not pass");
    check(!put(K::departed, b, 2900, dsp, b).refused.empty(), "it does not depart before it arrives");
    check(put(K::departed, b, 3300, dsp, b).refused.empty() && marks.size() == 2, "and departs after");
    check(!put(K::arrived, c, 5100, dnc, StationId::none).refused.empty() && !put(K::passed, c, 5500, dnc, StationId::none).refused.empty() &&
              !put(K::passed, a, 900, dnc, StationId::none).refused.empty(),
          "where the automaton marked, nothing is put");
    check(!put(K::arrived, a, 900, dsp, b).refused.empty() && !put(K::arrived, b, 20000, dsp, b).refused.empty(), "not at another's station, not in the time to come");
    check(put(K::arrived, b, 9000, dsp, b).refused.empty() && marks.size() == 3, "back at Берёзово after Липовая: another visit, another arrival");
    // Among the train's events.
    const auto merged = with_hand_marks(events, marks);
    std::string order;
    for (const auto& e : merged) order += std::to_string(e.tick) + (e.hand != 0 ? "h " : " ");
    check(order == "0 1000 3100h 3300h 5000 6000 9000h ", "the marks by hand are in their places among the events: " + order);
    // A train the trackers lost after Липовая, marked at Берёзово later: it had not left the line.
    auto lost = events;
    lost.push_back(events.back());
    lost.back().kind = K::left;
    lost.back().tick = 6500;
    lost.back().station = StationId::none;
    const auto kinds = [&](const std::vector<GraphMark>& with) {
        int gone = 0;
        for (const auto& e : with_hand_marks(lost, with)) gone += e.kind == K::left ? 1 : 0;
        return gone;
    };
    check(kinds(marks) == 0 && kinds({marks[0], marks[1]}) == 1, "a mark after the train was lost takes it on from there");
    check(merged[2].train_kind == 1 && merged[2].dir == +1 && merged[2].number == "2001", "as events of that train");
    // An automatic one that comes after all.
    events.insert(events.begin() + 2, event(K::arrived, b, 3050));
    const auto late = automatic_came(book, {events[2]});
    check(late.written.size() == 1 && late.written[0].removed && late.written[0].tick == 3100 && late.journal.size() == 1, "an automatic arrival takes the place of the one by hand, of that visit only");
    // A shunting unit has no thread.
    std::vector<GraphEvent> shunting{event(K::arrived, a, 10)};
    shunting[0].train_kind = 3;
    GraphMark m;
    m.kind = GraphMark::Kind::hand;
    m.train = static_cast<TrainId>(5);
    m.station = b;
    m.event = K::arrived;
    m.tick = 20;
    const std::vector<GraphMark> none;
    check(!ask_mark({in, state, none, shunting, 0}, m, dnc, {}, StationId::none).refused.empty(), "a shunting unit gets no marks by hand");
    m.train = static_cast<TrainId>(77);
    check(!ask_mark(book, m, dnc, {}, StationId::none).refused.empty(), "nor a train nobody has seen");
}

// The same through a room, with the trainer's trains; and a recording is the same with every mark and without.
void test_hand_marks(const std::shared_ptr<const sim::Line>& line) {
    Net net(line), bare(line);
    const auto& in = net.in();
    const auto berezovo = in.station("Берёзово");
    wire::SeatAsk dsp, dnc;
    dsp.station = berezovo;
    dnc.role = Role::dnc;
    dnc.sections = {line->name};
    for (auto* n : {&net, &bare}) {
        n->come(11, "Иванов", dsp);
        n->come(12, "Петров", dnc);
        n->run(20 * tps);
    }
    // A train on its way that Берёзово has not seen yet.
    const auto& trains = net.room.simulator().world().state().trains;
    const TrainMark* going = nullptr;
    for (const auto& t : trains)
        if (t.kind != 3 && t.dir != 0 && std::none_of(net.seats[11].events.begin(), net.seats[11].events.end(), [&](const GraphEvent& e) { return e.train == t.id && e.station == berezovo; }))
            going = &t;
    check(going != nullptr, "a train is on its way to Берёзово");
    if (!going) return;
    const auto id = going->id;
    GraphMark ask;
    ask.kind = GraphMark::Kind::hand;
    ask.train = id;
    ask.station = berezovo;
    ask.event = GraphEvent::Kind::arrived;
    ask.tick = net.room.simulator().tick();
    net.mark(11, ask);
    const auto* m = net.seats[12].marks.of(GraphMark::Kind::hand);
    check(m && m->train == id && m->event == GraphEvent::Kind::arrived && m->author == "Иванов", "the ДСП's mark goes to the ДНЦ too");
    GraphMark work;
    work.kind = GraphMark::Kind::possession;
    work.station = berezovo;
    work.tick = ask.tick;
    work.until = ask.tick + 3000;
    net.mark(12, work);
    work.kind = GraphMark::Kind::warning;
    work.at_mm = in.at(berezovo).at_mm;
    work.to_mm = work.at_mm + 100'000;
    work.speed_kmh = 25;
    net.mark(12, work);
    net.run(1200 * tps);
    bare.run(1200 * tps);
    const auto& with = net.room.simulator();
    const auto& without = bare.room.simulator();
    check(sim::write_recording(sim::make_recording(with), with) == sim::write_recording(sim::make_recording(without), without), "the recording is the same with the marks and without");
    check(state_hash(net.room.simulator().world().state(), in) == state_hash(bare.room.simulator().world().state(), in), "and so is the interlocking's state");
}

} // namespace

int main(int argc, char** argv) {
    const std::filesystem::path file = std::filesystem::path(OPENRTS_SOURCE_DIR) / "arm" / "demo" / "sim-line.json5";
    auto loaded = sim::load_line(file);
    if (!loaded.ok()) {
        std::fprintf(stderr, "FAIL: the line does not read: %s\n", loaded.error.c_str());
        return 1;
    }
    if (argc > 1 && std::string(argv[1]) == "--times") {
        print_times(loaded.line);
        return 0;
    }
    test_norms(loaded.line, file);
    test_held(loaded.line, true);
    {
        const auto bare = line_with(file, "middle: 2, running: {passenger: 360, freight: 480, suburban: 420}", "middle: 2");
        check(bare != nullptr && bare->run_norm(bare->infra->stretch("Берёзово — Липовая"), 1, -1, false, true) == 0, "a line with a stretch's norms taken away");
        if (bare) test_held(bare, false);
    }
    test_clear_run(loaded.line);
    test_schedule(loaded.line, argc > 1 && std::string(argv[1]) == "--schedule");
    test_outside(loaded.line);
    test_text_marks(loaded.line);
    test_places(loaded.line);
    test_works(loaded.line);
    test_mark_rights(loaded.line);
    test_warnings_ahead(loaded.line);
    test_hand_rules(loaded.line);
    test_hand_marks(loaded.line);
    if (failures != 0) {
        std::fprintf(stderr, "%d failed\n", failures);
        return 1;
    }
    std::printf("signalling graph: ok\n");
    return 0;
}
