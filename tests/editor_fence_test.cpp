// The editor's fences (docs/editor.md, "Fences";
// editor/src/fence_tools.hpp) in a project, no window: one by points and one
// along the track, shown as it will stand while it is drawn, dropped with
// nothing left; its posts on the ground, on a road, on the ground changed by
// hand and by a road; its points, its ends and its gates moved; the track
// moved and it with it; undone and done again to the byte; the MCP tools;
// the built route as the editor shows it.

#include "editor_project_fixture.hpp"

#include <openrts/track/check.hpp>
#include <openrts/track/fence.hpp>

#include "fence_tools.hpp"

using namespace openrts;
using namespace openrts::editor;
using namespace openrts::editor_test;
namespace fs = std::filesystem;

namespace {

struct Fixture : ProjectFixture {
    explicit Fixture(const std::string& name) : ProjectFixture("Fence", name) {
        if (!content) return;
        fill.set_mode(FillMode::fence);
        update();
    }
    [[nodiscard]] FenceTools& fences() { return fill.fences(); }
    [[nodiscard]] const track::TrackFence* fence(const ObjectKey& key) {
        const auto* object = world.find(key);
        return object ? object->get<track::TrackFence>() : nullptr;
    }
    [[nodiscard]] track::FenceLine line(const ObjectKey& key) { return {*world.find(key), *world.scene(SceneKey::track_scene()), world.track_pieces()}; }
    [[nodiscard]] std::vector<ObjectKey> all() {
        std::vector<ObjectKey> keys;
        if (auto* s = world.scene(SceneKey::track_scene()))
            for (const auto* object : s->ordered())
                if (track::is_fence_object(*object)) keys.push_back({SceneKey::track_scene(), object->id()});
        return keys;
    }
    std::optional<ObjectKey> rails(const std::vector<glm::dvec3>& points) {
        const auto made = track.draw_alignment(std::nullopt, points, std::nullopt, "Draw");
        check(made.object.has_value(), "a track: " + made.error);
        update();
        return made.object;
    }
    std::optional<ObjectKey> draw(const std::vector<glm::dvec3>& points, const track::FenceFields& settings = {}) {
        std::string error;
        const auto key = fences().draw(points, settings, error);
        check(key.has_value(), "a fence drawn: " + error);
        return key;
    }
    // How far off what is under it its line is, at the worst.
    [[nodiscard]] double off(const ObjectKey& key) {
        const auto way = line(key);
        double most = 0.0;
        for (std::size_t i = 0; i < way.level_count(); ++i) {
            const auto p = way.at(way.level_at(i));
            const double under = (std::max)(height(p.plan.x, p.plan.y), fill.roads().surface_at(p.plan.x, p.plan.y).value_or(-1e9));
            most = (std::max)(most, std::abs(p.ground - under));
        }
        return most;
    }
    void step(const ObjectKey& key, const std::string& name, const std::function<void(scene::Object&)>& change) {
        world.touch(key);
        change(*world.find(key));
        world.changed(key.scene);
        world.commit(name);
    }
};

void by_points() {
    Fixture f("points");
    if (!f.content) return;
    auto& fences = f.fences();
    f.hill(0.0, 40.0, 106.0, 50.0);
    const auto before = f.saved();
    const auto steps = f.world.undo().size();

    // Drawn by the mouse: seen up to it, dropped with nothing left.
    check(fences.begin({0.0, 100.0, -60.0}) && fences.drawing() && f.world.step_held(), "begun");
    fences.move_to({0.0, 100.0, 20.0});
    f.update();
    {
        const auto keys = f.all();
        check(keys.size() == 1 && near(f.line(keys[0]).length(), 80.0) && f.off(keys[0]) < 0.006, "as it will stand, up to the mouse");
        fences.add_point({0.0, 100.0, 60.0});
        fences.move_to({30.0, 100.0, 60.0});
        check(keys.size() == 1 && near(f.line(keys[0]).length(), 150.0) && f.off(keys[0]) < 0.006, "on, on the ground: " + std::to_string(keys.empty() ? 0.0 : f.off(keys[0])));
    }
    check(fences.escape() && !fences.busy() && !f.world.stepping() && f.all().empty() && f.world.undo().size() == steps && f.same(before), "Esc: nothing is left, to the byte");
    check(fences.begin({0.0, 100.0, 0.0}) && !fences.finish() && f.all().empty() && f.world.undo().size() == steps, "one point: none");

    const auto key = f.draw({{0.0, 100.0, -60.0}, {0.0, 100.0, 60.0}, {50.0, 100.0, 60.0}});
    if (!key) return;
    check(f.world.undo().size() == steps + 1 && f.world.undo().undo_name() == std::string(ui::tr("Build a fence")), "one step of the undo");
    check(f.world.choice().size() == 1 && *f.world.choice().begin() == *key && f.world.find(*key)->name == "Fence 1", "chosen, named: " + f.world.find(*key)->name);
    check(near(f.line(*key).length(), 170.0) && f.off(*key) < 0.006 && f.fence(*key)->levels.size() == 171, "its posts on the ground: " + std::to_string(f.off(*key)));
    const auto with = f.saved();
    f.world.undo().undo();
    check(f.all().empty() && f.same(before), "undone, to the byte");
    f.world.undo().redo();
    check(f.same(with), "done again, to the byte");

    // A point put in and dragged; taken away.
    const auto put = fences.insert_point(*key, {0.0, 100.0, 0.0});
    check(put && *put == 1, "a point between two");
    fences.move_to({-20.0, 100.0, 0.0});
    check(f.fence(*key)->points.size() == 4 && fences.finish() && f.off(*key) < 0.006, "dragged, its posts on the ground there");
    check(near(f.line(*key).at(f.line(*key).corners().front()).plan.x, -20.0), "it goes there");
    check(fences.remove_point(*key, 1).empty() && f.fence(*key)->points.size() == 3, "taken away");
    f.world.undo().undo();
    f.world.undo().undo();
    check(f.same(with), "undone, to the byte");
    check(fences.grab_point(*key, 0), "an end held");
    fences.move_to({0.0, 100.0, -90.0});
    check(fences.escape() && f.same(with), "Esc puts it back, to the byte");
    check(fences.remove_point(*key, 2).empty() && !fences.remove_point(*key, 1).empty() && f.fence(*key)->points.size() == 2 && !f.world.stepping(), "two points are left at least");
    f.world.undo().undo();

    // Gates.
    const auto gate = fences.add_gate(*key, {1.0, 100.0, 0.0});
    check(gate && f.fence(*key)->gates.size() == 1 && near(f.fence(*key)->gates[0].at, 60.0, 0.051), "a gate where it was clicked");
    check(fences.grab_gate(*key, 0), "a gate held");
    fences.move_to({3.0, 100.0, 30.0});
    check(fences.finish() && near(f.fence(*key)->gates[0].at, 90.0, 0.051), "dragged along it");
    check(fences.remove_gate(*key, 0).empty() && f.fence(*key)->gates.empty(), "taken away");
    for (int i = 0; i < 3; ++i) f.world.undo().undo();
    check(f.same(with), "undone, to the byte");

    // The ground changed by hand: its posts follow, the same step.
    const auto all_steps = f.world.undo().size();
    f.hill(0.0, -40.0, 103.0, 15.0);
    check(f.world.undo().size() == all_steps + 1 && f.off(*key) < 0.006 && f.line(*key).at(20.0).ground > 102.0, "a hill under it: on it: " + std::to_string(f.line(*key).at(20.0).ground));
    f.world.undo().undo();
    check(f.same(with), "undone with the hill, to the byte");
    // A hill elsewhere leaves it alone.
    const auto levels = f.fence(*key)->levels;
    f.hill(400.0, 400.0, 103.0, 15.0);
    check(f.fence(*key)->levels == levels, "one elsewhere: as it was");
    f.world.undo().undo();

    // Its look; the kind's own height and step.
    check(fences.change(*key, [](track::FenceFields& s) { set_fence_kind(s, track::FenceKind::mesh); }, "x").empty() && f.fence(*key)->height == 2.0 && f.fence(*key)->step == 2.5 && !f.fence(*key)->stepped,
          "a kind with its height and step");
    f.world.undo().undo();
    f.world.destroy(std::vector{*key});
    check(f.all().empty(), "deleted");
    f.world.undo().undo();
    check(f.same(with, true), "undone: as it was");
    // The next one's end on this one's.
    check(fences.begin({50.2, 100.0, 60.1}), "another begun by its end");
    fences.add_point({80.0, 100.0, 60.0});
    check(fences.finish(), "ended");
    const auto keys = f.all();
    check(keys.size() == 2 && near(f.line(keys[1]).at(0.0).plan.x, 50.0) && near(f.line(keys[1]).at(0.0).plan.y, 60.0), "it begins where that one ends");
}

void along_the_track() {
    Fixture f("track");
    if (!f.content) return;
    auto& fences = f.fences();
    fences.beside_track = true;
    check(!fences.begin({0.0, 100.0, 0.0}) && !fences.busy(), "none where there is no track");
    const auto rails = f.rails({{0.0, 100.5, -400.0}, {0.0, 100.5, 0.0}, {200.0, 100.5, 300.0}});
    if (!rails) return;
    const auto before = f.saved();
    const auto steps = f.world.undo().size();
    check(fences.begin({-6.0, 100.0, -300.0}), "begun beside it");
    fences.move_to({-3.0, 100.0, -200.0});
    f.update();
    const auto drawn = f.all();
    check(drawn.size() == 1 && near(f.line(drawn[0]).length(), 100.0) && near(f.line(drawn[0]).at(50.0).plan.x, -6.0), "as far from it as it was begun, on that side");
    fences.move_to({4.0, 100.0, -350.0});
    check(drawn.size() == 1 && near(f.line(drawn[0]).length(), 50.0) && near(f.line(drawn[0]).at(20.0).plan.x, -6.0) && near(f.line(drawn[0]).at(20.0).plan.y, -320.0), "back along it, on the same side");
    check(fences.escape() && f.same(before), "Esc: nothing is left, to the byte");
    std::string error;
    const auto key = fences.draw_along({-6.0, 100.0, -300.0}, {-3.0, 100.0, 80.0}, {}, error);
    check(key.has_value(), "a fence along it: " + error);
    if (!key) return;
    check(f.world.undo().size() == steps + 1 && f.fence(*key)->points.empty() && f.off(*key) < 0.006, "one step, on the ground");
    const auto with = f.saved();
    // Its ends along the track.
    check(fences.grab_end(*key, true), "its last end held");
    fences.move_to({0.0, 100.0, -100.0});
    check(fences.finish() && near(f.line(*key).length(), 200.0), "shorter: " + std::to_string(f.line(*key).length()));
    check(fences.grab_end(*key, false), "its first end held");
    fences.move_to({0.0, 100.0, -250.0});
    check(fences.finish() && near(f.line(*key).length(), 150.0) && near(f.line(*key).at(0.0).plan.y, -250.0, 0.01) && near(f.line(*key).at(150.0).plan.y, -100.0, 0.01)
              && near(f.line(*key).at(50.0).plan.x, -6.0),
          "the last end where it was, on its side");
    f.world.undo().undo();
    f.world.undo().undo();
    check(f.same(with), "undone, to the byte");
    // The track moved: it goes with it, onto the ground there, one step.
    f.hill(-30.0, -200.0, 102.0, 20.0);
    const auto hill = f.saved();
    const auto all_steps = f.world.undo().size();
    f.step(*rails, "Move", [](scene::Object& o) { o.transform().position.x -= 24.0; });
    check(f.world.undo().size() == all_steps + 1 && near(f.line(*key).at(100.0).plan.x, -30.0, 0.01) && f.off(*key) < 0.006 && f.line(*key).at(100.0).ground > 101.5,
          "the track moved: with it, on the ground there: " + std::to_string(f.off(*key)));
    f.world.undo().undo();
    check(f.same(hill), "undone, to the byte");
    // No fence is moved by a step that is none of its.
    f.step(*rails, "Name", [](scene::Object& o) { o.name = "Main"; });
    f.world.undo().undo();
    check(f.same(hill), "a name of the track moves nothing");
}

void on_a_road() {
    Fixture f("road");
    if (!f.content) return;
    const auto key = f.draw({{0.0, 100.0, -60.0}, {0.0, 100.0, 60.0}});
    if (!key) return;
    const auto before = f.saved();
    std::string error;
    f.hill(0.0, 0.0, 103.0, 80.0);
    const auto road = f.fill.roads().draw(std::vector<glm::dvec3>{{-100.0, 100.0, 0.0}, {100.0, 100.0, 0.0}}, {}, {}, error);
    check(road && f.off(*key) < 0.006, "a road through it: its posts on it and on its ground: " + std::to_string(f.off(*key)));
    const auto surface = f.fill.roads().surface_at(0.0, 0.0);
    check(surface && near(f.line(*key).at(60.0).ground, *surface, 0.006), "on its surface");
    const auto issues = track::check_fences(*f.world.scene(SceneKey::track_scene()), f.world.track_pieces());
    check(issues.size() == 1, "an issue: a gate is needed");
    check(f.fences().add_gate(*key, {0.0, 100.0, 0.0}, 10.0).has_value() && track::check_fences(*f.world.scene(SceneKey::track_scene()), f.world.track_pieces()).empty(), "a gate there: none");
    for (int i = 0; i < 3; ++i) f.world.undo().undo();
    check(f.same(before), "undone, to the byte");
}

void tools_and_the_game() {
    Fixture f("mcp");
    if (!f.content) return;
    if (!f.rails({{0.0, 100.3, -400.0}, {0.0, 100.3, 400.0}})) return;
    mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
    f.fences().add_tools(endpoint);
    std::string text;
    bool failed = false;
    const auto points = [](const std::string& a, const std::string& b) { return "\"points\":[" + a + "," + b + "]"; };
    auto answer = call_tool(endpoint, "fence_draw", "{" + points(point(20, -100), point(20, 50)) + R"(,"kind":"sheet","paint":"brown","height":3,"gates":[{"at":40,"width":5}]})", text, failed);
    check(!failed && near(number_in(answer, "length"), 150.0) && f.all().size() == 1, "fence_draw: " + text);
    const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(number_in(answer, "id"))};
    const auto id = std::to_string(key.id);
    const auto* fence = f.fence(key);
    check(fence && fence->kind == track::FenceKind::sheet && fence->paint == track::FencePaint::brown && fence->height == 3.0 && fence->step == 2.5 && fence->stepped && fence->gates.size() == 1,
          "with its settings, the rest its kind's");
    check(f.fences().next.kind == track::FenceKind::concrete && f.fences().next.gates.empty(), "the window's settings as they were");
    // Its gates come in its own step, by points and along the track.
    const auto alone = f.saved();
    const auto done = f.world.undo().size();
    for (const auto& where : {points(point(60, -100), point(60, 50)), R"("from":)" + point(-9, -100) + R"(,"to":)" + point(-9, 100)}) {
        answer = call_tool(endpoint, "fence_draw", "{" + where + R"(,"gates":[{"at":30,"width":4},{"at":90,"width":6}]})", text, failed);
        const auto* gated = f.fence({SceneKey::track_scene(), static_cast<scene::ObjectId>(number_in(answer, "id"))});
        check(!failed && gated && gated->gates.size() == 2 && gated->gates[1].at == 90.0 && gated->gates[1].width == 6.0, "drawn with two gates: " + text);
        const auto steps_now = f.world.undo().size();
        check(steps_now == done + 1, "one step with its gates, not " + std::to_string(steps_now - done));
        f.world.undo().undo();
        check(f.all().size() == 1 && f.same(alone), "one undo takes the fence and its gates, to the byte");
    }
    call_tool(endpoint, "fence_set", R"({"id":)" + id + R"(,"kind":"wall","height":1.5,"gates":[]})", text, failed);
    check(!failed && f.fence(key)->kind == track::FenceKind::wall && f.fence(key)->height == 1.5 && f.fence(key)->gates.empty() && f.fence(key)->points.size() == 2, "fence_set: " + text);
    answer = call_tool(endpoint, "fence_set", R"({"id":)" + id + "," + points(point(20, -100), point(60, -100)) + "}", text, failed);
    check(!failed && near(number_in(answer, "length"), 40.0), "its points anew: " + text);
    answer = call_tool(endpoint, "fence_draw", R"({"from":)" + point(-5, -100) + R"(,"to":)" + point(-5, 100) + "}", text, failed);
    check(!failed && near(number_in(answer, "length"), 200.0) && near(number_in(answer, "from_axis"), 5.0), "along the track: " + text);
    const auto along = std::to_string(static_cast<scene::ObjectId>(number_in(answer, "id")));
    answer = call_tool(endpoint, "fence_set", R"({"id":)" + along + R"(,"from_axis":8,"last":)" + point(0, 0) + "}", text, failed);
    check(!failed && near(number_in(answer, "from_axis"), 8.0) && near(number_in(answer, "length"), 100.0), "farther from it, its end moved: " + text);
    answer = call_tool(endpoint, "fence_list", "{}", text, failed);
    const auto* list = answer.find("fences");
    check(!failed && list && list->items.size() == 2 && list->items[1].find("along_track")->boolean && !list->items[0].find("along_track")->boolean, "fence_list: " + text);
    const auto steps = f.world.undo().size();
    const auto shown = "{" + points(point(40, 0), point(40, 80)) + R"(,"preview":true})";
    call_tool(endpoint, "fence_draw", shown, text, failed);
    check(!failed && f.fences().drawing() && f.world.undo().size() == steps && f.all().size() == 3, "shown as being drawn: " + text);
    call_tool(endpoint, "fence_finish", R"({"keep":false})", text, failed);
    check(!failed && !f.fences().busy() && f.all().size() == 2 && f.world.undo().size() == steps, "dropped");
    call_tool(endpoint, "fence_draw", shown, text, failed);
    call_tool(endpoint, "fence_finish", R"({"keep":true})", text, failed);
    check(!failed && f.all().size() == 3 && f.world.undo().size() == steps + 1, "kept: " + text);
    for (const auto& [name, arguments] : std::vector<std::pair<std::string, std::string>>{{"fence_draw", "{}"},
                                                                                           {"fence_draw", R"({"points":[{"x":1},{"x":2}]})"},
                                                                                           {"fence_draw", "{" + points(point(0, 0), point(0, 0.2)) + "}"},
                                                                                           {"fence_draw", R"({"from":)" + point(300, 0) + R"(,"to":)" + point(300, 50) + "}"},
                                                                                           {"fence_set", R"({"id":999999,"height":2})"},
                                                                                           {"fence_set", R"({"id":)" + along + "," + points(point(0, 0), point(9, 0)) + "}"},
                                                                                           {"fence_set", R"({"id":)" + id + R"(,"last":)" + point(0, 0) + "}"},
                                                                                           {"fence_list", R"({"id":999999})"},
                                                                                           {"fence_finish", R"({"keep":true})"}}) {
        call_tool(endpoint, name, arguments, text, failed);
        check(failed && !text.empty(), name + " " + arguments + " refused: " + text);
    }
    check(!f.world.stepping() && f.world.undo().size() == steps + 1, "nothing left of what was refused");
    // The settings kept.
    set_fence_kind(f.fences().next, track::FenceKind::mesh);
    f.fences().next.step = 3.0;
    f.fences().beside_track = true;
    FillTools other;
    other.load_settings(f.fill.settings_json());
    check(other.fences().next == f.fences().next && other.fences().beside_track && other.mode() == FillMode::fence, "the settings written and read");

