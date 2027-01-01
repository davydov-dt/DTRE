// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/train.hpp>

#include <openrts/simulation/driver_valve.hpp>
#include <openrts/simulation/job_pool.hpp>

#include <openrts/simulation/electrification.hpp>

#include "physical_air.hpp"
#include "realistic_air.hpp"

#include <openrts/simulation/auto_mode.hpp>

#include <openrts/simulation/brake_shoes.hpp>
#include <openrts/simulation/track_geometry.hpp>
#include <openrts/simulation/distributor.hpp>

#include <algorithm>
#include <random>
#include <atomic>
#include <cmath>
#include <limits>
#include <utility>

#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>

// Ported from the rts1.exe train update (decompiled; docs/reverse/*):
// - forces and the active/dissipative split: 0x424488;
// - coupler solver: 0x505414 and the velocity equalisation 0x504648;
// - brakes: 0x424488 and 0x5031D8 (docs/reverse/brakes.md).
// RTS runs this with the frame time; here it runs with a fixed step.

namespace openrts::simulation {
namespace {

constexpr float gravity = 10.0f;        // RTS uses g = 10
constexpr float pipe_area = 0.0024f;    // brake pipe volume per metre of car
constexpr float atm_epsilon = 1e-6f;

std::atomic<std::uint64_t> next_train_id{1};

using formats::Coupling;
using formats::WagonDefinition;

// Coupling block a car presents at the joint behind it (towards the end of
// the train) and ahead of it: [0] behind and [1] ahead, swapped when flipped.
[[nodiscard]] const Coupling& coupling_behind(const CarState& car) {
    return car.definition->couplings[car.flipped ? 1 : 0];
}
[[nodiscard]] const Coupling& coupling_ahead(const CarState& car) {
    return car.definition->couplings[car.flipped ? 0 : 1];
}

[[nodiscard]] float length_of(const CarState& car) {
    return car.definition->length;
}

// The signed curvature of the section under a bogie, along its travel. A
// turnout's two routes meet at an angle, so a chord between bogies on
// different nodes measures that angle as well as the curve and throws the
// body sideways; this reads the rails themselves instead.
[[nodiscard]] float section_curvature(const TrackNetwork& network, const TrackTraveller& traveller) {
    const auto* node = network.node(traveller.node());
    if (!node || node->kind != formats::TrackNodeKind::vector) return 0.0f;
    const auto section = traveller.section();
    if (section >= node->sections.size()) return 0.0f;
    const auto* definition = node->sections[section].definition;
    if (!definition || !definition->curved || definition->radius <= 1.0f ||
        definition->angle_degrees == 0.0f) {
        return 0.0f;
    }
    float curvature = 1.0f / definition->radius;
    if (definition->angle_degrees < 0.0f) curvature = -curvature;
    if (!traveller.forward()) curvature = -curvature;
    return curvature;
}

[[nodiscard]] bool junction_pin(const TrackNetwork& network, const NetworkNode& node, const std::size_t end) {
    if (end >= node.pins.size()) return false;
    const auto* other = network.node(node.pins[end].node);
    return other && other->kind == formats::TrackNodeKind::junction;
}

// The curved track around a junction is a turnout: its diverging route and
// the short reverse arcs of a crossover ladder. Unlike a line's curve, it is
// not superelevated for the speed through it: the track there is all but
// level, so the synthetic cant must not bank the car by the line's five
// degrees. A turnout's arcs are short and sharp, and sit near the junction
// even when they are not the node's first or last section (Kaluga-2 6b: four
// 25 m arcs of R 191 m inside two nodes); a line's curve is long, or made of
// chunks of a gentler radius (R 377 m), and keeps its cant.
[[nodiscard]] bool turnout_section(const TrackNetwork& network, const TrackTraveller& traveller) {
    const auto* node = network.node(traveller.node());
    if (!node || node->kind != formats::TrackNodeKind::vector || node->sections.empty()) return false;
    const auto section = traveller.section();
    if (section >= node->sections.size()) return false;
    const auto& span = node->sections[section];
    const bool first = junction_pin(network, *node, 0) && span.start <= 0.5;
    const bool last = junction_pin(network, *node, 1) && span.start + span.length >= node->length - 0.5;
    if (first || last) return true;
    const auto* definition = span.definition;
    if (!definition || !definition->curved || definition->radius <= 2.0f || definition->radius > 300.0f) {
        return false;
    }
    if (span.length > 40.0 || std::abs(definition->angle_degrees) < 5.0f) return false;
    double to_junction = 1.0e9;
    if (junction_pin(network, *node, 0)) to_junction = (std::min)(to_junction, span.start);
    if (junction_pin(network, *node, 1)) {
        to_junction = (std::min)(to_junction, node->length - (span.start + span.length));
    }
    return to_junction <= 80.0;
}

// A car may bank in a curve up to 5.4 degrees, never farther. The limit
// covers both the synthetic track cant and the body's roll, so a car caught
// mid-roll while the cant is still winding on cannot lean past it either.
constexpr float max_lean = 5.4f * 0.01745329251994329577f;

void cap_lean(CarState& car) {
    car.cant = std::clamp(car.cant, -max_lean, max_lean);
    const float lean = car.cant + car.body_turn[0];
    if (lean > max_lean) {
        car.body_turn[0] = max_lean - car.cant;
    } else if (lean < -max_lean) {
        car.body_turn[0] = -max_lean - car.cant;
    }
}

[[nodiscard]] float mass_of(const CarState& car) {
    return static_cast<float>(car_mass(car));
}

// The shoes under a car's bogie: its own; with the freight cars' auto mode
// (TrainSettings::freight_auto_mode) composite on every freight car.
[[nodiscard]] formats::BrakeShoe shoe_in_use(const CarState& car, const std::size_t bogie, const TrainSettings& settings) {
    if (settings.freight_auto_mode && car.definition && car.definition->kind == formats::WagonKind::freight) return formats::BrakeShoe::composite;
    return car.shoes[bogie];
}


// Under the realistic air, one bogie's full brake force at 40 km/h: half the
// car's (its ORTSBrakeForce, else MaxBrakeForce), with the limit at most
// what real stock with its shoes gives (not for ORTSBrakeForce: the
// author's own figure), through its rigging (wear) and the brake pressing
// factor.
[[nodiscard]] float bogie_full_force(const CarState& car, const std::size_t bogie, const TrainSettings& settings) {
    const float full = 0.5f * shoes_full_force(*car.definition, shoe_in_use(car, bogie, settings), mass_of(car), settings);
    return full * car.wear.rigging * settings.brake_force_factor * TrainSettings::brake_force_base;
}

// openRTS's traction limit, axle by axle (docs/train.md "Wheel slip"; with
// the rails other than "as RTS"). RTS takes the .eng's Adheasion as the
// adhesion (the 2ES6's 0.9, never reached) and its "once slipping" factor
// (the 2ES6's 1.3: the slip let go the next step, the wheels hardly
// turned; testers 2026-11-17). Here:
//  - the adhesion by the speed (Curtius and Kniffler, 0.33 standing; an AC
//    electric locomotive's by the Правила тяговых расчётов, 0.36) times
//    the rails (their state for the traction, the treads); sand halves
//    what the rails lack of a quarter over dry (dry 1.125, wet 1.0, snow
//    0.875, ice 0.8; until 2026-12-05 a quarter over any rails: wet and
//    sanded 0.81, testers: the sand did not hold a ВЛ80с on wet rails);
//  - each axle's weight shifted by the pull: in each bogie the leading axle
//    lighter by 0.12 of the bogie's force and the trailing one heavier, the
//    leading bogie lighter by 0.06 of the whole force (a Bo-Bo at its
//    starting force keeps some 86 % on its lightest axle), so the first
//    axle of each bogie lets go first;
//  - an axle over its adhesion slips: what it keeps falls from its
//    adhesion to 0.6 of it over a second (the wheel spinning up past the
//    creep's peak), and it grips again once its force is under 0.9 of the
//    adhesion as it is then (sand put on ends a slip; until 2026-12-05 it
//    kept 0.6 at once and 0.45 after, gripping again under 0.75 of the
//    sliding one, testers: the breakaway abrupt, the sand no help);
//  - the axles' forces: the DLL's motors over the axles each turns
//    (EngineAxles), else the force shared evenly; NumAxles, else NumWheels,
//    else 4 axles (at most 8), in bogies of two (three for six).
// Gives the force left; sets the slipping axles' bits and every axle's
// force over its adhesion.
[[nodiscard]] float axle_traction(CarState& car, const EngineDemands& demands, const float force, const float rails_grip, const bool sanded,
                                  const std::uint32_t slipped) {
    const auto& definition = *car.definition;
    const auto& engine = *definition.engine;
    const float speed_kmh = std::abs(car.velocity) * 3.6f;
    // AC: on an AC line now, or working on AC lines alone.
    const bool ac = engine.kind == formats::EngineKind::electric &&
                    (car.line_frequency > 0.0f ||
                     (!engine.line_voltages.empty() &&
                      std::all_of(engine.line_voltages.begin(), engine.line_voltages.end(),
                                  [](const formats::LineVoltageRange& r) { return r.max_frequency > 0.0f; })));
    const float rails = sanded ? rails_grip + 0.5f * (1.25f - rails_grip) : rails_grip;
    // One adhesion at every speed, the curves' at 20 km/h (testers
    // 2026-12-18: standing too, starting the same as running; till then by
    // the speed, 0.33 / 0.36 / 0.30 standing). The brakes' slide keeps the
    // speed's (adhesion.cpp).
    (void)speed_kmh;
    constexpr float traction_kmh = 20.0f;
    const float mu = (ac                                          ? ac_locomotive_adhesion(traction_kmh)
                      : engine.kind == formats::EngineKind::diesel ? diesel_locomotive_adhesion(traction_kmh)
                                                                   : wheel_rail_adhesion(traction_kmh)) *
                     rails;
    std::size_t axles = engine.num_axles > 0 ? engine.num_axles : definition.wheels >= 2 && definition.wheels <= 12 ? definition.wheels : 4;
    axles = (std::min)(axles, car.slip_ratio.size());
    const std::size_t per_bogie = axles == 6 ? 3 : axles % 2 == 0 ? 2 : axles;
    const std::size_t bogies = axles / per_bogie;
    std::array<float, 8> axle_force{};
    bool by_motor = false;
    const std::size_t motors = (std::min)(static_cast<std::size_t>(demands.engine_force_count), engine.engine_axles.size());
    // A DLL that leaves its motors' forces at 0 (the ЭД4М's: its 64 kN all
    // in Force; testers 2026-11-23, every axle at 0 %, never a slip) gives
    // no split: its force goes evenly over the axles.
    float motors_total = 0.0f;
    for (std::size_t m = 0; m < motors; ++m) motors_total += std::abs(demands.engine_forces[m]);
    if (engine.num_engines > 0 && motors_total > 0.01f * std::abs(force)) {
        for (std::size_t m = 0; m < motors; ++m) {
            const auto& turned = engine.engine_axles[m];
            if (turned.empty()) continue;
            for (const auto a : turned) {
                if (a >= axles) continue;
                axle_force[a] += demands.engine_forces[m] / static_cast<float>(turned.size());
                by_motor = true;
            }
        }
    }
    if (!by_motor)
        for (std::size_t a = 0; a < axles; ++a) axle_force[a] = force / static_cast<float>(axles);
    float pull = 0.0f;
    for (std::size_t a = 0; a < axles; ++a) pull += axle_force[a];
    // Pulling towards the car's own front (axle 0's end) or back.
    const bool forward = pull >= 0.0f;
    const float even = static_cast<float>(mass_of(car)) * gravity / static_cast<float>(axles);
    std::array<float, 8> load{};
    for (std::size_t b = 0; b < bogies; ++b) {
        float bogie_force = 0.0f;
        for (std::size_t k = 0; k < per_bogie; ++k) bogie_force += std::abs(axle_force[b * per_bogie + k]);
        const std::size_t leading = forward ? 0 : bogies - 1;
        const std::size_t trailing = forward ? bogies - 1 : 0;
        float body = 0.0f;
        if (bogies > 1 && b == leading) body = -0.06f * std::abs(pull) / static_cast<float>(per_bogie);
        if (bogies > 1 && b == trailing) body = 0.06f * std::abs(pull) / static_cast<float>(per_bogie);
        for (std::size_t k = 0; k < per_bogie; ++k) {
            const std::size_t from_front = forward ? k : per_bogie - 1 - k;
            float within = 0.0f;
            if (per_bogie > 1 && from_front == 0) within = -0.12f * bogie_force;
            if (per_bogie > 1 && from_front == per_bogie - 1) within = 0.12f * bogie_force;
            load[b * per_bogie + k] = (std::max)(even + body + within, 0.05f * even);
        }
    }
    float lost = 0.0f;
    for (std::size_t a = 0; a < axles; ++a) {
        const bool was = (slipped & (1u << a)) != 0;
        const float grip = mu * load[a];
        const float f = axle_force[a];
        car.slip_ratio[a] = grip > 0.0f ? f / grip : 0.0f;
        if (std::abs(f) <= grip * (was ? 0.9f : 1.0f)) {
            car.slip_time[a] = 0.0f;
            continue;
        }
        car.wheelslip |= 1u << a;
        car.slip_time[a] += static_cast<float>(train_step);
        const float kept = (std::min)(std::abs(f), grip * (1.0f - 0.4f * (std::min)(car.slip_time[a], 1.0f)));
        lost += f - std::copysign(kept, f);
    }
    for (std::size_t a = axles; a < car.slip_time.size(); ++a) car.slip_time[a] = 0.0f;
    car.axles = static_cast<std::uint8_t>(axles);
    return force - lost;
}

// Gap of the joint between car j and car j+1 with extra displacements:
// centre distance minus half lengths and half r0 of both ends (r0 once more
// for a rigid end); 0 at rest.
[[nodiscard]] double joint_gap(const CarState& ahead, const CarState& behind, const double ahead_moved,
                               const double behind_moved) {
    const auto& a = coupling_behind(ahead);
    const auto& b = coupling_ahead(behind);
    double gap = (ahead.offset + ahead_moved) - (behind.offset + behind_moved);
    gap -= (length_of(ahead) + length_of(behind)) * 0.5;
    gap -= (a.r0_tension + b.r0_tension) * 0.5;
    if (a.rigid) gap -= a.r0_tension * 0.5;
    if (b.rigid) gap -= b.r0_tension * 0.5;
    return gap;
}

// MSTS Friction law as rts1.exe evaluates it (including its formula above the
// transition speed, which adds rather than multiplies the first term).
[[nodiscard]] float rolling_resistance(const WagonDefinition& wagon, const float speed) {
    const auto& f = wagon.friction;
    if (speed > f.transition) {
        const double low = std::pow(f.transition, f.e1) + f.c1;
        return static_cast<float>((std::pow(speed - f.transition, f.e2) + f.transition) * f.c2 + low);
    }
    const double scale = speed <= 1.0f ? 1.0 : std::pow(speed, f.e1);
    return static_cast<float>(scale * f.c1);
}

// The axles a car's wheels make: half of NumWheels, in the four the car state
// keeps (a car without the number is taken as a four-axle one).
[[nodiscard]] std::size_t axle_count(const WagonDefinition& wagon) {
    const auto wheels = static_cast<std::size_t>((std::max)(wagon.wheels, std::uint8_t{2}));
    return (std::min)(wheels / 2, std::size_t{4});
}

// The axles the car's weight stands on (one axle is a wheelset): half of
// NumWheels, a car without the number taken as a four-axle one.
[[nodiscard]] std::size_t axle_load_count(const WagonDefinition& wagon) {
    const auto wheels = static_cast<std::size_t>(wagon.wheels);
    return wheels >= 2 ? wheels / 2 : 4;
}

// The ПТР's basic resistance (TrainSettings::resistance): w0 = b0 + (b1 + b2 V
// + b3 V^2) / q kgf per tonne, V in km/h and q the tonnes on an axle. The car's
// force is that over the whole mass, m w0 g / 1000.
[[nodiscard]] float ptr_resistance(const WagonDefinition& wagon, const float speed, const float mass) {
    constexpr double b0 = 0.7;
    constexpr double b1 = 8.0;
    constexpr double b2 = 0.08;
    constexpr double b3 = 0.002;
    const double q = static_cast<double>(mass) / 1000.0 / static_cast<double>(axle_count(wagon));
    if (q <= 0.0) return 0.0f;
    const double kmh = std::abs(speed) * 3.6;
    const double w = b0 + (b1 + b2 * kmh + b3 * kmh * kmh) / q;
    return static_cast<float>(static_cast<double>(mass) * w * gravity / 1000.0);
}

// A wheelset's moment of inertia about its axle, kg m^2: a metre wheel with its
// axle boxes, which holds the tread near the rail's speed between steps.
constexpr double axle_inertia = 100.0;
// The wheelsets are integrated in this many sub-steps: their grip falls with the
// slip, and over the whole 0.05 s step that fall is too steep to hold.
constexpr int axle_substeps = 10;
// How fast a coasting wheelset is back at the rail's speed, s.
constexpr double axle_roll_time = 0.25;
// The slip, m/s, past which a wheelset counts as spinning.
constexpr float axle_slip_flag = 0.5f;

// The traction at the rail through the wheelsets (TrainSettings::axle_dynamics):
// every axle takes its share of the demand as a torque, the rail gives back the
// grip the creep allows (mu / (1 + tanh |slip|), half of mu once the tread runs
// well past the rail), and the difference spins the wheelset up or lets it
// back. The car sees the sum of the rail's forces, so a demand past the adhesion
// becomes a growing slip and a pull that settles near half the grip instead of
// a cut.
[[nodiscard]] float step_axles(CarState& car, const float demand, const float mu, const double h) {
    const auto axles = axle_count(*car.definition);
    const float r = car.definition->wheel_radius > 0.0f ? car.definition->wheel_radius : 0.5f;
    const double normal = static_cast<double>(mass_of(car)) * gravity / static_cast<double>(axles);
    const double v = static_cast<double>(car.velocity) * (car.flipped ? -1.0 : 1.0);
    const double share = static_cast<double>(demand) / static_cast<double>(axles);
    // A car that just started up: its wheels turn with the rail.
    if (v != 0.0 && car.axle_omega[0] == 0.0f) car.axle_omega.fill(static_cast<float>(v / r));
    const double hh = h / axle_substeps;
    double rail_sum = 0.0;
    bool spinning = false;
    for (int pass = 0; pass < axle_substeps; ++pass) {
        for (std::size_t i = 0; i < axles; ++i) {
            float& omega = car.axle_omega[i];
            if (demand == 0.0f) {
                // Coasting: the treads come back to the rail's speed.
                omega += static_cast<float>((v / r - static_cast<double>(omega)) * (std::min)(1.0, hh / axle_roll_time));
                car.axle_slip[i] = 0.0f;
                continue;
            }
            const double slip = static_cast<double>(omega) * r - v;
            const double grip = mu > 0.0f ? static_cast<double>(mu) / (1.0 + std::tanh(std::abs(slip))) * normal : 0.0;
            const double rail = std::clamp(share, -grip, grip);
            omega = static_cast<float>(static_cast<double>(omega) + (share - rail) * r / axle_inertia * hh);
            car.axle_slip[i] = static_cast<float>(static_cast<double>(omega) * r - v);
            if (std::abs(car.axle_slip[i]) > axle_slip_flag) spinning = true;
            rail_sum += rail;
        }
    }
    car.wheelslip = spinning;
    return static_cast<float>(rail_sum / axle_substeps);
}


// Velocity equalisation between car `a` and car `b = a + 1` (rts1.exe
// 0x504648). The relative displacement of the pair over the sub-step is
// resolved towards the train front: at each joint part goes into the coupler
// (its slack, by stiffness against damping), the rest is a plastic momentum
// exchange between the car and everything behind it, limited by the static
// friction left on braked cars. `gaps` is scratch space.
void equalise(std::vector<CarState>& cars, const std::size_t a, const std::size_t b, std::vector<double>& velocity,
              std::vector<double>& gaps, std::vector<double>& dissipative, const std::vector<double>& moved,
              const double h) {
    const double h2 = h * h;
    const bool opening = velocity[a] >= velocity[b];
    const bool slowing = (velocity[b] < 0.0 && velocity[a] >= velocity[b])
        || (velocity[b] >= 0.0 && velocity[a] < velocity[b]);
    for (std::size_t i = b; i > 0; --i) {
        double ahead_extra = moved[i - 1];
        double behind_extra = moved[i];
        if (i != b) {
            ahead_extra += velocity[i - 1] * h;
            behind_extra += velocity[i] * h;
        }
        gaps[i - 1] = joint_gap(cars[i - 1], cars[i], ahead_extra, behind_extra);
    }
    double relative = (velocity[a] - velocity[b]) * h;
    for (std::size_t j = a + 1; j-- > 0;) {
        const auto& car = cars[j];
        const double mass = mass_of(car);
        double behind_mass = 0.0;
        double behind_friction = 0.0;
        for (std::size_t k = j + 1; k <= b; ++k) {
            behind_mass += mass_of(cars[k]);
            if (!slowing) behind_friction += dissipative[k];
        }
        const auto& front_end = coupling_behind(car);
        const auto& back_end = coupling_ahead(cars[j + 1]);
        const double stiffness = opening ? front_end.stiffness_tension + back_end.stiffness_tension
                                         : front_end.stiffness_compression + back_end.stiffness_compression;
        const double damping = opening ? front_end.damping_tension + back_end.damping_tension
                                       : front_end.damping_compression + back_end.damping_compression;
        double slack = 0.0;
        if (!front_end.rigid) slack += front_end.r0_tension * 0.5;
        if (!back_end.rigid) slack += back_end.r0_tension * 0.5;
        double gap = gaps[j];
        if (opening) {
            if (gaps[j] < 0.0) {
                if (-gaps[j] >= relative) return;
                relative += gaps[j];
                gap = 0.0;
            }
        } else if (gaps[j] > 0.0) {
            if (-relative <= gaps[j]) return;
            relative += gaps[j];
            gap = 0.0;
        }
        if (relative == 0.0) break;
        double taken = 0.0;
        if (slack == 0.0) {
            taken = -gaps[j];
        } else {
            const double denominator = damping * relative / h;
            double share = denominator == 0.0 ? 1.0 : std::abs(stiffness / denominator);
            share = (std::min)(share, 1.0);
            taken = relative * share / (share + 1.0);
            if (opening) {
                if (taken + gap > slack) taken = slack - gap;
            } else if (-taken - gap > slack) {
                taken = -slack - gap;
            }
        }
        const double exchanged = (relative - taken) * behind_mass / (mass + behind_mass);
        const double rest = relative - taken - exchanged;
        double car_force = -mass * exchanged / h2;
        double behind_force = -car_force;
        double friction_factor = 1.0;
        if (!slowing || dissipative[j] == 0.0) {
            if (!slowing && behind_friction != 0.0) {
                double held = 0.0;
                if (behind_force < 0.0) {
                    if (-behind_force > behind_friction) {
                        friction_factor = 0.0;
                        held = rest * behind_friction / behind_force;
                    } else {
                        friction_factor = behind_force / behind_friction + 1.0;
                        held = -rest;
                    }
                } else if (behind_force > behind_friction) {
                    friction_factor = 0.0;
                    held = -rest * behind_friction / behind_force;
                } else {
                    friction_factor = 1.0 - behind_force / behind_friction;
                    held = -rest;
                }
                car_force = -mass * (exchanged - held) / h2;
                behind_force = behind_mass * (held + rest) / h2;
            }
        } else {
            double held = 0.0;
            if (car_force < 0.0) {
                if (-car_force > dissipative[j]) {
                    held = -exchanged * dissipative[j] / car_force;
                    dissipative[j] = 0.0;
                } else {
                    dissipative[j] += car_force;
                    held = -exchanged;
                }
            } else if (car_force > dissipative[j]) {
                held = exchanged * dissipative[j] / car_force;
                dissipative[j] = 0.0;
            } else {
                dissipative[j] -= car_force;
                held = -exchanged;
            }
            car_force = -mass * (held + exchanged) / h2;
            behind_force = behind_mass * (rest - held) / h2;
        }
        for (std::size_t m = j + 1; m <= b; ++m) {
            velocity[m] += behind_force / behind_mass * h;
            if (!slowing) dissipative[m] *= friction_factor;
        }
        const double change = car_force / mass * h;
        velocity[j] += change;
        gaps[j] = gap + taken;
        relative = -change * h;
    }
}

// СА-3 friction draft gear: a preloaded block that takes the first
// millimetres stiffly, then the absorbing apparatus, and past its travel the
// apparatus yields plastically. `travel` is how far the coupler has gone past
// its play, `rate` how fast the cars grind past each other (m/s, magnitude).
double sa3_coupler_force(const double travel, const double rate) {
    constexpr double block_travel = 0.011;        // m, the preloaded block's stroke
    constexpr double block_stiffness = 5.0e8;     // N/m
    constexpr double preload = 5.0e3;             // N
    constexpr double apparatus_travel = 0.22;     // m, +-2 lambda
    constexpr double apparatus_stiffness = 2.0e7; // N/m
    constexpr double plastic = 0.1;               // the apparatus past its travel
    constexpr double friction = 0.6;              // dry friction of the gear
    if (travel <= 0.0) return 0.0;
    double force = preload + block_stiffness * (std::min)(travel, block_travel);
    if (travel > block_travel) {
        const double apparatus = (std::min)(travel, apparatus_travel) - block_travel;
        force += apparatus_stiffness * apparatus;
        if (travel > apparatus_travel) force += plastic * apparatus_stiffness * (travel - apparatus_travel);
    }
    // Dry friction holds the gear: it resists the movement, more the faster.
    return force * (1.0 + friction * std::tanh(100.0 * rate));
}

} // namespace

double sa3_draft_gear_force(const double travel, const double rate) { return sa3_coupler_force(travel, rate); }
float running_resistance(const formats::WagonDefinition& wagon, const float speed) {
    return rolling_resistance(wagon, speed);
}

formats::BrakeShoe car_shoe(const formats::WagonDefinition& car, const TrainSettings& settings) noexcept {
    return settings.freight_auto_mode && car.kind == formats::WagonKind::freight ? formats::BrakeShoe::composite : shoe_of(car);
}

float shoes_full_force(const formats::WagonDefinition& car, const formats::BrakeShoe shoe, const float mass, const TrainSettings& settings) noexcept {
    const auto& brakes = car.brakes;
    const bool own = brakes.realistic_brake_force > 0.0f;
    // The content's force is its own shoes'; others on the same rigging
    // grip as they do (the auto mode's composite shoes are the freight
    // cars' own).
    const float full = (own ? brakes.realistic_brake_force : brakes.max_brake_force) * shoe_swap_factor(car_shoe(car, settings), shoe);
    return settings.limit_brake_force && !own ? (std::min)(full, shoe_force_limit(shoe) * mass * gravity) : full;
}

// ---------------------------------------------------------------------------
// Keyboard controller

CompressorRange compressor_range(const formats::EngineDefinition* engine) noexcept {
    CompressorRange range;
    // Only a sensible governor (a few files give a cut-in above the cut-out).
    if (!engine || engine->main_reservoir_max < 3.0f || engine->main_reservoir_max > 12.0f) return range;
    range.off = engine->main_reservoir_max;
    range.on = engine->compressor_restart >= 1.0f && engine->compressor_restart < range.off ? engine->compressor_restart
                                                                                            : range.off - 1.5f;
    return range;
}

float compressor_rate(bool& running, const EngineInputs& inputs) {
    const auto* engine = inputs.definition && inputs.definition->engine ? &*inputs.definition->engine : nullptr;
    // The governor by the .eng (until 2026-11-16 7.5 / 9.0 for every engine:
    // an ЭД4М, 6.5-8.0 in life, held 9 atm; testers).
    const auto range = compressor_range(engine);
    if (inputs.main_reservoir < range.on) running = true;
    if (inputs.main_reservoir >= range.off) running = false;
    if (!running) return 0.0f;
    if (engine) {
        // Its delivery (m³ of free air a minute) into the real main reservoir
        // volume: the .eng's or the stock rules' ORTSCompressorCapacity, else
        // by the kind of engine: an electric multiple unit's car (an electric
        // engine with seats) an ЭК-7В's 0.37, as the stock rules give the
        // series they name; any other (a locomotive, a diesel train's car) a
        // КТ-6's 5.3 (0.088 m³·atm/s). Until 2026-11-17 a КТ-6 everywhere:
        // an ЭД4М's head car went from 7 to 8 atm in 4 s (testers: 55).
        // Until 2026-12-17 a multiple unit the stock rules did not reach (a
        // program without its PACKS, a series they do not name: the ЭП2Д)
        // still had the КТ-6: its cars of 1 ft³ took 3 atm a second, a cold
        // ЭД4М's main reservoirs 0 to 8 atm in 40 s, not the minutes of life
        // (testers: "3 атм за пол секунды").
        const bool multiple_unit = engine->kind == formats::EngineKind::electric && inputs.definition->passenger_capacity > 0.0f;
        const float capacity = engine->compressor_capacity > 0.0f ? engine->compressor_capacity / 60.0f
                             : multiple_unit                       ? 0.37f / 60.0f
                                                                   : 0.088f;
        return capacity / detail::main_reservoir_volume(*engine);
    }
    return 0.05f;
}

float compressor_delivery(const EngineInputs& inputs) {
    const auto* engine = inputs.definition && inputs.definition->engine ? &*inputs.definition->engine : nullptr;
    if (engine) {
        const float capacity = engine->compressor_capacity > 0.0f ? engine->compressor_capacity / 60.0f : 0.088f;
        return capacity / detail::main_reservoir_volume(*engine);
    }
    return 0.05f;
}

float air_use_rate(const AirUse& use, const EngineInputs& inputs) {
    const auto* engine = inputs.definition && inputs.definition->engine ? &*inputs.definition->engine : nullptr;
    if (!engine) return 0.0f;
    // Orifices to the atmosphere, sized to what the DLLs take in RTS at about
    // 9 atm (their MainResRate while it is open): the ВЛ10's horn or whistle
    // 0.025 atm/s from each section's 750 l (37.5 l/s; 6 mm: 39), the
    // 2ЭС4К's or the 2ЭС6's blowdown button 0.3 atm/s from each section's
    // 1050 / 1000 l (some 630 l/s; 24 mm: 629). Until 2026-12-05 none took
    // air (testers: the main reservoir stood through a long blowdown).
    float flow = 0.0f;
    if (use.horn) flow += detail::orifice_flow(inputs.main_reservoir, 6.0f);
    if (use.whistle) flow += detail::orifice_flow(inputs.main_reservoir, 6.0f);
    if (use.blowdowns > 0) flow += static_cast<float>(use.blowdowns) * detail::orifice_flow(inputs.main_reservoir, 24.0f);
    return flow / detail::main_reservoir_volume(*engine);
}

void KeyboardController::save(StateWriter& out, const std::string_view prefix) const {
    const std::string p(prefix);
    const auto& h = *handles_;
    out.put(p + "handles", h.throttle, h.reverser, h.brake, h.independent, h.charging_pressure, h.equalising, h.ep_brake, h.sanding,
            h.ep_target);
    out.put(p + "compressor", compressor_);
    out.put(p + "crane", crane_.brake_pipe(), crane_.equalising(), crane_initialized_);
}

void KeyboardController::restore(const StateReader& in, const std::string_view prefix) {
    const std::string p(prefix);
    auto& h = *handles_;
    in.get(p + "handles", h.throttle, h.reverser, h.brake, h.independent, h.charging_pressure, h.equalising, h.ep_brake, h.sanding,
           h.ep_target);
    in.get(p + "compressor", compressor_);
    float crane_pipe = 0.0f;
    float crane_equalising = 0.0f;
    in.get(p + "crane", crane_pipe, crane_equalising, crane_initialized_);
    if (crane_initialized_) crane_.set_state(crane_pipe, crane_equalising);
}

KeyboardController::KeyboardController(std::shared_ptr<DriverHandles> handles, const bool master)
    : handles_(std::move(handles)), master_(master) {}

std::shared_ptr<DriverHandles> attach_keyboard_driver(Train& train, std::size_t master) {
    const auto engine = [&](const std::size_t i) {
        const auto* definition = i < train.cars().size() ? train.cars()[i].definition : nullptr;
        return definition && definition->engine ? &*definition->engine : nullptr;
    };
    if (!engine(master)) {
        master = SIZE_MAX;
        for (std::size_t i = 0; i < train.cars().size() && master == SIZE_MAX; ++i)
            if (engine(i)) master = i;
    }
    if (master == SIZE_MAX) return nullptr;
    auto handles = std::make_shared<DriverHandles>();
    if (engine(master)->throttle_notches > 0) handles->notches = engine(master)->throttle_notches;
    for (std::size_t i = 0; i < train.cars().size(); ++i) {
        if (!engine(i)) continue;
        train.set_module(i, std::make_unique<KeyboardController>(handles, i == master));
    }
    return handles;
}

std::shared_ptr<DriverHandles> attach_keyboard_group(Train& train, const std::vector<std::size_t>& cars,
                                                     std::size_t master) {
    const auto engine = [&](const std::size_t i) {
        const auto* definition = i < train.cars().size() ? train.cars()[i].definition : nullptr;
        return definition && definition->engine ? &*definition->engine : nullptr;
    };
    const auto in_group = [&](const std::size_t i) {
        return std::find(cars.begin(), cars.end(), i) != cars.end();
    };
    if (!in_group(master) || !engine(master)) {
        master = SIZE_MAX;
        for (const auto i : cars)
            if (engine(i)) {
                master = i;
                break;
            }
    }
    if (master == SIZE_MAX) return nullptr;
    auto handles = std::make_shared<DriverHandles>();
    if (engine(master)->throttle_notches > 0) handles->notches = engine(master)->throttle_notches;
    for (const auto i : cars) {
        if (!engine(i)) continue;
        train.set_module(i, std::make_unique<KeyboardController>(handles, i == master));
    }
    return handles;
}

void KeyboardController::step(const double dt, const EngineInputs& inputs, EngineDemands& demands) {
    demands = {};
    const auto& handles = *handles_;
    const auto notches = (std::max)(handles.notches, 1u);
    const auto throttle = (std::min)(handles.throttle, notches);
    const int reverser = handles.reverser * (inputs.flipped ? -1 : 1);
    const auto brake = handles.brake;
    const auto* engine = inputs.definition && inputs.definition->engine ? &*inputs.definition->engine : nullptr;
    // Traction: MaxForce up to the power hyperbola, scaled by the notch. An
    // electric engine needs a line it works on (WorksOnLineVoltages) when the
    // route's electrification is modelled.
    const bool powered = !engine || engine->kind != formats::EngineKind::electric || inputs.line_voltage < 0.0f
        || Electrification::works_on(*engine, {inputs.line_voltage, inputs.line_frequency});
    if (engine && powered && reverser != 0 && throttle > 0 && brake != BrakeHandle::emergency) {
        const float max_force = engine->max_force > 0.0f ? engine->max_force : 300000.0f;
        const float power = engine->max_power > 0.0f ? engine->max_power : max_force * 10.0f;
        const float speed = std::abs(inputs.speed);
        float force = (std::min)(max_force, power / (std::max)(speed, 0.5f));
        force *= static_cast<float>(throttle) / static_cast<float>(notches);
        if (engine->max_velocity > 0.0f && speed > engine->max_velocity) force = 0.0f;
        // Stay within adhesion: MaxForce of DLL engines is often far above it
        // (RTS ignores it), and slipping would make keyboard driving jumpy.
        // The sander raises the limit as it raises adhesion (Adheasion's third value).
        const float sand = handles.sanding && inputs.definition->adhesion[2] > 0.0f ? inputs.definition->adhesion[2] : 1.0f;
        const float mu = inputs.definition->adhesion[1] * sand * inputs.adhesion;
        if (mu > 0.0f) force = (std::min)(force, (inputs.definition->mass + inputs.cargo_mass) * 10.0f * mu * 0.9f);
        demands.force = force * static_cast<float>(reverser);
    }
    // Compressor with hysteresis (every engine); an electric one's only
    // with the line under its pantographs (2026-11-30: it charged with them
    // down).
    if (powered) {
        demands.main_reservoir_rate = compressor_rate(compressor_, inputs);
    } else {
        compressor_ = false;
        demands.main_reservoir_rate = 0.0f;
    }
    // The horn and the whistle blow from the master's main reservoir.
    if (master_) demands.main_reservoir_rate -= air_use_rate({handles.horn, handles.whistle, 0}, inputs);
    // The independent brake acts on every engine (multiple-unit line).
    demands.independent_brake = std::clamp(handles.independent, 0.0f, 4.0f);
    demands.sanding = handles.sanding;
    if (!master_) return;
    // The full 395 (brake_crane_395.hpp): its own УР and pipe chamber work
    // every position as RRS's krm395. The train's pipe itself stays openRTS's
    // realistic network; the crane only gives its engine's pipe node the
    // pressure its chamber asks for (EngineDemands::pipe_target).
    if (!crane_initialized_) {
        crane_.reset(inputs.train_pipe, handles_->equalising);
        crane_initialized_ = true;
    }
    crane_.set_charge_pressure(handles.charging_pressure);
    crane_.set_feed_line(inputs.main_reservoir);
    const auto position = static_cast<ValvePosition>(brake);
    crane_.step(position, static_cast<float>(dt));
    handles_->equalising = crane_.equalising();
    // The ЭПТ is the 395's controller, not its air: its clock and command
    // stay the driver_valve model's (the EPT rates unchanged).
    ValveState ep_state{handles_->equalising, handles_->ep_target};
    const ValveInputs valve{
        .pipe = inputs.train_pipe,
        .main_reservoir = inputs.main_reservoir,
        .cylinder = inputs.cylinder,
        .charging_pressure = handles.charging_pressure,
        .realistic = true,
        .ep_on = handles.ep_brake,
        .equalising_leak = inputs.equalising_leak,
    };
    const auto out = step_valve_395(ep_state, position, valve, static_cast<float>(dt));
    handles_->ep_target = ep_state.ep_target;
    demands.train_pipe_rate = out.pipe_rate;
    demands.equalising = crane_.equalising();
    demands.equalising_kept = crane_.equalising();
    demands.emergency = crane_.emergency();
    demands.pipe_feed = crane_.feed();
    // The engine's pipe follows the crane's equalising piston: I's wide-channel
    // chamber, II's `2 p0 - УР` pulse (then the УР); the other positions keep
    // the relay on the УР, and VI keeps its emergency vent. Using the piston's
    // target here, not the local 1e-4 m³ chamber, is what makes I -> II a fast
    // equalisation instead of a stale-chamber step.
    demands.pipe_direct = false;
    if (position == ValvePosition::charge || position == ValvePosition::running) {
        demands.pipe_target = crane_.pipe_target();
    } else {
        demands.pipe_target = -1.0f;
    }
    demands.systems = out.systems;
    if (out.ep_value >= 0.0f) {
        demands.ep_value = out.ep_value;
        demands.ep_command = out.ep_command;
    }
}

// ---------------------------------------------------------------------------
// Train

struct Train::Impl {
    std::optional<TrackTraveller> head; // front end of car 0
    std::optional<TrackTraveller> tail; // rear end of the last car
    std::vector<std::unique_ptr<CarModule>> controllers;
    std::vector<EngineDemands> demands;
    // Per car and bogie: the node and offset along it at the last update.
    struct BogieTrack {
        std::uint32_t node = ~0u;
        double offset{};
    };
    std::vector<std::array<BogieTrack, 2>> last_bogie;
    // Per car: this step's rail joint impacts (RTS v118 / v119, 0..1).
    std::vector<std::array<float, 2>> impacts;
    std::vector<TrainEvent> events;
    bool stopped_at_end = false;
    // Junctions the tail passed facing, still held for their ClearanceDist:
    // each with the metres left (counted here, not in the junction: the
    // train's own state, step 3 of docs/net-protocol-v2.md).
    std::vector<std::pair<std::uint32_t, double>> clearing;
    // Its step's junction writes while deferred (set_defer_junction_writes).
    bool defer_junction_writes = false;
    std::vector<JunctionWrite> junction_writes;
    // The way the train travels (leading_end / trailing_end: the signals,
    // speed posts and ALSN ahead), and how far it has gone against it since
    // it last moved that way.
    bool moving_backward = false;
    double against = 0.0;
    detail::RealisticAir air;
    detail::PhysicalAir physical; // TrainSettings::physical_air
};

Train::Train(std::vector<CarSetup> cars, const TrainSettings settings)
    : impl_(std::make_unique<Impl>()), settings_(settings), id_(next_train_id++) {
    settings_.coupler_substeps = std::clamp<std::uint32_t>(settings_.coupler_substeps, 1, 8);
    // Cars put down without a locomotive start with no air: their pipe, ЗР
    // and РК at 0 till an engine couples and charges them (testers
    // 2026-12-04: "при спавне отдельных вагонов у них заряжены РК и ЗР").
    const bool has_engine = std::any_of(cars.begin(), cars.end(), [](const CarSetup& s) { return s.definition && s.definition->engine; });
    for (const auto& setup : cars) {
        CarState car{.definition = setup.definition, .id = setup.id, .flipped = setup.flipped, .handbrake = setup.handbrake};
        for (std::size_t k = 0; k < 2; ++k) {
            car.shoes[k] = setup.shoes[k] != formats::BrakeShoe::unknown || !setup.definition ? setup.shoes[k] : shoe_of(*setup.definition);
        }
        // A train with an engine starts charged (RTS's initial state is not traced).
        car.pipe = has_engine ? 5.0f : 0.0f;
        car.auxiliary = has_engine ? 4.8f : 0.0f;
        car.control = has_engine ? 4.8f : 0.0f;
        car.charging_pipe = 0.0f;
        if (setup.definition && setup.definition->engine) {
            // Charged to the governor's cut-out (a cold start empties it).
            car.main_reservoir = compressor_range(&*setup.definition->engine).off;
            car.sand_left = setup.definition->engine->max_sanding_time;
            if (setup.definition->engine->kind == formats::EngineKind::diesel) {
                const float tank = setup.definition->engine->max_diesel_level;
                car.fuel_left = tank > 0.0f ? tank : 5000.0f;
            }
        }
        cars_.push_back(car);
    }
    if (!cars_.empty()) {
        cars_.front().pipe_ends |= pipe_hose_front | charging_hose_front | ep_cable_front | pipe_cock_front;
        cars_.back().pipe_ends |= pipe_hose_rear | charging_hose_rear | ep_cable_rear | pipe_cock_rear;
    }
    // Multiple-unit cables start connected where both touching ends have
    // one (SMECable / HVBus front, rear of the .eng, or of a trailer's
    // Wagon block; a flipped car's own front faces the train rear). RTS's
    // start state is not traced; the car menu connects and disconnects them.
    const auto end_has = [](const CarState& c, const bool train_front, const bool hv) {
        if (!c.definition) return false;
        const bool own_front = train_front != c.flipped;
        return c.definition->cable_ends(hv)[own_front ? 0 : 1] != 0;
    };
    for (std::size_t i = 0; i + 1 < cars_.size(); ++i) {
        auto& ahead = cars_[i];
        auto& behind = cars_[i + 1];
        for (const bool hv : {false, true}) {
            if (!end_has(ahead, false, hv) || !end_has(behind, true, hv)) continue;
            ahead.cables |= hv ? cable_hv_rear : cable_sme_rear;
            behind.cables |= hv ? cable_hv_front : cable_sme_front;
        }
    }
    // Centres laid back from the last car with every joint at gap 0.
    for (std::size_t i = cars_.size(); i-- > 1;) {
        auto& ahead = cars_[i - 1];
        const auto& behind = cars_[i];
        ahead.offset = behind.offset;
        ahead.offset = behind.offset - joint_gap(ahead, behind, 0.0, 0.0);
    }
    impl_->controllers.resize(cars_.size());
    impl_->demands.resize(cars_.size());
    impl_->last_bogie.resize(cars_.size());
    impl_->impacts.resize(cars_.size());
}

Train::~Train() = default;

double Train::length() const noexcept {
    if (cars_.empty()) return 0.0;
    return cars_.front().offset + length_of(cars_.front()) * 0.5 + length_of(cars_.back()) * 0.5;
}

std::optional<TrackTraveller> Train::front_end() const {
    return impl_->head;
}

std::optional<TrackTraveller> Train::rear_end() const {
    return impl_->tail;
}

std::optional<TrackTraveller> Train::trailing_end() const {
    if (impl_->moving_backward) return impl_->head;
    if (!impl_->tail) return std::nullopt;
    auto trailing = *impl_->tail;
    trailing.reverse();
    return trailing;
}

bool Train::rear_leads() const noexcept { return impl_->moving_backward; }

void Train::set_rear_leads(const bool rear) noexcept {
    impl_->moving_backward = rear;
    impl_->against = 0.0;
}

std::optional<TrackTraveller> Train::leading_end() const {
    if (!impl_->moving_backward) return impl_->head;
    if (!impl_->tail) return std::nullopt;
    auto lead = *impl_->tail;
    lead.reverse();
    return lead;
}

const EngineDemands* Train::demands_of(const std::size_t car) const noexcept {
    return car < impl_->demands.size() ? &impl_->demands[car] : nullptr;
}

std::size_t Train::emergency_cars() const noexcept {
    if (brake_model() != BrakeModel::realistic) return 0;
    if (settings_.physical_air) return impl_->physical.emergency_cars();
    std::size_t count = 0;
    for (const auto& air : impl_->air.state())
        if (air.emergency) ++count;
    return count;
}

std::vector<Train::EmergencyStart> Train::take_emergency_starts() {
    return settings_.physical_air ? impl_->physical.take_starts() : impl_->air.take_starts();
}

std::vector<std::size_t> Train::take_accelerators_fired() {
    return settings_.physical_air ? impl_->physical.take_fired() : impl_->air.take_fired();
}

void Train::set_resistance_model(const ResistanceModel model) noexcept { settings_.resistance = model; }

void Train::set_axle_dynamics(const bool on) noexcept {
    settings_.axle_dynamics = on;
    if (!on) return;
    for (auto& car : cars_) {
        const float r = car.definition->wheel_radius > 0.0f ? car.definition->wheel_radius : 0.5f;
        car.axle_omega.fill(car.velocity * (car.flipped ? -1.0f : 1.0f) / r);
        car.axle_slip.fill(0.0f);
    }
}

void Train::set_brake_model(const BrakeModel model) noexcept {
    if (settings_.brake_model != model && model == BrakeModel::realistic) {
        impl_->air.reset(cars_);
        impl_->physical.reset(cars_);
    }
    settings_.brake_model = model;
}

std::optional<AirInspection> Train::inspect_air(const std::size_t car) const {
    if (!settings_.physical_air) return std::nullopt;
    return impl_->physical.inspect(cars_, car);
}

void Train::set_physical_air(const bool on) noexcept {
    if (settings_.physical_air == on) return;
    // The model taking over starts from the cars' air as it stands and
    // the distributors as the other left them.
    if (on) {
        impl_->physical.reset(cars_);
        impl_->physical.take_from(impl_->air.state());
    } else {
        impl_->air.reset(cars_);
        impl_->physical.give_to(impl_->air.state());
    }
    settings_.physical_air = on;
}

BrakeModel Train::brake_model() const noexcept {
    if (settings_.brake_model != BrakeModel::realistic) return BrakeModel::rts;
    for (const auto& c : impl_->controllers)
        if (c && c->rts_brakes()) return BrakeModel::rts;
    return BrakeModel::realistic;
}

void Train::set_coupler_model(const CouplerModel model) noexcept {
    if (settings_.coupler_model == model) return;
    settings_.coupler_model = model;
    for (auto& car : cars_) car.draft = car.draft_behind = {};
}

void Train::set_passenger_draft_gear(const formats::DraftGear gear) noexcept {
    if (settings_.passenger_draft_gear == gear) return;
    settings_.passenger_draft_gear = gear;
    for (auto& car : cars_) car.draft = car.draft_behind = {};
}

const DraftGearProfile* Train::gear_profile(const CarState& car) const noexcept {
    if (!car.definition) return nullptr;
    const auto gear = car.definition->draft_gear;
    return draft_gear_profile(gear == formats::DraftGear::passenger ? settings_.passenger_draft_gear : gear);
}

bool Train::draft_gears_everywhere() const noexcept {
    if (cars_.size() < 2) return false;
    for (std::size_t i = 0; i + 1 < cars_.size(); ++i)
        if (!gear_profile(cars_[i]) || !gear_profile(cars_[i + 1])) return false;
    return true;
}

void Train::set_coupler_substeps(const std::uint32_t substeps) noexcept {
    settings_.coupler_substeps = std::clamp<std::uint32_t>(substeps, 1, 8);
}

void Train::show_car_derailed(const std::size_t car, const bool derailed, const float tilt, const float tilt_target) {
    if (car >= cars_.size()) return;
    auto& c = cars_[car];
    c.derailed = derailed;
    c.derail = derailed ? DerailKind::tipping : DerailKind::none;
    if (!derailed) {
        c.tilt = c.tilt_target = 0.0f;
        return;
    }
    // A roll already shown goes on from where it is (the owner sends it
    // again with each position): only a fresh one starts at the owner's.
    if (c.tilt == 0.0f) c.tilt = tilt;
    c.tilt_target = tilt_target;
}

void Train::ease_shown_derail(const float elapsed, const float rate) {
    for (auto& c : cars_) {
        if (c.derail == DerailKind::none) continue;
        const float step = rate * elapsed;
        c.tilt = c.tilt < c.tilt_target ? (std::min)(c.tilt_target, c.tilt + step) : (std::max)(c.tilt_target, c.tilt - step);
    }
}

void Train::set_car_flags(const std::size_t car, const CarFlags which, const std::uint8_t mask, const bool on) {
    if (car >= cars_.size()) return;
    auto& state = cars_[car];
    std::uint8_t* bits = nullptr;
    switch (which) {
    case CarFlags::pipe_ends: bits = &state.pipe_ends; break;
    case CarFlags::coupler_open: bits = &state.coupler_open; break;
    case CarFlags::valves: bits = &state.valves; break;
    case CarFlags::chocks: bits = &state.chocks; break;
    case CarFlags::cables: bits = &state.cables; break;
    }
    if (!bits) return;
    *bits = on ? static_cast<std::uint8_t>(*bits | mask) : static_cast<std::uint8_t>(*bits & ~mask);
    asleep_ = false;
}

void Train::set_handbrake(const std::size_t car, const float value) {
    if (car >= cars_.size()) return;
    cars_[car].handbrake = std::clamp(value, 0.0f, 1.0f);
    asleep_ = false;
}

float Train::add_fuel(const std::size_t car, const float litres) {
    if (car >= cars_.size() || cars_[car].fuel_left < 0.0f || litres <= 0.0f) return 0.0f;
    auto& c = cars_[car];
    const float tank = c.definition && c.definition->engine && c.definition->engine->max_diesel_level > 0.0f
                           ? c.definition->engine->max_diesel_level
                           : 5000.0f;
    const float added = std::clamp(tank - c.fuel_left, 0.0f, litres);
    c.fuel_left += added;
    return added;
}

float Train::add_sand(const std::size_t car, const float seconds) {
    if (car >= cars_.size() || seconds <= 0.0f) return 0.0f;
    auto& c = cars_[car];
    // Unlimited sand (no MaxSandingTime) takes none.
    if (!c.definition || !c.definition->engine || c.definition->engine->max_sanding_time <= 0.0f || c.sand_left < 0.0f) return 0.0f;
    const float added = std::clamp(c.definition->engine->max_sanding_time - c.sand_left, 0.0f, seconds);
    c.sand_left += added;
    return added;
}

void Train::scatter_ep_fill(const std::uint32_t seed) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> train_pace(0.8f, 1.2f), car_pace(0.95f, 1.05f);
    const float pace = train_pace(random);
    for (auto& car : cars_) car.ep_fill = std::clamp(pace * car_pace(random), 0.75f, 1.25f);
}

