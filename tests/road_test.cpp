// Roads (docs/editor.md, "Roads"; track/road.hpp), no window: the line and
// its corners; the heights laid on the ground (smooth, no steeper than
// asked, through a crossing's rail heads); the tracks and the roads it
// meets; the mesh: whole over its pieces, over the ground, its deck in the
// rails' plane with grooves for the flanges at any angle, its mouths from
// edge to edge, the white lines; the scene written and read; the model the
// renderer makes of it.

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <numbers>
#include <set>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <openrts/assets/msts_shape_import.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/catenary.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/track/road.hpp>

#include "../renderer/src/structure_shape.hpp"
#include "../renderer/src/structure_surfaces.hpp"

using namespace openrts;
using Stuff = formats::StructureStuff;

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (condition) return;
    if (++failures <= 60) std::cerr << "FAIL: " << what << "\n";
}
bool near(const double a, const double b, const double within) { return std::abs(a - b) <= within; }
std::string text(const double v) { return std::to_string(v); }

scene::Registry& registry() {
    static scene::Registry r = [] {
        scene::Registry made;
        scene::register_scene_components(made);
        track::register_track_components(made);
        return made;
    }();
    return r;
}

track::RoadFields road_of(const std::vector<glm::dvec3>& points, const double width = 6.0) {
    track::RoadFields road;
    road.width = width;
    for (const auto& p : points) road.points.push_back({p, 0.0});
    return road;
}

scene::Object& add_track(scene::Scene& scene, const glm::dvec3& origin, const std::vector<glm::dvec2>& points, const double radius = 0.0,
                         const float cant = 0.0f) {
    auto& object = scene.create("track");
    object.transform().position = origin;
    auto& a = object.add<track::TrackAlignment>();
    for (const auto& p : points) a.points.push_back({.position = p, .radius = radius, .cant = cant});
    return object;
}

glm::vec3 at(const formats::StructureShape& s, const std::uint32_t i) {
    const auto& p = s.vertices[i].position;
    return {p[0], p[1], p[2]};
}

using Of = std::function<bool(Stuff)>;
bool any_stuff(const Stuff) { return true; }
bool top_stuff(const Stuff s) { return s != Stuff::shoulder; }

// The surface over a place, from its triangles: the highest of `of`; far
// below where there is none.
constexpr double nothing = -1e9;
double over(const formats::StructureShape& s, const glm::dvec3& origin, const double x, const double z, const int level, const Of& of) {
    double best = nothing;
    const double px = x - origin.x, pz = z - origin.z;
    for (const auto& part : s.parts) {
        if (part.level != level || !of(part.stuff)) continue;
        for (std::uint32_t i = part.first; i + 2 < part.first + part.count; i += 3) {
            const auto a = at(s, s.indices[i]), b = at(s, s.indices[i + 1]), c = at(s, s.indices[i + 2]);
            const double d = (static_cast<double>(b.z) - c.z) * (static_cast<double>(a.x) - c.x) + (static_cast<double>(c.x) - b.x) * (static_cast<double>(a.z) - c.z);
            if (std::abs(d) < 1e-7) continue;
            const double u = ((static_cast<double>(b.z) - c.z) * (px - c.x) + (static_cast<double>(c.x) - b.x) * (pz - c.z)) / d;
            const double v = ((static_cast<double>(c.z) - a.z) * (px - c.x) + (static_cast<double>(a.x) - c.x) * (pz - c.z)) / d;
            if (u < -1e-4 || v < -1e-4 || u + v > 1.0 + 1e-4) continue;
            best = (std::max)(best, origin.y + u * a.y + v * b.y + (1.0 - u - v) * c.y);
        }
    }
    return best;
}

// A road's pieces made once, asked many times.
struct Laid {
    track::RoadShape shape;
    std::vector<formats::StructureShape> pieces;
    explicit Laid(track::RoadShape made) : shape(std::move(made)) {
        for (std::size_t i = 0; i < shape.pieces(); ++i) pieces.push_back(shape.piece(i));
    }
    [[nodiscard]] double over(const double x, const double z, const int level = 0, const Of& of = any_stuff) const {
        double best = nothing;
        for (std::size_t i = 0; i < pieces.size(); ++i) best = (std::max)(best, ::over(pieces[i], shape.piece_origin(i), x, z, level, of));
        return best;
    }
};
Laid laid(const track::RoadFields& road, track::RoadSetting setting = {}) { return Laid(track::RoadShape(road, track::RoadLine(road), std::move(setting))); }

double area(const formats::StructureShape& s, const Stuff stuff, const int level) {
    double sum = 0.0;
    for (const auto& part : s.parts)
        if (part.level == level && part.stuff == stuff)
            for (std::uint32_t i = part.first; i + 2 < part.first + part.count; i += 3)
                sum += 0.5 * glm::length(glm::cross(at(s, s.indices[i + 1]) - at(s, s.indices[i]), at(s, s.indices[i + 2]) - at(s, s.indices[i])));
    return sum;
}

