// The world's step does not depend on the order its trains step in
// (docs/net-protocol-v2.md, "State ownership" 4 and 6): the trains' junction
// writes are queued and applied after the last train, in an order of their
// own. A passing loop with three trains running through its switches -
// facing, trailing set against (a run-through), a tail holding a switch for
// its clearance - and two trains 25 m apart, the second entering a switch in
// the step the first one's tail lets it go: stepped as given and in shuffled
// orders, bit for bit the same; and the writes' order itself.
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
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

// What the junctions went through in a run (that the test reaches what it
// is about).
struct Seen {
    bool run_through = false; // J40 pushed over to branch 1
    bool held = false;        // J20 held behind a tail
    bool released = false;    // J20 free again after it
    int same_step = 0;        // steps the first train let J20 go and the second entered it
};

// Where two world texts part: the line in each.
void show_difference(const std::string& given, const std::string& shuffled, const char* given_name = "given",
                     const char* shuffled_name = "shuffled") {
    std::size_t at = 0;
    while (at < given.size() && at < shuffled.size() && given[at] == shuffled[at]) ++at;
    const auto line = [&](const std::string& text) {
        const auto from = text.rfind('\n', at == 0 ? 0 : at - 1);
        const auto begin = from == std::string::npos ? 0 : from + 1;
        const auto step = text.rfind("step ", begin);
        const auto step_end = step == std::string::npos ? step : text.find('\n', step);
        return (step == std::string::npos || step == begin ? std::string{} : text.substr(step, step_end - step) + ": ") +
               text.substr(begin, text.find('\n', begin) - begin);
    };
    std::cerr << "  " << given_name << ": " << line(given) << "\n  " << shuffled_name << ": " << line(shuffled) << '\n';
}

struct Start {
    std::uint32_t node;
    double front; // m from the node's start
    float speed;  // m/s along the node
};

// How the trains step: as given, backwards, or a fresh shuffle each step.
enum class Order { given, reversed, shuffled };

// One world run of `steps` steps in `how` order (`seed`: the shuffle's). Returns the world's state as text: the junctions after every step
// they changed in (a switch free under a train for one step is a difference
// too), then every train's saved state and the junctions at the end, owners
// by the trains' places in the list.
// `jobs`: the worker threads the trains step on (step 4), none: the caller's.
std::string run_world(const Stock& stock, const std::vector<Start>& starts, const int steps, const Order how, const std::uint32_t seed,
                      Seen* seen = nullptr, simulation::JobPool* const jobs = nullptr) {
    auto network = passing_loop();
    if (!network) return {};
    std::vector<std::unique_ptr<simulation::TrainRun>> owned;
    for (const Start s : starts) {
        auto run = std::make_unique<simulation::TrainRun>();
        run->train = std::make_unique<simulation::Train>(stock.cars(2));
        check(run->train->place(*network, s.node, s.front, true), "a train placed on the loop");
        run->train->add_velocity(s.speed);
        owned.push_back(std::move(run));
    }
    std::map<std::uint64_t, std::size_t> place;
    for (std::size_t k = 0; k < owned.size(); ++k) place[owned[k]->train->id()] = k;
    simulation::Dispatcher dispatcher(*network);
    simulation::SpeedLimits limits(*network, 0.0f);
    simulation::WorldHooks hooks;
    hooks.met = [](const simulation::ContactResult&) { return false; };
    const auto runs = [&] {
        std::vector<simulation::TrainRun*> out;
        for (auto& run : owned) out.push_back(run.get());
        return out;
    };
    std::mt19937 random(seed);
    std::vector<std::size_t> order(owned.size());
    const auto junction_text = [&](const std::uint32_t node) {
        const auto* j = network->junction(node);
        if (!j) return std::string{};
        std::string text = "junction " + std::to_string(node) + " selected " + std::to_string(j->selected) + " occupied " + (j->occupied ? "1" : "0");
        for (const auto& [owner, branch] : j->reservations) text += " reserved " + std::to_string(place[owner]) + ':' + std::to_string(branch);
        for (const auto& [owner, metres] : j->clearance) text += " held " + std::to_string(place[owner]) + ':' + std::to_string(metres);
        return text + '\n';
    };
    std::string text, last;
    const auto first_id = owned.front()->train->id();
    for (int i = 0; i < steps; ++i) {
        std::iota(order.begin(), order.end(), std::size_t{0});
        if (how == Order::reversed) std::reverse(order.begin(), order.end());
        if (how == Order::shuffled) std::shuffle(order.begin(), order.end(), random);
        const auto* j20 = network->junction(20);
        const bool first_held = j20 && j20->clearance.contains(first_id);
        const auto second_front = owned.size() > 1 ? owned[1]->train->front_end() : std::nullopt;
        const simulation::TrainWorld world{.dispatcher = dispatcher, .signals = nullptr, .limits = limits, .order = order, .jobs = jobs};
        simulation::step_world(runs, world, hooks);
        if (auto now = junction_text(20) + junction_text(40); now != last) {
            text += "step " + std::to_string(i) + '\n' + now;
            last = std::move(now);
        }
        if (seen) {
            const auto* j40 = network->junction(40);
            if (j40 && j40->selected == 1) seen->run_through = true;
            if (j20 && !j20->clearance.empty()) seen->held = true;
            if (seen->held && j20 && !j20->occupied && j20->clearance.empty()) seen->released = true;
            const auto front = owned.size() > 1 ? owned[1]->train->front_end() : std::nullopt;
            if (first_held && j20 && !j20->clearance.contains(first_id) && second_front && second_front->node() == 1 && front &&
                front->node() == 2)
                ++seen->same_step;
        }
    }
    check(network->writes_while_trains_step() == 0, "no junction written while the trains stepped");
    for (std::size_t k = 0; k < owned.size(); ++k) {
        simulation::StateWriter out;
        owned[k]->train->save_state(out);
        text += "train " + std::to_string(k) + "\n" + out.text();
    }
    return text + junction_text(20) + junction_text(40);
}