float Train::equalising_leak(const int condition) noexcept {
    if (condition <= 0) return 0.0f;
    // atm in 3 min by the condition 1 .. 10: 0.3 at 1 to 0.1 at 5, 0.05 a
    // step; then the testers' 0.07, 0.05, 0.03, 0.02 and 0 at 10.
    constexpr float per_3_min[10] = {0.3f, 0.25f, 0.2f, 0.15f, 0.1f, 0.07f, 0.05f, 0.03f, 0.02f, 0.0f};
    return per_3_min[(std::min)(condition, 10) - 1] / 3.0f;
}

float Train::joint_swing(const std::size_t joint) const noexcept { return joint < swings_.size() ? swings_[joint].swing : 0.0f; }

double Train::joint_swing_at(const std::size_t joint) const noexcept { return joint < swings_.size() ? swings_[joint].swing_at : -1.0; }

void Train::reset_swings() {
    swings_.clear();
    largest_swing_ = {};
    size_swings();
}

void Train::size_swings() {
    // A joint each pair of cars; the train coupled or cut: anew.
    const std::size_t joints = cars_.empty() ? 0 : cars_.size() - 1;
    if (swings_.size() == joints) return;
    swings_.assign(joints, JointSwing{});
    largest_swing_ = {};
    swing_settled_at_ = swing_clock_ + coupler_swing_settle;
}

