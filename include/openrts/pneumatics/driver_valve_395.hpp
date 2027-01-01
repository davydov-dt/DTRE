// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The driver's brake valve No. 394/395 built of the network's parts
// (docs/pneumatics.md, "Assemblies"): the equalising reservoir and the
// chamber over the equalising piston joined by hole Г, the relay (the
// equalising piston and its double valve), the feed valve, the stabiliser
// and the handle's channels. Every number's origin (passport, textbook,
// norm, tester's estimate, calibration) is in docs/pneumatics.md's table for
// the 395; the defaults below are those values.

#include <cstdint>

#include <openrts/pneumatics/network.hpp>
#include <openrts/pneumatics/units.hpp>

namespace openrts::pneumatics {

// The handle's positions, I to VI.
enum class Handle395 : std::uint32_t {
    release = 0,  // I: release and charging
    running,      // II: running
    lap,          // III: lap without feed
    lap_feed,     // IV: lap with feed
    slow_service, // VA: slow service
    service,      // V: service
    emergency,    // VI: emergency
    count
};

struct DriverValve395Def {
    // Volumes.
    double reservoir = 20.0 * litre; // the equalising reservoir (УР)
    // Its air's heat: the УР cools as it is let down and warms back on lap.
    Thermal reservoir_heat{.isothermal = false, .wall = standard_temperature, .conductance = 3.0};
    double chamber = 0.5 * litre; // over the equalising piston (УК)

    // The handle's channels.
    OrificeDef hole_g = OrificeDef::bore(1.6 * millimetre, 0.7);            // УК <-> УР, always
    OrificeDef release_pipe = OrificeDef::bore(16.0 * millimetre, 0.7);     // I: main reservoir -> brake pipe
    OrificeDef release_chamber = OrificeDef::bore(5.0 * millimetre, 0.7);   // I: main reservoir -> УК (hole 2)
    OrificeDef running_chamber = OrificeDef::bore(3.0 * millimetre, 0.7);   // II: the feed valve -> УК
    OrificeDef running_stabiliser = OrificeDef::bore(2.0 * millimetre, 0.7); // II: УК -> the stabiliser
    OrificeDef lap_chamber = OrificeDef::bore(4.0 * millimetre, 0.7);       // III: УК -> the check valve (hole 9)
    OrificeDef lap_check = OrificeDef::bore(3.0 * millimetre, 0.7);         // III: the check valve -> brake pipe (channel К)
    double lap_cracking = 0.005 * technical_atmosphere;
    double lap_band = 500.0;
    OrificeDef slow_service = OrificeDef::bore(0.75 * millimetre, 0.85);    // VA: УР -> air (hole 22, countersunk to 1.5 mm)
    OrificeDef service = OrificeDef::bore(2.3 * millimetre, 0.75);          // V: УР -> air (choke 8)
    OrificeDef emergency_pipe = OrificeDef::bore(12.0 * millimetre, 0.7);   // VI: brake pipe -> air (channel 16, Ат1)
    OrificeDef emergency_chamber = OrificeDef::bore(5.0 * millimetre, 0.7); // VI: УК -> air (Ат2)
    OrificeDef emergency_reservoir = OrificeDef::bore(2.4 * millimetre, 0.7); // VI: УР -> air (УР3, УР4, hole 9, channel 16)

    // The relay: the equalising piston, УК over it, the brake pipe under it.
    // Its stem stands on the hollow supply valve and closes its bore. Down,
    // it lifts that valve off its seat (main reservoir -> brake pipe)
    // against the valve's spring and the main reservoir's air under it; up,
    // the stem leaves the bore (brake pipe -> air, Ат3), held on it by the
    // brake pipe's air until then. Nothing else centres it: between the two
    // forces it stands, the valve's insensitivity (0.15-0.2 kgf/cm² by the
    // norms).
    double piston = 99.85 * millimetre;
    double piston_static_friction = 10.0;  // N; above the sliding one the piston sticks and jerks
    double piston_sliding_friction = 10.0; // N
    double piston_damping = 300.0;         // N·s/m
    double supply_spring = 111.8;          // N, the supply valve's spring on its seat
    double supply_spring_rate = 5320.0;    // N/m
    double supply_seat = 18.0 * millimetre; // a chamfer of 45°
    double supply_tail = 13.0 * millimetre; // the valve's stem in its cuff: the main reservoir's air does not press there
    double supply_port = 10.1 * millimetre; // ≈80 mm²
    double supply_cd = 0.62; // a sharp-edged opening's
    double supply_stroke = 2.5 * millimetre; // the piston down from the middle
    double exhaust_port = 9.0 * millimetre;  // the hollow valve's bore
    double exhaust_seat = 9.0 * millimetre;
    double exhaust_stroke = 5.3 * millimetre; // the piston up from the middle

