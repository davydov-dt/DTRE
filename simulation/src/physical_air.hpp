// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The physical air (TrainSettings::physical_air, experimental; docs/
// pneumatics.md, "In the train"): the train's air brake built of the
// component pneumatics library, its network made of the cars and rebuilt
// when they change (cut, joined, turned, a saved game, a car's distributor
// changed, a driver's valve put on or off the pipe):
//  - every car's brake pipe in cells, its hoses and end cocks in the joints
//    (a joint's line shut while the hoses are parted or a cock closed, an
//    end cock open on a free hose venting the pipe);
//  - a freight car's ВР 483 with its ЗР and cylinder of parts (its load and
//    release modes as the car menu sets them);
//  - at each engine whose controller works the pipe, the 395 from its main
//    reservoir through the engine's own pipes, the handle where the
//    controller has it, its УР by the valve's own channels; a controller
//    that keeps the УР itself (EngineDemands::valve_395 < 0) has it set and
//    the relay after it; the ЭПК's breakaway valve beside it;
//  - every other car's distributor (an engine's, a 292, a 305, a script, the
//    auto mode) as in the realistic air (distributor.hpp), on the pipe at
//    its tee: the air it takes from the pipe or gives back goes in and out
//    of that cell, and a 292's (a 305's) accelerator vents it.
// The cars' air (CarState: pipe, ЗР, cylinder, РК, the main reservoir)
// is read back after each step; a car's own pipe, ЗР and cylinder are what
// the network starts from when it is built. Internal to openrts_simulation.

#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <openrts/simulation/air_inspection.hpp>

#include "realistic_air.hpp"

namespace openrts::simulation::detail {

class PhysicalAir {
public:
    PhysicalAir();
    ~PhysicalAir();
    PhysicalAir(PhysicalAir&&) noexcept;
    PhysicalAir& operator=(PhysicalAir&&) noexcept;

    // As RealisticAir's (realistic_air.hpp).
    void reset(const std::vector<CarState>& cars);
    void step(std::vector<CarState>& cars, const AirInputs& inputs, float dt);
    void save(StateWriter& out) const;
    void restore(const StateReader& in);
    void cut(const std::vector<CarState>& cars, std::size_t index, PhysicalAir& rear);
    void join(const std::vector<CarState>& cars, PhysicalAir& other, const std::vector<CarState>& other_cars, bool other_ahead);
    void reverse(const std::vector<CarState>& cars);
    // The distributors' remembered state from the realistic air when the
    // switch turns this on, and back to it when it turns it off (the
    // scalars: each model keeps its own scripts).
    void take_from(const std::vector<AirCar>& air);
    void give_to(std::vector<AirCar>& air) const;
    // Train::set_air put the car's air anew (the network game, a cut that
    // came empty): the network is built again from the cars, its ЗК no
    // higher than its РК now, its pistons at rest.
    void set_car_air(std::size_t car, const CarState& state);
    [[nodiscard]] std::vector<Train::EmergencyStart> take_starts() { return std::exchange(starts_, {}); }
    [[nodiscard]] std::vector<std::size_t> take_fired() { return std::exchange(fired_, {}); }
    // Cars in emergency now (Train::emergency_cars).
    [[nodiscard]] std::size_t emergency_cars() const noexcept;
    // The УР the 395 of parts at `car` keeps itself, atm (< 0: none, or its
    // controller keeps it), and its ЭПК's valve on its seat.
    [[nodiscard]] float equalising(std::size_t car) const noexcept;
    [[nodiscard]] bool epk_seated(std::size_t car) const noexcept;
    // Car `car`'s parts as they stand (Train::inspect_air); none before the
    // network is built or past the end.
    [[nodiscard]] std::optional<AirInspection> inspect(const std::vector<CarState>& cars, std::size_t car) const;
    // The network's size (nodes, the sub-steps of the last step): the bench.
    [[nodiscard]] std::size_t node_count() const noexcept;
    [[nodiscard]] std::uint32_t substeps() const noexcept;

    // What a car keeps between builds of the network.
    struct Record {
        AirCar air;                // a car whose distributor works as in the realistic air
        float spool = -1.0f;       // a 483 of parts: its ЗК, atm (< 0: from the pipe)
        float working = -1.0f;     // its РК, atm (< 0: CarState::control)
        bool posed = false;        // its pistons below are where it stood
        double pose[5]{};          // Distributor483Pose
        float accelerator{};       // s its accelerator still vents (a 292 of parts: 1 while its valve 23 is open)
        float equalising = -1.0f;  // the УР its 395 keeps itself, atm, as its controller was told it (< 0: none)
        bool epk_seated = false;
        // A 292 (a 305) of parts: its КДР, chamber 40 and the 305's РК, atm
        // (< 0: from the pipe, empty, CarState::ep_pressure), and its pistons.
        float extra = -1.0f, chamber_40 = -1.0f, ep_working = -1.0f;
        bool posed_292 = false;
        double pose_292[6]{}; // Distributor292Pose, then Evr305Pose
        // The car's own part of the network as it stood when the network
        // was last taken apart (pneumatics::Network::part_state; a cut, a
        // coupling, a car's makeup changed): every cell of its pipe, every
        // chamber and piston of its devices. The network built next gives
        // it back to a car made of the same parts, so a brake held through
        // a coupling or a cut stays as it was (the 483's quick service
        // chamber, the chamber under cuff 26 and all). Else the scalars
        // above. It lives one rebuild; a game saved meanwhile (before the
        // next step) holds it ("pa3.part", "pa3.partof"), so the loaded
        // game goes on as the unsaved one would.
        std::vector<double> part;
        std::uint32_t part_makeup{}; // what the car was built of (Built::Car::makeup)
        bool part_turned = false;    // the car turned since: its pipe end for end
    };

private:
    struct Built;
    void build(const std::vector<CarState>& cars, const AirInputs& inputs);
    // Before the built network goes: each car's part into its record.
    void keep_parts();
    void read_back(std::vector<CarState>& cars, float dt);

    std::vector<Record> records_;
    double clock_ = 0.0;           // s of steps (AirInspection::time)
    std::unique_ptr<Built> built_; // null: built at the next step
    // A saved network's whole state (Network::state): the network built at
    // the next step takes it back, so a restored game runs on as saved (and
    // a game saved again before that step holds it as it came).
    std::vector<double> pending_;
    std::vector<Train::EmergencyStart> starts_;
    std::vector<std::size_t> fired_;
};

} // namespace openrts::simulation::detail
