// The consist editor's document (docs/consist-editor.md, stages 1 and 2): a
// .con kept whole. Unchanged it is written back byte for byte; a car added,
// removed, moved, copied or turned changes only that car's text, a setting
// only its own block, and what the editor does not understand stays. With an installation's folder as
// the first argument: every .con under its TRAINS read there, written to
// a scratch folder (the second argument, else the temporary folder) and
// read again.

#include <openrts/core/core.hpp>
#include <openrts/formats/consist_document.hpp>
#include <openrts/formats/rolling_stock.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

namespace formats = openrts::formats;
using formats::ConsistDocument;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

[[nodiscard]] std::string utf16(const std::string& ascii) {
    std::string out = "\xFF\xFE";
    for (const char c : ascii) {
        out.push_back(c);
        out.push_back('\0');
    }
    return out;
}

// The cars as the game reads the same bytes.
[[nodiscard]] std::vector<formats::ConsistCar> game_cars(const std::string& bytes) {
    std::vector<formats::ConsistCar> cars;
    for (const auto& entry : formats::parse_consist(bytes).entries)
        cars.push_back({.engine = entry.engine, .name = entry.name, .folder = entry.folder, .flipped = entry.flipped, .uid = entry.uid});
    return cars;
}

[[nodiscard]] std::vector<formats::ConsistCar> named(const ConsistDocument& document) {
    std::vector<formats::ConsistCar> cars;
    for (const auto& car : document.cars())
        if (!car.name.empty()) cars.push_back(car);
    return cars;
}

// The text outside the cars' blocks, blanks dropped, NextWagonUID's number
// left out (a new car raises it).
[[nodiscard]] std::string rest_of(const ConsistDocument& document) {
    const auto& text = document.text();
    std::string rest;
    std::size_t at = 0;
    for (std::size_t i = 0; i < document.cars().size(); ++i) {
        const auto car = document.car_text(i);
        const auto begin = static_cast<std::size_t>(car.data() - text.data());
        rest.append(text, at, begin - at);
        at = begin + car.size();
    }
    rest.append(text, at, std::string::npos);
    std::string out;
    for (const char c : rest)
        if (static_cast<unsigned char>(c) > 0x20) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    if (const auto next = out.find("nextwagonuid("); next != std::string::npos) {
        const auto from = next + 13;
        auto to = from;
        while (to < out.size() && out[to] != ')') ++to;
        out.erase(from, to - from);
    }
    return out;
}

[[nodiscard]] std::vector<std::string> sorted_cars(const ConsistDocument& document) {
    std::vector<std::string> cars;
    for (std::size_t i = 0; i < document.cars().size(); ++i) cars.emplace_back(document.car_text(i));
    std::sort(cars.begin(), cars.end());
    return cars;
}

const char* const sample =
    "SIMISA@@@@@@@@@@JINX0D0t______\r\n\r\nTrain (\r\n\tTrainCfg ( \"Test (one)\"\r\n\t\tName ( \"A test\" )\r\n\t\tSerial ( 7 )\r\n"
    "\t\tMaxVelocity ( 33.3 1 )\r\n\t\tNextWagonUID ( 3 )\r\n\t\tDurability ( 1 )\r\n\t\tSomeTool ( 1 2 ( 3 ) )\r\n"
    "\t\tEngine (\r\n\t\t\tUiD ( 0 )\r\n\t\t\tEngineData ( vl10-1 VL10 )\r\n\t\t\tCold ( )\r\n\t\t)\r\n"
    "\t\tComment ( Wagon ( WagonData ( ghost Ghosts ) UiD ( 9 ) ) )\r\n"
    "\t\tWagon (\r\n\t\t\tFlip ( )\r\n\t\t\tWagonData ( \"11-217 a\" Krytye )\r\n\t\t\tUiD ( 1 )\r\n\t\t\tUnknown ( 5 )\r\n\t\t)\r\n"
    "\t\tWagon (\r\n\t\t\tWagonData ( plat Platformy )\r\n\t\t\tUiD ( 2 )\r\n\t\t\tFreightAnim ( FreightAnimShape ( load.s 0 ) )\r\n\t\t)\r\n"
    "\t\tTail ( kept )\r\n\t)\r\n)\r\n";

