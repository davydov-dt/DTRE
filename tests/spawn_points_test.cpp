// The points where freight trains appear (docs/server.md, "Points where
// trains appear"): the train made of what is installed (its cars by the
// route's industries, its engine by the line and the load), the track it is
// put on, how many are kept, the points' file. On a made-up station with a
// made-up stock; with the content, real routes and consists
// (openrts_spawn_points_test <installation>).

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/net/placement.hpp>
#include <openrts/server/console.hpp>
#include <openrts/server/freight_maker.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/server/spawn_points.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/ui/text.hpp>

#include "industry_station.hpp"
#include "test_temp.hpp"

namespace {

using namespace openrts;
using namespace openrts::industry_station;
namespace fs = std::filesystem;
using server::NoFreight;
using Mode = simulation::Electrification::Mode;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

struct Recorder final : server::Transport {
    void send(server::ConnectionId, net::Bytes) override {}
    void send_message(server::ConnectionId, std::uint32_t, net::Bytes) override {}
    void close(server::ConnectionId) override {}
};

const std::string first_quarry = "Карьер п.3 (погр. щебня)", second_quarry = "Щебзавод п.1 (погр. щебня)";

std::shared_ptr<const industry::RouteIndustries> made_up(const simulation::TrackNetwork& network) {
    auto route = std::make_shared<industry::RouteIndustries>();
    auto type = gondola_type();
    type.filenames = {"gondola.wag"};
    type.maximum_weight = 1400.0f; // about 70 t of it
    route->descriptions.wagons.push_back(std::move(type));
    auto yard = quarry_yard();
    yard.track(second_quarry, 1, 750, 850);
    yard.pickup(3, {1}, 800);
    route->industries = yard.build(network);
    return route;
}

// ---- a stock: a gondola the quarry loads, a covered car nothing works, and engines.

using Vehicle = server::ServerRoute::Vehicle;
using Summary = server::ServerRoute::ConsistSummary;

struct Stock {
    std::vector<Vehicle> vehicles;
    std::vector<Summary> consists;
    std::map<std::string, formats::ConsistDefinition> files; // by path
    std::map<std::string, std::unique_ptr<formats::WagonDefinition>> cars;

    std::uint32_t car(const std::string& name, const float mass, const float length) {
        vehicles.push_back({.folder = "t", .name = name, .mass = mass, .width = 3.0f, .height = 3.0f, .length = length});
        return add_definition();
    }
    std::uint32_t engine(const std::string& name, const formats::EngineKind kind, const float mass, const float power, const float km_h, std::vector<formats::LineVoltageRange> lines = {}) {
        vehicles.push_back({.folder = "t", .name = name, .engine = true, .mass = mass, .width = 3.0f, .height = 4.0f, .length = 16.0f, .kind = kind, .power = power,
                            .top_speed = km_h / 3.6f, .lines = std::move(lines)});
        return add_definition();
    }
    std::uint32_t add_definition() {
        const auto& v = vehicles.back();
        auto d = std::make_unique<formats::WagonDefinition>();
        d->name = v.name;
        d->kind = v.engine ? formats::WagonKind::engine : formats::WagonKind::freight;
        d->length = v.length;
        d->width = v.width;
        d->height = v.height;
        d->mass = v.mass * 1000.0f;
        d->brakes.max_brake_force = 60000.0f;
        if (v.engine) {
            d->engine.emplace();
            d->engine->kind = v.kind;
            d->engine->max_velocity = v.top_speed;
        }
        cars[v.name] = std::move(d);
        return static_cast<std::uint32_t>(vehicles.size() - 1);
    }
    void consist(const std::string& path, const std::vector<std::uint32_t>& of) {
        Summary s{.name = path.substr(path.find_last_of('/') + 1), .path = path, .cars = of};
        formats::ConsistDefinition file;
        bool engines = true;
        for (const auto i : of) {
            const auto& v = vehicles[i];
            file.entries.push_back({.engine = v.engine, .name = v.name, .folder = v.folder});
            s.mass += v.mass;
            s.length += v.length;
            s.freight = s.freight || !v.engine;
            engines = engines && v.engine;
            if (v.engine) s.rake = false;
            if (v.kind == formats::EngineKind::electric) s.electric.push_back(v.lines);
        }
        s.locomotive = engines;
        consists.push_back(std::move(s));
        files[path] = std::move(file);
    }
    [[nodiscard]] server::FreightStock freight() const {
        return {.consists = &consists, .vehicles = &vehicles, .load = [this](const std::string& path) { return files.at(path); }};
    }
    [[nodiscard]] server::ConsistTrain made(const std::vector<formats::ConsistEntry>& entries, const float max_velocity, const std::uint32_t number) const {
        server::ConsistTrain out;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const auto& d = *cars.at(entries[i].name);
            out.cars.push_back({.definition = &d, .flipped = entries[i].flipped});
            net::TrainCar car;
            car.file = net::from_utf8("t\\" + entries[i].name + (entries[i].engine ? ".eng" : ".wag"));
            car.uid = (number << 18) | static_cast<std::uint32_t>(i);
            car.mass = d.mass;
            car.length = d.length;
            car.width = d.width;
            car.height = d.height;
            out.records.push_back(car);
        }
        out.top_speed = max_velocity > 0.0f ? max_velocity : 25.0f;
        return out;
    }
};

const std::vector<formats::LineVoltageRange> on_dc{{2200.0f, 4000.0f, 0.0f, 0.0f}}, on_ac{{19000.0f, 29000.0f, 50.0f, 50.0f}};

