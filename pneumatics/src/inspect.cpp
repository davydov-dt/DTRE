// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/pneumatics/inspect.hpp>

#include <iterator>

namespace openrts::pneumatics {
namespace {

// The 483 (Krylov's numbers of its parts).
constexpr const char* magistral = "MC: magistral chamber";
constexpr const char* spool = "SC: spool chamber";
constexpr const char* working = "WC: working chamber";
constexpr const char* extra = "QSC: quick service chamber";
constexpr const char* cavity = "K: cavity K";
constexpr const char* cuff = "C26: under cuff 26's lip";
constexpr const char* ports = "BV: past the brake valve";
constexpr const char* diaphragm = "diaphragm 7";
constexpr const char* valve_29 = "valve 29 with valve 30";
constexpr const char* softness = "softness valve 36";
constexpr const char* main_piston = "main piston";
constexpr const char* equalising = "equalising piston of the main part";
constexpr const char* branch = "branch pipe and cut-out cock";
constexpr const char* plunger = "plunger (holes 15, 14)";
constexpr const char* holes_27 = "holes 27";
constexpr const char* valve_29_port = "valve 29";
constexpr const char* hole_32 = "hole 32 past valve 30";
constexpr const char* valve_10 = "the plunger's valve 10";
constexpr const char* holes_25 = "holes 25 to cuff 26";
constexpr const char* cuff_lip = "cuff 26's lip";
constexpr const char* hole_21 = "hole 21 (flat mode)";
constexpr const char* hole_40 = "hole 40 (softness valve 36)";
constexpr const char* hole_41 = "hole 41 (check valve 45)";
constexpr const char* exhaust = "cylinder's exhaust (holes 24, 47)";
constexpr const char* brake_valve = "brake valve";
constexpr const char* brake_ports = "brake valve's ports";
constexpr const char* stem_hole = "hole in the stem (slow filling)";
constexpr const char* extra_channel = "QSC to the cylinder";
constexpr const char* hole_44 = "hole 44 (SC to WC)";

// The 395.
constexpr const char* reservoir = "ER: equalising reservoir";
constexpr const char* chamber = "EC: chamber over the equalising piston";
constexpr const char* feed = "FV: feed valve's chamber";
constexpr const char* stabiliser = "ST: stabiliser's inlet";
constexpr const char* bleed = "C1: stabiliser's chamber";
constexpr const char* lap = "H9: between hole 9 and the check valve";
constexpr const char* relay = "relay's equalising piston (395)";
constexpr const char* feed_valve = "feed valve's diaphragm (395)";
constexpr const char* stabiliser_valve = "stabiliser's diaphragm (395)";
constexpr const char* hole_g = "hole G (EC to ER)";
constexpr const char* release_pipe = "I: main reservoir to the pipe";
constexpr const char* release_chamber = "I: main reservoir to EC";
constexpr const char* running_chamber = "II: feed valve to EC";
constexpr const char* running_stabiliser = "II: EC to the stabiliser";
constexpr const char* lap_chamber = "III: EC to hole 9";
constexpr const char* lap_check = "III: check valve to the pipe";
constexpr const char* slow_service = "VA: ER to the air (hole 22)";
constexpr const char* service = "V: ER to the air (choke 8)";
constexpr const char* emergency_pipe = "VI: pipe to the air";
constexpr const char* emergency_chamber = "VI: EC to the air";
constexpr const char* emergency_reservoir = "VI: ER to the air (hole 9)";
constexpr const char* supply = "relay's supply valve";
constexpr const char* relay_exhaust = "relay's exhaust valve";
constexpr const char* feed_port = "feed valve";
constexpr const char* stabiliser_port = "stabiliser's valve";
constexpr const char* stabiliser_hole = "stabiliser's hole C2";
// Its way from the main reservoirs and to the brake pipe.
constexpr const char* way_main = "FP: feed pipe at the driver's valve";
constexpr const char* way_pipe = "VP: brake pipe at the driver's valve";
constexpr const char* way_inlet = "blocking device and pipes: main reservoir to the valve";
constexpr const char* way_outlet = "blocking device and pipes: the valve to the brake pipe";

// The 292 (Krylov's numbers, fig. 122); its М, ЗК and КДР named as the 483's.
constexpr const char* chamber_40 = "C40: chamber 40 over the accelerator";
constexpr const char* holes_node = "H5: between holes 5's ring and band G";
constexpr const char* cutoff_node = "CS: past the cutoff spool's port 19";
constexpr const char* service_node = "SP: in the service ports 19, 21, 23";
constexpr const char* extra_way = "H10: hole 10's way to QSC";
constexpr const char* vent_node = "V15: QSC's way to hole 15";
constexpr const char* emergency_node = "EM: past holes 7, 8 (emergency)";
constexpr const char* plug_out = "PL: past the plug (release)";
constexpr const char* recess_node = "R29: past the plug's recess 29";
constexpr const char* piston_292 = "magistral piston 7 with the cutoff spool";
constexpr const char* main_spool = "main spool 6";
constexpr const char* accelerator_piston = "accelerator's piston 27";
constexpr const char* breakaway = "breakaway valve 23";
constexpr const char* holes_5_ring = "holes 5 (the piston's ring)";
constexpr const char* holes_5_band = "holes 5 (band G)";
constexpr const char* hole_6 = "hole 6 (pipe to SC)";
constexpr const char* hole_22 = "hole 22 (SC to AR)";
constexpr const char* hole_9 = "hole 9 to hole 10";
constexpr const char* recess_11 = "recess 11 to QSC";
constexpr const char* vent_recess = "QSC's way to hole 15";
constexpr const char* hole_15 = "hole 15 (QSC to the air)";
constexpr const char* extra_vent = "QSC to the air through 17";
constexpr const char* service_cutoff = "cutoff spool's port 19";
constexpr const char* service_ports = "service ports 19, 21 to 23";
constexpr const char* service_end = "service ports' far edge";
constexpr const char* emergency_ports = "holes 7, 8 (emergency)";
constexpr const char* hole_34 = "hole 34 (plug K, emergency)";
constexpr const char* hole_35 = "hole 35 (plug D, emergency)";
constexpr const char* hole_31 = "hole 31 (plug UV, emergency)";
constexpr const char* recess_29 = "plug's recess 29 (chamber 40)";
constexpr const char* holes_24_25 = "holes 24, 25 (chamber 40 to BC)";
constexpr const char* throttle_41 = "throttle 41 (chamber 40's charge)";
constexpr const char* channel_42 = "channel 42 (pipe to the air)";
constexpr const char* recess_32 = "plug's recess 32 (K, release)";
constexpr const char* hole_37 = "hole 37 (D, release)";
constexpr const char* hole_36 = "hole 36 (UV, release)";
constexpr const char* recess_17 = "recess 17 (BC to the air)";

// The 305 (Krylov §39).
constexpr const char* relay_node = "RL: 305's relay to the switching valve";
constexpr const char* side_292 = "S292: 292's side of the switching valve";
constexpr const char* diaphragm_305 = "305's relay diaphragm";
constexpr const char* shuttle = "switching valve 44";
constexpr const char* brake_valve_305 = "305's brake valve (VT)";
constexpr const char* lap_valve_305 = "305's lap valve (VP)";
constexpr const char* feed_305 = "305's relay: AR to BC";
constexpr const char* exhaust_305 = "305's relay: BC to the air";
constexpr const char* from_relay = "switching valve: the 305's side";
constexpr const char* from_292 = "switching valve: the 292's side";

// The ЭПК 150 (Krylov, fig. 190).
constexpr const char* epk_chamber = "EPK: over the EPK's breakaway valve";
constexpr const char* epk_breakaway = "EPK's breakaway valve 3";
constexpr const char* epk_hole = "EPK's hole M";
constexpr const char* epk_valve = "EPK's valve 7";
constexpr const char* epk_exhaust = "EPK exhaust";

constexpr const char* names[] = {
    part::brake_pipe, part::pipe_ahead, part::pipe_behind, part::auxiliary, part::cylinder, part::main_reservoir, part::atmosphere,
    part::other_volume, part::cylinder_piston, part::pipe_line, part::hose_ahead, part::hose_behind, part::front_end, part::back_end,
    part::stop_valve, part::release_valve, part::release_valve_292, part::accelerator, part::independent,
    magistral, spool, working, extra, cavity, cuff, ports, diaphragm, valve_29, softness, main_piston, equalising, branch, plunger, holes_27,
    valve_29_port, hole_32, valve_10, holes_25, cuff_lip, hole_21, hole_40, hole_41, exhaust, brake_valve, brake_ports, stem_hole,
    extra_channel, hole_44,
    reservoir, chamber, feed, stabiliser, bleed, lap, relay, feed_valve, stabiliser_valve, hole_g, release_pipe, release_chamber,
    running_chamber, running_stabiliser, lap_chamber, lap_check, slow_service, service, emergency_pipe, emergency_chamber, emergency_reservoir, supply,
    relay_exhaust, feed_port, stabiliser_port, stabiliser_hole, way_main, way_pipe, way_inlet, way_outlet,
    chamber_40, holes_node, cutoff_node, service_node, extra_way, vent_node, emergency_node, plug_out, recess_node, piston_292, main_spool,
    accelerator_piston, breakaway, holes_5_ring, holes_5_band, hole_6, hole_22, hole_9, recess_11, vent_recess, hole_15, extra_vent,
    service_cutoff, service_ports, service_end, emergency_ports, hole_34, hole_35, hole_31, recess_29, holes_24_25, throttle_41,
    channel_42, recess_32, hole_37, hole_36, recess_17,
    relay_node, side_292, diaphragm_305, shuttle, brake_valve_305, lap_valve_305, feed_305, exhaust_305, from_relay, from_292,
    epk_chamber, epk_breakaway, epk_hole, epk_valve, epk_exhaust,
};

} // namespace

void name_parts(const Distributor483& d, NamedParts& out) {
    out.chambers.insert(out.chambers.end(), {{magistral, d.magistral}, {spool, d.spool}, {working, d.working}, {extra, d.extra},
                                             {cavity, d.cavity}, {cuff, d.cuff}, {ports, d.ports}});
    out.pistons.insert(out.pistons.end(), {{diaphragm, d.diaphragm}, {valve_29, d.valve_29}, {softness, d.softness}, {main_piston, d.main},
                                           {equalising, d.equalising}});
    out.links.insert(out.links.end(),
                     {{branch, d.branch}, {holes_27, d.holes_27}, {plunger, d.plunger}, {hole_21, d.hole_21}, {hole_40, d.hole_40},
                      {hole_41, d.hole_41}, {valve_29_port, d.valve_29_port}, {hole_32, d.hole_32}, {valve_10, d.valve_10},
                      {holes_25, d.holes_25}, {cuff_lip, d.cuff_lip}, {brake_valve, d.brake_valve}, {brake_ports, d.brake_ports},
                      {stem_hole, d.stem_hole}, {extra_channel, d.extra_channel}, {exhaust, d.exhaust}, {hole_44, d.hole_44}});
}

void name_parts(const DriverValve395& v, NamedParts& out) {
    out.chambers.insert(out.chambers.end(), {{reservoir, v.reservoir}, {chamber, v.chamber}, {feed, v.feed}, {stabiliser, v.stabiliser},
                                             {bleed, v.bleed}, {lap, v.lap}});
    out.pistons.insert(out.pistons.end(), {{relay, v.relay}, {feed_valve, v.feed_valve}, {stabiliser_valve, v.stabiliser_valve}});
    out.links.insert(out.links.end(),
                     {{supply, v.supply}, {relay_exhaust, v.exhaust}, {feed_port, v.feed_port}, {running_chamber, v.running_chamber},
                      {hole_g, v.hole_g}, {running_stabiliser, v.running_stabiliser}, {stabiliser_port, v.stabiliser_port},
                      {stabiliser_hole, v.stabiliser_hole}, {release_pipe, v.release_pipe}, {release_chamber, v.release_chamber},
                      {lap_chamber, v.lap_chamber}, {lap_check, v.lap_check}, {slow_service, v.slow_service}, {service, v.service},
                      {emergency_pipe, v.emergency_pipe}, {emergency_chamber, v.emergency_chamber},
                      {emergency_reservoir, v.emergency_reservoir}});
}

void name_parts(const ValveWay& w, NamedParts& out) {
    out.chambers.insert(out.chambers.end(), {{way_main, w.main}, {way_pipe, w.pipe}});
    out.links.insert(out.links.end(), {{way_inlet, w.inlet}, {way_outlet, w.outlet}});
}

void name_parts(const Distributor292& d, NamedParts& out) {
    out.chambers.insert(out.chambers.end(), {{magistral, d.magistral}, {spool, d.spool}, {extra, d.extra}, {chamber_40, d.chamber_40},
                                             {holes_node, d.holes}, {cutoff_node, d.cutoff}, {service_node, d.service},
                                             {extra_way, d.extra_way}, {vent_node, d.vent}, {emergency_node, d.emergency},
                                             {plug_out, d.plug_out}, {recess_node, d.recess}});
    out.pistons.insert(out.pistons.end(), {{piston_292, d.piston}, {main_spool, d.main_spool}, {accelerator_piston, d.accelerator},
                                           {breakaway, d.breakaway}});
    out.links.insert(out.links.end(),
                     {{branch, d.branch}, {holes_5_ring, d.holes_5_ring}, {holes_5_band, d.holes_5_band}, {hole_6, d.hole_6},
                      {hole_22, d.hole_22}, {hole_9, d.extra_hole_9}, {recess_11, d.extra_recess_11}, {vent_recess, d.vent_recess},
                      {hole_15, d.hole_15}, {extra_vent, d.extra_vent}, {service_cutoff, d.service_cutoff},
                      {service_ports, d.service_ports}, {service_end, d.service_end}, {emergency_ports, d.emergency_ports},
                      {hole_34, d.hole_34}, {hole_35, d.hole_35}, {hole_31, d.hole_31}, {recess_29, d.recess_29},
                      {holes_24_25, d.holes_24_25}, {throttle_41, d.throttle_41}, {channel_42, d.channel_42}, {recess_32, d.recess_32},
                      {hole_37, d.hole_37}, {hole_36, d.hole_36}, {recess_17, d.recess_17}});
}

void name_parts(const Evr305& e, NamedParts& out) {
    out.chambers.insert(out.chambers.end(), {{working, e.working}, {relay_node, e.relay}, {side_292, e.side_292}});
    out.pistons.insert(out.pistons.end(), {{diaphragm_305, e.diaphragm}, {shuttle, e.shuttle}});
    out.links.insert(out.links.end(), {{brake_valve_305, e.brake_valve}, {lap_valve_305, e.lap_valve}, {feed_305, e.feed},
                                       {exhaust_305, e.exhaust}, {from_relay, e.from_relay}, {from_292, e.from_292}});
}

void name_parts(const Epk150& e, NamedParts& out) {
    out.chambers.push_back({epk_chamber, e.chamber});
    out.pistons.push_back({epk_breakaway, e.breakaway});
    out.links.insert(out.links.end(), {{epk_exhaust, e.exhaust}, {epk_hole, e.hole}, {epk_valve, e.valve}});
}

std::span<const char* const> part_names() { return {std::begin(names), std::end(names)}; }

} // namespace openrts::pneumatics