void Train::set_brake_condition(const int condition, const std::uint32_t seed) {
    brake_condition_ = std::clamp(condition, 0, 10);
    brake_seed_ = seed;
    // The СА-3 pairs' play by the same condition (testers 2026-12-10): each
    // joint's within 5 mm above 10 mm at 10 .. 20 mm at 1, a draw of its own
    // (its own stream: the brakes' draws stay as they were); nominal when
    // "off".
    {
        std::mt19937 play(seed ^ 0x2545f491u);
        std::uniform_real_distribution<float> unit(0.0f, 1.0f);
        const float worn = brake_condition_ == 0 ? 0.0f : static_cast<float>(10 - brake_condition_) / 9.0f;
        for (auto& car : cars_) {
            car.coupler_slack = static_cast<float>(sa3_slack);
            if (brake_condition_ != 0) car.coupler_slack += 0.010f * worn + 0.005f * unit(play);
        }
    }
    if (brake_condition_ == 0) {
        for (auto& car : cars_) car.wear = {};
        return;
    }
    // The train's wear 0 (10, from the works) .. 1 (1, due for an overhaul);
    // each car's about it, the wider the worse; each figure of a car its
    // own draw about the car's (a leaky pipe, a good distributor).
    std::mt19937 random(seed ^ 0x5bd1e995u);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const float wear = static_cast<float>(10 - brake_condition_) / 9.0f;
    const float spread = 0.06f + 0.24f * wear;
    for (auto& car : cars_) {
        const float own = std::clamp(wear + spread * (2.0f * unit(random) - 1.0f), 0.0f, 1.0f);
        const auto figure = [&] { return own * (0.6f + 0.8f * unit(random)); };
        auto& w = car.wear;
        const float pipe = figure(), reservoir = figure(), cylinder = figure();
        // Linear in the wear (testers 2026-12-10: the scale 10 .. 1 even,
        // 6 the anchor): each leak's mean over the cars at 6 as it was with
        // 3 x⁴, 0.25 x² and 0.4 x² before (0.21, 0.064, 0.092 atm/min).
        w.pipe_leak = 0.01f + 0.448f * pipe;
        w.reservoir_leak = car.definition && car.definition->engine ? 0.01f + 0.1225f * reservoir : 0.0f;
        w.cylinder_leak = 0.005f + 0.196f * cylinder;
        w.pace = std::clamp(1.0f - 0.35f * own * (unit(random) - 0.25f) - 0.03f * (unit(random) - 0.5f), 0.6f, 1.15f);
        w.sensitivity = std::clamp(1.0f + 0.6f * own * (unit(random) - 0.25f) + 0.05f * (unit(random) - 0.5f), 0.8f, 1.6f);
        w.rigging = std::clamp(1.0f - 0.35f * own * (0.2f + 0.8f * unit(random)) - 0.02f * unit(random), 0.55f, 1.0f);
    }
    // The ЗР's leak (testers 2026-12-18): at 5 atm 0.01 atm in 5 min at 10,
    // 0.1 at 1, linear between; each car's about the train's, by its own
    // stream (the draws above stay as they were).
    std::mt19937 auxiliary(seed ^ 0x68e31da4u);
    for (auto& car : cars_) {
        const float own = std::clamp(wear + spread * (2.0f * unit(auxiliary) - 1.0f), 0.0f, 1.0f) * (0.6f + 0.8f * unit(auxiliary));
        car.wear.auxiliary_leak = 0.002f + 0.018f * own;
    }
}

void Train::set_distributor_modes(const std::size_t car, const DistributorModes& modes) {
    if (car >= cars_.size()) return;
    cars_[car].distributor = modes;
    asleep_ = false;
}

formats::BrakeShoe Train::brake_shoe(const std::size_t car, const std::size_t bogie) const noexcept {
    if (car >= cars_.size() || bogie > 1) return formats::BrakeShoe::unknown;
    return shoe_in_use(cars_[car], bogie, settings_);
}

void Train::set_brake_shoes(const std::size_t car, const std::array<formats::BrakeShoe, 2>& shoes) {
    if (car >= cars_.size()) return;
    for (std::size_t b = 0; b < 2; ++b) {
        if (cars_[car].shoes[b] != shoes[b]) replace_brake_shoes(car, b);
    }
    cars_[car].shoes = shoes;
    asleep_ = false;
}

namespace {

// A bogie's wheel sets slide locked for `metres`: their flat deepens (the
// heavier the axle, the faster); a new one stands somewhere on the wheel.
void grow_flat(CarState& car, const std::size_t bogie, const double metres, const std::size_t index) {
    if (!car.definition || metres <= 0.0) return;
    const float axle_tonnes = mass_of(car) * 0.001f / 4.0f;
    const float before = car.flat[bogie];
    car.flat[bogie] = (std::min)(flat_deepest, before + flat_per_metre * static_cast<float>(metres) * std::sqrt((std::max)(axle_tonnes, 1.0f) / 20.0f));
    if (before == 0.0f) {
        const double seed = car.rolled[bogie] * 0.37 + static_cast<double>(index) * 0.618 + static_cast<double>(bogie) * 0.5;
        car.flat_phase[bogie][0] = static_cast<float>(seed - std::floor(seed));
        car.flat_phase[bogie][1] = static_cast<float>(std::fmod(car.flat_phase[bogie][0] + 0.41, 1.0));
    }
}

} // namespace

void Train::set_wheel_flat(const std::size_t car, const std::size_t bogie, const float mm) {
    if (car >= cars_.size() || bogie > 1) return;
    auto& state = cars_[car];
    state.flat[bogie] = 0.0f;
    if (mm > 0.0f) {
        grow_flat(state, bogie, 0.001, car);
        state.flat[bogie] = (std::min)(mm, flat_deepest);
    }
}

void Train::replace_brake_shoes(const std::size_t car, const std::size_t bogie) {
    if (car >= cars_.size() || bogie > 1) return;
    auto& state = cars_[car].shoe_state[bogie];
    state.wear = 0.0f;
    state.burning = false;
    state.heat = 0.0f;
    state.wet = 0.0f;
    asleep_ = false;
}

void Train::set_air(const std::size_t car, const Air& air) {
    if (car >= cars_.size()) return;
    auto& c = cars_[car];
    c.pipe = (std::max)(air.pipe, 0.0f);
    c.charging_pipe = (std::max)(air.charging_pipe, 0.0f);
    c.cylinder = (std::max)(air.cylinder, 0.0f);
    c.auxiliary = (std::max)(air.auxiliary, 0.0f);
    c.control = (std::max)(air.control, 0.0f);
    if (c.definition && c.definition->engine) c.main_reservoir = (std::max)(air.main_reservoir, 0.0f);
    if (settings_.physical_air) impl_->physical.set_car_air(car, c);
    impl_->air.set_car_air(car, c);
    asleep_ = false;
}

void Train::set_shown(const std::size_t car, const float force, const float brake_force, const float independent) {
    if (car >= cars_.size()) return;
    auto& c = cars_[car];
    c.force = force;
    c.brake_force = (std::max)(brake_force, 0.0f);
    c.independent = (std::max)(independent, 0.0f);
}

void Train::set_bogies(const std::size_t car, const float ahead, const float behind) {
    if (car >= cars_.size()) return;
    cars_[car].bogie_ahead = (std::max)(ahead, 0.0f);
    cars_[car].bogie_behind = (std::max)(behind, 0.0f);
}

void Train::set_module(const std::size_t car, std::unique_ptr<CarModule> controller) {
    if (car < impl_->controllers.size()) impl_->controllers[car] = std::move(controller);
}

CarModule* Train::module(const std::size_t car) {
    return car < impl_->controllers.size() ? impl_->controllers[car].get() : nullptr;
}

std::vector<TrainEvent> Train::take_events() {
    return std::exchange(impl_->events, {});
}

void Train::vacate() {
    if (!network_ || !impl_->tail) return;
    // Junctions under the train, from the tail to the front.
    TrackTraveller walker = *impl_->tail;
    const auto under = walker.move(length(), JunctionMode::plain);
    for (const auto& pass : under.junctions) network_->release_junction(pass.junction, id_);
    // Junctions behind it that the tail still keeps (clearance): its own
    // count, and any the track still has it on.
    for (const auto& [junction, metres] : impl_->clearing) network_->release_junction(junction, id_);
    impl_->clearing.clear();
    for (std::uint32_t node = 0; node < network_->node_count(); ++node) {
        auto* state = network_->junction(node);
        if (state && (state->clearance.contains(id_) || std::find(state->occupants.begin(), state->occupants.end(), id_) !=
                                                            state->occupants.end()))
            network_->release_junction(node, id_);
    }
}

std::vector<CarId> Train::car_ids() const {
    std::vector<CarId> out;
    out.reserve(cars_.size());
    for (const auto& car : cars_) out.push_back(car.id);
    return out;
}

std::optional<std::size_t> Train::index_of(const CarId id) const noexcept {
    if (!id) return std::nullopt;
    for (std::size_t i = 0; i < cars_.size(); ++i)
        if (cars_[i].id == id) return i;
    return std::nullopt;
}

bool Train::turn_around() {
    if (!network_ || !impl_->head || !impl_->tail || cars_.empty()) return false;
    for (const auto& car : cars_) {
        if (std::abs(car.velocity) > 0.1f) return false;
    }
    // The ends swap and face the other way.
    auto head = *impl_->tail;
    auto tail = *impl_->head;
    head.reverse();
    tail.reverse();
    impl_->head = head;
    impl_->tail = tail;
    reverse_cars();
    impl_->moving_backward = false;
    impl_->against = 0.0;
    impl_->stopped_at_end = false;
    move_and_update(0.0, 0.0);
    return true;
}

// The car order and every car's orientation reverse; the ends of the
// travellers are the caller's business.
void Train::reverse_cars() {
    std::swap(push_front_, push_rear_);
    const auto swap_ends = [](const std::uint8_t bits, const std::uint8_t front, const std::uint8_t rear) {
        std::uint8_t result = bits & static_cast<std::uint8_t>(~(front | rear));
        if (bits & front) result |= rear;
        if (bits & rear) result |= front;
        return result;
    };
    // Offsets are measured forward from the last car: the old first car is
    // the new last one, and forward is the old backward.
    const double first = cars_.front().offset;
    for (auto& car : cars_) {
        car.offset = first - car.offset;
        car.flipped = !car.flipped;
        car.velocity = -car.velocity;
        car.acceleration = -car.acceleration;
        car.pitch = -car.pitch;
        car.coupler_force = 0.0f;
        car.draft = {};
        car.draft_behind = {};
        car.travelled = -car.travelled;
        car.rolled = {-car.rolled[0], -car.rolled[1]};
        std::swap(car.bogie_ahead, car.bogie_behind);
        car.body[2] = -car.body[2];
        car.body_rate[2] = -car.body_rate[2];
        if (settings_.body_motion == BodyMotionModel::openrts) {
            reverse_body(car.motion);
            car.body[0] = car.motion.pose_shift[0];
            car.body_rate[0] = car.motion.shift_rate[0];
            for (int axis = 0; axis < 3; ++axis) car.body_turn[axis] = car.motion.pose_turn[axis];
        }
        car.pipe_ends = swap_ends(car.pipe_ends, pipe_hose_front, pipe_hose_rear);
        car.pipe_ends = swap_ends(car.pipe_ends, charging_hose_front, charging_hose_rear);
        car.pipe_ends = swap_ends(car.pipe_ends, ep_cable_front, ep_cable_rear);
        car.pipe_ends = swap_ends(car.pipe_ends, pipe_cock_front, pipe_cock_rear);
        car.coupler_open = swap_ends(car.coupler_open, coupler_open_front, coupler_open_rear);
        car.coupler_open = swap_ends(car.coupler_open, coupler_broken_front, coupler_broken_rear);
        car.cables = swap_ends(car.cables, cable_sme_front, cable_sme_rear);
        car.cables = swap_ends(car.cables, cable_hv_front, cable_hv_rear);
        car.chocks = swap_ends(car.chocks, chock_front, chock_rear);
    }
    std::reverse(cars_.begin(), cars_.end());
    if (brake_model() == BrakeModel::realistic) {
        impl_->air.reverse(cars_);
        impl_->physical.reverse(cars_);
    }
    std::reverse(impl_->controllers.begin(), impl_->controllers.end());
    std::reverse(impl_->demands.begin(), impl_->demands.end());
    std::reverse(impl_->last_bogie.begin(), impl_->last_bogie.end());
    std::reverse(impl_->impacts.begin(), impl_->impacts.end());
    for (auto& bogies : impl_->last_bogie) std::swap(bogies[0], bogies[1]);
}

void Train::occupy_under() {
    if (!network_ || !impl_->tail) return;
    TrackTraveller walker = *impl_->tail;
    walker.move(length(), JunctionMode::occupy, id_);
}

bool Train::derailed() const noexcept {
    return std::any_of(cars_.begin(), cars_.end(), [](const CarState& car) { return car.derailed; });
}

double Train::mass() const noexcept {
    double total = 0.0;
    for (const auto& car : cars_) total += mass_of(car);
    return total;
}

