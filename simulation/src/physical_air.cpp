// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "physical_air.hpp"

#include <openrts/pneumatics/car.hpp>
#include <openrts/pneumatics/distributor_292.hpp>
#include <openrts/pneumatics/distributor_483.hpp>
#include <openrts/pneumatics/driver_valve_395.hpp>
#include <openrts/pneumatics/epk_150.hpp>
#include <openrts/pneumatics/evr_305.hpp>
#include <openrts/pneumatics/inspect.hpp>
#include <openrts/pneumatics/network.hpp>
#include <openrts/pneumatics/params.hpp>
#include <openrts/simulation/auto_mode.hpp>
#include <openrts/simulation/pneumatic_devices.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <iterator>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>

namespace openrts::simulation::detail {

namespace pn = openrts::pneumatics;
using Record = PhysicalAir::Record;

namespace {

// The cars' air is in atm over the atmosphere (kgf/cm², the 1 atm outside
// as the realistic air takes it); the network's in absolute Pa.
constexpr double atm = 98066.5;
constexpr double outside = pn::standard_atmosphere;
double absolute(const float gauge) { return outside + static_cast<double>(gauge) * atm; }
float gauge(const double pressure) { return static_cast<float>((pressure - outside) / atm); }

// The distributors that work as in the realistic air take sub-steps of
// at most this, s (their quick service and thresholds; the network takes
// its own inside each): fine where a car's (a 292, a 305, a script, the
// auto mode), coarse where only the engines' (bench: 28 against 18 us per
// car per step for a 71-car freight train).
constexpr float fine_substep = 0.005f;
constexpr float coarse_substep = 0.0125f;
// A pipe below this is past any service application (a full one leaves
// 3.5-3.9 atm from 5.0-5.4): a 483 of parts counts in emergency, atm.
constexpr float below_full_service = 3.0f;

float car_length(const CarState& car) {
    return car.definition && car.definition->length > 1.0f ? car.definition->length : 14.0f;
}

void report_once(const std::string& message) {
    static std::mutex mutex;
    static std::set<std::string> reported;
    const std::lock_guard lock(mutex);
    if (reported.insert(message).second) std::cerr << message << '\n';
}

bool has_brakes(const CarState& car) { return car.definition && (car.definition->brakes.system & 5) != 0; }
bool is_engine(const CarState& car) { return car.definition && car.definition->engine.has_value(); }

// The 483 of parts: a freight car's own (no engine's, whose distributor
// feeds its 254; no script, no auto mode).
bool parts_483(const CarState& car, const Record& record, const AirInputs& inputs) {
    if (!has_brakes(car) || is_engine(car)) return false;
    if (distributor_kind(*car.definition) != DistributorKind::vr483) return false;
    if (record.air.script && car.definition->brakes.distributor == formats::BrakeDistributor::inferred) return false;
    if (inputs.auto_mode && auto_mode_fitted(*car.definition)) return false;
    return true;
}

// The 292 (with a 305 or not) of parts: a passenger car's own, as the 483.
bool parts_292(const CarState& car, const Record& record, const AirInputs& inputs) {
    if (!has_brakes(car) || is_engine(car)) return false;
    const auto kind = distributor_kind(*car.definition);
    if (kind != DistributorKind::vr292 && !is_evr305(kind)) return false;
    if (record.air.script && car.definition->brakes.distributor == formats::BrakeDistributor::inferred) return false;
    if (inputs.auto_mode && auto_mode_fitted(*car.definition)) return false;
    return true;
}

pn::Plug292 plug_of(const DistributorPlug plug) {
    switch (plug) {
    case DistributorPlug::long_train: return pn::Plug292::long_train;
    case DistributorPlug::no_accelerator: return pn::Plug292::no_accelerator;
    default: return pn::Plug292::short_train;
    }
}

// The 305's valves by the line (the realistic air's step_ep_chamber):
// not wired, the valves let go; the 395's command; or a DLL's target the
// РК (`working`, atm) is kept at, within a band. The РК goes no higher than
// a full service's cylinder, as in the realistic air (testers: the ЭПТ held
// applying never takes the cylinders to the pipe's charge): there the brake
// valve lets go and the lap valve holds it.
pn::Evr305Command ep_command_of(const CarState& car, const float working) {
    if (!(car.definition->brakes.system & 2)) return pn::Evr305Command::release;
    const float full = distributor_full_cylinder(distributor_kind(*car.definition), effective_load(car.distributor.load, car.definition->mass));
    switch (car.ep_command) {
    case EpCommand::apply: return working < full ? pn::Evr305Command::brake : pn::Evr305Command::lap;
    case EpCommand::hold: return pn::Evr305Command::lap;
    case EpCommand::release: return pn::Evr305Command::release;
    default: break;
    }
    if (car.ep < 0.0f) return pn::Evr305Command::release;
    constexpr float band = 0.03f; // atm
    const float target = (std::min)(car.ep, full);
    if (working < target - band) return pn::Evr305Command::brake;
    if (working > target + band) return pn::Evr305Command::release;
    return pn::Evr305Command::lap;
}

// An engine with a controller: its ЭПК's exhaust on the pipe (its valve
// on the pipe or not, as in the realistic air).
bool controlled(const std::size_t i, const CarState& car, const AirInputs& inputs) {
    return is_engine(car) && inputs.has_controller && i < inputs.has_controller->size() && (*inputs.has_controller)[i] &&
           inputs.demands && i < inputs.demands->size();
}

bool works_pipe(const std::size_t i, const CarState& car, const AirInputs& inputs) {
    return controlled(i, car, inputs) && (*inputs.demands)[i].equalising >= 0.0f;
}

pn::LoadMode483 load_mode(const CarState& car) {
    switch (effective_load(car.distributor.load, car.definition ? car.definition->mass : 60000.0f)) {
    case DistributorLoad::empty:
        return pn::LoadMode483::empty;
    case DistributorLoad::medium:
        return pn::LoadMode483::medium;
    default:
        return pn::LoadMode483::loaded;
    }
}

// The valve of parts keeps its УР itself, its handle where the controller
// has it (ValvePosition's order is Handle395's).
bool own_reservoir(const EngineDemands& d) { return d.valve_395 >= 0 && d.valve_395 < static_cast<int>(pn::Handle395::count); }

// The УР it starts from (its controller's else: with the space over the
// piston in it, what the relay follows).
float reservoir_of(const EngineDemands& d) { return own_reservoir(d) ? d.valve_395_reservoir : d.equalising; }

// Else what the relay is to do after the УР its controller keeps.
pn::Handle395 handle_for(const EngineDemands& d) {
    if (own_reservoir(d)) return static_cast<pn::Handle395>(d.valve_395);
    if (d.emergency) return pn::Handle395::emergency;
    if (d.pipe_direct) return pn::Handle395::release;
    if (!d.pipe_feed) return pn::Handle395::lap;
    return pn::Handle395::lap_feed;
}

} // namespace

struct PhysicalAir::Built {
    pn::Network net;
    pn::NodeId air{};
    // The device data it was built with (pneumatic_devices.hpp).
    std::shared_ptr<const pn::DeviceSet> devices;
    pn::Distributor483Def def483;
    pn::Distributor292Def def292;
    struct Car {
        pn::CarDef def;
        pn::Car parts;
        bool parts_483 = false;
        bool parts_292 = false; // with a 305 when has_305
        bool has_305 = false;
        pn::Distributor292 d292;
        pn::Evr305 e305;
        pn::Plug292 plug = pn::Plug292::short_train;
        double pipe_volume{}; // m³, every cell
        pn::LinkId front_vent{}, back_vent{}, stop{}, release{}, accelerator{};
        bool has_accelerator = false;
        pn::LoadMode483 load = pn::LoadMode483::loaded;
        pn::ReleaseMode483 release_mode = pn::ReleaseMode483::flat;
        // The driver's valve at an engine working the pipe.
        bool valve = false;
        pn::NodeId main{};
        double main_volume{};
        pn::ValveWay way; // from the main reservoir to the valve, from it to the pipe
        pn::DriverValve395 valve395;
        bool own_reservoir = false; // this step: it keeps its УР itself
        double charging = 0.0;      // kgf/cm², what its feed valve is set to
        double removal = 100.0;     // s for 0.2 kgf/cm² of overcharge, what its stabiliser is set to
        bool epk_fitted = false;
        pn::Epk150 epk;
        float main_set{}; // atm the main reservoir was set to this step
        const formats::WagonDefinition* definition = nullptr;
        // The car and what of its description the network was built from:
        // the same car with another description (its data set from Luau,
        // car_data.hpp, points it at a copy of its own) keeps the network
        // while these stay.
        CarId id{};
        float length{};
        bool braked = false, engine = false;
        DistributorKind kind{};
        // Its own part of the network (Record::part) and what it is made of.
        pn::Network::Mark begin, end;
        std::uint32_t makeup{};
    };
    std::vector<Car> cars;
    std::vector<pn::LinkId> joints;
    bool fine = false; // a car's distributor as in the realistic air: fine_substep
};

PhysicalAir::PhysicalAir() = default;
PhysicalAir::~PhysicalAir() = default;
PhysicalAir::PhysicalAir(PhysicalAir&&) noexcept = default;
PhysicalAir& PhysicalAir::operator=(PhysicalAir&&) noexcept = default;

void PhysicalAir::reset(const std::vector<CarState>& cars) {
    records_.assign(cars.size(), {});
    built_.reset();
    pending_.clear();
    for (std::size_t i = 0; i < cars.size(); ++i) {
        auto& a = records_[i].air;
        if (cars[i].definition) a.type = distributor_kind(*cars[i].definition);
        a.reference = cars[i].pipe;
        a.spool = cars[i].pipe;
        a.last_pipe = cars[i].pipe;
        a.chamber = cars[i].pipe;
        const auto* definition = cars[i].definition;
        if (!definition || definition->brakes.distributor_script.empty()) continue;
        if (definition->brakes.distributor_source.empty()) {
            report_once("brakes: " + definition->name + ": " + definition->brakes.distributor_error);
            continue;
        }
        std::string error;
        a.script = ScriptDistributor::load(definition->brakes.distributor_source, definition->brakes.distributor_script, error);
        if (!a.script) report_once("brakes: " + definition->name + ": " + error);
    }
}

void PhysicalAir::build(const std::vector<CarState>& cars, const AirInputs& inputs) {
    auto b = std::make_unique<Built>();
    auto& net = b->net;
    b->air = net.add_atmosphere();
    b->devices = device_data();
    const auto& devices = *b->devices;
    b->def483 = devices.vr483;
    b->def292 = devices.vr292;
    const std::size_t n = cars.size();
    b->cars.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto& car = cars[i];
        auto& rec = records_[i];
        auto& c = b->cars[i];
        c.definition = car.definition;
        c.id = car.id;
        c.length = car_length(car);
        c.braked = has_brakes(car);
        c.engine = is_engine(car);
        if (car.definition) c.kind = distributor_kind(*car.definition);
        c.begin = net.mark();
        c.def = devices.car;
        c.def.length = car_length(car);
        pn::PipeDef pipe = c.def.pipe;
        pipe.length = (std::max)(c.def.length - 2.0 * c.def.hose.length, 1.0);
        c.parts.pipe = net.add_pipe(pipe, absolute(car.pipe));
        c.front_vent = pn::open_end(net, c.parts, false, b->air, devices.parts.end_cock);
        c.back_vent = pn::open_end(net, c.parts, true, b->air, devices.parts.end_cock);
        c.stop = net.add_orifice(c.parts.tee(), b->air, devices.parts.stop_valve, 0.0);
        c.parts_483 = parts_483(car, rec, inputs);
        if (c.parts_483) {
            c.parts.reservoir = net.add_volume(c.def.reservoir, absolute(car.auxiliary));
            c.parts.cylinder = pn::add_cylinder(net, b->air, c.def.cylinder, absolute(car.cylinder));
            c.parts.has_distributor = true;
            c.load = load_mode(car);
            c.release_mode = car.distributor.mountain ? pn::ReleaseMode483::mountain : pn::ReleaseMode483::flat;
            const float spool = rec.spool >= 0.0f ? rec.spool : car.pipe;
            const float working = rec.working >= 0.0f ? rec.working : car.control;
            pn::Distributor483Pose pose;
            if (rec.posed) pose = {rec.pose[0], rec.pose[1], rec.pose[2], rec.pose[3], rec.pose[4]};
            c.parts.distributor = pn::add_distributor_483(net, c.parts.tee(), c.parts.reservoir, c.parts.cylinder.chamber, b->air, b->def483,
                                                          absolute(spool), absolute(working), c.load, c.release_mode, rec.posed ? &pose : nullptr);
            c.release = net.add_orifice(c.parts.distributor.working, b->air, devices.parts.release_valve, 0.0);
        } else if ((c.parts_292 = parts_292(car, rec, inputs))) {
            const auto kind = distributor_kind(*car.definition);
            rec.air.type = kind;
            c.parts.reservoir = net.add_volume(b->def292.reservoir, absolute(car.auxiliary));
            c.parts.cylinder = pn::add_cylinder(net, b->air, c.def.cylinder, absolute(car.cylinder));
            c.plug = plug_of(car.distributor.plug);
            const auto& a = rec.air;
            // Where its pistons stood, or as the realistic air left it: at
            // lap braked, at the stroke's end in emergency.
            pn::Distributor292Pose pose;
            pn::Evr305Pose pose305;
            if (rec.posed_292) {
                pose = {rec.pose_292[0], rec.pose_292[1], rec.pose_292[2], rec.pose_292[3]};
                pose305 = {rec.pose_292[4], rec.pose_292[5]};
            } else if (a.emergency) {
                pose.piston = b->def292.stroke;
                pose.main_spool = b->def292.stroke - b->def292.idle_travel;
            } else if (a.braking) {
                pose = pn::lap_pose(b->def292);
            }
            if (!rec.posed_292) pose305.shuttle = (a.ep_side ? 1.0 : -1.0) * devices.evr305.shuttle_travel;
            pn::NodeId side = c.parts.cylinder.chamber;
            c.has_305 = is_evr305(kind);
            if (c.has_305) {
                pn::Evr305Def def305 = devices.evr305;
                if (kind == DistributorKind::evr305_001) def305.lap_valve = pn::OrificeDef::bore(2.0 * pn::millimetre, def305.lap_valve.discharge);
                def305.brake_valve.area *= std::clamp(static_cast<double>(car.ep_fill), 0.5, 1.5); // the train's scatter
                const float working = rec.ep_working >= 0.0f ? rec.ep_working : (std::max)(car.ep_pressure, 0.0f);
                c.e305 = pn::add_evr_305(net, c.parts.reservoir, c.parts.cylinder.chamber, b->air, def305, absolute(working), &pose305);
                side = c.e305.side_292;
            }
            const float chamber_40 = rec.chamber_40 >= 0.0f ? rec.chamber_40 : car.pipe;
            const float extra = rec.extra >= 0.0f ? rec.extra : (a.braking ? car.pipe : 0.0f);
            c.d292 = pn::add_distributor_292(net, c.parts.tee(), c.parts.reservoir, side, b->air, b->def292, absolute(chamber_40), absolute(extra),
                                             c.plug, rec.posed_292 || a.braking || a.emergency ? &pose : nullptr);
            // Its release valve lets the ЗР out (Крылов p. 133).
            c.release = net.add_orifice(c.parts.reservoir, b->air, devices.parts.release_valve, 0.0);
        } else if (has_brakes(car)) {
            rec.air.type = distributor_kind(*car.definition);
            c.has_accelerator = rec.air.type != DistributorKind::vr483;
            if (c.has_accelerator) c.accelerator = net.add_orifice(c.parts.tee(), b->air, devices.parts.accelerator, 0.0);
            if (!is_engine(car)) b->fine = true;
        }
        if (works_pipe(i, car, inputs)) {
            c.valve = true;
            c.main_volume = main_reservoir_volume(*car.definition->engine);
            c.main = net.add_volume(c.main_volume, absolute(car.main_reservoir));
            const auto& d = (*inputs.demands)[i];
            c.way = pn::add_valve_way(net, c.main, c.parts.tee(), devices.parts.valve_way);
            c.valve395 = pn::add_driver_valve_395(net, c.way.main, c.way.pipe, b->air, devices.valve395, absolute(reservoir_of(d)), handle_for(d));
            c.charging = devices.valve395.charging;
        }
        if (controlled(i, car, inputs)) {
            c.epk_fitted = true;
            c.epk = pn::add_epk_150(net, c.parts.tee(), b->air, devices.epk150);
        }
        c.end = net.mark();
        c.makeup = (c.parts_483 ? 1u : 0u) | (c.parts_292 ? 2u : 0u) | (c.has_305 ? 4u : 0u) | (c.valve ? 8u : 0u) | (c.epk_fitted ? 16u : 0u) |
                   (c.has_accelerator ? 32u : 0u) | (static_cast<std::uint32_t>(c.kind) << 8);
    }
    b->joints.resize(n > 0 ? n - 1 : 0);
    for (std::size_t i = 0; i + 1 < n; ++i) b->joints[i] = pn::couple_cars(net, b->cars[i].parts, b->cars[i].def, b->cars[i + 1].parts, b->cars[i + 1].def);
    // Each car's pipe with its share of the hoses the joints put in its end cells.
    for (auto& c : b->cars) {
        c.pipe_volume = 0.0;
        for (const auto cell : c.parts.pipe.cells) c.pipe_volume += net.volume(cell);
    }
    // A saved game's network as it stood (another makeup: the cars' own air).
    if (!pending_.empty()) {
        if (!net.set_state(pending_)) report_once("brakes: the physical air's saved network does not fit the train; built from the cars' air");
        pending_.clear();
    } else {
        // Each car's own part as it stood in the network before this one
        // (keep_parts): its makeup the same, it goes on where it was.
        for (std::size_t i = 0; i < n; ++i) {
            const auto& rec = records_[i];
            const auto& c = b->cars[i];
            if (!rec.part.empty() && rec.part_makeup == c.makeup)
                (void)net.set_part_state(c.begin, c.end, rec.part, c.parts.pipe.cells.size(), rec.part_turned);
        }
    }
    for (auto& rec : records_) {
        rec.part.clear();
        rec.part_turned = false;
    }
    built_ = std::move(b);
}

