// Platforms (docs/editor.md, "Platforms"; track/platform_body.hpp), no
// window: the edge along the track by the clearance, on the straight, in a
// curve with its cant, over a joint and through a switch, on either side,
// whichever way the object faces; an island's width from the track beside;
// the mesh: nothing of it inside the clearance, its pieces without a gap,
// its top where the surface says, its ends down to the ground; the models
// on it; the scene written and read, placed, following its track; the
// "Issues".

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <openrts/assets/msts_shape_import.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/catenary.hpp>
#include <openrts/track/build.hpp>
#include <openrts/track/check.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/piece.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/track/platform_body.hpp>

#include "../renderer/src/structure_shape.hpp"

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
glm::dvec2 plan_of(const glm::dvec3& p) { return {p.x, p.z}; }

constexpr double heads = track::catenary_rail_top;

scene::Registry& registry() {
    static scene::Registry r = [] {
        scene::Registry made;
        scene::register_scene_components(made);
        track::register_track_components(made);
        return made;
    }();
    return r;
}

scene::Object& add_track(scene::Scene& scene, const std::vector<glm::dvec2>& points, const double radius = 0.0, const double transition = 0.0, const float cant = 0.0f,
                         const double height = 0.0) {
    auto& object = scene.create("track");
    object.transform().position = {0.0, height, 0.0};
    auto& a = object.add<track::TrackAlignment>();
    for (const auto& p : points) a.points.push_back({.position = p, .radius = radius, .transition_in = transition, .transition_out = transition, .cant = cant});
    return object;
}

scene::Object& add_platform(scene::Scene& scene, const scene::Object& on, const double at, const double length, const track::PlatformFields& fields = {},
                            const bool reversed = false, const track::PieceSource& pieces = {}) {
    auto& object = scene.create("platform");
    auto& a = object.add<track::TrackAttachment>();
    a.track = reflect::ObjectRef{on.id()};
    a.distance = at;
    a.reversed = reversed;
    object.add<track::TrackPlatform>().length = length;
    object.add<track::TrackPlatformBody>() = fields;
    track::follow_track(object, pieces);
    return object;
}

track::PlatformFields fields_of(const double height, const double width = 4.0) {
    track::PlatformFields f;
    f.height = height;
    f.width = width;
    return f;
}

struct Made {
    std::shared_ptr<const track::PlatformLine> line;
    std::unique_ptr<track::PlatformShape> shape;
    std::vector<formats::StructureShape> pieces;
    std::vector<glm::dvec3> origins;
};
Made make(const scene::Scene& scene, const scene::Object& object, const track::PieceSource& pieces = {}) {
    Made made;
    const track::PlatformScene platforms(scene, pieces);
    made.line = std::make_shared<const track::PlatformLine>(object, platforms);
    made.shape = std::make_unique<track::PlatformShape>(*object.get<track::TrackPlatformBody>(), made.line);
    for (std::size_t i = 0; i < made.shape->pieces(); ++i) {
        made.pieces.push_back(made.shape->piece(i));
        made.origins.push_back(made.shape->piece_origin(i));
    }
    return made;
}

// Every triangle of a level in the route's metres.
struct Triangle {
    std::array<glm::dvec3, 3> p;
    std::array<glm::dvec3, 3> n;
    Stuff stuff{};
};
std::vector<Triangle> triangles(const Made& made, const int level) {
    std::vector<Triangle> out;
    for (std::size_t k = 0; k < made.pieces.size(); ++k)
        for (const auto& part : made.pieces[k].parts) {
            if (part.level != level) continue;
            for (std::uint32_t i = part.first; i + 2 < part.first + part.count; i += 3) {
                Triangle t;
                t.stuff = part.stuff;
                for (std::size_t c = 0; c < 3; ++c) {
                    const auto& v = made.pieces[k].vertices[made.pieces[k].indices[i + c]];
                    t.p[c] = made.origins[k] + glm::dvec3{v.position[0], v.position[1], v.position[2]};
                    t.n[c] = {v.normal[0], v.normal[1], v.normal[2]};
                }
                out.push_back(t);
            }
        }
    return out;
}
// The highest of them over a place.
std::optional<double> over(const std::vector<Triangle>& all, const glm::dvec2& at, const std::function<bool(Stuff)>& of = {}) {
    std::optional<double> best;
    for (const auto& t : all) {
        if (of && !of(t.stuff)) continue;
        const auto a = plan_of(t.p[0]), b = plan_of(t.p[1]), c = plan_of(t.p[2]);
        const double area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::abs(area) < 1e-7) continue;
        const double u = ((b.x - at.x) * (c.y - at.y) - (b.y - at.y) * (c.x - at.x)) / area, v = ((c.x - at.x) * (a.y - at.y) - (c.y - at.y) * (a.x - at.x)) / area, w = 1.0 - u - v;
        if (u < -1e-6 || v < -1e-6 || w < -1e-6) continue;
        const double y = t.p[0].y * u + t.p[1].y * v + t.p[2].y * w;
        if (!best || y > *best) best = y;
    }
    return best;
}