// ---- The line ----

void line_tests() {
    const track::RoadLine straight(road_of({{0, 0, 0}, {0, 0, 100}}));
    check(near(straight.length(), 100.0, 1e-9), "a straight's length");
    check(near(straight.at(40.0).position.z, 40.0, 1e-9) && near(straight.at(40.0).heading, 0.0, 1e-12), "a straight's place");
    const auto foot = straight.nearest({3.0, 40.0});
    check(near(foot.at, 40.0, 1e-9) && near(foot.aside, 3.0, 1e-9), "to the right of the way: +");

    // A corner is rounded, its point passed no farther than 10 m.
    const track::RoadLine corner(road_of({{0, 0, 0}, {0, 0, 200}, {200, 0, 200}}));
    check(corner.sharpest() > 20.0 && corner.sharpest() < 60.0, "a right angle's radius " + text(corner.sharpest()));
    const auto by = corner.nearest({0.0, 200.0});
    check(by.distance < 10.01 && by.distance > 5.0, "a corner passed by " + text(by.distance));
    check(near(corner.corners()[1].at, by.at, 0.01), "a corner's place is its arc's middle");
    for (double s = 0.5; s < corner.length(); s += 0.5) {
        const auto a = corner.plan(s - 0.5), b = corner.plan(s);
        check(near(glm::length(b.position - a.position), 0.5, 0.01), "the line goes on evenly at " + text(s));
        check(std::abs(track::wrap_angle(b.heading - a.heading)) < 0.5 / 20.0 + 1e-6, "no kink at " + text(s));
        const auto p = corner.nearest(b.position + track::right(b.heading) * 2.0);
        check(near(p.at, s, 1e-6) && near(p.aside, 2.0, 1e-6), "the nearest place back at " + text(s));
    }
    // To the left the same.
    const track::RoadLine left(road_of({{0, 0, 0}, {0, 0, 200}, {-200, 0, 200}}));
    for (double s = 0.0; s < left.length(); s += 3.0) {
        const auto b = left.plan(s);
        const auto p = left.nearest(b.position - track::right(b.heading) * 2.0);
        check(near(p.at, s, 1e-6) && near(p.aside, -2.0, 1e-6), "the nearest place back, turning left, at " + text(s));
    }
    // Its own radius; no more than there is room for.
    auto own = road_of({{0, 0, 0}, {0, 0, 200}, {200, 0, 200}});
    own.points[1].radius = 80.0;
    check(near(track::RoadLine(own).sharpest(), 80.0, 1e-6), "a point's own radius");
    own.points[1].radius = 500.0;
    check(near(track::RoadLine(own).sharpest(), 200.0, 1e-6), "a radius with no room for it is as much as there is");
    // A zigzag: two corners share the straight between.
    const track::RoadLine zigzag(road_of({{0, 0, 0}, {0, 0, 30}, {20, 0, 40}, {20, 0, 80}}));
    check(zigzag.ok() && zigzag.length() < 30.0 + 22.4 + 40.0 && zigzag.length() > 85.0, "a zigzag's length " + text(zigzag.length()));
    check(!track::RoadLine(road_of({{0, 0, 0}, {0, 0, 0.01}})).ok(), "two points in one place are no road");

    // Seen from another object's space.
    scene::Transform a, b;
    a.position = {100, 5, 200};
    b.position = {50, 1, 100};
    a.rotation = glm::angleAxis(std::numbers::pi_v<float> / 2.0f, glm::vec3{0, 1, 0});
    const auto moved = corner.moved(a, b);
    const auto want = glm::dquat(a.rotation) * corner.at(70.0).position + a.position - b.position;
    check(glm::length(moved.at(70.0).position - want) < 1e-3, "a line moved to another space");
}

// ---- The heights ----

