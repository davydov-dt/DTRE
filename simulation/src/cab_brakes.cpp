// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/cab_brakes.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::simulation {

CabBrakeNumbers CabBrakeNumbers::brakes_dll() {
    // The installed Brakes.dll's, as runs show them.
    CabBrakeNumbers n;
    n.charge_ur_rate = 0.18f;
    n.charge_ur_gain = 2.0f;
    // II: at most 0.25 atm/s, slower near the charge (measured on the ЭП2Д
    // after a full service: 1.67 to 3.92 at 0.25 atm/s, the charge 5 s
    // later). 0.1 had been taken from a step's return, all of it near the
    // charge; after a full service the pipe came back at 0.1 and the
    // brakes took some 40 s to let off (testers).
    n.running_ur_rate = 0.25f;
    n.running_ur_gain = 1.0f;
    n.stabiliser = stabiliser_rate(); // 0.002 at its 100 s
    n.charging_drop = 0.1f;
    n.lap_ur_rate = 0.1f;
    n.slow_service = 0.03f;
    n.service = 0.22f;
    n.emergency_ur = 0.4f;
    n.valve334_rate = 0.5f;
    n.valve334_overcharge = 0.01f;
    n.independent_steps = {1.0f, 2.0f, 3.0f, 4.0f};
    // 0.1 a step; RTS steps its DLLs about 30 times a second.
    n.independent_release = 3.0f;
    n.independent_release_needs_buffer = true;
    n.vk4_apply = 0.3f;
    n.vk4_release = 0.25f;
    n.vk4_max = 4.0f;
    n.ept_volts_release = 50.0f;
    n.ept_volts_brake = 40.0f;
    n.ept_amps_lap = 4.0f;
    n.ept_amps_brake = 5.0f;
    // The ЭД9М's golden run: 0.25 atm in 0.25 s up, 0.16 down.
    n.ep_apply = 1.0f;
    n.ep_release = 0.65f;
    n.cylinder_needle_near = 0.2f;
    n.cylinder_needle_far = 1.0f;
    n.cylinder_needle_band = 0.5f;
    // 0.5 + 0.8 k / 100 with k = RTSGetInteger(2), 0 under openRTS's host.
    n.pipe_needle_fall = 0.5f;
    n.pipe_needle_per_wagon = 0.008f;
    n.pipe_needle_fall_running = 0.2f;
    n.pipe_needle_per_wagon_running = 0.012f;
    n.pipe_needle_fall_braking = 1.0f;
    n.sensor418_rate = 0.0125f;
    n.sensor418_time = 0.5f;
    n.sensor418_cylinder = 0.3f;
    // The ДТЦ opens at 0.4-0.7 kgf/cm² in the distributor's ТЦ channel, set
    // to 0.5 (0.5 -0.1 +0.2: МПС's ЦТ-533 on testing the brake equipment,
    // the ВЛ11's signaller; РЖД's: the lamp out over 0.07 MPa; testers
    // 2026-11-20); the ДДР closes at 1.1-1.3 kgf/cm² of the additional
    // discharge.
    n.sensor418_dtc = 0.5f;
    return n;
}

