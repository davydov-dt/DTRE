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
    type.field("type", &Coupling::type, {.min = 0.0, .max = 3.0});
    type.field("rigid", &Coupling::rigid);
    type.field("stiffness_tension", &Coupling::stiffness_tension, {.unit = "N/m", .min = 0.0});
    type.field("stiffness_compression", &Coupling::stiffness_compression, {.unit = "N/m", .min = 0.0});
    type.field("damping_tension", &Coupling::damping_tension, {.min = 0.0});
    type.field("damping_compression", &Coupling::damping_compression, {.min = 0.0});
    type.field("break_tension", &Coupling::break_tension, {.unit = "N", .min = 0.0});
    type.field("break_compression", &Coupling::break_compression, {.unit = "N", .min = 0.0});
    type.field("r0_tension", &Coupling::r0_tension, {.unit = "m", .min = 0.0});
    type.field("r0_compression", &Coupling::r0_compression, {.unit = "m", .min = 0.0});
    type.field("velocity", &Coupling::velocity, {.unit = "m/s", .min = 0.0});
}

void describe(reflect::Type<Friction>& type) {
    type.name("FrictionData");
    type.field("c1", &Friction::c1, {.min = 0.0});
    type.field("e1", &Friction::e1);
    type.field("transition", &Friction::transition, {.unit = "m/s", .min = 0.0});
    type.field("c2", &Friction::c2, {.min = 0.0});
    type.field("e2", &Friction::e2);
}

void describe(reflect::Type<BrakeEquipment>& type) {
    type.name("BrakeData");
    type.field("equipment", &BrakeEquipment::equipment, {.spawn = true});
    type.field("system", &BrakeEquipment::system, {.spawn = true});
    type.field("max_handbrake_force", &BrakeEquipment::max_handbrake_force, {.unit = "N", .min = 0.0});
    type.field("max_brake_force", &BrakeEquipment::max_brake_force, {.unit = "N", .min = 0.0});
    type.field("triple_valve_ratio", &BrakeEquipment::triple_valve_ratio, {.min = 0.0});
    type.field("max_release_rate", &BrakeEquipment::max_release_rate, {.unit = "atm/s", .min = 0.0});
    type.field("max_application_rate", &BrakeEquipment::max_application_rate, {.unit = "atm/s", .min = 0.0});
    type.field("max_auxiliary_charging_rate", &BrakeEquipment::max_auxiliary_charging_rate, {.unit = "atm/s", .min = 0.0});
    type.field("cylinder_pressure_for_max_force", &BrakeEquipment::cylinder_pressure_for_max_force, {.unit = "atm", .min = 0.0});
    type.field("train_pipe_leak_rate", &BrakeEquipment::train_pipe_leak_rate, {.unit = "atm/s", .min = 0.0});
    type.choice("shoe", &BrakeEquipment::shoe,
                {{BrakeShoe::unknown, "unknown"},
                 {BrakeShoe::cast_iron, "cast_iron"},
                 {BrakeShoe::composite, "composite"},
                 {BrakeShoe::disc, "disc"},
                 {BrakeShoe::wood, "wood"}},
                {.spawn = true});
    type.field("realistic_brake_force", &BrakeEquipment::realistic_brake_force, {.unit = "N", .min = 0.0});
    type.choice("distributor", &BrakeEquipment::distributor,
                {{BrakeDistributor::inferred, "inferred"},
                 {BrakeDistributor::vr483, "483"},
                 {BrakeDistributor::vr292, "292"},
                 {BrakeDistributor::evr305, "305-000"},
                 {BrakeDistributor::evr305_001, "305-001"}},
                {.spawn = true});
    type.field("sensor418", &BrakeEquipment::sensor418, {.spawn = true});
    type.field("empty_mass", &BrakeEquipment::empty_mass, {.unit = "kg", .min = 0.0});
    type.field("freight_full_mass", &BrakeEquipment::freight_full_mass, {.unit = "kg", .min = 0.0});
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
    type.field("min_voltage", &LineVoltageRange::min_voltage, {.unit = "V", .min = 0.0});
    type.field("max_voltage", &LineVoltageRange::max_voltage, {.unit = "V", .min = 0.0});
    type.field("min_frequency", &LineVoltageRange::min_frequency, {.unit = "Hz", .min = 0.0});
    type.field("max_frequency", &LineVoltageRange::max_frequency, {.unit = "Hz", .min = 0.0});
}

