// The editor's platforms (docs/editor.md, "Platforms";
// editor/src/platform_tools.hpp, editor/platform_lay.hpp) in a project, no
// window: one placed by two clicks is one object and one step of the undo,
// on the mouse's side of the track, its ground with it, shown as it will
// stand while it is placed, dropped with nothing left; its ends and its
// back dragged; an island where the next track is near; the track moved and
// it with it; roads and platforms side by side; a platform of the track
// built; things put on it; undone and done again to the byte; the MCP
// tools; the built route as the editor shows it.

#include "editor_project_fixture.hpp"

#include <openrts/editor/platform_lay.hpp>
#include <openrts/track/check.hpp>
#include <openrts/track/platform_body.hpp>

#include "platform_tools.hpp"

using namespace openrts;
using namespace openrts::editor;
using namespace openrts::editor_test;
namespace fs = std::filesystem;

namespace {

glm::dvec2 plan_of(const glm::dvec3& p) { return {p.x, p.z}; }

struct Fixture : ProjectFixture {
    explicit Fixture(const std::string& name) : ProjectFixture("Platform", name) {
        if (!content) return;
        fill.set_mode(FillMode::platform);
        update();
    }
    [[nodiscard]] PlatformTools& platforms() { return fill.platforms(); }
    [[nodiscard]] const track::TrackPlatformBody* body(const ObjectKey& key) {
        const auto* object = world.find(key);
        return object ? object->get<track::TrackPlatformBody>() : nullptr;
    }
    [[nodiscard]] const track::TrackPlatform* span(const ObjectKey& key) {
        const auto* object = world.find(key);
        return object ? object->get<track::TrackPlatform>() : nullptr;
    }
    [[nodiscard]] std::vector<ObjectKey> all() {
        std::vector<ObjectKey> keys;
        if (auto* s = world.scene(SceneKey::track_scene()))
            for (const auto* object : s->ordered())
                if (object->get<track::TrackPlatform>()) keys.push_back({SceneKey::track_scene(), object->id()});
        return keys;
    }
    std::optional<ObjectKey> rails(const std::vector<glm::dvec3>& points) {
        const auto made = track.draw_alignment(std::nullopt, points, std::nullopt, "Draw");
        check(made.object.has_value(), "a track: " + made.error);
        update();
        return made.object;
    }
    std::optional<ObjectKey> place(const glm::dvec3& from, const glm::dvec3& to, const track::PlatformFields& settings = {}) {
        std::string error;
        const auto key = platforms().place(from, to, settings, error);
        check(key.has_value(), "a platform placed: " + error);
        return key;
    }
    [[nodiscard]] std::optional<PlatformBed> bed(const ObjectKey& key) {
        for (const auto& b : platforms().beds())
            if (b.id == key.id) return b;
        return std::nullopt;
    }
    // The ground under it and `beside` m past it: the least and the most over
    // where it is to be.
    std::pair<double, double> ground_off(const ObjectKey& key, const double beside = 0.0) {
        double least = 1e9, most = -1e9;
        const auto b = bed(key);
        if (!b) return {least, most};
        for (double s = b->first; s <= b->last; s += 1.3) {
            const auto at = b->line->at(s);
            for (double back = 0.0; back <= at.width + beside; back += 0.5) {
                const auto p = plan_of(at.edge) + at.back * back;
                const double off = height(p.x, p.y) - at.ground;
                least = (std::min)(least, off);
                most = (std::max)(most, off);
            }
        }
        return {least, most};
    }
    void step(const ObjectKey& key, const std::string& name, const std::function<void(scene::Object&)>& change) {
        world.touch(key);
        change(*world.find(key));
        world.changed(key.scene);
        world.commit(name);
    }
};

// Within what the ground's samples, 2 m apart, let it be: under the platform
// itself, or a step past it too, where a slope begins.
bool level(const std::pair<double, double>& off, const bool past = false) { return near(off.first, 0.0, past ? 0.2 : 0.055) && near(off.second, 0.0, past ? 0.2 : 0.055); }
std::string both(const std::pair<double, double>& v) { return std::to_string(v.first) + " .. " + std::to_string(v.second); }

void placing() {
    Fixture f("place");
    if (!f.content) return;
    auto& platforms = f.platforms();
    check(!platforms.begin({0.0, 100.0, 0.0}) && !platforms.busy(), "none where there is no track");
    // A track 1 m over the ground, a hill across it.
    const auto rails = f.rails({{0.0, 101.0, -400.0}, {0.0, 101.0, 400.0}});
    if (!rails) return;
    f.hill(6.0, 60.0, 106.0, 40.0);
    const auto before = f.saved();
    const auto ground = f.ground();
    const auto steps = f.world.undo().size();

    // By clicks: on the mouse's side, seen as it will stand, then dropped.
    check(platforms.begin({4.0, 100.0, -100.0}) && platforms.drawing() && f.world.step_held(), "begun by the track");
    platforms.move_to({5.0, 100.0, 120.3});
    f.update();
    {
        const auto keys = f.all();
        const auto* span = keys.size() == 1 ? f.span(keys[0]) : nullptr;
        check(span && span->length == 220.0, "along the track, to a metre: " + std::to_string(span ? span->length : 0.0));
        const auto b = keys.empty() ? std::nullopt : f.bed(keys[0]);
        check(b && near(b->line->at(100.0).edge.x, 1.92, 1e-6), "its edge on the mouse's side");
        const auto off = keys.empty() ? std::pair{1.0, 1.0} : f.ground_off(keys[0]);
        check(level(off), "its ground with it: " + both(off));
        platforms.move_to({-5.0, 100.0, 120.0});
        const auto other = keys.empty() ? std::nullopt : f.bed(keys[0]);
        check(other && near(other->line->at(100.0).edge.x, -1.92, 1e-6), "the mouse on the other side: it is there");
        platforms.move_to({-5.0, 100.0, -300.0});
        const auto behind = keys.empty() ? std::nullopt : f.bed(keys[0]);
        check(behind && near(behind->line->at(100.0).edge.x, -1.92, 1e-6) && near(behind->line->at(100.0).edge.z, -200.0, 1e-3) && near(behind->line->length(), 200.0),
              "back along the track, the same side");
    }
    check(platforms.escape() && !platforms.busy() && !f.world.stepping(), "Esc drops it");
    check(f.world.undo().size() == steps && f.all().empty() && f.same(before), "nothing is left of it, to the byte");
    check(platforms.begin({3.0, 100.0, 0.0}) && !platforms.finish() && f.all().empty() && f.world.undo().size() == steps, "too short: none");

    // Placed.
    platforms.next_name = "2";
    platforms.next_station = "Station";
    const auto key = f.place({4.0, 100.0, -100.0}, {5.0, 100.0, 120.0});
    if (!key) return;
    check(f.world.undo().size() == steps + 1 && f.world.undo().undo_name() == std::string(ui::tr("Build a platform")), "one step of the undo");
    check(f.world.choice().size() == 1 && *f.world.choice().begin() == *key && f.world.find(*key)->name == "Station: 2", "chosen, named by its station: " + f.world.find(*key)->name);
    check(f.span(*key)->name == "2" && f.span(*key)->station == "Station" && near(f.span(*key)->length, 220.0), "a platform of the track for the activities");
    auto off = f.ground_off(*key);
    check(level(off) && level(f.ground_off(*key, 0.9), true), "the ground under it and a step behind it is flat, in the hill too: " + both(off) + ", " + both(f.ground_off(*key, 0.9)));
    const double middle = f.bed(*key)->line->at(100.0).edge.x + 2.0;
    const auto top = f.fill.roads().surface_at(middle, 0.0);
    check(top && near(*top, 101.0 + 0.325 + 1.1 - 0.02, 0.001), "things stand on its top: " + std::to_string(top.value_or(0.0)));
    check(!f.fill.roads().surface_at(-3.0, 0.0), "not over the track");
    const auto with = f.saved();

    f.world.undo().undo();
    check(f.all().empty() && f.same(before) && f.same_ground(ground), "undone: the files as they were, to the byte");
    f.world.undo().redo();
    check(f.same(with), "done again: the same files, to the byte");

    // Its look alone lays no ground; its width does.
    f.hill(40.0, -60.0, 103.0, 30.0);
    f.world.undo().undo();
    check(platforms.change(*key, [](track::PlatformFields& p) { p.surface = track::PlatformSurface::paving; }, "x").empty() && f.same_ground(f.ground()), "a surface");
    f.world.undo().undo();
    check(platforms.change(*key, [](track::PlatformFields& p) { p.width = 9.0; }, "x").empty(), "wider");
    off = f.ground_off(*key);
    check(level(off), "its ground as wide: " + both(off));
    f.world.undo().undo();
    check(f.same(with), "undone, to the byte");

    // Its ends and its back dragged.
    check(platforms.grab_end(*key, true), "its last end held");
    platforms.move_to({5.0, 100.0, 60.0});
    f.update();
    check(near(f.span(*key)->length, 160.0) && near(f.bed(*key)->line->at(0.0).edge.z, -100.0, 1e-3), "it follows, the first end where it was");
    check(platforms.escape() && f.same(with), "Esc puts it back, to the byte");
    check(platforms.grab_end(*key, false), "its first end held");
    platforms.move_to({5.0, 100.0, -20.0});
    check(platforms.finish(), "let go");
    check(near(f.span(*key)->length, 140.0) && near(f.bed(*key)->line->at(0.0).edge.z, -20.0, 1e-3) && near(f.bed(*key)->line->at(140.0).edge.z, 120.0, 1e-3)
              && near(f.bed(*key)->line->at(70.0).edge.x, 1.92, 1e-6),
          "the last end where it was, on its side");
    check(near(f.height(4.0, -80.0), 100.0, 0.05), "the ground where it was: back: " + std::to_string(f.height(4.0, -80.0)));
    f.world.undo().undo();
    check(f.same(with), "undone, to the byte");
    check(platforms.grab_back(*key), "its back held");
    platforms.move_to({1.92 + 7.0, 100.0, 0.0});
    check(platforms.finish() && near(f.body(*key)->width, 7.0, 0.051), "as wide as dragged: " + std::to_string(f.body(*key)->width));
    f.world.undo().undo();

    // To the other side, by the Track objects tool too.
    check(platforms.change(*key, [](track::PlatformFields& p) { p.side = track::PlatformSide::left; }, "x").empty() && near(f.bed(*key)->line->at(9.0).edge.x, -1.92, 1e-6), "to the other side");
    check(f.objects.other_side(*key) && near(f.bed(*key)->line->at(9.0).edge.x, 1.92, 1e-6), "Tab brings it back");
    check(f.objects.turn_round(*key) && near(f.bed(*key)->line->at(9.0).edge.x, 1.92, 1e-6) && near(f.bed(*key)->line->at(9.0).edge.z, -109.0, 1e-3), "F: the other way, on its side");
    for (int i = 0; i < 3; ++i) f.world.undo().undo();
    check(f.same(with), "undone, to the byte");

    // The track raised: it goes with it, its ground too, one step.
    const auto all_steps = f.world.undo().size();
    f.step(*rails, "Raise", [](scene::Object& o) { o.transform().position.y += 0.6; });
    check(f.world.undo().size() == all_steps + 1 && near(f.bed(*key)->line->at(50.0).edge.y, 101.6 + 0.325 + 1.1, 1e-6), "higher with the track");
    off = f.ground_off(*key);
    check(level(off), "its ground too: " + both(off));
    f.world.undo().undo();
    check(f.same(with), "undone, to the byte");
    // As after the project was opened again: nothing known of the ground before it.
    f.step(*rails, "Name", [](scene::Object& o) { o.name = "Main"; });
    check(f.same_ground(f.ground()), "a name of the track moves nothing");
    f.world.undo().undo();

    // Taken away: the ground as it was.
    f.world.destroy(std::vector{*key});
    check(f.all().empty() && f.same_ground(ground), "deleted: the ground as it was before it");
    f.world.undo().undo();
    check(f.same(with, true), "undone: all of it as it was");
}

void islands() {
    Fixture f("island");
    if (!f.content) return;
    auto& platforms = f.platforms();
    const auto one = f.rails({{0.0, 100.2, -400.0}, {0.0, 100.2, 400.0}});
    const auto two = f.rails({{9.0, 100.2, -400.0}, {9.0, 100.2, 400.0}});
    if (!one || !two) return;
    // 9 m apart there are 5.16 m between the edges: no room for 6, an island.
    track::PlatformFields wide;
    wide.width = 6.0;
    const auto key = f.place({3.0, 100.0, -100.0}, {4.0, 100.0, 100.0}, wide);
    if (!key) return;
    check(f.body(*key)->island && near(f.bed(*key)->line->at(50.0).width, 9.0 - 2 * 1.92, 1e-6), "an island as wide as there is");
    // A narrower one has room: 4 m leave 1.16 to the track's clearance.
    const auto narrow = f.place({3.0, 100.0, 200.0}, {4.0, 100.0, 300.0});
    check(narrow && !f.body(*narrow)->island, "one with room is no island");
    // On the free side none.
    const auto free = f.place({-3.0, 100.0, 200.0}, {-4.0, 100.0, 300.0}, wide);
    check(free && !f.body(*free)->island, "nor one with no track beside");
    // The other track moved: the island as wide.
    const auto before = f.saved();
    f.step(*two, "Move", [](scene::Object& o) { o.transform().position.x += 2.0; });
    check(near(f.bed(*key)->line->at(50.0).width, 11.0 - 2 * 1.92, 1e-6), "as wide as the tracks leave now");
    auto off = f.ground_off(*key);
    check(level(off), "its ground too: " + both(off));
    f.world.undo().undo();
    check(f.same(before), "undone, to the byte");
    // The other track's platform.
    std::string error;
    f.world.choose(std::span(&*key, 1));
    const auto second = platforms.add_second(*key, error);
    check(second.has_value(), "the other track gets one: " + error);
    if (!second) return;
    check(!f.body(*second) && f.span(*second)->name == "2" && near(f.span(*second)->length, 200.0, 2.01), "a platform of the track, nothing built: " + std::to_string(f.span(*second)->length));
    check(near(f.world.find(*second)->transform().position.x, 9.0, 0.01) && near(f.world.find(*second)->transform().position.z, -100.0, 0.01), "on it, abreast of the first");
    check(track::check_platforms(*f.world.scene(SceneKey::track_scene()), f.world.track_pieces()).empty(), "no issue with any");
}

void built_on_the_track() {
    Fixture f("make");
    if (!f.content) return;
    const auto rails = f.rails({{0.0, 100.2, -400.0}, {0.0, 100.2, 400.0}});
    if (!rails) return;
    (void)f.rails({{4.1, 100.2, -400.0}, {4.1, 100.2, 400.0}});
    // A platform for the activities alone, as a converted route has.
    std::string error;
    const auto at = f.objects.placing_at({1.0, 100.0, 0.0}, 5.0, rails->id);
    if (!at) return check(false, "a place on the track");
    const auto key = f.objects.place_span(*at, {.name = "1", .length = 150.0}, {}, error);
    if (!key) return check(false, "a platform of the track: " + error);
    const auto before = f.saved();
    const auto steps = f.world.undo().size();
    check(f.platforms().beds().empty(), "nothing is built of it");
    check(f.platforms().make(*key).empty() && f.body(*key), "built");
    const auto b = f.bed(*key);
    check(b && near(b->line->length(), 150.0) && b->line->at(10.0).edge.x < 0.0, "on its stretch, on the side with no track");
    check(f.world.undo().size() == steps + 1 && f.span(*key)->name == "1", "one step, its name kept");
    f.world.undo().undo();
    check(f.same(before), "undone, to the byte");
    check(!f.platforms().make({SceneKey::track_scene(), rails->id}).empty(), "a track is no platform");
}

void with_roads() {
    Fixture f("roads");
    if (!f.content) return;
    const auto rails = f.rails({{0.0, 100.8, -400.0}, {0.0, 100.8, 400.0}});
    if (!rails) return;
    const auto key = f.place({4.0, 100.0, -100.0}, {5.0, 100.0, 100.0});
    if (!key) return;
    const auto ground = f.ground();
    auto off = f.ground_off(*key);
    check(level(off), "its ground: " + both(off));
    // A road close behind it, 3 m higher: its bank does not bury the platform.
    std::string error;
    f.hill(14.0, 0.0, 104.0, 60.0);
    const auto with = f.saved();
    const auto road = f.fill.roads().draw(std::vector<glm::dvec3>{{16.0, 104.0, -200.0}, {16.0, 104.0, 200.0}}, {}, {}, error);
    check(road.has_value(), "a road behind it: " + error);
    // (The hill was put there by hand: what it covered stays so.)
    f.world.undo().undo();
    check(f.same(with), "undone, to the byte");
    f.world.undo().undo();
    check(f.same_ground(ground), "the hill undone");
    const auto second = f.fill.roads().draw(std::vector<glm::dvec3>{{12.0, 100.0, -200.0}, {12.0, 100.0, 200.0}}, {}, {}, error);
    off = f.ground_off(*key);
    // (The road's bank begins a metre behind it.)
    check(second && level(off, true), "a road beside: its ground as it was: " + both(off));
    // The platform wider, up to a road 0.6 m lower: its ground is not put over the road.
    f.world.undo().undo();
    const auto low = f.fill.roads().draw(std::vector<glm::dvec3>{{12.0, 99.4, -200.0}, {12.0, 99.4, 200.0}}, {}, {}, error);
    check(low.has_value(), "a lower road beside: " + error);
    const auto over_road = [&] {
        double most = -1e9;
        for (double x = 8.05; x < 16.0; x += 0.25)
            for (const double z : {-60.0, 0.0, 61.0})
                if (const auto surface = f.fill.roads().surface_at(x, z)) most = (std::max)(most, f.height(x, z) - *surface);
        return most;
    };
    const double was = over_road();
    const auto refused = f.platforms().change(*key, [](track::PlatformFields& p) { p.width = 5.5; }, "x");
    const double now = over_road();
    check(refused.empty(), "wider: " + refused);
    check(was > -1.0 && was < 0.005 && now < 0.005, "the ground over the road by " + std::to_string(was) + ", then " + std::to_string(now));
}

void things_and_the_game() {
    Fixture f("game");
    if (!f.content) return;
    // A wood, then a platform through it.
    if (!f.rails({{0.0, 100.3, -400.0}, {0.0, 100.3, 400.0}})) return;
    ScatterBrush brush;
    brush.models = {{"pine.s", 1.0}};
    brush.radius = 60.0;
    const RoutePoint middle{0.0, 0.0};
    (void)f.fill.field().stroke(brush, std::span(&middle, 1), "Wood");
    const auto planted = f.fill.field().count();
    const auto files = f.saved();
    track::PlatformFields fields;
    fields.width = 8.0;
    fields.things = {{{"lamp.s"}, 25.0, 10.0, 0.0, 0.0}};
    const auto key = f.place({4.0, 100.0, -120.0}, {5.0, 100.0, 120.0}, fields);
    if (!key) return;
    std::size_t on_it = 0;
    if (const auto* tile = f.fill.field().tile(0, 0))
        for (const auto& i : tile->instances)
            if (i.x > 1.9 && i.x < 10.0 && std::abs(i.z) < 120.0) ++on_it;
    check(on_it == 0 && f.fill.field().count() < planted && f.fill.field().count() > planted / 2, "no tree on it, the others as they were: " + std::to_string(on_it));
    f.world.undo().undo();
    check(f.same(files), "undone: the trees back, to the byte");
    f.world.undo().redo();
    (void)f.saved();

    f.world.flush();
    struct Told {
        std::map<std::uint32_t, formats::WorldObjectPlacement> pieces, lamps;
    };
    const auto told = [&] {
        Told out;
        if (const auto tile = f.content->world_tile(0, 0))
            for (const auto& p : tile->objects) {
                if (p.structure) out.pieces[p.uid] = p;
                else if (p.shape_file.filename() == "lamp.s") out.lamps[p.uid] = p;
            }
        return out;
    };
    const auto shown = told();
    check(shown.pieces.size() == 2 && shown.lamps.size() == 10, "in pieces, a lamp each 25 m: " + std::to_string(shown.pieces.size()) + ", " + std::to_string(shown.lamps.size()));
    check(f.build(), "the project builds");
    f.open();
    const auto built = told();
    const auto alike = [](const auto& a, const auto& b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const auto& x, const auto& y) { return x.first == y.first && assets::same_placement(x.second, y.second); });
    };
    check(alike(shown.pieces, built.pieces) && alike(shown.lamps, built.lamps), "the built route has it as the editor shows it");
    std::error_code ec;
    fs::remove_all(f.work / "p" / "Content" / "Scenes", ec);
    f.open();
    check(told().pieces.size() == 2, "the game needs no project for it");
}

