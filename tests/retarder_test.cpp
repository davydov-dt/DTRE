// Track retarders (docs/track.md, "Track retarders"; docs/reverse/track.md):
// the .objectindex and a shape's ESD_Retarder read, the descriptions merged
// in RTS's order, the points put on the track by the ref's QDirection, the
// force along the track (through a junction both ways it can be run, not
// back through the frog), and a car rolling into a retarder stopped by it.
// With an RTS installation as the argument, also Novokuznetsk's: every
// point on the track.
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/object_index.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/simulation/retarders.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>

namespace {

using namespace openrts;
using simulation::Retarders;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

bool near(const double a, const double b, const double tolerance) { return std::abs(a - b) <= tolerance; }

// Type 2 (a retarder) with its own description; ref 11 takes it as it is,
// ref 12 its own range and InitialState over it; type 1 (a loading object)
// and its ref are not retarders.
const char* index_text = R"(SIMRTS@@@@@@@@@@JINX0D0o______
GlobalObjectTypes (
    ObjectType ( ID ( 1 ) Type ( 1 ) Name ( "Бункер" ) Filename ( bunker.s ) )
    ObjectType ( ID ( 2 ) Type ( 2 ) Name ( "Замедлитель" ) Filename ( zamedl.s )
        ObjDescr ( BrakeForceRange ( 10000 40000 ) Points ( 2 Point ( 0 0 -5 0 10 5000 ) Point ( 0 0 5 0 10 0 Animation ( 0 1 ) ) ) )
    )
)
GlobalObjectRefs (
    Ref ( ID ( 10 ) ObjType ( 1 ) ObjUiD ( 3 ) Position ( 1 2 0 0 0 ) QDirection ( 0 0 0 1 ) )
    Ref ( ID ( 11 ) ObjType ( 2 ) ObjUiD ( 4 ) Position ( 1 2 10 0 20 ) QDirection ( 0 0.7071068 0 0.7071068 ) Name ( "ВЗ-1" ) )
    Ref ( ID ( 12 ) ObjType ( 2 ) ObjUiD ( 5 ) Position ( 1 2 0 0 0 ) QDirection ( 0 0 0 1 )
        ObjDescr ( BrakeForceRange ( 50000 70000 ) InitialState ( 25 ) Sound ( zamedl.sms ) ) )
)
)";

void test_formats() {
    const auto index = formats::parse_object_index(index_text);
    check(index.ok() && index.types.size() == 2 && index.refs.size() == 3, "the .objectindex reads: 2 types, 3 refs");
    if (index.types.size() < 2 || index.refs.size() < 3) return;
    const auto& type = index.types[1];
    check(type.type == formats::object_type_retarder && type.name == "Замедлитель" && type.filename == "zamedl.s", "the retarder type");
    check(type.retarder && type.retarder->points && type.retarder->points->size() == 2 && (*type.retarder->points)[1].animated &&
              (*type.retarder->points)[0].decline == 5000.0f && (*type.retarder->points)[1].radius == 10.0f,
          "its points, the second animated");
    const auto& ref = index.refs[1];
    check(ref.position.tile_x == 1 && ref.position.tile_z == 2 && ref.position.x == 10.0 && ref.position.z == 20.0 &&
              near(ref.rotation[1], 0.7071068, 1e-6) && ref.name == "ВЗ-1",
          "a ref's position, QDirection as written, name");

    const auto sd = formats::parse_shape_retarder(R"(SIMISA@@@@@@@@@@JINX0t1t______
Shape ( zamedl.s
    ESD_Detail_Level ( 0 )
    ESD_Retarder ( BrakeForceRange ( 1 2 ) InitialState ( 75 ) Points ( 1 Point ( 0 0 0 0 3 0 ) ) )
)
)");
    check(sd && sd->force_range && (*sd->force_range)[1] == 2.0f && sd->initial_state == 75.0f && sd->points && sd->points->size() == 1,
          "a shape's ESD_Retarder");
    check(!formats::parse_shape_retarder("SIMISA@@@@@@@@@@JINX0t1t______\nShape ( a.s ESD_Detail_Level ( 0 ) )\n"), "a shape without one");
}

