// A car's data as described (simulation/car_data.hpp; docs/mods-api.md
// §6.5): the definition of a car's file read by a path, a value set for one
// car alone on its own copy, which its train reads from then on; what is
// set only as the car is made and what is the engine's own are refused.
#include <limits>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <openrts/core/json5.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/simulation/air_inspection.hpp>
#include <openrts/simulation/car_data.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>

namespace {

using namespace openrts;
using simulation::CarDataError;
using simulation::CarDataResult;
using simulation::CarDataStore;
namespace json5 = core::json5;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

bool near(const double a, const double b, const double eps = 1e-3) {
    return std::abs(a - b) <= eps;
}

const std::string common = R"(
    Size ( 3m 4m 20m )
    WheelRadius ( 0.5m )
    NumWheels ( 4 )
    Friction ( 100 1 10 0.1 2 )
    Adheasion ( 0.3 0.6 2 0 )
    BrakeEquipmentType ( "Triple_valve, Auxilary_reservoir" )
    BrakeSystemType ( "Air_single_pipe" )
    MaxBrakeForce ( 90kN )
    MaxHandbrakeForce ( 30kN )
    TripleValveRatio ( 2.5 )
    MaxReleaseRate ( 20 )
    MaxApplicationRate ( 30 )
    MaxAuxilaryChargingRate ( 2 )
    BrakeCylinderPressureForMaxBrakeBrakeForce ( 50 )
    Coupling (
        Type ( Automatic )
        Spring ( Stiffness ( 1e6N/m 5e6N/m ) Damping ( 1e6N/m/s 1e6N/m/s ) Break ( 2e6N 2e7N ) r0 ( 20cm 30cm ) )
    )
)";

const std::string engine_text = "Wagon ( loco\n Type ( Engine )\n Mass ( 100t )\n" + common + R"()
Engine ( loco
    Type ( Electric )
    MaxPower ( 3000kW )
    MaxForce ( 300kN )
    MaxVelocity ( 100km/h )
    AirBrakesMainResVolume ( 30 )
    EngineControllers ( Throttle ( 0 1 0.1 0 NumNotches ( 10 ) ) )
))";

const std::string wagon_text = "Wagon ( car\n Type ( Freight )\n Mass ( 80t )\n" + common + ")";

json5::Value number(const double value) {
    json5::Value out;
    out.kind = json5::Kind::number;
    out.number = value;
    return out;
}

json5::Value text(std::string value) {
    json5::Value out;
    out.kind = json5::Kind::string;
    out.string = std::move(value);
    return out;
}

double read(const formats::WagonDefinition& definition, const std::string& path) {
    CarDataResult result;
    const auto value = CarDataStore::get(definition, path, result);
    return value && value->is_number() ? value->number : -1.0;
}

void described() {
    const auto& car = reflect::type_of<formats::WagonDefinition>();
    const auto& engine = reflect::type_of<formats::EngineDefinition>();
    check(car.name == "CarData" && engine.name == "EngineData", "the two types by their names");
    const auto* mass = car.find("mass");
    const auto* shape = car.find("shape");
    const auto* module = engine.find("library_module");
    check(mass && !mass->meta.spawn && !mass->meta.internal && mass->meta.unit == "kg", "mass: set on a car there is, in kg");
    check(shape && shape->meta.spawn, "shape: only as the car is made");
    check(module && module->meta.internal && module->meta.spawn, "the legacy DLL's name: the engine's own");
    CarDataResult result;
    check(simulation::car_data_place(nullptr, "brakes.max_brake_force", result).type && result.ok(), "a nested field by its path, on the types alone");
    check(simulation::car_data_place(nullptr, "couplings.2.break_tension", result).type && result.ok(), "a list's item by its number");
    check(!simulation::car_data_place(nullptr, "brakes.no_such", result).type && result.error == CarDataError::path, "no such field");
    check(!simulation::car_data_place(nullptr, "engine.library_module", result).type && result.error == CarDataError::internal, "the engine's own is closed");
}