void level_tests() {
    const double length = 400.0;
    const auto n = track::road_level_count(length);
    check(n == 81, "a height every 5 m");
    std::vector<double> ground(n);
    for (std::size_t i = 0; i < n; ++i)
        ground[i] = 100.0 + 3.0 * std::sin(static_cast<double>(i) * 5.0 / 400.0 * 2.0 * std::numbers::pi) + (i % 2 ? 0.4 : -0.4);
    const auto levels = track::road_levels(length, ground, {}, 60.0, 0.08);
    double most = 0.0, rough = 0.0;
    for (std::size_t i = 1; i + 1 < n; ++i) {
        most = (std::max)(most, std::abs(levels[i] - (ground[i] + (i % 2 ? -0.4 : 0.4))));
        rough = (std::max)(rough, std::abs(levels[i - 1] - 2.0 * levels[i] + levels[i + 1]));
    }
    check(most < 0.35, "the ground's long waves are followed, off by " + text(most));
    check(rough < 0.05, "its bumps are not, a bend of " + text(rough));
    // A step no road climbs.
    for (std::size_t i = 0; i < n; ++i) ground[i] = i < n / 2 ? 0.0 : 20.0;
    const auto climb = track::road_levels(length, ground, {}, 30.0, 0.08);
    double steep = 0.0;
    for (std::size_t i = 1; i < n; ++i) steep = (std::max)(steep, std::abs(climb[i] - climb[i - 1]) / 5.0);
    check(steep < 0.085, "no steeper than asked: " + text(steep));
    check(near(climb.front(), 0.0, 1.5) && near(climb.back(), 20.0, 1.5), "both sides of the step reached");
    // Held at a crossing.
    const std::vector<double> flat(n, 0.0);
    const track::RoadHold holds[]{{203.0, 1.2, 0.02}};
    auto road = road_of({{0, 0, 0}, {0, 0, length}});
    road.levels = track::road_levels(length, flat, holds, 60.0, 0.05);
    const track::RoadLine line(road);
    check(near(line.height(203.0), 1.2, 0.02), "held at the rails: " + text(line.height(203.0)));
    check(near(line.at(203.0).grade, 0.02, 0.012), "with the slope there: " + text(line.at(203.0).grade));
    check(std::abs(line.height(100.0)) < 0.05 && std::abs(line.height(300.0)) < 0.05, "and on the ground away from them");
}

// ---- The crossings ----

struct Crossed {
    scene::Scene scene;
    track::RoadFields road;
    std::vector<track::RoadCrossing> crossings;
    track::TrackPathIndex tracks;
};
// A road over tracks: `angle` degrees between them, their cant.
std::unique_ptr<Crossed> crossed(const double angle, const int tracks, const float cant, const double apart = 4.1, const double radius = 0.0) {
    auto made = std::make_unique<Crossed>();
    auto& c = *made;
    const double a = angle * std::numbers::pi / 180.0;
    const glm::dvec2 way{std::sin(a), std::cos(a)}, side{std::cos(a), -std::sin(a)};
    for (int i = 0; i < tracks; ++i) {
        const auto middle = glm::dvec2{0.0, 100.0} + side * (apart * i);
        if (radius > 0.0) {
            // An arc about the crossing: its corner lies outside it.
            const double turn = 0.5, tangent = radius * std::tan(turn * 0.5);
            const auto bend = middle - side * (radius / std::cos(turn * 0.5) - radius);
            const auto turned = [&](const double by) { return glm::dvec2{std::sin(a + by), std::cos(a + by)}; };
            add_track(c.scene, {0, 0, 0}, {bend - turned(-turn * 0.5) * (tangent + 5.0), bend, bend + turned(turn * 0.5) * (tangent + 5.0)}, radius, cant);
        } else {
            add_track(c.scene, {0, 0, 0}, {middle - way * 80.0, middle + way * 80.0}, 0.0, cant);
        }
    }
    c.road = road_of({{0, 0, 0}, {0, 0, 200}});
    c.tracks = track::index_track_paths(c.scene, {});
    c.crossings = track::find_road_crossings(track::RoadLine(c.road), c.tracks, {});
    return made;
}

