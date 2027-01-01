// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The freight distributor No. 483-000 built of the network's parts
// (docs/pneumatics.md, "Assemblies"): the magistral part 483-010, the main
// part 270-023 and the two-chamber reservoir 295-001 (Krylov, «Автоматические
// тормоза подвижного состава», 1983, pp. 140-157). Every number's origin
// (passport, textbook, norm, calibration) is in docs/pneumatics.md's table
// for the 483; the defaults below are those values.
//
// The magistral part: diaphragm 7 between the magistral chamber (МК, the
// brake pipe through the branch) and the spool chamber (ЗК), spring 9
// pushing it towards braking until pusher 24 meets valve 29. To the
// charging side it opens holes 27 and the plunger's holes (МК -> полость К
// -> ЗК; К -> РК through hole 21 in the flat release mode); to the braking
// side the pusher lifts valve 29 (ЗК -> КДР; ЗК holds it on its seat while
// КДР is empty), whose tail then lifts valve 30 (КДР -> hole 32 -> air),
// and the diaphragm opens the plunger's valve 10 (ЗК -> КДР) and frees cuff
// 26, which lets МК into КДР through holes 25 while КДР is well under МК:
// the pipe's extra discharge. At lap after braking valve 29 stays open
// (КДР at ЗК's pressure no longer holds it), which shuts the softness valve. The softness valve 36 joins МК and ЗК through hole 40 once ЗК
// is charged. The main part: the main piston between the working chamber
// (РК) and ЗК, the cylinder's pressure on its stem; past its gap its stem
// pushes the brake valve off its seat in the equalising piston (ЗР -> ТЦ),
// whose load mode's springs the cylinder's pressure works against.

#include <cstdint>
#include <vector>

#include <openrts/pneumatics/network.hpp>
#include <openrts/pneumatics/units.hpp>

namespace openrts::pneumatics {

// The load mode switch (порожний / средний / гружёный).
enum class LoadMode483 : std::uint32_t { empty = 0, medium, loaded };
// The release mode switch (равнинный / горный).
enum class ReleaseMode483 : std::uint32_t { flat = 0, mountain };

struct Distributor483Def {
    // Volumes.
    double magistral = 0.5 * litre; // МК with the branch pipe's air (calibration)
    double spool = 5.4 * litre;     // ЗК: 4.5 l in the reservoir, 0.9 l in the main part (pp. 140-142)
    double working = 6.0 * litre;   // РК (p. 140)
    double extra = 0.1 * litre;     // КДР, "a small volume" (p. 155; calibration)
    double cavity = 0.02 * litre;   // полость К (calibration)
    double between = 0.005 * litre; // the air between two valves in series

    // The branch from the pipe's tee to МК (3/4", the flange's channel Ø7, fig. 132).
    OrificeDef branch = OrificeDef::bore(7.0 * millimetre, 0.8);

