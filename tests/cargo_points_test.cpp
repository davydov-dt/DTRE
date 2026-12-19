// Several points of one pickup at once (docs/cargo.md, "Several points"):
// each point serves one car and each car one point, at that point's rate;
// the stock and the pickup's whole rate shared fairly; a point keeps its car
// while the car stays at it (no flicker at the edge); the same whatever order
// the cars come in. Kuban's oil rack (tsrSt_FuelPump001.sd) is the example.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <openrts/formats/cargo.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/formats/shape_override.hpp>
#include <openrts/simulation/cargo.hpp>

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << what << "\n";
    }
}

bool near(float a, float b, float tolerance = 1e-3f) {
    return std::abs(a - b) < tolerance;
}

using namespace openrts;

constexpr float side = 3.0f;   // a loader's point from the car's axis (cargo_view.cpp's loader_side)
constexpr float margin = 0.5f; // past its reach, the margin that keeps a served car (point_hold_margin)
const std::array<float, 3> tank_size{3.0f, 4.0f, 12.0f};

// A tank car: liquids, no areas, half its 3 x 4 x 12 m box: 72 m³.
formats::WagonCargoDescription tank() {
    formats::WagonCargoDescription d;
    d.name = "Tank";
    d.loading = formats::cargo_liquid;
    d.capacity = 0.5f;
    return d;
}

// A hopper emptied at a trestle: bulk, its DumpSpeed 2 m³/s.
formats::WagonCargoDescription hopper() {
    formats::WagonCargoDescription d;
    d.name = "Hopper";
    d.loading = formats::cargo_pile | formats::cargo_dump;
    d.capacity = 0.5f;
    d.dump_speed = 2.0f;
    d.dump_max_velocity = 0.0f;
    return d;
}

// Kuban's tsrSt_FuelPump001.sd: PickupType ( 5 0 ), PickupCapacity ( 10000
// 25.0 ), CargoType ( OIL ), six PickupPoints on both sides of the rack.
formats::PickupDescription fuel_pump() {
    formats::PickupDescription d;
    d.type = 5;
    d.capacity = 10000.0f;
    d.speed = 25.0f; // a rack fills at a hundredth: 0.25 m³/s at each point
    d.cargo = "oil";
    d.points = {{-2.0f, 0.0f, 11.7f}, {-2.0f, 0.0f, 31.5f}, {-2.0f, 0.0f, -45.2f},
                {2.0f, 0.0f, 11.7f},  {2.0f, 0.0f, 31.5f},  {2.0f, 0.0f, -45.2f}};
    return d;
}

// A rack of our own on one track (x = 0) with points at these z.
formats::PickupDescription rack_at(const std::vector<float>& zs) {
    formats::PickupDescription d;
    d.type = 5;
    d.speed = 25.0f;
    d.cargo = "oil";
    for (const float z : zs) d.points.push_back({0.0f, 0.0f, z});
    return d;
}

// A car on a straight track along z at `x`, its middle at `z`.
struct TestCar {
    std::uint64_t id{};
    float x{}, z{};
    float length = 12.0f;
    float speed{};
    simulation::CarCargo* cargo = nullptr;
};

// Where it stands to each point, as cargo_view.cpp's point_reach sees a car
// without areas: the point over the car (within `side` of its axis, within
// its length), else within the margin past that.
simulation::PickupCar seen(const TestCar& car, const formats::PickupDescription& d) {
    simulation::PickupCar pc;
    pc.cargo = car.cargo;
    pc.speed = car.speed;
    pc.id = car.id;
    for (std::size_t p = 0; p < d.points.size(); ++p) {
        const float lx = std::abs(d.points[p][0] - car.x);
        const float lz = std::abs(d.points[p][2] - car.z);
        const float half = car.length * 0.5f;
        if (lx <= side && lz <= half) {
            pc.reach.push_back({.point = p, .area = 0, .distance = lz, .inside = true});
        } else if (lx <= side + margin && lz <= half + margin) {
            pc.reach.push_back({.point = p, .area = 0, .distance = lz, .inside = false});
        }
    }
    pc.in_reach = std::any_of(pc.reach.begin(), pc.reach.end(), [](const simulation::PickupReach& r) { return r.inside; });
    return pc;
}

std::vector<simulation::PickupCar> seen_all(const std::vector<TestCar>& cars, const formats::PickupDescription& d) {
    std::vector<simulation::PickupCar> out;
    for (const auto& car : cars) out.push_back(seen(car, d));
    return out;
}

