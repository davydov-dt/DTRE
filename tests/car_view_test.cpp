// The car editor's mode (docs/car-editor.md) in an ImGui of the test's own,
// with no window and no graphics: a car opened, its tree in the Hierarchy,
// the picture asked for in the Studio; a click on a part in the picture
// chooses it in the tree and the other way round; the eye, the cab, the
// see-through body; a part's data in the Inspector; the car read again when
// the project changes it, the choice kept; a lamp and the car's second model
// moved and turned by the gizmo and by their numbers; a model dragged onto
// the car from "Assets" stands there on a point of its own. The game's files
// stay as they were.

#include "assets_window.hpp"
#include "car_panel.hpp"
#include "car_test_files.hpp"
#include "car_view.hpp"
#include "test_temp.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/car_eye.hpp>
#include <openrts/editor/undo.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>
#include <ImGuizmo.h>

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace editor = openrts::editor;
namespace json5 = openrts::core::json5;
namespace look = openrts::ui::look;
namespace fs = std::filesystem;
using Shown = editor::CarViewAsk::Shown;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

std::map<std::string, std::string> tree_of(const fs::path& root) {
    std::map<std::string, std::string> out;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file()) continue;
        std::ifstream input(entry.path(), std::ios::binary);
        out[openrts::core::path_text(entry.path())] = std::string(std::istreambuf_iterator<char>(input), {});
    }
    return out;
}

struct Ui {
    editor::CarDataModel data;
    editor::CarPanel panel;
    editor::CarView view;
    editor::UndoStack undo;
    editor::Bridge bridge;
    std::shared_ptr<openrts::core::Vfs> vfs;
    // The picture last asked for, where it stood in the window.
    editor::CarViewAsk ask;
    std::vector<std::int32_t> outlined, gear;
    std::vector<editor::ConsistSceneCar> cars;
    ImVec2 at{}, size{};
    float yaw = 0.0f, pitch = 0.0f, distance = 0.0f;
    int asked = 0, closed = 0;
    editor::Tool tool = editor::Tool::select;
    editor::Snapping snap;
    std::string asset; // what the button "asset" gives to a drag, as "Assets" does ("" no button)
    std::string route;

    Ui() {
        bridge.consist_view = [this](const editor::ConsistViewAsk& wanted) {
            check(wanted.kind == editor::ConsistViewAsk::Kind::car && wanted.car && wanted.scene && (wanted.scene->cars.size() == 1 || wanted.scene->cars.size() == 3) && wanted.car->index == wanted.scene->cars.size() / 2, "one car is asked for, or it between two such");
            ask = *wanted.car;
            cars = wanted.scene->cars;
            outlined.assign(ask.outlined.begin(), ask.outlined.end());
            gear.assign(ask.gear.begin(), ask.gear.end());
            at = ImGui::GetItemRectMin();
            size = ImGui::GetItemRectSize();
            yaw = wanted.yaw, pitch = wanted.pitch, distance = wanted.distance;
            ++asked;
            return editor::ConsistViewShown{};
        };
        bridge.car_view_close = [this] { ++closed; };
    }