void Train::set_cargo(const std::size_t car, const float mass_kg, std::string id, const float capacity_kg) {
    if (car >= cars_.size()) return;
    auto& state = cars_[car];
    state.cargo_mass = (std::max)(mass_kg, 0.0f);
    state.cargo_id = state.cargo_mass > 0.0f ? std::move(id) : std::string{};
    // The auto mode needs the full-load mass of this cargo, not just what is
    // aboard now. -1 keeps a capacity already known from an earlier call.
    if (capacity_kg >= 0.0f) state.cargo_capacity = capacity_kg;
}

void Train::hit(const std::size_t index, const float force, const float (&direction)[3], const float time) {
    if (index >= cars_.size() || force <= 0.0f) return;
    auto& car = cars_[index];
    const float m = mass_of(car);
    const float shove = force / m * time;
    if (!car.derailed) {
        if (settings_.derailment && force > car.definition->derail_buffer_force) {
            car.derailed = true;
            car.derail = DerailKind::sliding;
            car.slide_speed = car.velocity;
            car.slide = 0.0f;
            car.slide_origin_set = false;
            impl_->events.push_back({.kind = TrainEventKind::derailment, .car = static_cast<std::uint32_t>(index), .amount = force,
                                     .cause = DerailCause::hit, .speed = car.velocity, .radius = car.radius});
            return;
        }
        for (int axis = 0; axis < 3; ++axis) {
            car.body[axis] = std::clamp(car.body[axis] + direction[axis] * shove, -0.3f, 0.3f);
        }
        return;
    }
    // Derailed and sliding: a hit along it folds it a little more.
    if (car.derail == DerailKind::sliding && std::abs(direction[2]) > 0.7f) {
        const float side = car.yaw_target < 0.0f ? -1.0f : 1.0f;
        car.yaw_target = side * (std::min)(std::abs(car.yaw_target) + shove * 0.02f, 0.8f);
    }
    // Derailed: a side hit rolls it (the 0x589A14 branch for a hit near the
    // middle of the car).
    if (std::abs(direction[0]) > 0.3f) {
        const float side = direction[0] > 0.0f ? 1.0f : -1.0f;
        car.tilt_rate += shove / (std::max)(car.definition->width, 1.0f) * side;
        if (car.roll_side == 0) car.roll_side = static_cast<std::int8_t>(side > 0.0f ? -1 : 1);
    }
}

void Train::stop_slide(const std::size_t index) {
    if (index < cars_.size()) cars_[index].slide_speed = 0.0f;
}

void Train::add_velocity(const float change) {
    for (auto& car : cars_) car.velocity += change;
}

void Train::set_push(const bool front, const float newtons, const double seconds) {
    (front ? push_front_ : push_rear_) = (std::max)(newtons, 0.0f);
    push_left_ = (std::max)(push_left_, seconds);
}

void Train::shift(const double metres) {
    if (!network_ || !impl_->head || metres == 0.0) return;
    // The cars roll the way they are moved: their wheels turn.
    for (auto& car : cars_) car.run(metres);
    move_and_update(metres, metres);
}

std::unique_ptr<Train> Train::uncouple(const std::size_t index, const bool close_cocks, const bool keep_open) {
    if (!network_ || !impl_->tail || index == 0 || index >= cars_.size()) return nullptr;
    auto rear = std::make_unique<Train>(std::vector<CarSetup>{}, settings_);
    // The switches under the train stay as they lie while it comes apart: with nobody on them for a moment they would
    // go back to their main route under its wheels (cars cut off on a hump's switch, 2026-12-31).
    TrackTraveller whole = *impl_->tail;
    const auto under = whole.move(length(), JunctionMode::occupy, rear->id_);
    vacate();
    impl_->clearing.clear();
    // The new ends, measured from the tail (offsets count from the last car).
    const double last_half = length_of(cars_.back()) * 0.5;
    TrackTraveller rear_head = *impl_->tail;
    rear_head.move(cars_[index].offset + length_of(cars_[index]) * 0.5 + last_half);
    TrackTraveller front_tail = *impl_->tail;
    front_tail.move(cars_[index - 1].offset - length_of(cars_[index - 1]) * 0.5 + last_half);
    rear->network_ = network_;
    rear->impl_->head = rear_head;
    rear->impl_->tail = *impl_->tail;
    rear->impl_->moving_backward = impl_->moving_backward;
    rear->impl_->against = impl_->against;
    impl_->tail = front_tail;

    // The distributors go with their cars (RealisticAir::cut).
    if (brake_model() == BrakeModel::realistic) {
        impl_->air.cut(cars_, index, rear->impl_->air);
        impl_->physical.cut(cars_, index, rear->impl_->physical);
    }
    const auto split = static_cast<std::ptrdiff_t>(index);
    const auto move_tail = [split](auto& from, auto& to) {
        to.assign(std::make_move_iterator(from.begin() + split), std::make_move_iterator(from.end()));
        from.erase(from.begin() + split, from.end());
    };
    move_tail(cars_, rear->cars_);
    move_tail(impl_->controllers, rear->impl_->controllers);
    move_tail(impl_->demands, rear->impl_->demands);
    move_tail(impl_->last_bogie, rear->impl_->last_bogie);
    move_tail(impl_->impacts, rear->impl_->impacts);
    // This train's new last car is the reference.
    const double base = cars_.back().offset;
    for (auto& car : cars_) car.offset -= base;

    auto& behind = cars_.back();
    auto& ahead = rear->cars_.front();
    behind.pipe_ends |= pipe_hose_rear | charging_hose_rear | ep_cable_rear;
    ahead.pipe_ends |= pipe_hose_front | charging_hose_front | ep_cable_front;
    // RTS 0x469858: the control cable and the HV bus part at the cut too.
    behind.cables &= static_cast<std::uint8_t>(~(cable_sme_rear | cable_hv_rear));
    ahead.cables &= static_cast<std::uint8_t>(~(cable_sme_front | cable_hv_front));
    if (close_cocks) {
        behind.pipe_ends |= pipe_cock_rear;
        ahead.pipe_ends |= pipe_cock_front;
    }
    if (keep_open) {
        behind.coupler_open |= coupler_open_rear;
        ahead.coupler_open |= coupler_open_front;
    }
    for (auto* train : {this, rear.get()}) {
        for (auto& car : train->cars_) {
            car.coupler_force = 0.0f;
            car.draft = {};
            car.draft_behind = {};
        }
        train->occupy_under();
    }
    // The part behind lets go of those under the front one alone.
    TrackTraveller part = *rear->impl_->tail;
    const auto kept = part.move(rear->length(), JunctionMode::plain);
    for (const auto& pass : under.junctions)
        if (std::none_of(kept.junctions.begin(), kept.junctions.end(), [&](const auto& k) { return k.junction == pass.junction; })) network_->release_junction(pass.junction, rear->id_);
    for (auto* train : {this, rear.get()}) train->move_and_update(0.0, 0.0);
    return rear;
}

std::vector<float> Train::joint_forces() const {
    std::vector<float> out(cars_.size() > 1 ? cars_.size() - 1 : 0, 0.0f);
    const bool moving = std::abs(speed()) > 0.05;
    double behind = 0.0;
    for (std::size_t k = cars_.size(); k-- > 1;) {
        const auto& c = cars_[k];
        const double towards = c.velocity > 0.0f ? 1.0 : c.velocity < 0.0f ? -1.0 : 0.0;
        const double own = c.force - c.grade - towards * (c.resistance + c.brake_force);
        behind += mass_of(c) * c.acceleration - own;
        out[k - 1] = moving ? static_cast<float>(behind) : cars_[k - 1].coupler_force * 0.5f;
    }
    return out;
}

bool Train::couple(Train& other, const bool at_front, const bool other_front, const double gap) {
    if (&other == this || !network_ || !other.network_ || !impl_->tail || !other.impl_->tail || other.cars_.empty()) {
        return false;
    }
    vacate();
    other.vacate();
    // The other train must touch with its rear when it goes in front, with
    // its front when it goes behind.
    if (other_front == at_front) {
        auto head = *other.impl_->tail;
        auto tail = *other.impl_->head;
        head.reverse();
        tail.reverse();
        other.impl_->head = head;
        other.impl_->tail = tail;
        other.reverse_cars();
    }
    auto& joint_behind = at_front ? other.cars_.back() : cars_.back();
    auto& joint_ahead = at_front ? cars_.front() : other.cars_.front();
    // Only the couplers join: the hoses, the EP cable and the end cocks stay
    // as they were (hanging, closed) for the driver to join by hand (the car
    // menu, set_car_flags).
    joint_behind.coupler_open &= static_cast<std::uint8_t>(~coupler_open_rear);
    joint_ahead.coupler_open &= static_cast<std::uint8_t>(~coupler_open_front);
    // The distributors go with their cars (RealisticAir::join).
    if (brake_model() == BrakeModel::realistic) {
        impl_->air.join(cars_, other.impl_->air, other.cars_, at_front);
        impl_->physical.join(cars_, other.impl_->physical, other.cars_, at_front);
    }

    const auto join = [](auto& first, auto& second) {
        // first = first + second
        first.insert(first.end(), std::make_move_iterator(second.begin()), std::make_move_iterator(second.end()));
        second.clear();
    };
    if (at_front) {
        // Other ahead: its last car's centre is this front car's front end,
        // the gap and its half length ahead of this train's front car centre.
        const double distance = cars_.front().offset + length_of(cars_.front()) * 0.5 + gap + length_of(other.cars_.back()) * 0.5;
        for (auto& car : other.cars_) car.offset += distance;
        join(other.cars_, cars_);
        join(other.impl_->controllers, impl_->controllers);
        join(other.impl_->demands, impl_->demands);
        join(other.impl_->last_bogie, impl_->last_bogie);
        join(other.impl_->impacts, impl_->impacts);
        std::swap(cars_, other.cars_);
        std::swap(impl_->controllers, other.impl_->controllers);
        std::swap(impl_->demands, other.impl_->demands);
        std::swap(impl_->last_bogie, other.impl_->last_bogie);
        std::swap(impl_->impacts, other.impl_->impacts);
        impl_->head = other.impl_->head;
    } else {
        // Other behind: its last car becomes the reference.
        const double distance = other.cars_.front().offset + length_of(other.cars_.front()) * 0.5 + gap + length_of(cars_.back()) * 0.5;
        for (auto& car : cars_) car.offset += distance;
        join(cars_, other.cars_);
        join(impl_->controllers, other.impl_->controllers);
        join(impl_->demands, other.impl_->demands);
        join(impl_->last_bogie, other.impl_->last_bogie);
        join(impl_->impacts, other.impl_->impacts);
        impl_->tail = other.impl_->tail;
    }
    other.network_ = nullptr;
    other.impl_->head.reset();
    other.impl_->tail.reset();
    impl_->clearing.clear();
    impl_->stopped_at_end = false;
    occupy_under();
    move_and_update(0.0, 0.0);
    return true;
}

bool Train::place(TrackNetwork& network, const std::uint32_t node, const double offset, const bool forward,
                  std::string* error) {
    vacate();
    if (cars_.empty()) {
        if (error) *error = "empty train";
        return false;
    }
    TrackTraveller head(network, node, offset, forward);
    TrackTraveller tail = head;
    const auto laid = tail.move(-length());
    if (!laid.ok()) {
        if (error) *error = "not enough track behind the front for the train";
        return false;
    }
    network_ = &network;
    impl_->head = head;
    impl_->tail = tail;
    // Mark the junctions under the train as occupied by walking it once.
    TrackTraveller walker = tail;
    walker.move(length(), JunctionMode::occupy, id_);
    impl_->stopped_at_end = false;
    for (auto& car : cars_) {
        car.derailed = false;
        car.derail = DerailKind::none;
        car.tilt = car.tilt_target = car.tilt_rate = 0.0f;
        car.roll_side = 0;
        car.climb = {};
        car.climb_count = 0;
        car.fallen = false;
        car.slide = car.slide_speed = 0.0f;
        car.slide_origin_set = false;
        car.yaw = car.yaw_target = 0.0f;
        car.velocity = 0.0f;
        car.acceleration = 0.0f;
    }
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        impl_->last_bogie[i] = {};
    }
    // Pitch, radius and bogie positions for the first step.
    move_and_update(0.0, 0.0);
    return true;
}

std::vector<CarPlacement> Train::placements() const {
    std::vector<CarPlacement> result;
    if (!impl_->tail || cars_.empty()) return result;
    const auto& last = cars_.back();
    result.resize(cars_.size());
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        const auto& car = cars_[i];
        // Bogies at 35 % of the length from the centre (RTS takes the bogie
        // positions from the shape; the renderer refines the look).
        const double ahead = car.bogie_ahead > 0.0f ? car.bogie_ahead : length_of(car) * 0.35;
        const double behind = car.bogie_behind > 0.0f ? car.bogie_behind : length_of(car) * 0.35;
        const double centre = length_of(last) * 0.5 + car.offset;
        TrackTraveller rear = *impl_->tail;
        rear.move(centre - behind);
        TrackTraveller front = rear;
        front.move(ahead + behind);
        result[i] = {front.pose(), rear.pose()};
    }
    return result;
}

std::vector<CarPlacement> Train::car_ends() const {
    std::vector<CarPlacement> result;
    if (!impl_->tail || cars_.empty()) return result;
    const auto& last = cars_.back();
    result.resize(cars_.size());
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        const auto& car = cars_[i];
        TrackTraveller rear = *impl_->tail;
        rear.move(length_of(last) * 0.5 + car.offset - length_of(car) * 0.5);
        TrackTraveller front = rear;
        front.move(length_of(car));
        result[i] = {front.pose(), rear.pose()};
    }
    return result;
}

std::vector<TrackTraveller> Train::car_centres() const {
    std::vector<TrackTraveller> result;
    if (!impl_->tail || cars_.empty()) return result;
    const auto& last = cars_.back();
    result.reserve(cars_.size());
    for (const auto& car : cars_) {
        TrackTraveller centre = *impl_->tail;
        centre.move(length_of(last) * 0.5 + car.offset);
        result.push_back(centre);
    }
    return result;
}

void Train::set_line_supply(const std::size_t car, const float voltage, const float frequency) {
    if (car >= cars_.size()) return;
    cars_[car].line_voltage = voltage;
    cars_[car].line_frequency = frequency;
}

void Train::set_line_load(const std::size_t car, const float current, const float heat, const bool burnt) {
    if (car >= cars_.size()) return;
    cars_[car].line_current = current;
    cars_[car].line_heat = heat;
    cars_[car].line_burnt = burnt;
}

double Train::brake_pressing() const {
    // Cast iron's friction at 40 km/h by the rules' design formula
    // (0.27 (v + 100) / (5v + 100)).
    constexpr double cast_iron_40 = 0.27 * 140.0 / 300.0;
    double pressing = 0.0, weight = 0.0;
    for (const auto& car : cars_) {
        if (!car.definition) continue;
        weight += mass_of(car) * gravity;
        if (!(car.definition->brakes.system & 5)) continue;
        const float reference = brake_force_pressure(*car.definition);
        if (reference <= 0.0f) continue;
        const auto kind = distributor_kind(*car.definition);
        const float full_cylinder = distributor_full_cylinder(kind, effective_load(car.distributor.load, mass_of(car)));
        for (std::size_t b = 0; b < 2; ++b) pressing += bogie_full_force(car, b, settings_) * (full_cylinder / reference) / cast_iron_40;
    }
    return weight > 0.0 ? 100.0 * pressing / weight : 0.0;
}

void Train::save_state(StateWriter& out) const {
    const auto& impl = *impl_;
    const auto end = [&](const char* key, const std::optional<TrackTraveller>& t) {
        if (t) out.put(key, t->node(), t->offset(), t->forward());
    };
    end("head", impl.head);
    end("tail", impl.tail);
    out.put("travel", impl.moving_backward, impl.against, impl.stopped_at_end, asleep_);
    out.put("condition", brake_condition_, brake_seed_);
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        const auto& c = cars_[i];
        const std::string p = "c" + std::to_string(i) + ".";
        out.put(p + "motion", c.offset, c.velocity, c.travelled, c.rolled[0], c.rolled[1]);
        out.put(p + "air", c.pipe, c.auxiliary, c.cylinder, c.independent, c.control, c.charging_pipe, c.ep, c.ep_command, c.ep_fill,
                c.main_reservoir);
        out.put(p + "evr", c.ep_pressure);
        out.put(p + "hand", c.handbrake, c.pipe_ends, c.coupler_open, c.cables, c.valves, c.chocks);
        out.put(p + "distributor", c.distributor.load, c.distributor.mountain, c.distributor.plug, c.valve_feed, c.distributor_channel,
                c.distributor_discharge);
        out.put(p + "flat", c.flat[0], c.flat[1], c.flat_phase[0][0], c.flat_phase[0][1], c.flat_phase[1][0], c.flat_phase[1][1],
                c.flat_seen[0], c.flat_seen[1]);
        out.put(p + "shoes", c.shoe_state[0].wet, c.shoe_state[0].heat, c.shoe_state[0].wear, c.shoe_state[0].burning,
                c.shoe_state[1].wet, c.shoe_state[1].heat, c.shoe_state[1].wear, c.shoe_state[1].burning, c.slid);
        out.put(p + "sand", c.sand_left, c.sand_travel);
        out.put(p + "fuel", c.fuel_left);
        out.put(p + "wear", c.wear.pipe_leak, c.wear.reservoir_leak, c.wear.cylinder_leak, c.wear.pace, c.wear.sensitivity, c.wear.rigging);
        out.put(p + "play", c.coupler_slack);
        out.put(p + "wear_auxiliary", c.wear.auxiliary_leak);
    }
    // The physical air writes the realistic air's keys too (its own state).
    if (settings_.physical_air) impl.physical.save(out);
    else impl.air.save(out);
    // Each module its own block: "k<car>.<name> <version>", its keys under
    // "k<car>.<name>.". "modules": a save of blocks.
    out.put("modules", 1);
    for (std::size_t i = 0; i < impl.controllers.size(); ++i) {
        const auto* module = impl.controllers[i].get();
        if (!module) continue;
        const auto key = "k" + std::to_string(i) + "." + std::string(module->name());
        out.put(key, module->version());
        module->save(out, key + ".");
    }
}

void Train::restore_state(const StateReader& in, const bool place) {
    auto& impl = *impl_;
    // A state of another consist (its cars counted by their motion keys):
    // its ends, its cars' places and systems fit none of this train's.
    // In a network game the state the server kept may be older than a
    // coupling or a cut (sent every 30 s): put over a longer train, an
    // engine's ends alone would lay its head and tail two cars apart under
    // a whole rake. Left as it is.
    std::size_t saved = 0;
    while (in.has("c" + std::to_string(saved) + ".motion")) ++saved;
    if (saved != 0 && saved != cars_.size()) return;
    if (network_ && place) {
        const auto end = [&](const char* key, std::optional<TrackTraveller>& t) {
            std::uint32_t node{};
            double offset{};
            bool forward = true;
            if (in.get(key, node, offset, forward) && network_->node(node)) t = TrackTraveller(*network_, node, offset, forward);
        };
        end("head", impl.head);
        end("tail", impl.tail);
    }
    bool asleep = asleep_;
    if (place) in.get("travel", impl.moving_backward, impl.against, impl.stopped_at_end, asleep);
    in.get("condition", brake_condition_, brake_seed_);
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        auto& c = cars_[i];
        const std::string p = "c" + std::to_string(i) + ".";
        if (place) in.get(p + "motion", c.offset, c.velocity, c.travelled, c.rolled[0], c.rolled[1]);
        in.get(p + "air", c.pipe, c.auxiliary, c.cylinder, c.independent, c.control, c.charging_pipe, c.ep, c.ep_command, c.ep_fill,
               c.main_reservoir);
        // Its ЭВР's chamber as the realistic air left it (the DLLs are shown
        // it before the air steps again); saves before 2026-12-12 have only
        // the line's level.
        if (!in.get(p + "evr", c.ep_pressure)) c.ep_pressure = (std::max)((std::min)(c.ep, c.cylinder), 0.0f);
        const auto chocks = c.chocks;
        in.get(p + "hand", c.handbrake, c.pipe_ends, c.coupler_open, c.cables, c.valves, c.chocks);
        if (!place) c.chocks = chocks;
        in.get(p + "distributor", c.distributor.load, c.distributor.mountain, c.distributor.plug, c.valve_feed, c.distributor_channel,
               c.distributor_discharge);
        in.get(p + "flat", c.flat[0], c.flat[1], c.flat_phase[0][0], c.flat_phase[0][1], c.flat_phase[1][0], c.flat_phase[1][1],
               c.flat_seen[0], c.flat_seen[1]);
        in.get(p + "shoes", c.shoe_state[0].wet, c.shoe_state[0].heat, c.shoe_state[0].wear, c.shoe_state[0].burning,
               c.shoe_state[1].wet, c.shoe_state[1].heat, c.shoe_state[1].wear, c.shoe_state[1].burning, c.slid);
        in.get(p + "sand", c.sand_left, c.sand_travel);
        in.get(p + "fuel", c.fuel_left);
        in.get(p + "wear", c.wear.pipe_leak, c.wear.reservoir_leak, c.wear.cylinder_leak, c.wear.pace, c.wear.sensitivity, c.wear.rigging);
        in.get(p + "wear_auxiliary", c.wear.auxiliary_leak);
        if (!place) continue;
        in.get(p + "play", c.coupler_slack);
        c.acceleration = 0.0f;
        c.body[0] = c.body[1] = c.body[2] = 0.0f;
        c.body_rate[0] = c.body_rate[1] = c.body_rate[2] = 0.0f;
    }
    impl.air.restore(in);
    if (settings_.physical_air) {
        impl.physical.reset(cars_);
        impl.physical.restore(in);
    }
    // A block of another module (the car's system changed) or of a version
    // it does not read is left out: the module keeps its starting state.
    // Saves before blocks (v0.39, no "modules") kept a module's keys under
    // "k<car>.".
    const bool blocks = in.has("modules");
    for (std::size_t i = 0; i < impl.controllers.size(); ++i) {
        auto* module = impl.controllers[i].get();
        if (!module) continue;
        const auto car = "k" + std::to_string(i) + ".";
        const auto key = car + std::string(module->name());
        int version{};
        if (in.get(key, version)) {
            if (module->reads(version)) module->restore(in, key + ".");
        } else if (!blocks) {
            module->restore(in, car);
        }
    }
    asleep_ = asleep;
}