// A place from a track's pose in the plane of its rails: aside, over the heads.
glm::dvec2 in_rails(const track::TrackPose& pose, const glm::dvec3& p) {
    const auto o = track::over_track(pose, 0.0, 0.0), r = track::over_track(pose, 1.0, 0.0) - o, u = track::over_track(pose, 0.0, 1.0) - o;
    return {glm::dot(p - o, r), glm::dot(p - o, u)};
}

// ---- The edge ----

void edge_tests() {
    check(near(track::platform_clearance(0.2), 1.745, 1e-9) && near(track::platform_clearance(0.55), 1.92, 1e-9) && near(track::platform_clearance(1.1), 1.92, 1e-9),
          "the clearance: 1.745 m for a low platform, 1.920 m for a higher one");
    check(near(track::platform_widening(1.0 / 600.0), 0.06, 1e-9) && near(track::platform_widening(-1.0 / 300.0), 0.12, 1e-9), "36/R more in a curve, either way it turns");
    for (const double height : {0.2, 0.55, 1.1})
        for (const auto side : {track::PlatformSide::right, track::PlatformSide::left})
            for (const bool reversed : {false, true}) {
                const auto name = text(height) + (side == track::PlatformSide::left ? ", left" : ", right") + (reversed ? ", facing back: " : ": ");
                // A straight, a curve R 600 to the right with its transitions and cant, a straight.
                scene::Scene scene;
                const auto& on = add_track(scene, {{0.0, 0.0}, {0.0, 500.0}, {400.0, 900.0}}, 600.0, 80.0, 100.0f, 20.0);
                const auto line = track::track_path(on, 0, {});
                if (!line) return check(false, "the track's path");
                auto f = fields_of(height);
                f.side = side;
                const auto& object = add_platform(scene, on, reversed ? line->length - 20.0 : 20.0, line->length - 60.0, f, reversed);
                const auto made = make(scene, object);
                check(made.line->ok() && near(made.line->length(), line->length - 60.0, 1e-9), name + "a line");
                double least = 1e9, most = -1e9, jump = 0.0, off = 0.0, in_curve = 0.0;
                double last = -1.0;
                for (double s = 0.0; s <= made.line->length(); s += 3.7) {
                    const auto place = made.line->at(s);
                    const auto pose = line->pose(reversed ? line->length - 20.0 - s : 20.0 + s);
                    const auto at = in_rails(pose, place.edge);
                    // The side: right of the way it faces, against the path when turned round.
                    const double sign = (side == track::PlatformSide::left ? -1.0 : 1.0) * (reversed ? -1.0 : 1.0);
                    const double aside = at.x * sign;
                    least = (std::min)(least, aside - track::platform_clearance(height) - 36.0 * std::abs(pose.curvature));
                    most = (std::max)(most, aside);
                    off = (std::max)(off, std::abs(at.y - height));
                    if (last >= 0.0) jump = (std::max)(jump, std::abs(aside - last));
                    last = aside;
                    if (near(std::abs(pose.curvature), 1.0 / 600.0, 1e-9)) in_curve = aside;
                }
                check(least > -5e-4, name + "nowhere nearer than the clearance: " + text(least));
                check(near(most, track::platform_clearance(height) + 0.06, 5e-4) && near(in_curve, most, 5e-4), name + "60 mm more at R 600: " + text(most) + ", " + text(in_curve));
                check(jump < 0.02, name + "the widening grows over the way: a step of " + text(jump));
                check(off < 5e-4, name + "at its height over the heads, in their plane: " + text(off));
            }
    // One of its own.
    scene::Scene scene;
    const auto& on = add_track(scene, {{0.0, 0.0}, {0.0, 200.0}});
    auto f = fields_of(1.1);
    f.edge = 2.5;
    const auto made = make(scene, add_platform(scene, on, 10.0, 100.0, f));
    check(near(made.line->at(50.0).edge.x, 2.5, 1e-6), "its own distance: " + text(made.line->at(50.0).edge.x));
    // Past the track's end it goes straight on.
    const auto past = make(scene, add_platform(scene, on, 150.0, 100.0));
    check(near(past.line->at(100.0).edge.z, 250.0, 1e-6) && near(past.line->at(100.0).edge.x, 1.92, 1e-6) && near(past.line->under().back().to, 50.0, 1e-3),
          "past the end of the track");
}

formats::TrackSectionLibrary library() {
    formats::TrackSectionLibrary l;
    l.sections[1] = {.index = 1, .gauge = 1.5f, .length = 40.0f};
    l.sections[2] = {.index = 2, .gauge = 1.5f, .length = 26.18f, .radius = 300.0f, .angle_degrees = 5.0f, .curved = true};
    formats::TrackShapeDefinition turnout;
    turnout.index = 7;
    turnout.file_name = "turnout.s";
    turnout.main_route = 0;
    turnout.paths = {{{0.0f, 0.0f, 0.0f}, 0.0f, {1}}, {{0.0f, 0.0f, 0.0f}, 0.0f, {2}}};
    l.shapes[7] = turnout;
    return l;
}

