// The consist editor's train picture and catalogue in its window
// (docs/consist-editor.md, "The 3D view", "The catalogue") in an ImGui of
// the test's own, with no window and no graphics: the mouse is given to it
// as events, and the side picture draws its cars as boxes, to the same
// scale. A click on a car in the picture chooses it, with Ctrl and Shift
// as the table's rows do; a car dragged goes to the joint it is let go at,
// the chosen cars together wherever they stood (every group of five cars
// to every joint), each one step of the undo; the wheel zooms about the car
// under the mouse; the right button opens the cars' menu; a card of the
// catalogue double clicked goes to the train's end, dragged to the joint
// under the mouse. A car held in the picture when the window goes is held
// no more; a car's file put there under the open consist makes the
// picture's train again; the cars taken lately keep their places while
// their section is open; a short pane shows a whole row of cards and keeps
// the buttons under them in view.

#include "consist_window.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/undo.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace editor = openrts::editor;
namespace json5 = openrts::core::json5;
namespace mcp = openrts::mcp;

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

[[nodiscard]] std::string wagon(const char* type, const int length = 14) {
    return std::string("Wagon ( car Type ( ") + type + " ) WagonShape ( box.s ) Size ( 3 4 " + std::to_string(length) + " ) Mass ( 22t ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) Coupling ( Type ( Automatic ) ) )";
}

struct Ui {
    editor::ConsistWindow window;
    editor::ConsistFrame frame;
    editor::Bridge bridge; // empty: no viewer draws the pictures
    editor::UndoStack undo;
    ImVec2 display{1600.0f, 900.0f};

    void step(const int frames = 1) {
        for (int i = 0; i < frames; ++i) {
            auto& io = ImGui::GetIO();
            io.DisplaySize = display;
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            window.update(frame);
            window.draw_window();
            if (ImGui::FindWindowByName("###editor_consist")) {
                ImGui::SetWindowPos("###editor_consist", {0.0f, 0.0f});
                ImGui::SetWindowSize("###editor_consist", display);
            }
            ImGui::Render();
        }
    }
    void move(const ImVec2 at) {
        ImGui::GetIO().AddMousePosEvent(at.x, at.y);
        step();
    }
    void button(const int which, const bool down) {
        ImGui::GetIO().AddMouseButtonEvent(which, down);
        step();
    }
    void click(const ImVec2 at, const int which = 0) {
        move(at);
        button(which, true);
        button(which, false);
        step();
    }
    void hold(const ImGuiKey mod, const bool down) {
        ImGui::GetIO().AddKeyEvent(mod, down);
        step();
    }
    void wheel(const float by) {
        ImGui::GetIO().AddMouseWheelEvent(0.0f, by);
        step(2);
    }
    void drag(const ImVec2 from, const ImVec2 to) {
        step(30); // long past the last click: no double one
        move(from);
        button(0, true);
        for (int i = 1; i <= 8; ++i) move({from.x + (to.x - from.x) * static_cast<float>(i) / 8.0f, from.y + (to.y - from.y) * static_cast<float>(i) / 8.0f});
        step(2);
        button(0, false);
        step(2);
    }
};

// A window by a part of its name (a child of the consist window).
[[nodiscard]] ImGuiWindow* window_named(const char* part) {
    for (auto* window : ImGui::GetCurrentContext()->Windows)
        if (window->WasActive && std::strstr(window->Name, part)) return window;
    return nullptr;
}

// A pane of the window by its own name ("##stock", "##consist"): not what
// is in it ("##stock_cards") nor another that starts so ("##consist_settings").
[[nodiscard]] ImGuiWindow* pane_named(const std::string_view pane) {
    const std::string name = "/" + std::string(pane) + "_";
    for (auto* window : ImGui::GetCurrentContext()->Windows) {
        const std::string_view full = window->Name;
        const auto at = full.rfind('/');
        if (window->WasActive && at != std::string_view::npos && full.substr(at).starts_with(name) && full.size() == at + name.size() + 8) return window;
    }
    return nullptr;
}

// The middle column.
[[nodiscard]] ImGuiWindow* consist_pane() {
    return pane_named("##consist");
}

// The item the mouse is over as the last frame saw it (not the frame
// before: the mouse may have come from elsewhere).
[[nodiscard]] bool over(const ImGuiID id) {
    return ImGui::GetCurrentContext()->HoveredId == id;
}