void test_shuffled_order() {
    const Stock stock;
    // T1 into J20 facing (branch 0), its tail holding it; T2 trailing through
    // J40 from branch 1 set against (a run-through), then released; T3
    // trailing through J40 from branch 0 later.
    const std::vector<Start> loop{{1, 300.0, 6.0f}, {3, 250.0, 5.0f}, {2, 120.0, 4.0f}};
    constexpr int steps = 1200; // 60 s
    Seen seen;
    const auto given = run_world(stock, loop, steps, Order::given, 0, &seen);
    check(!given.empty(), "the world ran");
    check(seen.run_through, "a train trailing through a switch set against pushed it over");
    check(seen.held, "a tail held a switch it passed facing");
    check(seen.released, "the switch was released behind the tail");
    check(run_world(stock, loop, steps, Order::reversed, 0) == given, "the same world with the trains stepping backwards");
    for (const std::uint32_t seed : {1u, 7u, 42u, 2026u}) {
        const auto shuffled = run_world(stock, loop, steps, Order::shuffled, seed);
        check(shuffled == given, "the same world whatever order the trains step in (seed " + std::to_string(seed) + ")");
        if (shuffled != given && failures < 4) show_difference(given, shuffled);
    }
    // On worker threads (step 4), 2 and 8 of them.
    for (const unsigned workers : {2u, 8u}) {
        simulation::JobPool pool(workers);
        const auto threaded = run_world(stock, loop, steps, Order::shuffled, 5, nullptr, &pool);
        check(threaded == given, "the same world on " + std::to_string(workers) + " threads");
        if (threaded != given && failures < 4) show_difference(given, threaded, "given", "threads");
    }
}

// Two like trains 25 m and a bit apart into J20 facing: the second one's
// front reaches the switch as the first one's tail lets it go (its
// ClearanceDist, 25 m). Gaps a step's way apart, so that in some of them
// both happen in one step - where stepping one train or the other first
// left the switch occupied or free under the second train.
void test_following_train() {
    const Stock stock;
    const double length = 3 * 20.0;
    int same_step = 0;
    simulation::JobPool pool(2); // the two trains each on a thread of its own
    for (int k = 0; k <= 15; ++k) {
        const double gap = 25.0 + 0.02 * k;
        const std::vector<Start> pair{{1, 395.0, 5.0f}, {1, 395.0 - length - gap, 5.0f}};
        constexpr int steps = 500; // 25 s
        Seen seen;
        const auto given = run_world(stock, pair, steps, Order::given, 0, &seen);
        same_step += seen.same_step;
        // Two trains: the reversed order is every other one.
        for (const auto how : {Order::reversed}) {
            const auto shuffled = run_world(stock, pair, steps, how, 0);
            check(shuffled == given, "following " + std::to_string(gap) + " m: the same with the second train stepping first");
            if (shuffled != given && failures < 4) show_difference(given, shuffled);
        }
        const auto threaded = run_world(stock, pair, steps, Order::reversed, 0, nullptr, &pool);
        check(threaded == given, "following " + std::to_string(gap) + " m: the same on two threads");
        if (threaded != given && failures < 4) show_difference(given, threaded, "given", "threads");
    }
    check(same_step > 0, "in some gap the second train entered the switch in the step the first let it go");
}

