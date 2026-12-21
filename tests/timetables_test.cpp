// The timetables' library (timetables/, docs/timetables.md), with no line of
// the interlocking and no route:
//   - a train's category by its number, its parity;
//   - the file: written and read back the same, its errors with their place;
//   - the remarks on a timetable (check);
//   - the train model: a freight train and a passenger one on the level, on a
//     rise, under a limit (lower from the head, higher once the whole train is
//     past), a stop, a stall; the old engine's train as a special case;
//   - the conflicts of planned threads: one track of a station, the headway,
//     an overtaking, two trains against each other on one track, a thread
//     quicker than the running time;
//   - a late train's forecast;
//   - a timetable made from the running times: clear of conflicts.
// With a game folder (argv[1]): the timetable read from Kuban's scenarios.

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/timetables/analysis.hpp>
#include <openrts/timetables/rts_import.hpp>
#include <openrts/timetables/running.hpp>
#include <openrts/timetables/timetable.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

using namespace openrts;
namespace tt = openrts::timetables;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

constexpr std::int64_t km = 1'000'000;

void test_numbers() {
    check(tt::category_of_number("2001") == tt::Category::freight && tt::category_of_number("2998") == tt::Category::freight, "2001–2998 is freight");
    check(tt::category_of_number("301") == tt::Category::passenger && tt::category_of_number("698") == tt::Category::passenger, "301–698 is passenger");
    check(tt::category_of_number("6001") == tt::Category::suburban && tt::category_of_number("6998") == tt::Category::suburban, "6001–6998 is suburban");
    check(tt::category_of_number("М51") == tt::Category::other && tt::category_of_number("3001") == tt::Category::other &&
              tt::category_of_number("") == tt::Category::other,
          "any other number tells no category");
    check(tt::category_of_number("6014/6013") == tt::Category::suburban, "a double number goes by its first");
    check(tt::parity_of_number("2001") == +1 && tt::parity_of_number("2002") == -1 && tt::parity_of_number("М") == 0, "the number's parity");
    check(tt::clock_from("08:15") == 8 * 3600 + 15 * 60 && tt::clock_from("8:15:30") == 8 * 3600 + 15 * 60 + 30 && tt::clock_from("24:10") == 24 * 3600 + 600,
          "a clock reads, past midnight too");
    check(!tt::clock_from("0815") && !tt::clock_from("08:75") && !tt::clock_from("a:b") && !tt::clock_from(""), "what is no clock is none");
    check(tt::clock_text(8 * 3600 + 15 * 60) == "08:15" && tt::clock_text(8 * 3600 + 15 * 60 + 30) == "08:15:30" && tt::clock_text(-1).empty(), "a clock is written");
    check(tt::category_from("suburban") == tt::Category::suburban && !tt::category_from("fast"), "a category's word");
}

tt::Timetable sample() {
    tt::Timetable t;
    t.name = "Проба";
    t.route = "Test";
    t.stations = {"А", "Б", "В", "Г"};
    tt::Train s;
    s.number = "6001";
    s.composition = {220, 10, 560, 4000, 120};
    s.calls = {{"А", "4", -1, 8 * 3600, tt::CallKind::passenger, 0, {}},
               {"Б", "", 8 * 3600 + 600, 8 * 3600 + 660, tt::CallKind::passenger, 30, {}},
               {"В", "", -1, 8 * 3600 + 1200, tt::CallKind::pass, 0, {}},
               {"Г", "2", 8 * 3600 + 1800, -1, tt::CallKind::passenger, 0, "конечная"}};
    t.trains.push_back(s);
    tt::Train f;
    f.number = "2002";
    f.direction = -1;
    f.note = "порожняк";
    f.calls = {{"Г", "", -1, 8 * 3600, tt::CallKind::pass, 0, {}},
               {"Б", "3", 8 * 3600 + 1500, 8 * 3600 + 2100, tt::CallKind::technical, 300, {}},
               {"А", "", -1, 8 * 3600 + 2700, tt::CallKind::pass, 0, {}}};
    t.trains.push_back(f);
    tt::Train o;
    o.number = "Х7";
    o.category = tt::Category::passenger;
    o.calls = {{"А", "", 9 * 3600, 9 * 3600 + 120, tt::CallKind::technical, 0, {}}, {"Б", "", -1, 9 * 3600 + 900, tt::CallKind::pass, 0, {}}};
    t.trains.push_back(o);
    return t;
}