void crossing_tests() {
    constexpr double heads = track::catenary_rail_top;
    for (const double angle : {90.0, 60.0, 35.0, 125.0, -90.0}) {
        for (const auto& [count, apart] : {std::pair{1, 4.1}, std::pair{2, 4.1}, std::pair{2, 3.3}}) {
            const auto made = crossed(angle, count, 0.0f, apart);
            auto& c = *made;
            const auto name = "at " + text(angle) + ", " + std::to_string(count) + " tracks, " + text(apart) + " m: ";
            check(c.crossings.size() == static_cast<std::size_t>(count), name + "found " + std::to_string(c.crossings.size()));
            if (c.crossings.size() != static_cast<std::size_t>(count)) continue;
            // The rail heads over the road's own height: it comes up to them.
            c.road.crossings = c.crossings;
            c.road.levels.assign(41, 0.10);
            const auto shape = laid(c.road);
            check(shape.shape.decks().size() == static_cast<std::size_t>(count), name + "a deck each");
            for (const auto& crossing : c.crossings) {
                const double h = crossing.heading * std::numbers::pi / 180.0;
                const auto along = track::ahead(h), right = track::right(h);
                const glm::dvec2 middle{crossing.place.x, crossing.place.z};
                for (const double u : {-2.0, 0.0, 2.0}) {
                    const auto on = [&](const double aside) {
                        const auto p = middle + along * u + right * aside;
                        return shape.over(p.x, p.y);
                    };
                    for (const double aside : {-1.9, -1.0, 0.0, 0.6, 1.0, 1.9})
                        check(on(aside) < heads - 0.002 && on(aside) > heads - 0.012, name + "the deck level with the rail heads at " + text(aside) + ": " + text(on(aside)));
                    // The grooves: nothing but what lies under them.
                    for (const double aside : {-0.76, -0.70, 0.70, 0.76, 0.83})
                        check(on(aside) < heads - 0.1, name + "a groove at " + text(aside) + ": " + text(on(aside)));
                }
            }
            // Two decks lie side by side, not one over the other.
            double tops = 0.0, covered = 0.0;
            constexpr double grid = 0.1;
            for (const auto& piece : shape.pieces)
                for (const auto& part : piece.parts)
                    if (part.level == 0 && part.stuff == Stuff::concrete)
                        for (std::uint32_t i = part.first; i + 2 < part.first + part.count; i += 3) {
                            const auto n = glm::cross(at(piece, piece.indices[i + 1]) - at(piece, piece.indices[i]), at(piece, piece.indices[i + 2]) - at(piece, piece.indices[i]));
                            if (n.y > 0.99f * glm::length(n)) tops += 0.5 * glm::length(n);
                        }
            for (double x = -6.0; x < 6.0; x += grid)
                for (double z = 80.0; z < 120.0; z += grid)
                    if (shape.over(x + 0.013, z + 0.017, 0, [](const Stuff s) { return s == Stuff::concrete; }) > 0.0) covered += grid * grid;
            check(tops > 10.0 && std::abs(tops - covered) < tops * 0.03, name + "the decks' tops, m2: " + text(tops) + " over " + text(covered));
            // The surface goes on from the deck without a step, over the whole width.
            for (const double x : {-2.9, 0.0, 2.9})
                for (double z = 60.0; z < 140.0; z += 0.25) {
                    const double y = shape.over(x, z, 0, top_stuff), next = shape.over(x, z + 0.25, 0, top_stuff);
                    if (y < -10.0 || next < -10.0) continue; // a groove
                    check(std::abs(next - y) < 0.05, name + "a step of " + text(next - y) + " at " + text(x) + ", " + text(z));
                }
        }
    }
    // Two track objects meet on the road: one crossing, whichever side of it the joint falls.
    for (double angle = 35.0; angle < 146.0; angle += 5.5)
        for (const double off : {0.0, 1e-9, -1e-9, 0.004, -0.004}) {
            scene::Scene scene;
            const double a = angle * std::numbers::pi / 180.0;
            const glm::dvec2 way{std::sin(a), std::cos(a)}, joint = glm::dvec2{0.0, 100.0} + way * off;
            add_track(scene, {0, 0, 0}, {joint - way * 47.3, joint}, 0.0, 0.0f);
            add_track(scene, {0, 0, 0}, {joint, joint + way * 51.7}, 0.0, 0.0f);
            const auto found = track::find_road_crossings(track::RoadLine(road_of({{0, 0, 0}, {0, 0, 200}})), track::index_track_paths(scene, {}), {});
            check(found.size() == 1, "tracks joined on the road at " + text(angle) + ", " + text(off) + ": " + std::to_string(found.size()) + " crossings");
        }
    // Just past the points of a turnout: one crossing for both its ways; far from them each its own.
    for (const auto& [from, count] : {std::pair{2.0, 1u}, std::pair{40.0, 2u}}) {
        scene::Scene scene;
        const glm::dvec2 toe{-from, 100.0};
        add_track(scene, {0, 0, 0}, {toe, toe + glm::dvec2{90.0, 0.0}});
        add_track(scene, {0, 0, 0}, {toe, toe + glm::dvec2{90.0, 9.0}});
        const auto found = track::find_road_crossings(track::RoadLine(road_of({{0, 0, 0}, {0, 0, 200}})), track::index_track_paths(scene, {}), {});
        check(found.size() == count, "a turnout " + text(from) + " m off: " + std::to_string(found.size()) + " crossings");
    }
    // Too sharp: no deck, and it is told by the shape.
    const auto sharp = crossed(20.0, 1, 0.0f);
    check(sharp->crossings.size() == 1, "a sharp crossing is found");
    sharp->road.crossings = sharp->crossings;
    check(laid(sharp->road).shape.decks().empty(), "a sharp crossing has no deck");
    // A bridge: the ground 5 m under the rails.
    check(track::find_road_crossings(track::RoadLine(sharp->road), sharp->tracks, [](const glm::dvec2&) { return std::optional(-5.0); }).empty(),
          "a track on a bridge is not crossed");
    // The cant: the deck lies in the rails' plane.
    const auto tilted = crossed(90.0, 1, 100.0f, 4.1, 600.0);
    check(tilted->crossings.size() == 1, "a curve is crossed");
    if (tilted->crossings.size() != 1) return;
    const auto& t = tilted->crossings.front();
    check(near(std::abs(t.tilt), 0.1 / 1.5, 1e-4), "its tilt " + text(t.tilt));
    tilted->road.crossings = tilted->crossings;
    tilted->road.levels.assign(41, 0.3);
    const auto shape = laid(tilted->road);
    const auto line = track::track_path(*tilted->scene.ordered().front(), 0, {});
    for (const double u : {-2.5, 0.0, 2.5}) {
        const auto there = line->pose(t.distance + u);
        check(there.curvature != 0.0, "a curve it is");
        for (const double aside : {-1.8, -0.4, 0.4, 1.8}) {
            const auto p = track::over_track(there, aside, 0.0);
            check(near(shape.over(p.x, p.z), p.y, 0.02), "the deck in the rails' plane at " + text(aside) + ": " + text(shape.over(p.x, p.z) - p.y));
        }
        for (const double aside : {-0.74, 0.74}) {
            const auto p = track::over_track(there, aside, 0.0);
            check(shape.over(p.x, p.z) < p.y - 0.1, "in a curve the grooves follow the rails");
        }
    }
}