void Train::set_asleep(const bool asleep) noexcept {
    asleep_ = asleep;
    if (!asleep) return;
    for (auto& car : cars_) {
        car.velocity = 0.0f;
        car.acceleration = 0.0f;
    }
}

void Train::set_kinematic(const bool kinematic) noexcept {
    kinematic_ = kinematic;
    drive_acceleration_ = 0.0f;
    if (!kinematic || cars_.empty()) return;
    // One body: every car at the speed of the first.
    for (auto& car : cars_) car.velocity = cars_.front().velocity;
}

// RTS 0x424488 for a TRAFFIC train: speed += acceleration * dt, set to 0
// when it would change sign, given to the cars; then the cars move along
// as usual (positions, joints, junctions, the body springs).
void Train::step_kinematic() {
    const auto dt = static_cast<float>(train_step);
    const float before = cars_.front().velocity;
    float after = before + drive_acceleration_ * dt;
    if ((before > 0.0f && after < 0.0f) || (before < 0.0f && after > 0.0f)) after = 0.0f;
    if (std::abs(after) < 1e-5f) after = 0.0f;
    for (auto& car : cars_) {
        car.acceleration = (after - before) / dt;
        car.velocity = after;
        car.force = 0.0f;
        car.brake_force = 0.0f;
        car.coupler_force = 0.0f;
        car.draft = {};
        car.draft_behind = {};
        car.resistance = 0.0f;
        car.wheelslip = 0;
        car.slip_ratio = {};
        car.sanding = false;
        car.power = 0.0f;
        car.run(after * train_step);
    }
    const double moved = after * train_step;
    move_and_update(moved, moved);
    sway();
}

void Train::step() {
    if (!network_ || cars_.empty() || asleep_) return;
    if (kinematic_ && !derailed()) {
        step_kinematic();
        return;
    }
    const auto n = cars_.size();
    const auto dt = static_cast<float>(train_step);
    auto& impl = *impl_;
    const bool realistic_air = brake_model() == BrakeModel::realistic;
    // A push held over this step (set_push), gone unless sent again.
    const bool push_now = push_left_ > 0.0;
    push_left_ = (std::max)(push_left_ - train_step, 0.0);
    if (!push_now) push_front_ = push_rear_ = 0.0f;

    // 1. Locomotive controllers and their engine part (0x5031D8).
    for (std::size_t i = 0; i < n; ++i) {
        auto& car = cars_[i];
        car.force = 0.0f;
        car.ep = -1.0f;
        car.ep_command = EpCommand::target;
        auto& demands = impl.demands[i];
        demands = {};
        // The slip found last step (RTS: Engine::Wheelslip as the DLL left it).
        const auto slipped = std::exchange(car.wheelslip, 0u);
        car.slip_ratio = {};
        car.axles = 0;
        if (!car.definition->engine || !impl.controllers[i]) continue;
        const float direction = car.flipped ? -1.0f : 1.0f;
        // The 418 of the neighbouring sections of a locomotive (v0.60's
        // EngineInputs): our air model trips each car's own, not the sections'.
        const auto other_sections_418 = [](std::size_t) { return false; };
        // The rails' adhesion for the traction: their state (wet 0.75 of
        // dry under a driven wheel, traction_rail_factor; the brakes keep
        // 0.65), the treads dried by the shoes (adhesion.hpp); RTS's limit
        // as it is with rts.
        float rails_grip = 1.0f;
        if (settings_.rails != RailCondition::rts) {
            const float rails = traction_rail_factor(settings_.rails);
            // Dry: the 0.85 as it is (no water the shoes could dry off).
            rails_grip = settings_.rails == RailCondition::dry
                             ? rails
                             : 0.5f * (tread_factor(rails, car.shoe_state[0].wet) + tread_factor(rails, car.shoe_state[1].wet));
        }
        const EngineInputs inputs{
            .speed = car.velocity * direction,
            .train_pipe = car.pipe,
            .main_reservoir = car.main_reservoir,
            .cylinder = car.cylinder,
            .independent = car.independent,
            .valve_feed = car.valve_feed,
            .equalising_leak = realistic_air ? equalising_leak(brake_condition_) : 0.0f,
            .equalising = realistic_air && settings_.physical_air ? impl.physical.equalising(i) : -1.0f,
            .epk_seated = realistic_air && settings_.physical_air && impl.physical.epk_seated(i),
            .distributor_channel = car.distributor_channel,
            .distributor_discharge = car.distributor_discharge,
            .ep_chamber = realistic_air && (car.definition->brakes.system & 2) && is_evr305(distributor_kind(*car.definition))
                              ? car.ep_pressure
                              : -1.0f,
            .other_sections_418 = other_sections_418(i),
            .flipped = car.flipped,
            .definition = car.definition,
            .cargo_mass = car.cargo_mass,
            // The default controller keeps its force within RTS's limit;
            // with openRTS's (below) its axles may slip as any engine's.
            .adhesion = settings_.rails == RailCondition::rts ? rails_grip : 0.0f,
            .line_voltage = car.line_voltage,
            .line_frequency = car.line_frequency,
        };
        impl.controllers[i]->step(dt, inputs, demands);
        const auto& brakes = car.definition->brakes;
        // Independent brake follows its target.
        if (demands.release_independent_brake) {
            car.independent = (std::max)(car.independent - brakes.max_release_rate * dt, 0.0f);
        } else if (demands.independent_brake >= 0.0f) {
            if (demands.independent_brake < car.independent) {
                car.independent = (std::max)(car.independent - brakes.max_release_rate * dt, demands.independent_brake);
            } else {
                car.independent = (std::min)(car.independent + brakes.max_application_rate * dt, demands.independent_brake);
            }
        }
        car.main_reservoir = (std::max)(car.main_reservoir + demands.main_reservoir_rate * dt, 0.0f);
        // Worn brakes: the main reservoir leaks, and the independent brake's
        // valve keeps its leaking cylinder filled from it.
        if (car.wear.reservoir_leak > 0.0f || car.wear.cylinder_leak > 0.0f) {
            float lost = car.wear.reservoir_leak / 60.0f * (car.main_reservoir / 9.0f) * dt;
            if (car.independent > 0.0f && car.independent >= car.cylinder)
                lost += car.wear.cylinder_leak / 60.0f * (car.independent / 3.8f) * distributor_cylinder_volume /
                        detail::main_reservoir_volume(*car.definition->engine) * dt;
            car.main_reservoir = (std::max)(car.main_reservoir - lost, 0.0f);
        }
        // Traction with the adhesion limit (RTS: m * 10 * mu, Adheasion's
        // second value). RTS cuts a slipping force to a random 10..40 %;
        // here it is 25 % so runs are deterministic.
        float force = demands.force;
        float mu = car.definition->adhesion[1];
        // Sanding (RTS 0x424488): the sand runs out over MaxSandingTime; the
        // sanded rail lasts the engine's length of travel after it stops.
        // Adhesion x the .eng's sanding factor (Adheasion's third value).
        // A diesel burns its fuel as its DLL says (RTS 0x424488: FuelAmount
        // -= FuelConsuming * dt).
        if (car.fuel_left > 0.0f && demands.fuel_rate > 0.0f) car.fuel_left = (std::max)(car.fuel_left - demands.fuel_rate * dt, 0.0f);
        if (demands.sanding && car.sand_left != 0.0f) {
            if (car.sand_left > 0.0f) car.sand_left = (std::max)(car.sand_left - dt, 0.0f);
            car.sanding = true;
            car.sand_travel = 0.0f;
        } else {
            car.sanding = false;
            if (car.sand_travel >= 0.0f) {
                car.sand_travel += std::abs(car.velocity) * dt;
                if (car.sand_travel > car.definition->length) car.sand_travel = -1.0f;
            }
        }
        const bool sanded = car.sanding || car.sand_travel >= 0.0f;
        if (sanded && car.definition->adhesion[2] > 0.0f) mu *= car.definition->adhesion[2];
        mu *= rails_grip;
        if (settings_.axle_dynamics) {
            // The wheelsets pull at the creep their own turning allows.
            force = step_axles(car, force, mu, train_step);
        } else {
            // RTS 0x424488: slipping the last step, the adhesion x Adheasion's
            // first value (the ВЛ80Т's 0.6): the force must come down further
            // than it went over for the wheels to grip again.
            if (slipped != 0 && car.definition->adhesion[0] > 0.0f) mu *= car.definition->adhesion[0];
            const float limit = mass_of(car) * gravity * mu;
            const auto& engine = *car.definition->engine;
            if (settings_.rails != RailCondition::rts) {
                // openRTS's adhesion: every axle of its own, slipping alone.
                if (force != 0.0f) force = axle_traction(car, demands, force, rails_grip, sanded, slipped);
            } else if (mu > 0.0f && force != 0.0f && engine.num_engines > 0) {
                // Each motor against its axles' share of the weight: a slipping
                // one's axles spin and its force falls to a quarter (RTS: a
                // random 10..40 %; a quarter keeps runs the same). As RTS, a
                // locomotive with NumEngines but no EngineAxles, or whose DLL
                // leaves EngineForce at 0, never slips.
                const float axle_limit = limit / static_cast<float>((std::max)(engine.num_axles, 1u));
                const std::size_t motors = (std::min)(static_cast<std::size_t>(demands.engine_force_count), engine.engine_axles.size());
                for (std::size_t m = 0; m < motors; ++m) {
                    const auto& axles = engine.engine_axles[m];
                    if (axles.empty()) continue;
                    const float motor = demands.engine_forces[m];
                    const float per_axle = motor / static_cast<float>(axles.size());
                    if (std::abs(per_axle) <= axle_limit) continue;
                    for (const auto axle : axles) {
                        car.wheelslip |= 1u << axle;
                        if (axle < car.slip_ratio.size()) car.slip_ratio[axle] = per_axle / axle_limit;
                    }
                    force += (0.25f - 1.0f) * motor;
                }
            } else if (mu > 0.0f && std::abs(force) > limit) {
                // No motors to tell apart: the whole locomotive slips (Wheelslip
                // 15) and pulls nothing.
                car.wheelslip = 15;
                for (std::size_t a = 0; a < 4; ++a) car.slip_ratio[a] = force / limit;
                force = 0.0f;
            }
        }
        car.force = force * direction;
        car.power = demands.power >= 0.0f ? demands.power : std::abs(force * car.velocity);
        car.handbrake = demands.sets_handbrake ? std::clamp(0.01f * demands.handbrake, 0.0f, 1.0f)
                                               : (std::max)(car.handbrake, 0.01f * demands.handbrake);
    }

    // EPT: an engine's EPTvalue spreads to the neighbouring cars with EP
    // brakes, as far as the EP line runs (RTS: every other car gets -1).
    for (std::size_t i = 0; i < n; ++i) {
        const auto& demands = impl.demands[i];
        if (!(demands.systems & 2) || demands.ep_value < 0.0f || !(cars_[i].definition->brakes.system & 2)) continue;
        const auto feed = [&](CarState& car) {
            car.ep = demands.ep_value;
            car.ep_command = demands.ep_command;
        };
        feed(cars_[i]);
        // As far as the EP line runs: EP cars with the cables connected.
        const auto ep_joined = [&](const std::size_t k) {
            return !(cars_[k].pipe_ends & ep_cable_rear) && !(cars_[k + 1].pipe_ends & ep_cable_front);
        };
        for (std::size_t k = i + 1; k < n && (cars_[k].definition->brakes.system & 2) && ep_joined(k - 1); ++k) feed(cars_[k]);
        for (std::size_t k = i; k-- > 0 && (cars_[k].definition->brakes.system & 2) && ep_joined(k);) feed(cars_[k]);
    }
    // A multiple unit's car's own ЭПТ requests (EngineDemands::ep_hold_own)
    // on top of the line's command, on that car alone and only where the
    // line reaches it with a command (the realistic air's): RTS's BR_MODE 1
    // builds each car's EP pressure by its own requests and the cab's
    // devices' commands (until 2026-12-12 the driven car's requests went to
    // the whole line, and an ЭП2Д braking by its trailer cars braked its
    // motor cars too, their DLLs then dropping the electric brake; testers).
    for (std::size_t i = 0; i < n; ++i) {
        const auto& demands = impl.demands[i];
        auto& car = cars_[i];
        if (!demands.ep_hold_own && !demands.ep_apply_own) continue;
        if (car.ep < 0.0f || car.ep_command == EpCommand::target || !(car.definition->brakes.system & 2)) continue;
        if (demands.ep_apply_own) car.ep_command = EpCommand::apply;
        else if (car.ep_command == EpCommand::release) car.ep_command = EpCommand::hold;
    }

    // 2. Brake force from the cylinders (before this step's air update, as RTS).
    // Under the realistic air the shoes' friction changes with the speed and
    // the pressing force (brake_shoes.hpp): half the force on each bogie's
    // shoes, the hand brake on the same shoes, the whole no more than the
    // wheels' adhesion. RTS's force does not depend on the speed.
    for (auto& car : cars_) {
        const auto& brakes = car.definition->brakes;
        const float cylinder = (std::max)(car.cylinder, car.independent);
        // The realistic air: a 483 car's content force at its load mode's
        // full cylinder (distributor.hpp, brake_force_pressure).
        const float reference = brake_force_pressure(*car.definition);
        // The rigging takes up its slack and the piston its stroke before the
        // shoes reach the wheels: under the touch pressure the cylinder
        // presses nothing (distributor.hpp, brake_rigging_share).
        const float share = brake_rigging_share(cylinder, reference);
        {
            // Each bogie: half the force on its shoes, wet and warm as they
            // are, its wheels sliding when the shoes hold them harder than
            // the rail turns them (adhesion.hpp); the engine's sand helps.
            const float kmh = std::abs(car.velocity) * 3.6f;
            const bool sand = car.definition->engine && (car.sanding || car.sand_travel >= 0.0f);
            const float rails = (std::min)(rail_factor(settings_.rails) * (sand ? 1.25f : 1.0f), 1.15f);
            float force = 0.0f;
            for (std::size_t b = 0; b < 2; ++b) {
                const auto shoe = shoe_in_use(car, b, settings_);
                const float full = bogie_full_force(car, b, settings_);
                const auto pressed = [&](const float speed) {
                    return share * full * shoe_factor(shoe, speed, share) +
                           0.5f * car.handbrake * brakes.max_handbrake_force * car.wear.rigging * shoe_factor(shoe, speed, car.handbrake);
                };
                const BogieBrake bogie{.shoe = shoe,
                                       .share = share,
                                       .force = pressed(kmh),
                                       .standing_force = pressed(0.0f),
                                       .weight = 0.5f * mass_of(car) * gravity,
                                       .rails = rails,
                                       .wetness = rail_wetness(settings_.rails),
                                       .speed_kmh = kmh};
                force += step_bogie_brake(car.shoe_state[b], bogie, dt);
                if (car.shoe_state[b].sliding) grow_flat(car, b, std::abs(car.velocity) * dt, static_cast<std::size_t>(&car - cars_.data()));
            }
            if (car.sliding()) car.slid += std::abs(car.velocity) * dt;
            car.brake_force = force;
        }
        // Brake shoes under its bogies: a shoe holds with its friction over
        // the average load on the car's axle (F = f q0).
        const float chock = chock_friction * mass_of(car) * gravity / static_cast<float>(axle_load_count(*car.definition));
        if (car.chocks & chock_front) car.brake_force += chock;
        if (car.chocks & chock_rear) car.brake_force += chock;
    }
    for (std::size_t i = 0; i < n; ++i) cars_[i].brake_force += impl.demands[i].brake_force;
    // The realistic air slides by bogie (adhesion.hpp, shoe_state): a locked
    // wheel's flat grows with the slide above, not by a whole-car grip check.
    // Track retarders (retarders.hpp) at each car's centre: their beams
    // squeeze the wheels' sides, friction the car feels with its brakes;
    // after the wheels' grip above (a retarder does not stand the wheels
    // or wear flats on them).
    {
        const auto* retarders = network_ ? network_->retarders() : nullptr;
        if (retarders && retarders->active() && impl.tail) {
            TrackTraveller at = *impl.tail;
            const double first = length_of(cars_.back()) * 0.5;
            double moved = 0.0;
            for (std::size_t i = n; i-- > 0;) {
                const double want = first + cars_[i].offset;
                at.move(want - moved);
                moved = want;
                cars_[i].retarder_force = retarders->force_at(at.node(), at.offset());
                cars_[i].brake_force += cars_[i].retarder_force;
            }
        } else {
            for (auto& car : cars_) car.retarder_force = 0.0f;
        }
    }

    // 3. Air: the pneumatics of the realistic model.
    {
        detail::AirInputs air{};
        air.demands = &impl.demands;
        std::vector<bool> has(n);
        for (std::size_t i = 0; i < n; ++i) has[i] = impl.controllers[i] != nullptr;
        air.has_controller = &has;
        air.joined.resize(n > 0 ? n - 1 : 0);
        air.auto_mode = settings_.freight_auto_mode;
        air.equalising_leak = equalising_leak(brake_condition_);
        for (std::size_t i = 0; i + 1 < n; ++i) {
            air.joined[i] = !(cars_[i].pipe_ends & (pipe_hose_rear | pipe_cock_rear))
                && !(cars_[i + 1].pipe_ends & (pipe_hose_front | pipe_cock_front));
        }
        // The feed pipe (напорная магистраль) of twin-pipe stock joins the
        // engines' main reservoirs: a multiple unit's compressors on its
        // motor cars feed its cab's valve. Volume-weighted, along the cars
        // whose second pipe is coupled.
        for (std::size_t i = 0; i < n;) {
            std::size_t j = i;
            // Engines coupled to engines too (2026-11-28: an ЭД4М's .eng
            // says single pipe, its cab car's reservoir fed from nowhere
            // ran down to 3 atm and the pipe after it).
            const auto fed = [&](const std::size_t k) {
                return (cars_[k].definition->brakes.system & 4) || cars_[k].definition->engine.has_value();
            };
            while (j + 1 < n && fed(j) && fed(j + 1)
                   && !(cars_[j].pipe_ends & charging_hose_rear) && !(cars_[j + 1].pipe_ends & charging_hose_front)) {
                ++j;
            }
            if (j > i) {
                double air_held = 0.0, volume = 0.0;
                for (std::size_t k = i; k <= j; ++k) {
                    if (!cars_[k].definition->engine) continue;
                    const double v = detail::main_reservoir_volume(*cars_[k].definition->engine);
                    air_held += v * cars_[k].main_reservoir;
                    volume += v;
                }
                if (volume > 0.0) {
                    for (std::size_t k = i; k <= j; ++k)
                        if (cars_[k].definition->engine) cars_[k].main_reservoir = static_cast<float>(air_held / volume);
                }
            }
            i = j + 1;
        }
        for (auto& car : cars_) car.distributor_discharge = false; // this air step's
        // An engine's 254 held off its distributor (release_hold): the
        // distributor sees its own side as it left it, filled (it takes no
        // more of its ЗР for a cylinder held lower), the cylinder stays.
        std::vector<float> held(n, -1.0f);
        for (std::size_t i = 0; i < n; ++i) {
            auto& car = cars_[i];
            if (car.release_hold < 0.0f) continue;
            held[i] = car.release_hold;
            car.cylinder = (std::max)(car.cylinder, car.distributor_channel);
        }
        // The valves a hand opened vent the pipe and the cylinder before the
        // air is solved, so the distributors see the fall of the pipe.
        for (auto& car : cars_) {
            if (car.valves & valve_emergency) car.pipe = (std::max)(car.pipe - 18.0f * dt, 0.0f);
            if (car.valves & valve_release) car.cylinder = (std::max)(car.cylinder - 0.5f * dt, 0.0f);
        }
        if (settings_.physical_air) impl.physical.step(cars_, air, dt);
        else impl.air.step(cars_, air, dt);
        // Each section's 418 (CarState::sensor418; the ДТЦ at the 0.5 atm
        // of cab_brakes.cpp's sensor418_dtc).
        for (auto& car : cars_) {
            if (!car.definition->engine || !sensor418_fitted(*car.definition)) {
                car.sensor418 = false;
                continue;
            }
            if (car.distributor_channel >= 0.5f) car.sensor418 = false;
            else if (car.distributor_discharge) car.sensor418 = true;
        }
        // The working cab's 418 unpowered (the key reverser at "0", the
        // control circuits off): the sections' 418s are fed through it and
        // drop with it, so the lamp ТМ stays out once powered again until a
        // new break trips one (testers 2026-12-07: on two-section engines
        // the lamp went out at "0" and lit again in the working position,
        // from the other section's 418 since v0.59.1).
        const auto is_engine = [&](const std::size_t k) { return cars_[k].definition && cars_[k].definition->engine.has_value(); };
        for (std::size_t i = 0; i < n; ++i) {
            if (!impl.controllers[i] || !impl.demands[i].sensor418_off || impl.demands[i].equalising < 0.0f) continue;
            cars_[i].sensor418 = false;
            for (std::size_t k = i; k > 0 && is_engine(k - 1); --k) cars_[k - 1].sensor418 = false;
            for (std::size_t k = i + 1; k < n && is_engine(k); ++k) cars_[k].sensor418 = false;
        }
        // An engine releasing its own train brake (EngineFlags 1: the 254 in
        // I) vents its cylinder, as in the RTS model.
        for (std::size_t i = 0; i < n; ++i) {
            auto& car = cars_[i];
            const bool releasing = car.definition->engine && impl.controllers[i] && impl.demands[i].release_train_brake;
            if (releasing) {
                const float from = held[i] >= 0.0f ? held[i] : car.cylinder;
                car.cylinder = (std::max)(from - car.definition->brakes.max_release_rate * dt, 0.0f);
                car.release_hold = car.cylinder;
            } else if (held[i] >= 0.0f) {
                // The distributor let its air out, or it starts an
                // application anew, so it released in between (its side
                // empties here at a cylinder's pace and may still stand
                // above 0.05 then): the 254 follows it again, and the new
                // application brakes the engine from where it was held.
                // Until 2026-12-17 only the former: a 483 that released
                // and applied again within those seconds (a new step soon
                // after II, its head's pipe falling back after a short I)
                // kept the engine let off for good, and no step braked it
                // again (testers, a ВЛ80с after the 254's I).
                if (car.distributor_channel < 0.05f || car.distributor_discharge) {
                    car.release_hold = -1.0f;
                    car.cylinder = (std::min)(car.cylinder, held[i]);
                } else {
                    car.cylinder = held[i];
                }
            }
        }
    }


    // 4. Resistance, grade, curve.
    for (auto& car : cars_) {
        const auto& wagon = *car.definition;
        const float speed = std::abs(car.velocity);
        car.resistance = settings_.resistance == ResistanceModel::ptr
                             ? ptr_resistance(wagon, speed, mass_of(car))
                             : rolling_resistance(wagon, speed);
        if (wagon.engine && wagon.engine->max_velocity > 0.0f && speed > wagon.engine->max_velocity) {
            const float limit = wagon.engine->max_velocity;
            if (limit * 1.2f >= speed) {
                car.resistance *= (speed - limit) * 9.0f / (limit * 0.2f) + 1.0f;
            } else {
                car.resistance *= static_cast<float>(std::pow(speed - limit * 1.2f, 2.0) * 0.2 + 10.0);
            }
        }
        car.grade = car.pitch == 0.0f ? 0.0f : static_cast<float>(std::sin(car.pitch)) * -mass_of(car) * gravity;
        if (car.radius != 0.0f) {
            car.resistance += 7.0f / car.radius * mass_of(car);
        }
        if (settings_.derailment) update_derailment(static_cast<std::size_t>(&car - cars_.data()));
    }

    // 5. Active and dissipative forces; the dissipative force first eats the
    // active force (0x424488).
    std::vector<double> dissipative(n), active(n), velocity(n), gaps(n), scratch(n), moved(n);
    bool moving = false;
    for (std::size_t i = 0; i < n; ++i) {
        auto& car = cars_[i];
        float force = car.force - car.grade;
        // Another computer's train pushing at an end (set_push): towards the
        // train front from its rear, back from its front.
        if (push_now) {
            if (i == 0) force -= push_front_;
            if (i + 1 == n) force += push_rear_;
        }
        float friction = car.brake_force + car.resistance;
        if (car.derail == DerailKind::tipping) {
            friction += static_cast<float>(mass_of(car) * derail_gravity * 0.35 * std::sin(std::abs(car.tilt)));
        } else if (car.derail == DerailKind::sliding) {
            friction += mass_of(car) * 5.0f; // RTS: the slid body's friction, mass * 5
        }
        const float magnitude = std::abs(force);
        if (magnitude <= friction) {
            friction -= magnitude;
            force = 0.0f;
        } else {
            force -= car.velocity <= 0.0f ? -friction : friction;
            friction = 0.0f;
        }
        car.acceleration = 0.0f;
        dissipative[i] = friction;
        active[i] = force;
        if (std::abs(car.velocity) < atm_epsilon) car.velocity = 0.0f;
        if (i + 1 < n) {
            gaps[i] = joint_gap(car, cars_[i + 1], 0.0, 0.0);
            if (std::abs(gaps[i]) < 1e-6) gaps[i] = 0.0;
        }
        if (active[i] != 0.0 || gaps[i] != 0.0 || car.velocity != 0.0f) moving = true;
    }
    if (!moving) {
        move_and_update(0.0, 0.0);
        derailment();
        // openRTS's bodies still swing a moment after a stop, then rest on
        // the track (RTS's own model as before: it stays as it was).
        if (settings_.body_motion == BodyMotionModel::openrts) sway();
        return;
    }

    // 6. Coupler solver (0x505414): springs, integration, static friction,
    // velocity equalisation; `coupler_substeps` passes per step. openRTS's
    // couplers: the draft gears' own solver (draft_gears below).
    const bool gears = settings_.coupler_model == CouplerModel::openrts && draft_gears_everywhere();
    if (gears) {
        draft_gears(velocity, moved, active, dissipative);
    } else {
    const auto substeps = settings_.coupler_substeps;
    const double h = train_step / substeps;
    const std::vector<double> dissipative_frame = dissipative;
    const std::vector<double> active_frame = active;
    for (std::size_t i = 0; i < n; ++i) {
        velocity[i] = cars_[i].velocity;
        cars_[i].coupler_force = 0.0f;
    }
    for (std::uint32_t pass = 0; pass < substeps; ++pass) {
        for (std::size_t j = 0; j < n; ++j) {
            dissipative[j] = dissipative_frame[j];
            active[j] = active_frame[j];
        }
        for (std::size_t j = 0; j + 1 < n; ++j) {
            const auto& ahead = cars_[j];
            const auto& behind = cars_[j + 1];
            const double gap = joint_gap(ahead, behind, moved[j], moved[j + 1]);
            gaps[j] = gap;
            const auto& a = coupling_behind(ahead);
            const auto& b = coupling_ahead(behind);
            double force = 0.0;
            force = gap < 0.0 ? (a.stiffness_compression + b.stiffness_compression) * gap
                              : (a.stiffness_tension + b.stiffness_tension) * gap;
            active[j] -= force * 0.5;
            active[j + 1] += force * 0.5;
            if (pass == 0) cars_[j].coupler_force = static_cast<float>(force);
        }
        for (std::size_t k = 0; k < n; ++k) {
            const double mass = mass_of(cars_[k]);
            velocity[k] += active[k] / mass * h;
            const double slowdown = dissipative[k] / mass * h;
            if (std::abs(velocity[k]) - slowdown > 0.0) {
                velocity[k] += velocity[k] <= 0.0 ? slowdown : -slowdown;
                dissipative[k] = 0.0;
            } else {
                dissipative[k] -= std::abs(velocity[k]) / h * mass;
                velocity[k] = 0.0;
            }
            active[k] = 0.0;
        }
        for (std::size_t m = 0; m + 1 < n; ++m) {
            if (velocity[m] != velocity[m + 1]) equalise(cars_, m, m + 1, velocity, scratch, dissipative, moved, h);
        }
        for (std::size_t k = 0; k < n; ++k) moved[k] += velocity[k] * h;
    }
    } // RTS's solver
    // Average velocity over the step; acceleration from it. The cars move by
    // the average. RTS's solver (one pass) ends the step at it; the draft
    // gears' sub-steps end it at their last velocity, which goes on as the
    // car's: carrying the average on lost half of each step's change, so a
    // train on these couplers gathered speed and stopped at half the rate
    // (testers 2026-12-12, the coupler runs: RTS's couplers a = F / m, ours
    // half that).
    std::vector<float> after(gears ? n : 0);
    for (std::size_t i = 0; i < n; ++i) {
        auto& car = cars_[i];
        const double average = moved[i] / train_step;
        const double end = gears ? velocity[i] : average;
        car.acceleration = static_cast<float>((end - car.velocity) / train_step);
        car.velocity = static_cast<float>(average);
        if (std::abs(car.velocity) < 0.002f * dt) car.velocity = 0.0f;
        if (std::abs(car.acceleration) < 0.002f) car.acceleration = 0.0f;
        if (gears) after[i] = std::abs(end) < 0.002f * dt ? 0.0f : static_cast<float>(end);
    }
    // Offsets advance, rebased so the last car stays at 0; nearly closed
    // joints snap to exactly 0.
    const double last_moved = cars_.back().velocity * train_step;
    for (std::size_t i = n; i-- > 0;) {
        auto& car = cars_[i];
        car.offset += car.velocity * train_step - last_moved;
        car.run(car.velocity * train_step);
        if (i + 1 < n) {
            const double gap = joint_gap(car, cars_[i + 1], 0.0, 0.0);
            if (std::abs(gap) < 0.001 * train_step) {
                for (std::size_t k = 0; k <= i; ++k) cars_[k].offset -= gap;
            }
        }
    }
    const double front_moved = cars_.front().velocity * train_step;
    for (std::size_t i = 0; i < after.size(); ++i) cars_[i].velocity = after[i];
    // Coupler break: the first sub-step force against the weaker end. Not
    // between derailed cars: their forces come from the stand-in for RTS's
    // derailed solver, not from RTS's coupler model (PROBABLE: a derailed
    // VL80 stayed one train in the live capture of 2026-11-05; ours cut an
    // ED9M in three on a curve).
    if (settings_.coupler_break) {
        for (std::size_t i = 0; i + 1 < n; ++i) {
            if (cars_[i].derailed || cars_[i + 1].derailed) continue;
            const auto& a = coupling_behind(cars_[i]);
            const auto& b = coupling_ahead(cars_[i + 1]);
            const float force = cars_[i].coupler_force;
            const float tension = (std::min)(a.break_tension, b.break_tension);
            float limit = (std::min)(a.break_compression, b.break_compression);
            if (a.rigid || b.rigid || (force > 0.0f) == (cars_[i + 1].velocity >= 0.0f)) limit = tension;
            if (std::abs(force) > limit) {
                impl.events.push_back({.kind = TrainEventKind::coupler_break, .car = static_cast<std::uint32_t>(i)});
            }
        }
    }
    // openRTS's couplers: each joint's swing (coupler_swing_limit; testers
    // 2026-12-13: a compression then a tension within 30 s, each at least
    // 0.05 MN, their sum), the break at the condition's limit; the jerks.
    if (gears) {
        swing_clock_ += train_step;
        size_swings();
        const float swing_limit = coupler_swing_limit(brake_condition_);
        const bool settling = swing_clock_ < swing_settled_at_ - 1e-9;
        for (std::size_t i = 0; i + 1 < n && i < swings_.size(); ++i) {
            auto& s = swings_[i];
            const float f = cars_[i].coupler_force;
            if (settling) {
                s.lows.clear();
                continue;
            }
            if (f <= -coupler_swing_least) {
                while (!s.lows.empty() && s.lows.back().second >= f) s.lows.pop_back();
                s.lows.emplace_back(swing_clock_, f);
            }
            while (!s.lows.empty() && s.lows.front().first < swing_clock_ - coupler_swing_window - 1e-9) s.lows.pop_front();
            if (f >= coupler_swing_least && !s.lows.empty()) {
                s.swing = f - s.lows.front().second;
                s.swing_at = swing_clock_;
                if (s.swing > largest_swing_.swing) largest_swing_ = {.swing = s.swing, .joint = static_cast<std::uint32_t>(i), .at = swing_clock_};
                if (settings_.coupler_break && swing_limit > 0.0f && s.swing >= swing_limit && !cars_[i].derailed && !cars_[i + 1].derailed)
                    impl.events.push_back({.kind = TrainEventKind::coupler_break, .car = static_cast<std::uint32_t>(i), .amount = s.swing * 1e-6f});
            }
            if (s.jerk >= coupler_jerk_least)
                impl.events.push_back({.kind = TrainEventKind::coupler_jerk, .car = static_cast<std::uint32_t>(i), .amount = s.jerk});
        }
    }
    move_and_update(front_moved, last_moved);
    sway();
    derailment();
}