void unit_checks() {
    const auto bytes = utf16(sample);
    auto document = ConsistDocument::parse(bytes);
    check(document.ok(), "the sample is read: " + document.error());
    check(document.bytes() == bytes, "unchanged, the bytes are the file's");
    check(document.name() == "Test (one)", "the name: " + document.name());
    check(document.cars().size() == 3, "three cars (the commented one is none)");
    check(named(document) == game_cars(bytes), "the cars are the game's");
    if (document.cars().size() != 3) return;
    check(document.cars()[0].engine && document.cars()[0].name == "vl10-1" && document.cars()[0].folder == "vl10", "the engine");
    check(document.cars()[1].flipped && document.cars()[1].name == "11-217 a" && document.cars()[1].uid == 1, "the turned wagon");
    const auto rest = rest_of(document);

    // Turned there and back: the same text.
    auto turned = document;
    turned.set_flipped(2, true);
    check(turned.cars()[2].flipped, "the third car turned");
    check(named(turned) == game_cars(turned.bytes()), "turned: the game reads the same");
    check(turned.car_text(2).find("FreightAnim") != std::string_view::npos, "turned: its load kept");
    turned.set_flipped(2, false);
    check(turned == document, "turned back: the text as it was");
    turned.set_flipped(1, false);
    check(!turned.cars()[1].flipped && turned.car_text(1).find("Unknown ( 5 )") != std::string_view::npos, "the second car turned back, its unknown block kept");
    turned.set_flipped(1, true);
    check(turned.cars()[1].flipped && named(turned) == game_cars(turned.bytes()), "and turned again");

    // Moved there and back.
    auto moved = document;
    moved.move(0, 2);
    check(moved.cars()[2].engine && moved.cars()[0].name == "11-217 a" && moved.cars()[1].name == "plat", "the engine moved to the tail");
    check(rest_of(moved) == rest, "moved: the rest untouched");
    check(sorted_cars(moved) == sorted_cars(document), "moved: every car's block as it was");
    check(moved.text().find("Comment ( Wagon ( WagonData ( ghost Ghosts ) UiD ( 9 ) ) )") != std::string::npos, "moved: the comment kept");
    check(named(moved) == game_cars(moved.bytes()), "moved: the game reads the same");
    moved.move(2, 0);
    check(moved == document, "moved back: the text as it was");

    // Added and removed.
    auto added = document;
    const auto at = added.insert(1, false, "новый вагон", "Папка", true);
    check(at == 1 && added.cars().size() == 4, "a car added before the second");
    check(added.cars()[1].name == "новый вагон" && added.cars()[1].folder == "Папка" && added.cars()[1].flipped && added.cars()[1].uid == 3,
          "the new car: its name, folder, turn and UiD");
    check(added.text().find("NextWagonUID ( 4 )") != std::string::npos, "NextWagonUID raised");
    check(rest_of(added) == rest, "added: the rest untouched");
    check(named(added) == game_cars(added.bytes()), "added: the game reads the same");
    added.insert(99, true, "chs2", "CHS2");
    check(added.cars().size() == 5 && added.cars()[4].engine && added.cars()[4].uid == 4, "an engine added at the end");
    check(added.text().find("Tail ( kept )") > added.text().find("chs2"), "the new last car stands before what follows the cars");
    added.remove(4);
    added.remove(1);
    check(named(added) == named(document) && rest_of(added) == rest, "removed again: the cars and the rest as they were");

    // Copied.
    auto copied = document;
    check(copied.duplicate(2) == 3 && copied.cars().size() == 4, "the third car copied");
    check(copied.cars()[3].name == "plat" && copied.cars()[3].uid == 3 && copied.car_text(3).find("FreightAnim") != std::string_view::npos,
          "the copy: its file, a UiD of its own, its load");
    check(copied.cars()[2].uid == 2, "the copied car keeps its UiD");

    // Removed down to nothing, then filled again.
    auto emptied = document;
    emptied.remove(0);
    emptied.remove(0);
    emptied.remove(0);
    check(emptied.ok() && emptied.cars().empty() && rest_of(emptied) == rest, "emptied");
    check(emptied.text().find("Tail ( kept )") != std::string::npos && emptied.text().find("SomeTool ( 1 2 ( 3 ) )") != std::string::npos, "emptied: the rest kept");
    emptied.insert(0, true, "vl80", "VL80");
    check(emptied.cars().size() == 1 && game_cars(emptied.bytes()).size() == 1, "a car into the emptied consist");

    // The name.
    auto renamed = document;
    renamed.set_name("Другое имя");
    check(renamed.name() == "Другое имя" && named(renamed) == named(document), "renamed");

    // A new one.
    auto fresh = ConsistDocument::make("Новый состав");
    check(fresh.ok() && fresh.cars().empty() && fresh.name() == "Новый состав", "a new consist: " + fresh.error());
    fresh.insert(0, true, "vl10-1", "VL10");
    fresh.insert(1, false, "plat", "Platformy");
    fresh.insert(1, false, "krytyj", "Krytye", true);
    const auto read = formats::parse_consist(fresh.bytes());
    check(read.ok() && read.name == "Новый состав" && read.entries.size() == 3 && read.entries[1].name == "krytyj" && read.entries[1].flipped &&
              read.entries[0].engine && read.entries[2].uid == 1,
          "the new consist as the game reads it");
    check(ConsistDocument::parse(fresh.bytes()) == fresh, "the new consist read again is itself");

    // On one line, 8-bit.
    const std::string line = "Train ( TrainCfg ( one Engine ( UiD ( 0 ) EngineData ( a A ) ) Wagon ( UiD ( 1 ) WagonData ( b B ) ) ) )";
    auto inline_document = ConsistDocument::parse(line);
    check(inline_document.ok() && inline_document.bytes() == line && inline_document.cars().size() == 2, "an 8-bit file on one line");
    inline_document.insert(1, false, "c", "C");
    inline_document.set_flipped(0, true);
    check(inline_document.text() ==
              "Train ( TrainCfg ( one Engine ( Flip ( ) UiD ( 0 ) EngineData ( a A ) ) Wagon ( WagonData ( c C ) UiD ( 2 ) ) Wagon ( UiD ( 1 ) WagonData ( b B ) ) ) )",
          "edited on its line: " + inline_document.text());
    check(inline_document.bytes() == inline_document.text(), "it stays 8-bit");
    inline_document.insert(0, false, "вагон", "B");
    check(inline_document.bytes().starts_with("\xFF\xFE") && named(inline_document) == game_cars(inline_document.bytes()), "UTF-16LE once a name needs it");

    // Not a consist.
    auto wrong = ConsistDocument::parse("Wagon ( Name ( x ) )");
    check(!wrong.ok(), "no TrainCfg: refused");
    wrong.insert(0, false, "a", "b");
    check(wrong.bytes() == "Wagon ( Name ( x ) )", "a refused document is not edited");
}