// A route folder in memory for load_route_retarders: the .objectindex and a
// retarder shape's .sd in its SHAPES.
void test_route_merge() {
    // Its own folder: the content test runs beside this one.
    const auto root = std::filesystem::temp_directory_path() /
                      ("openrts_retarder_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "ROUTES" / "Hump" / "SHAPES", ec);
    const auto write = [&](const std::filesystem::path& path, const std::string& text) {
        std::ofstream out(path, std::ios::binary);
        out << text;
    };
    write(root / "ROUTES" / "Hump" / "Hump.objectindex", index_text);
    // The shape's own: a sound and InitialState, its points replaced by the
    // type's ObjDescr after it.
    write(root / "ROUTES" / "Hump" / "SHAPES" / "zamedl.sd",
          "SIMISA@@@@@@@@@@JINX0t1t______\nShape ( zamedl.s ESD_Retarder ( InitialState ( 60 ) Sound ( shape.sms ) "
          "Points ( 1 Point ( 0 0 0 0 1 0 ) ) ) )\n");
    core::Vfs vfs;
    vfs.mount_directory(root, {});
    vfs.build_index();
    const auto route = core::VirtualPath::parse("ROUTES/Hump");
    check(route.has_value(), "route path");
    if (!route) return;
    const auto found = formats::load_route_retarders(vfs, *route);
    check(found.has_file && found.error.empty() && found.retarders.size() == 2,
          "two retarders of three refs (file " + std::to_string(found.has_file) + ", " + std::to_string(found.retarders.size()) + ", " + found.error + ")");
    if (found.retarders.size() == 2) {
        const auto& a = found.retarders[0];
        check(a.id == 11 && a.name == "ВЗ-1" && a.shape == "zamedl.s" && a.min_force == 10000.0f && a.max_force == 40000.0f,
              "ref 11: the type's range");
        // The .sd's InitialState went with its points, which the type's
        // ObjDescr replaced (each block in turn, RTS 0x4ED400).
        check(a.points.size() == 2 && a.initial.size() == 2 && a.initial[0] == 0.0f && a.sound == "shape.sms",
              "the type's points over the shape's, the shape's sound kept");
        const auto& b = found.retarders[1];
        check(b.id == 12 && b.name == "Замедлитель" && b.min_force == 50000.0f && b.max_force == 70000.0f && b.initial.size() == 2 &&
                  b.initial[1] == 25.0f && b.sound == "zamedl.sms",
              "ref 12: its own range, InitialState and sound over the type's");
    }
    std::filesystem::remove_all(root, ec);
}

formats::RouteRetarder retarder_at(const std::uint32_t id, const double x, const double z, const float min, const float max, const float radius,
                                   const float decline, const float initial) {
    formats::RouteRetarder r;
    r.id = id;
    r.name = "R" + std::to_string(id);
    r.position = formats::RoutePosition{.tile_x = 0, .tile_z = 0, .x = x, .y = 0.0, .z = z};
    r.min_force = min;
    r.max_force = max;
    r.points.push_back({.radius = radius, .decline = decline});
    r.initial.push_back(initial);
    return r;
}

void test_placing() {
    // QDirection turns the object's frame: a point 5 m along its z with a
    // quarter turn about y lands 5 m along the world's x (X mirrored first,
    // as RTS).
    auto network = simulation::straight_test_track(1000.0);
    check(network != nullptr, "test track");
    if (!network) return;
    formats::RouteRetarders route;
    auto r = retarder_at(1, 0.0, 300.0, 0.0f, 50000.0f, 10.0f, 5000.0f, 100.0f);
    r.points[0].z = 5.0f;
    route.retarders.push_back(r);
    auto turned = retarder_at(2, -5.0, 600.0, 0.0f, 50000.0f, 10.0f, 5000.0f, 100.0f);
    turned.rotation = {0.0f, 0.7071068f, 0.0f, 0.7071068f};
    turned.points[0].z = 5.0f;
    route.retarders.push_back(turned);
    route.retarders.push_back(retarder_at(3, 40.0, 800.0, 0.0f, 50000.0f, 10.0f, 5000.0f, 100.0f)); // off the track
    const auto retarders = Retarders::build(route, *network);
    const auto* a = retarders->point(1, 0);
    check(a && a->placed && a->node == 1 && near(a->offset, 305.0, 0.01), "a point 5 m along the object's z");
    const auto* b = retarders->point(2, 0);
    check(b && b->placed && near(b->at.x, 0.0, 1e-3) && near(b->offset, 600.0, 0.01), "turned a quarter about y: along the world's x");
    check(retarders->point(3, 0) && !retarders->point(3, 0)->placed && retarders->unplaced() == 1, "a point 40 m off the track: not placed");
}

void test_force() {
    auto network = simulation::straight_test_track(1000.0);
    if (!network) return;
    formats::RouteRetarders route;
    route.retarders.push_back(retarder_at(7, 0.0, 300.0, 10000.0f, 50000.0f, 10.0f, 5000.0f, 50.0f));
    auto built = Retarders::build(route, *network);
    auto& retarders = *built;
    check(retarders.active() && near(retarders.force_at(1, 300.0), 30000.0, 0.5), "at its setting: min + (max - min) x 50 %");
    check(near(retarders.force_at(1, 309.0), 30000.0, 0.5) && near(retarders.force_at(1, 291.0), 30000.0, 0.5), "the whole force within the radius");
    check(near(retarders.force_at(1, 312.0), 20000.0, 0.5), "5000 N less a metre beyond");
    check(retarders.force_at(1, 320.0) == 0.0f && retarders.force_at(1, 100.0) == 0.0f, "none past its reach");
    check(retarders.set(7, 0, 150.0f) && retarders.point(7, 0)->setting == 100.0f && near(retarders.force_at(1, 300.0), 50000.0, 0.5),
          "the setting held to 100 %");
    check(!retarders.set(7, 1, 10.0f) && !retarders.set(8, 0, 10.0f), "no such point");
    const auto revision = retarders.revision();
    retarders.set(7, 0, 100.0f);
    check(retarders.revision() == revision, "the same setting is no change");
    retarders.reset();
    check(retarders.point(7, 0)->setting == 50.0f, "reset: back at InitialState");

    // A retarder with no least force at 0 %: off.
    formats::RouteRetarders off;
    off.retarders.push_back(retarder_at(1, 0.0, 300.0, 0.0f, 50000.0f, 10.0f, 5000.0f, 0.0f));
    const auto none = Retarders::build(off, *network);
    check(!none->active() && none->force_at(1, 300.0) == 0.0f, "0 % of 0..50 kN brakes nothing");
}

// Line: end(10) - [1: 100 m] - junction 20 trunk; branch 0 -> [2] -> end 11;
// branch 1 -> [3] -> end 12 (track_test's switch layout).
const char* sections_text = R"(SIMISA@@@@@@@@@@JINX0T0t______
TrackSections ( 1
    TrackSection ( 1 SectionSize ( 1.5 100 ) )
)
TrackShapes ( 1
    TrackShape ( 7 FileName ( Switch.s ) NumPaths ( 2 ) MainRoute ( 0 ) ClearanceDist ( 25 )
        SectionIdx ( 1 0 0 0 0 1 ) SectionIdx ( 1 1.5 0 0.1 5 1 ) )
)
)";

