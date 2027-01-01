// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/train_paths.hpp>

#include <openrts/core/virtual_path.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/move.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/library.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace openrts::project {

namespace {

using simulation::PathPlan;
using simulation::PlanPoint;
using simulation::PlanPointKind;
using simulation::TrackLocation;
using Kind = TrainPathProblem::Kind;

// A point nearer than this to a switch's toe lies on its other branch too,
// as far as a .pat's millimetres tell.
constexpr double from_node_ends = 2.0;

glm::dvec3 metres(const simulation::TrackPoint& p) {
    return {p.tile_x * simulation::tile_size + p.x, p.y, p.tile_z * simulation::tile_size + p.z};
}

std::string metres_text(const double value) {
    char text[32];
    std::snprintf(text, sizeof text, value < 10.0 ? "%.1f" : "%.0f", value);
    return text;
}

double length_of(const simulation::TrainRoute& route) {
    double length = 0.0;
    for (const auto& leg : route.legs) length += leg.length();
    return length;
}

// The tracks a way runs on and which way along them, in its order.
std::vector<std::pair<std::uint32_t, bool>> nodes_of(const simulation::TrainRoute& route) {
    std::vector<std::pair<std::uint32_t, bool>> out;
    for (const auto& leg : route.legs)
        for (const auto& span : leg.spans)
            if (span.length() > 1e-6 && (out.empty() || out.back() != std::pair{span.node, span.forward})) out.emplace_back(span.node, span.forward);
    return out;
}

} // namespace

std::string train_path_problem_message(const TrainPathProblem& problem) {
    std::string out;
    std::size_t next = 0;
    for (std::size_t i = 0; i < problem.message.size(); ++i) {
        if (problem.message.compare(i, 2, "%s") == 0) {
            out += next < problem.arguments.size() ? problem.arguments[next++] : std::string();
            ++i;
        } else {
            out += problem.message[i];
        }
    }
    return out;
}

TrainPathFinder::TrainPathFinder(std::shared_ptr<const simulation::TrackNetwork> network, const track::BuiltTrack& built)
    : network_(std::move(network)), spans_(built.spans) {
    for (std::size_t i = 0; i < spans_.size(); ++i) of_object_[spans_[i].object].push_back(i);
    for (const auto& [way, junctions] : built.switch_ways)
        for (const auto& [junction, branch] : junctions)
            if (const auto* node = network_->node(junction); node && branch + 1 < node->pins.size()) branches_[way].insert(node->pins[branch + 1].node);
}

std::optional<TrackLocation> TrainPathFinder::locate(const track::TrainPathSpot& at) const {
    const auto spans = of_object_.find(at.spot.track);
    if (spans == of_object_.end()) return std::nullopt;
    const auto& to = at.pose.position;
    const auto away = [&](const std::uint32_t node, const double offset) {
        const auto p = network_->point(node, offset);
        if (!p) return 1e18;
        const auto d = metres(*p) - to;
        return std::sqrt(d.x * d.x + d.z * d.z);
    };
    // The nearest place of each of its stretches, how far it is and how
    // much it is turned.
    struct Near {
        std::uint32_t node = 0;
        double offset = 0.0, away = 0.0, turned = 0.0;
        bool own = false;
    };
    const auto branch = branches_.find({at.spot.track, at.spot.path});
    std::vector<Near> near;
    for (const auto i : spans->second) {
        const auto& span = spans_[i];
        const double length = span.end - span.start;
        if (length <= 0.0) continue; // a junction
        Near best{span.node, span.start, 1e18};
        const auto steps = static_cast<int>(std::ceil(length / 5.0));
        for (int k = 0; k <= steps; ++k) {
            const double offset = span.start + length * k / steps;
            if (const double d = away(span.node, offset); d < best.away) {
                best.away = d;
                best.offset = offset;
            }
        }
        double from = (std::max)(span.start, best.offset - length / steps), until = (std::min)(span.end, best.offset + length / steps);
        for (int k = 0; k < 40; ++k) {
            const double a = from + (until - from) / 3.0, b = until - (until - from) / 3.0;
            if (away(span.node, a) < away(span.node, b)) until = b;
            else from = a;
        }
        best.offset = (from + until) * 0.5;
        best.away = away(span.node, best.offset);
        if (const auto p = network_->point(span.node, best.offset))
            best.turned = std::abs(std::sin(static_cast<double>(p->heading) - at.pose.heading));
        best.own = branch != branches_.end() && branch->second.contains(span.node);
        near.push_back(best);
    }
    if (near.empty()) return std::nullopt;
    // The one it lies on; where two lie together (a switch's first metres),
    // the branch of its own path.
    const auto cost = [](const Near& n) { return n.away + 5.0 * n.turned; };
    const auto first = std::min_element(near.begin(), near.end(), [&](const Near& a, const Near& b) { return cost(a) < cost(b); });
    const Near* chosen = &*first;
    for (const auto& n : near)
        if (n.own && !chosen->own && cost(n) < cost(*first) + 0.05) chosen = &n;
    if (chosen->away > 1.0) return std::nullopt;
    const auto* node = network_->node(chosen->node);
    if (!node) return std::nullopt;
    const double keep = (std::min)(from_node_ends, node->length * 0.5);
    return TrackLocation{chosen->node, std::clamp(chosen->offset, keep, node->length - keep), true};
}

