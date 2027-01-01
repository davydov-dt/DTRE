// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A car's data (docs/mods-api.md §6.5, "A car's data"): what its .wag or
// .eng gives (formats/rolling_stock.hpp) described once by the reflection,
// and each car's own values over its file's.
//
// The description ("CarData" for the car, "EngineData" for its engine) is
// what the mods read and write by a path ("brakes.max_brake_force",
// "engine.max_power", "couplings.2.break_tension") and what the consist's
// editor will show. A field is one of:
//   - set at any time (its mass, its brakes' numbers, its engine's power):
//     the simulation reads it from the car's definition at every step;
//   - Meta::spawn: it shapes the car as it is made (its length, its model,
//     its axles, its lamps and sounds), read at any time, set only then;
//   - Meta::internal: the engine's own (a legacy DLL's module, a plugin's
//     file), never the mods'.
//
// CarDataStore keeps the cars' own values by their lasting numbers
// (WagonId). A car with none reads its file's definition, shared by every
// car of that file; with the first value set it gets a copy of its own,
// and its train is pointed to the copy (Train::set_car_definition): the
// simulation's code is the same, only where it reads the value from
// differs.

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/json5.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/reflect/reflect.hpp>

namespace openrts::formats {

void describe(reflect::Type<Coupling>& type);
void describe(reflect::Type<Friction>& type);
void describe(reflect::Type<BrakeEquipment>& type);
void describe(reflect::Type<CarPlace>& type);
void describe(reflect::Type<CarAttach>& type);
void describe(reflect::Type<LightState>& type);
void describe(reflect::Type<LightDefinition>& type);
void describe(reflect::Type<LineVoltageRange>& type);
void describe(reflect::Type<EngineDefinition>& type); // "EngineData"
void describe(reflect::Type<WagonDefinition>& type);  // "CarData"

} // namespace openrts::formats

namespace openrts::simulation {

// Why a car's value was not read or set.
enum class CarDataError : std::uint8_t {
    none,
    path,     // no such field (`detail` says where the path ends)
    engine,   // "engine. ..." of a car with no engine
    internal, // the engine's own
    spawn,    // set only as the car is made
    whole,    // a list or a structure: its values are set one by one
    value,    // not of the field's type (`detail`: what it takes)
    finite,   // a number that is not finite (NaN, an infinity)
    below,    // under the field's least (`limit`; `given`)
    above,    // over the field's most (`limit`; `given`)
};

struct CarDataResult {
    CarDataError error = CarDataError::none;
    std::string detail;
    double limit{}, given{};
    [[nodiscard]] bool ok() const noexcept { return error == CarDataError::none; }
};

// The field a path names, in `definition` (null: the types only). The path
// is in the files' names (snake_case), "engine." first for the engine's.
[[nodiscard]] reflect::Place car_data_place(formats::WagonDefinition* definition, std::string_view path, CarDataResult& result);

class CarDataStore {
public:
    // The value at `path` as the car has it now (its own when set, else its
    // file's), as JSON5. `definition`: the car's definition as its train has
    // it (the file's, or the car's own copy).
    [[nodiscard]] static std::optional<core::json5::Value> get(const formats::WagonDefinition& definition, std::string_view path,
                                                               CarDataResult& result);

    // Sets the car's own value. `current`: the definition its train has for
    // it now. Done: definition(car) is what its train is to read from now.
    // The value is checked first: its type, a number finite and within the
    // field's least and most, a list's item there. `by`: who set it (a mod's
    // id; empty: a saved placement). `making`: the car is being made (its
    // train is not built yet), so its Spawn fields are set too.
    CarDataResult set(std::uint64_t car, const formats::WagonDefinition& current, std::string_view path, const core::json5::Value& value,
                      std::string_view by = {}, bool making = false);
    // Back to its file's value (`path` empty: every field). False: the car
    // had none set there.
    bool reset(std::uint64_t car, std::string_view path);

    // The car's own definition; null while it never had a value set.
    [[nodiscard]] const formats::WagonDefinition* definition(std::uint64_t car) const;
    // The file's definition of a car that has its own (null: it has none).
    [[nodiscard]] const formats::WagonDefinition* file(std::uint64_t car) const;

    // What is set for the car: { "mass": 61000, "brakes.max_brake_force":
    // 90000 }, in the order set; an empty object: nothing. For a save and
    // for the players.
    [[nodiscard]] core::json5::Value fields(std::uint64_t car) const;
    // Who set them: { "mass": "car_tuning" }; a field with nobody named (a
    // saved placement's) is left out.
    [[nodiscard]] core::json5::Value sources(std::uint64_t car) const;
    // The same for a person to read: each field set, its file's value, the
    // one in force and who set it.
    struct Row {
        std::string path;
        core::json5::Value file, now;
        std::string by;
    };
    [[nodiscard]] std::vector<Row> rows(std::uint64_t car) const;
    // Every car's, by its number: { "4711": { ... } }.
    [[nodiscard]] core::json5::Value save() const;
    // A saved car's fields set again over `current` (a value that no longer
    // fits is left out, its path and why told in `issues`). `sources`: who
    // set them (sources()), null nobody named. `making` as set()'s.
    void restore(std::uint64_t car, const formats::WagonDefinition& current, const core::json5::Value& fields,
                 std::vector<std::pair<std::string, CarDataResult>>* issues = nullptr, const core::json5::Value* sources = nullptr, bool making = false);
    // The car is no more (its number may be given again): nothing is kept
    // of it. Only when no train reads its copy.
    void forget(std::uint64_t car) { cars_.erase(car); }
    // The cars that have values set.
    [[nodiscard]] std::vector<std::uint64_t> cars() const;
    // Counts every change (what the players are sent again by).
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

private:
    struct Car {
        // A copy of the file's as the car was first set (reset() goes back
        // to it): the viewer frees a train's definitions when it is taken
        // off (TrainView::release_stock, 2026-12-21), and a network game's
        // train comes back with new ones.
        std::unique_ptr<const formats::WagonDefinition> file;
        // Its address stays while the store lives: the car's train reads it.
        std::unique_ptr<formats::WagonDefinition> own;
        struct Field {
            std::string path;
            core::json5::Value value;
            std::string by;
        };
        std::vector<Field> set;
    };
    std::map<std::uint64_t, Car> cars_;
    std::uint64_t revision_ = 0;
};

} // namespace openrts::simulation
