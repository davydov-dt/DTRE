#include <openrts/pneumatics/driver_valve_395.hpp>

#include <vector>

namespace openrts::pneumatics {

namespace {

// A channel's openings by position, I II III IV VA V VI.
std::vector<double> only(const Handle395 position) {
    std::vector<double> openings(static_cast<std::size_t>(Handle395::count), 0.0);
    openings[static_cast<std::size_t>(position)] = 1.0;
    return openings;
}

} // namespace

DriverValve395 add_driver_valve_395(Network& net, const NodeId main, const NodeId pipe, const NodeId air, const DriverValve395Def& def,
                                    const double reservoir, const Handle395 position) {
    DriverValve395 v;
    v.reservoir = net.add_volume(def.reservoir, reservoir, def.reservoir_heat);
    v.chamber = net.add_volume(def.chamber, reservoir);
    v.feed = net.add_volume(def.feed_volume, reservoir);
    v.stabiliser = net.add_volume(def.stabiliser_volume, reservoir);
    v.bleed = net.add_volume(def.stabiliser_volume, from_kgf(def.stabiliser));
    v.lap = net.add_volume(def.stabiliser_volume, reservoir);
    v.handle = net.add_selector(static_cast<std::uint32_t>(Handle395::count), static_cast<std::uint32_t>(position));

    v.hole_g = net.add_orifice(v.chamber, v.reservoir, def.hole_g, 1.0);

    // The handle's channels.
    v.release_pipe = net.add_channel(main, pipe, def.release_pipe, v.handle, only(Handle395::release));
    v.release_chamber = net.add_channel(main, v.chamber, def.release_chamber, v.handle, only(Handle395::release));
    v.running_chamber = net.add_channel(v.feed, v.chamber, def.running_chamber, v.handle, only(Handle395::running));
    v.running_stabiliser = net.add_channel(v.chamber, v.stabiliser, def.running_stabiliser, v.handle, only(Handle395::running));
    v.lap_chamber = net.add_channel(v.chamber, v.lap, def.lap_chamber, v.handle, only(Handle395::lap));
    v.lap_check = net.add_check_valve(v.lap, pipe, def.lap_check, def.lap_cracking, def.lap_band);
    v.slow_service = net.add_channel(v.reservoir, air, def.slow_service, v.handle, only(Handle395::slow_service));
    v.service = net.add_channel(v.reservoir, air, def.service, v.handle, only(Handle395::service));
    v.emergency_pipe = net.add_channel(pipe, air, def.emergency_pipe, v.handle, only(Handle395::emergency));
    v.emergency_chamber = net.add_channel(v.chamber, air, def.emergency_chamber, v.handle, only(Handle395::emergency));

    // The relay.
    {
        const double area = circle_area(def.piston);
        PistonDef piston;
        piston.faces = {{v.chamber, area}, {pipe, -area}};
        piston.spring_rate = def.piston_spring;
        piston.static_friction = def.piston_static_friction;
        piston.sliding_friction = def.piston_sliding_friction;
        piston.damping = def.piston_damping;
        piston.min = -def.stroke;
        piston.max = def.stroke;
        v.relay = net.add_piston(piston);
        v.supply = net.add_poppet(main, pipe, def.supply_port, def.supply_seat, v.relay, def.lap_gap, 1.0, def.supply_cd);
        v.exhaust = net.add_poppet(pipe, air, def.exhaust_port, def.exhaust_seat, v.relay, def.lap_gap, -1.0);
    }
    // The feed valve: the УР's pressure closes it, its spring opens it.
    {
        const double area = circle_area(def.feed_diaphragm);
        PistonDef diaphragm;
        diaphragm.faces = {{v.reservoir, -area}, {air, area}};
        diaphragm.spring_rate = def.feed_spring;
        diaphragm.preload = -area * def.charging * technical_atmosphere;
        diaphragm.static_friction = def.feed_friction;
        diaphragm.sliding_friction = 0.75 * def.feed_friction;
        diaphragm.damping = def.feed_damping;
        diaphragm.min = 0.0;
        diaphragm.max = def.feed_stroke;
        v.feed_valve = net.add_piston(diaphragm);
        v.feed_port = net.add_poppet(main, v.feed, def.feed_port, def.feed_seat, v.feed_valve, 0.0);
    }
    // The stabiliser: C1's pressure closes it, its spring opens it; C1
    // bleeds through C2.
    {
        const double area = circle_area(def.stabiliser_diaphragm);
        PistonDef diaphragm;
        diaphragm.faces = {{v.bleed, -area}, {air, area}};
        diaphragm.spring_rate = def.stabiliser_spring;
        diaphragm.preload = -area * def.stabiliser * technical_atmosphere;
        diaphragm.damping = def.stabiliser_damping;
        diaphragm.min = 0.0;
        diaphragm.max = def.stabiliser_stroke;
        v.stabiliser_valve = net.add_piston(diaphragm);
        v.stabiliser_port = net.add_poppet(v.stabiliser, v.bleed, def.stabiliser_port, def.stabiliser_seat, v.stabiliser_valve, 0.0);
        v.stabiliser_hole = net.add_orifice(v.bleed, air, def.stabiliser_hole, 1.0);
    }
    return v;
}

} // namespace openrts::pneumatics
