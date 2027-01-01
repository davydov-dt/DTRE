// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/pneumatics/params.hpp>

#include <cmath>
#include <string>

namespace openrts::pneumatics {
namespace {

constexpr Origin P = Origin::passport;
constexpr Origin T = Origin::textbook;
constexpr Origin O = Origin::old_model;
constexpr Origin C = Origin::calibration;

class List {
public:
    List(std::vector<Param>& out, std::string section) : out_(out), prefix_(std::move(section) + ".") {}

    void number(const std::string& key, double& value, const Unit u, const Origin origin, const std::string_view source) {
        out_.push_back({.key = prefix_ + key,
                        .unit = u,
                        .origin = origin,
                        .source = source,
                        .get = [&value, u] { return value / u.si; },
                        .set = [&value, u](const double x) { value = x * u.si; }});
    }
    // A round bore: its diameter (from its area) and its Cd.
    void orifice(const std::string& key, OrificeDef& def, const Origin origin, const std::string_view source,
                 const Origin cd_origin = C, const std::string_view cd_source = "the flows it passes") {
        out_.push_back({.key = prefix_ + key + ".bore",
                        .unit = unit::millimetre,
                        .origin = origin,
                        .source = source,
                        .get = [&def] { return std::sqrt(4.0 * def.area / pi) / millimetre; },
                        .set = [&def](const double x) { def.area = pi * 0.25 * (x * millimetre) * (x * millimetre); }});
        number(key + ".cd", def.discharge, unit::none, cd_origin, cd_source);
    }
    void spring(const std::string& key, Spring& s, const Origin origin, const std::string_view source) {
        number(key + ".rate", s.rate, unit::newton_per_metre, origin, source);
        number(key + ".preload", s.preload, unit::newton, origin, source);
        number(key + ".from", s.from, unit::millimetre, origin, source);
    }

private:
    std::vector<Param>& out_;
    std::string prefix_;
};

void car_params(List& l, CarDef& d) {
    l.number("pipe.bore", d.pipe.diameter, unit::millimetre, P, "1 1/4\", [К] p. 241");
    l.number("pipe.roughness", d.pipe.roughness, unit::millimetre, T, "drawn steel");
    l.number("pipe.cell", d.pipe.cell, unit::metre, C, "the cell's length: convergence (docs/pneumatics.md)");
    l.number("hose.length", d.hose.length, unit::metre, P, "Р17Б, ГОСТ 2593-2009");
    l.number("hose.bore", d.hose.diameter, unit::millimetre, P, "Р17Б, ГОСТ 2593-2009");
    l.number("joint.loss", d.joint_loss, unit::none, C, "ζ of the two end cocks and the heads");
    l.number("joint.obstruction", d.joint_obstruction, unit::kilopascal_second_per_kilogram, O,
             "the old model's joint resistance; testers' steady drop in II (2026-12-10/13)");
    l.number("joint.obstruction_flow", d.joint_obstruction_flow, unit::gram_per_second, O, "the old model's: where it gives way");
    l.number("joint.wear", d.joint_wear, unit::per_leak_squared, O, "the old model's joint_wear; testers 2026-12-13");
    l.number("reservoir", d.reservoir, unit::litre, P, "[К] p. 54");
    l.number("cylinder.bore", d.cylinder.diameter, unit::millimetre, P, "14\", [К] p. 54");
    l.number("cylinder.stroke", d.cylinder.stroke, unit::millimetre, T, "75-125 mm at full service, [К] p. 327");
    l.number("cylinder.dead", d.cylinder.dead, unit::litre, C, "the air behind the piston and in its pipe");
    l.number("cylinder.spring", d.cylinder.spring, unit::newton, T, "the release spring at rest, [К] p. 174");
    l.number("cylinder.spring_rate", d.cylinder.spring_rate, unit::newton_per_metre, C, "0.03-0.04 MPa at the end of the travel, [К] p. 174");
    l.number("cylinder.damping", d.cylinder.damping, unit::damping, C, "the rigging");
}

void parts_params(List& l, CarPartsDef& d) {
    l.orifice("end_cock", d.end_cock, O, "the old model's");
    l.orifice("stop_valve", d.stop_valve, O, "the old model's");
    l.orifice("release_valve", d.release_valve, O, "the old model's");
    l.orifice("accelerator", d.accelerator, O, "the old model's");
    l.orifice("valve_way.inlet", d.valve_way.inlet, C, "with the outlet: 1000 l from 6.0 to 5.0 in 9-12 s in I, 16-20 s in II, the CIS rules; the signaller's valve is on it, [К] p. 117");
    l.orifice("valve_way.outlet", d.valve_way.outlet, C, "with the inlet; a 5 mm leak lowers the pipe by 0.015 MPa at most, the CIS rules; the 367M's channel is narrow, [К] p. 118");
    l.number("valve_way.inlet_volume", d.valve_way.inlet_volume, unit::litre, C, "about 4 m of a 1\" pipe");
    l.number("valve_way.outlet_volume", d.valve_way.outlet_volume, unit::litre, C, "about 2 m of a 1 1/4\" pipe");
}

void vr483_params(List& l, Distributor483Def& d) {
    l.number("magistral", d.magistral, unit::litre, C, "МК with the branch pipe's air");
    l.number("spool", d.spool, unit::litre, P, "4.5 l in the reservoir, 0.9 l in the main part, [К] pp. 140-142");
    l.number("working", d.working, unit::litre, P, "[К] p. 140");
    l.number("extra", d.extra, unit::litre, C, "КДР, \"a small volume\", [К] p. 155");
    l.number("cavity", d.cavity, unit::litre, C, "полость К");
    l.number("between", d.between, unit::litre, C, "the air between two valves in series");
    l.orifice("branch", d.branch, P, "the flange's channel, [К] fig. 132");
    l.number("diaphragm_area", d.diaphragm_area, unit::square_millimetre, C, "spring 9 against the plunger's 0.01-0.025 MPa, [К] p. 155");
    l.number("spring_9", d.spring_9, unit::newton, P, "[К] p. 152");
    l.number("spring_9_rate", d.spring_9_rate, unit::newton_per_metre, C, "-");
    l.number("charge_rate", d.charge_rate, unit::newton_per_metre, C, "the plunger opens at 0.02-0.03 MPa, [К] p. 155");
    l.number("valve_29_area", d.valve_29_area, unit::square_millimetre, C, "opens at ЗК 0.0015 MPa over МК, [К] p. 154");
    l.number("valve_29_spring", d.valve_29_spring, unit::newton, C, "the train position holds against spring 9");
    l.number("valve_29_spring_rate", d.valve_29_spring_rate, unit::newton_per_metre, C, "-");
    l.number("valve_30_spring", d.valve_30_spring, unit::newton, C, "-");
    l.number("valve_30_spring_rate", d.valve_30_spring_rate, unit::newton_per_metre, C, "-");
    l.number("valve_30_lift", d.valve_30_lift, unit::millimetre, P, "[К] p. 154");
    l.number("diaphragm_static_friction", d.diaphragm_static_friction, unit::newton, C, "-");
    l.number("diaphragm_sliding_friction", d.diaphragm_sliding_friction, unit::newton, C, "-");
    l.number("diaphragm_damping", d.diaphragm_damping, unit::damping, C, "-");
    l.number("charge_travel", d.charge_travel, unit::millimetre, P, "11 - 4.5 mm, [К] p. 154");
    l.number("brake_travel", d.brake_travel, unit::millimetre, P, "to seat 4, [К] p. 154");
    l.number("step", d.step, unit::millimetre, P, "valve 29, valve 30, the plunger's valve, [К] p. 154");
    l.orifice("holes_27", d.holes_27, P, "2 × 1 mm, [К] p. 152");
    l.number("holes_27_from", d.holes_27_from, unit::millimetre, C, "with charge_rate");
    l.orifice("plunger", d.plunger, C, "holes 15, 14 (sizes not given), [К] p. 155");
    l.number("plunger_from", d.plunger_from, unit::millimetre, C, "opens before holes 27, [К] p. 155");
    l.orifice("hole_21", d.hole_21, P, "the flat mode, [К] p. 153");
    l.orifice("valve_29", d.valve_29, C, "wide open ЗК down at about 0.004 MPa/s, [К] p. 154");
    l.orifice("hole_32", d.hole_32, P, "0.55 mm before 1980, 0.9 since, [К] p. 152");
    l.orifice("valve_10", d.valve_10, C, "the plunger's valve");
    l.orifice("holes_25", d.holes_25, P, "6 × 2 mm, [К] p. 154");
    l.number("cuff_from", d.cuff_from, unit::millimetre, C, "the diaphragm's travel that frees cuff 26");
    l.number("cuff_cracking", d.cuff_cracking, unit::kilopascal, P, "КДР 0.15-0.20 MPa under МК, [К] p. 155");
    l.number("cuff_band", d.cuff_band, unit::kilopascal, C, "-");
    l.orifice("hole_40", d.hole_40, P, "0.65 mm in 1983, drilled to 0.9, ЦВ-ЦЛ-732 p. 15.5");
    l.number("softness_area", d.softness_area, unit::square_millimetre, C, "opens at ЗК about 0.4 MPa, [К] p. 153");
    l.number("softness_spring", d.softness_spring, unit::newton, P, "[К] p. 152 (35 N on p. 310)");
    l.number("softness_stroke", d.softness_stroke, unit::millimetre, C, "-");
    l.orifice("hole_41", d.hole_41, P, "[К] p. 153", C, "ЗР from 0.40 to 0.45 MPa in 25-45 s, [К] p. 312");
    l.number("check_45", d.check_45, unit::kilopascal, C, "its cracking");
    l.number("main_area", d.main_area, unit::square_millimetre, P, "108 mm, [К] p. 141");
    l.number("stem_area", d.stem_area, unit::square_millimetre, C, "fig. 135's slope, [К] p. 145");
    l.number("main_spring", d.main_spring, unit::newton, P, "spring 6, [К] pp. 141, 311");
    l.number("main_spring_rate", d.main_spring_rate, unit::newton_per_metre, C, "about 7 mm at a fall of 0.04-0.05 MPa, [К] p. 143");
    l.number("main_static_friction", d.main_static_friction, unit::newton, C, "six cuffs on the stem");
    l.number("main_sliding_friction", d.main_sliding_friction, unit::newton, C, "six cuffs on the stem");
    l.number("main_damping", d.main_damping, unit::damping, C, "-");
    l.number("main_stroke", d.main_stroke, unit::millimetre, P, "to its stop at full service, [К] p. 145");
    l.number("equalising_area", d.equalising_area, unit::square_millimetre, C, "fig. 135, [К] p. 145");
    l.number("equalising_static_friction", d.equalising_static_friction, unit::newton, C, "-");
    l.number("equalising_sliding_friction", d.equalising_sliding_friction, unit::newton, C, "-");
    l.number("equalising_damping", d.equalising_damping, unit::damping, C, "-");
    l.number("equalising_stroke", d.equalising_stroke, unit::millimetre, P, "17 mm at full service, [К] p. 145");
    l.number("exhaust_gap", d.exhaust_gap, unit::millimetre, P, "the stem's atmospheric channel, [К] p. 144");
    l.number("brake_lap", d.brake_lap, unit::millimetre, C, "opens at 8 mm, past ЗК's cut from РК (7-8 mm, [К] p. 145)");
    l.number("brake_lift", d.brake_lift, unit::millimetre, C, "until the stem pushes the equalising piston");
    l.number("band", d.band, unit::millimetre, C, "the travel a piston's port opens over");
    l.orifice("exhaust", d.exhaust, P, "holes 24 / 47, [К] p. 143");
    l.orifice("brake_valve", d.brake_valve, C, "ЗР to the ports");
    l.orifice("brake_ports", d.brake_ports, P, "4 + 4 × 3 mm in series, [К] p. 144");
    l.number("brake_ports_close", d.brake_ports_close, unit::millimetre, P, "[К] p. 145");
    l.orifice("stem_hole", d.stem_hole, P, "the slow filling, [К] p. 145");
    l.orifice("extra_channel", d.extra_channel, P, "КДР to ТЦ, [К] p. 144");
    l.number("extra_close", d.extra_close, unit::millimetre, P, "[К] p. 144");
    l.orifice("hole_44", d.hole_44, P, "ЗК to РК, [К] pp. 142, 144");
    l.number("hole_44_close", d.hole_44_close, unit::millimetre, P, "[К] pp. 142, 144");
    const std::string_view springs = "fig. 135; full service 0.14-0.18 / 0.28-0.33 / 0.39-0.45 MPa, [К] p. 145";
    for (std::size_t i = 0; i < d.empty.size(); ++i) l.spring("empty." + std::to_string(i), d.empty[i], C, springs);
    for (std::size_t i = 0; i < d.medium.size(); ++i) l.spring("medium." + std::to_string(i), d.medium[i], C, springs);
    for (std::size_t i = 0; i < d.loaded.size(); ++i) l.spring("loaded." + std::to_string(i), d.loaded[i], C, springs);
}

void vr292_params(List& l, Distributor292Def& d) {
    l.number("reservoir", d.reservoir, unit::litre, O, "the old model's passenger car's ЗР");
    l.number("magistral", d.magistral, unit::litre, C, "М with the branch's air: the piston's 24 mm take 0.15 l of it");
    l.number("spool", d.spool, unit::litre, C, "ЗК, one with the ЗР through hole 22");
    l.number("extra", d.extra, unit::litre, P, "КДР, about 1 l, [К] p. 128");
    l.number("chamber_40", d.chamber_40, unit::litre, C, "over the accelerator's piston");
    l.number("between", d.between, unit::litre, C, "the air between two ports in series");
    l.orifice("edge", d.edge, C, "a spool's or a ring's edge in series with a hole: no restriction of its own");
    l.orifice("branch", d.branch, C, "the branch and filter 12");
    l.number("piston_area", d.piston_area, unit::square_millimetre, T, "F = 64 cm², [К] p. 132");
    l.number("static_friction", d.static_friction, unit::newton, T, "R = 32 N, [К] p. 132; the stand ≤ 45 N, p. 307");
    l.number("sliding_friction", d.sliding_friction, unit::newton, C, "-");
    l.number("damping", d.damping, unit::damping, C, "steps of 0.03-0.08 MPa by formula 38, [К] p. 132");
    l.number("head_travel", d.head_travel, unit::millimetre, P, "band Г seals holes 5 0.5-2 mm short of the sleeve, [К] p. 130");
    l.number("spring_35", d.spring_35, unit::newton, C, "the tail's slow rise leaves it on the cup");
    l.number("spring_35_rate", d.spring_35_rate, unit::newton_per_metre, C, "-");
    l.number("ring_closes", d.ring_closes, unit::millimetre, C, "the piston's ring covers holes 5 and 6");
    l.number("band", d.band, unit::millimetre, C, "the travel a port opens over");
    l.number("buffer_from", d.buffer_from, unit::millimetre, P, "the idle travel and the main spool's 7 mm, [К] pp. 128, 131");
    l.number("buffer_spring", d.buffer_spring, unit::newton, P, "spring 13, [К] p. 132");
    l.number("buffer_rate", d.buffer_rate, unit::newton_per_metre, C, "a full service stays short of the emergency travel");
    l.number("stroke", d.stroke, unit::millimetre, P, "emergency, [К] p. 132");
    l.orifice("holes_5", d.holes_5, P, "3 × 1.25 mm, [К] p. 130", C, "ЗР 0.40 to 0.45 MPa in 15-25 s, [К] p. 308");
    l.orifice("hole_6", d.hole_6, P, "[К] p. 130");
    l.orifice("hole_22", d.hole_22, P, "[К] p. 130");
    l.number("idle_travel", d.idle_travel, unit::millimetre, P, "[К] p. 128");
    l.number("spool_static_friction", d.spool_static_friction, unit::newton, C, "lap 0.01 MPa under the pipe, [К] p. 132; ≤ 60 N with the piston, p. 307");
    l.number("spool_sliding_friction", d.spool_sliding_friction, unit::newton, C, "-");
    l.number("spool_damping", d.spool_damping, unit::damping, C, "-");
    l.number("extra_opens", d.extra_opens, unit::millimetre, C, "recess 11 joins hole 10 to 12-13");
    l.number("service_opens", d.service_opens, unit::millimetre, C, "the cutoff spool shuts 19 early on the way back to lap, [К] p. 132");
    l.number("vent_closes", d.vent_closes, unit::millimetre, C, "КДР's way to hole 15");
    l.number("cutoff_band", d.cutoff_band, unit::millimetre, C, "-");
    l.number("exhaust_closes", d.exhaust_closes, unit::millimetre, C, "recess 17: ТЦ to the air");
    l.number("extra_closes", d.extra_closes, unit::millimetre, C, "the pipe 0.02-0.025 MPa lower from КДР, [К] p. 131");
    l.number("service_from", d.service_from, unit::millimetre, P, "19/21 meet 23 at 5.5-8.5 mm, [К] p. 131");
    l.number("service_to", d.service_to, unit::millimetre, C, "past the service travel");
    l.number("extra_vent_from", d.extra_vent_from, unit::millimetre, C, "the pipe 0.01-0.02 MPa under the ЗР after a full service, [К] p. 132");
    l.number("emergency_from", d.emergency_from, unit::millimetre, C, "recess 20 and holes 7/8 near the stroke's end");
    l.number("spool_band", d.spool_band, unit::millimetre, C, "-");
    l.orifice("hole_9", d.hole_9, P, "[К] fig. 122");
    l.orifice("hole_10", d.hole_10, P, "[К] fig. 122");
    l.orifice("hole_15", d.hole_15, P, "[К] fig. 122");
    l.orifice("extra_vent", d.extra_vent, C, "КДР to the air through 17");
    l.orifice("service", d.service, C, "19, 21, 23, 26: the fill follows the pipe's fall, [К] p. 132");
    l.orifice("holes_7_8", d.holes_7_8, P, "[К] fig. 122");
    l.orifice("holes_24_25", d.holes_24_25, P, "[К] fig. 122");
    l.orifice("recess_17", d.recess_17, P, "30 Ø6, 18, 17, 16, [К] fig. 122");
    l.orifice("hole_34", d.hole_34, P, "К, [К] fig. 122", C, "0.35 MPa in 5-7 s, [К] p. 308");
    l.orifice("hole_35", d.hole_35, P, "Д, [К] fig. 122", C, "0.35 MPa in 12-16 s, [К] p. 308");
    l.orifice("hole_31", d.hole_31, P, "УВ, [К] fig. 122", C, "0.35 MPa in 12-16 s, [К] p. 308");
    l.orifice("recess_32", d.recess_32, P, "К, 18 mm², [К] fig. 122", C, "release 9-12 s, [К] p. 308");
    l.orifice("hole_37", d.hole_37, P, "Д, [К] fig. 122", C, "release 19-24 s, [К] p. 308");
    l.orifice("hole_36", d.hole_36, P, "УВ, [К] fig. 122", C, "release 19-24 s, [К] p. 308");
    l.orifice("recess_29", d.recess_29, C, "К and Д: chamber 40 to 27, 25");
    l.number("accelerator_area", d.accelerator_area, unit::square_millimetre, C, "-");
    l.number("spring_29", d.spring_29, unit::newton, C, "chamber 40 charges to about the pipe, [К] p. 130");
    l.number("spring_29_rate", d.spring_29_rate, unit::newton_per_metre, C, "-");
    l.number("accelerator_free", d.accelerator_free, unit::millimetre, P, "[К] p. 128");
    l.number("accelerator_stroke", d.accelerator_stroke, unit::millimetre, C, "-");
    l.orifice("throttle_41", d.throttle_41, P, "[К] p. 130; 0.8 ± 0.05 on the stand, p. 307");
    l.number("valve_23_area", d.valve_23_area, unit::square_millimetre, C, "-");
    l.number("spring_24", d.spring_24, unit::newton, C, "-");
    l.number("spring_24_rate", d.spring_24_rate, unit::newton_per_metre, C, "-");
    l.number("valve_23_lift", d.valve_23_lift, unit::millimetre, C, "-");
    l.orifice("channel_42", d.channel_42, O, "the old model's accelerator; \"широким каналом 42\", [К] p. 130");
}

void evr305_params(List& l, Evr305Def& d) {
    l.number("working", d.working, unit::litre, P, "РК, [К] p. 190");
    l.number("relay", d.relay, unit::litre, C, "the relay's channel to the switching valve");
    l.number("side_292", d.side_292, unit::litre, C, "the 292's channel to the switching valve");
    l.orifice("brake_valve", d.brake_valve, P, "ВТ's seat, [К] p. 193", C, "0.3 MPa in 2.5-3.5 s, [К] p. 308");
    l.orifice("lap_valve", d.lap_valve, P, "ВП's seat, 1.3 mm (2.0 on the 305-001), [К] p. 194", C, "release 8-10 s (3.5-4.5 s), [К] p. 308");
    l.number("diaphragm_area", d.diaphragm_area, unit::square_millimetre, C, "-");
    l.number("diaphragm_rate", d.diaphragm_rate, unit::newton_per_metre, C, "the rubber's");
    l.number("diaphragm_stroke", d.diaphragm_stroke, unit::millimetre, T, "±2.5 mm, [К] p. 308");
    l.number("lap_gap", d.lap_gap, unit::millimetre, C, "from the middle to either valve");
    l.number("feed_spring", d.feed_spring, unit::newton, C, "spring 3");
    l.number("feed_spring_rate", d.feed_spring_rate, unit::newton_per_metre, C, "-");
    l.number("band", d.band, unit::millimetre, C, "-");
    l.orifice("feed", d.feed, C, "the cylinder follows РК up");
    l.orifice("exhaust", d.exhaust, C, "the cylinder follows РК down");
    l.number("shuttle_area", d.shuttle_area, unit::square_millimetre, C, "-");
    l.number("shuttle_travel", d.shuttle_travel, unit::millimetre, C, "-");
    l.orifice("seat", d.seat, C, "the switching valve's either seat");
}

void valve395_params(List& l, DriverValve395Def& d) {
    l.number("reservoir", d.reservoir, unit::litre, P, "[К] p. 90");
    l.number("reservoir_wall", d.reservoir_heat.conductance, unit::watt_per_kelvin, C, "VA's time; the УР's rise on lap after V");
    l.number("chamber", d.chamber, unit::litre, C, "the plateau while the УР charges (hardly sensitive)");
    l.orifice("hole_g", d.hole_g, P, "[К] pp. 99-100; II charging, 30-40 s");
    l.orifice("release_pipe", d.release_pipe, T, "I: main reservoir to the pipe, [К] p. 98");
    l.orifice("release_chamber", d.release_chamber, P, "I: hole 2, [К] p. 101");
    l.orifice("running_chamber", d.running_chamber, C, "II: the feed valve to УК (not limiting)");
    l.orifice("running_stabiliser", d.running_stabiliser, C, "II: УК to the stabiliser (not limiting)");
    l.orifice("lap_chamber", d.lap_chamber, P, "III: hole 9, [К] p. 101");
    l.orifice("lap_check", d.lap_check, P, "III: канал К, [К] p. 101");
    l.number("lap_cracking", d.lap_cracking, unit::kilopascal, C, "III feeds no leak");
    l.number("lap_band", d.lap_band, unit::kilopascal, C, "-");
    l.orifice("slow_service", d.slow_service, P, "VA: hole 22, countersunk to 1.5 mm, [К] p. 103", C, "VA 15-20 s");
    l.orifice("service", d.service, P, "V: choke 8, [К] p. 102", C, "V: the pipe from 5.0 to 4.0 in 4-5 s, 3508 8.3.28.6");
    l.orifice("emergency_pipe", d.emergency_pipe, O, "VI: channel 16 (Ат1); ПТО-2014: 5.0 to 2.5 in at most 3 s");
    l.orifice("emergency_chamber", d.emergency_chamber, P, "VI: Ат2, [К] p. 101");
    l.orifice("emergency_reservoir", d.emergency_reservoir, Origin::tester,
              "VI: УР3, УР4, hole 9 (4 mm) and channel 16 in series, [К] p. 103; testers: the УР from 5 to 0 in 40-45 s");
    l.number("piston", d.piston, unit::millimetre, P, "the equalising piston's bush, 3508 table 8.9");
    l.number("piston_static_friction", d.piston_static_friction, unit::newton, C, "at most 39 N, 3508 8.3.10, and the leak norms; above the sliding one it jerks");
    l.number("piston_sliding_friction", d.piston_sliding_friction, unit::newton, C, "at most 39 N, 3508 8.3.10, and the leak norms");
    l.number("piston_damping", d.piston_damping, unit::damping, C, "-");
    l.number("supply_spring", d.supply_spring, unit::newton, P, "the supply valve's, 111.8 +- 11.2 N, 3508 table 8.10");
    l.number("supply_spring_rate", d.supply_spring_rate, unit::newton_per_metre, P, "40 mm free, 19 mm under that load, 3508 table 8.10");
    l.number("supply_seat", d.supply_seat, unit::millimetre, P, "18 mm, 3508 table 8.9; [К] fig. 80");
    l.number("supply_tail", d.supply_tail, unit::millimetre, T, "measured on [К] fig. 80: 12.4-13.6 mm");
    l.number("supply_port", d.supply_port, unit::millimetre, T, "about 80 mm², [К] p. 98");
    l.number("supply_cd", d.supply_cd, unit::none, C, "a sharp-edged opening's; with the way, the CIS rules' throughput");
    l.number("supply_stroke", d.supply_stroke, unit::millimetre, P, "2.01-3.03 mm, 3508 table 8.9");
    l.number("exhaust_port", d.exhaust_port, unit::millimetre, T, "the hollow valve's bore, measured on [К] fig. 80");
    l.number("exhaust_seat", d.exhaust_seat, unit::millimetre, T, "the same bore");
    l.number("exhaust_stroke", d.exhaust_stroke, unit::millimetre, P, "4.5-6.09 mm, 3508 table 8.9");
    l.number("charging", d.charging, unit::kgf, T, "the train's charging pressure, [К] p. 342; ПТО-2014");
    l.number("feed_diaphragm", d.feed_diaphragm, unit::millimetre, P, "[К] p. 98");
    l.number("feed_spring", d.feed_spring, unit::newton_per_metre, C, "sensitivity 0.005 MPa, [К] p. 100; the plateau's height");
    l.number("feed_friction", d.feed_friction, unit::newton, C, "at rest and moving");
    l.number("feed_damping", d.feed_damping, unit::damping, C, "-");
    l.number("feed_port", d.feed_port, unit::millimetre, C, "the plateau's height");
    l.number("feed_seat", d.feed_seat, unit::millimetre, C, "-");
    l.number("feed_stroke", d.feed_stroke, unit::millimetre, P, "0.8 mm, at least 0.5, 3508 table 8.9");
    l.number("feed_volume", d.feed_volume, unit::litre, C, "-");
    l.number("stabiliser", d.stabiliser, unit::kgf, C, "С1's pressure: the overcharge norms");
    l.number("stabiliser_diaphragm", d.stabiliser_diaphragm, unit::millimetre, P, "[К] p. 98");
    l.number("stabiliser_spring", d.stabiliser_spring, unit::newton_per_metre, C, "-");
    l.number("stabiliser_damping", d.stabiliser_damping, unit::damping, C, "-");
    l.number("stabiliser_port", d.stabiliser_port, unit::millimetre, C, "-");
    l.number("stabiliser_seat", d.stabiliser_seat, unit::millimetre, C, "-");
    l.number("stabiliser_stroke", d.stabiliser_stroke, unit::millimetre, P, "0.8 mm, at least 0.5, 3508 table 8.9");
    l.orifice("stabiliser_hole", d.stabiliser_hole, P, "С2, [К] p. 98");
    l.number("stabiliser_volume", d.stabiliser_volume, unit::litre, C, "-");
}

void epk150_params(List& l, Epk150Def& d) {
    l.number("piston", d.piston, unit::millimetre, T, "measured on [К] fig. 190");
    l.number("stroke", d.stroke, unit::millimetre, P, "6-9 mm, [К] p. 307");
    l.number("closing", d.closing, unit::kgf, P, "0.15 +0.05 -0.02 MPa, [К] pp. 230, 307");
    l.number("spring_rate", d.spring_rate, unit::newton_per_metre, T, "spring 4 by its wire, diameter and turns on [К] fig. 190");
    l.number("friction", d.friction, unit::newton, C, "the cuff's");
    l.number("damping", d.damping, unit::damping, C, "-");
    l.number("chamber", d.chamber, unit::litre, C, "over the piston, by [К] fig. 190");
    l.orifice("hole", d.hole, P, "М, 0.8 ± 0.05 mm, [К] p. 307");
    l.orifice("valve", d.valve, C, "valve 7: wide against hole М");
    l.number("seat", d.seat, unit::millimetre, T, "measured on [К] fig. 190");
    l.number("port", d.port, unit::millimetre, T, "the channel, the seat round its nut and the outlet in series, measured on [К] fig. 190");
}

} // namespace

std::vector<Param> parameters(DeviceSet& set) {
    std::vector<Param> out;
    out.reserve(256);
    {
        List l(out, "car");
        car_params(l, set.car);
    }
    {
        List l(out, "parts");
        parts_params(l, set.parts);
    }
    {
        List l(out, "vr483");
        vr483_params(l, set.vr483);
    }
    {
        List l(out, "vr292");
        vr292_params(l, set.vr292);
    }
    {
        List l(out, "evr305");
        evr305_params(l, set.evr305);
    }
    {
        List l(out, "valve395");
        valve395_params(l, set.valve395);
    }
    {
        List l(out, "epk150");
        epk150_params(l, set.epk150);
    }
    return out;
}

} // namespace openrts::pneumatics
