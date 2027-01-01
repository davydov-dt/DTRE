// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The passenger distributor No. 292-001 built of the network's parts
// (docs/pneumatics.md, "Assemblies"; Krylov, «Автоматические тормоза
// подвижного состава», 1983, §31, pp. 128-133, its stand pp. 307-308).
// Every number's origin and source: the device data's section vr292
// (params.cpp; `openrts-pneumatics describe`).
//
// The magistral piston 7 between the magistral chamber М (the pipe through
// the branch) and the spool chamber ЗК (the ЗР's through hole 22), carrying
// the cutoff spool 3 (0.3 mm of play, taken as none): one piston. The main
// spool 6 sits in its stem's recess with 7.5 mm of idle travel: the piston
// pushes it on after that, and back once it has come all the way back.
// Charging: М -> ЗК through holes 5 (sealed by band Г when the piston is
// pushed past its buffer cup, the head of a train) and hole 6. Service: the
// idle travel shuts holes 5 and 6 and lets М into КДР (the extra discharge);
// the main spool then joins 19/21 to 23 (ЗР -> ТЦ), the cutoff spool closing
// 19 again at lap. Past the buffer stem's spring (100 N) КДР goes to the
// air; at 24 mm (emergency) recess 20 joins chamber 40 to ТЦ (but through the
// plug's recess 29 in К and Д), so the pipe lifts the accelerator's piston
// 27 and, after its 3.5 mm, the breakaway valve 23: the pipe to the air
// through channel 42. ЗР -> ТЦ in emergency through 7/8, 38 and the plug's
// hole (К 34, Д 35, УВ 31); release ТЦ -> the plug (К recess 32, Д 37, УВ
// 36) -> 30 -> the main spool's recess 17 -> the air, КДР through hole 15.

#include <cstdint>

#include <openrts/pneumatics/network.hpp>
#include <openrts/pneumatics/units.hpp>

namespace openrts::pneumatics {

// The switch plug's handle 18 (fig. 120): К short trains, Д long ones, УВ
// long with the accelerator off.
enum class Plug292 : std::uint32_t { short_train = 0, long_train, no_accelerator };

struct Distributor292Def {
    // The passenger car's ЗР with it (not the distributor's: here for the
    // device data's section vr292).
    double reservoir = 55.0 * litre;
    // Volumes.
    double magistral = 0.6 * litre; // М with the branch's air (calibration: the piston's 24 mm take 0.15 l of it)
    double spool = 0.5 * litre;     // ЗК (calibration; one with the ЗР through hole 22)
    double extra = 1.0 * litre;     // КДР, "около 1 л" (p. 128)
    double chamber_40 = 0.3 * litre; // over the accelerator's piston (calibration)
    double between = 0.005 * litre;  // the air between two ports in series
    OrificeDef edge = OrificeDef::bore(12.0 * millimetre, 0.7); // a spool's or a ring's edge in series with a hole: no restriction of its own

    OrificeDef branch = OrificeDef::bore(10.0 * millimetre, 0.8); // the branch and filter 12 (calibration)

    // The magistral piston 7 with the cutoff spool: ЗК pushes it to braking (+x), М back.
    double piston_area = 64e-4;     // m², F = 64 cm² (p. 132)
    double static_friction = 32.0;  // N, R = 32 N: Δp_c = 0.005 MPa (p. 132); the stand: ≤ 45 N (p. 307)
    double sliding_friction = 24.0; // N (calibration)
    double damping = 1500.0;         // N·s/m (calibration: it reaches 24 mm in emergency "быстро", p. 132)
    // Buffer spring 35 on the cup: the head of a train pushes the piston past
    // it; band Г then seals holes 5 (0.5-2 mm short of the sleeve, p. 130).
    double head_travel = 1.25 * millimetre; // to the sleeve's end (the book's 0.5-2 mm)
    double spring_35 = 60.0;                // N (calibration: the tail's slow rise leaves it on the cup)
    double spring_35_rate = 48000.0;        // N/m (calibration)
    double ring_closes = 1.0 * millimetre;  // the piston's ring covers holes 5 and 6 (calibration)
    double band = 0.25 * millimetre;        // the travel a port opens or closes over (calibration)
    // The buffer stem 14 with spring 13, preloaded to 100 N (p. 132): met
    // past the service travel, compressed in emergency to 24 mm.
    double buffer_from = 14.5 * millimetre; // the idle travel and the main spool's 7 mm (pp. 128, 131)
    double buffer_spring = 100.0;           // N (p. 132)
    double buffer_rate = 40000.0;           // N/m (calibration: a full service's pipe 0.06 MPa under the ЗР stays short of the emergency travel)
    double stroke = 24.0 * millimetre;      // emergency (p. 132)
    OrificeDef holes_5 = OrificeDef::bore(2.17 * millimetre, 0.7); // 3 × Ø1.25 (p. 130)
    OrificeDef hole_6 = OrificeDef::bore(2.0 * millimetre, 0.7);   // Ø2 in the piston's face (p. 130)
    OrificeDef hole_22 = OrificeDef::bore(9.0 * millimetre, 0.7);  // ЗК <-> ЗР (p. 130)

