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

namespace {

// The runs' indices in the order to step them: `order` when it names each
// run once, else as given.
std::vector<std::size_t> step_order(const std::size_t count, const std::span<const std::size_t> order) {
    std::vector<std::size_t> out;
    if (order.size() == count) {
        std::vector<std::uint8_t> seen(count, 0);
        bool valid = true;
        for (const auto r : order) {
            if (r >= count || seen[r]) {
                valid = false;
                break;
            }
            seen[r] = 1;
        }
        if (valid) return {order.begin(), order.end()};
    }
    out.resize(count);
    for (std::size_t r = 0; r < count; ++r) out[r] = r;
    return out;
}

} // namespace

std::vector<TrafficCouple> step_traffic(const std::span<TrainRun* const> runs, const TrainWorld& world) {
    std::vector<Train*> placed;
    for (auto* run : runs)
        if (run && run->train && run->train->placed()) placed.push_back(run->train.get());
    for (auto* other : world.others)
        if (other && other->placed() && std::find(placed.begin(), placed.end(), other) == placed.end()) placed.push_back(other);
    std::vector<TrafficCouple> couplings;
    std::vector<std::uint64_t> passed; // the trains whose waiting point is passed
    for (const auto r : step_order(runs.size(), world.order)) {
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
        if (orders.pass_mark) passed.push_back(run.train->id());
        run.traffic->step(train_step, *run.train, orders);
    }
    // The dispatcher's part: after every run's orders, by the trains' ids.
    std::sort(passed.begin(), passed.end());
    for (const auto id : passed) world.dispatcher.pass_mark(id);
    // The couplings by run, whatever order the runs stepped in.
    std::stable_sort(couplings.begin(), couplings.end(), [](const TrafficCouple& a, const TrafficCouple& b) { return a.run < b.run; });
    return couplings;
}

std::vector<RunEvent> step_physics(const std::span<TrainRun* const> runs, const std::span<const std::size_t> order) {
    std::vector<RunEvent> events;
    // Each train's junction writes, kept by the network they are for.
    std::vector<std::pair<TrackNetwork*, std::vector<JunctionWrite>>> writes;
    std::vector<TrackNetwork*> networks;
    for (auto* run : runs) {
        auto* network = run && run->train && !run->remote ? run->train->network() : nullptr;
        if (network && std::find(networks.begin(), networks.end(), network) == networks.end()) networks.push_back(network);
    }
    for (auto* network : networks) network->set_trains_stepping(true);
    for (const auto r : step_order(runs.size(), order)) {
        if (!runs[r] || !runs[r]->train || runs[r]->remote) continue;
        auto& train = *runs[r]->train;
        train.set_defer_junction_writes(true);
        train.step();
        train.set_defer_junction_writes(false);
        if (auto queued = train.take_junction_writes(); !queued.empty() && train.network()) {
            auto it = std::find_if(writes.begin(), writes.end(), [&](const auto& w) { return w.first == train.network(); });
            if (it == writes.end()) it = writes.insert(writes.end(), {train.network(), {}});
            it->second.insert(it->second.end(), queued.begin(), queued.end());
        }
        for (auto& event : train.take_events()) events.push_back({r, event});
    }
    for (auto* network : networks) network->set_trains_stepping(false);
    // The track's phase: every train's writes, in an order of their own.
    for (auto& [network, list] : writes) apply_junction_writes(*network, std::move(list));
    std::stable_sort(events.begin(), events.end(), [](const RunEvent& a, const RunEvent& b) { return a.run < b.run; });
    return events;
}

namespace {

// The junctions' occupants that are no longer trains on the track dropped
// (TrackNetwork::keep_occupants): the world's trains and the others.
void keep_occupants(const std::vector<TrainRun*>& runs, const std::span<Train* const> others) {
    std::vector<std::uint64_t> on_track;
    std::vector<TrackNetwork*> networks;
    const auto add = [&](const Train* train) {
        if (!train) return;
        on_track.push_back(train->id());
        if (auto* network = train->network(); network && std::find(networks.begin(), networks.end(), network) == networks.end())
            networks.push_back(network);
    };
    for (const auto* run : runs)
        if (run) add(run->train.get());
    for (const auto* train : others) add(train);
    std::sort(on_track.begin(), on_track.end());
    for (auto* network : networks) network->keep_occupants(on_track);
}

} // namespace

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
        // The trains outside the step (players' on the server): met as
        // another computer's, their couplings asked by their owners.
        for (auto* other : world.others) {
            if (!other || !other->placed() || std::find(trains.begin(), trains.end(), other) != trains.end()) continue;
            trains.push_back(other);
            remote.push_back(2);
        }
        for (const auto& result : resolve_contacts(trains, remote, world.ask_couplings)) {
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
    for (const auto& happened : step_physics(runs(), world.order)) {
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
    // 7. The junctions forget trains that are no longer on the track.
    keep_occupants(runs(), world.others);
}

} // namespace openrts::simulation
