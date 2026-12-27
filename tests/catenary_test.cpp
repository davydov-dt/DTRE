// The overhead contact line (docs/editor.md, "Contact line"; track/catenary.hpp),
// no window: the masts put along a way (spans by the radius, evenly, none
// where it may not stand, one put by hand kept, a span too long told); the
// wire's height over the rails, its stagger, how far it is from the
// pantograph's middle in a curve; the messenger's sag, the droppers; one wire
// and two; the wires whole over the joints of the track and the tiles'
// borders, laid with the track or against it; a model's masts; the rails gone
// and laid again; the scene written and read; the model the renderer makes of
// it, its wires found thin on every level.

#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <numbers>
#include <set>
#include <string>
#include <vector>

#include <glm/geometric.hpp>

#include <openrts/assets/msts_shape_import.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/renderer/thin_wires.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/catenary.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/placements.hpp>

#include "../renderer/src/catenary_shape.hpp"

using namespace openrts;
using track::CatenaryPost;
using Stuff = formats::CatenaryStuff;

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << what << "\n";
}

bool near(const double a, const double b, const double within) { return std::abs(a - b) <= within; }

scene::Registry& registry() {
    static scene::Registry r = [] {
        scene::Registry made;
        scene::register_scene_components(made);
        track::register_track_components(made);
        return made;
    }();
    return r;
}

// A track along points in plan (x, z), each corner at its radius with its
// transitions, m, its cant, mm.
struct Corner {
    glm::dvec2 at{0.0};
    double radius = 0.0, transition = 0.0;
    float cant = 0.0f;
};
scene::Object& add_track(scene::Scene& scene, const glm::dvec3& origin, const std::vector<Corner>& corners, const double height_at_end = 0.0) {
    auto& object = scene.create("track");
    object.transform().position = origin;
    auto& a = object.add<track::TrackAlignment>();
    for (const auto& c : corners)
        a.points.push_back({.position = c.at, .radius = c.radius, .transition_in = c.transition, .transition_out = c.transition, .cant = c.cant});
    if (height_at_end != 0.0) a.profile = {{0.0, 0.0, 0.0}, {track::AlignmentShape(a).plan.length, height_at_end, 0.0}};
    return object;
}

track::TrackPathLine line_of(const scene::Object& object) { return *track::track_path(object, 0, {}); }

// The way along a line, or against it.
std::function<track::TrackPose(double)> way_along(const track::TrackPathLine& line, const bool against = false) {
    if (!against) return line.pose;
    return [line](const double s) {
        auto p = line.pose(line.length - s);
        p.heading += std::numbers::pi;
        p.grade = -p.grade;
        p.curvature = -p.curvature;
        return p;
    };
}

// The masts of a plan put on a line as an object of the scene.
scene::Object& add_catenary(scene::Scene& scene, const scene::Object& track, const track::TrackPathLine& line, const track::CatenaryPlan& plan,
                            const bool against = false) {
    auto& object = scene.create("line");
    auto& c = object.add<track::TrackCatenary>();
    for (const auto& mast : plan.masts) {
        const double s = against ? line.length - mast.at : mast.at;
        c.supports.push_back(track::catenary_support({.track = track.id(), .path = 0, .distance = s, .pose = line.pose(s)}, mast.stand));
    }
    (void)track::follow_catenary(object, {});
    return object;
}

glm::dvec3 forward(const double heading) { return {std::sin(heading), 0.0, std::cos(heading)}; }
glm::dvec3 right(const double heading) { return {std::cos(heading), 0.0, -std::sin(heading)}; }

// A point from the track at a mast: aside (+ right) and over the rail
// heads, in its tilted plane.
glm::dvec2 from_track(const track::TrackPose& pose, const glm::dvec3& p) {
    const auto a = track::over_track(pose, 0.0, 0.0), r = track::over_track(pose, 1.0, 0.0) - a, u = track::over_track(pose, 0.0, 1.0) - a;
    return {glm::dot(p - a, r), glm::dot(p - a, u)};
}

