// The consist editor's model (docs/consist-editor.md, stages 1 and 2): a
// consist opened from the game's files, its cars added, moved, turned,
// copied and removed as steps of the editor's undo, walked back and forth;
// several cars at once, copied from one consist to another; the settings
// and the loads; the totals and the problems in plain words; saving (never
// inside the installation) and opening again with nothing lost.

#include <openrts/core/core.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/consist.hpp>
#include <openrts/editor/undo.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace {

namespace editor = openrts::editor;
namespace formats = openrts::formats;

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

[[nodiscard]] std::string read(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), {});
}

[[nodiscard]] std::string wagon(const char* type, const char* shape, const double length, const double tonnes, const char* coupling, const int wheels = 4) {
    return std::string("Wagon ( car Type ( ") + type + " ) " + (shape[0] ? std::string("WagonShape ( ") + shape + " ) " : std::string()) + "Size ( 3 4 " +
           std::to_string(length) + " ) Mass ( " + std::to_string(tonnes) + "t ) NumWheels ( " + std::to_string(wheels) + " ) TripleValveRatio ( 2.5 ) Coupling ( Type ( " + coupling + " ) ) )";
}

[[nodiscard]] std::string names(const editor::ConsistModel& model) {
    std::string out;
    for (const auto& car : model.cars()) out += (out.empty() ? "" : " ") + car.name + (car.flipped ? "'" : "");
    return out;
}

[[nodiscard]] bool has(const std::vector<editor::ConsistIssue>& issues, const editor::ConsistIssueKind kind, const std::size_t car = editor::ConsistIssue::whole) {
    for (const auto& issue : issues)
        if (issue.kind == kind && issue.car == car) return true;
    return false;
}

[[nodiscard]] std::string places(const std::vector<std::size_t>& cars) {
    std::string out;
    for (const auto i : cars) out += (out.empty() ? "" : " ") + std::to_string(i);
    return out;
}