void PhysicalAir::keep_parts() {
    if (!built_ || built_->cars.size() != records_.size()) return;
    for (std::size_t i = 0; i < records_.size(); ++i) {
        const auto& c = built_->cars[i];
        records_[i].part = built_->net.part_state(c.begin, c.end);
        records_[i].part_makeup = c.makeup;
        records_[i].part_turned = false;
    }
}

void PhysicalAir::step(std::vector<CarState>& cars, const AirInputs& inputs, const float dt) {
    const std::size_t n = cars.size();
    if (records_.size() != n) reset(cars);
    if (n == 0) return;
    clock_ += dt;
    // Built again when a car's makeup changed under it.
    bool rebuild = !built_ || built_->cars.size() != n;
    for (std::size_t i = 0; !rebuild && i < n; ++i) {
        auto& c = built_->cars[i];
        // The same car with another description (its data set from Luau):
        // the network stays while what it was built from is the same. The
        // old description may be gone by now: only what was noted of it is
        // compared.
        if (c.definition != cars[i].definition && cars[i].definition && c.id.valid() && c.id == cars[i].id && c.length == car_length(cars[i]) &&
            c.braked == has_brakes(cars[i]) && c.engine == is_engine(cars[i]) && c.kind == distributor_kind(*cars[i].definition) &&
            (!c.valve || !cars[i].definition->engine || c.main_volume == main_reservoir_volume(*cars[i].definition->engine)))
            c.definition = cars[i].definition;
        rebuild = c.definition != cars[i].definition || c.parts_483 != parts_483(cars[i], records_[i], inputs) ||
                  c.parts_292 != parts_292(cars[i], records_[i], inputs) || c.valve != works_pipe(i, cars[i], inputs) ||
                  c.epk_fitted != controlled(i, cars[i], inputs);
    }
    if (rebuild) {
        keep_parts();
        build(cars, inputs);
    }
    auto& b = *built_;
    auto& net = b.net;
    const auto& demands = *inputs.demands;

    // What the hands and the controllers set for this step.
    for (std::size_t i = 0; i < n; ++i) {
        auto& car = cars[i];
        auto& c = b.cars[i];
        const bool front_open = (car.pipe_ends & pipe_hose_front) && !(car.pipe_ends & pipe_cock_front);
        const bool rear_open = (car.pipe_ends & pipe_hose_rear) && !(car.pipe_ends & pipe_cock_rear);
        net.set_opening(c.front_vent, front_open ? 1.0 : 0.0);
        net.set_opening(c.back_vent, rear_open ? 1.0 : 0.0);
        // The pipe opened at the engine with the handle elsewhere (ЭТ, the
        // combined valve, a DLL's vent) as a stop valve opens it.
        const bool vented = c.valve && demands[i].emergency && own_reservoir(demands[i]) && handle_for(demands[i]) != pn::Handle395::emergency;
        net.set_opening(c.stop, (car.valves & valve_emergency) || vented ? 1.0 : 0.0);
        if (c.parts_483) {
            net.set_opening(c.release, (car.valves & valve_release) ? 1.0 : 0.0);
            const auto load = load_mode(car);
            if (load != c.load) pn::set_load_mode(net, c.parts.distributor, b.def483, c.load = load);
            const auto release = car.distributor.mountain ? pn::ReleaseMode483::mountain : pn::ReleaseMode483::flat;
            if (release != c.release_mode) pn::set_release_mode(net, c.parts.distributor, c.release_mode = release);
        }
        if (c.parts_292) {
            net.set_opening(c.release, (car.valves & valve_release) ? 1.0 : 0.0);
            const auto plug = plug_of(car.distributor.plug);
            if (plug != c.plug) pn::set_plug(net, c.d292, c.plug = plug);
        }
        if (c.valve) {
            const auto& d = demands[i];
            pn::set_handle(net, c.valve395, handle_for(d));
            c.own_reservoir = own_reservoir(d);
            if (c.own_reservoir) {
                const auto& def = b.devices->valve395;
                auto& rec = records_[i];
                if (d.valve_395_reservoir != rec.equalising) {
                    // Set by the controller's side (a start, a УР it kept until now).
                    net.set_pressure(c.valve395.reservoir, absolute(d.valve_395_reservoir));
                    net.set_pressure(c.valve395.chamber, absolute(d.valve_395_reservoir));
                }
                if (const double charging = d.valve_395_charging; charging != c.charging) pn::set_charging(net, c.valve395, def, c.charging = charging);
                // The player's time of an overcharge's removal (100 s: the
                // valve's own data).
                if (const double seconds = std::clamp(static_cast<double>(overcharge_removal_seconds()), 50.0, 200.0); seconds != c.removal)
                    pn::set_stabiliser(net, c.valve395, def, pn::stabiliser_setting(def, 100.0 / (c.removal = seconds)));
            }
            c.main_set = car.main_reservoir;
            net.set_pressure(c.main, absolute(car.main_reservoir));
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (b.cars[i].epk_fitted) pn::set_tripped(net, b.cars[i].epk, demands[i].epk_vent);
    }
    for (std::size_t i = 0; i + 1 < n; ++i) {
        net.set_opening(b.joints[i], inputs.joined[i] ? 1.0 : 0.0);
        // The joint's obstruction by the two cars' wear (the brakes'
        // condition may change at any time).
        const auto& front = b.cars[i].def;
        const auto& back = b.cars[i + 1].def;
        net.set_obstruction(b.joints[i], pn::joint_obstruction(front, cars[i].wear.pipe_leak, back, cars[i + 1].wear.pipe_leak),
                            0.5 * (front.joint_obstruction_flow + back.joint_obstruction_flow));
    }
    for (auto& car : cars) car.distributor_discharge = false;

    const int steps = (std::max)(1, static_cast<int>(std::ceil(dt / (b.fine ? fine_substep : coarse_substep))));
    const float h = dt / static_cast<float>(steps);
    for (int s = 0; s < steps; ++s) {
        // A driver's valve whose controller keeps the УР: the relay after it
        // (in I the space over the piston fills from the main reservoir
        // itself). One that keeps its own: only the УР's leaks (its wear's).
        for (std::size_t i = 0; i < n; ++i) {
            const auto& c = b.cars[i];
            if (!c.valve) continue;
            const auto& d = demands[i];
            if (own_reservoir(d)) {
                if (inputs.equalising_leak > 0.0f) {
                    const float ur = gauge(net.pressure(c.valve395.reservoir));
                    if (ur > 0.0f) net.set_pressure(c.valve395.reservoir, absolute(ur - inputs.equalising_leak / 60.0f * (ur / 5.0f) * h));
                }
                continue;
            }
            net.set_pressure(c.valve395.reservoir, absolute(d.equalising));
            if (!d.pipe_direct) net.set_pressure(c.valve395.chamber, absolute(d.equalising));
        }
        net.advance(h);
        for (std::size_t i = 0; i < n; ++i) {
            auto& car = cars[i];
            auto& c = b.cars[i];
            auto& rec = records_[i];
            // The pipe's leaks (its wear's), from every cell; the file's
            // TrainPipeLeakRate not, as in RTS (realistic_air.cpp).
            float leak = 0.0f;
            const float p_tee = gauge(net.pressure(c.parts.tee()));
            if (car.wear.pipe_leak > 0.0f) leak += car.wear.pipe_leak / 60.0f * (p_tee / 5.0f);
            if (leak > 0.0f) {
                for (const auto cell : c.parts.pipe.cells) {
                    const float p = gauge(net.pressure(cell));
                    if (p > 0.0f) net.set_pressure(cell, absolute((std::max)(p - leak * h, 0.0f)));
                }
            }
            if (c.parts_483 || c.parts_292) {
                // Its cylinder leaks (wear); the 483 keeps it filled from its ЗР.
                if (car.wear.cylinder_leak > 0.0f) {
                    const float cyl = gauge(net.pressure(c.parts.cylinder.chamber));
                    if (cyl > 0.0f)
                        net.set_pressure(c.parts.cylinder.chamber, absolute((std::max)(cyl - car.wear.cylinder_leak / 60.0f * (cyl / 3.8f) * h, 0.0f)));
                }
                // Its ЗР leaks (wear, testers 2026-12-18), as its pressure drives it.
                if (car.wear.auxiliary_leak > 0.0f) {
                    const float zr = gauge(net.pressure(c.parts.reservoir));
                    if (zr > 0.0f)
                        net.set_pressure(c.parts.reservoir, absolute((std::max)(zr - car.wear.auxiliary_leak / 60.0f * (zr / 5.0f) * h, 0.0f)));
                }
            }
            if (c.parts_483) continue;
            if (c.parts_292) {
                const auto& d = c.d292;
                if (c.has_305) pn::set_command(net, c.e305, ep_command_of(car, gauge(net.pressure(c.e305.working))));
                // Its extra discharge into КДР (the quick service's sound).
                if (std::abs(net.flow(d.extra_recess_11)) > 1e-5) car.distributor_discharge = true;
                // In emergency by its piston's travel; its accelerator's
                // valve 23 open: it started the emergency here.
                auto& a = rec.air;
                const bool emergency = pn::in_emergency(net, d, b.def292);
                if (emergency != a.emergency) {
                    a.emergency = emergency;
                    if (!emergency) a.local = false;
                }
                const bool fired = net.piston_position(d.breakaway) > 0.5 * pn::millimetre;
                if (fired && rec.accelerator <= 0.0f) {
                    rec.accelerator = 1.0f;
                    if (fired_.size() < 256) fired_.push_back(i);
                    if (a.emergency && !a.local) {
                        a.local = true;
                        using Cause = Train::EmergencyStart::Cause;
                        const bool end_open = ((car.pipe_ends & pipe_hose_front) && !(car.pipe_ends & pipe_cock_front)) ||
                                              ((car.pipe_ends & pipe_hose_rear) && !(car.pipe_ends & pipe_cock_rear));
                        if (starts_.size() < 64) starts_.push_back({.car = i, .cause = end_open ? Cause::open_end : Cause::fast_fall});
                    }
                } else if (!fired) {
                    rec.accelerator = 0.0f;
                }
                continue;
            }
            if (!has_brakes(car)) continue;
            // A distributor as in the realistic air on the car's pipe as one
            // volume (the realistic air's): its cells' mean. (On the tee's
            // cell alone a 292's own quick service, a quarter of the car's
            // pipe, dipped it 0.6 atm and fired its accelerator.)
            auto& a = rec.air;
            double weighted = 0.0;
            for (const auto cell : c.parts.pipe.cells) weighted += net.pressure(cell) * net.volume(cell);
            const float p = gauge(weighted / c.pipe_volume);
            const float rate = (p - a.last_pipe) / h;
            a.last_pipe = p;
            a.type = distributor_kind(*car.definition);
            const bool was_emergency = a.emergency;
            using Cause = Train::EmergencyStart::Cause;
            const bool end_open = ((car.pipe_ends & pipe_hose_front) && !(car.pipe_ends & pipe_cock_front)) ||
                                  ((car.pipe_ends & pipe_hose_rear) && !(car.pipe_ends & pipe_cock_rear));
            const bool accelerator = c.has_accelerator && car.distributor.plug != DistributorPlug::no_accelerator;
            const float lag = accelerator ? a.chamber - p : 0.0f;
            a.chamber += (p - a.chamber) * (std::min)(h / accelerator_chamber_time, 1.0f);
            const bool own_valve = c.valve && !demands[i].emergency;
            // The emergency: a fall the accelerator answers (a 292's, a
            // 305's), else one of 0.08 MPa a second and more at a 483 (an
            // engine's: no accelerator, it brakes by its own pipe; Крылов
            // p. 132); the pipe carries it on to the next cars.
            if (!a.emergency && !own_valve && p < accelerator_below) {
                if (accelerator && lag > accelerator_open_gap) {
                    a.emergency = true;
                    a.local = true;
                    if (starts_.size() < 64) starts_.push_back({.car = i, .cause = end_open ? Cause::open_end : Cause::fast_fall});
                    if (fired_.size() < 256) fired_.push_back(i);
                } else if (!accelerator && rate < -0.8f) {
                    a.emergency = true;
                }
            }
            const bool asked = c.valve && (demands[i].emergency || demands[i].epk_vent);
            if (!a.emergency && asked && !a.asked) {
                a.emergency = true;
                if (starts_.size() < 64) starts_.push_back({.car = i, .cause = Cause::valve});
            }
            a.asked = asked;
            const auto kind = a.type;
            if ((car.valves & valve_release) && a.braking && !a.emergency) {
                if (kind == DistributorKind::vr483) a.reference = (std::min)(a.reference, p);
                else car.auxiliary = (std::max)(car.auxiliary - 0.5f * h, 0.0f);
            }
            const bool auto_mode = inputs.auto_mode && auto_mode_fitted(*car.definition);
            float auto_full = 0.0f;
            if (auto_mode) {
                const auto masses = auto_mode_masses(*car.definition);
                a.auto_load = step_auto_mode_damper(a.auto_load, auto_mode_load(car.definition->mass, masses), h);
                auto_full = auto_mode_full_cylinder(a.auto_load, masses.tare);
                if (a.auto_control < 0.0f) a.auto_control = (std::min)(car.cylinder * auto_mode_control_full / auto_full, auto_mode_control_full);
            } else {
                a.auto_control = -1.0f;
                a.auto_load = -1.0f;
            }
            const auto load = auto_mode ? DistributorLoad::medium : effective_load(car.distributor.load, car.definition->mass);
            const float pipe_volume = static_cast<float>(c.pipe_volume);
            const DistributorCar device{
                .kind = kind,
                .full_cylinder = auto_mode ? auto_mode_control_full : distributor_full_cylinder(kind, load),
                .ratio = car.definition->brakes.triple_valve_ratio,
                .pipe_volume = pipe_volume,
                .auxiliary_volume = distributor_auxiliary_volume(kind),
                .cylinder_volume = auto_mode ? auto_mode_control_volume : distributor_cylinder_volume,
                .mass = car.definition->mass,
                .ep = (car.definition->brakes.system & 2) != 0,
                .ep_fill = car.ep_fill,
                .load = load,
                .mountain = car.distributor.mountain,
                .plug = car.distributor.plug,
                .pace = car.wear.pace,
                .sensitivity = car.wear.sensitivity,
            };
            DistributorState state{p, car.auxiliary, auto_mode ? a.auto_control : car.cylinder, a.reference, a.braking, a.emergency,
                                   a.ep_chamber, a.ep_side, a.spool, a.channel};
            state.plunger = a.plunger;
            bool stepped = false;
            if (a.script && car.definition->brakes.distributor == formats::BrakeDistributor::inferred) {
                std::string error;
                stepped = a.script->step(state, device, rate, car.ep, h, error, car.ep_command);
                if (!stepped) {
                    report_once("brakes: " + car.definition->name + ": " + error + " (the built-in distributor takes over)");
                    a.script.reset();
                }
            }
            if (!stepped) step_distributor(state, device, rate, car.ep, h, car.ep_command);
            if (state.discharge && state.pipe < p) a.chamber = (std::max)(a.chamber - (p - state.pipe), 0.0f);
            // The air it took from the pipe (or gave back): out of (into)
            // every cell of the car's pipe alike.
            if (state.pipe != p) {
                const double moved = static_cast<double>(state.pipe - p) * atm;
                for (const auto cell : c.parts.pipe.cells) net.set_pressure(cell, (std::max)(net.pressure(cell) + moved, 0.02 * outside));
            }
            car.auxiliary = state.auxiliary;
            if (auto_mode) {
                a.auto_control = state.cylinder;
                step_auto_mode_relay(car.cylinder, car.auxiliary, auto_mode_target(a.auto_control, auto_full), distributor_auxiliary_volume(kind),
                                     distributor_cylinder_volume, h);
            } else {
                car.cylinder = state.cylinder;
            }
            a.reference = state.reference;
            a.braking = state.braking;
            a.ep_chamber = state.ep_chamber;
            a.ep_side = state.ep_side;
            a.spool = state.spool;
            a.plunger = state.plunger;
            a.channel = state.channel;
            if (state.discharge) car.distributor_discharge = true;
            if (state.emergency && !a.emergency) {
                a.emergency = true;
                if (starts_.size() < 64) starts_.push_back({.car = i, .cause = Cause::script});
            }
            if (a.emergency && !was_emergency && accelerator) rec.accelerator = a.local ? accelerator_most_time : accelerator_time;
            if (a.local && rec.accelerator > 0.0f && rec.accelerator < accelerator_most_time - accelerator_least_time &&
                a.chamber - p < accelerator_close_gap)
                rec.accelerator = 0.0f;
            if (rec.accelerator > 0.0f) rec.accelerator = (std::max)(rec.accelerator - h, 0.0f);
            if (c.has_accelerator) net.set_opening(c.accelerator, rec.accelerator > 0.0f ? 1.0 : 0.0);
            if (a.emergency && rec.accelerator <= 0.0f && p > 3.5f && rate > 0.0f) {
                a.emergency = false;
                a.local = false;
            }
            if (car.wear.cylinder_leak > 0.0f && car.cylinder > 0.0f) {
                const float lost = (std::min)(car.cylinder, car.wear.cylinder_leak / 60.0f * (car.cylinder / 3.8f) * h);
                car.cylinder -= lost;
                if (kind != DistributorKind::vr483 && a.braking && !a.ep_side) {
                    const float ratio = car.definition->brakes.triple_valve_ratio > 0.5f ? car.definition->brakes.triple_valve_ratio : 3.0f;
                    a.reference -= lost / ratio;
                }
            }
            if (car.wear.auxiliary_leak > 0.0f && car.auxiliary > 0.0f)
                car.auxiliary -= (std::min)(car.auxiliary, car.wear.auxiliary_leak / 60.0f * (car.auxiliary / 5.0f) * h);
        }
    }
    read_back(cars, dt);
}

void PhysicalAir::read_back(std::vector<CarState>& cars, const float dt) {
    auto& b = *built_;
    auto& net = b.net;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        auto& car = cars[i];
        auto& c = b.cars[i];
        auto& rec = records_[i];
        car.pipe = (std::max)(gauge(net.pressure(c.parts.tee())), 0.0f);
        car.valve_feed = 0.0f;
        rec.equalising = -1.0f;
        rec.epk_seated = c.epk_fitted && net.piston_position(c.epk.breakaway) <= 0.0;
        if (c.valve) {
            if (c.own_reservoir) rec.equalising = (std::max)(gauge(net.pressure(c.valve395.reservoir)), 0.0f);
            const float after = gauge(net.pressure(c.main));
            // The main reservoir's air the valve fed into the pipe, as the
            // pipe at the engine would take it (the cab's air sounds).
            const float fed = (c.main_set - after) * static_cast<float>(c.main_volume / c.pipe_volume);
            car.valve_feed = dt > 0.0f && fed > 0.0f ? fed / dt : 0.0f;
            car.main_reservoir = (std::max)(after, 0.0f);
        }
        if (c.parts_483) {
            const auto& d = c.parts.distributor;
            car.auxiliary = (std::max)(gauge(net.pressure(c.parts.reservoir)), 0.0f);
            car.cylinder = (std::max)(gauge(net.pressure(c.parts.cylinder.chamber)), 0.0f);
            car.control = (std::max)(gauge(net.pressure(d.working)), 0.0f);
            car.distributor_channel = car.cylinder;
            car.ep_pressure = 0.0f;
            rec.spool = (std::max)(gauge(net.pressure(d.spool)), 0.0f);
            rec.working = car.control;
            const auto pose = pn::pose_of(net, d);
            rec.pose[0] = pose.diaphragm;
            rec.pose[1] = pose.valve_29;
            rec.pose[2] = pose.softness;
            rec.pose[3] = pose.main;
            rec.pose[4] = pose.equalising;
            rec.posed = true;
            // Its remembered pressures as the realistic air would keep them
            // (a switch back finds the car as it is).
            // In emergency (Train::emergency_cars): its pipe fell 0.08 MPa a
            // second and more over the step (the 483's emergency, Крылов
            // p. 132), or below where a full service leaves it (the tail of
            // a train in VI, an open end: the pipe there falls slower); out
            // once it is charged again.
            auto& a = rec.air;
            const float rate = dt > 0.0f ? (car.pipe - a.last_pipe) / dt : 0.0f;
            if (!a.emergency && ((rate < -0.8f && car.pipe < accelerator_below) || car.pipe < below_full_service)) a.emergency = true;
            else if (a.emergency && car.pipe > 3.5f && rate > 0.0f) a.emergency = false;
            a.reference = car.control;
            a.spool = rec.spool;
            a.last_pipe = car.pipe;
            a.braking = car.cylinder > 0.1f;
        } else if (c.parts_292) {
            const auto& d = c.d292;
            car.auxiliary = (std::max)(gauge(net.pressure(c.parts.reservoir)), 0.0f);
            car.cylinder = (std::max)(gauge(net.pressure(c.parts.cylinder.chamber)), 0.0f);
            car.control = car.auxiliary;
            const float channel = (std::max)(gauge(net.pressure(c.has_305 ? c.e305.side_292 : c.parts.cylinder.chamber)), 0.0f);
            car.distributor_channel = channel;
            car.ep_pressure = c.has_305 ? (std::max)(gauge(net.pressure(c.e305.working)), 0.0f) : 0.0f;
            rec.extra = (std::max)(gauge(net.pressure(d.extra)), 0.0f);
            rec.chamber_40 = (std::max)(gauge(net.pressure(d.chamber_40)), 0.0f);
            rec.ep_working = c.has_305 ? car.ep_pressure : -1.0f;
            const auto pose = pn::pose_of(net, d);
            rec.pose_292[0] = pose.piston;
            rec.pose_292[1] = pose.main_spool;
            rec.pose_292[2] = pose.accelerator;
            rec.pose_292[3] = pose.breakaway;
            if (c.has_305) {
                const auto pose305 = pn::pose_of(net, c.e305);
                rec.pose_292[4] = pose305.diaphragm;
                rec.pose_292[5] = pose305.shuttle;
            }
            rec.posed_292 = true;
            // Its remembered pressures as the realistic air would keep them
            // (a switch back finds the car as it is): braked past its
            // charging position, the ЗР the 292's cylinder answers.
            auto& a = rec.air;
            a.braking = pose.piston > b.def292.ring_closes;
            const float ratio = car.definition->brakes.triple_valve_ratio > 0.5f ? car.definition->brakes.triple_valve_ratio : 3.0f;
            a.reference = a.braking ? car.pipe + channel / ratio : car.auxiliary;
            a.last_pipe = car.pipe;
            a.chamber = rec.chamber_40;
            a.spool = car.pipe;
            a.channel = channel;
            a.ep_chamber = car.ep_pressure;
            a.ep_side = c.has_305 && net.piston_position(c.e305.shuttle) > 0.0;
        } else {
            const auto& a = rec.air;
            car.distributor_channel = a.channel;
            car.ep_pressure = a.ep_chamber;
            car.control = a.type == DistributorKind::vr483 ? a.reference : car.auxiliary;
        }
    }
}

