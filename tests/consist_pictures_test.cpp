// The consist editor's cards' pictures (viewer/src/consist_pictures.hpp),
// with no window and no video card: the folder they are kept in is held
// under its size (the files longest unused go first, a half-written one
// left behind goes too), a car that is not there gives no picture and no
// file; a picture's name follows the files it is drawn from: the car's
// own, its model's, and those of its folder (a texture repainted, the
// model's .sd changed: another name, the picture is made again); the models
// on a car's points, where they are looked for and where they stand. With the
// test installation: pictures of a sample of its cars are made on this
// thread, written as files, and the second time taken from those files.

#include "car_attach.hpp"
#include "consist_look.hpp"
#include "consist_pictures.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/consist.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

using openrts::viewer::ConsistPictures;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

void write(const std::filesystem::path& file, const std::size_t bytes, const std::chrono::hours ago) {
    std::filesystem::create_directories(file.parent_path());
    {
        std::ofstream out(file, std::ios::binary);
        const std::string filler(bytes, 'x');
        out.write(filler.data(), static_cast<std::streamsize>(filler.size()));
    }
    std::filesystem::last_write_time(file, std::filesystem::file_time_type::clock::now() - ago);
}

void folder_checks(const std::filesystem::path& scratch) {
    std::error_code error;
    const auto folder = scratch / "kept";
    std::filesystem::remove_all(folder, error);
    // Five pictures of 1000 bytes, the first the longest unused; a note that is none of ours.
    for (int i = 0; i < 5; ++i) write(folder / ("p" + std::to_string(i) + ".png"), 1000, std::chrono::hours(50 - i * 10));
    write(folder / "note.txt", 300, std::chrono::hours(90));
    write(folder / "old.png.new", 200, std::chrono::hours(3));
    write(folder / "fresh.png.new", 200, std::chrono::hours(0));

    // Under its size: nothing goes but the old leftover.
    check(ConsistPictures::clean(folder, 6000, 3000) == 5000, "a folder under its size keeps its pictures");
    check(!std::filesystem::exists(folder / "old.png.new"), "a half-written file left hours ago goes");
    check(std::filesystem::exists(folder / "fresh.png.new"), "a file being written now stays");
    for (int i = 0; i < 5; ++i) check(std::filesystem::exists(folder / ("p" + std::to_string(i) + ".png")), "picture " + std::to_string(i) + " kept");

    // Over it: down to `after`, the longest unused first.
    check(ConsistPictures::clean(folder, 4500, 2500) == 2000, "a folder over its size is cleaned down");
    check(!std::filesystem::exists(folder / "p0.png") && !std::filesystem::exists(folder / "p1.png") && !std::filesystem::exists(folder / "p2.png"),
          "the longest unused pictures go first");
    check(std::filesystem::exists(folder / "p3.png") && std::filesystem::exists(folder / "p4.png"), "the pictures used lately stay");
    check(std::filesystem::exists(folder / "note.txt"), "a file that is not a picture is left alone");
    // No folder at all: nothing, and no failure.
    check(ConsistPictures::clean(scratch / "none_such", 10, 5) == 0, "a folder that is not there");
    std::filesystem::remove_all(folder, error);
}

void missing_car_check(const std::filesystem::path& scratch) {
    std::error_code error;
    const auto folder = scratch / "missing";
    std::filesystem::remove_all(folder, error);
    openrts::core::Vfs vfs;
    vfs.build_index();
    const auto made = ConsistPictures::make(vfs, folder, "no_such_folder", "no_such_car", false);
    check(made.pixels.empty() && !made.error.empty(), "a car that is not there gives no picture");
    check(!std::filesystem::exists(folder) || std::filesystem::is_empty(folder), "and no file");
    std::filesystem::remove_all(folder, error);
}