void Train::start_tipping(const std::size_t index, const CarState* neighbour) {
    auto& car = cars_[index];
    if (car.derailed) return;
    car.derailed = true;
    car.derail = DerailKind::tipping;
    car.tilt = 0.0f;
    car.tilt_target = 0.0f;
    if (neighbour) {
        car.roll_side = neighbour->roll_side;
        car.tilt_rate = neighbour->tilt_rate * 0.8f;
    } else {
        car.tilt_rate = 0.0f;
    }
    impl_->events.push_back({.kind = TrainEventKind::derailment, .car = static_cast<std::uint32_t>(index)});
}

void Train::update_derailment(const std::size_t index) {
    auto& car = cars_[index];
    const auto& wagon = *car.definition;
    if (car.derail == DerailKind::sliding) return;
    const double mass = mass_of(car);
    const double gauge = track_gauge;
    const double height = wagon.derail_rail_height > 0.0f
                              ? static_cast<double>(wagon.derail_rail_height)
                              : (std::max)(1.0, static_cast<double>(wagon.height) * 0.5);
    const double speed = car.velocity;
    const double gain = curve_load_gain(car.curvature, speed);
    WheelLoads loads = wheel_loads(mass, gauge, height, 0.0, car.curvature, car.cant, speed);
    apply_curve_load(loads, gain, gauge, height, 0.0);

    if (car.derail != DerailKind::none) {
        if (car.roll_side == 0) {
            if (loads.left <= 0.0) car.roll_side = 1;
            else if (loads.right <= 0.0) car.roll_side = -1;
        }
        if (car.roll_side == 0) return;
        const double side = static_cast<double>(car.roll_side);
        double angle = std::abs(static_cast<double>(car.tilt));
        const bool had_tilt = angle > 1e-6;
        double rate = -side * static_cast<double>(car.tilt_rate);
        const double inertia = (std::max)(
            mass * 0.1,
            mass * (static_cast<double>(wagon.width) * static_cast<double>(wagon.width) + height * height) / 12.0);
        step_roll(mass, gauge, height, 0.0, inertia, loads, car.roll_side, train_step, angle, rate);
        car.tilt = static_cast<float>(-side * angle);
        car.tilt_rate = static_cast<float>(-side * rate);
        car.tilt_target = car.tilt;
        if (angle <= 0.0) {
            // A car that had rolled and came back upright is on the rails
            // again; one just departed (its tilt still 0: the wheel load
            // alone put it off) stays off, or every step departed it anew
            // and told it again (the log and the network filled with it).
            if (had_tilt) {
                car.derailed = false;
                car.derail = DerailKind::none;
                car.tilt = car.tilt_rate = car.tilt_target = 0.0f;
                car.roll_side = 0;
            } else {
                car.tilt = car.tilt_rate = car.tilt_target = 0.0f;
            }
        }
        return;
    }

    const auto depart = [&] {
        car.derailed = true;
        car.derail = DerailKind::tipping;
        impl_->events.push_back({.kind = TrainEventKind::derailment, .car = static_cast<std::uint32_t>(index)});
    };
    if (std::abs(loads.lateral) > static_cast<double>(wagon.derail_rail_force)) {
        depart();
        return;
    }
    std::uint8_t axles = wagon.wheels > 0 ? static_cast<std::uint8_t>(wagon.wheels / 2) : 4;
    if (axles == 0) axles = 4;
    axles = std::clamp<std::uint8_t>(axles, 1, 8);
    car.climb_count = axles;
    const double share = mass / static_cast<double>(axles);
    const double base = (std::max)(0.5, static_cast<double>(car.bogie_ahead + car.bogie_behind));
    const double approach = std::abs(speed) * std::sin((std::min)(0.1, std::abs(car.curvature) * base));
    const double flange_force = std::abs(loads.lateral) * (std::max)(1.0, static_cast<double>(axles) * 0.5);
    bool departed = false;
    for (std::uint8_t k = 0; k < axles && !departed; ++k) {
        auto& axle = car.climb[k];
        const int side = loads.lateral > 0.0 ? 1 : (loads.lateral < 0.0 ? -1 : 0);
        if (side != axle.side) {
            axle = AxleRoll{};
            axle.side = side;
        }
        if (side == 0) continue;
        WheelLoads axle_loads = wheel_loads(share, gauge, height, 0.0, car.curvature, car.cant, speed);
        apply_curve_load(axle_loads, gain, gauge, height, 0.0);
        const double vertical = side > 0 ? axle_loads.right : axle_loads.left;
        const double inertia = (std::max)(
            share * 0.1,
            share * (static_cast<double>(wagon.width) * static_cast<double>(wagon.width) + height * height) / 12.0);
        step_roll(share, gauge, height, 0.0, inertia, axle_loads, side, train_step, axle.lift_angle, axle.lift_speed);
        if (gauge * std::sin(axle.lift_angle) >= derail_flange_length) {
            axle.travel += approach * train_step;
        } else {
            axle.travel = 0.0;
        }
        if (axle.travel >= derail_flange_length / std::tan(derail_flange_angle)) {
            departed = true;
        } else if (step_flange(flange_force, vertical, share * 0.5, derail_flange_angle, derail_flange_friction,
                               derail_flange_length, approach, train_step, axle.climb_height, axle.climb_speed)) {
            departed = true;
        }
    }
    if (!departed) return;
    double angle = 0.0;
    double rate = 0.0;
    combine_axle_roll(std::span<const AxleRoll>(car.climb.data(), static_cast<std::size_t>(axles)), angle, rate);
    double lift = 0.0;
    for (std::uint8_t k = 0; k < axles; ++k) lift = (std::max)(lift, car.climb[k].lift_angle);
    const int side = loads.lateral >= 0.0 ? 1 : -1;
    car.roll_side = static_cast<std::int8_t>(side);
    car.tilt = static_cast<float>(-side * lift);
    car.tilt_rate = static_cast<float>(-side * std::abs(rate));
    car.tilt_target = car.tilt;
    depart();
}

// Per step after the move (RTS 0x581BC4 and 0x581694):
// - past 0.8 rad it has fallen: its hoses are torn off (both ends, and the
//   neighbours' ends facing it), so the pipe vents and the train brakes;
// - it pulls its neighbours with 0.637 * |roll| * m: above a neighbour's
//   DerailBufferForce the neighbour overturns too; past 0.9 rad the coupler
//   between them is damaged (flags 16 / 32), the train stays one;
// - a sliding car slides on along its heading, slowing by its friction.
void Train::derailment() {
    const auto dt = static_cast<float>(train_step);
    const auto n = cars_.size();
    for (std::size_t i = 0; i < n; ++i) {
        auto& car = cars_[i];
        if (car.derail == DerailKind::sliding && car.yaw != car.yaw_target) {
            const float rate = (std::max)(0.3f, std::abs(car.slide_speed) * 0.2f) * dt;
            const float diff = car.yaw_target - car.yaw;
            car.yaw = std::abs(diff) <= rate ? car.yaw_target : car.yaw + std::copysign(rate, diff);
        }
        if (car.derail == DerailKind::sliding && car.slide_speed != 0.0f) {
            car.slide += car.slide_speed * dt;
            const float slowed = std::abs(car.slide_speed) - 5.0f * dt;
            car.slide_speed = slowed > 0.0f ? std::copysign(slowed, car.slide_speed) : 0.0f;
        }
        if (car.derail != DerailKind::none && !car.fallen && std::abs(car.tilt) > 0.8f) {
            car.fallen = true;
            car.pipe_ends |= pipe_hose_front | pipe_hose_rear;
            car.pipe_ends &= static_cast<std::uint8_t>(~(pipe_cock_front | pipe_cock_rear));
            if (i > 0) cars_[i - 1].pipe_ends |= pipe_hose_rear;
            if (i + 1 < n) cars_[i + 1].pipe_ends |= pipe_hose_front;
        }
    }
    if (!settings_.derailment) return;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& car = cars_[i];
        if (car.derail != DerailKind::tipping) continue;
        const float pull = 0.637f * std::abs(car.tilt) * mass_of(car);
        for (const std::size_t k : {i - 1, i + 1}) {
            if (k >= n || cars_[k].derailed) continue;
            if (pull > cars_[k].definition->derail_buffer_force) {
                start_tipping(k, &cars_[i]);
            } else if (std::abs(car.tilt) > 0.9f) {
                // RTS 0x581694: the coupler is damaged, not uncoupled.
                cars_[(std::min)(i, k)].coupler_open |= coupler_broken_rear;
                cars_[(std::max)(i, k)].coupler_open |= coupler_broken_front;
            }
        }
    }
}

// The body on its springs, per axis a mass on a spring and a damper
// (RTS 0x4F5B34, one 0.05 s sub-step as RTS takes per 0.05 s):
// - lateral: the centrifugal force FrameOscCorrection[0] * m * v^2 / R and
//   the hunting sway sin(phase) * v * 0.008 * mass * [0], the phase moving by
//   v * 0.3 * m * dt * [1] / damping;
// - vertical: a knock at node ends (0.001) or rail joints (0.0005), times
//   the impact, |v| / 10.5 and m / dt^2, times [2]; RTS also adds a knock
//   from the grade change under the bogies, not taken here;
// - longitudinal: -acceleration * m.
// Stiffness FrameSpringStiffness (RTS adds 45 * a car field, likely the
// load: UNKNOWN, not taken), damping FrameSpringDamping. RTS feeds the
// result only to the cab camera of the driven engine; openRTS also shows it
// on the car bodies.
void Train::set_body_motion(const BodyMotionModel model) noexcept {
    if (settings_.body_motion == model) return;
    settings_.body_motion = model;
    for (auto& car : cars_) {
        for (int axis = 0; axis < 3; ++axis) {
            car.body[axis] = 0.0f;
            car.body_rate[axis] = 0.0f;
            car.body_turn[axis] = 0.0f;
        }
        const auto seed = car.motion.seed;
        car.motion = {};
        car.motion.seed = seed;
    }
}

namespace {

// A seed for a car's own springs (body_modes): each car its own, from its
// identity in its world (CarState::id); a car with none (a test run's) from
// its train and its place in it. Never from the order the world's cars
// first swung in (until step 4 a counter of the process: with the trains
// stepping on several threads a car's springs would have depended on which
// thread came first).
[[nodiscard]] std::uint64_t body_seed(const std::uint64_t train, const CarId car, const std::size_t index) {
    constexpr std::uint64_t salt = 0x626F6479ull; // "body"
    const std::uint64_t who = car.valid() ? car.value : (std::uint64_t{1} << 63) | (train << 20) | (index & 0xFFFFFu);
    return island_random(salt, 0, who) | 1u;
}

} // namespace

void Train::sway_moved(const float acceleration) {
    for (auto& car : cars_)
        if (!car.derailed) car.acceleration = acceleration;
    sway();
}