std::vector<double> spans_of(const track::CatenaryPlan& plan) {
    std::vector<double> out;
    for (std::size_t i = 0; i + 1 < plan.masts.size(); ++i) out.push_back(plan.masts[i + 1].at - plan.masts[i].at);
    return out;
}

double highest(const std::vector<double>& v) { return v.empty() ? 0.0 : *std::max_element(v.begin(), v.end()); }
double lowest(const std::vector<double>& v) { return v.empty() ? 0.0 : *std::min_element(v.begin(), v.end()); }

// Every span but the anchors' keeps the wire over the pantograph.
void check_aside(const std::string& name, const std::function<track::TrackPose(double)>& pose, const track::CatenaryPlan& plan) {
    std::vector<double> curvature;
    for (const auto& m : plan.masts) curvature.push_back(pose(m.at).curvature);
    const auto staggers = track::catenary_staggers(curvature);
    double most = 0.0;
    for (std::size_t i = 1; i + 2 < plan.masts.size(); ++i)
        most = (std::max)(most, track::wire_aside(pose, plan.masts[i].at, staggers[i], plan.masts[i + 1].at, staggers[i + 1]));
    check(plan.masts.size() > 4 && most > 0.2 && most <= track::catenary_aside_curve + 0.001, name + ": the wire within 0.45 m of the axis: " + std::to_string(most));
}

void planning() {
    scene::Scene scene;
    // The straight.
    {
        const auto& track = add_track(scene, {0.0, 100.0, 0.0}, {{{0.0, 0.0}}, {{0.0, 1000.0}}});
        const auto line = line_of(track);
        const auto plan = track::plan_catenary({.length = line.length, .pose = line.pose});
        const auto spans = spans_of(plan);
        check(plan.masts.size() == 17 && plan.masts.front().at == 0.0 && plan.masts.back().at == line.length, "straight: 16 spans on 1000 m, from its end to its end: " + std::to_string(spans.size()));
        check(highest(spans) - lowest(spans) < 0.1 && plan.too_long.empty(), "straight: even spans");
        // The longest asked for.
        const auto short_spans = track::plan_catenary({.length = line.length, .pose = line.pose, .span = 50.0});
        check(near(highest(spans_of(short_spans)), 50.0, 0.1) && short_spans.masts.size() == 21, "straight: spans of 50 m as asked");
        // One put by hand stays; the others go round it.
        const auto held = track::plan_catenary({.length = line.length, .pose = line.pose, .held = {333.0}});
        const auto it = std::find_if(held.masts.begin(), held.masts.end(), [](const auto& m) { return m.held; });
        check(it != held.masts.end() && it->at == 333.0 && highest(spans_of(held)) <= 65.01, "a mast put by hand stays where it is");
        check(std::count_if(held.masts.begin(), held.masts.end(), [](const auto& m) { return m.held; }) == 1, "the others are not held");
        // Nowhere to stand on a crossing at 300-330 m, only on the left 600-700 m.
        const auto stand = [](const double s) -> std::optional<track::CatenaryStand> {
            if (s > 300.0 && s < 330.0) return std::nullopt;
            return track::CatenaryStand{.side = s > 600.0 && s < 700.0 ? -1 : 1};
        };
        const auto blocked = track::plan_catenary({.length = line.length, .pose = line.pose, .stand = stand});
        bool clear = true, sides = true;
        for (const auto& m : blocked.masts) {
            clear = clear && !(m.at > 300.0 && m.at < 330.0);
            sides = sides && m.stand.side == (m.at > 600.0 && m.at < 700.0 ? -1 : 1);
        }
        check(clear && sides && highest(spans_of(blocked)) <= 65.01 && blocked.too_long.empty(), "no mast where it may not stand, the side told followed");
        // A gap no span may cross: crossed and told.
        const auto wide = track::plan_catenary({.length = line.length, .pose = line.pose, .stand = [](const double s) {
                                                    return s > 400.0 && s < 500.0 ? std::nullopt : std::optional(track::CatenaryStand{});
                                                }});
        check(wide.too_long.size() == 1 && near(wide.masts[wide.too_long[0] + 1].at - wide.masts[wide.too_long[0]].at, 100.0, 4.1),
              "a gap of 100 m: one span over it, told too long: " + std::to_string(wide.too_long.size()));
        check(track::plan_catenary({.length = 50.0, .pose = line.pose}).masts.empty(), "a way too short takes none");
    }
    // Curves with transitions: the spans by the radius, changing by 15 % at most.
    for (const auto& [radius, transition, most] : {std::tuple{600.0, 80.0, 51.9}, std::tuple{300.0, 60.0, 40.3}, std::tuple{1000.0, 60.0, 60.7}}) {
        const auto name = "R " + std::to_string(static_cast<int>(radius));
        const auto& track = add_track(scene, {0.0, 0.0, 0.0}, {{{0.0, 0.0}}, {{0.0, 1000.0}, radius, transition, 100.0f}, {{800.0, 1500.0}}});
        const auto line = line_of(track);
        for (const bool against : {false, true}) {
            const auto pose = way_along(line, against);
            const auto plan = track::plan_catenary({.length = line.length, .pose = pose});
            const auto spans = spans_of(plan);
            double in_curve = 0.0, change = 0.0;
            for (std::size_t i = 0; i < spans.size(); ++i) {
                const double k = std::abs(pose(plan.masts[i].at + spans[i] * 0.5).curvature);
                if (near(k, 1.0 / radius, 1e-9)) in_curve = (std::max)(in_curve, spans[i]);
                if (i > 0) change = (std::max)(change, (std::max)(spans[i], spans[i - 1]) / (std::min)(spans[i], spans[i - 1]) - 1.0);
            }
            check(in_curve > most * 0.8 && in_curve <= most, name + ": the spans in the curve: " + std::to_string(in_curve));
            check(change <= 0.18, name + ": neighbouring spans alike: " + std::to_string(change));
            check(highest(spans) <= 65.01 && plan.too_long.empty(), name + ": none too long");
            check_aside(name, pose, plan);
        }
        scene.destroy(*scene.find(track.id()));
    }
}

