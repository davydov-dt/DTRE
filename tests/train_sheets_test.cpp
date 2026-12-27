// What a dispatcher's console is told of a train's cars and locomotives
// (server/train_sheets.hpp, signalling/train_papers.hpp): what is read off the
// cars' files, what a dispatcher writes over it, the locomotives' runs, and
// the texts of it all there and back.

#include <openrts/server/train_sheets.hpp>

#include <cstdio>
#include <string>
#include <vector>

namespace {

using namespace openrts;
using server::TrainSheets;
namespace sg = signalling;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

formats::WagonDefinition freight(const float mass, const float pair_load = 0.0f, const float empty = 0.0f) {
    formats::WagonDefinition d;
    d.kind = formats::WagonKind::freight;
    d.mass = mass;
    d.pair_load = pair_load;
    d.empty_pair_mass = empty;
    return d;
}

formats::WagonDefinition engine(const std::string& name) {
    formats::WagonDefinition d;
    d.kind = formats::WagonKind::engine;
    d.mass = 92000.0f;
    d.display_name = name;
    d.engine.emplace();
    return d;
}

sg::GraphEvent at(const std::uint32_t train, const sg::GraphEvent::Kind kind, const int seconds) {
    sg::GraphEvent e;
    e.kind = kind;
    e.train = static_cast<sg::TrainId>(train);
    e.tick = static_cast<sg::Tick>(seconds) * sg::ticks_per_second;
    return e;
}

void test_names() {
    const auto car = freight(24000.0f);
    check(server::car_kind(&car, "rzFr_Tanker-0007e") == "tanker" && server::car_kind(&car, "RZFR_GONDOLA_60-12") == "gondola" && server::car_kind(&car, "x_Isothermic") == "isothermic",
          "a freight car's kind is the word its name carries");
    check(server::car_kind(&car, "bulldozer").empty() && server::car_kind(nullptr, "gondola").empty(), "no word, no car: not known");
    // Neither: the car's model, then its number, as the railways count them.
    check(server::car_kind(&car, "x_13-401_t72") == "flatcar" && server::car_kind(&car, "x-15-1548e") == "tanker" && server::car_kind(&car, "12-119_1") == "gondola",
          "by the model's first figures");
    check(server::car_kind(&car, "x_14-9037").empty() && server::car_kind(&car, "x_113-401").empty() && server::car_kind(&car, "2-13-401").empty() && server::car_kind(&car, "x_13-40").empty() &&
              server::car_kind(&car, "x_13-40155").empty(),
          "figures that are no such model");
    check(server::car_kind(&car, "x_24000001") == "boxcar" && server::car_kind(&car, "x_57000001e") == "tanker" && server::car_kind(&car, "x_90000001").empty() && server::car_kind(&car, "x_51000001").empty(),
          "by the number's first figure, a private owner's by its second");
    check(server::car_kind(&car, "x_hopper_64000001") == "hopper", "the word goes first");
    const auto loco = engine("ЛОК-1");
    check(server::car_kind(&loco, "loco-tanker") == "locomotive", "a vehicle with an engine is a locomotive, whatever it is called");
    auto motor = engine("М-1");
    motor.passenger_train = true;
    check(server::car_kind(&motor, "em-1") == "motor", "a motor car of a passenger train");
    auto coach = freight(50000.0f);
    coach.kind = formats::WagonKind::passenger;
    check(server::car_kind(&coach, "mailcoach") == "passenger", "a coach");

    check(server::car_number("Gondola-12345678f", "") == "12345678" && server::car_number("g_1", "Вагон 87654321") == "87654321", "eight digits by themselves are the number");
    check(server::car_number("g-123456789", "2024-12-31 1234567").empty(), "nine digits, a date, seven: none");
    check(server::dangerous_cargo("oil") && server::dangerous_cargo("gasoline") && !server::dangerous_cargo("coal") && !server::dangerous_cargo("chemical"),
          "oil products are dangerous for certain; what chemicals may be is not said");
    check(server::dangerous_cargo("KEROSENE") && server::dangerous_cargo("METHANOL") && server::dangerous_cargo("AMMONIA") && !server::dangerous_cargo("MILK")
              && !server::dangerous_cargo("ASH"),
          "openRTS's own kinds, as their file writes them");
}

void test_cars() {
    const auto loco = engine("ЛОК-1");
    const auto empty = freight(24000.0f, 68000.0f);         // the empty one of a pair
    const auto full = freight(92000.0f, 0.0f, 24000.0f);    // the loaded one
    const auto alone = freight(60000.0f);                   // neither
    std::vector<TrainSheets::Car> cars{
        {.id = 1, .definition = &loco, .file = "loco-1"},
        {.id = 2, .definition = &empty, .file = "Tanker-0007e"},
        {.id = 3, .definition = &empty, .file = "Tanker-0007e", .loads = {{"oil", "Нефть", 30000.0}, {"oil", "Нефть", 5000.0}}, .destination = "Завод", .tracks = "4", .action = 2},
        {.id = 4, .definition = &full, .file = "Gondola-0007f"},
        {.id = 5, .definition = &alone, .file = "Flatcar-9"},
    };
    TrainSheets sheets;
    sheets.look(7, "2001", {1}, 0.0);
    auto c = sheets.cars(7, cars);
    check(c.cars.size() == 5, "a row a car");
    if (c.cars.size() != 5) return;
    check(c.cars[0].traction && c.cars[0].kind == "locomotive" && c.cars[0].tare_kg == 92000 && c.cars[0].load_kg == -1, "a locomotive has a weight and no load");
    check(c.cars[1].tare_kg == 24000 && c.cars[1].load_kg == 0 && c.cars[1].cargo.empty(), "an empty one of a pair");
    check(c.cars[2].tare_kg == 24000 && c.cars[2].load_kg == 35000 && c.cars[2].cargo == "Нефть" && c.cars[2].dangerous, "what was loaded into it, and that it is dangerous");
    check(c.cars[2].destination == "Завод" && c.cars[2].action == 2 && c.cars[2].tracks == "4", "where it goes to be unloaded");
    check(c.cars[3].tare_kg == 24000 && c.cars[3].load_kg == 68000 && c.cars[3].cargo.empty() && !c.cars[3].dangerous, "a loaded one of a pair: how much, not what");
    check(c.cars[4].tare_kg == -1 && c.cars[4].load_kg == -1, "a car of no pair with no load told: neither is known");

    // The loaded one's own cargo as the game tells it: the file's, once.
    cars[3].loads = {{"unnamed", "", 68000.0, true}};
    c = sheets.cars(7, cars);
    check(c.cars[3].tare_kg == 24000 && c.cars[3].load_kg == 68000 && c.cars[3].cargo.empty(), "whole and not named: as its file says");
    cars[3].loads = {{"coal", "Уголь", 30000.0, true}};
    c = sheets.cars(7, cars);
    check(c.cars[3].load_kg == 30000 && c.cars[3].cargo == "Уголь", "a part of it out, named");
    cars[3].loads = {{"unnamed", "", 0.0, true}, {"gravel", "Щебень", 20000.0}};
    c = sheets.cars(7, cars);
    check(c.cars[3].tare_kg == 24000 && c.cars[3].load_kg == 20000 && c.cars[3].cargo == "Щебень", "out, another cargo in");
    cars[3].loads.clear();

    using What = sg::PapersAsk::What;
    check(sheets.write({.train = 7, .what = What::write_cars, .ids = {3, 4}, .field = sg::CarField::destination, .text = "Липовая"}, cars, 1.0).empty(), "a destination is written");
    check(sheets.write({.train = 7, .what = What::write_cars, .ids = {4}, .field = sg::CarField::cargo, .text = "Щебень"}, cars, 1.0).empty(), "and a cargo");
    check(sheets.write({.train = 7, .what = What::write_ends, .from = "Сосновка", .to = "Кедровая"}, cars, 1.0).empty(), "and where the train is from and to");
    check(!sheets.write({.train = 7, .what = What::write_cars, .ids = {99}, .text = "x"}, cars, 1.0).empty(), "not for a car that is not in it");
    check(!sheets.write({.train = 8, .what = What::write_ends, .from = "x"}, cars, 1.0).empty(), "nor for a train that is not there");
    c = sheets.cars(7, cars);
    check(c.cars[2].destination == "Липовая" && c.cars[2].action == 0 && c.cars[3].destination == "Липовая" && c.cars[3].cargo == "Щебень" && c.cars[1].destination.empty(),
          "what is written stands over the game's");
    check(c.from == "Сосновка" && c.to == "Кедровая", "the train's ends");
    // In another train the cars keep it.
    sheets.look(9, "2003", {}, 2.0);
    check(sheets.cars(9, {cars[3]}).cars[0].destination == "Липовая", "it goes with the car");
    check(sheets.write({.train = 7, .what = What::write_cars, .ids = {3}, .field = sg::CarField::destination, .text = ""}, cars, 3.0).empty(), "taken off");
    c = sheets.cars(7, cars);
    check(c.cars[2].destination == "Завод" && c.cars[2].action == 2, "the game's is back");

    const auto was = server::papers_revision(c);
    check(was == server::papers_revision(sheets.cars(7, cars)) && was != 0, "nothing has changed: the same revision");
    check(sheets.write({.train = 7, .what = What::write_cars, .ids = {2}, .field = sg::CarField::note, .text = "в голову"}, cars, 3.0).empty(), "a note");
    check(was != server::papers_revision(sheets.cars(7, cars)), "changed: another one");
    // Those gone for long are forgotten.
    sheets.look(7, "2001", {1}, 2000.0);
    sheets.forget(2000.0);
    check(sheets.cars(7, cars).from == "Сосновка" && sheets.cars(9, cars).cars[1].note.empty(), "what is not on the track for long is forgotten");
}

void test_runs() {
    using K = sg::GraphEvent::Kind;
    TrainSheets sheets;
    sheets.look(7, "2001", {1, 2}, 10.0);
    sheets.event(at(7, K::appeared, 10), "Сосновка");
    sheets.event(at(7, K::departed, 300), "Сосновка");
    for (int i = 0; i < 100; ++i) sheets.ran(7, 100.0);
    sheets.event(at(7, K::passed, 700), "Берёзово");
    sheets.ran(7, 2500.0);
    sheets.event(at(7, K::arrived, 900), "Липовая");
    auto c = sheets.locos(7, {{1, "ЛОК-1"}, {2, "ЛОК-2"}});
    check(c.locos.size() == 2 && c.locos[0].metres == 12500 && c.locos[1].metres == 12500, "both locomotives have run it");
    check(c.locos[0].trips.size() == 1, "one trip");
    if (c.locos[0].trips.size() == 1) {
        const auto& t = c.locos[0].trips[0];
        check(t.number == "2001" && t.from == "Сосновка" && t.to == "Липовая" && t.start_s == 300 && t.end_s == 900 && t.metres == 12500, "from where, when it set out, to where, how far");
    }
    // The first goes to another train, the second runs on under a new number.
    sheets.look(8, "2002", {1}, 1000.0);
    sheets.look(7, "2004", {2}, 1000.0);
    c = sheets.locos(8, {{1, "ЛОК-1"}});
    check(c.locos[0].trips.size() == 1, "a trip not begun is not shown");
    sheets.event(at(8, K::departed, 1100), "Липовая");
    sheets.ran(8, 5000.0);
    sheets.event(at(8, K::arrived, 1500), "Берёзово");
    c = sheets.locos(8, {{1, "ЛОК-1"}});
    check(c.locos[0].metres == 17500 && c.locos[0].trips.size() == 2, "its mileage goes on, the trip is another");
    if (c.locos[0].trips.size() == 2) {
        const auto& t = c.locos[0].trips[1];
        check(t.number == "2002" && t.from == "Липовая" && t.to == "Берёзово" && t.start_s == 1100 && t.end_s == 1500 && t.metres == 5000, "from the station it stood at");
    }
    check(sheets.locos(7, {{2, "ЛОК-2"}}).locos[0].metres == 12500, "the other has not run it");
    // On from there: when it came stays, until it comes somewhere else.
    sheets.event(at(8, K::departed, 1550), "Берёзово");
    sheets.ran(8, 1000.0);
    c = sheets.locos(8, {{1, "ЛОК-1"}});
    check(c.locos[0].trips.back().to == "Берёзово" && c.locos[0].trips.back().end_s == 1500, "its last station and when it came there");
    // Under way from its first station: it has come nowhere yet; back there: it has.
    sheets.look(10, "3001", {6}, 0.0);
    sheets.event(at(10, K::arrived, 0), "Липовая");
    sheets.ran(10, 60.0);
    sheets.event(at(10, K::departed, 40), "Липовая");
    sheets.ran(10, 4000.0);
    c = sheets.locos(10, {{6, "ЛОК-6"}});
    check(c.locos[0].trips.size() == 1 && c.locos[0].trips[0].from == "Липовая" && c.locos[0].trips[0].start_s == 40 && c.locos[0].trips[0].to.empty(), "under way: from where, and nowhere yet");
    sheets.event(at(10, K::arrived, 500), "Липовая");
    c = sheets.locos(10, {{6, "ЛОК-6"}});
    check(c.locos[0].trips[0].to == "Липовая" && c.locos[0].trips[0].end_s == 500, "back where it began");
    check(sheets.write({.train = 8, .what = sg::PapersAsk::What::write_depot, .ids = {1}, .text = "ТЧ-1"}, {}, 1600.0).empty(), "its depot is written");
    check(!sheets.write({.train = 7, .what = sg::PapersAsk::What::write_depot, .ids = {1}, .text = "ТЧ-2"}, {}, 1600.0).empty(), "not through a train it is not in");
    check(sheets.locos(8, {{1, "ЛОК-1"}}).locos[0].depot == "ТЧ-1", "and stays with it");
    // Entered from beyond the line: where it is from is not known until its first station.
    sheets.look(9, "", {5}, 0.0);
    sheets.ran(9, 3000.0);
    c = sheets.locos(9, {{5, "ЛОК-5"}});
    check(c.locos[0].trips.size() == 1 && c.locos[0].trips[0].from.empty() && c.locos[0].trips[0].number.empty(), "no station yet: none said");
    sheets.event(at(9, K::passed, 200), "Сосновка");
    c = sheets.locos(9, {{5, "ЛОК-5"}});
    check(c.locos[0].trips[0].from.empty() && c.locos[0].trips[0].to == "Сосновка", "its first one: it has come to it");
    sheets.event(at(9, K::arrived, 600), "Берёзово");
    c = sheets.locos(9, {{5, "ЛОК-5"}});
    check(c.locos[0].trips[0].from == "Сосновка" && c.locos[0].trips[0].start_s == 200 && c.locos[0].trips[0].to == "Берёзово" && c.locos[0].trips[0].end_s == 600, "the next: from the first to it");
}

void test_texts() {
    using What = sg::PapersAsk::What;
    for (const auto what : {What::cars, What::locos, What::write_cars, What::write_ends, What::write_depot}) {
        const sg::PapersAsk ask{.train = 7, .what = what, .seen = 123, .ids = {5, 6}, .field = sg::CarField::oversize, .text = "Н 1200", .from = "А", .to = "Б \"В\""};
        sg::PapersAsk got;
        check(sg::papers_ask_from(sg::papers_ask_text(ask), got).empty() && got.train == 7 && got.what == what, "an ask there and back");
        if (!ask.writes()) check(got.seen == 123, "with what the console has seen");
        if (what == What::write_cars) check(got.ids == ask.ids && got.field == ask.field && got.text == ask.text, "with what is to be written");
        if (what == What::write_ends) check(got.from == ask.from && got.to == ask.to, "with the train's ends");
        if (what == What::write_depot) check(got.ids == ask.ids && got.text == ask.text, "with the locomotive's depot");
    }
    sg::PapersAsk got;
    check(!sg::papers_ask_from("{", got).empty() && !sg::papers_ask_from("{what: \"timetable\", train: 7}", got).empty() &&
              !sg::papers_ask_from("{what: \"write_cars\", train: 7, ids: [1], field: \"colour\"}", got).empty(),
          "what is not one: an error");
    check(sg::car_text("  Берёзово\n(парк)\t ") == "Берёзово (парк)" && sg::car_text(" \n ").empty(), "words on one line");
    std::string long_one;
    for (int i = 0; i < 100; ++i) long_one += "Ё";
    check(sg::car_text(long_one).size() == sg::car_text_limit * 2, "cut to its length by whole characters");

    sg::TrainPapers c{.train = 7, .part = sg::TrainPapers::Part::cars, .revision = 42, .from = "А", .to = "Б"};
    c.cars = {{.id = 4000000000000ull, .number = "12345678", .name = "Цистерна", .kind = "tanker", .dangerous = true, .tare_kg = 24000, .load_kg = 35000, .cargo = "Нефть", .destination = "Завод",
               .tracks = "4", .action = 2, .consignee = "п", .oversize = "Н", .danger = "3", .note = "«к»"},
              {.id = 2, .traction = true}};
    sg::TrainPapers back;
    check(sg::papers_from(sg::papers_text(c), back).empty() && back.train == 7 && back.revision == 42 && back.from == "А" && back.to == "Б" && back.cars == c.cars && !back.same,
          "the cars there and back");
    sg::TrainPapers l{.train = 7, .part = sg::TrainPapers::Part::locos, .revision = 43};
    l.locos = {{.id = 1, .name = "ЛОК-1", .depot = "ТЧ-1", .metres = 5000000000ll, .trips = {{"2001", "А", "Б", 300, 900, 12500}}}};
    check(sg::papers_from(sg::papers_text(l), back).empty() && back.part == sg::TrainPapers::Part::locos && back.locos == l.locos, "the locomotives there and back");
    l.same = true;
    l.error = "нет";
    check(sg::papers_from(sg::papers_text(l), back).empty() && back.same && back.locos.empty() && back.revision == 43 && back.error == "нет", "nothing new: only that");
    check(!sg::papers_from("{what: \"write_cars\"}", back).empty() && !sg::papers_from("[]", back).empty(), "not one: an error");
}

} // namespace

int main() {
    test_names();
    test_cars();
    test_runs();
    test_texts();
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::puts("train sheets: all checks passed");
    return 0;
}
