// Where the cars go to be loaded and unloaded, in the single player's game
// (viewer/src/car_works.cpp): chosen when a train appears, the next after a
// car is worked, by hand, through a save; a network game's as told.

#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include <openrts/simulation/cargo.hpp>

#include "../viewer/src/car_works.hpp"
#include "industry_station.hpp"

using namespace openrts;
using namespace openrts::industry_station;
using viewer::CarWorks;

namespace {

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL: " << what << '\n';
}

} // namespace

int main() {
    const auto net = station();
    auto route = std::make_shared<industry::RouteIndustries>();
    route->industries = quarry_yard().build(*net);
    const auto type = gondola_type();
    const auto& gravel = *route->kinds.find("gravel");
    std::vector<simulation::CarCargo> cargo(3, simulation::CarCargo(&type, {3.0f, 3.0f, 14.0f}));
    const auto train = [&](const std::uint64_t id, const std::size_t from, const std::size_t to) {
        CarWorks::Train t{.id = id};
        for (std::size_t i = from; i < to; ++i) t.cars.push_back({.id = 10 + i, .cargo = &cargo[i], .place = industry::TrackPlace{1, 600.0 + 15.0 * static_cast<double>(i)}});
        return t;
    };

    CarWorks works;
    works.restore(12, "none hand"); // a saved game read before the route's places are
    works.restore(11, "load hand нет такого");
    check(works.line(12) == "none hand" && !works.work(12) && !works.chooses() && !works.due(5.0f), "kept until the places are here");
    works.take(route);
    check(works.chooses() && works.due(0.0f) && !works.due(0.5f) && works.due(0.6f), "looked over at once, then each second");
    works.look({train(1, 0, 3)});
    const auto first = works.work(10);
    check(first && first->action == 1 && !first->by_hand && first->name == "Карьер", "an empty wagon to the quarry");
    check(works.work(11) == first, "a place the route has not: chosen anew");
    check(works.work(12) && works.work(12)->action == 0 && works.work(12)->by_hand, "left out, as saved");
    check(!works.work(99), "not one of the cars");

    // Worked: the next; cut into two trains: each car keeps its own.
    (void)cargo[0].move_bulk(gravel, 1000.0f, 1);
    works.look({train(1, 0, 3)});
    const auto next = works.work(10);
    check(next && next->action == 2 && next->name == "Станция", "loaded: to be unloaded at the station");
    works.look({train(1, 0, 1), train(2, 1, 3)});
    check(works.work(10) == next && works.work(11) == first && works.work(12)->action == 0, "kept through a cut");

    // By hand, and the choice given back.
    const auto car = train(1, 0, 1).cars[0];
    const auto choices = works.choices(car);
    check(choices.size() == 2 && !choices[0].other_cargo && choices[1].other_cargo && choices[1].work.name == "Завод" && choices[0].distance > 0.0,
          "a full wagon's places: " + std::to_string(choices.size()));
    if (choices.size() == 2) check(works.send(car, choices[1]) && works.work(10)->name == "Завод" && works.work(10)->by_hand, "sent by hand");
    works.look({train(1, 0, 1), train(2, 1, 3)});
    check(works.work(10)->name == "Завод", "it stays so");
    const auto line = works.line(10);

    // Another game with the save's lines.
    {
        CarWorks again;
        again.take(route);
        for (std::uint64_t id = 10; id < 13; ++id) again.restore(id, works.line(id));
        again.look({train(5, 0, 3)});
        bool same = true;
        for (std::uint64_t id = 10; id < 13; ++id) same = same && again.work(id) == works.work(id) && again.line(id) == works.line(id);
        check(same && line.starts_with("unload hand "), "as saved: " + line);
    }
    works.choose_again(10);
    check(works.due(0.0f), "looked at once");
    works.look({train(1, 0, 1), train(2, 1, 3)});
    check(works.work(10) == next, "openRTS's choice again");
    check(works.leave_out(car) && works.work(10)->action == 0, "sent nowhere");
    works.look({train(2, 1, 3)});
    check(!works.work(10) && works.line(10).empty(), "gone with its train");

    // Many trains at a start: all of them within a few looks.
    {
        CarWorks many;
        many.take(route);
        std::vector<simulation::CarCargo> empty(30, simulation::CarCargo(&type, {3.0f, 3.0f, 14.0f}));
        const auto all = [&] {
            std::vector<CarWorks::Train> out;
            for (std::size_t i = 0; i < empty.size(); ++i) out.push_back({.id = i + 1, .cars = {{.id = 100 + i, .cargo = &empty[i], .place = industry::TrackPlace{1, 600.0}}}});
            return out;
        };
        many.look(all());
        check(many.work(100) && !many.work(129), "a few at a time");
        for (int i = 0; i < 4; ++i) many.look(all());
        check(many.work(129).has_value(), "then the rest");
    }

    // A route without places, and a network game's cars as told.
    CarWorks none;
    none.restore(10, "none hand");
    none.take(std::make_shared<industry::RouteIndustries>());
    check(!none.chooses() && !none.due(10.0f) && none.line(10).empty() && none.choices(car).empty() && !none.leave_out(car), "no places: nothing");
    none.tell({{10, {.action = 1, .name = "Карьер", .tracks = "3"}}});
    check(none.work(10) && none.work(10)->tracks == "3" && !none.work(11) && none.line(10).empty(), "told by the server");
    none.tell({});
    check(!none.work(10), "and taken back");

    if (failures == 0) std::cout << "OK\n";
    return failures == 0 ? 0 : 1;
}
