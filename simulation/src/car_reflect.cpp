// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The cars' components described for the reflection (docs/scripting.md,
// "The reflection"; docs/car-architecture.md): one description the files,
// later the network's replicated fields, the inspector and the Luau handles
// use. The labels and units are English; each has its Russian
// (ui/src/text_fields.cpp, checked by openrts.scene).

#include <openrts/reflect/reflect.hpp>
#include <openrts/simulation/car_components.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/simulation/train_lights.hpp>

namespace openrts::simulation {

void describe(reflect::Type<CarDoor>& type) {
    type.name("CarDoor");
    type.field("name", &CarDoor::name, {.label = "Name"});
    type.field("index", &CarDoor::index, {.label = "Index in the shape's doors", .internal = true});
    type.field("group", &CarDoor::group, {.label = "Side (GlobalID)"});
    type.field("time", &CarDoor::time, {.label = "Opening time", .unit = "s", .min = 0.0});
    type.field("open", &CarDoor::open, {.label = "How far open", .min = 0.0, .max = 1.0});
    type.field("wanted", &CarDoor::wanted, {.label = "Wanted from outside"});
}

void describe(reflect::Type<CarDoors>& type) {
    type.name("CarDoors");
    type.field("doors", &CarDoors::doors, {.label = "Doors"});
    type.field("groups", &CarDoors::groups, {.label = "Sides of all doors (GlobalID)"});
    type.field("groups_open", &CarDoors::groups_open, {.label = "Sides sent open"});
}

void describe(reflect::Type<LightRunner>& type) {
    type.name("LightRunner");
    type.field("level", &LightRunner::level, {.label = "Level", .min = 0.0, .max = 1.0});
    type.field("clock", &LightRunner::clock, {.label = "Time in its states", .unit = "s"});
    type.field("state", &LightRunner::state, {.label = "State shown", .internal = true});
}

void describe(reflect::Type<CarLights>& type) {
    type.name("CarLights");
    type.field("runners", &CarLights::runners, {.label = "Lights"});
    type.field("lit", &CarLights::lit, {.label = "Wanted on"});
    type.field("sent", &CarLights::sent, {.label = "Sent on"});
}

void describe(reflect::Type<CarPantographs>& type) {
    type.name("CarPantographs");
    type.field("wanted", &CarPantographs::wanted, {.label = "Wanted up"});
    type.field("heard", &CarPantographs::heard, {.label = "Up as the sounds knew them"});
    type.field("sent", &CarPantographs::sent, {.label = "Sent up"});
    type.field("rise", &CarPantographs::rise, {.label = "Risen", .min = 0.0, .max = 1.0});
}

void describe(reflect::Type<CarComponents>& type) {
    type.name("CarComponents");
    type.field("doors", &CarComponents::doors, {.label = "Doors"});
    type.field("lights", &CarComponents::lights, {.label = "Lights"});
    type.field("pantographs", &CarComponents::pantographs, {.label = "Pantographs"});
}

void describe(reflect::Type<CarLoad>& type) {
    type.name("CarLoad");
    type.field("cargo", &CarLoad::cargo, {.label = "Cargo code"});
    type.field("object", &CarLoad::object, {.label = "Cargo object"});
    type.field("area", &CarLoad::area, {.label = "Loading area"});
    type.field("volume", &CarLoad::volume, {.label = "Volume", .unit = "m³", .min = 0.0});
    type.field("mass", &CarLoad::mass, {.label = "Mass", .unit = "kg", .min = 0.0});
    type.field("count", &CarLoad::count, {.label = "Count", .min = 1.0});
    type.field("position", &CarLoad::position, {.label = "Position", .unit = "m"});
    type.field("extent", &CarLoad::extent, {.label = "Size of one", .unit = "m"});
    type.field("whole", &CarLoad::whole, {.label = "The loaded file's own cargo, all of it", .unit = "kg", .min = 0.0});
}

void describe(reflect::Type<CarCargo>& type) {
    type.name("CarCargo");
    type.property("loads", &CarCargo::kept, &CarCargo::restore, {.label = "Loads"});
    type.property("loadable", &CarCargo::loadable, {.label = "Loadable"});
    type.property("fill_percent", &CarCargo::fill_percent, {.label = "Filled", .unit = "%"});
    type.property("load_mass", &CarCargo::load_mass, {.label = "Load mass", .unit = "kg"});
    type.property("mass_limit", &CarCargo::mass_limit, {.label = "Mass limit", .unit = "kg"});
}

} // namespace openrts::simulation