void Train::draft_gears(std::vector<double>& velocity, std::vector<double>& moved, const std::vector<double>& active_frame,
                        const std::vector<double>& dissipative_frame) {
    const std::size_t n = cars_.size();
    // 2.5 ms: the stuck wedges' and the closed gear's stiffness against the
    // lightest cars (semi-implicit, stable to about 4 ms there).
    constexpr std::uint32_t substeps = 20;
    const double h = train_step / substeps;
    std::vector<double> active(n), dissipative(n), peak(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        velocity[i] = cars_[i].velocity;
        cars_[i].coupler_force = 0.0f;
    }
    size_swings();
    for (auto& s : swings_) s.jerk = 0.0f;
    for (std::uint32_t pass = 0; pass < substeps; ++pass) {
        for (std::size_t j = 0; j < n; ++j) {
            active[j] = active_frame[j];
            dissipative[j] = dissipative_frame[j];
        }
        for (std::size_t j = 0; j + 1 < n; ++j) {
            const auto& ahead = cars_[j];
            const auto& behind = cars_[j + 1];
            const auto* profile = gear_profile(ahead);
            const auto* other = gear_profile(behind);
            if (!profile || !other) continue;
            // Above 0 the joint opens (tension). The contour's free play
            // first; then both gears, in series, take half the travel each
            // at one force, compressed whichever way.
            const double gap = joint_gap(ahead, behind, moved[j], moved[j + 1]);
            const double travel = (std::max)(0.0, std::abs(gap) - cars_[j].coupler_slack * 0.5);
            const double opening = velocity[j] - velocity[j + 1];
            // Pulled out to its end (the play taken up in tension): a jerk,
            // how fast it opened then (testers 2026-12-11: each coupler is
            // heard as a train is stretched); armed again 3 mm back in its
            // play, so a joint resting at its end is not heard each step.
            if (auto& s = swings_[j]; gap >= 0.0 && travel > 0.0) {
                if (!s.taut && opening > s.jerk) s.jerk = static_cast<float>(opening);
                s.taut = true;
            } else if (gap < cars_[j].coupler_slack * 0.5 - 0.003) {
                s.taut = false;
            }
            const double rate = travel > 0.0 ? (gap >= 0.0 ? opening : -opening) : 0.0;
            // The stuck wedges a little damped (about 0.2 of critical for the
            // pair), so a train standing stretched does not ring.
            const double a = mass_of(ahead);
            const double b = mass_of(behind);
            const double reduced = a * b / (a + b);
            const double damping = 0.8 * std::sqrt(car_frame_stiffness * reduced * 0.5);
            // Both gears alike: each half the travel at one force, one
            // state. Two different: in series, each its own state.
            const double force = profile == other
                ? draft_gear_force(*profile, cars_[j].draft, travel * 0.5, rate * 0.5, damping, car_frame_stiffness)
                : draft_gears_in_series(*profile, cars_[j].draft, *other, cars_[j].draft_behind, travel, rate, damping,
                                        car_frame_stiffness);
            const double pull = gap >= 0.0 ? force : -force; // tension positive
            active[j] -= pull;
            active[j + 1] += pull;
            if (std::abs(pull) > std::abs(peak[j])) peak[j] = pull;
        }
        // As RTS's solver: the forces, then the static friction left.
        for (std::size_t k = 0; k < n; ++k) {
            const double mass = mass_of(cars_[k]);
            velocity[k] += active[k] / mass * h;
            const double slowdown = dissipative[k] / mass * h;
            if (std::abs(velocity[k]) - slowdown > 0.0) {
                velocity[k] += velocity[k] <= 0.0 ? slowdown : -slowdown;
            } else {
                velocity[k] = 0.0;
            }
        }
        for (std::size_t k = 0; k < n; ++k) moved[k] += velocity[k] * h;
    }
    for (std::size_t j = 0; j < n; ++j) cars_[j].coupler_force = static_cast<float>(peak[j]);
}

void Train::sway() {
    const auto dt = static_cast<float>(train_step);
    if (settings_.body_motion == BodyMotionModel::openrts) {
        for (auto& car : cars_) {
            auto& motion = car.motion;
            if (car.derailed) {
                motion = BodyMotion{.seed = motion.seed};
                for (int axis = 0; axis < 3; ++axis) car.body[axis] = car.body_rate[axis] = car.body_turn[axis] = 0.0f;
                continue;
            }
            const bool kicked = motion.input.kick_vertical[0] != 0.0f || motion.input.kick_vertical[1] != 0.0f ||
                                motion.input.kick_lateral[0] != 0.0f || motion.input.kick_lateral[1] != 0.0f ||
                                motion.input.throw_lateral[0] != 0.0f || motion.input.throw_lateral[1] != 0.0f ||
                                motion.push_length[0] > 0.0f || motion.push_length[1] > 0.0f ||
                                motion.input.knock[0] != 0.0f || motion.input.knock[1] != 0.0f ||
                                motion.jolt[0] != 0.0f || motion.jolt[1] != 0.0f || motion.knocked[0] != 0.0f ||
                                motion.knocked[1] != 0.0f;
            if (car.velocity == 0.0f && !kicked) {
                // Standing, once its swing has died away (about 0.1 mm
                // left): at rest on the track as it lies under the bogies,
                // where it sets off from.
                float swinging = 0.0f;
                for (int axis = 0; axis < 3; ++axis)
                    swinging = (std::max)({swinging, std::abs(motion.shift_rate[axis]), std::abs(motion.turn_rate[axis])});
                // And near its rest pose: at a swing's far end the rates are 0
                // too, and settling there snapped the body (and the cab camera
                // on it) back to rest at once after a stop (testers
                // 2026-11-18: the nod died away, the head's place jumped).
                BodyMotion settled = motion;
                settle_body(settled);
                float away = 0.0f;
                for (int axis = 0; axis < 3; ++axis)
                    away = (std::max)({away, std::abs(motion.pose_shift[axis] - settled.pose_shift[axis]),
                                       std::abs(motion.pose_turn[axis] - settled.pose_turn[axis])});
                if (swinging < 1e-3f && away < 2e-4f) {
                    settle_body(motion);
                    for (int axis = 0; axis < 3; ++axis) {
                        car.body[axis] = motion.pose_shift[axis];
                        car.body_rate[axis] = 0.0f;
                        car.body_turn[axis] = motion.pose_turn[axis];
                    }
                    cap_lean(car);
                    continue;
                }
            }
            if (motion.seed == 0) motion.seed = body_seed(id_, car.id, static_cast<std::size_t>(&car - cars_.data()));
            const auto modes = body_modes(*car.definition, mass_of(car), motion.seed);
            motion.input.speed = std::abs(car.velocity);
            motion.input.lateral_acceleration =
                car.velocity * car.velocity * car.curvature * std::cos(car.cant) - 9.81f * std::sin(car.cant);
            motion.input.acceleration = car.acceleration;
            const float ahead = car.bogie_ahead > 0.0f ? car.bogie_ahead : car.definition->length * 0.35f;
            const float behind = car.bogie_behind > 0.0f ? car.bogie_behind : car.definition->length * 0.35f;
            motion.input.base = ahead + behind;
            step_body(motion, modes, dt);
            for (int axis = 0; axis < 3; ++axis) {
                car.body[axis] = motion.pose_shift[axis];
                car.body_rate[axis] = motion.shift_rate[axis];
                car.body_turn[axis] = motion.pose_turn[axis];
            }
            cap_lean(car);
        }
        return;
    }
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        auto& car = cars_[i];
        const auto& wagon = *car.definition;
        const bool resting = car.velocity == 0.0f && car.body[0] == 0.0f && car.body[1] == 0.0f && car.body[2] == 0.0f
            && car.body_rate[0] == 0.0f && car.body_rate[1] == 0.0f && car.body_rate[2] == 0.0f;
        if (resting) continue;
        const float m = mass_of(car);
        const auto stiffness = static_cast<float>(wagon.frame_spring_stiffness > 0.0 ? wagon.frame_spring_stiffness : m * 30.0);
        const auto damping = static_cast<float>(wagon.frame_spring_damping > 0.0 ? wagon.frame_spring_damping : m * 1.25);
        const float v = car.velocity;
        const auto* q = wagon.frame_osc_correction;
        // Lateral: outwards of the curve, the body moves against the turn.
        const float centrifugal =
            -q[0] * m * (v * v * car.curvature * std::cos(car.cant) - 9.81f * std::sin(car.cant));
        const float hunting = std::sin(car.hunting_phase) * (v * 0.008f * (std::max)(wagon.mass, 1.0f) * q[0]);
        car.hunting_phase += v * 0.3f * m * dt * q[1] / damping;
        if (car.hunting_phase > 3.14159265f) car.hunting_phase -= 6.28318531f;
        if (car.hunting_phase < -3.14159265f) car.hunting_phase += 6.28318531f;
        const auto& impact = impl_->impacts[i];
        float knock = 0.0f;
        const float speed_share = std::abs(v) * (1.0f / 10.5f);
        if (impact[0] != 0.0f) {
            knock = -0.001f * impact[0] * speed_share * m / (dt * dt);
        } else if (impact[1] != 0.0f) {
            knock = -0.0005f * impact[1] * speed_share * m / (dt * dt);
        }
        knock *= q[2];
        const float force[3] = {
            hunting + centrifugal - car.body[0] * stiffness - car.body_rate[0] * damping,
            knock - car.body[1] * stiffness - car.body_rate[1] * damping,
            -car.acceleration * m - car.body[2] * stiffness - car.body_rate[2] * damping,
        };
        for (int axis = 0; axis < 3; ++axis) {
            car.body_rate[axis] += force[axis] / m * dt;
            car.body[axis] += car.body_rate[axis] * dt;
            if (std::abs(car.body[axis]) < 0.001f) car.body[axis] = 0.0f;
            if (std::abs(car.body_rate[axis]) < 0.001f) car.body_rate[axis] = 0.0f;
        }
        cap_lean(car);
    }
}

void Train::set_defer_junction_writes(const bool on) noexcept {
    impl_->defer_junction_writes = on;
}

std::vector<JunctionWrite> Train::take_junction_writes() {
    return std::exchange(impl_->junction_writes, {});
}

// Moves the end travellers and refreshes per-car geometry and events. The
// leading end moves in occupy mode (it throws trailing switches, the RTS
// run-through), the trailing end in release mode.
// The trailing end keeps a junction it passed facing until it is
// ClearanceDist beyond it (RTS 0x4F9550), then releases it. A junction the
// leading end enters again (the train reversed) is simply held again.
// The metres are the train's own; the junction is told by writes
// (JunctionWrite), queued while its step is deferred.
void Train::advance_clearance(const MoveResult& leading, const MoveResult& trailing) {
    auto& impl = *impl_;
    const auto write = [&](const JunctionWrite& w) {
        if (impl.defer_junction_writes) impl.junction_writes.push_back(w);
        else network_->apply(w);
    };
    const auto held_for = [&](const std::uint32_t junction) {
        const auto* info = network_->node(junction);
        return info && info->shape ? info->shape->clearance_distance : 0.0;
    };
    auto& clearing = impl.clearing;
    for (const auto& pass : leading.junctions) {
        if (pass.forced) impl.events.push_back({.kind = TrainEventKind::junction_forced});
        if (std::erase_if(clearing, [&](const auto& c) { return c.first == pass.junction; }) > 0)
            write({.kind = JunctionWrite::Kind::drop_clearance, .junction = pass.junction, .owner = id_});
    }
    // A junction passed facing again (the tail rolled back and on): held
    // for its whole distance again, as the junction's hold is renewed.
    for (const auto& pass : trailing.junctions) {
        if (!pass.facing) continue;
        for (auto& c : clearing)
            if (c.first == pass.junction) c.second = held_for(pass.junction);
    }
    const double moved = std::abs(trailing.moved);
    for (auto it = clearing.begin(); it != clearing.end();) {
        it->second -= moved;
        if (it->second <= 0.0) {
            write({.kind = JunctionWrite::Kind::release, .junction = it->first, .owner = id_});
            it = clearing.erase(it);
        } else {
            ++it;
        }
    }
    // New facing passes count from the next step.
    for (const auto& pass : trailing.junctions) {
        if (pass.facing && std::none_of(clearing.begin(), clearing.end(), [&](const auto& c) { return c.first == pass.junction; }))
            clearing.emplace_back(pass.junction, held_for(pass.junction));
    }
}

void Train::move_and_update(const double front_moved, const double rear_moved) {
    auto& impl = *impl_;
    if (front_moved != 0.0 || rear_moved != 0.0) {
        const bool forward = front_moved > 0.0 || (front_moved == 0.0 && rear_moved > 0.0);
        // The way it travels turns only after half a metre the other way:
        // a train coming to rest rolls back some centimetres as its squeezed
        // couplers ease, and each such step made the rear the lead. The
        // signals ahead then ran as its other end's (closed under a path, the
        // ALSN read К) until it moved on (testers 2026-11-18).
        constexpr double turn_after = 0.5; // m
        if (forward != impl.moving_backward) {
            impl.against = 0.0;
        } else {
            impl.against += std::abs(front_moved != 0.0 ? front_moved : rear_moved);
            if (impl.against > turn_after) {
                impl.moving_backward = !forward;
                impl.against = 0.0;
            }
        }
        MoveResult front_result;
        MoveResult rear_result;
        // The leading end moves first; when it stops short (end of track), the
        // trailing end loses the same distance, so the ends stay a train
        // length apart.
        const auto shortfall = [](const double wanted, const MoveResult& result) {
            return wanted - std::copysign(result.moved, wanted); // `moved` is unsigned
        };
        auto* deferred = impl.defer_junction_writes ? &impl.junction_writes : nullptr;
        if (forward) {
            front_result = impl.head->move(front_moved, JunctionMode::occupy, id_, deferred);
            rear_result = impl.tail->move(rear_moved - shortfall(front_moved, front_result), JunctionMode::release, id_, deferred);
        } else {
            rear_result = impl.tail->move(rear_moved, JunctionMode::occupy, id_, deferred);
            front_result = impl.head->move(front_moved - shortfall(rear_moved, rear_result), JunctionMode::release, id_, deferred);
        }
        advance_clearance(forward ? front_result : rear_result, forward ? rear_result : front_result);
        if (!front_result.ok() || !rear_result.ok()) {
            // RTS: a failed advance derails the car there (0x5059A8, its
            // sliding branch); the rest stops at the end as before.
            if (settings_.derailment && !impl.stopped_at_end) {
                auto& lead = forward ? cars_.front() : cars_.back();
                if (!lead.derailed && std::abs(lead.velocity) > 0.5f) {
                    lead.derailed = true;
                    lead.derail = DerailKind::sliding;
                    lead.slide_speed = lead.velocity;
                    lead.slide = 0.0f;
                    lead.slide_origin_set = false;
                    impl.events.push_back({.kind = TrainEventKind::derailment,
                                           .car = static_cast<std::uint32_t>(forward ? 0 : cars_.size() - 1),
                                           .amount = std::abs(lead.velocity),
                                           .cause = DerailCause::track_end,
                                           .speed = lead.velocity,
                                           .radius = lead.radius});
                    // The rest runs into it (the role of RTS's solver for
                    // derailed trains, 0x586E6C): the stopping force of the
                    // cars behind, m * v over 0.5 s, derails each next car
                    // while it is above its DerailBufferForce; they fold to
                    // alternate sides, the more the faster.
                    const float v = std::abs(lead.velocity);
                    double rest = mass() - mass_of(lead);
                    float side = 1.0f;
                    const auto n = cars_.size();
                    for (std::size_t k = 1; k < n; ++k) {
                        auto& next = cars_[forward ? k : n - 1 - k];
                        if (next.derailed || rest * v / 0.5 <= next.definition->derail_buffer_force) break;
                        next.derailed = true;
                        next.derail = DerailKind::sliding;
                        next.slide_speed = lead.velocity * 0.5f;
                        next.slide = 0.0f;
                        next.slide_origin_set = false;
                        next.yaw_target = side * (std::min)(0.1f + 0.02f * v, 0.6f);
                        side = -side;
                        rest -= mass_of(next);
                        impl.events.push_back({.kind = TrainEventKind::derailment,
                                               .car = static_cast<std::uint32_t>(forward ? k : n - 1 - k),
                                               .amount = static_cast<float>((rest + mass_of(next)) * v / 0.5),
                                               .cause = DerailCause::pushed,
                                               .speed = lead.velocity,
                                               .radius = next.radius});
                    }
                }
            }
            for (auto& car : cars_) {
                car.velocity = 0.0f;
                car.acceleration = 0.0f;
            }
            if (!impl.stopped_at_end) impl.events.push_back({.kind = TrainEventKind::end_of_track});
            impl.stopped_at_end = true;
        } else {
            impl.stopped_at_end = false;
        }
    }
    const auto& last = cars_.back();
    for (std::size_t i = 0; i < cars_.size(); ++i) {
        auto& car = cars_[i];
        const double ahead = car.bogie_ahead > 0.0f ? car.bogie_ahead : length_of(car) * 0.35;
        const double behind = car.bogie_behind > 0.0f ? car.bogie_behind : length_of(car) * 0.35;
        const double centre = length_of(last) * 0.5 + car.offset;
        // Its own run-throughs not made yet: the cars follow the switch the
        // way the train pushed it.
        auto* queued = impl.defer_junction_writes ? &impl.junction_writes : nullptr;
        TrackTraveller rear = *impl.tail;
        rear.move(centre - behind, JunctionMode::plain, id_, queued);
        TrackTraveller front = rear;
        front.move(ahead + behind, JunctionMode::plain, id_, queued);
        const auto front_pose = front.pose();
        const auto rear_pose = rear.pose();
        if (car.derail == DerailKind::sliding && !car.slide_origin_set) {
            car.slide_from = {front_pose, rear_pose};
            car.slide_origin_set = true;
        }
        const double dx = front_pose.x - rear_pose.x + (front_pose.tile_x - rear_pose.tile_x) * tile_size;
        const double dz = front_pose.z - rear_pose.z + (front_pose.tile_z - rear_pose.tile_z) * tile_size;
        const double dy = front_pose.y - rear_pose.y;
        const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        // Positive pitch: downhill towards the train front (the RTS sign).
        car.pitch = distance > 0.01 ? static_cast<float>(std::asin(std::clamp(-dy / distance, -1.0, 1.0))) : 0.0f;
        car.radius = 0.0f;
        if (const auto* node = network_->node(front.node()); node && front.section() < node->sections.size()) {
            if (const auto* definition = node->sections[front.section()].definition; definition && definition->curved) {
                car.radius = static_cast<float>(definition->radius);
            }
        }
        // Curvature under the car from the bogie headings (towards the
        // side the car turns to); headings may run along the node's other
        // direction, hence the half-turn fold.
        {
            constexpr double pi = 3.14159265358979323846;
            double turn = front_pose.heading - rear_pose.heading;
            while (turn > pi) turn -= 2.0 * pi;
            while (turn < -pi) turn += 2.0 * pi;
            if (turn > pi * 0.5) turn -= pi;
            if (turn < -pi * 0.5) turn += pi;
            car.curvature = distance > 0.5 ? static_cast<float>(turn / distance) : 0.0f;
            // Across a node boundary the chord also carries the angle
            // between the two node headings: at a turnout that is the
            // diverge angle, not curvature, and it can throw the body
            // aside. Average the sections the two bogies actually stand
            // on, each by the length it covers under the wheelbase, so
            // entering a curve stays smooth. Both bogies on one node keep
            // the chord, which is exact there.
            if (front.node() != rear.node()) {
                const auto* front_node = network_->node(front.node());
                const auto* rear_node = network_->node(rear.node());
                if (front_node && rear_node) {
                    const double rear_span = rear.forward() ? rear_node->length - rear.offset() : rear.offset();
                    const double front_span = front.forward() ? front.offset() : front_node->length - front.offset();
                    if (rear_span + front_span > 0.5) {
                        car.curvature = static_cast<float>((section_curvature(*network_, rear) * rear_span +
                                                            section_curvature(*network_, front) * front_span) /
                                                           (rear_span + front_span));
                    }
                }
            }
        }
        {
            float target = cant_angle(car.curvature, car.radius, settings_.cant_reference);
            if (turnout_section(*network_, front) || turnout_section(*network_, rear)) target *= 0.2f;
            const float pace = (std::max)(std::abs(car.velocity), 5.0f);
            const float alpha = 1.0f - std::exp(-pace * static_cast<float>(train_step) / 25.0f);
            car.cant += (target - car.cant) * alpha;
            cap_lean(car);
        }
        // Rail joints (RTS 0x4F5B34): a junction event when a bogie changes
        // node; a joint event when it passes a rail joint along the node,
        // laid out as RTS or openRTS does (TrackNetwork::rail_joints). Each
        // also gives an impact for the body springs that fades over
        // WheelRadius * 1.25 * NumWheels.
        const auto& wagon = *car.definition;
        const double window = static_cast<double>(wagon.wheel_radius) * 1.25 * wagon.wheels;
        const auto& joints = network_->rail_joints();
        auto& impact = impl.impacts[i];
        impact = {0.0f, 0.0f};
        const std::array<const TrackTraveller*, 2> bogies{&front, &rear};
        for (std::uint8_t b = 0; b < 2; ++b) {
            const auto* traveller = bogies[b];
            const auto* node = network_->node(traveller->node());
            const double length = node ? node->length : 0.0;
            const double offset = traveller->offset();
            // Going towards the node's greater offsets.
            const bool along = traveller->forward() == (car.velocity > 0.0f);
            const auto place = joints.place(traveller->node(), length, offset, along);
            auto& before = impl.last_bogie[i][b];
            // openRTS's body motion: the track under the bogie in the car's
            // axes (the node's right is the car's lateral axis when the
            // bogie faces along the node), and a kick at a joint or a
            // junction, the harder the faster.
            const bool body_motion = settings_.body_motion == BodyMotionModel::openrts;
            if (body_motion) {
                const float side = traveller->forward() ? 1.0f : -1.0f;
                const auto track = bogie_irregularity(traveller->node(), length, offset, 2.4);
                car.motion.input.bogie[b] = {track.vertical, side * track.lateral, side * track.cross_level};
            }
            const float kick = std::clamp(std::abs(car.velocity) / 15.0f, 0.0f, 2.2f) * 8.0f;
            if (before.node != ~0u && car.velocity != 0.0f) {
                if (before.node != traveller->node()) {
                    impl.events.push_back(
                        {.kind = TrainEventKind::junction, .car = static_cast<std::uint32_t>(i), .bogie = b});
                    if (body_motion) {
                        // A frog and switch rails: a knock, and the bogie pushed
                        // aside over the switch rails, about 2.5 m of track:
                        // 2 mm at walking pace to 6 mm from 100 km/h on a
                        // straight route, 1.6 times that where the bogie takes a
                        // curve (the diverging route's turnout curve), a little
                        // more or less at each junction, times the panel's
                        // factor; a little of it rocks the slow springs too.
                        // Until 2026-11-14 a sharp throw of 1.5-2 cm.
                        const float depth = joint_depth(traveller->node(), 0.5 + (before.node & 0xFFFFu));
                        const float speed = std::abs(car.velocity);
                        bool curve = false;
                        if (node && traveller->section() < node->sections.size()) {
                            const auto* section = node->sections[traveller->section()].definition;
                            curve = section && section->curved && section->radius > 1.0 && section->radius < 1500.0;
                        }
                        const float share = std::clamp(speed / 27.8f, 0.0f, 1.0f);
                        const float size = (0.002f + 0.004f * share * share) * (curve ? 1.6f : 1.0f) *
                                           (0.85f + 0.3f * std::clamp((depth - 0.0012f) / 0.0026f, 0.0f, 1.0f)) *
                                           (std::max)(settings_.switch_throws, 0.0f);
                        const float side = ((traveller->node() ^ before.node) & 1u) ? 1.0f : -1.0f;
                        car.motion.input.throw_lateral[b] += side * size;
                        car.motion.input.throw_time = std::clamp(2.5f / (std::max)(speed, 1.0f), 0.12f, 0.5f);
                        car.motion.input.kick_lateral[b] += side * 0.1f * depth * kick;
                        car.motion.input.kick_vertical[b] += depth * 0.3f * kick;
                        car.motion.input.knock[b] += depth * std::clamp(speed / 15.0f, 0.0f, 1.5f);
                    }
                } else if (joints.place(before.node, length, before.offset, along).index != place.index) {
                    impl.events.push_back({.kind = TrainEventKind::joint, .car = static_cast<std::uint32_t>(i), .bogie = b});
                    if (body_motion) {
                        // A rail joint: a short, crisp knock, and less of the
                        // slow bounce it gave before (testers, 2026-11-12).
                        const float depth = joint_depth(traveller->node(), place.index);
                        car.motion.input.kick_vertical[b] += depth * 0.4f * kick;
                        car.motion.input.knock[b] += depth * std::clamp(std::abs(car.velocity) / 15.0f, 0.0f, 1.5f);
                    }
                }
                if (window > 0.0) {
                    // Distance since the node end the bogie entered by.
                    const double entered = along ? offset : length - offset;
                    const double node_impact = entered / window <= 1.0 ? 1.0 - entered / window : 0.0;
                    const double joint = place.since / window;
                    const double joint_impact = joint <= 1.0 ? 1.0 - joint : 0.0;
                    impact[0] = (std::max)(impact[0], static_cast<float>(node_impact));
                    impact[1] = (std::max)(impact[1], static_cast<float>(joint_impact));
                }
            }
            before = {traveller->node(), offset};
            // Wheel flats: each axle's wheels strike the rail once a turn at
            // theirs (the travellers are by the train's way: the car's own
            // end is the other one in a turned car).
            const std::uint8_t own = car.flipped ? static_cast<std::uint8_t>(1 - b) : b;
            const double turned = car.rolled[own];
            const double seen = std::exchange(car.flat_seen[own], turned);
            if (car.flat[own] >= flat_struck && turned != seen) {
                const double around = 2.0 * 3.14159265358979 * (wagon.wheel_radius > 0.05f ? wagon.wheel_radius : 0.5);
                for (std::uint8_t a = 0; a < 2; ++a) {
                    const double at = car.flat_phase[own][a] * around;
                    if (std::floor((turned - at) / around) == std::floor((seen - at) / around)) continue;
                    impl.events.push_back({.kind = TrainEventKind::wheel_flat, .car = static_cast<std::uint32_t>(i), .bogie = own,
                                           .axle = a, .amount = car.flat[own]});
                    if (settings_.body_motion == BodyMotionModel::openrts) {
                        // A blow that grows to some 40 km/h and then hardly
                        // more: the wheel flies over the flat.
                        const float speed = std::abs(car.velocity);
                        const float blow = std::pow((std::min)(speed / 11.0f, 1.0f), 0.8f) * 8.0f;
                        const float depth = car.flat[own] * 0.001f;
                        car.motion.input.kick_vertical[b] += depth * 0.6f * blow;
                        car.motion.input.knock[b] += depth * std::clamp(speed / 15.0f, 0.0f, 1.5f);
                    }
                }
            }
        }
    }
}