void read_and_set() {
    const auto engine = formats::parse_wagon(engine_text);
    const auto wagon = formats::parse_wagon(wagon_text);
    check(engine.ok() && wagon.ok() && engine.engine.has_value(), "the stock parses");
    check(near(read(wagon, "mass"), 80000.0) && near(read(wagon, "brakes.max_brake_force"), 90000.0), "a wagon's file values by their paths");
    check(near(read(engine, "engine.max_force"), 300000.0), "an engine's by engine.");
    CarDataResult result;
    check(!CarDataStore::get(wagon, "engine.max_force", result) && result.error == CarDataError::engine, "a wagon has no engine's values");

    CarDataStore store;
    check(!store.definition(7) && store.fields(7).members.empty() && store.cars().empty(), "nothing set: no copy");
    check(store.set(7, wagon, "mass", number(61000.0)).ok(), "mass set for car 7");
    const auto* own = store.definition(7);
    check(own && own != &wagon && near(own->mass, 61000.0) && near(wagon.mass, 80000.0), "its own copy has it, the file's stays");
    check(store.file(7) && store.file(7) != &wagon && near(store.file(7)->mass, 80000.0) && !store.definition(8),
          "car 8 of the same file: untouched; car 7's file kept as a copy of its own");
    check(store.set(7, *own, "brakes.max_brake_force", number(120000.0)).ok() && store.definition(7) == own, "a second value: the same copy, the same address");
    check(near(own->brakes.max_brake_force, 120000.0) && near(read(*own, "mass"), 61000.0), "both read back");
    check(store.set(7, *own, "couplings.2.break_tension", number(3e6)).ok() && near(own->couplings[1].break_tension, 3e6) &&
              near(own->couplings[0].break_tension, wagon.couplings[0].break_tension),
          "one coupling of the two");
    check(store.set(7, *own, "draft_gear", text("r2p")).ok() && own->draft_gear == formats::DraftGear::r2p, "a choice by its name");
    check(json5::write(store.fields(7)).find("mass") != std::string::npos && store.fields(7).members.size() == 4, "what is set, listed");

    // Refusals: nothing changes.
    const auto revision = store.revision();
    check(store.set(7, *own, "shape", text("other.s")).error == CarDataError::spawn, "the shape: only as the car is made");
    check(store.set(7, *own, "length", number(30.0)).error == CarDataError::spawn, "the length too");
    check(store.set(7, *own, "brakes", number(1.0)).error == CarDataError::whole, "a structure whole: refused");
    check(store.set(7, *own, "couplings", number(1.0)).error == CarDataError::whole, "a list whole: refused");
    check(store.set(7, *own, "mass", text("heavy")).error == CarDataError::value && near(own->mass, 61000.0), "a wrong type: refused, the value kept");
    const auto low = store.set(7, *own, "mass", number(0.0));
    check(low.error == CarDataError::below && low.limit == 1.0 && low.given == 0.0 && near(own->mass, 61000.0), "below the field's least: refused, the least told");
    check(store.set(7, *own, "brakes.max_brake_force", number(-5.0)).error == CarDataError::below, "a force is never negative");
    check(store.set(7, *own, "mass", number(std::numeric_limits<double>::quiet_NaN())).error == CarDataError::finite &&
              store.set(7, *own, "mass", number(std::numeric_limits<double>::infinity())).error == CarDataError::finite && near(own->mass, 61000.0),
          "not a number, an infinity: refused");
    check(store.set(7, *own, "couplings.3.break_tension", number(3e6)).error == CarDataError::path, "a list's item that is not there: refused");
    check(store.set(7, *own, "couplings.0.break_tension", number(3e6)).error == CarDataError::path, "a list's items go from 1");
    check(store.set(7, *own, "draft_gear", text("rubber")).error == CarDataError::value && own->draft_gear == formats::DraftGear::r2p, "no such choice: refused");
    check(store.set(7, *own, "engine.max_force", number(1.0)).error == CarDataError::engine, "an engine's value on a wagon");
    check(store.set(9, wagon, "no_such", number(1.0)).error == CarDataError::path && !store.definition(9), "a refused first value leaves no copy");
    check(store.revision() == revision, "refusals count as no change");

    // An engine's.
    check(store.set(1, engine, "engine.max_force", number(250000.0)).ok() && near(store.definition(1)->engine->max_force, 250000.0) &&
              near(engine.engine->max_force, 300000.0),
          "an engine's value on its own copy");
    check(store.set(1, *store.definition(1), "engine.library_module", text("x.dll")).error == CarDataError::internal, "the DLL's name is closed");

    // Back to the file's.
    check(store.reset(7, "mass") && near(own->mass, 80000.0) && near(own->brakes.max_brake_force, 120000.0) && store.definition(7) == own,
          "one field back to the file's, the others stay, the address too");
    check(!store.reset(7, "mass") && !store.reset(8, ""), "nothing set there: nothing done");
    check(store.reset(7, "") && near(own->brakes.max_brake_force, 90000.0) && store.fields(7).members.empty(), "all of them back");

    // Kept and set again (a saved placement's line).
    check(store.set(7, *own, "mass", number(70000.0)).ok() && store.set(7, *own, "adhesion.1", number(0.25)).ok(), "two more set");
    const auto kept = json5::write(store.fields(7));
    CarDataStore later;
    std::vector<std::pair<std::string, CarDataResult>> issues;
    const auto parsed = json5::parse("{ mass: 70000, \"brakes.max_brake_force\": 95000, shape: \"x.s\", no_such: 1 }");
    check(parsed.ok(), "a kept line parses");
    later.restore(7, wagon, *parsed.value, &issues);
    check(later.definition(7) && near(later.definition(7)->mass, 70000.0) && near(later.definition(7)->brakes.max_brake_force, 95000.0),
          "the kept values are set again");
    check(issues.size() == 2 && issues[0].first == "shape" && issues[0].second.error == CarDataError::spawn && later.fields(7).members.size() == 2,
          "what no longer fits is told and left out");
    // Who set a field, and the rows a person reads: the file's value, the one in force, by whom.
    check(store.set(7, *own, "mass", number(72000.0), "car_tuning").ok() && json5::write(store.sources(7)).find("car_tuning") != std::string::npos &&
              store.sources(7).members.size() == 1,
          "who set it is kept; a field with nobody named is left out");
    const auto rows = store.rows(7);
    check(rows.size() == 2 && rows[0].path == "mass" && near(rows[0].file.number, 80000.0) && near(rows[0].now.number, 72000.0) && rows[0].by == "car_tuning" &&
              rows[1].path == "adhesion.1" && rows[1].by.empty(),
          "the rows: the file's value, the one in force, who set it");
    // As the car is made: its Spawn fields too (trains.Spawning, a placement's kept data).
    CarDataStore making;
    check(making.set(5, wagon, "length", number(16.5), "long_cars", true).ok() && near(making.definition(5)->length, 16.5) &&
              making.set(5, wagon, "length", number(-1.0), "long_cars", true).error == CarDataError::below && near(making.definition(5)->length, 16.5),
          "a Spawn field as the car is made, checked as any");
    CarDataStore joined;
    joined.restore(5, wagon, making.fields(5), nullptr, nullptr, true);
    const auto who = making.sources(5);
    joined.restore(5, wagon, making.fields(5), nullptr, &who, true);
    check(joined.definition(5) && near(joined.definition(5)->length, 16.5) && joined.rows(5).size() == 1 && joined.rows(5)[0].by == "long_cars",
          "a player's game sets what the server sent, Spawn fields too, with who set them");
    CarDataStore again;
    const auto round = json5::parse(kept);
    check(round.ok(), "what the store wrote parses");
    again.restore(7, wagon, *round.value);
    check(json5::write(again.fields(7)) == kept, "written and read: the same");
    later.forget(7);
    check(!later.definition(7), "a car forgotten keeps nothing");
}

