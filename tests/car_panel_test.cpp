// The Inspector's body for cars (docs/car-editor.md) in an ImGui of the
// test's own, with no window and no graphics: the mouse and the keys are
// given to it as events. A number typed is one step for every chosen car's
// file and Escape takes it back unmade; a list, a flag; a changed value
// marked, with the way back; the search; a problem's click; several cars at
// once; with no project everything only read. The game's files stay as they
// were.
//
// `--pictures <folder> <installation> <car> [<car> ...]`: instead of the
// test, PNGs of the panel for these cars ("folder/name.eng") of that
// installation (only read), in Russian, in the editor's look.

#include "car_editor.hpp"
#include "car_panel.hpp"
#include "imgui_picture.hpp"
#include "test_temp.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/undo.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace editor = openrts::editor;
namespace json5 = openrts::core::json5;
namespace look = openrts::ui::look;
namespace fs = std::filesystem;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

void write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

[[nodiscard]] std::map<std::string, std::string> tree(const fs::path& root) {
    std::map<std::string, std::string> out;
    std::error_code error;
    for (const auto& entry : fs::recursive_directory_iterator(root, error)) {
        if (!entry.is_regular_file()) continue;
        std::ifstream input(entry.path(), std::ios::binary);
        out[openrts::core::path_text(entry.path())] = std::string(std::istreambuf_iterator<char>(input), {});
    }
    return out;
}

constexpr openrts::simulation::TrainSettings as_the_game{.brake_model = openrts::simulation::BrakeModel::realistic, .limit_brake_force = true, .freight_auto_mode = true};

struct Ui {
    editor::CarDataModel data;
    editor::CarPanel panel;
    editor::UndoStack undo;
    std::shared_ptr<openrts::core::Vfs> vfs;
    std::vector<editor::StockItem> cars;
    ImVec2 size{360.0f, 1000.0f};
    int asked_project = 0;
    bool logged = false; // the frame's words into `log`
    std::string log;

    void step(const int frames = 1) {
        for (int i = 0; i < frames; ++i) {
            auto& io = ImGui::GetIO();
            io.DisplaySize = size;
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            {
                const look::Scope scope;
                panel.update({.vfs = vfs.get(), .data = &data, .open_project = [this] { ++asked_project; }, .save = [this] { return data.save(); }});
                ImGui::SetNextWindowPos({0.0f, 0.0f});
                ImGui::SetNextWindowSize(size);
                if (logged) ImGui::LogToBuffer();
                if (ImGui::Begin("Inspector", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize)) panel.draw(cars);
                ImGui::End();
                if (logged) log = ImGui::GetCurrentContext()->LogBuffer.c_str(), ImGui::LogFinish();
                panel.end_frame();
            }
            ImGui::Render();
        }
    }
    void move(const ImVec2 at) {
        ImGui::GetIO().AddMousePosEvent(at.x, at.y);
        step();
    }
    void click(const ImVec2 at, const bool twice = false) {
        step(30); // long past the last click
        move(at);
        for (int i = 0; i < (twice ? 2 : 1); ++i) {
            ImGui::GetIO().AddMouseButtonEvent(0, true);
            step();
            ImGui::GetIO().AddMouseButtonEvent(0, false);
            step();
        }
        step();
    }
    void key(const ImGuiKey key, const ImGuiKey mod = ImGuiKey_None) {
        auto& io = ImGui::GetIO();
        if (mod != ImGuiKey_None) io.AddKeyEvent(mod, true);
        io.AddKeyEvent(key, true);
        step(2);
        io.AddKeyEvent(key, false);
        if (mod != ImGuiKey_None) io.AddKeyEvent(mod, false);
        step(2);
    }
    void type(const char* text) {
        ImGui::GetIO().AddInputCharactersUTF8(text);
        step(2);
    }
    [[nodiscard]] double number(const editor::StockItem& car, const char* path) {
        const auto value = data.value(car, path);
        return value ? value->now.number : std::nan("");
    }
};

// Whether the last frame's hovered item is `id`, the mouse gone over the
// window's middle column from top to bottom: the item's place.
[[nodiscard]] std::optional<ImVec2> find(Ui& ui, const ImGuiID id, const float x) {
    for (float y = 4.0f; y < ui.size.y; y += 5.0f) {
        ui.move({x, y});
        if (ImGui::GetCurrentContext()->HoveredId == id) return ImVec2{x, y};
    }
    return std::nullopt;
}