std::size_t PhysicalAir::emergency_cars() const noexcept {
    std::size_t count = 0;
    for (const auto& r : records_) count += r.air.emergency ? 1 : 0;
    return count;
}

float PhysicalAir::equalising(const std::size_t car) const noexcept { return car < records_.size() ? records_[car].equalising : -1.0f; }
bool PhysicalAir::epk_seated(const std::size_t car) const noexcept { return car < records_.size() && records_[car].epk_seated; }

std::size_t PhysicalAir::node_count() const noexcept { return built_ ? built_->net.node_count() : 0; }
std::uint32_t PhysicalAir::substeps() const noexcept { return built_ ? built_->net.substeps() : 0; }

std::optional<AirInspection> PhysicalAir::inspect(const std::vector<CarState>& cars, const std::size_t i) const {
    if (!built_ || i >= built_->cars.size() || i >= cars.size()) return std::nullopt;
    const auto& b = *built_;
    const auto& net = b.net;
    const auto& c = b.cars[i];
    const std::size_t n = b.cars.size();
    AirInspection out;
    out.time = clock_;
    std::unordered_map<pn::NodeId, int> index;
    // The first name a node gets is its own.
    const auto chamber = [&](const char* name, const pn::NodeId node, const int number = 0, const bool outside_car = false) {
        if (index.contains(node)) return;
        index.emplace(node, static_cast<int>(out.chambers.size()));
        out.chambers.push_back({.name = name,
                                .number = number,
                                .pressure = gauge(net.pressure(node)),
                                .volume = net.boundary(node) ? 0.0f : static_cast<float>(net.volume(node) * 1000.0),
                                .outside = outside_car});
    };
    const auto& cells = c.parts.pipe.cells;
    for (std::size_t k = 0; k < cells.size(); ++k) chamber(pn::part::brake_pipe, cells[k], static_cast<int>(k + 1));
    pn::NamedParts parts;
    if (c.parts_483) {
        out.distributor_parts = true;
        chamber(pn::part::auxiliary, c.parts.reservoir);
        chamber(pn::part::cylinder, c.parts.cylinder.chamber);
        pn::name_parts(c.parts.distributor, parts);
    }
    if (c.parts_292) {
        out.distributor_parts = true;
        chamber(pn::part::auxiliary, c.parts.reservoir);
        chamber(pn::part::cylinder, c.parts.cylinder.chamber);
        pn::name_parts(c.d292, parts);
        if (c.has_305) pn::name_parts(c.e305, parts);
    }
    if (c.valve) {
        out.driver_valve = true;
        chamber(pn::part::main_reservoir, c.main);
        pn::name_parts(c.way, parts);
        pn::name_parts(c.valve395, parts);
    }
    if (c.epk_fitted) pn::name_parts(c.epk, parts);
    for (const auto& [name, node] : parts.chambers) chamber(name, node);
    if (i > 0) chamber(pn::part::pipe_ahead, b.cars[i - 1].parts.pipe.cells.back(), 0, true);
    if (i + 1 < n) chamber(pn::part::pipe_behind, b.cars[i + 1].parts.pipe.cells.front(), 0, true);
    chamber(pn::part::atmosphere, b.air, 0, true);
    // A distributor not of parts: the old model's ЗР and cylinder.
    if (!c.parts_483 && !c.parts_292 && has_brakes(cars[i])) {
        out.old_distributor = true;
        out.chambers.push_back({.name = pn::part::auxiliary, .pressure = cars[i].auxiliary, .old_model = true});
        // An engine's cylinder: the train brake's or the independent
        // brake's, the higher, as F5 and the brake force take it; the
        // independent one beside it (testers 2026-12-17: F5 said 4.00 with
        // the independent brake on, the inspector 0).
        const bool engine = is_engine(cars[i]);
        const float cylinder = engine ? (std::max)(cars[i].cylinder, cars[i].independent) : cars[i].cylinder;
        out.chambers.push_back({.name = pn::part::cylinder, .pressure = cylinder, .old_model = true});
        if (engine) out.chambers.push_back({.name = pn::part::independent, .pressure = cars[i].independent, .old_model = true});
    }
    // Free air: kg/s to l/min at 1.204 kg/m³.
    constexpr double litres_a_minute = 60000.0 / 1.204;
    const auto link = [&](const char* name, const pn::LinkId id, const int number = 0) {
        const auto [a, z] = net.link_ends(id);
        chamber(pn::part::other_volume, a, 0, true);
        chamber(pn::part::other_volume, z, 0, true);
        out.links.push_back({.name = name,
                             .number = number,
                             .from = index.at(a),
                             .to = index.at(z),
                             .opening = static_cast<float>(net.opening(id)),
                             .flow = static_cast<float>(net.flow(id) * litres_a_minute),
                             .drop = static_cast<float>((net.pressure(a) - net.pressure(z)) / 1000.0)});
    };
    if (i > 0) link(pn::part::hose_ahead, b.joints[i - 1]);
    const auto& faces = c.parts.pipe.faces;
    for (std::size_t k = 0; k < faces.size(); ++k) link(pn::part::pipe_line, faces[k], static_cast<int>(k + 1));
    if (i + 1 < n) link(pn::part::hose_behind, b.joints[i]);
    // The end cocks open to the air: the train's ends, or a cock left open.
    if (i == 0 || net.opening(c.front_vent) > 0.0) link(pn::part::front_end, c.front_vent);
    if (i + 1 == n || net.opening(c.back_vent) > 0.0) link(pn::part::back_end, c.back_vent);
    if (c.has_accelerator) link(pn::part::accelerator, c.accelerator);
    for (const auto& [name, id] : parts.links) link(name, id);
    if (c.parts_483) link(pn::part::release_valve, c.release);
    if (c.parts_292) link(pn::part::release_valve_292, c.release);
    link(pn::part::stop_valve, c.stop);
    const auto piston = [&](const char* name, const pn::PistonId id) {
        const auto f = net.piston_forces(id);
        out.pistons.push_back({.name = name,
                               .position = static_cast<float>(net.piston_position(id) * 1000.0),
                               .min = static_cast<float>(f.min * 1000.0),
                               .max = static_cast<float>(f.max * 1000.0),
                               .speed = static_cast<float>(net.piston_velocity(id) * 1000.0),
                               .air = static_cast<float>(f.air),
                               .springs = static_cast<float>(f.springs),
                               .seats = static_cast<float>(f.seats),
                               .unbalanced = static_cast<float>(f.unbalanced),
                               .static_friction = static_cast<float>(f.static_friction),
                               .moving = f.moving});
    };
    for (const auto& [name, id] : parts.pistons) piston(name, id);
    if (c.parts_483 || c.parts_292) piston(pn::part::cylinder_piston, c.parts.cylinder.piston);
    return out;
}