// The train reads the car's own copy: its mass is this car's, its
// neighbour of the same file keeps the file's.
void train_reads_its_copy() {
    const auto engine = formats::parse_wagon(engine_text);
    const auto wagon = formats::parse_wagon(wagon_text);
    simulation::Train train(std::vector<simulation::CarSetup>{{.definition = &engine}, {.definition = &wagon}, {.definition = &wagon}});
    check(near(train.mass(), 260000.0, 1.0), "the train's mass by its files");
    CarDataStore store;
    check(store.set(42, *train.cars()[1].definition, "mass", number(60000.0)).ok(), "the middle car lighter");
    train.set_car_definition(1, store.definition(42));
    check(train.cars()[1].definition == store.definition(42) && train.cars()[2].definition == &wagon, "it reads its copy, the last car the file");
    check(near(train.mass(), 240000.0, 1.0), "the train's mass with it");
    check(store.set(42, *train.cars()[1].definition, "mass", number(90000.0)).ok() && near(train.mass(), 270000.0, 1.0),
          "a later value with no new pointer: the copy is the same");
    check(store.reset(42, "") && near(train.mass(), 260000.0, 1.0), "reset: the file's values in the same copy");
    train.set_car_definition(9, store.definition(42));
    train.set_car_definition(1, nullptr);
    check(train.cars()[1].definition == store.definition(42), "no such car, no definition: nothing changes");
}

