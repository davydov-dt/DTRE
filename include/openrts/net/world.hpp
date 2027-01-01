// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <openrts/net/play.hpp>
#include <openrts/net/snapshot.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/simulation/train_route.hpp>

namespace openrts::simulation {
class SignalSystem;
class TrackNetwork;
class Train;
} // namespace openrts::simulation

// An RTS snapshot in openRTS terms (docs/net.md): junction positions on the
// track network, the heads' aspects as overrides, and where each train's
// front stands (RTS gives the rear end, openRTS places by the front).
namespace openrts::net {

struct WorldApplied {
    std::size_t applied{};
    std::vector<std::string> problems;
};

// Throws every junction the snapshot names. A junction index that is no
// junction node, or a branch it has not got, is a problem.
WorldApplied apply_junctions(simulation::TrackNetwork& network, const Snapshot& snapshot);

// Gives every head the snapshot names its aspect, drawing state and speed as
// an override (the server decides signals; RTS's client only shows them).
WorldApplied apply_signals(simulation::SignalSystem& signals, const Snapshot& snapshot);

// The front of car 0: from the snapshot's rear end along the track by
// front_distance(), the way the train faces. Junctions are passed as they
// stand, so apply_junctions() first.
[[nodiscard]] std::optional<simulation::TrackLocation> train_front(simulation::TrackNetwork& network,
                                                                  const SnapshotTrain& train,
                                                                  std::string* error = nullptr);

// The other way: where a train stands in RTS's terms, for its train_pos
// (docs/net.md, "Own train"): its rear end (the last car's rear, facing the
// train front), the direction 0 along the node or 1 against it, its speed
// and acceleration (car 0's), and each car's middle as metres ahead of the
// rear end. Nothing while the train is off the track.
[[nodiscard]] std::optional<TrainPos> position_of(const simulation::Train& train);

// A car's file as a consist names it: the folder under TRAINS/TRAINSET and
// the file name without its extension.
struct CarFile {
    std::string folder;
    std::string name;
    bool engine = false; // .eng
};
[[nodiscard]] CarFile car_file(const TrainCar& car);

// A car's loads (CarCargo::kept) as the network carries them (0x461C,
// car_cargo) and back;
// a load whose numbers are no numbers is left out.
[[nodiscard]] OpenrtsCarCargo car_cargo_of(std::uint32_t train, std::uint32_t car, const std::vector<simulation::CarLoad>& loads);
[[nodiscard]] std::vector<simulation::CarLoad> car_loads(const OpenrtsCarCargo& cargo);
// The same as a placement keeps them (PlacementCar::cargo): the package's
// body past the train and the car, empty for a car without loads or with its
// loaded file's own cargo alone, whole and not named (CarCargo::kept). Back:
// nullopt when there is none, or it is not openRTS's.
[[nodiscard]] Bytes placement_cargo(const std::vector<simulation::CarLoad>& loads);
[[nodiscard]] std::optional<std::vector<simulation::CarLoad>> placement_loads(ByteView cargo);

// A train's display name: its name from the console, else "<number>" from
// its assignment, else "train <id>".
[[nodiscard]] std::string train_name(const SnapshotTrain& train);

// The junctions under a train and in front of it as far as it runs in 4 s
// (5 m standing, 150 m at most): another player's switch there would move it
// (testers 2026-11-21: a switch set back behind one train's tail ran
// another train, standing on it, down the wrong track everywhere but on
// its owner's computer). `ahead` false: only those it is on.
[[nodiscard]] std::vector<std::uint32_t> junctions_under(simulation::TrackNetwork& network, const simulation::Train& train, bool ahead = true);

// Sets a junction the way the server says, whatever holds it here (an RTS
// client takes 0x460A as it comes, 0x4C3DE0). False for no such junction.
bool set_junction(simulation::TrackNetwork& network, const JunctionState& junction);

// The signal heads by TDB item, made once the signals have loaded.
class SignalHeads {
public:
    explicit SignalHeads(const simulation::SignalSystem& signals);
    // Overrides the heads of one 0x460C; false when no head has its item.
    bool apply(simulation::SignalSystem& signals, const SignalHeadState& head) const;

private:
    std::vector<std::pair<std::uint32_t, std::uint32_t>> by_item_; // item, head; sorted
};

// Metres along the track from `from` to `to`, following the junctions as
// they stand: positive when `to` is ahead of `from` (the way `from` faces),
// negative behind. Nothing beyond `limit` either way, across an end of
// track, or when `to` faces the other way.
[[nodiscard]] std::optional<double> track_distance(simulation::TrackNetwork& network, const simulation::TrackLocation& from,
                                                   const simulation::TrackLocation& to, double limit);

// Where a train another client drives stands, drawn from its positions
// (0x4603) one package interval and a margin in the past, along the track
// between them on a curve that keeps the speeds the packages give (so the
// speed does not jump at each package), as docs/reverse/multiplayer.md asks
// of openRTS ("Remote trains"); RTS extrapolates instead. Past the last
// position it keeps on at the last speed for at most one more interval.
class RemoteMotion {
public:
    // A position at `time` (seconds, any steady clock): car 0's front.
    void add(simulation::TrackNetwork& network, double time, const simulation::TrackLocation& front, float speed);
    // A position its sender timed (openrts_train_motion, 10 a second):
    // `time` the sender's clock put on ours (NetSession), so the network's
    // jitter does not move it, and no interval is measured; drawn
    // set_timed_delay() behind. Switching between timed and untimed
    // positions starts the samples anew. One older than the last (by UDP,
    // after a later one) goes to its place among them, as MTrain's buffer
    // keeps its snapshots by tick; the same time again is dropped.
    void add_timed(simulation::TrackNetwork& network, double time, const simulation::TrackLocation& front, float speed,
                   float acceleration);
    // The delay for timed positions: their interval and how late they come.
    void set_timed_delay(double delay) noexcept { timed_delay_ = delay; }
    // Timed positions come no more (the server's fast positions off): drawn
    // the RTS positions' delay behind again, the clock eased back to it.
    void untimed();
    [[nodiscard]] bool timed() const noexcept { return timed_; }
    // The train stands (0x4606): no extrapolation past the last position.
    void stand(double time);
    // Moves the drawing clock to `now` (each frame). The time drawn trails
    // `now` by delay(); when the delay changes (the interval is measured
    // anew at each package) the clock runs at most 10 % faster or slower
    // (timed positions: 2 %) until it trails by the new delay, instead of
    // jumping, which would jerk the train at each package. More than half a
    // second off: it jumps.
    void tick(double now);
    // Where car 0's front is drawn at `now`: at the ticked clock when `now`
    // is the last tick, else exactly delay() behind.
    [[nodiscard]] std::optional<simulation::TrackLocation> at(simulation::TrackNetwork& network, double now) const;
    // The speed drawn then (m/s, towards the train front).
    [[nodiscard]] float speed_at(double now) const;
    // The delay: one package interval, measured, and a margin for a package
    // that comes a little late.
    static constexpr double margin = 0.25;
    [[nodiscard]] double delay() const noexcept { return timed_ ? timed_delay_ : interval_ + margin; }
    [[nodiscard]] bool empty() const noexcept { return samples_.empty(); }
    // The positions kept (at most timed_samples; a test's check that a long
    // game does not grow them).
    [[nodiscard]] std::size_t samples() const noexcept { return samples_.size(); }
    static constexpr std::size_t timed_samples = 64;

private:
    struct Sample {
        double time{};
        simulation::TrackLocation front;
        float speed{};
        float acceleration{}; // timed positions only
        bool timed = false;   // an add_timed one (its neighbours' places give its speed)
        // Metres from the previous sample's front, when the track joins
        // them; otherwise the train is put straight there.
        std::optional<double> from_previous;
    };
    // The speed the curve has at sample `k` (timed: from its neighbours).
    [[nodiscard]] double tangent(std::size_t k) const;
    [[nodiscard]] double drawn(double now) const noexcept {
        return ticked_ && now == tick_now_ ? drawn_ : now - delay();
    }

    std::vector<Sample> samples_; // a few, oldest first
    double interval_ = 1.5;       // RTS players send every 1.5 s
    bool timed_ = false;          // add_timed's positions
    double timed_delay_ = 0.2;
    bool standing_ = false;
    bool ticked_ = false;
    double tick_now_{};           // the last tick's `now`
    double rate_ = 1.0;           // the clock's pace (timed positions)
    bool easing_ = false;         // between timed and RTS positions: eased to the new delay
    bool last_timed_ = false;     // the last sample was a timed one
    double drawn_{};              // the time drawn at it
};

} // namespace openrts::net