CabBrakeNumbers CabBrakeNumbers::openrts() {
    // The real devices' (docs/brakes-dll-replacement.md, "The numbers"):
    // Brakes.dll's where they fall within what the books give, else the
    // books'. Крылов В. И., Крылов В. В., «Автоматические тормоза
    // подвижного состава», 1983 (pages of the book).
    CabBrakeNumbers n = brakes_dll();
    // II: the reducer's charging as before (0.1 atm/s, closing in on the
    // charge 2 x the gap).
    n.running_ur_rate = 0.1f;
    n.running_ur_gain = 2.0f;
    // ... but as the valve does it: the УР through its 1.6 mm hole from the
    // space over the equalising piston, the space, and the pipe of a short
    // train, over the charge until the УР is there (the 394's peak; testers
    // 2026-12-03, from the diagrams of the 394 and the 395-3, Крылов 1980
    // p. 77: a short train charged from empty 0.15-0.20 MPa over the
    // charge, let off after a step 0.08-0.13, after a full service
    // 0.05-0.10, back at the charge in 30-40 s; a locomotive alone up to the
    // main reservoir's). Brakes.dll has none. The reducer's opening 1.0 /
    // atm of the УР's shortfall and the hole's 20 s: with MR 8.7 and the
    // charge 5.1 a locomotive alone 2.0 atm over the charge from empty, 0.8
    // after a step of 0.5, 1.5 after a full service, 5 wagons 1.7, 0.7,
    // 1.3; the УР from empty at 5 in 31-37 s (the charge 5.2 / 5.0), the
    // testers' 30-40 s "from 0 to 5" (2026-12-05; the hole's 15 s until
    // then gave 23-28).
    n.running_peak = 1.0f;
    n.running_hole = 20.0f;
    // ... and the УР at one rate, 0 to the charge in 40 s: through the hole
    // as (space - УР) / 20 s it reached 4 in some 12 s and crept on to the
    // charge (testers 2026-12-10: a straight line, "30-40 s, usually 40",
    // the 395's diagram of its processes; after a step it is back in some
    // 4 s, after a full service some 12, the diagram's 5 and 10).
    n.running_time = 40.0f;
    // ... the УР's rate set at MR 8.7 whatever the main reservoir holds
    // (testers 2026-12-05: "the rate of filling is always the same").
    n.running_supply = 8.7f;
    // The reducer holds the УР at the pressure it is set to, within 0.005
    // MPa (§24, p. 100); Brakes.dll holds it 0.1 atm below the one named.
    n.charging_drop = 0.0f;
    // V: 0.5 to 0.4 MPa in 4-6 s (p. 102): 0.17-0.25 atm/s, Brakes.dll's
    // 0.22 within. VЭ (Va): 0.5 to 0.45 MPa in 15-20 s (p. 103), 0.03
    // within. The stabiliser: 6.0 to 5.8 in 80-120 s
    // (docs/reverse/air-brakes-real.md, 9), 0.002 within; the 334's
    // stabiliser as the 395's.
    // The 254: III 0.1-0.13 MPa, VI 0.38-0.4 MPa (§27, p. 115), 1 and 4
    // within. Its I lets the engine's own train brake off (p. 114), not
    // only with BR_BUFERKVT; its II lets the independent brake off at the
    // cylinder's own rate (full release within 13 s, p. 114).
    n.independent_release = 0.0f;
    n.independent_release_needs_buffer = false;
    // VI: the УР out at one rate, 5 to 0 in some 42 s (testers 2026-12-10:
    // 40-45 s, a straight line; Brakes.dll's 0.4 took 12.5).
    n.emergency_ur = 0.12f;
    // The gauges show the pressures as they are, as the cab gauges under
    // openRTS's air do (testers, 2026-11-17: Brakes.dll's needles lagged
    // behind the air).
    n.cylinder_needle_near = n.cylinder_needle_far = n.cylinder_needle_band = 0.0f;
    n.pipe_needle_fall = 0.0f;
    n.valve334_overcharge = n.stabiliser;
    return n;
}

std::optional<ValvePosition> valve_position_of(const int state, const bool flipped) {
    const int d = direct_state(state, 6, flipped);
    if (state < 0 || d < 0 || d > 6) return std::nullopt;
    return static_cast<ValvePosition>(d);
}

std::optional<IndependentPosition> independent_position_of(const int state, const bool flipped) {
    const int d = direct_state(state, 5, flipped);
    if (state < 0 || d < 0 || d > 5) return std::nullopt;
    return static_cast<IndependentPosition>(d);
}

void set_independent_between(CabBrakeControls& controls, const float position) {
    controls.independent = position < 0.5f ? IndependentPosition::release : IndependentPosition::running;
    controls.independent_between = position > 1.05f ? (std::min)(position, 5.0f) - 1.0f : -1.0f;
}

std::optional<Vk4Position> vk4_position_of(const int state, const bool flipped) {
    if (state < 0 || state > 2) return std::nullopt;
    return static_cast<Vk4Position>(flipped ? state : 2 - state);
}

namespace {

bool braking(const ValvePosition p) {
    return p == ValvePosition::ep_service || p == ValvePosition::service || p == ValvePosition::emergency;
}

bool lap(const ValvePosition p) { return p == ValvePosition::lap || p == ValvePosition::lap_feed; }

// A needle towards `target` at `near` atm/s within `band` of it, `far` beyond.
float needle(const float at, const float target, const float near, const float far, const float band, const float dt) {
    if (far <= 0.0f) return target;
    const float d = target - at;
    const float rate = std::abs(d) <= band ? near : far;
    return at + std::clamp(d, -rate * dt, rate * dt);
}

// II: the space over the equalising piston the reducer fills ahead of the
// УР while the УР is short of `top` (the 394's peak), not yet held to the
// main reservoir.
float reducer_space(const CabBrakeNumbers& n, const float ur, const float top, const float mr) {
    // The УР by the reducer's opening alone (running_supply: not by the
    // main reservoir).
    const float supply = n.running_supply > 0.0f ? (std::max)(n.running_supply, top) : mr;
    const float k = n.running_peak * (top - ur);
    return (std::max)(ur + (supply - ur) * k / (1.0f + k), top);
}

} // namespace