// The experimental pneumatics of parts (TrainSettings::physical_air) under a
// held brake: a car's data set from Luau, an uncoupling and a coupling
// leave every car's air and the inside of its distributor where they were.
// A car that only got its own data (the same car by its id) keeps the
// train's scheme as it is; a cut, a coupling and a car without an id have
// the scheme built again, each car's own part of it given back
// (PhysicalAir::keep_parts): the pipe's cells, the 483's quick service
// chamber, the chamber under cuff 26, the pistons. Each is compared with a
// train alike that had no such operation, at once and 20 s later.
struct AirRun {
    std::unique_ptr<simulation::TrackNetwork> network = simulation::straight_test_track(6000.0);
    simulation::Train train;
    std::shared_ptr<simulation::DriverHandles> driver;

    // `ids`: the cars are a world's, each with its id (1..6).
    AirRun(const formats::WagonDefinition& engine, const formats::WagonDefinition& wagon, const simulation::TrainSettings& settings, const bool ids = true)
        : train(std::vector<simulation::CarSetup>{{.definition = &engine, .id = {ids ? 1u : 0u}}, {.definition = &wagon, .id = {ids ? 2u : 0u}},
                                                  {.definition = &wagon, .id = {ids ? 3u : 0u}}, {.definition = &wagon, .id = {ids ? 4u : 0u}},
                                                  {.definition = &wagon, .id = {ids ? 5u : 0u}}, {.definition = &wagon, .id = {ids ? 6u : 0u}}},
                settings) {
        std::string error;
        check(train.place(*network, 1, 500.0, true, &error), "air: placed: " + error);
        driver = simulation::attach_keyboard_driver(train);
        check(driver != nullptr, "air: the keyboard driver");
    }
    void run(const double seconds) {
        for (int i = 0; i < static_cast<int>(seconds / simulation::train_step); ++i) train.step();
    }
};

struct AirSeen {
    std::vector<float> pipe, cylinder, auxiliary, control;
    std::vector<float> chambers; // the inspected wagon's own chambers, atm
    std::vector<float> pistons;  // its distributor's pistons, mm
    std::vector<std::string> chamber_names, piston_names;
};

// Which of the named values are further apart than `limit`: "name a → b".
std::string apart_names(const std::vector<std::string>& names, const std::vector<float>& a, const std::vector<float>& b, const float limit) {
    std::string out;
    for (std::size_t i = 0; i < names.size() && i < a.size() && i < b.size(); ++i) {
        if (std::abs(a[i] - b[i]) <= limit) continue;
        out += (out.empty() ? "" : "; ") + names[i] + " " + std::to_string(a[i]) + " -> " + std::to_string(b[i]);
    }
    return out.empty() ? "none" : out;
}

AirSeen air_of(const simulation::Train& train, const std::size_t inspected) {
    AirSeen seen;
    for (const auto& car : train.cars()) {
        seen.pipe.push_back(car.pipe);
        seen.cylinder.push_back(car.cylinder);
        seen.auxiliary.push_back(car.auxiliary);
        seen.control.push_back(car.control);
    }
    if (const auto air = train.inspect_air(inspected)) {
        for (const auto& c : air->chambers) {
            if (c.outside || c.volume <= 0.0f) continue;
            seen.chambers.push_back(c.pressure);
            seen.chamber_names.push_back(std::string(c.name) + (c.number ? " " + std::to_string(c.number) : ""));
        }
        for (const auto& piston : air->pistons) {
            seen.pistons.push_back(piston.position);
            seen.piston_names.push_back(piston.name);
        }
    }
    return seen;
}

// The largest difference between two lists of the same length; 1e9 otherwise.
float apart(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return 1e9f;
    float most = 0.0f;
    for (std::size_t i = 0; i < a.size(); ++i) most = (std::max)(most, std::abs(a[i] - b[i]));
    return most;
}

// The trains' air side by side: the first train's cars against the second's
// (and its inspected wagon's chambers and pistons), told and checked.
void same_air(const std::string& what, const AirSeen& a, const AirSeen& b) {
    const float pipe = apart(a.pipe, b.pipe), cylinder = apart(a.cylinder, b.cylinder), auxiliary = apart(a.auxiliary, b.auxiliary),
                control = apart(a.control, b.control), chambers = apart(a.chambers, b.chambers), pistons = apart(a.pistons, b.pistons);
    std::cerr << "  physical air, " << what << ": pipe " << pipe << ", cylinder " << cylinder << ", ЗР " << auxiliary << ", РК " << control
              << " atm; the wagon's chambers " << chambers << " atm (" << apart_names(b.chamber_names, b.chambers, a.chambers, 0.02f) << "), its pistons "
              << pistons << " mm\n";
    check(pipe < 0.02f && cylinder < 0.02f && auxiliary < 0.02f && control < 0.02f,
          "air, " + what + ": the pipe, the cylinders, the ЗР and the РК as in the train left alone");
    check(!a.chambers.empty() && chambers < 0.02f, "air, " + what + ": the wagon's inner chambers (the quick service chamber, cuff 26's) as there: " +
                                                       std::to_string(chambers) + " atm apart");
    check(!a.pistons.empty() && pistons < 0.05f, "air, " + what + ": its pistons as there: " + std::to_string(pistons) + " mm apart");
}

