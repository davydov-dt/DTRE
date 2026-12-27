// Where the cars of a network game go to be worked (docs/cargo.md,
// "Destinations"; docs/server.md): the server chooses as trains appear and
// their cargo changes, tells the players of revision 5, takes the host's
// orders, keeps each car's through cuts, couplings and placements. With an
// installation: Kuban's industries, a consist of it, the console's command.
#include <algorithm>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/net/packages.hpp>
#include <openrts/net/placement.hpp>
#include <openrts/net/play.hpp>
#include <openrts/net/v2/messages.hpp>
#include <openrts/net/world.hpp>
#include <openrts/server/console.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/ui/cargo_text.hpp>
#include <openrts/ui/text.hpp>

#include "freight_on_route.hpp"
#include "industry_station.hpp"

namespace {

using namespace openrts;
using namespace openrts::industry_station;
using industry::Action;
using net::v2::MessageType;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

constexpr std::uint16_t P(const net::Package p) { return static_cast<std::uint16_t>(p); }

struct Recorder final : server::Transport {
    std::map<server::ConnectionId, std::vector<net::v2::Message>> messages;
    void send(server::ConnectionId, net::Bytes) override {}
    void send_message(const server::ConnectionId to, const std::uint32_t type, net::Bytes body) override { messages[to].push_back({type, std::move(body)}); }
    void close(server::ConnectionId) override {}
    std::vector<net::v2::CarDestinations> told(const server::ConnectionId c) {
        std::vector<net::v2::CarDestinations> out;
        for (const auto& m : messages[c]) {
            if (m.type != static_cast<std::uint32_t>(MessageType::car_destinations)) continue;
            if (auto read = net::v2::decode_car_destinations(m.body)) out.push_back(std::move(*read));
        }
        messages[c].clear();
        return out;
    }
};

const std::string quarry = "Карьер п.3 (погр. щебня)", trestle = "Станция п.2 (выгр. щебня)", works = "Завод п.1 (выгр. угля)";

formats::WagonDefinition wagon() {
    formats::WagonDefinition car;
    car.length = 14.0f;
    car.width = 3.0f;
    car.height = 3.0f;
    car.mass = 23000.0f;
    return car;
}

std::shared_ptr<const industry::RouteIndustries> made_up(const simulation::TrackNetwork& network) {
    auto route = std::make_shared<industry::RouteIndustries>();
    auto type = gondola_type();
    type.filenames = {"gondola.wag", "gondola-1e.wag"};
    route->descriptions.wagons.push_back(std::move(type));
    route->industries = quarry_yard().build(network);
    return route;
}

server::NewTrain rake(const formats::WagonDefinition& car, const std::vector<std::u16string>& files, const double offset, const std::uint32_t number) {
    server::NewTrain t;
    for (std::uint32_t i = 0; i < files.size(); ++i) {
        t.cars.push_back({.definition = &car});
        net::TrainCar record;
        record.file = files[i];
        record.uid = (number << 18) | i;
        record.mass = car.mass;
        record.width = car.width;
        record.length = car.length;
        record.height = car.height;
        t.records.push_back(record);
    }
    t.node = 1;
    t.offset = offset;
    t.number = number;
    t.top_speed = 20.0f;
    return t;
}

net::Bytes cargo_package(const std::uint32_t train, const std::uint32_t car, const std::vector<simulation::CarLoad>& loads) {
    net::WireWriter w;
    w.u32(train);
    w.u32(car);
    const auto body = net::placement_cargo(loads);
    if (body.empty()) {
        // A car emptied: as the game tells it.
        return net::encode_openrts_car_cargo({.train = train, .car = car});
    }
    w.bytes(body);
    return w.take();
}

std::string text(const std::vector<server::CarsGoing>& going) {
    std::string out;
    for (const auto& g : going) out += std::to_string(static_cast<int>(g.action)) + (g.by_hand ? "h " : " ") + g.key + " x" + std::to_string(g.cars) + "; ";
    return out;
}

void network_game() {
    auto network = station();
    const auto car = wagon();
    Recorder rec;
    server::ServerOptions options;
    options.route_id = "testroute";
    options.description = server::game_description("TestRoute", 1);
    options.protocol = 2;
    server::GameServer game(rec, options, *network, nullptr);
    check(!game.has_industries() && game.work_places().empty(), "no industries set: none");
    game.set_industries(made_up(*network));
    std::string error;
    double now = 0.0;
    game.tick(now);
    const auto pass = [&](const double seconds) {
        for (double t = 0.0; t < seconds; t += 0.25) game.tick(now += 0.25);
    };
    const auto join = [&](const server::ConnectionId c, const std::string& nick, const std::uint32_t newest) {
        game.connected(c, "127.0.0.1:" + std::to_string(c));
        game.received_message(c, static_cast<std::uint32_t>(MessageType::hello),
                              net::v2::encode(net::v2::Hello{.oldest = 1, .newest = newest, .program = "test", .nick = nick}));
        game.received(c, P(net::Package::openrts_hello), net::encode_openrts_hello(net::openrts_player_features));
        game.received(c, P(net::Package::snapshot), {});
    };

    // A train the server put down: its wagons go to be loaded, the car that
    // carries nothing nowhere. Ann (this revision) has it with the world,
    // Bob (revision 4) is told nothing he does not know.
    const auto a = game.add_train(rake(car, {u"t\\gondola.wag", u"t\\gondola.wag", u"t\\gondola.wag", u"t\\coach.wag"}, 700.0, 2001), error);
    check(a.has_value(), "a rake: " + error);
    if (!a) return;
    pass(1.5);
    check(text(game.cars_going(*a)) == "1 " + quarry + " x3; ", "three gondolas to the quarry: " + text(game.cars_going(*a)));
    join(1, "Ann", net::v2::revision);
    join(2, "Bob", 4);
    std::vector<std::uint64_t> ids;
    {
        const auto got = rec.told(1);
        check(got.size() == 1 && got[0].whole && got[0].places.size() == 4 && got[0].cars.size() == 3, "Ann's world: the places, the three cars");
        if (got.empty()) return;
        for (const auto& c : got[0].cars) ids.push_back(net::v2::value(c.car));
        const auto place = std::find_if(got[0].places.begin(), got[0].places.end(), [&](const auto& p) { return p.id == got[0].cars[0].place; });
        check(place != got[0].places.end() && place->name == "Карьер" && place->tracks == "3, 4" && got[0].cars[0].action == 1, "to be loaded at the quarry, tracks 3, 4");
        check(rec.told(2).empty(), "Bob of revision 4: not told");
    }
    check(ids == game.car_numbers(*a) || (ids.size() == 3 && std::equal(ids.begin(), ids.end(), game.car_numbers(*a).begin())), "by the cars' lasting numbers");

    // Ann loads the first car full: it goes on to be unloaded; half full it
    // stays.
    check(game.assign(*a, "Ann", error), "Ann drives it: " + error);
    const auto gravel = formats::CargoKinds{}.find(std::string_view("gravel"))->code;
    const auto load = [&](const float volume) {
        return std::vector<simulation::CarLoad>{{.cargo = gravel, .area = 1, .volume = volume, .mass = volume * 1500.0f}};
    };
    game.received(1, P(net::Package::car_cargo), cargo_package(*a, 0, load(20.0f)));
    pass(1.25);
    check(rec.told(1).empty(), "half full: still to be loaded");
    game.received(1, P(net::Package::car_cargo), cargo_package(*a, 0, load(3.0f * 1.4f * 12.0f)));
    pass(1.25);
    {
        const auto got = rec.told(1);
        check(got.size() == 1 && !got[0].whole && got[0].places.empty() && got[0].cars.size() == 1 && net::v2::value(got[0].cars[0].car) == ids[0] &&
                  got[0].cars[0].action == 2,
              "full: Ann told of that car alone");
        check(text(game.cars_going(*a)) == "2 " + trestle + " x1; 1 " + quarry + " x2; ", "it to the trestle, the others as before: " + text(game.cars_going(*a)));
        check(rec.told(2).empty(), "Bob still not");
    }
    // A player has no say: the server takes no such message from him.
    game.received_message(1, static_cast<std::uint32_t>(MessageType::car_destinations),
                          net::v2::encode(net::v2::CarDestinations{.cars = {{.car = static_cast<net::v2::CarId>(ids[1]), .by_hand = true}}}));
    pass(1.25);
    check(rec.told(1).empty() && game.cars_going(*a).size() == 2, "a player's own: left");

    // The host's order: the places that can work the car, the coal's too.
    const auto suiting = game.places_for_cars(*a, 0u);
    check(suiting.size() == 2 && suiting[0].key == trestle && suiting[0].fit == industry::Fit::sure && suiting[1].key == works &&
              suiting[1].fit == industry::Fit::other && suiting[0].distance > 0.0,
          "the loaded car's places");
    const auto all_places = game.places_for_cars(*a);
    check(all_places.size() == 4 && all_places[0].cars == 2, "the train's places, both loads and unloads: " + std::to_string(all_places.size()));
    using Order = server::GameServer::DestinationOrder;
    check(game.order_destination(*a, {.place = works, .action = Action::unload}, "test", error) == 1 && rec.told(1).size() == 1, "one of the train suits: " + error);
    check(text(game.cars_going(*a)) == "2h " + works + " x1; 1 " + quarry + " x2; ", "by hand: " + text(game.cars_going(*a)));
    check(game.order_destination(*a, {.place = works, .action = Action::load}, "test", error) == 0 && !error.empty(), "the works load nothing");
    check(game.order_destination(*a, {.place = "нет такого", .action = Action::load}, "test", error) == 0, "no such place");
    check(game.order_destination(99, {.place = works, .action = Action::unload}, "test", error) == 0, "no such train");
    check(game.order_destination(*a, {.what = Order::What::nowhere, .car = 3u}, "test", error) == 0, "a coach has none to take");
    check(game.order_destination(*a, {.what = Order::What::nowhere, .car = 2u}, "test", error) == 1, "the third gondola nowhere");
    pass(1.25);
    check(text(game.cars_going(*a)) == "2h " + works + " x1; 1 " + quarry + " x1; 0h  x1; ", "each its own: " + text(game.cars_going(*a)));

    // Cut before the second car: each part has its cars' own; saved, taken
    // off, put again: as they were.
    check(game.unassign(*a, error), "Ann leaves it: " + error);
    check(game.cut(*a, 1, error), "cut: " + error);
    pass(1.25);
    std::string both;
    for (const auto& t : game.trains()) both += text(game.cars_going(t.id));
    check(both.find("2h " + works + " x1") != std::string::npos && both.find("1 " + quarry + " x1; 0h  x1") != std::string::npos, "kept through the cut: " + both);
    const auto saved = net::write_placement(server::standing_placement(game));
    check(saved.find("destination unload hand " + works + "\n") != std::string::npos && saved.find("destination load auto " + quarry + "\n") != std::string::npos &&
              saved.find("destination none hand\n") != std::string::npos,
          "in the placement: " + saved);
    std::string problem;
    const auto read = net::read_placement(saved, problem);
    check(read.size() == 2 && problem.empty(), "read back: " + problem);
    std::vector<std::uint32_t> gone;
    for (const auto& t : game.trains()) gone.push_back(t.id);
    for (const auto id : gone) check(game.remove_train(id, error), "taken off: " + error);
    pass(1.25);
    (void)rec.told(1);
    for (const auto& t : read) {
        const auto place = net::place_of(t);
        std::vector<std::u16string> files;
        for (const auto& c : place.cars) files.push_back(c.folder + u"\\" + c.name + u".wag");
        // Apart: cut, they stand buffer to buffer.
        auto train = rake(car, files, place.offset - (&t == &read.front() ? 0.0 : 100.0), t.number);
        train.forward = place.forward;
        for (std::size_t i = 0; i < place.cars.size(); ++i) {
            train.records[i].lasting = place.cars[i].lasting;
            train.destinations.push_back(place.cars[i].destination);
            train.cargo.push_back(place.cars[i].cargo);
        }
        const auto put = game.add_train(std::move(train), problem);
        check(put.has_value(), "put again: " + problem);
    }
    pass(1.25);
    std::string again;
    for (const auto& t : game.trains()) again += text(game.cars_going(t.id));
    check(again == both, "put again: as they were: " + again);

    // Given back to the server, unloaded: the next work.
    const auto trains = game.trains();
    for (const auto& t : trains) (void)game.order_destination(t.id, {.what = Order::What::by_itself}, "test", error);
    std::string back;
    for (const auto& t : trains) back += text(game.cars_going(t.id));
    check(back.find('h') == std::string::npos && back.find("2 " + trestle + " x1") != std::string::npos && back.find("1 " + quarry + " x2") != std::string::npos,
          "the server's choice again: " + back);
    for (const auto& t : trains) {
        const auto going = game.cars_going(t.id);
        if (going.empty() || going[0].action != Action::unload) continue;
        check(game.assign(t.id, "Ann", error), "Ann takes the loaded part: " + error);
        game.received(1, P(net::Package::car_cargo), cargo_package(t.id, 0, {}));
        pass(1.25);
        check(text(game.cars_going(t.id)) == "1 " + quarry + " x1; ", "unloaded: to the quarry again: " + text(game.cars_going(t.id)));
        // What another program says of a cargo openRTS cannot read.
        net::WireWriter w;
        w.u32(t.id);
        w.u32(0);
        w.u32(3);
        game.received(1, P(net::Package::car_cargo), w.take());
        pass(1.25);
        check(game.cars_going(t.id).empty(), "a cargo openRTS does not read: nowhere");
    }
}

void route_without() {
    auto network = station();
    const auto car = wagon();
    Recorder rec;
    server::ServerOptions options;
    options.route_id = "testroute";
    options.protocol = 2;
    server::GameServer game(rec, options, *network, nullptr);
    game.set_industries(std::make_shared<industry::RouteIndustries>());
    std::string error;
    game.tick(0.0);
    const auto a = game.add_train(rake(car, {u"t\\gondola.wag"}, 700.0, 2001), error);
    for (double now = 0.25; now < 2.0; now += 0.25) game.tick(now);
    game.connected(1, "127.0.0.1:1");
    game.received_message(1, static_cast<std::uint32_t>(MessageType::hello), net::v2::encode(net::v2::Hello{.program = "test", .nick = "Ann"}));
    game.received(1, P(net::Package::openrts_hello), net::encode_openrts_hello(net::openrts_player_features));
    game.received(1, P(net::Package::snapshot), {});
    check(a && !game.has_industries() && game.cars_going(*a).empty() && game.places_for_cars(*a).empty() && rec.told(1).empty(), "a route without pickups: nothing told");
    check(game.order_destination(*a, {.what = server::GameServer::DestinationOrder::What::nowhere}, "test", error) == 0 && !error.empty(), "nor ordered");
    check(net::write_placement(server::standing_placement(game)).find("destination") == std::string::npos, "nor saved");
}

// A car whose WagonType gives no limit, full by its loaded pair's load
// (docs/cargo.md, "A car's weight limit") long before its room: loaded for
// the server as for the player who loaded it.
void full_by_weight() {
    auto network = station();
    auto limited = wagon();
    limited.pair_load = 30000.0f;
    const auto plain = wagon();
    Recorder rec;
    server::ServerOptions options;
    options.route_id = "testroute";
    options.protocol = 2;
    server::GameServer game(rec, options, *network, nullptr);
    game.set_industries(made_up(*network));
    std::string error;
    double now = 0.0;
    game.tick(now);
    const auto pass = [&](const double seconds) {
        for (double t = 0.0; t < seconds; t += 0.25) game.tick(now += 0.25);
    };
    const auto a = game.add_train(rake(limited, {u"t\\gondola.wag"}, 700.0, 2001), error);
    check(a.has_value(), "a car with a pair: " + error);
    const auto b = game.add_train(rake(plain, {u"t\\gondola.wag"}, 300.0, 2003), error);
    check(b.has_value(), "a car without: " + error);
    if (!a || !b) return;
    pass(1.5);
    const auto gravel = formats::CargoKinds{}.find(std::string_view("gravel"))->code;
    // Of 50 m³ of its room.
    const auto poured = [&](const float mass) { return net::placement_cargo(std::vector<simulation::CarLoad>{{.cargo = gravel, .area = 1, .volume = mass / 1750.0f, .mass = mass}}); };
    game.set_train_cargo(*a, {poured(20000.0f)});
    game.set_train_cargo(*b, {poured(30000.0f)});
    pass(1.5);
    check(text(game.cars_going(*a)) == "1 " + quarry + " x1; ", "20 t of 30: still to be loaded: " + text(game.cars_going(*a)));
    check(text(game.cars_going(*b)) == "1 " + quarry + " x1; ", "30 t with no limit: still to be loaded: " + text(game.cars_going(*b)));
    game.set_train_cargo(*a, {poured(30000.0f)});
    pass(1.5);
    check(text(game.cars_going(*a)) == "2 " + trestle + " x1; ", "30 t of 30: to the trestle: " + text(game.cars_going(*a)));
}

// A loaded file's own cargo (docs/cargo.md): its car goes to be unloaded,
// named by nobody to the nearest that works such a car, then to be loaded.
void loaded_files() {
    auto network = station();
    auto full = wagon();
    full.own_load = 40000.0f;
    full.mass += 40000.0f;
    Recorder rec;
    server::ServerOptions options;
    options.route_id = "testroute";
    options.protocol = 2;
    server::GameServer game(rec, options, *network, nullptr);
    game.set_industries(made_up(*network));
    std::string error;
    double now = 0.0;
    game.tick(now);
    const auto pass = [&](const double seconds) {
        for (double t = 0.0; t < seconds; t += 0.25) game.tick(now += 0.25);
    };
    // Its file is known by its empty pair's WagonType (gondola*e.wag here).
    const auto a = game.add_train(rake(full, {u"t\\gondola-1f.wag"}, 700.0, 2001), error);
    check(a.has_value(), "a loaded car: " + error);
    if (!a) return;
    pass(1.5);
    check(text(game.cars_going(*a)).starts_with("2 "), "loaded as it is put: to be unloaded: " + text(game.cars_going(*a)));
    net::OpenrtsCarCargo cargo{.train = *a, .car = 0};
    const auto told = [&](const std::uint16_t kind, const float left) {
        cargo.own = net::OpenrtsCarCargo::Own{.cargo = kind, .volume = left / 1000.0f, .mass = left, .whole = 40000.0f};
        const auto body = net::encode_openrts_car_cargo(cargo);
        game.set_train_cargo(*a, {net::Bytes(body.begin() + 8, body.end())});
        pass(1.5);
        return text(game.cars_going(*a));
    };
    const auto gravel = formats::CargoKinds{}.find(std::string_view("gravel"))->code;
    check(told(gravel, 40000.0f) == "2 " + trestle + " x1; ", "gravel: to the trestle");
    check(told(gravel, 10000.0f) == "2 " + trestle + " x1; ", "a part of it out: there yet");
    check(told(0, 0.0f) == "1 " + quarry + " x1; ", "out: to be loaded at the quarry");

    // Named by hand, a car a time (the consoles' train sheet).
    const auto b = game.add_train(rake(full, {u"t\\gondola-1f.wag", u"t\\gondola-1f.wag"}, 300.0, 2003), error);
    check(b.has_value(), "two more: " + error);
    if (!b) return;
    pass(1.5);
    const auto ids = game.car_numbers(*b);
    check(ids.size() == 2 && game.name_own_cargo(*b, {ids[1]}, "GRAVEL") == std::vector<std::uint64_t>{ids[1]}, "gravel, any case, in the second alone");
    pass(1.5);
    auto loads = game.car_loads(*b);
    check(loads.size() == 2 && loads[0][0].cargo == server::IndustryStats::unnamed_cargo && loads[1][0].cargo == "gravel" && loads[1][0].mass_kg == 40000.0, "as much as there was");
    check(game.name_own_cargo(*b, ids, "oil").empty() && game.name_own_cargo(*b, ids, "nothing like it").empty() && game.name_own_cargo(*b, {ids[0] + 100}, "gravel").empty(),
          "not a cargo such a car does not take, no such cargo, no such car");
    check(game.name_own_cargo(*b, ids, "not named").size() == 2 && game.car_loads(*b)[1][0].cargo == server::IndustryStats::unnamed_cargo, "and taken off");
    const auto emptied = net::encode_openrts_car_cargo({.train = *b, .car = 0, .own = net::OpenrtsCarCargo::Own{.whole = 40000.0f}});
    game.set_train_cargo(*b, {net::Bytes(emptied.begin() + 8, emptied.end())});
    check(game.name_own_cargo(*b, ids, "gravel") == std::vector<std::uint64_t>{ids[1]}, "nothing left in the first: not named");
}

// Kuban: the server's own reading of its world, a consist of the installation
// put where the route's quarry is not, the console's command.
void content(const std::string& root) {
    std::string error;
    const auto route = server::ServerRoute::load(core::utf8_path(root), "kuban_rts", error);
    check(route != nullptr, "Kuban: " + error);
    if (!route) return;
    check(route->industries()->industries.all().size() == 20, "Kuban's 20 places: " + std::to_string(route->industries()->industries.all().size()));
    Recorder rec;
    server::ServerOptions options;
    options.route_id = "kuban";
    server::GameServer game(rec, options, route->network(), nullptr);
    game.set_industries(route->industries());
    double now = 0.0;
    game.tick(now);
    std::string name;
    const auto id = freight_on_route::add(game, *route, 2002, name);
    check(id.has_value(), "a freight train on Kuban: " + name);
    if (!id) return;
    for (int i = 0; i < 6; ++i) game.tick(now += 0.25);
    const auto going = game.cars_going(*id);
    std::cout << "  " << name << ": " << text(going) << '\n';
    check(!going.empty(), "its cars go somewhere: " + name);
    bool quit = false;
    const auto places = server::run_command(game, *route, "destination", quit);
    check(std::count(places.begin(), places.end(), '\n') == 20, "the console lists the places:\n" + places);
    const auto id_text = std::to_string(*id);
    const auto suiting = server::run_command(game, *route, "destination " + id_text, quit);
    std::cout << suiting;
    const auto choices = game.places_for_cars(*id);
    check(!choices.empty() && suiting.find(" " + std::to_string(choices.front().number) + " ") != std::string::npos, "and a train's");
    if (choices.empty()) return;
    const auto& last = choices.back();
    const auto sent = server::run_command(game, *route, "destination " + id_text + " " + std::to_string(last.number), quit);
    const auto now_going = game.cars_going(*id);
    check(std::any_of(now_going.begin(), now_going.end(), [&](const server::CarsGoing& g) { return g.key == last.key && g.by_hand && g.cars == last.cars; }),
          "sent by its number: " + sent + text(now_going));
    (void)server::run_command(game, *route, "destination " + id_text + " none", quit);
    const auto left_out = game.cars_going(*id);
    check(!left_out.empty() && std::all_of(left_out.begin(), left_out.end(), [](const auto& g) { return g.action == Action::none; }), "none");
    (void)server::run_command(game, *route, "destination " + id_text + " auto", quit);
    check(text(game.cars_going(*id)) == text(going), "auto: as at first");
    check(server::run_command(game, *route, "destination " + id_text + " 9999", quit).find("9999") != std::string::npos, "a number there is not");
    check(server::run_command(game, *route, "destination " + id_text + " car 9999", quit).find("9999") != std::string::npos, "a car there is not");
    (void)server::run_command(game, *route, "destination " + id_text + " none", quit);
    const auto one = server::run_command(game, *route, "destination " + id_text + " car 1", quit);
    check(one.find(ui::cars_destination_text(0, "", "")) != std::string::npos, "a car's own: " + one);
}

} // namespace

int main(int argc, char* argv[]) {
    ui::set_ui_language(ui::UiLanguage::english);
    if (argc > 1) {
        content(argv[1]);
    } else {
        network_game();
        full_by_weight();
        loaded_files();
        route_without();
    }
    if (failures == 0) std::cout << "car destinations: ok\n";
    return failures == 0 ? 0 : 1;
}
