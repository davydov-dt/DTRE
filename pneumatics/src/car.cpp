// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/pneumatics/car.hpp>

#include <algorithm>

namespace openrts::pneumatics {

Cylinder add_cylinder(Network& net, const NodeId air, const CylinderDef& def, const double pressure) {
    const double area = circle_area(def.diameter);
    const double outside = net.pressure(air);
    // Where that pressure holds the piston against its spring.
    const double x = std::clamp(((pressure - outside) * area - def.spring) / def.spring_rate, 0.0, def.stroke);
    Cylinder c;
    c.chamber = net.add_volume(def.dead + area * x, pressure);
    PistonDef piston;
    piston.faces = {{c.chamber, area}, {air, -area}};
    piston.preload = def.spring;
    piston.spring_rate = def.spring_rate;
    piston.damping = def.damping;
    piston.max = def.stroke;
    c.piston = net.add_piston(piston, x);
    net.bind_volume(c.chamber, c.piston, area);
    return c;
}

Car add_car(Network& net, const NodeId air, const CarDef& def, const CarPressures& pressures) {
    Car car;
    PipeDef pipe = def.pipe;
    pipe.length = (std::max)(def.length - 2.0 * def.hose.length, 1.0);
    car.pipe = net.add_pipe(pipe, pressures.pipe);
    car.reservoir = net.add_volume(def.reservoir, pressures.reservoir);
    car.cylinder = add_cylinder(net, air, def.cylinder, pressures.cylinder);
    car.has_distributor = def.distributor;
    if (def.distributor)
        car.distributor = add_distributor_483(net, car.tee(), car.reservoir, car.cylinder.chamber, air, def.distributor_483, pressures.spool,
                                              pressures.working, def.load, def.release);
    return car;
}

LinkId couple_cars(Network& net, const Car& front, const CarDef& front_def, const Car& back, const CarDef& back_def) {
    const std::vector<Segment> hoses = {{.length = front_def.hose.length, .diameter = front_def.hose.diameter, .roughness = 0.0},
                                        {.length = back_def.hose.length, .diameter = back_def.hose.diameter, .roughness = 0.0}};
    const LinkId joint = net.join_pipes(front.pipe, true, back.pipe, false, hoses, 0.5 * (front_def.joint_loss + back_def.joint_loss));
    net.set_obstruction(joint, joint_obstruction(front_def, 0.0, back_def, 0.0),
                        0.5 * (front_def.joint_obstruction_flow + back_def.joint_obstruction_flow));
    return joint;
}

double joint_obstruction(const CarDef& front_def, const double front_leak, const CarDef& back_def, const double back_leak) {
    const double front = front_def.joint_obstruction * (1.0 + front_def.joint_wear * front_leak * front_leak);
    const double back = back_def.joint_obstruction * (1.0 + back_def.joint_wear * back_leak * back_leak);
    return 0.5 * (front + back);
}

LinkId open_end(Network& net, const Car& car, const bool at_back, const NodeId air, const OrificeDef& cock) {
    return net.add_orifice(at_back ? car.back() : car.front(), air, cock, 1.0);
}

} // namespace openrts::pneumatics