namespace {

void copy_scalars(const AirCar& from, AirCar& to) {
    to.braking = from.braking;
    to.emergency = from.emergency;
    to.local = from.local;
    to.asked = from.asked;
    to.reference = from.reference;
    to.last_pipe = from.last_pipe;
    to.chamber = from.chamber;
    to.ep_chamber = from.ep_chamber;
    to.ep_side = from.ep_side;
    to.spool = from.spool;
    to.plunger = from.plunger;
    to.channel = from.channel;
    to.auto_control = from.auto_control;
    to.auto_load = from.auto_load;
}

} // namespace

void PhysicalAir::take_from(const std::vector<AirCar>& air) {
    if (air.size() != records_.size()) return;
    for (std::size_t i = 0; i < air.size(); ++i) {
        auto& r = records_[i];
        copy_scalars(air[i], r.air);
        // A 483 the realistic air ran: its ЗК (none released: from the
        // pipe) and its РК.
        r.spool = air[i].type == DistributorKind::vr483 && air[i].braking ? air[i].spool : -1.0f;
        r.working = air[i].type == DistributorKind::vr483 ? air[i].reference : -1.0f;
        r.posed = false;
        // A 292 (a 305): its КДР and chamber 40 from the pipe, the 305's РК.
        r.extra = r.chamber_40 = -1.0f;
        r.ep_working = is_evr305(air[i].type) ? (std::max)(air[i].ep_chamber, 0.0f) : -1.0f;
        r.posed_292 = false;
    }
}

