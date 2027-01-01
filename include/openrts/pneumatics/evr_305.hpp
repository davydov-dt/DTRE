// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The electro-pneumatic distributor No. 305 built of the network's parts
// (Krylov, «Автоматические тормоза подвижного состава», 1983, §39, pp.
// 190-194; its stand p. 308): the working chamber РК (1.5 l), the brake
// valve ВТ (the ЗР into РК through a 1.8 mm seat), the lap valve ВП (РК to
// the air through 1.3 mm, 2.0 mm on the 305-001), the pneumatic relay (its
// rubber diaphragm 7 between РК and the cylinder's side: down it shuts the
// atmospheric valve in its hollow stem and opens the feed valve, ЗР -> the
// cylinder) and the switching valve Г (valve 44: the cylinder on whichever
// side, the 305's relay or the 292's, is higher). The 292-001 on the same
// chamber brakes by the pipe as ever (distributor_292.hpp), its ЗР charged
// from the pipe while it stays released: the electric brake is inexhaustible.

#include <cstdint>

#include <openrts/pneumatics/network.hpp>
#include <openrts/pneumatics/units.hpp>

namespace openrts::pneumatics {

// The line's command: release (both valves off: РК to the air), lap (ВП on:
// РК held), brake (both on: the ЗР into РК).
enum class Evr305Command : std::uint32_t { release = 0, lap, brake };

struct Evr305Def {
    double working = 1.5 * litre;    // РК (p. 190)
    double relay = 0.1 * litre;      // the relay's valves' channel to the switching valve (calibration)
    double side_292 = 0.05 * litre;  // the 292's channel to the switching valve (calibration)
    OrificeDef brake_valve = OrificeDef::bore(1.8 * millimetre, 0.62); // ВТ's seat (p. 193; 1.8 +0.12 on the stand, p. 308): 0.3 MPa in 2.5-3.5 s
    OrificeDef lap_valve = OrificeDef::bore(1.3 * millimetre, 0.75);  // ВП's seat: 1.3 mm (p. 194; 1.2 +0.12 on the stand); 305-001: 2.0 (Cd calibrated: release 8-10 s, 3.5-4.5 s)
    // The relay: diaphragm 7, РК over it pushing it down (+x), the cylinder's side under it.
    double diaphragm_area = 63.6e-4;   // m², Ø90 (calibration)
    double diaphragm_rate = 20000.0;   // N/m, the rubber's (calibration)
    double diaphragm_stroke = 2.5 * millimetre; // up and down from the middle (p. 308)
    double lap_gap = 0.3 * millimetre; // from the middle to either valve (calibration)
    double feed_spring = 15.0;         // N, spring 3 on the feed valve 4 (calibration)
    double feed_spring_rate = 3000.0;
    double band = 0.5 * millimetre;
    OrificeDef feed = OrificeDef::bore(6.0 * millimetre, 0.7);    // ЗР -> the cylinder's side (calibration: the cylinder follows РК)
    OrificeDef exhaust = OrificeDef::bore(10.0 * millimetre, 0.7); // the stem's channel to the air (calibration: the cylinder follows РК down)
    // The switching valve 44 between its two seats (covers 41).
    double shuttle_area = 7.07e-4;     // m², Ø30 (calibration)
    double shuttle_travel = 1.0 * millimetre;
    OrificeDef seat = OrificeDef::bore(8.0 * millimetre, 0.7);    // each side's seat (calibration)
};

struct Evr305 {
    NodeId working{};  // РК
    NodeId relay{};    // under the diaphragm: the relay's side of the switching valve
    NodeId side_292{}; // the 292's side: the 292 fills this
    PistonId diaphragm{};
    PistonId shuttle{};
    LinkId brake_valve{}, lap_valve{}, feed{}, exhaust{}, from_relay{}, from_292{};
};

struct Evr305Pose {
    double diaphragm{}, shuttle = -1.0 * millimetre; // at rest the 292's side open
};
[[nodiscard]] Evr305Pose pose_of(const Network& net, const Evr305& e);

// Builds the 305 on the ЗР, the cylinder and the air; РК at `working`
// (absolute Pa), the relay at the cylinder's, the 292's side at the
// cylinder's. The 292 goes on `side_292`.
Evr305 add_evr_305(Network& net, NodeId reservoir, NodeId cylinder, NodeId air, const Evr305Def& def, double working,
                   const Evr305Pose* pose = nullptr);

void set_command(Network& net, const Evr305& e, Evr305Command command);

} // namespace openrts::pneumatics