// The point serving car `id`, -1 none.
int point_of(const simulation::Pickup& pickup, const std::uint64_t id) {
    for (const auto& s : pickup.served()) {
        if (s.car == id) return static_cast<int>(s.point);
    }
    return -1;
}

void switch_on(simulation::Pickup& pickup) {
    pickup.toggle(false);
    pickup.toggle(false);
}

void six_cars_six_points() {
    formats::CargoKinds kinds;
    const auto description = tank();
    auto d = fuel_pump();
    d.point_speeds = {10.0f, 20.0f, 30.0f, 40.0f, 50.0f, 60.0f}; // openRTS's PointSpeeds: each its own
    simulation::Pickup rack(d, kinds);
    switch_on(rack);
    check(rack.state() == simulation::PickupState::active, "Num3 twice: the rack fills");
    check(rack.point_count() == 6 && near(rack.point_speed(2), 30.0f), "six points, each its own rate");
    std::vector<std::unique_ptr<simulation::CarCargo>> tanks;
    std::vector<TestCar> cars;
    for (std::size_t p = 0; p < 6; ++p) {
        tanks.push_back(std::make_unique<simulation::CarCargo>(&description, tank_size));
        cars.push_back({.id = 100 + p, .x = d.points[p][0], .z = d.points[p][2], .cargo = tanks.back().get()});
    }
    for (int i = 0; i < 10; ++i) {
        auto pcs = seen_all(cars, d);
        const auto step = rack.step(1.0f, pcs);
        if (i == 0) check(step.work.size() == 6 && rack.served().size() == 6, "six cars served at once");
    }
    for (std::size_t p = 0; p < 6; ++p) {
        check(near(tanks[p]->bulk_volume(), d.point_speeds[p] * 0.01f * 10.0f), "the car at point " + std::to_string(p) + ": its point's rate");
        check(point_of(rack, 100 + p) == static_cast<int>(p), "the car at point " + std::to_string(p) + ": served by the point over it");
    }

    // RTS's file alone: PickupSpeed at every point.
    simulation::Pickup plain(fuel_pump(), kinds);
    switch_on(plain);
    std::vector<std::unique_ptr<simulation::CarCargo>> more;
    std::vector<TestCar> others;
    for (std::size_t p = 0; p < 6; ++p) {
        more.push_back(std::make_unique<simulation::CarCargo>(&description, tank_size));
        others.push_back({.id = 200 + p, .x = d.points[p][0], .z = d.points[p][2], .cargo = more.back().get()});
    }
    for (int i = 0; i < 4; ++i) {
        auto pcs = seen_all(others, d);
        plain.step(1.0f, pcs);
    }
    bool all = true;
    for (const auto& t : more) all = all && near(t->bulk_volume(), 1.0f);
    check(all, "without PointSpeeds each point fills at PickupSpeed: 0.25 m³/s");

    // Off: its points let their cars go.
    plain.toggle(false);
    check(plain.state() == simulation::PickupState::off && plain.served().empty(), "switched off: no car served");
}