void describe(reflect::Type<EngineDefinition>& type) {
    type.name("EngineData");
    type.choice("kind", &EngineDefinition::kind,
                {{EngineKind::electric, "electric"}, {EngineKind::diesel, "diesel"}, {EngineKind::steam, "steam"}, {EngineKind::unknown, "unknown"}},
                {.spawn = true});
    type.field("max_power", &EngineDefinition::max_power, {.min = 0.0}); // W
    type.field("max_force", &EngineDefinition::max_force, {.unit = "N", .min = 0.0});
    type.field("max_continuous_force", &EngineDefinition::max_continuous_force, {.unit = "N", .min = 0.0});
    type.field("max_velocity", &EngineDefinition::max_velocity, {.unit = "m/s", .min = 0.0});
    type.field("max_current", &EngineDefinition::max_current, {.unit = "A", .min = 0.0});
    type.field("sanding_speed", &EngineDefinition::sanding_speed, {.unit = "m/s", .min = 0.0});
    type.field("max_sanding_time", &EngineDefinition::max_sanding_time, {.unit = "s", .min = -1.0}); // -1: no limit
    type.field("max_diesel_level", &EngineDefinition::max_diesel_level, {.unit = "l", .min = -1.0}); // -1: not given
    // The pneumatics of parts builds its 395's reservoir of this volume once.
    type.field("main_reservoir_volume", &EngineDefinition::main_reservoir_volume, {.min = 0.0, .spawn = true});
    type.field("main_reservoir_max", &EngineDefinition::main_reservoir_max, {.unit = "atm", .min = 0.0});
    type.field("compressor_restart", &EngineDefinition::compressor_restart, {.unit = "atm", .min = 0.0});
    type.field("compressor_capacity", &EngineDefinition::compressor_capacity, {.min = 0.0});
    type.field("dynamic_brake_max_force", &EngineDefinition::dynamic_brake_max_force, {.unit = "N", .min = 0.0});
    type.field("throttle_notches", &EngineDefinition::throttle_notches, {.spawn = true});
    type.field("series", &EngineDefinition::series, {.spawn = true});
    type.field("num_engines", &EngineDefinition::num_engines, {.spawn = true});
    type.field("num_axles", &EngineDefinition::num_axles, {.spawn = true});
    type.field("max_slaves", &EngineDefinition::max_slaves, {.spawn = true});
    type.field("sme_cable", &EngineDefinition::sme_cable, {.spawn = true});
    type.field("hv_bus", &EngineDefinition::hv_bus, {.spawn = true});
    type.field("exclude_pantographs", &EngineDefinition::exclude_pantographs, {.spawn = true});
    type.field("always_use_panto", &EngineDefinition::always_use_panto, {.spawn = true});
    type.field("lower_panto_on_stop", &EngineDefinition::lower_panto_on_stop, {.spawn = true});
    type.field("raise_second_panto_below", &EngineDefinition::raise_second_panto_below, {.unit = "m/s", .min = 0.0});
    type.field("line_current_cooling", &EngineDefinition::line_current_cooling);
    type.field("line_voltages", &EngineDefinition::line_voltages, {.spawn = true});
    type.field("max_line_current", &EngineDefinition::max_line_current, {.unit = "A", .min = 0.0});
    type.field("max_line_current_burn_time", &EngineDefinition::max_line_current_burn_time, {.unit = "s", .min = 0.0});
    // The engine's own: what runs the locomotive (a legacy DLL, a train
    // plugin) and its cab are files of the pack, not the mods' to point
    // elsewhere.
    type.field("library_module", &EngineDefinition::library_module, {.internal = true, .spawn = true});
    type.field("library_param", &EngineDefinition::library_param, {.internal = true, .spawn = true});
    type.field("train_plugin", &EngineDefinition::train_plugin, {.internal = true, .spawn = true});
    type.field("cab_view", &EngineDefinition::cab_view, {.internal = true, .spawn = true});
    type.field("cabin", &EngineDefinition::cabin, {.internal = true, .spawn = true});
    type.field("cabin_param", &EngineDefinition::cabin_param, {.internal = true, .spawn = true});
    type.field("variable_stack", &EngineDefinition::variable_stack, {.internal = true, .spawn = true});
}