// Two trains' cars as one list (a train cut in two), the wagon looked into
// taken from `from`.
AirSeen joined(const AirSeen& front, const AirSeen& rear, const AirSeen& from) {
    AirSeen out = from;
    out.pipe = front.pipe;
    out.cylinder = front.cylinder;
    out.auxiliary = front.auxiliary;
    out.control = front.control;
    out.pipe.insert(out.pipe.end(), rear.pipe.begin(), rear.pipe.end());
    out.cylinder.insert(out.cylinder.end(), rear.cylinder.begin(), rear.cylinder.end());
    out.auxiliary.insert(out.auxiliary.end(), rear.auxiliary.begin(), rear.auxiliary.end());
    out.control.insert(out.control.end(), rear.control.begin(), rear.control.end());
    return out;
}

// On the move, a service step held at lap.
void hold_brake(AirRun& r) {
    using Handle = simulation::DriverHandles::BrakeHandle;
    check(r.train.physical_air(), "air: the pneumatics of parts runs");
    r.run(180.0); // charged in II
    r.driver->reverser = 1;
    r.driver->throttle = r.driver->notches;
    r.run(40.0);
    r.driver->throttle = 0;
    r.driver->brake = Handle::service;
    r.run(4.0);
    r.driver->brake = Handle::lap;
    r.run(3.0);
}

// A car's data set under the held brake: with the cars' ids the scheme
// stays (PhysicalAir::step knows the car), without them it is built again
// and each car's part given back.
void air_data_change(const bool ids) {
    using Handle = simulation::DriverHandles::BrakeHandle;
    const std::string what = ids ? "a value set (the cars have ids)" : "a value set (no ids: the scheme built again)";
    const auto engine = formats::parse_wagon(engine_text);
    const auto wagon = formats::parse_wagon(wagon_text);
    simulation::TrainSettings settings;
    settings.brake_model = simulation::BrakeModel::realistic;
    settings.physical_air = true;
    // Two trains alike: `plain` has nothing set, `tuned` gets a value on its third wagon.
    AirRun plain(engine, wagon, settings, ids), tuned(engine, wagon, settings, ids);
    const std::size_t car = 3;
    hold_brake(plain);
    hold_brake(tuned);
    const auto before = air_of(tuned.train, car);
    const auto& c = tuned.train.cars()[car];
    std::cerr << "  physical air, " << what << ": " << tuned.train.speed() << " m/s; wagon " << car << ": pipe " << c.pipe << ", cylinder " << c.cylinder
              << ", ЗР " << c.auxiliary << ", РК " << c.control << "; " << before.chambers.size() << " chambers, " << before.pistons.size() << " pistons\n";
    check(tuned.train.speed() > 1.0, "air: the train is on the move: " + std::to_string(tuned.train.speed()) + " m/s");
    check(c.pipe > 3.0f && c.cylinder > 0.3f && c.auxiliary > 3.0f && c.control > 3.0f, "air: a service step held: the pipe, the cylinder, the ЗР and the РК have air");
    check(tuned.train.inspect_air(car).has_value() && tuned.train.inspect_air(car)->distributor_parts && !before.chambers.empty() && !before.pistons.empty(),
          "air: the wagon's 483 is of parts, its chambers and pistons seen");
    same_air(what + ", before", before, air_of(plain.train, car));

    // The value: the wagon heavier; its train reads its own copy.
    CarDataStore store;
    check(store.set(7, *c.definition, "mass", number(wagon.mass + 10000.0)).ok(), "air: a value set");
    tuned.train.set_car_definition(car, store.definition(7));
    check(tuned.train.cars()[car].definition == store.definition(7), "air: the wagon reads its copy");

    tuned.train.step();
    plain.train.step();
    check(tuned.train.inspect_air(car).has_value() && tuned.train.inspect_air(car)->distributor_parts, "air: the wagon's 483 is of parts after it too");
    same_air(what + ", one step after", air_of(tuned.train, car), air_of(plain.train, car));
    check(apart(air_of(tuned.train, car).cylinder, before.cylinder) < 0.05f, "air: nothing let out or filled by it");

    // On: the brake holds at lap as in the other train, then releases in II.
    tuned.run(20.0);
    plain.run(20.0);
    same_air(what + ", 20 s on", air_of(tuned.train, car), air_of(plain.train, car));
    check(air_of(tuned.train, car).cylinder[car] > 0.3f, "air: the wagon's brake still holds");
    // The file's values again: the same copy, nothing rebuilt.
    check(store.reset(7, ""), "air: the values reset");
    tuned.run(5.0);
    plain.run(5.0);
    same_air(what + ", the value reset", air_of(tuned.train, car), air_of(plain.train, car));
    for (auto* r : {&plain, &tuned}) {
        r->driver->brake = Handle::running;
        r->run(120.0);
    }
    const auto released = air_of(tuned.train, car), released_other = air_of(plain.train, car);
    float most = 0.0f;
    for (const float pressure : released.cylinder) most = (std::max)(most, pressure);
    check(most < 0.05f && apart(released.pipe, released_other.pipe) < 0.05f, "air: II releases the train, the wagon with the value too");
}