// Gondolas ten by ten, among covered cars, covered cars alone, passenger
// ones; engines: one for each current, two diesels, an express's, a
// draisine, two that are not one locomotive.
Stock usual_stock() {
    Stock s;
    const auto gondola = s.car("gondola", 23.0f, 14.0f);
    const auto covered = s.car("covered", 25.0f, 15.0f);
    const auto coach = s.car("coach", 55.0f, 25.0f);
    s.vehicles[coach].passenger = true;
    const auto dc = s.engine("dc", formats::EngineKind::electric, 92.0f, 2'600'000.0f, 100.0f, on_dc);
    const auto ac = s.engine("ac", formats::EngineKind::electric, 96.0f, 3'200'000.0f, 110.0f, on_ac);
    const auto diesel = s.engine("diesel", formats::EngineKind::diesel, 126.0f, 1'470'000.0f, 100.0f);
    const auto weak = s.engine("weak", formats::EngineKind::diesel, 60.0f, 220'000.0f, 90.0f);
    const auto express = s.engine("express", formats::EngineKind::diesel, 135.0f, 2'940'000.0f, 160.0f);
    const auto draisine = s.engine("draisine", formats::EngineKind::diesel, 20.0f, 300'000.0f, 80.0f);
    s.consist("Груз/Полувагоны/gondolas.con", std::vector<std::uint32_t>(10, gondola));
    s.consist("Груз/Солянка/mixed.con", {covered, gondola, covered, gondola, gondola, covered, gondola, gondola, gondola});
    s.consist("Груз/Крытые/covered.con", std::vector<std::uint32_t>(8, covered));
    s.consist("coaches.con", std::vector<std::uint32_t>(8, coach));
    s.consists.back().passenger = true;
    s.consists.back().freight = false;
    s.consist("dc.con", {dc, dc});
    s.consist("ac.con", {ac, ac});
    s.consist("diesel.con", {diesel, diesel});
    s.consist("weak.con", {weak});
    s.consist("express.con", {express});
    s.consist("draisine.con", {draisine});
    s.consist("raft.con", {ac, diesel});
    return s;
}

// The engine's name and the number of cars behind it.
std::string made_of(const server::FreightAnswer& a) {
    if (!a.train) return "none " + std::to_string(static_cast<int>(a.why));
    return a.train->engine + " + " + a.train->cars + " x" +
           std::to_string(std::count_if(a.train->entries.begin(), a.train->entries.end(), [](const formats::ConsistEntry& e) { return !e.engine; }));
}

void making() {
    const auto network = station();
    const auto industries = made_up(*network);
    const auto stock = usual_stock();
    const auto make = [&](const std::function<void(server::FreightOrder&)>& with) {
        server::FreightOrder order{.from = {1, 900.0}, .room = 900.0};
        with(order);
        return server::make_freight(stock.freight(), *industries, *network, order);
    };
    // Many orders: whatever is chosen at random keeps the rules.
    std::set<std::string> rakes;
    for (std::uint32_t seed = 1; seed <= 40; ++seed) {
        const auto a = make([&](server::FreightOrder& o) { o.seed = seed; });
        check(a.train && a.train->engine == "diesel.con", "no wire: a diesel, not the weak one, the express's, the draisine nor the raft: " + made_of(a));
        if (!a.train) return;
        const auto& t = *a.train;
        rakes.insert(t.cars);
        check(t.entries.size() == t.destinations.size() && t.entries[0].engine && t.entries[1].engine && t.destinations[0].empty(), "the engine first, going nowhere of its own");
        for (std::size_t i = 2; i < t.entries.size(); ++i)
            check(t.entries[i].name == "gondola" && t.destinations[i] == "load auto " + second_quarry, "only cars that suit, each to the nearer quarry: " + t.entries[i].name + ", " + t.destinations[i]);
        check(t.entries.size() == (t.cars == "gondolas.con" ? 12u : 8u), "all of them: " + made_of(a));
    }
    check(rakes == std::set<std::string>{"gondolas.con", "mixed.con"}, "both freight consists with gondolas are used");
    const auto same = [&](const std::uint32_t seed) { return made_of(make([&](server::FreightOrder& o) { o.seed = seed; })); };
    check(same(7) == same(7), "the same order: the same train");

    // The line. The whole route's; by the sections, to the quarry and past it.
    check(make([](auto& o) { o.line = {.mode = Mode::single_type, .supply = {3300.0f, 0.0f}}; }).train->engine == "dc.con", "3 kV: the DC engine");
    check(make([](auto& o) { o.line = {.mode = Mode::single_type, .supply = {27500.0f, 50.0f}}; }).train->engine == "ac.con", "25 kV: the AC engine");
    const auto any = make([](auto& o) { o.line.mode = Mode::by_engine; }).train->engine;
    check(any == "dc.con" || any == "ac.con", "an electrified route without its supply: an electric one: " + any);
    server::FreightLine sections{.mode = Mode::sections};
    sections.nodes.resize(12);
    const simulation::LineSupply dc{3300.0f, 0.0f}, ac{27500.0f, 50.0f};
    for (const std::uint32_t n : {1u, 2u, 3u}) sections.nodes[n] = {{.from = 0.0, .to = n == 1 ? 1000.0 : 400.0, .wire = true, .live = dc}};
    sections.nodes[4] = {{.from = 0.0, .to = 1000.0, .wire = true, .live = ac}};
    check(make([&](auto& o) { o.line = sections; }).train->engine == "dc.con", "under the DC section: the DC engine");
    check(make([&](auto& o) { o.line = sections; o.from = {4, 500.0}; }).train->engine == "diesel.con", "two kinds of current on its way: neither, a diesel");
    auto bare = sections;
    bare.nodes[1] = {{.from = 0.0, .to = 850.0, .wire = true, .live = dc}, {.from = 850.0, .to = 1000.0}};
    check(make([&](auto& o) { o.line = bare; }).train->engine == "diesel.con", "no wire where it stands: a diesel");
    auto off = sections;
    off.nodes[1] = {{.from = 0.0, .to = 1000.0, .wire = true}};
    check(make([&](auto& o) { o.line = off; }).train->engine == "diesel.con", "the section switched off: a diesel");

    // The host's choice of cars and of the place.
    check(make([](auto& o) { o.consists = "солянка"; }).train->cars == "mixed.con", "the consists by their folder's name, its case ignored");
    check(make([](auto& o) { o.consists = "крытые"; }).why == NoFreight::no_cars, "consists with no car that suits");
    check(make([](auto& o) { o.consists = "coaches"; }).why == NoFreight::no_consists && make([](auto& o) { o.consists = "нет такого"; }).why == NoFreight::no_consists,
          "no freight consist so named");
    const auto one = make([](auto& o) { o.industry = first_quarry; });
    check(one.train && one.train->destinations.back() == "load auto " + first_quarry, "one place: its cars go there: " + made_of(one));
    check(make([](auto& o) { o.industry = "Завод п.1 (выгр. угля)"; }).why == NoFreight::no_cars, "a place that only unloads, and the cars are empty");
    check(make([](auto& o) { o.industry = "нет такого"; }).why == NoFreight::no_cars, "a place that is not");
    check(make([](auto& o) { o.from = {5, 250.0}; }).why == NoFreight::no_cars, "no track leads to the quarry");
    // Spread over the places: where fewer cars go.
    const auto quarry = *industries->industries.find(first_quarry), other = *industries->industries.find(second_quarry);
    const auto sent = [&](const std::uint32_t to_first, const std::uint32_t to_second) {
        return make([&](auto& o) {
                   o.going.resize(industries->industries.all().size());
                   o.going[quarry] = to_first;
                   o.going[other] = to_second;
               }).train->destinations.back();
    };
    check(sent(10, 0) == "load auto " + second_quarry && sent(0, 10) == "load auto " + first_quarry, "the place with fewer cars going");

    // The room and the load.
    const auto short_track = make([](auto& o) { o.consists = "gondolas"; o.room = 100.0; });
    check(short_track.train && short_track.train->length <= 90.0 && made_of(short_track) == "diesel.con + gondolas.con x4", "cut to the track: " + made_of(short_track));
    check(make([](auto& o) { o.room = 35.0; }).why == NoFreight::no_room, "no room for an engine with a car");
    auto heavy = usual_stock();
    std::erase_if(heavy.consists, [](const Summary& c) { return c.locomotive && c.name != "weak.con"; });
    const auto light = server::make_freight(heavy.freight(), *industries, *network, {.from = {1, 900.0}, .room = 900.0, .consists = "gondolas"});
    check(light.train && light.train->engine == "weak.con" && light.train->entries.size() < 11, "a weak engine: as many cars as it pulls: " + made_of(light));
    std::erase_if(heavy.consists, [](const Summary& c) { return c.locomotive; });
    check(server::make_freight(heavy.freight(), *industries, *network, {.from = {1, 900.0}, .room = 900.0}).why == NoFreight::no_engine, "no engine");
    check(server::make_freight(stock.freight(), {}, *network, {.from = {1, 900.0}, .room = 900.0}).why == NoFreight::no_industries, "a route without industries");
}

// ---- the points in a game --------------------------------------------------------------------

struct Game {
    std::unique_ptr<simulation::TrackNetwork> network = station();
    simulation::Electrification line{formats::RouteElectrification{}, *network};
    std::shared_ptr<const industry::RouteIndustries> industries = made_up(*network);
    Stock stock = usual_stock();
    bool read = true; // the consists
    Recorder rec;
    server::GameServer game;
    fs::path file;
    std::unique_ptr<server::SpawnPoints> points;
    std::string told; // by load()
    double now = 0.0;
    std::vector<std::string> log;

    static server::ServerOptions options() {
        server::ServerOptions o;
        o.route_id = "testroute";
        o.description = server::game_description("TestRoute", 1);
        return o;
    }
    explicit Game(fs::path kept = {}) : game(rec, options(), *network, nullptr), file(std::move(kept)) {
        game.set_industries(industries);
        start();
        pass(0.5);
    }
    void start() {
        points.reset();
        points = std::make_unique<server::SpawnPoints>(game, server::SpawnPoints::Route{
                                                                 .network = network.get(),
                                                                 .line = &line,
                                                                 .industries = industries,
                                                                 .stock = [this] { return read ? std::optional(stock.freight()) : std::nullopt; },
                                                                 .cars = [this](const auto& entries, const float v, const std::uint32_t number) { return stock.made(entries, v, number); },
                                                                 .file = file});
        told = points->load();
    }
    void step(const double by = 0.1) {
        game.tick(now += by);
        points->step(now);
        for (auto& l : game.take_log()) log.push_back(std::move(l));
        // The maker's thread, at the clock's own pace.
        for (const auto& r : points->rows())
            if (r.state.find("being made up") != std::string::npos) return std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    void pass(const double seconds) {
        for (const double until = now + seconds; now < until;) step();
    }
    // Until there are so many trains, `most` s of the game.
    bool until(const std::size_t trains, const double most = 200.0) {
        for (const double end = now + most; now < end;) {
            if (game.trains().size() == trains) return true;
            step();
        }
        return game.trains().size() == trains;
    }
    [[nodiscard]] std::string state(const std::uint32_t id) const {
        for (const auto& r : points->rows())
            if (r.point.id == id) return r.state;
        return "no point";
    }
    [[nodiscard]] std::size_t logged(const std::string& text) const {
        return static_cast<std::size_t>(std::count_if(log.begin(), log.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; }));
    }
    std::uint32_t add(const server::SpawnPoint& p) {
        std::string error;
        const auto id = points->add(p, error);
        check(id.has_value(), "a point: " + error);
        return id.value_or(0);
    }
    server::SpawnPoint point(const std::uint32_t id) const {
        for (const auto& r : points->rows())
            if (r.point.id == id) return r.point;
        return {};
    }
    void change(const std::uint32_t id, const std::function<void(server::SpawnPoint&)>& with) {
        auto p = point(id);
        with(p);
        std::string error;
        check(points->change(p, error), "a point changed: " + error);
    }
};

void appearing() {
    Game g;
    g.pass(100.0);
    check(g.game.trains().empty() && g.points->rows().empty() && g.logged("") == 0, "no points: nothing happens");
    const auto id = g.add({.node = 1, .offset = 900.0, .forward = true, .every = 20.0});
    check(g.game.trains().empty() && g.state(id).starts_with("has 0 of 1"), "a point put: no train at once: " + g.state(id));
    g.pass(15.0);
    check(g.game.trains().empty(), "nor before its look");
    check(g.until(1, 10.0), "then one comes: " + g.state(id));
    if (g.game.trains().empty()) return;
    const auto train = g.game.trains().front();
    check(train.number == 2001 && train.subtype == 2 && train.owner.empty() && train.kind == 0 && train.stands, "a freight train nobody drives, No. 2001: " + std::to_string(train.number));
    // Its cars go somewhere in the very step it came.
    const auto going = g.game.cars_going(train.id);
    std::size_t cars = 0;
    for (const auto& c : going) cars += c.action == industry::Action::load && (c.key == first_quarry || c.key == second_quarry) ? c.cars : 0u;
    check(cars + 2 == train.cars, "every car goes to be loaded at once: " + std::to_string(cars) + " of " + std::to_string(train.cars));
    const auto places = g.game.train_places();
    check(places.size() == 1 && places[0].spans.size() == 1 && places[0].spans[0].node == 1 && std::abs(places[0].spans[0].high - 900.0) < 0.5 && places[0].spans[0].forward,
          "whole on its track, its front at the point");
    check(g.logged("train No. 2001 stands") == 1, "the journal has it");
    g.pass(120.0);
    check(g.game.trains().size() == 1 && g.state(id) == "has 1 of 1", "one is kept, no more: " + g.state(id));

    // Two: the track is taken until the first goes.
    g.change(id, [](auto& p) { p.keep = 2; });
    g.pass(60.0);
    check(g.game.trains().size() == 1 && g.state(id) == "has 1 of 2; the track is taken: train No. 2001", "the first is in the way: " + g.state(id));
    std::string error;
    check(g.game.set_number(train.id, 2050, error), "renumbered: " + error);
    // Moved on by the host (put again: a new id): still the point's.
    std::vector<std::uint64_t> numbers = g.game.car_numbers(train.id);
    const auto standing = g.game.standing_trains().front();
    auto again = server::made_train(g.stock.made(g.stock.files.at("Груз/Полувагоны/gondolas.con").entries, 0.0f, 2050), 2050);
    again.records.resize((std::min)(again.records.size(), numbers.size()));
    again.cars.resize(again.records.size());
    for (std::size_t i = 0; i < again.records.size(); ++i) again.records[i].lasting = numbers[numbers.size() - 1 - i];
    again.node = 4;
    again.offset = 900.0;
    check(g.game.remove_train(train.id, error), "taken off: " + error);
    const auto moved = g.game.add_train(std::move(again), error);
    check(moved && *moved != train.id, "and put again elsewhere: " + error);
    check(g.until(2, 60.0) && g.game.trains().size() == 2, "the second comes: " + g.state(id));
    g.pass(60.0);
    check(g.game.trains().size() == 2 && g.state(id) == "has 2 of 2", "the moved one counts by its cars: " + g.state(id));
    check(moved && g.game.remove_train(*moved, error), "the moved one taken off");
    g.pass(30.0);
    check(g.state(id).starts_with("has 1 of 2"), "it counts no more: " + g.state(id));

    // Switched off; by the host's word; removed.
    g.change(id, [](auto& p) { p.on = false; });
    for (const auto& t : g.game.trains()) check(g.game.remove_train(t.id, error), "taken off");
    g.pass(100.0);
    check(g.game.trains().empty() && g.state(id) == "switched off", "switched off: none comes: " + g.state(id));
    check(!g.points->place_now(id).starts_with("error") && g.until(1, 10.0), "but by the host's word");
    g.pass(60.0);
    check(g.game.trains().size() == 1 && g.state(id) == "switched off, its trains: 1", "one: " + g.state(id));
    (void)g.points->place_now(id);
    g.pass(10.0);
    check(g.game.trains().size() == 1 && g.logged("the train is not put: the track is taken") == 1, "asked for again: the track is taken, said once");
    check(g.points->remove(id) && !g.points->remove(id) && g.points->rows().empty() && g.game.trains().size() == 1, "removed, its train stays");
    check(g.points->place_now(id).starts_with("error"), "no such point");
}

void limits() {
    Game g;
    const auto one = g.add({.node = 1, .offset = 900.0, .every = 10.0});
    const auto two = g.add({.node = 4, .offset = 900.0, .every = 10.0});
    g.points->set_limit(1);
    check(g.until(1, 60.0), "the first");
    g.pass(60.0);
    check(g.game.trains().size() == 1 && g.state(two) == "has 0 of 1; the limit of all the points: 1", "the limit holds the second: " + g.state(two));
    check(g.points->place_now(two).starts_with("error"), "by the host's word too");
    g.points->set_limit(5);
    check(g.until(2, 60.0) && g.state(two) == "has 1 of 1", "raised: " + g.state(two));
    std::set<std::uint32_t> numbers;
    for (const auto& t : g.game.trains()) numbers.insert(t.number);
    check(numbers == std::set<std::uint32_t>{2001, 2002}, "each its number");

    // The game paused; the server late.
    std::string error;
    for (const auto& t : g.game.trains()) check(g.game.remove_train(t.id, error), "taken off");
    g.game.set_paused(true);
    g.pass(60.0);
    check(g.game.trains().empty() && g.state(one) == "has 0 of 1; the game is paused", "paused: " + g.state(one));
    g.game.set_paused(false);
    check(g.until(2, 60.0), "again");
    for (int i = 0; i < 6; ++i) g.step(0.5);
    for (const auto& t : g.game.trains()) check(g.game.remove_train(t.id, error), "taken off");
    g.pass(30.0);
    check(g.game.trains().empty() && g.state(one) == "has 0 of 1; the server does not keep up, no trains are put", "late: " + g.state(one));
    check(g.until(2, 120.0), "it keeps up again: " + g.state(one));

    // The consists are still being read.
    Game early;
    early.read = false;
    const auto waits = early.add({.node = 1, .offset = 900.0, .every = 10.0});
    early.pass(40.0);
    check(early.game.trains().empty() && early.state(waits) == "has 0 of 1; the consists are still being read", "not read yet: " + early.state(waits));
    early.read = true;
    check(early.until(1, 20.0), "read");
}

// Where a train may be put: GameServer::check_place, and a point there.
void track() {
    using Why = server::GameServer::PlaceCheck::Why;
    Game g;
    std::string error;
    const auto why = [&](const std::uint32_t node, const double offset, const bool forward, const double length) { return g.game.check_place(node, offset, forward, length).why; };
    check(why(1, 900.0, true, 500.0) == Why::free && why(1, 100.0, false, 500.0) == Why::free, "free track, either way");
    check(why(1, 400.0, true, 500.0) == Why::no_track && why(4, 900.0, false, 500.0) == Why::no_track, "off the track's end");
    check(why(7, 0.0, true, 10.0) == Why::no_track && why(99, 0.0, true, 10.0) == Why::no_track && why(1, 1200.0, true, 10.0) == Why::no_track, "no track there");
    // Over junction 7: main 2 is set, the loop 3 is not.
    check(why(2, 200.0, true, 500.0) == Why::free, "over a junction that lies for it");
    check(why(3, 200.0, true, 500.0) == Why::junction, "over one that lies the other way");
    check(why(3, 300.0, true, 200.0) == Why::free && why(3, 370.0, true, 200.0) == Why::junction && why(3, 220.0, true, 200.0) == Why::junction,
          "the loop itself is free, but not close by its junctions");
    check(g.game.set_junction(7, std::nullopt, true, error), "locked: " + error);
    check(why(2, 200.0, true, 500.0) == Why::junction && why(1, 980.0, true, 200.0) == Why::junction && why(1, 900.0, true, 200.0) == Why::free, "a locked junction under it or by it");
    check(g.game.set_junction(7, std::nullopt, false, error), "unlocked: " + error);

    // A standing train: on it, near it, far from it.
    const auto put = [&](const std::uint32_t node, const double offset, const std::uint16_t kind, const std::uint8_t state) {
        auto t = server::made_train(g.stock.made(g.stock.files.at("Груз/Полувагоны/gondolas.con").entries, 0.0f, 3000), 3000);
        t.node = node;
        t.offset = offset;
        t.kind = kind;
        t.state = state;
        const auto id = g.game.add_train(std::move(t), error);
        check(id.has_value(), "a train: " + error);
        return id.value_or(0);
    };
    const auto stands = put(1, 400.0, 0, 0); // 260..400
    check(g.game.check_place(1, 450.0, true, 100.0).by == stands && why(1, 450.0, true, 100.0) == Why::train, "on it");
    check(why(1, 520.0, true, 100.0) == Why::train && why(1, 600.0, true, 100.0) == Why::free && why(1, 220.0, true, 100.0) == Why::train && why(1, 200.0, true, 100.0) == Why::free,
          "50 m apart");
    // Its route over the station: nobody on its way, the loop is free.
    std::string result;
    check(g.game.lay_free_route_to(stands, {4, 500.0, true}, false, result), "a route: " + result);
    check(why(2, 300.0, true, 200.0) == Why::route && why(4, 300.0, true, 100.0) == Why::route && why(1, 300.0, true, 30.0) != Why::free, "on its way");
    check(why(4, 900.0, true, 200.0) == Why::free, "past its end");
    const auto held = g.add({.node = 2, .offset = 300.0, .every = 10.0});
    g.pass(40.0);
    check(g.game.trains().size() == 1 && g.state(held) == "has 0 of 1; the track is on the route of train No. 3000", "the point waits: " + g.state(held));
    check(g.points->remove(held) && g.game.remove_train(stands, error), "taken off");

    // A running train, nobody's rails far ahead of it.
    const auto runs = put(1, 200.0, 2, 2);
    for (int i = 0; i < 200 && g.now < 60.0; ++i) g.step(0.1);
    double speed = 0.0, at = 0.0;
    for (const auto& t : g.game.train_places())
        if (t.id == runs) {
            speed = t.speed;
            at = t.spans.back().high;
        }
    check(speed > 2.0, "it runs: " + std::to_string(speed));
    check(why(4, 100.0, true, 40.0) == (1000.0 + 400.0 + 60.0 - at < 300.0 + speed * 60.0 ? Why::train : Why::free), "a minute's way ahead of it is its own");
}

void nothing_suits() {
    Game g;
    const auto id = g.add({.node = 5, .offset = 400.0, .every = 10.0}); // a track of its own
    g.pass(2000.0);
    check(g.game.trains().empty() && g.state(id) == "has 0 of 1; no installed cars suit the industries the track leads to", "nothing suits: " + g.state(id));
    check(g.logged("no installed cars suit") == 1, "told once in half an hour: " + std::to_string(g.logged("no installed cars suit")));
    g.change(id, [](auto& p) { p.consists = "нет такого"; });
    g.pass(30.0);
    check(g.state(id).find("no freight consist has \"нет такого\"") != std::string::npos && g.logged("no freight consist has") == 1, "another reason: " + g.state(id));
    g.change(id, [](auto& p) {
        p.consists.clear();
        p.node = 1;
        p.offset = 900.0;
    });
    check(g.until(1, 60.0), "moved where it suits: " + g.state(id));
    // Cars whose files do not read.
    Game broken;
    const auto bad = broken.add({.node = 1, .offset = 900.0, .every = 10.0});
    server::SpawnPoints failing(broken.game, {.network = broken.network.get(),
                                              .line = &broken.line,
                                              .industries = broken.industries,
                                              .stock = [&] { return std::optional(broken.stock.freight()); },
                                              .cars = [](const auto&, float, std::uint32_t) {
                                                  server::ConsistTrain none;
                                                  none.error = "t\\gondola.wag: no file";
                                                  return none;
                                              }});
    std::string error;
    check(broken.points->remove(bad) && failing.add({.node = 1, .offset = 900.0, .every = 10.0}, error), "a point: " + error);
    for (int i = 0; i < 3000; ++i) {
        broken.game.tick(broken.now += 0.1);
        failing.step(broken.now);
        if (failing.rows()[0].state.find("being made up") != std::string::npos) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::size_t told = 0;
    for (const auto& l : broken.game.take_log()) told += l.find("the train could not be made: t\\gondola.wag: no file") != std::string::npos ? 1u : 0u;
    check(told == 1 && failing.rows()[0].trouble && broken.game.trains().empty(), "a car that does not read: told once");
}

void kept() {
    const auto folder = tests::test_temp_folder("openrts-spawn-points");
    fs::remove_all(folder);
    const auto file = folder / "server" / "route" / "spawn_points.json5";
    {
        Game g(file);
        check(g.told.empty() && !fs::exists(file), "no points: no file");
        const auto id = g.add({.name = "Каневская \"юг\"", .node = 1, .offset = 900.25, .forward = true, .keep = 2, .every = 15.0, .consists = "Полувагоны", .industry = second_quarry});
        (void)g.add({.node = 4, .offset = 100.0, .forward = false, .on = false});
        g.points->set_limit(7);
        check(g.until(1, 60.0), "its train: " + g.state(id));
        // The server's new run on the same game: the train counts by its cars.
        g.start();
        check(g.told == "points where trains appear: 2" && g.points->limit() == 7, "read: " + g.told);
        const auto p = g.point(id), q = g.point(id + 1);
        check(p.name == "Каневская \"юг\"" && p.node == 1 && p.offset == 900.25 && p.forward && p.on && p.keep == 2 && p.every == 15.0 && p.consists == "Полувагоны" && p.industry == second_quarry,
              "the point as it was");
        check(q.name.empty() && q.node == 4 && !q.forward && !q.on, "the other too");
        g.pass(5.0);
        check(g.state(id).starts_with("has 1 of 2"), "its train is known by the cars: " + g.state(id));
        check(g.points->remove(id + 1), "removed");
        g.start();
        check(g.points->rows().size() == 1 && g.add({.node = 4, .offset = 500.0}) == id + 2, "a removed point's number is no other's");
        check(g.points->remove(id + 2), "removed too");
    }
    {
        // The server's next run, nothing put back: its cars are others, the
        // point's train of the run before is not there.
        Game g(file);
        const auto id = g.points->rows().at(0).point.id;
        auto same = server::made_train(g.stock.made(g.stock.files.at("diesel.con").entries, 0.0f, 3000), 3000);
        for (const auto& e : g.stock.files.at("Груз/Полувагоны/gondolas.con").entries) {
            auto more = g.stock.made({e}, 0.0f, 3000);
            same.records.push_back(more.records[0]);
            same.cars.push_back(more.cars[0]);
        }
        same.node = 4;
        same.offset = 900.0;
        std::string error;
        const auto host = g.game.add_train(std::move(same), error);
        check(host.has_value(), "the host's own train of the same cars: " + error);
        g.pass(5.0);
        check(g.state(id).starts_with("has 0 of 2"), "it is not the point's: " + g.state(id));
        check(g.until(2, 60.0), "the point's own comes: " + g.state(id));
        g.pass(5.0);
        check(g.state(id).starts_with("has 1 of 2"), "one, not the last run's too: " + g.state(id));
    }
    const auto write = [&](const std::string& text) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    };
    const auto text = [](const fs::path& f) {
        std::ifstream in(f, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const std::string cut = "{ format: \"openrts-spawn-points\", version: 1, points: [ { id: 1, node: 1, off";
    write(cut);
    {
        Game g(file);
        check(g.points->rows().empty() && g.told.find("were not read") != std::string::npos, "a broken file: told: " + g.told);
        const auto aside = fs::path(file) += ".broken";
        check(!fs::exists(file) && text(aside) == cut, "and kept aside");
        (void)g.add({.node = 1, .offset = 900.0});
        check(fs::exists(file) && text(aside) == cut, "the next save leaves it be");
    }
    write("{ format: \"openrts-spawn-points\", version: 2, points: [] }");
    check(Game(file).told.find("made by a newer openRTS") != std::string::npos, "a newer file");
    write("[1, 2]");
    check(Game(file).told.find("not a list of points") != std::string::npos, "another file");
    // Values out of bounds, a point off the track.
    write("{ format: \"openrts-spawn-points\", version: 1, limit: 1e9, points: [ { id: 3, node: 1, offset: 900, on: true, keep: 1e6, every: -5 }, { id: 4, node: 77, offset: 1 }, "
          "{ id: 5, node: 1, offset: NaN }, { id: 3, node: 1, offset: 10 }, 7 ] }");
    {
        Game g(file);
        const auto p = g.point(3);
        check(g.points->rows().size() == 2 && p.keep == server::SpawnPoints::most_kept && p.every == server::SpawnPoints::shortest_look && g.points->limit() == server::SpawnPoints::most_trains,
              "bounded: " + g.told);
        check(g.told.find("left out, not on this route's track: 3") != std::string::npos, "those off the track told: " + g.told);
    }
    fs::remove_all(folder);
}

void console() {
    Game g;
    const auto say = [&](const std::string& line) { return g.points->command(server::command_words(line)); };
    check(say("spawn").find("no points") != std::string::npos, "none: " + say("spawn"));
    check(say("spawn add 1 900 forward Карьер юг").starts_with("point 1 is put"), "added");
    check(say("spawn 1 keep 3").find("has 0 of 3") != std::string::npos && say("spawn 1 every 30").find("every 30 s") != std::string::npos, "how many, how often: " + say("spawn 1"));
    check(say("spawn 1 consists Полувагоны").find("; consists: Полувагоны") != std::string::npos && g.point(1).consists == "Полувагоны", "the cars");
    std::uint32_t number = 0;
    for (const auto& p : g.game.work_places())
        if (p.key == second_quarry) number = p.number;
    check(say("spawn 1 place " + std::to_string(number)).find("; place: ") != std::string::npos && g.point(1).industry == second_quarry, "the place by its number: " + say("spawn 1"));
    check(say("spawn 1 place 999").starts_with("error") && say("spawn 1 place any").find("; place: ") == std::string::npos && g.point(1).industry.empty(), "no such place; any");
    check(say("spawn 1 consists any").find("; consists: ") == std::string::npos, "any cars");
    check(say("spawn 1 move 4 500.5 back").find("node 4 at") != std::string::npos && !g.point(1).forward && g.point(1).name == "Карьер юг", "moved, its name kept");
    check(say("spawn 1 move 7 1 back").starts_with("error") && g.point(1).node == 4, "not off the track");
    check(say("spawn 1 off").find("switched off") != std::string::npos && !g.point(1).on && say("spawn 1 on").find("has 0 of 3") != std::string::npos, "off and on");
    check(say("spawn limit 4").find("at most 4") != std::string::npos && g.points->limit() == 4, "the limit");
    for (const auto* wrong : {"spawn 1 keep 0", "spawn 1 keep x", "spawn 1 fly", "spawn add 1 900", "spawn add 1 900 up", "spawn limit", "spawn what"})
        check(say(wrong).starts_with("usage"), std::string("how it is used: ") + wrong);
    check(say("spawn 9 now").starts_with("error") && say("spawn 1 remove").find("removed") != std::string::npos && g.points->rows().empty(), "removed");
}

// The number's parity by the signals' names.
void direction() {
    const auto network = station();
    std::vector<simulation::SignalHead> heads;
    std::map<std::uint32_t, std::string> names;
    const auto signal = [&](const std::string& name, const std::uint32_t node, const double offset, const bool forward) {
        simulation::SignalHead h;
        h.placed = true;
        h.node = node;
        h.offset = offset;
        h.forward = forward;
        h.track_item = static_cast<std::uint32_t>(heads.size() + 1);
        heads.push_back(h);
        names[h.track_item] = name;
    };
    const auto parity = [&](const std::uint32_t node, const double offset, const bool forward) { return server::track_parity(*network, heads, names, {node, offset, forward}); };
    check(parity(1, 100.0, true) == 0, "no signals: not known");
    signal("М5", 1, 300.0, true);
    signal("Ч", 1, 900.0, true);
    signal("Н2", 4, 100.0, false);
    signal("7", 4, 600.0, false);
    check(parity(1, 100.0, true) == 1 && parity(1, 950.0, false) == -1, "towards Ч: even, the other way odd; a shunting signal says nothing");
    check(parity(2, 100.0, true) == 1, "Н2 faces the other way: even");
    check(parity(4, 900.0, false) == -1 && parity(4, 300.0, false) == -1 && parity(4, 300.0, true) == 1, "the block's 7 and Н2: odd");
}

// ---- with the content ------------------------------------------------------------------------

void content(const std::string& root, const std::string& folder, const bool electric) {
    std::string error;
    const auto route = server::ServerRoute::load(core::utf8_path(root), folder, error);
    check(route != nullptr, folder + ": " + error);
    if (!route) return;
    route->start_consist_summaries();
    while (!route->consist_summaries()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    auto parts = server::SpawnPoints::Route::of(*route);
    parts.file.clear();
    const auto stock = *parts.stock();
    auto& network = route->network();
    const auto line = server::FreightLine::of(route->line(), network);
    check((line.mode != Mode::none) == electric, folder + ": its line");
    // Along the whole route: every long track a place.
    std::size_t made = 0, places = 0, electrics = 0, wired = 0;
    double longest_ms = 0.0, longest_way = 0.0;
    std::map<int, std::size_t> none;
    std::set<std::string> engines, goals;
    std::map<std::string, const server::ServerRoute::ConsistSummary*> by_name;
    for (const auto& c : *stock.consists) by_name.emplace(c.name, &c);
    for (std::uint32_t n = 1; n < network.node_count(); ++n) {
        const auto* node = network.node(n);
        if (!node || node->kind != formats::TrackNodeKind::vector || node->length < 500.0 || n % 5 != 0) continue;
        ++places;
        server::FreightOrder order{.from = {n, node->length - 60.0}, .room = node->length - 120.0, .seed = n, .line = line};
        const auto began = std::chrono::steady_clock::now();
        const auto answer = server::make_freight(stock, *route->industries(), network, order);
        longest_ms = (std::max)(longest_ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
        if (!answer.train) {
            ++none[static_cast<int>(answer.why)];
            continue;
        }
        ++made;
        const auto& t = *answer.train;
        engines.insert(t.engine);
        check(t.length <= order.room && t.length > 0.0, folder + ": a train longer than its track");
        std::optional<simulation::LineSupply> here;
        if (n < line.nodes.size())
            for (const auto& p : line.nodes[n])
                if (order.from.offset >= p.from && order.from.offset <= p.to) here = p.live;
        wired += here ? 1u : 0u;
        const auto& head = *by_name.at(t.engine);
        if (!head.electric.empty()) {
            ++electrics;
            check(here && std::all_of(head.electric.begin(), head.electric.end(), [&](const auto& e) { return simulation::Electrification::works_on(e, *here); }),
                  folder + ": " + t.engine + " under a line it does not run on");
        }
        for (std::size_t i = 0; i < t.entries.size(); ++i) {
            if (t.entries[i].engine) continue;
            const auto to = industry::destination_from(t.destinations[i]);
            const auto place = to ? route->industries()->industries.find(to->industry) : std::nullopt;
            check(place && route->industries()->industries.distance(*place, order.from), folder + ": a car goes nowhere, or where no track leads: " + t.entries[i].name);
            if (to) goals.insert(to->industry);
            if (place) longest_way = (std::max)(longest_way, route->industries()->industries.distance(*place, order.from).value_or(0.0));
        }
    }
    std::cout << "  " << folder << ": " << made << " trains of " << places << " places (" << electrics << " by electric engines, the line over " << wired << "), " << engines.size()
              << " engines, to " << goals.size() << " places, up to " << longest_way / 1000.0 << " km, " << longest_ms << " ms at most";
    for (const auto& [why, count] : none) std::cout << "; none, reason " << why << ": " << count;
    std::cout << '\n';
    check(made > 0 && (electric ? electrics > 0 : electrics == 0), folder + ": trains, by the line");

    // A point of the real route in a game, up to a train on its track.
    Recorder rec;
    server::ServerOptions options;
    options.route_id = folder;
    server::GameServer game(rec, options, network, route->signals());
    game.set_industries(route->industries());
    server::SpawnPoints points(game, std::move(parts));
    std::uint32_t at = 0;
    for (std::uint32_t n = 1; n < network.node_count() && at == 0; ++n) {
        const auto* node = network.node(n);
        if (node && node->kind == formats::TrackNodeKind::vector && node->length > 900.0 &&
            server::make_freight(stock, *route->industries(), network, {.from = {n, node->length - 60.0}, .room = node->length - 120.0, .line = line}).train)
            at = n;
    }
    std::cout << "    a point at node " << at << ", " << (at != 0 ? network.node(at)->length - 60.0 : 0.0) << " m\n";
    check(at != 0 && points.add({.node = at, .offset = network.node(at)->length - 60.0, .every = 10.0}, error), folder + ": a point: " + error);
    double now = 0.0, slowest = 0.0;
    for (int i = 0; i < 1200 && game.trains().empty(); ++i) {
        game.tick(now += 0.1);
        const auto began = std::chrono::steady_clock::now();
        points.step(now);
        slowest = (std::max)(slowest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(game.trains().size() == 1, folder + ": a train comes: " + points.rows()[0].state);
    for (const auto& l : game.take_log()) std::cout << "    " << l << '\n';
    if (!game.trains().empty()) {
        std::uint32_t going = 0;
        for (const auto& c : game.cars_going(game.trains().front().id)) going += c.cars;
        const auto t = game.trains().front();
        check(going > 0 && going + static_cast<std::uint32_t>(std::count(t.engines.begin(), t.engines.end(), true)) == t.cars, folder + ": every car of it goes somewhere: " + std::to_string(going));
        const auto parity = route->signals() ? server::track_parity(network, route->signals()->heads(), route->signal_item_names(), {at, network.node(at)->length - 60.0, true}) : 0;
        check(t.number >= 2001 && t.number <= 2998 && (parity == 0 || (t.number % 2 == 0) == (parity > 0)), folder + ": its number");
        std::cout << "    No. " << t.number << ", the longest step " << slowest << " ms\n";
    }
}

} // namespace

int main(int argc, char* argv[]) {
    core::Utf8CommandLine command_line(argc, argv);
    core::utf8_console();
    ui::set_ui_language(ui::UiLanguage::english);
    std::cout << std::unitbuf;
    if (argc > 1) {
        content(argv[1], "Kuban_RTS", true);
        content(argv[1], "Uspensk_RTS", false);
    } else {
        making();
        appearing();
        limits();
        track();
        nothing_suits();
        kept();
        console();
        direction();
    }
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "ok\n";
    return 0;
}
