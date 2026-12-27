// The industries (docs/cargo.md, "Destinations"): what the tracks' labels
// say, the places of work found from the pickups on a made-up station, which
// suit a car, where it goes next. With an installation: Kuban's.
#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/industry/destinations.hpp>
#include <openrts/industry/labels.hpp>
#include <openrts/industry/load.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/simulation/track_network.hpp>

#include "industry_station.hpp"

namespace {

using namespace openrts;
using namespace openrts::industry_station;
using industry::Action;
using industry::Destination;
using industry::Fit;
using industry::LabelKind;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

void test_labels() {
    using Words = std::vector<std::string>;
    const auto grain = industry::read_label("Краснодар-2 п.18 (выгр. зерна)");
    check(grain.name == "Краснодар-2" && grain.number == "18" && grain.purpose == "выгр. зерна", "a label's name, number and purpose");
    check(grain.kind == LabelKind::work && grain.unloads && !grain.loads && grain.words == Words{"зерна"}, "it unloads grain");
    const auto wired = industry::read_label("Боголюбово п.6 [Н/Э] (Погрузка мебели)");
    check(wired.purpose == "Погрузка мебели" && wired.loads && !wired.unloads, "the mark of no wire is no purpose");
    const auto port = industry::read_label("Нижневолжск (Порт) п.40 - Погрузка контейнеров");
    check(port.name == "Нижневолжск (Порт)" && port.number == "40" && port.purpose == "Погрузка контейнеров" && port.words == Words{"контейнеров"},
          "a purpose after the number, no brackets");
    const auto both = industry::read_label("ПАТ Втормет (пог/выг контейнеров)");
    check(both.loads && both.unloads && both.words == Words{"контейнеров"} && both.number.empty(), "both ways");
    const auto plain = industry::read_label("Весёлый кут погрузка зерна 1");
    check(plain.name == "Весёлый кут погрузка зерна" && plain.number == "1" && plain.loads && plain.words == Words{"зерна"}, "the work in the name");
    const auto kiln = industry::read_label("Нижневолжск ППЖТ1 п.106 (Цементный завод - Погрузка Цемента)");
    check(kiln.loads && kiln.words == Words{"цемента"}, "the cargo after the direction");
    check(industry::read_label("НПЗ Околицы п.1 (слив)").unloads && industry::read_label("НПЗ Околицы п.8 (налив)").loads, "слив, налив");
    const auto pour = industry::read_label("Порт п.11 (Погрузка Налива)");
    check(pour.loads && !pour.unloads && pour.words.empty(), "«налива» names no cargo");

    const auto kind = [](const char* text, const bool platform = false) { return industry::read_label(text, platform).kind; };
    check(kind("Березовский п.12 (склад)") == LabelKind::purpose, "a warehouse");
    check(kind("Краснодар-1 п.1Д (экип. песком) [Н/Э]") == LabelKind::service && kind("ТЧ-16 9 (заправка)") == LabelKind::service
              && kind("ТЧ-1 Успенская-II п.22Д (ТО-5)") == LabelKind::service,
          "the locomotives' tracks");
    check(kind("ТЧ-1 Успенская-II п.28Д (слив ДТ)") == LabelKind::work, "fuel is unloaded at a depot all the same");
    check(kind("Каневская п.12 (НПЗ, выстовочный)") == LabelKind::idle && kind("БЖРК - Обходной") == LabelKind::idle, "idle tracks");
    check(kind("Угольная п.7") == LabelKind::plain && kind("Краснодарская п.33 (ПЧ-7)") == LabelKind::plain, "a number alone");
    check(kind("Павловск-I п.III") == LabelKind::none && kind("Боровицкая п.IIА") == LabelKind::none, "main tracks");
    check(kind("Карьер п.3 (погр. щебня)", true) == LabelKind::none && kind("%9 сигнал") == LabelKind::none, "a platform, a mark for САУТ");
    check(!industry::read_label("Погребище п.4").loads, "a town is not погрузка");

    check(industry::same_word("муки", "мука") && industry::same_word("контейнеров", "контейнер") && industry::same_word("леса", "лес"), "forms of a word");
    check(!industry::same_word("мука", "мазут") && !industry::same_word("дт", "дом"), "other words");
}

void test_model() {
    const auto net = station();
    const auto all = quarry_yard().build(*net);
    check(all.all().size() == 4, "four places: " + std::to_string(all.all().size()));
    const auto quarry = all.find("Карьер п.3 (погр. щебня)");
    const auto trestle = all.find("Станция п.2 (выгр. щебня)");
    const auto works = all.find("Завод п.1 (выгр. угля)");
    const auto port = all.find("Порт п.5 (конт. терминал)");
    check(quarry && trestle && works && port, "found by their labels");
    if (!quarry || !trestle || !works || !port) return;
    const auto& q = all.all()[*quarry];
    check(q.name == "Карьер" && q.tracks == "3, 4" && q.loads && !q.unloads && q.pickups.size() == 2 && q.sure, "the quarry's two tracks are one place: " + q.tracks);
    const formats::CargoKinds kinds;
    check(q.gives == std::vector<std::uint16_t>{kinds.find("gravel")->code}, "it gives gravel");
    const auto& s = all.all()[*trestle];
    check(!s.loads && s.unloads && s.tracks == "2", "of a main and a labelled track the trestle works on the labelled one");
    check(all.all()[*port].loads && all.all()[*port].unloads, "a terminal does both");

    // The way along the track, whatever way the switches lie.
    check(std::abs(*all.distance(*quarry, {1, 700}) - 350.0) < 0.01, "on one node");
    check(std::abs(*all.distance(*trestle, {1, 900}) - 300.0) < 0.01, "over a junction");
    check(std::abs(*all.distance(*trestle, {2, 100}) - 300.0) < 0.01, "from the track beside it, by the nearer switch");
    check(!all.distance(*quarry, {5, 100}), "no track there");

    // What suits a gondola.
    const auto type = gondola_type();
    simulation::CarCargo car(&type, {3.0f, 3.0f, 14.0f});
    const auto empty = industry::car_spec(car, kinds, {});
    auto list = all.suitable(empty, Action::load, industry::TrackPlace{1, 900});
    check(list.size() == 2 && list[0].industry == *quarry && list[1].industry == *port, "an empty gondola: the quarry, then the terminal");
    check(car.move_bulk(*kinds.find("gravel"), 10.0f, 1) > 0.0f, "gravel goes in");
    const auto gravel = industry::car_spec(car, kinds, {});
    check(all.suits(*trestle, gravel, Action::unload) == Fit::sure && all.suits(*works, gravel, Action::unload) == Fit::other
              && !all.suits(*port, gravel, Action::unload),
          "gravel: its trestle; the coal's only by hand; no crane");
    check(!industry::choose(all, gravel, Action::unload, industry::TrackPlace{4, 200}, {}, [&](const std::size_t i) { return i == *trestle; }),
          "another cargo's trestle is not chosen");
    check(all.suitable(gravel, Action::unload, industry::TrackPlace{5, 10}).empty(), "nothing where no track leads");
    // Sand is loaded nearer, but nobody takes it: the quarry all the same;
    // with no other loader the sand's.
    {
        auto more = quarry_yard();
        more.track("Причал п.8 (погр. песка)", 1, 800, 900);
        more.pickup(4, {1}, 850);
        const auto with = more.build(*net);
        const auto sand = with.find("Причал п.8 (погр. песка)");
        const auto near = with.suitable(empty, Action::load, industry::TrackPlace{1, 900});
        check(sand && near.size() == 3 && near[0].industry == *sand && !near[0].onward && near[1].onward, "the sand's loader is the nearest, its cargo goes nowhere");
        const auto to = industry::choose(with, empty, Action::load, industry::TrackPlace{1, 900}, {});
        check(to && with.all()[to->industry].name == "Карьер", "the quarry, whose gravel has a trestle");
        const auto left = industry::choose(with, empty, Action::load, industry::TrackPlace{1, 900}, {}, [&](const std::size_t i) { return i != *sand; });
        check(left && left->industry == *sand, "nothing else: the sand's");
        more.track("Причал п.9 (выгр. песка)", 4, 500, 550);
        more.pickup(13, {4}, 520);
        const auto taken = more.build(*net);
        const auto now = industry::choose(taken, empty, Action::load, industry::TrackPlace{1, 900}, {});
        check(now && taken.all()[now->industry].tracks == "8", "the sand's too once it is unloaded somewhere");
    }
    simulation::CarCargo locomotive(nullptr, {3.0f, 4.0f, 20.0f});
    check(all.suitable(industry::car_spec(locomotive, kinds, {}), Action::load, std::nullopt).empty(), "a car that carries nothing");

    // The same whatever order the pickups come in.
    auto turned = quarry_yard();
    std::reverse(turned.pickups.begin(), turned.pickups.end());
    std::reverse(turned.tracks.begin(), turned.tracks.end());
    const auto again = turned.build(*net);
    bool same = again.all().size() == all.all().size();
    for (std::size_t i = 0; same && i < all.all().size(); ++i) same = again.all()[i].key == all.all()[i].key && again.all()[i].tracks == all.all()[i].tracks;
    check(same, "the same places from the files in another order");
    check(industry::Industries{}.empty() && Yard{}.build(*net).empty(), "a route without pickups has none");
}

void test_names() {
    // The kinds a route's own loaders pour, what the game does not know, a
    // crane at a bulk label.
    const auto net = station();
    const formats::CargoKinds kinds;
    Yard y;
    y.track("Болото п.1 (погр. торфа)", 1, 100, 300);
    y.pickup(2, {1}, 200, "ore");
    y.track("Котельная п.2 (выгр. торфа)", 1, 600, 800);
    y.pickup(13, {1}, 700);
    y.track("Стройка п.3 (выгр. глины)", 4, 100, 200);
    y.pickup(13, {4}, 150);
    y.track("База п.4 (слив керосина)", 4, 700, 800);
    y.pickup(16, {4}, 750);
    y.pickup(12, {4}, 760);
    y.track("Мельница п.5 (выгр. муки)", 4, 900, 1000);
    y.pickup(15, {4}, 950);
    const std::vector<formats::CargoObject> objects{{.id = "MUKA", .name = "мешки-мука", .loading = formats::cargo_box},
                                                    {.id = "mebel", .name = "мебель", .loading = formats::cargo_box}};
    const auto all = y.build(*net, objects);
    const auto at = [&](const char* key) { return all.find(key).value_or(999); };
    const auto load = [&](const char* kind) {
        const auto* k = kinds.find(kind);
        return industry::CarSpec{.loading = k->loading, .loads = {{.kind = k->code, .loading = k->loading}}};
    };
    check(all.suits(at("Котельная п.2 (выгр. торфа)"), load("ore"), Action::unload) == Fit::unsure, "peat is the ore its loader pours");
    check(all.suits(at("Котельная п.2 (выгр. торфа)"), load("coal"), Action::unload) == Fit::other, "and not coal");
    check(all.suits(at("Стройка п.3 (выгр. глины)"), load("coal"), Action::unload) == Fit::unsure, "a cargo the game has none of: any, not surely");
    const auto base = at("База п.4 (слив керосина)");
    check(base < all.all().size() && all.all()[base].takes_loading == (formats::cargo_liquid | formats::cargo_gas), "the crane beside a rack is no part of it");
    const auto boxes = [&](const char* id) { return industry::CarSpec{.loading = formats::cargo_box, .loads = {{.object = id, .loading = formats::cargo_box}}}; };
    check(all.suits(at("Мельница п.5 (выгр. муки)"), boxes("muka"), Action::unload) == Fit::sure
              && all.suits(at("Мельница п.5 (выгр. муки)"), boxes("mebel"), Action::unload) == Fit::other,
          "flour by the cargo object's name");
}

void test_destinations() {
    const auto net = station();
    const formats::CargoKinds kinds;
    Yard y;
    y.track("Карьер п.3 (погр. щебня)", 1, 100, 300);
    y.pickup(3, {1}, 200);
    y.track("Станция п.2 (выгр. щебня)", 3, 0, 400);
    y.pickup(13, {3}, 200);
    y.track("Порт п.1 (выгр. щебня)", 4, 100, 300);
    y.pickup(13, {4}, 200);
    const auto all = y.build(*net);
    const auto trestle = *all.find("Станция п.2 (выгр. щебня)");
    const auto port = *all.find("Порт п.1 (выгр. щебня)");

    const auto type = gondola_type();
    simulation::CarCargo cargo(&type, {3.0f, 3.0f, 14.0f});
    industry::CarState car{.cargo = &cargo, .place = industry::TrackPlace{1, 600}};
    const auto step = [&](const std::vector<std::uint32_t>& assigned = {}) { return industry::next_destination(all, kinds, {}, car, assigned); };
    auto next = step();
    check(next && next->action == Action::load && next->industry == "Карьер п.3 (погр. щебня)" && !next->by_hand, "an empty car appears: to the quarry");
    if (!next) return;
    car.now = *next;
    check(!step(), "the same while it is empty");
    const auto& gravel = *kinds.find("gravel");
    check(cargo.move_bulk(gravel, 5.0f, 1) > 0.0f && !step(), "partly loaded: still being loaded");
    check(cargo.move_bulk(gravel, 1000.0f, 1) > 0.0f, "loaded to its limit");
    car.place = industry::TrackPlace{1, 200};
    next = step();
    check(next && next->action == Action::unload && next->industry == "Станция п.2 (выгр. щебня)", "full: to the nearest that takes gravel");
    check(next == step(), "the same state, the same choice");

    // Near enough to each other: where fewer cars go.
    car.place = industry::TrackPlace{4, 0}; // 200 m to the port's, 200 m to the station's
    std::vector<std::uint32_t> assigned(all.all().size(), 0);
    assigned[trestle] = 3;
    next = step(assigned);
    check(next && next->industry == "Порт п.1 (выгр. щебня)", "of two as near, the one fewer cars go to");
    assigned[port] = 5;
    next = step(assigned);
    check(next && next->industry == "Станция п.2 (выгр. щебня)", "and the other way round");
    car.place = industry::TrackPlace{4, 1000};
    next = step(assigned);
    check(next && next->industry == "Порт п.1 (выгр. щебня)", "the nearer one, however many go there");

    // By hand: kept until that work is done.
    car.now = {.action = Action::unload, .industry = "Станция п.2 (выгр. щебня)", .by_hand = true};
    check(!step(), "a place set by hand stays");
    cargo.unload_all();
    next = step();
    check(next && next->action == Action::load && !next->by_hand && next->industry == "Карьер п.3 (погр. щебня)", "worked there: the game chooses the next");
    car.now = {.by_hand = true};
    check(!step(), "left out by hand: nowhere until given back");
    car.now = {.action = Action::load, .industry = "нет такого"};
    next = step();
    check(next && next->industry == "Карьер п.3 (погр. щебня)", "a place the route has no more: another");

    // Appearing loaded, and with nothing suitable.
    simulation::CarCargo loaded(&type, {3.0f, 3.0f, 14.0f});
    (void)loaded.move_bulk(gravel, 10.0f, 1);
    industry::CarState second{.cargo = &loaded, .place = industry::TrackPlace{1, 600}};
    next = industry::next_destination(all, kinds, {}, second, {});
    check(next && next->action == Action::unload, "appearing with a load: to be unloaded");
    loaded.restore({{.cargo = kinds.find("coal")->code, .area = 1, .volume = 10.0f, .mass = 15000.0f}});
    check(!industry::next_destination(all, kinds, {}, second, {}), "coal: nobody takes it, no destination");
    second.now = {.action = Action::load, .industry = "Карьер п.3 (погр. щебня)"};
    loaded.restore({{.cargo = kinds.find("coal")->code, .area = 1, .volume = 1000.0f, .mass = 1500000.0f}});
    next = industry::next_destination(all, kinds, {}, second, {});
    check(next && *next == Destination{}, "loaded with it: the old destination goes");
    simulation::CarCargo locomotive(nullptr, {3.0f, 4.0f, 20.0f});
    const industry::CarState third{.cargo = &locomotive, .place = industry::TrackPlace{1, 600}};
    check(!industry::next_destination(all, kinds, {}, third, {}), "a locomotive goes nowhere");
    check(!industry::next_destination(industry::Industries{}, kinds, {}, car = {.cargo = &cargo}, {}), "a route without pickups: nothing");
}

void test_terminal() {
    // A terminal loads and unloads: a car loaded there goes to another.
    const auto net = station();
    const formats::CargoKinds kinds;
    Yard y;
    y.track("Порт п.5 (конт. терминал)", 1, 100, 300);
    y.pickup(12, {1}, 200);
    y.track("Склад п.1 (склад)", 4, 700, 900);
    y.pickup(12, {4}, 800);
    const auto all = y.build(*net);
    const auto type = gondola_type();
    simulation::CarCargo cargo(&type, {3.0f, 3.0f, 14.0f});
    cargo.restore({{.cargo = kinds.find("container")->code, .object = "cont20", .area = 1, .mass = 20000.0f}});
    industry::CarState car{.cargo = &cargo, .place = industry::TrackPlace{1, 210}, .now = {.action = Action::load, .industry = "Порт п.5 (конт. терминал)"}};
    auto next = industry::next_destination(all, kinds, {}, car, {});
    check(next && next->action == Action::unload && next->industry == "Склад п.1 (склад)", "loaded at a terminal: not to be unloaded there");
    car.now = {};
    next = industry::next_destination(all, kinds, {}, car, {});
    check(next && next->industry == "Порт п.5 (конт. терминал)", "appearing there with a container: it may be");

    // No other terminal: loaded there it goes nowhere, however often it is
    // looked at (a coupling, a load of the save), until it is unloaded.
    Yard alone;
    alone.track("Порт п.5 (конт. терминал)", 1, 100, 300);
    alone.pickup(12, {1}, 200);
    auto route = std::make_shared<industry::RouteIndustries>();
    route->industries = alone.build(*net);
    industry::Destinations all_cars(route);
    simulation::CarCargo empty(&type, {3.0f, 3.0f, 14.0f});
    std::vector<industry::Destinations::Car> train{{.id = 7, .cargo = &empty, .place = industry::TrackPlace{1, 210}}};
    all_cars.look(train);
    check(all_cars.find(7) && all_cars.find(7)->action == Action::load, "empty: to be loaded at the only terminal");
    train[0].cargo = &cargo;
    all_cars.look(train);
    check(!all_cars.find(7) && all_cars.assigned()[0] == 0, "loaded there: nowhere");
    train[0].place = industry::TrackPlace{1, 900};
    all_cars.look(train);
    check(!all_cars.find(7), "looked at again, elsewhere: nowhere still");
    check(all_cars.line(7) == "unload nowhere", "kept so: " + all_cars.line(7));
    industry::Destinations loaded(route);
    const auto kept = industry::destination_from(all_cars.line(7));
    check(kept.has_value(), "read as written");
    if (kept) loaded.restore(7, *kept);
    loaded.look(train);
    check(!loaded.find(7) && loaded.line(7) == "unload nowhere", "after a load of the save the same");
    train[0].cargo = &empty;
    loaded.look(train);
    check(loaded.find(7) && loaded.find(7)->action == Action::load, "unloaded: to be loaded again");
    // A cargo that cannot be read: openRTS's choice goes, one by hand stays.
    train[0].cargo = nullptr;
    loaded.look(train);
    check(!loaded.find(7), "a cargo not read: nowhere");
    train[0].cargo = &empty;
    check(loaded.leave_out(train[0]), "left out by hand");
    train[0].cargo = nullptr;
    loaded.look(train);
    check(loaded.find(7) && loaded.find(7)->by_hand, "and stays so with a cargo not read");
    check(!industry::destination_from("none nowhere") && !industry::destination_from("load nowhere"), "not a line of ours");
}

void test_keeper() {
    // The world's cars together: a train's go to one place, others' are
    // counted; by hand; as the saves write them.
    const auto net = station();
    auto route = std::make_shared<industry::RouteIndustries>();
    route->industries = quarry_yard().build(*net);
    industry::Destinations all(route);
    const auto type = gondola_type();
    const auto& gravel = *route->kinds.find("gravel");
    std::vector<simulation::CarCargo> cargo(4, simulation::CarCargo(&type, {3.0f, 3.0f, 14.0f}));
    cargo[3] = simulation::CarCargo(nullptr, {3.0f, 4.0f, 20.0f}); // the locomotive
    std::vector<industry::Destinations::Car> train;
    for (std::size_t i = 0; i < cargo.size(); ++i) train.push_back({.id = 10 + i, .cargo = &cargo[i], .place = industry::TrackPlace{1, 600.0 + 15.0 * static_cast<double>(i)}});
    all.look(train);
    const std::string quarry = "Карьер п.3 (погр. щебня)", trestle = "Станция п.2 (выгр. щебня)", works = "Завод п.1 (выгр. угля)";
    check(all.all().size() == 3 && all.find(10) && all.find(10)->industry == quarry && all.find(12)->industry == quarry && !all.find(13),
          "the wagons to the quarry, the locomotive nowhere");
    check(all.take_changed() == std::vector<std::uint64_t>{10, 11, 12} && all.take_changed().empty(), "told once");
    const auto at = *route->industries.find(quarry);
    check(all.assigned()[at] == 3 && all.assigned(train)[at] == 0, "counted, a train's own left out");
    all.look(train);
    check(all.take_changed().empty(), "looked at again: nothing new");

    (void)cargo[0].move_bulk(gravel, 1000.0f, 1);
    all.look(train);
    check(all.find(10)->action == Action::unload && all.find(10)->industry == trestle && all.find(11)->industry == quarry, "the loaded one goes on to the trestle");
    check(all.take_changed() == std::vector<std::uint64_t>{10}, "and only it is told");

    // By hand: the places that can work it, the coal's too.
    const auto choices = all.choices(train[0]);
    check(choices.size() == 2 && choices[0].fit == Fit::sure && choices[1].fit == Fit::other, "a full car's places: gravel's, then coal's");
    check(all.send(train[0], *route->industries.find(works), Action::unload) && all.find(10)->by_hand, "sent to the coal's by hand");
    check(!all.send(train[0], at, Action::load) && !all.send(train[1], *route->industries.find(works), Action::unload) && !all.send(train[3], at, Action::load),
          "not a full one to be loaded, an empty one to be unloaded, a locomotive");
    all.look(train);
    check(all.find(10)->industry == works, "it stays there");
    cargo[0].unload_all();
    all.look(train);
    check(all.find(10)->industry == quarry && !all.find(10)->by_hand, "worked: the choice is openRTS's again");
    check(all.leave_out(train[1]) && !all.leave_out(train[3]), "a wagon left out");
    all.look(train);
    check(all.find(11) && all.find(11)->action == Action::none && all.find(11)->by_hand, "it goes nowhere");
    all.give_back(11);
    all.look(train);
    check(all.find(11) && all.find(11)->industry == quarry, "given back: chosen again");

    // Saved and read.
    (void)all.leave_out(train[1]);
    (void)all.send(train[2], at, Action::load);
    check(industry::destination_line(*all.find(10)) == "load auto " + quarry && industry::destination_line(*all.find(11)) == "none hand"
              && industry::destination_line(*all.find(12)) == "load hand " + quarry,
          "as the saves write them");
    industry::Destinations again(route);
    for (const auto& [car, destination] : all.all()) {
        const auto read = industry::destination_from(industry::destination_line(destination));
        check(read && *read == destination, "read as written");
        if (read) again.restore(car, *read);
    }
    (void)again.take_changed();
    again.look(train);
    check(again.all() == all.all() && again.take_changed().empty(), "after a load of the save the same");
    again.restore(12, {.action = Action::load, .industry = "нет такого"});
    check(again.find(12) && again.find(12)->industry == quarry, "a place the route has not: not taken");
    check(!industry::destination_from("load") && !industry::destination_from("load auto") && !industry::destination_from("carry auto x")
              && !industry::destination_from("load maybe x"),
          "broken lines");

    again.keep({11});
    check(again.all().size() == 1 && again.find(11), "the cars gone forgotten");
    const auto left = again.assigned();
    check(std::all_of(left.begin(), left.end(), [](const std::uint32_t n) { return n == 0; }), "and not counted");
    industry::Destinations none(std::make_shared<industry::RouteIndustries>());
    none.look(train);
    check(none.all().empty() && none.choices(train[0]).empty() && none.take_changed().empty(), "a route without pickups: nobody goes anywhere");
}

void test_kuban(const char* root_path) {
    core::Vfs vfs;
    const auto root = core::utf8_path(root_path);
    core::mount_installation(vfs, root, core::load_installation_config(root));
    const auto route = *core::VirtualPath::parse("ROUTES/Kuban_RTS");
    std::string error;
    const auto net = simulation::TrackNetwork::load(vfs, route, &error);
    check(net != nullptr, "Kuban's track: " + error);
    if (!net) return;
    const auto kinds = formats::load_cargo_kinds(vfs);
    const auto objects = formats::load_cargo_objects(vfs, route);
    const auto all = industry::load_industries(vfs, route, *net, formats::load_route_database(vfs, route), kinds, objects);
    check(all.all().size() == 20, "Kuban: 20 places, " + std::to_string(all.all().size()));
    const auto coal = all.find("Тимашевский обход п.25 (выгр. угля)");
    check(coal && all.all()[*coal].unloads && !all.all()[*coal].loads && all.all()[*coal].pickups.size() == 15, "its fifteen trestles for coal are one place");
    for (const auto& i : all.all()) check(i.purpose.find("экип") == std::string::npos && i.type != 10 && i.type != 11, "no place for locomotives: " + i.key);
    // A gondola from the installation's own list.
    const auto cars = formats::load_cargo_descriptions(vfs);
    const auto* gondola = cars.find("tsrFr_Gondola-0001e.wag");
    check(gondola != nullptr, "a gondola in RTSCargo.dat");
    if (!gondola || !coal) return;
    simulation::CarCargo cargo(gondola, {3.0f, 3.0f, 14.0f});
    (void)cargo.move_bulk(*kinds.find("coal"), 1000.0f, 1);
    const industry::CarState car{.cargo = &cargo, .place = all.all()[*all.find("Албаши п.13 (погр. угля)")].spots.front(), .now = {.action = Action::load, .industry = "Албаши п.13 (погр. угля)"}};
    const auto next = industry::next_destination(all, kinds, objects, car, {});
    check(next && next->industry == all.all()[*coal].key, "coal loaded at Албаши goes there");
}

} // namespace

int main(int argc, char* argv[]) {
    if (argc > 1) {
        test_kuban(argv[1]);
    } else {
        test_labels();
        test_model();
        test_names();
        test_destinations();
        test_terminal();
        test_keeper();
    }
    if (failures == 0) std::cout << "industry: ok\n";
    return failures == 0 ? 0 : 1;
}