// The rows of the item of `id` at `x`: its first and last, the mouse moved
// down the window until ImGui says it is over the item, and on until not.
[[nodiscard]] std::optional<std::pair<float, float>> rows_of(Ui& ui, const ImGuiWindow* window, const ImGuiID id, const float x) {
    if (!window) return std::nullopt;
    const auto rect = window->InnerRect;
    std::optional<std::pair<float, float>> rows;
    for (float y = rect.Min.y + 2.0f; y < rect.Max.y; y += 3.0f) {
        ui.move({x, y});
        ui.step();
        if (over(id)) rows = std::pair{rows ? rows->first : y, y};
        else if (rows) break;
    }
    return rows;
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

// A car's place across the picture: the first and the last of the columns
// tried that chose it.
struct Across {
    float first = 0.0f, last = 0.0f;
    bool found = false;
    [[nodiscard]] float at(const float part) const { return first + (last - first) * part; }
};

// The car a click at `at` chooses, none when it lies beside the train: seen
// from the car chosen before it (the first, then the last one).
[[nodiscard]] std::optional<std::size_t> car_clicked(Ui& ui, const ImVec2 at) {
    auto& model = ui.window.model();
    const std::size_t last = model.cars().size() - 1;
    model.choose_cars({0}, 0);
    ui.click(at);
    if (model.chosen() != 0) return model.chosen();
    model.choose_cars({last}, last);
    ui.step(24); // not a double click
    ui.click(at);
    ui.step(24);
    return model.chosen() == 0 ? std::optional<std::size_t>{0} : std::nullopt;
}

[[nodiscard]] std::vector<Across> cars_across(Ui& ui, const float left, const float right, const float y) {
    std::vector<Across> cars(ui.window.model().cars().size());
    for (float x = left + 3.0f; x < right - 3.0f; x += 9.0f) {
        const auto car = car_clicked(ui, {x, y});
        if (!car || *car >= cars.size()) continue;
        auto& one = cars[*car];
        if (!one.found) one.first = x;
        one.last = x;
        one.found = true;
    }
    return cars;
}

// An ImGui of the test's own: no window, no file of settings.
void begin_imgui() {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
}

// A tool of the window's called as MCP calls it: its answer's text.
struct Told {
    std::string text;
    bool error = true;
};
[[nodiscard]] Told call(mcp::Endpoint& endpoint, const std::string& tool, const std::string& arguments = "{}") {
    mcp::HttpRequest request{.method = "POST",
                             .target = "/mcp",
                             .body = R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")" + tool + R"(","arguments":)" + arguments + "}}"};
    request.headers.emplace_back("Content-Type", "application/json");
    const auto response = endpoint.handle(request);
    Told told;
    const auto parsed = json5::parse(response.body);
    if (!parsed.ok()) return told;
    const auto* result = parsed.value->find("result");
    const auto* content = result ? result->find("content") : nullptr;
    if (!content || !content->is_array() || content->items.empty()) return told;
    if (const auto* text = content->items[0].find("text"); text && text->is_string()) told.text = text->string;
    const auto* failed = result->find("isError");
    told.error = failed && failed->is_boolean() && failed->boolean;
    return told;
}

// The catalogue's state (the consist_catalog tool), what is given set first.
[[nodiscard]] json5::Value catalogue(mcp::Endpoint& endpoint, const std::string& arguments = "{}") {
    const auto told = call(endpoint, "consist_catalog", arguments);
    auto parsed = json5::parse(told.text);
    return !told.error && parsed.ok() ? *parsed.value : json5::Value{};
}

[[nodiscard]] const json5::Value* member(const json5::Value& value, const std::initializer_list<std::string_view> keys) {
    const json5::Value* v = &value;
    for (const auto key : keys) {
        if (!v || !v->is_object()) return nullptr;
        v = v->find(key);
    }
    return v;
}

[[nodiscard]] double number(const json5::Value& value, const std::initializer_list<std::string_view> keys) {
    const auto* v = member(value, keys);
    return v && v->is_number() ? v->number : -1.0;
}

[[nodiscard]] bool flag(const json5::Value& value, const std::initializer_list<std::string_view> keys) {
    const auto* v = member(value, keys);
    return v && v->is_boolean() && v->boolean;
}

// The first cards found, by their cars' names; the cars taken lately.
[[nodiscard]] std::string first_cards(const json5::Value& state) {
    std::string out;
    if (const auto* first = member(state, {"first"}); first && first->is_array())
        for (const auto& card : first->items)
            if (const auto* car = card.find("car"); car && car->is_string()) out += (out.empty() ? "" : " ") + car->string;
    return out;
}

[[nodiscard]] std::string taken_lately(const json5::Value& state) {
    std::string out;
    if (const auto* recent = member(state, {"recent"}); recent && recent->is_array())
        for (const auto& car : recent->items)
            if (car.is_string()) out += (out.empty() ? "" : " ") + car.string;
    return out;
}

