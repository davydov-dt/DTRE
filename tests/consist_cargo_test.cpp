// A car loaded from the start (docs/cargo.md, "Loaded from the start"): a
// consist's FreightAnim that names a cargo becomes the car's ordinary load,
// worked at the pickups; one that names none stays fastened. And the loads a
// placement keeps ("cargo" line), written and read back.

#include <array>
#include <cmath>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <openrts/formats/cargo.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/net/placement.hpp>
#include <openrts/net/world.hpp>
#include <openrts/simulation/cargo.hpp>

namespace {

using namespace openrts;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

bool near(const float a, const float b, const float tolerance = 1e-2f) { return std::abs(a - b) <= tolerance; }

formats::CargoLoadingArea area(const std::array<float, 3> low, const std::array<float, 3> high) {
    formats::CargoLoadingArea a;
    a.box = {.low = low, .high = high};
    return a;
}

// A box of 3 x 2 x 12 m = 72 m³; the car's Size 3.2 x 4 x 14 m, 53.76 t.
formats::WagonCargoDescription gondola() {
    formats::WagonCargoDescription d;
    d.name = "Gondola";
    d.loading = formats::cargo_pile | formats::cargo_container;
    d.areas.push_back(area({-1.5f, 1.3f, -6.0f}, {1.5f, 3.3f, 6.0f}));
    d.maximum_weight = 300.0f;
    return d;
}

constexpr std::array<float, 3> car_size{3.2f, 4.0f, 14.0f};

// The FreightAnim blocks of a car's consist entry, as the .con writes them.
std::vector<formats::ConsistFreight> freight(const std::string& blocks) {
    const auto consist = formats::parse_consist("SIMISA@@@@@@@@@@JINX0D0t______\nTrain ( TrainCfg ( \"c\"\n    Wagon ( UiD ( 1 ) WagonData ( gondola_e gondola )\n"
                                                + blocks + "\n    )\n) )\n");
    check(consist.ok() && consist.entries.size() == 1, "the consist reads: " + consist.error);
    return consist.ok() && consist.entries.size() == 1 ? consist.entries[0].freight : std::vector<formats::ConsistFreight>{};
}

formats::ConsistFreight one(const std::string& fields) {
    const auto read = freight("FreightAnim ( " + fields + " )");
    check(read.size() == 1, "one FreightAnim: " + fields);
    return read.empty() ? formats::ConsistFreight{} : read.front();
}

std::vector<formats::CargoObject> objects() {
    formats::CargoObject container;
    container.id = "Container1_1";
    container.name = "Container 1_1 loaded";
    container.loading = formats::cargo_container;
    container.shape = "t_container1_1.s";
    container.size = formats::CargoBox{.low = {-1.3f, 0.2f, -2.0f}, .high = {1.3f, 1.8f, 3.0f}}; // its origin off its middle
    container.mass = 20000.0f;
    formats::CargoObject crate;
    crate.id = "Crate";
    crate.loading = formats::cargo_box;
    crate.size = formats::CargoBox{.low = {-0.5f, 0.0f, -0.5f}, .high = {0.5f, 1.0f, 0.5f}};
    crate.mass = 500.0f;
    return {container, crate};
}

void parsing() {
    const auto f = one("FreightAnimShape ( \"box.s\" 1 ) FreightAnimPosition ( 0 1.5 -2 ) FreightAnimMass ( 50t ) FreightAnimVolume ( 40 ) "
                       "FreightAnimContainerID ( 2 ) FreightAnimCargoID ( 7 ) CargoObjectID ( Container1_1 )");
    check(f.shape == "box.s" && f.shape_location == 1 && f.placed && near(f.position[1], 1.5f) && near(f.position[2], -2.0f), "shape and place");
    check(near(f.mass, 50000.0f) && near(f.volume, 40.0f), "mass and volume");
    check(f.area == 2 && f.cargo_id == 7 && f.cargo_object == "container1_1" && f.cargo_type.empty(),
          "the area, the load's own number and the cargo object are three things");
    const auto bare = one("FreightAnimShape ( \"star.s\" 3 )");
    check(!bare.placed && bare.area == 0 && bare.cargo_id == 0 && bare.cargo_object.empty() && bare.service_object.empty(), "nothing given");
}

void bulk() {
    const formats::CargoKinds kinds;
    const auto description = gondola();
    const auto* coal = kinds.find(std::string_view("coal"));
    check(coal != nullptr, "RTS's coal");
    if (!coal) return;

    simulation::CarCargo car(&description, car_size);
    std::string why;
    const auto load = car.take_consist_load(one("FreightAnimShape ( \"coal.s\" 0 ) FreightAnimMass ( 45t ) FreightAnimVolume ( 40 ) FreightAnimCargoType ( COAL )"),
                                            kinds, {}, &why);
    check(load && load->cargo == coal->code && load->object.empty() && near(load->mass, 45000.0f) && near(load->volume, 40.0f), "coal is a load: " + why);
    check(car.loads().size() == 1 && car.loads()[0].area == 1 && near(car.load_mass(), 45000.0f) && near(car.bulk_volume(1), 40.0f),
          "in the gondola's area, with the consist's mass and volume");
    check(load && car.carries(*load), "it is aboard");

    // Topped up at a loader: up to the limit, by the pickups' own rules.
    formats::PickupDescription loader;
    loader.type = 2; // coal
    loader.speed = 2.0f;
    simulation::Pickup pickup(loader, kinds);
    (void)pickup.toggle(false);
    std::vector<simulation::PickupCar> cars{{.cargo = &car, .area = 1, .in_reach = true}};
    for (int i = 0; i < 60; ++i) (void)pickup.step(1.0f, cars);
    check(near(car.load_mass(), 53760.0f, 1.0f) && car.loads().size() == 1, "a loader tops it up into the same load, to the limit");

    // Taken off at a trestle.
    formats::PickupDescription trestle;
    trestle.type = 13;
    trestle.speed = 2.0f;
    simulation::Pickup dump(trestle, kinds);
    (void)dump.toggle(true);
    for (int i = 0; i < 60; ++i) (void)dump.step(1.0f, cars);
    check(car.empty() && near(car.load_mass(), 0.0f) && load && !car.carries(*load), "a trestle empties it");

    // One of the two given: the other by the kind's density.
    simulation::CarCargo by_mass(&description, car_size), by_volume(&description, car_size);
    (void)by_mass.take_consist_load(one("FreightAnimMass ( 30t ) FreightAnimCargoType ( Coal )"), kinds, {});
    (void)by_volume.take_consist_load(one("FreightAnimVolume ( 20 ) FreightAnimCargoType ( Coal )"), kinds, {});
    check(near(by_mass.bulk_volume(), 30000.0f / coal->density) && near(by_volume.load_mass(), 20.0f * coal->density), "mass or volume by the density");

    // Over the car's limit: as RTS weighs it, and no more goes in.
    simulation::CarCargo heavy(&description, car_size);
    const auto over = heavy.take_consist_load(one("FreightAnimMass ( 90t ) FreightAnimVolume ( 60 ) FreightAnimCargoType ( Coal )"), kinds, {});
    check(over && near(heavy.load_mass(), 90000.0f, 1.0f) && near(heavy.space_for(*coal, 1), 0.0f) && near(heavy.move_bulk(*coal, 5.0f, 1), 0.0f),
          "over the limit: kept as the consist writes it, a loader adds none");
    check(near(heavy.move_bulk(*coal, -10.0f, 1), -10.0f) && near(heavy.load_mass(), 75000.0f, 1.0f), "and it is unloaded");

    // openRTS's own kind.
    formats::CargoKinds own;
    std::string error;
    check(own.add_own("SIMISA@@@@@@@@@@JINX0D0t______\nCargoTypes (\n Cargo ( ID ( ASH ) Name ( \"Ash\" ) RussianName ( \"Зола\" ) Density ( 1000 ) Pile ( 0.5 ) "
                      "LoadingType ( PILE ) Texture ( oRTSCargo_ash ) )\n)\n",
                      &error) == 1,
          "openRTS's ash: " + error);
    simulation::CarCargo ash(&description, car_size);
    const auto ashes = ash.take_consist_load(one("FreightAnimMass ( 20t ) FreightAnimCargoType ( ASH )"), own, {}, &why);
    check(ashes && ashes->cargo >= 1000 && near(ash.bulk_volume(1), 20.0f), "openRTS's own kind by its id: " + why);
}

void rooms() {
    const formats::CargoKinds kinds;
    const auto coal = one("FreightAnimMass ( 30t ) FreightAnimVolume ( 24 ) FreightAnimCargoType ( COAL )");

    // No loading area (a hopper): the car as a whole.
    formats::WagonCargoDescription hopper;
    hopper.loading = formats::cargo_pile;
    hopper.capacity = 0.5f;
    simulation::CarCargo whole(&hopper, car_size);
    const auto in_hopper = whole.take_consist_load(coal, kinds, {});
    check(in_hopper && whole.loads().size() == 1 && whole.loads()[0].area == 0 && near(whole.load_mass(), 30000.0f), "no area: the car as a whole");
    check(near(whole.move_bulk(*kinds.find(std::string_view("coal")), -24.0f, 0), -24.0f) && whole.empty(), "and unloaded so");

    // Two hatches, 2 : 1, and a box round the whole car that a loader over
    // it never reaches (RTSCargo.dat's dump cars).
    formats::WagonCargoDescription two = gondola();
    two.areas = {area({-1.0f, 1.0f, 0.0f}, {1.0f, 2.0f, 6.0f}), area({-1.0f, 1.0f, -4.0f}, {1.0f, 2.0f, -1.0f}),
                 area({-1.5f, 1.0f, -7.0f}, {1.5f, 3.0f, 7.4f})};
    simulation::CarCargo parts(&two, car_size);
    const auto shared = parts.take_consist_load(coal, kinds, {});
    check(shared && shared->area == 0 && near(shared->mass, 30000.0f) && parts.loads().size() == 2, "shared over the hatches");
    check(near(parts.bulk_volume(1), 16.0f) && near(parts.bulk_volume(2), 8.0f) && near(parts.load_mass(), 30000.0f, 0.1f), "by their room");
    simulation::CarCargo named(&two, car_size);
    (void)named.take_consist_load(one("FreightAnimMass ( 30t ) FreightAnimContainerID ( 2 ) FreightAnimCargoType ( COAL )"), kinds, {});
    check(named.loads().size() == 1 && named.loads()[0].area == 2, "FreightAnimContainerID: into that one");
}

void fastened() {
    const formats::CargoKinds kinds;
    const auto description = gondola();
    const auto stays = [&](const std::string& fields, const std::string& reason, const formats::WagonCargoDescription* loading, const std::string& what) {
        simulation::CarCargo car(loading, car_size);
        std::string why = "?";
        const auto load = car.take_consist_load(one(fields), kinds, objects(), &why);
        check(!load && car.empty() && why == reason, what + " (" + why + ")");
    };
    stays("FreightAnimShape ( \"star.s\" 3 ) FreightAnimPosition ( 0 2 7 )", "", &description, "an object fastened to the car");
    stays("FreightAnimShape ( \"box.s\" 0 ) FreightAnimMass ( 5t ) FreightAnimVolume ( 3 )", "", &description, "a mass alone names no cargo");
    stays("FreightAnimShape ( \"box.s\" 0 ) FreightAnimCargoID ( 5 )", "", &description, "FreightAnimCargoID is the load's number, no cargo");
    stays("FreightAnimMass ( 5t ) FreightAnimCargoType ( MAIL )", "", &description, "mail: no pickup pours it");
    stays("FreightAnimShape ( \"gruz.s\" ) FreightAnimCargoType ( COAL ) FreightAnimRemove ( )", "", &description, "FreightAnimRemove takes off, not on");
    stays("FreightAnimMass ( 5t ) FreightAnimCargoType ( Water )", "This car does not take this cargo", &description, "water in a gondola");
    stays("FreightAnimMass ( 5t ) FreightAnimCargoType ( moonstone )", "no such kind of cargo", &description, "a kind nobody knows");
    stays("FreightAnimShape ( \"coal.s\" 0 ) FreightAnimCargoType ( COAL )", "neither its mass nor its volume is given", &description, "coal of no mass");
    stays("FreightAnimMass ( 5t ) FreightAnimCargoType ( COAL )", "the car has no loading description (RTSCargo.dat)", nullptr, "a car no pickup knows");
    stays("CargoObjectID ( Nothing )", "no such cargo object (RTSObjects.dat)", &description, "an object nobody knows");
    stays("CargoObjectID ( crate )", "This car does not take this cargo", &description, "a box in a car for containers");
}

void cargo_objects() {
    const formats::CargoKinds kinds;
    const auto description = gondola();
    const auto known = objects();
    // At its place: the shape's origin in the car where the consist writes
    // it, the load's place under its Size box's middle.
    simulation::CarCargo car(&description, car_size);
    std::string why;
    const auto load = car.take_consist_load(one("CargoObjectID ( container1_1 ) FreightAnimPosition ( 0 1.3 2 )"), kinds, known, &why);
    check(load && load->object == "Container1_1" && near(load->mass, 20000.0f) && load->count == 1, "a container by its id, its own mass: " + why);
    check(car.loads().size() == 1 && car.loads()[0].area == 1 && near(car.loads()[0].position[0], 0.0f) && near(car.loads()[0].position[1], 1.5f)
              && near(car.loads()[0].position[2], 2.5f) && near(car.loads()[0].extent[2], 5.0f),
          "where the consist puts it, in the car's area");
    // A crane finds that place taken and puts another beside it.
    check(car.place_objects(known[0], 0, 20000.0f, 1, 1, simulation::CargoPlacement::center, true) == 1 && car.loads().size() == 2
              && std::abs(car.loads()[1].position[2] - car.loads()[0].position[2]) >= 4.99f,
          "a crane adds one beside it");
    check(car.unload(0) && car.loads().size() == 1, "and takes the consist's off");
    // No place given: as a crane would put it; the consist's mass wins.
    simulation::CarCargo centred(&description, car_size);
    (void)centred.take_consist_load(one("CargoObjectID ( Container1_1 ) FreightAnimMass ( 12t )"), kinds, known);
    check(centred.loads().size() == 1 && near(centred.loads()[0].position[2], 0.0f) && near(centred.load_mass(), 12000.0f), "in the middle, 12 t");
}

// A placement file with the loads: what the single player and the server
// write, what both read.
void placement() {
    const formats::CargoKinds kinds;
    const auto description = gondola();
    simulation::CarCargo car(&description, car_size);
    (void)car.take_consist_load(one("FreightAnimMass ( 45t ) FreightAnimVolume ( 40 ) FreightAnimCargoType ( COAL )"), kinds, {});
    (void)car.take_consist_load(one("CargoObjectID ( Container1_1 ) FreightAnimPosition ( 0 3.3 0 )"), kinds, objects());
    check(car.loads().size() == 2, "coal and a container");

    net::PlacementTrain train;
    train.number = 2401;
    train.node = 5;
    train.offset = 120.0;
    train.cars.push_back({.file = u"gondola\\gondola_e.wag", .cargo = net::placement_cargo(car.loads())});
    train.cars.push_back({.file = u"gondola\\gondola_e.wag", .cargo = net::placement_cargo({})});
    net::Placement file;
    file.route = "Test";
    file.trains.push_back(train);
    const auto text = net::write_placement(file);
    std::string error;
    const auto read = net::parse_placement(text, error);
    check(error.empty() && read.trains.size() == 1 && read.trains[0].cars.size() == 2, "the placement reads: " + error);
    if (read.trains.size() != 1 || read.trains[0].cars.size() != 2) return;
    check(read.trains[0].cars[1].cargo.empty() && !net::placement_loads(read.trains[0].cars[1].cargo), "an empty car: no cargo line");
    auto loads = net::placement_loads(read.trains[0].cars[0].cargo);
    check(loads && loads->size() == 2, "the loads read");
    if (!loads || loads->size() != 2) return;
    simulation::CarCargo back(&description, car_size);
    back.restore(std::move(*loads));
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& a = car.loads()[i];
        const auto& b = back.loads()[i];
        check(a.cargo == b.cargo && a.object == b.object && a.area == b.area && a.volume == b.volume && a.mass == b.mass && a.count == b.count
                  && a.position == b.position && a.extent == b.extent,
              "load " + std::to_string(i + 1) + " as it was");
    }
    check(near(back.move_bulk(*kinds.find(std::string_view("coal")), -40.0f, 1), -40.0f) && back.loads().size() == 1, "and still workable");
    // What is not openRTS's cargo is no load (a file edited by hand).
    check(!net::placement_loads(net::Bytes{7, 8, 9}), "nonsense: no loads");
}

} // namespace

int main() {
    parsing();
    bulk();
    rooms();
    fastened();
    cargo_objects();
    placement();
    if (failures == 0) std::cout << "consist cargo: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