void overlapping_zones() {
    formats::CargoKinds kinds;
    const auto description = tank();
    const auto d = rack_at({0.0f, 6.0f});

    // One car under both points: the nearer serves it, at one point's rate.
    simulation::Pickup rack(d, kinds);
    switch_on(rack);
    simulation::CarCargo a(&description, tank_size);
    const std::vector<TestCar> one{{.id = 1, .x = 0.0f, .z = 2.0f, .cargo = &a}};
    for (int i = 0; i < 4; ++i) {
        auto pcs = seen_all(one, d);
        rack.step(1.0f, pcs);
    }
    check(rack.served().size() == 1 && point_of(rack, 1) == 0, "a car under two points: one serves it, the nearer; the other none");
    check(near(a.bulk_volume(), 1.0f), "a car under two points fills at one point's rate, not twice");

    // A car at both points, another at the second only: one each.
    {
        simulation::Pickup two(d, kinds);
        switch_on(two);
        simulation::CarCargo b1(&description, tank_size), b2(&description, tank_size);
        std::vector<simulation::PickupCar> cars(2);
        cars[0].cargo = &b1;
        cars[0].id = 11;
        cars[0].reach = {{.point = 0, .distance = 1.0f}, {.point = 1, .distance = 3.0f}};
        cars[1].cargo = &b2;
        cars[1].id = 12;
        cars[1].reach = {{.point = 1, .distance = 2.0f}};
        two.step(1.0f, cars);
        check(point_of(two, 11) == 0 && point_of(two, 12) == 1, "the second point gets the other car");
        check(near(b1.bulk_volume(), 0.25f) && near(b2.bulk_volume(), 0.25f), "each at one point's rate");
    }

    // The nearer point's car is the only one the other point could have: the
    // first car moves to the other point it stands at, both served.
    {
        simulation::Pickup two(d, kinds);
        switch_on(two);
        simulation::CarCargo c1(&description, tank_size), c2(&description, tank_size);
        std::vector<simulation::PickupCar> cars(2);
        cars[0].cargo = &c1;
        cars[0].id = 21;
        cars[0].reach = {{.point = 0, .distance = 1.0f}, {.point = 1, .distance = 3.0f}};
        cars[1].cargo = &c2;
        cars[1].id = 22;
        cars[1].reach = {{.point = 0, .distance = 2.0f}};
        two.step(1.0f, cars);
        check(point_of(two, 21) == 1 && point_of(two, 22) == 0, "as many cars served as can be (an augmenting path)");
        check(near(c1.bulk_volume(), 0.25f) && near(c2.bulk_volume(), 0.25f), "both at one point's rate");
    }

    // A car another pickup serves this frame (two objects whose points
    // overlap it): this one leaves it.
    {
        simulation::Pickup other(d, kinds);
        switch_on(other);
        simulation::CarCargo t(&description, tank_size);
        auto pcs = seen_all({{.id = 31, .x = 0.0f, .z = 0.0f, .cargo = &t}}, d);
        pcs[0].taken = true;
        const auto step = other.step(1.0f, pcs);
        check(step.work.empty() && t.empty() && other.served().empty(), "a car taken by another pickup is left alone");
    }
}

void shared_stock() {
    formats::CargoKinds kinds;
    const auto description = tank();
    auto d = fuel_pump();
    d.table.push_back({.loading = formats::cargo_liquid, .cargo = "oil", .count = -1, .mass = 1000.0f});
    simulation::Pickup rack(d, kinds);
    check(near(rack.stock(), 1000.0f), "the CargoTable's mass is the rack's stock");
    switch_on(rack);
    std::vector<std::unique_ptr<simulation::CarCargo>> tanks;
    std::vector<TestCar> cars;
    for (std::size_t p = 0; p < 3; ++p) {
        tanks.push_back(std::make_unique<simulation::CarCargo>(&description, tank_size));
        cars.push_back({.id = 300 + p, .x = d.points[p][0], .z = d.points[p][2], .cargo = tanks.back().get()});
    }
    for (int i = 0; i < 10; ++i) {
        auto pcs = seen_all(cars, d);
        rack.step(1.0f, pcs);
    }
    float total = 0.0f;
    bool even = true;
    for (const auto& t : tanks) {
        total += t->load_mass();
        even = even && near(t->load_mass(), 1000.0f / 3.0f, 0.5f);
    }
    check(near(total, 1000.0f, 0.5f), "the points together loaded the stock, no more (" + std::to_string(total) + " kg)");
    check(even, "the last of it shared evenly");
    check(rack.stock() == 0.0f && rack.state() == simulation::PickupState::empty, "out of cargo: the rack is empty");
    auto pcs = seen_all(cars, d);
    const auto step = rack.step(1.0f, pcs);
    check(step.volume == 0.0f, "out of cargo: nothing more");
}

