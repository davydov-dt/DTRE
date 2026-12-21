// A network game: what the server set for the cars alone (the mods'
// car:SetData and trains.Spawning; docs/mods-api.md §6.5) set the same on
// this game's own trains (GameModWorld::server_car_data), so a train this
// computer computes runs on the server's values; a player who joins after
// the values were set gets all that is in force; the car's inspector reads
// each field's value in the file, the one in force and who set it.
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <openrts/simulation/train.hpp>

#include "../viewer/src/game_mods_world.hpp"

namespace {

using namespace openrts;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

bool near(const double a, const double b, const double eps = 1e-3) { return std::abs(a - b) <= eps; }

formats::WagonDefinition wagon_file() {
    formats::WagonDefinition wagon;
    wagon.name = "gondola";
    wagon.mass = 80000.0f;
    wagon.length = 14.0f;
    wagon.brakes.max_brake_force = 90000.0f;
    return wagon;
}

// The game as a player's: one train of the server's (number 5) of two cars
// with the lasting numbers 101 and 102, in this game under `train`'s id.
struct Game {
    simulation::Train* train = nullptr;
    bool here = true; // on the track in this game
    std::unique_ptr<viewer::GameModWorld> world;

    Game() {
        world = std::make_unique<viewer::GameModWorld>(viewer::GameModWorld::Sources{
            .networked = true,
            .server_trains =
                [this] {
                    std::vector<viewer::GameModWorld::Sources::ServerTrain> out;
                    out.push_back({.number = 5, .local = here && train ? train->id() : 0, .cars = {101, 102}});
                    return out;
                },
            .train_to_change = [this](const std::uint64_t id) -> simulation::Train* { return train && train->id() == id ? train : nullptr; },
        });
    }
};

using Sets = std::vector<mods::ModHost::CarDataSetInfo>;

} // namespace

int main() {
    const auto wagon = wagon_file();
    simulation::Train train({{.definition = &wagon}, {.definition = &wagon}});
    Game game;
    game.train = &train;
    const Sets sets = {{.car = 101,
                        .fields = "{ mass: 61000, \"brakes.max_brake_force\": 120000, length: 16.5 }",
                        .by = "{ mass: \"car_tuning\", length: \"long_cars\" }"}};

    // Nothing set: the trains read their files.
    game.world->server_car_data({});
    check(train.cars()[0].definition == &wagon && game.world->car_overrides(train, 0).empty(), "nothing set: the file's definition, no rows");

    // The server's values on this game's train: the car alone, its Spawn field too.
    game.world->server_car_data(sets);
    const auto* own = train.cars()[0].definition;
    check(own != &wagon && near(own->mass, 61000.0) && near(own->brakes.max_brake_force, 120000.0) && near(own->length, 16.5),
          "the car reads the server's values, the one set as the car was made too");
    check(train.cars()[1].definition == &wagon && near(wagon.mass, 80000.0) && near(wagon.length, 14.0),
          "its neighbour of the same file and the file itself: untouched");
    check(near(train.mass(), 141000.0, 1.0), "the train this computer computes weighs what the server's does");

    // The inspector's rows.
    const auto rows = game.world->car_overrides(train, 0);
    check(rows.size() == 3 && rows[0].path == "mass" && near(rows[0].file.number, 80000.0) && near(rows[0].now.number, 61000.0) && rows[0].by == "car_tuning" &&
              rows[1].path == "brakes.max_brake_force" && rows[1].by.empty() && rows[2].path == "length" && near(rows[2].file.number, 14.0) &&
              near(rows[2].now.number, 16.5) && rows[2].by == "long_cars",
          "the rows: the file's value, the one in force, who set it");
    check(game.world->car_overrides(train, 1).empty() && game.world->car_overrides(train, 7).empty(), "a car with nothing set, a car that is not there: no rows");

    // The same again: nothing changes (the same copy at the same address).
    game.world->server_car_data(sets);
    check(train.cars()[0].definition == own, "told again: the same copy");

    // The train made anew in this game (a coupling, a cut): its file's
    // definitions again, then the server's at the next frame.
    train.set_car_definition(0, &wagon);
    game.world->server_car_data(sets);
    check(train.cars()[0].definition == own && near(train.cars()[0].definition->mass, 61000.0), "a train made anew gets the values again");

    // A value changed, one taken back.
    game.world->server_car_data({{.car = 101, .fields = "{ mass: 70000 }", .by = "{ mass: \"car_tuning\" }"}});
    check(train.cars()[0].definition == own && near(own->mass, 70000.0) && near(own->brakes.max_brake_force, 90000.0) && near(own->length, 14.0),
          "a change follows: the new value, the fields taken back at their file's");
    // All of them taken back.
    game.world->server_car_data({});
    check(near(train.cars()[0].definition->mass, 80000.0) && game.world->car_overrides(train, 0).empty(), "nothing set any more: the file's values");

    // A player who joins after the values were set: his game gets the whole
    // set at once and sets it; a train not on the track here yet gets it as
    // soon as it is.
    simulation::Train later({{.definition = &wagon}, {.definition = &wagon}});
    Game joined;
    joined.train = &later;
    joined.here = false;
    joined.world->server_car_data(sets);
    check(later.cars()[0].definition == &wagon, "the train is not here yet: nothing to set");
    joined.here = true;
    joined.world->server_car_data(sets);
    check(later.cars()[0].definition != &wagon && near(later.cars()[0].definition->mass, 61000.0) && near(later.cars()[0].definition->length, 16.5) &&
              joined.world->car_overrides(later, 0).size() == 3,
          "a player who joined later: his train reads all that is in force");

    // What does not fit this game's description (another version's field) is left out, the rest set.
    simulation::Train other({{.definition = &wagon}, {.definition = &wagon}});
    Game odd;
    odd.train = &other;
    odd.world->server_car_data({{.car = 102, .fields = "{ no_such: 1, mass: 55000 }", .by = "{}"}});
    check(other.cars()[1].definition != &wagon && near(other.cars()[1].definition->mass, 55000.0) && odd.world->car_overrides(other, 1).size() == 1,
          "a field this game does not know is left out, the others set");

    if (failures == 0) std::cout << "game car data: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