    void step(const int frames = 1) {
        for (int i = 0; i < frames; ++i) {
            auto& io = ImGui::GetIO();
            io.DisplaySize = {1500.0f, 800.0f};
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            ImGuizmo::BeginFrame();
            {
                const look::Scope scope;
                data.set_vfs(vfs.get());
                panel.update({.vfs = vfs.get(), .data = &data});
                view.update({.vfs = vfs.get(), .held = vfs, .bridge = &bridge, .data = &data, .panel = &panel, .route = route, .tool = tool, .snap = &snap, .choose_tool = [this](const editor::Tool chosen) { tool = chosen; }});
                const auto place = [](const char* id, const float x, const float width) {
                    ImGui::SetWindowPos(id, {x, 0.0f});
                    ImGui::SetWindowSize(id, {width, 800.0f});
                };
                place("###inspector_tree", 0.0f, 350.0f);
                place("###editor_consist_studio", 350.0f, 800.0f);
                view.draw_tree();
                view.draw_studio();
                if (!asset.empty()) {
                    ImGui::SetNextWindowPos({0.0f, 700.0f});
                    ImGui::SetNextWindowSize({120.0f, 90.0f});
                    if (ImGui::Begin("Source", nullptr, ImGuiWindowFlags_NoTitleBar)) {
                        ImGui::Button("asset", {80.0f, 50.0f});
                        if (ImGui::BeginDragDropSource()) {
                            ImGui::SetDragDropPayload("OPENRTS_ASSET", asset.data(), asset.size());
                            ImGui::EndDragDropSource();
                        }
                    }
                    ImGui::End();
                }
                if (view.item()) {
                    ImGui::SetNextWindowPos({1150.0f, 0.0f});
                    ImGui::SetNextWindowSize({350.0f, 800.0f});
                    if (ImGui::Begin("Inspector")) {
                        view.draw_part();
                        panel.draw(std::span(&*view.item(), 1));
                    }
                    ImGui::End();
                }
                panel.end_frame();
                view.end_frame();
            }
            ImGui::Render();
        }
    }
    bool read() {
        for (int i = 0; i < 600; ++i) {
            step();
            if (view.tree()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    }
    // The car is read again aside, the old tree stays till then.
    template <typename Condition>
    bool until(const Condition& condition) {
        for (int i = 0; i < 600 && !condition(); ++i) step(), std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return condition();
    }
    void move(const ImVec2 to) {
        ImGui::GetIO().AddMousePosEvent(to.x, to.y);
        step();
    }
    void click(const ImVec2 to) {
        step(30);
        move(to);
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        step();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        step(2);
    }
    void hold(const bool down) {
        ImGui::GetIO().AddMouseButtonEvent(0, down);
        step();
    }
    void key(const ImGuiKey key, const bool down) {
        ImGui::GetIO().AddKeyEvent(key, down);
        step();
    }
    // Where a point of the car is in the picture.
    [[nodiscard]] ImVec2 seen(const glm::vec3& point) const {
        const auto pixel = editor::car_eye(ask.target, yaw, pitch, distance).pixel(point, size.x, size.y);
        return pixel ? ImVec2{at.x + pixel->x, at.y + pixel->y} : ImVec2{-1.0f, -1.0f};
    }
    // Pressed there and dragged in steps to `to`.
    void drag(const ImVec2 from, const ImVec2 to, const bool let_go = true) {
        step(30);
        move(from);
        step(2);
        hold(true);
        for (int i = 1; i <= 8; ++i) move({from.x + (to.x - from.x) * static_cast<float>(i) / 8.0f, from.y + (to.y - from.y) * static_cast<float>(i) / 8.0f});
        if (let_go) hold(false), step(2);
    }
    [[nodiscard]] std::string node(const std::int32_t model, const std::int32_t index) const {
        return view.tree()->models[static_cast<std::size_t>(model)].nodes[static_cast<std::size_t>(index)].name;
    }
};

void eye() {
    // What a pixel's ray meets is seen at that pixel again; the car's right
    // is on the left from before its front.
    for (const float distance : {0.0f, 12.0f})
        for (const float yaw : {-2.5f, 0.0f, 0.7f, 3.0f}) {
            const auto at = editor::car_eye({0.3f, 2.0f, -4.0f}, yaw, 0.2f, distance);
            const auto way = at.ray(700.0f, 90.0f, 1000.0f, 600.0f);
            const auto back = at.pixel(at.from + 7.0f * way, 1000.0f, 600.0f);
            check(back && std::abs(back->x - 700.0f) < 0.05f && std::abs(back->y - 90.0f) < 0.05f, "a pixel's ray and back");
            // The gizmo's matrices show it at that pixel too.
            const auto clip = at.projection(1000.0f, 600.0f) * at.view() * glm::vec4{at.from + 7.0f * way, 1.0f};
            check(clip.w > 0.0f && std::abs((clip.x / clip.w + 1.0f) * 500.0f - 700.0f) < 0.05f && std::abs((1.0f - clip.y / clip.w) * 300.0f - 90.0f) < 0.05f, "and by the matrices");
        }
    const auto front = editor::car_eye({0.0f, 2.0f, 0.0f}, 0.0f, 0.0f, 20.0f);
    check(front.from.z > 19.0f && front.pixel({1.0f, 2.0f, 0.0f}, 1000.0f, 600.0f)->x < 500.0f, "from before the car its right side is on the left");
    check(!front.pixel({0.0f, 2.0f, 30.0f}, 1000.0f, 600.0f), "what is behind the eye is not seen");
}

// A lamp and the car's second model moved with the map's gizmo.
void places(Ui& ui, const editor::StockItem& loco) {
    using Place = openrts::formats::CarPlace;
    const editor::StockItem carrier{.folder = "Loco", .name = "carrier"};
    const auto at = [&](const editor::StockItem& item, const char* key) { return ui.data.standing(item, key)->now; };
    const auto near = [](const float a, const float b, const float apart = 0.03f) { return std::abs(a - b) < apart; };
    const auto say = [](const Place& p) { return std::to_string(p.x) + " " + std::to_string(p.y) + " " + std::to_string(p.z) + ", " + std::to_string(p.yaw) + " " + std::to_string(p.pitch) + " " + std::to_string(p.roll); };
    ui.view.open(loco);
    check(ui.read(), "the locomotive again");
    ui.view.show(Shown::outside);
    check(ui.view.chosen_lamp() == -1 && ui.view.choose("lamp:0") && ui.view.chosen_lamp() == 0, "a lamp chosen: the World burns it");
    ui.view.look_at_chosen();
    ui.step(3);
    const auto file = at(loco, "lamp:0");
    const auto steps = ui.undo.size();
    const auto from = [&](const Place& p) { return ui.seen({p.x, p.y, p.z}); };
    // The arrow along z, some way from its start.
    const auto along = [&](const Place& p, const float metres) { return ui.seen({p.x, p.y, p.z + metres}); };
    // How far along `way` from `p` the gizmo's arrow is under the pointer.
    const auto arrow = [&](const Place& p, const glm::vec3& way) {
        const auto middle = from(p);
        for (float t = 0.0f; t < 0.3f * ui.distance; t += 0.002f * ui.distance) {
            const auto there = ui.seen(glm::vec3{p.x, p.y, p.z} + way * t);
            if (std::hypot(there.x - middle.x, there.y - middle.y) < 25.0f) continue;
            ui.move(there);
            ui.step();
            if (ui.view.over_gizmo()) return t + 0.002f * ui.distance;
        }
        check(false, "an arrow under the pointer");
        return 0.0f;
    };
    float reach = 0.05f * ui.distance;

    // No tool of the gizmo: a drag there is the eye's, and moves nothing.
    const float yaw = ui.yaw;
    const auto middle = from(file);
    ui.drag({middle.x + 30.0f, middle.y}, {middle.x + 130.0f, middle.y});
    check(at(loco, "lamp:0") == file && ui.undo.size() == steps && std::abs(ui.yaw - yaw) > 0.7f, "with the arrow for choosing a drag turns the eye");
    // From beside it now. W: the map's key of moving.
    ui.move({ui.at.x + 10.0f, ui.at.y + 10.0f});
    ui.key(ImGuiKey_W, true), ui.key(ImGuiKey_W, false);
    check(ui.tool == editor::Tool::move, "W: moving");
    ui.step(2);
    const float still = ui.yaw;
    reach = arrow(file, {0.0f, 0.0f, 1.0f});
    ui.drag(along(file, reach), along(file, reach + 0.5f), false);
    const auto held = ui.view.moved();
    check(held && near(held->z, file.z + 0.5f) && near(held->x, file.x, 1e-3f) && near(held->y, file.y, 1e-3f) && at(loco, "lamp:0") == file && ui.undo.size() == steps, "while it is held nothing is taken: " + (held ? say(*held) : std::string("not moved")));
    ui.hold(false);
    ui.step(2);
    auto now = at(loco, "lamp:0");
    check(near(now.z, file.z + 0.5f) && now.x == file.x && now.y == file.y && now.yaw == file.yaw && ui.undo.size() == steps + 1 && ui.undo.undo_name() == "Moved: Glow 1" && ui.yaw == still && ui.view.chosen() == "lamp:0",
          "the arrow along the car: half a metre, one step, the eye still: " + say(now) + ", " + ui.undo.undo_name());
    ui.undo.undo();
    ui.step(2);
    check(at(loco, "lamp:0") == file && ui.data.companions().empty(), "undone: nothing is said");
    // Snapped to a step; Ctrl flips it.
    ui.snap.on = true, ui.snap.move = 0.25f;
    ui.drag(along(file, reach), along(file, reach + 0.56f));
    now = at(loco, "lamp:0");
    check(near(now.z, file.z + 0.5f, 1.5e-3f), "by steps of a quarter: " + say(now));
    ui.undo.undo();
    ui.snap.on = false;
    ui.step(2);
    // Esc while it is held: it goes back, the lamp stays chosen, the eye still.
    ui.drag(along(file, reach), along(file, reach + 0.5f), false);
    ui.view.escape();
    ui.step(2);
    ui.move(along(file, reach + 0.9f));
    check(!ui.view.moved(), "Esc: given up, the drag's rest moves nothing");
    ui.hold(false);
    ui.step(2);
    check(at(loco, "lamp:0") == file && ui.undo.size() == steps && ui.view.chosen() == "lamp:0" && ui.yaw == still, "nothing is taken");
    ui.view.escape();
    check(ui.view.chosen().empty(), "Esc again: the whole car");

    // The other lamp by a click on its point, beside the gizmo of this one.
    (void)ui.view.choose("lamp:0");
    ui.view.look_at_chosen();
    ui.move(from(file));
    for (int i = 0; i < 2; ++i) ImGui::GetIO().AddMouseWheelEvent(0.0f, -10.0f), ui.step(3);
    ui.click(from(at(loco, "lamp:1")));
    check(ui.view.chosen() == "lamp:1", "a lamp's point clicked: " + ui.view.chosen());
    // Turned: about the vertical by a ring, its place to the last digit.
    ui.view.look_at_chosen();
    ui.move({ui.at.x + 10.0f, ui.at.y + 10.0f});
    ui.key(ImGuiKey_E, true), ui.key(ImGuiKey_E, false);
    check(ui.tool == editor::Tool::rotate, "E: turning");
    ui.step(2);
    const auto beam = at(loco, "lamp:1");
    // Its ring about the vertical lies flat: the point of it nearest to the
    // eye, found by the cursor the gizmo has over it.
    const auto ring = [&](const Place& p) -> ImVec2 {
        const auto middle = from(p);
        for (float down = 5.0f; down < 200.0f; down += 2.0f) {
            ui.move({middle.x, middle.y + down});
            ui.step();
            if (ui.view.over_gizmo()) return {middle.x, middle.y + down + 2.0f};
        }
        return {-1.0f, -1.0f};
    };
    const auto grip = ring(beam);
    check(grip.x > 0.0f, "a ring under the pointer");
    ui.drag(grip, {grip.x + 60.0f, grip.y});
    now = at(loco, "lamp:1");
    check(ui.undo.size() == steps + 1 && ui.undo.undo_name() == "Turned: Beam 2" && now.x == beam.x && now.y == beam.y && now.z == beam.z && now.roll == 0.0f && !(now == beam), "a ring turns it where it stands: " + say(now));
    ui.undo.undo();
    ui.step(2);
    check(ui.data.companions().empty(), "undone");

    // Its second model, along its own axes once it is turned: the picture
    // has it there while it is held.
    ui.tool = editor::Tool::move;
    ui.view.open(carrier);
    check(ui.read() && ui.view.choose("load"), "a car with a second model");
    check(ui.data.stand(carrier, "load", {.x = 0.0f, .y = 0.0f, .z = 0.0f, .yaw = 90.0f}, "Its own load").empty(), "turned by its numbers");
    ui.view.look_at_chosen();
    ui.step(3);
    // From nearly before it (an arrow towards the eye is not shown).
    const ImVec2 corner{ui.at.x + 0.5f * ui.size.x, ui.at.y + ui.size.y - 80.0f};
    ui.drag(corner, {corner.x + (0.3f - ui.yaw) / 0.008f, corner.y});
    ui.snap.space = editor::Space::local;
    const auto load = at(carrier, "load");
    const float length = arrow({}, {1.0f, 0.0f, 0.0f});
    // Its own z is the car's x.
    const auto eye = ui.yaw;
    ui.drag(ui.seen({length, 0.0f, 0.0f}), ui.seen({length + 1.0f, 0.0f, 0.0f}), false);
    ui.step();
    check(ui.ask.moved == "load" && near(ui.ask.moved_at.x, 1.0f, 0.06f) && near(ui.ask.moved_at.z, 0.0f, 2e-3f) && ui.yaw == eye, "the picture draws it where it is held: \"" + ui.ask.moved + "\" " + say(ui.ask.moved_at));
    ui.hold(false);
    ui.step(2);
    now = at(carrier, "load");
    check(near(now.x, 1.0f, 0.06f) && near(now.z, 0.0f, 2e-3f) && now.yaw == load.yaw && ui.ask.moved.empty() && ui.view.tree()->parts[static_cast<std::size_t>(ui.view.tree()->find("load"))].low[0] < now.x - 4.9f, "moved along its own axis: " + say(now));
    ui.undo.undo(), ui.undo.undo();
    ui.step(2);
    check(ui.data.companions().empty(), "both undone: nothing is said");

    // By its numbers in the Inspector: dragged, one step when let go.
    ui.tool = editor::Tool::select;
    ui.step(3);
    ImRect field;
    if (const auto* inspector = ImGui::FindWindowByName("Inspector")) field = inspector->InnerRect;
    const auto before = ui.undo.size();
    bool found = false;
    for (float y = field.Min.y + 60.0f; // under the card's header, which folds it
          y < field.Max.y && !found; y += 8.0f) {
        ui.step(30);
        const ImVec2 row{field.Min.x + 0.55f * field.GetWidth(), y};
        ui.drag(row, {row.x + 60.0f, row.y}, false);
        found = ui.view.moved().has_value();
        const auto shown = ui.view.moved();
        check(!found || ui.data.companions().empty(), "while the number is held nothing is taken");
        ui.hold(false);
        ui.step(2);
        if (!found) // another row's number
            while (ui.undo.size() > before) ui.undo.undo();
        if (found) check(ui.undo.size() == before + 1 && at(carrier, "load") == *shown && !shown->none(), "let go: one step, what it showed: " + say(at(carrier, "load")) + " of " + say(*shown));
    }
    if (!found) std::cerr << "chosen \"" << ui.view.chosen() << "\", the window " << field.Min.x << ".." << field.Max.x << ", " << field.Min.y << ".." << field.Max.y << '\n';
    check(found, "a number of its place in the Inspector");
    while (ui.undo.size() > before) ui.undo.undo();
    ui.step(2);
    check(ui.data.companions().empty(), "undone: nothing is said");

    // With no project it stands there and is not moved.
    const auto project = ui.data.project();
    ui.data.set_project({});
    ui.tool = editor::Tool::move;
    ui.view.look_at_chosen();
    ui.step(3);
    check(ui.data.standing(carrier, "load").has_value(), "its place is still known");
    for (float x = -120.0f; x <= 120.0f; x += 6.0f) {
        const auto m = ui.seen({0.0f, 0.0f, 0.0f});
        ui.move({m.x + x, m.y});
        ui.step();
        check(!ui.view.over_gizmo(), "no gizmo with no project");
    }
    ui.data.set_project(project);
    ui.tool = editor::Tool::select;
    ui.step(2);
}

// A car's file double-clicked among the game's files in Assets: once, as a
// row and as a tile; another file and one click open nothing.
std::string call_tool(openrts::mcp::Endpoint& endpoint, const std::string& name, const std::string& arguments, bool& error) {
    openrts::mcp::HttpRequest request{.method = "POST", .target = "/mcp",
                                      .body = R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")" + name + R"(","arguments":)" + arguments + "}}"};
    request.headers.emplace_back("Content-Type", "application/json");
    request.headers.emplace_back("Authorization", "Bearer t");
    const auto response = endpoint.handle(request);
    const auto answer = json5::parse(response.body);
    const auto* result = answer.ok() ? answer.value->find("result") : nullptr;
    const auto* content = result ? result->find("content") : nullptr;
    const auto* failed = result ? result->find("isError") : nullptr;
    error = !content || content->items.empty() || (failed && failed->is_boolean() && failed->boolean);
    return content && !content->items.empty() && content->items[0].find("text") ? content->items[0].find("text")->string : response.body;
}

