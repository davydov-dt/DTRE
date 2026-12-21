// A train's cars made ready before the train is built (mods/train_spawn.hpp,
// docs/mods-api.md §6.5): the one way of the server (GameServer::add_train)
// and of single player (GameModWorld::spawn, which the game's TrainView
// calls). The same mod and the same draft give the same train on both ways:
// what the mod set, what was refused and why, and a train that does not
// build as the mod changed it built without its changes.
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/mods/catalog.hpp>
#include <openrts/mods/host.hpp>
#include <openrts/mods/train_spawn.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/reflect/reflect.hpp>
#include <openrts/server/console.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/simulation/car_data.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>

#include "../viewer/src/game_mods_world.hpp"
#include "test_temp.hpp"

namespace {

using namespace openrts;
namespace fs = std::filesystem;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

// ---- a synthetic track: end 10 - [1: 100 m] - junction 20; branch 0 -> [2] -> end 11; branch 1 -> [3] -> end 12.

const char* sections_text = R"(SIMISA@@@@@@@@@@JINX0T0t______
_INFO ( header )
TrackSections ( 1
    TrackSection ( 1 SectionSize ( 1.5 100 ) )
)
TrackShapes ( 1
    TrackShape ( 7
        FileName ( Switch.s )
        NumPaths ( 2 )
        MainRoute ( 0 )
        ClearanceDist ( 25 )
        SectionIdx ( 1 0 0 0 0 1 )
        SectionIdx ( 1 1.5 0 0.1 0 1 )
    )
)
)";

std::string section(const double x, const double z) {
    return "1 0 0 0 0 1 1 00 0 0 " + std::to_string(x) + " 0 " + std::to_string(z) + " 0 0 0 ";
}

std::string pin(const int node, const int direction) {
    return "TrPin ( " + std::to_string(node) + " " + std::to_string(direction) + " ) ";
}

std::string vector_node(const int index, const std::string& sections, const std::string& pins) {
    return "TrackNode ( " + std::to_string(index) + " TrVectorNode ( TrVectorSections ( 1 " + sections + ") ) TrPins ( 1 1 " + pins + ") )\n";
}

std::unique_ptr<simulation::TrackNetwork> switch_track() {
    const std::string nodes =
        vector_node(1, section(0, 0), pin(10, 1) + pin(20, 1)) +
        "TrackNode ( 20 TrJunctionNode ( 0 7 0 ) UiD ( 0 0 55 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 2 " + pin(1, 0) + pin(2, 1) + pin(3, 1) +
        ") )\n" + vector_node(2, section(0, 100), pin(20, 0) + pin(11, 1)) + vector_node(3, section(1.5, 100), pin(20, 0) + pin(12, 1)) +
        "TrackNode ( 10 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 " + pin(1, 1) + ") )\n" +
        "TrackNode ( 11 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 " + pin(2, 0) + ") )\n" +
        "TrackNode ( 12 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 " + pin(3, 0) + ") )\n";
    const std::string tdb = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackDB ( Serial ( 1 ) TrackNodes ( 20\n" + nodes + ") TrItemTable ( 0\n) )\n";
    auto sections = formats::parse_track_sections(sections_text);
    auto db = formats::parse_track_database(tdb);
    check(sections.ok() && db.ok(), "the synthetic track parses");
    return std::make_unique<simulation::TrackNetwork>(std::move(db), std::move(sections));
}

struct Recorder final : server::Transport {
    void send(server::ConnectionId, net::Bytes) override {}
    void send_message(server::ConnectionId, std::uint32_t, net::Bytes) override {}
    void close(server::ConnectionId) override {}
};

formats::WagonDefinition car_definition() {
    formats::WagonDefinition car;
    car.name = "car";
    car.length = 16.0f;
    car.width = 3.0f;
    car.height = 4.5f;
    car.mass = 50000.0f;
    car.brakes.max_brake_force = 90000.0f;
    return car;
}

void write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out << text;
}

