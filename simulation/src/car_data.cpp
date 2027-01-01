// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <cmath>
#include <openrts/simulation/car_data.hpp>

#include <algorithm>
#include <utility>

namespace openrts::formats {

// Meta::spawn below: the field shapes the car as it is made. The simulation
// keeps what it made of it (the shoes, the axles' controllers, the place on
// the track by its length), and the players build its model, lamps and
// sounds from it once. The others are read from the definition at every
// step.

void describe(reflect::Type<Coupling>& type) {
    type.name("CouplingData");
    type.field("type", &Coupling::type,
               {.label = "Kind of coupler", .min = 0.0, .max = 3.0, .essential = true, .names = "automatic coupler|bar coupling|chain coupling|another coupling"});
    type.field("rigid", &Coupling::rigid, {.label = "Without play"});
    type.field("stiffness_tension", &Coupling::stiffness_tension, {.label = "Stiffness, stretched", .unit = "N/m", .min = 0.0});
    type.field("stiffness_compression", &Coupling::stiffness_compression, {.label = "Stiffness, pressed", .unit = "N/m", .min = 0.0});
    type.field("damping_tension", &Coupling::damping_tension, {.label = "Damping, stretched", .min = 0.0});
    type.field("damping_compression", &Coupling::damping_compression, {.label = "Damping, pressed", .min = 0.0});
    type.field("break_tension", &Coupling::break_tension, {.label = "Breaks at, stretched", .unit = "N", .min = 0.0, .essential = true});
    type.field("break_compression", &Coupling::break_compression, {.label = "Breaks at, pressed", .unit = "N", .min = 0.0});
    type.field("r0_tension", &Coupling::r0_tension, {.label = "Play, stretched", .unit = "m", .min = 0.0});
    type.field("r0_compression", &Coupling::r0_compression, {.label = "Play, pressed", .unit = "m", .min = 0.0});
    type.field("velocity", &Coupling::velocity, {.label = "Couples at a speed from", .unit = "m/s", .min = 0.0});
}

void describe(reflect::Type<Friction>& type) {
    type.name("FrictionData");
    type.field("c1", &Friction::c1, {.label = "Drag at a low speed", .min = 0.0});
    type.field("e1", &Friction::e1, {.label = "Its power of the speed, low"});
    type.field("transition", &Friction::transition, {.label = "Low speed is up to", .unit = "m/s", .min = 0.0});
    type.field("c2", &Friction::c2, {.label = "Drag at a high speed", .min = 0.0});
    type.field("e2", &Friction::e2, {.label = "Its power of the speed, high"});
}

void describe(reflect::Type<BrakeEquipment>& type) {
    type.name("BrakeData");
    type.field("max_brake_force", &BrakeEquipment::max_brake_force, {.label = "Brake force", .unit = "N", .min = 0.0, .essential = true});
    type.field("max_handbrake_force", &BrakeEquipment::max_handbrake_force, {.label = "Handbrake", .unit = "N", .min = 0.0, .essential = true});
    type.choice("shoe", &BrakeEquipment::shoe,
                {{BrakeShoe::unknown, "unknown"},
                 {BrakeShoe::cast_iron, "cast_iron"},
                 {BrakeShoe::composite, "composite"},
                 {BrakeShoe::disc, "disc"},
                 {BrakeShoe::wood, "wood"}},
                {.label = "Brake shoes", .spawn = true, .essential = true, .names = "by the car's kind|cast iron|composite|disc pads|wooden"});
    type.choice("distributor", &BrakeEquipment::distributor,
                {{BrakeDistributor::inferred, "inferred"},
                 {BrakeDistributor::vr483, "483"},
                 {BrakeDistributor::vr292, "292"},
                 {BrakeDistributor::evr305, "305-000"},
                 {BrakeDistributor::evr305_001, "305-001"}},
                {.label = "Air distributor", .spawn = true, .essential = true, .names = "by the car's kind|483|292|305-000|305-001"});
    type.field("equipment", &BrakeEquipment::equipment,
               {.label = "Brake equipment", .spawn = true, .bits = "triple valve|auxiliary reservoir|EP brake|handbrake|vacuum brake"});
    type.field("system", &BrakeEquipment::system, {.label = "Brake pipes", .spawn = true, .bits = "one air pipe|EP wire|second air pipe|vacuum pipe"});
    type.field("triple_valve_ratio", &BrakeEquipment::triple_valve_ratio, {.label = "Auxiliary reservoir to the cylinder, times", .min = 0.0});
    type.field("max_release_rate", &BrakeEquipment::max_release_rate, {.label = "Release rate", .unit = "atm/s", .min = 0.0});
    type.field("max_application_rate", &BrakeEquipment::max_application_rate, {.label = "Application rate", .unit = "atm/s", .min = 0.0});
    type.field("max_auxiliary_charging_rate", &BrakeEquipment::max_auxiliary_charging_rate, {.label = "Reservoir's charging rate", .unit = "atm/s", .min = 0.0});
    type.field("cylinder_pressure_for_max_force", &BrakeEquipment::cylinder_pressure_for_max_force, {.label = "Full force at a cylinder of", .unit = "atm", .min = 0.0});
    type.field("train_pipe_leak_rate", &BrakeEquipment::train_pipe_leak_rate, {.label = "Brake pipe's leak", .unit = "atm/s", .min = 0.0});
    type.field("realistic_brake_force", &BrakeEquipment::realistic_brake_force, {.label = "Brake force with openRTS's air", .unit = "N", .min = 0.0});
    type.field("sensor418", &BrakeEquipment::sensor418, {.label = "Pipe break sensor 418", .spawn = true});
    type.field("empty_mass", &BrakeEquipment::empty_mass, {.label = "Tare", .unit = "kg", .min = 0.0, .group = "Car", .essential = true});
    type.field("freight_full_mass", &BrakeEquipment::freight_full_mass, {.label = "A full load", .unit = "kg", .min = 0.0, .group = "Car"});
}

void describe(reflect::Type<CarPlace>& type) {
    type.name("PlaceData");
    type.field("x", &CarPlace::x, {.label = "It stands to the right by", .unit = "m"});
    type.field("y", &CarPlace::y, {.label = "It stands higher by", .unit = "m"});
    type.field("z", &CarPlace::z, {.label = "It stands forward by", .unit = "m"});
    type.field("yaw", &CarPlace::yaw, {.label = "It is turned by", .unit = "°"});
    type.field("pitch", &CarPlace::pitch, {.label = "It dips by", .unit = "°"});
    type.field("roll", &CarPlace::roll, {.label = "It leans by", .unit = "°"});
}

void describe(reflect::Type<CarAttach>& type) {
    type.name("AttachData");
    type.field("name", &CarAttach::name, {.label = "Name"});
    type.field("place", &CarAttach::place, {.label = "Stands at"});
    type.field("node", &CarAttach::node, {.label = "Moves with"});
    type.field("model", &CarAttach::model, {.label = "Model", .asset = "model"});
    type.choice("shown", &CarAttach::shown, {{CarAttach::Shown::always, "always"}, {CarAttach::Shown::outside, "outside"}, {CarAttach::Shown::inside, "inside"}},
                {.label = "Seen", .names = "always|from outside only|from inside only"});
}

void describe(reflect::Type<LightState>& type) {
    type.name("LightStateData");
    type.field("colour", &LightState::colour);
    type.field("duration", &LightState::duration, {.unit = "s", .min = 0.0});
    type.field("position", &LightState::position, {.unit = "m"});
    type.field("azimuth", &LightState::azimuth, {.unit = "°"});
    type.field("elevation", &LightState::elevation, {.unit = "°"});
    type.field("transition", &LightState::transition);
    type.field("radius", &LightState::radius, {.unit = "m", .min = 0.0});
    type.field("angle", &LightState::angle, {.unit = "°", .min = 0.0});
    type.field("source_radius", &LightState::source_radius, {.unit = "m", .min = 0.0});
}

void describe(reflect::Type<LightDefinition>& type) {
    type.name("LightData");
    type.field("name", &LightDefinition::name);
    type.field("type", &LightDefinition::type, {.min = 0.0, .max = 4.0});
    type.field("headlight", &LightDefinition::headlight);
    type.field("control", &LightDefinition::control);
    type.field("service", &LightDefinition::service);
    type.field("unit", &LightDefinition::unit);
    type.field("time_of_day", &LightDefinition::time_of_day);
    type.field("weather", &LightDefinition::weather);
    type.field("fade_in", &LightDefinition::fade_in, {.unit = "s", .min = 0.0});
    type.field("fade_out", &LightDefinition::fade_out, {.unit = "s", .min = 0.0});
    type.field("cycle", &LightDefinition::cycle);
    type.field("texture", &LightDefinition::texture, {.asset = "texture"});
    type.field("states", &LightDefinition::states);
    type.field("attenuation", &LightDefinition::attenuation);
    type.field("spot_exponent", &LightDefinition::spot_exponent, {.min = 0.0});
    type.field("candela", &LightDefinition::candela, {.min = 0.0});
    type.field("lumens", &LightDefinition::lumens, {.min = 0.0});
    type.field("kelvin", &LightDefinition::kelvin, {.min = 0.0});
}

void describe(reflect::Type<LineVoltageRange>& type) {
    type.name("LineVoltageData");
    type.field("min_voltage", &LineVoltageRange::min_voltage, {.label = "Voltage from", .unit = "V", .min = 0.0});
    type.field("max_voltage", &LineVoltageRange::max_voltage, {.label = "Voltage up to", .unit = "V", .min = 0.0});
    type.field("min_frequency", &LineVoltageRange::min_frequency, {.label = "Frequency from", .unit = "Hz", .min = 0.0});
    type.field("max_frequency", &LineVoltageRange::max_frequency, {.label = "Frequency up to", .unit = "Hz", .min = 0.0});
}

void describe(reflect::Type<EngineDefinition>& type) {
    type.name("EngineData");
    type.field("max_power", &EngineDefinition::max_power, {.label = "Power", .unit = "watts", .min = 0.0, .group = "Engine", .essential = true});
    type.field("max_force", &EngineDefinition::max_force, {.label = "Tractive force", .unit = "N", .min = 0.0, .group = "Engine", .essential = true});
    type.field("max_velocity", &EngineDefinition::max_velocity, {.label = "Top speed", .unit = "m/s", .min = 0.0, .group = "Engine", .essential = true});
    type.choice("kind", &EngineDefinition::kind,
                {{EngineKind::electric, "electric"}, {EngineKind::diesel, "diesel"}, {EngineKind::steam, "steam"}, {EngineKind::unknown, "unknown"}},
                {.label = "Kind of traction", .spawn = true, .group = "Engine", .names = "electric locomotive|diesel locomotive|steam locomotive|other"});
    type.field("max_continuous_force", &EngineDefinition::max_continuous_force, {.label = "Continuous force", .unit = "N", .min = 0.0, .group = "Engine"});
    type.field("dynamic_brake_max_force", &EngineDefinition::dynamic_brake_max_force, {.label = "Electric brake", .unit = "N", .min = 0.0, .group = "Engine"});
    type.field("max_current", &EngineDefinition::max_current, {.label = "Highest current", .unit = "A", .min = 0.0, .group = "Engine"});
    type.field("throttle_notches", &EngineDefinition::throttle_notches, {.label = "Controller's notches", .spawn = true, .group = "Engine", .essential = true});
    type.field("num_engines", &EngineDefinition::num_engines, {.label = "Traction motors", .spawn = true, .group = "Engine"});
    type.field("num_axles", &EngineDefinition::num_axles, {.label = "Driving axles", .spawn = true, .group = "Engine"});
    type.field("series", &EngineDefinition::series, {.label = "Series", .spawn = true, .group = "Engine"});
    type.field("max_slaves", &EngineDefinition::max_slaves, {.label = "Locomotives led by it", .spawn = true, .group = "Engine"});
    type.field("sanding_speed", &EngineDefinition::sanding_speed, {.label = "Sand up to a speed of", .unit = "m/s", .min = 0.0, .group = "Engine"});
    type.field("max_sanding_time", &EngineDefinition::max_sanding_time, {.label = "Sand for (-1: no end)", .unit = "s", .min = -1.0, .group = "Engine"});
    type.field("max_diesel_level", &EngineDefinition::max_diesel_level, {.label = "Fuel (-1: not given)", .unit = "l", .min = -1.0, .group = "Engine"});
    // The pneumatics of parts builds its 395's reservoir of this volume once.
    type.field("main_reservoir_volume", &EngineDefinition::main_reservoir_volume, {.label = "Main reservoirs' volume, as written", .min = 0.0, .spawn = true, .group = "Compressor"});
    type.field("main_reservoir_max", &EngineDefinition::main_reservoir_max, {.label = "Compressor stops at", .unit = "atm", .min = 0.0, .group = "Compressor"});
    type.field("compressor_restart", &EngineDefinition::compressor_restart, {.label = "Compressor starts at", .unit = "atm", .min = 0.0, .group = "Compressor"});
    type.field("compressor_capacity", &EngineDefinition::compressor_capacity, {.label = "Compressor's delivery, m³/min (0: a KT-6)", .min = 0.0, .group = "Compressor"});
    type.field("exclude_pantographs", &EngineDefinition::exclude_pantographs, {.label = "Pantographs never raised", .spawn = true, .group = "Current collection", .bits = "first|second|third|fourth"});
    type.field("always_use_panto", &EngineDefinition::always_use_panto, {.label = "Pantographs always raised", .spawn = true, .group = "Current collection", .bits = "first|second|third|fourth"});
    type.field("lower_panto_on_stop", &EngineDefinition::lower_panto_on_stop, {.label = "Pantographs lowered at a stop", .spawn = true, .group = "Current collection", .bits = "first|second|third|fourth"});
    type.field("raise_second_panto_below", &EngineDefinition::raise_second_panto_below, {.label = "Second pantograph below a speed of", .unit = "m/s", .min = 0.0, .group = "Current collection"});
    type.field("line_voltages", &EngineDefinition::line_voltages, {.label = "Line voltage", .spawn = true, .group = "Current collection"});
    type.field("max_line_current", &EngineDefinition::max_line_current, {.label = "Current the wire bears", .unit = "A", .min = 0.0, .group = "Current collection"});
    type.field("max_line_current_burn_time", &EngineDefinition::max_line_current_burn_time, {.label = "The wire burns through in", .unit = "s", .min = 0.0, .group = "Current collection"});
    type.field("line_current_cooling", &EngineDefinition::line_current_cooling, {.label = "The wire cools", .group = "Current collection", .items = "standing, a second|for each m/s"});
    type.field("sme_cable", &EngineDefinition::sme_cable, {.label = "Multiple unit cable", .spawn = true, .group = "Cables", .items = "at the front|at the rear"});
    type.field("hv_bus", &EngineDefinition::hv_bus, {.label = "High voltage bus", .spawn = true, .group = "Cables", .items = "at the front|at the rear"});
    // The engine's own: what runs the locomotive (a legacy DLL, a train
    // plugin) and its cab are files of the pack, not the mods' to point
    // elsewhere.
    type.field("library_module", &EngineDefinition::library_module, {.label = "Its DLL", .internal = true, .spawn = true, .group = "The game's own", .essential = true});
    type.field("library_param", &EngineDefinition::library_param, {.label = "The DLL's parameter", .internal = true, .spawn = true, .group = "The game's own"});
    type.field("train_plugin", &EngineDefinition::train_plugin, {.label = "Train plugin", .internal = true, .spawn = true, .group = "The game's own"});
    type.field("cab_view", &EngineDefinition::cab_view, {.label = "A cab to drive from", .internal = true, .spawn = true, .group = "The game's own"});
    type.field("cabin", &EngineDefinition::cabin, {.label = "Cab's model", .internal = true, .spawn = true, .group = "The game's own", .essential = true});
    type.field("cabin_param", &EngineDefinition::cabin_param, {.label = "Cab's parameter", .internal = true, .spawn = true, .group = "The game's own"});
    type.field("variable_stack", &EngineDefinition::variable_stack, {.label = "Variables of the DLL", .internal = true, .spawn = true, .group = "The game's own"});
}

void describe(reflect::Type<WagonDefinition>& type) {
    type.name("CarData");
    type.field("mass", &WagonDefinition::mass, {.label = "Mass", .unit = "kg", .min = 1.0, .group = "Car", .essential = true});
    type.field("length", &WagonDefinition::length, {.label = "Length", .unit = "m", .min = 0.0, .spawn = true, .group = "Car", .essential = true});
    type.field("brakes", &WagonDefinition::brakes, {.label = "Brakes", .group = "Brakes"});
    type.field("couplings", &WagonDefinition::couplings, {.label = "Couplers", .group = "Couplers", .items = "at the rear|at the front"});
    type.field("name", &WagonDefinition::name, {.label = "File", .spawn = true, .group = "Car"});
    type.field("display_name", &WagonDefinition::display_name, {.label = "Name", .spawn = true, .group = "Car", .essential = true});
    type.choice("kind", &WagonDefinition::kind,
                {{WagonKind::freight, "freight"},
                 {WagonKind::passenger, "passenger"},
                 {WagonKind::engine, "engine"},
                 {WagonKind::tender, "tender"},
                 {WagonKind::unknown, "unknown"}},
                {.label = "Kind", .spawn = true, .group = "Car", .names = "freight car|passenger car|locomotive|tender|other"});
    type.field("width", &WagonDefinition::width, {.label = "Width", .unit = "m", .min = 0.0, .spawn = true, .group = "Car"});
    type.field("height", &WagonDefinition::height, {.label = "Height", .unit = "m", .min = 0.0, .spawn = true, .group = "Car"});
    type.field("wheels", &WagonDefinition::wheels, {.label = "Wheels (NumWheels)", .spawn = true, .group = "Car"});
    type.field("wheel_radius", &WagonDefinition::wheel_radius, {.label = "Wheel's radius", .unit = "m", .min = 0.0, .group = "Car"});
    type.field("passenger_capacity", &WagonDefinition::passenger_capacity, {.label = "Passengers it takes", .min = 0.0, .spawn = true, .group = "Car"});
    type.field("frame_spring_stiffness", &WagonDefinition::frame_spring_stiffness, {.label = "Springs' stiffness", .min = 0.0, .spawn = true, .group = "Car"});
    type.field("frame_spring_damping", &WagonDefinition::frame_spring_damping, {.label = "Springs' damping", .min = 0.0, .spawn = true, .group = "Car"});
    type.choice("draft_gear", &WagonDefinition::draft_gear,
                {{DraftGear::file, "file"}, {DraftGear::sh1tm, "sh1tm"}, {DraftGear::r2p, "r2p"}, {DraftGear::r5p, "r5p"}, {DraftGear::passenger, "passenger"}},
                {.label = "Draft gear", .group = "Couplers", .names = "the coupler's own spring|SH-1-TM|R-2P|R-5P|a passenger car's"});
    type.field("friction", &WagonDefinition::friction, {.label = "Drag", .group = "Drag and adhesion"});
    type.field("adhesion", &WagonDefinition::adhesion,
               {.label = "Adhesion", .min = 0.0, .group = "Drag and adhesion", .items = "when slipping, times|on a dry rail|with sand, times|the fourth number"});
    type.field("derail_rail_height", &WagonDefinition::derail_rail_height, {.label = "Rail's height", .unit = "m", .min = 0.0, .group = "Derailment"});
    type.field("derail_rail_force", &WagonDefinition::derail_rail_force, {.label = "Side force the rail holds", .unit = "N", .min = 0.0, .group = "Derailment"});
    type.field("derail_buffer_force", &WagonDefinition::derail_buffer_force, {.label = "Force on the buffers", .unit = "N", .min = 0.0, .group = "Derailment"});
    type.field("pantograph_raise_time", &WagonDefinition::pantograph_raise_time, {.label = "A pantograph rises in", .unit = "s", .min = 0.0, .group = "Current collection"});
    type.field("sme_cable", &WagonDefinition::sme_cable, {.label = "Multiple unit cable", .spawn = true, .group = "Cables", .items = "at the front|at the rear"});
    type.field("hv_bus", &WagonDefinition::hv_bus, {.label = "High voltage bus", .spawn = true, .group = "Cables", .items = "at the front|at the rear"});
    type.field("shape", &WagonDefinition::shape, {.label = "Model", .asset = "model", .spawn = true, .group = "Models and sounds", .essential = true});
    type.field("freight_shape", &WagonDefinition::freight_shape, {.label = "A second model on it", .asset = "model", .spawn = true, .group = "Models and sounds"});
    type.field("freight_place", &WagonDefinition::freight_place, {.label = "Where the second model stands", .spawn = true, .group = "Models and sounds"});
    type.field("interior", &WagonDefinition::interior, {.label = "Salon's model", .asset = "model", .spawn = true, .group = "Models and sounds"});
    type.field("interior_flipped", &WagonDefinition::interior_flipped, {.label = "Salon turned round", .spawn = true, .group = "Models and sounds"});
    type.field("sound", &WagonDefinition::sound, {.label = "Sound outside", .asset = "sound", .spawn = true, .group = "Models and sounds"});
    type.field("cab_sound", &WagonDefinition::cab_sound, {.label = "Sound in the cab", .asset = "sound", .spawn = true, .group = "Models and sounds"});
    type.field("interior_sound", &WagonDefinition::interior_sound, {.label = "Sound in the salon", .asset = "sound", .spawn = true, .group = "Models and sounds"});
    type.field("lights", &WagonDefinition::lights, {.label = "Lamps", .spawn = true, .group = "Models and sounds"});
    type.field("attached", &WagonDefinition::attached, {.label = "Attachment points", .spawn = true, .group = "Models and sounds"});
}

} // namespace openrts::formats