// A car as the game reads it from the document's bytes.
[[nodiscard]] formats::ConsistEntry game_entry(const ConsistDocument& document, const std::size_t index) {
    const auto read = formats::parse_consist(document.bytes());
    return index < read.entries.size() ? read.entries[index] : formats::ConsistEntry{};
}

[[nodiscard]] bool same_freight(const formats::ConsistFreight& a, const formats::ConsistFreight& b) {
    return a.shape == b.shape && a.shape_location == b.shape_location && a.position == b.position && a.placed == b.placed && a.mass == b.mass &&
           a.volume == b.volume && a.cargo_type == b.cargo_type && a.cargo_object == b.cargo_object && a.service_object == b.service_object &&
           a.area == b.area && a.cargo_id == b.cargo_id && a.remove == b.remove;
}

[[nodiscard]] bool same_entry(const formats::ConsistEntry& a, const formats::ConsistEntry& b) {
    return a.engine == b.engine && a.uid == b.uid && a.name == b.name && a.folder == b.folder && a.flipped == b.flipped && a.cold == b.cold &&
           a.handbrake == b.handbrake && a.place_drag == b.place_drag && a.shoes == b.shoes &&
           std::equal(a.freight.begin(), a.freight.end(), b.freight.begin(), b.freight.end(), same_freight);
}

