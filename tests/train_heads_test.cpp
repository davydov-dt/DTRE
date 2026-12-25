// The trains' heads on the consoles' maps (2026-12-20; the event of
// 2026-12-19: arrows against the way trains went). The arrow: moving, the
// end the train goes towards, by its speed along its car list, over its cab
// and the server; standing, the end its driver's active cab faces, or the
// server's head and way (docs/net.md "Head and way").
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <openrts/formats/rolling_stock.hpp>
#include <openrts/simulation/train.hpp>

#include "../viewer/src/track_control.hpp"

namespace {

using namespace openrts;

int failures = 0;
int checks = 0;

void check(const bool condition, const std::string& what) {
    ++checks;
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

} // namespace

int main() {
#ifdef OPENRTS_HAS_WGPU
    formats::WagonDefinition car;
    car.length = 16.0f;
    car.width = 3.0f;
    car.height = 4.5f;
    car.mass = 50000.0f;
    const auto make = [&](const std::size_t cars) {
        std::vector<simulation::CarSetup> setup(cars, simulation::CarSetup{.definition = &car});
        return std::make_unique<simulation::Train>(std::move(setup));
    };
    const auto rear = [](const simulation::Train& t, const bool standing) { return viewer::TrackControl::map_rear_first(t, standing); };
    auto three = make(3);
    // Standing: as its cab faces (or the server says).
    check(rear(*three, true) && !rear(*three, false), "standing: the end its active cab faces, or the server's head");
    auto one = make(1);
    check(rear(*one, true) && !rear(*one, false), "one car (a cab at each end): as its active cab faces");
    // Moving: the way it goes, along its car list, over the cab and the server.
    three->add_velocity(-5.0f);
    check(rear(*three, false), "backing (speed below 0): the arrow at the last car, whatever the cab faces");
    three->add_velocity(10.0f);
    check(!rear(*three, true), "going (speed above 0): the arrow at the first car, whatever the cab faces");
    three->add_velocity(-4.95f);
    check(!rear(*three, false) && rear(*three, true), "creeping at 5 cm/s: as standing");
#endif
    if (failures != 0) {
        std::cerr << failures << " train heads check(s) failed\n";
        return 1;
    }
    std::cout << "train heads: all " << checks << " checks passed\n";
    return 0;
}
