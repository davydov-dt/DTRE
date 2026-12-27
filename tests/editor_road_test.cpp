// The editor's roads (docs/editor.md, "Roads"; editor/src/road_tools.hpp,
// editor/road_lay.hpp) in a project, no window: a road drawn by clicks is
// one object and one step of the undo with the ground brought to it, shown
// as it will lie while it is drawn, dropped with nothing left; its points
// moved, put in, taken away, its end gone on from, two ends made one road;
// the track crossed at its rail heads and followed when it moves; a side
// road by its main one's height; a road taken away: the ground as it was;
// undone and done again to the byte; the trees cleared; the level
// crossing's object; the MCP tools; the built route as the editor shows it.

#include "editor_project_fixture.hpp"

using namespace openrts;
using namespace openrts::editor;
using namespace openrts::editor_test;
namespace fs = std::filesystem;

namespace {

struct Fixture : ProjectFixture {
    explicit Fixture(const std::string& name) : ProjectFixture("Road", name) {
        if (!content) return;
        fill.set_mode(FillMode::road);
        update();
    }
    [[nodiscard]] RoadTools& roads() { return fill.roads(); }
    [[nodiscard]] const track::TrackRoad* road(const ObjectKey& key) {
        const auto* object = world.find(key);
        return object ? object->get<track::TrackRoad>() : nullptr;
    }
    [[nodiscard]] std::vector<ObjectKey> all_roads() {
        std::vector<ObjectKey> out_keys;
        if (auto* s = world.scene(SceneKey::track_scene()))
            for (const auto* object : s->ordered())
                if (track::is_road_object(*object)) out_keys.push_back({SceneKey::track_scene(), object->id()});
        return out_keys;
    }
    std::optional<ObjectKey> draw(const std::vector<glm::dvec3>& points, track::RoadFields settings = {}) {
        std::string error;
        const auto key = roads().draw(points, settings, {}, error);
        check(key.has_value(), "a road drawn: " + error);
        return key;
    }
    // The least and the most the road lies over the ground, all over it.
    std::pair<double, double> over_ground(const ObjectKey& key) {
        const auto* object = world.find(key);
        const auto* fields = object ? object->get<track::TrackRoad>() : nullptr;
        double least = 1e9, most = -1e9;
        if (!fields) return {least, most};
        const auto& origin = object->transform().position;
        const track::RoadLine line(*fields);
        const track::RoadScene scene(*world.scene(SceneKey::track_scene()));
        const track::RoadShape shape(*fields, line, scene.setting(*object));
        const double half = fields->width * 0.5;
        const auto [first, last] = track::road_extent(*fields, line.length());
        for (double s = first + 1.0; s < last - 1.0; s += 0.9)
            for (const double off : {-0.98 - fields->shoulder / half, -0.98, -0.5, 0.0, 0.5, 0.98, 0.98 + fields->shoulder / half}) {
                const auto pose = line.plan(s);
                const auto right = track::right(pose.heading) * (half * off);
                const double under = origin.y + shape.surface(s, half * off) - height(origin.x + pose.position.x + right.x, origin.z + pose.position.y + right.y);
                least = (std::min)(least, under);
                most = (std::max)(most, under);
            }
        return {least, most};
    }
};

std::string both(const std::pair<double, double>& v) { return std::to_string(v.first) + " .. " + std::to_string(v.second); }

void drawing() {
    Fixture f("draw");
    if (!f.content) return;
    auto& roads = f.roads();
    const auto before = f.saved();
    const auto steps = f.world.undo().size();

    // By clicks: seen as it will lie, then dropped.
    check(roads.begin({-300.0, 100.0, -200.0}), "begun");
    check(roads.drawing() && f.world.stepping() && f.world.step_held(), "the step goes on between the clicks");
    roads.move_to({-200.0, 100.0, -200.0});
    f.update();
    {
        const auto keys = f.all_roads();
        const auto* road = keys.empty() ? nullptr : f.road(keys[0]);
        check(road && road->points.size() == 2 && road->levels.size() > 2, "under the mouse the road itself");
        check(near(f.height(-250.0, -200.0), 100.15 - track::road_bed_depth(*road), 0.02) || f.height(-250.0, -200.0) <= 100.0, "its ground with it");
    }
    check(roads.escape() && !roads.busy() && !f.world.stepping(), "Esc drops it");
    check(f.world.undo().size() == steps && f.all_roads().empty() && f.height(-250.0, -200.0) == 100.0 && f.same(before), "nothing is left of it");
    check(!fs::exists(f.project->scenes() / "track.scene.json5"), "no scene's file where there was none");

    // Two points under half a metre apart are no road.
    check(roads.begin({0.0, 100.0, 0.0}) && !roads.finish() && f.all_roads().empty() && f.world.undo().size() == steps, "one point: no road");

    // Over a hill, three clicks.
    f.hill(0.0, -200.0, 106.0, 90.0);
    const auto with_hill = f.saved();
    const auto hill_ground = f.ground();
    const auto hill_steps = f.world.undo().size();
    check(roads.begin({-300.0, 100.0, -200.0}), "begun");
    roads.add_point({0.0, 106.0, -180.0});
    roads.move_to({200.0, 100.0, -100.0});
    f.update();
    roads.add_point({300.0, 100.0, -100.0});
    check(roads.finish() && !f.world.stepping(), "Enter ends it");
    check(f.world.undo().size() == hill_steps + 1 && f.world.undo().undo_name() == std::string(ui::tr("Draw a road")), "one step of the undo: " + std::string(f.world.undo().undo_name()));
    const auto keys = f.all_roads();
    check(keys.size() == 1 && f.world.choice().size() == 1 && *f.world.choice().begin() == keys[0], "one object, chosen");
    if (keys.empty()) return;
    const auto key = keys[0];
    const auto* road = f.road(key);
    check(road->points.size() == 3 && track::RoadLine(*road).length() > 600.0, "through its three points");
    auto over = f.over_ground(key);
    check(over.first > 0.0 && over.second < 0.6, "nowhere under the ground, nowhere far over it: " + both(over));
    double steepest = 0.0;
    const auto& levels = road->levels;
    const double step = track::RoadLine(*road).length() / static_cast<double>(levels.size() - 1);
    for (std::size_t i = 1; i < levels.size(); ++i) steepest = (std::max)(steepest, std::abs(levels[i] - levels[i - 1]) / step);
    check(steepest <= road->steepest * 0.001 + 1e-3, "no steeper than asked: " + std::to_string(steepest));
    check(near(roads.surface_at(-250.0, -199.0).value_or(0.0), f.height(-250.0, -199.0), 0.5) && !roads.surface_at(-250.0, -150.0), "its surface is what a thing is put on");
    const auto with_road = f.saved();
    check(with_road != with_hill, "saved with it");

    // Undone and done again: the project's files to the byte.
    f.world.undo().undo();
    check(f.all_roads().empty() && f.same(with_hill), "undone: the project's files as they were, to the byte");
    f.world.undo().redo();
    check(f.same(with_road), "done again: the same files, to the byte");

    // Its name alone is no reason to lay it anew; nor is its material.
    {
        const auto levels_before = f.road(key)->levels;
        f.hill(200.0, -100.0, 103.0, 30.0);
        const double raised = f.height(200.0, -100.0);
        f.world.rename(key, "Main street");
        check(f.road(key)->levels == levels_before && f.height(200.0, -100.0) == raised, "a new name lays nothing");
        check(roads.change(key, [](track::RoadFields& r) { r.material.path = "Materials/x.material.json5"; }, "Material").empty() && f.road(key)->levels == levels_before
                  && f.height(200.0, -100.0) == raised, "nor a material");
        f.world.undo().undo();
        // Asked for: laid on the ground as it is now.
        check(roads.lay_again(key).empty() && !(f.road(key)->levels == levels_before), "laid again over the new ground");
        over = f.over_ground(key);
        check(over.first > 0.0 && over.second < 0.6, "on it: " + both(over));
        for (int i = 0; i < 3; ++i) f.world.undo().undo();
        check(f.same(with_road), "and all that undone, to the byte");
    }

    // Its points: one moved, one put in, one taken away.
    {
        const double was = f.height(0.0, -180.0);
        check(roads.grab_point(key, 1), "a point held");
        roads.move_to({0.0, 100.0, -60.0});
        f.update();
        check(f.road(key)->points[1].place.z + f.world.find(key)->transform().position.z > -61.0, "it follows the mouse");
        check(roads.escape() && f.same(with_road), "Esc puts it back, to the byte");
        check(roads.grab_point(key, 1), "held again");
        roads.move_to({0.0, 100.0, -60.0});
        check(roads.finish() && f.height(0.0, -60.0) < 100.15 && near(f.height(0.0, -180.0), was, 7.0), "let go: laid there");
        over = f.over_ground(key);
        check(over.first > 0.0, "over the ground: " + both(over));
        check(near(f.height(-150.0, -198.0), 100.0, 2.5), "where it was the ground is back");
        f.world.undo().undo();
        check(f.same(with_road), "undone, to the byte");
        const auto put = roads.insert_point(key, {-150.0, 100.0, -190.0});
        check(put == 1, "a point between the first and the second");
        roads.move_to({-150.0, 100.0, -240.0});
        check(roads.finish() && f.road(key)->points.size() == 4, "four points");
        check(roads.remove_point(key, 1).empty() && f.road(key)->points.size() == 3, "and three again");
        f.world.undo().undo();
        f.world.undo().undo();
        check(f.same(with_road), "undone, to the byte");
        check(!roads.change(key, [](track::RoadFields& r) { r.points.resize(1); }, "x").empty() && f.road(key)->points.size() == 3, "one point is refused");
    }

    // Moved by the gizmo and turned (the Inspector's fields): its points take it, its ground follows.
    {
        const auto places = [&] {
            std::vector<glm::dvec3> out;
            const auto& t = f.world.find(key)->transform();
            for (const auto& p : f.road(key)->points) out.push_back(t.position + glm::dquat(t.rotation) * p.place);
            return out;
        };
        f.world.touch(key);
        auto& t = f.world.find(key)->transform();
        t.position += glm::dvec3{0.0, 0.0, 250.0};
        t.rotation = glm::angleAxis(0.3f, glm::vec3{0.0f, 1.0f, 0.0f});
        const auto meant = places();
        f.world.changed(key.scene);
        f.world.commit("Move");
        const auto now = places();
        bool same = meant.size() == now.size();
        for (std::size_t i = 0; same && i < now.size(); ++i) same = std::hypot(now[i].x - meant[i].x, now[i].z - meant[i].z) < 0.02;
        check(same && f.world.find(key)->transform().rotation == scene::Transform{}.rotation, "turned: its points turned, not the object");
        over = f.over_ground(key);
        check(over.first > 0.0 && over.second < 0.6 && near(f.height(-250.0, -200.0), 100.0), "its ground with it: " + both(over));
        f.world.undo().undo();
        check(f.same(with_road), "undone, to the byte");
    }

    // A copy has its own ground; both gone: the ground as it was.
    {
        const auto copies = f.world.duplicate(std::vector{key});
        check(copies.size() == 1 && f.all_roads().size() == 2, "a copy");
        if (copies.size() == 1) {
            f.world.touch(copies[0]);
            f.world.find(copies[0])->transform().position.z += 300.0;
            f.world.changed(copies[0].scene);
            f.world.commit("Move");
            over = f.over_ground(copies[0]);
            check(over.first > 0.0 && over.second < 0.6, "laid where it was put: " + both(over));
            f.world.destroy(std::vector{copies[0], key});
            check(f.all_roads().empty(), "both deleted");

            check(f.same_ground(hill_ground), "the ground as it was before them");
            for (int i = 0; i < 3; ++i) f.world.undo().undo();
            check(f.same(with_road), "all undone, to the byte");
        }
    }

    // Saved with a road half drawn: it is ended first and in the file.
    {
        check(roads.begin({-300.0, 100.0, 300.0}), "begun");
        roads.add_point({-100.0, 100.0, 300.0});
        std::string error;
        check(f.world.save(error) && !roads.busy() && !f.world.stepping() && f.all_roads().size() == 2 && f.world.unsaved().empty(), "saving ends the road being drawn: " + error);
        check(bytes_of(f.project->scenes() / "track.scene.json5").find("Road 2") != std::string::npos, "and it is in the file");
        // Another tool taken: ended too.
        check(roads.begin({-300.0, 100.0, 400.0}), "begun");
        roads.add_point({-100.0, 100.0, 400.0});
        f.update(Tool::select);
        check(!roads.busy() && f.all_roads().size() == 3, "another tool: the road is ended, not lost");
        f.update();
    }
}

void ends() {
    Fixture f("ends");
    if (!f.content) return;
    auto& roads = f.roads();
    const auto a = f.draw({{-400.0, 100.0, 0.0}, {-200.0, 100.0, 0.0}});
    if (!a) return;
    // Its end gone on from.
    check(roads.begin({-200.5, 100.0, 0.4}), "begun at its end");
    roads.add_point({-100.0, 100.0, 60.0});
    check(roads.finish() && f.all_roads().size() == 1 && f.road(*a)->points.size() == 3, "that road is longer");
    check(near(f.road(*a)->points[1].place.x + f.world.find(*a)->transform().position.x, -200.0, 0.05), "from its very end");
    check(f.world.undo().undo_name() == std::string(ui::tr("Continue a road")), "a step of its own");
    // From its first point, backwards.
    check(roads.begin({-400.0, 100.0, 0.0}), "begun at its first end");
    roads.add_point({-450.0, 100.0, -50.0});
    check(roads.finish() && f.all_roads().size() == 1 && f.road(*a)->points.size() == 4 && f.road(*a)->points.front().place.x < f.road(*a)->points[1].place.x, "a point before the first");
    // Dropped: as it was.
    const auto files = f.saved();
    check(roads.begin({-100.0, 100.0, 60.0}), "begun");
    roads.add_point({0.0, 100.0, 60.0});
    f.update();
    check(roads.escape() && f.same(files), "dropped: the road as it was, to the byte");

    // Another, ended at its end: one road.
    check(roads.begin({200.0, 100.0, 60.0}), "another begun");
    roads.add_point({50.0, 100.0, 60.0});
    roads.add_point({-99.0, 100.0, 60.3});
    check(roads.finish() && f.all_roads().size() == 1, "ended at the first one's end: one road of the two");
    if (const auto keys = f.all_roads(); keys.size() == 1) {
        const auto* road = f.road(keys[0]);
        const track::RoadLine line(*road);
        check(road->points.size() == 6 && line.length() > 640.0 && line.length() < 700.0, "all their points once: " + std::to_string(road->points.size()) + ", " + std::to_string(line.length()));
        double longest = 0.0;
        for (std::size_t i = 1; i < road->points.size(); ++i) longest = (std::max)(longest, glm::length(road->points[i].place - road->points[i - 1].place));
        check(longest < 210.0, "in their order");
    }
    f.world.undo().undo();
    check(f.all_roads().size() == 1 && f.same(files), "one step: undone to the byte");
    // Of another width: two roads, end to end at one height.
    auto wide = track::RoadFields{};
    wide.width = 9.0;
    const auto b = f.draw({{200.0, 100.0, 60.0}, {-100.0, 100.0, 60.0}}, wide);
    check(b && f.all_roads().size() == 2, "another width stays a road of its own");
}

void with_track() {
    Fixture f("track");
    if (!f.content) return;
    auto& roads = f.roads();
    // Two tracks 5.3 m apart, 0.6 m over the ground, a road over them.
    const auto left = f.track.draw_alignment(std::nullopt, std::vector<glm::dvec3>{{0.0, 100.6, -400.0}, {0.0, 100.6, 400.0}}, std::nullopt, "Draw");
    const auto right = f.track.draw_alignment(std::nullopt, std::vector<glm::dvec3>{{5.3, 100.6, -400.0}, {5.3, 100.6, 400.0}}, std::nullopt, "Draw");
    check(left.object && right.object, "two tracks: " + left.error + right.error);
    if (!left.object || !right.object) return;
    f.update();
    const auto ground = f.ground();
    const auto key = f.draw({{-120.0, 100.0, 10.0}, {120.0, 100.0, 30.0}});
    if (!key) return;
    const auto* road = f.road(*key);
    check(road->crossings.size() == 2, "it crosses both: " + std::to_string(road->crossings.size()));
    const double y = f.world.find(*key)->transform().position.y;
    for (const auto& c : road->crossings) {
        const track::RoadLine line(*road);
        check(near(y + line.height(c.at), y + c.place.y, 0.02), "at the rail heads: " + std::to_string(y + line.height(c.at)) + ", " + std::to_string(y + c.place.y));
    }
    const double head = y + road->crossings[0].place.y;
    check(head > 100.6 && head < 101.0, "the rail heads over the track's base: " + std::to_string(head));
    auto over = f.over_ground(*key);
    check(over.first > 0.0, "nowhere under the ground: " + both(over));
    check(f.height(0.0, 21.0) <= head - 0.1, "the ground under the rail heads: " + std::to_string(f.height(0.0, 21.0)));
    // The track raised: the road goes with it, one step.
    const auto steps = f.world.undo().size();
    const auto with_road = f.saved();
    f.world.touch(*left.object);
    f.world.touch(*right.object);
    f.world.find(*left.object)->transform().position.y += 0.5;
    f.world.find(*right.object)->transform().position.y += 0.5;
    f.world.changed(SceneKey::track_scene());
    f.world.commit("Raise the track");
    check(f.world.undo().size() == steps + 1 && f.road(*key)->crossings.size() == 2, "one step");
    check(near(f.world.find(*key)->transform().position.y + f.road(*key)->crossings[0].place.y, head + 0.5, 0.02)
              && near(track::RoadLine(*f.road(*key)).height(f.road(*key)->crossings[0].at), f.road(*key)->crossings[0].place.y, 0.02), "raised with the track");
    f.world.undo().undo();
    check(f.same(with_road), "undone, to the byte");
    // The track gone: no crossing.
    f.world.destroy(std::vector{*right.object});
    check(f.road(*key)->crossings.size() == 1, "one track deleted: one crossing");
    f.world.undo().undo();
    check(f.same(with_road, true), "undone: all of it as it was");

    // The crossing's object: one for both tracks, then none lacks it.
    f.objects.crossing_model = "SHAPES/crossing.s";
    const auto error = roads.place_crossings(*key);
    std::vector<const track::TrackLevelCrossing*> placed;
    for (const auto* object : f.world.scene(SceneKey::track_scene())->ordered())
        if (const auto* c = object->get<track::TrackLevelCrossing>()) placed.push_back(c);
    check(error.empty() && placed.size() == 1 && placed[0]->items.size() == 2, "one level crossing's object, an item on each track: " + error + " " + std::to_string(placed.size())
                                                                                  + (placed.empty() ? "" : ", " + std::to_string(placed[0]->items.size())));
    check(roads.place_crossings(*key).empty(), "again: nothing lacks one");
    std::size_t now = 0;
    for (const auto* object : f.world.scene(SceneKey::track_scene())->ordered()) now += object->get<track::TrackLevelCrossing>() ? 1 : 0;
    check(now == placed.size(), "and nothing is placed twice");
    f.world.undo().undo();
    f.world.destroy(std::vector{*key});
    check(f.same_ground(ground), "the road deleted: the ground under the track as it was");
}

void side_roads() {
    Fixture f("side");
    if (!f.content) return;
    f.hill(0.0, 0.0, 103.0, 150.0);
    const auto ground = f.ground();
    const auto main = f.draw({{-300.0, 100.0, 0.0}, {300.0, 100.0, 0.0}});
    const auto side = f.draw({{20.0, 100.0, 250.0}, {20.0, 100.0, 1.0}});
    if (!main || !side) return;
    const auto world_height = [&](const ObjectKey& key, const double x, const double z) {
        const auto* object = f.world.find(key);
        const track::RoadLine line(*object->get<track::TrackRoad>());
        const auto& o = object->transform().position;
        return o.y + line.height(line.nearest({x - o.x, z - o.z}).at);
    };
    check(f.road(*main)->joins.empty() && f.road(*side)->joins.size() == 1 && f.road(*side)->joins[0].road.id == main->id, "the side road joins the main one");
    check(near(world_height(*side, 20.0, 0.0), world_height(*main, 20.0, 0.0), 0.03),
          "at its height: " + std::to_string(world_height(*side, 20.0, 0.0)) + ", " + std::to_string(world_height(*main, 20.0, 0.0)));
    auto over = f.over_ground(*side);
    check(over.first > 0.0, "both over the ground: " + both(over));
    over = f.over_ground(*main);
    check(over.first > 0.0, "the main one too: " + both(over));
    const auto two = f.saved();
    // The main one bent: the side road keeps to it, one step.
    const auto steps = f.world.undo().size();
    check(f.roads().change(*main, [](track::RoadFields& r) { r.smooth = 0.0; r.steepest = 20.0; }, "Gentler").empty() && f.world.undo().size() == steps + 1, "the main road changed");
    check(near(world_height(*side, 20.0, 0.0), world_height(*main, 20.0, 0.0), 0.03), "the side road is at its new height");
    f.world.undo().undo();
    check(f.same(two), "undone, to the byte");
    // The main one gone: the side road on the ground by itself.
    f.world.destroy(std::vector{*main});
    check(f.road(*side) && f.road(*side)->joins.empty(), "the main one deleted: it joins nothing");
    f.world.destroy(std::vector{*side});
    check(f.same_ground(ground), "both gone, the ground as it was");
}

// Of two roads across each other the better surfaced goes through, then the
// wider, then the older, whichever was drawn or changed last.
void crossroads() {
    Fixture f("across");
    if (!f.content) return;
    auto gravel = track::RoadFields{};
    gravel.surface = track::RoadSurface::gravel;
    gravel.width = 9.0;
    const auto a = f.draw({{0.0, 100.0, -200.0}, {0.0, 100.0, 200.0}}, gravel);
    const auto b = f.draw({{-200.0, 100.0, 0.0}, {200.0, 100.0, 0.0}});
    if (!a || !b) return;
    const auto joins = [&](const ObjectKey& key) { return f.road(key)->joins.size(); };
    check(joins(*a) == 1 && joins(*b) == 0 && f.road(*a)->joins[0].kind == track::RoadJoinKind::across, "the gravel road, though older and wider, joins the asphalt one");
    check(f.roads().change(*a, [](track::RoadFields& r) { r.surface = track::RoadSurface::asphalt; }, "Surface").empty() && joins(*a) == 0 && joins(*b) == 1, "both of asphalt: the wider goes through");
    check(f.roads().change(*a, [](track::RoadFields& r) { r.width = 6.0; }, "Width").empty() && joins(*a) == 0 && joins(*b) == 1, "both alike: the older");
    f.world.undo().undo();
    f.world.undo().undo();
    check(joins(*a) == 1 && joins(*b) == 0, "undone: as it was");
}

// Two roads side by side across a slope: the ground of the one keeps off the other's bed.
void beside() {
    Fixture f("beside");
    if (!f.content) return;
    // A step of 3 m along them.
    auto brush = BrushSettings{};
    brush.kind = BrushKind::set_height;
    brush.height = 103.0;
    brush.radius = 60.0;
    brush.hardness = 1.0;
    brush.strength = 1.0;
    std::vector<RoutePoint> run;
    for (double x = -220.0; x <= 220.0; x += 10.0) run.push_back({x, 66.0});
    check(f.terrain.stroke(brush, run, true, "Step").changed, "a step");
    const auto a = f.draw({{-150.0, 100.0, 0.0}, {150.0, 100.0, 0.0}});
    if (!a) return;
    const auto alone = f.over_ground(*a);
    check(alone.first > 0.0 && alone.second < 0.6, "a road on a slope: " + both(alone));
    const auto b = f.draw({{-150.0, 100.0, 10.0}, {150.0, 100.0, 10.0}});
    if (!b) return;
    auto over = f.over_ground(*b);
    check(over.first > 0.0, "one above it: " + both(over));
    check(f.roads().surface_at(0.0, 10.0).value_or(0.0) > f.roads().surface_at(0.0, 0.0).value_or(1e9) + 1.5, "higher by " + std::to_string(f.roads().surface_at(0.0, 10.0).value_or(0.0) - f.roads().surface_at(0.0, 0.0).value_or(0.0)));
    over = f.over_ground(*a);
    check(over.first > 0.0 && over.second < 0.6, "the first keeps its ground: " + both(over));
}

void trees_and_the_game() {
    Fixture f("game");
    if (!f.content) return;
    // A wood, then a road through it.
    ScatterBrush brush;
    brush.models = {{"pine.s", 1.0}};
    brush.radius = 60.0;
    const RoutePoint middle{0.0, 0.0};
    (void)f.fill.field().stroke(brush, std::span(&middle, 1), "Wood");
    const auto planted = f.fill.field().count();
    check(planted > 50, "a wood: " + std::to_string(planted));
    const auto files = f.saved();
    const auto key = f.draw({{-200.0, 100.0, 0.0}, {200.0, 100.0, 5.0}});
    if (!key) return;
    std::size_t on_it = 0;
    const auto* object = f.world.find(*key);
    const track::RoadLine line(*object->get<track::TrackRoad>());
    if (const auto* tile = f.fill.field().tile(0, 0))
        for (const auto& i : tile->instances)
            if (line.nearest({i.x - object->transform().position.x, i.z - object->transform().position.z}).distance < 4.0) ++on_it;
    check(on_it == 0 && f.fill.field().count() < planted && f.fill.field().count() > planted / 2, "no tree on it, the others as they were: " + std::to_string(f.fill.field().count()));
    f.world.undo().undo();
    check(f.same(files), "undone: the trees back, to the byte");
    f.world.undo().redo();
    (void)f.saved();

    // What the game is told while it is edited, and what the built route has.
    f.world.flush();
    std::map<std::pair<std::int32_t, std::uint32_t>, formats::WorldObjectPlacement> shown;
    for (const int x : {-1, 0, 1})
        if (const auto tile = f.content->world_tile(x, 0))
            for (const auto& p : tile->objects)
                if (p.structure) shown[{x, p.uid}] = p;
    check(shown.size() >= 4, "pieces of about 100 m: " + std::to_string(shown.size()));
    check(f.build(), "the project builds");
    f.open();
    std::size_t same = 0, built = 0;
    for (const int x : {-1, 0, 1})
        if (const auto tile = f.content->world_tile(x, 0))
            for (const auto& p : tile->objects) {
                if (!p.structure) continue;
                ++built;
                const auto it = shown.find({x, p.uid});
                same += it != shown.end() && assets::same_placement(it->second, p) ? 1 : 0;
            }
    check(built == shown.size() && same == built, "the built route has the road as the editor shows it: " + std::to_string(same) + " of " + std::to_string(shown.size()));
    // With no project beside it: the installation's folder alone.
    std::error_code ec;
    fs::remove_all(f.work / "p" / "Content" / "Scenes", ec);
    f.open();
    std::size_t alone = 0;
    if (const auto tile = f.content->world_tile(0, 0))
        for (const auto& p : tile->objects) alone += p.structure ? 1 : 0;
    check(alone > 0, "the game needs no project for it");
}

void tools() {
    Fixture f("mcp");
    if (!f.content) return;
    mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
    f.roads().add_tools(endpoint);
    std::string text;
    bool failed = false;
    auto answer = call_tool(endpoint, "road_draw", R"({"points":[)" + point(-200, 0) + "," + point(0, 40) + "," + point(200, 0) + R"(],"surface":"gravel","width":4.5,"name":"Track road"})", text, failed);
    check(!failed && number_in(answer, "length") > 390.0 && f.world.undo().undo_name() == std::string("MCP: ") + ui::tr("Draw a road"), "road_draw: " + text);
    const auto id = std::to_string(static_cast<long long>(number_in(answer, "id")));
    const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(number_in(answer, "id"))};
    check(f.road(key) && f.road(key)->surface == track::RoadSurface::gravel && f.road(key)->width == 4.5 && f.world.find(key)->name == "Track road", "with its settings and name");
    check(f.roads().next.surface == track::RoadSurface::asphalt && f.roads().next.width == 6.0, "the window's settings as they were");
    answer = call_tool(endpoint, "road_set", R"({"id":)" + id + R"(,"width":7,"marking":"full","surface":"asphalt"})", text, failed);
    check(!failed && f.road(key)->width == 7.0 && f.road(key)->marking == track::RoadMarking::full, "road_set: " + text);
    answer = call_tool(endpoint, "road_set", R"({"id":)" + id + R"(,"points":[)" + point(-200, 0) + "," + point(200, 0) + "]}", text, failed);
    check(!failed && f.road(key)->points.size() == 2 && near(number_in(answer, "length"), 400.0, 0.1), "its points anew: " + text);
    answer = call_tool(endpoint, "road_list", "{}", text, failed);
    check(!failed && answer.find("roads") && answer.find("roads")->items.size() == 1, "road_list: " + text);
    answer = call_tool(endpoint, "road_list", R"({"id":)" + id + "}", text, failed);
    check(!failed && answer.find("roads") && answer.find("roads")->items.size() == 1 && answer.find("roads")->items[0].find("heights"), "one road with its heights");
    // Shown as being drawn: no step; kept and dropped.
    const auto steps = f.world.undo().size();
    const std::string places = R"({"points":[)" + point(-200, 200) + "," + point(100, 220) + R"(],"preview":true})";
    answer = call_tool(endpoint, "road_draw", places, text, failed);
    check(!failed && f.roads().drawing() && f.world.undo().size() == steps && f.all_roads().size() == 2, "shown as being drawn: " + text);
    answer = call_tool(endpoint, "road_set", R"({"id":)" + id + R"(,"width":5})", text, failed);
    check(failed, "nothing else meanwhile");
    call_tool(endpoint, "road_finish", R"({"keep":false})", text, failed);
    check(!failed && !f.roads().busy() && f.all_roads().size() == 1 && f.world.undo().size() == steps, "dropped");
    call_tool(endpoint, "road_draw", places, text, failed);
    call_tool(endpoint, "road_finish", R"({"keep":true})", text, failed);
    check(!failed && f.all_roads().size() == 2 && f.world.undo().size() == steps + 1, "kept: " + text);
    // Refused.
    for (const auto& [name, arguments] : std::vector<std::pair<std::string, std::string>>{{"road_draw", R"({"points":[)" + point(0, 0) + "]}"},
                                                                                           {"road_draw", R"({"points":[{"x":1}]})"},
                                                                                           {"road_set", R"({"id":999999,"width":4})"},
                                                                                           {"road_list", R"({"id":999999})"},
                                                                                           {"road_finish", R"({"keep":true})"}}) {
        call_tool(endpoint, name, arguments, text, failed);
        check(failed && !text.empty(), name + " " + arguments + " refused: " + text);
    }
    check(!f.world.stepping() && f.world.undo().size() == steps + 1, "nothing left of what was refused");
    // The settings kept.
    f.roads().next.width = 4.0;
    f.roads().next.surface = track::RoadSurface::dirt;
    FillTools other;
    other.load_settings(f.fill.settings_json());
    check(other.roads().next.width == 4.0 && other.roads().next.surface == track::RoadSurface::dirt && other.mode() == FillMode::road, "the settings written and read");
}