// Two lines joined, then a turnout and a line past it: one platform along all.
struct Yard {
    scene::Scene scene;
    track::PieceSource pieces;
    scene::Object* first = nullptr;
    scene::Object* second = nullptr;
    scene::Object* turnout = nullptr;
    scene::Object* after = nullptr;
};
std::unique_ptr<Yard> yard() {
    auto made = std::make_unique<Yard>();
    auto& y = *made;
    y.pieces = track::msts_piece_source(std::make_shared<const formats::TrackSectionLibrary>(library()));
    y.first = &add_track(y.scene, {{0.0, 0.0}, {0.0, 60.0}});
    y.second = &add_track(y.scene, {{0.0, 110.0}, {0.0, 60.0}}); // laid the other way
    track::join(*y.first, 1, *y.second, 1);
    y.turnout = &y.scene.create("turnout");
    y.turnout->transform().position = {0.0, 0.0, 110.0};
    y.turnout->add<track::TrackPiece>().msts_shape = 7;
    track::join(*y.second, 0, *y.turnout, 0);
    y.after = &add_track(y.scene, {{0.0, 150.0}, {0.0, 260.0}});
    const auto ends = track::object_connectors(*y.turnout, y.pieces);
    for (const auto& c : ends)
        if (near(c.connector.position.z, 150.0, 0.01) && near(c.connector.position.x, 0.0, 0.01)) track::join(*y.turnout, c.index, *y.after, 0);
    return made;
}

void joint_tests() {
    const auto y = yard();
    const auto& object = add_platform(y->scene, *y->first, 20.0, 200.0, fields_of(1.1), false, y->pieces);
    const auto made = make(y->scene, object, y->pieces);
    check(made.line->ok() && made.line->under().size() == 4, "over the joints and through the switch: " + std::to_string(made.line->under().size()) + " objects");
    double worst = 0.0;
    for (double s = 0.0; s <= 200.0; s += 0.5) worst = (std::max)(worst, glm::length(made.line->at(s).edge - glm::dvec3{1.92, heads + 1.1, 20.0 + s}));
    check(worst < 0.002, "straight on all along: off by " + text(worst));
    // The other way from its far end: the same place.
    auto& back = add_platform(y->scene, *y->after, 70.0, 200.0, fields_of(1.1), true, y->pieces);
    back.get<track::TrackPlatformBody>()->side = track::PlatformSide::left;
    const auto other = make(y->scene, back, y->pieces);
    worst = 0.0;
    for (double s = 0.0; s <= 200.0; s += 0.5) worst = (std::max)(worst, glm::length(other.line->at(200.0 - s).edge - made.line->at(s).edge));
    check(worst < 0.005, "the same from the other end: off by " + text(worst));
}

// ---- An island ----

void island_tests() {
    scene::Scene scene;
    const auto& on = add_track(scene, {{0.0, 0.0}, {0.0, 300.0}});
    add_track(scene, {{10.0, 300.0}, {10.0, 0.0}}, 0.0, 0.0, 0.0f, 0.2); // the other way, 0.2 m higher
    add_track(scene, {{20.0, 0.0}, {20.0, 300.0}});
    auto f = fields_of(1.1, 3.0);
    f.island = true;
    const auto& object = add_platform(scene, on, 50.0, 200.0, f);
    const auto made = make(scene, object);
    for (const double s : {0.0, 77.0, 200.0}) {
        const auto place = made.line->at(s);
        check(near(place.width, 10.0 - 2.0 * 1.92, 1e-6), "its width is the tracks': " + text(place.width));
        check(near(place.far_height, heads + 1.1 + 0.2, 1e-6), "its far edge over the other's heads: " + text(place.far_height));
        check(near(place.top(place.width * 0.5), heads + 1.2 + 0.01 * place.width * 0.5, 1e-6), "highest in the middle");
    }
    check(!made.line->alone() && near(made.line->narrowest(), 6.16, 1e-6), "the narrowest");
    // To the left there is no track.
    f.side = track::PlatformSide::left;
    const auto alone = make(scene, add_platform(scene, on, 50.0, 200.0, f));
    check(alone.line->alone() && near(alone.line->at(10.0).width, 3.0, 1e-9), "with none beside: its own width");
    // Two tracks that come together, one in a curve: the clearance to both everywhere.
    scene::Scene bent;
    const auto& main = add_track(bent, {{0.0, 0.0}, {0.0, 400.0}});
    const auto& loop = add_track(bent, {{5.0, 0.0}, {12.0, 80.0}, {12.0, 260.0}, {5.0, 340.0}}, 400.0, 0.0);
    auto g = fields_of(0.55);
    g.island = true;
    const auto lens = make(bent, add_platform(bent, main, 60.0, 200.0, g));
    const auto loop_line = track::track_path(loop, 0, {});
    double least = 1e9, most = 0.0, jump = 0.0;
    for (double s = 0.0; s <= 200.0; s += 1.0) {
        const auto place = lens.line->at(s);
        const auto far = plan_of(place.edge) + place.back * place.width;
        const auto found = track::nearest_on_path(*loop_line, {far.x, 0.0, far.y});
        const double wants = 1.92 + 36.0 * std::abs(found->pose.curvature);
        least = (std::min)(least, found->aside - wants);
        most = (std::max)(most, found->aside - wants);
        if (s > 0.0) jump = (std::max)(jump, std::abs(place.width - lens.line->at(s - 1.0).width));
    }
    check(least > -0.01, "the other track's clearance is kept: " + text(least));
    check(most < 0.30, "and no gap is left to it: " + text(most));
    check(jump <= 0.2 + 1e-9, "its width changes by the way: " + text(jump));
    // The track beside ends and a nearer one begins: narrow before it does.
    scene::Scene two;
    const auto& along = add_track(two, {{0.0, 0.0}, {0.0, 400.0}});
    add_track(two, {{12.0, 0.0}, {12.0, 200.0}});
    add_track(two, {{9.0, 200.0}, {9.0, 400.0}});
    const auto narrowing = make(two, add_platform(two, along, 60.0, 280.0, g));
    jump = 0.0;
    for (double s = 1.0; s <= 280.0; s += 1.0) jump = (std::max)(jump, std::abs(narrowing.line->at(s).width - narrowing.line->at(s - 1.0).width));
    check(near(narrowing.line->at(20.0).width, 8.16, 1e-6) && near(narrowing.line->at(200.0).width, 5.16, 1e-6) && jump <= 0.2 + 1e-9, "narrower before the nearer track: " + text(jump));
}