    // The magistral part 483-010: diaphragm 7, ЗК pushing it to braking (+x), МК back.
    double diaphragm_area = 2.0e-3;   // m², Ø50 mm (calibration: spring 9's 20 N = the plunger's 0.01-0.025 MPa, p. 155; full release at a rise of 0.015-0.03, table 9)
    double spring_9 = 20.0;           // N at lap, towards braking (p. 152)
    double spring_9_rate = 1000.0;    // N/m (calibration)
    // The charging side's stiffness past lap (the plunger's seal; calibration:
    // the plunger opens at МК 0.02-0.03 MPa over ЗК, the top of the book's
    // 0.01-0.025, p. 155, and holes 27 at 0.024-0.034: the pipe's slow rise
    // after a step, the УР warming by 0.01-0.015 with ЗК let down a little
    // under the pipe by the extra discharge, keeps the brake).
    double charge_rate = 40000.0;     // N/m
    // Valve 29 on its seat: its spring and ЗК over КДР on the seat (sizes not
    // given; calibration: the train position holds against spring 9, valve
    // 29 opens at ЗК about 0.0015 MPa over МК, p. 154).
    double valve_29_area = 30e-6;      // m², Ø6.2 mm
    double valve_29_spring = 8.0;      // N
    double valve_29_spring_rate = 2000.0;
    // Valve 30, met by valve 29's tail after 1.5 mm, lifts 1 mm (p. 154; its spring a calibration).
    double valve_30_spring = 15.0;     // N
    double valve_30_spring_rate = 2000.0;
    double valve_30_lift = 1.0 * millimetre;
    double diaphragm_static_friction = 2.0;
    double diaphragm_sliding_friction = 1.5;
    double diaphragm_damping = 100.0;
    double charge_travel = 6.5 * millimetre; // to the charging stop (11 − 4.5 mm, p. 154)
    double brake_travel = 4.5 * millimetre;  // to seat 4 (p. 154)
    double step = 1.5 * millimetre;          // valve 29, valve 30, the plunger's valve: 1.5 mm each (p. 154)
    // The charging side.
    OrificeDef holes_27 = OrificeDef::bore(1.41 * millimetre, 0.7); // 2 × Ø1 (p. 152): МК -> К
    double holes_27_from = 0.7 * millimetre;                         // (calibration, with charge_rate)
    OrificeDef plunger = OrificeDef::bore(1.0 * millimetre, 0.7);   // К <-> ЗК through holes 15, 14 (sizes not given; calibration)
    double plunger_from = 0.5 * millimetre;                          // opens before holes 27 (p. 155; calibration)
    OrificeDef hole_21 = OrificeDef::bore(0.6 * millimetre, 0.7);    // К <-> РК in the flat mode (p. 153)
    // The braking side.
    // ЗК -> КДР, its lift over 1.5 mm (calibration: wide open it lets ЗК down
    // at about 0.004 MPa/s; a slower pipe is softness, the second path, and a
    // faster one, 0.006-0.04 MPa/s, takes the diaphragm on to braking, p. 154).
    OrificeDef valve_29 = OrificeDef::bore(0.6 * millimetre, 0.7);
    OrificeDef hole_32 = OrificeDef::bore(0.9 * millimetre, 0.7);    // КДР -> air past valve 30: 0.55 mm before 1980, 0.9 since (p. 152)
    OrificeDef valve_10 = OrificeDef::bore(2.5 * millimetre, 0.7);   // ЗК -> КДР, the plunger's valve (calibration)
    OrificeDef holes_25 = OrificeDef::bore(4.9 * millimetre, 0.6);   // МК -> КДР past cuff 26: 6 × Ø2 (p. 154)
    double cuff_from = 1.5 * millimetre;                              // the diaphragm's travel that frees the cuff (calibration)
    double cuff_cracking = 0.15e6;                                    // Pa: КДР 0.15-0.20 MPa under МК (p. 155)
    double cuff_band = 0.03e6;                                        // Pa (calibration)
    // The softness valve 36: ЗК under its diaphragm 35, КДР over it, spring 34.
    OrificeDef hole_40 = OrificeDef::bore(0.9 * millimetre, 0.7); // МК <-> ЗК: 0.65 mm in 1983, drilled to 0.9 (ЦВ-ЦЛ-732 p. 15.5)
    double softness_area = 75e-6;                                  // m² (calibration: opens at ЗК ≈ 0.4 MPa, p. 153)
    double softness_spring = 30.0;                                 // N (p. 152; 35 N on p. 310)
    double softness_stroke = 1.0 * millimetre;
    // ЗР charged from МК through hole 41 and check valve 45 (p. 153).
    OrificeDef hole_41 = OrificeDef::bore(1.3 * millimetre, 0.9); // Cd calibrated: ЗР from 0.40 to 0.45 MPa in 25-45 s (stand, p. 312)
    double check_45 = 0.005 * technical_atmosphere; // its cracking (calibration)

    // The main part 270-023.
    double main_area = 9.2e-3;              // m², Ø108 mm (p. 141)
    double stem_area = 1.2e-3;              // m², the cylinder's pressure on its stem (p. 145; calibration: fig. 135's slope, 4.3 loaded)
    double main_spring = 200.0;             // N, spring 6 (pp. 141, 311)
    double main_spring_rate = 10000.0;      // N/m (calibration: ≈7 mm at a fall of 0.04-0.05 MPa with the chambers' air, p. 143)
    double main_static_friction = 25.0;     // N (calibration: six cuffs on the stem)
    double main_sliding_friction = 20.0;    // N
    double main_damping = 500.0;
    double main_stroke = 24.0 * millimetre; // to its stop at full service (p. 145)
    double equalising_area = 2.5e-3;        // m² (calibration by fig. 135)
    double equalising_static_friction = 10.0;
    double equalising_sliding_friction = 8.0;
    double equalising_damping = 500.0;
    double equalising_stroke = 20.0 * millimetre; // 17 mm at full service (p. 145)
    double exhaust_gap = 7.0 * millimetre;  // the stem's atmospheric channel to the brake valve (p. 144)
    double brake_lap = 1.0 * millimetre;    // the brake valve's overlap: it opens at 8 mm, past ЗК's cut from РК (7-8 mm, p. 145; calibration)
    double brake_lift = 2.0 * millimetre;   // its lift until the stem pushes the equalising piston (calibration)
    double band = 0.5 * millimetre;         // the travel a piston's port opens or closes over (calibration)
    OrificeDef exhaust = OrificeDef::bore(2.8 * millimetre, 0.7);       // ТЦ -> air, hole 24 / 47 (p. 143)
    OrificeDef brake_valve = OrificeDef::bore(6.0 * millimetre, 0.7);   // ЗР -> the ports (calibration)
    OrificeDef brake_ports = OrificeDef::bore(5.0 * millimetre, 0.7);   // 4 + 4 × Ø3 in series (p. 144), shut past 19 mm
    double brake_ports_close = 19.0 * millimetre;                        // (p. 145)
    OrificeDef stem_hole = OrificeDef::bore(1.7 * millimetre, 0.7);     // the slow filling (p. 145)
    OrificeDef extra_channel = OrificeDef::bore(4.2 * millimetre, 0.7); // КДР -> ТЦ, shut at 10.2 mm (p. 144; 8 × Ø1.4-1.6 at the 270-005-1, p. 143)
    double extra_close = 10.2 * millimetre;
    OrificeDef hole_44 = OrificeDef::bore(0.5 * millimetre, 0.7); // ЗК <-> РК, shut at 7.8 mm (pp. 142, 144)
    double hole_44_close = 7.8 * millimetre;

