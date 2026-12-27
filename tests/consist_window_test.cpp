// The consist editor's window (docs/consist-editor.md, stage 2) in an ImGui
// of the test's own, with no window and no graphics: the mouse and the keys
// are given to it as events. Rows chosen with Shift and Ctrl, a number typed
// and dragged, each one step for the cars it was taken for; a combo, a load
// from the menu; the keys' copy and paste; a car dragged from the list into
// the table and onto the train in the Edit picture; a click on that train.
//
// `--pictures <folder> <installation> <consist>`: instead of the test, PNGs
// of the window with its menus open, in Russian, with that consist of that
// installation (only read): how it looks, nothing of the desktop touched.

#include "consist_window.hpp"
#include "imgui_picture.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/undo.hpp>
#include <openrts/ui/fonts.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace editor = openrts::editor;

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

[[nodiscard]] std::string wagon(const char* type) {
    return std::string("Wagon ( car Type ( ") + type + " ) WagonShape ( box.s ) Size ( 3 4 14 ) Mass ( 22t ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) Coupling ( Type ( Automatic ) ) )";
}

// Where the Edit picture lies, and the train in it: ten pixels a car.
constexpr ImVec2 picture_at{1500.0f, 20.0f}, picture_size{400.0f, 300.0f};

struct Ui {
    editor::ConsistWindow window;
    editor::ConsistFrame frame;
    editor::Bridge bridge;
    editor::UndoStack undo;
    std::vector<std::size_t> marks;
    int shown = 0;
    std::vector<std::string> opened; // the cars asked for in the car editor
    ImVec2 display{1920.0f, 1400.0f}, window_size{1450.0f, 1380.0f};

