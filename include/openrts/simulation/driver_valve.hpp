// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>

// The driver's brake valve 395 and the boundary between a valve and the air
// (docs/train.md, "The driver's valve"). A valve keeps the equalising
// reservoir (УР) and says what it asks of the pipe: the realistic air model
// holds the pipe at the УР through its relay, opens it at the engine in VI,
// and takes the ЭПТ demand; the RTS model takes the pipe rate. Whoever
// works the handle (the keyboard, a cab's control under a DLL) steps it.
namespace openrts::simulation {

// The overcharge's removal in the valve's train position (the 395's and
// 334's stabiliser): 0.2 kgf/cm² in this many seconds, 50-200 (the books'
// 80-120; testers 2026-12-02: a setting, 100 by default). 50 s still falls
// slower than the distributors' softness (the 483's 0.3, the 292's 0.4
// atm a minute), so taking the overcharge off brakes nothing.
inline float& overcharge_removal_seconds() {
    static float seconds = 100.0f;
    return seconds;
}
[[nodiscard]] inline float stabiliser_rate() {
    const float s = overcharge_removal_seconds();
    return 0.2f / (s < 50.0f ? 50.0f : s > 200.0f ? 200.0f : s);
}

// What the ЭПТ line tells the cars' ЭВР 305. A DLL (RTS's EPTvalue) gives a
// cylinder pressure, a target; a 395's controller works the ЭВР's two
// valves as the real line does (Крылов, «Автоматические тормоза подвижного
// состава», 1983, §37, §39): in VЭ and V the application and hold valves
// (the РК fills from the ЗР), in III and IV the hold valve alone (the РК
// keeps its pressure), in I and II neither (the РК lets out through the
// release valve). With the wire dead the valves let go as in I and II.
enum class EpCommand : std::uint8_t { target, apply, hold, release };

// Positions I, II, III, IV, VЭ (Va), V, VI, in that order (a cab's 395 control
// has them as its states 0..6).
enum class ValvePosition : std::uint8_t {
    charge,     // I: charge and release
    running,    // II
    lap,        // III: lap without feed
    lap_feed,   // IV: lap with feed
    ep_service, // VЭ: the ЭПТ applies; without it see ValveInputs::slow_service
    service,    // V
    emergency,  // VI
};

// What the valve keeps between steps.
struct ValveState {
    float equalising = 5.0f; // УР, atm
    float ep_target{};       // ЭПТ demand, atm
};

struct ValveInputs {
    float pipe{};           // atm at the engine
    float main_reservoir{}; // atm
    float cylinder{};       // the engine's train brake cylinder, atm
    float charging_pressure = 5.0f; // II charges the УР to this
    // The train runs the realistic air: no overcharge to push a release
    // through RTS's triple valve, and the real stabiliser.
    bool realistic = false;
    bool ep_on = false; // the ЭПТ switched on
    // VЭ without the ЭПТ: as Va, a slow service (the УР down 0.03 atm/s,
    // MaDaDev's Brakes.dll); otherwise a lap without feed (the ЭР9Т's).
    bool slow_service = false;
    // The realistic air: the УР's own leaks, atm/min at 5 atm (EngineInputs);
    // made up in I and II only.
    float equalising_leak{};
};

struct ValveOutput {
    float pipe_rate{};      // the RTS model's TrainPipeRate, atm/s (> 0 feed, < 0 vent)
    float equalising{};     // the УР the pipe is to follow
    bool emergency = false; // VI: the pipe opened at the engine
    // The realistic air: the relay may feed the pipe from the main reservoir
    // (not in III, lap without feed: the pipe's leaks are not made up).
    bool feed = true;
    // I: the main reservoir feeds the pipe straight through the 395's wide
    // channel, past the relay (the realistic air): the pipe runs ahead of
    // the УР, the faster the shorter the train.
    bool direct = false;
    // I: the УР the relay would follow in II now. The realistic air's limit
    // on I's push (the testers' table) stops no lower than where II would
    // take the pipe: I never charges it slower than II. < 0: not I.
    float running = -1.0f;
    float ep_value = -1.0f; // the ЭПТ demand, < 0 none
    // With the realistic air the valves' command (the cars' ЭВР fill, hold
    // or let out at their own rates); else target (ep_value).
    EpCommand ep_command = EpCommand::target;
    std::uint16_t systems = 1; // BrakeSystemsEngaged: 1, | 2 with the ЭПТ
    // Where the valve of the air of parts stands for it
    // (EngineDemands::valve_395): VЭ that takes nothing from the УР is IV.
    ValvePosition handle = ValvePosition::running;
};

// One step of `dt` s of a 395 as the ВЛ10к DLL works it (vl10k_main.cpp),
// the ЭПТ as the ЭР9Т's (docs/train.md, the table of positions). The full
// 395's own air (УР and its pipe chamber) is BrakeCrane395 (brake_crane_395.hpp);
// this rate-based boundary stays for the ЭПТ clock and legacy callers.
ValveOutput step_valve_395(ValveState& state, ValvePosition position, const ValveInputs& in, float dt);

// The driver's valve: 395 (the 29/394+395 rig of the VL10k DLL) or the КРМ-130
// of the later stock. The 130 is the same handle with its own manner: I puts a
// pulse of overcharge (0.45 atm) into the УР, II keeps the pipe on it while the
// stabiliser takes it out (0.45 atm in about 110 s), the rest as the 395's.
enum class ValveKind : std::uint8_t { valve_395, krm130 };

ValveOutput step_valve(ValveKind kind, ValveState& state, ValvePosition position, const ValveInputs& in, float dt);

} // namespace openrts::simulation