// ---- The mesh ----

bool walked_on(const Stuff s) {
    return s == Stuff::platform_asphalt || s == Stuff::platform_slabs || s == Stuff::paving || s == Stuff::edging || s == Stuff::yellow || s == Stuff::tactile;
}

void mesh_tests() {
    struct Case {
        std::string name;
        track::PlatformFields fields;
        double other = 0.0; // a track beside, m
    };
    std::vector<Case> cases;
    cases.push_back({"high", fields_of(1.1, 5.0)});
    cases.push_back({"low", fields_of(0.2, 3.0)});
    cases.back().fields.railing = false;
    cases.push_back({"stairs", fields_of(1.1, 4.0)});
    cases.back().fields.start = cases.back().fields.end = track::PlatformEnd::stairs;
    cases.push_back({"walls", fields_of(0.55, 1.6)});
    cases.back().fields.start = cases.back().fields.end = track::PlatformEnd::wall;
    cases.push_back({"on posts", fields_of(1.1, 6.0)});
    cases.back().fields.wall = track::PlatformWall::posts;
    cases.push_back({"plain", fields_of(0.55, 4.0)});
    cases.back().fields.warning = false;
    cases.push_back({"island", fields_of(1.1), 11.0});
    cases.back().fields.island = true;
    cases.push_back({"low island", fields_of(0.2), 7.5});
    cases.back().fields.island = true;
    cases.back().fields.end = track::PlatformEnd::stairs;
    cases.back().fields.railing = false;
    for (const auto& c : cases)
        for (const double radius : {0.0, 400.0}) {
            const auto name = c.name + (radius > 0.0 ? ", in a curve: " : ": ");
            scene::Scene scene;
            std::vector<glm::dvec2> points{{0.0, 0.0}, {0.0, 250.0}, {120.0, 480.0}};
            if (radius <= 0.0) points = {{0.0, 0.0}, {0.0, 520.0}};
            const auto& on = add_track(scene, points, radius, 0.0, radius > 0.0 ? 90.0f : 0.0f);
            const scene::Object* other = nullptr;
            if (c.other > 0.0) {
                auto beside = points;
                for (auto& p : beside) p.x += c.other;
                // (The same corner moved along its bisector: concentric.)
                if (radius > 0.0) {
                    const auto u = glm::normalize(points[1] - points[0]), v = glm::normalize(points[2] - points[1]);
                    const glm::dvec2 nu{u.y, -u.x}, nv{v.y, -v.x};
                    const double turn = (1.0 - glm::dot(nu, nv)) / (nu.x * nv.y - nu.y * nv.x);
                    beside = {points[0] + nu * c.other, points[1] + (nu + glm::dvec2{-nu.y, nu.x} * -turn) * c.other, points[2] + nv * c.other};
                    beside[1] = points[1] + glm::normalize(nu + nv) * (c.other / glm::dot(glm::normalize(nu + nv), nu));
                }
                other = &add_track(scene, beside, radius > 0.0 ? radius - c.other : 0.0, 0.0, radius > 0.0 ? 90.0f : 0.0f);
            }
            const auto& object = add_platform(scene, on, 120.0, 250.0, c.fields);
            const auto made = make(scene, object);
            check(made.pieces.size() == 3 || made.pieces.size() == 2, name + "in pieces of 100 m: " + std::to_string(made.pieces.size()));
            const auto line = track::track_path(on, 0, {});
            const auto other_line = other ? track::track_path(*other, 0, {}) : std::nullopt;
            const double wants = track::platform_clearance(c.fields.height);
            for (const int level : {0, 1, 2}) {
                const auto all = triangles(made, level);
                check(all.size() > 60, name + "a mesh at " + std::to_string(level));
                // Nothing of it inside the clearance, whichever level is seen.
                double nearest = 1e9;
                bool turned = false;
                std::set<std::pair<long long, long long>> seen;
                for (const auto& t : all) {
                    const auto face = glm::cross(t.p[1] - t.p[0], t.p[2] - t.p[0]);
                    if (glm::dot(face, t.n[0] + t.n[1] + t.n[2]) <= 0.0) turned = true;
                    // (The corners and the middles of the sides: a chord may cut in.)
                    for (std::size_t k = 0; k < 3; ++k)
                        for (const auto& p : {t.p[k], (t.p[k] + t.p[(k + 1) % 3]) * 0.5}) {
                            if (!seen.insert({std::llround(p.x * 100.0) * 100000 + std::llround(p.y * 100.0), std::llround(p.z * 100.0)}).second) continue;
                            for (const auto* l : {&line, &other_line}) {
                                if (!*l) continue;
                                const auto found = track::nearest_on_path(**l, p);
                                const auto at = in_rails(found->pose, p);
                                if (at.y < -0.30) continue; // the ground's
                                // (Lower down there is room for more.)
                                nearest = (std::min)(nearest, std::abs(at.x) - (std::min)(wants, track::platform_clearance(at.y)) - 36.0 * std::abs(found->pose.curvature));
                            }
                        }
                }
                // (Its coping's face is upright, the rails there tilted: 0.16 m of it.)
                const double leaning = radius > 0.0 ? 0.16 * 0.090 / 1.520 : 0.0;
                const std::array<double, 3> let{0.012, 0.035, 0.16};
                check(nearest > -let[static_cast<std::size_t>(level)] - leaning, name + "inside the clearance by " + text(-nearest) + " at level " + std::to_string(level));
                check(!turned, name + "a triangle turned over at " + std::to_string(level));
            }
            // Its top: whole, where surface() says it is, on its ends too.
            const auto all = triangles(made, 0);
            double worst = 0.0;
            int holes = 0, beyond = 0;
            glm::dvec2 where{0.0};
            for (double s = made.shape->first() + 0.07; s < made.shape->last(); s += 0.83)
                for (double back = 0.013; back < 14.0; back += 0.31) {
                    const auto place = made.line->at(s);
                    const auto at = plan_of(place.edge) + place.back * back;
                    if (std::abs(back - place.width) < 0.04) continue; // a chord may cut it
                    const auto said = made.shape->surface(s, back);
                    const auto top = over(all, at, walked_on);
                    if (!said) {
                        beyond += top && *top > place.ground + 0.2 && s > 0.5 && s < made.line->length() - 0.5 ? 1 : 0;
                        continue;
                    }
                    if (!top) ++holes, where = {s, back};
                    // (Steps: within one of their slope.)
                    else if (const double by = std::abs(*top - *said); by > worst) worst = by, where = {s, back};
                    const auto found = made.shape->surface_at(at);
                    if (radius > 0.0 && (!found || std::abs(*found - *said) > 0.03)) check(false, name + "surface_at " + text(s) + ", " + text(back) + (found ? ": off by " + text(*found - *said) : ": none"));
                }
            const bool steps = c.fields.start == track::PlatformEnd::stairs || c.fields.end == track::PlatformEnd::stairs;
            check(holes == 0 && beyond == 0, name + std::to_string(holes) + " holes in its top (" + text(where.x) + ", " + text(where.y) + "), " + std::to_string(beyond) + " places past it");
            check(worst < (steps ? 0.17 : 0.03), name + "its top off by " + text(worst) + " at " + text(where.x) + ", " + text(where.y));
            // The ends come down to the ground; a wall does not.
            for (const bool last : {false, true}) {
                const auto kind = last ? c.fields.end : c.fields.start;
                const double s = last ? made.shape->last() : made.shape->first();
                const auto place = made.line->at(s);
                if (kind == track::PlatformEnd::wall) {
                    check(near(s, last ? made.line->length() : 0.0, 1e-9), name + "a wall adds nothing");
                    continue;
                }
                const double run = last ? s - made.line->length() : -s;
                check(run > 0.5 && run < 16.0, name + "its way down is " + text(run) + " m");
                double lowest = 1e9;
                for (double back = 0.05; back < place.width; back += 0.2)
                    if (const auto y = made.shape->surface(last ? s - 0.01 : s + 0.01, back)) lowest = (std::min)(lowest, *y - place.ground);
                check(lowest > -0.05 && lowest < 0.2, name + "it ends " + text(lowest) + " m over the ground");
            }
            // Its pieces: the same places at their ends.
            for (std::size_t k = 0; k + 1 < made.pieces.size(); ++k) {
                const double s = made.line->length() * static_cast<double>(k + 1) / static_cast<double>(made.pieces.size());
                const auto place = made.line->at(s);
                const auto on_cut = [&](const std::size_t piece) {
                    std::set<std::array<long long, 3>> out;
                    for (const auto& part : made.pieces[piece].parts) {
                        if (part.level != 0 || !walked_on(part.stuff)) continue;
                        for (std::uint32_t i = part.first; i < part.first + part.count; ++i) {
                            const auto& v = made.pieces[piece].vertices[made.pieces[piece].indices[i]];
                            const auto p = made.origins[piece] + glm::dvec3{v.position[0], v.position[1], v.position[2]};
                            if (std::abs(glm::dot(plan_of(p) - plan_of(place.edge), track::ahead(place.heading))) > 0.002) continue;
                            out.insert({std::llround(p.x * 200.0), std::llround(p.y * 200.0), std::llround(p.z * 200.0)});
                        }
                    }
                    return out;
                };
                const auto a = on_cut(k), b = on_cut(k + 1);
                std::size_t missing = 0;
                for (const auto& p : a) {
                    bool found = false;
                    for (long long x = -1; x <= 1; ++x)
                        for (long long y = -1; y <= 1; ++y)
                            for (long long z = -1; z <= 1; ++z) found = found || b.contains({p[0] + x, p[1] + y, p[2] + z});
                    missing += found ? 0 : 1;
                }
                check(a.size() >= 6 && a.size() == b.size() && missing == 0, name + "its pieces meet: " + std::to_string(a.size()) + ", " + std::to_string(b.size()) + ", " + std::to_string(missing) + " apart");
            }
            // What it is made of.
            std::set<Stuff> stuffs;
            for (const auto& t : all) stuffs.insert(t.stuff);
            check(stuffs.contains(Stuff::steel) == c.fields.railing, name + "a railing as asked");
            check(stuffs.contains(Stuff::yellow) == c.fields.warning, name + "a yellow line as asked");
            check(stuffs.contains(Stuff::edging) && stuffs.contains(Stuff::platform_asphalt) && stuffs.contains(Stuff::wall), name + "its coping, its top and its wall");
            const auto built = renderer::build_structure_model(made.pieces[0]);
            check(built.error.empty() && assets::import_msts_shape(built.model).ok(), name + "a model: " + built.error);
        }
    // A hollow one is hollow: nothing between its posts under the slab.
    scene::Scene scene;
    const auto& on = add_track(scene, {{0.0, 0.0}, {0.0, 300.0}});
    auto f = fields_of(1.1, 4.0);
    const auto solid = make(scene, add_platform(scene, on, 20.0, 200.0, f));
    f.wall = track::PlatformWall::posts;
    const auto hollow = make(scene, add_platform(scene, on, 20.0, 200.0, f));
    const auto wall_there = [&](const Made& made, const double z) {
        for (const auto& t : triangles(made, 0)) {
            if (t.stuff != Stuff::wall || std::abs(t.n[0].x) < 0.9) continue;
            const auto [low, high] = std::minmax({t.p[0].z, t.p[1].z, t.p[2].z});
            const auto [down, up] = std::minmax({t.p[0].y, t.p[1].y, t.p[2].y});
            if (low <= z && high >= z && down < heads && up > heads + 0.3 && t.p[0].x < 2.2) return true;
        }
        return false;
    };
    check(wall_there(solid, 120.0) && !wall_there(hollow, 120.0), "a wall under the edge, or none");
}

