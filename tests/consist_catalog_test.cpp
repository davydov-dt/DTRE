// The consist editor's catalogue of cars (docs/consist-editor.md, "The
// catalogue"; editor/consist_catalog.hpp), with no window: every car's
// section from what its file says, the search by the file's name, the
// folder and the name for people, the cache file (a second start reads no
// file that did not change, a changed one is read again), a few thousand
// cars found at once, and the cars taken lately: kept in a file, shown in
// an order that stays while their list is open. The files are written
// whole, under a name beside of the process's own.

#include <openrts/core/core.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/consist.hpp>
#include <openrts/editor/consist_catalog.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace editor = openrts::editor;
using editor::StockSection;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

void write(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

[[nodiscard]] std::string wagon(const char* name, const char* type, const double length) {
    return std::string("Wagon ( car Type ( ") + type + " ) Name ( \"" + name + "\" ) WagonShape ( car.s ) Size ( 3 4 " + std::to_string(length) +
           " ) Mass ( 20t ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) Coupling ( Type ( Automatic ) ) )";
}

[[nodiscard]] std::string engine(const char* name, const char* type, const double length) {
    return wagon(name, "Engine", length) + " Engine ( loco Type ( " + type + " ) Name ( \"" + name + "\" ) )";
}

} // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() / "openrts_consist_catalog_test";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    const auto set = root / "TRAINS" / "TRAINSET";
    write(set / "Loco" / "vl80.eng", engine("ВЛ80с-606", "Electric", 32.8));
    write(set / "Loco" / "te10.eng", engine("2ТЭ10М", "Diesel", 34.0));
    write(set / "Steam" / "er.eng", engine("Эр 774", "Steam", 13.0));
    write(set / "Steam" / "er_tender.wag", wagon("Тендер", "Tender", 10.0));
    write(set / "Wag" / "box.wag", wagon("Крытый", "Freight", 14.7));
    write(set / "Wag" / "coach.wag", wagon("Купейный", "Carriage", 25.5));
    write(set / "Wag" / "odd.wag", wagon("Нечто", "Thing", 9.0));
    write(set / "Wag" / "bad.wag", "this is no wagon");
    // An ANSI file: its name's bytes are cp1251 ("Вагон №5").
    write(set / "Old" / "ansi.wag", wagon("\xC2\xE0\xE3\xEE\xED \xB9" "5", "Freight", 12.0));

    auto vfs = std::make_shared<openrts::core::Vfs>();
    vfs->mount_directory(root);
    vfs->build_index();
    const auto stock = editor::list_stock(*vfs);
    check(stock.size() == 9, "nine cars listed: " + std::to_string(stock.size()));

    // One car's card.
    {
        const auto card = editor::stock_card(*vfs, {.folder = "Loco", .name = "vl80", .engine = true});
        check(card.read && card.known && card.section == StockSection::electric && card.title == "ВЛ80с-606" && std::abs(card.length - 32.8f) < 0.01f &&
                  std::abs(card.mass - 20000.0f) < 1.0f,
              "an electric locomotive's card: its section, name, length, mass");
        const auto missing = editor::stock_card(*vfs, {.folder = "Loco", .name = "nowhere", .engine = true});
        check(missing.known && !missing.read && missing.section == StockSection::other, "a car with no file: known, not read");
        const auto ansi = editor::stock_card(*vfs, {.folder = "Old", .name = "ansi", .engine = false});
        check(ansi.read && ansi.title == "Вагон №5", "an ANSI file's name read as cp1251: " + ansi.title);
    }
    check(std::string(editor::stock_section_name(StockSection::passenger)) == "passenger" && editor::stock_section_of("steam") == StockSection::steam &&
              !editor::stock_section_of("nothing"),
          "the sections' names both ways");

    const auto cache = root / "user" / "consist_catalogue.txt";
    editor::StockCatalog catalog;
    catalog.set(vfs, stock, cache);
    check(catalog.cards().size() == 9, "a card for each car at once, before its file is read");
    catalog.wait();
    check(!catalog.reading() && catalog.known() == 9 && catalog.from_cache() == 0, "all read, none from a cache");
    const auto section_of = [&](const char* folder, const char* name, const bool is_engine) {
        const auto index = catalog.index_of({.folder = folder, .name = name, .engine = is_engine});
        return index ? catalog.cards()[*index].section : StockSection::other;
    };
    check(section_of("Loco", "vl80", true) == StockSection::electric, "Engine Type Electric: electric");
    check(section_of("Loco", "te10", true) == StockSection::diesel, "Engine Type Diesel: diesel");
    check(section_of("Steam", "er", true) == StockSection::steam, "Engine Type Steam: steam");
    check(section_of("Wag", "box", false) == StockSection::freight, "Wagon Type Freight: freight");
    check(section_of("Wag", "coach", false) == StockSection::passenger, "Wagon Type Carriage: passenger");
    check(section_of("Steam", "er_tender", false) == StockSection::other && section_of("Wag", "odd", false) == StockSection::other, "a tender, an unknown type: other");
    {
        const auto index = catalog.index_of({.folder = "wag", .name = "BAD", .engine = false});
        check(index && catalog.cards()[*index].known && !catalog.cards()[*index].read, "a file that is no wagon: known, not read (found whatever the case)");
    }
    const auto counts = catalog.counts();
    check(counts[0] == 1 && counts[1] == 1 && counts[2] == 1 && counts[3] == 1 && counts[4] == 2 && counts[5] == 3, "the sections' counts");

    // The search: the file's name, the folder, the name for people; every word; no case.
    const auto found = [&](const std::string& search, const std::optional<StockSection> section = std::nullopt) {
        return catalog.find({.search = search, .section = section}, 100);
    };
    check(found("").size() == 9, "no words: every car");
    check(found("вагон").size() == 1, "an ANSI name found by its Cyrillic letters");
    check(found("vl80").size() == 1 && found("VL80").size() == 1, "a file's name, whatever the case");
    check(found("wag").size() == 4, "a folder's name: its cars");
    check(found("влс").empty() && found("вл80с").size() == 1 && found("ВЛ80С-606").size() == 1, "the name for people, Cyrillic, whatever the case");
    check(found("steam er").size() == 2 && found("steam tender").size() == 1, "every word must be there");
    check(found("", StockSection::freight).size() == 2 && found("wag", StockSection::other).size() == 2 && found("vl80", StockSection::diesel).empty(),
          "a section narrows the search");
    check(catalog.find({}, 3).size() == 3, "at most the limit");

    // The cache: written after the first reading; a second catalogue takes
    // every car from it; a file changed since is read again.
    check(std::filesystem::exists(cache), "the cache file written");
    {
        editor::StockCatalog again;
        again.set(vfs, stock, cache);
        again.wait();
        check(again.known() == 9 && again.from_cache() == 9, "the second start: every car from the cache: " + std::to_string(again.from_cache()));
        check(again.counts() == counts, "the same sections from the cache");
        const auto index = again.index_of({.folder = "Loco", .name = "vl80", .engine = true});
        check(index && again.cards()[*index].title == "ВЛ80с-606" && std::abs(again.cards()[*index].length - 32.8f) < 0.01f, "a card from the cache: its name and length");
        check(again.find({.search = "вл80с"}, 10).size() == 1, "found by the cached name for people");
    }
    {
        // A longer file, written later: its stamp differs.
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        write(set / "Wag" / "odd.wag", wagon("Нечто пассажирское", "Carriage", 19.0));
        auto fresh = std::make_shared<openrts::core::Vfs>();
        fresh->mount_directory(root);
        fresh->build_index();
        editor::StockCatalog again;
        again.set(fresh, editor::list_stock(*fresh), cache);
        again.wait();
        check(again.from_cache() == 8, "a changed file is read again, the rest from the cache: " + std::to_string(again.from_cache()));
        const auto index = again.index_of({.folder = "Wag", .name = "odd", .engine = false});
        check(index && again.cards()[*index].section == StockSection::passenger && again.cards()[*index].title == "Нечто пассажирское", "the changed car's new section and name");
    }
    {
        // A broken cache is no cache.
        write(cache, "something else\nw\tWag\tbox\t1:1\t1\tsteam\t1\t1\tx\n");
        editor::StockCatalog again;
        again.set(vfs, stock, cache);
        again.wait();
        check(again.from_cache() == 0 && again.known() == 9, "a cache with another header is not taken");
    }
    {
        // Set again (the files published anew): the cards known stay known
        // while their files are looked at; a changed one's is read again.
        editor::StockCatalog kept;
        kept.set(vfs, stock, cache);
        kept.wait();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        write(set / "Wag" / "odd.wag", wagon("Другое грузовое", "Freight", 21.0));
        auto fresh = std::make_shared<openrts::core::Vfs>();
        fresh->mount_directory(root);
        fresh->build_index();
        const auto revision = kept.revision();
        kept.set(fresh, editor::list_stock(*fresh), cache);
        check(!kept.reading() && kept.known() == 9 && kept.revision() != revision, "set again: the cards known stay known");
        kept.wait();
        const auto index = kept.index_of({.folder = "Wag", .name = "odd", .engine = false});
        check(index && kept.cards()[*index].title == "Другое грузовое" && kept.cards()[*index].section == StockSection::freight,
              "set again: the changed car's card is read again");
        check(kept.from_cache() == 8 && kept.known() == 9, "set again: the rest left as they were: " + std::to_string(kept.from_cache()));
    }

    // Many cars: 6000 cards found in a blink (no file read: no VFS).
    {
        std::vector<editor::StockItem> many;
        for (int i = 0; i < 6000; ++i) many.push_back({.folder = "Folder" + std::to_string(i / 20), .name = "car_" + std::to_string(i), .engine = i % 7 == 0});
        editor::StockCatalog big;
        big.set(nullptr, many);
        check(!big.reading() && big.known() == 6000, "no files to read: every card known");
        const auto begun = std::chrono::steady_clock::now();
        std::size_t total = 0;
        for (int k = 0; k < 20; ++k) total += big.find({.search = "folder1 car_2"}, 100000).size();
        const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count() / 20.0;
        check(total > 0, "something found among 6000");
        check(ms < 50.0, "a search of 6000 cards takes " + std::to_string(ms) + " ms");
        std::cout << "search of 6000 cards: " << ms << " ms\n";
        // A car's card in a step, whatever the case of its names: the cars
        // taken lately are looked up each time their list is put together.
        const auto lookups = std::chrono::steady_clock::now();
        std::size_t right = 0;
        for (int k = 0; k < 2000; ++k) {
            const int i = (k * 37) % 6000;
            const auto index = big.index_of({.folder = "FOLDER" + std::to_string(i / 20), .name = "Car_" + std::to_string(i), .engine = i % 7 == 0});
            if (index && *index == static_cast<std::size_t>(i)) ++right;
        }
        const auto lookups_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - lookups).count();
        check(right == 2000, "every car's card found by the car: " + std::to_string(right) + " of 2000");
        check(!big.index_of({.folder = "Folder0", .name = "car_20", .engine = false}) && !big.index_of({.folder = "Folder0", .name = "car_1", .engine = true}),
              "no card for a car of another folder or another kind");
        check(lookups_ms < 100.0, "2000 cards looked up among 6000 take " + std::to_string(lookups_ms) + " ms");
        std::cout << "2000 cards looked up among 6000: " << lookups_ms << " ms\n";
        // Listed again in another order: each car's card where it is now.
        std::reverse(many.begin(), many.end());
        big.set(nullptr, many);
        const auto moved = big.index_of({.folder = "folder0", .name = "CAR_3", .engine = false});
        check(moved && *moved == 5996 && big.cards()[*moved].item.name == "car_3", "listed in another order: the card is found where it is now");
    }

    // The cars taken lately: the latest first, each once, kept in a file.
    {
        const auto file = root / "user" / "consist_recent.txt";
        editor::StockRecent recent;
        recent.load(file);
        check(recent.items().empty(), "nothing taken yet");
        recent.add({.folder = "Wag", .name = "box", .engine = false});
        recent.add({.folder = "Loco", .name = "vl80", .engine = true});
        recent.add({.folder = "WAG", .name = "Box", .engine = false});
        check(recent.items().size() == 2 && recent.items()[0].name == "Box" && recent.items()[1].name == "vl80", "the latest first, a car taken again moved up");
        editor::StockRecent loaded;
        loaded.load(file);
        check(loaded.items().size() == 2 && loaded.items()[0].folder == "WAG" && !loaded.items()[0].engine && loaded.items()[1].engine, "read back from its file");
        for (int i = 0; i < 40; ++i) loaded.add({.folder = "F", .name = "n" + std::to_string(i), .engine = false});
        check(loaded.items().size() == editor::StockRecent::most && loaded.items()[0].name == "n39", "no more than the most kept");
    }

    // The cars taken lately as a list that stays open shows them: a car of
    // the list taken again stays where it is (the card under the mouse is
    // the same car the next time), one it has not got comes before it, one
    // no longer among the latest goes.
    {
        const auto names = [](const std::vector<editor::StockItem>& items) {
            std::string out;
            for (const auto& item : items) out += (out.empty() ? "" : " ") + item.name;
            return out;
        };
        const auto car = [](const char* name) { return editor::StockItem{.folder = "Wag", .name = name, .engine = false}; };
        editor::StockRecent recent;
        for (const char* name : {"a", "b", "c"}) recent.add(car(name));
        check(names(recent.items()) == "c b a", "taken: the latest first");
        auto shown = recent.items(); // the list is opened
        std::string taken;
        for (int i = 0; i < 4; ++i) {
            // The third card, taken four times.
            taken += (taken.empty() ? "" : " ") + shown[2].name;
            recent.add(shown[2]);
            shown = editor::stock_recent_shown(shown, recent.items());
        }
        check(taken == "a a a a" && names(shown) == "c b a", "the third card taken four times is the same car: " + taken + "; shown " + names(shown));
        check(names(recent.items()) == "a c b", "the cars taken lately themselves: the latest first");
        recent.add(car("d"));
        recent.add({.folder = "WAG", .name = "B", .engine = false});
        shown = editor::stock_recent_shown(shown, recent.items());
        check(names(shown) == "d c b a", "a car the list has not got comes before it: " + names(shown));
        check(names(editor::stock_recent_shown(shown, {car("b"), car("e")})) == "e b", "a car no longer among the latest goes");
        check(editor::stock_recent_shown({}, recent.items()).size() == recent.items().size(), "an empty list takes them all");
    }

    // A file written whole: beside it under a name of the process's own,
    // then put in its place; what a writing cut short left there goes
    // after an hour.
    {
        const auto folder = root / "whole";
        const auto file = folder / "kept.txt";
        check(editor::write_whole_file(file, "first") && editor::write_whole_file(file, "the second one"), "a file written, and written over");
        std::string text;
        {
            std::ifstream in(file, std::ios::binary);
            std::getline(in, text);
        }
        std::size_t files = 0;
        for (std::filesystem::directory_iterator it(folder), end; it != end; ++it) ++files;
        check(text == "the second one" && files == 1, "its bytes are the last written, nothing left beside it: " + std::to_string(files) + " file(s)");
        // The name the old writing used is another's now: two that write it at once do not write through each other.
        write(folder / "kept.txt.new", "another editor's, half written");
        check(editor::write_whole_file(file, "third") && std::filesystem::exists(folder / "kept.txt.new"), "a file beside under the plain name is not this process's: left alone");
        write(folder / "kept.txt.0000abcd.new", "left by a start cut short");
        write(folder / "other.txt.0000abcd.new", "another file's");
        std::filesystem::last_write_time(folder / "kept.txt.0000abcd.new", std::filesystem::file_time_type::clock::now() - std::chrono::hours(3));
        std::filesystem::last_write_time(folder / "other.txt.0000abcd.new", std::filesystem::file_time_type::clock::now() - std::chrono::hours(3));
        editor::drop_left_beside(file);
        check(!std::filesystem::exists(folder / "kept.txt.0000abcd.new"), "what a start cut short left hours ago goes");
        check(std::filesystem::exists(folder / "kept.txt.new") && std::filesystem::exists(folder / "other.txt.0000abcd.new") && std::filesystem::exists(file),
              "a file written just now, another file's leftover and the file itself stay");
        // Where a folder stands in the file's way nothing is written and nothing is left.
        std::filesystem::create_directories(folder / "taken.txt");
        check(!editor::write_whole_file(folder / "taken.txt", "x"), "a file that cannot be put in its place: not written");
        files = 0;
        for (std::filesystem::directory_iterator it(folder), end; it != end; ++it) ++files;
        check(files == 4, "and nothing left beside it: " + std::to_string(files) + " entries");
    }

    // A dragged car's path and back.
    {
        const editor::StockItem loco{.folder = "Loco", .name = "vl80", .engine = true};
        check(editor::stock_card_path(loco) == "TRAINS/TRAINSET/Loco/vl80.eng", "a dragged car's path");
        const auto back = editor::stock_item_of(editor::stock_card_path(loco));
        check(back && back->folder == "Loco" && back->name == "vl80" && back->engine, "a path's car");
        const auto car_back = editor::stock_item_of(editor::stock_card_path({.folder = "Cars", .name = "gondola", .engine = false}));
        check(car_back && car_back->folder == "Cars" && car_back->name == "gondola" && !car_back->engine, "a wagon's path and back");
    }

    std::filesystem::remove_all(root, error);
    if (failures == 0) std::cout << "consist_catalog_test: ok\n";
    return failures == 0 ? 0 : 1;
}