// Several cars at once: how a click chooses, the group's edits, each one
// step that brings the choice back too, copying into another consist.
void groups(const openrts::core::Vfs& vfs) {
    using editor::ConsistChoose;
    editor::UndoStack undo;
    editor::ConsistModel model;
    model.set_undo(&undo);
    model.set_vfs(&vfs);
    const std::string five = "Train ( TrainCfg ( \"five\" Engine ( UiD ( 0 ) EngineData ( vl Loco ) )\n Wagon ( UiD ( 1 ) WagonData ( a Wag ) Kept ( 1 ) )\n"
                             " Wagon ( UiD ( 2 ) WagonData ( b Wag ) ) # tail\n Wagon ( UiD ( 3 ) Flip ( ) WagonData ( c Wag ) )\n Wagon ( UiD ( 4 ) WagonData ( d Wag ) ) ) )";
    check(model.open_bytes(five, "memory").empty() && names(model) == "vl a b c' d", "five cars: " + names(model));
    check(places(model.selection()) == "0" && model.chosen() == 0, "the first one chosen");
    const auto choose = [&](const std::size_t i, const ConsistChoose how, const std::string& wanted, const std::size_t active) {
        model.choose(i, how);
        check(places(model.selection()) == wanted && model.chosen() == active, "chosen " + wanted + ": " + places(model.selection()) + ", active " + std::to_string(model.chosen()));
    };
    choose(1, ConsistChoose::replace, "1", 1);
    choose(3, ConsistChoose::range, "1 2 3", 3);
    choose(0, ConsistChoose::range, "0 1", 0); // from the same end
    choose(4, ConsistChoose::toggle, "0 1 4", 4);
    choose(4, ConsistChoose::toggle, "0 1", 1);
    choose(1, ConsistChoose::toggle, "0", 0);
    choose(0, ConsistChoose::toggle, "0", 0); // one stays
    choose(99, ConsistChoose::replace, "4", 4);
    model.choose_all();
    check(places(model.selection()) == "0 1 2 3 4" && model.chosen() == 4, "all of them");

    struct Was {
        std::string names, chosen, text;
    };
    const auto now = [&] { return Was{names(model), places(model.selection()) + "/" + std::to_string(model.chosen()), model.document().text()}; };
    std::vector<Was> before, after;
    // An edit: what it makes of the names and of the choice.
    const auto did = [&](const std::vector<std::size_t>& cars, const std::size_t active, const std::function<std::string()>& edit, const std::string& wanted,
                         const std::string& chosen, const char* what) {
        const auto steps = undo.size();
        model.choose_cars(cars, active);
        before.push_back(now());
        const auto error = edit();
        after.push_back(now());
        check(error.empty() && after.back().names == wanted && after.back().chosen == chosen,
              std::string(what) + ": " + error + after.back().names + ", chosen " + after.back().chosen);
        check(undo.size() == steps + 1, std::string(what) + ": one step");
    };
    did({1, 3}, 3, [&] { return model.shift_chosen(false); }, "a vl c' b d", "0 2/2", "a group a place towards the head");
    did({0, 2}, 2, [&] { return model.shift_chosen(false); }, "a c' vl b d", "0 1/1", "the first of it there already");
    did({0, 1}, 1, [&] { return model.shift_chosen(true); }, "vl a c' b d", "1 2/2", "towards the tail together");
    did({0, 1}, 0, [&] { return model.move_chosen(3); }, "c' b vl a d", "2 3/2", "a group moved behind a car");
    did({2, 4}, 4, [&] { return model.move_chosen(0); }, "vl d c' b a", "0 1/1", "a group moved before a car");
    did({1, 2, 4}, 1, [&] { return model.turn_chosen_round(); }, "vl a' c b d'", "1 2 4/4", "a group turned round as one");
    did({1, 4}, 1, [&] { return model.flip_chosen(); }, "vl a c b d", "1 4/1", "each of a group turned");
    did({1, 3}, 1, [&] { return model.duplicate_chosen(); }, "vl a c b a b d", "4 5/4", "a group once more behind itself");
    check(model.document().car_text(4).find("Kept ( 1 )") != std::string_view::npos, "with what the editor does not know in it");
    did({3, 4, 6}, 4, [&] { return model.remove_chosen(); }, "vl a c b", "3/3", "a group removed");
    did({1, 2}, 2, [&] { return model.cut_chosen(); }, "vl b", "1/1", "a group cut");
    check(model.copied() == 2, "two copied");
    did({1}, 1, [&] { return model.paste(0); }, "a c vl b", "0 1/0", "and put before the first");
    std::vector<std::uint32_t> uids;
    for (const auto& car : model.cars()) uids.push_back(car.uid);
    std::sort(uids.begin(), uids.end());
    check(std::adjacent_find(uids.begin(), uids.end()) == uids.end(), "every car a UiD of its own");
    did({3}, 3, [&] { return model.insert_bytes(4, five, "five"); }, "a c vl b vl a b c' d", "4 5 6 7 8/4", "another consist inserted");
    check(!model.insert_bytes(0, "no consist", "x").empty() && !model.insert_bytes(0, "Train ( TrainCfg ( \"empty\" ) )", "x").empty() && !model.move_chosen(99).empty(),
          "nothing to insert, nowhere to move: refused");
    check(model.document().text().find("# tail") != std::string::npos, "the comment between the cars stayed");
    for (std::size_t i = before.size(); i-- > 0;) {
        check(undo.undo(), "undo of a group");
        const auto is = now();
        check(is.names == before[i].names && is.chosen == before[i].chosen && is.text == before[i].text, "after undo " + std::to_string(i) + ": " + is.names + ", " + is.chosen);
    }
    check(model.document().bytes() == five && !model.unsaved(), "all undone: byte for byte");
    for (std::size_t i = 0; i < after.size(); ++i) {
        check(undo.redo(), "redo of a group");
        const auto is = now();
        check(is.names == after[i].names && is.chosen == after[i].chosen && is.text == after[i].text, "after redo " + std::to_string(i) + ": " + is.names + ", " + is.chosen);
    }
    // Into another consist: 8-bit text into UTF-16.
    model.choose_cars({3, 7}, 3);
    check(model.copy_chosen().empty() && model.make_new("other").empty() && model.copied() == 2 && model.paste(0).empty() && names(model) == "b c'", "pasted into another consist: " + names(model));
    check(model.document().bytes().substr(0, 2) == "\xff\xfe" && formats::parse_consist(model.document().bytes()).entries.size() == 2, "which the game reads");
}