// Which way it faces, how steep its ways down are, what it covers.
void outside_tests() {
    scene::Scene scene;
    const auto& on = add_track(scene, {{0.0, 0.0}, {0.0, 300.0}});
    auto f = fields_of(1.1, 4.0);
    f.start = track::PlatformEnd::ramp;
    f.end = track::PlatformEnd::wall;
    f.railing = false;
    const auto made = make(scene, add_platform(scene, on, 40.0, 200.0, f));
    const double top = heads + 1.1;
    int inwards = 0;
    for (const auto& t : triangles(made, 0)) {
        const auto middle = (t.p[0] + t.p[1] + t.p[2]) / 3.0;
        if (middle.z < 41.0 || middle.z > 239.0) continue;
        if (walked_on(t.stuff) && std::abs(t.n[0].y) > 0.7 && middle.y > top - 0.06) inwards += t.n[0].y < 0.0;
        if (std::abs(t.n[0].x) > 0.7) inwards += (t.n[0].x > 0.0) != (middle.x > 4.0);
    }
    check(inwards == 0, std::to_string(inwards) + " faces look inwards");
    double steepest = 0.0;
    for (double s = made.shape->first() + 0.5; s < -0.5; s += 0.5)
        steepest = (std::max)(steepest, *made.shape->surface(s + 0.4, 2.0) - *made.shape->surface(s, 2.0));
    check(steepest > 0.02 && steepest < 0.0405, "a ramp no steeper than 1 in 10: " + text(steepest / 0.4));
    check(!made.shape->surface(made.shape->first() - 0.1, 2.0) && !made.shape->surface(200.1, 2.0) && !made.shape->surface(100.0, 4.1) && !made.shape->surface(100.0, -0.1), "nothing past its ends and its sides");
    // The ground it covers (what stands there makes room, a hit test finds it).
    int bare = 0;
    for (std::size_t k = 0; k < made.pieces.size(); ++k)
        for (const auto& part : made.pieces[k].parts) {
            if (!walked_on(part.stuff)) continue;
            for (std::uint32_t i = part.first; i < part.first + part.count; ++i) {
                const auto& v = made.pieces[k].vertices[made.pieces[k].indices[i]];
                bare += std::none_of(made.pieces[k].footprint.begin(), made.pieces[k].footprint.end(), [&](const formats::StructureBox& b) {
                    const float x = v.position[0] - b.centre[0], z = v.position[2] - b.centre[1];
                    return std::abs(x * b.along[0] + z * b.along[1]) <= b.half_length + 0.01f && std::abs(x * b.along[1] - z * b.along[0]) <= b.half_width + 0.01f;
                });
            }
        }
    check(bare == 0, std::to_string(bare) + " of its corners past what it covers");
}