namespace openrts::simulation {

namespace json5 = core::json5;

namespace {

constexpr std::string_view engine_prefix = "engine.";

json5::Value object() {
    json5::Value out;
    out.kind = json5::Kind::object;
    return out;
}

} // namespace

reflect::Place car_data_place(formats::WagonDefinition* definition, const std::string_view path, CarDataResult& result) {
    result = {};
    reflect::Place place;
    if (path.starts_with(engine_prefix)) {
        if (definition && !definition->engine) {
            result = {CarDataError::engine, std::string(path)};
            return {};
        }
        place = reflect::place_of(reflect::type_of<formats::EngineDefinition>(), definition ? &*definition->engine : nullptr, path.substr(engine_prefix.size()));
    } else {
        place = reflect::place_of(reflect::type_of<formats::WagonDefinition>(), definition, path);
    }
    if (!place.type) {
        result = {CarDataError::path, place.error};
        return {};
    }
    if (place.internal) {
        result = {CarDataError::internal, std::string(path)};
        return {};
    }
    return place;
}

std::optional<json5::Value> CarDataStore::get(const formats::WagonDefinition& definition, const std::string_view path, CarDataResult& result) {
    // Read only: place_of gives addresses, nothing is written through them.
    const auto place = car_data_place(const_cast<formats::WagonDefinition*>(&definition), path, result);
    if (!place.type) return std::nullopt;
    return reflect::to_json5(*place.type, place.address);
}

namespace {

// A number of a field: finite, within its least and most.
CarDataResult number_fits(const double number, const reflect::Member* member) {
    if (!std::isfinite(number)) return {.error = CarDataError::finite};
    if (!member) return {};
    const auto& meta = member->meta;
    if (meta.min && number < *meta.min) return {.error = CarDataError::below, .limit = *meta.min, .given = number};
    if (meta.max && number > *meta.max) return {.error = CarDataError::above, .limit = *meta.max, .given = number};
    return {};
}

// The value before it is written: every number in it (a vector's too).
CarDataResult value_fits(const json5::Value& value, const reflect::Member* member) {
    if (value.is_number()) return number_fits(value.number, member);
    if (value.is_array()) {
        for (const auto& item : value.items) {
            if (const auto result = value_fits(item, member); !result.ok()) return result;
        }
    }
    return {};
}

} // namespace

CarDataResult CarDataStore::set(const std::uint64_t car, const formats::WagonDefinition& current, const std::string_view path, const json5::Value& value,
                                const std::string_view by, const bool making) {
    CarDataResult result;
    // The checks on the types alone, before the car gets a copy for nothing.
    const auto wanted = car_data_place(nullptr, path, result);
    if (!wanted.type) return result;
    if (wanted.spawn && !making) return {.error = CarDataError::spawn, .detail = std::string(path)};
    if (wanted.type->kind == reflect::Kind::list || wanted.type->kind == reflect::Kind::structure) return {.error = CarDataError::whole, .detail = std::string(path)};
    if (result = value_fits(value, wanted.member); !result.ok()) return result;
    auto [it, made] = cars_.try_emplace(car);
    auto& kept = it->second;
    if (made) {
        kept.file = std::make_unique<const formats::WagonDefinition>(current);
        kept.own = std::make_unique<formats::WagonDefinition>(current);
    }
    // In the car's own copy: a list's item there is checked here.
    const auto place = car_data_place(kept.own.get(), path, result);
    const auto fail = [&](CarDataResult why) {
        if (made) cars_.erase(it);
        return why;
    };
    if (!place.type) return fail(result);
    // Read as a file's value is: its type, its width.
    reflect::Reading reading;
    json5::Value before = reflect::to_json5(*place.type, place.address);
    reflect::from_json5(*place.type, place.address, value, reading, path);
    if (!reading.issues.empty()) {
        reflect::Reading back;
        reflect::from_json5(*place.type, place.address, before, back, path);
        return fail({.error = CarDataError::value, .detail = reading.issues.front()});
    }
    const std::string name(path);
    const auto at = std::find_if(kept.set.begin(), kept.set.end(), [&](const Car::Field& field) { return field.path == name; });
    if (at == kept.set.end()) {
        kept.set.push_back({.path = name, .value = value, .by = std::string(by)});
    } else {
        at->value = value;
        at->by = std::string(by);
    }
    ++revision_;
    return {};
}

bool CarDataStore::reset(const std::uint64_t car, const std::string_view path) {
    const auto it = cars_.find(car);
    if (it == cars_.end()) return false;
    auto& kept = it->second;
    const auto before = kept.set.size();
    if (path.empty()) kept.set.clear();
    else std::erase_if(kept.set, [&](const Car::Field& field) { return field.path == path; });
    if (kept.set.size() == before) return false;
    // Its copy again from the file, in place (its train reads this address),
    // then what is still set.
    *kept.own = *kept.file;
    for (const auto& field : kept.set) {
        CarDataResult result;
        const auto place = car_data_place(kept.own.get(), field.path, result);
        if (!place.type) continue;
        reflect::Reading reading;
        reflect::from_json5(*place.type, place.address, field.value, reading, field.path);
    }
    ++revision_;
    return true;
}

const formats::WagonDefinition* CarDataStore::definition(const std::uint64_t car) const {
    const auto it = cars_.find(car);
    return it == cars_.end() ? nullptr : it->second.own.get();
}

const formats::WagonDefinition* CarDataStore::file(const std::uint64_t car) const {
    const auto it = cars_.find(car);
    return it == cars_.end() ? nullptr : it->second.file.get();
}

json5::Value CarDataStore::fields(const std::uint64_t car) const {
    auto out = object();
    if (const auto it = cars_.find(car); it != cars_.end()) {
        for (const auto& field : it->second.set) out.members.emplace_back(field.path, field.value);
    }
    return out;
}

json5::Value CarDataStore::sources(const std::uint64_t car) const {
    auto out = object();
    if (const auto it = cars_.find(car); it != cars_.end()) {
        for (const auto& field : it->second.set) {
            if (field.by.empty()) continue;
            json5::Value by;
            by.kind = json5::Kind::string;
            by.string = field.by;
            out.members.emplace_back(field.path, std::move(by));
        }
    }
    return out;
}

std::vector<CarDataStore::Row> CarDataStore::rows(const std::uint64_t car) const {
    std::vector<Row> out;
    const auto it = cars_.find(car);
    if (it == cars_.end()) return out;
    for (const auto& field : it->second.set) {
        Row row{.path = field.path, .by = field.by};
        CarDataResult result;
        if (auto value = get(*it->second.file, field.path, result)) row.file = std::move(*value);
        if (auto value = get(*it->second.own, field.path, result)) row.now = std::move(*value);
        out.push_back(std::move(row));
    }
    return out;
}

json5::Value CarDataStore::save() const {
    auto out = object();
    for (const auto& [car, kept] : cars_) {
        if (kept.set.empty()) continue;
        out.members.emplace_back(std::to_string(car), fields(car));
    }
    return out;
}

void CarDataStore::restore(const std::uint64_t car, const formats::WagonDefinition& current, const json5::Value& fields,
                           std::vector<std::pair<std::string, CarDataResult>>* issues, const json5::Value* sources, const bool making) {
    if (!fields.is_object()) return;
    for (const auto& [name, value] : fields.members) {
        std::string_view by;
        if (sources && sources->is_object()) {
            for (const auto& [path, who] : sources->members) {
                if (path == name && who.is_string()) by = who.string;
            }
        }
        // The car's own copy once it has one: the fields before this one stay.
        const auto* own = definition(car);
        auto result = set(car, own ? *own : current, name, value, by, making);
        if (!result.ok() && issues) issues->emplace_back(name, std::move(result));
    }
}

std::vector<std::uint64_t> CarDataStore::cars() const {
    std::vector<std::uint64_t> out;
    for (const auto& [car, kept] : cars_) {
        if (!kept.set.empty()) out.push_back(car);
    }
    return out;
}

} // namespace openrts::simulation
