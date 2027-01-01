// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/distributor.hpp>

#include <openrts/script/luau.hpp>

#include "realistic_air.hpp"

#include <algorithm>
#include <cmath>

#include <lua.h>

namespace openrts::simulation {
namespace {

// Distributor values (docs/train.md, the research table).
constexpr float s483 = 0.3f / 60.0f;       // stability, atm/s
// 292: a fall from 0.5 to 0.45 MPa in 75 s or slower takes the ЗК and the
// ЗР back into the pipe without braking (Крылов §31): 0.4 atm/min (0.5 by
// ЧИПС until 2026-11-17).
constexpr float s292 = 0.4f / 60.0f;
constexpr float apply_483 = 0.15f;         // РК − pipe that starts an application
constexpr float apply_292 = 0.10f;
// The 292's spool: it takes up a 0.015 gap against its springs and sticks in
// a 0.03 band, so a pipe movement under the band does not move it; with the
// 0.05 lap that makes the 0.095 the application threshold is drawn from.
constexpr float spool_band = 0.03f;
constexpr float quick_service = 0.12f;     // atm the 483's quick service takes locally
// The 292's КДР: a 1 l chamber the pipe empties into as the application
// starts, "дополнительная разрядка магистрали в эту камеру на величину
// 0,02-0,025 МПа" (Крылов §31): a car's pipe (19 l) drops by its share,
// 0.25 at 5 atm. 0.06 atm until 2026-11-17.
constexpr float kdr_292 = 0.001f;          // m³
constexpr float release_292 = 0.12f;       // a rise this far above the ЗР releases fully

// The 483's flat release (2026-12-13; Крылов §32, pp. 139-141, 153-156,
// table 9). Its chambers: the РК 6 l in the two-chamber reservoir 295-001,
// the ЗК 5.5 l (4.5 l there, 0.9 l in the main part 270-023). The main
// part's piston has the РК on one side and the ЗК on the other: braked
// while the ЗК stands below the РК, back (released, the ЗК and the РК
// opened to each other by hole 44) once the ЗК has come up to within
// main_piston_back of it. The magistral part's diaphragm has the pipe on
// one side and the ЗК on the other: a rise of the pipe over the ЗК moves
// its plunger, which lets the РК's air into the ЗК (hole 21, the cavity K,
// 15, 14) and, moved further, the pipe's air into the ЗК and the РК's
// into the pipe (holes 27, 11, 12, 13); with the ЗК caught up it goes
// back (the lap's stability). So the release waits for the ЗК to meet the
// РК: at the head, the pipe rising fast, the ЗК fills from the pipe while
// the РК stays high; at the tail, the pipe rising slowly, the РК empties
// into the ЗК and the pipe. A rise held releases fully at 40-48 % of the
// reduction before it (Крылов: about 40 %; table 9: 0.015-0.03 MPa by the
// step). Until 2026-12-13 a fixed rise of 0.25 over the pipe's lowest
// released (or the pipe within 0.06 of the РК), and the РК charged
// without the pipe's air: a 100-car train's tail released after a step
// and I at 12.5 s (the РЖД's 17-20 s) and after full service in II in
// 42 s (Крылов: 60 s).
constexpr float rk_volume_483 = 0.006f;    // m³
constexpr float zk_volume_483 = 0.0055f;   // m³
constexpr float plunger_moves = 0.15f;     // pipe − ЗК: the plunger moves (0.01-0.025 MPa, Крылов p. 155)
constexpr float plunger_open = 0.30f;      // pipe − ЗК: the holes 27 fully open (table 9's 0.03 MPa)
constexpr float plunger_back = 0.05f;      // pipe − ЗК: the plunger back, the ЗК caught up
constexpr float main_piston_back = 0.20f;  // РК − ЗК: the main piston back (fitted to the 40 %)

// A hole's conductance, m³·atm/s per atm: an orifice's flow at 0.5 atm
// across it, 5.5 over 5.0, taken in proportion to the difference.
float conductance(const float bore) { return detail::orifice_between(5.5f, 5.0f, bore) / 0.5f; }
const float rk_to_zk = conductance(0.6f);         // hole 21 (0.6 mm)
const float holes_27 = 2.0f * conductance(1.0f);  // two 1 mm holes 27
constexpr float hole_40_bore = 0.65f;             // released: the ЗК with the pipe (0.65 mm)
const float hole_40 = conductance(hole_40_bore);
constexpr float rk_bore = 0.5f;                   // the РК charging from the ЗК, mm (Крылов p. 153)
constexpr float hole_21_bore = 0.6f;              // its second path in flat mode, mm
constexpr float rk_second_from = 2.75f;           // atm in the РК: the second path opens (0.2-0.35 MPa)
// s, ЗР charging time constants, from the pipe held at 5.0: a 483's 78 l
// to 4.8 in about 4.5 min (through 1.3 mm and its check valve, Асадченко,
// Крылов §32); a 292's to 4.8 in 130-180 s (Крылов §31). 45 and 35 until
// 2026-11-17 (145 s and 113 s).
constexpr float tau_zr483 = 84.0f;
constexpr float tau_zr292 = 48.0f;
constexpr float step_483 = 0.03f;          // mountain: a pipe rise below this releases nothing

// The 292's rates by its plug, atm/s (the research table: release К 9–12 s,
// Д/УВ 19–24 s; emergency to 3.5 К 6–9 s, Д/УВ 12–16 s). Service fill is
// slowed as the emergency one (PROBABLE).
struct PlugRates {
    float fill, release, emergency;
};
PlugRates plug_rates(const DistributorPlug plug) {
    if (plug == DistributorPlug::short_train) return {0.5f, 0.35f, 0.5f};
    return {0.25f, 0.16f, 0.25f};
}

const char* kind_name(const DistributorKind kind) {
    switch (kind) {
    case DistributorKind::vr483: return "483";
    case DistributorKind::evr305: return "305";
    case DistributorKind::evr305_001: return "305-001";
    default: return "292";
    }
}

const char* command_name(const EpCommand command) {
    switch (command) {
    case EpCommand::apply: return "apply";
    case EpCommand::hold: return "hold";
    case EpCommand::release: return "release";
    default: return "target";
    }
}

// ЭВР 305 (Крылов §39). The application valve fills its РК (1.5 l) from the
// ЗР through a 1.8 mm seat: 3 atm in 2.5-3.5 s, a step about 1 atm a second.
// The release valve lets it out through 1.3 mm (305-000: from 3.5-4 atm to
// 0.4 in 8-10 s) or 2.0 mm (305-001: 3.5-4.5 s), whatever the cylinder:
// taken as the gauge pressure falling with a time constant (3.5 -> 0.4 in
// 9 s and 4 s), at least 0.05 atm/s so it empties. Its relay keeps the ТЦ
// at the РК, fed from the ЗР.
constexpr float ep_relay = 4.0f;         // atm/s: the relay follows the РК
constexpr float ep_chamber_volume = 0.0015f; // m³
// s: the 305's release valve as an orifice (Крылов: 305-000 1.3 mm, 305-001
// 2.0 mm). Above 0.89 atm (1.89 absolute) the flow is choked and the
// absolute pressure falls as e^(-t/τ); below, the flow goes as the root of
// the overpressure, to the air in a finite time. τ keeps the book's 3.5-4 to
// 0.4 atm in 8-10 s / 3.5-4.5 s. Until 2026-11-17 the gauge pressure fell
// as e^(-t/τ) with τ 4.15 / 1.84 s, at least 0.05 atm/s: the 305-001 took
// some 9 s from 4 to 0 (testers: "7 s, should be 4"; the book's time is to 0.4).
float ep_release_time(const DistributorKind kind) { return kind == DistributorKind::evr305_001 ? 3.34f : 7.54f; }
constexpr float ep_choked = 0.89f; // atm, gauge: the orifice's critical ratio, 1.89 absolute
float ep_release_rate(const float chamber, const float tau) {
    if (chamber >= ep_choked) return (chamber + 1.0f) / tau;
    return (ep_choked + 1.0f) / tau * std::sqrt((std::max)(chamber, 0.0f) / ep_choked);
}

// The 305's РК for a sub-step: its valves by the line's command or target.
// The РК is held to the full service's cylinder: the book has it rise to the
// charging pressure with the handle left in VЭ long, which testers dispute
// (2026-11-16); kept at the full service until a source settles it.
void step_ep_chamber(DistributorState& s, const DistributorCar& car, const float ep, const EpCommand command, const float h) {
    bool apply = false, vent = false;
    float upper = car.full_cylinder, lower = 0.0f;
    if (!car.ep) {
        vent = true; // not wired: nothing holds its РК
    } else {
        switch (command) {
        case EpCommand::apply: apply = true; break;
        case EpCommand::hold: break;
        case EpCommand::release: vent = true; break;
        default:
            // A DLL's target; none (< 0): the wire is dead and its valves let go.
            if (ep < 0.0f) {
                vent = true;
                break;
            }
            upper = lower = (std::min)(ep, car.full_cylinder);
            apply = s.ep_chamber < upper;
            vent = s.ep_chamber > lower;
            break;
        }
    }
    if (apply && s.ep_chamber < upper && s.auxiliary > s.ep_chamber) {
        const float rise = (std::min)(upper - s.ep_chamber, car.ep_fill * h * (std::min)(1.0f, (s.auxiliary - s.ep_chamber) / 0.5f));
        s.ep_chamber += rise;
        s.auxiliary = (std::max)(s.auxiliary - rise * ep_chamber_volume / car.auxiliary_volume, 0.0f);
    }
    if (vent && s.ep_chamber > lower) {
        s.ep_chamber = (std::max)(s.ep_chamber - ep_release_rate(s.ep_chamber, ep_release_time(car.kind)) * h, lower);
    }
}

} // namespace

float distributor_auxiliary_volume(const DistributorKind kind) noexcept {
    return kind == DistributorKind::vr483 ? 0.078f : 0.055f;
}

DistributorLoad effective_load(const DistributorLoad load, const float mass) noexcept {
    if (load != DistributorLoad::by_mass) return load;
    return mass > 60000.0f ? DistributorLoad::loaded : mass > 35000.0f ? DistributorLoad::medium : DistributorLoad::empty;
}

float distributor_full_cylinder(const DistributorKind kind, const DistributorLoad load) noexcept {
    if (kind != DistributorKind::vr483) return 3.8f;
    switch (load) {
    case DistributorLoad::empty: return 1.9f;
    case DistributorLoad::medium: return 3.0f;
    default: return 4.1f;
    }
}

DistributorKind distributor_kind(const formats::WagonDefinition& definition) noexcept {
    switch (definition.brakes.distributor) {
    case formats::BrakeDistributor::vr483: return DistributorKind::vr483;
    case formats::BrakeDistributor::vr292: return DistributorKind::vr292;
    case formats::BrakeDistributor::evr305: return DistributorKind::evr305;
    case formats::BrakeDistributor::evr305_001: return DistributorKind::evr305_001;
    default: break;
    }
    return inferred_distributor_kind(definition);
}

DistributorKind default_distributor_kind(const formats::WagonDefinition& definition) noexcept {
    switch (definition.brakes.default_distributor) {
    case formats::BrakeDistributor::vr483: return DistributorKind::vr483;
    case formats::BrakeDistributor::vr292: return DistributorKind::vr292;
    case formats::BrakeDistributor::evr305: return DistributorKind::evr305;
    case formats::BrakeDistributor::evr305_001: return DistributorKind::evr305_001;
    default: return inferred_distributor_kind(definition);
    }
}

bool sensor418_fitted(const formats::WagonDefinition& definition) noexcept {
    return definition.kind == formats::WagonKind::engine && distributor_kind(definition) == DistributorKind::vr483 &&
           definition.brakes.sensor418.value_or(true);
}

DistributorKind inferred_distributor_kind(const formats::WagonDefinition& definition) noexcept {
    if (definition.brakes.equipment & 4 || definition.brakes.system & 2) return DistributorKind::evr305;
    if (definition.kind == formats::WagonKind::freight) return DistributorKind::vr483;
    return DistributorKind::vr292;
}

float brake_force_pressure(const formats::WagonDefinition& definition) noexcept {
    const float pressure = definition.brakes.cylinder_pressure_for_max_force;
    if (definition.brakes.realistic_brake_force > 0.0f || distributor_kind(definition) != DistributorKind::vr483) return pressure;
    // The 483 fills the ТЦ to its load mode's full pressure: the file's force
    // stands at whichever of that and the file's own pressure is lower (its
    // MaxBrakeForce was written for the mode its mass gives).
    const auto meant = effective_load(DistributorLoad::by_mass, definition.mass);
    return (std::min)(pressure, distributor_full_cylinder(DistributorKind::vr483, meant));
}

float brake_rigging_share(const float cylinder, const float reference) noexcept {
    if (reference <= brake_touch_pressure) return 0.0f;
    return std::clamp((cylinder - brake_touch_pressure) / (reference - brake_touch_pressure), 0.0f, 1.1f);
}

void step_distributor(DistributorState& s, const DistributorCar& car, const float rate, const float ep, const float h,
                      const EpCommand command, float* cylinder_flow) {
    (void)rate;
    const float p = s.pipe;
    const float zr_volume = car.auxiliary_volume;
    const float tc_max = car.full_cylinder;
    // The auto mode's working chamber: a 483 fills it, and the caller feeds
    // its air through the auto mode instead of letting it fill the brake
    // cylinder. The flow is the net change of that chamber.
    const bool external_cylinder = cylinder_flow != nullptr && car.kind == DistributorKind::vr483;
    const float flow_h = h > 0.0f ? h : 1.0e-9f;
    float cylinder_flow_now = 0.0f;
    if (cylinder_flow) *cylinder_flow = 0.0f;
    const auto set_cylinder = [&](const float value) {
        const float next = (std::max)(value, 0.0f);
        if (external_cylinder) cylinder_flow_now += (next - s.cylinder) * car.cylinder_volume / flow_h;
        s.cylinder = next;
    };
    const auto finish_cylinder = [&] {
        if (cylinder_flow) *cylinder_flow = external_cylinder ? cylinder_flow_now : 0.0f;
    };
    const auto take_for_cylinder = [&](const float rise) {
        set_cylinder(s.cylinder + rise);
        s.auxiliary = (std::max)(s.auxiliary - rise * car.cylinder_volume / zr_volume, 0.0f);
    };
    auto rates = plug_rates(car.plug);
    rates.fill *= car.pace;
    rates.release *= car.pace;
    rates.emergency *= car.pace;
    const bool evr = is_evr305(car.kind);
    if (s.emergency) {
        if (!s.braking) s.discharge = true;
        s.braking = true;
        // The 305's РК goes by the line all the same: the 395's VI applies
        // the ЭПТ with the pipe vented (its controller, Крылов 1983 §25), the
        // wire dead lets it go. Until 2026-12-17 it stood where it was in an
        // emergency and the ЭПТ added nothing in VI (testers).
        if (evr) step_ep_chamber(s, car, ep, command, h);
        const float fill = (car.kind == DistributorKind::vr483 ? 0.45f * car.pace : rates.emergency) * h;
        const float rise = (std::min)(tc_max - s.cylinder, fill);
        if (rise > 0.0f && s.auxiliary > s.cylinder) take_for_cylinder(rise);
        s.channel = (std::min)(tc_max, s.channel + fill);
        if (evr) {
            // Its relay fills the ТЦ from the ЗР up to the РК beside the 292.
            if (s.ep_chamber > s.cylinder && s.auxiliary > s.cylinder) take_for_cylinder((std::min)(s.ep_chamber - s.cylinder, ep_relay * h));
            s.channel = (std::max)(s.channel, s.ep_chamber);
        }
        if (s.cylinder >= s.ep_chamber) s.ep_side = false;
        s.spool = (std::min)(s.spool, p);
        s.plunger = false;
        finish_cylinder();
        return;
    }
    // ЗР charging from the pipe (the air comes out of the pipe): a 483
    // through its check valve always, a 292 (a 305's too) only while
    // released (Крылов §31, §39: the ЗР of a 305 is fed while its 292 stays
    // released, so the ЭПТ is inexhaustible).
    if (p > s.auxiliary && !(s.braking && car.kind != DistributorKind::vr483)) {
        const float tau = car.kind == DistributorKind::vr483 ? tau_zr483 : tau_zr292;
        const float charge = (p - s.auxiliary) * h / tau;
        s.auxiliary += charge;
        s.pipe = (std::max)(s.pipe - charge * zr_volume / car.pipe_volume, 0.0f);
    }
    if (car.kind == DistributorKind::vr483) {
        // РК: charges from the pipe while released; follows a slow fall.
        // The ЗК released: filled from the pipe through hole 40 (< 0: not
        // known yet, from the pipe). Both charge with the pipe's air (since
        // 2026-12-13).
        if (s.spool < 0.0f) s.spool = s.pipe;
        if (!s.braking) {
            float given = 0.0f; // m³·atm the РК lets go on a fall
            if (p > s.reference) {
                // The РК from the ЗК (Крылов p. 153; testers 2026-12-23):
                // through 0.5 mm in the main part, in flat mode above
                // 0.2-0.35 MPa through hole 21 (0.6 mm) too; on the stand
                // 0.12 MPa in 65-95 s. Until 2026-12-23 from the pipe (60 s,
                // 80 in mountain mode): after I on a lone engine its pipe
                // at the main reservoir's 8.9 a few seconds charged the РК
                // 0.4-0.5 over the УР, and the fall to it in II braked.
                if (s.spool > s.reference) {
                    float flow = detail::orifice_between(s.spool, s.reference, rk_bore);
                    if (!car.mountain && s.reference > rk_second_from) flow += detail::orifice_between(s.spool, s.reference, hole_21_bore);
                    const float most = (s.spool - s.reference) / (1.0f / rk_volume_483 + 1.0f / zk_volume_483); // the two equal
                    const float moved = (std::min)(flow * h, most);
                    s.reference += moved / rk_volume_483;
                    s.spool -= moved / zk_volume_483;
                }
            } else {
                const float before = s.reference;
                s.reference = (std::max)(p, s.reference - s483 * h);
                given = (before - s.reference) * rk_volume_483;
            }
            if (s.pipe > s.spool) {
                // Through hole 40 as an orifice (the stand's 0.12 MPa in
                // 20-35 s); the softness back the other way below.
                const float most = (s.pipe - s.spool) / (1.0f / zk_volume_483 + 1.0f / car.pipe_volume);
                const float moved = (std::min)(detail::orifice_between(s.pipe, s.spool, hole_40_bore) * h, most);
                s.spool += moved / zk_volume_483;
                s.pipe = (std::max)(s.pipe - moved / car.pipe_volume, 0.0f);
            } else {
                // The softness (Крылов p. 154; testers' request 2026-12-13):
                // on a slow fall, up to 0.02 MPa in 50 s, the РК's air (by
                // the ЗК, hole 44) and the ЗК's go back into the pipe through
                // hole 40, the diaphragm not moved. Until 2026-12-13 they
                // were let go into nothing, and a long worn train's pipe in
                // III fell as fast as its leaks alone took it.
                s.spool += given / zk_volume_483;
                const float most = (s.spool - s.pipe) / (1.0f / zk_volume_483 + 1.0f / car.pipe_volume); // the two equal
                const float back = (std::min)(hole_40 * (s.spool - s.pipe) * h, most);
                s.spool -= back / zk_volume_483;
                s.pipe += back / car.pipe_volume;
                // Faster (up to 0.1 MPa a minute): the ЗК over the pipe
                // moves the diaphragm, valve 29 opens a little and lets the
                // ЗК into the КДР at the pipe's pace. Hole 40 passes
                // Крылов's 0.02 MPa in 50 s with the ЗК about 0.14 over the
                // pipe: the diaphragm moves at plunger_moves, as for a rise.
                s.spool = (std::min)(s.spool, s.pipe + plunger_moves);
            }
        }
        const float drop = s.reference - p;
        if (!s.braking && drop >= apply_483 * car.sensitivity) {
            s.braking = true;
            s.discharge = true;
            s.pipe = (std::max)(s.pipe - quick_service, 0.0f); // quick service
            s.spool = s.pipe;
        }
        if (s.braking) {
            const float target = (std::min)(tc_max, tc_max / 1.5f * drop);
            // Its channel goes to the target at the cylinder's pace (down
            // only in mountain mode's graduated release).
            if (s.channel < target) s.channel = (std::min)(target, s.channel + tc_max * 0.9f / 18.0f * car.pace * h);
            else if (car.mountain) s.channel = (std::max)(target, s.channel - tc_max / 35.0f * car.pace * h);
            const bool filling = s.cylinder < target - 0.02f && s.auxiliary > s.cylinder;
            if (filling) take_for_cylinder((std::min)(target - s.cylinder, tc_max * 0.9f / 18.0f * car.pace * h));
            // The ЗК: while the ТЦ fills, with the pipe (a rise then, the
            // quick service's dip filling back, releases nothing); in lap
            // it follows a fall of the pipe.
            s.spool = filling ? p : (std::min)(s.spool, p);
            if (filling) s.plunger = false;
            if (car.mountain) {
                // Mountain mode: graduated release; the ТЦ comes down to
                // what the pipe's shortfall below РК gives, and is released
                // once the pipe is back at РК.
                if (s.cylinder > target + tc_max / 1.5f * step_483) {
                    set_cylinder((std::max)(s.cylinder - tc_max / 35.0f * car.pace * h, target));
                }
                if (drop < step_483) s.braking = false;
            } else if (!filling) {
                // Flat mode: the plunger and the main piston (above).
                const float rise = p - s.spool;
                if (rise >= plunger_moves) s.plunger = true;
                else if (rise <= plunger_back) s.plunger = false;
                if (s.plunger) {
                    const float open = std::clamp((rise - plunger_moves) / (plunger_open - plunger_moves), 0.0f, 1.0f);
                    const float rk_zk = s.reference > s.spool ? rk_to_zk * (s.reference - s.spool) * h : 0.0f;
                    const float pipe_zk = open * holes_27 * (s.pipe - s.spool) * h;
                    // Only out of the РК: a pipe over it fills the ЗК alone
                    // (testers 2026-12-23: either way until then, and after
                    // I on a lone engine its РК took the pipe's 7.9; the
                    // drop to the УР in II braked it again).
                    const float rk_pipe = open * holes_27 * (std::max)(s.reference - s.pipe, 0.0f) * h;
                    s.spool += (rk_zk + pipe_zk) / zk_volume_483;
                    s.reference -= (rk_zk + rk_pipe) / rk_volume_483;
                    s.pipe = (std::max)(s.pipe - (pipe_zk - rk_pipe) / car.pipe_volume, 0.0f);
                }
                // Released: the ТЦ let out, the ЗК and the РК together. The
                // plunger at rest (only the pipe's fall moved the ЗК), the
                // ЗК has to be at the РК itself.
                if (s.reference - s.spool <= (s.plunger ? main_piston_back : plunger_back)) {
                    s.braking = false;
                    const float mixed = (s.reference * rk_volume_483 + s.spool * zk_volume_483) / (rk_volume_483 + zk_volume_483);
                    s.reference = s.spool = mixed;
                }
            }
        } else if (s.cylinder > 0.0f) {
            set_cylinder((std::max)(s.cylinder - tc_max / 35.0f * car.pace * h, 0.0f));
        }
        if (!s.braking && s.channel > 0.0f) s.channel = (std::max)(s.channel - tc_max / 35.0f * car.pace * h, 0.0f);
        if (s.cylinder < 1.0e-4f) set_cylinder(0.0f);
        finish_cylinder();
        return;
    }
    // ЭВР 305: its РК by the line (step_ep_chamber). The 292 behind it
    // answers the pipe all the same, and the switching valve keeps the ТЦ on
    // the higher side. Until 2026-11-16 the wire alone set it (a pipe
    // reduction with the ЭПТ on braked nothing: the ЭП2Д, testers), and the
    // ЭПТ released at 0.35 atm/s, or at the 292 plug's rate once its demand
    // was 0.
    if (evr) step_ep_chamber(s, car, ep, command, h);
    // ВР 292: the ЗР is the reference; it flows back on a slow fall.
    if (!s.braking) {
        if (p < s.auxiliary) s.auxiliary -= (std::min)(s.auxiliary - p, s292 * h);
        // Any pipe level: until 2026-11-17 not above 4.9, so a first step
        // from a charging pressure of 5.2-5.4 could brake nothing.
        if (s.auxiliary - p >= apply_292 * car.sensitivity) {
            s.braking = true;
            s.discharge = true;
            s.reference = s.auxiliary;
            s.pipe = (std::max)(s.pipe - s.pipe * kdr_292 / (car.pipe_volume + kdr_292), 0.0f); // its КДР
        }
    }
    float pneumatic = 0.0f; // the ТЦ the 292 asks for
    if (s.braking) {
        const float ratio = car.ratio > 0.5f ? car.ratio : 3.0f;
        // The spool sticks in its friction band: a pipe rise shorter than the
        // band does not let the cylinder down, so the target only follows the
        // drop past it. Up to the gap and the band, it stays at lap.
        const float target = (std::min)(tc_max, ratio * (std::max)(s.reference - p - spool_band, 0.0f));
        pneumatic = target;
        if (s.channel < pneumatic) s.channel = (std::min)(pneumatic, s.channel + rates.fill * h);
        if (s.cylinder < pneumatic && s.auxiliary > s.cylinder) {
            take_for_cylinder((std::min)(pneumatic - s.cylinder, rates.fill * h));
            if (s.cylinder > s.ep_chamber) s.ep_side = false;
        }
        // A rise above the ЗР releases fully.
        if (p >= s.auxiliary + release_292) s.braking = false;
    }
    if (!s.braking && s.channel > 0.0f) s.channel = (std::max)(s.channel - rates.release * h, 0.0f);
    if (!evr) {
        if (!s.braking && s.cylinder > 0.0f) s.cylinder = (std::max)(s.cylinder - rates.release * h, 0.0f);
        return;
    }
    // The 305's side fills its channel to its РК.
    s.channel = (std::max)(s.channel, s.ep_chamber);
    if (s.ep_chamber > 0.0f && s.ep_chamber >= s.cylinder - 1e-4f) {
        // The 305's side: its relay fills the ТЦ from the ЗР up to its РК.
        if (s.ep_chamber > s.cylinder && s.auxiliary > s.cylinder) take_for_cylinder((std::min)(s.ep_chamber - s.cylinder, ep_relay * h));
        s.ep_side = true;
    } else if (s.ep_side) {
        // Its relay lets the ТЦ out after its РК (the 305's own release
        // time), down to what the 292 holds; there the 292's side has it.
        const float floor = (std::max)(s.ep_chamber, s.braking ? pneumatic : 0.0f);
        if (s.cylinder > floor) s.cylinder = (std::max)(s.cylinder - ep_relay * h, floor);
        if (s.braking && s.cylinder <= pneumatic + 1e-4f) s.ep_side = false;
        if (s.cylinder <= 0.0f) s.ep_side = false;
    } else if (!s.braking && s.cylinder > s.ep_chamber) {
        // The 292's side: let out at its plug's rate.
        s.cylinder = (std::max)(s.cylinder - rates.release * h, s.ep_chamber);
    }
}

StandReport run_stand(const DistributorCar& car, ScriptDistributor* script) {
    // The program: (until, target pipe, rate atm/s, emergency).
    struct Phase {
        float until, target, rate;
        bool emergency;
    };
    constexpr float stabiliser = 0.15f / 60.0f;
    const Phase program[] = {
        {300.0f, 5.0f, 0.5f, false},  {360.0f, 4.5f, 0.25f, false},     {450.0f, 5.0f, 0.25f, false},
        {510.0f, 3.5f, 0.25f, false}, {570.0f, 5.6f, 0.5f, false},      {840.0f, 5.0f, stabiliser, false},
        {900.0f, 0.0f, 2.5f, true},
    };
    StandReport report;
    DistributorState state;
    constexpr float h = 1.0f / 300.0f;
    float time = 0.0f;
    float next_sample = 0.0f;
    float last_pipe = 0.0f;
    float lowest = 1e9f; // ТЦ, the least during the overcharge's removal
    std::size_t phase = 0;
    for (; phase < std::size(program); ++phase) {
        const auto& p = program[phase];
        while (time < p.until) {
            // The stand holds the pipe to its program.
            const float step = p.rate * h;
            state.pipe = state.pipe < p.target ? (std::min)(state.pipe + step, p.target) : (std::max)(state.pipe - step, p.target);
            const float rate = (state.pipe - last_pipe) / h;
            last_pipe = state.pipe;
            state.emergency = p.emergency;
            if (script) {
                if (!script->step(state, car, rate, -1.0f, h, report.error)) return report;
            } else {
                step_distributor(state, car, rate, -1.0f, h);
            }
            time += h;
            if (time >= next_sample) {
                next_sample += 1.0f;
                report.samples.push_back({time, state.pipe, state.auxiliary, state.cylinder, state.reference, state.braking});
            }
            // The figures.
            if (report.charged < 0.0f && phase == 0 && state.auxiliary >= 4.8f) report.charged = time;
            if (phase == 1) report.step_cylinder = state.cylinder;
            if (phase == 3) report.full_cylinder = state.cylinder;
            if (phase == 5) {
                lowest = (std::min)(lowest, state.cylinder);
                report.creep = (std::max)(report.creep, state.cylinder - lowest);
            }
            if (phase == 6) report.emergency_cylinder = state.cylinder;
            if (phase == 6 && report.emergency_fill < 0.0f && state.cylinder >= 0.95f * car.full_cylinder) {
                report.emergency_fill = time - program[5].until;
            }
            if (phase == 2 && report.release < 0.0f && state.cylinder < 0.4f) report.release = time - program[1].until;
        }
    }
    // The step's fill time, from the samples: 95 % of its final ТЦ.
    for (const auto& s : report.samples) {
        if (s.time > program[0].until && s.time <= program[1].until && s.cylinder >= 0.95f * report.step_cylinder) {
            report.step_fill = s.time - program[0].until;
            break;
        }
    }
    return report;
}

struct ScriptDistributor::Impl {
    script::Vm vm{script::Kind::distributor};
    int car_ref = 0;
};

ScriptDistributor::ScriptDistributor() : impl_(std::make_unique<Impl>()) {}
ScriptDistributor::~ScriptDistributor() = default;

std::unique_ptr<ScriptDistributor> ScriptDistributor::load(const std::string& source, const std::string& name, std::string& error) {
    const auto chunk = script::compile(source, name, error);
    if (!chunk) return nullptr;
    std::unique_ptr<ScriptDistributor> result(new ScriptDistributor());
    auto& vm = result->impl_->vm;
    if (!vm.run(*chunk, error)) return nullptr;
    lua_State* t = vm.thread();
    lua_getglobal(t, "step");
    const bool has_step = lua_isfunction(t, -1);
    lua_pop(t, 1);
    if (!has_step) {
        error = name + ": no function step(c, dt)";
        return nullptr;
    }
    // The car's table, kept between steps; `state` is the script's own.
    lua_createtable(t, 0, 20);
    lua_createtable(t, 0, 0);
    lua_setfield(t, -2, "state");
    result->impl_->car_ref = lua_ref(t, -1);
    lua_pop(t, 1);
    return result;
}

bool ScriptDistributor::step(DistributorState& s, const DistributorCar& car, const float rate, const float ep, const float h,
                             std::string& error, const EpCommand command) {
    auto& vm = impl_->vm;
    lua_State* t = vm.thread();
    lua_getglobal(t, "step");
    lua_getref(t, impl_->car_ref);
    const auto number = [t](const char* key, const double value) {
        lua_pushnumber(t, value);
        lua_setfield(t, -2, key);
    };
    const auto flag = [t](const char* key, const bool value) {
        lua_pushboolean(t, value ? 1 : 0);
        lua_setfield(t, -2, key);
    };
    number("pipe", s.pipe);
    number("rate", rate);
    number("zr", s.auxiliary);
    number("tc", s.cylinder);
    number("ref", s.reference);
    flag("braking", s.braking);
    flag("emergency", s.emergency);
    number("ep", ep);
    lua_pushstring(t, command_name(command));
    lua_setfield(t, -2, "ep_command");
    number("tc_max", car.full_cylinder);
    number("ratio", car.ratio);
    number("v_pipe", car.pipe_volume);
    number("v_zr", car.auxiliary_volume);
    number("v_tc", car.cylinder_volume);
    number("mass", car.mass);
    number("pace", car.pace);
    number("sensitivity", car.sensitivity);
    flag("ep_wired", car.ep);
    lua_pushstring(t, kind_name(car.kind));
    lua_setfield(t, -2, "kind");
    lua_pushstring(t, car.load == DistributorLoad::empty ? "empty" : car.load == DistributorLoad::medium ? "medium" : "loaded");
    lua_setfield(t, -2, "load");
    flag("mountain", car.mountain);
    lua_pushstring(t, car.plug == DistributorPlug::short_train ? "short" : car.plug == DistributorPlug::long_train ? "long" : "no_accelerator");
    lua_setfield(t, -2, "plug");
    lua_pushnumber(t, h);
    if (!vm.call(2, 0, error)) return false;
    // Back: what the script set (numbers only, not below 0).
    lua_getref(t, impl_->car_ref);
    const auto read = [t](const char* key, float& out) {
        lua_getfield(t, -1, key);
        if (lua_isnumber(t, -1)) {
            const double value = lua_tonumber(t, -1);
            if (std::isfinite(value)) out = static_cast<float>((std::max)(value, 0.0));
        }
        lua_pop(t, 1);
    };
    const auto read_flag = [t](const char* key, bool& out) {
        lua_getfield(t, -1, key);
        if (lua_isboolean(t, -1)) out = lua_toboolean(t, -1) != 0;
        lua_pop(t, 1);
    };
    read("pipe", s.pipe);
    read("zr", s.auxiliary);
    read("tc", s.cylinder);
    read("ref", s.reference);
    read_flag("braking", s.braking);
    read_flag("emergency", s.emergency);
    lua_pop(t, 1);
    return true;
}

} // namespace openrts::simulation