    // The main spool 6: no faces, its friction against the mirror (spring 5).
    double idle_travel = 7.5 * millimetre;     // (p. 128)
    // Its friction with the ЗК's air pressing it to its mirror (calibration:
    // at lap the ЗР stays about 0.01 MPa under the pipe, p. 132, and a rise
    // of 0.01-0.02 releases, p. 133; dry on the stand ≤ 60 N with the
    // piston, p. 307).
    double spool_static_friction = 55.0;       // N
    double spool_sliding_friction = 45.0;      // N
    double spool_damping = 50.0;               // N·s/m
    // The cutoff spool against the main spool (the piston's travel past the main spool's).
    double extra_opens = 4.5 * millimetre;     // its recess 11 joins hole 10 to 12-13 (calibration)
    double service_opens = 7.0 * millimetre;   // its edge opens 19 (calibration: shut again early on the way back to lap, p. 132)
    double vent_closes = 2.0 * millimetre;     // КДР's way to hole 15 (calibration)
    double cutoff_band = 1.0 * millimetre;
    // The main spool's ports against the sleeve.
    double exhaust_closes = 1.5 * millimetre;  // recess 17: ТЦ to the air (calibration)
    double extra_closes = 12.0 * millimetre;   // hole 10 leaves hole 9 past the service travel (calibration: КДР fills, the pipe 0.02-0.025 MPa lower, p. 131)
    double service_from = 5.5 * millimetre;    // 19/21 meet 23: 5.5-8.5 mm (p. 131)
    double service_to = 12.0 * millimetre;     // past the service travel they part again (calibration)
    double extra_vent_from = 7.6 * millimetre; // КДР -> 2, 14, 17, 16: the pipe 0.01-0.02 MPa under the ЗР after a full service (p. 132)
    double emergency_from = 15.0 * millimetre; // recess 20 and holes 7/8 (calibration: near the stroke's end)
    double spool_band = 0.5 * millimetre;
    OrificeDef hole_9 = OrificeDef::bore(4.0 * millimetre, 0.7);     // М -> hole 10 (fig. 122)
    OrificeDef hole_10 = OrificeDef::bore(3.5 * millimetre, 0.7);    // in the main spool, to КДР (fig. 122)
    OrificeDef hole_15 = OrificeDef::bore(1.0 * millimetre, 0.7);    // КДР -> air at release (fig. 122)
    OrificeDef extra_vent = OrificeDef::bore(2.0 * millimetre, 0.7); // КДР -> air through 17 (calibration)
    OrificeDef service = OrificeDef::bore(7.0 * millimetre, 0.7);    // 19, 21, 23, 26: ЗР -> ТЦ (calibration: the fill follows the pipe's fall, p. 132)
    OrificeDef holes_7_8 = OrificeDef::bore(4.5 * millimetre, 0.7);  // Ø5 and Ø4.5: ЗР -> 38 in emergency (fig. 122)
    OrificeDef holes_24_25 = OrificeDef::bore(4.0 * millimetre, 0.7); // chamber 40 -> ТЦ (fig. 122)
    OrificeDef recess_17 = OrificeDef::bore(6.0 * millimetre, 0.7);  // 30 Ø6, 18, 17, 16 (fig. 122)

    // The plug's ways (fig. 122): emergency filling, release, chamber 40.
    OrificeDef hole_34 = OrificeDef::bore(5.5 * millimetre, 0.7);  // К: ЗР -> ТЦ, 0.35 MPa in 5-7 s
    OrificeDef hole_35 = OrificeDef::bore(2.5 * millimetre, 0.8);  // Д: 12-16 s (Cd calibrated)
    OrificeDef hole_31 = OrificeDef::bore(2.5 * millimetre, 0.8);  // УВ: 12-16 s (Cd calibrated)
    OrificeDef recess_32 = OrificeDef::bore(4.79 * millimetre, 0.53); // К: release, 18 mm², 9-12 s (Cd calibrated)
    OrificeDef hole_37 = OrificeDef::bore(3.0 * millimetre, 0.63);  // Д: release 19-24 s (Cd calibrated)
    OrificeDef hole_36 = OrificeDef::bore(3.0 * millimetre, 0.63);  // УВ: release 19-24 s (Cd calibrated)
    OrificeDef recess_29 = OrificeDef::bore(4.0 * millimetre, 0.7); // К and Д: chamber 40 -> 27, 25; none in УВ