// The catalogue's cards once its cars' files are read (in the background:
// within a moment).
[[nodiscard]] json5::Value catalogue_read(Ui& ui, mcp::Endpoint& endpoint, const double cars) {
    json5::Value state;
    for (int i = 0; i < 400; ++i) {
        ui.step();
        state = catalogue(endpoint);
        if (!flag(state, {"reading"}) && number(state, {"found"}) == cars) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return state;
}

// What the last frame drew over all the windows (a dragged car's label):
// how much of it.
[[nodiscard]] int label_drawn() {
    return ImGui::GetForegroundDrawList(ImGui::GetMainViewport())->VtxBuffer.Size;
}

// An item of `id` between two rows of a window: a point the mouse is over
// it at.
[[nodiscard]] std::optional<ImVec2> find_item(Ui& ui, const ImGuiWindow* window, const ImGuiID id, const float top, const float bottom) {
    if (!window) return std::nullopt;
    for (float y = top + 3.0f; y < bottom; y += 5.0f) {
        for (float x = window->InnerRect.Min.x + 6.0f; x < window->InnerRect.Max.x; x += 12.0f) {
            ui.move({x, y});
            ui.step();
            if (over(id)) return ImVec2{x, y};
        }
    }
    return std::nullopt;
}

// The chosen cars let go at a joint come together there, wherever they
// stood and whichever of them was held (ConsistModel::move_chosen_to_joint):
// every group of five cars, each of its cars the one held, every joint.
void groups_to_joints(const openrts::core::Vfs& vfs) {
    const std::string text = "Train ( TrainCfg ( \"g\" Engine ( UiD ( 0 ) EngineData ( vl Loco ) ) Wagon ( UiD ( 1 ) WagonData ( a Wag ) ) "
                             "Wagon ( UiD ( 2 ) WagonData ( b Wag ) ) Wagon ( UiD ( 3 ) WagonData ( c Wag ) ) Wagon ( UiD ( 4 ) WagonData ( d Wag ) ) ) )";
    const std::vector<std::string> start = {"vl", "a", "b", "c", "d"};
    const auto said = [](const std::vector<std::string>& cars) {
        std::string out;
        for (const auto& car : cars) out += (out.empty() ? "" : " ") + car;
        return out;
    };
    int drops = 0, steps = 0, wrong = 0;
    std::string first_wrong;
    for (unsigned mask = 1; mask < 32; ++mask) {
        std::vector<std::size_t> group;
        std::string group_said;
        for (std::size_t i = 0; i < start.size(); ++i) {
            if (!(mask & (1u << i))) continue;
            group.push_back(i);
            group_said += (group_said.empty() ? "" : " ") + std::to_string(i);
        }
        for (const auto held : group) {
            for (std::size_t joint = 0; joint <= start.size(); ++joint) {
                editor::ConsistModel model;
                editor::UndoStack undo;
                model.set_vfs(&vfs);
                model.set_undo(&undo);
                bool ok = model.open_bytes(text, "memory").empty();
                model.choose_cars(group, held);
                // The others ahead of the joint, the group, the others behind it.
                std::vector<std::string> expected;
                std::size_t ahead = 0;
                for (std::size_t i = 0; i < joint; ++i) {
                    if (mask & (1u << i)) continue;
                    expected.push_back(start[i]);
                    ++ahead;
                }
                std::string expected_chosen;
                std::size_t expected_held = 0;
                for (std::size_t k = 0; k < group.size(); ++k) {
                    expected.push_back(start[group[k]]);
                    expected_chosen += (expected_chosen.empty() ? "" : " ") + std::to_string(ahead + k);
                    if (group[k] == held) expected_held = ahead + k;
                }
                for (std::size_t i = joint; i < start.size(); ++i)
                    if (!(mask & (1u << i))) expected.push_back(start[i]);
                const bool moves = expected != start;
                const auto there = [&] { return names(model) == said(expected) && chosen(model) == expected_chosen && model.chosen() == expected_held; };
                ok = ok && model.move_chosen_to_joint(joint).empty() && there() && undo.size() == (moves ? 1u : 0u);
                if (moves) {
                    // Undone: as they stood, the same cars chosen; done again: together.
                    ok = ok && undo.undo() && model.document().bytes() == text && chosen(model) == group_said && model.chosen() == held;
                    ok = ok && undo.redo() && there();
                    ++steps;
                }
                ++drops;
                if (!ok && wrong++ == 0)
                    first_wrong = "cars " + group_said + " held by " + std::to_string(held) + " to joint " + std::to_string(joint) + ": " + names(model) + ", chosen " + chosen(model) +
                                  ", wanted " + said(expected) + ", chosen " + expected_chosen;
            }
        }
    }
    check(wrong == 0, "the chosen cars come together at the joint they are let go at: " + std::to_string(wrong) + " of " + std::to_string(drops) + " wrong; the first: " + first_wrong);
    check(drops == 480 && steps == 340, "every group of five cars, each of its cars held, to every joint: " + std::to_string(drops) + " drops, " + std::to_string(steps) + " steps");
    std::cout << "groups to joints: " << drops << " drops, " << steps << " of them a step\n";
    // No such joint: refused, nothing done.
    editor::ConsistModel model;
    model.set_vfs(&vfs);
    check(model.open_bytes(text, "memory").empty() && !model.move_chosen_to_joint(start.size() + 1).empty() && model.document().bytes() == text, "a joint past the train's end: refused");
}

// A car's file put where there was none, and another length in one, under
// the open consist: the train the picture is asked to draw is made again
// from them, the consist as it was.
void files_checks(const std::shared_ptr<openrts::core::Vfs>&, const std::filesystem::path& root) {
    const auto game = root / "game_files";
    const auto set = game / "TRAINS" / "TRAINSET";
    write(set / "Loco" / "vl.eng", wagon("Engine") + " Engine ( vl Type ( Electric ) )");
    write(set / "Wag" / "a.wag", wagon("Freight"));
    write(set / "Wag" / "box.s", "shape");
    write(set / "Loco" / "box.s", "shape");
    auto vfs = std::make_shared<openrts::core::Vfs>();
    vfs->mount_directory(game);
    vfs->build_index();

    Ui ui;
    // What the viewer is asked to draw: the train as of the last call.
    struct Asked {
        int calls = 0;
        std::uint64_t key = 0, revision = 0;
        std::vector<std::pair<bool, float>> cars; // read, its length
    } asked;
    ui.bridge.consist_view = [&asked](const editor::ConsistViewAsk& ask) {
        ++asked.calls;
        asked.cars.clear();
        if (ask.scene) {
            asked.key = ask.scene->key;
            asked.revision = ask.scene->revision;
            for (const auto& car : ask.scene->cars) asked.cars.emplace_back(car.read, car.length);
        }
        return editor::ConsistViewShown{};
    };
    ui.frame = {.vfs = vfs.get(), .held = vfs, .bridge = &ui.bridge, .installation = game, .user_data = root / "user_files", .undo = &ui.undo};
    auto& model = ui.window.model();
    ui.window.open_window();
    ui.step();
    const std::string text = "Train ( TrainCfg ( \"f\" Engine ( UiD ( 0 ) EngineData ( vl Loco ) ) Wagon ( UiD ( 1 ) WagonData ( a Wag ) ) "
                             "Wagon ( UiD ( 2 ) WagonData ( late Wag ) ) ) )";
    check(model.open_bytes(text, "memory").empty(), "a consist with a car whose file is not there");
    ui.step(4);
    check(asked.calls > 0 && asked.cars.size() == 3 && asked.cars[1].first && !asked.cars[2].first, "the picture is asked for: its third car's file is not there");
    if (asked.cars.size() != 3) return;
    const auto key = asked.key;
    const auto revision = model.revision();
    // Put there (a mod installed, an archive unpacked): the files are published anew.
    write(set / "Wag" / "late.wag", wagon("Freight", 21));
    vfs->rescan_all();
    ui.step(3);
    check(model.revision() == revision && asked.revision == revision, "the consist is as it was");
    check(asked.key != key && asked.cars.size() == 3 && asked.cars[2].first && std::abs(asked.cars[2].second - 21.0f) < 0.01f,
          "the car's file put there: the picture's train is made again with it: read " + std::to_string(asked.cars[2].first) + ", " + std::to_string(asked.cars[2].second) + " m");
    // Another length in a car's file.
    const auto with_car = asked.key;
    write(set / "Wag" / "a.wag", wagon("Freight", 18));
    vfs->rescan_all();
    ui.step(3);
    check(asked.key != with_car && asked.cars.size() == 3 && std::abs(asked.cars[1].second - 18.0f) < 0.01f,
          "another length in a car's file: the picture's train with it: " + std::to_string(asked.cars[1].second) + " m");
    // Published anew with nothing changed (the look round every few minutes): the same train.
    const auto with_length = asked.key;
    vfs->rescan_all();
    ui.step(3);
    check(asked.key == with_length && model.revision() == revision, "the files looked at again, none changed: the same train");
}

// The cars taken lately: while their section is open its cards keep their
// places, so a card double clicked again is the same car again. The
// section's own button, or the section opened anew, puts the latest first.
void recent_checks(const std::shared_ptr<openrts::core::Vfs>& vfs, const std::filesystem::path& root) {
    Ui ui;
    ui.frame = {.vfs = vfs.get(), .held = vfs, .bridge = &ui.bridge, .installation = root / "game", .user_data = root / "user_recent", .undo = &ui.undo};
    mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0.0.0", .instructions = "test"}, "", 0);
    ui.window.add_tools(endpoint);
    auto& model = ui.window.model();
    ui.window.open_window();
    ui.step();
    check(model.open_bytes("Train ( TrainCfg ( \"r\" Engine ( UiD ( 0 ) EngineData ( vl Loco ) ) ) )", "memory").empty(), "a consist of one car");
    ui.step(4);
    auto state = catalogue_read(ui, endpoint, 5.0);
    check(first_cards(state) == "vl a b c d", "the catalogue's cards: " + first_cards(state));
    // Three cars taken as a double click on their cards takes them: a, b, c.
    for (const int card : {1, 2, 3}) {
        const auto told = call(endpoint, "consist_catalog_take", "{\"card\":" + std::to_string(card) + "}");
        check(!told.error, "a card taken through MCP: " + told.text);
        ui.step(2);
    }
    check(names(model) == "vl a b c" && ui.undo.size() == 3, "three cars taken: " + names(model));
    state = catalogue(endpoint, R"({"section":"recent"})");
    check(first_cards(state) == "c b a", "the cars taken lately, the latest first: " + first_cards(state));
    ui.step(3);

    // The third card (a's; the catalogue's cards are vl, a, b, c, d).
    auto* well = window_named("##stock_cards");
    check(well != nullptr, "the cards' well");
    if (!well) return;
    const auto card_of = [&](const int index) { return ImHashStr("##card", 0, ImHashData(&index, sizeof index, well->ID)); };
    std::optional<ImVec2> third;
    for (float x = well->InnerRect.Min.x + 20.0f; x < well->InnerRect.Max.x - 20.0f && !third; x += 50.0f)
        if (const auto found = rows_of(ui, well, card_of(1), x)) third = ImVec2{x, 0.5f * (found->first + found->second)};
    check(third.has_value(), "the third card of the cars taken lately");
    if (!third) return;
    const auto double_click = [&] {
        ui.step(24);
        ui.click(*third);
        ui.click(*third);
        ui.step(2);
        return model.cars().back().name;
    };
    std::string taken;
    for (int i = 0; i < 4; ++i) taken += (taken.empty() ? "" : " ") + double_click();
    check(taken == "a a a a" && ui.undo.size() == 7, "the same card double clicked four times takes the same car four times: " + taken);
    state = catalogue(endpoint);
    check(first_cards(state) == "c b a" && taken_lately(state) == "Wag/a Wag/c Wag/b",
          "the cards keep their places while the section is open: " + first_cards(state) + "; taken lately: " + taken_lately(state));

    // The section's own button once more: the latest first, as they are now.
    if (const auto* stock = pane_named("##stock")) {
        const auto button = find_item(ui, stock, ImHashStr("Recent##stock", 0, stock->ID), stock->InnerRect.Min.y, well->Pos.y);
        check(button.has_value(), "the section's button");
        if (button) {
            ui.step(24);
            ui.click(*button);
            ui.step(2);
        }
        state = catalogue(endpoint);
        check(first_cards(state) == "a c b", "the section's button once more: the latest first: " + first_cards(state));
    } else {
        check(false, "the catalogue's pane");
    }
    // The third card is b's now, and stays b's.
    taken.clear();
    for (int i = 0; i < 2; ++i) taken += (taken.empty() ? "" : " ") + double_click();
    state = catalogue(endpoint);
    check(taken == "b b" && first_cards(state) == "a c b", "the third card twice more: " + taken + "; shown: " + first_cards(state));
    // Another section and back: the latest first.
    (void)catalogue(endpoint, R"({"section":"all"})");
    ui.step(2);
    state = catalogue(endpoint, R"({"section":"recent"})");
    check(first_cards(state) == "b a c", "the section opened anew: the latest first: " + first_cards(state));
    ui.step(2);
}

// The catalogue's pane as the window gets short, with one card in a row
// (a window narrow from the start) and with two: a whole row of cards is
// shown and the buttons under the cards stay in view. First the words
// about the chosen car go, then the sections come into one row that runs
// sideways, then the cards' pictures get smaller. The pane itself never
// scrolls: a window with no room even so scrolls as a whole.
void layout_checks(const std::shared_ptr<openrts::core::Vfs>& vfs, const std::filesystem::path& root, const float wide) {
    Ui ui;
    ui.display = {wide, 900.0f};
    ui.frame = {.vfs = vfs.get(), .held = vfs, .bridge = &ui.bridge, .installation = root / "game", .user_data = root / "user_layout", .undo = &ui.undo};
    mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0.0.0", .instructions = "test"}, "", 0);
    ui.window.add_tools(endpoint);
    auto& model = ui.window.model();
    ui.window.open_window();
    ui.step();
    check(model.open_bytes("Train ( TrainCfg ( \"l\" Engine ( UiD ( 0 ) EngineData ( vl Loco ) ) ) )", "memory").empty(), "a consist of one car");
    ui.step(4);
    auto state = catalogue_read(ui, endpoint, 5.0);
    // A car chosen: the words under the cards are about it, the buttons work.
    state = catalogue(endpoint, R"({"choose":1})");
    check(member(state, {"chosen", "car"}) != nullptr, "a card chosen");
    ui.step(3);
    const std::string across = std::to_string(static_cast<int>(wide)) + " px";
    check(number(state, {"columns"}) == (wide < 1200.0f ? 1.0 : 2.0), "the cards in a row in a window " + across + " wide: " + std::to_string(number(state, {"columns"})));

    int in_rows = 0, no_words = 0, in_row = 0, lower = 0, scrolls = 0;
    std::optional<float> tight; // the shortest window that does not scroll
    std::string seen;
    for (float tall = 900.0f; tall >= 200.0f; tall -= 10.0f) {
        ui.display = {wide, tall};
        ui.step(4);
        const auto* stock = pane_named("##stock");
        const auto* well = window_named("##stock_cards");
        const auto* whole = ImGui::FindWindowByName("###editor_consist");
        const std::string at = std::to_string(static_cast<int>(wide)) + "x" + std::to_string(static_cast<int>(tall));
        if (!stock || !well || !whole) {
            check(false, "the catalogue's pane at " + at);
            break;
        }
        state = catalogue(endpoint);
        const auto row = static_cast<float>(number(state, {"layout", "row"})), well_tall = static_cast<float>(number(state, {"layout", "well"}));
        const auto pictures_lower = static_cast<float>(number(state, {"layout", "pictures_lower"})), least = static_cast<float>(number(state, {"layout", "least"}));
        const bool one_row = flag(state, {"layout", "sections_in_row"}), words = flag(state, {"layout", "words"});
        check(flag(state, {"layout", "shown"}) && row > 0.0f && well_tall >= row && well->Size.y >= row,
              "a whole row of cards is shown at " + at + ": the well " + std::to_string(well->Size.y) + " px, a row " + std::to_string(row) + " px");
        check((window_named("##stock_sections") != nullptr) == one_row, "the sections' own row is there when they are laid in one, at " + at);
        // What gives way comes in its order.
        check((!one_row || !words || pictures_lower == 0.0f) && (pictures_lower == 0.0f || one_row), "the words go first, then the sections' rows, then the pictures' height, at " + at);
        // All of the pane in the pane; in the window too unless the window itself is too short.
        check(stock->ScrollMax.y <= 0.0f, "the catalogue's pane does not scroll by itself at " + at + ": " + std::to_string(stock->ScrollMax.y) + " px over");
        check(least > 0.0f && stock->Size.y >= least, "the pane is no shorter than the catalogue needs at " + at + ": " + std::to_string(stock->Size.y) + " px, " + std::to_string(least) + " needed");
        if (whole->ScrollMax.y <= 0.0f) {
            tight = tall;
            if (pictures_lower > 0.0f) {
                ++lower;
                seen += 'p';
            } else if (one_row) {
                ++in_row;
                seen += '1';
            } else if (!words) {
                ++no_words;
                seen += 'n';
            } else {
                ++in_rows;
                seen += 'w';
            }
        } else {
            // No room for it all: what can give way has, all of it.
            check(one_row && !words && pictures_lower > 0.0f && well_tall < row + 2.0f, "a window too short for it all: what can give way has, at " + at);
            ++scrolls;
            seen += '-';
        }
    }
    std::cout << "the pane in a window " << across << " wide, from 900 px tall down by 10 (w: with the words, n: none, 1: the sections in a row, p: the pictures lower, -: the window scrolls): " << seen
              << '\n';
    check(in_rows > 0 && no_words > 0 && in_row > 0 && lower > 0 && scrolls > 0,
          "each way the pane is laid is met as the window gets short: " + std::to_string(in_rows) + " with the words, " + std::to_string(no_words) + " with none, " +
              std::to_string(in_row) + " with the sections in a row, " + std::to_string(lower) + " with the pictures lower, " + std::to_string(scrolls) + " with the window scrolling");
    check(tight.has_value(), "a window that does not scroll");
    if (tight) {
        // The shortest such window: the sections in one row, the buttons under the cards under the mouse.
        ui.display = {wide, *tight};
        ui.step(4);
        state = catalogue(endpoint);
        const auto* stock = pane_named("##stock");
        const auto* well = window_named("##stock_cards");
        check(flag(state, {"layout", "sections_in_row"}), "the shortest window that does not scroll (" + std::to_string(static_cast<int>(*tight)) + " px) has the sections in one row");
        if (stock && well) {
            for (const char* label : {"###Add to the end", "###Put before the chosen car"})
                check(find_item(ui, stock, ImHashStr(label, 0, stock->ID), well->Pos.y + well->Size.y, stock->InnerRect.Max.y).has_value(),
                      std::string("the button under the cards is in view in a short pane: ") + (label + 3));
        }
    }

    // The sections' row in a window that has to scroll: the wheel over the
    // row runs it and nothing else; its arrow runs it back; a section turned
    // on elsewhere is brought into view.
    ui.display = {wide, 200.0f};
    ui.step(4);
    auto* stock = pane_named("##stock");
    auto* strip = window_named("##stock_sections");
    const auto* whole = ImGui::FindWindowByName("###editor_consist");
    check(stock && strip && whole && strip->ScrollMax.x > 0.0f && stock->ScrollMax.y <= 0.0f && whole->ScrollMax.y > 0.0f, "the sections' row shows a part of them, the window scrolls");
    if (!stock || !strip || !whole || strip->ScrollMax.x <= 0.0f) return;
    const ImVec2 on{0.5f * (strip->InnerRect.Min.x + strip->InnerRect.Max.x), 0.5f * (strip->InnerRect.Min.y + strip->InnerRect.Max.y)};
    ui.move(on);
    ui.wheel(-1.0f);
    check(strip->Scroll.x > 0.0f && stock->Scroll.y == 0.0f && whole->Scroll.y == 0.0f,
          "the wheel over the sections' row runs it, the pane and the window stay: the row at " + std::to_string(strip->Scroll.x) + ", the pane at " + std::to_string(stock->Scroll.y) +
              ", the window at " + std::to_string(whole->Scroll.y));
    const float run = strip->Scroll.x;
    ui.step(24);
    ui.click({strip->Pos.x + 4.0f, on.y});
    ui.step(2);
    check(strip->Scroll.x < run, "the arrow at the row's start runs it back: " + std::to_string(strip->Scroll.x) + ", was " + std::to_string(run));
    (void)catalogue(endpoint, R"({"section":"recent"})");
    ui.step(3);
    check(strip->Scroll.x >= strip->ScrollMax.x - 0.5f, "a section turned on elsewhere is brought into the row's view: " + std::to_string(strip->Scroll.x) + " of " + std::to_string(strip->ScrollMax.x));
    (void)catalogue(endpoint, R"({"section":"all"})");
    ui.step(3);
    check(strip->Scroll.x <= 0.5f, "and the first one: " + std::to_string(strip->Scroll.x));
}

void layout_narrow_checks(const std::shared_ptr<openrts::core::Vfs>& vfs, const std::filesystem::path& root) {
    layout_checks(vfs, root, 1100.0f);
}

void layout_wide_checks(const std::shared_ptr<openrts::core::Vfs>& vfs, const std::filesystem::path& root) {
    layout_checks(vfs, root, 1600.0f);
}

} // namespace