// An uncoupling and a coupling under the held brake. The train left alone
// has the same end cocks closed and hoses apart at that joint, so its air
// is the cut train's; each car of the two parts is compared with it.
// `turned`: the rear part is turned end for end before it is coupled back.
void air_cut_and_couple(const bool turned) {
    using Flags = simulation::Train::CarFlags;
    const std::string kind = turned ? " (the rear part turned)" : "";
    const auto engine = formats::parse_wagon(engine_text);
    const auto wagon = formats::parse_wagon(wagon_text);
    simulation::TrainSettings settings;
    settings.brake_model = simulation::BrakeModel::realistic;
    settings.physical_air = true;
    AirRun plain(engine, wagon, settings, true), cut(engine, wagon, settings, true);
    hold_brake(plain);
    hold_brake(cut);
    const std::size_t at = 3; // the cut in front of this wagon
    same_air("a cut" + kind + ", before", air_of(cut.train, at), air_of(plain.train, at));
    // The train left alone: the joint's cocks closed, its hoses apart.
    plain.train.set_car_flags(at - 1, Flags::pipe_ends, simulation::pipe_cock_rear | simulation::pipe_hose_rear, true);
    plain.train.set_car_flags(at, Flags::pipe_ends, simulation::pipe_cock_front | simulation::pipe_hose_front, true);
    auto rear = cut.train.uncouple(at, true, true);
    check(rear != nullptr && cut.train.cars().size() == at && rear->cars().size() == 6 - at, "air: the train cut in two");
    if (!rear) return;
    const auto step_all = [&](const double seconds) {
        for (int i = 0; i < static_cast<int>(seconds / simulation::train_step); ++i) {
            plain.train.step();
            cut.train.step();
            rear->step();
        }
    };
    const auto cut_air = [&](const bool look_rear) {
        const auto front_seen = air_of(cut.train, at - 1), rear_seen = air_of(*rear, 0);
        return joined(front_seen, rear_seen, look_rear ? rear_seen : front_seen);
    };
    step_all(simulation::train_step);
    check(rear->inspect_air(0).has_value() && rear->inspect_air(0)->distributor_parts, "air: the cut wagon's 483 is of parts");
    same_air("a cut" + kind + ", one step after, the wagon behind it", cut_air(true), air_of(plain.train, at));
    same_air("a cut" + kind + ", one step after, the wagon ahead of it", cut_air(false), air_of(plain.train, at - 1));
    step_all(20.0);
    same_air("a cut" + kind + ", 20 s on, the wagon behind it", cut_air(true), air_of(plain.train, at));
    same_air("a cut" + kind + ", 20 s on, the wagon ahead of it", cut_air(false), air_of(plain.train, at - 1));
    check(rear->cars()[0].cylinder > 0.3f && cut.train.cars()[at - 1].cylinder > 0.3f, "air: both parts' brakes still hold");

    // Coupled back: only the couplers join, the hoses stay apart.
    if (turned) {
        // The rear part end for end on the track: its cars the other way
        // round, their pipes too. It then touches with what is its rear now.
        while (rear->speed() > 0.05 || cut.train.speed() > 0.05) step_all(1.0);
        check(rear->turn_around(), "air: the rear part turned");
        // Turned, its scheme built again with each pipe end for end: the
        // wagon at the cut is its last car now.
        step_all(5.0);
        auto rear_seen = air_of(*rear, rear->cars().size() - 1);
        for (auto* list : {&rear_seen.pipe, &rear_seen.cylinder, &rear_seen.auxiliary, &rear_seen.control}) std::reverse(list->begin(), list->end());
        same_air("the rear part turned, 5 s on, the wagon at the cut", joined(air_of(cut.train, at - 1), rear_seen, rear_seen), air_of(plain.train, at));
        check(cut.train.couple(*rear, false, false, 0.0), "air: coupled back, the rear part turned again by the coupling");
    } else {
        check(cut.train.couple(*rear, false, true, 0.0), "air: coupled back");
    }
    check(cut.train.cars().size() == 6, "air: one train of six again");
    plain.train.step();
    cut.train.step();
    same_air("a coupling" + kind + ", one step after, the wagon behind the joint", air_of(cut.train, at), air_of(plain.train, at));
    same_air("a coupling" + kind + ", one step after, the wagon ahead of it", air_of(cut.train, at - 1), air_of(plain.train, at - 1));
    plain.run(20.0);
    cut.run(20.0);
    same_air("a coupling" + kind + ", 20 s on, the wagon behind the joint", air_of(cut.train, at), air_of(plain.train, at));
    same_air("a coupling" + kind + ", 20 s on, the wagon ahead of it", air_of(cut.train, at - 1), air_of(plain.train, at - 1));
    check(cut.train.cars()[at].cylinder > 0.3f, "air: the brake still holds");
}

