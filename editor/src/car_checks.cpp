// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/car_checks.hpp>

#include <openrts/simulation/adhesion.hpp>
#include <openrts/simulation/auto_mode.hpp>
#include <openrts/simulation/brake_shoes.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::editor {

using ui::tr;
using ui::trf;

namespace {

constexpr float gravity = 10.0f; // as the train counts (simulation/src/train.cpp; RTS's)
// More than any wheel holds: an AC locomotive standing on dry sanded rails.
constexpr float best_adhesion = 0.36f * 1.25f;
// The heaviest railways run some 40 t on an axle.
constexpr float most_axle_load = 45000.0f;

std::string tonnes(const float kg) {
    return trf("%.1f t", static_cast<double>(kg) / 1000.0);
}

std::string kilonewtons(const float newtons) {
    return trf("%.0f kN", static_cast<double>(newtons) / 1000.0);
}

// A car's full brake as the train has it (simulation/src/train.cpp) with
// new shoes on a dry rail, before the wheels slide.
struct FullBrake {
    bool realistic = true; // openRTS's air: by the speed; RTS's does not depend on it
    formats::BrakeShoe shoe{};
    float said{};   // the file's force
    float taken{};  // what the game takes of it
    float factor{}; // times this
    float weight{};

    FullBrake(const formats::WagonDefinition& car, const simulation::TrainSettings& settings)
        : realistic(settings.brake_model == simulation::BrakeModel::realistic), shoe(simulation::car_shoe(car, settings)), weight(car.mass * gravity) {
        const auto& brakes = car.brakes;
        said = realistic && brakes.realistic_brake_force > 0.0f ? brakes.realistic_brake_force : brakes.max_brake_force;
        taken = realistic ? simulation::shoes_full_force(car, shoe, car.mass, settings) : said;
        factor = realistic ? settings.brake_force_factor * simulation::TrainSettings::brake_force_base : 1.0f;
    }
    [[nodiscard]] float force(const float kmh) const { return taken * factor * (realistic ? simulation::shoe_factor(shoe, kmh, 1.0f) : 1.0f); }
    [[nodiscard]] float handbrake(const float full, const float kmh) const { return full * (realistic ? simulation::shoe_factor(shoe, kmh, 1.0f) : 1.0f); }
    [[nodiscard]] float grip(const float kmh) const { return weight * simulation::wheel_rail_adhesion(kmh); }
};

// The speed a curve ends at: what it is built for, 120 km/h unless known.
float curve_end(const formats::WagonDefinition& car) {
    const float own = car.engine && car.engine->max_velocity > 0.0f ? car.engine->max_velocity * 3.6f : 120.0f;
    return std::clamp(own, 30.0f, 400.0f);
}

// The speed at which `force` beats the wheels' grip the most, none where it
// never does (under 1 km/h nothing slides: adhesion.cpp).
template <typename Force> std::optional<float> slides_at(const FullBrake& brake, const float end, const Force& force) {
    std::optional<float> at;
    float most = 1.0f;
    for (float kmh = 1.0f; kmh <= end; kmh += 1.0f)
        if (const float share = force(kmh) / brake.grip(kmh); share > most) most = share, at = kmh;
    return at;
}

} // namespace

int axles_of(const formats::WagonDefinition& car) noexcept {
    const auto by_wheels = static_cast<int>(simulation::car_axles(car));
    return car.engine ? (std::max)(by_wheels, static_cast<int>(car.engine->num_axles)) : by_wheels;
}

bool drives_itself(const formats::WagonDefinition& car) noexcept {
    return car.engine && (!car.engine->library_module.empty() || !car.engine->train_plugin.empty());
}