void hanging() {
    scene::Scene scene;
    const auto& track = add_track(scene, {500.0, 80.0, -300.0}, {{{0.0, 0.0}}, {{0.0, 900.0}, 600.0, 80.0, 120.0f}, {{900.0, 1300.0}}}, 9.0);
    const auto line = line_of(track);
    auto& object = add_catenary(scene, track, line, track::plan_catenary({.length = line.length, .pose = line.pose}));
    auto* c = object.get<track::TrackCatenary>();
    const auto placed = track::catenary_posts(object, {});
    const auto& posts = placed.posts;
    check(posts.size() == c->supports.size() && posts.front().anchor && posts.back().anchor && !posts[1].anchor, "the first and the last mast anchor the wires");
    auto form = track::catenary_form(*c);
    check(form.wires == 1 && !form.messenger_over_wire, "alternating current: one contact wire");
    double last = 0.0;
    bool alternates = true, outside = true, heights = true, over_axis = true, over_wire = true;
    std::size_t in_curve = 0, straight = 0;
    for (std::size_t i = 1; i + 1 < posts.size(); ++i) {
        const auto& p = posts[i];
        const auto span = track::catenary_span(p, posts[i + 1], form);
        const auto wire = from_track(p.pose, span.contact[0].front()), messenger = from_track(p.pose, span.messenger.front());
        heights = heights && near(wire.y, 6.25, 1e-6) && near(messenger.y, 6.25 + 1.8, 1e-6);
        if (p.pose.curvature == 0.0) {
            ++straight;
            alternates = alternates && near(std::abs(wire.x), 0.3, 1e-6) && (last == 0.0 || wire.x * last < 0.0);
            over_axis = over_axis && near(messenger.x, 0.0, 1e-6);
        } else if (near(p.pose.curvature, 1.0 / 600.0, 1e-9)) {
            ++in_curve;
            outside = outside && near(wire.x, -0.4, 1e-6); // to the right the curve goes: its outside is the left
            over_wire = over_wire && near(messenger.x, wire.x, 1e-6);
        }
        last = wire.x;
    }
    check(straight > 5 && in_curve > 3, "masts on the straight and in the curve");
    check(heights, "the contact wire 6.25 m over the rails at the masts, the messenger 1.8 m over it");
    check(alternates, "the stagger in turn right and left, 0.3 m");
    check(outside, "the stagger in the curve 0.4 m to its outside");
    check(over_axis && over_wire, "the messenger over the axis on the straight, over the wire in the curve");
    // Between the masts, on the straight: the wire over the rails as at them;
    // the messenger's sag by the span.
    {
        const auto span = track::catenary_span(posts[2], posts[3], form);
        const auto& wire = span.contact[0];
        const double length = glm::length(wire.back() - wire.front());
        double worst = 0.0;
        for (const auto& p : wire) {
            const auto at = track::nearest_on_path(line, p);
            worst = (std::max)(worst, std::abs(from_track(at->pose, p).y - 6.25));
        }
        check(worst < 0.01, "the wire's height over the rails between the masts: " + std::to_string(worst));
        double sag = 0.0;
        for (const auto& p : span.messenger) {
            const double t = glm::dot(p - span.messenger.front(), span.messenger.back() - span.messenger.front()) / std::pow(glm::length(span.messenger.back() - span.messenger.front()), 2.0);
            sag = (std::max)(sag, (span.messenger.front() + (span.messenger.back() - span.messenger.front()) * t).y - p.y);
        }
        check(near(sag, 15.5 * length * length / (8.0 * 18000.0), 0.02) && sag > 0.3, "the messenger's sag: " + std::to_string(sag));
        double step = 0.0;
        bool hang = span.droppers.size() > 4;
        for (std::size_t k = 0; k < span.droppers.size(); ++k) {
            const auto& d = span.droppers[k];
            hang = hang && d[0].y - d[1].y > 1.0 && d[0].y - d[1].y < 1.8 && std::hypot(d[0].x - d[1].x, d[0].z - d[1].z) < 0.35;
            if (k > 0) step = (std::max)(step, glm::length(d[1] - span.droppers[k - 1][1]));
        }
        check(hang && step <= 8.6, "the droppers from the messenger to the wire, 8.5 m apart at most");
    }
    // Direct current: two wires 40 mm apart, the messenger over them on the straight too.
    c->current = track::CatenaryCurrent::direct;
    form = track::catenary_form(*c);
    {
        const auto span = track::catenary_span(posts[2], posts[3], form);
        check(span.contact.size() == 2 && near(glm::length(span.contact[0][2] - span.contact[1][2]), 0.04, 1e-6), "direct current: two wires 40 mm apart");
        const auto messenger = from_track(posts[2].pose, span.messenger.front());
        check(near(messenger.x, posts[2].stagger, 1e-6) && near(std::abs(messenger.x), 0.3, 1e-6), "direct current: the messenger over the wires");
    }
    c->wires = 1;
    check(track::catenary_form(*c).wires == 1, "the wires' number as set");
    c->wires = 0;
    c->current = track::CatenaryCurrent::alternating;
    // The masts clear of the track, on their side; the brackets reach the wires.
    form = track::catenary_form(*c);
    bool clear = true;
    for (std::size_t i = 0; i < posts.size(); ++i) {
        const auto d = track::mast_place(posts[i], form) - posts[i].pose.position;
        const double aside = glm::dot(d, right(posts[i].pose.heading));
        clear = clear && aside > 3.3 && aside < 3.9 && std::abs(glm::dot(d, forward(posts[i].pose.heading))) < 1e-6;
    }
    check(clear, "the masts on the right, their near face 3.3 m from the axis");
    const auto shape = track::catenary_shape(posts, 0, posts.size() - 1, form, posts[0].pose.position);
    std::size_t masts = 0;
    for (const auto& b : shape.bars) masts += b.stuff == Stuff::concrete && b.radius_from > b.radius_to;
    check(masts == posts.size(), "a mast at each place");
    std::size_t ends = 0; // the wires' own insulators by the anchor masts
    for (const auto& b : shape.bars) ends += b.stuff == Stuff::insulator && near(b.radius_from, 0.06, 1e-6);
    check(ends == 4, "an insulator in each wire by each anchor mast: " + std::to_string(ends));
    // Two stays from each anchor mast into a block whose head is over the
    // ground (0.5 m and more under the rails) and whose foot is deep in it.
    std::size_t blocks = 0, stays = 0;
    for (const auto& b : shape.bars) {
        if (b.stuff != Stuff::concrete || b.count != 2 || !near(b.radius_from, 0.24, 1e-6)) continue;
        const auto &foot = shape.points[b.first], &head = shape.points[b.first + 1];
        const auto from_mast = [&](const track::CatenaryPost& p) { return posts[0].pose.position + glm::dvec3(head[0], head[1], head[2]) - track::mast_place(p, form); };
        const auto first = from_mast(posts.front()), last = from_mast(posts.back());
        const double level = head[1] - (glm::length(first) < glm::length(last) ? first : last).y; // its mast's rail heads
        blocks += foot[1] - level < -1.5 && head[1] - level > -0.5 && head[1] - level < 0.0;
        for (const auto& stay : shape.bars) {
            const auto& end = shape.points[stay.first + stay.count - 1];
            stays += stay.stuff == Stuff::steel && std::hypot(end[0] - head[0], end[1] - head[1], end[2] - head[2]) < 0.1f;
        }
    }
    check(blocks == 2 && stays == 4, "each anchor mast's two stays held by a block in the ground: " + std::to_string(blocks) + ", " + std::to_string(stays));
    std::size_t reached = 0;
    for (std::size_t i = 1; i + 1 < posts.size(); ++i) {
        const auto wire = track::over_track(posts[i].pose, posts[i].stagger, 6.25) - posts[0].pose.position;
        for (const auto& b : shape.bars) {
            if (b.stuff != Stuff::steel) continue;
            const auto& p = shape.points[b.first + b.count - 1];
            if (glm::length(glm::dvec3(p[0], p[1], p[2]) - wire) < 0.02) {
                ++reached;
                break;
            }
        }
    }
    check(reached == posts.size() - 2, "a bracket holds the wire at every mast between the anchors: " + std::to_string(reached));
}

