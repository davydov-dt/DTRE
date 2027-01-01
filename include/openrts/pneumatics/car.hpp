// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A car's pneumatics built of the network's parts (docs/pneumatics.md,
// "Assemblies"): its brake pipe in cells, its hoses in the joints with its
// neighbours, the auxiliary reservoir (ЗР), the brake cylinder with its
// piston and release spring, and the distributor on the pipe's tee. The
// numbers' origins are in docs/pneumatics.md's table for the car.

#include <openrts/pneumatics/distributor_483.hpp>
#include <openrts/pneumatics/network.hpp>
#include <openrts/pneumatics/units.hpp>

namespace openrts::pneumatics {

// A brake cylinder: its piston pushed out by the air against its release
// spring until the shoes stop it (the rod's travel).
struct CylinderDef {
    double diameter = 0.356;       // m, 14" (Krylov p. 54)
    double stroke = 0.1;           // m, the rod's travel to the shoes (75-125 mm at full service, p. 327)
    double dead = 1.5 * litre;     // the air behind the piston at rest and in its pipe (calibration)
    double spring = 1500.0;        // N, the release spring at rest (p. 174)
    double spring_rate = 20000.0;  // N/m (calibration: 0.03-0.04 MPa at the end of the travel, p. 174)
    double damping = 3000.0;       // N·s/m, the rigging (calibration)
};
struct Cylinder {
    NodeId chamber{};
    PistonId piston{};
};
// The cylinder at `pressure` (absolute Pa), its piston where that pressure
// holds it against the spring.
Cylinder add_cylinder(Network& net, NodeId air, const CylinderDef& def, double pressure);

struct HoseDef {
    double length = 0.71;    // m, Р17Б (ГОСТ 2593-2009)
    double diameter = 0.035; // m
};

struct CarDef {
    double length = 13.92; // m, its pipe with its two hoses ≈ the car over its couplers (a gondola, 12-132)
    PipeDef pipe{.diameter = 34.3 * millimetre, .length = 0.0, .roughness = 0.045e-3, .cell = 3.5}; // 1¼" (p. 241); its length from `length`
    HoseDef hose;
    double joint_loss = 2.0; // ζ of a joint's two end cocks and the heads (calibration)
    // The joint's resistance at the small flows of leaks (LineDef::obstruction):
    // the hoses, the cocks, the tee to the distributor and its dust catcher.
    // The realistic air's 1 atm per m³·atm/s giving way past 0.0025 m³·atm/s
    // (testers' practice for the steady drop in II, 2026-12-10/13); it grows
    // with the two cars' wear by 1 + joint_wear·(their pipe leaks' squares'
    // mean, (atm/min)²): worn hoses' inner layers part, dust catchers fill.
    double joint_obstruction = 84150.0;     // Pa per kg/s
    double joint_obstruction_flow = 2.91e-3; // kg/s
    double joint_wear = 16.5;                // per (atm/min)²
    double reservoir = 78.0 * litre; // ЗР (p. 54)
    CylinderDef cylinder;
    bool distributor = true; // a 483 on the tee
    Distributor483Def distributor_483;
    LoadMode483 load = LoadMode483::loaded;
    ReleaseMode483 release = ReleaseMode483::flat;
};

// A car's air when it is built (absolute Pa).
struct CarPressures {
    double pipe = standard_atmosphere;
    double reservoir = standard_atmosphere;
    double spool = standard_atmosphere;
    double working = standard_atmosphere;
    double cylinder = standard_atmosphere;
    // Every volume at one pressure, the cylinder at the air's.
    [[nodiscard]] static CarPressures charged(double pressure) {
        return {.pipe = pressure, .reservoir = pressure, .spool = pressure, .working = pressure};
    }
};

struct Car {
    Pipe pipe;
    NodeId reservoir{};
    Cylinder cylinder;
    bool has_distributor = false;
    Distributor483 distributor;
    [[nodiscard]] NodeId front() const { return pipe.cells.front(); }
    [[nodiscard]] NodeId back() const { return pipe.cells.back(); }
    [[nodiscard]] NodeId tee() const { return pipe.cells[pipe.cells.size() / 2]; }
};

Car add_car(Network& net, NodeId air, const CarDef& def, const CarPressures& pressures);
// The joint of `front`'s back end and `back`'s front end: both hoses, the
// cocks' and heads' losses, the obstruction of unworn joints
// (joint_wear_factor gives a worn one's).
LinkId couple_cars(Network& net, const Car& front, const CarDef& front_def, const Car& back, const CarDef& back_def);
// An open end cock at a train's end (`at_back`: the car's back end): the
// pipe's end to the air.
LinkId open_end(Network& net, const Car& car, bool at_back, NodeId air, const OrificeDef& cock = OrificeDef::bore(33.0 * millimetre, 0.7));
// A joint's obstruction (Pa per kg/s) when the two cars' pipes leak `front_leak`
// and `back_leak` atm/min by their wear.
[[nodiscard]] double joint_obstruction(const CarDef& front_def, double front_leak, const CarDef& back_def, double back_leak);

} // namespace openrts::pneumatics