std::optional<scene::ObjectId> TrainPathFinder::object_at(const std::uint32_t node, const double offset) const {
    auto it = std::lower_bound(spans_.begin(), spans_.end(), node, [](const track::TrackSpan& s, const std::uint32_t n) { return s.node < n; });
    std::optional<scene::ObjectId> found;
    for (; it != spans_.end() && it->node == node; ++it) {
        if (it->start > offset + 1e-3 && found) break;
        found = it->object;
        if (it->end >= offset - 1e-3) break;
    }
    return found;
}

TrainPathWay TrainPathFinder::find(const scene::Scene& scene, const track::PieceSource& pieces, const std::span<const track::TrainPathPoint> points,
                                   const std::string& name) const {
    TrainPathWay out;
    out.plan.name = name;
    std::vector<TrackLocation> at;
    const auto told = [&](const std::size_t i, const Kind kind, const char* start, const char* end, const char* between, const glm::dvec3& where) {
        if (out.problem) return;
        TrainPathProblem p;
        p.kind = kind;
        p.point = i;
        p.position = where;
        if (i == 0) {
            p.message = start;
        } else if (i + 1 == points.size()) {
            p.message = end;
        } else {
            p.message = between;
            p.arguments = {std::to_string(i + 1)};
        }
        out.problem = std::move(p);
    };
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto spot = track::train_path_spot(scene, points[i], pieces);
        out.places.push_back(spot ? spot->pose.position : points[i].place);
        if (!spot) {
            told(i, Kind::rails_gone, "no rails under its start any more", "no rails under its end any more", "no rails under its point %s any more",
                 points[i].place);
            continue;
        }
        if (const auto where = locate(*spot)) {
            at.push_back(*where);
            continue;
        }
        told(i, Kind::not_built, "the track under its start is not built", "the track under its end is not built",
             "the track under its point %s is not built", spot->pose.position);
        if (out.problem && out.problem->point == i) out.problem->objects = {spot->spot.track};
    }
    if (out.problem) return out;
    if (points.size() < 2 || (points.size() == 2 && at[0].node == at[1].node && std::abs(at[0].offset - at[1].offset) < 1.0)) {
        TrainPathProblem p;
        p.kind = Kind::no_end;
        p.message = points.empty() ? "it has no points" : points.size() < 2 ? "it has no end yet" : "it ends where it starts";
        if (!out.places.empty()) p.position = out.places.front();
        out.problem = std::move(p);
        return out;
    }
    auto& plan = out.plan;
    plan.start = at.front();
    for (std::size_t i = 1; i < points.size(); ++i) {
        PlanPoint p;
        p.node = at[i].node;
        p.offset = at[i].offset;
        if (i + 1 == points.size()) {
            p.kind = PlanPointKind::end;
        } else if (points[i].kind == track::TrainPathPointKind::back) {
            p.kind = PlanPointKind::reverse;
        } else if (points[i].kind == track::TrainPathPointKind::wait) {
            p.kind = PlanPointKind::wait;
            p.wait = static_cast<float>(std::clamp(std::round(points[i].wait), 0.0, 65535.0));
        }
        plan.points.push_back(p);
    }
    // The way the train faces at the start: the one with the shorter way,
    // the one towards the next point tried first (a way about as straight
    // as can be needs no other).
    const auto start = network_->point(plan.start.node, plan.start.offset);
    const auto towards = out.places[1] - out.places[0];
    const bool ahead = !start || towards.x * std::sin(start->heading) + towards.z * std::cos(start->heading) >= 0.0;
    double straight = 0.0;
    for (std::size_t i = 1; i < out.places.size(); ++i) straight += glm::length(out.places[i] - out.places[i - 1]);
    for (const bool forward : {ahead, !ahead}) {
        plan.start.forward = forward;
        auto route = simulation::build_route(*network_, plan);
        if (!route.ok()) continue;
        const double length = length_of(route);
        if (out.route.ok() && length >= out.length) continue;
        out.route = std::move(route);
        out.length = length;
        if (length <= straight * 1.2) break;
    }
    if (!out.route.ok()) {
        out.problem = why_broken(at, points);
        out.route = {};
        return out;
    }
    plan.start.forward = out.route.legs.front().spans.front().forward;
    double before = 0.0;
    for (const auto& leg : out.route.legs) {
        for (const auto& j : leg.junctions) {
            TrainPathSwitch s;
            s.object = object_at(j.junction, 0.0).value_or(0);
            if (const auto place = network_->node_position(j.junction)) s.position = metres(*place);
            s.distance = before + j.distance;
            s.facing = j.facing;
            const auto* state = network_->junction(j.junction);
            s.diverging = state && j.branch != state->main_route;
            out.switches.push_back(s);
        }
        before += leg.length();
    }
    return out;
}

