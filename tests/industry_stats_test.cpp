// The industry's statistics (include/openrts/server/industry_stats.hpp):
// loading and unloading by the player who sent the car's loads, the loaded
// cars' runs by the train's driver, a car first seen loaded, JSON and CSV.
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include <openrts/server/industry_stats.hpp>

namespace {

using openrts::server::IndustryRecord;
using openrts::server::IndustryStats;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

[[nodiscard]] bool near(const double a, const double b) { return std::abs(a - b) < 1e-6 * (std::max)(1.0, std::abs(b)); }

[[nodiscard]] const IndustryRecord* of(const IndustryStats& stats, const std::string& nick) {
    const auto found = stats.players().find(nick);
    return found == stats.players().end() ? nullptr : &found->second;
}

using Loads = std::vector<IndustryStats::Load>;

} // namespace

int main() {
    IndustryStats stats;
    stats.clear("2026-12-09 19:00");
    const std::vector<std::uint32_t> train{1, 2};

    // A pours coal into car 1 in two goes: one car loaded, 60 t.
    stats.set_loads(1, Loads{{"coal", 20000.0}}, "A");
    stats.set_loads(1, Loads{{"coal", 60000.0}}, "A");
    const auto* a = of(stats, "A");
    check(a && near(a->loaded_kg, 60000.0) && a->cars_loaded == 1, "A loaded 60 t into one car");
    check(a && near(a->cargo.at("coal").loaded_kg, 60000.0), "A's coal");

    // B's train with car 1 (loaded) and car 2 (empty).
    stats.set_loads(2, Loads{}, "A");
    stats.ran(train, 150.0, "B");
    const auto* b = of(stats, "B");
    check(b && near(b->tonne_km, 60.0 * 0.15) && near(b->car_km, 0.15), "150 m: 9 tonne-km, the empty car not counted");
    check(b && b->cars_moved == 0, "150 m is not a moved car yet");
    stats.ran(train, 100.0, "B");
    b = of(stats, "B");
    check(b && b->cars_moved == 1 && near(b->tonne_km, 15.0), "250 m: one loaded car moved, 15 tonne-km");
    stats.ran(train, 5000.0, "B");
    check(of(stats, "B")->cars_moved == 1, "the same loading counts once");

    // Nobody's train: counted in no one's work.
    const auto before_nobody = stats.total().tonne_km;
    stats.ran(train, 1000.0, "");
    check(near(stats.total().tonne_km, before_nobody), "a run without a driver counts for no one");

    // C empties car 1 at a trestle in steps; B runs it empty.
    stats.set_loads(1, Loads{{"coal", 25000.0}}, "C");
    stats.set_loads(1, Loads{}, "C");
    const auto* c = of(stats, "C");
    check(c && near(c->unloaded_kg, 60000.0) && c->cars_unloaded == 1, "C unloaded 60 t, one car");
    const auto b_km = of(stats, "B")->tonne_km;
    stats.ran(train, 1000.0, "B");
    check(near(of(stats, "B")->tonne_km, b_km), "an empty car makes no tonne-km");

    // Loaded again: a new loading, moved again.
    stats.set_loads(1, Loads{{"coal", 10000.0}}, "A");
    stats.ran(train, 300.0, "B");
    check(of(stats, "A")->cars_loaded == 2 && of(stats, "B")->cars_moved == 2, "a car loaded again counts again");

    // A car first seen with loads the server kept: only the growth counts.
    stats.set_loads(3, Loads{{"coal", 30000.0}, {"ash", 5000.0}}, "D", Loads{{"coal", 30000.0}});
    const auto* d = of(stats, "D");
    check(d && near(d->loaded_kg, 5000.0) && d->cars_loaded == 0, "D topped up 5 t of ash on a loaded car");

    // A car put back loaded, first seen running.
    check(!stats.knows(4), "car 4 unknown");
    stats.know_loads(4, Loads{{"gravel", 20000.0}});
    const std::vector<std::uint32_t> one{4};
    stats.ran(one, 1000.0, "E");
    check(of(stats, "E") && near(of(stats, "E")->tonne_km, 20.0) && of(stats, "E")->cars_moved == 1, "a known car's run counts");
    check(!of(stats, "E") || near(of(stats, "E")->loaded_kg, 0.0), "knowing a car's loads credits no one");

    // The total, JSON back and forth, CSV.
    const auto total = stats.total();
    check(near(total.loaded_kg, 75000.0) && near(total.unloaded_kg, 60000.0), "the total");
    IndustryStats again;
    std::string error;
    check(again.read_json(stats.json(), error), "the JSON reads back: " + error);
    check(again.since() == "2026-12-09 19:00" && again.players().size() == stats.players().size(), "since and the players");
    const auto* back = of(again, "B");
    check(back && back->cars_moved == 2 && near(back->tonne_km, of(stats, "B")->tonne_km), "B's record back");
    check(of(again, "D") && near(of(again, "D")->cargo.at("ash").loaded_kg, 5000.0), "D's ash back");
    check(!again.read_json("{\"format\": \"something else\"}", error), "another file is refused");
    const auto csv = stats.csv([](const std::string& cargo) { return cargo == "coal" ? std::string("Coal") : cargo; });
    check(csv.rfind("\xEF\xBB\xBF", 0) == 0, "the CSV starts with UTF-8's mark");
    check(csv.find("Coal;70,00;60,00") != std::string::npos, "the cargo row with decimal commas");
    check(csv.find("\nB;0,00;0;0,00;0;2;") != std::string::npos, "B's row");

    // Counting anew.
    const auto changes = stats.changes();
    stats.clear("2026-12-10 10:00");
    check(stats.players().empty() && stats.since() == "2026-12-10 10:00" && stats.changes() > changes, "counted anew");
    stats.ran(train, 300.0, "B");
    check(of(stats, "B") && of(stats, "B")->cars_moved == 1, "a car's run starts again after a reset");

    if (failures == 0) std::cout << "industry stats: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