// The writes' own order: a switch one train leaves and another enters in the
// same step ends occupied, whichever stepped first (with the junctions'
// occupants made at once too; before them, at once in the second order it
// ended free under the train).
void test_write_order() {
    using Kind = simulation::JunctionWrite::Kind;
    const simulation::JunctionWrite leave{.kind = Kind::release, .junction = 20, .owner = 1};
    const simulation::JunctionWrite enter{.kind = Kind::occupy, .junction = 20, .owner = 2};
    for (const bool leave_first : {true, false}) {
        auto network = passing_loop();
        network->apply({.kind = Kind::occupy, .junction = 20, .owner = 1});
        std::vector<simulation::JunctionWrite> writes = leave_first ? std::vector{leave, enter} : std::vector{enter, leave};
        simulation::apply_junction_writes(*network, writes);
        check(network->junction(20)->occupied, std::string("left and entered in one step: occupied (") +
                                                   (leave_first ? "the leaver" : "the entering one") + " first)");
    }
    // Made at once in that order: the junction keeps the train still on it
    // (its occupants), so it stays occupied too.
    auto at_once = passing_loop();
    at_once->apply({.kind = Kind::occupy, .junction = 20, .owner = 1});
    at_once->apply(enter);
    at_once->apply(leave);
    check(at_once->junction(20)->occupied, "made at once, entered then left: occupied by the one still on it");
    // A release and a run-through: the release resets the switch first, the
    // train trailing through pushes it over after.
    auto pushed = passing_loop();
    pushed->apply({.kind = Kind::occupy, .junction = 40, .owner = 1});
    simulation::apply_junction_writes(*pushed, {{.kind = Kind::run_through, .junction = 40, .branch = 1, .owner = 2},
                                                {.kind = Kind::occupy, .junction = 40, .owner = 2},
                                                {.kind = Kind::release, .junction = 40, .owner = 1}});
    check(pushed->junction(40)->selected == 1 && pushed->junction(40)->occupied, "released, then pushed over by the one coming in");
}

// One train backing through a switch set against (its rear leads, a
// run-through): its writes queued (step_world) or made at once (Train::step
// alone) - the same events and the same state each step. Its cars, walked
// back over the switch in that step, follow it the way the train pushed it
// although the switch is not pushed yet.
void test_own_run_through() {
    const Stock stock;
    const auto run = [&](const bool queued, bool& pushed) {
        auto network = passing_loop();
        simulation::TrainRun one;
        one.train = std::make_unique<simulation::Train>(stock.cars(2));
        check(one.train->place(*network, 3, 150.0, true), "placed on the loop's branch");
        one.train->add_velocity(-5.0f); // backwards: its rear into J20 from the branch, the switch set for the main line
        std::string text;
        for (int i = 0; i < 600; ++i) {
            std::vector<simulation::TrainEvent> events;
            if (queued) {
                std::vector<simulation::TrainRun*> runs{&one};
                for (const auto& e : simulation::step_physics(runs)) events.push_back(e.event);
            } else {
                one.train->step();
                events = one.train->take_events();
            }
            const auto* j20 = network->junction(20);
            if (j20 && j20->selected == 1) pushed = true;
            text += "step " + std::to_string(i);
            if (j20) text += " j20 " + std::to_string(j20->selected) + (j20->occupied ? " occupied" : "") + " held " + std::to_string(j20->clearance.size());
            for (const auto& e : events) text += " e" + std::to_string(static_cast<int>(e.kind)) + '.' + std::to_string(e.car) + '.' + std::to_string(e.bogie);
            text += '\n';
        }
        check(network->writes_while_trains_step() == 0, "no junction written while the train stepped");
        simulation::StateWriter out;
        one.train->save_state(out);
        return text + out.text();
    };
    bool pushed_queued = false, pushed_at_once = false;
    const auto queued = run(true, pushed_queued);
    const auto at_once = run(false, pushed_at_once);
    check(pushed_queued && pushed_at_once, "the train backing through J20 pushed it over");
    check(queued == at_once, "a train alone: the same queued or at once");
    if (queued != at_once) show_difference(at_once, queued, "at once", "queued");
}

} // namespace

int main() {
    test_write_order();
    test_shuffled_order();
    test_following_train();
    test_own_run_through();
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "world order: ok\n";
    return 0;
}