std::string section(const int index, const double x, const double z) {
    return std::to_string(index) + " 0 0 0 0 1 1 00 0 0 " + std::to_string(x) + " 0 " + std::to_string(z) + " 0 0 0 ";
}
std::string pin(const int node, const int direction) {
    return "TrPin ( " + std::to_string(node) + " " + std::to_string(direction) + " ) ";
}

std::unique_ptr<simulation::TrackNetwork> switch_network() {
    const auto vector = [](const int index, const std::string& sections, const std::string& pins) {
        return "TrackNode ( " + std::to_string(index) + " TrVectorNode ( TrVectorSections ( 1 " + sections + ") ) TrPins ( 1 1 " + pins + ") )\n";
    };
    const auto end = [](const int index, const std::string& p) {
        return "TrackNode ( " + std::to_string(index) + " TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 " + p + ") )\n";
    };
    const std::string nodes = vector(1, section(1, 0, 0), pin(10, 1) + pin(20, 1)) +
                              "TrackNode ( 20 TrJunctionNode ( 0 7 0 ) UiD ( 0 0 55 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 2 " + pin(1, 0) +
                              pin(2, 1) + pin(3, 1) + ") )\n" + vector(2, section(1, 0, 100), pin(20, 0) + pin(11, 1)) +
                              vector(3, section(1, 6, 100), pin(20, 0) + pin(12, 1)) + end(10, pin(1, 1)) + end(11, pin(2, 0)) +
                              end(12, pin(3, 0));
    auto db = formats::parse_track_database("SIMISA@@@@@@@@@@JINX0T0t______\nTrackDB ( Serial ( 1 ) TrackNodes ( 20\n" + nodes +
                                            ") TrItemTable ( 0\n) )\n");
    auto sections = formats::parse_track_sections(sections_text);
    check(db.ok() && sections.ok(), "the switch layout reads");
    return std::make_unique<simulation::TrackNetwork>(std::move(db), std::move(sections));
}