TrainPathProblem TrainPathFinder::why_broken(const std::vector<TrackLocation>& at, const std::span<const track::TrainPathPoint> points) const {
    TrainPathProblem out;
    // The way through the first `last` points after the start, the shorter
    // of the two the train may face.
    const auto way_to = [&](const std::size_t last) {
        PathPlan plan;
        plan.start = at.front();
        for (std::size_t i = 1; i <= last; ++i) {
            PlanPoint p;
            p.node = at[i].node;
            p.offset = at[i].offset;
            p.kind = i == last ? PlanPointKind::end
                : points[i].kind == track::TrainPathPointKind::back ? PlanPointKind::reverse
                                                                    : PlanPointKind::via;
            plan.points.push_back(p);
        }
        simulation::TrainRoute best;
        for (const bool forward : {true, false}) {
            plan.start.forward = forward;
            auto route = simulation::build_route(*network_, plan);
            if (route.ok() && (!best.ok() || length_of(route) < length_of(best))) best = std::move(route);
        }
        return best;
    };
    std::size_t broken = 1;
    simulation::TrainRoute before; // to the point before the break
    while (broken + 1 < at.size()) {
        auto route = way_to(broken);
        if (!route.ok()) break;
        before = std::move(route);
        ++broken;
    }
    out.point = broken;
    auto from = at[broken - 1];
    const auto& to = at[broken];
    const auto place = [&](const TrackLocation& where) {
        const auto p = network_->point(where.node, where.offset);
        return p ? metres(*p) : points[broken].place;
    };
    out.position = place(from);
    if (const auto object = object_at(from.node, from.offset)) out.objects = {*object};
    const bool faces = before.ok() && broken >= 2;
    if (faces) {
        const bool back = points[broken - 1].kind == track::TrainPathPointKind::back;
        from.forward = before.legs.back().spans.back().forward != back;
        // The other way from there it would go.
        PathPlan plan;
        plan.start = from;
        plan.start.forward = !from.forward;
        plan.points.push_back({.kind = PlanPointKind::end, .node = to.node, .offset = to.offset});
        if (simulation::build_route(*network_, plan).ok()) {
            out.point = broken - 1;
            out.kind = back ? Kind::no_turn : Kind::turn_here;
            out.message = back ? "no way back from its point %s: the way on goes ahead" : "the way on from its point %s goes back: the train must turn there";
            out.arguments = {std::to_string(broken)};
            return out;
        }
    }
    const auto found = simulation::find_break(*network_, from, to, faces);
    const auto object_by = [&](const std::uint32_t n) -> std::optional<scene::ObjectId> {
        const auto* node = network_->node(n);
        if (!node) return std::nullopt;
        if (node->kind != formats::TrackNodeKind::end || node->pins.empty()) return object_at(n, 0.0);
        const auto& pin = node->pins.front();
        const auto* vector = network_->node(pin.node);
        return object_at(pin.node, pin.direction == 1 || !vector ? 0.0 : vector->length);
    };
    using simulation::RouteBreak;
    if (found.kind == RouteBreak::Kind::gap) {
        out.kind = Kind::gap;
        out.position = metres(found.from);
        out.other = metres(found.to);
        out.objects.clear();
        for (const auto n : {found.from_node, found.to_node})
            if (const auto object = object_by(n); object && (out.objects.empty() || out.objects.front() != *object)) out.objects.push_back(*object);
        if (found.distance < 0.5) {
            out.message = "the rails on its way lie end to end but are not joined";
        } else {
            out.message = "the rails do not join on its way: a gap of %s m";
            out.arguments = {metres_text(found.distance)};
        }
        return out;
    }
    if (found.kind == RouteBreak::Kind::turn && found.turn) {
        out.kind = Kind::turn;
        out.position = metres(found.from);
        if (const auto object = object_by(found.from_node)) out.objects = {*object};
        // Room for a train past the switch, short of the track's other end.
        auto turn = *found.turn;
        if (const auto* node = network_->node(turn.node)) {
            const double in = (std::min)(300.0, (std::max)(node->length - 20.0, node->length * 0.5));
            turn.offset = turn.forward ? in : node->length - in;
        }
        out.turn = place(turn);
        out.message = "no way in one run: the train has to pass a switch and come back";
        return out;
    }
    out.kind = Kind::turns;
    out.message = "no way: the train has to turn back more than once";
    return out;
}

