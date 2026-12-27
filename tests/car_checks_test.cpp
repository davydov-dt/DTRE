// What does not hold together in a car's data (docs/car-editor.md): each
// check on a car made for it, a sound car with none, the curves its data
// give. With an installation: every .wag and .eng of it, how many cars each
// check speaks of, and that nothing is said of a car without words.

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/car_checks.hpp>
#include <openrts/editor/consist.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/reflect/reflect.hpp>
#include <openrts/simulation/adhesion.hpp>
#include <openrts/simulation/auto_mode.hpp>
#include <openrts/simulation/car_data.hpp>
#include <openrts/simulation/distributor.hpp>
#include <openrts/simulation/stock_rules.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace {

namespace editor = openrts::editor;
namespace formats = openrts::formats;
namespace reflect = openrts::reflect;
namespace simulation = openrts::simulation;
using Kind = editor::CarIssueKind;

// A player's brakes as the game has them unless changed.
constexpr simulation::TrainSettings as_the_game{.brake_model = simulation::BrakeModel::realistic, .limit_brake_force = true, .freight_auto_mode = true};
simulation::TrainSettings unlimited() {
    auto settings = as_the_game;
    settings.limit_brake_force = false;
    return settings;
}

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

formats::WagonDefinition locomotive() {
    formats::WagonDefinition car;
    car.mass = 96000.0f;
    car.length = 16.4f;
    car.wheels = 4;
    car.wheel_radius = 0.625f;
    car.brakes.max_brake_force = 90000.0f;
    car.brakes.max_handbrake_force = 30000.0f;
    car.brakes.shoe = formats::BrakeShoe::cast_iron;
    car.brakes.empty_mass = 92000.0f;
    car.couplings[0].break_tension = car.couplings[1].break_tension = 2.5e6f;
    formats::EngineDefinition engine;
    engine.kind = formats::EngineKind::electric;
    engine.max_power = 3.2e6f;
    engine.max_force = 230000.0f;
    engine.max_continuous_force = 200000.0f;
    engine.max_velocity = 110.0f / 3.6f;
    engine.main_reservoir_max = 9.0f;
    engine.compressor_restart = 7.5f;
    engine.line_voltages = {{.min_voltage = 19000.0f, .max_voltage = 29000.0f, .min_frequency = 50.0f, .max_frequency = 50.0f}};
    car.engine = engine;
    return car;
}

// A value of the car a line of the panel can show: a click on the issue goes to it.
bool one_value(const formats::WagonDefinition& car, const std::string_view path) {
    auto& open = const_cast<formats::WagonDefinition&>(car);
    constexpr std::string_view engine = "engine.";
    const auto place = !path.starts_with(engine) ? reflect::place_of(reflect::type_of<formats::WagonDefinition>(), &open, path)
                       : car.engine              ? reflect::place_of(reflect::type_of<formats::EngineDefinition>(), &*open.engine, path.substr(engine.size()))
                                                 : reflect::Place{};
    return place.type && place.address && place.type->kind != reflect::Kind::list && place.type->kind != reflect::Kind::structure;
}

std::vector<Kind> kinds(const formats::WagonDefinition& car, const simulation::TrainSettings& settings = as_the_game) {
    std::vector<Kind> out;
    for (const auto& issue : editor::check_car(car, settings)) {
        check(!issue.text.empty() && one_value(car, issue.path), "an issue says what and where: " + issue.path);
        out.push_back(issue.kind);
    }
    return out;
}