// A model dragged onto the car: a point under the pointer, chosen, moved
// with the gizmo, on a bogie, by the cab's view; taken away with its key.
void points(Ui& ui, const editor::StockItem& loco) {
    using Attach = openrts::formats::CarAttach;
    const auto all = [&] { return ui.data.car(loco).attached; };
    const auto near = [](const float a, const float b, const float apart = 0.02f) { return std::abs(a - b) < apart; };
    ui.view.open(loco);
    check(ui.read(), "the locomotive again");
    ui.view.show(Shown::outside);
    ui.tool = editor::Tool::select;
    ui.view.look_at_chosen();
    ui.route = "ROUTES/z9";
    ui.asset = "Models/post.s"; // a file of the project's Content, as the route has it
    ui.step(3);
    const auto steps = ui.undo.size();
    const ImVec2 source{40.0f, 730.0f}, sky{ui.at.x + ui.size.x * 0.5f, ui.at.y + 20.0f};
    const glm::vec3 door{-1.4f, 1.8f, 6.5f}; // the middle of the door's square

    // Held over the car nothing is taken; let go past the picture neither.
    ui.step(30);
    ui.move(source);
    ui.hold(true);
    ui.move({source.x + 10.0f, source.y + 5.0f});
    const auto to = ui.seen(door);
    for (int i = 1; i <= 4; ++i) ui.move({source.x + (to.x - source.x) * static_cast<float>(i) / 4.0f, source.y + (to.y - source.y) * static_cast<float>(i) / 4.0f});
    ui.step(2);
    check(ImGui::GetDragDropPayload() && all().empty() && ui.undo.size() == steps, "held over the car: nothing is taken");
    ui.hold(false);
    ui.step();
    check(ui.undo.size() == steps + 1 && ui.undo.undo_name() == "Put on the car: post" && all().size() == 1, "let go: one step: " + ui.undo.undo_name() + (all().empty() ? "; asked for by itself: " + ui.view.put_model(ui.asset, door) : std::string()));
    if (all().empty()) return;
    const auto put = all().front();
    check(put.name == "post" && put.model == "Models/post.s" && put.node.empty() && put.shown == Attach::Shown::always, "named after its file, named as an object of the route names it: " + put.name + ", " + put.model);
    check(near(put.place.x, -1.4f) && near(put.place.y, 1.8f) && near(put.place.z, 6.5f) && put.place.yaw == 0.0f, "on the door the pointer showed: " + std::to_string(put.place.x) + " " + std::to_string(put.place.y) + " " + std::to_string(put.place.z));
    (void)ui.until([&] { return ui.view.chosen() == "attach:post"; });
    ui.step(2);
    check(ui.view.chosen() == "attach:post" && ui.tool == editor::Tool::move && ui.ask.in_point == "attach:post" && !ui.outlined.empty(), "chosen when it is read, to be moved, lit in the picture: " + ui.view.chosen() + ", " + ui.ask.in_point);
    const auto& tree = *ui.view.tree();
    const auto of_model = tree.parts[static_cast<std::size_t>(tree.find("attach:post"))].model;
    check(of_model > 0 && tree.models[static_cast<std::size_t>(of_model)].role == editor::CarModel::Role::point && tree.models[static_cast<std::size_t>(of_model)].ok(), "its model is the built route's");

    // Moved along the car by the gizmo; on a bogie its numbers are by it.
    const auto drag_z = [&](const glm::vec3 from) {
        for (float t = 0.03f * ui.distance; t < 0.3f * ui.distance; t += 0.002f * ui.distance) {
            ui.move(ui.seen(from + glm::vec3{0.0f, 0.0f, t}));
            ui.step();
            if (!ui.view.over_gizmo()) continue;
            t += 0.002f * ui.distance;
            ui.drag(ui.seen(from + glm::vec3{0.0f, 0.0f, t}), ui.seen(from + glm::vec3{0.0f, 0.0f, t - 0.5f}), false);
            return true;
        }
        return false;
    };
    // (An arrow towards the eye is not shown: from its side, not before it.)
    check(drag_z({put.place.x, put.place.y, put.place.z}) && ui.ask.moved == "attach:post", "its arrow; the picture draws it where it is held: " + ui.ask.moved);
    ui.hold(false);
    ui.step(2);
    check(all().size() == 1 && near(all()[0].place.z, put.place.z - 0.5f, 0.04f) && all()[0].place.x == put.place.x && ui.undo.undo_name() == "Moved: post", "half a metre along the car: " + std::to_string(all()[0].place.z));
    ui.undo.undo();
    ui.step(2);
    openrts::mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
    ui.view.add_tools(endpoint, [](const editor::StockItem&) {});
    bool failed = false;
    auto said = call_tool(endpoint, "car_attach", R"({"name":"post","node":"BOGIE1"})", failed);
    check(!failed && all()[0].node == "BOGIE1" && near(all()[0].place.y, 1.3f) && near(all()[0].place.z, 2.5f) && all()[0].place.x == put.place.x, "on the bogie, where it stood: " + said);
    ui.step(2);
    check(ui.read() && drag_z({put.place.x, put.place.y, put.place.z}), "its arrow is where it stands in the car");
    ui.hold(false);
    ui.step(2);
    check(near(all()[0].place.z, 2.0f, 0.04f) && near(all()[0].place.y, 1.3f), "moved by the bogie's numbers: " + std::to_string(all()[0].place.z));
    ui.undo.undo(), ui.undo.undo();
    ui.step(2);
    check(all()[0] == put, "both undone");

    // Seen from inside only: a ray from outside passes it, the cab's meets it.
    said = call_tool(endpoint, "car_attach", R"({"name":"post","shown":"inside","rename":"The post"})", failed);
    check(!failed && all()[0].name == "The post" && all()[0].shown == Attach::Shown::inside, "another name, from inside only: " + said);
    check(ui.until([&] { return ui.view.chosen() == "attach:the post"; }), "chosen still under its new name: " + ui.view.chosen());
    ui.step(2);
    const auto at = [&] { const auto pixel = ui.seen({-1.4f, 2.6f, 7.3f}); return ui.view.part_at((pixel.x - ui.at.x) / ui.size.x, (pixel.y - ui.at.y) / ui.size.y); };
    check(at() != ui.view.tree()->find("attach:the post"), "not met from outside");
    (void)call_tool(endpoint, "car_attach", R"({"name":"the post","shown":"outside"})", failed);
    check(!failed && ui.until([&] { return at() == ui.view.tree()->find("attach:the post"); }), "and met when it is seen: " + std::to_string(at()));
    said = call_tool(endpoint, "car_attach", R"({"name":"the post","model":"Models/nobody.glb"})", failed);
    check(failed && all()[0].model == "Models/post.s", "a model that is not there is refused: " + said);
    said = call_tool(endpoint, "car_attach", R"({"name":"the post","model":"Models/post.png"})", failed);
    check(failed && said.find("not a model") != std::string::npos, "a picture is no model: " + said);
    said = call_tool(endpoint, "car_attach", R"({"name":"nobody","delete":true})", failed);
    check(failed, "no such point: " + said);

    // Dropped in the cab: seen from there alone. A file of the car's folder by its name.
    ui.view.show(Shown::cab);
    ui.asset = "TRAINS/TRAINSET/Loco/loco.s";
    ui.step(3);
    ui.drag(source, {ui.at.x + 0.5f * ui.size.x, ui.at.y + 0.5f * ui.size.y});
    check(all().size() == 2 && all().back().shown == Attach::Shown::inside && all().back().model == "loco.s" && all().back().name == "loco", "dropped in the cab: " + std::to_string(all().size()));
    ui.view.show(Shown::outside);
    (void)ui.until([&] { return ui.view.chosen() == "attach:loco"; });

    // Del over the picture takes the chosen one away; undone, it is back.
    ui.move(sky);
    ui.step(2);
    const auto size = ui.undo.size();
    ui.click(sky); // the picture has the keys now
    (void)ui.view.choose("attach:loco");
    ui.step(2);
    ui.key(ImGuiKey_Delete, true), ui.key(ImGuiKey_Delete, false);
    ui.step(2);
    check(all().size() == 1 && ui.undo.size() == size + 1 && ui.undo.undo_name() == "Deleted: loco", "Del: it is gone, one step: " + ui.undo.undo_name());
    check(ui.until([&] { return ui.view.tree()->find("attach:loco") < 0; }) && ui.view.chosen().empty(), "and it is not in the tree");
    ui.key(ImGuiKey_Delete, true), ui.key(ImGuiKey_Delete, false);
    check(ui.undo.size() == size + 1, "with nothing chosen Del takes nothing");
    ui.undo.undo();
    check(all().size() == 2, "undone");

    // Its card: Name and Model are there, "Delete" is a button of it.
    ui.asset.clear();
    while (ui.undo.size() > steps) ui.undo.undo();
    ui.step(2);
    check(all().empty() && ui.data.companions().empty(), "all undone: nothing is said");
    // With no project a drop is refused and says so.
    const auto project = ui.data.project();
    ui.data.set_project({});
    ui.asset = "Models/post.s";
    ui.step(3);
    ui.drag(source, ui.seen(door));
    check(all().empty() && ui.undo.size() == steps, "no project: nothing is put");
    ui.data.set_project(project);
    ui.asset.clear();
    ui.route.clear();
    ui.tool = editor::Tool::select;
    ui.step(2);
}