// Every setting of a car changed, read by the game, and put back: "" when
// the text is the one it was, else what went wrong.
[[nodiscard]] std::string settings_there_and_back(const ConsistDocument& document, const std::size_t car) {
    using formats::BrakeShoe;
    const auto was = document.settings(car);
    auto edited = document;
    const auto expect = [&](const formats::ConsistEntry& wanted, const char* what, const bool game = true) -> std::string {
        if (!same_entry(edited.settings(car), wanted)) return std::string(what) + ": not what was set";
        if (game && !same_entry(game_entry(edited, car), wanted)) return std::string(what) + ": the game reads something else";
        // Nothing changed outside the car's block.
        const auto begin = static_cast<std::size_t>(document.car_text(car).data() - document.text().data());
        const auto after = document.text().size() - begin - document.car_text(car).size();
        const auto& text = edited.text();
        if (text.compare(0, begin, document.text(), 0, begin) != 0 || text.size() < begin + after ||
            text.compare(text.size() - after, after, document.text(), document.text().size() - after, after) != 0)
            return std::string(what) + ": the text outside the car changed";
        return {};
    };
    auto wanted = was;
    // Each alone, then all of them together.
    wanted.handbrake = was.handbrake && *was.handbrake == 35.5f ? 70.0f : 35.5f;
    edited.set_handbrake(car, wanted.handbrake);
    if (auto error = expect(wanted, "HandbrakePercent", false); !error.empty()) return error;
    wanted.place_drag = static_cast<std::uint8_t>(was.place_drag % 3 + 1); // another, never none: a block taken out comes back at another place
    edited.set_place_drag(car, wanted.place_drag);
    if (auto error = expect(wanted, "PlaceDrag", false); !error.empty()) return error;
    wanted.shoes = {BrakeShoe::cast_iron, BrakeShoe::composite};
    edited.set_shoes(car, wanted.shoes);
    if (auto error = expect(wanted, "ORTSBrakeShoes", false); !error.empty()) return error;
    wanted.shoes = {BrakeShoe::unknown, BrakeShoe::disc};
    edited.set_shoes(car, wanted.shoes);
    if (auto error = expect(wanted, "ORTSBrakeShoes, the rear's alone"); !error.empty()) return error;
    wanted.shoes = {BrakeShoe::wood, BrakeShoe::wood};
    edited.set_shoes(car, wanted.shoes);
    if (auto error = expect(wanted, "ORTSBrakeShoes, both alike", false); !error.empty()) return error;
    if (was.engine) {
        wanted.cold = !was.cold;
        edited.set_cold(car, wanted.cold);
        if (auto error = expect(wanted, "Cold"); !error.empty()) return error;
    }
    const formats::ConsistFreight coal{.mass = 45500.0f, .volume = 40.25f, .cargo_type = "coal", .area = 1};
    const formats::ConsistFreight crate{.shape = "a crate.s", .shape_location = 3, .position = {0.0f, 1.25f, -0.005f}, .placed = true, .mass = 700.0f};
    const auto first = was.freight.size();
    edited.add_freight(car, coal);
    edited.add_freight(car, crate);
    wanted.freight.push_back(coal);
    wanted.freight.push_back(crate);
    if (auto error = expect(wanted, "FreightAnim added"); !error.empty()) return error;
    auto& changed = wanted.freight[first + 1];
    changed = {.shape = "other.s", .shape_location = 0, .position = {1.0f, 2.0f, 3.5f}, .placed = true, .volume = 3.0f, .cargo_object = "box_1", .cargo_id = -1};
    edited.set_freight(car, first + 1, changed);
    if (auto error = expect(wanted, "FreightAnim changed"); !error.empty()) return error;
    if (first > 0) {
        // One the file has: its mass and place, then as it was.
        const auto old = wanted.freight[0];
        wanted.freight[0].mass = 1234.0f;
        wanted.freight[0].position = {0.5f, 0.5f, 0.5f};
        wanted.freight[0].placed = true;
        edited.set_freight(car, 0, wanted.freight[0]);
        if (auto error = expect(wanted, "the file's own FreightAnim changed", false); !error.empty()) return error;
        wanted.freight[0] = old;
        edited.set_freight(car, 0, old);
        if (auto error = expect(wanted, "the file's own FreightAnim put back"); !error.empty()) return error;
    }
    // Back.
    edited.remove_freight(car, first);
    edited.remove_freight(car, first);
    edited.set_cold(car, was.cold);
    edited.set_shoes(car, was.shoes);
    edited.set_place_drag(car, was.place_drag);
    edited.set_handbrake(car, was.handbrake);
    if (!same_entry(edited.settings(car), was)) return "put back: other settings than there were";
    if (!(edited == document)) return "put back: not the text it was";
    return {};
}

