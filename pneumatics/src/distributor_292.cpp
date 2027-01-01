// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/pneumatics/distributor_292.hpp>

namespace openrts::pneumatics {

Distributor292Pose pose_of(const Network& net, const Distributor292& d) {
    return {.piston = net.piston_position(d.piston),
            .main_spool = net.piston_position(d.main_spool),
            .accelerator = net.piston_position(d.accelerator),
            .breakaway = net.piston_position(d.breakaway)};
}

Distributor292Pose lap_pose(const Distributor292Def& def) {
    const double spool = def.service_from + 3.0 * def.spool_band;
    return {.piston = spool + 0.3 * millimetre, .main_spool = spool};
}

Distributor292 add_distributor_292(Network& net, const NodeId pipe, const NodeId reservoir, const NodeId cylinder, const NodeId air,
                                   const Distributor292Def& def, const double chamber_40, const double extra, const Plug292 plug,
                                   const Distributor292Pose* pose) {
    const Distributor292Pose at = pose ? *pose : Distributor292Pose{};
    const double outside = net.pressure(air);
    Distributor292 d;
    // М and ЗК follow the piston (bound below): at its pose already.
    d.magistral = net.add_volume(def.magistral - def.piston_area * at.piston, net.pressure(pipe));
    d.spool = net.add_volume(def.spool + def.piston_area * at.piston, net.pressure(reservoir));
    d.extra = net.add_volume(def.extra, extra);
    d.chamber_40 = net.add_volume(def.chamber_40, chamber_40);
    d.holes = net.add_volume(def.between, net.pressure(reservoir));
    d.cutoff = net.add_volume(def.between, outside);
    d.service = net.add_volume(def.between, outside);
    d.extra_way = net.add_volume(def.between, extra);
    d.vent = net.add_volume(def.between, outside);
    d.emergency = net.add_volume(def.between, outside);
    d.plug_out = net.add_volume(def.between, outside);
    d.recess = net.add_volume(def.between, chamber_40);
    d.plug = net.add_selector(3, static_cast<std::uint32_t>(plug));
    d.branch = net.add_orifice(pipe, d.magistral, def.branch, 1.0);

    // The magistral piston with the cutoff spool: ЗК pushes it to braking
    // (+x), М back; buffer spring 35 on the cup below 0, the buffer stem's
    // spring past the service travel.
    {
        PistonDef piston;
        piston.faces = {{d.spool, def.piston_area}, {d.magistral, -def.piston_area}};
        piston.springs = {{.rate = def.spring_35_rate, .preload = def.spring_35, .from = 0.0, .below = true},
                          {.rate = def.buffer_rate, .preload = def.buffer_spring, .from = def.buffer_from}};
        piston.static_friction = def.static_friction;
        piston.sliding_friction = def.sliding_friction;
        piston.damping = def.damping;
        piston.min = -def.head_travel;
        piston.max = def.stroke;
        d.piston = net.add_piston(piston, at.piston);
        net.bind_volume(d.magistral, d.piston, -def.piston_area);
        net.bind_volume(d.spool, d.piston, def.piston_area);

        // The main spool: moved by the piston only, after its idle travel and
        // back once the piston has come back to it.
        PistonDef spool;
        spool.static_friction = def.spool_static_friction;
        spool.sliding_friction = def.spool_sliding_friction;
        spool.damping = def.spool_damping;
        spool.min = -def.head_travel;
        spool.max = def.stroke - def.idle_travel;
        d.main_spool = net.add_piston(spool, at.main_spool);
        net.add_contact(d.piston, d.main_spool, def.idle_travel);
        net.add_contact(d.main_spool, d.piston, 0.0);
    }
    const double g = 1.0 / def.band;
    const double gc = 1.0 / def.cutoff_band;
    const double gs = 1.0 / def.spool_band;
    // Charging: holes 5 (the ring past them, band Г at the head) and hole 6.
    d.holes_5_ring = net.add_valve(d.magistral, d.holes, def.edge, d.piston, -def.ring_closes, g, -1.0);
    d.holes_5_band = net.add_valve(d.holes, d.spool, def.holes_5, d.piston, -def.head_travel, g);
    d.hole_6 = net.add_valve(d.magistral, d.spool, def.hole_6, d.piston, -def.ring_closes, g, -1.0);
    d.hole_22 = net.add_orifice(d.spool, reservoir, def.hole_22, 1.0);
    // The extra discharge: hole 9 to the main spool's hole 10 while it is
    // at release, the cutoff spool's recess 11 on to КДР past its travel.
    d.extra_hole_9 = net.add_valve(d.magistral, d.extra_way, def.hole_9, d.main_spool, -def.extra_closes, gs, -1.0);
    d.extra_recess_11 = net.add_valve(d.extra_way, d.extra, def.hole_10, d.piston, def.extra_opens - def.cutoff_band, gc, 1.0, d.main_spool);
    // КДР to the air at release (recess 11, hole 15), and past the buffer's preload (2, 14, 17).
    d.vent_recess = net.add_valve(d.extra, d.vent, def.edge, d.piston, -def.vent_closes, gc, -1.0, d.main_spool);
    d.hole_15 = net.add_valve(d.vent, air, def.hole_15, d.main_spool, -def.exhaust_closes, gs, -1.0);
    d.extra_vent = net.add_valve(d.extra, air, def.extra_vent, d.main_spool, def.extra_vent_from, gs);
    // Service: ЗР through 22 and 19 (the cutoff spool's edge) to 21 and 23
    // (the main spool's window) and 26 to the cylinder.
    d.service_cutoff = net.add_valve(reservoir, d.cutoff, def.edge, d.piston, def.service_opens - def.cutoff_band, gc, 1.0, d.main_spool);
    d.service_ports = net.add_valve(d.cutoff, d.service, def.service, d.main_spool, def.service_from, gs);
    d.service_end = net.add_valve(d.service, cylinder, def.edge, d.main_spool, -def.service_to, gs, -1.0);
    // Emergency: ЗР through 7/8 and 38 to the plug's hole; chamber 40
    // through the plug's recess 29 and 24/25 to the cylinder.
    d.emergency_ports = net.add_valve(reservoir, d.emergency, def.holes_7_8, d.main_spool, def.emergency_from, gs);
    d.hole_34 = net.add_channel(d.emergency, cylinder, def.hole_34, d.plug, {1.0, 0.0, 0.0});
    d.hole_35 = net.add_channel(d.emergency, cylinder, def.hole_35, d.plug, {0.0, 1.0, 0.0});
    d.hole_31 = net.add_channel(d.emergency, cylinder, def.hole_31, d.plug, {0.0, 0.0, 1.0});
    d.recess_29 = net.add_channel(d.chamber_40, d.recess, def.recess_29, d.plug, {1.0, 1.0, 0.0});
    d.holes_24_25 = net.add_valve(d.recess, cylinder, def.holes_24_25, d.main_spool, def.emergency_from, gs);
    // Release: the cylinder through the plug (К recess 32, Д 37, УВ 36),
    // 30, 18 and the main spool's recess 17 to the air.
    d.recess_32 = net.add_channel(cylinder, d.plug_out, def.recess_32, d.plug, {1.0, 0.0, 0.0});
    d.hole_37 = net.add_channel(cylinder, d.plug_out, def.hole_37, d.plug, {0.0, 1.0, 0.0});
    d.hole_36 = net.add_channel(cylinder, d.plug_out, def.hole_36, d.plug, {0.0, 0.0, 1.0});
    d.recess_17 = net.add_valve(d.plug_out, air, def.recess_17, d.main_spool, -def.exhaust_closes, gs, -1.0);

    // The accelerator: the pipe lifts piston 27 against chamber 40 and
    // spring 29 (throttle 41 open off ring 25), and past its idle travel
    // valve 23, which the pipe holds on its seat with spring 24.
    {
        PistonDef accelerator;
        accelerator.faces = {{pipe, def.accelerator_area}, {d.chamber_40, -def.accelerator_area}};
        accelerator.preload = def.spring_29;
        accelerator.spring_rate = def.spring_29_rate;
        accelerator.static_friction = 2.0;
        accelerator.sliding_friction = 1.5;
        accelerator.damping = 100.0;
        accelerator.max = def.accelerator_stroke;
        d.accelerator = net.add_piston(accelerator, at.accelerator);

        PistonDef valve;
        valve.faces = {{pipe, -def.valve_23_area}, {air, def.valve_23_area}};
        valve.preload = def.spring_24;
        valve.spring_rate = def.spring_24_rate;
        valve.static_friction = 0.5;
        valve.sliding_friction = 0.3;
        valve.damping = 50.0;
        valve.max = def.valve_23_lift;
        d.breakaway = net.add_piston(valve, at.breakaway);
        net.add_contact(d.accelerator, d.breakaway, def.accelerator_free);
        d.throttle_41 = net.add_valve(pipe, d.chamber_40, def.throttle_41, d.accelerator, 0.0, 1.0 / (0.2 * millimetre));
        d.channel_42 = net.add_valve(pipe, air, def.channel_42, d.breakaway, 0.0, 1.0 / (0.5 * millimetre));
    }
    return d;
}

} // namespace openrts::pneumatics