// The mod of both ways: the first car longer (a Spawn field) and heavier,
// the second one's brake force; a value that does not fit refused; a train
// named "too long" given a car a thousand kilometres long.
const char* mod_main = R"(local trains = require("@openrts/trains")
trains.Spawning:Connect(function(draft)
    local car = draft.Cars[1]
    if draft.Name == "too long" then
        car:SetData("Length", 1000000)
        return
    end
    car:SetData("Length", car:GetData("Length") + 2)
    car:SetData("Mass", car:GetData("Mass") + 3000)
    draft.Cars[2]:SetData("Brakes.MaxBrakeForce", 120000)
    local ok, why = pcall(car.SetData, car, "Length", -1)
    print("refused " .. tostring(ok) .. ": " .. tostring(why))
    print("draft " .. draft.Name .. " " .. draft.Kind .. " " .. #draft.Cars .. " " .. car.File .. " " .. tostring(car.Flipped))
end)
)";

// A host of the server's side with the mod, its journal kept.
struct Host {
    mods::ModHost host{mods::Side::server};
    std::vector<std::string> lines;

    explicit Host(const fs::path& root) {
        host.set_log([this](mods::LogLevel, const std::string& line) { lines.push_back(line); });
        host.set_car_data_types(reflect::type_of<formats::WagonDefinition>(), reflect::type_of<formats::EngineDefinition>());
        auto catalog = mods::load_order(mods::server_mods(root, {"long_cars"}));
        for (const auto& problem : catalog.problems) check(false, "the mod's catalog: " + problem);
        host.load(std::move(catalog.mods), mods::Snapshot{});
        const auto status = host.status();
        check(status.size() == 1 && status[0].state == mods::ModState::running, "the mod runs" + (status.empty() ? std::string() : ": " + status[0].why));
    }
    // What the mod printed, without the journal's own prefix.
    [[nodiscard]] std::string printed() const {
        std::string out;
        for (const auto& line : lines) {
            for (const char* key : {"refused ", "draft "}) {
                if (const auto at = line.find(key); at != std::string::npos) out += line.substr(at) + "\n";
            }
        }
        return out;
    }
};

// A train as both ways are to give it: its cars' values, who set what.
std::string told(const std::vector<const formats::WagonDefinition*>& cars, const std::vector<std::string>& by) {
    std::string out;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        char line[160];
        std::snprintf(line, sizeof line, "car %zu: length %.2f mass %.0f force %.0f by %s\n", i + 1, cars[i]->length, cars[i]->mass,
                      cars[i]->brakes.max_brake_force, i < by.size() ? by[i].c_str() : "?");
        out += line;
    }
    return out;
}

// Who set what for a car, in one order.
std::string setters(const std::map<std::string, std::string>& who) {
    std::string out;
    for (const auto& [path, mod_id] : who) out += (out.empty() ? "" : ", ") + path + "=" + mod_id;
    return out.empty() ? "nobody" : out;
}

struct Result {
    bool built = false;
    std::string train;   // told()
    std::string printed; // the mod's lines
    std::string note;    // "built without the mods' changes" said
};

// The server's way: GameServer::add_train, the session's hook to the host.
Result on_server(const fs::path& root, const formats::WagonDefinition& car, const std::string& name, const std::string& kept = {}) {
    auto network = switch_track();
    Recorder rec;
    server::ServerOptions options;
    options.route_id = "testroute";
    options.description = server::game_description("TestRoute", 1);
    server::GameServer game(rec, options, *network, nullptr);
    Host mod(root);
    game.set_spawning([&](server::TrainDraft& draft) { mod.host.train_spawning(draft); });
    game.tick(0.0);
    server::NewTrain made;
    for (std::uint32_t i = 0; i < 2; ++i) {
        made.cars.push_back({.definition = &car});
        net::TrainCar record;
        record.file = u"test\\car.wag";
        record.uid = (7u << 18) | i;
        record.mass = car.mass;
        record.width = car.width;
        record.length = car.length;
        record.height = car.height;
        made.records.push_back(record);
    }
    made.node = 1;
    made.offset = 90.0;
    made.number = 7;
    made.name = std::u16string(name.begin(), name.end()); // ASCII names here
    if (!kept.empty()) made.data = {kept};
    Result out;
    std::string error;
    const auto id = game.add_train(std::move(made), error);
    out.built = id.has_value();
    out.printed = mod.printed();
    if (!id) return out;
    const auto numbers = game.car_numbers(*id);
    std::vector<std::string> by;
    for (const auto number : numbers) {
        std::map<std::string, std::string> who;
        const auto parsed = core::json5::parse(game.car_data_by(number));
        if (parsed.value) {
            for (const auto& [path, mod_id] : parsed.value->members) who[path] = mod_id.string;
        }
        by.push_back(setters(who));
    }
    out.train = told(game.car_definitions(*id), by);
    for (const auto& line : game.take_log()) {
        if (line.find("without their changes") != std::string::npos || line.find("построен без них") != std::string::npos) out.note = "without";
    }
    return out;
}