    void step(const int frames = 1) {
        for (int i = 0; i < frames; ++i) {
            auto& io = ImGui::GetIO();
            io.DisplaySize = display;
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            window.update(frame);
            ImGui::SetNextWindowPos({picture_at.x - 10.0f, 0.0f});
            ImGui::SetNextWindowSize({picture_size.x + 20.0f, picture_size.y + 60.0f});
            if (ImGui::Begin("picture", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove)) {
                ImGui::SetCursorScreenPos(picture_at);
                ImGui::InvisibleButton("##game_picture", picture_size);
                window.draw_in_picture(picture_at, picture_size, ImGui::IsItemHovered(), true);
            }
            ImGui::End();
            window.draw_window();
            if (ImGui::FindWindowByName("###editor_consist")) {
                ImGui::SetWindowPos("###editor_consist", {0.0f, 0.0f});
                ImGui::SetWindowSize("###editor_consist", window_size);
            }
            ImGui::Render();
        }
    }
    void move(const ImVec2 at) {
        ImGui::GetIO().AddMousePosEvent(at.x, at.y);
        step();
    }
    void button(const bool down) {
        ImGui::GetIO().AddMouseButtonEvent(0, down);
        step();
    }
    void click(const ImVec2 at) {
        move(at);
        button(true);
        button(false);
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
    void hold(const ImGuiKey mod, const bool down) {
        ImGui::GetIO().AddKeyEvent(mod, down);
        step();
    }
    void type(const char* text) {
        ImGui::GetIO().AddInputCharactersUTF8(text);
        step(2);
    }
    void drag(const ImVec2 from, const ImVec2 to) {
        step(30); // long past the last click: no double one
        move(from);
        button(true);
        for (int i = 1; i <= 8; ++i) move({from.x + (to.x - from.x) * static_cast<float>(i) / 8.0f, from.y + (to.y - from.y) * static_cast<float>(i) / 8.0f});
        step(2);
        button(false);
        step(2);
    }
};

// A window by a part of its name (a child of the consist window).
[[nodiscard]] ImGuiWindow* window_named(const char* part) {
    for (auto* window : ImGui::GetCurrentContext()->Windows)
        if (window->WasActive && std::strstr(window->Name, part)) return window;
    return nullptr;
}

// The middle column, "##consist": not what is in it, nor "##consist_settings".
[[nodiscard]] ImGuiWindow* consist_pane() {
    constexpr std::string_view name = "/##consist_";
    for (auto* window : ImGui::GetCurrentContext()->Windows) {
        const std::string_view full = window->Name;
        const auto at = full.rfind('/');
        if (window->WasActive && at != std::string_view::npos && full.substr(at).starts_with(name) && full.size() == at + name.size() + 8) return window;
    }
    return nullptr;
}

// Where the item of `id` lies: the mouse moved down the window's middle (or
// at `x`) until ImGui says it is over it.
[[nodiscard]] std::optional<ImVec2> find(Ui& ui, const ImGuiWindow* window, const ImGuiID id, const float x) {
    if (!window) return std::nullopt;
    const auto rect = window->InnerRect;
    for (float y = rect.Min.y + 2.0f; y < rect.Max.y; y += 5.0f) {
        ui.move({x, y});
        if (ImGui::GetCurrentContext()->HoveredIdPreviousFrame == id || ImGui::GetCurrentContext()->HoveredId == id) return ImVec2{x, y + 2.0f};
    }
    return std::nullopt;
}

[[nodiscard]] ImGuiID row_id(const ImGuiID table, const int row) {
    return ImHashStr(std::to_string(row + 1).c_str(), 0, ImHashData(&row, sizeof row, table));
}

[[nodiscard]] std::string names(const editor::ConsistModel& model) {
    std::string out;
    for (const auto& car : model.cars()) out += (out.empty() ? "" : " ") + car.name;
    return out;
}

[[nodiscard]] std::string chosen(const editor::ConsistModel& model) {
    std::string out;
    for (const auto i : model.selection()) out += (out.empty() ? "" : " ") + std::to_string(i);
    return out;
}

// The window's looks: the whole, and each menu open.
int pictures(const std::filesystem::path& folder, const std::filesystem::path& installation, const std::string& consist) {
    namespace tests = openrts::tests;
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::russian);
    auto vfs = std::make_shared<openrts::core::Vfs>();
    vfs->mount_directory(installation);
    vfs->build_index();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    openrts::ui::load_fonts();
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    for (const auto size : {ImVec2{1040.0f, 620.0f}, ImVec2{1280.0f, 560.0f}, ImVec2{1500.0f, 900.0f}}) {
        Ui ui;
        ui.display = ui.window_size = size;
        ui.frame = {.vfs = vfs.get(), .held = vfs, .bridge = &ui.bridge, .installation = installation, .user_data = folder / "user", .undo = &ui.undo};
        auto& model = ui.window.model();
        const auto name = std::to_string(static_cast<int>(size.x)) + "_";
        const auto picture = [&](const char* what) {
            ui.step(3);
            if (!tests::write_imgui_picture(folder / (name + what + ".png"))) std::cerr << "not written: " << what << '\n';
        };
        ui.window.open_window();
        ui.step(2);
        picture("0_closed");
        check(model.make_new("Новый состав").empty(), "a new consist");
        picture("1_empty");
        if (const auto wrong = model.open_game(consist); !wrong.empty()) std::cerr << consist << ": " << wrong << '\n';
        picture("2_open");
        auto* settings = window_named("##consist_settings");
        if (!settings || model.cars().empty()) continue;
        const float left = settings->InnerRect.Min.x + 40.0f;
        const int first = 0;
        for (const auto more : {ImHashStr("###more_consist", 0, settings->ID), ImHashStr("###more_car", 0, settings->ID),
                                ImHashStr("###more_load", 0, ImHashData(&first, sizeof first, settings->ID))})
            if (const auto at = find(ui, settings, more, left)) ui.click(*at);
        ui.move({size.x - 4.0f, size.y - 4.0f});
        picture("3_more");
        if (const auto at = find(ui, settings, ImHashStr((std::string("###") + openrts::ui::tr("Add cargo...")).c_str(), 0, settings->ID), left)) {
            ui.click(*at);
            picture("4_cargo_menu");
            ui.key(ImGuiKey_Escape);
        }
        ui.click({size.x - 4.0f, size.y - 4.0f}); // the menu shut
        model.choose_all();
        picture("5_all_chosen");
        const auto* pane = consist_pane();
        // "More...": found along its row of buttons.
        const auto id = pane ? ImHashStr(openrts::ui::tr("More to do..."), 0, pane->ID) : 0;
        for (float x = pane ? pane->InnerRect.Min.x + 10.0f : size.x; x < size.x; x += 30.0f) {
            const auto at = find(ui, pane, id, x);
            if (!at) continue;
            ui.click(*at);
            picture("6_more_menu");
            ui.click({size.x - 4.0f, size.y - 4.0f});
            break;
        }
    }
    ImGui::DestroyContext();
    return failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 5 && std::string_view(argv[1]) == "--pictures")
        return pictures(openrts::core::utf8_path(argv[2]), openrts::core::utf8_path(argv[3]), argv[4]);
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::english);
    const auto root = std::filesystem::temp_directory_path() / "openrts_consist_window_test";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    const auto set = root / "game" / "TRAINS" / "TRAINSET";
    write(set / "Loco" / "vl.eng", wagon("Engine") + " Engine ( vl Type ( Electric ) )");
    for (const char* name : {"a", "b", "c", "gon_e"}) write(set / "Wag" / (std::string(name) + ".wag"), wagon("Freight"));
    write(set / "Wag" / "box.s", "shape");
    write(set / "Loco" / "box.s", "shape");
    write(set / "DEFAULT" / "RTSCargo.dat", "WagonTypes ( WagonType ( Name ( \"Gondola\" ) WagonName ( Pattern ( \"gon*e.wag\" ) ) LoadingType ( PILE ) "
                                            "Capacity ( 0.5 ) MaximumWeight ( 500.0 ) ) )");
    auto vfs = std::make_shared<openrts::core::Vfs>();
    vfs->mount_directory(root / "game");
    vfs->build_index();

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    {
        Ui ui;
        ui.bridge.show_consist = [&](const std::filesystem::path& file) {
            ui.shown += file.empty() ? 0 : 1;
            return std::string();
        };
        // The train across the picture: a car every tenth of its width, the
        // cars that name a file only.
        ui.bridge.consist_car_at = [&](const float x, float, bool) -> std::optional<std::pair<std::size_t, float>> {
            const auto place = static_cast<std::size_t>(x * 10.0f);
            if (place >= ui.window.model().cars().size()) return std::nullopt;
            return std::pair{place, x * 10.0f - static_cast<float>(place)};
        };
        ui.bridge.mark_consist = [&](const std::vector<std::size_t>& cars) { ui.marks = cars; };
        ui.frame = {.vfs = vfs.get(), .held = vfs, .bridge = &ui.bridge, .installation = root / "game", .user_data = root / "user", .undo = &ui.undo,
                    .open_car = [&](const editor::StockItem& item) { ui.opened.push_back(item.folder + "/" + item.name + (item.engine ? ".eng" : ".wag")); }};
        auto& model = ui.window.model();
        ui.window.open_window();
        ui.step();
        const std::string text = "Train ( TrainCfg ( \"w\" Engine ( UiD ( 0 ) EngineData ( vl Loco ) ) Wagon ( UiD ( 1 ) WagonData ( a Wag ) ) "
                                 "Wagon ( UiD ( 2 ) WagonData ( gon_e Wag ) ) Wagon ( UiD ( 3 ) WagonData ( c Wag ) ) ) )";
        check(model.open_bytes(text, "memory").empty() && names(model) == "vl a gon_e c", "four cars: " + names(model));
        for (const auto& info : model.infos()) check(info.read(), "a car's file read: " + info.error);
        ui.step(4);

        // The rows.
        auto* pane = consist_pane();
        check(pane != nullptr, "the consist's pane");
        const auto table = pane ? ImHashStr("##consist_cars", 0, pane->ID) : 0;
        auto* rows = window_named("##consist_cars");
        check(rows != nullptr, "the cars' table");
        if (!pane || !rows) {
            for (auto* one : ImGui::GetCurrentContext()->Windows) std::cerr << "  " << one->Name << '\n';
            return 1;
        }
        std::vector<ImVec2> row_at;
        for (int i = 0; i < 4; ++i) {
            const auto at = find(ui, rows, row_id(table, i), rows->InnerRect.Min.x + 40.0f);
            check(at.has_value(), "row " + std::to_string(i));
            row_at.push_back(at.value_or(ImVec2{}));
        }
        ui.click(row_at[1]);
        check(chosen(model) == "1", "a click: that car: " + chosen(model));
        ui.step(30);
        check(ui.opened.empty(), "one click opens nothing");
        ui.click(row_at[0]);
        ui.click(row_at[0]);
        check(ui.opened == std::vector<std::string>{"loco/vl.eng"} && names(model) == "vl a gon_e c",
              "a double one opens it, the consist as it was: " + (ui.opened.empty() ? "nothing" : ui.opened.front()) + ", " + names(model));
        ui.step(30);
        ui.click(row_at[1]);
        ui.hold(ImGuiMod_Shift, true);
        ui.click(row_at[3]);
        ui.hold(ImGuiMod_Shift, false);
        check(chosen(model) == "1 2 3" && model.chosen() == 3, "Shift: all up to it: " + chosen(model));
        ui.hold(ImGuiMod_Ctrl, true);
        ui.click(row_at[2]);
        ui.hold(ImGuiMod_Ctrl, false);
        check(chosen(model) == "1 3", "Ctrl: it taken away: " + chosen(model));

        // A number typed: for the two cars, one step.
        auto* settings = window_named("##consist_settings");
        check(settings != nullptr, "the settings' column");
        if (!settings) return 1;
        const float field_x = settings->InnerRect.Max.x - 60.0f;
        const auto car_field = [&](const char* id) { return ImHashStr(id, 0, ImHashStr("##car_rows", 0, settings->ID)); };
        const auto consist_field = [&](const char* id, const char* rows_id = "##consist_rows") { return ImHashStr(id, 0, ImHashStr(rows_id, 0, settings->ID)); };
        const auto handbrake = find(ui, settings, car_field("##handbrake"), field_x);
        check(handbrake.has_value(), "the handbrake's field");
        const auto type_into = [&](const ImVec2 at, const char* typed) {
            ui.hold(ImGuiMod_Ctrl, true);
            ui.click(at);
            ui.hold(ImGuiMod_Ctrl, false);
            ui.key(ImGuiKey_A, ImGuiMod_Ctrl);
            ui.type(typed);
        };
        const auto brake = [&](const std::size_t i) { return static_cast<int>(model.document().settings(i).handbrake.value_or(0.0f)); };
        if (handbrake) {
            type_into(*handbrake, "40");
            check(ui.undo.size() == 0, "nothing taken while it is typed");
            ui.key(ImGuiKey_Enter);
            check(brake(1) == 40 && brake(3) == 40 && brake(0) == 0 && brake(2) == 0 && ui.undo.size() == 1,
                  "40 % for the two chosen, one step: " + std::to_string(brake(1)) + " " + std::to_string(brake(3)) + ", steps " + std::to_string(ui.undo.size()));
            // Typed, then another car chosen: for the cars it was typed for.
            type_into(*handbrake, "70");
            ui.click(row_at[0]);
            ui.step(2);
            check(brake(1) == 70 && brake(3) == 70 && brake(0) == 0 && chosen(model) == "0", "left by a click on another car: the old ones' " + std::to_string(brake(1)));
            // Escape: the old value. (The locomotive's rows are others.)
            const auto of_loco = find(ui, settings, car_field("##handbrake"), field_x).value_or(*handbrake);
            check(of_loco.y != handbrake->y, "the locomotive's own row above it");
            const auto steps = ui.undo.size();
            type_into(of_loco, "15");
            ui.key(ImGuiKey_Escape);
            check(brake(0) == 0 && ui.undo.size() == steps, "Escape: nothing taken");
            // Dragged: one step however long.
            ui.drag(of_loco, {of_loco.x + 50.0f, of_loco.y});
            check(brake(0) > 5 && ui.undo.size() == steps + 1, "dragged: one step, " + std::to_string(brake(0)) + " %");
        }
        const auto limit = find(ui, settings, consist_field("##max_velocity"), field_x);
        check(limit.has_value(), "the speed limit's field");
        if (limit) {
            type_into(*limit, "90");
            ui.key(ImGuiKey_Tab);
            check(std::abs(model.document().max_velocity().value_or(0.0f) - 25.0f) < 0.01f, "90 km/h is 25 m/s");
        }
        const auto more = find(ui, settings, ImHashStr("###more_consist", 0, settings->ID), settings->InnerRect.Min.x + 40.0f);
        check(more.has_value(), "\"More\" of the whole consist");
        if (more) ui.click(*more);
        const auto title = find(ui, settings, consist_field("##title", "##consist_more_rows"), field_x);
        check(title.has_value(), "the shown name's field");
        if (title) {
            ui.click(*title);
            ui.type("Shown");
            ui.key(ImGuiKey_Enter);
            check(model.document().title() == "Shown", "the shown name: " + model.document().title());
        }
        if (more) ui.click(*more); // shut: the rows below where they were
        // The chocks' combo: its second line.
        ui.click(row_at[1]);
        const auto chocks = find(ui, settings, car_field("##chocks"), field_x);
        check(chocks.has_value(), "the chocks' combo");
        if (chocks) {
            ui.click(*chocks);
            ui.step(2);
            auto* list = window_named("##Combo");
            check(list != nullptr, "the combo open");
            const auto line = find(ui, list, list ? ImHashStr("at the rear end", 0, list->ID) : 0, list ? list->InnerRect.Min.x + 20.0f : 0.0f);
            check(line.has_value(), "its line");
            if (line) ui.click(*line);
            check(model.document().settings(1).place_drag == 2, "a chock at the rear end");
        }

        // The gondola full of coal from the menu.
        ui.click(row_at[2]);
        const auto add = find(ui, settings, ImHashStr("###Add cargo...", 0, settings->ID), settings->InnerRect.Min.x + 30.0f);
        check(add.has_value(), "\"Add cargo...\"");
        if (add) {
            ui.click(*add);
            ui.step(2);
            auto* menu = window_named("##Popup");
            check(menu != nullptr, "its menu");
            const auto coal = find(ui, menu, menu ? ImHashStr("Coal##coal", 0, menu->ID) : 0, menu ? menu->InnerRect.Min.x + 20.0f : 0.0f);
            check(coal.has_value(), "coal in it");
            if (coal) ui.click(*coal);
            const auto& loads = model.document().settings(2).freight;
            check(loads.size() == 1 && loads[0].cargo_type == "coal" && loads[0].mass > 80000.0f,
                  "the gondola full of coal: loads " + std::to_string(loads.size()) + (loads.empty() ? "" : ", " + loads[0].cargo_type + ", kg " + std::to_string(loads[0].mass)));
            // Its mass typed.
            const ImGuiID load_rows = [&] {
                const int first = 0;
                return ImHashStr("##load_rows", 0, ImHashData(&first, sizeof first, settings->ID));
            }();
            const auto mass = find(ui, settings, ImHashStr("##mass", 0, load_rows), field_x);
            check(mass.has_value(), "the load's mass");
            if (mass && !model.document().settings(2).freight.empty()) {
                type_into(*mass, "60.5");
                ui.key(ImGuiKey_Enter);
                check(model.document().settings(2).freight[0].mass == 60500.0f, "60.5 t: " + std::to_string(model.document().settings(2).freight[0].mass));
            }
        }

        // The keys: copied, pasted behind the last chosen, removed.
        ui.click(row_at[1]);
        ui.key(ImGuiKey_C, ImGuiMod_Ctrl);
        check(model.copied() == 1, "Ctrl+C");
        ui.click(row_at[3]);
        ui.key(ImGuiKey_V, ImGuiMod_Ctrl);
        check(names(model) == "vl a gon_e c a" && chosen(model) == "4", "Ctrl+V behind the chosen: " + names(model));
        ui.key(ImGuiKey_A, ImGuiMod_Ctrl);
        check(chosen(model) == "0 1 2 3 4", "Ctrl+A: " + chosen(model));
        ui.click(row_at[1]);
        ui.key(ImGuiKey_Delete);
        check(names(model) == "vl gon_e c a", "Delete: " + names(model));
        ui.key(ImGuiKey_RightArrow, ImGuiMod_Alt);
        check(names(model) == "vl c gon_e a" && chosen(model) == "2", "Alt+Right: " + names(model) + ", " + chosen(model));

        // A car dragged from the list into the table.
        auto* stock = window_named("##stock_cards");
        check(stock != nullptr, "the catalogue's cards");
        const int second = 2; // vl, a, b
        const auto from = find(ui, stock, stock ? ImHashStr("##card", 0, ImHashData(&second, sizeof second, stock->ID)) : 0, stock ? stock->InnerRect.Min.x + 40.0f : 0.0f);
        check(from.has_value(), "a car's card");
        if (from) {
            ui.drag(*from, row_at[1]);
            check(names(model) == "vl b c gon_e a", "dropped on the second row: before that car: " + names(model));
        }

        // "Try it": the consist as it is, where it stands; off the track
        // while Play runs, back after it.
        {
            int hidden = 0;
            ui.bridge.hide_consist = [&] { ++hidden; };
            ui.bridge.consist_place = [&]() -> std::optional<editor::PlayStart> {
                return editor::PlayStart{.kind = editor::PlayStart::Kind::place, .path = {}, .place = {.tile_x = 0, .tile_z = 0, .x = 1.0, .y = 2.0, .z = 3.0}, .heading = 1.0};
            };
            check(ui.window.try_it().empty(), "tried");
            auto wanted = ui.window.take_try();
            check(wanted && !wanted->stands && !ui.window.take_try(), "not on the track: by the view; asked once");
            {
                std::ifstream in(wanted ? wanted->consist : std::filesystem::path(), std::ios::binary);
                check(std::string(std::istreambuf_iterator<char>(in), {}) == model.document().bytes(), "the file the game reads: the consist as it is now");
            }
            check(wanted && wanted->opened.empty() == model.unsaved(), "changes not saved: nothing to open again");
            check(ui.window.show_on_track(true).empty() && ui.window.try_it().empty(), "on the track, tried");
            wanted = ui.window.take_try();
            check(wanted && wanted->stands && wanted->stands->place.z == 3.0, "where it stands");
            const int before = ui.shown;
            ui.window.leave_for_play();
            check(hidden == 1 && !ui.window.on_track(), "Play: off the track");
            ui.frame.session = true;
            ui.step(3);
            check(ui.shown == before && !ui.window.on_track(), "off it while it runs");
            check(!ui.window.show_on_track(true).empty() && ui.shown == before, "not put there while it runs");
            ui.frame.session = false;
            ui.step(2);
            check(ui.shown == before + 1 && ui.window.on_track(), "Stop: back on it");
            (void)ui.window.show_on_track(false);
            // A car the game does not have: no game without its train.
            const auto cars = names(model);
            const auto chosen_car = model.chosen();
            check(model.add(0, {.folder = "Wag", .name = "nowhere", .engine = false}).empty(), "a car with no file");
            check(!ui.window.try_it().empty() && !ui.window.take_try(), "a car with no file: not tried");
            check(model.remove(0).empty() && names(model) == cars, "taken out again");
            model.choose(chosen_car);
        }
        // On the track: the chosen outlined, a click there, a drop there.
        check(ui.window.show_on_track(true).empty(), "put on the track");
        ui.step(2);
        check(ui.marks == std::vector<std::size_t>{1}, "the chosen car outlined");
        const auto over = [](const float place) { return ImVec2{picture_at.x + picture_size.x * place / 10.0f, picture_at.y + 150.0f}; };
        ui.click(over(3.5f));
        check(chosen(model) == "3", "a click on the train chooses its car: " + chosen(model));
        ui.hold(ImGuiMod_Ctrl, true);
        ui.click(over(0.5f));
        ui.hold(ImGuiMod_Ctrl, false);
        check(chosen(model) == "0 3" && ui.marks == std::vector<std::size_t>({3, 0}), "with Ctrl another too, the active one last");
        ui.click(over(9.5f));
        check(chosen(model) == "0 3", "a click past the train: nothing of the consist's");
        if (from) {
            const int put = ui.shown;
            ui.drag(*from, over(2.8f));
            check(names(model) == "vl b c b gon_e a" && chosen(model) == "3", "dropped on the rear half of the third: behind it: " + names(model));
            check(ui.shown > put, "the train put down anew");
            ui.drag(*from, over(9.5f));
            check(names(model) == "vl b c b gon_e a", "dropped past the train: nothing: " + names(model));
        }

        // The whole of it undone: the text as it was.
        while (ui.undo.can_undo()) check(ui.undo.undo(), "undo");
        check(model.document().bytes() == text, "all undone: byte for byte");
        ui.step(2);
    }
    ImGui::DestroyContext();
    std::filesystem::remove_all(root, error);
    if (failures == 0) std::cout << "consist_window_test: ok\n";
    return failures == 0 ? 0 : 1;
}