// A Name whose quote is not closed (some files of the installation): the
// game's block of it goes on to the text's end, the name does not.
void open_quote_checks() {
    const std::string text = "Train (\r\n\tTrainCfg ( \"x\"\r\n\t\tName ( \"x (old) 2 )\r\n\t\tMaxVelocity ( 30.00000 1.00000 )\r\n"
                             "\t\tEngine (\r\n\t\t\tUiD ( 0 )\r\n\t\t\tEngineData ( a b )\r\n\t\t)\r\n\t)\r\n)\r\n";
    const auto document = ConsistDocument::parse(utf16(text));
    check(document.title() == "x (old) 2" && document.cars().size() == 1, "an open quote: " + document.title());
    auto edited = document;
    edited.set_title("new");
    check(edited.title() == "new" && edited.cars() == document.cars() && edited.max_velocity() == 30.0f, "its name changed, the cars and the rest there");
    check(edited.text().find("Name ( \"new\" )\r\n\t\tMaxVelocity") != std::string::npos, "the quote closed");
    edited = document;
    edited.set_title("");
    check(edited.title().empty() && edited.cars() == document.cars() && edited.text().find("Name (") == std::string::npos, "its name taken out alone");
    // The consist's own name so: one line with the block after it.
    auto named_open = ConsistDocument::parse(utf16("Train ( TrainCfg ( \"y\r\n\t\tEngine ( UiD ( 0 ) EngineData ( a b ) )\r\n\t)\r\n)"));
    named_open.set_name("z");
    check(named_open.name() == "z" && named_open.cars().size() == 1 && named_open.text().find("EngineData ( a b )") != std::string::npos,
          "the consist's name with an open quote: " + named_open.name());
}