// An item of the panel: in a card, in a row of it (its field's path; null:
// beside the rows).
[[nodiscard]] ImGuiID item(const char* card, const char* path, const char* name) {
    const auto* window = ImGui::FindWindowByName("Inspector");
    ImGuiID seed = ImHashStr(card, 0, window ? window->ID : 0);
    if (path) seed = ImHashStr(path, 0, ImHashStr("##rows", 0, seed));
    return ImHashStr(name, 0, seed);
}

// The car editor itself: a project left while its folder takes no file. The
// changes stay with it, a dialog asks; written once it can be. `picture`:
// the dialog drawn into it, no more.
void project_left(const openrts::core::Vfs& vfs, const fs::path& game, const fs::path& root, const editor::StockItem& car, const fs::path& picture = {}) {
    openrts::project::Project first, second;
    first.root = root / "first", second.root = root / "second";
    fs::create_directories(first.root), fs::create_directories(second.root);
    editor::UndoStack undo;
    editor::CarEditor cars;
    cars.data().set_train_settings(as_the_game);
    const editor::StockItem chosen[] = {car};
    const auto step = [&](const openrts::project::Project* project, const int frames = 1) {
        for (int i = 0; i < frames; ++i) {
            auto& io = ImGui::GetIO();
            io.DisplaySize = {900.0f, 1000.0f};
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            {
                const look::Scope scope;
                cars.update({.vfs = &vfs, .project = project, .installation = game, .undo = &undo});
                ImGui::SetNextWindowSize({340.0f, 1000.0f});
                cars.draw_inspector(chosen);
                cars.end_frame();
            }
            ImGui::Render();
        }
    };
    const auto dialog = [] {
        const auto& open = ImGui::GetCurrentContext()->OpenPopupStack;
        return open.Size > 0 && open.back().Window && std::strstr(open.back().Window->Name, "###cars_not_saved");
    };
    json5::Value mass;
    mass.kind = json5::Kind::number;
    mass.number = 50000.0;
    step(&first, 3);
    check(cars.data().set(chosen, "mass", mass).empty(), "changed in the first project");
    write(first.root / "Trains" / "TRAINSET", "a file where the folder has to be");
    step(&second, 4);
    if (!picture.empty()) {
        if (!openrts::tests::write_imgui_picture(picture)) std::cerr << "the dialog is not written\n";
        return;
    }
    check(cars.unsaved() && cars.data().car(car).mass == 50000.0f && cars.data().project() == first.root && dialog(), "the project left does not take it: the change stays, a dialog asks");
    step(&first, 4);
    check(cars.unsaved() && cars.data().car(car).mass == 50000.0f && !dialog(), "back in it: as it was");
    step(&second, 4);
    check(dialog(), "left again: asked again");
    fs::remove(first.root / "Trains" / "TRAINSET");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
    step(&second, 2);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
    step(&second, 3);
    check(fs::exists(first.root / "Trains" / "TRAINSET" / car.folder / (car.name + ".wag.openrts")) && !cars.unsaved() && cars.data().project() == second.root && !dialog(),
          "tried again: written into the project it is of, the other one is open");
    check(cars.data().car(car).mass != 50000.0f && tree(second.root).empty(), "and the other one has none of it");
    // "Do not save" to the question before the project is left (host.cpp): the
    // changes go with it, unwritten; for that change alone.
    check(cars.data().set(chosen, "mass", mass).empty() && cars.unsaved(), "changed in the second project");
    cars.let_go();
    step(&second);
    check(cars.unsaved() && cars.data().car(car).mass == 50000.0f, "let go, the project stayed: as it was");
    cars.let_go();
    step(&first, 2);
    check(!cars.unsaved() && tree(second.root).empty() && !dialog() && cars.data().project() == first.root, "let go with the project: written nowhere, nothing asked");
    mass.number = 60000.0;
    check(cars.data().set(chosen, "mass", mass).empty(), "changed in the first one again");
    step(&second, 2);
    check(!cars.unsaved() && !dialog() && cars.data().project() == second.root, "nobody asked: written into the project left");
    step(&first, 2);
    check(cars.data().car(car).mass == 60000.0f, "and there when it is opened again");
}