// Not to be felt: a road of a kilometre under the mouse, a road among many.
void speed() {
    Fixture f("speed");
    if (!f.content) return;
    f.hill(0.0, 0.0, 108.0, 300.0);
    for (int i = 0; i < 10; ++i) (void)f.draw({{-900.0, 100.0, -900.0 + i * 60.0}, {900.0, 100.0, -900.0 + i * 60.0}});
    using clock = std::chrono::steady_clock;
    const auto ms = [](const clock::time_point from) { return std::chrono::duration<double, std::milli>(clock::now() - from).count(); };
    auto start = clock::now();
    const auto key = f.draw({{-500.0, 100.0, 0.0}, {0.0, 100.0, 100.0}, {500.0, 100.0, 0.0}});
    const double whole = ms(start);
    if (!key) return;
    check(f.roads().grab_point(*key, 1), "held");
    f.roads().move_to({0.0, 100.0, 150.0});
    start = clock::now();
    f.update();
    const double held = ms(start);
    check(f.roads().finish(), "let go");
    std::cout << "editor roads: 1 km drawn " << whole << " ms, a point under the mouse " << held << " ms a time\n";
    check(whole < 3000.0 && held < 1500.0, "within a moment");
}

} // namespace

int main() {
    ui::set_ui_language(ui::UiLanguage::english);
    ImGui::CreateContext();
    drawing();
    ends();
    with_track();
    side_roads();
    crossroads();
    beside();
    trees_and_the_game();
    tools();
    speed();
    ImGui::DestroyContext();
    if (failures == 0) std::cout << "the editor's roads: all checks passed" << std::endl;
    return failures == 0 ? 0 : 1;
}
