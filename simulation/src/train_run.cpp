#include <openrts/simulation/train_run.hpp>

#include <algorithm>
#include <cmath>

#include <openrts/simulation/dispatcher.hpp>

namespace openrts::simulation {

void step_sleep(const std::span<TrainRun* const> runs) {
    for (auto* run : runs) {
        if (!run || !run->train || run->remote) continue;
        auto& train = *run->train;
        if (train.asleep()) {
            if (run->role != TrainRole::standing || std::abs(train.speed()) > 0.01 || train.pushed()) {
                train.set_asleep(false);
                run->still = 0.0f;
            }
            continue;
        }
        if (run->role != TrainRole::standing || !train.placed() || train.derailed()) {
            run->still = 0.0f;
            continue;
        }
        run->still = std::abs(train.speed()) < 0.3 ? run->still + static_cast<float>(train_step) : 0.0f;
        if (run->still > 30.0f) train.set_asleep(true);
    }
}

std::vector<TrafficCouple> step_traffic(const std::span<TrainRun* const> runs, const TrainWorld& world) {
    std::vector<Train*> placed;
    for (auto* run : runs)
        if (run && run->train && run->train->placed()) placed.push_back(run->train.get());
    for (auto* other : world.others)
        if (other && other->placed() && std::find(placed.begin(), placed.end(), other) == placed.end()) placed.push_back(other);
    std::vector<TrafficCouple> couplings;
    for (std::size_t r = 0; r < runs.size(); ++r) {
        if (!runs[r] || !runs[r]->train) continue;
        auto& run = *runs[r];
        if (run.role != TrainRole::ai || !run.traffic || !run.train->placed() || run.remote) continue;
        // One with no path sets off the way it is to go: that end leads from
        // the first metre (its signals, posts and the trains ahead).
        if (run.line && std::abs(run.train->speed()) < 0.01 && run.train->rear_leads() != run.line->rear_first)
            run.train->set_rear_leads(run.line->rear_first);
        auto orders = run.line ? traffic_line_orders(*run.train, *run.line, world.signals, world.limits, run.speed_category(),
                                                     run.traffic->settings(), placed)
                               : traffic_orders(*run.train, world.dispatcher, world.signals, world.limits, run.speed_category(),
                                                run.traffic->settings(), run.wait_left, placed);
        if (run.tuning.stop_at_platforms && !run.line)
            platform_stop_orders(*run.train, world.dispatcher, (std::max)(run.tuning.platform_wait, 1.0f), run.platform_stops, orders);
        // Coupling to a train standing ahead (Track control's "couples"):
        // no stop 10 m short of it, a creep at 1 m/s over the last 15 m, the
        // couplers met (coupled after the step by the caller).
        if (run.tuning.couple && !orders.hold) {
            const auto* progress = run.line ? nullptr : world.dispatcher.progress(run.train->id());
            const bool lead = run.line ? !run.line->rear_first : progress ? progress->front_leads : true;
            if (const auto contact = end_contact(*run.train, lead, placed, 80.0); contact && std::abs(contact->other->speed()) < 0.01) {
                const double gap = contact->gap;
                std::erase_if(orders.targets, [&](const TrafficTarget& t) { return t.speed <= 0.0f && t.distance >= gap - 15.0 && t.distance <= gap + 1.0; });
                orders.targets.push_back({1.0f, gap - 15.0});
                orders.targets.push_back({0.0f, gap - 0.2});
                if (gap < 1.0 && std::abs(run.train->speed()) < 0.02) couplings.push_back({r, lead});
            }
        }
        if (run.wait_here > 0.0) {
            orders.hold = true;
            if (std::abs(run.train->speed()) < 0.05) run.wait_here -= train_step;
        }
        run.traffic->step(train_step, *run.train, orders);
    }
    return couplings;
}

std::vector<RunEvent> step_physics(const std::span<TrainRun* const> runs) {
    std::vector<RunEvent> events;
    for (std::size_t r = 0; r < runs.size(); ++r) {
        if (!runs[r] || !runs[r]->train || runs[r]->remote) continue;
        runs[r]->train->step();
        for (auto& event : runs[r]->train->take_events()) events.push_back({r, event});
    }
    return events;
}

void step_world(const std::function<std::vector<TrainRun*>()>& runs, const TrainWorld& world, const WorldHooks& hooks) {
    // 1. The meetings: this program's trains first (in a meeting the earlier
    // survives, and ours takes another client's in), another computer's after.
    {
        const auto now = runs();
        std::vector<Train*> trains;
        std::vector<std::uint8_t> remote;
        for (const bool pass : {false, true}) {
            for (auto* run : now) {
                if (!run || !run->train || run->remote != pass) continue;
                trains.push_back(run->train.get());
                remote.push_back(run->remote ? 1 : 0);
            }
        }
        for (const auto& result : resolve_contacts(trains, remote)) {
            if (hooks.met && hooks.met(result)) break; // the runs changed: the rest on the next step
        }
    }
    // 2, 3. The sleep and the traffic, its couplings from the last back (the
    // owner's merges move the runs after them).
    {
        const auto now = runs();
        step_sleep(now);
        const auto couplings = step_traffic(now, world);
        for (auto it = couplings.rbegin(); it != couplings.rend(); ++it)
            if (hooks.traffic_couple) hooks.traffic_couple(it->run, it->front);
    }
    // 4. The physics and its events.
    std::vector<std::pair<std::size_t, std::uint32_t>> breaks;
    for (const auto& happened : step_physics(runs())) {
        if (happened.event.kind == TrainEventKind::coupler_break
            && std::none_of(breaks.begin(), breaks.end(), [&](const auto& b) { return b.first == happened.run; }))
            breaks.emplace_back(happened.run, happened.event.car + 1);
        if (hooks.event) hooks.event(happened.run, happened.event);
    }
    // 5. A broken coupler uncouples there (the cocks open, RTS's "Train
    // damaged"); from the last back.
    for (auto it = breaks.rbegin(); it != breaks.rend(); ++it)
        if (hooks.coupler_broke) hooks.coupler_broke(it->first, it->second);
    // 6. Paths: progress and the junctions reserved ahead.
    std::vector<const Train*> all;
    for (auto* run : runs())
        if (run && run->train) all.push_back(run->train.get());
    world.dispatcher.update(all);
}

} // namespace openrts::simulation
