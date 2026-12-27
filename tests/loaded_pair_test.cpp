// A car's weight limit from its loaded pair (docs/cargo.md, "A car's weight
// limit"): the pair's name and load, read from the cars' files; a tank filled
// at a rack up to it; MaximumWeight before it; no pair and a pair that is not
// the car full; a crane's cars; loads over the limit (an old save's, a
// consist's). The loaded file's own cargo (docs/cargo.md, "The loaded file's
// own cargo"): how much it is, unloaded at a trestle, a rack, by a crane, the
// car its empty pair after that and loaded again; its mass counted once by
// the programs that know of it and by those that do not. With an
// installation: its cars that get such a limit or have such a cargo, listed.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/cargo.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/industry/destination.hpp>
#include <openrts/net/play.hpp>
#include <openrts/net/world.hpp>
#include <openrts/simulation/cargo.hpp>

#include "test_temp.hpp"

namespace {

using namespace openrts;
using industry::Action;
using simulation::PickupState;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

bool near(const float a, const float b, const float tolerance = 1e-2f) { return std::abs(a - b) <= tolerance; }

// rzFr_Tanker-0007's: 181.8 m³ of Size, 112.4 m³ of it for the load.
constexpr std::array<float, 3> tank_size{3.26f, 4.64f, 12.02f};
constexpr float tank_room = 3.26f * 4.64f * 12.02f * 0.618f;

formats::WagonCargoDescription tank() {
    formats::WagonCargoDescription d;
    d.name = "Tanker";
    d.loading = formats::cargo_liquid | formats::cargo_gas;
    d.capacity = 0.618f;
    return d;
}

const formats::CargoKinds kinds;
const formats::CargoKind& kind(const std::string_view id) { return *kinds.find(id); }

// A rack of 1 m³/s switched on.
simulation::Pickup rack(const std::string& cargo) {
    formats::PickupDescription d;
    d.type = 16;
    d.cargo = cargo;
    d.speed = 100.0f;
    simulation::Pickup pickup(d, kinds);
    (void)pickup.toggle(false);
    (void)pickup.toggle(false);
    return pickup;
}

// Until the rack stops, ten minutes at most; the seconds it took.
int fill(simulation::Pickup& pickup, simulation::CarCargo& car) {
    std::vector<simulation::PickupCar> at{{.cargo = &car, .area = 0, .in_reach = true}};
    int seconds = 0;
    while (seconds < 600 && pickup.state() == PickupState::active) {
        (void)pickup.step(1.0f, at);
        ++seconds;
    }
    return seconds;
}

void names_and_loads() {
    using formats::loaded_pair_load;
    using formats::loaded_pair_name;
    check(loaded_pair_name("rzFr_Tanker-0007e") == "rzFr_Tanker-0007f" && loaded_pair_name("mdd_750_tanker_1_E") == "mdd_750_tanker_1_F", "an empty car's pair");
    check(loaded_pair_name("rzFr_Tanker-0007f").empty() && loaded_pair_name("vl10-1").empty() && loaded_pair_name("e").empty() && loaded_pair_name("").empty(),
          "a loaded car, another, a letter alone: none");
    check(formats::empty_pair_name("rzFr_Tanker-0007f") == "rzFr_Tanker-0007e" && formats::empty_pair_name("rzFr_Tanker-0007e").empty() && formats::empty_pair_name("f").empty(),
          "a loaded car's pair");
    check(near(loaded_pair_load(24000.0f, 92000.0f), 68000.0f) && near(loaded_pair_load(8500.0f, 39000.0f), 30500.0f), "24 t and 92 t: 68 t; a narrow gauge one");
    check(near(loaded_pair_load(32300.0f, 55000.0f), 22700.0f), "a tank for gas, 0.7 of its mass");
    check(loaded_pair_load(62000.0f, 62000.0f) == 0.0f && loaded_pair_load(30000.0f, 24000.0f) == 0.0f, "no heavier: none");
    check(loaded_pair_load(52500.0f, 62500.0f) == 0.0f && loaded_pair_load(21000.0f, 27440.0f) == 0.0f, "a little on it: none");
    check(loaded_pair_load(24000.0f, 92000000.0f) == 0.0f && loaded_pair_load(0.0f, 60000.0f) == 0.0f, "a mass written in kilograms, one not written: none");
}

void files() {
    const auto root = tests::test_temp_folder("openrts_loaded_pair_test");
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    const auto set = root / "TRAINS" / "TRAINSET" / "Tank";
    const auto write = [&](const std::string& file, const std::string& text) {
        std::filesystem::create_directories(set);
        std::ofstream out(set / file, std::ios::binary);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
    };
    const auto wagon = [](const std::string& mass) {
        return "Wagon ( tank\n\tType ( Freight )\n\tSize ( 3.26m 4.64m 12.02m )\n\tMass ( " + mass + " )\n\tTripleValveRatio ( 2.5 )\n)\n";
    };
    write("one-1e.wag", wagon("24t"));
    write("one-1f.wag", wagon("92t"));
    write("lone-1e.wag", wagon("24t"));
    write("same-1e.wag", wagon("62t"));
    write("same-1f.wag", wagon("62t"));
    write("little-1e.wag", wagon("52.5t"));
    write("little-1f.wag", wagon("62.5t"));
    // RTS's companion of the loaded one and openRTS's of the empty one say
    // other masses.
    write("told-1e.wag", wagon("24t"));
    write("told-1e.wag.openrts", "Wagon (\n\tMass ( 25t )\n)\n");
    write("told-1f.wag", wagon("24t"));
    write("told-1f.rtswag", "Wagon (\n\tMass ( 85t )\n)\n");
    // A section lettered "e": the .wag beside it is no pair of its.
    write("loco-1e.eng", wagon("92t") + "Engine ( loco Type ( Electric ) )\n");
    write("loco-1f.wag", wagon("184t"));
    // Loaded and empty of other brake forces and shapes; one of another length.
    write("two-1f.wag", "Wagon ( tank\n\tType ( Freight )\n\tWagonShape ( full.s )\n\tSize ( 3.26m 4.64m 12.02m )\n\tMass ( 92t )\n\tTripleValveRatio ( 2.5 )\n\tMaxBrakeForce ( 34kN )\n\tWheelRadius ( 0.475m )\n)\n");
    write("two-1e.wag", "Wagon ( tank\n\tType ( Freight )\n\tWagonShape ( empty.s )\n\tSize ( 3.26m 4.6m 12.05m )\n\tMass ( 24t )\n\tTripleValveRatio ( 2.5 )\n\tMaxBrakeForce ( 24kN )\n\tWheelRadius ( 0.475m )\n)\n");
    write("long-1f.wag", "Wagon ( tank\n\tType ( Freight )\n\tWagonShape ( full.s )\n\tSize ( 3.26m 4.64m 12.02m )\n\tMass ( 92t )\n\tTripleValveRatio ( 2.5 )\n)\n");
    write("long-1e.wag", "Wagon ( tank\n\tType ( Freight )\n\tWagonShape ( empty.s )\n\tSize ( 3.26m 4.64m 14.02m )\n\tMass ( 24t )\n\tTripleValveRatio ( 2.5 )\n)\n");
    core::Vfs vfs;
    vfs.mount_directory(root);
    vfs.build_index();
    const auto car = [&](const std::string& name, const bool engine = false) {
        auto read = formats::load_wagon(vfs, "Tank", name, engine);
        check(read.ok(), name + ": " + read.error);
        return read;
    };
    check(near(car("one-1e").pair_load, 68000.0f, 1.0f) && near(car("one-1e").mass, 24000.0f, 1.0f), "the pair's load, the car's own mass as it is");
    check(car("one-1f").pair_load == 0.0f, "the loaded one has none");
    check(near(car("one-1f").empty_pair_mass, 24000.0f, 1.0f) && car("one-1e").empty_pair_mass == 0.0f, "and knows what it weighs empty");
    check(car("same-1f").empty_pair_mass == 0.0f && near(car("little-1f").empty_pair_mass, 52500.0f, 1.0f), "a pair no lighter: none; one with a little on it has its tare");
    check(near(car("told-1f").empty_pair_mass, 25000.0f, 1.0f), "the empty one's by its companion");
    check(car("lone-1e").pair_load == 0.0f, "no pair: none");
    check(car("same-1e").pair_load == 0.0f && car("little-1e").pair_load == 0.0f, "a pair that is not the car full: none");
    check(near(car("told-1e").pair_load, 60000.0f, 1.0f), "both masses with their companions': " + std::to_string(car("told-1e").pair_load));
    check(car("loco-1e", true).pair_load == 0.0f, "an engine: none");

    // The loaded one's own cargo and its empty pair's numbers.
    const auto full = car("one-1f"), empty = car("one-1e");
    check(near(full.own_load, 68000.0f, 1.0f) && full.empty_pair && near(full.empty_pair->mass, 24000.0f, 1.0f), "the loaded one carries 68 t of its own");
    check(empty.own_load == 0.0f && !empty.empty_pair && car("same-1f").own_load == 0.0f && car("little-1f").own_load == 0.0f && !car("little-1f").empty_pair,
          "not the empty one, nor one whose pair is no lighter or hardly lighter");
    check(car("loco-1f").own_load == 0.0f, "nor one whose pair is an engine");
    const auto two = car("two-1f");
    const auto loaded = formats::pair_forces(two, false), out = formats::pair_forces(two, true);
    check(near(loaded.max_brake_force, two.brakes.max_brake_force) && two.brakes.max_brake_force > 0.0f, "loaded: its own brake force");
    check(two.empty_pair && near(out.max_brake_force, two.empty_pair->brakes.max_brake_force) && out.max_brake_force < loaded.max_brake_force, "emptied: the empty one's");
    check(formats::empty_pair_fits(two), "one car by size: drawn as the empty one");
    check(car("long-1f").own_load > 0.0f && !formats::empty_pair_fits(car("long-1f")), "another length: its cargo all the same, not its look");
    std::filesystem::remove_all(root, ignored);
}

// A hopper car of the installation's kind: 24 t empty, 92 t loaded, 75 m³.
formats::WagonCargoDescription hopper() {
    formats::WagonCargoDescription d;
    d.name = "Hopper";
    d.loading = formats::cargo_pile | formats::cargo_dump;
    d.capacity = 0.5f;
    d.dump_speed = 5.0f;
    d.dump_max_velocity = 1.0f;
    return d;
}
constexpr std::array<float, 3> hopper_size{3.0f, 4.0f, 12.5f};

simulation::Pickup trestle() {
    formats::PickupDescription d;
    d.type = 13;
    d.speed = 5.0f;
    simulation::Pickup pickup(d, kinds);
    pickup.set_state(PickupState::active);
    return pickup;
}

void own_at_a_trestle() {
    const auto description = hopper();
    simulation::CarCargo car(&description, hopper_size, 0.0f, 68000.0f);
    check(car.loads().size() == 1 && car.own_left() && car.own_left()->cargo == 0 && car.load_mass() == 68000.0f, "68 t on it from the start, nobody said of what");
    check(car.mass_over_file() == 0.0f && near(car.fill_percent(), 100.0f, 0.01f) && !car.emptied(), "it weighs as its file to the kilogram; full");
    check(industry::next_action(car, kinds, Action::load) == Action::unload, "to be unloaded");
    check(car.space_for(kind("coal")) == 0.0f && car.move_bulk(kind("coal"), 5.0f) == 0.0f, "nothing goes on top of it");

    auto point = trestle();
    std::vector<simulation::PickupCar> at{{.cargo = &car, .area = 0, .in_reach = true}};
    for (int i = 0; i < 6; ++i) (void)point.step(1.0f, at);
    const float left = car.load_mass();
    check(left > 30000.0f && left < 50000.0f && near(car.mass_over_file(), left - 68000.0f, 0.5f), "part of it out: " + std::to_string(left));
    check(!car.emptied() && near(car.fill_percent(), left / 680.0f, 0.1f), "the car loaded yet, by what is left");
    check(industry::next_action(car, kinds, Action::load) == Action::unload, "still to be unloaded");
    (void)fill(point, car);
    check(point.state() == PickupState::done && car.empty() && car.emptied(), "the trestle ends by itself");
    check(car.mass_over_file() == -68000.0f && car.fill_percent() == 0.0f, "the car is its empty pair to the kilogram");
    check(industry::next_action(car, kinds, Action::load) == Action::load, "to be loaded");

    // Loaded again as the empty one is.
    check(near(car.mass_limit(), 68000.0f) && near(car.move_bulk(kind("coal"), 500.0f) * kind("coal").density, 68000.0f, 1.0f) == (68000.0f / kind("coal").density <= car.room()),
          "up to the pair's load, or its room");
    check(near(car.mass_over_file(), car.load_mass() - 68000.0f, 0.5f) && !car.own_left(), "by what was poured into it");

    // A WagonType's limit under what the file carries: full, not over it.
    auto weak = hopper();
    weak.maximum_weight = 40000.0f / (3.0f * 4.0f * 12.5f);
    simulation::CarCargo ballast(&weak, hopper_size, 0.0f, 63000.0f);
    check(near(ballast.mass_limit(), 63000.0f, 1.0f) && near(ballast.fill_percent(), 100.0f, 0.01f) && ballast.space_for(kind("coal")) == 0.0f, "63 t in a car of 40: 100 %");

    // One that bears more: full all the same, nothing on top of it.
    auto strong = hopper();
    strong.maximum_weight = 90000.0f / (3.0f * 4.0f * 12.5f);
    simulation::CarCargo grain(&strong, hopper_size, 0.0f, 47000.0f);
    check(grain.name_own_load(&kind("coal")) && near(grain.fill_percent(), 100.0f, 0.01f) && grain.space_for(kind("coal")) == 0.0f
              && grain.move_bulk(kind("coal"), 5.0f) == 0.0f,
          "47 t of coal in a car of 90: full");
    (void)grain.move_bulk(kind("coal"), -500.0f);
    check(grain.emptied() && near(grain.mass_limit(), 90000.0f, 1.0f), "emptied: what its WagonType bears");

    // Too fast for it, as any load.
    simulation::CarCargo fast(&description, hopper_size, 0.0f, 68000.0f);
    std::vector<simulation::PickupCar> passing{{.cargo = &fast, .speed = 3.0f, .area = 0, .in_reach = true}};
    auto other = trestle();
    const auto step = other.step(1.0f, passing);
    check(step.too_fast && fast.mass_over_file() == 0.0f, "too fast over the trestle: nothing falls");
}

void own_at_a_rack() {
    const auto description = tank();
    simulation::CarCargo car(&description, tank_size, 0.0f, 68000.0f);
    // A trestle takes nothing out of a tank car nobody has named the cargo of.
    auto point = trestle();
    std::vector<simulation::PickupCar> at{{.cargo = &car, .area = 0, .in_reach = true}};
    (void)point.step(1.0f, at);
    check(car.mass_over_file() == 0.0f, "a trestle: nothing out of a tank car");
    auto oil = rack("oil");
    check(fill(oil, car) < 3 && car.mass_over_file() == 0.0f, "a rack pours nothing into it");
    (void)oil.toggle(true);
    for (int i = 0; i < 60; ++i) (void)oil.step(1.0f, at);
    const float left = car.load_mass();
    check(left > 0.0f && left < 68000.0f && near(car.mass_over_file(), left - 68000.0f, 0.5f), "drained at it: " + std::to_string(left));
    for (int i = 0; i < 600; ++i) (void)oil.step(1.0f, at);
    check(car.emptied() && car.mass_over_file() == -68000.0f, "to the last of it");
    (void)oil.toggle(false);
    auto again = rack("oil");
    (void)fill(again, car);
    check(near(car.load_mass(), (std::min)(68000.0f, tank_room * kind("oil").density), 5.0f), "and filled again: " + std::to_string(car.load_mass()));
    // A coal loader has nothing to do with a tank car.
    simulation::CarCargo wrong(&description, tank_size, 0.0f, 68000.0f);
    check(!wrong.name_own_load(&kind("coal")) && wrong.name_own_load(&kind("oil")), "its cargo: oil, not coal");
    check(near(wrong.load_mass(), 68000.0f) && wrong.mass_over_file() == 0.0f && wrong.own_left()->cargo == kind("oil").code, "named: the same mass");
    check(wrong.own_left()->volume <= wrong.room() + 1e-3f, "no more of it than the car holds");
}

void own_at_a_crane() {
    formats::WagonCargoDescription flat;
    flat.name = "Flatcar";
    flat.loading = formats::cargo_container | formats::cargo_stack;
    formats::CargoLoadingArea area;
    area.box = {.low = {-1.5f, 1.3f, -9.0f}, .high = {1.5f, 6.0f, 9.0f}};
    flat.areas.push_back(area);
    simulation::CarCargo car(&flat, {3.29f, 2.0f, 14.36f}, 0.0f, 40000.0f);
    formats::CargoObject container;
    container.id = "Container20_6";
    container.loading = formats::cargo_container;
    container.size = formats::CargoBox{.low = {-1.3f, 1.3f, -6.05f}, .high = {1.3f, 3.9f, 6.05f}};
    container.mass = 24000.0f;
    std::string why;
    check(car.place_objects(container, 304, 24000.0f, 1, 0, simulation::CargoPlacement::center, true, &why) == 0 && why == "The car is loaded: unload it first",
          "no container onto what lies there: " + why);
    check(car.own_unloads_at(formats::cargo_container) && !car.own_unloads_at(formats::cargo_pile | formats::cargo_dump), "a crane works it, a trestle does not");
    auto point = trestle();
    std::vector<simulation::PickupCar> at{{.cargo = &car, .area = 1, .in_reach = true}};
    (void)point.step(1.0f, at);
    check(car.mass_over_file() == 0.0f, "a trestle: nothing off a flat car");
    check(car.unload(0) && car.emptied() && car.mass_over_file() == -40000.0f, "taken off at once, whole");
    check(car.place_objects(container, 304, 24000.0f, 1, 0, simulation::CargoPlacement::center, true, &why) == 1 && near(car.mass_over_file(), -16000.0f), "a container instead");
}

// 0x461C's body as openRTS 0.79.0 and 0.80.0 read it: the loads and nothing
// past them; its cars weigh as their files say with the loads on top.
std::optional<float> old_program_mass(const net::ByteView body, const float file_mass) {
    net::WireReader r(body);
    (void)r.u32();
    (void)r.u32();
    if (r.u8() != 'o' || r.u8() != 1 || !r.ok()) return std::nullopt;
    const auto n = r.u32();
    if (!r.ok() || n > 10000) return std::nullopt;
    float mass = file_mass;
    for (std::uint32_t i = 0; i < n && r.ok(); ++i) {
        (void)r.u16();
        (void)r.text_u16();
        (void)r.i32();
        (void)r.f32();
        mass += r.f32();
        (void)r.i32();
        for (int k = 0; k < 6; ++k) (void)r.f32();
    }
    return r.ok() ? std::optional(mass) : std::nullopt;
}

void own_kept_and_sent() {
    const auto description = hopper();
    const auto body = [](const simulation::CarCargo& car) { return net::encode_openrts_car_cargo(net::car_cargo_of(7, 3, car.kept())); };
    const auto received = [&](const net::Bytes& bytes) {
        simulation::CarCargo car(&description, hopper_size, 0.0f, 68000.0f);
        const auto cargo = net::decode_openrts_car_cargo(bytes);
        check(cargo.has_value(), "a body read");
        if (cargo) car.restore(net::car_loads(*cargo));
        return car;
    };
    simulation::CarCargo car(&description, hopper_size, 0.0f, 68000.0f);
    check(net::placement_cargo(car.kept()).empty(), "untouched: nothing in a placement, as before");
    check(received(body(car)).mass_over_file() == 0.0f, "whole, sent and read");
    check(near(old_program_mass(body(car), 92000.0f).value_or(0.0f), 92000.0f), "0.80.0 weighs it 92 t, not 160");

    check(near(car.move_bulk({}, -car.bulk_volume() * 0.25f), -car.room() * 0.25f, 0.01f), "a quarter out");
    auto there = received(body(car));
    check(near(there.load_mass(), 51000.0f, 1.0f) && near(there.mass_over_file(), -17000.0f, 1.0f) && near(there.bulk_volume(), car.bulk_volume(), 0.01f), "three quarters there");
    check(near(old_program_mass(body(car), 92000.0f).value_or(0.0f), 92000.0f), "0.80.0: loaded as its file says");
    check(car.name_own_load(&kind("coal")) && received(body(car)).own_left()->cargo == kind("coal").code && near(received(body(car)).load_mass(), 51000.0f, 1.0f), "with its cargo named");

    car.unload_all();
    check(car.kept().size() == 1 && car.kept().front().own() && car.kept().front().mass == 0.0f, "emptied: said so");
    check(received(body(car)).emptied() && received(body(car)).mass_over_file() == -68000.0f, "and empty there");
    check(near(old_program_mass(body(car), 92000.0f).value_or(0.0f), 92000.0f), "0.80.0: loaded, as before");
    const auto placed = net::placement_cargo(car.kept());
    const auto back = net::placement_loads(placed);
    simulation::CarCargo again(&description, hopper_size, 0.0f, 68000.0f);
    if (back) again.restore(*back);
    check(back && again.emptied(), "a placement keeps it empty");

    // Coal poured into the emptied one: 0.80.0 has it over the file's load,
    // as it does with every load it is told of.
    (void)car.move_bulk(kind("coal"), 20.0f);
    check(near(received(body(car)).load_mass(), 20.0f * kind("coal").density, 1.0f) && received(body(car)).emptied(), "coal in it, its own out");

    // What an older program sends: no word of the file's own cargo.
    const auto old = net::encode_openrts_car_cargo({.train = 7, .car = 3});
    check(received(old).mass_over_file() == 0.0f && received(old).own_left(), "an old program's body: loaded as the file");
    check(received(net::with_own_cargo(old, body(car))).emptied(), "with what the server kept: emptied");
    check(net::with_own_cargo(body(car), old) == body(car) && net::with_own_cargo(old, old) == old, "nothing to add: the body as it is");
    // Another installation's file of that car carries less: the same share.
    auto half = net::car_cargo_of(7, 3, {{.volume = 30.0f, .mass = 30000.0f, .whole = 60000.0f}});
    check(near(received(net::encode_openrts_car_cargo(half)).load_mass(), 34000.0f, 1.0f), "half of this file's");
    half.own->mass = std::nanf("");
    check(received(net::encode_openrts_car_cargo(half)).mass_over_file() == 0.0f, "no number: as the file");
    // Told of a car whose file here has no cargo of its own.
    simulation::CarCargo other(&description, hopper_size, 68000.0f);
    other.restore(net::car_loads(net::car_cargo_of(7, 3, {{.volume = 30.0f, .mass = 30000.0f, .whole = 60000.0f}})));
    check(other.empty() && other.mass_over_file() == 0.0f, "nothing of it on a car that has none");
}

// A train's own cargoes named at once: one kind, the first so many, a mix.
void own_of_a_train() {
    const auto pile = hopper();
    formats::WagonCargoDescription tank;
    tank.loading = formats::cargo_liquid;
    tank.capacity = 0.6f;
    // From the head: a locomotive, a hopper, a tank car, an empty hopper, five hoppers.
    std::vector<simulation::CarCargo> cars;
    const auto fresh = [&] {
        cars.clear();
        cars.emplace_back();
        cars.emplace_back(&pile, hopper_size, 0.0f, 68000.0f);
        cars.emplace_back(&tank, hopper_size, 0.0f, 60000.0f);
        cars.emplace_back(&pile, hopper_size, 68000.0f);
        for (int i = 0; i < 5; ++i) cars.emplace_back(&pile, hopper_size, 0.0f, 68000.0f);
        std::vector<simulation::CarCargo*> own(cars.size());
        for (std::size_t i = 1; i < cars.size(); ++i) own[i] = &cars[i];
        return own;
    };
    const auto name = [&](const simulation::OwnCargoChoice& choice, const std::uint32_t train = 2001) {
        return simulation::name_own_cargoes(fresh(), kinds, choice, train);
    };
    const auto coal = kind("coal").code;
    using Places = std::vector<std::size_t>;
    check(name({}).empty() && name({.cars = 3}).empty() && cars[1].own_left()->cargo == 0, "nothing chosen: not named");
    check(name({.kind = coal}) == Places{1, 4, 5, 6, 7, 8}, "coal in every hopper, not in the tank car");
    check(name({.kind = coal, .cars = 3}) == Places{1, 4, 5}, "in the first three that take it, past those that do not");
    check(cars[5].own_left()->cargo == coal && cars[6].own_left()->cargo == 0 && cars[2].own_left()->cargo == 0 && cars[3].empty(), "the rest not named");
    check(name({.kind = coal, .cars = 500}) == Places{1, 4, 5, 6, 7, 8}, "more than there are: all of them");
    check(name({.kind = 60000}).empty(), "a kind the game does not know");

    const auto mixed = [&](const std::uint32_t train, const std::uint32_t count = 0) {
        check(name({.mixed = true, .cars = count}, train).size() == (count ? count : 7u), "a mix: each loaded car has one");
        std::vector<std::uint16_t> out;
        for (const auto& car : cars) out.push_back(car.own_left() ? car.own_left()->cargo : std::uint16_t{});
        return out;
    };
    const auto first = mixed(2001);
    for (std::size_t i = 1; i < cars.size(); ++i) {
        if (i == 3) continue;
        const auto* got = kinds.find(first[i]);
        check(got && (got->loading & (i == 2 ? formats::cargo_liquid : formats::cargo_pile)) != 0, "car " + std::to_string(i) + ": a kind it takes");
        check(cars[i].mass_over_file() == 0.0f, "its mass as the file has it");
    }
    check(mixed(2001) == first, "the same train, the same cargoes");
    std::set<std::uint16_t> seen;
    bool differ = false;
    for (std::uint32_t train = 2001; train < 2041; ++train) {
        const auto now = mixed(train);
        differ = differ || now != first;
        for (std::size_t i = 4; i < now.size(); ++i) seen.insert(now[i]);
    }
    std::size_t piles = 0;
    for (const auto& k : kinds.all()) piles += (k.loading & formats::cargo_pile) != 0 ? 1 : 0;
    check(differ && seen.size() == piles, "another train, others: " + std::to_string(seen.size()) + " of the " + std::to_string(piles) + " kinds seen");
    const auto two = mixed(2001, 2);
    check(two[1] == first[1] && two[2] == first[2] && two[4] == 0, "a mix on the first two: the same ones there, the rest not named");
}

void own_by_the_file_name() {
    formats::CargoDescriptions types;
    formats::parse_cargo_descriptions(R"(SIMISA@@@@@@@@@@JINX0D0t______

WagonTypes (
	WagonType ( Name ( "Hopper" ) WagonName ( Pattern ( "*Hopper*e.wag" ) ) LoadingType ( PILE ) LoadingType ( DUMP ) Capacity ( 0.5 ) )
)
)", types);
    using simulation::CarCargo;
    if (types.find("My_Hopper-1e.wag")) {
        check(CarCargo::wagon_type(types, "My_Hopper-1f.wag", 68000.0f) == types.find("My_Hopper-1e.wag"), "the loaded one is worked as its empty one");
        check(!CarCargo::wagon_type(types, "My_Hopper-1f.wag", 0.0f) && !CarCargo::wagon_type(types, "My_Tank-1f.wag", 68000.0f), "not without a cargo of its own, nor of no WagonType");
    } else {
        check(false, "the test's RTSCargo.dat not read");
    }
}

void tank_at_a_rack() {
    const auto description = tank();
    simulation::CarCargo car(&description, tank_size, 68000.0f);
    check(near(car.mass_limit(), 68000.0f) && near(car.room(), tank_room, 0.01f), "68 t in 112 m³");
    check(industry::next_action(car, kinds, Action::load) == Action::load, "empty: to be loaded");
    auto water = rack("water");
    std::vector<simulation::PickupCar> at{{.cargo = &car, .area = 0, .in_reach = true}};
    for (int i = 0; i < 40; ++i) (void)water.step(1.0f, at);
    check(near(car.load_mass(), 40000.0f, 5.0f) && near(car.fill_percent(), 40.0f / 68.0f * 100.0f, 0.1f), "40 t: 59 %, by the weight");
    check(industry::next_action(car, kinds, Action::load) == Action::load, "still to be loaded");
    const int more = fill(water, car);
    check(water.state() == PickupState::done && more < 35, "the rack finishes by itself: " + std::to_string(more) + " s more");
    check(near(car.load_mass(), 68000.0f, 1.0f) && near(car.bulk_volume(), 68.0f) && near(car.room(), tank_room, 0.01f), "68 t, the volume as RTS counts it");
    check(near(car.fill_percent(), 100.0f, 0.01f) && car.space_for(kind("water")) < 1e-3f, "100 %, no room");
    check(industry::next_action(car, kinds, Action::load) == Action::unload, "loaded: to be unloaded");

    // A light liquid in a small tank: its volume first, as before.
    auto small = tank();
    small.capacity = 0.412f;
    simulation::CarCargo light(&small, {3.0f, 3.78f, 11.8f}, 67000.0f);
    auto gasoline = rack("gasoline");
    (void)fill(gasoline, light);
    check(gasoline.state() == PickupState::done && near(light.bulk_volume(), light.room(), 0.01f) && light.load_mass() < 40000.0f && near(light.fill_percent(), 100.0f, 0.1f),
          "gasoline: full by the volume");
}

void which_limit() {
    auto description = tank();
    {
        simulation::CarCargo car(&description, tank_size);
        auto water = rack("water");
        (void)fill(water, car);
        check(car.mass_limit() == 0.0f && water.state() == PickupState::done && near(car.load_mass(), tank_room * 1000.0f, 20.0f), "no pair: by the volume, as RTS");
    }
    description.maximum_weight = 300.0f;
    {
        simulation::CarCargo car(&description, tank_size, 68000.0f);
        check(near(car.mass_limit(), 300.0f * 3.26f * 4.64f * 12.02f, 10.0f), "RTSCargo.dat's MaximumWeight before the pair's");
    }
    // A flat car: its pair's load is one cargo of many.
    formats::WagonCargoDescription flat;
    flat.name = "Flatcar";
    flat.loading = formats::cargo_container | formats::cargo_stack;
    formats::CargoLoadingArea area;
    area.box = {.low = {-1.5f, 1.3f, -9.0f}, .high = {1.5f, 6.0f, 9.0f}};
    flat.areas.push_back(area);
    simulation::CarCargo car(&flat, {3.29f, 2.0f, 14.36f}, 12000.0f);
    formats::CargoObject container;
    container.id = "Container20_6";
    container.loading = formats::cargo_container;
    container.size = formats::CargoBox{.low = {-1.3f, 1.3f, -6.05f}, .high = {1.3f, 3.9f, 6.05f}};
    container.mass = 24000.0f;
    std::string why;
    check(car.mass_limit() == 0.0f && car.place_objects(container, 304, 24000.0f, 1, 0, simulation::CargoPlacement::center, true, &why) == 1,
          "a crane's car: no limit by its pair: " + why);
    check(simulation::CarCargo(nullptr, tank_size, 68000.0f).mass_limit() == 0.0f, "a car with no loading: none");
    // A crane's object for tank cars, as the installation's ammonia.
    formats::CargoObject ammonia;
    ammonia.id = "ammiak";
    ammonia.loading = formats::cargo_liquid;
    ammonia.size = formats::CargoBox{.low = {-0.1f, -0.1f, -0.1f}, .high = {0.1f, 0.1f, 0.1f}};
    ammonia.mass = 57500.0f;
    const auto liquids = tank();
    simulation::CarCargo large(&liquids, tank_size, 68000.0f), little(&liquids, tank_size, 40700.0f);
    check(large.place_objects(ammonia, 0, 57500.0f, 1, 0, simulation::CargoPlacement::center, true, &why) == 1, "57.5 t into a tank of 68: " + why);
    check(little.place_objects(ammonia, 0, 57500.0f, 1, 0, simulation::CargoPlacement::center, true, &why) == 0 && little.empty(), "not into one of 40.7");
}

// Water poured before the limit was known: a save's, a placement's, what an
// older openRTS sends.
void loaded_over_it() {
    const auto description = tank();
    simulation::CarCargo before(&description, tank_size);
    check(near(before.move_bulk(kind("water"), 90.71f), 90.71f), "90.7 t of water poured without the limit");
    auto kept = net::placement_loads(net::placement_cargo(before.loads()));
    check(kept && kept->size() == 1, "kept as a placement keeps it");
    if (!kept) return;
    simulation::CarCargo car(&description, tank_size, 68000.0f);
    car.restore(std::move(*kept));
    check(near(car.load_mass(), 90710.0f, 1.0f) && near(car.bulk_volume(), 90.71f), "nothing of it lost");
    check(near(car.fill_percent(), 90.71f / 68.0f * 100.0f, 0.1f), "133 %: over its limit");
    check(car.space_for(kind("water")) == 0.0f && car.move_bulk(kind("water"), 5.0f) == 0.0f, "nothing more goes in");
    check(industry::next_action(car, kinds, Action::load) == Action::unload, "it is loaded");
    auto water = rack("water");
    check(fill(water, car) < 5 && water.state() == PickupState::done && near(car.load_mass(), 90710.0f, 1.0f), "a rack leaves it as it is");
    // Drained under the limit, it is filled to it.
    (void)water.toggle(true);
    std::vector<simulation::PickupCar> at{{.cargo = &car, .area = 0, .in_reach = true}};
    for (int i = 0; i < 30; ++i) (void)water.step(1.0f, at);
    check(near(car.load_mass(), 60710.0f, 10.0f), "drained: " + std::to_string(car.load_mass()));
    auto again = rack("water");
    (void)fill(again, car);
    check(again.state() == PickupState::done && near(car.load_mass(), 68000.0f, 1.0f), "and filled to 68 t");

    simulation::CarCargo made(&description, tank_size, 68000.0f);
    const auto load = made.take_consist_load({.mass = 90000.0f, .volume = 90.0f, .cargo_type = "water"}, kinds, {});
    check(load && near(made.load_mass(), 90000.0f, 1.0f), "a consist's own load over it: kept, as RTS weighs it");
}

// The installation's cars whose limit is their pair's.
void content(const std::string& root_text) {
    core::Vfs vfs;
    const auto root = core::utf8_path(root_text);
    core::mount_installation(vfs, root, core::load_installation_config(root));
    const auto descriptions = formats::load_cargo_descriptions(vfs);
    std::size_t listed = 0;
    for (const auto& folder : vfs.list(*core::VirtualPath::parse("TRAINS/TRAINSET"))) {
        if (!folder.directory) continue;
        const std::string folder_name(folder.path.filename());
        for (const auto& entry : vfs.list(folder.path)) {
            const std::string file(entry.path.filename());
            if (entry.directory || file.size() < 6 || core::fold_case(file.substr(file.size() - 5)) != core::fold_case("e.wag")) continue;
            const auto* description = descriptions.find(file);
            if (!description || description->maximum_weight > 0.0f) continue;
            const auto name = file.substr(0, file.size() - 4);
            const auto car = formats::load_wagon(vfs, folder_name, name, false);
            if (!car.ok()) continue;
            const simulation::CarCargo cargo(description, {car.width, car.height, car.length}, car.pair_load);
            const float limit = cargo.mass_limit();
            if (limit <= 0.0f) continue;
            ++listed;
            std::printf("  %s/%s: %.1f t, %.1f t in %.1f m3\n", folder_name.c_str(), name.c_str(), car.mass / 1000.0f, limit / 1000.0f, cargo.room());
            check(limit >= car.mass * 0.5f && limit <= car.mass * 5.0f, name + ": a load of a full car");
        }
    }
    std::printf("%zu cars limited by their loaded pair\n", listed);
    // And the loaded ones with a cargo of their own.
    std::size_t own = 0, untyped = 0, looks = 0;
    for (const auto& folder : vfs.list(*core::VirtualPath::parse("TRAINS/TRAINSET"))) {
        if (!folder.directory) continue;
        const std::string folder_name(folder.path.filename());
        for (const auto& entry : vfs.list(folder.path)) {
            const std::string file(entry.path.filename());
            if (entry.directory || file.size() < 6 || core::fold_case(file.substr(file.size() - 5)) != core::fold_case("f.wag")) continue;
            const auto name = file.substr(0, file.size() - 4);
            const auto car = formats::load_wagon(vfs, folder_name, name, false);
            if (!car.ok() || car.own_load <= 0.0f) continue;
            const auto cargo = simulation::CarCargo::of(descriptions, file, car);
            if (!cargo.loadable()) {
                ++untyped;
                std::printf("  %s/%s: %.1f t, no WagonType\n", folder_name.c_str(), name.c_str(), car.own_load / 1000.0f);
                continue;
            }
            ++own;
            looks += formats::empty_pair_fits(car) ? 1 : 0;
            check(cargo.mass_over_file() == 0.0f && cargo.own_left() != nullptr, name + ": weighs as its file");
            std::printf("  %s/%s: %.1f t of its own, %s, %.0f %%, %.1f m3%s\n", folder_name.c_str(), name.c_str(), car.own_load / 1000.0f,
                        cargo.description()->name.c_str(), cargo.fill_percent(), cargo.room(), formats::empty_pair_fits(car) ? "" : ", another size");
        }
    }
    std::printf("%zu loaded cars with a cargo of their own, %zu drawn as their empty pairs once it is out, %zu of no WagonType\n", own, looks, untyped);
    const std::vector<std::pair<std::string, float>> known{{"RTSFr_Tanker/rzFr_Tanker-0007e", 68000.0f}, {"zdsFr_Tanker/zdsFr_Tanker-0003e", 40700.0f}, {"zdsFr_Tanker/zdsFr_Tanker-0006e", 22700.0f}};
    for (const auto& [car, limit] : known) {
        const auto slash = car.find('/');
        const auto folder = car.substr(0, slash), name = car.substr(slash + 1);
        if (!vfs.exists(formats::wagon_path(folder, name, false))) continue;
        const auto read = formats::load_wagon(vfs, folder, name, false);
        check(near(read.pair_load, limit, 1.0f), car + ": " + std::to_string(read.pair_load));
    }
}

} // namespace

int main(int argc, char* argv[]) {
    core::Utf8CommandLine command_line(argc, argv);
    if (argc > 1) {
        content(argv[1]);
    } else {
        names_and_loads();
        files();
        tank_at_a_rack();
        which_limit();
        loaded_over_it();
        own_at_a_trestle();
        own_at_a_rack();
        own_at_a_crane();
        own_kept_and_sent();
        own_by_the_file_name();
    own_of_a_train();
    }
    if (failures == 0) std::cout << "loaded pair: ok\n";
    return failures == 0 ? 0 : 1;
}