// Single player's way: GameModWorld::spawn as TrainView::make_unit_from
// calls it (the draft, a build that makes the train and puts it down).
Result in_game(const fs::path& root, const formats::WagonDefinition& car, const std::string& name, const std::string& kept = {}) {
    auto network = switch_track();
    Host mod(root);
    viewer::GameModWorld world(viewer::GameModWorld::Sources{.spawning = [&](mods::TrainDraft& draft) { mod.host.train_spawning(draft); }});
    mods::SpawnTrain draft{.name = name};
    for (std::uint64_t i = 0; i < 2; ++i) draft.cars.push_back({.number = 41 + i, .file = &car, .name = "test\\car.wag", .kept = i == 0 ? kept : std::string()});
    std::unique_ptr<simulation::Train> train;
    const auto outcome = world.spawn(draft, [&](const std::vector<const formats::WagonDefinition*>& cars, std::string& why) {
        std::vector<simulation::CarSetup> setups;
        // As TrainView: a car's id is its number in the store.
        for (std::size_t i = 0; i < cars.size(); ++i) setups.push_back({.definition = cars[i], .id = simulation::CarId{static_cast<std::uint32_t>(41 + i)}});
        train = std::make_unique<simulation::Train>(std::move(setups));
        return train->place(*network, 1, 90.0, true, &why);
    });
    Result out;
    out.built = outcome.built;
    out.printed = mod.printed();
    if (outcome.without_mods) out.note = "without";
    if (!outcome.built) return out;
    std::vector<const formats::WagonDefinition*> cars;
    std::vector<std::string> by;
    for (std::size_t i = 0; i < train->cars().size(); ++i) {
        cars.push_back(train->cars()[i].definition);
        std::map<std::string, std::string> who;
        for (const auto& row : world.car_overrides(*train, i)) {
            if (!row.by.empty()) who[row.path] = row.by;
        }
        by.push_back(setters(who));
    }
    out.train = told(cars, by);
    return out;
}

// The steps themselves (mods::spawn_train), without a mod's host.
void the_steps() {
    const auto car = car_definition();
    simulation::CarDataStore store;
    mods::SpawnTrain train{.number = 3, .name = "steps", .kind = "loose"};
    train.cars.push_back({.number = 11, .file = &car, .name = "a.wag", .kept = "{ mass: 61000, length: 17.5, no_such: 1 }"});
    train.cars.push_back({.number = 12, .file = &car, .name = "b.wag"});
    const auto number = [](const double v) {
        core::json5::Value out;
        out.kind = core::json5::Kind::number;
        out.number = v;
        return out;
    };
    // Kept values first (Spawn fields too), then the mods; built once.
    int builds = 0;
    std::string seen;
    auto outcome = mods::spawn_train(
        store, train,
        [&](mods::TrainDraft& draft) {
            std::string why;
            const auto mass = draft.car_data(0, "mass", why);
            seen = draft.name + " " + draft.kind + " " + std::to_string(draft.cars.size()) + " " + draft.cars[1].file + " " +
                   std::to_string(mass ? static_cast<int>(mass->number) : -1);
            check(draft.set_car_data(1, "mass", number(52000.0), "m", why), "steps: a value set: " + why);
            check(!draft.set_car_data(1, "mass", number(-5.0), "m", why) && why.find("mass") != std::string::npos, "steps: a wrong one refused with its reason: " + why);
        },
        [&](const std::vector<const formats::WagonDefinition*>& cars, std::string&) {
            ++builds;
            return cars.size() == 2 && std::abs(cars[0]->mass - 61000.0f) < 1.0f && std::abs(cars[0]->length - 17.5f) < 1e-3f &&
                   std::abs(cars[1]->mass - 52000.0f) < 1.0f;
        });
    check(outcome.built && outcome.changed && !outcome.without_mods && builds == 1, "steps: the placement's values, then the mods', built once");
    check(seen == "steps loose 2 b.wag 61000", "steps: the mods see the draft after the placement's values: " + seen);
    check(outcome.notes.size() == 1 && outcome.notes[0].find("no_such") != std::string::npos, "steps: a kept value that does not fit is told");
    check(outcome.touched == std::vector<std::uint64_t>({11, 12}), "steps: the cars whose data changed");
    // Built wrong as the mods changed it: again without their changes, the placement's kept.
    builds = 0;
    outcome = mods::spawn_train(
        store, train,
        [&](mods::TrainDraft& draft) {
            std::string why;
            (void)draft.set_car_data(0, "mass", number(99000.0), "m", why);
        },
        [&](const std::vector<const formats::WagonDefinition*>& cars, std::string& why) {
            ++builds;
            if (cars[0]->mass > 90000.0f) {
                why = "too heavy";
                return false;
            }
            return std::abs(cars[0]->mass - 61000.0f) < 1.0f && cars[1] == &car;
        });
    check(outcome.built && outcome.without_mods && outcome.refused == "too heavy" && builds == 2 && outcome.error.empty(),
          "steps: not built as changed: built without the mods' changes, the reason kept");
    check(store.definition(11) && !store.definition(12), "steps: the placement's values stay, the mods' are gone");
    // Not built either way: nothing is kept.
    outcome = mods::spawn_train(store, train, {}, [](const std::vector<const formats::WagonDefinition*>&, std::string& why) {
        why = "no room";
        return false;
    });
    check(!outcome.built && outcome.error == "no room" && !outcome.without_mods && !store.definition(11) && !store.definition(12),
          "steps: a train that is not built leaves nothing");
}

} // namespace