void describe(reflect::Type<WagonDefinition>& type) {
    type.name("CarData");
    type.field("name", &WagonDefinition::name, {.spawn = true});
    type.field("display_name", &WagonDefinition::display_name, {.spawn = true});
    type.choice("kind", &WagonDefinition::kind,
                {{WagonKind::freight, "freight"},
                 {WagonKind::passenger, "passenger"},
                 {WagonKind::engine, "engine"},
                 {WagonKind::tender, "tender"},
                 {WagonKind::unknown, "unknown"}},
                {.spawn = true});
    type.field("shape", &WagonDefinition::shape, {.asset = "model", .spawn = true});
    type.field("freight_shape", &WagonDefinition::freight_shape, {.asset = "model", .spawn = true});
    type.field("width", &WagonDefinition::width, {.unit = "m", .min = 0.0, .spawn = true});
    type.field("height", &WagonDefinition::height, {.unit = "m", .min = 0.0, .spawn = true});
    type.field("length", &WagonDefinition::length, {.unit = "m", .min = 0.0, .spawn = true});
    type.field("mass", &WagonDefinition::mass, {.unit = "kg", .min = 1.0});
    type.field("wheel_radius", &WagonDefinition::wheel_radius, {.unit = "m", .min = 0.0});
    type.field("wheels", &WagonDefinition::wheels, {.spawn = true});
    type.field("couplings", &WagonDefinition::couplings);
    type.field("friction", &WagonDefinition::friction);
    type.field("adhesion", &WagonDefinition::adhesion, {.min = 0.0});
    type.field("pantograph_raise_time", &WagonDefinition::pantograph_raise_time, {.unit = "s", .min = 0.0});
    type.field("passenger_capacity", &WagonDefinition::passenger_capacity, {.min = 0.0, .spawn = true});
    type.choice("draft_gear", &WagonDefinition::draft_gear,
                {{DraftGear::file, "file"}, {DraftGear::sh1tm, "sh1tm"}, {DraftGear::r2p, "r2p"}, {DraftGear::r5p, "r5p"}, {DraftGear::passenger, "passenger"}});
    type.field("derail_rail_height", &WagonDefinition::derail_rail_height, {.min = 0.0});
    type.field("derail_rail_force", &WagonDefinition::derail_rail_force, {.unit = "N", .min = 0.0});
    type.field("derail_buffer_force", &WagonDefinition::derail_buffer_force, {.unit = "N", .min = 0.0});
    type.field("frame_spring_stiffness", &WagonDefinition::frame_spring_stiffness, {.min = 0.0, .spawn = true});
    type.field("frame_spring_damping", &WagonDefinition::frame_spring_damping, {.min = 0.0, .spawn = true});
    type.field("brakes", &WagonDefinition::brakes);
    type.field("sound", &WagonDefinition::sound, {.asset = "sound", .spawn = true});
    type.field("cab_sound", &WagonDefinition::cab_sound, {.asset = "sound", .spawn = true});
    type.field("interior", &WagonDefinition::interior, {.asset = "model", .spawn = true});
    type.field("interior_flipped", &WagonDefinition::interior_flipped, {.spawn = true});
    type.field("interior_sound", &WagonDefinition::interior_sound, {.asset = "sound", .spawn = true});
    type.field("lights", &WagonDefinition::lights, {.spawn = true});
    type.field("sme_cable", &WagonDefinition::sme_cable, {.spawn = true});
    type.field("hv_bus", &WagonDefinition::hv_bus, {.spawn = true});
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
