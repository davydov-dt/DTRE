// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/pneumatics/evr_305.hpp>

namespace openrts::pneumatics {

Evr305Pose pose_of(const Network& net, const Evr305& e) {
    return {.diaphragm = net.piston_position(e.diaphragm), .shuttle = net.piston_position(e.shuttle)};
}

Evr305 add_evr_305(Network& net, const NodeId reservoir, const NodeId cylinder, const NodeId air, const Evr305Def& def, const double working,
                   const Evr305Pose* pose) {
    const Evr305Pose at = pose ? *pose : Evr305Pose{};
    Evr305 e;
    e.working = net.add_volume(def.working, working);
    e.relay = net.add_volume(def.relay, net.pressure(cylinder));
    e.side_292 = net.add_volume(def.side_292, net.pressure(cylinder));
    // The valves start released: ВТ shut, ВП open.
    e.brake_valve = net.add_orifice(reservoir, e.working, def.brake_valve, 0.0);
    e.lap_valve = net.add_orifice(e.working, air, def.lap_valve, 1.0);

    // The relay: РК pushes the diaphragm down (+x), the cylinder's air under
    // it and the rubber back; down past the gap it opens the feed valve
    // against its spring, up past it the stem's channel to the air. Under it
    // the cylinder's pressure: the switching valve's channel is wide, and
    // with the 292 braking the diaphragm, pushed up, only lets out its own
    // side (the shuttle shuts it from the cylinder).
    {
        PistonDef diaphragm;
        diaphragm.faces = {{e.working, def.diaphragm_area}, {cylinder, -def.diaphragm_area}};
        diaphragm.spring_rate = def.diaphragm_rate;
        diaphragm.springs = {{.rate = def.feed_spring_rate, .preload = def.feed_spring, .from = def.lap_gap}};
        diaphragm.static_friction = 1.0;
        diaphragm.sliding_friction = 0.8;
        diaphragm.damping = 200.0;
        diaphragm.min = -def.diaphragm_stroke;
        diaphragm.max = def.diaphragm_stroke;
        e.diaphragm = net.add_piston(diaphragm, at.diaphragm);
        const double gain = 1.0 / def.band;
        e.feed = net.add_valve(reservoir, e.relay, def.feed, e.diaphragm, def.lap_gap, gain);
        e.exhaust = net.add_valve(e.relay, air, def.exhaust, e.diaphragm, def.lap_gap, gain, -1.0);
    }
    // The switching valve: the relay's side pushes it towards +x (shutting
    // the 292's seat), the 292's back; the cylinder joins the side it has
    // left open.
    {
        PistonDef shuttle;
        shuttle.faces = {{e.relay, def.shuttle_area}, {e.side_292, -def.shuttle_area}};
        shuttle.static_friction = 2.0;
        shuttle.sliding_friction = 1.5;
        shuttle.damping = 20.0;
        shuttle.min = -def.shuttle_travel;
        shuttle.max = def.shuttle_travel;
        e.shuttle = net.add_piston(shuttle, at.shuttle);
        const double gain = 1.0 / def.shuttle_travel;
        e.from_relay = net.add_valve(e.relay, cylinder, def.seat, e.shuttle, -0.5 * def.shuttle_travel, gain);
        e.from_292 = net.add_valve(e.side_292, cylinder, def.seat, e.shuttle, -0.5 * def.shuttle_travel, gain, -1.0);
    }
    return e;
}

void set_command(Network& net, const Evr305& e, const Evr305Command command) {
    net.set_opening(e.brake_valve, command == Evr305Command::brake ? 1.0 : 0.0);
    net.set_opening(e.lap_valve, command == Evr305Command::release ? 1.0 : 0.0);
}

} // namespace openrts::pneumatics
