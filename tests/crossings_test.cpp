// Level crossings: openRTS's approach section and RTS's own distance / speed,
// side by side on a synthetic track. The crossing has one rail item at 1000 m
// of a straight 5 km track; the train is placed by its front.
#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <openrts/formats/rolling_stock.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/simulation/crossings.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>

namespace {

using namespace openrts;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

// A straight 5 km track with one level crossing item at 1000 m.
std::unique_ptr<simulation::TrackNetwork> crossing_track() {
    std::string placements;
    for (int i = 0; i < 10; ++i) placements += "1 0 0 0 0 1 1 00 0 0 0 0 " + std::to_string(i * 500.0) + " 0 0 0 ";
    const std::string database = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackDB ( Serial ( 1 ) TrackNodes ( 3\n"
                                 "TrackNode ( 1 TrVectorNode ( TrVectorSections ( 10 " + placements
        + ") TrItemRefs ( 1 TrItemRef ( 0 ) ) ) TrPins ( 1 1 TrPin ( 2 1 ) TrPin ( 3 1 ) ) )\n"
          "TrackNode ( 2 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 1 ) ) )\n"
          "TrackNode ( 3 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 0 ) ) )\n"
          ") TrItemTable ( 1\n"
          "LevelCrItem ( TrItemId ( 0 ) TrItemSData ( 1000 00000002 ) )\n"
          ") )\n";
    const std::string sections = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackSections ( 1\n"
                                 "    TrackSection ( 1 SectionSize ( 1.5 500 ) )\n)\nTrackShapes ( 0 )\n";
    auto library = formats::parse_track_sections(sections);
    auto db = formats::parse_track_database(database);
    if (!library.ok() || !db.ok()) return nullptr;
    return std::make_unique<simulation::TrackNetwork>(std::move(db), std::move(library));
}

const std::string engine_text = R"(Wagon ( loco Type ( Engine ) Mass ( 80t ) Size ( 3m 4m 20m ) WheelRadius ( 0.6m )
    Coupling ( Spring ( Stiffness ( 1e6 1e6 ) Damping ( 1e6 1e6 ) Break ( 1e7 1e7 ) r0 ( 0.1m 0.1m ) ) )
    Friction ( 1000 1 0 0 1 ) Adheasion ( 0.2 0.3 2 0 )
    BrakeEquipmentType ( "Triple_valve, Auxilary_reservoir" ) BrakeSystemType ( "Air_single_pipe" )
    MaxBrakeForce ( 100kN ) TripleValveRatio ( 2.5 ) MaxReleaseRate ( 20 ) MaxApplicationRate ( 30 )
    MaxAuxilaryChargingRate ( 2 ) BrakeCylinderPressureForMaxBrakeBrakeForce ( 55 ) )
Engine ( loco Type ( Electric ) MaxPower ( 2000kW ) MaxForce ( 200kN ) MaxVelocity ( 100km/h ) AirBrakesMainResVolume ( 30 ) ))";

formats::WorldObjectPlacement crossing_object() {
    formats::WorldObjectPlacement object{.kind = formats::WorldObjectKind::level_crossing, .uid = 42};
    object.rail_items = {0};
    object.road_items = {7};
    object.crossing_parameters = {25.0f, 50.0f};
    object.crossing_timing = {60.0f, 60.0f, 5.0f};
    object.crossing_tracks = 1;
    return object;
}

void test_approach(const formats::WagonDefinition& engine, simulation::TrackNetwork& network) {
    simulation::CrossingSystem system(network);
    system.add(crossing_object());
    const auto* info = system.info(42);
    check(info != nullptr, "the crossing is added");
    if (!info) return;
    check(std::abs(info->half_width - 5.0) < 1e-9, "one track without coordinates: half width 5 m, as a two-track one by coordinates");
    check(std::abs(info->barrier_time - 7.0) < 1e-9, "approach mode: the gates' 7..9 s, here the 7 s floor");
    check(system.state(7) == simulation::CrossingState::open, "no train: open");

    simulation::Train train({{.definition = &engine}});
    const simulation::Train* trains[] = {&train};
    std::string error;
    check(train.place(network, 1, 1000.0, true, &error), "train placed on the crossing: " + error);
    system.update(trains, 600.0);
    check(system.closed(7), "a train that has never moved still holds the crossing it stands on");
    check(train.place(network, 1, 500.0, true, &error), "train placed at 500 m: " + error);
    system.update(trains, 600.0);
    check(!system.warned(7) && !system.closed(7), "a train that has never moved holds nothing ahead of it");
    train.add_velocity(10.0f);
    system.update(trains, 1.0);
    check(system.warned(7) && !system.closed(7), "the approach section warns at once, the barriers wait");

    for (int i = 0; i < 13; ++i) system.update(trains, 1.0);
    check(system.closed(7), "14 s of warning: closed");

    train.add_velocity(-10.0f);
    system.update(trains, 10.0);
    check(system.closed(7), "a stopped train in the section holds it closed");

    check(train.place(network, 1, 1500.0, true, &error), "train moved past the crossing: " + error);
    train.add_velocity(10.0f);
    for (int i = 0; i < 7; ++i) system.update(trains, 1.0);
    check(system.closed(7), "the release delay runs before it opens");
    system.update(trains, 1.0);
    check(!system.closed(7) && !system.warned(7), "8 s after the train left: open");

    // Backing into the approach section from the far side: the rear leads.
    check(train.place(network, 1, 1500.0, true, &error), "train placed beyond the crossing: " + error);
    train.add_velocity(-10.0f);
    system.update(trains, 1.0);
    check(system.warned(7) && !system.closed(7), "backing in: the rear's approach section warns");
    for (int i = 0; i < 13; ++i) system.update(trains, 1.0);
    check(system.closed(7), "backing in: closed after the warning");
}

void test_rts(const formats::WagonDefinition& engine, simulation::TrackNetwork& network) {
    simulation::CrossingSettings settings;
    settings.mode = simulation::CrossingMode::rts;
    simulation::CrossingSystem system(network, settings);
    system.add(crossing_object());
    const auto* info = system.info(42);
    check(info != nullptr && std::abs(info->barrier_time - 5.0) < 1e-9, "RTS mode: the route's own gate time");
    if (!info) return;

    simulation::Train train({{.definition = &engine}});
    const simulation::Train* trains[] = {&train};
    std::string error;
    check(train.place(network, 1, 500.0, true, &error), "RTS train placed at 500 m: " + error);
    system.update(trains, 600.0);
    check(!system.warned(7) && !system.closed(7), "RTS: a train that has never moved marks nothing ahead");
    train.add_velocity(10.0f);
    system.update(trains, 1.0);
    check(system.warned(7) && !system.closed(7), "500 m at 10 m/s: 50 s, warned but not closed");

    check(train.place(network, 1, 760.0, true, &error), "RTS train placed at 760 m: " + error);
    train.add_velocity(10.0f);
    system.update(trains, 1.0);
    check(system.closed(7), "24 s and 240 m: closed by the route's LevelCrParameters");
    check(system.warned(7), "RTS mode: closed also reports warned, as openRTS's state model does");

    check(train.place(network, 1, 500.0, true, &error), "RTS train stopped before the crossing: " + error);
    train.add_velocity(-10.0f);
    system.update(trains, 1.0);
    check(!system.closed(7), "a stopped train does not hold the crossing ahead, as RTS");

    check(train.place(network, 1, 1200.0, true, &error), "RTS train behind, moving back: " + error);
    train.add_velocity(-10.0f);
    system.update(trains, 1.0);
    check(system.closed(7), "backing towards it: closed from the rear's distance");
}

// A straight train at a stand: its speed trembles, or its front is thrown
// back by the couplers. `front` is where its front stands.
struct Standing {
    simulation::Train train;
    const simulation::Train* trains[1];
    simulation::CrossingSystem system;
    int changes = 0; // of closed, over the time
    int closed_steps = 0;

    Standing(std::vector<simulation::CarSetup> cars, simulation::TrackNetwork& network, const simulation::CrossingMode mode, const double front)
        : train(std::move(cars), {}), trains{&train}, system(network, {.mode = mode}) {
        system.add(crossing_object());
        std::string error;
        check(train.place(network, 1, front, true, &error), "placed: " + error);
    }
    void update(const double elapsed) {
        const bool was = system.closed(7);
        system.update(trains, elapsed);
        changes += system.closed(7) != was ? 1 : 0;
        closed_steps += system.closed(7) ? 1 : 0;
    }
    // `speeds` in turn, one a step of 1/30 s.
    void tremble(const std::vector<float>& speeds, const int steps) {
        for (int i = 0; i < steps; ++i) {
            train.add_velocity(speeds[static_cast<std::size_t>(i) % speeds.size()] - train.cars().front().velocity);
            update(1.0 / 30.0);
        }
    }
};

void test_trembling(const formats::WagonDefinition& engine, simulation::TrackNetwork& network) {
    using Mode = simulation::CrossingMode;
    const std::vector<std::vector<float>> trembles{{0.06f, -0.06f}, {0.3f, -0.3f}, {0.06f, 0.0f, -0.06f, 0.0f}};
    for (const auto mode : {Mode::approach, Mode::rts}) {
        const std::string name = mode == Mode::rts ? "RTS: " : "approach: ";
        for (const auto& speeds : trembles) {
            // 15 m before it, never moved: nothing ahead.
            Standing fresh({{.definition = &engine}}, network, mode, 985.0);
            fresh.tremble(speeds, 3000);
            check(fresh.changes == 0 && !fresh.system.warned(7), name + "a trembling train that has never moved closes nothing");
            // Its whole length past it, stopped: the crossing it left opens
            // and stays open.
            Standing past({{.definition = &engine}}, network, mode, 1060.0);
            past.tremble({5.0f}, 30);
            past.tremble({0.0f}, 300);
            past.changes = 0;
            check(!past.system.warned(7), name + "the crossing behind a stopped train is open");
            past.tremble(speeds, 3000);
            check(past.changes == 0 && !past.system.warned(7), name + "a trembling train leaves the crossing behind it open");
        }
    }
    // Stopped 15 m before it and trembling: openRTS's holds it closed, RTS's
    // leaves it open, neither swings.
    for (const auto& speeds : trembles) {
        Standing before({{.definition = &engine}}, network, Mode::approach, 985.0);
        before.tremble({5.0f}, 30);
        before.changes = 0;
        before.tremble(speeds, 3000);
        check(before.changes <= 1 && before.system.closed(7), "approach: a trembling train holds the crossing ahead closed");
    }
    // About the limit of standing: one change at most.
    for (const auto mode : {Mode::approach, Mode::rts}) {
        Standing creeping({{.definition = &engine}}, network, mode, 970.0);
        creeping.tremble({5.0f}, 30);
        creeping.changes = 0;
        creeping.tremble({0.045f, 0.055f}, 3000);
        check(creeping.changes <= 1, "a speed about the limit does not swing the gates: " + std::to_string(creeping.changes));
    }
    // A train that really backs: the crossing behind closes, a metre later.
    Standing backing({{.definition = &engine}}, network, Mode::approach, 1060.0);
    backing.tremble({5.0f}, 30);
    backing.tremble({-1.0f}, 25);
    check(!backing.system.warned(7), "backing, 0.8 m gone: not yet");
    backing.tremble({-1.0f}, 10);
    check(backing.system.warned(7), "backing, over a metre gone: the crossing behind closes");
}

// The couplers at work: stopped by the train's brake with the engine's own
// weak, the front is thrown back some centimetres at 0.17..0.34 m/s.
void test_stop_by_couplers(simulation::TrackNetwork& network) {
    auto loose = engine_text;
    loose.replace(loose.find("MaxBrakeForce ( 100kN )"), 23, "MaxBrakeForce ( 1kN )");
    auto car = engine_text.substr(0, engine_text.find("Engine ( loco"));
    car.replace(car.find("Type ( Engine )"), 15, "Type ( Freight )");
    const auto engine = formats::parse_wagon(loose);
    const auto wagon = formats::parse_wagon(car);
    check(engine.ok() && wagon.ok(), "the loose engine and its wagons parse");
    float back = 0.0f;
    for (const int wagons : {1, 10, 30}) {
        for (const auto mode : {simulation::CrossingMode::approach, simulation::CrossingMode::rts}) {
            std::vector<simulation::CarSetup> cars{{.definition = &engine}};
            for (int i = 0; i < wagons; ++i) cars.push_back({.definition = &wagon});
            // Its rear past the crossing by 10 m.
            Standing r(std::move(cars), network, mode, 1000.0 + (wagons + 1) * 20.0 + 10.0);
            const auto driver = simulation::attach_keyboard_driver(r.train);
            check(driver != nullptr, "a driver");
            if (!driver) return;
            r.train.add_velocity(5.0f);
            driver->brake = simulation::DriverHandles::BrakeHandle::service;
            for (int i = 0; i < static_cast<int>(120.0 / simulation::train_step); ++i) {
                r.train.step();
                back = (std::min)(back, r.train.cars().front().velocity);
                r.update(simulation::train_step);
            }
            check(std::abs(r.train.speed()) < 0.01, "stopped");
            check(r.closed_steps == 0 && !r.system.warned(7),
                  "the crossing left behind stays open at a stop, " + std::to_string(wagons) + " wagons: closed for "
                      + std::to_string(r.closed_steps * simulation::train_step) + " s");
        }
    }
    check(back < -0.05f, "the front was thrown back: " + std::to_string(back) + " m/s");
}

} // namespace

int main() {
    const auto network = crossing_track();
    check(network != nullptr, "crossing track builds");
    if (!network) return 1;
    const auto engine = formats::parse_wagon(engine_text);
    check(engine.ok(), "the test engine parses");
    if (!engine.ok()) return 1;

    test_approach(engine, *network);
    test_rts(engine, *network);
    test_trembling(engine, *network);
    test_stop_by_couplers(*network);

    if (failures == 0) std::cout << "crossings: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