int pictures(const fs::path& folder, const fs::path& installation, const std::vector<std::string>& names) {
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::russian);
    auto vfs = std::make_shared<openrts::core::Vfs>();
    vfs->mount_directory(installation);
    vfs->build_index();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    look::install(1.0f);
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    const auto project = folder / "project";
    fs::create_directories(project);
    std::vector<editor::StockItem> cars;
    for (const auto& name : names)
        if (const auto item = editor::stock_item_of("TRAINS/TRAINSET/" + name)) cars.push_back(*item);
        else std::cerr << "not a car: " << name << '\n';
    const auto shot = [&](Ui& ui, const std::string& name) {
        ui.step(4);
        if (!openrts::tests::write_imgui_picture(folder / (name + ".png"))) std::cerr << "not written: " << name << '\n';
    };
    for (std::size_t i = 0; i < cars.size(); ++i) {
        Ui ui;
        ui.vfs = vfs;
        ui.data.set_undo(&ui.undo);
        ui.data.set_installation(installation);
        ui.data.set_vfs(vfs.get());
        ui.data.set_train_settings(as_the_game);
        ui.cars = {cars[i]};
        ui.size = {i % 2 == 0 ? 340.0f : 300.0f, 1500.0f};
        const auto name = std::to_string(i) + "_" + cars[i].name;
        shot(ui, name + "_no_project");
        ui.data.set_project(project);
        json5::Value mass;
        mass.kind = json5::Kind::number;
        mass.number = 92000.0;
        std::cout << name << ": set mass: " << ui.data.set(ui.cars, "mass", mass) << '\n';
        mass.number = 180000.0;
        (void)ui.data.set(ui.cars, "brakes.empty_mass", mass);
        shot(ui, name + "_changed");
        ui.panel.show_field("couplings.1.break_tension");
        shot(ui, name + "_field");
        ui.panel.show_field("brakes.max_brake_force");
        shot(ui, name + "_brakes");
        ui.data.reset(ui.cars);
    }
    if (cars.size() > 1) {
        Ui ui;
        ui.vfs = vfs;
        ui.data.set_undo(&ui.undo);
        ui.data.set_installation(installation);
        ui.data.set_vfs(vfs.get());
        ui.data.set_project(project);
        ui.cars = cars;
        ui.size = {340.0f, 1100.0f};
        shot(ui, "several");
    }
    if (!cars.empty()) project_left(*vfs, installation, folder, cars.front(), folder / "not_saved.png");
    ImGui::DestroyContext();
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 5 && std::string_view(argv[1]) == "--pictures")
        return pictures(openrts::core::utf8_path(argv[2]), openrts::core::utf8_path(argv[3]), {argv + 4, argv + argc});
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::english);
    const auto root = openrts::tests::test_temp_folder("openrts_car_panel_test");
    std::error_code error;
    fs::remove_all(root, error);
    const auto game = root / "game", project = root / "project";
    const auto set = game / "TRAINS" / "TRAINSET";
    const auto wagon = [](const char* name, const char* mass) {
        return std::string("Wagon ( ") + name + " Name ( \"Car " + name + "\" ) Type ( Freight ) WagonShape ( box.s ) Size ( 3m 4m 14m ) Mass ( " + mass
               + " ) NumWheels ( 4 ) WheelRadius ( 0.475m ) TripleValveRatio ( 2.5 ) MaxBrakeForce ( 30kN ) Coupling ( Type ( Automatic ) Spring ( Break ( 2500kN 2500kN ) ) ) )";
    };
    write(set / "Wag" / "a.wag", wagon("a", "22t"));
    write(set / "Wag" / "b.wag", wagon("b", "24t"));
    write(set / "Wag" / "bad.wag", "Wagon ( ");
    write(set / "Wag" / "box.s", "shape");
    write(set / "Wag" / "other.s", "shape");
    fs::create_directories(project);
    const auto before = tree(game);
    auto vfs = std::make_shared<openrts::core::Vfs>();
    vfs->mount_directory(game);
    vfs->build_index();

    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    const editor::StockItem a{.folder = "Wag", .name = "a"}, b{.folder = "Wag", .name = "b"};
    {
        Ui ui;
        ui.vfs = vfs;
        ui.size = {420.0f, 1600.0f};
        ui.data.set_undo(&ui.undo);
        ui.data.set_installation(game);
        ui.data.set_vfs(vfs.get());
        ui.cars = {a};
        check(ui.data.car(a).ok(), "the car's file is read: " + ui.data.car(a).error);
        ui.step(4);
        const float field = ui.size.x * 0.72f;
        const auto mass = item("car_physics", "mass", "##value");

        // With no project all is only read.
        check(!ui.data.locked(a).empty(), "locked with no project");
        const auto shut = find(ui, mass, field);
        if (shut) {
            ui.click(*shut, true);
            ui.type("30");
            ui.key(ImGuiKey_Enter);
        }
        check(ui.number(a, "mass") == 22000.0 && !ui.undo.can_undo(), "nothing changed with no project");

        // A number typed in tonnes: one step, what the file has beside it.
        ui.data.set_project(project);
        ui.step(4);
        const auto place = find(ui, mass, field);
        check(place.has_value(), "the mass's field is found");
        if (place) {
            ui.click(*place, true);
            ui.key(ImGuiKey_A, ImGuiMod_Ctrl);
            ui.type("30");
            check(!ui.undo.can_undo(), "not taken while it is typed");
            ui.key(ImGuiKey_Enter);
            check(std::abs(ui.number(a, "mass") - 30000.0) < 1e-6, "30 t typed: " + std::to_string(ui.number(a, "mass")));
            check(ui.undo.can_undo() && ui.data.unsaved(a), "a step, not saved");
            check(ui.undo.undo() && ui.number(a, "mass") == 22000.0 && !ui.undo.can_undo(), "one step takes it back");
            check(ui.undo.redo() && std::abs(ui.number(a, "mass") - 30000.0) < 1e-6, "and again");
            ui.step(2);
            // Escape: as it was.
            ui.click(*place, true);
            ui.key(ImGuiKey_A, ImGuiMod_Ctrl);
            ui.type("77");
            ui.key(ImGuiKey_Escape);
            check(std::abs(ui.number(a, "mass") - 30000.0) < 1e-6, "Escape: not taken");
            // Dragged: one step, however many frames.
            ui.step(30);
            ui.move(*place);
            ImGui::GetIO().AddMouseButtonEvent(0, true);
            ui.step();
            for (int i = 1; i <= 10; ++i) ui.move({place->x + 6.0f * static_cast<float>(i), place->y});
            ImGui::GetIO().AddMouseButtonEvent(0, false);
            ui.step(3);
            check(ui.number(a, "mass") > 30000.0, "dragged up: " + std::to_string(ui.number(a, "mass")));
            check(ui.undo.undo() && std::abs(ui.number(a, "mass") - 30000.0) < 1e-6, "the drag is one step");
            ui.step(2);
        }

        // The way back under its name.
        {
            const auto back = item("car_physics", "mass", look::label(look::Icon::undo, openrts::ui::tr("Revert")).c_str());
            std::optional<ImVec2> at;
            for (float x = 24.0f; x < ui.size.x && !at; x += 24.0f) at = find(ui, back, x);
            check(at.has_value(), "the way back is found");
            if (at) ui.click(*at);
            check(ui.number(a, "mass") == 22000.0 && ui.data.changed(a).empty(), "as in the file");
        }

        // Several cars: a value they differ in, one given to both.
        ui.cars = {a, b};
        ui.step(4);
        if (const auto at = find(ui, mass, field)) {
            ui.click(*at, true);
            ui.key(ImGuiKey_A, ImGuiMod_Ctrl);
            ui.type("40");
            ui.key(ImGuiKey_Enter);
        }
        check(std::abs(ui.number(a, "mass") - 40000.0) < 1e-6 && std::abs(ui.number(b, "mass") - 40000.0) < 1e-6, "40 t for both");
        check(ui.undo.undo() && ui.number(a, "mass") == 22000.0 && ui.number(b, "mass") == 24000.0, "one step for both");

        // Both couplers at once while they are alike.
        const auto fields = ui.data.fields(a);
        std::string coupler, twin;
        for (const auto& one : fields)
            if (!one.twin.empty() && one.kept && !one.internal && one.type->kind == openrts::reflect::Kind::real && coupler.empty()) coupler = one.path, twin = one.twin;
        check(!coupler.empty(), "a coupler's number");
        ui.cars = {a};
        ui.panel.show_field(coupler);
        ui.step(6);
        if (const auto at = find(ui, item("car_physics", coupler.c_str(), "##value"), field)) {
            const double was = ui.number(a, coupler.c_str());
            ui.click(*at, true);
            ui.key(ImGuiKey_A, ImGuiMod_Ctrl);
            ui.type("1234");
            ui.key(ImGuiKey_Enter);
            check(ui.number(a, coupler.c_str()) != was && ui.number(a, coupler.c_str()) == ui.number(a, twin.c_str()), "both ends of the car");
            check(ui.undo.undo() && ui.number(a, coupler.c_str()) == was && ui.number(a, twin.c_str()) == was, "one step for both ends");
        } else {
            check(false, "shown: the coupler's field " + coupler);
        }

        // A large number of no unit as it is, no zeros after a point.
        {
            json5::Value stiff;
            stiff.kind = json5::Kind::number;
            stiff.number = 1923000.0;
            ui.cars = {a};
            check(ui.data.set(ui.cars, "frame_spring_stiffness", stiff).empty(), "a stiffness");
            ui.panel.show_field("frame_spring_stiffness");
            ui.step(6);
            ui.logged = true;
            ui.step();
            ui.logged = false;
            check(ui.log.find("1923000") != std::string::npos && ui.log.find("1923000.") == std::string::npos, "1923000 is written so");
            check(ui.undo.undo(), "and taken back");
        }

        // Saved while the number is still being typed: it is taken as Enter
        // takes it, and the field stays open for more.
        ui.cars = {a};
        ui.panel.show_field("mass");
        ui.step(6);
        if (find(ui, mass, field)) {
            const auto file = project / "Trains" / "TRAINSET" / "Wag" / "a.wag.openrts";
            const auto kept = [&] {
                std::ifstream input(file, std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(input), {});
            };
            const auto typed = [&](const char* text) {
                const auto at = find(ui, mass, field); // (a remark over the rows moves them)
                check(at.has_value(), std::string("the mass is in sight for ") + text);
                if (at) ui.click(*at, true);
                ui.key(ImGuiKey_A, ImGuiMod_Ctrl);
                ui.type(text);
            };
            const auto steps = ui.undo.size();
            check(!ui.data.unsaved(), "nothing is changed");
            typed("41");
            check(ui.data.unsaved() && ui.undo.size() == steps, "a number being typed is not saved yet");
            check(ui.data.save().empty() && ui.number(a, "mass") == 41000.0 && kept().find("41") != std::string::npos && ui.undo.size() == steps + 1 && !ui.data.unsaved(),
                  "saved with the field open: " + kept());
            ui.type("5");
            check(ui.data.unsaved(), "typed on");
            ui.key(ImGuiKey_Enter);
            check(ui.number(a, "mass") == 415000.0 && ui.undo.size() == steps + 2 && ui.data.unsaved(), "and what was typed after it is taken too");
            typed("42");
            check(ui.data.save().empty() && kept().find("42") != std::string::npos && kept().find("415") == std::string::npos, "with another change unsaved: " + kept());
            ui.key(ImGuiKey_Enter);
            check(ui.number(a, "mass") == 42000.0 && ui.undo.size() == steps + 3 && !ui.data.unsaved(), "Enter after it changes nothing");
            // Undone under the hand: what is typed was not meant for that.
            typed("50");
            check(ui.undo.undo(), "an undo while it is typed");
            ui.key(ImGuiKey_Enter);
            check(ui.number(a, "mass") == 415000.0, "the undo stands: " + std::to_string(ui.number(a, "mass")));
            check(ui.undo.undo() && ui.undo.undo() && ui.data.save().empty() && !fs::exists(file), "all taken back");
        } else {
            check(false, "shown: the mass, for typing");
        }

        // A mass below the tare: said, and its click goes to the field.
        json5::Value value;
        value.kind = json5::Kind::number;
        value.number = 40000.0;
        check(ui.data.set(ui.cars, "brakes.empty_mass", value).empty(), "a tare");
        const auto issues = editor::check_car(ui.data.car(a), ui.data.train_settings());
        check(issues.size() == 1, "it does not hold together");
        ui.step(4);
        {
            // Its field lies under a card folded by hand: opened, in sight.
            const auto card = item("car_physics", nullptr, "##card");
            if (const auto head = find(ui, card, field)) ui.click(*head);
            ui.step(4);
            check(!find(ui, mass, field).has_value(), "the card is folded");
            bool shown = false;
            for (float y = 4.0f; y < 260.0f && !shown; y += 8.0f) {
                ui.click({60.0f, y});
                ui.step(4);
                if (const auto* opened = ImGui::FindWindowByName("Inspector")) shown = opened->StateStorage.GetInt(card, 1) != 0;
            }
            check(shown && find(ui, mass, field).has_value(), "a click on the problem opens its field");
        }

        // A flag and a list of words.
        for (const auto& [path, card] : {std::pair{"couplings.1.rigid", "car_physics"}, std::pair{"brakes.shoe", "car_systems"}}) {
            const auto was = ui.data.value(a, path);
            check(was.has_value(), std::string("the car has ") + path);
            if (!was) continue;
            ui.panel.show_field(path);
            ui.step(6);
            // A flag's box is narrow, at the field's left.
            std::optional<ImVec2> at;
            for (float x = ui.size.x * 0.5f; x < ui.size.x * 0.75f && !at; x += 9.0f) at = find(ui, item(card, path, "##value"), x);
            check(at.has_value(), std::string("shown: ") + path);
            if (!at) continue;
            const auto steps = ui.undo.size();
            ui.click(*at);
            ui.step(4);
            // The list open: its second line.
            if (ImGui::GetCurrentContext()->OpenPopupStack.Size > 0) {
                const auto* list = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
                check(list != nullptr, "the list is open");
                if (list) ui.click({list->Pos.x + list->Size.x * 0.4f, list->Pos.y + ImGui::GetTextLineHeightWithSpacing() * 1.5f + 6.0f});
            }
            const auto now = ui.data.value(a, path);
            check(now && !editor::same_data(now->now, was->now) && ui.undo.size() == steps + 1, std::string("one step: ") + path);
            check(ui.undo.undo() && editor::same_data(ui.data.value(a, path)->now, was->now), std::string("taken back: ") + path);
        }

        // A set of bits of two cars that differ: the bit clicked, each one's others stay.
        {
            json5::Value set;
            set.kind = json5::Kind::number;
            set.number = 3.0;
            check(ui.data.set({{a}}, "brakes.equipment", set).empty(), "the first one's brakes");
            set.number = 11.0;
            check(ui.data.set({{b}}, "brakes.equipment", set).empty(), "the other's have a handbrake");
            ui.cars = {a, b};
            ui.panel.show_field("brakes.equipment");
            ui.step(6);
            const auto at = find(ui, item("car_systems", "brakes.equipment", "##value"), field);
            check(at.has_value(), "shown: the brakes of both");
            if (at) {
                ui.click(*at);
                ui.step(4);
                const auto* list = ImGui::GetCurrentContext()->OpenPopupStack.Size > 0 ? ImGui::GetCurrentContext()->OpenPopupStack.back().Window : nullptr;
                check(list != nullptr, "the set is open");
                const auto steps = ui.undo.size();
                if (list) ui.click({list->Pos.x + 16.0f, list->Pos.y + list->WindowPadding.y + ImGui::GetFrameHeightWithSpacing() + ImGui::GetFrameHeight() * 0.5f});
                const auto first = ui.number(a, "brakes.equipment"), second = ui.number(b, "brakes.equipment");
                check(first == 1.0 && second == 9.0 && ui.undo.size() == steps + 1, "the second one off at both: " + std::to_string(first) + ", " + std::to_string(second));
                ui.key(ImGuiKey_Escape);
                check(ui.undo.undo() && ui.number(a, "brakes.equipment") == 3.0 && ui.number(b, "brakes.equipment") == 11.0, "one step, taken back");
            }
            check(ui.undo.undo() && ui.undo.undo(), "and the test's own");
        }

        // One not read: said, nothing else, no crash.
        ui.cars = {{.folder = "Wag", .name = "bad"}};
        ui.step(4);
        check(!find(ui, mass, field).has_value(), "no fields of a car not read");

        // Saved into the project alone.
        ui.cars = {a};
        check(ui.data.save().empty() && fs::exists(project / "Trains" / "TRAINSET" / "Wag" / "a.wag.openrts"), "saved in the project");
        check(ui.data.reset(ui.cars).empty() && ui.data.save().empty(), "all as in the file");
        check(tree(project).empty(), "nothing is left in the project");
    }
    project_left(*vfs, game, root, a);
    ImGui::DestroyContext();
    check(tree(game) == before, "the game's files are as they were");
    fs::remove_all(root, error);
    if (failures == 0) std::cout << "car_panel_test: ok\n";
    return failures == 0 ? 0 : 1;
}
