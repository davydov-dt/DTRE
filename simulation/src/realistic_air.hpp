// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The "realistic air" brake model (openRTS option, never with Legacy on;
// docs/train.md "Proposal: realistic pneumatics"): the brake pipe as a flow
// between per-car volumes with its own sub-steps, a distributor per car
// (ВР 483 freight, ВР 292 passenger, ЭВР 305 with a 292 behind it), the
// driver's valve 395 feeding the pipe through its relay from the main
// reservoir, and emergency accelerators that carry the emergency wave at
// 250-300 m/s. Internal to openrts_simulation.

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <openrts/simulation/auto_mode.hpp>
#include <openrts/simulation/distributor.hpp>
#include <openrts/simulation/train.hpp>

namespace openrts::simulation::detail {

// Shared with the physical air (physical_air.hpp), whose cars that keep
// these distributors open their accelerators and the ЭПК the same way.
// A 292's emergency accelerator: it vents its car's pipe through an orifice
// of this bore, mm (95 mm²), while it is open (accelerator_time). Until
// 2026-12-09 60 1/s × the pipe's volume × its pressure, scores of times as
// much: an ЭД4М's pipe fell from 4.6 to 0.15 in a second in VI (testers:
// 5 to 1 in at most 3 s, the 395's check, and they saw it all go in one).
// The front still goes on at the wave speed (emergency_wave_speed), not by
// the venting; the check from the tail (an open end cock) goes on from
// accelerator to accelerator by the fall at each, so a narrower bore stops
// it short of the head (8 mm: none of the first four of 17 cars fired,
// tests/train_test.cpp). With emergency_bore 12, 5 to 1 at the head in VI:
// 1.6 s on an 8-car ЭД4М, 1.8 s with a ЧС7 and 12 coaches.
inline constexpr float accelerator_bore = 11.0f;   // mm
inline constexpr float accelerator_time = 3.0f;    // s an emergency accelerator vents the pipe
// The accelerator chamber (testers' note 2026-12-06 on the 242, Мартынов):
// fed from the pipe through a 0.4 mm hole, it lags a falling pipe by the
// fall's rate times accelerator_chamber_time; 0.5 atm of lag opens the
// accelerator (a steady fall of more than about 0.8 atm/s, the book's), it
// closes once the lag is under 0.1 (at most accelerator_most_time open).
// A service application's 0.1 .. 0.3 atm/s lags 0.06 .. 0.2.
inline constexpr float accelerator_chamber_time = 0.6f; // s
inline constexpr float accelerator_open_gap = 0.5f;     // atm
inline constexpr float accelerator_close_gap = 0.1f;    // atm
inline constexpr float accelerator_least_time = 0.5f;   // s open at least
// It fires only with the pipe under this, atm: an overcharge let out after
// I falls fast to the charge and no lower (a ВЛ10's sections, 8.7 to 5.1 in
// a second, went into emergency); an emergency's fall always passes it.
inline constexpr float accelerator_below = 4.5f;
inline constexpr float accelerator_most_time = 10.0f;   // s
// The ЭПК tripped (ЭПК-150, 153А): its exhaust opens the pipe at the engine
// to the atmosphere, an orifice of this bore, mm, the driver's valve feeding
// on as it stands. Sized so that II's relay at its most (relay_feed) holds
// the pipe at about 2.25 atm against it (testers 2026-12-10: 2.0-2.5 in I,
// II and IV, the ЭПК's exhaust lets it no higher; III, V, VI to nothing).
// Until then the ЭПК vented the pipe as VI does, the valve's feed cut off.
inline constexpr float epk_bore = 26.5f;          // mm

struct AirCar {
    DistributorKind type = DistributorKind::vr292;
    bool braking = false;     // an application is in progress (quick service done)
    bool emergency = false;   // the accelerator fired
    float reference{};        // 483: control chamber РК; 292: the ЗР when the application began
    float zk{};               // 483: the spool chamber's pressure, atm
    float kdr{};              // 483: the extra chamber's pressure, atm
    float last_pipe{};        // pipe at the last sub-step (rate detection)
    float wave = -1.0f;       // s until the emergency front reaches this car (< 0: not coming)
    // The emergency front that reached it last and the one coming (ids, 0
    // none): a front passes each car once. Testers 2026-12-05: a car of
    // 483s charged above 3.5 left emergency while its neighbour's
    // accelerator still vented, which sent it the same front again, and the
    // train's pipe stood at 3.5-3.7 in II, every wagon braked. Not saved: a
    // car in emergency when restored starts its own.
    std::uint32_t front{};
    std::uint32_t front_coming{};
    // Its controller asked emergency at the last sub-step (VI, the ЭПК, a
    // DLL's vent): the front starts as it opens, not again while it holds.
    bool asked{};
    // s its emergency accelerator still vents the pipe: it opens when the
    // car goes into emergency and closes after a few seconds; the car stays
    // in emergency (its distributor full on) until the pipe is charged again.
    float accelerator{};
    // A 292's (a 305's) emergency accelerator chamber (УК, atm): it follows
    // the pipe through its 0.4 mm hole (accelerator_chamber_time); a pipe
    // falling faster than it can follow opens the accelerator, which closes
    // once the two stand nearly equal (testers' note 2026-12-06, the 242).
    // Not saved: 0 follows the pipe up without opening.
    float chamber{};
    // Its accelerator fired by the pipe's fall at it (no front sent: the
    // neighbours' own accelerators carry the emergency on).
    bool local = false;
    // A 483's own discharge in emergency still to go, atm of its pipe (it
    // has no accelerator that vents for seconds); not saved: a tenth of a
    // second's.
    float discharge{};
    // ЭВР 305: its РК and the switching valve's side (DistributorState).
    float ep_chamber{};
    bool ep_side = false;
    float spool = -1.0f;  // 483: its ЗК (DistributorState::spool; < 0: from the pipe at the next step)
    bool plunger = false; // 483: DistributorState::plunger
    // A driver's valve in I (direct_rise_mpa): s it has been held there
    // (< 0: not in I) and the pipe at the engine as it went there. Not
    // saved: a second or two's.
    float direct_held = -1.0f;
    float direct_base{};
    // The 418's channels: an application's one additional discharge, and the
    // ТЦ channel that keeps its target with the cylinder let off outside.
    bool discharge_418 = false;
    float channel{};
    // I (testers 2026-12-18): the УР as it went there, the limit of the
    // pipe at the engine last step; after it in II the pipe at the engine
    // as I was left, the s since (< 0: none) and the УР then.
    float direct_ur{};
    float direct_cap{};
    float after_pipe{}, after_ur{};
    float after_held = -1.0f;
    // The 265А-1 auto mode (auto_mode.hpp): the control line its 483 fills
    // (atm; < 0: the car not under the auto mode now) and the load its
    // damper has set (< 0: none yet).
    float auto_control = -1.0f;
    float auto_load = -1.0f;
    // ORTSBrakeDistributor: the car's own distributor in Luau (null: the
    // built-in one; also after a script error, reported once).
    std::shared_ptr<ScriptDistributor> script;
    // The freight 483's auto mode (АР-265), between the distributor and the
    // real brake cylinder. Uninitialized on the other cars.
    AutoMode265 auto_mode;
};

// What the model needs to know about car i's neighbours and engines.
struct AirInputs {
    const std::vector<EngineDemands>* demands = nullptr;
    const std::vector<bool>* has_controller = nullptr;
    // Car i and i + 1 are joined by connected hoses and open cocks.
    std::vector<bool> joined;
    // TrainSettings::freight_auto_mode.
    bool auto_mode = false;
    // Train::equalising_leak, atm/min at 5 atm: the physical air's, whose
    // 395 keeps its УР itself (else the controllers take it off).
    float equalising_leak{};
};

// An engine's main reservoir, m³: the stock rules' main_reservoir_volume,
// else AirBrakesMainResVolume (litres above 100, else cubic feet as MSTS
// gives it).
[[nodiscard]] float main_reservoir_volume(const formats::EngineDefinition& engine);

// Air out of a reservoir at `pressure` (atm, gauge) through an orifice of
// `bore_mm` to the atmosphere, as an open end cock lets it out (Cd 0.7):
// m³·atm/s, the air as the volume it takes at 1 atm.
[[nodiscard]] float orifice_flow(float pressure, float bore_mm);
// Through an orifice of `bore_mm` from `upstream` to `downstream` (gauge,
// atm), as orifice_flow; none the other way.
[[nodiscard]] float orifice_between(float upstream, float downstream, float bore_mm);

class RealisticAir {
public:
    void reset(const std::vector<CarState>& cars);
    // One train step of `dt` seconds over every car's pipe, reservoirs and cylinder.
    void step(std::vector<CarState>& cars, const AirInputs& inputs, float dt);
    [[nodiscard]] const std::vector<AirCar>& state() const noexcept { return air_; }
    [[nodiscard]] std::vector<AirCar>& state() noexcept { return air_; }
    // Air set on car `car` from outside (Train::set_air: another player's
    // state over the network, a train put down): a 483 takes its РК from
    // `control`, its ЗК from the pipe at the next step, braking while its
    // cylinder holds air; every car's last pipe and УК from it, so the jump
    // fires no quick service nor accelerator (2026-12-23: the РК the model
    // had kept stayed, and a 483 with the air set 0.4 lower braked). Before
    // the first step nothing: the reset takes the cars then.
    void set_car_air(std::size_t car, const CarState& state);
    // A saved game: each car's distributor state ("a3.braking" ...).
    void save(StateWriter& out) const;
    void restore(const StateReader& in);
    // The distributors go with their cars (Train::uncouple, couple,
    // reverse_cars), each with its state: until 2026-12-07 a change of the
    // car count reset every car's on the next step, its РК to the pipe as
    // it stood then. A network coupling (another player's engine taken in)
    // came at a pipe fallen at the joint: the 483s' РК stayed low and a
    // service application of the driver's valve braked no engine (testers'
    // double traction). A state not the cars' (not stepped yet: another
    // computer's train) starts afresh from them, as a step would.
    // Cars [index, end) go to `rear` (its own cars `cars`, before the cut).
    void cut(const std::vector<CarState>& cars, std::size_t index, RealisticAir& rear);
    // `other`'s cars join ours: ahead of them or behind; `other` left empty.
    void join(const std::vector<CarState>& cars, RealisticAir& other, const std::vector<CarState>& other_cars, bool other_ahead);
    // The car order reversed (the pipe's flows turn with it).
    void reverse(const std::vector<CarState>& cars);
    // Train::take_emergency_starts.
    [[nodiscard]] std::vector<Train::EmergencyStart> take_starts() { return std::exchange(starts_, {}); }
    // Train::take_accelerators_fired.
    [[nodiscard]] std::vector<std::size_t> take_fired() { return std::exchange(fired_, {}); }

private:
    std::vector<AirCar> air_;
    // The pipe's flow between car i and i + 1, m³·atm/s towards i + 1: its
    // air has inertia, so a change goes down the pipe no faster than sound.
    std::vector<float> link_flow_;
    std::uint32_t fronts_{}; // the last emergency front's id
    std::vector<Train::EmergencyStart> starts_; // not taken yet (64 at most)
    std::vector<std::size_t> fired_;            // cars whose accelerator fired by the fall, not taken yet (256 at most)
};

} // namespace openrts::simulation::detail