CabBrakeOutput step_cab_brakes(CabBrakeState& s, const CabBrakeControls& c, const CabBrakeAir& air, const CabBrakeNumbers& n,
                               const float dt) {
    CabBrakeOutput out;
    const float mr = air.main_reservoir;
    if (!s.started) {
        // The УР is the caller's (from where the valve it replaces stood).
        s.started = true;
        s.independent = air.independent;
        s.cylinder_needle = (std::max)(air.cylinder, air.independent);
        s.pipe_needle = air.pipe;
        s.last_pipe = air.pipe;
    }

    // The driver's valve: the УР (§10, "The driver's valve").
    auto& ur = s.valve.equalising;
    const float ur_last = ur;
    // The air of parts' 395 keeps its УР by its own channels while its
    // handle works it: the УР here is only shown.
    const bool of_parts = air.equalising >= 0.0f;
    if (of_parts) ur = air.equalising;
    const float ur_before = ur;
    const float charging = (std::max)(c.charging - n.charging_drop, 0.0f);
    bool emergency = false;
    // The space over the equalising piston where it is ahead of the УР
    // (II charging); < 0: the УР's own pressure.
    float piston_space = -1.0f;
    // The 334 (§10, "The 334") as the 395's position its lamps, the ЭПТ's
    // commands and the sounds go by: 0 VI; 1 V, or VЭ with the ЭПТ on (the
    // pipe held, no venting); 2 III; 3, 4 II (3 holding the ЭПТ); 5 I.
    std::optional<ValvePosition> valve = c.valve;
    bool hold334 = false;
    if (c.valve334) {
        const int k = *c.valve334;
        valve = k <= 0   ? ValvePosition::emergency
              : k == 1   ? (c.ep_on ? ValvePosition::ep_service : ValvePosition::service)
              : k == 2   ? ValvePosition::lap
              : k >= 5   ? ValvePosition::charge
                         : ValvePosition::running;
        hold334 = k == 3;
        if (k >= 5) {
            // I: the УР to the main reservoir as the 395's I (Brakes.dll's
            // is at 8 atm in two seconds), the pipe fed through the relay
            // valve, not straight.
            ur += (std::min)((std::max)(n.charge_ur_gain * (mr - ur), 0.0f), n.charge_ur_rate) * dt;
            ur = (std::min)(ur, mr);
        } else if (k == 1) {
            // Braking: the УР down without the ЭПТ; with it the ЭПТ alone,
            // the pipe lapped as in III (Brakes.dll's: the cylinders full,
            // the pipe down by its leaks; fed, the distributors let the
            // cylinders off under the ЭПТ).
            if (!c.ep_on) ur = (std::max)(ur - n.service * dt, 0.0f);
            else out.feed = false;
            out.braking = true;
        } else if (k == 2) {
            if (ur > air.pipe) ur = (std::max)(ur - n.lap_ur_rate * dt, air.pipe);
            out.feed = false;
        } else if (k >= 3) {
            // II, IIA: the УР up to the charging pressure; down to it fast
            // only while over the pipe, then an overcharge off slowly as a
            // stabiliser does. Taken down at 0.5 atm/s all the way, the
            // pipe fell from 5.7 to 4.5 in 3 s after I and the cars braked
            // (testers 2026-11-28: the overcharge came off too fast).
            const float top = (std::min)(charging, mr);
            if (ur < top) {
                ur = (std::min)(ur + n.valve334_rate * dt, top);
            } else if (ur > top) {
                // Fast to 0.1 over the pipe, so the relay keeps feeding it
                // (chased to the pipe itself, the УР followed it down as it
                // charged the reservoirs, and fed it nothing).
                const float fast_to = (std::max)(top, air.pipe + 0.1f);
                if (ur > fast_to) ur = (std::max)(ur - n.valve334_rate * dt, fast_to);
                else ur = (std::max)(ur - n.valve334_overcharge * dt, top);
            }
        } else {
            ur = (std::max)(ur - n.emergency_ur * dt, 0.0f);
            emergency = true;
        }
    } else if (valve) {
        switch (*valve) {
        case ValvePosition::charge:
            ur += (std::min)((std::max)(n.charge_ur_gain * (mr - ur), 0.0f), n.charge_ur_rate) * dt;
            ur = (std::min)(ur, mr);
            break;
        case ValvePosition::running: {
            // The reducer's air goes into the space over the equalising
            // piston first, and from there into the УР through its 1.6 mm
            // hole (Крылов, p. 100): the relay, and the pipe after it, go
            // by that space while the УР fills behind it, so the pipe
            // charged from empty or let off from a braking runs ahead of the
            // УР (testers 2026-12-03: the pipe's needle followed the УР's).
            // The reducer, set by the УР, opens the wider the further the
            // УР is short of its charge and feeds the space faster than the
            // hole passes the air on: the space, and the pipe of a short
            // train, over the charging pressure until the УР is there (the
            // 394's peak; Brakes.dll's pipe goes to max(УР, T) only).
            const float top = (std::min)(charging, mr);
            const bool hole = n.running_peak > 0.0f && n.running_hole > 0.0f;
            if (ur < top && hole) {
                // The space no higher than the main reservoir.
                const float space = reducer_space(n, ur, top, mr);
                const float rate = n.running_time > 0.0f ? top / n.running_time : (space - ur) / n.running_hole;
                ur = (std::min)(ur + rate * dt, top);
                piston_space = (std::max)((std::min)(space, mr), top);
            } else if (ur < top) {
                ur = (std::min)(ur + (std::min)(n.running_ur_gain * (top - ur), n.running_ur_rate) * dt, top);
                piston_space = top;
            }
            // The stabiliser takes an overcharge off; under the charge the
            // reducer makes up what it takes (with the hole the УР would
            // stand short of the charge and the space, and the pipe, over it).
            if (!hole) ur = (std::max)(ur - n.stabiliser * dt, 0.0f);
            else if (ur > top) ur = (std::max)(ur - n.stabiliser * dt, top);
            break;
        }
        case ValvePosition::lap:
            // The УР after the pipe through its 1.6 mm hole and the check
            // valve, down only (Крылов, p. 100); the pipe's leaks are not
            // made up.
            if (ur > air.pipe) ur = (std::max)(ur - n.lap_ur_rate * dt, air.pipe);
            out.feed = false;
            break;
        case ValvePosition::lap_feed:
            ur = (std::min)(ur, mr);
            break;
        case ValvePosition::ep_service:
            if (c.valve_resting) ur = (std::max)(ur - n.slow_service * dt, 0.0f);
            out.braking = true;
            break;
        case ValvePosition::service:
            if (c.valve_resting) ur = (std::max)(ur - n.service * dt, 0.0f);
            out.braking = true;
            break;
        case ValvePosition::emergency:
            ur = (std::max)(ur - n.emergency_ur * dt, 0.0f);
            emergency = true;
            break;
        }
    }
    // The УР's own leaks (the brakes' condition; testers 2026-12-11: its norm
    // at most 0.1 atm in 3 min, measured in IV), where nothing makes them
    // up: all but I and II (the 334's own as the 395's).
    if (valve && air.equalising_leak > 0.0f && *valve != ValvePosition::charge && *valve != ValvePosition::running)
        ur = (std::max)(ur - air.equalising_leak / 60.0f * (ur / 5.0f) * dt, 0.0f);
    if (c.keep_equalising) ur = ur_before;
    if (c.unfed) ur = (std::min)(ur, ur_before);
    // Kept or not fed, the reducer charges nothing: the space is the УР's.
    if (c.keep_equalising || c.unfed) piston_space = -1.0f;
    const bool connected = valve.has_value() && !c.cut_off;
    if (connected && !c.valve334 && !c.keep_equalising && !c.unfed) {
        // Passing VЭ and V it takes nothing yet.
        const bool passing = !c.valve_resting && (*valve == ValvePosition::ep_service || *valve == ValvePosition::service);
        out.valve_395 = static_cast<int>(passing ? ValvePosition::lap_feed : *valve);
        out.valve_395_charging = charging;
        if (of_parts) ur = ur_before, piston_space = -1.0f;
        out.valve_395_reservoir = ur;
    }
    out.direct = connected && *valve == ValvePosition::charge && !c.valve334;
    if (out.direct) {
        // Where II's relay would take the pipe now (the space over the
        // equalising piston as in II): I's push limit stops no lower.
        const float top = (std::min)(charging, mr);
        out.running = ur;
        if (ur < top && !c.keep_equalising && !c.unfed) {
            const bool hole = n.running_peak > 0.0f && n.running_hole > 0.0f;
            out.running = hole ? (std::max)((std::min)(reducer_space(n, ur, top, mr), mr), top) : top;
        }
    }
    out.equalising_kept = ur;
    out.equalising = connected ? (std::max)(ur, piston_space) : -1.0f;
    out.emergency = (connected && emergency) || c.emergency;
    out.epk = c.epk;

    // The ЭПТ: the handle's commands, the buttons, the КПТ, the train's
    // DLL's. With BR_MODE 1 the
    // train's DLL's requests stay this car's own: Brakes.dll passes its
    // devices' commands on to every car of the unit, not those (an ЭП2Д's
    // braking by its trailer cars: the head car asks for the ЭПТ on its own
    // car and its trailer cars, its motor cars keep their electric brake).
    // A handle without the ЭПТ's controller (a 394, or a cab whose КПТ has
    // the ЭПТ: CabBrakeControls::valve_ep) commands none of it: the ЭП2Д's
    // 394 in Va filled every cylinder by the ЭПТ (testers 2026-12-13; in RTS
    // it does not).
    // The controller is the handle's electric contacts (Крылов 1983, §25):
    // its commands go down the ЭПТ's wires whatever the cocks under the
    // valve stand at (the 367, the combined valve, the separating cock; the
    // ЭД4М's «НМ» and «ТМ»), and each car's 305 fills from its own ЗР.
    // Until 2026-12-17 a valve cut off the pipe commanded nothing: the lamps
    // lit, the cylinders released (testers).
    const bool handle_ep = c.valve_ep || c.valve334.has_value();
    // VI of a handle with the controller (the 395's, the 334's emergency, the
    // КПТ applying it) applies the ЭПТ as V does, the pipe vented besides
    // (until 2026-12-17 VI took the demand away as Brakes.dll's EPTValue -1
    // does, and the ЭПТ added nothing in VI; testers). An emergency nobody's
    // handle commands so (ЭТ, the combined valve's, a stop valve, the ЭПК,
    // the train's DLL's, a 394's VI) takes the ЭПТ's demand away: the ВР
    // brake on the pipe.
    const bool vi_applies = c.ep_on && valve.has_value() && *valve == ValvePosition::emergency && (handle_ep || c.ep_apply_controller);
    const bool ep_demand = vi_applies || (!out.emergency && !out.epk);
    if (c.ep_on) {
        bool handle_hold = false, handle_apply = false;
        if (valve && handle_ep) {
            if (lap(*valve) || hold334) handle_hold = true;
            if (braking(*valve)) handle_hold = handle_apply = true;
        }
        const auto command = [&](const bool asked, bool& hold, bool& apply) {
            hold = handle_hold || c.ep_hold_controller;
            apply = handle_apply;
            if (c.ep_apply_button || c.ep_apply_controller) hold = apply = true;
            if (asked && c.ep_hold_asked) hold = true;
            if (asked && c.ep_apply_asked) apply = true;
            if (c.ep_release_button && !handle_hold) hold = false;
        };
        bool hold = false, apply = false, own_hold = false, own_apply = false;
        command(!c.multiple_unit, hold, apply);
        command(true, own_hold, own_apply);
        // An emergency not of the handle's VI (above) takes the ЭПТ's demand
        // away (Brakes.dll's EPTValue -1).
        out.systems = 1 | 2;
        if (ep_demand) {
            // Its level, for cars on RTS's air (the realistic air's ЭВР take
            // the command and fill and let out at their own rates).
            const auto step_level = [&](float& level, const bool holding, const bool applying) {
                if (applying) level = (std::min)(level + n.ep_apply * dt, 4.3f);
                else if (!holding) level = (std::max)(level - n.ep_release * dt, 0.0f);
                return applying ? EpCommand::apply : holding ? EpCommand::hold : EpCommand::release;
            };
            out.ep_command = step_level(s.valve.ep_target, hold, apply);
            out.ep_value = s.valve.ep_target;
            if (c.multiple_unit) {
                out.ep_own_command = step_level(s.ep_own, own_hold, own_apply);
                out.ep_own_value = s.ep_own;
            } else {
                out.ep_own_command = out.ep_command;
                out.ep_own_value = out.ep_value;
            }
        }
        out.lamp_ep_on = true;
        if (valve && handle_ep) {
            const auto p = *valve;
            out.lamp_ep_hold = lap(p) || hold334 || (c.multiple_unit && braking(p));
            out.lamp_ep_brake = braking(p);
            const bool released = p == ValvePosition::charge || p == ValvePosition::running;
            out.ep_volts = released ? n.ept_volts_release : n.ept_volts_brake;
            out.ep_amps = released ? 0.0f : lap(p) ? n.ept_amps_lap : n.ept_amps_brake;
        } else if (valve) {
            // Not by the handle: as the ЭПТ is commanded (П held, Т applying;
            // with BR_MODE 1 П applying too).
            out.lamp_ep_hold = hold && (!apply || c.multiple_unit);
            out.lamp_ep_brake = apply;
            out.ep_volts = hold || apply ? n.ept_volts_brake : n.ept_volts_release;
            out.ep_amps = apply ? n.ept_amps_brake : hold ? n.ept_amps_lap : 0.0f;
        }
    } else {
        // Its power off: the ЭПТ's valves let go, the cylinders release as
        // at its release (its sound below; testers 2026-12-01: the ЭД9М's
        // brakes released without a sound, in RTS with one).
        s.valve.ep_target = (std::max)(s.valve.ep_target - n.ep_release * dt, 0.0f);
        s.ep_own = (std::max)(s.ep_own - n.ep_release * dt, 0.0f);
    }

    // The independent brake (§10, "The independent brake"): the higher of
    // the two valves; I lets it off at once, II gradually.
    const auto step_value = [&](const std::optional<IndependentPosition> p) -> float {
        if (!p || *p < IndependentPosition::step1) return -1.0f;
        const auto k = static_cast<std::size_t>(*p) - static_cast<std::size_t>(IndependentPosition::step1);
        return (std::min)(n.independent_steps[k], mr);
    };
    const auto between = [&](const float at) -> float {
        if (at <= 0.0f) return -1.0f;
        const auto k = (std::min)(static_cast<std::size_t>(at), n.independent_steps.size() - 1);
        const float low = k == 0 ? 0.0f : n.independent_steps[k - 1];
        return (std::min)(low + (n.independent_steps[k] - low) * (std::min)(at - static_cast<float>(k), 1.0f), mr);
    };
    const float stepped = (std::max)({step_value(c.independent), step_value(c.independent2), between(c.independent_between)});
    const bool at_release = c.independent == IndependentPosition::release || c.independent2 == IndependentPosition::release;
    if (stepped >= 0.0f) {
        s.independent = stepped;
    } else if (at_release) {
        s.independent = 0.0f;
    } else if (c.independent || c.independent2) {
        s.independent = n.independent_release > 0.0f ? (std::max)(s.independent - n.independent_release * dt, 0.0f) : 0.0f;
    }
    if (c.vk4) {
        switch (*c.vk4) {
        case Vk4Position::apply:
            s.independent = (std::max)(s.independent, (std::min)(s.independent + n.vk4_apply * dt, (std::min)(n.vk4_max, mr)));
            break;
        case Vk4Position::release: s.independent = (std::max)(s.independent - n.vk4_release * dt, 0.0f); break;
        case Vk4Position::hold: break;
        }
    }
    out.independent_brake = s.independent;
    out.release_train_brake = c.release_train_brake || (at_release && (!n.independent_release_needs_buffer || c.buffer_kvt));

    // The gauges.
    s.cylinder_needle = needle(s.cylinder_needle, (std::max)(air.cylinder, air.independent), n.cylinder_needle_near,
                               n.cylinder_needle_far, n.cylinder_needle_band, dt);
    // The needle has its inertia (some 0.12 s) both ways: the pipe's own
    // steps from one sub-step to the next (I, the distributors taking their
    // share, the stabiliser taking an overcharge off) jerked it (testers
    // 2026-11-26, the ВЛ80с, the ЭП1; falling after an overcharge too).
    const float inertia = (std::min)(dt / 0.12f, 1.0f);
    if (air.pipe >= s.pipe_needle || n.pipe_needle_fall <= 0.0f) {
        s.pipe_needle += (air.pipe - s.pipe_needle) * inertia;
    } else {
        // Brakes.dll's fall by the handle: III .. VI at 1 atm/s, II and
        // the rest faster the more wagons (to 100).
        const float wagons = c.wagons <= 100 ? static_cast<float>(c.wagons) : 0.0f;
        float fall = n.pipe_needle_fall + n.pipe_needle_per_wagon * wagons;
        if (valve && *valve == ValvePosition::running) fall = n.pipe_needle_fall_running + n.pipe_needle_per_wagon_running * wagons;
        else if (valve && *valve >= ValvePosition::lap) fall = n.pipe_needle_fall_braking;
        // Eased to the pipe, at Brakes.dll's rate at most (the slower).
        const float eased = s.pipe_needle + (air.pipe - s.pipe_needle) * inertia;
        s.pipe_needle = (std::max)(s.pipe_needle - fall * dt, eased);
    }
    out.gauge_cylinder = s.cylinder_needle;
    out.gauge_pipe = s.pipe_needle;
    out.gauge_main_reservoir = mr;
    out.gauge_equalising = ur;

    // The 418: by the distributor's channels where the air has them (a
    // locomotive's 483 only), else the pipe falling without the ЭПТ until
    // the engine's brake answers. Neither lights it with the ЭПТ switched on
    // (RTS's, testers 2026-12-03: a ВЛ10 with the ЭПТ, its lamp out while
    // the ЭПТ's switch is on, working again once it is off); an engine
    // without the ЭПТ has none on (CabBrakeAir::ep_fitted).
    const bool ep_on = c.ep_on && air.ep_fitted;
    if (c.sensor418 && air.distributor_known) {
        const bool dtc_closed = air.distributor_channel < n.sensor418_dtc;
        if (air.sensor418_fitted && air.distributor_discharge && dtc_closed && !ep_on) s.sensor418 = true;
        if (!air.sensor418_fitted || !dtc_closed || ep_on) s.sensor418 = false;
        s.sensor418_time = 0.0f;
    } else if (c.sensor418 && dt > 0.0f) {
        const float falling = (s.last_pipe - air.pipe) / dt;
        // In II while the УР charges the pipe comes down from its peak with
        // the space over the piston: no break unless it falls under it.
        const bool peak_falling = piston_space > ur && air.pipe > out.equalising - 0.1f;
        s.sensor418_time = !ep_on && !peak_falling && falling > n.sensor418_rate ? s.sensor418_time + dt : 0.0f;
        if (s.sensor418_time > n.sensor418_time) s.sensor418 = true;
        if ((std::max)(air.cylinder, air.independent) > n.sensor418_cylinder) s.sensor418 = false;
    } else if (!c.sensor418) {
        s.sensor418 = false;
        s.sensor418_time = 0.0f;
    }
    if (dt > 0.0f && s.last_pipe >= 0.0f) s.pipe_rise += ((air.pipe - s.last_pipe) / dt - s.pipe_rise) * std::min(1.0f, dt);
    s.last_pipe = air.pipe;
    // The ЭПТ's air at the engine: its ЭВР's chamber where it has one, else
    // its cylinder (a change of the two starts the rate anew).
    const bool by_chamber = air.ep_chamber >= 0.0f;
    const float ep_air = by_chamber ? air.ep_chamber : air.cylinder;
    if (by_chamber != s.rate_by_chamber) {
        s.rate_by_chamber = by_chamber;
        s.last_cylinder = -1.0f;
        s.cylinder_rate = 0.0f;
    }
    if (dt > 0.0f && s.last_cylinder >= 0.0f)
        s.cylinder_rate += ((ep_air - s.last_cylinder) / dt - s.cylinder_rate) * (std::min)(1.0f, dt / 0.1f);
    s.last_cylinder = ep_air;
    out.lamp_pipe = s.sensor418 || (c.sensor418 && air.distributor_known && air.other_sections_418 && !ep_on);

    // The air sounds (docs/reverse/brakes-dll.md §7): a
    // sound starts and stops with its condition, each a bit of the state
    // as Brakes.dll keeps them (its 31xx codes with BR_130MODE /
    // BR_224MODE).
    const auto sound = [&](const std::uint32_t bit, const bool on, const std::uint16_t code_on, const bool mode_31) {
        if (on == ((s.sounds & bit) != 0)) return;
        s.sounds = on ? (s.sounds | bit) : (s.sounds & ~bit);
        const auto code = static_cast<std::uint16_t>(on ? code_on : code_on + 1);
        out.sounds.push_back(static_cast<std::uint16_t>(mode_31 ? code + 3000 : code));
    };
    const auto at = [&](const ValvePosition p) { return valve && *valve == p; };
    // The independent brake: filling (120) applying with the cylinder
    // under the value, letting out (122) releasing with it over; the 4ВК's
    // by its position, then (BR_254ID1 given) the 254's by 0.05 atm either
    // way; with a 4ВК the pipe gauge's sound also stops off II (a plain 137).
    if (c.vk4) {
        sound(0x2, *c.vk4 == Vk4Position::apply && air.independent < s.independent, 120, c.sounds_224);
        sound(0x4, *c.vk4 == Vk4Position::release && air.independent > s.independent, 122, c.sounds_224);
        if (!at(ValvePosition::running) && (s.sounds & 0x800u)) {
            s.sounds &= ~0x800u;
            out.sounds.push_back(137);
        }
    }
    if (c.independent_sounds) {
        const float gap = s.independent - air.independent;
        sound(0x2, gap > 0.05f, 120, c.sounds_224);
        sound(0x4, gap < -0.05f, 122, c.sounds_224);
    }
    // The overcharge let out (136, "ликвидация"): Brakes.dll's by its pipe
    // gauge's needle 0.2 atm over the pipe, falling behind it at its rate;
    // and while II lets the pipe's overcharge out through the relay's
    // exhaust, the pipe over what the valve holds (on 0.1 atm over, off
    // under 0.02: one sound through the fall). With the needle showing the
    // pipe as it is (the books' numbers) the needle's alone came and went
    // with the pipe's own steps as it fell (testers 2026-12-03, the ВЛ80с
    // from I to II: the sound broken into pieces).
    {
        const float over = (s.sounds & 0x800u) ? 0.02f : 0.1f;
        const bool letting_out = connected && at(ValvePosition::running) && out.equalising >= 0.0f && air.pipe > out.equalising + over;
        const bool needle_over = n.pipe_needle_fall > 0.0f && out.gauge_pipe > air.pipe + 0.2f;
        sound(0x800, needle_over || letting_out, 136, c.sounds_130);
    }
    // The valve's, while it works the pipe: I and II feeding it, V venting
    // it, II with the pipe up at the charge (0.4 under the pressure named:
    // Brakes.dll's (charge × 10 − 1 − 3) / 10).
    {
        // Off too when the КПТ takes the position over (a loop running stops).
        const bool own = connected && !c.by_controller;
        sound(0x8, own && at(ValvePosition::running) && air.pipe > c.charging - 0.4f, 132, c.sounds_130);
        sound(0x10, own && at(ValvePosition::charge) && air.valve_feed > 0.05f, 124, c.sounds_130);
        // II feeding: while the pipe is being charged (rising, or still
        // short of the charge), not while it only makes up its leaks at the
        // charge (the realistic air's train leaks through the engine's
        // relay all the time: the loud feed went on with the pipe steady,
        // testers on the ЧС7 and the ВЛ80т); there the quiet 132 alone.
        const float rising = (s.sounds & 0x20u) ? 0.003f : 0.01f; // on over 0.01 atm/s, off under 0.003
        const bool charging = air.pipe < c.charging - 0.4f || s.pipe_rise > rising;
        sound(0x20, own && at(ValvePosition::running) && air.valve_feed > 0.05f && charging, 126, c.sounds_130);
        // V: the УР's discharge, as long as the УР goes down, the valve on
        // the pipe or not (testers 2026-12-10: it is the УР's sound, not the
        // pipe's; it stopped as the pipe emptied); САУТ's venting by the pipe.
        const bool ur_falling = ur < ur_last - 0.0001f;
        sound(0x40, !c.by_controller && ((at(ValvePosition::service) && ur_falling) || (own && c.saut_venting && air.pipe > 0.1f)), 128,
              c.sounds_130);
    }
    // The pipe vented at the engine (VI, ЭТ, a stop valve, the ЭПК; Brakes.dll's
    // TrainPipeRate −1.2) while there is air in it: through the ЭПК as long
    // as the valve keeps some there (testers 2026-12-10). VI's as long as
    // its УР goes out, the valve on the pipe or not (the pipe's cock shut,
    // the combined valve in double traction; testers 2026-12-10).
    const bool vi_ur = at(ValvePosition::emergency) && !c.by_controller && ur > 0.0f && ur < ur_last;
    const bool epk_vents = out.epk && !air.epk_seated;
    sound(0x80, vi_ur || ((out.emergency || epk_vents) && air.pipe > 0.1f), 130, c.sounds_130);
    // The ЭПТ: its release with air in it, its apply under 4.3 atm. In an
    // emergency without its demand openRTS's ЭПТ does nothing (Brakes.dll's
    // applies in VI once the pipe is under 0.1: its 134 then); the handle's
    // VI applies it, its 134 too. This car's own (BR_MODE 1: its train DLL's
    // requests too; each car's Brakes.dll sounds its own).
    // Both go by the air in this car's cylinder, not by the command alone
    // (testers 2026-12-21: with no air in the train, the cocks and the 367
    // shut, the ЭР9Т's ЭПТ sounded its apply and release at every move of
    // the handle; RTS's does not): the apply while the cylinder fills, the
    // release, once the ЭПТ lets go of a level it had, while it empties. A
    // train with its ЗР empty, or nothing coming through to the cylinder,
    // is silent; with air the sounds come as before, the release lasting
    // until the cylinder is let out (the realistic air's 305 lets it out
    // slower than the level falls). Its power off stops the apply too.
    // Where the engine has an ЭВР (the realistic air) they go by its
    // working chamber, not the cylinder: the engine's cylinder let off by
    // the ОТ button or the 254's I under the ЭПТ silenced them while the
    // train went on braking (testers 2026-12-23, the ЭП2К).
    {
        const float level = c.multiple_unit ? s.ep_own : s.valve.ep_target;
        const bool applying = c.ep_on && out.ep_own_command == EpCommand::apply;
        const bool holding = c.ep_on && (applying || out.ep_own_command == EpCommand::hold);
        // On over 0.05 atm/s, off under 0.02 (the realistic air's 305: some
        // 1 atm/s filling, its release slowing towards the end).
        const bool filling = s.cylinder_rate > ((s.sounds & 0x100u) ? 0.02f : 0.05f);
        const bool emptying = ep_air > 0.05f && s.cylinder_rate < ((s.sounds & 0x400u) ? -0.02f : -0.05f);
        const bool releasing = ep_demand && !holding && emptying;
        sound(0x400, releasing && ((s.sounds & 0x400u) != 0 || level > 0.05f), 122, c.sounds_130);
        sound(0x100, ep_demand && applying && level < 4.3f && filling, 134, c.sounds_130);
    }
    return out;
}

} // namespace openrts::simulation