std::vector<CarIssue> check_car(const formats::WagonDefinition& car, const simulation::TrainSettings& settings) {
    std::vector<CarIssue> out;
    if (!car.ok()) return out;
    const auto add = [&](const CarIssueKind kind, std::string path, std::string text) { out.push_back({kind, std::move(path), std::move(text)}); };
    const auto& brakes = car.brakes;
    if (!(car.mass > 1.0f)) {
        add(CarIssueKind::no_mass, "mass", tr("No mass is given: such a car cannot be moved"));
    } else {
        if (brakes.empty_mass > car.mass * 1.001f)
            add(CarIssueKind::below_tare, "mass", trf("Lighter than empty: mass %s, tare %s", tonnes(car.mass).c_str(), tonnes(brakes.empty_mass).c_str()));
        else if (brakes.empty_mass > 0.0f && brakes.freight_full_mass > 0.0f && car.mass > (brakes.empty_mass + brakes.freight_full_mass) * 1.01f)
            add(CarIssueKind::over_load, "mass",
                trf("Heavier than fully loaded: mass %s, tare with the load %s", tonnes(car.mass).c_str(), tonnes(brakes.empty_mass + brakes.freight_full_mass).c_str()));
        const auto axles = axles_of(car);
        if (const float load = car.mass / static_cast<float>(axles); load > most_axle_load)
            add(CarIssueKind::axle_load, "mass", trf("%s on an axle: no track bears it", tonnes(load).c_str()));
    }
    if (!(car.length > 0.1f)) add(CarIssueKind::no_length, "length", tr("No length is given: its neighbours stand inside it"));
    if (car.wheel_radius > 0.0f && (car.wheel_radius < 0.15f || car.wheel_radius > 1.3f))
        add(CarIssueKind::wheel_radius, "wheel_radius", trf("A wheel of radius %.2f m: no such wheel runs on a railway", static_cast<double>(car.wheel_radius)));
    if (car.mass > 1.0f) {
        const float weight = car.mass * gravity;
        const FullBrake brake(car, settings);
        if (const auto at = slides_at(brake, curve_end(car), [&](const float kmh) { return brake.force(kmh); }))
            add(CarIssueKind::brake_grip, brake.realistic && brakes.realistic_brake_force > 0.0f ? "brakes.realistic_brake_force" : "brakes.max_brake_force",
                trf("The full brake pulls with %s at %.0f km/h, the wheels hold %s on a dry rail: they will slide", kilonewtons(brake.force(*at)).c_str(),
                    static_cast<double>(*at), kilonewtons(brake.grip(*at)).c_str()));
        // The handbrake: what holds the car standing.
        if (const float force = brake.handbrake(brakes.max_handbrake_force, 0.0f), holds = brake.grip(0.0f); force > holds)
            add(CarIssueKind::handbrake_grip, "brakes.max_handbrake_force",
                trf("The handbrake pulls with %s, the wheels hold %s: they will slide", kilonewtons(force).c_str(), kilonewtons(holds).c_str()));
        if (car.engine && !drives_itself(car) && car.engine->max_force > weight * best_adhesion)
            add(CarIssueKind::traction_grip, "engine.max_force",
                trf("Pulls with %s, the wheels hold at most %s even sanded: they will slip", kilonewtons(car.engine->max_force).c_str(),
                    kilonewtons(weight * best_adhesion).c_str()));
    }
    if (car.engine) {
        const auto& engine = *car.engine;
        if (engine.max_force > 0.0f && engine.max_continuous_force > engine.max_force * 1.001f)
            add(CarIssueKind::continuous_force, "engine.max_continuous_force",
                trf("The continuous force %s is over the greatest one %s", kilonewtons(engine.max_continuous_force).c_str(), kilonewtons(engine.max_force).c_str()));
        for (std::size_t end = 0; end < car.couplings.size(); ++end) {
            const float breaks = car.couplings[end].break_tension;
            if (drives_itself(car) || breaks <= 0.0f || engine.max_force <= breaks) continue;
            add(CarIssueKind::coupler_traction, end == 0 ? "couplings.1.break_tension" : "couplings.2.break_tension",
                trf("Its own pull %s breaks its coupler: that holds %s", kilonewtons(engine.max_force).c_str(), kilonewtons(breaks).c_str()));
            break; // the other end's says no more
        }
        if (engine.main_reservoir_max > 0.0f && engine.compressor_restart >= engine.main_reservoir_max)
            add(CarIssueKind::compressor, "engine.compressor_restart",
                trf("The compressor starts at %.1f atm and stops at %.1f: the game starts it at %.1f", static_cast<double>(engine.compressor_restart),
                    static_cast<double>(engine.main_reservoir_max), static_cast<double>(simulation::compressor_range(&engine).on)));
        for (std::size_t i = 0; i < engine.line_voltages.size(); ++i) {
            const auto& range = engine.line_voltages[i];
            if (range.max_voltage <= 0.0f || range.min_voltage <= range.max_voltage) continue;
            add(CarIssueKind::voltage, "engine.line_voltages." + std::to_string(i + 1) + ".min_voltage",
                trf("Works from %.0f V up to %.0f V: no line is such", static_cast<double>(range.min_voltage), static_cast<double>(range.max_voltage)));
            break;
        }
    }
    return out;
}

namespace {

constexpr int curve_points = 49;

} // namespace

std::optional<CarCurve> braking_curve(const formats::WagonDefinition& car, const simulation::TrainSettings& settings) {
    if (!car.ok() || car.mass <= 1.0f) return std::nullopt;
    const FullBrake brake(car, settings);
    if (brake.said <= 0.0f) return std::nullopt;
    CarCurve curve;
    const float end = curve_end(car);
    for (int i = 0; i < curve_points; ++i) {
        const float kmh = end * static_cast<float>(i) / static_cast<float>(curve_points - 1);
        curve.force.push_back({kmh, brake.force(kmh)});
        curve.grip.push_back({kmh, brake.grip(kmh)});
    }
    if (constexpr float at = simulation::shoe_reference_speed; at < end)
        curve.stated = {.speed = at, .own = brake.said, .taken = brake.taken, .factor = brake.factor, .force = brake.force(at), .grip = brake.grip(at)};
    return curve;
}

std::optional<CarCurve> traction_curve(const formats::WagonDefinition& car) {
    if (!car.ok() || !car.engine || car.mass <= 1.0f) return std::nullopt;
    const auto& engine = *car.engine;
    if (drives_itself(car)) return std::nullopt;
    if (engine.max_force <= 0.0f || engine.max_power <= 0.0f) return std::nullopt;
    CarCurve curve;
    const float end = curve_end(car);
    const float weight = car.mass * gravity;
    for (int i = 0; i < curve_points; ++i) {
        const float kmh = end * static_cast<float>(i) / static_cast<float>(curve_points - 1);
        // As the keyboard's controller asks for it (simulation/src/train.cpp).
        curve.force.push_back({kmh, (std::min)(engine.max_force, engine.max_power / (std::max)(kmh / 3.6f, 0.5f))});
        curve.grip.push_back({kmh, weight * simulation::wheel_rail_adhesion(kmh)});
    }
    return curve;
}

} // namespace openrts::editor