int main() {
    const auto root = tests::test_temp_folder("openrts-train-spawn");
    std::error_code ignored;
    fs::remove_all(root, ignored);
    write(root / "MODS_OPENRTS" / "long_cars" / "mod.json5",
          "{ id: \"long_cars\", name: \"long_cars\", version: \"1.0.0\", api: \"1.0\", permissions: [\"cardata\"] }");
    write(root / "MODS_OPENRTS" / "long_cars" / "server" / "main.luau", mod_main);

    the_steps();

    const auto car = car_definition();
    // One mod, one draft, the two ways: the same train.
    {
        const auto a = on_server(root, car, "plain");
        const auto b = in_game(root, car, "plain");
        check(a.built && b.built, "both ways build the train");
        check(a.train.find("car 1: length 18.00 mass 53000 force 90000") == 0 && a.train.find("car 2: length 16.00 mass 50000 force 120000") != std::string::npos,
              "the server's train has what the mod set, the Spawn field too:\n" + a.train);
        check(a.train.find("long_cars") != std::string::npos, "and who set it");
        check(a.train == b.train, "the same train on both ways:\n" + a.train + "---\n" + b.train);
        check(!a.printed.empty() && a.printed.find("refused false") == 0 && a.printed.find("Length") != std::string::npos &&
                  a.printed.find("draft plain static 2 test\\car.wag false") != std::string::npos,
              "the mod saw the draft and its wrong value's refusal:\n" + a.printed);
        check(a.printed == b.printed, "the same draft and the same refusal on both ways:\n" + a.printed + "---\n" + b.printed);
        check(a.note.empty() && b.note.empty(), "no changes dropped");
    }
    // What a placement kept for a car is under the mods' values on both ways.
    {
        const std::string kept = "{ \"brakes.max_brake_force\": 70000, mass: 40000 }";
        const auto a = on_server(root, car, "kept", kept);
        const auto b = in_game(root, car, "kept", kept);
        check(a.built && b.built && a.train.find("car 1: length 18.00 mass 43000 force 70000") == 0, "the placement's values, then the mod's:\n" + a.train);
        check(a.train == b.train && a.printed == b.printed, "the same on both ways:\n" + a.train + "---\n" + b.train);
    }
    // A train that does not build as the mod changed it: without its changes, on both ways.
    {
        const auto a = on_server(root, car, "too long");
        const auto b = in_game(root, car, "too long");
        check(a.built && b.built && a.note == "without" && b.note == "without",
              "both ways build it without the mod's changes and say so: " + std::to_string(a.built) + std::to_string(b.built) + " " + a.note + "/" + b.note);
        check(a.train.find("car 1: length 16.00 mass 50000 force 90000") == 0 && a.train == b.train,
              "the same train of its files on both ways:\n" + a.train + "---\n" + b.train);
    }
    fs::remove_all(root, ignored);
    if (failures == 0) std::cout << "train spawn: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