void moving_train() {
    formats::CargoKinds kinds;
    const auto description = tank();
    auto d = rack_at({0.0f, 30.0f});
    d.speed_max = 2.0f; // SpeedRange ( 0 2 ): it fills a train moving slowly
    simulation::Pickup rack(d, kinds);
    switch_on(rack);
    simulation::CarCargo c1(&description, tank_size), c2(&description, tank_size);
    std::vector<TestCar> train{{.id = 1, .x = 0.0f, .z = -20.0f, .speed = 0.5f, .cargo = &c1},
                               {.id = 2, .x = 0.0f, .z = -32.5f, .speed = 0.5f, .cargo = &c2}};
    std::map<std::uint64_t, std::vector<int>> history;
    bool loaded_away = false;
    const float dt = 0.1f;
    for (int i = 0; i < 1600; ++i) { // 80 m at 0.5 m/s
        for (auto& car : train) car.z = (car.id == 1 ? -20.0f : -32.5f) + 0.5f * dt * static_cast<float>(i + 1);
        const float before[2] = {c1.bulk_volume(), c2.bulk_volume()};
        auto pcs = seen_all(train, d);
        rack.step(dt, pcs);
        for (std::size_t k = 0; k < 2; ++k) {
            const int p = point_of(rack, train[k].id);
            auto& h = history[train[k].id];
            if (h.empty() || h.back() != p) h.push_back(p);
            const float grew = train[k].cargo->bulk_volume() - before[k];
            // Filled only by its point, standing in its reach or the margin past it.
            if (grew > 0.0f && (p < 0 || std::abs(d.points[static_cast<std::size_t>(p)][2] - train[k].z) > 6.0f + margin + 1e-3f)) loaded_away = true;
        }
    }
    const std::vector<int> expected{-1, 0, -1, 1, -1};
    check(history[1] == expected && history[2] == expected, "moving on: each car served by one point, let go out of its reach, taken by the next");
    check(!loaded_away, "never filled out of its point's reach");
    check(c1.bulk_volume() > 10.0f && c2.bulk_volume() > 10.0f, "and filled under both points");

    // At the edge: a car jiggling just past its point's reach keeps it, and
    // a nearer point it stands at does not take it; out of the margin it goes
    // to the next point, once, and stays there coming back.
    const auto e = [&] {
        auto x = rack_at({0.0f, 12.4f});
        x.speed_max = 2.0f;
        return x;
    }();
    simulation::Pickup edge(e, kinds);
    switch_on(edge);
    simulation::CarCargo j(&description, tank_size);
    std::vector<int> points;
    for (const float z : {5.8f, 6.2f, 6.3f, 5.9f, 6.45f, 6.6f, 6.4f, 6.0f}) {
        auto pcs = seen_all({{.id = 7, .x = 0.0f, .z = z, .cargo = &j}}, e);
        edge.step(0.1f, pcs);
        points.push_back(point_of(edge, 7));
    }
    check(points == std::vector<int>{0, 0, 0, 0, 0, 1, 1, 1}, "at the edge: kept, then one move to the next point, no flicker back");

    // Only within the margin past a point: not taken.
    simulation::Pickup margin_only(e, kinds);
    switch_on(margin_only);
    simulation::CarCargo m(&description, tank_size);
    auto pcs = seen_all({{.id = 8, .x = 0.0f, .z = -6.3f, .cargo = &m}}, e);
    margin_only.step(1.0f, pcs);
    check(margin_only.served().empty() && m.empty(), "a car only in the margin past a point is not taken");

    // Too fast a moment (SpeedRange 0): the point keeps it and waits.
    simulation::Pickup standing(rack_at({0.0f}), kinds);
    switch_on(standing);
    simulation::CarCargo s(&description, tank_size);
    TestCar car{.id = 9, .x = 0.0f, .z = 1.0f, .cargo = &s};
    auto at = seen_all({car}, rack_at({0.0f}));
    standing.step(1.0f, at);
    car.speed = 1.0f;
    at = seen_all({car}, rack_at({0.0f}));
    const auto fast = standing.step(1.0f, at);
    check(fast.too_fast && near(s.bulk_volume(), 0.25f) && point_of(standing, 9) == 0, "too fast a moment: kept, not filled");
    car.speed = 0.0f;
    at = seen_all({car}, rack_at({0.0f}));
    standing.step(1.0f, at);
    check(near(s.bulk_volume(), 0.5f) && point_of(standing, 9) == 0, "standing again: filled by the same point");
}

