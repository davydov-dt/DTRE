// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/pneumatics/distributor_483.hpp>

namespace openrts::pneumatics {

const std::vector<Spring>& load_springs(const Distributor483Def& def, const LoadMode483 load) {
    switch (load) {
    case LoadMode483::empty:
        return def.empty;
    case LoadMode483::medium:
        return def.medium;
    case LoadMode483::loaded:
        break;
    }
    return def.loaded;
}

Distributor483Pose pose_of(const Network& net, const Distributor483& d) {
    return {.diaphragm = net.piston_position(d.diaphragm),
            .valve_29 = net.piston_position(d.valve_29),
            .softness = net.piston_position(d.softness),
            .main = net.piston_position(d.main),
            .equalising = net.piston_position(d.equalising)};
}

Distributor483 add_distributor_483(Network& net, const NodeId pipe, const NodeId reservoir, const NodeId cylinder, const NodeId air,
                                   const Distributor483Def& def, const double spool, const double working, const LoadMode483 load,
                                   const ReleaseMode483 release, const Distributor483Pose* pose) {
    const Distributor483Pose at = pose ? *pose : Distributor483Pose{};
    const double outside = net.pressure(air);
    Distributor483 d;
    d.magistral = net.add_volume(def.magistral, net.pressure(pipe));
    // ЗК and РК follow the main piston (bound below): at its pose already.
    d.spool = net.add_volume(def.spool - def.main_area * at.main, spool);
    d.working = net.add_volume(def.working + def.main_area * at.main, working);
    d.extra = net.add_volume(def.extra, outside);
    d.cavity = net.add_volume(def.cavity, working);
    d.cuff = net.add_volume(def.between, outside);
    d.ports = net.add_volume(def.between, outside);
    d.release = net.add_selector(2, static_cast<std::uint32_t>(release));
    d.branch = net.add_orifice(pipe, d.magistral, def.branch, 1.0);

    // The magistral part's diaphragm: ЗК and spring 9 push it to braking
    // (+x), МК back; past lap its pusher carries valve 29 off its seat.
    {
        PistonDef diaphragm;
        diaphragm.faces = {{d.spool, def.diaphragm_area}, {d.magistral, -def.diaphragm_area}};
        // Spring 9 over the whole travel (its seat beyond the braking stop).
        const double beyond = def.brake_travel + millimetre;
        diaphragm.springs = {{.rate = def.spring_9_rate, .preload = def.spring_9 - def.spring_9_rate * beyond, .from = beyond, .below = true},
                             {.rate = def.charge_rate, .preload = 0.0, .from = 0.0, .below = true}};
        diaphragm.static_friction = def.diaphragm_static_friction;
        diaphragm.sliding_friction = def.diaphragm_sliding_friction;
        diaphragm.damping = def.diaphragm_damping;
        diaphragm.min = -def.charge_travel;
        diaphragm.max = def.brake_travel;
        d.diaphragm = net.add_piston(diaphragm, at.diaphragm);
        const double gain = 1.0 / def.step;

        PistonDef valve;
        valve.faces = {{d.extra, def.valve_29_area}, {d.spool, -def.valve_29_area}};
        valve.springs = {{.rate = def.valve_29_spring_rate, .preload = def.valve_29_spring, .from = 0.0},
                         {.rate = def.valve_30_spring_rate, .preload = def.valve_30_spring, .from = def.step}};
        valve.static_friction = 0.3;
        valve.sliding_friction = 0.2;
        valve.damping = 20.0;
        valve.max = def.brake_travel;
        d.valve_29 = net.add_piston(valve, at.valve_29);
        net.add_contact(d.diaphragm, d.valve_29, 0.0);
        // The charging side: the plunger's holes first, then holes 27.
        d.plunger = net.add_valve(d.cavity, d.spool, def.plunger, d.diaphragm, def.plunger_from, 1.0 / def.band, -1.0);
        d.holes_27 = net.add_valve(d.magistral, d.cavity, def.holes_27, d.diaphragm, def.holes_27_from, 1.0 / def.band, -1.0);
        // The braking side: valve 29, valve 30 with hole 32, the plunger's valve.
        d.valve_29_port = net.add_valve(d.spool, d.extra, def.valve_29, d.valve_29, 0.0, gain);
        d.hole_32 = net.add_valve(d.extra, air, def.hole_32, d.valve_29, def.step, 1.0 / def.valve_30_lift);
        d.valve_10 = net.add_valve(d.spool, d.extra, def.valve_10, d.diaphragm, 2.0 * def.step, gain);
        // Cuff 26: freed by the travel, its lip opens while КДР is under МК by its setting.
        d.holes_25 = net.add_valve(d.magistral, d.cuff, def.holes_25, d.diaphragm, def.cuff_from, gain);
        d.cuff_lip = net.add_check_valve(d.cuff, d.extra, def.holes_25, def.cuff_cracking, def.cuff_band);
    }
    // Hole 21 in the flat mode only.
    d.hole_21 = net.add_channel(d.cavity, d.working, def.hole_21, d.release, {1.0, 0.0});
    // The softness valve: ЗК lifts it against spring 34 and КДР.
    {
        PistonDef softness;
        softness.faces = {{d.spool, def.softness_area}, {d.extra, -def.softness_area}};
        softness.preload = def.softness_spring;
        softness.static_friction = 0.5;
        softness.sliding_friction = 0.4;
        softness.damping = 20.0;
        softness.max = def.softness_stroke;
        d.softness = net.add_piston(softness, at.softness);
        d.hole_40 = net.add_valve(d.magistral, d.spool, def.hole_40, d.softness, 0.0, 1.0 / def.softness_stroke);
    }
    // ЗР from МК.
    d.hole_41 = net.add_check_valve(d.magistral, reservoir, def.hole_41, def.check_45);

    // The main part: the main piston (РК pushes it to braking, ЗК and the
    // cylinder on its stem back) and the equalising piston (the cylinder
    // pushes it away from the stem, its load springs back).
    {
        PistonDef main;
        main.faces = {{d.working, def.main_area}, {d.spool, -def.main_area}, {cylinder, -def.stem_area}, {air, def.stem_area}};
        main.preload = def.main_spring;
        main.spring_rate = def.main_spring_rate;
        main.static_friction = def.main_static_friction;
        main.sliding_friction = def.main_sliding_friction;
        main.damping = def.main_damping;
        main.max = def.main_stroke;
        d.main = net.add_piston(main, at.main);
        net.bind_volume(d.working, d.main, def.main_area);
        net.bind_volume(d.spool, d.main, -def.main_area);

        PistonDef equalising;
        equalising.faces = {{cylinder, def.equalising_area}, {air, -def.equalising_area}};
        equalising.springs = load_springs(def, load);
        equalising.static_friction = def.equalising_static_friction;
        equalising.sliding_friction = def.equalising_sliding_friction;
        equalising.damping = def.equalising_damping;
        equalising.max = def.equalising_stroke;
        d.equalising = net.add_piston(equalising, at.equalising);
        net.add_contact(d.main, d.equalising, def.exhaust_gap + def.brake_lap + def.brake_lift);

        const double gain = 1.0 / def.band;
        // Between the two: the stem's channel to the air shut at the gap, then
        // the brake valve pushed off its seat.
        d.exhaust = net.add_valve(cylinder, air, def.exhaust, d.main, -def.exhaust_gap, gain, -1.0, d.equalising);
        d.brake_valve = net.add_valve(reservoir, d.ports, def.brake_valve, d.main, def.exhaust_gap + def.brake_lap, gain, 1.0, d.equalising);
        // The ports shut past 19 mm; the stem's hole stays.
        d.brake_ports = net.add_valve(d.ports, cylinder, def.brake_ports, d.main, -def.brake_ports_close, gain, -1.0);
        d.stem_hole = net.add_orifice(d.ports, cylinder, def.stem_hole, 1.0);
        // КДР into the cylinder, and ЗК with РК, until the piston has gone far enough.
        d.extra_channel = net.add_valve(d.extra, cylinder, def.extra_channel, d.main, -def.extra_close, gain, -1.0);
        d.hole_44 = net.add_valve(d.spool, d.working, def.hole_44, d.main, -def.hole_44_close, gain, -1.0);
    }
    return d;
}

} // namespace openrts::pneumatics