int main() {
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::english);
    const auto root = std::filesystem::temp_directory_path() / "openrts_consist_views_test";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    const auto set = root / "game" / "TRAINS" / "TRAINSET";
    write(set / "Loco" / "vl.eng", wagon("Engine") + " Engine ( vl Type ( Electric ) )");
    for (const char* name : {"a", "b", "c", "d"}) write(set / "Wag" / (std::string(name) + ".wag"), wagon("Freight"));
    write(set / "Wag" / "box.s", "shape");
    write(set / "Loco" / "box.s", "shape");
    auto vfs = std::make_shared<openrts::core::Vfs>();
    vfs->mount_directory(root / "game");
    vfs->build_index();

    groups_to_joints(*vfs);

    begin_imgui();
    {
        Ui ui;
        ui.frame = {.vfs = vfs.get(), .held = vfs, .bridge = &ui.bridge, .installation = root / "game", .user_data = root / "user", .undo = &ui.undo};
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0.0.0", .instructions = "test"}, "", 0);
        ui.window.add_tools(endpoint);
        auto& model = ui.window.model();
        ui.window.open_window();
        ui.step();
        const std::string text = "Train ( TrainCfg ( \"w\" Engine ( UiD ( 0 ) EngineData ( vl Loco ) ) Wagon ( UiD ( 1 ) WagonData ( a Wag ) ) "
                                 "Wagon ( UiD ( 2 ) WagonData ( d Wag ) ) Wagon ( UiD ( 3 ) WagonData ( c Wag ) ) ) )";
        check(model.open_bytes(text, "memory").empty() && names(model) == "vl a d c", "four cars: " + names(model));
        ui.step(4);

        // The picture: the item under the mouse down the consist's pane.
        auto* pane = consist_pane();
        check(pane != nullptr, "the consist's pane");
        if (!pane) return 1;
        const auto train = ImHashStr("##train", 0, pane->ID);
        const float middle = 0.5f * (pane->InnerRect.Min.x + pane->InnerRect.Max.x);
        const auto rows = rows_of(ui, pane, train, middle);
        check(rows.has_value(), "the train's picture");
        if (!rows) return 1;
        const float left = pane->InnerRect.Min.x, right = pane->InnerRect.Max.x;
        // The cars' bodies: over the rails and the numbers under them.
        const float y = rows->second - 2.5f * ImGui::GetFontSize();
        check(y > rows->first, "the picture is taller than its ground");
        const auto at = [&](const Across& car, const float part) { return ImVec2{car.at(part), y}; };

        // A click chooses the car there; all four stand in the picture, the
        // head on the left.
        auto cars = cars_across(ui, left, right, y);
        bool all = true, in_order = true;
        for (std::size_t i = 0; i < cars.size(); ++i) {
            all = all && cars[i].found;
            in_order = in_order && (i == 0 || cars[i - 1].last < cars[i].first);
        }
        check(all && in_order, "a click chooses each of the four cars, the head on the left");
        if (!all) return 1;
        const float tall = rows->second - rows->first, wide = cars[1].last - cars[1].first;
        const auto tall_now = [&] {
            const auto now = rows_of(ui, pane, train, middle);
            return now ? now->second - now->first : 0.0f;
        };

        // With Ctrl another too, with Shift all up to it: as the table's rows.
        ui.step(24);
        ui.click(at(cars[2], 0.5f));
        check(chosen(model) == "2", "a click: that car: " + chosen(model));
        ui.hold(ImGuiMod_Ctrl, true);
        ui.click(at(cars[0], 0.5f));
        ui.hold(ImGuiMod_Ctrl, false);
        check(chosen(model) == "0 2" && model.chosen() == 0, "Ctrl: that car too: " + chosen(model));
        ui.hold(ImGuiMod_Shift, true);
        ui.click(at(cars[3], 0.5f));
        ui.hold(ImGuiMod_Shift, false);
        check(chosen(model) == "0 1 2 3" && model.chosen() == 3, "Shift: all up to it: " + chosen(model));
        check(ui.undo.size() == 0, "choosing is no step of the undo");

        // A car dragged: to the joint it is let go at, one step.
        ui.click(at(cars[1], 0.5f));
        ui.drag(at(cars[1], 0.5f), at(cars[2], 0.75f));
        check(names(model) == "vl d a c" && ui.undo.size() == 1, "dragged onto the next car's rear half: behind it: " + names(model));
        ui.drag(at(cars[3], 0.5f), at(cars[0], 0.25f));
        check(names(model) == "c vl d a" && ui.undo.size() == 2, "dragged onto the head's front half: before it: " + names(model));
        ui.drag(at(cars[1], 0.4f), at(cars[1], 0.7f));
        check(names(model) == "c vl d a" && ui.undo.size() == 2, "let go on itself: nothing: " + names(model));
        check(tall_now() == tall, "the picture is as tall as it was: " + std::to_string(tall_now()) + " px, was " + std::to_string(tall));

        // The chosen cars dragged together.
        ui.step(24);
        ui.click(at(cars[1], 0.5f));
        ui.hold(ImGuiMod_Shift, true);
        ui.click(at(cars[2], 0.5f));
        ui.hold(ImGuiMod_Shift, false);
        check(chosen(model) == "1 2", "two chosen: " + chosen(model));
        ui.drag(at(cars[2], 0.5f), at(cars[3], 0.75f));
        check(names(model) == "c a vl d" && ui.undo.size() == 3 && model.selection().size() == 2, "the two dragged behind the last: " + names(model) + ", chosen " + chosen(model));

        // Two chosen apart, held by one and let go beside it: the other
        // comes to it, together at that joint.
        ui.step(24);
        ui.click(at(cars[1], 0.5f));
        ui.hold(ImGuiMod_Ctrl, true);
        ui.click(at(cars[3], 0.5f));
        ui.hold(ImGuiMod_Ctrl, false);
        check(chosen(model) == "1 3" && model.chosen() == 3, "two chosen apart: " + chosen(model));
        ui.drag(at(cars[3], 0.6f), at(cars[3], 0.2f));
        check(names(model) == "c vl a d" && chosen(model) == "2 3" && ui.undo.size() == 4,
              "two chosen apart let go beside the one held: together there: " + names(model) + ", chosen " + chosen(model));

        // A car held in the picture when the window goes (rolled up here;
        // shut, or behind another's tab): held no more when it is back, no
        // label follows the mouse. And a card asked for through MCP while
        // the window is not drawn is not kept for when it is.
        ui.step(30);
        ui.move(at(cars[0], 0.5f));
        ui.button(0, true);
        for (int i = 1; i <= 4; ++i) ui.move({at(cars[0], 0.5f).x + 5.0f * static_cast<float>(i), y});
        check(label_drawn() > 0, "a car dragged: its label by the mouse");
        ImGui::SetWindowCollapsed("###editor_consist", true);
        ui.step(2);
        ui.button(0, false);
        const auto refused = call(endpoint, "consist_catalog_take", R"({"card":0})");
        check(refused.error, "a card taken through MCP while the window is rolled up: refused: " + refused.text);
        ImGui::SetWindowCollapsed("###editor_consist", false);
        ui.step(3);
        check(label_drawn() == 0, "the window back: no car is held, no label follows the mouse");
        check(names(model) == "c vl a d" && ui.undo.size() == 4, "and nothing moved or taken: " + names(model));

        // The right button: the cars' menu for that car.
        ui.step(24);
        ui.click(at(cars[0], 0.5f), 1);
        check(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1 && chosen(model) == "0", "the right button: the menu for that car: " + chosen(model));
        // A press beside the train closes it and does nothing else.
        ui.click({left + 20.0f, y});
        check(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0 && names(model) == "c vl a d", "a click beside the train closes the menu");

        // A card of the catalogue: double clicked, to the train's end;
        // dragged, to the joint under the mouse. The catalogue reads the
        // cars' files in the background: its cards come within a moment.
        const int third = 2; // vl, a, b
        std::optional<ImVec2> card;
        for (int i = 0; i < 400 && !card; ++i) {
            if (auto* stock = window_named("##stock_cards")) {
                const float x = stock->InnerRect.Min.x + 40.0f;
                if (const auto found = rows_of(ui, stock, ImHashStr("##card", 0, ImHashData(&third, sizeof third, stock->ID)), x)) card = ImVec2{x, 0.5f * (found->first + found->second)};
            }
            if (!card) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        check(card.has_value(), "a car's card");
        if (card) {
            ui.step(24);
            ui.click(*card);
            ui.click(*card);
            check(names(model) == "c vl a d b" && ui.undo.size() == 5, "a card double clicked: to the train's end: " + names(model));
            cars = cars_across(ui, left, right, y);
            if (cars[0].found) {
                ui.drag(*card, at(cars[0], 0.75f));
                check(names(model) == "c b vl a d b" && ui.undo.size() == 6, "a card dragged onto the head's rear half: behind it: " + names(model));
            } else {
                check(false, "the head in the picture after the card");
            }
        }
        check(tall_now() == tall, "the picture is as tall with more cars: " + std::to_string(tall_now()) + " px, was " + std::to_string(tall));

        // The wheel zooms about the mouse: the car under it stays there and
        // grows over what lay beside it. The picture's own button takes the
        // zoom back to what it is by itself.
        cars = cars_across(ui, left, right, y);
        all = true;
        for (const auto& car : cars) all = all && car.found;
        check(all, "all the cars in the picture before the zoom");
        if (all) {
            const std::size_t steps = ui.undo.size();
            const ImVec2 on_second = at(cars[1], 0.5f), was_third = {cars[2].first + 4.0f, y};
            check(car_clicked(ui, was_third) == std::optional<std::size_t>{2}, "beside the second car lies the third");
            ui.move(on_second);
            ui.wheel(3.0f);
            ui.step(24);
            ui.click(on_second);
            check(chosen(model) == "1", "zoomed in: the car under the mouse stays under it: " + chosen(model));
            ui.step(24);
            ui.click(was_third);
            check(chosen(model) == "1", "zoomed in: it grew over where the next one lay: " + chosen(model));
            check(tall_now() > tall, "zoomed in: the picture is taller: " + std::to_string(tall_now()) + " px, was " + std::to_string(tall));
            const auto whole = ImHashStr("Whole train##side_zoom", 0, pane->ID);
            std::optional<ImVec2> button;
            // The picture's buttons stand in the row of the title over it.
            const float row = rows->first - ImGui::GetStyle().ItemSpacing.y - 0.5f * ImGui::GetFontSize();
            for (float x = right - 4.0f; x > left && !button; x -= 6.0f) {
                ui.move({x, row});
                ui.step();
                if (over(whole)) button = ImVec2{x, row};
            }
            check(button.has_value(), "the picture's button: the whole train");
            if (button) {
                ui.step(24);
                ui.click(*button);
                ui.step(2);
                cars = cars_across(ui, left, right, y);
                all = true;
                for (const auto& car : cars) all = all && car.found;
                const float now = cars[1].last - cars[1].first;
                check(all && now >= wide - 9.5f && now <= wide + 9.5f && tall_now() == tall,
                      "the button: the whole train as large as by itself: a car " + std::to_string(now) + " px, was " + std::to_string(wide));
            }
            check(ui.undo.size() == steps, "the zoom is no step of the undo");
        }

        while (ui.undo.can_undo()) check(ui.undo.undo(), "undo");
        check(model.document().bytes() == text, "all undone: byte for byte");
        ui.step(2);
    }
    ImGui::DestroyContext();
    for (const auto checks : {files_checks, recent_checks, layout_narrow_checks, layout_wide_checks}) {
        begin_imgui();
        checks(vfs, root);
        ImGui::DestroyContext();
    }
    std::filesystem::remove_all(root, error);
    if (failures == 0) std::cout << "consist_views_test: ok\n";
    return failures == 0 ? 0 : 1;
}