void tools() {
    Fixture f("mcp");
    if (!f.content) return;
    const auto rails = f.rails({{0.0, 100.3, -400.0}, {0.0, 100.3, 400.0}});
    if (!rails) return;
    mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
    f.platforms().add_tools(endpoint);
    std::string text;
    bool failed = false;
    auto answer = call_tool(endpoint, "platform_place",
                            R"({"from":)" + point(3, -100) + R"(,"to":)" + point(4, 50) + R"(,"height":0.55,"width":5,"surface":"slabs","end":"stairs","name":"3","station":"Yard","things":[{"model":"bench.s","step":20,"first":5,"back":2.5}]})",
                            text, failed);
    check(!failed && near(number_in(answer, "length"), 150.0, 0.1) && f.world.undo().undo_name() == std::string("MCP: ") + ui::tr("Build a platform"), "platform_place: " + text);
    const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(number_in(answer, "id"))};
    const auto id = std::to_string(key.id);
    const auto* body = f.body(key);
    check(body && body->height == 0.55 && body->width == 5.0 && body->surface == track::PlatformSurface::slabs && body->end == track::PlatformEnd::stairs && body->railing && body->things.size() == 1
              && f.world.find(key)->name == "Yard: 3",
          "with its settings and names");
    check(f.platforms().next.height == track::platform_high && f.platforms().next.things.empty() && f.platforms().next_name == "1", "the window's settings as they were");
    answer = call_tool(endpoint, "platform_set", R"({"id":)" + id + R"(,"height":0.2,"side":"left","length":100,"station":"Halt"})", text, failed);
    check(!failed && f.body(key)->height == 0.2 && !f.body(key)->railing && f.body(key)->side == track::PlatformSide::left && f.span(key)->length == 100.0 && f.world.find(key)->name == "Halt: 3",
          "platform_set: " + text);
    answer = call_tool(endpoint, "platform_set", R"({"id":)" + id + R"(,"last":)" + point(4, 20) + "}", text, failed);
    check(!failed && near(f.span(key)->length, 120.0, 0.1), "its end dragged: " + text);
    answer = call_tool(endpoint, "platform_list", "{}", text, failed);
    const auto* list = answer.find("platforms");
    check(!failed && list && list->items.size() == 1 && list->items[0].find("edge") && near(number_in(list->items[0].find("edge")->items[0], "from_axis"), 1.745, 0.002), "platform_list: " + text);
    // Shown as being placed: no step; kept and dropped.
    const auto steps = f.world.undo().size();
    const std::string places = R"({"from":)" + point(3, 200) + R"(,"to":)" + point(3, 300) + R"(,"preview":true})";
    answer = call_tool(endpoint, "platform_place", places, text, failed);
    check(!failed && f.platforms().drawing() && f.world.undo().size() == steps && f.all().size() == 2, "shown as being placed: " + text);
    call_tool(endpoint, "platform_set", R"({"id":)" + id + R"(,"width":5})", text, failed);
    check(failed, "nothing else meanwhile");
    call_tool(endpoint, "platform_finish", R"({"keep":false})", text, failed);
    check(!failed && !f.platforms().busy() && f.all().size() == 1 && f.world.undo().size() == steps, "dropped");
    call_tool(endpoint, "platform_place", places, text, failed);
    call_tool(endpoint, "platform_finish", R"({"keep":true})", text, failed);
    check(!failed && f.all().size() == 2 && f.world.undo().size() == steps + 1, "kept: " + text);
    for (const auto& [name, arguments] : std::vector<std::pair<std::string, std::string>>{{"platform_place", R"({"from":)" + point(300, 0) + R"(,"to":)" + point(300, 50) + "}"},
                                                                                           {"platform_place", R"({"from":{"x":1},"to":{"x":1}})"},
                                                                                           {"platform_place", R"({"from":)" + point(3, 0) + R"(,"to":)" + point(3, 1) + "}"},
                                                                                           {"platform_set", R"({"id":999999,"width":4})"},
                                                                                           {"platform_set", R"({"id":)" + id + R"(,"second":true})"},
                                                                                           {"platform_list", R"({"id":999999})"},
                                                                                           {"platform_finish", R"({"keep":true})"}}) {
        call_tool(endpoint, name, arguments, text, failed);
        check(failed && !text.empty(), name + " " + arguments + " refused: " + text);
    }
    check(!f.world.stepping() && f.world.undo().size() == steps + 1, "nothing left of what was refused");
    // The settings kept.
    f.platforms().next.width = 7.0;
    f.platforms().next.things = {{{"lamp.s"}, 40.0, 20.0, 0.0, 90.0}};
    f.platforms().next_station = "Halt";
    FillTools other;
    other.load_settings(f.fill.settings_json());
    check(other.platforms().next == f.platforms().next && other.platforms().next_station == "Halt" && other.mode() == FillMode::platform, "the settings written and read");
}