// Every contact wire of the placed pieces, in the route's metres.
std::vector<std::vector<glm::dvec3>> contact_wires(const track::TrackPlacer::Result& placed) {
    std::vector<std::vector<glm::dvec3>> out;
    std::vector<const track::TrackPlacer::Placed*> pieces;
    for (const auto& [_, list] : placed.tiles)
        for (const auto& p : list)
            if (p.part.kind == track::TrackPart::Kind::catenary) pieces.push_back(&p);
    std::sort(pieces.begin(), pieces.end(), [](const auto* a, const auto* b) { return std::pair(a->part.object, a->part.index) < std::pair(b->part.object, b->part.index); });
    for (const auto* p : pieces) {
        const auto& at = p->placement.position;
        const glm::dvec3 origin{at.tile_x * formats::route_tile_size + at.x, at.y, at.tile_z * formats::route_tile_size + at.z};
        for (const auto& b : p->placement.catenary->bars) {
            if (b.stuff != Stuff::contact) continue;
            std::vector<glm::dvec3> wire;
            for (std::uint32_t i = b.first; i < b.first + b.count; ++i) {
                const auto& q = p->placement.catenary->points[i];
                wire.push_back(origin + glm::dvec3(q[0], q[1], q[2]));
            }
            out.push_back(std::move(wire));
        }
    }
    return out;
}