// A train made of `cars` and given a saved train's state (a loaded game).
std::unique_ptr<simulation::Train> loaded(simulation::TrackNetwork& network, const simulation::Train& from, const std::string& state,
                                          const simulation::TrainSettings& settings, const double place) {
    std::vector<simulation::CarSetup> setups;
    for (const auto& car : from.cars()) setups.push_back({.definition = car.definition, .id = car.id});
    auto train = std::make_unique<simulation::Train>(std::move(setups), settings);
    std::string error;
    check(train->place(network, 1, place, true, &error), "air: a loaded train placed: " + error);
    // Its controller first: the state holds the handles too.
    if (from.cars()[0].definition->engine) check(simulation::attach_keyboard_driver(*train) != nullptr, "air: a loaded train's driver");
    train->restore_state(simulation::StateReader(state));
    return train;
}

std::string saved(const simulation::Train& train) {
    simulation::StateWriter out;
    train.save_state(out);
    return out.text();
}

// The same numbers, bit for bit (a loaded game against the game that ran on).
bool same_bits(const AirSeen& a, const AirSeen& b) {
    return a.pipe == b.pipe && a.cylinder == b.cylinder && a.auxiliary == b.auxiliary && a.control == b.control && a.chambers == b.chambers &&
           a.pistons == b.pistons;
}