// ---- The surface ----

void surface_tests() {
    // Over its pieces: whole, each metre of it the road's width, the same at each level.
    auto road = road_of({{0, 0, 0}, {0, 0, 150}, {120, 0, 260}, {120, 0, 420}});
    road.marking = track::RoadMarking::full;
    const track::RoadLine line(road);
    const auto shape = laid(road);
    check(shape.pieces.size() == track::road_piece_count(line.length()) && shape.pieces.size() == 5, "in " + std::to_string(shape.pieces.size()) + " pieces");
    double tops = 0.0;
    for (std::size_t i = 0; i < shape.pieces.size(); ++i) {
        const auto& piece = shape.pieces[i];
        tops += area(piece, Stuff::asphalt, 0) + area(piece, Stuff::paint, 0);
        check(area(piece, Stuff::paint, 0) > 10.0, "white lines in piece " + std::to_string(i));
        check(area(piece, Stuff::paint, 1) == 0.0, "none of them far off");
        for (const auto& v : piece.vertices) {
            const glm::vec3 n{v.normal[0], v.normal[1], v.normal[2]};
            check(near(glm::length(n), 1.0, 1e-4) && n.y > 0.3f, "a normal up");
        }
        for (const auto index : piece.indices) check(index < piece.vertices.size(), "an index of its own");
        // Its triangles' winding as the shapes': their fronts up.
        for (std::size_t k = 0; k + 2 < piece.indices.size(); k += 3) {
            const auto a = at(piece, piece.indices[k]), b = at(piece, piece.indices[k + 1]), c = at(piece, piece.indices[k + 2]);
            check(glm::cross(b - a, c - a).y >= -1e-6f, "a triangle turned over");
        }
        check(!piece.footprint.empty(), "what it covers");
    }
    check(near(tops, line.length() * 6.0, line.length() * 0.03), "the carriageway's area " + text(tops) + " of " + text(line.length() * 6.0));
    for (double s = 0.3; s < line.length(); s += 1.7) {
        const auto pose = line.plan(s);
        for (const double q : {-2.9, -1.4, 0.0, 1.4, 2.9}) {
            const auto p = pose.position + track::right(pose.heading) * q;
            for (const int level : {0, 1}) {
                const double y = shape.over(p.x, p.y, level, top_stuff);
                check(near(y, -0.02 * std::abs(q), level == 0 ? 0.006 : 0.03), "the crown at " + text(s) + ", " + text(q) + ": " + text(y));
            }
            check(near(shape.shape.surface(s, q), -0.02 * std::abs(q), 1e-9), "and asked");
        }
        const auto beside = pose.position + track::right(pose.heading) * 3.5;
        const double y = shape.over(beside.x, beside.y);
        check(y < -0.06 && y > -0.12, "the shoulder lies lower: " + text(y));
        const auto down = pose.position + track::right(pose.heading) * 5.9;
        check(shape.over(down.x, down.y) < -1.0, "its slope goes into the ground");
    }
    // No white on gravel, nor when not asked for.
    auto gravel = road;
    gravel.surface = track::RoadSurface::gravel;
    check(area(laid(gravel).pieces[0], Stuff::paint, 0) == 0.0, "no lines on gravel");
    // The shoulder lies a step lower than hard asphalt: the step is shut, each edge of it on both.
    {
        const auto& piece = shape.pieces[0];
        double shut = 0.0;
        for (const auto& part : piece.parts)
            if (part.level == 0 && part.stuff == Stuff::asphalt)
                for (std::uint32_t i = part.first; i + 2 < part.first + part.count; i += 3) {
                    const auto n = glm::cross(at(piece, piece.indices[i + 1]) - at(piece, piece.indices[i]), at(piece, piece.indices[i + 2]) - at(piece, piece.indices[i]));
                    if (n.y < 0.5f * glm::length(n)) shut += 0.5 * glm::length(n);
                }
        check(near(shut, 2.0 * 100.0 * std::hypot(0.012, 0.004), 0.4), "the step at its edges is shut, m2: " + text(shut));
    }
    auto plain = road;
    plain.marking = track::RoadMarking::none;
    check(area(laid(plain).pieces[0], Stuff::paint, 0) == 0.0, "no lines when not asked for");
    auto centre = road;
    centre.marking = track::RoadMarking::centre;
    // A quarter of it is white: 2 m, and 6 m between.
    const double white = area(laid(centre).pieces[0], Stuff::paint, 0);
    check(near(white, line.length() / 5.0 * 0.12 / 4.0, 0.3), "the middle line's area " + text(white));
    // A material of its own.
    auto own = road;
    own.material.path = "Materials/wood.material.json5";
    const auto with = laid(own);
    check(with.pieces[0].materials.size() == 1
              && std::any_of(with.pieces[0].parts.begin(), with.pieces[0].parts.end(), [](const auto& p) { return p.material == 1; }),
          "its own material on it");
    check(with.pieces[0].hash != shape.pieces[0].hash, "another road by its hash");
}