void placing() {
    scene::Scene scene;
    // Two tracks end to end across the border of the tiles 0 and 1 (z 1024).
    const auto& a = add_track(scene, {0.0, 50.0, 300.0}, {{{0.0, 0.0}}, {{0.0, 600.0}}});
    const auto& b = add_track(scene, {0.0, 50.0, 900.0}, {{{0.0, 0.0}}, {{0.0, 700.0}}});
    const auto la = line_of(a), lb = line_of(b);
    const auto pose = [&](const double s) { return s <= la.length ? la.pose(s) : lb.pose(s - la.length); };
    const double length = la.length + lb.length;
    const auto plan = track::plan_catenary({.length = length, .pose = pose});
    auto& object = scene.create("line");
    {
        auto& c = object.add<track::TrackCatenary>();
        for (const auto& mast : plan.masts) {
            const bool first = mast.at <= la.length;
            const double s = first ? mast.at : mast.at - la.length;
            c.supports.push_back(track::catenary_support({.track = first ? a.id() : b.id(), .path = 0, .distance = s, .pose = (first ? la : lb).pose(s)}, mast.stand));
        }
    }
    (void)track::follow_catenary(object, {});
    track::TrackPlacer placer;
    const auto placed = placer.place(scene, {});
    const auto wires = contact_wires(placed);
    check(wires.size() == plan.masts.size() - 1, "a contact wire a span: " + std::to_string(wires.size()));
    double gap = 0.0, covered = 0.0;
    for (std::size_t i = 0; i < wires.size(); ++i) {
        covered += glm::length(wires[i].back() - wires[i].front());
        if (i > 0) gap = (std::max)(gap, glm::length(wires[i].front() - wires[i - 1].back()));
    }
    check(gap < 0.001 && covered > length - 0.1, "the wires whole over the tracks' joint and the tiles' border: " + std::to_string(gap));
    std::set<std::int32_t> tiles;
    std::set<std::pair<std::int32_t, std::uint32_t>> uids;
    std::size_t pieces = 0;
    for (const auto& [tile, list] : placed.tiles)
        for (const auto& p : list) {
            if (p.part.kind != track::TrackPart::Kind::catenary) continue;
            ++pieces;
            tiles.insert(tile.second);
            check(uids.insert({tile.second, p.placement.uid}).second && p.placement.uid >= track::track_uid_base, "a number of its own for each piece");
            check(p.placement.kind == formats::WorldObjectKind::gantry && p.placement.shape_file.empty() && p.placement.catenary, "a piece is made, no shape file");
        }
    check(pieces == (plan.masts.size() - 1 + 4) / 5 && tiles.size() == 2, "pieces of five spans in both tiles");
    // Nothing changed: the same models; one mast moved: its pieces' alone.
    const auto shapes_of = [&](const track::TrackPlacer::Result& r) {
        std::map<std::size_t, std::shared_ptr<const formats::CatenaryShape>> out;
        for (const auto& [_, list] : r.tiles)
            for (const auto& p : list)
                if (p.part.kind == track::TrackPart::Kind::catenary) out[p.part.index] = p.placement.catenary;
        return out;
    };
    const auto before = shapes_of(placed), again = shapes_of(placer.place(scene, {}));
    check(before == again, "placed again: the same models");
    {
        track::TrackPlacer fresh;
        const auto made = shapes_of(fresh.place(scene, {}));
        check(made.size() == before.size() && std::equal(made.begin(), made.end(), before.begin(), [](const auto& x, const auto& y) { return x.second->hash == y.second->hash; }),
              "made anew: the same hashes");
    }
    object.get<track::TrackCatenary>()->supports[2].distance += 5.0;
    const auto moved = shapes_of(placer.place(scene, {}));
    check(moved.at(0) != before.at(0) && moved.at(0)->hash != before.at(0)->hash && moved.at(1) == before.at(1), "a mast moved: its own piece made again, not the next");
    object.get<track::TrackCatenary>()->supports[2].distance -= 5.0;
    // A model for the masts: placed each, facing the track; openRTS's own not drawn.
    auto* c = object.get<track::TrackCatenary>();
    c->mast.path = "SHAPES/mast.s";
    c->supports[1].side = track::TrackSide::left;
    std::size_t models = 0, concrete = 0, steel = 0;
    bool places = true;
    for (const auto& [_, list] : placer.place(scene, {}).tiles)
        for (const auto& p : list) {
            if (p.part.kind == track::TrackPart::Kind::mast) {
                ++models;
                const bool left = p.part.index == 1;
                places = places && p.placement.shape_file == "SHAPES/mast.s" && p.placement.kind == formats::WorldObjectKind::static_object
                    && (left ? p.placement.position.x < -3.3 : p.placement.position.x > 3.3) && near(p.placement.position.y, 50.0, 1e-3)
                    && near(std::abs(p.placement.rotation[1]), left ? 1.0 : 0.0, 1e-5);
            } else if (p.part.kind == track::TrackPart::Kind::catenary) {
                for (const auto& bar : p.placement.catenary->bars) concrete += bar.stuff == Stuff::concrete, steel += bar.stuff == Stuff::steel;
            }
        }
    check(models == plan.masts.size() && places && concrete == 0 && steel == 0, "the masts of a model: placed one each, the left one turned round, none of openRTS's own");
    c->brackets = true;
    steel = 0;
    for (const auto& [_, list] : placer.place(scene, {}).tiles)
        for (const auto& p : list)
            if (p.placement.catenary)
                for (const auto& bar : p.placement.catenary->bars) steel += bar.stuff == Stuff::steel;
    check(steel > 0, "openRTS's brackets on the model's masts");
    c->mast.path.clear();
    c->brackets = false;
    object.active = false;
    check(contact_wires(placer.place(scene, {})).empty(), "a line switched off is not placed");
    object.active = true;
    // Not a route's object: the tile read from a .w has none of it.
    formats::WorldObjectPlacement plain, with;
    plain.kind = with.kind = formats::WorldObjectKind::gantry;
    with.catenary = before.at(0);
    check(!plain.catenary && !assets::same_placement(plain, with), "two placements told apart by their contact line");

    // The track laid again (another object in its place): the masts go to it.
    const auto places_before = object.get<track::TrackCatenary>()->supports;
    scene.destroy(*scene.find(b.id()));
    const auto& b2 = add_track(scene, {0.0, 50.0, 900.0}, {{{0.0, 0.0}}, {{0.0, 700.0}}});
    check(track::follow_catenary(object, {}), "the track laid again: the masts follow it");
    const auto& after = object.get<track::TrackCatenary>()->supports;
    bool same = after.size() == places_before.size();
    std::size_t on_new = 0;
    for (std::size_t i = 0; same && i < after.size(); ++i) {
        same = same && glm::length(after[i].place - places_before[i].place) < 0.002;
        on_new += after[i].track.id == b2.id();
    }
    check(same && on_new > 5, "each where it stood, on the new track");
    scene.destroy(*scene.find(b2.id()));
    const auto left = track::catenary_posts(object, {});
    check(left.posts.size() == plan.masts.size() - on_new, "no rails: those masts are left out");

    // Written and read.
    const auto text = scene::save_scene(scene);
    const auto read = scene::load_scene(text, registry());
    check(read.ok() && scene::save_scene(*read.scene) == text, "the scene written, read and written the same");
}

