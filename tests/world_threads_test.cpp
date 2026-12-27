// The threaded tick (docs/net-protocol-v2.md, step 4): the world's step gives
// the same state, bit for bit, whatever the number of worker threads and
// whatever order the trains' islands are handed out in. One scenario on the
// passing loop with everything that changes trains between steps:
// - a train trailing through a switch set against (a run-through);
// - a train running into standing cars fast (a collision), another closing
//   on standing cars gently (a coupling);
// - a train cut in two by its owner between steps;
// - standing trains that fall asleep, one woken by the train that hits it;
// stepped on the caller's thread as given (the measure), then on pools of 1,
// 2 and 8 threads, as given, backwards and shuffled anew each step. After
// every step a hash of every train (its place, each car's motion, air and
// body), of the junctions and of the step's events in the order they were
// given back; the first step whose hash differs is said.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <numeric>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include <openrts/simulation/dispatcher.hpp>
#include <openrts/simulation/job_pool.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/state_text.hpp>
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

// FNV-1a over what is put in.
struct Hash {
    std::uint64_t value = 0xCBF29CE484222325ull;
    void bytes(const void* data, const std::size_t size) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i) value = (value ^ p[i]) * 0x100000001B3ull;
    }
    template <typename T>
    void put(const T& v) {
        bytes(&v, sizeof v);
    }
    void text(const std::string& s) { bytes(s.data(), s.size()); }
};

enum class Order { given, reversed, shuffled };

struct Start {
    std::uint32_t node;
    double front; // m from the node's start
    float speed;  // m/s along the node
    std::size_t wagons;
    simulation::TrainRole role;
};

// The scenario's trains, by tag (their place here):
// 0 from the loop's branch track through J40 set against, on to the cars at
//   the far end (2), fast: a run-through, then a collision;
// 1 along the main line through J20 and J40, cut in two on its way;
// 2 cars standing at the far end, asleep when 0 reaches them;
// 3 cars standing near the start; 4 closes on them gently and couples;
// 5 cars standing on the branch track behind 0: asleep for good.
const std::vector<Start> scenario{
    {3, 250.0, 8.0f, 2, simulation::TrainRole::driven},  {1, 300.0, 6.0f, 3, simulation::TrainRole::driven},
    {6, 380.0, 0.0f, 2, simulation::TrainRole::standing}, {1, 150.0, 0.0f, 2, simulation::TrainRole::standing},
    {1, 80.0, 1.0f, 2, simulation::TrainRole::driven},    {3, 100.0, 0.0f, 1, simulation::TrainRole::standing},
};
constexpr int steps = 1400;  // 70 s
constexpr int cut_step = 200; // train 1 cut behind its second car

struct Seen {
    bool run_through = false, coupled = false, collided = false, cut = false, slept = false, woken = false;
    std::size_t trains_at_end = 0;
};

struct Outcome {
    std::vector<std::uint64_t> hashes; // after each step
    Seen seen;
};