// ---- The other roads ----

void mouth_tests() {
    for (const double angle : {90.0, 55.0, 125.0}) {
        const auto name = "at " + text(angle) + ": ";
        scene::Scene scene;
        auto& big = scene.create("big");
        big.transform().position = {10, 2, 0};
        auto& a = big.add<track::TrackRoad>();
        a = road_of({{-10, 0, -100}, {-10, 0, 100}}, 7.0);
        a.marking = track::RoadMarking::full;
        auto& small = scene.create("small");
        small.transform().position = {0, 2, 0};
        auto& b = small.add<track::TrackRoad>();
        const double w = angle * std::numbers::pi / 180.0;
        b = road_of({{0, 0, 0}, {std::sin(w) * 80.0, 0, std::cos(w) * 80.0}}, 5.0);
        const auto line_a = track::RoadLine(a).moved(big.transform(), small.transform());
        const track::OtherRoad others[]{{big.id(), &line_a, 7.0}};
        b.joins = track::find_road_joins(track::RoadLine(b), 5.0, others);
        check(b.joins.size() == 1 && b.joins.front().kind == track::RoadJoinKind::start && near(b.joins.front().road_at, 100.0, 0.01),
              name + "it begins on the other");
        if (b.joins.size() != 1) continue;
        const track::RoadScene roads(scene);
        const auto sb = laid(b, roads.setting(small)), sa = laid(a, roads.setting(big));
        const auto on_big = roads.setting(big).mouths;
        check(on_big.size() == 1 && on_big.front().side == 1 && on_big.front().from < 97.0 && on_big.front().to > 103.0, name + "the other knows of its mouth");
        // From one road onto the other: no hole and no step.
        const glm::dvec2 way{std::sin(w), std::cos(w)};
        const auto both = [&](const double x, const double z) { return (std::max)(sb.over(x, z, 0, top_stuff), sa.over(x - 10.0, z, 0, top_stuff)); };
        for (const double q : {-2.0, 0.0, 2.0}) {
            double before = nothing;
            for (double t = 0.0; t < 60.0; t += 0.2) {
                const auto p = way * t + glm::dvec2{way.y, -way.x} * q;
                const double y = both(p.x, p.y);
                check(y > -1.0, name + "a hole at " + text(t) + ", " + text(q));
                if (before > -10.0) check(std::abs(y - before) < 0.03, name + "a step of " + text(y - before) + " at " + text(t));
                before = y;
            }
        }
        // Wider at the edge than the road; the other's shoulder under it.
        double least = 1e9, most = -1e9;
        for (double z = -40.0; z < 40.0; z += 0.1)
            if (sb.over(3.55, z, 0, top_stuff) > -1.0) least = (std::min)(least, z), most = (std::max)(most, z);
        check(most - least > 5.0 / std::sin(w) + 6.0, name + "its mouth is " + text(most - least) + " m wide");
        for (double z = least + 0.4; z < most - 0.4; z += 0.2)
            for (const double x : {3.6, 3.9, 4.3}) {
                const double y = sb.over(x, z, 0, top_stuff);
                if (y > -1.0)
                    check(y > sa.over(x - 10.0, z, 0, [](const Stuff s) { return s == Stuff::shoulder; }),
                          name + "the other's shoulder shows through at " + text(x) + ", " + text(z));
            }
        // The big road's edge line stops there.
        const Of paint = [](const Stuff s) { return s == Stuff::paint; };
        check(sa.over(3.26 - 10.0, 0.0, 0, paint) < -1.0 && sa.over(3.26 - 10.0, 60.0, 0, paint) > -1.0 && sa.over(-3.26 - 10.0, 0.0, 0, paint) > -1.0,
              name + "the edge line stops at the mouth, on its side alone");
    }
    // A crossroads: flat, the lesser road cut at both edges.
    scene::Scene scene;
    auto& big = scene.create("big");
    auto& a = big.add<track::TrackRoad>();
    a = road_of({{0, 0, -100}, {0, 0, 100}}, 7.0);
    auto& small = scene.create("small");
    auto& b = small.add<track::TrackRoad>();
    b = road_of({{-90, 0, 10}, {90, 0, 10}}, 6.0);
    const track::RoadLine line_a(a);
    const track::OtherRoad others[]{{big.id(), &line_a, 7.0}};
    b.joins = track::find_road_joins(track::RoadLine(b), 6.0, others);
    check(b.joins.size() == 1 && b.joins.front().kind == track::RoadJoinKind::across, "a crossroads");
    if (b.joins.size() == 1) {
        const track::RoadScene roads(scene);
        const auto sb = laid(b, roads.setting(small)), sa = laid(a, roads.setting(big));
        for (double x = -40.0; x < 40.0; x += 0.25) {
            const double y = (std::max)(sa.over(x, 10.0, 0, top_stuff), sb.over(x, 10.0, 0, top_stuff));
            check(near(y, 0.0, 0.01), "the crossroads is flat at " + text(x) + ": " + text(y));
        }
        check(sb.over(0.0, 10.0) < -10.0, "the lesser road is not laid over the other");
        check(near(sa.over(3.4, 60.0, 0, top_stuff), -0.068, 0.004), "the crown is back away from it");
        check(near(sa.over(3.4, 10.0, 0, top_stuff), 0.0, 0.004), "and gone on it");
    }
    // Gone a little past it: an end at it, no stub on its far side; and it is no crossroads for the other.
    auto stub = road_of({{-90, 0, 10}, {9, 0, 10}}, 6.0);
    stub.joins = track::find_road_joins(track::RoadLine(stub), 6.0, others);
    check(stub.joins.size() == 1 && stub.joins.front().kind == track::RoadJoinKind::end && near(stub.joins.front().at, 90.0, 0.01), "an end a little past it is an end at it");
    check(near(track::road_extent(stub, 99.0).second, 90.0, 0.01) && track::road_extent(stub, 99.0).first == 0.0, "and the road goes no farther");
    const track::RoadLine line_stub(stub);
    const track::OtherRoad short_one[]{{small.id(), &line_stub, 6.0}};
    check(track::find_road_joins(line_a, 7.0, short_one).empty(), "the other joins nothing there");
    const track::RoadLine line_b(b);
    const track::OtherRoad lesser[]{{small.id(), &line_b, 6.0, false}};
    check(track::find_road_joins(line_a, 7.0, lesser).empty(), "nor does the one that goes through join the lesser");
    // End to end: no mouth. Side by side: neither.
    check(track::find_road_joins(track::RoadLine(road_of({{0, 0, 100}, {20, 0, 190}})), 6.0, others).empty(), "two roads end to end are not a mouth");
    check(track::find_road_joins(track::RoadLine(road_of({{12, 0, -90}, {12, 0, 90}})), 6.0, others).empty(), "nor two side by side");
}