// The consist's values, the cars' settings, their loads.
void settings(const openrts::core::Vfs& vfs) {
    using formats::BrakeShoe;
    editor::UndoStack undo;
    editor::ConsistModel model;
    model.set_undo(&undo);
    model.set_vfs(&vfs);
    const std::string text = "Train (\r\n\tTrainCfg ( \"set\"\r\n\t\tName ( \"set\" )\r\n\t\tMaxVelocity ( 36.11111 1.00000 )\r\n"
                             "\t\tEngine (\r\n\t\t\tUiD ( 0 )\r\n\t\t\tEngineData ( vl Loco )\r\n\t\t)\r\n"
                             "\t\tWagon (\r\n\t\t\tWagonData ( gon_e Wag )\r\n\t\t\tUiD ( 1 )\r\n\t\t)\r\n"
                             "\t\tWagon (\r\n\t\t\tWagonData ( box Wag )\r\n\t\t\tUiD ( 2 )\r\n\t\t\tMystery ( 42 )\r\n\t\t)\r\n"
                             "\t\tWagon ( UiD ( 3 ) )\r\n\t)\r\n)\r\n";
    check(model.open_bytes(text, "memory").empty() && model.cars().size() == 4, "a consist with a car that names no file");
    std::size_t steps = 0;
    const auto done = [&](const std::string& error, const char* what) {
        check(error.empty() && undo.size() == ++steps, std::string(what) + ": one step: " + error);
    };
    const std::vector<std::size_t> all{0, 1, 2, 3}, wagons{1, 2}, one{1};
    const auto of = [&](const std::size_t i) -> const formats::ConsistEntry& { return model.document().settings(i); };
    done(model.set_max_velocity(25.0f), "the speed limit");
    check(model.document().max_velocity() == 25.0f, "25 m/s");
    done(model.set_durability(0.5f), "the durability");
    done(model.rename("renamed"), "the name");
    check(model.document().title() == "renamed", "the shown name with it, they were alike");
    done(model.set_title("shown"), "the shown name alone");
    check(model.rename("again").empty() && model.document().title() == "shown", "a shown name of its own stays");
    ++steps;
    done(model.change(all, {.cold = true}), "cold");
    check(of(0).cold && model.document().car_text(1).find("Cold") == std::string_view::npos && model.document().car_text(2).find("Cold") == std::string_view::npos,
          "the locomotive alone");
    done(model.change(all, {.handbrake = 150.0f}), "the handbrakes");
    check(of(0).handbrake == 100.0f && of(1).handbrake == 100.0f && of(2).handbrake == 100.0f, "no more than 100 %");
    done(model.change(wagons, {.handbrake = std::optional<float>{}}), "two of them taken out");
    check(of(0).handbrake == 100.0f && !of(1).handbrake && !of(2).handbrake, "the locomotive's stays");
    done(model.change(wagons, {.chocks = std::uint8_t{3}}), "the chocks");
    check(of(1).place_drag == 3 && of(0).place_drag == 0, "under the wagons");
    done(model.change(one, {.shoe_front = BrakeShoe::composite}), "the shoes");
    check(of(1).shoes[0] == BrakeShoe::composite && of(1).shoes[1] == BrakeShoe::composite, "the rear ones follow the front ones");
    done(model.change(one, {.shoe_rear = BrakeShoe::cast_iron}), "the rear shoes");
    done(model.change(one, {.shoe_front = BrakeShoe::disc}), "the front shoes");
    check(of(1).shoes[0] == BrakeShoe::disc && of(1).shoes[1] == BrakeShoe::cast_iron, "the rear ones of their own stay");
    check(!model.change(std::vector<std::size_t>{3}, {.chocks = std::uint8_t{1}}).empty() && undo.size() == steps, "a car that names no file has no settings");
    check(!model.change(std::vector<std::size_t>{9}, {.chocks = std::uint8_t{1}}).empty() && !model.change({}, {.chocks = std::uint8_t{1}}).empty(), "no such car");
    check(model.change(one, {.chocks = std::uint8_t{3}}).empty() && undo.size() == steps, "nothing changed: no step");

    // Loads. The gondola: 0.5 of 3 x 4 x 14 m by volume, 500 kg/m³ of it: 84 t.
    const auto empty_mass = model.totals().mass;
    check(std::abs(editor::load_limit(model.cargo(), model.cars()[1], model.infos()[1]) - 84000.0) < 1.0, "the gondola's limit");
    {
        // A tank whose description gives no limit: its loaded pair's load
        // (docs/cargo.md, "A car's weight limit").
        editor::ConsistCargo cargo;
        cargo.cars.wagons.push_back({.name = "Tanker", .filenames = {"tank-1e.wag"}, .loading = formats::cargo_liquid, .capacity = 0.618f});
        const formats::ConsistCar tank{.name = "tank-1e", .folder = "Tank"};
        editor::ConsistCarInfo info{.file_there = true, .length = 12.02f, .mass = 24000.0f, .width = 3.26f, .height = 4.64f};
        const auto& water = *cargo.kinds.find(std::string_view("water"));
        check(editor::load_limit(cargo, tank, info) == 0.0 && editor::full_load(cargo, tank, info, water).mass > 112000.0f, "no pair: full by its volume");
        info.pair_load = 68000.0f;
        const auto full = editor::full_load(cargo, tank, info, water);
        check(std::abs(editor::load_limit(cargo, tank, info) - 68000.0) < 1.0 && std::abs(full.mass - 68000.0f) < 200.0f && std::abs(full.volume - 68.0f) < 0.2f,
              "its pair's load: " + std::to_string(full.mass) + " kg, " + std::to_string(full.volume) + " m3");
    }
    const auto suitable = editor::kinds_for(model.cargo(), editor::car_loading(model.cargo(), model.cars()[1]));
    check(!suitable.empty() && std::any_of(suitable.begin(), suitable.end(), [](const auto* kind) { return kind->id == "coal"; }), "coal goes into it");
    check(editor::kinds_for(model.cargo(), nullptr).empty(), "nothing into a car with no loading");
    done(model.add_full_load(wagons, "COAL"), "full of coal");
    check(of(1).freight.size() == 1 && of(1).freight[0].cargo_type == "coal" && std::abs(of(1).freight[0].mass - 84000.0f) < 200.0f
              && std::abs(of(1).freight[0].volume - 56.0f) < 0.2f,
          "up to its limit: " + (of(1).freight.empty() ? std::string("none") : std::to_string(of(1).freight[0].mass) + " kg, " + std::to_string(of(1).freight[0].volume) + " m3"));
    check(of(2).freight.size() == 1 && of(2).freight[0].mass == 1000.0f, "the box, no loader's car: a tonne");
    check(std::abs(model.totals().load - (static_cast<double>(of(1).freight[0].mass) + 1000.0)) < 1.0 && std::abs(model.totals().mass - empty_mass - model.totals().load) < 1.0,
          "the totals weigh the loads");
    check(has(model.issues(), editor::ConsistIssueKind::load_refused, 2) && !has(model.issues(), editor::ConsistIssueKind::load_refused, 1), "the box's coal is no loader's");
    done(model.change_load(wagons, 0, [](std::size_t, formats::ConsistFreight& load) { load.mass = 20000.0f; }), "both loads changed");
    check(of(1).freight[0].mass == 20000.0f && of(2).freight[0].mass == 20000.0f && of(1).freight[0].volume > 50.0f && of(2).freight[0].volume == 0.0f, "the rest of each as it was");
    done(model.add_load(one, {.shape = "box.s"}), "a model of the car's folder");
    check(!has(model.issues(), editor::ConsistIssueKind::load_model, 1), "it is there");
    done(model.change_load(one, 1, [](std::size_t, formats::ConsistFreight& load) { load.shape = "nowhere.s"; }), "another model");
    check(has(model.issues(), editor::ConsistIssueKind::load_model, 1), "that is not there");
    done(model.set_loads(wagons, of(1).freight), "the same loads on both");
    check(of(2).freight.size() == 2 && of(2).freight[1].shape == "nowhere.s" && of(2).freight[0].volume == of(1).freight[0].volume, "the box has the gondola's");
    done(model.remove_load(wagons, 0), "the first load of each off");
    check(of(1).freight.size() == 1 && of(2).freight.size() == 1 && of(2).freight[0].cargo_type.empty(), "the second ones stay");
    done(model.add_load(one, {.remove = true}), "the car's own load off");
    check(!has(model.issues(), editor::ConsistIssueKind::load_refused, 1), "nothing wrong with that");
    done(model.set_loads(wagons, {}), "all the loads off");
    check(of(1).freight.empty() && of(2).freight.empty() && model.totals().load == 0.0, "none left");
    check(!model.add_full_load(wagons, "moon dust").empty(), "no such kind");
    for (const auto& issue : model.issues()) check(editor::consist_issue_text(issue).find('%') == std::string::npos, "a problem in words: " + editor::consist_issue_text(issue));
    check(model.document().text().find("Mystery ( 42 )") != std::string::npos, "the unknown block stayed");
    const auto last = model.document().text();
    std::vector<std::string> texts;
    while (undo.can_undo()) {
        texts.push_back(model.document().text());
        check(undo.undo(), "undo a setting");
    }
    check(texts.size() == steps && model.document().bytes() == text && !model.unsaved(), "all the settings undone: byte for byte");
    for (std::size_t i = texts.size(); i-- > 0;) check(undo.redo() && model.document().text() == texts[i], "redo of setting " + std::to_string(i));
    check(model.document().text() == last, "all of them back");

    check(editor::list_car_shapes(vfs, "Wag") == std::vector<std::string>({"box.s", "gon.s", "old.s"}), "a folder's models");
    check(editor::stock_item_of("TRAINS/TRAINSET/Loco/vl.eng") == editor::StockItem{.folder = "Loco", .name = "vl", .engine = true}
              && editor::stock_item_of("trains/trainset/Wag/box.WAG") && !editor::stock_item_of("TRAINS/TRAINSET/Wag/box.s")
              && !editor::stock_item_of("TRAINS/TRAINSET/Wag/deeper/box.wag") && !editor::stock_item_of("TRAINS/CONSISTS/x.con"),
          "a car by its path");
}

} // namespace