// One run of the world. `workers` 0: no pool (the tick as before step 4).
// `islands`: the owner gives each train its lowest car number
// (TrainRun::island), as the server does; else none (the viewer).
Outcome run_world(const Stock& stock, const unsigned workers, const Order how, const std::uint32_t seed, const bool islands) {
    Outcome out;
    auto network = passing_loop();
    if (!network) return out;
    struct Owned {
        std::unique_ptr<simulation::TrainRun> run;
        int tag = 0;
    };
    std::vector<Owned> owned;
    std::uint32_t next_car = 1; // the world's car numbers, as a registry gives them
    for (std::size_t k = 0; k < scenario.size(); ++k) {
        const Start& s = scenario[k];
        auto cars = stock.cars(s.wagons);
        for (auto& car : cars) car.id = simulation::CarId{next_car++};
        auto run = std::make_unique<simulation::TrainRun>();
        run->train = std::make_unique<simulation::Train>(std::move(cars));
        run->train->set_body_motion(simulation::BodyMotionModel::openrts);
        run->role = s.role;
        check(run->train->place(*network, s.node, s.front, true), "a train placed on the loop");
        if (s.speed != 0.0f) run->train->add_velocity(s.speed);
        owned.push_back({std::move(run), static_cast<int>(k)});
    }
    int next_tag = static_cast<int>(scenario.size());
    simulation::Dispatcher dispatcher(*network);
    simulation::SpeedLimits limits(*network, 0.0f);
    std::unique_ptr<simulation::JobPool> pool;
    if (workers > 0) pool = std::make_unique<simulation::JobPool>(workers);
    const auto runs = [&] {
        std::vector<simulation::TrainRun*> list;
        for (auto& o : owned) list.push_back(o.run.get());
        return list;
    };
    Hash events; // this step's, in the order they are given back
    simulation::WorldHooks hooks;
    hooks.met = [&](const simulation::ContactResult& result) {
        if (result.outcome == simulation::ContactOutcome::collision) out.seen.collided = true;
        events.put(static_cast<int>(result.outcome));
        events.put(result.force);
        if (result.outcome != simulation::ContactOutcome::coupled) return false;
        out.seen.coupled = true;
        std::erase_if(owned, [&](const Owned& o) { return o.run->train.get() == result.absorbed; });
        return true;
    };
    hooks.event = [&](const std::size_t r, const simulation::TrainEvent& event) {
        events.put(r);
        events.put(static_cast<int>(event.kind));
        events.put(event.car);
        events.put(event.bogie);
        events.put(event.axle);
        events.put(event.amount);
    };
    // A broken coupler: cut there, the part a train of its own after it.
    hooks.coupler_broke = [&](const std::size_t r, const std::uint32_t cars_before) {
        if (r >= owned.size()) return;
        auto part = owned[r].run->train->uncouple(cars_before, false, true);
        if (!part) return;
        auto run = std::make_unique<simulation::TrainRun>();
        run->train = std::move(part);
        run->role = simulation::TrainRole::standing;
        owned.insert(owned.begin() + static_cast<std::ptrdiff_t>(r) + 1, {std::move(run), next_tag++});
    };
    std::mt19937 random(seed);
    std::vector<std::size_t> order;
    for (int i = 0; i < steps; ++i) {
        // The owner's own change between steps (the tick's inputs): the cut.
        if (i == cut_step) {
            for (std::size_t k = 0; k < owned.size(); ++k) {
                if (owned[k].tag != 1) continue;
                auto part = owned[k].run->train->uncouple(2, true, true);
                if (!part) break;
                out.seen.cut = true;
                auto run = std::make_unique<simulation::TrainRun>();
                run->train = std::move(part);
                run->role = simulation::TrainRole::driven;
                owned.insert(owned.begin() + static_cast<std::ptrdiff_t>(k) + 1, {std::move(run), next_tag++});
                break;
            }
        }
        for (auto& o : owned) {
            std::uint64_t lowest = 0;
            if (islands)
                for (const auto id : o.run->train->car_ids())
                    if (lowest == 0 || id.value < lowest) lowest = id.value;
            o.run->island = lowest;
        }
        order.resize(owned.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        if (how == Order::reversed) std::reverse(order.begin(), order.end());
        if (how == Order::shuffled) std::shuffle(order.begin(), order.end(), random);
        std::vector<std::uint8_t> asleep_before;
        for (const auto& o : owned) asleep_before.push_back(o.run->train->asleep() ? 1 : 0);
        const auto tags_before = [&] {
            std::vector<int> tags;
            for (const auto& o : owned) tags.push_back(o.tag);
            return tags;
        }();
        events = {};
        const simulation::TrainWorld world{.dispatcher = dispatcher, .signals = nullptr, .limits = limits, .order = order, .jobs = pool.get()};
        simulation::step_world(runs, world, hooks);
        // The world after the step.
        std::map<std::uint64_t, int> tag_of;
        for (const auto& o : owned) tag_of[o.run->train->id()] = o.tag;
        Hash h;
        h.put(events.value);
        for (std::size_t k = 0; k < owned.size(); ++k) {
            const auto& train = *owned[k].run->train;
            h.put(owned[k].tag);
            h.put(train.asleep());
            if (train.asleep()) out.seen.slept = true;
            for (std::size_t b = 0; b < tags_before.size(); ++b)
                if (tags_before[b] == owned[k].tag && asleep_before[b] && !train.asleep()) out.seen.woken = true;
            for (const auto& end : {train.front_end(), train.rear_end()}) {
                if (!end) continue;
                h.put(end->node());
                h.put(end->offset());
                h.put(end->forward());
            }
            for (const auto& car : train.cars()) {
                h.put(car.id.value);
                h.put(car.offset);
                h.put(car.velocity);
                h.put(car.acceleration);
                h.put(car.coupler_force);
                h.put(car.pipe);
                h.put(car.cylinder);
                h.put(car.pitch);
                h.put(car.derailed);
                h.put(car.tilt);
                for (int axis = 0; axis < 3; ++axis) {
                    h.put(car.body[axis]);
                    h.put(car.body_rate[axis]);
                    h.put(car.body_turn[axis]);
                }
            }
            simulation::StateWriter saved;
            train.save_state(saved);
            h.text(saved.text());
        }
        for (const std::uint32_t node : {20u, 40u}) {
            const auto* j = network->junction(node);
            if (!j) continue;
            h.put(j->selected);
            h.put(j->occupied);
            for (const auto owner : j->occupants) h.put(tag_of[owner]);
            for (const auto& [owner, branch] : j->reservations) {
                h.put(tag_of[owner]);
                h.put(branch);
            }
            // By tag: the map's own order is the trains' ids'.
            std::vector<std::pair<int, double>> held;
            for (const auto& [owner, metres] : j->clearance) held.emplace_back(tag_of[owner], metres);
            std::sort(held.begin(), held.end());
            for (const auto& [tag, metres] : held) {
                h.put(tag);
                h.put(metres);
            }
        }
        if (const auto* j40 = network->junction(40); j40 && j40->selected == 1) out.seen.run_through = true;
        out.hashes.push_back(h.value);
    }
    check(network->writes_while_trains_step() == 0, "no junction written while the trains stepped");
    out.seen.trains_at_end = owned.size();
    return out;
}

const char* name_of(const Order how) { return how == Order::given ? "as given" : how == Order::reversed ? "backwards" : "shuffled"; }

void test_threads(const Stock& stock, const bool islands) {
    const std::string mode = islands ? "islands given" : "no islands given";
    const auto measure = run_world(stock, 0, Order::given, 0, islands);
    check(measure.hashes.size() == static_cast<std::size_t>(steps), mode + ": the world ran");
    check(measure.seen.run_through, mode + ": a train trailing through a switch set against pushed it over");
    check(measure.seen.collided, mode + ": a train ran into standing cars (a collision)");
    check(measure.seen.coupled, mode + ": a train coupled to standing cars");
    check(measure.seen.cut, mode + ": a train was cut in two");
    check(measure.seen.slept, mode + ": a standing train fell asleep");
    check(measure.seen.woken, mode + ": a sleeping train was woken");
    // Twice the same on one thread: the scenario itself is repeatable.
    check(run_world(stock, 0, Order::given, 0, islands).hashes == measure.hashes, mode + ": the same world stepped twice");
    int said = 0;
    const auto compare = [&](const unsigned workers, const Order how, const std::uint32_t seed) {
        const auto other = run_world(stock, workers, how, seed, islands);
        const bool same = other.hashes == measure.hashes;
        const std::string what = mode + ": " + std::to_string(workers) + " thread(s), " + name_of(how) + (how == Order::shuffled ? " (seed " + std::to_string(seed) + ")" : "");
        check(same, "the same world on " + what);
        if (!same && said++ < 6) {
            std::size_t at = 0;
            while (at < other.hashes.size() && at < measure.hashes.size() && other.hashes[at] == measure.hashes[at]) ++at;
            std::cerr << "  first differs after step " << at << " of " << steps << " (" << other.seen.trains_at_end << " trains at the end, "
                      << measure.seen.trains_at_end << " in the measure)\n";
        }
    };
    // No pool, another order: the islands' own independence.
    compare(0, Order::reversed, 0);
    compare(0, Order::shuffled, 11);
    for (const unsigned workers : {1u, 2u, 8u}) {
        compare(workers, Order::given, 0);
        compare(workers, Order::reversed, 0);
        for (const std::uint32_t seed : {1u, 7u, 42u, 2026u}) compare(workers, Order::shuffled, seed);
    }
    // The threads' own timing differs from run to run: several more.
    for (int again = 0; again < 6; ++again) compare(8, Order::shuffled, 100u + static_cast<std::uint32_t>(again));
}

// The pool itself: every job once, a batch after a batch, an order given,
// a job's exception told.
void test_pool() {
    for (const unsigned workers : {0u, 1u, 2u, 8u}) {
        simulation::JobPool pool(workers);
        check(pool.workers() == (std::max)(workers, 1u), "the pool's number of threads");
        for (int batch = 0; batch < 200; ++batch) {
            const std::size_t count = static_cast<std::size_t>(batch % 37);
            std::vector<int> done(count, 0);
            std::vector<std::size_t> order(count);
            std::iota(order.begin(), order.end(), std::size_t{0});
            std::reverse(order.begin(), order.end());
            pool.run(count, [&](const std::size_t i) { ++done[i]; }, batch % 2 ? std::span<const std::size_t>(order) : std::span<const std::size_t>{});
            if (!std::all_of(done.begin(), done.end(), [](const int n) { return n == 1; })) {
                check(false, "every job of a batch ran once (" + std::to_string(workers) + " threads)");
                break;
            }
        }
        bool thrown = false;
        try {
            pool.run(16, [](const std::size_t i) {
                if (i == 5 || i == 11) throw std::runtime_error(std::to_string(i));
            });
        } catch (const std::runtime_error& error) {
            thrown = std::string(error.what()) == "5";
        }
        check(thrown, "a job's exception is thrown to the caller, the lowest job's (" + std::to_string(workers) + " threads)");
        int after = 0;
        pool.run(1, [&](std::size_t) { ++after; });
        check(after == 1, "the pool works on after an exception");
    }
    check(simulation::JobPool::default_workers() >= 1, "the usual number of threads is at least one");
    // An island's random numbers: by the seed, the tick and the car alone.
    check(simulation::island_random(1, 2, 3) == simulation::island_random(1, 2, 3), "an island's random number repeats");
    check(simulation::island_random(1, 2, 3) != simulation::island_random(2, 2, 3) && simulation::island_random(1, 2, 3) != simulation::island_random(1, 3, 3) &&
              simulation::island_random(1, 2, 3) != simulation::island_random(1, 2, 4) && simulation::island_random(1, 2, 3) != simulation::island_random(1, 2, 3, 1),
          "an island's random number differs by the seed, the tick, the car and the draw");
}

} // namespace

int main() {
    test_pool();
    const Stock stock;
    test_threads(stock, true);
    test_threads(stock, false);
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "world threads: ok\n";
    return 0;
}
