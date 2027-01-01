// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/traffic.hpp>
#include <openrts/simulation/train.hpp>

// A train as the simulation runs it, without a window (docs/car-
// architecture.md, step 5: the step leaves the viewer, so that the openRTS
// server can run the same trains). The viewer's train (TrainView::Unit) is
// one of these and its drawing beside; the server's will be one without.
namespace openrts::simulation {

class Dispatcher;
class JobPool;
class SignalSystem;

enum class TrainRole : std::uint8_t { driven, ai, standing };

// A Track control traffic train's own settings (testers 2026-11-27), kept
// in placements and situations ("traffic=" line): its top speed (m/s) and
// rates (m/s^2), 0: the defaults (default_traffic_settings).
struct TrafficTuning {
    float max_speed{}, acceleration{}, deceleration{};
    // Stopping at every platform its path passes, for this long (s).
    bool stop_at_platforms = false;
    float platform_wait = 30.0f;
    // Coupling to a train standing ahead on its way: it creeps up to it,
    // couples and goes on with it (the cars its own).
    bool couple = false;
    [[nodiscard]] bool empty() const noexcept {
        return max_speed <= 0.0f && acceleration <= 0.0f && deceleration <= 0.0f && !stop_at_platforms && !couple;
    }
};

struct TrainRun {
    std::unique_ptr<Train> train;
    TrainRole role = TrainRole::standing;
    std::string name;
    bool freight = true; // no passenger cars: freight speed limits
    // The server's category in a network game (0x4607 / 0x4605); without
    // one, from the cars (`freight`).
    std::optional<TrainCategory> category;
    // Put down from Track control as cold, on or running (TrainView::spawn):
    // its DLLs' start when the player takes it; none: the Train window's.
    std::optional<int> start_state;
    // RTS's "Cast to PLAYER" (2026-11-22): a standing train whose DLLs run
    // in the host beside the driven one (as its cut-off parts' do), so it
    // stays as it was left and the player can get in. Track control puts
    // trains down so; "Static" ends it (the DLLs keep their state parked).
    bool live = false;
    [[nodiscard]] TrainCategory speed_category() const noexcept { return category.value_or(category_from_cars(freight)); }
    // TrainRole::ai: RTS's traffic (docs/traffic.md), one body on its path;
    // the scenario's speeds and rates, else default_traffic_settings.
    std::unique_ptr<TrafficDriver> traffic;
    std::optional<TrafficSettings> traffic_settings;
    TrafficTuning tuning; // Track control's own (not a scenario's)
    TrafficPlatformStops platform_stops;
    // A traffic train with no path (the server's TRAFFIC, TrafficLine): it
    // goes the way the junctions lie, not by the dispatcher's path.
    std::optional<TrafficLine> line;
    // A scenario's traffic train: removed at its path's end (not NO_REMOVE)
    // or at its remove time, and then only away from the player unless
    // FORCE_REMOVAL; WaitHere's time left (infinity: for good).
    bool scenario_traffic = false;
    bool remove_at_end = true;
    bool force_removal = false;
    std::optional<std::int32_t> remove_time;
    double wait_here = 0.0;
    float wait_left = -1.0f; // s still to wait at a waiting point
    float still = 0.0f;      // s standing still (RTS: a LOOSE train becomes STATIC after 30 s)
    // Its cars are in the DLL host (the driven train, or a part cut off from
    // it): host_train is its train there (0: the driven one).
    bool host = false;
    std::size_t host_train = SIZE_MAX;
    // Driven by another computer: moved by the network, no physics.
    bool remote = false;
    // A scenario's train: its service and number in it.
    std::optional<std::pair<std::uint32_t, std::uint32_t>> activity_id;
    // Its island's place among the others in the step's serial phases
    // (docs/net-protocol-v2.md, step 4): the lowest lasting number (WagonId)
    // of its cars, the owner's to give (the server's); what the trains
    // queued in their step (junction writes, events) is applied by it, a
    // train's own in the order it made them. 0, not given: as before step 4,
    // the junction writes by the trains' ids, the events by the runs' places.
    std::uint64_t island = 0;
};

// The world a step reads.
struct TrainWorld {
    Dispatcher& dispatcher;
    const SignalSystem* signals = nullptr;
    const SpeedLimits& limits;
    // Trains on the track not in the step (the network game's players'
    // trains on the server, moved by their clients): traffic stops behind
    // them as behind the others, and the step's trains meet them as
    // another computer's (held at them as at a wall, the force they put
    // into them told to `met`; a coupling only reported asked: their
    // owners' programs ask it).
    std::span<Train* const> others = {};
    // The order the runs' own parts step in (their traffic and physics), by
    // index into the runs; empty: as given. The result must not depend on it
    // (docs/net-protocol-v2.md, "State ownership" 4): the world-order test
    // shuffles it, and step 4's threads keep none.
    std::span<const std::size_t> order = {};
    // The worker threads the trains' physics steps on (step 4), a train a
    // job; none, or a pool of one: on the caller's thread, one after
    // another. The same world either way, to the last bit.
    JobPool* jobs = nullptr;
    // A network game whose server alone couples (protocol v2 revision 2):
    // the meetings only report the couplings (ContactResult::couple_asked),
    // `met` asks them of the server.
    bool ask_couplings = false;
};

// The step's parts, each 0.05 s after the meetings (couplings), in this
// order; the caller answers what they return (sounds, messages, couplings
// and cuts, which touch more than the trains).
// 1. STATIC consists: a standing train with nobody at its handles sleeps
//    after 30 s below 0.3 m/s, as RTS turns a LOOSE train STATIC
//    (0x424488); a meeting that moved it, or another role, wakes it.
void step_sleep(std::span<TrainRun* const> runs);
// 2. Traffic (RTS's TRAFFIC trains, docs/traffic.md): each AI train's
//    orders and its controller's step. The ones up against a train they
//    are to couple to (TrafficTuning::couple): the run and its leading end
//    (the front), to be coupled by the caller.
struct TrafficCouple {
    std::size_t run{};
    bool front = true;
};
// The waiting points passed (TrafficOrders::pass_mark) told to the
// dispatcher after every run's orders, by the trains' ids.
[[nodiscard]] std::vector<TrafficCouple> step_traffic(std::span<TrainRun* const> runs, const TrainWorld& world);
// 3. Physics: every train not another computer's steps (in `order`, else
//    as given; on `jobs`' threads when given, a train a job), its junction
//    writes and events kept in its own queue; then, on the caller's thread,
//    the writes applied (apply_junction_writes), so no train's step writes
//    the track another reads in the same step, and the events given back:
//    by the trains' islands (TrainRun::island; none given: the writes by the
//    trains' ids, the events by run), each train's own in the order it made
//    them - never in the order the trains happened to step or end in.
struct RunEvent {
    std::size_t run{};
    TrainEvent event;
};
[[nodiscard]] std::vector<RunEvent> step_physics(std::span<TrainRun* const> runs, std::span<const std::size_t> order = {},
                                                 JobPool* jobs = nullptr);

// The world of trains' step (step 5 part 5): what the viewer and the server
// both run each 0.05 s, after the DLLs' step. The owner keeps the trains
// (its runs, in its order: the earlier survives a coupling) and changes
// them itself through the hooks; `runs` gives them as they are now (asked
// again after a change). In order:
// 1. the meetings, on the positions the step starts from (resolve_contacts:
//    this program's trains first, another computer's after, then the
//    world's `others`, two of those never meeting): each told to `met`; a
//    coupling changes the runs, and the rest meet on the next step;
// 2. the sleep of STATIC consists (step_sleep);
// 3. the traffic (step_traffic): a train up against the cars it couples to
//    told to `traffic_couple`;
// 4. the physics (step_physics): each run's events, in order, to `event`;
//    the trains' junction writes applied after the last train;
// 5. a broken coupler (the first of a run this step) cut there, from the
//    last run back (`coupler_broke`: the car before the break, from 1);
// 6. the dispatcher's paths: progress and the junctions reserved ahead;
// 7. the junctions forget trains that are neither runs nor `others`
//    (TrackNetwork::keep_occupants).
struct WorldHooks {
    // A meeting: coupled (`result.survivor` took `result.absorbed`: the
    // owner merges their runs; true: the runs changed) or stopped short.
    std::function<bool(const ContactResult& result)> met;
    std::function<void(std::size_t run, bool front)> traffic_couple;
    std::function<void(std::size_t run, const TrainEvent& event)> event;
    std::function<void(std::size_t run, std::uint32_t cars_before)> coupler_broke;
};
void step_world(const std::function<std::vector<TrainRun*>()>& runs, const TrainWorld& world, const WorldHooks& hooks);

} // namespace openrts::simulation