void settings_checks() {
    using formats::BrakeShoe;
    const auto document = ConsistDocument::parse(utf16(sample));
    const auto rest = rest_of(document);
    // The consist's own.
    check(document.title() == "A test" && document.max_velocity() == 33.3f && document.durability() == 1.0f, "the consist's values read: " + document.title());
    auto own = document;
    own.set_title("Другое");
    own.set_max_velocity(25.0f);
    own.set_durability(0.5f);
    check(own.title() == "Другое" && own.max_velocity() == 25.0f && own.durability() == 0.5f && own.name() == document.name(), "the consist's values set");
    check(own.text().find("MaxVelocity ( 25.00000 1 )") != std::string::npos, "MaxVelocity's second value kept");
    const auto read = formats::parse_consist(own.bytes());
    check(read.max_velocity == 25.0f && read.durability == 0.5f && read.entries.size() == 3, "the game reads them");
    own.set_title("");
    own.set_max_velocity(std::nullopt);
    own.set_durability(std::nullopt);
    check(own.title().empty() && !own.max_velocity() && !own.durability() && own.text().find("Name (") == std::string::npos, "taken out");
    check(own.cars() == document.cars() && own.text().find("Serial ( 7 )") != std::string::npos, "and nothing else");
    own.set_max_velocity(10.0f);
    own.set_title("Again");
    check(own.max_velocity() == 10.0f && own.title() == "Again" && own.cars() == document.cars(), "written anew where there was none");
    auto unnamed = ConsistDocument::parse("Train ( TrainCfg ( one Engine ( Name ( x ) UiD ( 0 ) EngineData ( a A ) ) ) )");
    check(unnamed.title().empty(), "a car's Name is not the consist's");
    unnamed.set_title("t");
    check(unnamed.text() == "Train ( TrainCfg ( one Name ( \"t\" ) Engine ( Name ( x ) UiD ( 0 ) EngineData ( a A ) ) ) )", "a name beside it: " + unnamed.text());

    // Every setting of every car, there and back.
    for (std::size_t i = 0; i < document.cars().size(); ++i) {
        const auto error = settings_there_and_back(document, i);
        check(error.empty(), "car " + std::to_string(i + 1) + ": " + error);
    }
    const auto line = ConsistDocument::parse("Train ( TrainCfg ( one Engine ( UiD ( 0 ) EngineData ( a A ) ) Wagon ( UiD ( 1 ) WagonData ( b B ) ) ) )");
    for (std::size_t i = 0; i < 2; ++i) check(settings_there_and_back(line, i).empty(), "on one line, car " + std::to_string(i + 1) + ": " + settings_there_and_back(line, i));

    // How they are written.
    auto set = document;
    set.set_handbrake(1, 100.0f);
    set.set_place_drag(1, 3);
    set.set_shoes(1, {BrakeShoe::composite, BrakeShoe::unknown});
    set.add_freight(1, {.mass = 45000.0f, .cargo_type = "COAL"});
    check(set.car_text(1) == "Wagon (\r\n\t\t\tFlip ( )\r\n\t\t\tWagonData ( \"11-217 a\" Krytye )\r\n\t\t\tUiD ( 1 )\r\n\t\t\tUnknown ( 5 )\r\n"
                             "\t\t\tHandbrakePercent ( 100 )\r\n\t\t\tPlaceDrag ( 3 )\r\n\t\t\tORTSBrakeShoes ( composite )\r\n"
                             "\t\t\tFreightAnim (\r\n\t\t\t\tFreightAnimCargoType ( COAL )\r\n\t\t\t\tFreightAnimMass ( 45t )\r\n\t\t\t)\r\n\t\t)",
          "the settings as they are written: " + std::string(set.car_text(1)));
    check(rest_of(set) == rest, "the rest untouched");
    set.set_cold(1, true);
    check(!set.settings(1).cold && set.car_text(1).find("Cold") == std::string_view::npos, "Cold only of an engine");
    set.set_cold(0, false);
    check(!set.settings(0).cold && set.car_text(0).find("Cold") == std::string_view::npos, "the engine warmed");
    // A block of the file's: only the value changed, its layout kept.
    set.set_freight(2, 0, {.shape = "load.s", .mass = 1500.0f});
    check(set.car_text(2).find("FreightAnim ( FreightAnimShape ( load.s 0 ) FreightAnimMass ( 1.5t ) )") != std::string_view::npos,
          "a mass given to the file's load: " + std::string(set.car_text(2)));
    // A value written twice: the game reads the first, taken out both go.
    auto twice = ConsistDocument::parse("Train ( TrainCfg ( one Wagon ( PlaceDrag ( 1 ) WagonData ( b B ) PlaceDrag ( 2 ) UiD ( 1 ) ) ) )");
    twice.set_place_drag(0, 0);
    check(twice.settings(0).place_drag == 0 && twice.car_text(0) == "Wagon ( WagonData ( b B ) UiD ( 1 ) )", "both taken out: " + std::string(twice.car_text(0)));
    // A commented one is none.
    auto commented = ConsistDocument::parse("Train ( TrainCfg ( one Wagon ( Comment ( PlaceDrag ( 1 ) ) WagonData ( b B ) UiD ( 1 ) ) ) )");
    check(commented.settings(0).place_drag == 0, "a commented setting is none");
    commented.set_place_drag(0, 2);
    check(commented.settings(0).place_drag == 2 && commented.text().find("Comment ( PlaceDrag ( 1 ) )") != std::string::npos, "and stays as it is");

    // Several cars: taken out, in another order, copied into another consist.
    auto cut = document;
    const std::vector<std::size_t> two{0, 1};
    cut.remove(two);
    check(cut.cars().size() == 1 && cut.cars()[0].name == "plat" && rest_of(cut) == rest, "two cars removed at once");
    auto order = document;
    const std::vector<std::size_t> turned_round{2, 1, 0};
    order.reorder(turned_round);
    check(order.cars()[0].name == "plat" && order.cars()[2].engine && rest_of(order) == rest && sorted_cars(order) == sorted_cars(document), "the cars the other way round");
    order.reorder(turned_round);
    check(order == document, "and back: the text as it was");
    const std::vector<std::size_t> not_all{0, 0, 1};
    order.reorder(not_all);
    check(order == document, "an order that is none changes nothing");
    const std::vector<std::size_t> last_two{1, 2};
    const auto blocks = document.blocks(last_two);
    check(blocks.size() == 2 && blocks[0].find("Unknown ( 5 )") != std::string::npos, "two cars' blocks");
    auto pasted = document;
    check(pasted.insert_blocks(0, blocks) == 0 && pasted.cars().size() == 5 && pasted.cars()[0].name == "11-217 a" && pasted.cars()[1].name == "plat" &&
              pasted.cars()[0].uid == 3 && pasted.cars()[1].uid == 4 && pasted.settings(1).freight.size() == 1,
          "pasted before the engine with UiDs of their own");
    check(pasted.text().find("NextWagonUID ( 5 )") != std::string::npos && rest_of(pasted) == rest && named(pasted) == game_cars(pasted.bytes()), "pasted: the rest untouched");
    auto into = ConsistDocument::make("new");
    into.insert_blocks(9, blocks);
    check(into.cars().size() == 2 && into.cars()[0].uid == 0 && into.cars()[1].uid == 1 && named(into) == game_cars(into.bytes()), "pasted into an empty consist");
    // An 8-bit file's Cyrillic into a UTF-16 one.
    const auto old = ConsistDocument::parse("Train ( TrainCfg ( one Wagon ( WagonData ( \"\xE2\xE0\xE3\xEE\xED\" B ) UiD ( 1 ) ) ) )");
    const std::vector<std::size_t> only{0};
    into.insert_blocks(1, old.blocks(only));
    check(into.cars().size() == 3 && into.cars()[1].name == "вагон", "an 8-bit file's car pasted: " + (into.cars().size() > 1 ? into.cars()[1].name : std::string()));
    auto older = old;
    older.insert(1, false, "новый", "B");
    check(older.cars().size() == 2 && older.cars()[0].name == "вагон" && older.cars()[1].name == "новый" && named(older) == game_cars(older.bytes()),
          "a Cyrillic name into an 8-bit file with Cyrillic of its own");
}