    // The feed valve (редуктор): a diaphragm under the УР's pressure against
    // its spring opens a poppet from the main reservoir into its chamber,
    // which II joins to УК.
    double charging = 5.0; // kgf/cm², its setting
    double feed_diaphragm = 78.0 * millimetre;
    double feed_spring = 30000.0; // N/m
    double feed_friction = 1.0;   // N
    double feed_damping = 100.0;  // N·s/m
    double feed_port = 2.2 * millimetre;
    double feed_seat = 3.3 * millimetre;
    double feed_stroke = 0.8 * millimetre;
    double feed_volume = 0.1 * litre;

    // The stabiliser: a diaphragm holds its chamber C1 at its setting
    // against air bleeding through C2, so УК loses air at a constant rate in
    // II (the overcharge goes at a rate independent of its size).
    double stabiliser = 0.9; // kgf/cm² in C1
    double stabiliser_diaphragm = 55.0 * millimetre;
    double stabiliser_spring = 20000.0; // N/m
    double stabiliser_damping = 100.0;  // N·s/m
    double stabiliser_port = 1.0 * millimetre;
    double stabiliser_seat = 1.5 * millimetre;
    double stabiliser_stroke = 0.8 * millimetre;
    OrificeDef stabiliser_hole = OrificeDef::bore(0.45 * millimetre, 0.7); // C2
    double stabiliser_volume = 0.05 * litre;
};

// What the valve put in the network.
struct DriverValve395 {
    NodeId reservoir{};   // УР
    NodeId chamber{};     // УК
    NodeId feed{};        // the feed valve's chamber
    NodeId stabiliser{};  // the stabiliser's inlet (joined to УК in II)
    NodeId bleed{};       // the stabiliser's C1
    NodeId lap{};         // between hole 9 and the check valve
    PistonId relay{};     // the equalising piston
    PistonId feed_valve{};
    PistonId stabiliser_valve{};
    SelectorId handle{};
    // Its holes, channels and valves (an inspector's names: inspect.cpp).
    LinkId hole_g{}, release_pipe{}, release_chamber{}, running_chamber{}, running_stabiliser{}, lap_chamber{}, lap_check{};
    LinkId slow_service{}, service{}, emergency_pipe{}, emergency_chamber{}, emergency_reservoir{};
    LinkId supply{}, exhaust{}, feed_port{}, stabiliser_port{}, stabiliser_hole{};
};

// Builds the valve between the main reservoir, the brake pipe (its head
// cell or a volume) and the air; the УР and УК start at `reservoir`
// (absolute Pa), the handle in `position`.
DriverValve395 add_driver_valve_395(Network& net, NodeId main, NodeId pipe, NodeId air, const DriverValve395Def& def, double reservoir,
                                    Handle395 position = Handle395::running);

inline void set_handle(Network& net, const DriverValve395& valve, const Handle395 position) {
    net.set_position(valve.handle, static_cast<std::uint32_t>(position));
}
// Its two screws turned: the feed valve to another charging pressure
// (kgf/cm²), the stabiliser to another pressure in C1 (kgf/cm²). The owner
// sets them again after set_state.
void set_charging(Network& net, const DriverValve395& valve, const DriverValve395Def& def, double charging);
void set_stabiliser(Network& net, const DriverValve395& valve, const DriverValve395Def& def, double setting);
// C1's pressure (kgf/cm²) that takes an overcharge off `pace` times as fast
// as `def`'s own: C2 passes that much more.
[[nodiscard]] double stabiliser_setting(const DriverValve395Def& def, double pace);

// The locomotive's way for the air to the driver's valve and from it: the
// blocking device 367 (or the double traction and combined cocks) and the
// pipes of 1" and 1 1/4" ([К] pp. 117-118, figs. 19, 21, 25). The device's
// channel is so narrow that the recorder's tape shows no overcharge of the
// brake pipe in I ([К] p. 118). The valve passes what this way lets by: the
// rules' times of 1000 l from 6.0 to 5.0 with the end cock open, 9-12 s in I
// and 16-20 s in II, are the valve's and the way's together. Either side one
// orifice, the pipe's air between it and the valve.
struct ValveWayDef {
    OrificeDef inlet = OrificeDef::bore(11.8 * millimetre, 0.7);  // the main reservoirs' side, the signaller's valve 16 on it too
    OrificeDef outlet = OrificeDef::bore(17.5 * millimetre, 0.7); // the brake pipe's side: a 5 mm leak lowers the pipe by 0.15 at most
    double inlet_volume = 2.0 * litre, outlet_volume = 2.0 * litre;
};
struct ValveWay {
    NodeId main{}, pipe{}; // at the valve
    LinkId inlet{}, outlet{};
};
// Between the main reservoir and the brake pipe's tee, both at the
// pressures they stand at; the valve goes between `main` and `pipe`.
ValveWay add_valve_way(Network& net, NodeId main, NodeId pipe, const ValveWayDef& def);

} // namespace openrts::pneumatics