    // The load mode's springs on the equalising piston (calibration by fig.
    // 135 and the limits 0.14-0.18 / 0.28-0.33 / 0.39-0.45 MPa, p. 145): the
    // small spring alone when empty; the big one too when loaded; in the
    // medium mode the big one joins after the pipe has fallen 0.07-0.08 MPa.
    std::vector<Spring> empty = {{.rate = 12900.0, .preload = 200.0, .from = 0.0}};
    std::vector<Spring> medium = {{.rate = 12900.0, .preload = 200.0, .from = 0.0}, {.rate = 28700.0, .preload = 0.0, .from = 3.9 * millimetre}};
    std::vector<Spring> loaded = {{.rate = 47000.0, .preload = 300.0, .from = 0.0}};
};

// What the distributor put in the network.
struct Distributor483 {
    NodeId magistral{}; // МК
    NodeId spool{};     // ЗК
    NodeId working{};   // РК
    NodeId extra{};     // КДР
    NodeId cavity{};    // полость К
    NodeId cuff{};      // between the cuff's gate and its lip
    NodeId ports{};     // between the brake valve and its ports
    PistonId diaphragm{};
    PistonId valve_29{}; // with valve 30 on its tail
    PistonId softness{};
    PistonId main{};
    PistonId equalising{};
    SelectorId release{}; // ReleaseMode483
    LinkId branch{};      // the cut-out cock's: opening 0 cuts the distributor off the pipe
    // Its holes and valves (an inspector's names: inspect.cpp).
    LinkId plunger{}, holes_27{}, valve_29_port{}, hole_32{}, valve_10{}, holes_25{}, cuff_lip{}, hole_21{}, hole_40{}, hole_41{};
    LinkId exhaust{}, brake_valve{}, brake_ports{}, stem_hole{}, extra_channel{}, hole_44{};
};

// Where its pistons stand (m): a distributor built again (a train cut or
// joined, a saved game) takes them back, so a braked car stays at lap.
struct Distributor483Pose {
    double diaphragm{}, valve_29{}, softness{}, main{}, equalising{};
};
[[nodiscard]] Distributor483Pose pose_of(const Network& net, const Distributor483& d);

// Builds the distributor on a pipe's node (its tee), the auxiliary
// reservoir (ЗР), the brake cylinder and the air. МК starts at the pipe's
// pressure, ЗК at `spool`, РК and К at `working` (absolute Pa); КДР and the
// rest at the air's; its pistons at `pose` (none: at rest).
Distributor483 add_distributor_483(Network& net, NodeId pipe, NodeId reservoir, NodeId cylinder, NodeId air, const Distributor483Def& def,
                                   double spool, double working, LoadMode483 load = LoadMode483::loaded,
                                   ReleaseMode483 release = ReleaseMode483::flat, const Distributor483Pose* pose = nullptr);

// The springs of a load mode.
[[nodiscard]] const std::vector<Spring>& load_springs(const Distributor483Def& def, LoadMode483 load);

inline void set_load_mode(Network& net, const Distributor483& d, const Distributor483Def& def, const LoadMode483 load) {
    net.set_springs(d.equalising, load_springs(def, load));
}
inline void set_release_mode(Network& net, const Distributor483& d, const ReleaseMode483 release) {
    net.set_position(d.release, static_cast<std::uint32_t>(release));
}

} // namespace openrts::pneumatics
