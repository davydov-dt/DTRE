// A switch under a train is never free nor thrown (2026-12-14). Before: a
// junction was one occupied flag, and the train whose tail let it go freed
// it and set its switch back even with another train on it - a train
// following another closer than the switch's ClearanceDist (25 m): the
// first one's tail lets the switch go while the second one stands on it,
// the switch shows free and a dispatcher or a player could throw it under
// the second train. Now the junction keeps the trains on it
// (JunctionState::occupants); the full fix is the native signalling's
// occupancy built from where the trains stand (OccupancyBuilder).
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <openrts/simulation/dispatcher.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/simulation/train_run.hpp>

#include "passing_loop.hpp"

namespace {

using namespace openrts;
using test_loop::passing_loop;
using test_loop::Stock;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

// The reproduction: two like trains 10 m apart into J20 facing; the first
// one's tail lets J20 go (25 m past it) while the second one stands on it.
// Every step the second one stands across J20 (its front past the switch,
// its rear before it), J20 must be occupied, set as it was, and refuse to be
// thrown.
void test_following_closer_than_clearance() {
    const Stock stock;
    auto network = passing_loop();
    check(network != nullptr, "the passing loop parses");
    if (!network) return;
    const double length = 3 * 20.0;
    std::vector<std::unique_ptr<simulation::TrainRun>> owned;
    for (const double front : {395.0, 395.0 - length - 10.0}) {
        auto run = std::make_unique<simulation::TrainRun>();
        run->train = std::make_unique<simulation::Train>(stock.cars(2));
        check(run->train->place(*network, 1, front, true), "a train placed before J20");
        run->train->add_velocity(5.0f);
        owned.push_back(std::move(run));
    }
    const auto first = owned[0]->train->id();
    auto& second = *owned[1]->train;
    simulation::Dispatcher dispatcher(*network);
    simulation::SpeedLimits limits(*network, 0.0f);
    const simulation::WorldHooks hooks;
    const auto runs = [&] {
        std::vector<simulation::TrainRun*> out;
        for (auto& run : owned) out.push_back(run.get());
        return out;
    };
    int across = 0, let_go_under = 0, free_under = 0, thrown_under = 0, moved_under = 0;
    bool second_left = false;
    for (int i = 0; i < 1200; ++i) { // 60 s
        auto* j20 = network->junction(20);
        const bool first_held = j20->clearance.contains(first);
        simulation::step_world(runs, {.dispatcher = dispatcher, .signals = nullptr, .limits = limits}, hooks);
        const auto front = second.front_end();
        const auto rear = second.rear_end();
        const bool on_it = front && rear && front->node() == 2 && rear->node() == 1;
        if (!on_it) {
            if (across > 0 && front && rear && rear->node() == 2) second_left = true;
            continue;
        }
        ++across;
        if (first_held && !j20->clearance.contains(first)) ++let_go_under;
        if (!j20->occupied) ++free_under;
        if (j20->selected != 0) ++moved_under;
        if (network->throw_junction(20, 1)) {
            ++thrown_under;
            (void)network->throw_junction(20, 0); // back, so the run goes on as it would
        }
    }
    check(across > 0, "the second train stood across J20");
    check(let_go_under > 0, "the first train's tail let J20 go while the second stood on it (the case reproduced)");
    check(free_under == 0, "J20 occupied every step the second train stood on it (free in " + std::to_string(free_under) + ")");
    check(moved_under == 0, "J20's switch stayed set under the second train (moved in " + std::to_string(moved_under) + ")");
    check(thrown_under == 0, "J20 refused to be thrown under the second train (thrown in " + std::to_string(thrown_under) + ")");
    check(second_left, "the second train went on past J20");
    const auto* j20 = network->junction(20);
    check(j20->occupants.empty() && !j20->occupied, "J20 free once both trains are past it and their holds ran out");
}

// The same at the track's level: two trains on a junction, one leaves.
void test_release_with_another_on_it() {
    using Kind = simulation::JunctionWrite::Kind;
    auto network = passing_loop();
    if (!network) return;
    network->apply({.kind = Kind::occupy, .junction = 40, .owner = 1});
    network->apply({.kind = Kind::run_through, .junction = 40, .branch = 1, .owner = 1});
    network->apply({.kind = Kind::occupy, .junction = 40, .owner = 2});
    network->release_junction(40, 1);
    const auto* j40 = network->junction(40);
    check(j40->occupied && j40->occupants == std::vector<std::uint64_t>{2}, "one train left, the other still on it: occupied by it");
    check(j40->selected == 1, "and the switch stays where it lies (not back to MainRoute)");
    check(!network->throw_junction(40, 0), "nor can it be thrown");
    network->release_junction(40, 2);
    check(!j40->occupied && j40->occupants.empty() && j40->selected == 0, "the last one gone: free and back to MainRoute");
}

// A train gone from the world without letting its junctions go (removed
// without Train::vacate): the next world step forgets it, as before the
// occupants a release by any other train freed the junction.
void test_gone_train_forgotten() {
    const Stock stock;
    auto network = passing_loop();
    if (!network) return;
    simulation::TrainRun stays;
    stays.train = std::make_unique<simulation::Train>(stock.cars(1));
    check(stays.train->place(*network, 6, 300.0, true), "a train placed past J40");
    auto gone = std::make_unique<simulation::Train>(stock.cars(1));
    check(gone->place(*network, 2, 10.0, true), "a train placed across J20");
    const auto gone_id = gone->id();
    auto* j20 = network->junction(20);
    check(j20->occupants == std::vector<std::uint64_t>{gone_id}, "J20 has the train across it");
    simulation::Dispatcher dispatcher(*network);
    simulation::SpeedLimits limits(*network, 0.0f);
    const simulation::WorldHooks hooks;
    const auto runs = [&] { return std::vector<simulation::TrainRun*>{&stays}; };
    simulation::step_world(runs, {.dispatcher = dispatcher, .signals = nullptr, .limits = limits}, hooks);
    check(j20->occupants.empty(), "a train no longer in the world is forgotten by the junctions");
    gone.reset();
}

} // namespace

int main() {
    test_release_with_another_on_it();
    test_following_closer_than_clearance();
    test_gone_train_forgotten();
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "junction occupancy: ok\n";
    return 0;
}