void PhysicalAir::give_to(std::vector<AirCar>& air) const {
    if (air.size() != records_.size()) return;
    for (std::size_t i = 0; i < air.size(); ++i) {
        copy_scalars(records_[i].air, air[i]);
        air[i].wave = -1.0f;
        air[i].accelerator = 0.0f;
    }
}

void PhysicalAir::save(StateWriter& out) const {
    for (std::size_t i = 0; i < records_.size(); ++i) {
        const auto& r = records_[i];
        const auto& a = r.air;
        // The realistic air's keys too (the distributors as it would take
        // them on: a save loaded with the switch off).
        const std::string old = "a" + std::to_string(i);
        out.put(old + ".state", a.braking, a.emergency, a.reference, a.last_pipe, -1.0f, 0.0f, a.ep_chamber, a.ep_side, a.spool, a.plunger);
        if (a.auto_control >= 0.0f) out.put(old + ".auto", a.auto_control, a.auto_load);
        const std::string key = "pa" + std::to_string(i);
        out.put(key + ".state", a.braking, a.emergency, a.reference, a.last_pipe, r.accelerator, a.ep_chamber, a.ep_side, a.spool, a.plunger,
                a.channel, a.chamber, a.local);
        if (r.spool >= 0.0f) out.put(key + ".483", r.spool, r.working);
        if (r.posed) out.put_array(key + ".pose", r.pose);
        if (r.equalising >= 0.0f) out.put(key + ".valve", r.equalising, r.epk_seated);
        if (r.posed_292) out.put(key + ".292", r.extra, r.chamber_40, r.ep_working, r.pose_292[0], r.pose_292[1], r.pose_292[2], r.pose_292[3],
                                 r.pose_292[4], r.pose_292[5]);
    }
    // The scheme itself. A save may come when it is not built: between a
    // cut, a coupling, a turn or a car's air put anew and the next step
    // (the game paused, the server's autosave between two ticks), or
    // between a load and the first step. It cannot wait for that step (a
    // paused game makes none), so what waits for the scheme built next is
    // written instead: the loaded scheme not yet taken back, or each car's
    // own part of the scheme that was taken apart.
    if (built_) {
        out.put_list("pa.net", built_->net.state());
    } else if (!pending_.empty()) {
        out.put_list("pa.net", pending_);
    } else {
        for (std::size_t i = 0; i < records_.size(); ++i) {
            const auto& r = records_[i];
            if (r.part.empty()) continue;
            const std::string key = "pa" + std::to_string(i);
            out.put(key + ".partof", r.part_makeup, r.part_turned);
            out.put_list(key + ".part", r.part);
        }
    }
}