void total_limit() {
    formats::CargoKinds kinds;
    const auto description = tank();
    const auto* oil = kinds.find("oil");

    // Six points at 0.25 m³/s, the rack 0.6 m³/s as a whole: 0.1 each.
    auto d = fuel_pump();
    d.total_speed = 60.0f; // in PickupCapacity's units: a hundredth, as its points
    simulation::Pickup rack(d, kinds);
    switch_on(rack);
    std::vector<std::unique_ptr<simulation::CarCargo>> tanks;
    std::vector<TestCar> cars;
    for (std::size_t p = 0; p < 6; ++p) {
        tanks.push_back(std::make_unique<simulation::CarCargo>(&description, tank_size));
        cars.push_back({.id = 400 + p, .x = d.points[p][0], .z = d.points[p][2], .cargo = tanks.back().get()});
    }
    auto pcs = seen_all(cars, d);
    const auto step = rack.step(1.0f, pcs);
    bool even = true;
    for (const auto& t : tanks) even = even && near(t->bulk_volume(), 0.1f, 1e-4f);
    check(even && near(step.volume, 0.6f, 1e-4f), "the rack's whole rate shared among its six points: 0.1 m³/s each");

    // Two cars: 0.5 m³/s together, under it: each its point's 0.25.
    simulation::Pickup two(d, kinds);
    switch_on(two);
    simulation::CarCargo t1(&description, tank_size), t2(&description, tank_size);
    auto duo = seen_all({{.id = 1, .x = d.points[0][0], .z = d.points[0][2], .cargo = &t1}, {.id = 2, .x = d.points[3][0], .z = d.points[3][2], .cargo = &t2}}, d);
    two.step(1.0f, duo);
    check(near(t1.bulk_volume(), 0.25f, 1e-4f) && near(t2.bulk_volume(), 0.25f, 1e-4f), "under the limit: each at its point's rate");

    // 0.4 m³/s for three, one nearly full: it takes its 0.05, the others
    // share the rest evenly.
    auto d3 = fuel_pump();
    d3.total_speed = 40.0f;
    simulation::Pickup three(d3, kinds);
    switch_on(three);
    simulation::CarCargo full(&description, tank_size), u(&description, tank_size), v(&description, tank_size);
    full.move_bulk(*oil, 72.0f - 0.05f);
    auto trio = seen_all({{.id = 1, .x = d3.points[0][0], .z = d3.points[0][2], .cargo = &full},
                          {.id = 2, .x = d3.points[1][0], .z = d3.points[1][2], .cargo = &u},
                          {.id = 3, .x = d3.points[2][0], .z = d3.points[2][2], .cargo = &v}},
                         d3);
    three.step(1.0f, trio);
    check(near(full.bulk_volume(), 72.0f, 1e-3f) && near(u.bulk_volume(), 0.175f, 1e-4f) && near(v.bulk_volume(), 0.175f, 1e-4f),
          "a fair share: what one takes less, the others get");

    // Unloading too: a trestle's points each empty a hopper at its
    // DumpSpeed; the trestle's whole rate caps them together.
    const auto hop = hopper();
    formats::PickupDescription trestle;
    trestle.type = 13;
    trestle.points = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 14.0f}, {0.0f, 0.0f, 28.0f}};
    const auto* coal = kinds.find("coal");
    for (const float whole : {0.0f, 3.0f}) {
        trestle.total_speed = whole;
        simulation::Pickup dump(trestle, kinds);
        dump.toggle(false); // ready: active by itself over a loaded car
        std::vector<std::unique_ptr<simulation::CarCargo>> hoppers;
        std::vector<TestCar> line;
        for (std::size_t p = 0; p < 3; ++p) {
            hoppers.push_back(std::make_unique<simulation::CarCargo>(&hop, tank_size));
            hoppers.back()->move_bulk(*coal, 10.0f);
            line.push_back({.id = 500 + p, .x = 0.0f, .z = trestle.points[p][2], .cargo = hoppers.back().get()});
        }
        auto lined = seen_all(line, trestle);
        dump.step(1.0f, lined);
        const float each = whole > 0.0f ? 1.0f : 2.0f;
        bool same = true;
        for (const auto& h : hoppers) same = same && near(h->bulk_volume(), 10.0f - each, 1e-4f);
        check(dump.state() == simulation::PickupState::active && same,
              whole > 0.0f ? "a trestle's whole rate shared among its points: 1 m³/s each" : "a trestle empties three hoppers at once, each at its DumpSpeed");
    }
}