// ---- The models on it, the scene, the placer ----

void scene_tests() {
    scene::Scene scene;
    auto& on = add_track(scene, {{1000.0, 0.0}, {1000.0, 400.0}}, 0.0, 0.0, 0.0f, 10.0);
    auto f = fields_of(1.1, 4.0);
    f.surface = track::PlatformSurface::paving;
    f.material.path = "Materials/a.material.json5";
    f.things = {{{"lamp.s"}, 30.0, 15.0, 0.0, 0.0}, {{"bench.s"}, 50.0, 0.0, 2.0, 90.0}, {{""}, 1.0, 0.0, 0.0, 0.0}};
    auto& object = add_platform(scene, on, 50.0, 200.0, f);
    object.get<track::TrackPlatform>()->station = "Station";
    const auto file = scene::save_scene(scene);
    const auto read = scene::load_scene(file, registry());
    check(read.ok(), "the scene is read back: " + read.error);
    if (read.ok()) {
        const auto* again = read.scene->find(object.id());
        const auto* body = again ? again->get<track::TrackPlatformBody>() : nullptr;
        check(body && static_cast<const track::PlatformFields&>(*body) == f, "the platform as it was");
        check(scene::save_scene(*read.scene) == file, "the same file, byte for byte");
    }
    const auto made = make(scene, object);
    const auto things = track::platform_things(f, *made.line);
    check(things.size() == 7 + 5, "a lamp each 30 m from 15, a bench each 50 m from 0: " + std::to_string(things.size()));
    for (const auto& t : things) {
        const bool lamp = t.thing == 0;
        const double back = lamp ? 4.0 - 0.6 : 2.0;
        check(near(t.position.x, 1000.0 + 1.92 + back, 1e-6) && near(t.position.y, 10.0 + heads + 1.1 - 0.01 * back, 1e-6), "it stands on the platform");
        // Its +Z to the track (the way of -x), or turned by a quarter.
        check(near(std::abs(std::remainder(t.heading - (lamp ? -std::numbers::pi / 2.0 : 0.0), 2.0 * std::numbers::pi)), 0.0, 1e-6), "faces the track: " + text(t.heading));
    }

    track::TrackPlacer placer;
    struct Placed {
        std::map<std::size_t, formats::WorldObjectPlacement> body, things;
    };
    const auto placed_of = [&] {
        Placed out;
        for (const auto& [_, list] : placer.place(scene, {}).tiles)
            for (const auto& p : list) {
                if (p.part.kind == track::TrackPart::Kind::platform) out.body.emplace(p.part.index, p.placement);
                if (p.part.kind == track::TrackPart::Kind::platform_thing) out.things.emplace(p.part.index, p.placement);
            }
        return out;
    };
    const auto first = placed_of();
    check(first.body.size() == 2 && first.things.size() == 12, "placed: " + std::to_string(first.body.size()) + " pieces, " + std::to_string(first.things.size()) + " models");
    std::set<std::uint32_t> uids;
    for (const auto* of : {&first.body, &first.things})
        for (const auto& [_, p] : *of) uids.insert(p.uid);
    check(uids.size() == 14, "each with a number of its own");
    if (first.things.contains(0)) check(first.things.at(0).shape_file.filename() == "lamp.s" && !first.things.at(0).structure, "a lamp is its model");
    const auto same = [&](const Placed& now) {
        return now.body.size() == first.body.size()
            && std::equal(now.body.begin(), now.body.end(), first.body.begin(), [](const auto& a, const auto& b) { return a.second.structure == b.second.structure; });
    };
    check(same(placed_of()), "not made again when nothing changed");
    // The track moved: it goes with it.
    on.transform().position.y += 2.0;
    const auto moved = placed_of();
    check(moved.body.size() == 2 && !same(moved), "made again where the track went");
    if (moved.body.size() == 2 && first.body.size() == 2)
        check(near(moved.body.at(0).position.y - first.body.at(0).position.y, 2.0, 1e-4) && moved.things.size() == 12
                  && near(moved.things.at(3).position.y - first.things.at(3).position.y, 2.0, 1e-4),
              "2 m higher with it");
    // No body, or no track: nothing of it.
    object.get<track::TrackAttachment>()->track = reflect::ObjectRef{123456};
    check(placed_of().body.empty(), "on no track: nothing");
}