// Laid against the track's own way: the same wires, the masts on its own right.
void against() {
    scene::Scene scene;
    const auto& track = add_track(scene, {0.0, 0.0, 0.0}, {{{0.0, 0.0}}, {{0.0, 700.0}, 600.0, 80.0, 100.0f}, {{600.0, 1100.0}}});
    const auto line = line_of(track);
    const auto pose = way_along(line, true);
    const auto plan = track::plan_catenary({.length = line.length, .pose = pose});
    const auto& object = add_catenary(scene, track, line, plan, true);
    const auto posts = track::catenary_posts(object, {}).posts;
    bool same = posts.size() == plan.masts.size();
    for (std::size_t i = 0; same && i < posts.size(); ++i) {
        const auto p = pose(plan.masts[i].at);
        same = near(std::cos(p.heading - posts[i].pose.heading), 1.0, 1e-6) && near(p.curvature, posts[i].pose.curvature, 1e-6)
            && glm::length(p.position - posts[i].pose.position) < 0.01;
        if (near(posts[i].pose.curvature, -1.0 / 600.0, 1e-9)) same = same && near(posts[i].stagger, 0.4, 1e-9); // to the left now: outside is the right
    }
    check(same, "against the track's way: the masts' poses the way of the line, the stagger outside");
}