// A game saved between an uncoupling (a coupling) and the next step, under
// the held brake: the scheme is taken apart then, each car's part of it
// waits for the scheme built at the next step. The save holds those parts,
// so the loaded game's wagons are the unsaved game's: at once and 20 s on.
// `twice`: the loaded game saved again before it made a step, and loaded.
void air_saved_after_cut(const bool twice) {
    const std::string kind = twice ? " (saved, loaded, saved again, loaded)" : "";
    const auto engine = formats::parse_wagon(engine_text);
    const auto wagon = formats::parse_wagon(wagon_text);
    simulation::TrainSettings settings;
    settings.brake_model = simulation::BrakeModel::realistic;
    settings.physical_air = true;
    AirRun plain(engine, wagon, settings, true), other(engine, wagon, settings, true);
    hold_brake(plain);
    hold_brake(other);
    const std::size_t at = 3;
    auto plain_rear = plain.train.uncouple(at, true, true);
    auto other_rear = other.train.uncouple(at, true, true);
    check(plain_rear && other_rear, "save: both trains cut");
    if (!plain_rear || !other_rear) return;

    // Saved at once: no step since the cut.
    auto front_text = saved(other.train), rear_text = saved(*other_rear);
    check(rear_text.find("pa0.part ") != std::string::npos && front_text.find("pa2.part ") != std::string::npos && rear_text.find("pa.net") == std::string::npos,
          "save: the cars' parts of the scheme are in the save, the scheme itself is not built");
    auto front = loaded(*other.network, other.train, front_text, settings, 900.0);
    auto rear = loaded(*other.network, *other_rear, rear_text, settings, 300.0);
    if (twice) {
        front_text = saved(*front);
        rear_text = saved(*rear);
        check(rear_text.find("pa0.part ") != std::string::npos, "save: a loaded game saved before its first step keeps the parts");
        front = loaded(*other.network, other.train, front_text, settings, 1200.0);
        rear = loaded(*other.network, *other_rear, rear_text, settings, 200.0);
    }
    check(std::abs(front->speed() - plain.train.speed()) < 1e-9 && std::abs(rear->speed() - plain_rear->speed()) < 1e-9, "save: the loaded parts move as the unsaved");

    const auto step_all = [&](const double seconds) {
        for (int i = 0; i < static_cast<int>(seconds / simulation::train_step); ++i) {
            plain.train.step();
            plain_rear->step();
            front->step();
            rear->step();
        }
    };
    const auto compare = [&](const std::string& when) {
        const auto rear_loaded = air_of(*rear, 0), rear_plain = air_of(*plain_rear, 0);
        const auto front_loaded = air_of(*front, at - 1), front_plain = air_of(plain.train, at - 1);
        same_air("a save after a cut" + kind + ", " + when + ", the wagon behind it", rear_loaded, rear_plain);
        same_air("a save after a cut" + kind + ", " + when + ", the wagon ahead of it", front_loaded, front_plain);
        check(same_bits(rear_loaded, rear_plain), "save" + kind + ", " + when + ": the wagon behind the cut bit for bit as without the save");
        check(same_bits(front_loaded, front_plain), "save" + kind + ", " + when + ": the wagon ahead of the cut bit for bit as without the save");
    };
    step_all(simulation::train_step);
    check(rear->inspect_air(0).has_value() && rear->inspect_air(0)->distributor_parts, "save: the loaded wagon's 483 is of parts");
    compare("one step after");
    step_all(20.0);
    compare("20 s on");
    check(rear->cars()[0].cylinder > 0.3f && front->cars()[at - 1].cylinder > 0.3f, "save: both loaded parts' brakes still hold");
}

// The same after a coupling: saved before the joined train's first step.
void air_saved_after_coupling() {
    const auto engine = formats::parse_wagon(engine_text);
    const auto wagon = formats::parse_wagon(wagon_text);
    simulation::TrainSettings settings;
    settings.brake_model = simulation::BrakeModel::realistic;
    settings.physical_air = true;
    AirRun plain(engine, wagon, settings, true), other(engine, wagon, settings, true);
    hold_brake(plain);
    hold_brake(other);
    const std::size_t at = 3;
    auto plain_rear = plain.train.uncouple(at, true, true);
    auto other_rear = other.train.uncouple(at, true, true);
    check(plain_rear && other_rear, "save: both trains cut");
    if (!plain_rear || !other_rear) return;
    for (int i = 0; i < static_cast<int>(20.0 / simulation::train_step); ++i) {
        plain.train.step();
        plain_rear->step();
        other.train.step();
        other_rear->step();
    }
    check(plain.train.couple(*plain_rear, false, true, 0.0) && other.train.couple(*other_rear, false, true, 0.0), "save: both coupled back");
    const auto text = saved(other.train);
    check(text.find("pa3.part ") != std::string::npos, "save: the joined train's cars' parts are in the save");
    auto joined_train = loaded(*other.network, other.train, text, settings, 900.0);
    const auto run = [&](const double seconds) {
        for (int i = 0; i < static_cast<int>(seconds / simulation::train_step); ++i) {
            plain.train.step();
            joined_train->step();
        }
    };
    run(simulation::train_step);
    same_air("a save after a coupling, one step after", air_of(*joined_train, at), air_of(plain.train, at));
    check(same_bits(air_of(*joined_train, at), air_of(plain.train, at)), "save after a coupling, one step after: bit for bit as without the save");
    run(20.0);
    same_air("a save after a coupling, 20 s on", air_of(*joined_train, at), air_of(plain.train, at));
    check(same_bits(air_of(*joined_train, at), air_of(plain.train, at)), "save after a coupling, 20 s on: bit for bit as without the save");
}

} // namespace

int main() {
    described();
    read_and_set();
    train_reads_its_copy();
    air_data_change(true);
    air_data_change(false);
    air_cut_and_couple(false);
    air_cut_and_couple(true);
    air_saved_after_cut(false);
    air_saved_after_cut(true);
    air_saved_after_coupling();
    if (failures == 0) std::cout << "car data: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