std::vector<std::vector<glm::dvec3>> TrainPathFinder::line(const TrainPathWay& way, const double step) const {
    std::vector<std::vector<glm::dvec3>> out;
    for (const auto& leg : way.route.legs) {
        auto& points = out.emplace_back();
        double next = 0.0;
        for (const auto& span : leg.spans)
            for (const double length = span.length(); next <= span.start + length; next += step) {
                const double in = next - span.start;
                if (const auto p = network_->point(span.node, span.forward ? span.from + in : span.from - in)) points.push_back(metres(*p));
            }
        if (const auto last = leg.at(leg.length()))
            if (const auto p = network_->point(last->node, last->offset))
                if (const auto end = metres(*p); points.empty() || glm::length(points.back() - end) > 1e-3) points.push_back(end);
    }
    return out;
}

formats::TrainPath TrainPathFinder::file(const TrainPathWay& way, const track::TrackTrainPath& path, const std::string& name) const {
    auto out = simulation::path_from_route(*network_, way.plan, way.route);
    out.file = path.file;
    out.id = path.file;
    out.name = name;
    out.start = path.start_name.empty() ? name : path.start_name;
    out.end = path.end_name.empty() ? name : path.end_name;
    return out;
}

std::vector<track::TrainPathPoint> TrainPathFinder::back(const scene::Scene& scene, const track::PieceSource& pieces,
                                                         const std::span<const track::TrainPathPoint> points) const {
    std::vector<track::TrainPathPoint> out(points.rbegin(), points.rend());
    const auto there = find(scene, pieces, points);
    if (!there.ok()) return out;
    // The way there run back: its tracks, and how far along it each lies.
    struct Run {
        std::uint32_t node = 0;
        bool forward = true;
        double middle = 0.0, at = 0.0; // the middle's offset, its distance from the new start
    };
    std::vector<Run> wanted;
    std::vector<double> points_at{0.0}; // each point's distance from the old start, then from the new one
    double before = 0.0;
    for (const auto& leg : there.route.legs) {
        for (const auto& span : leg.spans)
            if (span.length() > 1e-6)
                wanted.push_back({span.node, !span.forward, (span.from + span.to) * 0.5, there.length - (before + span.start + span.length() * 0.5)});
        for (const auto& mark : leg.marks) points_at.push_back(before + mark.distance);
        before += leg.length();
    }
    std::reverse(points_at.begin(), points_at.end());
    for (auto& d : points_at) d = there.length - d;
    if (points_at.size() != out.size()) return out;
    std::vector<Run> runs;
    for (auto r = wanted.rbegin(); r != wanted.rend(); ++r)
        if (runs.empty() || runs.back().node != r->node || runs.back().forward != r->forward) runs.push_back(*r);
    const auto same = [](const Run& a, const std::pair<std::uint32_t, bool>& b) { return a.node == b.first && a.forward == b.second; };
    std::set<std::size_t> held; // the runs a point was put on
    for (std::size_t tries = 0; tries < runs.size() + 1; ++tries) {
        const auto found = find(scene, pieces, out);
        const auto now = nodes_of(found.route);
        std::size_t i = 0;
        while (i < runs.size() && i < now.size() && same(runs[i], now[i])) ++i;
        if (found.ok() && i == runs.size() && i == now.size()) break;
        // The first of its tracks the way back leaves out (none left to
        // hold it to: as it is).
        while (i < runs.size() && held.contains(i)) ++i;
        if (i >= runs.size()) break;
        held.insert(i);
        const auto object = object_at(runs[i].node, runs[i].middle);
        const auto place = network_->point(runs[i].node, runs[i].middle);
        if (!object || !place) break;
        const auto on = track::nearest_track_place(scene, pieces, metres(*place), 1.0, scene.find(*object));
        if (!on) break;
        std::size_t index = 1;
        while (index + 1 < points_at.size() && points_at[index] < runs[i].at) ++index;
        out.insert(out.begin() + static_cast<std::ptrdiff_t>(index), track::train_path_point(*on));
        points_at.insert(points_at.begin() + static_cast<std::ptrdiff_t>(index), runs[i].at);
    }
    return out;
}