// ---- The scene and the game ----

void scene_tests() {
    const auto made = crossed(80.0, 2, 0.0f);
    auto& c = *made;
    auto& object = c.scene.create("road");
    object.transform().position = {1000.0, 50.0, 30.0};
    auto& road = object.add<track::TrackRoad>();
    road = road_of({{0, 0, 0}, {0, 0, 80}, {60, 1, 160}});
    road.material.path = "Materials/a.material.json5";
    road.crossings = c.crossings;
    road.levels = {0.0, 0.5, 1.0};
    road.joins = {{reflect::ObjectRef{object.id()}, track::RoadJoinKind::across, 5.0, 6.0}};
    const auto file = scene::save_scene(c.scene);
    const auto read = scene::load_scene(file, registry());
    check(read.ok(), "the scene is read back: " + read.error);
    if (read.ok()) {
        const auto* again = read.scene->find(object.id());
        check(again && again->get<track::TrackRoad>() && static_cast<const track::RoadFields&>(*again->get<track::TrackRoad>()) == road, "the road as it was");
        check(scene::save_scene(*read.scene) == file, "the same file, byte for byte");
    }
    road.joins.clear();
    road.crossings.clear();
    // Placed in pieces, each in its tile.
    track::TrackPlacer placer;
    const auto pieces_of = [&](const track::TrackPlacer::Result& result) {
        std::map<std::size_t, formats::WorldObjectPlacement> out;
        for (const auto& [_, placed] : result.tiles)
            for (const auto& p : placed)
                if (p.part.kind == track::TrackPart::Kind::road) out.emplace(p.part.index, p.placement);
        return out;
    };
    const auto first = pieces_of(placer.place(c.scene, {}));
    check(first.size() == 2, "two pieces: " + std::to_string(first.size()));
    for (const auto& [_, p] : first) check(p.structure != nullptr && std::abs(p.position.x) <= 1024.0f && std::abs(p.position.z) <= 1024.0f, "a piece in its tile");
    const auto same_shapes = [&](const auto& other) {
        return other.size() == first.size() && std::equal(first.begin(), first.end(), other.begin(), [](const auto& a, const auto& b) { return a.second.structure == b.second.structure; });
    };
    check(same_shapes(pieces_of(placer.place(c.scene, {}))), "not made again when nothing changed");
    object.transform().position.x += 5.0;
    check(same_shapes(pieces_of(placer.place(c.scene, {}))), "nor when it is moved whole");
    road.width = 8.0;
    const auto wider = pieces_of(placer.place(c.scene, {}));
    check(wider.size() == 2 && first.size() == 2 && wider.at(0).structure->hash != first.at(0).structure->hash, "another mesh when it is wider");
    if (wider.size() == 2 && first.size() == 2) {
        std::string what;
        check(!assets::same_placement(first.at(0), wider.at(0), &what) && what.find("structure") != std::string::npos, "and another placement: " + what);
    }
}

