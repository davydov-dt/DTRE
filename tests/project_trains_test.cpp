// A project's consists and cars' data in its built route (docs/editor.md,
// 2.3; docs/consist-editor.md): Trains/ carried into it and out of it again,
// nothing of the installation changed, a consist whose car is nowhere told
// and built all the same; the built route's trains over TRAINS on that route
// alone, for the game's reader and the server's; packed and read back.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <openrts/assets/car_model.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/network.hpp>
#include "model_files.hpp"
#include "test_temp.hpp"

using namespace openrts;
namespace fs = std::filesystem;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::string wagon(const std::string& name, const std::string& mass) {
    return "Wagon ( " + name + " Type ( Freight ) WagonShape ( box.s ) Size ( 3m 4m 14m ) Mass ( " + mass
           + " ) WheelRadius ( 0.475m ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) )";
}

std::string consist(const std::string& name, const std::vector<std::string>& cars) {
    std::string out = "SIMISA@@@@@@@@@@JINX0D0t______\r\n\r\nTrain (\r\n\tTrainCfg ( \"" + name + "\"\r\n\t\tName ( \"" + name + "\" )\r\n\t\tMaxVelocity ( 20 1 )\r\n";
    int uid = 0;
    for (const auto& car : cars) out += "\t\tWagon (\r\n\t\t\tWagonData ( " + car + " )\r\n\t\t\tUiD ( " + std::to_string(uid++) + " )\r\n\t\t)\r\n";
    return out + "\t)\r\n)\r\n";
}

// Every file under a folder: its bytes' hash and its time.
struct Seen {
    core::Hash128 bytes{};
    fs::file_time_type time;
    bool operator==(const Seen&) const = default;
};
std::map<std::string, Seen> tree(const fs::path& folder, const std::string& without = {}) {
    std::map<std::string, Seen> out;
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(folder, ec)) {
        if (!entry.is_regular_file()) continue;
        auto name = core::path_text(entry.path().lexically_relative(folder));
        std::replace(name.begin(), name.end(), '\\', '/');
        if (!without.empty() && name.starts_with(without + "/")) continue;
        out[name] = {core::hash128(read(entry.path())), entry.last_write_time()};
    }
    return out;
}

core::VirtualPath at(const std::string& path) { return core::VirtualPath::parse(path).value(); }

float mass_of(const core::Vfs& vfs, const std::string& name) { return formats::load_wagon(vfs, "Wag", name, false).mass; }

std::string changed(const std::map<std::string, Seen>& before, const std::map<std::string, Seen>& now) {
    std::string out;
    for (const auto& [name, seen] : before)
        if (const auto it = now.find(name); it == now.end()) out += "; gone " + name;
        else if (!(it->second == seen)) out += (it->second.bytes == seen.bytes ? "; time of " : "; bytes of ") + name;
    for (const auto& [name, seen] : now)
        if (!before.contains(name)) out += "; new " + name;
    return out;
}

std::string told(const project::BuildReport& r) {
    std::string all = r.error;
    for (const auto& s : r.sources) all += "; " + project::shown_name(s.source) + " " + std::to_string(static_cast<int>(s.state)) + " " + s.message;
    for (const auto& p : r.trains.problems) all += "; problem " + project::train_problem_text(p);
    return all;
}

} // namespace