void one_by_one() {
    check(kinds(locomotive()).empty() && kinds(locomotive(), unlimited()).empty(), "a sound locomotive has no issue");
    const auto expect = [](const Kind kind, const char* what, const std::function<void(formats::WagonDefinition&)>& spoil, const simulation::TrainSettings& settings = as_the_game) {
        auto car = locomotive();
        spoil(car);
        const auto found = kinds(car, settings);
        check(found == std::vector<Kind>{kind}, std::string(what) + ": found " + std::to_string(found.size()));
    };
    expect(Kind::below_tare, "lighter than its tare", [](auto& car) { car.brakes.empty_mass = 100000.0f; });
    expect(Kind::over_load, "heavier than with its load", [](auto& car) { car.brakes.empty_mass = 40000.0f, car.brakes.freight_full_mass = 50000.0f; });
    expect(Kind::axle_load, "50 t on an axle", [](auto& car) { car.mass = 200000.0f; });
    expect(Kind::no_length, "no length", [](auto& car) { car.length = 0.0f; });
    expect(Kind::wheel_radius, "a wheel in inches", [](auto& car) { car.wheel_radius = 24.6f; });
    expect(Kind::axle_load, "eight wheels are four axles", [](auto& car) { car.mass = 200000.0f, car.wheels = 8; });
    // The game takes no more of a file's force than real stock gives, unless
    // the player turned that off or the force is the author's own.
    expect(Kind::brake_grip, "a brake over the adhesion", [](auto& car) { car.brakes.max_brake_force = 330000.0f; }, unlimited());
    auto strong = locomotive();
    strong.brakes.max_brake_force = 330000.0f;
    check(kinds(strong).empty(), "the same brake where the game limits it: it slides nothing");
    expect(Kind::brake_grip, "the author's own force over it", [](auto& car) { car.brakes.realistic_brake_force = 330000.0f; });
    expect(Kind::handbrake_grip, "a handbrake over it", [](auto& car) { car.brakes.max_handbrake_force = 400000.0f; });
    expect(Kind::traction_grip, "a pull over it", [](auto& car) { car.engine->max_force = 500000.0f; });
    expect(Kind::continuous_force, "a continuous force over the greatest", [](auto& car) { car.engine->max_continuous_force = 240000.0f; });
    expect(Kind::coupler_traction, "a coupler weaker than the pull", [](auto& car) { car.couplings[1].break_tension = 200000.0f; });
    expect(Kind::compressor, "a compressor that starts where it stops", [](auto& car) { car.engine->compressor_restart = 9.0f; });
    expect(Kind::voltage, "a voltage range upside down", [](auto& car) { car.engine->line_voltages[0].min_voltage = 30000.0f; });
    auto light = locomotive();
    light.mass = 0.0f;
    const auto none = kinds(light);
    check(std::find(none.begin(), none.end(), Kind::no_mass) != none.end(), "no mass");
}

void axles() {
    auto car = locomotive();
    const auto count = [&](const int wheels, const std::uint32_t driving) {
        car.wheels = wheels;
        car.engine->num_axles = driving;
        return editor::axles_of(car);
    };
    check(count(8, 0) == 4 && count(4, 0) == 4 && count(6, 0) == 6 && count(12, 0) == 6 && count(16, 0) == 8 && count(0, 0) == 4, "eight wheels and more are two an axle, fewer are the axles");
    check(count(8, 8) == 8 && count(8, 2) == 4, "an engine's own driving axles where there are more");
}

// The curve is what the train brakes with, and a car slides where it is said
// to: an engine alone on a dry straight track, the full brake from 60 km/h
// by its own valve and the train's. A car that does not get there by itself
// is behind `puller`, an engine. False: it did not get to that speed, or its
// cylinder to the full pressure.
bool as_its_train(const formats::WagonDefinition& car, const simulation::TrainSettings& given, const std::string& what, const bool tell = false,
                  const formats::WagonDefinition* puller = nullptr) {
    auto settings = given;
    settings.rails = simulation::RailCondition::dry;
    const auto curve = editor::braking_curve(car, given);
    const auto issues = editor::check_car(car, given);
    const bool said = std::any_of(issues.begin(), issues.end(), [](const editor::CarIssue& issue) { return issue.kind == Kind::brake_grip; });
    const auto network = simulation::straight_test_track(9000.0);
    std::vector<simulation::CarSetup> placed;
    if (puller) placed.push_back({.definition = puller});
    placed.push_back({.definition = &car});
    simulation::Train train(placed, settings);
    std::string error;
    const auto driver = curve && train.place(*network, 1, 500.0, true, &error) ? simulation::attach_keyboard_driver(train) : nullptr;
    if (!driver) return check(false, what + ": no curve or no train " + error), false;
    const auto steps = [](const double seconds) { return static_cast<int>(seconds / simulation::train_step); };
    for (int i = 0; i < steps(100.0); ++i) train.step(); // the air pumped up
    driver->reverser = 1;
    driver->throttle = driver->notches;
    for (int i = 0; i < steps(200.0) && train.speed() * 3.6 < 60.0; ++i) train.step();
    if (train.speed() * 3.6 < 60.0) {
        if (tell && puller) std::cout << "  " << what << ": it gets to " << train.speed() * 3.6 << " km/h only\n";
        return false;
    }
    driver->throttle = 0;
    const float full = given.freight_auto_mode && simulation::auto_mode_fitted(car) ? simulation::auto_mode_force_pressure(car) : simulation::brake_force_pressure(car);
    driver->independent = full;
    driver->brake = simulation::DriverHandles::BrakeHandle::emergency; // a car with no valve of its own
    for (int i = 0; i < steps(10.0) && train.speed() * 3.6 > 42.0; ++i) train.step();
    bool slid = false;
    double worst = 0.0, highest = 0.0;
    int compared = 0;
    for (int i = 0; i < steps(200.0) && train.speed() * 3.6 > 1.0; ++i) {
        const double kmh = train.speed() * 3.6; // the speed the step's force is of
        train.step();
        const auto& now = train.cars().back();
        slid = slid || now.sliding();
        const float cylinder = (std::max)(now.cylinder, now.independent);
        highest = (std::max)(highest, static_cast<double>(cylinder));
        if (slid || std::abs(cylinder - full) > (puller ? 0.25f : 0.05f) * full) continue;
        // The curve between its points.
        std::size_t k = 1;
        while (k + 1 < curve->force.size() && curve->force[k][0] < kmh) ++k;
        const auto &from = curve->force[k - 1], &to = curve->force[k];
        const double drawn = (from[1] + (to[1] - from[1]) * (kmh - from[0]) / (to[0] - from[0])) * cylinder / full;
        const double off = std::abs(now.brake_force - drawn) / drawn;
        if (tell && compared == 0) std::cout << "  " << what << ": at " << kmh << " km/h the train brakes with " << now.brake_force / 1000.0f << " kN, the curve has " << drawn / 1000.0 << " at that pressure (" << cylinder << " of " << full << ")";
        worst = (std::max)(worst, off);
        ++compared;
    }
    if (compared == 0 && !slid) {
        if (tell && puller) std::cout << "  " << what << ": its cylinder gets to " << highest << " of " << full << '\n';
        return false;
    }
    if (tell && compared > 0) std::cout << "; the most apart " << worst * 100.0 << " %, " << (slid ? "slid" : "slid nowhere") << '\n';
    // (A pulled car's cylinder gets no fuller than the train's air fills it,
    // and lighter pressed shoes hold a little better.)
    check(worst < (puller ? 0.12 : 0.03), what + ": the train and the curve are " + std::to_string(worst * 100.0) + " % apart");
    check(slid == said, what + (said ? ": it is said to slide and does not" : ": it slides and nothing is said"));
    return true;
}