void model_tests() {
    const auto c = crossed(90.0, 1, 0.0f);
    c->road.crossings = c->crossings;
    c->road.levels.assign(41, 0.2);
    const auto shape = laid(c->road);
    const auto& piece = shape.pieces[0];
    const auto built = renderer::build_structure_model(piece);
    check(built.error.empty(), "a model: " + built.error);
    const auto model = assets::import_msts_shape(built.model);
    check(model.ok() && model.level_distances.size() == 3, "with its three levels");
    std::set<Stuff> stuffs;
    for (const auto& p : built.primitives) stuffs.insert(p.stuff);
    check(stuffs.contains(Stuff::asphalt) && stuffs.contains(Stuff::paint) && stuffs.contains(Stuff::shoulder), "a primitive a stuff");
    std::size_t indices = 0;
    for (const auto& draw : model.draws) indices += draw.index_count;
    check(indices == piece.indices.size(), "every triangle drawn");
    // The surfaces: no plain grey, no seam, each with its maps.
    for (int i = 0; i <= static_cast<int>(Stuff::steel); ++i) {
        const auto stuff = static_cast<Stuff>(i);
        const auto picture = renderer::surface_colour(stuff, false);
        const auto& image = *picture.image;
        double sum = 0.0, square = 0.0, seam = 0.0;
        std::array<double, 16> inside{}; // lines within, as the seam
        const auto g = [&](const std::uint32_t x, const std::uint32_t y) { return static_cast<double>(image.pixels[(std::size_t{y} * image.width + x) * 4 + 1]); };
        for (std::uint32_t y = 0; y < image.height; ++y)
            for (std::uint32_t x = 0; x < image.width; ++x) {
                const double v = g(x, y);
                sum += v, square += v * v;
                if (x == 0) seam += std::abs(v - g(image.width - 1, y));
                if (y == 0) seam += std::abs(v - g(x, image.height - 1));
                for (std::uint32_t k = 1; k < inside.size(); ++k) {
                    if (x == image.width * k / 16) inside[k] += std::abs(v - g(x - 1, y));
                    if (y == image.height * k / 16) inside[k] += std::abs(v - g(x, y - 1));
                }
            }
        const double n = static_cast<double>(image.width) * image.height, mean = sum / n, spread = std::sqrt((std::max)(square / n - mean * mean, 0.0));
        check(mean > 45.0 && mean < 225.0 && spread > 3.0, picture.name + ": mean " + text(mean) + ", spread " + text(spread));
        const bool jointed = stuff == Stuff::slabs || stuff == Stuff::concrete || stuff == Stuff::planks || stuff == Stuff::platform_slabs || stuff == Stuff::paving
            || stuff == Stuff::tactile || stuff == Stuff::edging || stuff == Stuff::wall; // a joint lies on its edge
        const double most = *std::max_element(inside.begin(), inside.end());
        if (!jointed) check(seam < most * 1.15, picture.name + ": a seam of " + text(seam) + " against " + text(most));
        const auto patch = renderer::surface_material(stuff);
        formats::Material material;
        material.normal = patch.normal;
        material.orm = patch.orm;
        material.mask = patch.mask;
        material.snow = patch.snow;
        using Kind = renderer::MaterialMapKind;
        for (const auto& [kind, wanted] : {std::pair{Kind::normal, true}, std::pair{Kind::orm, true}, std::pair{Kind::mask, patch.mask.has_value()},
                                          std::pair{Kind::snow, patch.snow.has_value()}}) {
            const auto map = renderer::make_surface_map(kind, material);
            check(wanted == (map != nullptr) && (!map || map->ok()), picture.name + ": its maps");
        }
    }
    formats::Material files;
    files.normal = formats::MaterialMap{"wood_n.png", "MATERIALS/wood.material.json5", 0};
    check(renderer::make_surface_map(renderer::MaterialMapKind::normal, files) == nullptr, "a file's map is not ours");
}

} // namespace

int main() {
    line_tests();
    level_tests();
    surface_tests();
    crossing_tests();
    mouth_tests();
    scene_tests();
    model_tests();
    if (failures) {
        std::cerr << failures << " failures\n";
        return 1;
    }
    std::cout << "ok\n";
    return 0;
}