void assets(const std::shared_ptr<openrts::core::Vfs>& vfs) {
    editor::AssetsBrowser browser;
    std::vector<std::string> opened;
    const auto folder = *openrts::core::VirtualPath::parse("TRAINS/TRAINSET/Loco");
    browser.folder = folder;
    browser.previews = false;
    browser.open_car = [&](const std::string& path) {
        const auto item = editor::stock_item_of(path);
        if (item) opened.push_back(item->name + (item->engine ? ".eng" : ".wag"));
        return item.has_value();
    };
    auto& io = ImGui::GetIO();
    const auto step = [&](const int frames = 1) {
        for (int i = 0; i < frames; ++i) {
            io.DisplaySize = {1500.0f, 800.0f};
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            {
                const look::Scope scope;
                ImGui::SetNextWindowPos({0.0f, 0.0f});
                editor::draw_assets_window("Assets", nullptr, browser, vfs.get());
                ImGui::SetWindowSize("Assets", {900.0f, 700.0f}); // it has a size of its own at first
            }
            ImGui::Render();
        }
    };
    const auto press = [&](const ImVec2 at) {
        io.AddMousePosEvent(at.x, at.y);
        step();
        io.AddMouseButtonEvent(0, true);
        step();
        io.AddMouseButtonEvent(0, false);
        step();
    };
    for (const bool tiles : {false, true}) {
        browser.tiles.on = tiles;
        browser.chosen = 0;
        step(3);
        // Where the car's row or tile is: clicked for, from the top.
        const auto name = [&] { return browser.chosen < 0 ? std::string() : std::string(browser.rows[static_cast<std::size_t>(browser.chosen)].entry.path.filename()); };
        const auto find = [&](const std::string& wanted) -> ImVec2 {
            step(2);
            ImRect list; // narrower with a file chosen: what it is stands beside
            for (const auto* window : ImGui::GetCurrentContext()->Windows)
                if (window->WasActive && std::strstr(window->Name, tiles ? "##assets_tiles" : "##assets_table")) list = window->InnerRect;
            check(list.GetArea() > 0.0f, tiles ? "the tiles are shown" : "the table is shown");
            for (float y = list.Min.y + 5.0f; y < list.Max.y; y += tiles ? 40.0f : 9.0f)
                for (float x = list.Min.x + 30.0f; x < (tiles ? list.Max.x : list.Min.x + 31.0f); x += 40.0f) {
                    step(30);
                    press({x, y});
                    if (name() == wanted) return {x, y};
                }
            return {-1.0f, -1.0f};
        };
        for (const std::string wanted : {"loco.eng", "loco.s"}) {
            const auto at = find(wanted);
            check(at.x > 0.0f, wanted + (tiles ? " as a tile" : " as a row"));
            step(30);
            opened.clear();
            press(at);
            check(opened.empty(), "one click opens nothing");
            press(at);
            step(2);
            check(opened == (wanted == "loco.eng" ? std::vector<std::string>{"loco.eng"} : std::vector<std::string>{}),
                  "a double click on " + wanted + (tiles ? ", a tile: " : ", a row: ") + std::to_string(opened.size()));
        }
    }
}

} // namespace