void in_a_train() {
    const auto brakes_with = [&](const formats::WagonDefinition& car, const simulation::TrainSettings& given, const char* what) {
        check(as_its_train(car, given, what), std::string(what) + ": it runs");
    };
    auto car = locomotive();
    auto& brakes = car.brakes;
    brakes.equipment = 3, brakes.system = 1, brakes.triple_valve_ratio = 2.5f, brakes.cylinder_pressure_for_max_force = 3.8f;
    brakes.max_release_rate = brakes.max_application_rate = 1.5f;
    car.engine->throttle_notches = 10;
    brakes_with(car, as_the_game, "a sound one");
    auto weaker = as_the_game;
    weaker.brake_force_factor = 0.8f;
    brakes_with(car, weaker, "the shoes' force at 80 %");
    car.brakes.max_brake_force = 330000.0f;
    brakes_with(car, as_the_game, "a brake far too strong, limited");
    brakes_with(car, unlimited(), "the same not limited");
    car.brakes.realistic_brake_force = 250000.0f;
    brakes_with(car, as_the_game, "the author's own force");
    car.brakes.realistic_brake_force = 100000.0f;
    car.brakes.shoe = formats::BrakeShoe::composite;
    brakes_with(car, as_the_game, "composite shoes");
}

void curves() {
    auto car = locomotive();
    const auto braking = [&](const simulation::TrainSettings& settings = as_the_game) { return editor::braking_curve(car, settings); };
    car.brakes.max_brake_force = 60000.0f;
    const auto brake = braking();
    check(brake && brake->force.size() == brake->grip.size() && brake->force.front()[0] == 0.0f && std::abs(brake->force.back()[0] - 110.0f) < 0.1f,
          "the braking curve runs from 0 to its top speed");
    check(brake && brake->force.front()[1] > brake->force.back()[1] * 1.5f, "cast iron holds far harder near a stop");
    check(brake && brake->stated && brake->stated->speed == 40.0f && brake->stated->own == car.brakes.max_brake_force
              && std::abs(brake->stated->force - brake->stated->own * brake->stated->factor) < 1.0f && std::abs(brake->stated->factor - 1.3f) < 1e-4f,
          "at 40 km/h it is the car's own force times the game's 1.3");
    car.brakes.max_brake_force = 246000.0f;
    const auto limited = braking(), whole = braking(unlimited());
    check(limited && limited->stated && limited->stated->own == 246000.0f && std::abs(limited->stated->taken - 0.077f * 960000.0f) < 1.0f
              && std::abs(limited->stated->force - limited->stated->taken * 1.3f) < 1.0f,
          "a force over real stock's: what the game takes of it");
    check(whole && whole->stated && whole->stated->taken == 246000.0f, "all of it with the limit off");
    const auto rts = braking({});
    check(rts && rts->stated && rts->stated->factor == 1.0f && rts->force.front()[1] == 246000.0f && rts->force.back()[1] == 246000.0f, "RTS's air: the file's force at any speed");
    auto freight = car;
    freight.engine.reset();
    freight.kind = formats::WagonKind::freight;
    freight.brakes.shoe = formats::BrakeShoe::cast_iron;
    freight.brakes.max_brake_force = 60000.0f;
    const auto composite = editor::braking_curve(freight, as_the_game);
    check(composite && composite->force.front()[1] < composite->stated->force * 1.4f, "a freight car under the auto mode: composite shoes, whatever its file says");
    car.brakes.shoe = formats::BrakeShoe::disc;
    car.brakes.max_brake_force = 90000.0f;
    const auto disc = braking();
    check(disc && std::abs(disc->force.front()[1] - disc->force.back()[1]) < 1.0f, "disc pads hold alike at any speed");
    const auto pull = editor::traction_curve(car);
    check(pull && pull->force.front()[1] == 230000.0f && std::abs(pull->force.back()[1] - 3.2e6f / (110.0f / 3.6f)) < 10.0f, "the traction falls by the power");
    car.engine->library_module = "loco.dll";
    check(!editor::traction_curve(car), "a DLL's locomotive: no curve of ours");
    car.brakes.max_brake_force = 0.0f;
    check(!braking(), "no brake force: no curve");
}