void PhysicalAir::restore(const StateReader& in) {
    for (std::size_t i = 0; i < records_.size(); ++i) {
        auto& r = records_[i];
        auto& a = r.air;
        const std::string key = "pa" + std::to_string(i);
        if (!in.get(key + ".state", a.braking, a.emergency, a.reference, a.last_pipe, r.accelerator, a.ep_chamber, a.ep_side, a.spool, a.plunger,
                    a.channel, a.chamber, a.local)) {
            // A save of the realistic air: its distributors' as they were.
            in.get("a" + std::to_string(i) + ".state", a.braking, a.emergency, a.reference, a.last_pipe, a.wave, a.accelerator, a.ep_chamber,
                   a.ep_side, a.spool, a.plunger);
            r.accelerator = 0.0f;
        }
        if (!in.get(key + ".483", r.spool, r.working)) {
            r.spool = a.spool;
            r.working = a.reference;
        }
        r.posed = in.get(key + ".pose", r.pose[0], r.pose[1], r.pose[2], r.pose[3], r.pose[4]);
        r.posed_292 = in.get(key + ".292", r.extra, r.chamber_40, r.ep_working, r.pose_292[0], r.pose_292[1], r.pose_292[2], r.pose_292[3],
                             r.pose_292[4], r.pose_292[5]);
        if (!r.posed_292) r.extra = r.chamber_40 = r.ep_working = -1.0f;
        if (!in.get("a" + std::to_string(i) + ".auto", a.auto_control, a.auto_load)) a.auto_control = a.auto_load = -1.0f;
        if (!in.get(key + ".valve", r.equalising, r.epk_seated)) {
            r.equalising = -1.0f;
            r.epk_seated = false;
        }
        // The car's part of a scheme that was taken apart as the game was saved.
        r.part.clear();
        r.part_makeup = 0;
        r.part_turned = false;
        if (in.get(key + ".partof", r.part_makeup, r.part_turned)) in.get_list(key + ".part", r.part);
    }
    pending_.clear();
    in.get_list("pa.net", pending_);
    built_.reset();
}