// ---------------------------------------------------------------------------
// Trains meeting (RTS 0x424488, 0x469ED8 coupling, 0x4FB8CC pushing apart)

namespace {

struct Meeting {
    Train* other = nullptr;
    bool other_front = false;
    double gap{};
};

// The nearest end of another train along the set route from `start` (a
// traveller facing away from the train), within `reach` metres; a slight
// overlap (up to 0.5 m) still counts as a meeting.
std::optional<Meeting> nearest_end(const TrackNetwork& network, const TrackTraveller& start, const Train& self,
                                   std::span<Train* const> trains, const double reach) {
    std::uint32_t node = start.node();
    bool forward = start.forward();
    double offset = start.offset();
    double walked = 0.0;
    for (int guard = 0; guard < 256; ++guard) {
        const auto* info = network.node(node);
        if (!info) return std::nullopt;
        std::optional<Meeting> best;
        for (auto* other : trains) {
            if (!other || other == &self || !other->placed()) continue;
            for (const bool front : {true, false}) {
                const auto end = front ? other->front_end() : other->rear_end();
                if (!end || end->node() != node) continue;
                const double along = forward ? end->offset() - offset : offset - end->offset();
                if (along < (guard == 0 ? -0.5 : 0.0)) continue;
                const double gap = walked + along;
                if (gap > reach) continue;
                if (!best || gap < best->gap) best = Meeting{other, front, gap};
            }
        }
        if (best) return best;
        walked += forward ? info->length - offset : offset;
        if (walked > reach) return std::nullopt;
        MoveStop stop = MoveStop::completed;
        const auto step = next_vector_node(network, node, forward, stop);
        if (!step) return std::nullopt;
        node = step->node;
        forward = step->forward;
        const auto* next = network.node(node);
        offset = forward || !next ? 0.0 : next->length;
    }
    return std::nullopt;
}

} // namespace

std::optional<EndContact> end_contact(const Train& train, const bool front, const std::span<Train* const> trains, const double reach) {
    if (!train.placed() || !train.network()) return std::nullopt;
    auto start = front ? train.front_end() : train.rear_end();
    if (!start) return std::nullopt;
    if (!front) start->reverse();
    const auto meeting = nearest_end(*train.network(), *start, train, trains, reach);
    if (!meeting) return std::nullopt;
    return EndContact{.other = meeting->other, .other_front = meeting->other_front, .gap = meeting->gap};
}

namespace {

// Mass-weighted mean velocity of a train towards its front.
double mean_velocity(const Train& train) {
    double momentum = 0.0;
    for (const auto& car : train.cars()) momentum += static_cast<double>(car.velocity) * car_mass(car);
    return momentum / (std::max)(train.mass(), 1.0);
}

} // namespace

std::vector<ContactResult> resolve_contacts(const std::span<Train* const> trains, const std::span<const std::uint8_t> passive,
                                            const bool ask_couplings) {
    std::vector<ContactResult> results;
    std::vector<bool> gone(trains.size(), false);
    const auto index_of = [&](const Train* train) {
        return static_cast<std::size_t>(std::find(trains.begin(), trains.end(), train) - trains.begin());
    };
    for (std::size_t a = 0; a < trains.size(); ++a) {
        auto* train = trains[a];
        if (gone[a] || !train || !train->placed() || !train->network()) continue;
        for (const bool front : {true, false}) {
            if (gone[a]) break;
            auto start = front ? train->front_end() : train->rear_end();
            if (!start) continue;
            if (!front) start->reverse();
            const auto meeting = nearest_end(*train->network(), *start, *train, trains, 60.0);
            if (!meeting) continue;
            const auto b = index_of(meeting->other);
            if (b >= trains.size() || gone[b]) continue;
            if (a < passive.size() && b < passive.size() && passive[a] != 0 && passive[b] != 0) continue;
            auto* other = meeting->other;
            // Speeds along the line from this train towards the other.
            const double side_a = front ? 1.0 : -1.0;
            const double side_b = meeting->other_front ? 1.0 : -1.0;
            const auto& end_a = front ? train->cars().front() : train->cars().back();
            const auto& end_b = meeting->other_front ? other->cars().front() : other->cars().back();
            const double towards_a = side_a * end_a.velocity;
            const double towards_b = -side_b * end_b.velocity;
            const double closing = towards_a - towards_b;
            const auto& coupler_a = front ? (end_a.flipped ? end_a.definition->couplings[0] : end_a.definition->couplings[1])
                                          : (end_a.flipped ? end_a.definition->couplings[1] : end_a.definition->couplings[0]);
            const auto& coupler_b = meeting->other_front
                ? (end_b.flipped ? end_b.definition->couplings[0] : end_b.definition->couplings[1])
                : (end_b.flipped ? end_b.definition->couplings[1] : end_b.definition->couplings[0]);
            // The ends meet at the couplers' slack, r0 / 2 of each end (r0
            // of a rigid one), as RTS (0x424488: the trains' gap less them),
            // the spacing of a coupled joint at rest. Until 2026-11-26 they
            // met body to body and coupled with the joint pressed by r0
            // (10 cm), whose spring threw the cars apart at up to some 600 kN
            // (testers: the ЧС7 jerked at coupling "как будто въехал на
            // 10 км/ч").
            const auto slack_of = [](const formats::Coupling& c) { return static_cast<double>(c.r0_tension) * (c.rigid ? 1.0 : 0.5); };
            const double room = meeting->gap - slack_of(coupler_a) - slack_of(coupler_b);
            const double overlap = closing * train_step - room;
            if (overlap <= 0.0) continue;
            // Another computer's train is drawn where its places put it: an
            // overlap already there (its place a few tenths of a metre off
            // ours, a package late) is no impact; only the speed closing in
            // is (testers 2026-12-07: a part given back at a cut derailed
            // against the other's shown train). Two of ours: RTS's overlap.
            const bool a_passive = a < passive.size() && passive[a] != 0;
            const bool b_passive = b < passive.size() && passive[b] != 0;
            const double impact = a_passive != b_passive ? closing * train_step - (std::max)(room, 0.0) : overlap;
            // The impact RTS compares with DerailBufferForce.
            const double force =
                (std::max)(impact, 0.0) / train_step * ((std::max)(end_a.definition->mass, 1.0f) + (std::max)(end_b.definition->mass, 1.0f));
            // Held open or broken: it only pushes (RTS +14 0x11 / 0x22).
            constexpr std::uint8_t front_end = coupler_open_front | coupler_broken_front;
            constexpr std::uint8_t rear_end = coupler_open_rear | coupler_broken_rear;
            const bool open_a = (end_a.coupler_open & (front ? front_end : rear_end)) != 0;
            const bool open_b = (end_b.coupler_open & (meeting->other_front ? front_end : rear_end)) != 0;
            const bool too_hard = force > end_a.definition->derail_buffer_force || force > end_b.definition->derail_buffer_force;
            const bool couplable = coupler_a.type == 0 && coupler_b.type == 0 && !open_a && !open_b && !too_hard
                && !train->derailed() && !other->derailed();
            // The locks catch at the Velocity of the running train's end (RTS
            // 0x424488 reads the coupling of the train that runs in). Until
            // 2026-12-05 the larger of both ends' (testers: a 750 mm
            // platform's 1 m/s held off an engine's 0.01).
            const float lock_speed = towards_a >= -towards_b ? coupler_a.velocity : coupler_b.velocity;
            const bool can_couple = couplable && closing >= lock_speed;
            // The server's to make (a network game whose server alone
            // couples): reported, the trains meeting as buffers till it is.
            const bool asked_only = (a < passive.size() && passive[a] == 2) || (b < passive.size() && passive[b] == 2);
            const bool ask = (ask_couplings || asked_only) && can_couple;
            // Ours against another computer's train (passive: its owner's
            // places move it, not this simulation), neither coupling nor a
            // collision: ours stops at it as at a wall, and the speed it
            // loses is the force it pushes with (ContactResult::push), for
            // that train's owner to put on its end (Train::set_push); its
            // inertia and brakes come back here in its speed. Ours only
            // driven into by it is put back off it. Until 2026-12-07 the
            // masses shared the push: ours was put back, the other's share
            // undone by its next place, and a pusher could not move another
            // player's train (testers: "как будто стоит на тормозах").
            if (a_passive != b_passive && (!can_couple || ask) && !too_hard) {
                const bool own_is_a = !a_passive;
                auto* own = own_is_a ? train : other;
                auto* far = own_is_a ? other : train;
                const double side_own = own_is_a ? side_a : side_b;
                const double approach = own_is_a ? towards_a : -towards_b; // ours towards it
                const double reduce = approach > 0.0 && closing > 0.0 ? (std::min)(closing, approach) : 0.0;
                if (reduce > 0.0) own->add_velocity(static_cast<float>(-side_own * reduce));
                if (room < 0.0) own->shift(side_own * room);
                const double mass_own = own->mass();
                // At most 3 m/s2 of ours (above any engine's own): a run-in
                // gives a shove, not its whole speed at once.
                const auto push = static_cast<float>((std::min)(mass_own * reduce / train_step, mass_own * 3.0));
                const auto type_a = static_cast<std::uint8_t>(coupler_a.type);
                const auto type_b = static_cast<std::uint8_t>(coupler_b.type);
                results.push_back({.outcome = ContactOutcome::buffers,
                                   .survivor = own,
                                   .absorbed = far,
                                   .force = force,
                                   .lock_speed = couplable ? lock_speed : 0.0f,
                                   .held_open = open_a || open_b,
                                   .coupler_types = {own_is_a ? type_a : type_b, own_is_a ? type_b : type_a},
                                   .push = push,
                                   .push_front = own_is_a ? meeting->other_front : front,
                                   .couple_asked = ask,
                                   .survivor_front = own_is_a ? front : meeting->other_front,
                                   .absorbed_front = own_is_a ? meeting->other_front : front});
                continue;
            }
            if (can_couple && !ask) {
                // The earlier train in the list survives.
                const bool keep_a = a < b;
                auto* survivor = keep_a ? train : other;
                auto* absorbed = keep_a ? other : train;
                const bool survivor_front = keep_a ? front : meeting->other_front;
                const bool absorbed_front = keep_a ? meeting->other_front : front;
                if (survivor->couple(*absorbed, survivor_front, absorbed_front, (std::max)(meeting->gap, 0.0))) {
                    results.push_back({.outcome = ContactOutcome::coupled,
                                       .survivor = survivor,
                                       .absorbed = absorbed,
                                       .absorbed_ahead = survivor_front,
                                       .absorbed_turned = absorbed_front == survivor_front,
                                       .force = force});
                    gone[keep_a ? b : a] = true;
                    continue;
                }
            } else if (couplable && !ask) {
                // Too slow for the locks to catch (below the coupling
                // Velocity): RTS (0x4FB8CC) only pushes the overlap apart by
                // the masses, the speeds stay, and an engine pushing on
                // couples once it closes at Velocity. Until 2026-11-26 the
                // trains took a common speed here, so after a gentle touch
                // they could never close fast enough to couple (testers: the
                // ЧС7 "при плавном подъезде не сцепляется").
                results.push_back({.outcome = ContactOutcome::buffers,
                                   .survivor = train,
                                   .absorbed = other,
                                   .force = force,
                                   .lock_speed = lock_speed});
                const double mass_a = train->mass();
                const double mass_b = other->mass();
                train->shift(-side_a * overlap * mass_b / (mass_a + mass_b));
                other->shift(-side_b * overlap * mass_a / (mass_a + mass_b));
                continue;
            }
            // Inelastic: both trains continue with the common speed along
            // the line (masses of the whole trains); an overlap is pushed
            // apart in proportion to the masses.
            const double mass_a = train->mass();
            const double mass_b = other->mass();
            const double common = (mass_a * side_a * mean_velocity(*train) + mass_b * -side_b * mean_velocity(*other)) / (mass_a + mass_b);
            const double change_a = side_a * common - mean_velocity(*train);
            const double change_b = -side_b * common - mean_velocity(*other);
            // Two of ours whose coupling is asked: the common speed, as a
            // coupling would give them, till the server's coupling comes.
            results.push_back({.outcome = too_hard ? ContactOutcome::collision : ContactOutcome::buffers,
                               .survivor = train,
                               .absorbed = other,
                               .force = force,
                               .held_open = open_a || open_b,
                               .coupler_types = {static_cast<std::uint8_t>(coupler_a.type), static_cast<std::uint8_t>(coupler_b.type)},
                               .couple_asked = ask,
                               .survivor_front = front,
                               .absorbed_front = meeting->other_front});
            train->add_velocity(static_cast<float>(change_a));
            other->add_velocity(static_cast<float>(change_b));
            // Each end car takes its share of the impact, the other train's
            // mass over both (RTS 0x58A07C). A collision breaks an end
            // coupler whose share passes its Break force.
            const double share_a = force * mass_b / (mass_a + mass_b);
            const double share_b = force * mass_a / (mass_a + mass_b);
            if (too_hard) {
                if (share_a > coupler_a.break_tension)
                    train->set_car_flags(front ? 0 : train->cars().size() - 1, Train::CarFlags::coupler_open,
                                         front ? coupler_broken_front : coupler_broken_rear, true);
                if (share_b > coupler_b.break_tension)
                    other->set_car_flags(meeting->other_front ? 0 : other->cars().size() - 1, Train::CarFlags::coupler_open,
                                         meeting->other_front ? coupler_broken_front : coupler_broken_rear, true);
            }
            // Its share is the end car's hit (RTS 0x58A07C -> 0x589A14):
            // pushed away from the other train, over one step; above its
            // DerailBufferForce it comes off. Until 2026-12-05 the whole
            // impact (testers: the 750 mm cars, DerailBufferForce 30-40 kN,
            // came off meeting at some 5 km/h and coupled no more; in RTS a
            // light engine running into ten of them, at some 27 km/h).
            const float push_a[3] = {0.0f, 0.0f, front ? -1.0f : 1.0f};
            const float push_b[3] = {0.0f, 0.0f, meeting->other_front ? -1.0f : 1.0f};
            train->hit(front ? 0 : train->cars().size() - 1, static_cast<float>(share_a), push_a, static_cast<float>(train_step));
            other->hit(meeting->other_front ? 0 : other->cars().size() - 1, static_cast<float>(share_b), push_b,
                       static_cast<float>(train_step));
            if (room < 0.0) {
                const double push = -room;
                train->shift(-side_a * push * mass_b / (mass_a + mass_b));
                other->shift(-side_b * push * mass_a / (mass_a + mass_b));
            }
        }
    }
    return results;
}

// ---------------------------------------------------------------------------
// Test track and test run

std::unique_ptr<TrackNetwork> straight_test_track(const double length) {
    constexpr double section_length = 500.0;
    const auto count = static_cast<int>(std::ceil(length / section_length));
    const std::string sections = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackSections ( 1\n"
                                 "    TrackSection ( 1 SectionSize ( 1.5 500 ) )\n)\nTrackShapes ( 0 )\n";
    std::string placements;
    for (int i = 0; i < count; ++i) {
        placements += "1 0 0 0 0 1 1 00 0 0 0 0 " + std::to_string(i * section_length) + " 0 0 0 ";
    }
    const std::string database = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackDB ( Serial ( 1 ) TrackNodes ( 3\n"
                                 "TrackNode ( 1 TrVectorNode ( TrVectorSections ( "
        + std::to_string(count) + " " + placements
        + ") ) TrPins ( 1 1 TrPin ( 2 1 ) TrPin ( 3 1 ) ) )\n"
          "TrackNode ( 2 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 1 ) ) )\n"
          "TrackNode ( 3 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 0 ) ) )\n"
          ") TrItemTable ( 0\n) )\n";
    auto library = formats::parse_track_sections(sections);
    auto db = formats::parse_track_database(database);
    if (!library.ok() || !db.ok()) return nullptr;
    return std::make_unique<TrackNetwork>(std::move(db), std::move(library));
}

TestRunResult test_run(const std::vector<CarSetup>& cars, const TrainSettings settings) {
    TestRunResult result;
    if (cars.empty()) {
        result.message = "no cars";
        return result;
    }
    double length = 0.0;
    for (const auto& car : cars) length += car.definition ? car.definition->length + 2.0 : 0.0;
    auto network = straight_test_track(length + 60000.0);
    if (!network) {
        result.message = "test track did not build";
        return result;
    }
    Train train(cars, settings);
    std::string error;
    if (!train.place(*network, 1, length + 100.0, true, &error)) {
        result.message = error;
        return result;
    }
    const auto driver = attach_keyboard_driver(train);
    const auto finite = [&] {
        for (const auto& car : train.cars()) {
            if (!std::isfinite(car.velocity) || !std::isfinite(car.offset) || !std::isfinite(car.pipe)) return false;
        }
        return true;
    };
    if (driver) {
        driver->reverser = 1;
        driver->throttle = driver->notches;
    }
    for (int i = 0; i < static_cast<int>(120.0 / train_step); ++i) {
        train.step();
        if (!finite()) {
            result.message = "non-finite state while accelerating";
            return result;
        }
        result.top_speed = (std::max)(result.top_speed, std::abs(train.speed()));
    }
    if (driver) {
        driver->throttle = 0;
        driver->brake = KeyboardController::BrakeHandle::emergency;
        driver->independent = 4.0f;
    }
    const auto fastest = [&] {
        double speed = 0.0;
        for (const auto& car : train.cars()) speed = (std::max)(speed, std::abs(static_cast<double>(car.velocity)));
        return speed;
    };
    double time = 0.0;
    while (fastest() > 0.01 && time < 600.0) {
        train.step();
        time += train_step;
        if (!finite()) {
            result.message = "non-finite state while braking";
            return result;
        }
    }
    result.stopping_time = time;
    if (fastest() > 0.01) {
        result.message = "did not stop within 600 s";
        return result;
    }
    result.ok = true;
    return result;
}

} // namespace openrts::simulation