void test_file() {
    const auto t = sample();
    const auto text = tt::write(t);
    const auto back = tt::read(text);
    check(back.ok(), "a written timetable reads: " + back.error);
    if (!back.ok()) return;
    check(*back.timetable == t, "and is the same");
    check(back.notes.empty(), "with nothing odd in it");
    check(tt::write(*back.timetable) == text, "written again it is the same text");
    check(back.timetable->trains[0].kind() == tt::Category::suburban && back.timetable->trains[2].kind() == tt::Category::passenger,
          "a category by the number, or the file's own");
    check(back.timetable->direction_of(back.timetable->trains[0]) == +1 && back.timetable->direction_of(back.timetable->trains[1]) == -1,
          "a train's way by its stations, or as it says");

    // By hand, loosely: numbers for times, the stop's kind by the category.
    const auto loose = tt::read(R"({trains: [{number: 301, calls: [{station: "А", departure: 28800}, {station: "Б", arrival: "08:10", departure: "08:12"},
                                    {station: "В", pass: "08:20"}]}], colour: "red"})");
    check(loose.ok() && loose.timetable->trains.size() == 1, "a file written by hand reads");
    if (loose.ok()) {
        const auto& train = loose.timetable->trains[0];
        check(train.number == "301" && train.calls.size() == 3 && train.calls[0].departure_s == 28800, "its number and times as numbers");
        check(train.calls[1].kind == tt::CallKind::passenger && train.calls[2].kind == tt::CallKind::pass, "a passenger train's stop is for passengers, a pass is a pass");
        check(loose.notes.size() == 1, "an unknown word is a note, not an error");
    }
    check(!tt::read("{trains: [{number: \"1\", category: \"fast\"}]}").ok(), "an unknown category is an error");
    check(!tt::read("{trains: [{number: \"1\", calls: [{station: \"А\", arrival: \"8.15\"}]}]}").ok(), "a time that is no time is an error");
    check(!tt::read("{trains: [{calls: []}]}").ok(), "a train with no number is an error");
    check(!tt::read("{format: 99, trains: []}").ok(), "a newer format is refused");
    check(!tt::read("{kind: \"openrts-line\", trains: []}").ok(), "another kind of file is refused");
    check(!tt::read("[1, 2").ok(), "a broken file is refused");
    const auto place = tt::read("{trains: [\n {number: \"1\", calls: [{station: \"\"}]}]}");
    check(!place.ok() && place.error.find('2') != std::string::npos, "an error names its place in the file: " + place.error);
}

void test_check() {
    auto t = sample();
    auto issues = tt::check(t);
    const auto has = [&](const tt::Issue::Kind kind) { return std::any_of(issues.begin(), issues.end(), [&](const tt::Issue& i) { return i.kind == kind; }); };
    check(issues.empty(), "the sample has nothing wrong: " + (issues.empty() ? std::string() : issues.front().text));
    t.trains.push_back(t.trains[0]);
    t.trains[1].calls[1].departure_s = t.trains[1].calls[1].arrival_s + 60;
    t.trains[0].calls[2].departure_s = 7 * 3600;
    t.trains[2].category.reset();
    t.trains[2].calls[1].station = "Я";
    tt::Train empty;
    empty.number = "2010";
    t.trains.push_back(empty);
    issues = tt::check(t);
    check(has(tt::Issue::Kind::same_number), "a number twice is found");
    check(has(tt::Issue::Kind::short_dwell), "a stop shorter than it must be is found");
    check(has(tt::Issue::Kind::time_order), "a time before the one before it is found");
    check(has(tt::Issue::Kind::no_category), "a number with no category is found");
    check(has(tt::Issue::Kind::unknown_station), "a station that is not of the line is found");
    check(has(tt::Issue::Kind::no_calls), "a train with no call is found");
    t = sample();
    std::swap(t.trains[1].calls[1], t.trains[1].calls[2]);
    t.trains[1].calls[1].station = "А";
    t.trains[1].calls[2].station = "Б";
    issues = tt::check(t);
    check(has(tt::Issue::Kind::station_order), "a train that turns back on its way is found");
    const std::vector<std::string> longer{"А", "Б", "В", "Г", "Д"};
    issues = tt::check(sample(), longer);
    check(has(tt::Issue::Kind::station_unserved), "a station no train is at is found");
}

