// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/pneumatics/epk_150.hpp>

namespace openrts::pneumatics {

Epk150 add_epk_150(Network& net, const NodeId pipe, const NodeId air, const Epk150Def& def) {
    Epk150 e;
    e.chamber = net.add_volume(def.chamber, net.pressure(pipe));
    e.hole = net.add_orifice(pipe, e.chamber, def.hole, 1.0);
    e.valve = net.add_orifice(e.chamber, air, def.valve, 0.0);
    const double area = circle_area(def.piston);
    PistonDef piston;
    piston.faces = {{pipe, area}, {e.chamber, -area}};
    piston.spring_rate = def.spring_rate;
    piston.preload = def.closing * technical_atmosphere * area;
    piston.static_friction = def.friction;
    piston.sliding_friction = def.friction;
    piston.damping = def.damping;
    piston.min = 0.0;
    piston.max = def.stroke;
    e.breakaway = net.add_piston(piston);
    e.exhaust = net.add_poppet(pipe, air, def.port, def.seat, e.breakaway, 0.0);
    return e;
}

} // namespace openrts::pneumatics