[[nodiscard]] std::string read_file(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), {});
}

void content_checks(const std::filesystem::path& root, const std::filesystem::path& scratch) {
    std::error_code error;
    std::filesystem::remove_all(scratch, error);
    std::filesystem::create_directories(scratch, error);
    std::size_t files = 0, refused = 0, same = 0, cars_same = 0, edits_back = 0, text_back = 0, edited_read = 0, written = 0, cars = 0, unnamed = 0;
    std::size_t set_cars = 0, set_back = 0, own_set = 0, own_text = 0, with_settings = 0;
    std::vector<std::string> bad;
    const auto note = [&](const std::filesystem::path& file, const char* what) {
        if (bad.size() < 20) bad.push_back(std::string(what) + ": " + openrts::core::path_text(file));
    };
    for (auto it = std::filesystem::recursive_directory_iterator(root / "TRAINS", std::filesystem::directory_options::skip_permission_denied, error);
         !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
        if (!it->is_regular_file(error)) continue;
        auto extension = it->path().extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (extension != ".con") continue;
        ++files;
        const auto bytes = read_file(it->path());
        const auto document = ConsistDocument::parse(bytes);
        if (!document.ok()) {
            // What the game refuses too is none of the editor's.
            ++refused;
            if (formats::parse_consist(bytes).ok()) note(it->path(), "refused, but the game reads it");
            continue;
        }
        cars += document.cars().size();
        for (const auto& car : document.cars()) unnamed += car.name.empty() ? 1 : 0;
        // 0. The settings read are the game's; every setting of one car (and
        // of each that has some in the file) changed and put back: the text
        // as it was.
        const auto game = formats::parse_consist(bytes);
        for (std::size_t i = 0; i < document.cars().size() && game.entries.size() == document.cars().size(); ++i) {
            const auto& own = document.settings(i);
            if (!same_entry(own, game.entries[i])) note(it->path(), "other settings than the game reads");
            const bool some = own.cold || own.handbrake || own.place_drag != 0 || !own.freight.empty() || own.shoes[1] != formats::BrakeShoe::unknown;
            with_settings += some ? 1 : 0;
            if (!some && i != document.cars().size() / 2) continue;
            ++set_cars;
            if (const auto error = settings_there_and_back(document, i); error.empty()) ++set_back;
            else note(it->path(), error.c_str());
        }
        // The consist's own values, there and back.
        {
            auto own = document;
            own.set_max_velocity(document.max_velocity().value_or(0.0f) + 5.0f);
            own.set_durability(0.25f);
            own.set_title(document.title() + " (2)");
            const auto now = formats::parse_consist(own.bytes());
            const bool set = now.max_velocity == document.max_velocity().value_or(0.0f) + 5.0f && now.durability == 0.25f &&
                             own.title() == document.title() + " (2)" && own.cars() == document.cars() && own.name() == document.name();
            own.set_title(document.title());
            own.set_max_velocity(document.max_velocity());
            own.set_durability(document.durability());
            const bool back = own.max_velocity() == document.max_velocity() && own.durability() == document.durability() && own.title() == document.title() &&
                              own.cars() == document.cars();
            if (set && back) ++own_set;
            else note(it->path(), "the consist's own values set and put back");
            if (own == document) ++own_text;
        }
        // 1. Unchanged: byte for byte, also through a file.
        const auto out = scratch / (std::to_string(files) + ".con");
        {
            std::ofstream output(out, std::ios::binary);
            const auto again = document.bytes();
            output.write(again.data(), static_cast<std::streamsize>(again.size()));
        }
        ++written;
        if (read_file(out) == bytes) ++same;
        else note(it->path(), "not byte for byte");
        // 2. The cars are the game's.
        if (named(document) == game_cars(bytes)) ++cars_same;
        else note(it->path(), "other cars than the game reads");
        if (document.cars().empty()) continue;
        // 3. Edits and their way back: the text as it was.
        const auto rest = rest_of(document);
        const auto count = document.cars().size();
        auto edited = document;
        edited.move(0, count - 1);
        edited.set_flipped(count / 2, !edited.cars()[count / 2].flipped);
        bool fine = rest_of(edited) == rest && named(edited) == game_cars(edited.bytes());
        edited.set_flipped(count / 2, !edited.cars()[count / 2].flipped);
        edited.move(count - 1, 0);
        // (A turned car's Flip goes back as its block's first word: the
        // same consist, the very text only where it stood first.)
        fine = fine && edited.cars() == document.cars() && rest_of(edited) == rest;
        if (fine) ++edits_back;
        else note(it->path(), "an edit and its way back changed the consist");
        if (edited == document) ++text_back;
        // 4. A car added in the middle, one copied, the first removed, the
        // rest turned round; written, read from the file: the game reads
        // exactly that, nothing outside the cars changed, every old car's
        // block there.
        auto changed = document;
        changed.insert(count / 2, false, "editor test car", "Editor Test", true);
        changed.duplicate(0);
        std::vector<formats::ConsistCar> expected = changed.cars();
        const auto old_blocks = sorted_cars(document);
        changed.move(0, changed.cars().size() - 1);
        std::rotate(expected.begin(), expected.begin() + 1, expected.end());
        {
            std::ofstream output(out, std::ios::binary);
            const auto again = changed.bytes();
            output.write(again.data(), static_cast<std::streamsize>(again.size()));
        }
        const auto reread = ConsistDocument::parse(read_file(out));
        std::vector<formats::ConsistCar> expected_named;
        for (const auto& car : expected)
            if (!car.name.empty()) expected_named.push_back(car);
        const auto new_blocks = sorted_cars(reread);
        const bool blocks_kept = std::includes(new_blocks.begin(), new_blocks.end(), old_blocks.begin(), old_blocks.end());
        if (reread == changed && reread.cars() == expected && game_cars(reread.bytes()) == expected_named && rest_of(reread) == rest && blocks_kept) ++edited_read;
        else note(it->path(), "edited, written and read: not what was made");
    }
    std::cout << "consists under " << openrts::core::path_text(root / "TRAINS") << ": " << files << " files, " << cars << " cars (" << unnamed
              << " blocks naming no file)\n"
              << "  refused (no TrainCfg): " << refused << "\n"
              << "  written unchanged to the scratch folder, byte for byte the same: " << same << " of " << written << "\n"
              << "  the cars are the ones the game reads: " << cars_same << " of " << written << "\n"
              << "  moved and turned, then back: the consist as it was: " << edits_back << " (the very text: " << text_back << ")\n"
              << "  a car added, one copied, one moved; written, read again: as made, the rest untouched: " << edited_read << "\n"
              << "  a car's every setting set, read by the game, put back: the very text " << set_back << " of " << set_cars << " (cars with settings of the files' own: "
              << with_settings << ")\n"
              << "  MaxVelocity, Durability and Name set and put back: " << own_set << " (the very text: " << own_text << ")\n";
    for (const auto& line : bad) std::cerr << "FAIL: " << line << '\n';
    failures += static_cast<int>(bad.size());
    check(files > 0, "no .con under the installation's TRAINS");
    std::filesystem::remove_all(scratch, error);
}

} // namespace

int main(const int argc, char** argv) {
    unit_checks();
    settings_checks();
    open_quote_checks();
    if (argc > 1) {
        const std::filesystem::path root(argv[1]);
        const auto scratch = argc > 2 ? std::filesystem::path(argv[2])
                                      : std::filesystem::temp_directory_path() / "openrts_consist_document_test";
        content_checks(root, scratch);
    }
    if (failures == 0) std::cout << "consist_document_test: ok\n";
    return failures == 0 ? 0 : 1;
}