// The same loads, the same points serving the same cars, whichever order the
// cars come in.
void same_whatever_order() {
    formats::CargoKinds kinds;
    const auto description = tank();
    auto d = rack_at({0.0f, 8.0f, 16.0f, 40.0f});
    d.total_speed = 55.0f;
    d.table.push_back({.loading = formats::cargo_liquid, .cargo = "oil", .count = -1, .mass = 3000.0f});
    struct Outcome {
        float volume{};
        int point = -1;
    };
    const std::vector<TestCar> layout{{.id = 71, .z = 4.0f},  {.id = 13, .z = 12.0f}, {.id = 52, .z = 40.5f},
                                      {.id = 9, .z = 46.0f},  {.id = 33, .z = -6.2f}, {.id = 64, .z = 17.0f}};
    const auto run = [&](const std::vector<std::size_t>& order) {
        simulation::Pickup rack(d, kinds);
        switch_on(rack);
        std::vector<std::unique_ptr<simulation::CarCargo>> tanks;
        std::vector<TestCar> cars;
        for (const auto i : order) {
            tanks.push_back(std::make_unique<simulation::CarCargo>(&description, tank_size));
            auto car = layout[i];
            car.cargo = tanks.back().get();
            cars.push_back(car);
        }
        std::map<std::uint64_t, Outcome> out;
        for (int step = 0; step < 30; ++step) {
            for (auto& car : cars) car.z += 0.05f; // creeping on, standing for SpeedRange 0
            auto pcs = seen_all(cars, d);
            rack.step(0.5f, pcs);
        }
        for (const auto& car : cars) out[car.id] = {car.cargo->bulk_volume(), point_of(rack, car.id)};
        return out;
    };
    const auto first = run({0, 1, 2, 3, 4, 5});
    const auto reversed = run({5, 4, 3, 2, 1, 0});
    const auto shuffled = run({3, 0, 5, 1, 4, 2});
    const auto same = [](const std::map<std::uint64_t, Outcome>& a, const std::map<std::uint64_t, Outcome>& b) {
        if (a.size() != b.size()) return false;
        for (const auto& [id, o] : a) {
            const auto it = b.find(id);
            if (it == b.end() || it->second.volume != o.volume || it->second.point != o.point) return false;
        }
        return true;
    };
    check(same(first, reversed) && same(first, shuffled), "the same result whatever order the cars come in");
    int served = 0;
    for (const auto& [_, o] : first) served += o.point >= 0 ? 1 : 0;
    check(served == 4, "four points, four cars served (" + std::to_string(served) + ")");
}

// openRTS's own rates in a shape's .sd (ORTS tokens) and its .openrts side
// file.
void files() {
    const std::string sd = R"(shape ( pump.s ESD_Pickup_Object ( PickupType ( 5 0 ) PickupCapacity ( 10000 25.0 ) CargoType ( OIL )
		PickupPoints ( 2 -2.0 0.0 11.7 2.0 0.0 11.7 ) ORTSPickupTotalSpeed ( 30 ) ORTSPickupPointSpeeds ( 2 25 10 ) ) ))";
    const auto parsed = formats::parse_shape_description(sd);
    check(parsed.ok() && parsed.value->pickup && near(parsed.value->pickup->total_speed, 30.0f) && parsed.value->pickup->point_speeds.size() == 2
              && near(parsed.value->pickup->point_speeds[1], 10.0f),
          "ORTSPickupTotalSpeed and ORTSPickupPointSpeeds in ESD_Pickup_Object");
    const auto plain = formats::parse_shape_description("shape ( p.s ESD_Pickup_Object ( PickupType ( 5 0 ) PickupCapacity ( 10000 25.0 ) ) )");
    check(plain.ok() && plain.value->pickup && plain.value->pickup->total_speed == 0.0f && plain.value->pickup->point_speeds.empty(),
          "RTS's file alone: no whole rate, no points' own");

    const auto side_file = formats::parse_shape_override("OpenRTSShapeOverride ( 1\n\tPickup ( TotalSpeed ( 50 ) PointSpeeds ( 3 25 25 10 ) )\n)\n");
    check(side_file.pickup && side_file.pickup->total_speed && near(*side_file.pickup->total_speed, 50.0f) && side_file.pickup->point_speeds.size() == 3
              && near(side_file.pickup->point_speeds[2], 10.0f) && !side_file.empty(),
          "the side file's Pickup ( TotalSpeed PointSpeeds )");
    const auto again = formats::parse_shape_override(formats::write_shape_override(side_file));
    check(again.pickup && again.pickup->total_speed && near(*again.pickup->total_speed, 50.0f) && again.pickup->point_speeds.size() == 3
              && near(again.pickup->point_speeds[0], 25.0f),
          "written and read back");

    formats::CargoKinds kinds;
    auto d = fuel_pump();
    d.point_speeds = {0.0f, 40.0f};
    const simulation::Pickup rack(d, kinds);
    check(near(rack.point_speed(0), 25.0f) && near(rack.point_speed(1), 40.0f) && near(rack.point_speed(5), 25.0f),
          "a point without its own rate: PickupSpeed");
}

} // namespace

int main() {
    six_cars_six_points();
    overlapping_zones();
    shared_stock();
    moving_train();
    total_limit();
    same_whatever_order();
    files();
    if (failures) std::cerr << failures << " failure(s)\n";
    return failures == 0 ? 0 : 1;
}