int main() {
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::english);
    const auto root = std::filesystem::temp_directory_path() / "openrts_consist_editor_test";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    const auto game = root / "game";
    const auto own = root / "own";
    const auto set = game / "TRAINS" / "TRAINSET";
    write(set / "Loco" / "vl.eng", wagon("Engine", "vl.s", 32.0, 180.0, "Automatic", 8) + " Engine ( vl Type ( Electric ) )");
    write(set / "Loco" / "vl.s", "shape");
    write(set / "Wag" / "box.wag", wagon("Freight", "box.s", 14.0, 22.0, "Automatic"));
    write(set / "Wag" / "box.s", "shape");
    write(set / "Wag" / "old.wag", wagon("Freight", "old.s", 10.0, 12.5, "Chain"));
    write(set / "Wag" / "old.s", "shape");
    write(set / "Wag" / "ghost.wag", wagon("Carriage", "nowhere.s", 25.0, 55.0, "Automatic"));
    write(set / "Wag" / "bare.wag", wagon("Freight", "", 12.0, 20.0, "Automatic"));
    write(set / "Wag" / "broken.wag", "Wagon ( broken Size ( 0 0 0 ) TripleValveRatio ( 2.5 ) )");
    const std::string consist = "Train (\r\n\tTrainCfg ( \"Test\"\r\n\t\tSerial ( 3 )\r\n\t\tNextWagonUID ( 2 )\r\n\t\tOtherTool ( kept ( as it is ) )\r\n"
                                "\t\tEngine (\r\n\t\t\tUiD ( 0 )\r\n\t\t\tEngineData ( vl Loco )\r\n\t\t)\r\n"
                                "\t\tWagon (\r\n\t\t\tWagonData ( box Wag )\r\n\t\t\tUiD ( 1 )\r\n\t\t\tMystery ( 42 )\r\n\t\t)\r\n\t)\r\n)\r\n";
    write(game / "TRAINS" / "CONSISTS" / "test.con", consist);

    openrts::core::Vfs vfs;
    vfs.mount_directory(game);
    vfs.build_index();

    // The lists.
    const auto stock = editor::list_stock(vfs);
    check(stock.size() == 6, "six cars listed: " + std::to_string(stock.size()));
    check(!stock.empty() && stock.front().engine && stock.front().folder == "Loco" && stock.front().name == "vl", "the locomotive first (by folder)");
    check(editor::find_stock(stock, "wag bo", true, true, 100).size() == 1, "a search by words of the folder and the name");
    check(editor::find_stock(stock, "", false, true, 100).size() == 5 && editor::find_stock(stock, "", true, false, 100).size() == 1, "locomotives or wagons only");
    check(editor::find_stock(stock, "", true, true, 2).size() == 2, "the limit");
    const auto consists = editor::list_consists(vfs);
    check(consists.size() == 1 && consists.front() == "TRAINS/CONSISTS/test.con", "the consist listed");

    // What a car's files say.
    const auto loco = editor::car_info(vfs, "Loco", "vl", true);
    check(loco.read() && loco.has_engine && std::abs(loco.length - 32.0f) < 1e-3f && std::abs(loco.mass - 180000.0f) < 1.0f && loco.axles == 4 && loco.shape_there,
          "the locomotive's length, mass, axles, model: " + loco.error + " " + std::to_string(loco.length) + " " + std::to_string(loco.mass) + " " +
              std::to_string(loco.axles) + " " + loco.shape + (loco.shape_there ? " there" : " missing") + (loco.has_engine ? " engine" : ""));
    check(!editor::car_info(vfs, "Wag", "missing", false).file_there, "a file that is not there");
    check(!editor::car_info(vfs, "Wag", "broken", false).read(), "a file that cannot be read");

    editor::UndoStack undo;
    editor::ConsistModel model;
    model.set_undo(&undo);
    model.set_vfs(&vfs);
    model.set_installation(game);
    check(!model.open() && !model.add(0, stock.front()).empty(), "nothing open: an edit refused");
    check(!model.open_game("nothing").empty(), "a consist that is not there: refused");
    check(model.open_game("test").empty() && model.open() && names(model) == "vl box", "opened by its name: " + names(model));
    check(!model.unsaved() && model.file().empty() && model.from() == "TRAINS/CONSISTS/test.con" && !model.own_file(), "from the game's files: no file of its own");
    for (const auto& issue : model.issues()) std::cerr << "  " << editor::consist_issue_text(issue) << '\n';
    check(model.issues().empty(), "no problems in it");
    auto totals = model.totals();
    check(totals.cars == 2 && totals.engines == 1 && std::abs(totals.length - 46.0) < 1e-3 && std::abs(totals.mass - 202000.0) < 1.0 && totals.axles == 8 && totals.unread == 0,
          "the totals: 2 cars, 46 m, 202 t, 8 axles");

    // Edits, each a step.
    const editor::StockItem box{.folder = "Wag", .name = "box"}, old{.folder = "Wag", .name = "old"}, ghost{.folder = "Wag", .name = "ghost"},
        bare{.folder = "Wag", .name = "bare"}, broken{.folder = "Wag", .name = "broken"}, missing{.folder = "Wag", .name = "missing"};
    std::vector<std::string> history{names(model)};
    const auto did = [&](const std::string& error, const char* what) {
        check(error.empty(), std::string(what) + ": " + error);
        history.push_back(names(model));
    };
    did(model.add(2, old), "add at the end");
    check(names(model) == "vl box old" && model.chosen() == 2, "added at the end, chosen: " + names(model));
    check(undo.undo_name() == "Add a car", "the step's name: " + undo.undo_name());
    did(model.add(1, ghost, true), "add in the middle, turned");
    check(names(model) == "vl ghost' box old", "added in the middle: " + names(model));
    did(model.move(0, 3), "move");
    check(names(model) == "ghost' box old vl" && model.chosen() == 3, "the locomotive moved to the tail: " + names(model));
    did(model.flip(1), "flip");
    check(names(model) == "ghost' box' old vl", "the second car turned: " + names(model));
    did(model.duplicate(1), "copy");
    check(names(model) == "ghost' box' box' old vl", "the second car copied: " + names(model));
    check(model.document().car_text(2).find("Mystery ( 42 )") != std::string_view::npos, "the copy has the car's unknown block");
    did(model.remove(0), "remove");
    check(names(model) == "box' box' old vl", "the first car removed: " + names(model));
    did(model.rename("Другой"), "rename");
    check(model.document().name() == "Другой", "renamed");
    check(model.unsaved(), "changed: unsaved");
    check(model.move(0, 9) != "" && model.remove(9) != "" && model.flip(9) != "" && history.back() == names(model), "edits out of range refused, nothing changed");
    check(undo.size() == 7, "seven steps: " + std::to_string(undo.size()));

    // The whole history back and forth.
    const auto final_text = model.document().text();
    for (std::size_t i = history.size() - 1; i > 0; --i) {
        check(undo.undo(), "undo " + std::to_string(i));
        check(names(model) == history[i - 1], "after undo " + std::to_string(i) + ": " + names(model));
    }
    check(!undo.can_undo() && !model.unsaved(), "all undone: as opened, nothing unsaved");
    check(model.document().bytes() == consist, "all undone: the file byte for byte");
    for (std::size_t i = 1; i < history.size(); ++i) {
        check(undo.redo(), "redo " + std::to_string(i));
        check(names(model) == history[i], "after redo " + std::to_string(i) + ": " + names(model));
    }
    check(model.document().text() == final_text && !undo.can_redo(), "all redone: the text as it was");
    check(model.document().text().find("OtherTool ( kept ( as it is ) )") != std::string::npos && model.document().text().find("Serial ( 3 )") != std::string::npos,
          "the unknown blocks stayed through it all");

    // The problems.
    (void)model.add(99, ghost);
    (void)model.add(99, bare);
    (void)model.add(99, broken);
    (void)model.add(99, missing);
    // box' box' old vl ghost bare broken missing
    const auto& issues = model.issues();
    check(has(issues, editor::ConsistIssueKind::model_missing, 4), "a model that is not there");
    check(has(issues, editor::ConsistIssueKind::no_model, 5), "no model named");
    check(has(issues, editor::ConsistIssueKind::unreadable, 6), "a file that cannot be read");
    check(has(issues, editor::ConsistIssueKind::no_file, 7), "a file that is not there");
    check(has(issues, editor::ConsistIssueKind::couplers, 1) && has(issues, editor::ConsistIssueKind::couplers, 2), "different couplers at the chain-coupled car's two joints");
    check(!has(issues, editor::ConsistIssueKind::couplers, 0) && !has(issues, editor::ConsistIssueKind::no_engine), "no other warnings");
    for (const auto& issue : issues) {
        const auto text = editor::consist_issue_text(issue);
        check(!text.empty() && text.find("%") == std::string::npos, "a problem in words: " + text);
    }
    check(model.totals().unread == 2 && model.totals().cars == 8, "two cars not counted in the totals");
    check(editor::consist_issue_text({.kind = editor::ConsistIssueKind::no_file, .car = 7, .name = "Wag/missing", .detail = "TRAINS/TRAINSET/Wag/missing.wag"}) ==
              "Car 8 (Wag/missing): its file is not there: TRAINS/TRAINSET/Wag/missing.wag",
          "the text names the car from 1");
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::russian);
    check(editor::consist_issue_text({.kind = editor::ConsistIssueKind::no_file, .car = 7, .name = "Wag/missing", .detail = "x.wag"}) ==
              "Вагон 8 (Wag/missing): его файла нет: x.wag" &&
              editor::consist_issue_text({.kind = editor::ConsistIssueKind::empty}) == "Состав пуст: добавьте вагон",
          "the problems in Russian");
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::english);

    // Saving: never inside the installation; the rest kept; opened again.
    check(!model.save(game / "TRAINS" / "CONSISTS" / "mine.con").empty() && !std::filesystem::exists(game / "TRAINS" / "CONSISTS" / "mine.con"),
          "saving inside the installation refused");
    check(!model.save(game / "MODS_OPENRTS" / "x" / "mine.con").empty(), "and anywhere under it");
    check(read(game / "TRAINS" / "CONSISTS" / "test.con") == consist, "the game's consist untouched");
    const auto file = own / "Consists" / "mine.con";
    check(model.save(file).empty() && !model.unsaved() && model.own_file() && model.file() == file, "saved to a folder of one's own");
    const auto saved_bytes = read(file);
    check(saved_bytes == model.document().bytes() && !saved_bytes.empty(), "the file is the document");
    const auto read_back = formats::parse_consist(saved_bytes);
    check(read_back.ok() && read_back.entries.size() == 8 && read_back.entries[0].name == "box" && read_back.entries[0].flipped && read_back.entries[3].engine,
          "the game reads the saved consist");
    const auto steps = undo.size();
    editor::ConsistModel again;
    again.set_vfs(&vfs);
    check(again.open_file(file).empty() && again.document() == model.document() && again.own_file(), "opened again: the same document");
    check(again.add(0, box).empty() && again.unsaved(), "edited with no undo stack");

    // Another consist opened: the old one's steps do nothing.
    check(model.make_new("Новый").empty() && model.cars().empty() && model.unsaved() && model.document().name() == "Новый", "a new consist");
    check(has(model.issues(), editor::ConsistIssueKind::empty), "an empty consist says so");
    check(undo.size() == steps && undo.undo() && model.cars().empty(), "the consist before's step undone changes nothing here");
    (void)model.add(0, box);
    check(has(model.issues(), editor::ConsistIssueKind::no_engine) && model.issues().size() == 1, "no locomotive: a warning");
    check(undo.undo() && model.cars().empty() && undo.redo() && model.cars().size() == 1, "the new consist's own step undone and redone");

    // No game's files: nothing read, no false problems.
    editor::ConsistModel bare_model;
    check(bare_model.open_bytes(consist, "memory").empty() && bare_model.issues().empty() && bare_model.totals().unread == 2, "with no game's files nothing is checked");

    check(editor::path_inside(game / "a" / "b.con", game) && editor::path_inside(game, game) && !editor::path_inside(own / "b.con", game) &&
              !editor::path_inside(root / "game2" / "b.con", game) && !editor::path_inside(own, {}),
          "inside a folder or not");

    // More cars for the groups and the loads.
    for (const char* name : {"a", "b", "c", "d"}) write(set / "Wag" / (std::string(name) + ".wag"), wagon("Freight", "box.s", 14.0, 22.0, "Automatic"));
    write(set / "Wag" / "gon_e.wag", wagon("Freight", "gon.s", 14.0, 22.0, "Automatic"));
    write(set / "Wag" / "gon.s", "shape");
    write(set / "DEFAULT" / "RTSCargo.dat", "WagonTypes ( WagonType ( Name ( \"Gondola\" ) WagonName ( Pattern ( \"gon*e.wag\" ) ) LoadingType ( PILE ) "
                                            "Capacity ( 0.5 ) MaximumWeight ( 500.0 ) ) )");
    openrts::core::Vfs more;
    more.mount_directory(game);
    more.build_index();
    groups(more);
    settings(more);

    std::filesystem::remove_all(root, error);
    if (failures == 0) std::cout << "consist_editor_test: ok\n";
    return failures == 0 ? 0 : 1;
}