void put(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

// A picture's name (ConsistPictures::Made::identity) by the files it is
// drawn from, with cars that are files of a few words: none can be drawn,
// each has its name all the same.
void identity_checks(const std::filesystem::path& scratch) {
    std::error_code error;
    const auto root = scratch / "named";
    std::filesystem::remove_all(root, error);
    const auto set = root / "TRAINS" / "TRAINSET";
    const std::string wagon = "Wagon ( car Type ( Freight ) WagonShape ( box.s ) Size ( 3 4 14 ) Mass ( 22t ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) Coupling ( Type ( Automatic ) ) )";
    put(set / "Wag" / "box.wag", wagon);
    put(set / "Wag" / "other.wag", wagon);
    put(set / "Wag" / "box.s", "shape");
    put(set / "Wag" / "box.sd", "description");
    put(set / "Wag" / "side.ace", "paint");
    put(set / "Elsewhere" / "side.ace", "paint");
    put(set / "Late" / "late.wag", wagon);
    // A texture of the car's folder that another source gives (a mod's).
    const auto over = scratch / "named_over";
    std::filesystem::remove_all(over, error);
    put(over / "TRAINS" / "TRAINSET" / "Wag" / "over.ace", "paint");
    openrts::core::Vfs vfs;
    vfs.mount_directory(root);
    vfs.mount_directory(over);
    vfs.build_index();
    const auto pictures = root / "pictures";
    const auto name_of = [&](const char* car = "box", ConsistPictures::Folders* folders = nullptr) {
        return ConsistPictures::make(vfs, pictures, "Wag", car, false, {}, folders).identity;
    };
    const auto first = name_of();
    check(first.size() == 16, "a car with a model has its picture's name, drawn or not: " + first);
    check(name_of() == first, "the same files: the same name");
    check(name_of("other") != first && !name_of("other").empty(), "another car of the folder: its own name");
    // Written in the same instant a file keeps its time: each change is a second later than the last.
    int later = 0;
    const auto change = [&](const std::filesystem::path& file, const std::string& text) {
        put(file, text);
        std::filesystem::last_write_time(file, std::filesystem::file_time_type::clock::now() + std::chrono::seconds(++later));
        vfs.rescan_all();
    };
    // A texture repainted: as many bytes, written later.
    change(set / "Wag" / "side.ace", "PAINT");
    const auto repainted = name_of();
    check(repainted != first, "a texture of the folder repainted: another name");
    change(set / "Wag" / "box.sd", "description 2");
    const auto described = name_of();
    check(described != repainted, "the model's .sd changed: another name");
    change(set / "Wag" / "roof.ace", "new");
    const auto added = name_of();
    check(added != described, "a texture put into the folder: another name");
    change(set / "Wag" / "TEXTURES" / "under.ace", "new");
    const auto under = name_of();
    check(under != added, "a texture put into the folder's TEXTURES: another name");
    change(set / "Elsewhere" / "side.ace", "PAINT 2");
    check(name_of() == under, "a file of another folder changed: the same name");
    change(over / "TRAINS" / "TRAINSET" / "Wag" / "over.ace", "PAINT");
    const auto over_repainted = name_of();
    check(over_repainted != under, "a texture of the folder that another source gives repainted: another name");
    change(set / "Wag" / "box.s", "shape 2");
    const auto shaped = name_of();
    check(shaped != over_repainted, "the model changed: another name");
    // The folder's stamp kept: looked at once for all its cars, as it was then.
    {
        ConsistPictures::Folders folders;
        check(name_of("box", &folders) == shaped && name_of("other", &folders) != shaped && folders.stamps.size() == 3,
              "the folders' stamps are kept: " + std::to_string(folders.stamps.size()) + " for two cars of one folder");
        change(set / "Wag" / "side.ace", "paint 3");
        check(name_of("box", &folders) == shaped, "kept stamps are as the files were published; a new publication has its own");
        check(name_of() != shaped, "looked at anew: the texture's change is seen");
    }
    check(!std::filesystem::exists(pictures) || std::filesystem::is_empty(pictures), "no picture drawn: no file");
    // A car whose model is not there: what it names is known, and found once it is put there.
    {
        using openrts::viewer::consist_read_look;
        const auto before = consist_read_look(vfs, "Late", "late", false);
        check(before.read && before.shape.empty() && !before.named.empty(), "a car whose model is not there: the model it names is kept: " + before.named.str());
        check(ConsistPictures::make(vfs, pictures, "Late", "late", false).identity.empty(), "and no picture's name");
        change(set / "Late" / "box.s", "shape");
        const auto after = consist_read_look(vfs, "Late", "late", false);
        check(after.read && after.shape == before.named, "the model put there: found by the name kept");
        check(!ConsistPictures::make(vfs, pictures, "Late", "late", false).identity.empty(), "and its picture has a name");
    }
    std::filesystem::remove_all(root, error);
    std::filesystem::remove_all(over, error);
}

// The models on a car's points (formats::CarAttach): the files its companion
// names, in the order the game looks; where one stands while the node it is
// on moves.
void points_checks(const std::filesystem::path& scratch) {
    std::error_code error;
    const auto root = scratch / "points";
    std::filesystem::remove_all(root, error);
    const auto set = root / "TRAINS" / "TRAINSET" / "Wag";
    put(set / "box.wag", "Wagon ( car Type ( Freight ) WagonShape ( box.s ) Size ( 3 4 14 ) Mass ( 22t ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) Coupling ( Type ( Automatic ) ) )");
    put(set / "box.s", "shape");
    put(set / "both.s", "shape");
    put(root / "GLOBAL" / "SHAPES" / "far.s", "shape");
    for (const char* name : {"both.s", "far.s", "route.s"}) put(root / "ROUTES" / "Mine" / "SHAPES" / name, "shape");
    put(root / "ROUTES" / "Mine" / "Models" / "mast.s", "shape");
    openrts::core::Vfs vfs;
    vfs.mount_directory(root);
    vfs.build_index();
    std::string companion = "Wagon (";
    for (const char* name : {"both.s", "far.s", "route.s", "Models/mast.s", "models\\MAST.S", "ROUTES/Mine/Models/mast.s", "nowhere.s", "../../../secret.s"})
        companion += std::string(" ORTSAttach ( \"") + name + "\" 0 1 2 Model ( \"" + name + "\" ) )";
    companion += " ORTSAttach ( Bare 0 0 0 ) )";
    const auto route = *openrts::core::VirtualPath::parse("ROUTES/Mine");
    const auto look = openrts::viewer::consist_read_look(vfs, "Wag", "box", false, &companion, route);
    const std::vector<std::string> wanted{"trains/trainset/wag/both.s", "global/shapes/far.s", "routes/mine/shapes/route.s", "routes/mine/models/mast.s", "routes/mine/models/mast.s", "routes/mine/models/mast.s", "", "", ""};
    check(look.read && look.attached.size() == wanted.size(), "nine points: " + std::to_string(look.attached.size()));
    for (std::size_t i = 0; i < wanted.size() && i < look.attached.size(); ++i)
        check(look.attached[i].key() == wanted[i], look.definition.attached[i].name + " is " + look.attached[i].str());
    const auto elsewhere = openrts::viewer::consist_read_look(vfs, "Wag", "box", false, &companion);
    check(elsewhere.attached.size() == 9 && elsewhere.attached[0] == look.attached[0] && elsewhere.attached[2].empty() && elsewhere.attached[3].empty(), "with no route its models are not found, the car's own are");
    // Repainted by a point's model: the picture's name follows its file.
    put(set / "box.wag.openrts", "Wagon ( ORTSAttach ( Far 0 0 0 Model ( far.s ) ) )");
    vfs.rescan_all();
    const auto name_of = [&] { return ConsistPictures::make(vfs, root / "pictures", "Wag", "box", false).identity; };
    const auto first = name_of();
    put(root / "GLOBAL" / "SHAPES" / "far.s", "another shape");
    vfs.rescan_all();
    check(!first.empty() && name_of() != first, "a point's model changed: the picture is another");
    std::filesystem::remove_all(root, error);

    // A body, a bogie on it (its nodes 2 m high and scaled), a wheel set.
    openrts::assets::Model rig;
    const auto node = [&](const char* name, const std::int32_t parent, const float y, const float z, const float size) {
        openrts::assets::NodeMatrix matrix{};
        matrix.values[0] = matrix.values[4] = matrix.values[8] = size;
        matrix.values[10] = y, matrix.values[11] = z;
        matrix.name = name;
        rig.nodes.push_back(matrix);
        rig.parents.push_back(parent);
    };
    node("MAIN", -1, 0.0f, 0.0f, 1.0f);
    node("BOGIE1", 0, 1.0f, 5.0f, 2.0f);
    node("WHEELS11", 1, 0.5f, 1.0f, 1.0f);
    using openrts::viewer::attach_node;
    using openrts::viewer::attach_place;
    const auto at = [](const glm::mat4& m, const float x, const float y, const float z) { return glm::length(glm::vec3{m[3]} - glm::vec3{x, y, z}) < 1e-4f && std::abs(glm::length(glm::vec3{m[0]}) - 1.0f) < 1e-4f; };
    const openrts::formats::CarPlace place{0.5f, 0.25f, 1.0f, 0.0f, 0.0f, 0.0f};
    check(attach_node(rig, "bogie1") == 1 && attach_node(rig, "") == -1 && attach_node(rig, "BOGIE") == -1, "a node by its whole name, in any case");
    check(at(attach_place(place, &rig, -1, {}), 0.5f, 0.25f, 1.0f) && at(attach_place(place, nullptr, 1, {}), 0.5f, 0.25f, 1.0f), "on the car itself");
    check(at(attach_place(place, &rig, 1, {}), 0.5f, 1.25f, 6.0f), "on the bogie: from its middle, in metres whatever its scale");
    check(at(attach_place(place, &rig, 2, {}), 0.5f, 2.25f, 8.0f), "on the wheel set: by its parents too");
    // The bogie turned to its right by a quarter: its front looks along x.
    const std::vector<openrts::renderer::NodeAdjustment> turned{{.matrix = 1, .local = glm::rotate(glm::mat4{1.0f}, glm::radians(90.0f), glm::vec3{0.0f, 1.0f, 0.0f})}};
    check(at(attach_place(place, &rig, 1, turned), 1.0f, 1.25f, 4.5f), "it turns with the bogie");
    check(at(attach_place(place, &rig, -1, turned), 0.5f, 0.25f, 1.0f), "one on the car does not");
}

void content_checks(const std::filesystem::path& root, const std::filesystem::path& scratch) {
    std::error_code error;
    const auto folder = scratch / "pictures";
    std::filesystem::remove_all(folder, error);
    openrts::core::Vfs vfs;
    openrts::core::mount_installation(vfs, root, openrts::core::load_installation_config(root));
    vfs.build_index();
    const auto stock = openrts::editor::list_stock(vfs);
    check(stock.size() > 100, "the installation's cars are listed");
    if (stock.size() <= 100) return;
    // A sample across the whole list: every car of a step that gives 48.
    const std::size_t step = stock.size() / 48;
    std::size_t asked = 0, made_now = 0, no_model = 0, from_files = 0, covered = 0;
    double ms = 0.0, slowest = 0.0;
    std::string slowest_car;
    std::vector<const openrts::editor::StockItem*> drawn;
    // The folders' stamps are kept as the window keeps them while the files stand as published.
    ConsistPictures::Folders folders;
    for (std::size_t i = 0; i < stock.size(); i += step) {
        const auto& item = stock[i];
        ++asked;
        const auto made = ConsistPictures::make(vfs, folder, item.folder, item.name, item.engine, {}, &folders);
        if (made.pixels.empty()) {
            ++no_model;
            std::cout << "  no picture: " << item.folder << "/" << item.name << ": " << made.error << '\n';
            continue;
        }
        check(made.pixels.size() == std::size_t{ConsistPictures::width} * ConsistPictures::height * 4, "a picture's size: " + item.name);
        check(!made.from_file, "the first picture of a car is drawn, not read: " + item.name);
        ++made_now;
        ms += made.ms;
        if (made.ms > slowest) {
            slowest = made.ms;
            slowest_car = item.folder + "/" + item.name;
        }
        // The car fills a good part of it: over a twelfth of its pixels are not clear.
        std::size_t solid = 0;
        for (std::size_t p = 3; p < made.pixels.size(); p += 4) solid += made.pixels[p] > 128 ? 1 : 0;
        if (solid * 12 > made.pixels.size() / 4) ++covered;
        else std::cout << "  thin picture: " << item.folder << "/" << item.name << ": " << solid << " solid pixels\n";
        drawn.push_back(&item);
    }
    check(made_now * 10 >= asked * 8, "pictures are made for most of the cars asked for");
    check(covered * 10 >= made_now * 9, "the cars fill their pictures");
    // The second time: from the files.
    std::vector<std::string> names;
    const auto begun = std::chrono::steady_clock::now();
    for (const auto* item : drawn) {
        const auto again = ConsistPictures::make(vfs, folder, item->folder, item->name, item->engine, {}, &folders);
        if (again.from_file && again.pixels.size() == std::size_t{ConsistPictures::width} * ConsistPictures::height * 4) ++from_files;
        names.push_back(again.identity);
    }
    const double again_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count();
    check(from_files == drawn.size(), "the second time every picture comes from its file");
    // Published anew with nothing changed (the look round every few
    // minutes): the files of each picture are looked at again, its
    // folders' anew, and the picture stays.
    ConsistPictures::Folders anew;
    std::size_t stayed = 0;
    double slowest_look = 0.0;
    std::string slowest_looked;
    const auto look_begun = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < drawn.size(); ++i) {
        const auto one_begun = std::chrono::steady_clock::now();
        if (ConsistPictures::make(vfs, folder, drawn[i]->folder, drawn[i]->name, drawn[i]->engine, names[i], &anew).same) ++stayed;
        if (const double one = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - one_begun).count(); one > slowest_look) {
            slowest_look = one;
            slowest_looked = drawn[i]->folder + "/" + drawn[i]->name;
        }
    }
    const double look_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - look_begun).count();
    check(stayed == drawn.size(), "published anew with nothing changed: every picture stays");
    std::uintmax_t bytes = 0;
    std::size_t files = 0;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        bytes += it->file_size(error);
        ++files;
    }
    check(files == drawn.size(), "a file a picture, none left half-written");
    std::cout << "consist pictures: " << stock.size() << " cars, asked " << asked << ", drawn " << made_now << " (" << (made_now ? ms / static_cast<double>(made_now) : 0.0)
              << " ms each, the slowest " << slowest << " ms: " << slowest_car << "), no picture " << no_model << ", filling the picture " << covered << "; again from files "
              << from_files << " in " << again_ms << " ms; looked at again " << stayed << " in " << look_ms << " ms (" << anew.stamps.size() << " folders; the slowest "
              << slowest_look << " ms: " << slowest_looked << "); " << files << " files, " << bytes << " bytes\n";
    // Left for a look (the build tree's scratch); the next run starts clean.
}

} // namespace

int main(const int argc, char** argv) {
    const auto scratch = argc > 2 ? std::filesystem::path(argv[2]) : std::filesystem::temp_directory_path() / "openrts_consist_pictures_test";
    folder_checks(scratch);
    missing_car_check(scratch);
    identity_checks(scratch);
    points_checks(scratch);
    if (argc > 1) content_checks(std::filesystem::path(argv[1]), scratch);
    if (failures == 0) std::cout << "consist_pictures_test: ok\n";
    return failures == 0 ? 0 : 1;
}