void test_junction() {
    auto network = switch_network();
    formats::RouteRetarders route;
    // 5 m before the junction on its trunk; 5 m past it on branch 0.
    route.retarders.push_back(retarder_at(1, 0.0, 95.0, 0.0f, 20000.0f, 10.0f, 1000.0f, 100.0f));
    route.retarders.push_back(retarder_at(2, 0.0, 105.0, 0.0f, 20000.0f, 10.0f, 1000.0f, 100.0f));
    auto built = Retarders::build(route, *network);
    auto& retarders = *built;
    const auto* trunk = retarders.point(1, 0);
    const auto* branch = retarders.point(2, 0);
    check(trunk && trunk->placed && trunk->node == 1 && near(trunk->offset, 95.0, 0.05), "a point on the trunk");
    check(branch && branch->placed && branch->node == 2 && near(branch->offset, 5.0, 0.05), "a point on branch 0");
    retarders.set(2, 0, 0.0f);
    // From the trunk: on through the junction onto either branch, whichever
    // way it is set.
    check(near(retarders.force_at(2, 3.0), 20000.0, 0.5) && near(retarders.force_at(3, 3.0), 20000.0, 0.5),
          "the trunk's point brakes a car just past the junction on either branch");
    check(near(retarders.force_at(3, 15.0), 10000.0, 0.5), "and less beyond its radius, along the track");
    check(retarders.force_at(3, 40.0) == 0.0f && retarders.force_at(1, 50.0) == 0.0f, "none past its reach");
    // From a branch: back onto the trunk only, not through the frog onto
    // the other branch.
    retarders.set(1, 0, 0.0f);
    retarders.set(2, 0, 100.0f);
    check(near(retarders.force_at(1, 98.0), 20000.0, 0.5), "the branch's point brakes on the trunk");
    check(retarders.force_at(3, 2.0) == 0.0f, "but not on the other branch");
}