void PhysicalAir::set_car_air(const std::size_t car, const CarState& state) {
    pending_.clear();
    keep_parts(); // the other cars go on as they stood
    built_.reset();
    if (car >= records_.size()) return;
    auto& r = records_[car];
    r.part.clear();
    r.working = state.control;
    if (r.spool >= 0.0f) r.spool = (std::min)(r.spool, state.control);
    r.posed = false;
    r.posed_292 = false;
    r.extra = -1.0f;
    r.chamber_40 = state.pipe;
    r.ep_working = state.ep_pressure;
    r.air.last_pipe = state.pipe;
    r.air.chamber = state.pipe;
}

void PhysicalAir::cut(const std::vector<CarState>& cars, const std::size_t index, PhysicalAir& rear) {
    if (records_.size() != cars.size()) reset(cars);
    rear.records_.clear();
    rear.starts_.clear();
    rear.fired_.clear();
    rear.built_.reset();
    rear.pending_.clear();
    keep_parts(); // each car's own part goes with it
    built_.reset();
    pending_.clear();
    if (index == 0 || index >= records_.size()) return;
    rear.records_.assign(std::make_move_iterator(records_.begin() + static_cast<std::ptrdiff_t>(index)), std::make_move_iterator(records_.end()));
    records_.erase(records_.begin() + static_cast<std::ptrdiff_t>(index), records_.end());
}