tt::PathProfile level(const std::int64_t length, const std::int32_t limit_kmh = 0) {
    tt::PathProfile p;
    p.length_mm = length;
    if (limit_kmh > 0) p.limits.push_back({0, tt::mm_s_of_kmh(limit_kmh)});
    p.grades.push_back({0, 0});
    return p;
}

void test_running() {
    const auto freight = tt::dynamics_of(tt::Category::freight);
    const auto passenger = tt::dynamics_of(tt::Category::passenger);
    const auto suburban = tt::dynamics_of(tt::Category::suburban);
    check(freight.vmax_mm_s == tt::mm_s_of_kmh(80) && passenger.vmax_mm_s == tt::mm_s_of_kmh(120), "the categories' own speeds");
    check(tt::acceleration(freight, 0, 0) < tt::acceleration(passenger, 0, 0) && tt::acceleration(passenger, 0, 0) < tt::acceleration(suburban, 0, 0),
          "a suburban train starts quicker than a passenger one, that quicker than a freight one");
    check(tt::acceleration(freight, tt::mm_s_of_kmh(60), 0) < tt::acceleration(freight, tt::mm_s_of_kmh(10), 0), "at speed the power gives less");
    check(tt::acceleration(freight, tt::mm_s_of_kmh(60), 9000) < 0, "a freight train loses speed on 9 per mille at 60 km/h");
    check(tt::acceleration(freight, tt::mm_s_of_kmh(60), -9000) > tt::acceleration(freight, tt::mm_s_of_kmh(60), 0), "and gains on a fall");
    check(tt::braking(freight, 9000) > tt::braking(freight, 0) && tt::braking(freight, -9000) < tt::braking(freight, 0), "a rise helps the brakes, a fall hinders them");
    check(tt::braking(freight, -100000) >= 50, "the braking never goes to nothing");
    check(tt::speed_for(0, 0, 700) == 0 && tt::speed_for(tt::braking_distance(20000, 5000, 700), 5000, 700) >= 19990, "a braking curve and its distance agree");

    // A heavier train of the same power is weaker; a file's own mass and power are taken.
    const auto heavy = tt::dynamics_of(tt::Category::freight, {0, 0, 6000, 6400, 0});
    const auto light = tt::dynamics_of(tt::Category::freight, {0, 0, 2000, 6400, 0});
    check(heavy.power_w_t < light.power_w_t && heavy.power_w_t == 6400 * 1000 / 6000, "the power by the mass is the file's");
    const auto counted = tt::dynamics_of(tt::Category::freight, {0, 60, 0, 0, 70});
    check(counted.vmax_mm_s == tt::mm_s_of_kmh(70) && counted.power_w_t == 6400 * 1000 / (190 + 60 * 72), "a train of 60 cars is weighed by its cars");
    check(tt::usual_length_m(tt::Category::freight, {0, 60, 0, 0, 0}) == 60 * 14 + 20 && tt::usual_length_m(tt::Category::suburban) == 220, "a train's length by its cars or its category");

    // On the level.
    const auto flat = level(20 * km);
    const auto f = tt::run(flat, freight, {0, 20 * km, 850'000, true, true, -1});
    const auto p = tt::run(flat, passenger, {0, 20 * km, 420'000, true, true, -1});
    check(!f.stalled && !p.stalled && f.exit_mm_s == 0, "both get there and stand");
    check(f.top_mm_s == freight.vmax_mm_s, "20 km is enough for a freight train to reach its 80 km/h");
    check(p.seconds() < f.seconds(), "the passenger train is the quicker");
    // 20 km at 80 km/h is 15 min; with the start and the stop a freight train takes 17 to 21.
    check(f.seconds() > 16 * 60 && f.seconds() < 22 * 60, "a freight train's 20 km from a stand to a stand: " + std::to_string(f.seconds()) + " s");
    check(p.seconds() > 10 * 60 && p.seconds() < 14 * 60, "a passenger train's: " + std::to_string(p.seconds()) + " s");

    // A rise of 9 per mille: the freight train cannot hold 80.
    auto rise = level(20 * km);
    rise.grades = {{0, 0}, {5 * km, 9000}, {15 * km, 0}};
    const auto fr = tt::run(rise, freight, {0, 20 * km, 850'000, false, false, -1});
    const auto ff = tt::run(flat, freight, {0, 20 * km, 850'000, false, false, -1});
    check(!fr.stalled && fr.seconds() > ff.seconds() + 60 && fr.least_mm_s < tt::mm_s_of_kmh(60), "the rise costs the freight train its speed: " +
                                                                                                    std::to_string(tt::kmh_of_mm_s(fr.least_mm_s)) + " km/h at the least");
    const auto pr = tt::run(rise, passenger, {0, 20 * km, 420'000, false, false, -1});
    const auto pf = tt::run(flat, passenger, {0, 20 * km, 420'000, false, false, -1});
    check(pr.seconds() - pf.seconds() < fr.seconds() - ff.seconds(), "the passenger train loses less on it");
    // And one too steep for a heavy train from a stand.
    auto wall = level(5 * km);
    wall.grades = {{0, 30000}};
    check(tt::run(wall, heavy, {0, 5 * km, 850'000, true, false, -1}).stalled, "a train of 6000 t does not start on 30 per mille");
    check(tt::run_norm(wall, heavy, 0, 5 * km, 850'000).run_s == 0, "and has no running time there");

    // A limit: lower from the head on, higher once the whole train is past.
    auto limited = level(20 * km, 80);
    limited.limits = {{0, tt::mm_s_of_kmh(80)}, {8 * km, tt::mm_s_of_kmh(40)}, {10 * km, tt::mm_s_of_kmh(80)}};
    check(limited.limit_over(7 * km, 7 * km + 900'000) == tt::mm_s_of_kmh(80), "before the limit: the line's");
    check(limited.limit_over(7 * km + 500'000, 8 * km + 100'000) == tt::mm_s_of_kmh(40), "the head past the post: the lower limit");
    check(limited.limit_over(9 * km + 500'000, 10 * km + 300'000) == tt::mm_s_of_kmh(40), "the tail still under it: the lower limit holds");
    check(limited.limit_over(10 * km + 1, 10 * km + 900'000) == tt::mm_s_of_kmh(80), "the whole train past it: the higher one");
    const auto fl = tt::run(limited, freight, {0, 20 * km, 850'000, false, false, -1});
    check(fl.seconds() > ff.seconds() + 60 && fl.least_mm_s <= tt::mm_s_of_kmh(40), "2 km at 40 cost a freight train over a minute: " +
                                                                                       std::to_string(fl.seconds() - ff.seconds()) + " s");
    // It is down to 40 at the post, not after it.
    const auto to_post = tt::run(limited, freight, {0, 8 * km, 850'000, false, false, -1});
    check(to_post.exit_mm_s <= tt::mm_s_of_kmh(40) + 100, "it is at 40 km/h when its head reaches the post: " + std::to_string(tt::kmh_of_mm_s(to_post.exit_mm_s)));

    // The running time of a stretch and what a start and a stop add.
    const auto norm = tt::run_norm(flat, freight, 0, 20 * km, 850'000);
    check(norm.run_s >= 15 * 60 && norm.run_s <= 15 * 60 + 2 && norm.start_s > 30 && norm.start_s < 240 && norm.stop_s > 10 && norm.stop_s < 60,
          "a freight train's norm on 20 km: " + std::to_string(norm.run_s) + " s, +" + std::to_string(norm.start_s) + " from a stand, +" +
              std::to_string(norm.stop_s) + " to a stop");

    // The old engine's train: 0.3 m/s² up, 0.7 m/s² down, no power limit, no resistance.
    tt::Dynamics old;
    old.vmax_mm_s = tt::mm_s_of_kmh(80);
    std::int32_t v = 0;
    for (int i = 0; i < 100; ++i) v = tt::next_speed(old, v, {});
    check(v == 3000, "the engine's old train gathers 0.3 m/s² whatever its speed");
    for (int i = 0; i < 10; ++i) v = tt::next_speed(old, v, {0, 0, 0});
    check(v == 2300, "and brakes at 0.7 m/s²");

    tt::PathProfile a = level(3 * km, 60), b = level(2 * km, 60);
    b.limits.push_back({1 * km, tt::mm_s_of_kmh(40)});
    b.grades = {{0, 0}, {500'000, 4000}};
    a.append(b);
    check(a.length_mm == 5 * km && a.limits.size() == 2 && a.limits[1].at_mm == 4 * km && a.grades.size() == 2 && a.grades[1].at_mm == 3 * km + 500'000,
          "two parts of a way joined: the same limit and grade are not written twice");
    const auto sum = a.summary(0, 5 * km);
    check(sum.rise_ppm == 4000 && sum.fall_ppm == 0 && sum.least_mm_s == tt::mm_s_of_kmh(40) && sum.most_mm_s == tt::mm_s_of_kmh(60), "a way's steepest and slowest");
}

tt::LineModel line_of() {
    tt::LineModel line;
    line.name = "Проба";
    const char* names[] = {"А", "Б", "В", "Г"};
    for (int i = 0; i < 4; ++i) {
        tt::LineStation s;
        s.name = names[i];
        s.at_mm = i * 20 * km;
        s.tracks = {"I", "II", "3", "4", "5", "6"};
        s.main_tracks = {"I", "II"};
        s.platform = true;
        line.stations.push_back(std::move(s));
    }
    const auto flat = level(20 * km);
    for (int i = 0; i < 3; ++i) {
        tt::LineStretch stretch;
        for (std::size_t c = 0; c < tt::category_count; ++c) {
            const auto category = static_cast<tt::Category>(c);
            const auto norm = tt::run_norm(flat, tt::dynamics_of(category), 0, 20 * km, tt::usual_length_m(category) * 1000);
            stretch.norms[c] = {norm, norm};
        }
        line.stretches.push_back(stretch);
    }
    return line;
}

tt::Train through(const std::string& number, const int dir, const std::int32_t start, const std::int32_t stretch_s) {
    tt::Train t;
    t.number = number;
    const char* names[] = {"А", "Б", "В", "Г"};
    for (int k = 0; k < 4; ++k) t.calls.push_back({names[dir > 0 ? k : 3 - k], "", -1, start + k * stretch_s, tt::CallKind::pass, 0, {}});
    return t;
}

void test_conflicts() {
    auto line = line_of();
    check(line.index("В") == 2 && line.index("Я") == -1, "a station's place on the line");
    const auto freight_run = line.run_s(0, 1, tt::Category::freight, false, false);
    check(freight_run >= 15 * 60 && freight_run <= 15 * 60 + 2 && line.run_s(0, 3, tt::Category::freight, false, false) == 3 * freight_run, "running times add up along the line");
    check(line.run_s(0, 3, tt::Category::freight, true, true) > 3 * freight_run + 40 && line.run_s(0, 3, tt::Category::freight, true, true) < 3 * freight_run + 300 && line.run_s(3, 0, tt::Category::freight, true, true) == line.run_s(0, 3, tt::Category::freight, true, true),
          "a start and a stop are added once each");

    tt::Timetable t;
    t.stations = line.station_names();
    const auto kinds = [&] {
        std::vector<tt::Conflict::Kind> k;
        for (const auto& c : tt::conflicts(t, line)) k.push_back(c.kind);
        return k;
    };
    const auto only = [&](const tt::Conflict::Kind kind) {
        const auto k = kinds();
        return !k.empty() && std::all_of(k.begin(), k.end(), [&](const tt::Conflict::Kind x) { return x == kind; });
    };
    // Two freight trains ten minutes apart, each way: nothing.
    t.trains = {through("2001", +1, 8 * 3600, 16 * 60), through("2003", +1, 8 * 3600 + 600, 16 * 60), through("2002", -1, 8 * 3600, 16 * 60)};
    check(kinds().empty(), "trains ten minutes apart and a train the other way on two tracks do not conflict");
    // Three minutes apart: the headway.
    t.trains[1] = through("2003", +1, 8 * 3600 + 180, 16 * 60);
    check(only(tt::Conflict::Kind::headway) && kinds().size() == 3, "three minutes apart is under the headway, on each stretch");
    // A passenger train that leaves after the freight one and arrives before it: an overtaking between stations.
    t.trains[1] = through("301", +1, 8 * 3600 + 600, 10 * 60);
    auto found = tt::conflicts(t, line);
    check(std::any_of(found.begin(), found.end(), [](const tt::Conflict& c) { return c.kind == tt::Conflict::Kind::overtaking && c.station == "Б" && c.to == "В"; }),
          "a passenger train overtaking a freight one between Б and В is found");
    // One track: the trains against each other.
    t.trains = {through("2001", +1, 8 * 3600, 16 * 60), through("2002", -1, 8 * 3600, 16 * 60)};
    line.stretches[1].tracks = 1;
    found = tt::conflicts(t, line);
    check(found.size() == 1 && found[0].kind == tt::Conflict::Kind::opposing && found[0].a == "2001" && found[0].b == "2002", "on one track two trains run against each other");
    check(!found.empty() && found[0].text.find("2002") != std::string::npos, "and the conflict says who: " + (found.empty() ? std::string() : found[0].text));
    line.stretches[1].tracks = 2;
    // One track of a station.
    t.trains = {through("2001", +1, 8 * 3600, 16 * 60), through("2002", -1, 8 * 3600, 16 * 60)};
    t.trains[0].calls[1] = {"Б", "3", 8 * 3600 + 17 * 60, 8 * 3600 + 40 * 60, tt::CallKind::technical, 0, {}};
    t.trains[0].calls[2].departure_s += 30 * 60;
    t.trains[0].calls[3].departure_s += 30 * 60;
    t.trains[1].calls[2] = {"Б", "3", 8 * 3600 + 33 * 60, 8 * 3600 + 45 * 60, tt::CallKind::technical, 0, {}};
    t.trains[1].calls[3].departure_s += 20 * 60;
    check(only(tt::Conflict::Kind::station_track) && kinds().size() == 1, "two trains on track 3 of Б at once");
    t.trains[1].calls[2].track = "4";
    check(kinds().empty(), "on two tracks they do not conflict");
    // A thread quicker than the train can run.
    t.trains = {through("2001", +1, 8 * 3600, 12 * 60)};
    found = tt::conflicts(t, line);
    check(found.size() == 3 && found[0].kind == tt::Conflict::Kind::too_fast && found[0].seconds >= 3 * 60 && found[0].seconds <= 3 * 60 + 2, "a freight thread of 12 minutes a stretch is 3 minutes too quick");
    // Stations a train does not name are found by the distance.
    tt::Train sparse;
    sparse.number = "2005";
    sparse.calls = {{"А", "", -1, 9 * 3600, tt::CallKind::pass, 0, {}}, {"Г", "", -1, 9 * 3600 + 48 * 60, tt::CallKind::pass, 0, {}}};
    const auto thread = tt::thread_of(sparse, line);
    check(thread.size() == 4 && !thread[1].named && thread[1].departure_s == 9 * 3600 + 16 * 60 && thread[2].departure_s == 9 * 3600 + 32 * 60,
          "a thread between two named stations is cut at those between");
    check(tt::late_minutes(8 * 3600 + 5 * 60 + 59, 8 * 3600 + 5 * 60) == 0 && tt::late_minutes(8 * 3600 + 7 * 60, 8 * 3600 + 5 * 60 + 30) == 2 &&
              tt::late_minutes(8 * 3600, 8 * 3600 + 61) == -1,
          "minutes late are the clock's minutes");
}

void test_forecast() {
    const auto line = line_of();
    tt::Train train;
    train.number = "6001";
    // 18 min a stretch for a suburban train whose running time is about 10 to 12: room to make up.
    train.calls = {{"А", "", -1, 8 * 3600, tt::CallKind::passenger, 0, {}},
                   {"Б", "", 8 * 3600 + 18 * 60, 8 * 3600 + 20 * 60, tt::CallKind::passenger, 30, {}},
                   {"В", "", -1, 8 * 3600 + 38 * 60, tt::CallKind::pass, 0, {}},
                   {"Г", "", 8 * 3600 + 56 * 60, -1, tt::CallKind::passenger, 0, {}}};
    // On time: the plan.
    auto f = tt::forecast(train, 0, 8 * 3600, line);
    check(f.size() == 3 && f[0].arrival_s == train.calls[1].arrival_s && f[2].arrival_s == train.calls[3].arrival_s, "a train on time is forecast by its plan");
    // Ten minutes late from А: it makes some up on each stretch and at the stop.
    f = tt::forecast(train, 0, 8 * 3600 + 600, line);
    const std::int32_t late_b = f[0].arrival_s - train.calls[1].arrival_s, late_g = f[2].arrival_s - train.calls[3].arrival_s;
    check(late_b > 0 && late_b < 600 && late_g < late_b, "ten minutes late at А: " + std::to_string(late_b) + " s late at Б, " + std::to_string(late_g) + " s at Г");
    check(f[0].departure_s >= f[0].arrival_s + 30, "it stands no less than it must");
    // An hour late: nothing more to make up than the plan has to spare.
    f = tt::forecast(train, 0, 9 * 3600, line);
    check(f[2].arrival_s > train.calls[3].arrival_s + 30 * 60 && f[2].arrival_s < train.calls[3].arrival_s + 3600, "an hour late it is still late at the end, by less");
    // From its second call on.
    f = tt::forecast(train, 1, 8 * 3600 + 30 * 60, line);
    check(f.size() == 2 && f[0].station == "В" && f[0].departure_s > train.calls[2].departure_s, "the forecast from where it is now");
    check(tt::forecast(train, 3, 9 * 3600, line).empty() && tt::forecast(train, 9, 0, line).empty(), "past its last call there is nothing to forecast");
}

void test_generate() {
    const auto line = line_of();
    tt::GenerateOptions options;
    options.route = "Test";
    options.name = "Проба";
    const auto made = tt::generate(line, options);
    check(made.trains.size() >= 20, "four hours of trains: " + std::to_string(made.trains.size()));
    std::size_t suburban = 0, passenger = 0, freight = 0;
    for (const auto& train : made.trains) {
        const auto kind = train.kind();
        suburban += kind == tt::Category::suburban ? 1 : 0;
        passenger += kind == tt::Category::passenger ? 1 : 0;
        freight += kind == tt::Category::freight ? 1 : 0;
        check(train.calls.size() == line.stations.size(), "train " + train.number + " is at every station");
        check(tt::category_of_number(train.number) == kind, "train " + train.number + " has its category's number");
        check(tt::parity_of_number(train.number) == train.direction, "train " + train.number + " is odd the odd way");
        if (kind == tt::Category::suburban)
            check(std::all_of(train.calls.begin(), train.calls.end(), [](const tt::Call& c) { return c.kind == tt::CallKind::passenger; }), "a suburban train stops everywhere");
        if (kind == tt::Category::freight)
            check(train.calls.front().kind == tt::CallKind::pass && train.calls.back().kind == tt::CallKind::pass, "a freight train passes the line's ends");
    }
    check(suburban >= 8 && passenger >= 4 && freight >= 8, "of each category both ways");
    const auto issues = tt::check(made, line.station_names());
    check(issues.empty(), "the made timetable has nothing wrong: " + (issues.empty() ? std::string() : issues.front().text));
    const auto found = tt::conflicts(made, line);
    check(found.empty(), "and no conflict: " + (found.empty() ? std::string() : found.front().text));
    // It reads back from its file.
    const auto back = tt::read(tt::write(made));
    check(back.ok() && *back.timetable == made, "the made timetable is written and read the same");
    // No trains of a category that is switched off.
    options.freight_every_s = 0;
    const auto fewer = tt::generate(line, options);
    check(std::none_of(fewer.trains.begin(), fewer.trains.end(), [](const tt::Train& t) { return t.kind() == tt::Category::freight; }), "a category can be left out");
}

void content(const std::filesystem::path& root) {
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    vfs.build_index();
    const auto route = core::VirtualPath::parse("ROUTES/Kuban_RTS");
    if (!route) return;
    const std::vector<std::string> stations{"Краснодар-1",   "Краснодар-2", "Витаминкомбинат", "Титаровка",   "Ведмидивка", "Тимашевский обход", "Тимашевская-1",
                                            "Брюховецкая", "Новоминская", "Придорожная",     "Каневская", "Деревянковка", "Албаши",           "Староминская-Тимашевская"};
    const auto got = tt::import_rts_activities(vfs, *route, stations);
    std::printf("  Kuban's scenarios: %zu read, %zu trains, %zu with a schedule, %zu taken, %zu notes\n", got.activities, got.trains, got.scheduled, got.taken,
                got.notes.size());
    check(got.activities >= 2 && got.trains > 50, "Kuban's scenarios are read");
    const auto* train = got.timetable.find("310");
    check(train != nullptr, "train 310 of «Пассажирский поезд №310-1» is taken");
    if (!train) return;
    check(train->kind() == tt::Category::passenger && train->direction == -1, "it is a passenger train the even way");
    check(train->calls.size() == 5 && train->calls.front().station == "Староминская-Тимашевская" && train->calls.back().station == "Краснодар-1",
          "from Староминская to Краснодар-1 with five stops");
    check(train->calls[1].arrival_s == 20 * 3600 + 49 * 60 && train->calls[1].departure_s == 20 * 3600 + 52 * 60, "at Каневская 20:49 to 20:52");
    check(tt::check(got.timetable, stations).size() < got.timetable.trains.size() + stations.size(), "the remarks are few");
    const auto text = tt::write(got.timetable);
    const auto back = tt::read(text);
    check(back.ok() && *back.timetable == got.timetable, "the imported timetable is written and read the same");
}

} // namespace

int main(int argc, char** argv) {
    core::Utf8CommandLine command_line(argc, argv);
    core::utf8_console();
    ui::set_ui_language(ui::UiLanguage::russian);
    test_numbers();
    test_file();
    test_check();
    test_running();
    test_conflicts();
    test_forecast();
    test_generate();
    if (argc > 1) content(core::utf8_path(argv[1]));
    if (failures == 0) std::printf("timetables: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