int main() {
    using project::Root;
    const auto work = tests::test_temp_folder("openrts-project-trains-test");
    fs::remove_all(work);

    // An installation: a route, two cars, two consists, a mod with data of
    // a car of its own.
    const auto root = work / "install";
    write(root / "GLOBAL" / "tsection.dat",
          "SIMISA@@@@@@@@@@JINX0T0t______\r\n\r\nTrackSections ( 1\r\n\tTrackSection ( 1 SectionSize ( 1.5 10 ) )\r\n)\r\n"
          "TrackShapes ( 1\r\n\tTrackShape ( 1\r\n\t\tFileName ( straight.s )\r\n\t\tNumPaths ( 1 )\r\n\t\tSectionIdx ( 1 0 0 0 0 1 )\r\n\t)\r\n)\r\n");
    write(root / "ROUTES" / "Other" / "Other.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Other ) )\n");
    write(root / "TRAINS" / "TRAINSET" / "Wag" / "box.wag", wagon("box", "22t"));
    write(root / "TRAINS" / "TRAINSET" / "Wag" / "gon.wag", wagon("gon", "80t"));
    write(root / "TRAINS" / "CONSISTS" / "plain.con", consist("plain", {"box Wag"}));
    write(root / "TRAINS" / "CONSISTS_RTS" / "same.con", consist("same", {"gon Wag"}));
    write(root / "MODS_OPENRTS" / "edits" / "TRAINS" / "TRAINSET" / "Wag" / "box.wag.openrts", "Wagon (\r\n\tMass ( 30t )\r\n)\r\n");
    write(root / "openrts.ini", "[Mods]\n1 = edits\n");
    const auto installed = tree(root, "ROUTES_OPENRTS");

    // A project with a little track, so that a server may open its route.
    std::string error;
    auto p = *project::create_project(work / "project", "Свой", "Own_trains", error);
    check(project::write_route_scene(p, error), "its route scene: " + error);
    {
        scene::Scene s;
        auto& a = s.create("a");
        a.add<track::TrackPiece>().msts_shape = 1;
        auto& line = s.create("line");
        line.transform().position = {0.0, 0.0, 10.0};
        line.add<track::TrackAlignment>().points = {{{0.0, 0.0}}, {{0.0, 50.0}}};
        track::join(a, 1, line, 0);
        write(p.scenes() / "track.scene.json5", scene::save_scene(s));
    }
    const auto out = root / "ROUTES_OPENRTS" / "Own_trains";
    project::BuildOptions options{.installation = root, .jobs = 2, .version = "test"};
    auto r = project::build_project(p, options);
    check(r.ok() && r.trains.files == 0 && r.trains.consists.empty() && !fs::exists(out / "Trains"), "no Trains/, none in the route: " + told(r));
    const auto plain_hash = r.hash;
    {
        const auto manifest = project::read_manifest(read(out / "route.orc"), error);
        check(manifest && !manifest->trains, "and the manifest does not speak of them");
        core::Vfs vfs;
        core::mount_installation(vfs, root, core::load_installation_config(root));
        check(assets::mount_route_trains(vfs, at("ROUTES/Own_trains")).mount == 0 && assets::route_consists(vfs, at("ROUTES/Own_trains")).empty(), "nothing mounted");
    }

    // The project's: data of a car of the game's, a consist called as the
    // game's, one of a folder of its own, one with a car that is nowhere, a
    // car whole.
    const auto trains = p.trains();
    const std::string heavy = "# kept as written\r\nWagon (\r\n\tMass ( 61.5t )\r\n)\r\n";
    write(trains / "TRAINSET" / "Wag" / "box.wag.openrts", heavy);
    write(trains / "TRAINSET" / "Own" / "own.wag", wagon("own", "44t"));
    write(trains / "TRAINSET" / "Own" / "roof.png", "not to be imported");
    write(trains / "CONSISTS" / "same.con", consist("same", {"box Wag", "box Wag", "own Own"}));
    write(trains / "CONSISTS" / fs::path(u8"Грузовые") / fs::path(u8"Свой состав.con"), consist("Свой состав", {"box Wag"}));
    write(trains / "CONSISTS" / "lost.con", consist("lost", {"box Wag", "gone Nowhere", "gone Nowhere", "gone2 Nowhere"}));
    r = project::build_project(p, options);
    check(r.ok() && r.failed == 0 && r.trains.files == 6 && r.trains.consists.size() == 3 && r.trains.cars == std::vector<std::string>{"Wag/box.wag"}, "all of Trains/ built: " + told(r));
    check(r.hash != plain_hash, "a client without them has another build");
    check(read(out / "Trains" / "TRAINSET" / "Wag" / "box.wag.openrts") == heavy && read(out / "Trains" / "TRAINSET" / "Own" / "roof.png") == "not to be imported", "carried as they are");
    check(fs::exists(out / "Trains" / "CONSISTS_RTS" / "same.con") && fs::exists(out / "Trains" / "CONSISTS_RTS" / fs::path(u8"Грузовые") / fs::path(u8"Свой состав.con")) && !fs::exists(out / "Trains" / "CONSISTS"),
          "the consists where the game looks first");
    check(r.trains.problems.size() == 1 && r.trains.problems[0].kind == project::TrainProblem::Kind::no_cars && r.trains.problems[0].name == "lost"
              && r.trains.problems[0].cars == std::vector<std::string>{"nowhere/gone.wag", "nowhere/gone2.wag"},
          "the cars that are nowhere, each once: " + told(r));
    const auto lost = std::find_if(r.sources.begin(), r.sources.end(), [](const auto& s) { return s.source == project::Source{Root::trains, "CONSISTS/lost.con"}; });
    check(lost != r.sources.end() && lost->state == project::SourceState::State::carried && lost->message.find("nowhere/gone.wag") != std::string::npos
              && fs::exists(out / "Trains" / "CONSISTS_RTS" / "lost.con"),
          "its consist is built and says so");
    check(changed(installed, tree(root, "ROUTES_OPENRTS")).empty(), "the installation as it was, to the byte and the time" + changed(installed, tree(root, "ROUTES_OPENRTS")));

    // Built again: nothing written, not the manifest either.
    const auto built = tree(out);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    r = project::build_project(p, options);
    check(r.ok() && r.built == 0 && r.deleted.empty() && r.trains.problems.size() == 1 && changed(built, tree(out)).empty(), "nothing changed, nothing written: " + told(r) + changed(built, tree(out)));

    // The game on the route, on another one.
    const auto as_game = [&](const std::string& route, const fs::path& where, const auto& look) {
        core::Vfs vfs;
        core::mount_installation(vfs, where, core::load_installation_config(where));
        const auto mounted = assets::mount_route_trains(vfs, at("ROUTES/" + route));
        look(vfs, mounted);
    };
    as_game("Own_trains", root, [&](const core::Vfs& vfs, const assets::RouteTrains& mounted) {
        check(mounted.mount != 0 && mounted.consists == 3 && mounted.cars == 1, "the route's trains: " + std::to_string(mounted.consists) + ", " + std::to_string(mounted.cars));
        check(std::abs(mass_of(vfs, "box") - 61500.0f) < 1.0f, "the car has the project's data, over a mod's too: " + std::to_string(mass_of(vfs, "box")));
        check(std::abs(mass_of(vfs, "gon") - 80000.0f) < 1.0f, "another car its own");
        check(vfs.read_below_path_mounts(at("TRAINS/TRAINSET/Wag/box.wag.openrts")).value_or("").find("30t") != std::string::npos, "the mod's data can still be read");
        const auto same = formats::load_consist(vfs, "same");
        check(same.ok() && same.entries.size() == 3 && same.entries[2].name == "own", "a consist called as the game's is the project's");
        check(formats::load_consist(vfs, "Свой состав").ok() && formats::load_consist(vfs, "plain").ok(), "one in a folder is found, the game's others too");
        check(std::abs(formats::load_wagon(vfs, "Own", "own", false).mass - 44000.0f) < 1.0f, "a car of the project's own");
        const auto own = assets::route_consists(vfs, at("ROUTES/Own_trains"));
        check(own.size() == 3 && own[0].str() == "ROUTES/Own_trains/Trains/CONSISTS_RTS/lost.con" && formats::load_consist(vfs, own[0].str()).ok(), "its own consists, by their place in the route");
    });
    as_game("Other", root, [&](const core::Vfs& vfs, const assets::RouteTrains& mounted) {
        check(mounted.mount == 0 && std::abs(mass_of(vfs, "box") - 30000.0f) < 1.0f, "on another route the car is as it was: " + std::to_string(mass_of(vfs, "box")));
        check(formats::load_consist(vfs, "same").entries.size() == 1 && !formats::load_consist(vfs, "lost").ok(), "and so are the consists");
    });

    // The server on the same route.
    {
        const auto route = server::ServerRoute::load(root, "own_trains", error, work / "server");
        check(route != nullptr, "the server opens it: " + error);
        if (route) {
            const auto files = route->consist_files();
            const auto same = std::find_if(files.begin(), files.end(), [](const auto& f) { return f.name == "same"; });
            check(files.size() == 4 && same != files.end(), "the server lists the game's and the project's: " + std::to_string(files.size()));
            if (same != files.end()) check(formats::load_consist(route->vfs(), same->path).entries.size() == 3, "the project's of the two of one name");
            check(std::abs(mass_of(route->vfs(), "box") - 61500.0f) < 1.0f, "and the car as the client has it");
        }
    }

    // One of them saved while the editor is open: a partial build.
    options.only = {{Root::trains, "CONSISTS/lost.con"}};
    write(trains / "CONSISTS" / "lost.con", consist("lost", {"box Wag"}));
    r = project::build_project(p, options);
    check(r.ok() && r.built == 1 && r.sources.size() == 1 && r.trains.consists.size() == 3 && r.trains.problems.empty(), "that consist alone, the rest known: " + told(r));
    options.only.clear();
    // A consist that is none, data of a car that is not there.
    write(trains / "CONSISTS" / "bad.con", "nothing");
    write(trains / "TRAINSET" / "Nowhere" / "x.eng.openrts", "Wagon ( Mass ( 1t ) )");
    r = project::build_project(p, options);
    check(r.ok() && r.trains.problems.size() == 2 && r.trains.problems[0].kind == project::TrainProblem::Kind::unreadable
              && r.trains.problems[1].kind == project::TrainProblem::Kind::no_car && r.trains.problems[1].name == "Nowhere/x.eng",
          "both told, both built: " + told(r));
    // The same name twice: one of them is built.
    write(trains / "CONSISTS_RTS" / "same.con", consist("same", {"gon Wag"}));
    r = project::build_project(p, options);
    check(r.failed == 1 && formats::parse_consist(read(out / "Trains" / "CONSISTS_RTS" / "same.con")).entries.size() == 3, "a consist in both folders: said, the one of CONSISTS built: " + told(r));

    // Packed: another installation reads the archive.
    fs::remove_all(trains / "CONSISTS_RTS");
    r = project::build_project(p, options);
    check(r.ok() && project::pack_built_route(out, error), "packed: " + error + told(r));
    const auto other = work / "other";
    fs::create_directories(other / "ROUTES_OPENRTS");
    fs::create_directories(other / "ROUTES");
    fs::copy(root / "TRAINS", other / "TRAINS", fs::copy_options::recursive);
    fs::rename(root / "ROUTES_OPENRTS" / "Own_trains.zip", other / "ROUTES_OPENRTS" / "Own_trains.zip");
    as_game("Own_trains", other, [&](const core::Vfs& vfs, const assets::RouteTrains& mounted) {
        check(mounted.consists == 4 && std::abs(mass_of(vfs, "box") - 61500.0f) < 1.0f && formats::load_consist(vfs, "same").entries.size() == 3, "the archive carries them");
    });

    // A model of the project's on a car: the companion and the model both in
    // the built route, found on it alone.
    {
        write(trains / "TRAINSET" / "Wag" / "gon.wag.openrts", "Wagon (\r\n\tORTSAttach ( \"Post\" 0 3 6 Model ( \"Models/post.glb\" ) )\r\n)\r\n");
        write(p.content() / "Models" / "post.glb", model_files::make_glb());
        r = project::build_project(p, options);
        check(r.ok() && r.failed == 0, "built with a model on a car: " + told(r));
        const auto model_of = [&](const core::Vfs& vfs, const std::string& route) {
            const auto car = formats::load_wagon(vfs, "Wag", "gon", false);
            check(std::abs(car.mass - 80000.0f) < 1.0f, "nothing else of the car changed");
            if (car.attached.empty()) return std::string("no point");
            const auto found = assets::car_model_path(vfs, "Wag", car.attached[0].model, at("ROUTES/" + route));
            return found.empty() ? std::string("no model") : found.key();
        };
        as_game("Own_trains", root, [&](const core::Vfs& vfs, const assets::RouteTrains&) {
            check(model_of(vfs, "Own_trains") == "routes/own_trains/models/post.glb", "the model on its point is the route's: " + model_of(vfs, "Own_trains"));
        });
        as_game("Other", root, [&](const core::Vfs& vfs, const assets::RouteTrains&) { check(model_of(vfs, "Other") == "no point", "on another route the car has no point: " + model_of(vfs, "Other")); });
        fs::remove(trains / "TRAINSET" / "Wag" / "gon.wag.openrts");
        fs::remove(p.content() / "Models" / "post.glb");
        r = project::build_project(p, options);
        check(r.ok(), "and taken away: " + told(r));
    }

    // The menu's files are not watched: a route built again is read again.
    {
        core::Vfs vfs;
        core::mount_installation(vfs, root, core::load_installation_config(root));
        check(!core::reread_built_routes(vfs, root), "nothing built since");
        write(trains / "CONSISTS" / "later.con", consist("later", {"box Wag"}));
        r = project::build_project(p, options);
        check(r.ok() && assets::route_consists(vfs, at("ROUTES/Own_trains")).size() == 4, "not known yet");
        check(core::reread_built_routes(vfs, root) && assets::route_consists(vfs, at("ROUTES/Own_trains")).size() == 5, "read again, the new one is there");
    }

    // Gone from the project, gone from the route.
    fs::remove(trains / "TRAINSET" / "Wag" / "box.wag.openrts");
    fs::remove(trains / "CONSISTS" / "same.con");
    r = project::build_project(p, options);
    check(r.ok() && r.deleted.size() == 2 && !fs::exists(out / "Trains" / "TRAINSET" / "Wag") && !fs::exists(out / "Trains" / "CONSISTS_RTS" / "same.con"), "deleted, with the folder left empty: " + told(r));
    as_game("Own_trains", root, [&](const core::Vfs& vfs, const assets::RouteTrains&) {
        check(std::abs(mass_of(vfs, "box") - 30000.0f) < 1.0f && formats::load_consist(vfs, "same").entries.size() == 1, "the game's own again");
    });
    fs::remove_all(trains);
    r = project::build_project(p, options);
    const auto manifest = project::read_manifest(read(out / "route.orc"), error);
    check(r.ok() && !fs::exists(out / "Trains") && manifest && !manifest->trains && r.hash == plain_hash, "all of Trains/ gone: the route as before it");
    check(changed(installed, tree(root, "ROUTES_OPENRTS")).empty(), "the installation still as it was" + changed(installed, tree(root, "ROUTES_OPENRTS")));

    // Built elsewhere, with no installation to look in: nothing said of the cars.
    write(trains / "CONSISTS" / "lost.con", consist("lost", {"gone Nowhere"}));
    fs::remove(p.scenes() / "track.scene.json5"); // the track needs GLOBAL
    r = project::build_project(p, {.output = work / "elsewhere" / "deep" / "Own_trains", .version = "test"});
    check(r.ok() && r.trains.problems.empty() && !r.trains.cars_known && r.trains.consists.size() == 1, "no installation: the cars are not judged: " + told(r));

    fs::remove_all(work);
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "project trains checks passed\n";
    return 0;
}