// ---- The issues ----

void issue_tests() {
    const auto told = [](const scene::Scene& scene, const track::PieceSource& pieces = {}) {
        std::multiset<std::string> out;
        for (const auto& issue : track::check_platforms(scene, pieces)) {
            check(issue.kind == track::TrackIssueKind::platform && !issue.objects.empty(), "an issue of a platform");
            out.insert(issue.message);
        }
        return out;
    };
    using Set = std::multiset<std::string>;
    const auto words = [](const Set& s) {
        std::string out;
        for (const auto& w : s) out += "[" + w + "] ";
        return out;
    };
    {
        // In order: on the straight, in a curve, an island, a joint between lines, a track well beside.
        scene::Scene scene;
        const auto& on = add_track(scene, {{0.0, 0.0}, {0.0, 400.0}, {200.0, 700.0}}, 350.0, 60.0, 80.0f);
        add_track(scene, {{-4.1, 0.0}, {-4.1, 200.0}});
        add_platform(scene, on, 10.0, 500.0, fields_of(1.1));
        check(told(scene).empty(), "nothing to tell of one in order: " + words(told(scene)));
        // On the other side the track is in its way.
        auto f = fields_of(1.1);
        f.side = track::PlatformSide::left;
        add_platform(scene, on, 10.0, 150.0, f);
        check(told(scene) == Set{"the platform stands on a track"}, "on the track beside: " + words(told(scene)));
    }
    {
        scene::Scene scene;
        const auto& on = add_track(scene, {{0.0, 0.0}, {0.0, 300.0}});
        add_track(scene, {{7.5, 0.0}, {7.5, 300.0}});
        add_platform(scene, on, 10.0, 200.0, fields_of(1.1, 4.0));
        check(told(scene) == Set{"a track runs %s m from the platform, %s m needed"}, "the next track too near: " + words(told(scene)));
        for (auto* o : scene.ordered())
            if (auto* b = o->get<track::TrackPlatformBody>()) b->width = 3.5;
        check(told(scene).empty(), "narrower it fits: " + words(told(scene)));
        for (auto* o : scene.ordered())
            if (auto* b = o->get<track::TrackPlatformBody>()) b->edge = 1.7, b->width = 2.0;
        check(told(scene) == Set{"the platform's edge is %s m from the track's axis, %s m needed"}, "its edge too near: " + words(told(scene)));
        for (auto* o : scene.ordered())
            if (auto* b = o->get<track::TrackPlatformBody>()) b->edge = 0.0, b->island = true, b->side = track::PlatformSide::left;
        check(told(scene) == Set{"an island platform with no track beside"}, "an island by itself: " + words(told(scene)));
        for (auto* o : scene.ordered()) {
            if (auto* b = o->get<track::TrackPlatformBody>()) b->island = false;
            if (auto* p = o->get<track::TrackPlatform>()) p->length = 320.0;
        }
        check(told(scene) == Set{"the track ends %s m before the platform does"}, "longer than its track: " + words(told(scene)));
        for (auto* o : scene.ordered())
            if (auto* a = o->get<track::TrackAttachment>()) a->track = {};
        check(told(scene) == Set{"the platform is on no track"}, "on none: " + words(told(scene)));
    }
    {
        // A bridge over it: nothing.
        scene::Scene scene;
        const auto& on = add_track(scene, {{0.0, 0.0}, {0.0, 300.0}});
        add_track(scene, {{-60.0, 100.0}, {60.0, 100.0}}, 0.0, 0.0, 0.0f, 7.5);
        add_platform(scene, on, 10.0, 200.0, fields_of(1.1, 4.0));
        check(told(scene).empty(), "a bridge over it: " + words(told(scene)));
        // A curve R 300 whose axis comes to 1.98 m from its back: 2.04 needed there.
        double corner = 0.0;
        for (int i = 0; i < 200; ++i) corner = 5.92 + 1.98 - 300.0 * (std::hypot(1.0, (40.0 - corner) / 150.0) - 1.0);
        add_track(scene, {{40.0, -50.0}, {corner, 100.0}, {40.0, 250.0}}, 300.0);
        check(told(scene) == Set{"a track runs %s m from the platform, %s m needed"}, "a curve beside it, more room needed: " + words(told(scene)));
    }
    {
        const auto y = yard();
        auto& object = add_platform(y->scene, *y->first, 5.0, 100.0, fields_of(1.1), false, y->pieces);
        check(told(y->scene, y->pieces).empty(), "over a joint: nothing: " + words(told(y->scene, y->pieces)));
        // (The switch turns to the right.)
        object.get<track::TrackPlatform>()->length = 130.0;
        object.get<track::TrackPlatformBody>()->side = track::PlatformSide::left;
        check(told(y->scene, y->pieces) == Set{"the platform stands at a switch"}, "at a switch: " + words(told(y->scene, y->pieces)));
        object.get<track::TrackPlatformBody>()->side = track::PlatformSide::right;
        check(told(y->scene, y->pieces) == Set{"the platform stands at a switch", "a track runs %s m from the platform, %s m needed"}, "and where its other way goes: " + words(told(y->scene, y->pieces)));
        // The whole list has them.
        const auto whole = track::check_track(y->scene, y->pieces, {});
        check(std::any_of(whole.issues.begin(), whole.issues.end(), [](const auto& i) { return i.kind == track::TrackIssueKind::platform; }), "in the whole list");
    }
}

} // namespace

int main() {
    edge_tests();
    joint_tests();
    island_tests();
    mesh_tests();
    outside_tests();
    scene_tests();
    issue_tests();
    if (failures) {
        std::cerr << failures << " failures\n";
        return 1;
    }
    std::cout << "ok\n";
    return 0;
}