// `names`: these engines braked as trains too, else one in every five hundred.
int installation(const std::filesystem::path& root, const std::vector<std::string>& names) {
    openrts::core::Vfs vfs;
    auto config = openrts::core::load_installation_config(root);
    config.folders = {"TRAINS"};
    openrts::core::mount_installation(vfs, root, config);
    const auto rules = openrts::simulation::StockRules::of(vfs);
    std::array<std::size_t, editor::car_issue_kinds> count{};
    std::array<std::vector<std::string>, editor::car_issue_kinds> examples;
    std::size_t cars = 0, with = 0, braking = 0, traction = 0, limited = 0, slide_unlimited = 0, more_axles = 0, coupled = 0, trains = 0;
    const auto puller = locomotive();
    for (const auto& item : editor::list_stock(vfs)) {
        const auto car = formats::load_wagon(vfs, item.folder, item.name, item.engine, rules);
        if (!car.ok()) continue;
        ++cars;
        const auto issues = editor::check_car(car, as_the_game);
        with += issues.empty() ? 0 : 1;
        for (const auto& issue : issues) {
            if (!one_value(car, issue.path)) check(false, item.folder + "/" + item.name + ": no line for " + issue.path);
            const auto k = static_cast<std::size_t>(issue.kind);
            if (++count[k] % 97 == 1 && examples[k].size() < 4) examples[k].push_back(item.folder + "/" + item.name + ": " + issue.text);
        }
        const auto curve = editor::braking_curve(car, as_the_game);
        const bool asked = std::any_of(names.begin(), names.end(), [&](const std::string& one) { return openrts::core::fold_case(one) == openrts::core::fold_case(item.name); });
        if (curve && (asked || (names.empty() && ++coupled % 500 == 0))) {
            const auto name = item.folder + "/" + item.name;
            trains += (item.engine && as_its_train(car, as_the_game, name, true)) || as_its_train(car, as_the_game, name + " (pulled)", true, &puller) ? 1 : 0;
        }
        braking += curve ? 1 : 0;
        limited += curve && curve->stated && curve->stated->taken < curve->stated->own * 0.999f ? 1 : 0;
        for (const auto& issue : editor::check_car(car, unlimited())) slide_unlimited += issue.kind == Kind::brake_grip ? 1 : 0;
        more_axles += editor::axles_of(car) != static_cast<int>(simulation::car_axles(car)) ? 1 : 0;
        traction += editor::traction_curve(car) ? 1 : 0;
    }
    std::cout << cars << " cars, " << with << " with something to say; braking curves " << braking << ", traction curves " << traction << '\n'
              << "the file's brake force limited: " << limited << "; with the limit off " << slide_unlimited << " would slide; an engine's own axles: " << more_axles
              << "; braked as trains " << trains << '\n';
    for (std::size_t k = 0; k < count.size(); ++k) {
        std::cout << "  kind " << k << ": " << count[k] << '\n';
        for (const auto& text : examples[k]) std::cout << "    " << text << '\n';
    }
    check(cars > 1000, "the installation's cars are read");
    check(trains > 0, "some of them braked as trains");
    return failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::english);
    if (argc >= 2) return installation(openrts::core::utf8_path(argv[1]), {argv + 2, argv + argc});
    one_by_one();
    axles();
    curves();
    in_a_train();
    if (failures == 0) std::cout << "a car's checks: all as meant\n";
    return failures == 0 ? 0 : 1;
}