    // The accelerator: piston 27 (the pipe under it, chamber 40 over it,
    // spring 29), its throttle 41 while off ring 25, and the breakaway valve
    // 23 (the pipe on its seat, spring 24) it lifts after 3.5 mm.
    double accelerator_area = 12.6e-4;   // m², Ø40 (calibration)
    double spring_29 = 15.0;             // N (calibration: chamber 40 charges to about the pipe, p. 130)
    double spring_29_rate = 2000.0;
    double accelerator_free = 3.5 * millimetre; // its idle travel to valve 23 (p. 128)
    double accelerator_stroke = 6.0 * millimetre;
    OrificeDef throttle_41 = OrificeDef::bore(0.8 * millimetre, 0.7); // (p. 130; 0.8 ± 0.05 on the stand, p. 307)
    double valve_23_area = 0.785e-4;     // m², its seat Ø10 (calibration)
    double spring_24 = 10.0;             // N (calibration)
    double spring_24_rate = 2000.0;
    double valve_23_lift = 2.5 * millimetre;
    OrificeDef channel_42 = OrificeDef::bore(11.0 * millimetre, 0.7); // the pipe to the air, "широким каналом 42" (the old model's accelerator)
};

// What the distributor put in the network.
struct Distributor292 {
    NodeId magistral{}; // М
    NodeId spool{};     // ЗК
    NodeId extra{};     // КДР
    NodeId chamber_40{};
    NodeId holes{}, cutoff{}, service{}, extra_way{}, vent{}, emergency{}, plug_out{}, recess{}; // between two ports
    PistonId piston{};      // the magistral piston with the cutoff spool
    PistonId main_spool{};
    PistonId accelerator{}; // piston 27
    PistonId breakaway{};   // valve 23
    SelectorId plug{};      // Plug292
    LinkId branch{};        // the cut-out cock's: opening 0 cuts it off the pipe
    LinkId holes_5_ring{}, holes_5_band{}, hole_6{}, hole_22{};
    LinkId extra_hole_9{}, extra_recess_11{}, vent_recess{}, hole_15{}, extra_vent{};
    LinkId service_cutoff{}, service_ports{}, service_end{};
    LinkId emergency_ports{}, hole_34{}, hole_35{}, hole_31{};
    LinkId recess_29{}, holes_24_25{}, throttle_41{}, channel_42{};
    LinkId recess_32{}, hole_37{}, hole_36{}, recess_17{};
};

// Where its pistons stand (m): built again, a braked car stays at lap.
struct Distributor292Pose {
    double piston{}, main_spool{}, accelerator{}, breakaway{};
};
[[nodiscard]] Distributor292Pose pose_of(const Network& net, const Distributor292& d);
// A lap after a service application (the main spool at its service ports,
// the cutoff spool back on it).
[[nodiscard]] Distributor292Pose lap_pose(const Distributor292Def& def);

// Builds the distributor on a pipe's node (its tee), the auxiliary
// reservoir (ЗР), the cylinder's side (ТЦ, or a 305's switching valve) and
// the air. М starts at the pipe's pressure, ЗК at the ЗР's, chamber 40 at
// `chamber_40`, КДР at `extra` (absolute Pa); the rest at the air's.
Distributor292 add_distributor_292(Network& net, NodeId pipe, NodeId reservoir, NodeId cylinder, NodeId air, const Distributor292Def& def,
                                   double chamber_40, double extra, Plug292 plug = Plug292::short_train,
                                   const Distributor292Pose* pose = nullptr);

inline void set_plug(Network& net, const Distributor292& d, const Plug292 plug) {
    net.set_position(d.plug, static_cast<std::uint32_t>(plug));
}

// In emergency: the piston past its service travel into the buffer's end.
[[nodiscard]] inline bool in_emergency(const Network& net, const Distributor292& d, const Distributor292Def& def) {
    return net.piston_position(d.piston) >= def.idle_travel + def.emergency_from - def.spool_band;
}

} // namespace openrts::pneumatics