void PhysicalAir::join(const std::vector<CarState>& cars, PhysicalAir& other, const std::vector<CarState>& other_cars, const bool other_ahead) {
    if (records_.size() != cars.size()) reset(cars);
    if (other.records_.size() != other_cars.size()) other.reset(other_cars);
    keep_parts();
    other.keep_parts();
    if (other_ahead) {
        other.records_.insert(other.records_.end(), std::make_move_iterator(records_.begin()), std::make_move_iterator(records_.end()));
        records_ = std::move(other.records_);
    } else {
        records_.insert(records_.end(), std::make_move_iterator(other.records_.begin()), std::make_move_iterator(other.records_.end()));
    }
    other.records_.clear();
    other.built_.reset();
    other.pending_.clear();
    built_.reset();
    pending_.clear();
}

void PhysicalAir::reverse(const std::vector<CarState>& cars) {
    if (records_.size() != cars.size()) return;
    keep_parts();
    std::reverse(records_.begin(), records_.end());
    // A 483's pistons work across the car, not along it: they stay. Its
    // pipe is taken end for end when its part is given back.
    for (auto& r : records_) {
        if (!r.part.empty()) r.part_turned = !r.part_turned;
    }
    built_.reset();
    pending_.clear();
}

} // namespace openrts::simulation::detail