// One 80 t car rolling at 5 m/s into a retarder of 50 kN at 100 %: it stops
// within its reach; at 0 % it rolls on; standing in it, it is not pushed.
void test_train() {
    const auto car = formats::parse_wagon(R"(Wagon ( car
    Type ( Freight )
    Mass ( 80t )
    Size ( 3m 4m 20m )
    WheelRadius ( 0.6m )
    NumWheels ( 4 )
    Coupling ( Type ( Automatic ) Spring ( Stiffness ( 1e6 1e6 ) Damping ( 1e6 1e6 ) Break ( 1e7 1e7 ) r0 ( 0.1m 0.1m ) ) )
    Friction ( 1000 1 0 0 1 )
    Adheasion ( 0.2 0.3 2 0 )
    BrakeEquipmentType ( "Triple_valve, Auxilary_reservoir" )
    BrakeSystemType ( "Air_single_pipe" )
    MaxBrakeForce ( 100kN )
    TripleValveRatio ( 2.5 )
    MaxReleaseRate ( 20 )
    MaxApplicationRate ( 30 )
    MaxAuxilaryChargingRate ( 2 )
    BrakeCylinderPressureForMaxBrakeBrakeForce ( 55 )
))");
    check(car.ok(), "the car reads: " + car.error);
    const auto roll = [&](const float setting, const double start_speed, double& stopped_at, double& speed) {
        auto network = simulation::straight_test_track(1000.0);
        formats::RouteRetarders route;
        route.retarders.push_back(retarder_at(1, 0.0, 300.0, 0.0f, 50000.0f, 10.0f, 5000.0f, setting));
        network->set_retarders(Retarders::build(route, *network));
        simulation::Train train({{.definition = &car}}, {});
        std::string error;
        // Its front 20 m before the stretch's start: its centre at 250 m.
        check(train.place(*network, 1, start_speed > 0.0 ? 260.0 : 310.0, true, &error), "placed: " + error);
        train.add_velocity(static_cast<float>(start_speed));
        for (int i = 0; i < static_cast<int>(30.0 / simulation::train_step); ++i) train.step();
        speed = train.speed();
        const auto front = train.front_end();
        stopped_at = front ? front->offset() - 10.0 : -1.0;
    };
    double at = 0.0, speed = 0.0;
    roll(100.0f, 5.0, at, speed);
    check(std::abs(speed) < 0.01 && at > 270.0 && at < 312.0, "at 100 % the car stops in it (centre at " + std::to_string(at) + " m)");
    roll(0.0f, 5.0, at, speed);
    check(speed > 3.0 && at > 340.0, "at 0 % it rolls on (" + std::to_string(speed) + " m/s)");
    roll(100.0f, 0.0, at, speed);
    check(std::abs(speed) < 1e-4 && near(at, 300.0, 0.01), "standing in it: not pushed");
}

// An installed route's retarders (Novokuznetsk's 26): all on the track.
void test_installed(const std::filesystem::path& root) {
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    for (const char* name : {"Novokuznetsk", "Stepy_Priazovya"}) {
        const auto route = core::VirtualPath::parse(std::string("ROUTES/") + name);
        if (!route || vfs.list(*route).empty()) {
            std::cout << name << ": not installed\n";
            continue;
        }
        std::string error;
        auto network = simulation::TrackNetwork::load(vfs, *route, &error);
        check(network != nullptr, std::string(name) + ": the track loads: " + error);
        if (!network) continue;
        const auto load = simulation::load_retarders(vfs, *route, *network);
        std::cout << name << ": " << load.retarders << " retarders, " << load.points << " points, " << load.unplaced << " off the track\n";
        check(load.error.empty() && load.retarders > 0 && load.unplaced == 0, std::string(name) + ": every retarder point on the track");
    }
}

} // namespace

int main(int argc, char** argv) {
    test_formats();
    test_route_merge();
    test_placing();
    test_force();
    test_junction();
    test_train();
    if (argc > 1) test_installed(argv[1]);
    if (failures == 0) std::cout << "retarder tests passed\n";
    return failures == 0 ? 0 : 1;
}