std::vector<TrainPathFound> find_train_paths(const TrainPathFinder& finder, const scene::Scene& scene, const track::PieceSource& pieces) {
    std::vector<TrainPathFound> out;
    for (const auto* object : scene.ordered())
        if (const auto* path = object->get<track::TrackTrainPath>(); path && object->active_in_hierarchy())
            out.push_back({object->id(), object->name, finder.find(scene, pieces, path->points, object->name)});
    return out;
}

bool has_train_paths(const scene::Scene& scene) {
    for (const auto* object : scene.ordered())
        if (track::is_train_path_object(*object) && object->active_in_hierarchy()) return true;
    return false;
}

std::shared_ptr<simulation::TrackNetwork> built_track_network(const TrackInputs& inputs, const track::BuiltTrack& built) {
    if (!inputs.sections) return nullptr;
    // GLOBAL's and the route's sections with the build's own over them.
    auto sections = *inputs.sections;
    auto own = formats::parse_track_sections(built.sections_text);
    if (own.ok()) sections.merge(std::move(own));
    return std::make_shared<simulation::TrackNetwork>(built.database, std::move(sections));
}

std::string why_not_train_path_file(const std::string& file) {
    if (!track::valid_train_path_file(file)) return ui::tr("A file cannot have that name.");
    return why_not_name("PATHS/" + file + ".pat");
}

std::string train_path_file_named(const std::string_view name) {
    auto stem = track::train_path_file_stem(name);
    return why_not_train_path_file(stem).empty() ? stem : stem + "_path";
}

TrainPathFiles train_path_files(const scene::Scene& scene, const TrackInputs& inputs, const track::BuiltTrack& built, const std::set<std::string>& taken) {
    TrainPathFiles out;
    const auto network = built_track_network(inputs, built);
    if (!network) return out;
    const TrainPathFinder finder(network, built);
    const auto pieces = track::library_piece_source(inputs.sections, inputs.pieces);
    std::set<std::string> have = taken;
    for (const auto& found : find_train_paths(finder, scene, pieces)) {
        if (!found.way.ok()) {
            out.notes.push_back(found.name + ": " + train_path_problem_message(*found.way.problem));
            continue;
        }
        const auto& path = *scene.find(found.object)->get<track::TrackTrainPath>();
        const auto wanted = why_not_train_path_file(path.file).empty() ? path.file : train_path_file_named(found.name);
        auto stem = wanted;
        for (unsigned n = 2; have.contains(core::fold_case(stem)); ++n) stem = wanted + "_" + std::to_string(n);
        have.insert(core::fold_case(stem));
        if (stem != wanted) out.notes.push_back(found.name + ": " + wanted + ".pat is another path's, written as " + stem + ".pat");
        auto file = finder.file(found.way, path, found.name);
        file.file = file.id = stem;
        out.files.push_back({stem + ".pat", formats::write_train_path(file)});
    }
    return out;
}

} // namespace openrts::project
