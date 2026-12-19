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
    OrificeDef service = OrificeDef::bore(2.3 * millimetre, 0.7);           // V: УР -> air (choke 8)
    OrificeDef emergency_pipe = OrificeDef::bore(12.0 * millimetre, 0.7);   // VI: brake pipe -> air (channel 16, Ат1)
    OrificeDef emergency_chamber = OrificeDef::bore(5.0 * millimetre, 0.7); // VI: УК -> air (Ат2)

    // The relay: the equalising piston, УК over it, the brake pipe under it;
    // down it opens the supply valve (main reservoir -> brake pipe), up its
    // hollow stem leaves the exhaust valve (brake pipe -> air, Ат3).
    double piston = 0.1; // m
    double piston_static_friction = 20.0;  // N
    double piston_sliding_friction = 15.0; // N
    double piston_damping = 300.0;         // N·s/m
    double piston_spring = 2000.0;         // N/m, centring
    double supply_port = 10.1 * millimetre; // ≈80 mm²
    double supply_seat = 12.0 * millimetre;
    double supply_cd = 0.9; // calibrated: the throughput of ПТО-2014
    double exhaust_port = 8.0 * millimetre;
    double exhaust_seat = 10.0 * millimetre;
    double lap_gap = 0.2 * millimetre; // either valve's
    double stroke = 3.0 * millimetre;  // either way

    // The feed valve (редуктор): a diaphragm under the УР's pressure against
    // its spring opens a poppet from the main reservoir into its chamber,
    // which II joins to УК.
    double charging = 5.0; // kgf/cm², its setting
    double feed_diaphragm = 78.0 * millimetre;
    double feed_spring = 30000.0; // N/m
    double feed_friction = 1.0;   // N
    double feed_damping = 100.0;  // N·s/m
    double feed_port = 2.0 * millimetre;
    double feed_seat = 3.0 * millimetre;
    double feed_stroke = 1.0 * millimetre;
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
    double stabiliser_stroke = 0.5 * millimetre;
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
    LinkId slow_service{}, service{}, emergency_pipe{}, emergency_chamber{};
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

} // namespace openrts::pneumatics
