// Fences (docs/editor.md, "Fences"; track/fence.hpp), no window: the posts
// evenly apart, at every corner and at both sides of a gate; the line by
// its points and beside the track; its mesh: panels from post to post with
// no gap at a corner nor in a curve, level or along the slope, its foot in
// the ground everywhere, nothing across a gate; the scene written and read,
// placed, following its track; the "Issues".

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <openrts/assets/msts_shape_import.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/check.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/fence.hpp>
#include <openrts/track/geometry.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/track/road.hpp>

#include "../renderer/src/structure_shape.hpp"

using namespace openrts;
using Stuff = formats::StructureStuff;

namespace {

int failures = 0;
void check(const bool condition, const std::string& what) {
    if (condition) return;
    if (++failures <= 60) std::cerr << "FAIL: " << what << "\n";
}
bool near(const double a, const double b, const double within = 1e-6) { return std::abs(a - b) <= within; }
std::string text(const double v) { return std::to_string(v); }
glm::dvec2 plan_of(const glm::dvec3& p) { return {p.x, p.z}; }

scene::Registry& registry() {
    static scene::Registry r = [] {
        scene::Registry made;
        scene::register_scene_components(made);
        track::register_track_components(made);
        return made;
    }();
    return r;
}

scene::Object& add_fence(scene::Scene& scene, const std::vector<glm::dvec3>& points, track::FenceFields fields = {}, const glm::dvec3& at = {0.0, 0.0, 0.0}) {
    auto& object = scene.create("fence");
    object.transform().position = at;
    for (const auto& p : points) fields.points.push_back({p - at});
    object.add<track::TrackFence>() = fields;
    return object;
}
scene::Object& add_track(scene::Scene& scene, const std::vector<glm::dvec2>& points, const double radius = 0.0, const double height = 0.0) {
    auto& object = scene.create("track");
    object.transform().position = {0.0, height, 0.0};
    auto& a = object.add<track::TrackAlignment>();
    for (const auto& p : points) a.points.push_back({.position = p, .radius = radius, .transition_in = radius > 0.0 ? 80.0 : 0.0, .transition_out = radius > 0.0 ? 80.0 : 0.0});
    return object;
}
scene::Object& beside(scene::Scene& scene, const scene::Object& on, const double from, const double length, const double aside, const track::TrackSide side, const bool reversed = false) {
    auto& object = scene.create("fence");
    auto& a = object.add<track::TrackAttachment>();
    a.track = reflect::ObjectRef{on.id()};
    a.distance = from;
    a.reversed = reversed;
    a.sideways = aside;
    a.side = side;
    object.add<track::TrackFence>().length = length;
    track::follow_track(object, {});
    return object;
}
track::FenceFields kind_of(const track::FenceKind kind) {
    track::FenceFields f;
    f.kind = kind;
    f.height = track::fence_height_of(kind);
    f.step = track::fence_step_of(kind);
    f.stepped = track::fence_stepped_of(kind);
    return f;
}
// Its levels as a slope and waves over it.
void ground(scene::Object& object, const scene::Scene& scene, double (*y)(const glm::dvec2&)) {
    const track::FenceLine line(object, scene, {});
    auto& fence = *object.get<track::TrackFence>();
    fence.levels.clear();
    for (std::size_t i = 0; i < line.level_count(); ++i) fence.levels.push_back(y(line.at(line.level_at(i)).plan) - object.transform().position.y);
}
double sloped(const glm::dvec2& p) { return 20.0 + p.y * 0.1; }
double waves(const glm::dvec2& p) { return 20.0 + std::sin(p.y * 0.35) * 0.8 + p.x * 0.05; }

struct Triangle {
    std::array<glm::dvec3, 3> p;
    std::array<glm::dvec3, 3> n;
    Stuff stuff{};
};
struct Made {
    track::FenceLine line;
    std::vector<formats::StructureShape> pieces;
    std::vector<glm::dvec3> origins;
    [[nodiscard]] std::vector<Triangle> triangles(const int level) const {
        std::vector<Triangle> out;
        for (std::size_t k = 0; k < pieces.size(); ++k)
            for (const auto& part : pieces[k].parts) {
                if (part.level != level) continue;
                for (std::uint32_t i = part.first; i + 2 < part.first + part.count; i += 3) {
                    Triangle t;
                    t.stuff = part.stuff;
                    for (std::size_t c = 0; c < 3; ++c) {
                        const auto& v = pieces[k].vertices[pieces[k].indices[i + c]];
                        t.p[c] = origins[k] + glm::dvec3{v.position[0], v.position[1], v.position[2]};
                        t.n[c] = {v.normal[0], v.normal[1], v.normal[2]};
                    }
                    out.push_back(t);
                }
            }
        return out;
    }
};
Made make(const scene::Scene& scene, const scene::Object& object) {
    Made made;
    made.line = track::FenceLine(object, scene, {});
    const track::FenceShape shape(*object.get<track::TrackFence>(), std::make_shared<const track::FenceLine>(made.line));
    for (std::size_t i = 0; i < shape.pieces(); ++i) {
        made.pieces.push_back(shape.piece(i));
        made.origins.push_back(shape.piece_origin(i));
    }
    return made;
}

// ---- Posts, the line ----

void spans_tests() {
    scene::Scene scene;
    auto f = kind_of(track::FenceKind::mesh); // 2.5 m between the posts
    f.gates = {{20.0, 4.0}, {61.0, 6.0}};
    const auto& object = add_fence(scene, {{0.0, 0.0, 0.0}, {0.0, 0.0, 40.0}, {30.0, 0.0, 40.0}}, f);
    const track::FenceLine line(object, scene, {});
    check(line.ok() && near(line.length(), 70.0) && line.corners() == std::vector{40.0}, "its length and its corner: " + text(line.length()));
    const auto spans = track::fence_spans(*object.get<track::TrackFence>(), line);
    double done = 0.0;
    bool corner = false;
    int gates = 0;
    for (const auto& s : spans) {
        check(near(s.from, done), "one span after another: " + text(s.from));
        done = s.to;
        corner = corner || near(s.from, 40.0);
        if (s.gate) {
            ++gates;
            check((near(s.from, 18.0) && near(s.to, 22.0)) || (near(s.from, 58.0) && near(s.to, 64.0)), "a gate where it is: " + text(s.from) + " .. " + text(s.to));
        } else {
            check(s.to - s.from > 1.8 && s.to - s.from < 3.4, "a post about every 2.5 m: " + text(s.to - s.from));
        }
    }
    check(near(done, 70.0) && corner && gates == 2, "from end to end, a post at the corner, two gates");
    // A gate past an end is brought onto it; two that overlap are clear of each other; one wider than the fence is none.
    auto g = f;
    g.gates = {{69.5, 4.0}, {30.0, 4.0}, {31.0, 4.0}};
    double open = 0.0;
    for (const auto& s : track::fence_spans(g, line))
        if (s.gate) open += s.to - s.from, check(s.to <= 70.0 + 1e-9 && s.from >= 0.0, "a gate on the fence");
    check(near(open, 4.0 + 5.0), "the gates' openings: " + text(open));
    // One in another: as if it were not.
    g.gates = {{30.0, 6.0}, {30.5, 1.0}};
    done = 0.0, open = 0.0;
    for (const auto& s : track::fence_spans(g, line)) {
        check(near(s.from, done), "a gate in a gate: one span after another: " + text(s.from));
        done = s.to;
        if (s.gate) open += s.to - s.from;
    }
    check(near(open, 6.0) && near(done, 70.0), "a gate in a gate: one opening: " + text(open));
    auto& little = add_fence(scene, {{0.0, 0.0, 0.0}, {0.0, 0.0, 12.0}});
    little.get<track::TrackFence>()->gates = {{6.0, 20.0}};
    const auto whole = track::fence_spans(*little.get<track::TrackFence>(), track::FenceLine(little, scene, {}));
    check(whole.size() == 3 && std::none_of(whole.begin(), whole.end(), [](const auto& s) { return s.gate; }), "a gate wider than all of it: none");
    // The object moved, turned and stretched: its points with it.
    auto& moved = add_fence(scene, {{0.0, 0.0, 0.0}, {0.0, 0.0, 10.0}});
    moved.transform().position = {5.0, 0.0, 7.0};
    moved.transform().rotation = glm::quat(glm::angleAxis(1.5707963267948966, glm::dvec3{0.0, 1.0, 0.0}));
    const track::FenceLine turned(moved, scene, {});
    check(near(turned.at(10.0).plan.x, 15.0, 1e-5) && near(turned.at(10.0).plan.y, 7.0, 1e-5), "turned with its object");
    // Its heights between its levels, evenly along it.
    auto& high = add_fence(scene, {{0.0, 3.0, 0.0}, {0.0, 3.0, 10.0}}, {}, {0.0, 3.0, 0.0});
    high.get<track::TrackFence>()->levels = {0.0, 1.0, 4.0};
    const track::FenceLine over(high, scene, {});
    check(near(over.at(2.5).ground, 3.5) && near(over.at(7.5).ground, 5.5) && near(over.at(10.0).ground, 7.0), "the ground along it: " + text(over.at(7.5).ground));
    const auto near_place = line.nearest({3.0, 25.0});
    check(near(near_place.along, 25.0) && near(near_place.distance, 3.0), "the nearest place along it");
    check(!track::FenceLine(add_fence(scene, {{0.0, 0.0, 0.0}, {0.0, 0.0, 0.2}}), scene, {}).ok(), "too short: none");
}

void beside_a_track() {
    for (const auto side : {track::TrackSide::right, track::TrackSide::left})
        for (const bool reversed : {false, true}) {
            scene::Scene scene;
            auto& on = add_track(scene, {{0.0, 0.0}, {0.0, 400.0}, {300.0, 700.0}}, 400.0, 2.0);
            const auto way = track::track_path(on, 0, {});
            if (!way) return check(false, "the track's path");
            auto& object = beside(scene, on, reversed ? way->length - 10.0 : 10.0, way->length - 20.0, 6.0, side, reversed);
            const track::FenceLine line(object, scene, {});
            check(line.ok() && near(line.length(), way->length - 20.0, 40.0), "along the track");
            const double sign = (side == track::TrackSide::left ? -1.0 : 1.0) * (reversed ? -1.0 : 1.0);
            double off = 0.0;
            for (double s = 0.0; s <= line.length(); s += 7.0) {
                const auto p = line.at(s).plan;
                double best = 1e9, aside = 0.0;
                for (double d = 0.0; d <= way->length; d += 0.5) {
                    const auto pose = way->pose(d);
                    const auto from = p - plan_of(pose.position);
                    if (glm::length(from) < best) best = glm::length(from), aside = glm::dot(from, track::right(pose.heading));
                }
                off = (std::max)(off, std::abs(aside * sign - 6.0));
            }
            check(off < 0.02, "6 m from its axis everywhere, on its side: off by " + text(off));
            // It goes with the track.
            const auto was = line.at(100.0).plan;
            on.transform().position.x += 3.0;
            track::follow_track(object, {});
            const auto now = track::FenceLine(object, scene, {});
            check(near(now.at(100.0).plan.x - was.x, 3.0, 1e-3) && now.key() != line.key(), "the track moved, it goes with it");
        }
}

// ---- The mesh ----

void mesh_tests() {
    for (const auto kind : {track::FenceKind::concrete, track::FenceKind::sheet, track::FenceKind::mesh, track::FenceKind::railing, track::FenceKind::wall})
        for (const bool stepped : {false, true})
            for (int gated = 0; gated < 2; ++gated) {
                const auto name = std::to_string(static_cast<int>(kind)) + (stepped ? " in steps" : " along the slope") + (gated ? ", a gate: " : ": ");
                scene::Scene scene;
                auto f = kind_of(kind);
                f.stepped = stepped;
                if (gated) f.gates = {{50.0, 5.0}};
                auto& object = add_fence(scene, {{0.0, 0.0, 0.0}, {0.0, 0.0, 90.0}, {60.0, 0.0, 130.0}, {60.0, 0.0, 230.0}}, f);
                ground(object, scene, waves);
                const auto made = make(scene, object);
                check(made.pieces.size() == 3, name + "in pieces of some 100 m: " + std::to_string(made.pieces.size()));
                const double height = f.height;
                for (int level = 0; level < static_cast<int>(made.pieces[0].level_distances.size()); ++level) {
                    const auto all = made.triangles(level);
                    check(!all.empty(), name + "level " + std::to_string(level) + " has something");
                    double wrong = 0.0, deepest = 1e9, highest = -1e9;
                    bool crossed = false, bad = false;
                    for (const auto& t : all) {
                        const auto cross = glm::cross(t.p[1] - t.p[0], t.p[2] - t.p[0]);
                        const double area = glm::length(cross);
                        // (The winding is the renderer's: every quad's the same way as its normal or against it.)
                        if (area > 1e-9) wrong = (std::max)(wrong, 1.0 - std::abs(glm::dot(cross / area, t.n[0])));
                        for (const auto& n : t.n) bad = bad || !near(glm::length(n), 1.0, 1e-3);
                        glm::dvec2 middle{0.0};
                        for (const auto& p : t.p) {
                            const auto at = made.line.nearest(plan_of(p));
                            const double y = p.y - made.line.at(at.along).ground;
                            deepest = (std::min)(deepest, y), highest = (std::max)(highest, y);
                            bad = bad || at.distance > 0.45 || !std::isfinite(p.y);
                            middle += plan_of(p) / 3.0;
                        }
                        const double along = made.line.nearest(middle).along;
                        if (gated && along > 47.7 && along < 52.3) crossed = true;
                    }
                    check(wrong < 0.02 && !bad, name + "faces as their normals, all by the line: " + text(wrong));
                    check(!crossed, name + "nothing across the gate");
                    // (From afar the sheets have no posts: they hang a little over the ground.)
                    const bool posts = kind != track::FenceKind::sheet || level < 2;
                    check(deepest < (posts ? -0.3 : 0.06) && deepest > (stepped ? -4.0 : -2.0) && highest > height - 0.05 && highest < height + 3.2, name + "from the ground to its height: " + text(deepest) + " .. " + text(highest));
                }
            }
    // On a slope: in steps each panel level, along it as the ground goes.
    for (const bool stepped : {false, true}) {
        scene::Scene scene;
        auto f = kind_of(track::FenceKind::concrete);
        f.stepped = stepped;
        auto& object = add_fence(scene, {{0.0, 0.0, 0.0}, {0.0, 0.0, 40.0}}, f);
        ground(object, scene, sloped);
        const auto all = make(scene, object).triangles(0);
        std::set<long> tops;
        double off = 0.0;
        for (const auto& t : all) {
            if (t.stuff != Stuff::fence_panel) continue;
            const double top = (std::max)({t.p[0].y, t.p[1].y, t.p[2].y});
            for (const auto& p : t.p)
                if (p.y > top - 1.0) off = (std::max)(off, std::abs(p.y - (sloped(plan_of(p)) + 2.5)));
            tops.insert(std::lround(top * 1000.0));
        }
        // (Along the slope a panel's two ends, each shared with the next.)
        check(tops.size() == (stepped ? 10u : 11u), "ten panels, each its own height: " + std::to_string(tops.size()));
        check(stepped ? near(off, 0.4, 0.01) : off < 0.01, std::string(stepped ? "in steps" : "along the slope") + ": off the slope by " + text(off));
    }
    // In steps, sheets and wires come down to the ground under each panel too: no way under them.
    for (const auto kind : {track::FenceKind::sheet, track::FenceKind::mesh}) {
        scene::Scene scene;
        auto f = kind_of(kind);
        f.stepped = true;
        auto& object = add_fence(scene, {{0.0, 0.0, 0.0}, {0.0, 0.0, 10.0}}, f);
        ground(object, scene, sloped);
        std::array<double, 4> low{1e9, 1e9, 1e9, 1e9};
        for (const auto& t : make(scene, object).triangles(0)) {
            if (t.stuff == Stuff::steel) continue;
            const auto panel = static_cast<std::size_t>(std::clamp((t.p[0].z + t.p[1].z + t.p[2].z) / 7.5, 0.0, 3.0));
            for (const auto& p : t.p) low[panel] = (std::min)(low[panel], p.y);
        }
        double most = -1e9, least = 1e9;
        for (std::size_t i = 0; i < low.size(); ++i) {
            const double over = low[i] - sloped({0.0, 2.5 * static_cast<double>(i)});
            most = (std::max)(most, over), least = (std::min)(least, over);
        }
        check(most < 0.06 && least > 0.0, "in steps, down to the ground under each panel: " + text(least) + " .. " + text(most) + " over it");
    }
    // The sheets clear of what holds them: nothing shows through.
    {
        scene::Scene scene;
        auto& object = add_fence(scene, {{0.0, 0.0, 0.0}, {0.0, 0.0, 10.0}}, kind_of(track::FenceKind::sheet));
        const auto made = make(scene, object);
        for (const int level : {0, 1}) {
            double sheets = 1e9, steel = -1e9;
            for (const auto& t : made.triangles(level))
                for (const auto& p : t.p) (t.stuff == Stuff::steel ? steel = (std::max)(steel, p.x) : sheets = (std::min)(sheets, p.x));
            check(sheets > steel + 0.004, "the sheets off their posts and rails by " + text(sheets - steel));
        }
    }
    // A hollow under a panel: its plinth reaches the ground there.
    {
        scene::Scene scene;
        auto& object = add_fence(scene, {{0.0, 0.0, 0.0}, {0.0, 0.0, 4.0}}, kind_of(track::FenceKind::concrete));
        object.get<track::TrackFence>()->levels = {0.0, -0.5, -0.9, -0.5, 0.0};
        double low = 1e9;
        for (const auto& t : make(scene, object).triangles(0))
            if (t.stuff == Stuff::wall)
                for (const auto& p : t.p) low = (std::min)(low, p.y);
        check(low < -0.9, "its foot under the hollow: " + text(low));
    }
    // At a corner two panels meet on one line; both faces of both.
    {
        scene::Scene scene;
        auto& object = add_fence(scene, {{0.0, 0.0, 0.0}, {0.0, 0.0, 8.0}, {8.0, 0.0, 8.0}}, kind_of(track::FenceKind::wall));
        std::set<std::pair<long, long>> first, second;
        for (const auto& t : make(scene, object).triangles(0)) {
            if (t.stuff != Stuff::wall) continue;
            for (const auto& p : t.p)
                if (glm::length(plan_of(p) - glm::dvec2{0.0, 8.0}) < 0.3)
                    (std::abs(t.n[0].x) > 0.5 ? first : second).insert({std::lround(p.x * 1000.0), std::lround(p.z * 1000.0)});
        }
        check(first == second && first == std::set<std::pair<long, long>>{{125, 7875}, {-125, 8125}}, "they meet at the corner: " + std::to_string(first.size()) + ", " + std::to_string(second.size()));
    }
    // The renderer's model of it: every stuff has its look, both renderers.
    {
        scene::Scene scene;
        auto& object = add_fence(scene, {{0.0, 0.0, 0.0}, {0.0, 0.0, 30.0}}, kind_of(track::FenceKind::mesh));
        const auto made = make(scene, object);
        const auto built = renderer::build_structure_model(made.pieces[0]);
        check(built.error.empty() && assets::import_msts_shape(built.model).ok(), "a model: " + built.error);
        int wires = 0, solid = 0;
        for (std::size_t i = 0; i < built.primitives.size(); ++i) (built.model.shader_names[built.model.primitive_states[i].shader_index] == "BlendATexDiff" ? wires : solid) += 1;
        check(wires > 0 && solid > 0, "one sees through its wires, not through its posts");
    }
}

// ---- The scene, the placer ----

void scene_tests() {
    scene::Scene scene;
    auto& on = add_track(scene, {{0.0, 0.0}, {0.0, 300.0}});
    auto f = kind_of(track::FenceKind::sheet);
    f.paint = track::FencePaint::brown;
    f.material.path = "Content/Materials/x.material.json5";
    f.gates = {{30.0, 4.0}};
    auto& by_points = add_fence(scene, {{20.0, 5.0, 0.0}, {20.0, 5.0, 150.0}, {90.0, 5.0, 220.0}}, f, {20.0, 5.0, 0.0});
    ground(by_points, scene, waves);
    auto& along = beside(scene, on, 20.0, 120.0, 4.0, track::TrackSide::left);
    const auto written = scene::save_scene(scene);
    const auto read = scene::load_scene(written, registry());
    check(read.ok() && scene::save_scene(*read.scene) == written, "written and read, the same: " + read.error);
    const auto* object = read.ok() ? read.scene->find(by_points.id()) : nullptr;
    const auto* back = object ? object->get<track::TrackFence>() : nullptr;
    check(back && static_cast<const track::FenceFields&>(*back) == static_cast<const track::FenceFields&>(*by_points.get<track::TrackFence>()), "every field of it");

    track::TrackPlacer placer;
    const auto told = [&](const scene::Object& object) {
        std::vector<std::pair<std::uint32_t, std::shared_ptr<const formats::StructureShape>>> out;
        for (const auto& [tile, placed] : placer.place(scene, {}).tiles)
            for (const auto& p : placed)
                if (p.part.object == object.id() && p.part.kind == track::TrackPart::Kind::fence) out.emplace_back(p.placement.uid, p.placement.structure);
        return out;
    };
    const auto first = told(by_points);
    check(first.size() == 2 && first[0].second && first[0].second->materials.size() == 1, "placed in pieces, with its material: " + std::to_string(first.size()));
    check(told(by_points) == first, "nothing changed: the same meshes");
    const auto beside_it = told(along);
    check(beside_it.size() == 1, "one along the track");
    by_points.get<track::TrackFence>()->levels[3] += 0.5;
    check(told(by_points) != first && told(along) == beside_it, "its ground changed: made anew, it alone");
    const auto lower = told(by_points);
    by_points.transform().position.y += 1.0;
    check(told(by_points) != lower, "higher with its object");
    by_points.active = false;
    check(told(by_points).empty(), "hidden: none");
}

// ---- "Problems" ----

std::vector<std::string> issues(const scene::Scene& scene) {
    std::vector<std::string> out;
    for (const auto& i : track::check_fences(scene, {})) out.push_back(track::track_issue_message(i));
    return out;
}
std::string joined(const std::vector<std::string>& all) {
    std::string out = std::to_string(all.size()) + ":";
    for (const auto& a : all) out += " [" + a + "]";
    return out;
}

void issue_tests() {
    const auto fence_and_track = [](const double x, const track::FenceKind kind, const double height = 0.0) {
        scene::Scene scene;
        add_track(scene, {{0.0, -200.0}, {0.0, 200.0}}, 0.0, height);
        add_fence(scene, {{x, 0.0, -50.0}, {x, 0.0, 50.0}}, kind_of(kind));
        return issues(scene);
    };
    auto found = fence_and_track(2.45, track::FenceKind::concrete);
    check(found.empty(), "a tall one 2.45 m away: none: " + joined(found));
    found = fence_and_track(2.2, track::FenceKind::concrete);
    check(found == std::vector<std::string>{"the fence stands 2.20 m from a track's axis, 2.45 m needed"}, "a tall one 2.20 m away: " + joined(found));
    found = fence_and_track(2.2, track::FenceKind::railing);
    check(found.empty(), "a railing of a platform's height there: none: " + joined(found));
    found = fence_and_track(1.8, track::FenceKind::railing);
    check(found.size() == 1, "too near for it too: " + joined(found));
    found = fence_and_track(2.2, track::FenceKind::concrete, 7.0);
    check(found.empty(), "under a bridge: none: " + joined(found));
    {
        // In a curve more room.
        scene::Scene scene;
        auto& on = add_track(scene, {{0.0, 0.0}, {0.0, 400.0}, {300.0, 700.0}}, 300.0);
        auto& object = beside(scene, on, 200.0, 200.0, 2.5, track::TrackSide::right);
        found = issues(scene);
        check(found.size() == 1, "2.50 m away in a curve R 300, 2.57 needed: " + joined(found));
        object.get<track::TrackAttachment>()->sideways = 2.6;
        found = issues(scene);
        check(found.empty(), "2.60 m away: none: " + joined(found));
    }
    const auto across = [](const bool road, const std::vector<track::FenceGate>& gates) {
        scene::Scene scene;
        if (road) {
            auto& object = scene.create("road");
            auto& r = object.add<track::TrackRoad>();
            for (const double x : {-60.0, 60.0}) r.points.push_back({.place = {x, 0.0, 0.0}});
        } else {
            add_track(scene, {{-60.0, 0.0}, {60.0, 0.0}});
        }
        auto f = kind_of(track::FenceKind::mesh);
        f.gates = gates;
        add_fence(scene, {{0.0, 0.0, -50.0}, {0.0, 0.0, 50.0}}, f);
        return issues(scene);
    };
    found = across(false, {});
    check(found == std::vector<std::string>{"the fence goes across a track"}, "across a track: " + joined(found));
    found = across(false, {{50.0, 6.0}});
    check(found.empty(), "a gate there: none: " + joined(found));
    found = across(true, {});
    check(found == std::vector<std::string>{"the fence goes across a road: a gate is needed there"}, "across a road: " + joined(found));
    found = across(true, {{50.0, 6.0}});
    check(found.empty(), "a gate there: none: " + joined(found));
    {
        scene::Scene scene;
        auto& object = scene.create("fence");
        object.add<track::TrackAttachment>();
        object.add<track::TrackFence>().length = 50.0;
        found = issues(scene);
        check(found == std::vector<std::string>{"the fence is on no track"}, "its track gone: " + joined(found));
    }
}

} // namespace

int main() {
    spans_tests();
    beside_a_track();
    mesh_tests();
    scene_tests();
    issue_tests();
    if (failures) std::cerr << failures << " failure(s)\n";
    else std::cout << "fences: ok\n";
    return failures ? 1 : 0;
}