    // The built route.
    (void)f.saved();
    f.world.flush();
    const auto told = [&] {
        std::map<std::uint32_t, formats::WorldObjectPlacement> out;
        if (const auto tile = f.content->world_tile(0, 0))
            for (const auto& p : tile->objects)
                if (p.structure) out[p.uid] = p;
        return out;
    };
    const auto before = told();
    check(before.size() == 3, "three fences in the world: " + std::to_string(before.size()));
    check(f.build(), "the project builds");
    f.open();
    const auto built = told();
    check(built.size() == before.size() && std::equal(before.begin(), before.end(), built.begin(), [](const auto& a, const auto& b) { return a.first == b.first && assets::same_placement(a.second, b.second); }),
          "the built route has them as the editor shows them");
    std::error_code ec;
    fs::remove_all(f.work / "p" / "Content" / "Scenes", ec);
    f.open();
    check(told().size() == 3, "the game needs no project for them");
}

// Not to be felt: many of them on the ground at the end of each step.
void speed() {
    Fixture f("speed");
    if (!f.content) return;
    f.hill(0.0, 0.0, 104.0, 300.0);
    for (int i = 0; i < 20; ++i) (void)f.draw({{i * 20.0, 100.0, -500.0}, {i * 20.0 + 10.0, 100.0, 0.0}, {i * 20.0, 100.0, 500.0}});
    using clock = std::chrono::steady_clock;
    const auto ms = [](const clock::time_point from) { return std::chrono::duration<double, std::milli>(clock::now() - from).count(); };
    check(f.fences().begin({-40.0, 100.0, -500.0}), "begun");
    f.fences().move_to({-40.0, 100.0, 499.0});
    f.world.flush();
    auto start = clock::now();
    f.fences().move_to({-40.0, 100.0, 500.0});
    const double set = ms(start);
    f.world.flush();
    const double moved = ms(start);
    f.fences().add_point({-40.0, 100.0, 500.0});
    start = clock::now();
    check(f.fences().finish(), "ended");
    const double whole = ms(start);
    std::cout << "editor fences: 1 km under the mouse " << moved << " ms (its posts " << set << " ms), let go with 20 others " << whole << " ms\n";
    check(moved < 500.0 && whole < 3000.0, "within a moment");
}

} // namespace

int main() {
    ui::set_ui_language(ui::UiLanguage::english);
    ImGui::CreateContext();
    by_points();
    along_the_track();
    on_a_road();
    tools_and_the_game();
    speed();
    ImGui::DestroyContext();
    if (failures == 0) std::cout << "the editor's fences: all checks passed" << std::endl;
    return failures == 0 ? 0 : 1;
}
