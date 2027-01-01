// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/driver_valve.hpp>

#include <algorithm>

namespace openrts::simulation {

ValveOutput step_valve_395(ValveState& state, const ValvePosition position, const ValveInputs& in, const float dt) {
    // Brake valve 395, as the ВЛ10к DLL (vl10k_main.cpp) works it. The pipe
    // follows the equalising reservoir; positive rates feed from the main
    // reservoir (a factor), negative ones vent, atm/s.
    constexpr float ur_charge_rate = 0.25f;    // BRAKE_UR_RATE_CHARGE
    constexpr float pipe_charge_div = 1.8f;    // BRAKE_PIPE_RATE_CHARGE
    constexpr float pipe_vent_max = 0.5f;      // BRAKE_PIPE_RATE
    constexpr float service_pipe_rate = 0.25f; // BRAKE_PIPE_APPL_RATE
    constexpr float emergency_rate = -1.2f;    // BRAKE_PIPE_EMERGENCY
    constexpr float lap_leak = -0.005f;        // PIPE_DISCHARGE_SLOW
    constexpr float slow_service_rate = 0.03f; // Va: 0.5 atm in 15-20 s
    auto& ur = state.equalising;
    const float p = in.pipe;
    const float mr = in.main_reservoir;
    float rate = 0.0f;
    switch (position) {
    case ValvePosition::charge:
        ur += ur_charge_rate * dt;
        ur = (std::min)(ur, mr);
        if (p < ur) rate = (ur - p) / pipe_charge_div;
        break;
    case ValvePosition::running:
        if (ur < in.charging_pressure) {
            ur += std::clamp((mr - ur) * 2.0f, 0.0f, ur_charge_rate) * dt;
        } else if (!in.realistic && in.cylinder > 0.0f && ur - p < 0.1f) {
            // The DLL's own overcharge while the locomotive is still braked:
            // it pushes the release through the RTS triple valve.
            ur += 0.15f * dt;
        }
        ur = (std::min)(ur, mr);
        // Stabiliser: overcharge removal (the DLL's 0.003 atm/s; the real
        // valve's 0.2 atm in 80-120 s with realistic air).
        if (ur > in.charging_pressure && (in.realistic || ur > p)) {
            ur = (std::max)(ur - (in.realistic ? stabiliser_rate() : 0.003f) * dt, in.charging_pressure);
        } else if (!in.realistic && ur > p) {
            ur -= 0.003f * dt;
        }
        if (p < ur - 0.01f) {
            rate = (ur - p) / pipe_charge_div;
        } else if (p > ur) {
            rate = (std::max)(ur - p, -pipe_vent_max);
        }
        break;
    case ValvePosition::lap:
        ur = (std::min)(ur, mr);
        if (p > ur) rate = ur - p;
        rate = rate < -pipe_vent_max ? -pipe_vent_max : (std::min)(rate, lap_leak);
        break;
    case ValvePosition::ep_service:
        ur = (std::min)(ur, mr);
        if (in.slow_service && !in.ep_on) {
            // Va: the УР goes down slowly and the pipe after it.
            ur = std::clamp(ur - slow_service_rate * dt, 0.0f, mr);
        }
        // ЭР9Т: the pipe only vents down to the УР (no leak, no feed).
        if (p > ur) rate = (std::max)(ur - p, -pipe_vent_max);
        break;
    case ValvePosition::lap_feed:
        ur = (std::min)(ur, mr);
        if (p > ur) {
            rate = ur - p;
        } else if (ur - p > 0.1f) {
            rate = 0.05f;
        }
        rate = (std::max)(rate, -pipe_vent_max);
        break;
    case ValvePosition::service:
        ur = std::clamp(ur - 0.2f * dt, 0.0f, mr);
        rate = -service_pipe_rate;
        break;
    case ValvePosition::emergency:
        ur = std::clamp(ur + emergency_rate * 1.2f * dt, 0.0f, mr);
        rate = emergency_rate;
        break;
    }
    // The УР's own leaks (the brakes' condition), where nothing makes them
    // up: III, IV, VЭ, V, VI (testers 2026-12-11).
    if (in.realistic && in.equalising_leak > 0.0f && position != ValvePosition::charge && position != ValvePosition::running)
        ur = (std::max)(ur - in.equalising_leak / 60.0f * (ur / 5.0f) * dt, 0.0f);
    ValveOutput out;
    out.pipe_rate = rate;
    out.equalising = ur;
    out.emergency = position == ValvePosition::emergency;
    out.feed = position != ValvePosition::lap;
    out.direct = position == ValvePosition::charge;
    out.handle = position == ValvePosition::ep_service && (!in.slow_service || in.ep_on) ? ValvePosition::lap_feed : position;
    // II raises the УР as I does (up to the charging pressure).
    if (out.direct) out.running = ur;
    // ЭПТ (ЭР9Т rates): EPT_APPLY_RATE 0.5, EPT_RELEASE_RATE 0.5 (II) and
    // EPT_RELEASE_RATE1 0.8 (I), at most 6 atm; none in VI on RTS's air (the
    // ЭР9Т's DLL). The realistic air's 395 applies it in VI as in V, the
    // pipe vented besides: its controller does (Крылов 1983, §25; testers
    // 2026-12-17: in VI the ЭПТ added nothing).
    const bool vi_applies = in.realistic && position == ValvePosition::emergency;
    auto& target = state.ep_target;
    switch (position) {
    case ValvePosition::charge:
        target = (std::max)(target - 0.8f * dt, 0.0f);
        break;
    case ValvePosition::running:
        target = (std::max)(target - 0.5f * dt, 0.0f);
        break;
    case ValvePosition::ep_service:
    case ValvePosition::service:
    case ValvePosition::emergency:
        if (in.ep_on && (position != ValvePosition::emergency || vi_applies)) target = (std::min)(target + 0.5f * dt, 6.0f);
        break;
    default:
        break;
    }
    // Switched off, its demand is gone: the cars' ЭВР let their РК out, and
    // switched on again in a lap they hold nothing (it used to come back).
    if (!in.ep_on) target = 0.0f;
    if (in.ep_on && (position != ValvePosition::emergency || vi_applies)) {
        out.ep_value = target;
        out.systems = 1 | 2;
        if (in.realistic) {
            switch (position) {
            case ValvePosition::charge:
            case ValvePosition::running: out.ep_command = EpCommand::release; break;
            case ValvePosition::lap:
            case ValvePosition::lap_feed: out.ep_command = EpCommand::hold; break;
            default: out.ep_command = EpCommand::apply; break;
            }
        }
    }
    return out;
}

ValveOutput step_valve(const ValveKind kind, ValveState& state, const ValvePosition position, const ValveInputs& in, const float dt) {
    ValveOutput out = step_valve_395(state, position, in, dt);
    if (kind != ValveKind::krm130) return out;
    // The КРМ-130: I puts a pulse of overcharge into the УР, II keeps the pipe
    // on it while the stabiliser takes it out (p_pulse_II, 0.45 atm in about
    // 110 s); the rest of the positions as the 395's.
    constexpr float pulse = 0.45f;       // atm over the charge after I
    constexpr float stabiliser = 0.004f; // atm/s, II takes the pulse out
    constexpr float charge_rate = 0.3f;  // atm/s, I
    constexpr float feed_div = 1.8f;
    const float top = in.charging_pressure + pulse;
    const float ceiling = in.main_reservoir > 0.0f ? (std::min)(top, in.main_reservoir) : top;
    switch (position) {
    case ValvePosition::charge:
        state.equalising = (std::max)(state.equalising, in.charging_pressure);
        state.equalising = (std::min)(state.equalising + charge_rate * dt, ceiling);
        break;
    case ValvePosition::running:
        if (state.equalising > in.charging_pressure) {
            state.equalising = (std::max)(state.equalising - stabiliser * dt, in.charging_pressure);
        }
        break;
    default:
        break;
    }
    if (position == ValvePosition::charge || position == ValvePosition::running) {
        // The pulse feeds the pipe: the train is under the overcharge while
        // the УР comes down.
        if (state.equalising > in.pipe) {
            out.pipe_rate = (state.equalising - in.pipe) / feed_div;
        } else {
            out.pipe_rate = (std::max)(state.equalising - in.pipe, -0.5f);
        }
    }
    out.equalising = state.equalising;
    return out;
}

} // namespace openrts::simulation