// Not to be felt: a platform under the mouse on a track with others.
void speed() {
    Fixture f("speed");
    if (!f.content) return;
    f.hill(0.0, 0.0, 104.0, 300.0);
    for (int i = 0; i < 8; ++i) (void)f.rails({{i * 12.0, 101.0, -700.0}, {i * 12.0, 101.0, 0.0}, {i * 12.0 + 60.0, 101.0, 700.0}});
    for (int i = 0; i < 7; ++i) (void)f.place({i * 12.0 + 3.0, 100.0, -300.0}, {i * 12.0 + 4.0, 100.0, 100.0});
    using clock = std::chrono::steady_clock;
    const auto ms = [](const clock::time_point from) { return std::chrono::duration<double, std::milli>(clock::now() - from).count(); };
    check(f.platforms().begin({-3.0, 100.0, -300.0}), "begun");
    f.platforms().move_to({-4.0, 100.0, 0.0});
    f.update();
    auto start = clock::now();
    f.platforms().move_to({-4.0, 100.0, 100.0});
    (void)f.platforms().beds();
    const double moved = ms(start);
    start = clock::now();
    f.update();
    const double laid = ms(start);
    start = clock::now();
    check(f.platforms().finish(), "ended");
    const double whole = ms(start);
    std::cout << "editor platforms: 400 m under the mouse " << moved << " ms, its ground " << laid << " ms, let go " << whole << " ms, " << f.platforms().beds().size() << " platforms\n";
    check(moved < 500.0 && laid < 1000.0 && whole < 3000.0, "within a moment");
}

} // namespace

int main() {
    ui::set_ui_language(ui::UiLanguage::english);
    ImGui::CreateContext();
    placing();
    islands();
    built_on_the_track();
    with_roads();
    things_and_the_game();
    tools();
    speed();
    ImGui::DestroyContext();
    if (failures == 0) std::cout << "the editor's platforms: all checks passed" << std::endl;
    return failures == 0 ? 0 : 1;
}