int main() {
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::english);
    eye();
    const auto root = openrts::tests::test_temp_folder("openrts_car_view_test");
    std::error_code error;
    fs::remove_all(root, error);
    openrts::tests::write_loco(root / "game" / "TRAINS" / "TRAINSET" / "Loco");
    openrts::tests::write(root / "game" / "TRAINS" / "TRAINSET" / "Loco" / "bad.wag", "Wagon ( ");
    openrts::tests::write(root / "game" / "TRAINS" / "TRAINSET" / "Loco" / "carrier.wag",
                          "Wagon ( carrier Type ( Freight ) WagonShape ( CAB/cab.s ) Size ( 3m 4m 14m ) Mass ( 22t ) WheelRadius ( 0.475m ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) FreightAnim ( loco.s 1 1 ) )");
    openrts::tests::write(root / "game" / "ROUTES" / "z9" / "Models" / "post.s", openrts::tests::shape({{"MAIN", -1, 0, 0, 0}}));
    fs::create_directories(root / "project");
    const auto before = tree_of(root / "game");

    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    look::install(1.0f);
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    {
        Ui ui;
        ui.vfs = std::make_shared<openrts::core::Vfs>();
        ui.vfs->mount_directory(root / "game");
        ui.vfs->build_index();
        ui.data.set_undo(&ui.undo);
        ui.data.set_installation(root / "game");
        ui.data.set_project(root / "project");
        const editor::StockItem loco{.folder = "Loco", .name = "loco", .engine = true};
        ui.view.open(loco);
        check(ui.read(), "the car is read aside");
        if (!ui.view.tree()) return 1;
        const auto& tree = *ui.view.tree();
        ui.step(2);
        check(ui.asked > 0 && ui.ask.shown == Shown::outside && ui.outlined.empty() && ui.view.chosen().empty(), "the whole car, from outside, nothing outlined");
        check(!ui.gear.empty() && ui.node(0, ui.gear.front()) == "BOGIE1", "the running gear for the see-through body");

        // The tree's choice outlined in the picture, the eye brought to it.
        check(ui.view.choose("door:0"), "a door chosen");
        ui.view.look_at_chosen();
        ui.step(2);
        check(ui.outlined.size() == 1 && ui.node(0, ui.outlined.front()) == "DOOR_L" && !ui.ask.in_cab, "the door is outlined");
        const glm::vec3 door{-1.4f, 1.8f, 6.5f};
        const auto place = ui.seen(door);
        check(std::abs(place.x - ui.at.x - 0.5f * ui.size.x) < 0.05f * ui.size.x && std::abs(place.y - ui.at.y - 0.5f * ui.size.y) < 0.05f * ui.size.y, "it is in the picture's middle");
        // Another thing chosen, then the door by a click on it; past the car: the whole car.
        (void)ui.view.choose("axle:wheels22");
        ui.step(2);
        ui.click(place);
        check(ui.view.chosen() == "door:0", "a click in the picture chooses the door: " + ui.view.chosen());
        ui.click({ui.at.x + ui.size.x - 6.0f, ui.at.y + 6.0f});
        check(ui.view.chosen().empty() && ui.outlined.empty(), "a click past the car: the whole car");
        // A drag looks round and chooses nothing.
        (void)ui.view.choose("body");
        ui.step(2);
        const float yaw = ui.yaw;
        ui.move(place);
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        ui.step();
        ui.move({place.x + 60.0f, place.y});
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        ui.step(2);
        check(std::abs(ui.yaw - yaw - 0.48f) < 0.01f && ui.view.chosen() == "body", "a drag turns the eye round the car");
        const float distance = ui.distance;
        ImGui::GetIO().AddMouseWheelEvent(0.0f, 2.0f);
        ui.step(2);
        check(ui.distance < distance * 0.9f, "the wheel brings it closer");

        // The cab: from the driver's place; a control there by a click.
        ui.view.show(Shown::cab);
        ui.step(2);
        check(ui.ask.shown == Shown::cab && ui.distance == 0.0f && std::abs(ui.ask.target.y - 2.41f) < 1e-3f, "the cab from where the driver sits");
        check(ui.view.choose("control:3"), "a control of the cab");
        ui.view.look_at_chosen();
        ui.step(2);
        check(ui.ask.in_cab && ui.outlined.size() == 1 && ui.node(tree.cab(), ui.outlined.front()) == "KM395", "the control is outlined in the cab's model");
        const auto& control = tree.parts[static_cast<std::size_t>(tree.find("control:3"))];
        const auto handle = ui.seen({0.5f * (control.low[0] + control.high[0]), 0.5f * (control.low[1] + control.high[1]), 0.5f * (control.low[2] + control.high[2])});
        (void)ui.view.choose("");
        ui.step(2);
        ui.click(handle);
        check(ui.view.chosen() == "control:3", "a click chooses the control: " + ui.view.chosen());
        ui.view.show(Shown::section);
        ui.step(2);
        check(ui.ask.shown == Shown::section && ui.distance > 1.0f && ui.ask.body > 0.0f, "the body seen through, from outside");

        // A coupler's own data: the other end's stay.
        check(ui.view.choose("coupler:1"), "the front coupler");
        ui.step(2);
        const std::vector<editor::StockItem> cars{loco};
        json5::Value force;
        force.kind = json5::Kind::number;
        force.number = 150000.0;
        check(ui.data.set(cars, "mass", force).empty(), "its mass changed in the project");
        ui.step(2);
        for (int i = 0; i < 400 && ui.view.state_json().find("\"reading\": true") != std::string::npos; ++i) {
            ui.step();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        check(ui.view.chosen() == "coupler:1" && ui.view.tree() && ui.view.tree()->find("coupler:1") >= 0, "read again with it, the choice kept");

        // The coupling planes: the same car at both ends; one dragged moves
        // them all, the length goes into the project as one step.
        (void)ui.view.choose("");
        const auto length = [&] { return ui.data.car(loco).length; };
        const float was = length();
        ui.view.show_planes(true);
        ui.view.show(Shown::outside);
        ui.view.look_at_chosen();
        ui.step(3);
        check(ui.cars.size() == 3 && std::abs(ui.cars[1].front - was) < 1e-3f && std::abs(ui.cars[2].rear - 3.0f * was) < 1e-3f, "the car between two such, coupled");
        const auto drag = [&](const float metres, const float sign, const bool let_go = true) {
            const auto from = ui.seen({0.0f, 1.06f, sign * 0.5f * length()}), to = ui.seen({0.0f, 1.06f, sign * (0.5f * length() + metres)});
            ui.step(30);
            ui.move(from);
            ui.hold(true);
            for (int i = 1; i <= 6; ++i) ui.move({from.x + (to.x - from.x) * static_cast<float>(i) / 6.0f, from.y + (to.y - from.y) * static_cast<float>(i) / 6.0f});
            if (let_go) ui.hold(false);
        };
        const auto steps = ui.undo.size();
        const float yaw_before = ui.yaw;
        drag(0.10f, 1.0f, false);
        check(std::abs(ui.cars[1].length - was - 0.20f) < 0.021f && length() == was && ui.undo.size() == steps, "while it is held the picture's cars move, nothing is taken yet");
        ui.hold(false);
        ui.step(2);
        check(std::abs(length() - was - 0.20f) < 0.021f && std::abs(length() * 50.0f - std::round(length() * 50.0f)) < 1e-2f && ui.undo.size() == steps + 1 && ui.yaw == yaw_before,
              "the front plane 10 cm out: the car 20 cm longer, by the centimetre, one step: " + std::to_string(length()) + " of " + std::to_string(was));
        ui.undo.undo();
        ui.step(2);
        check(length() == was && std::abs(ui.cars[1].length - was) < 1e-3f, "undone: as it was: " + std::to_string(length()) + ", shown " + std::to_string(ui.cars[1].length));
        drag(-0.10f, -1.0f);
        ui.step(2);
        check(std::abs(length() - was + 0.20f) < 0.021f, "the rear plane 10 cm in: 20 cm shorter: " + std::to_string(length()));
        ui.undo.undo();
        ui.step(2);
        drag(0.30f, 1.0f, false);
        ui.key(ImGuiKey_Escape, true);
        ui.key(ImGuiKey_Escape, false);
        const float yaw_dropped = ui.yaw;
        ui.move({ui.at.x + 40.0f, ui.at.y + 40.0f});
        ui.hold(false);
        ui.step(2);
        check(length() == was && ui.undo.size() == steps && ui.yaw == yaw_dropped && ui.view.chosen().empty() && std::abs(ui.cars[1].length - was) < 1e-3f, "Esc: given up, nothing taken, the eye still");
        ui.view.show_planes(false);
        ui.step(2);
        check(ui.cars.size() == 1, "one car again");

        // What its data place, moved.
        while (ui.undo.undo()) {}
        ui.step(2);
        check(ui.data.companions().empty(), "all undone before the next");
        places(ui, loco);
        points(ui, loco);

        // Another car: one that is not read says so and shows nothing else.
        ui.view.open({.folder = "Loco", .name = "bad", .engine = false});
        check(ui.read() && !ui.view.tree()->ok() && !ui.view.has_cab(), "a broken car has its error");
        ui.step(3);
        ui.view.close();
        const int closed = ui.closed;
        ui.step(3);
        check(!ui.view.item() && ui.closed == closed + 1, "closed: the picture's models are let go at once");
        assets(ui.vfs);
    }
    ImGui::DestroyContext();
    check(tree_of(root / "game") == before, "the game's files are as they were");
    if (failures == 0) std::cout << "the car editor's mode: as it should be\n";
    return failures == 0 ? 0 : 1;
}