// What the renderer makes of it.
void model() {
    scene::Scene scene;
    const auto& track = add_track(scene, {0.0, 0.0, 0.0}, {{{0.0, 0.0}}, {{0.0, 600.0}}});
    const auto line = line_of(track);
    const auto& object = add_catenary(scene, track, line, track::plan_catenary({.length = line.length, .pose = line.pose}));
    const auto posts = track::catenary_posts(object, {}).posts;
    const auto shape = track::catenary_shape(posts, 0, 5, track::catenary_form(*object.get<track::TrackCatenary>()), posts[2].pose.position);
    const auto built = renderer::build_catenary_model(shape);
    check(built.error.empty() && built.model.level_distances.size() == 3, "a model of three levels");
    const auto model = assets::import_msts_shape(built.model);
    check(model.ok(), "a model openRTS takes: " + model.error);
    const auto wires = renderer::find_thin_wires(model);
    std::size_t triangles[3]{};
    for (std::size_t d = 0; d < model.draws.size(); ++d) {
        const auto& draw = model.draws[d];
        triangles[draw.level] += draw.index_count / 3;
        const bool metal = draw.material == static_cast<std::uint32_t>(renderer::CatenaryMaterial::metal);
        check(wires.draws[d] == (metal ? 1 : 0), "the wires' own draw alone is thin wires, level " + std::to_string(draw.level));
        // Every triangle faces out: clockwise seen from there.
        std::size_t wrong = 0;
        for (auto i = draw.first_index; i < draw.first_index + draw.index_count; i += 3) {
            glm::vec3 p[3], n{0.0f};
            for (int k = 0; k < 3; ++k) {
                const auto& v = model.vertices[model.indices[i + k]];
                p[k] = {v.position[0], v.position[1], v.position[2]};
                n += glm::vec3{v.normal[0], v.normal[1], v.normal[2]};
            }
            if (glm::dot(glm::cross(p[1] - p[0], p[2] - p[0]), n) <= 0.0f) ++wrong;
        }
        check(wrong == 0, "faces out: " + std::to_string(wrong) + " wrong");
    }
    check(triangles[0] > triangles[1] * 3 && triangles[1] > triangles[2] * 3 && triangles[2] > 0, "each level simpler: " + std::to_string(triangles[0]) + ", " + std::to_string(triangles[1]) + ", " + std::to_string(triangles[2]));
    // Every point of a contact wire keeps its way out from the axis.
    std::size_t contact = 0, kept = 0;
    for (std::size_t v = 0; v < model.vertices.size(); ++v) {
        const auto& p = model.vertices[v].position;
        for (const auto& bar : shape.bars) {
            if (bar.stuff != Stuff::contact) continue;
            for (std::uint32_t i = bar.first; i < bar.first + bar.count; ++i) {
                const auto& q = shape.points[i];
                if (std::abs(glm::distance(glm::vec3{p[0], p[1], p[2]}, glm::vec3{q[0], q[1], q[2]}) - bar.radius_from) > 1e-4f) continue;
                ++contact;
                const auto out = renderer::unpack_thin_wire(wires.colours[v]);
                kept += near(out[3], bar.radius_from, 1e-4);
            }
        }
    }
    check(contact > 100 && kept == contact, "the contact wire's points all on a thin wire: " + std::to_string(kept) + " of " + std::to_string(contact));
}

} // namespace

int main() {
    planning();
    hanging();
    placing();
    against();
    model();
    if (failures == 0) std::cout << "the contact line's checks passed\n";
    return failures == 0 ? 0 : 1;
}
