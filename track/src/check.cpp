// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/check.hpp>

#include <openrts/scene/components.hpp>
#include <openrts/track/alignment.hpp>
#include <openrts/track/bundle.hpp>
#include <openrts/track/catenary_lay.hpp>
#include <openrts/track/chainage.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/formula.hpp>
#include <openrts/track/model.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <unordered_map>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

namespace openrts::track {

namespace {

constexpr double pi = std::numbers::pi;
constexpr double sample_step = 1.0;    // m: along a curve, for the limits
constexpr double crossing_step = 2.0;  // m: the centre lines' segments for the crossings
constexpr double crossing_height = 1.0; // m: closer in height, a level crossing
constexpr double crossing_room = 0.3;  // m: from a connector, two tracks only meet
constexpr double near_ends = 0.5;      // m: two free ends this near should be joined
constexpr double cant_step = 1.0;      // mm: a jump of cant past this

std::string number(const double value, const int decimals) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    return buffer;
}

// A curve's samples for the limits: the poses every metre and either side
// of its breaks (where the jumps are found).
struct CurveSamples {
    std::vector<double> at;
    std::vector<TrackPose> poses;
    std::vector<std::pair<TrackPose, TrackPose>> breaks; // just before and just after
    std::vector<double> break_at;
};

CurveSamples sample_curve(const double length, const std::function<TrackPose(double)>& pose, std::vector<double> breaks) {
    CurveSamples out;
    const int count = std::max(1, static_cast<int>(std::ceil(length / sample_step - 1e-9)));
    for (int i = 0; i <= count; ++i) {
        const double s = length * i / count;
        out.at.push_back(s);
        out.poses.push_back(pose(s));
    }
    std::sort(breaks.begin(), breaks.end());
    breaks.erase(std::unique(breaks.begin(), breaks.end(), [](const double a, const double b) { return b - a < 1e-6; }), breaks.end());
    for (const double b : breaks) {
        if (!(b > 1e-4 && b < length - 1e-4)) continue;
        out.break_at.push_back(b);
        out.breaks.emplace_back(pose(b - 1e-5), pose(b + 1e-5));
    }
    return out;
}

// The part of an object an issue is in: a template and its arguments.
struct Where {
    std::string text;
    std::vector<std::string> arguments;
};

class Checker {
public:
    Checker(const scene::Scene& scene, const PieceSource& pieces, const TrackLimits& limits) : scene_(scene), pieces_(pieces), limits_(limits) {}

    TrackCheck run() {
        TrackCheck out;
        const auto connectors = track_connectors(scene_, pieces_);
        out.connectors = connectors.size();
        // Turnouts, crossovers, diamonds: their diverging curves end at a
        // heel with no transition by design.
        for (const auto* object : scene_.ordered())
            if (const auto* piece = object->get<TrackPiece>())
                if (const auto definition = pieces_ ? pieces_(*piece) : nullptr; definition && definition->paths.size() > 1) switches_.insert(object->id());
        // Converted from an MSTS route: their joints carry its sections'
        // imprecision.
        for (const auto* object : scene_.ordered())
            if (object->get<scene::MstsLink>()) converted_.insert(object->id());
        joints(connectors);
        for (const auto* object : scene_.ordered()) {
            if (!object->active_in_hierarchy()) continue;
            if (!(object->get<TrackPiece>() || object->get<TrackAlignment>() || object->get<TrackFormula>())) continue;
            ++out.objects;
            check_object(*object, connectors);
        }
        crossings(connectors);
        track_objects();
        contact_lines();
        for (auto& issue : check_roads(scene_, pieces_)) issues_.push_back(std::move(issue));
        for (auto& issue : check_platforms(scene_, pieces_)) issues_.push_back(std::move(issue));
        for (auto& issue : check_fences(scene_, pieces_)) issues_.push_back(std::move(issue));
        std::stable_sort(issues_.begin(), issues_.end(), [](const TrackIssue& a, const TrackIssue& b) { return a.kind < b.kind; });
        out.issues = std::move(issues_);
        return out;
    }

private:
    const scene::Scene& scene_;
    const PieceSource& pieces_;
    const TrackLimits& limits_;
    std::vector<TrackIssue> issues_;
    std::set<scene::ObjectId> switches_;
    std::set<scene::ObjectId> converted_;
    // Each object's centre lines (route metres), for the crossings.
    std::vector<std::pair<scene::ObjectId, std::vector<glm::dvec3>>> lines_;

    void add(const TrackIssueKind kind, std::string message, std::vector<std::string> arguments, const glm::dvec3& at,
             std::vector<scene::ObjectId> objects, const Where& where = {}) {
        issues_.push_back({kind, std::move(message), std::move(arguments), where.text, where.arguments, at, std::move(objects)});
    }

    // Joints: apart, bent, jumps across them; one way; to nothing. Free
    // ends, and free ends near each other.
    void joints(const std::vector<NetworkConnector>& connectors) {
        std::map<std::pair<scene::ObjectId, std::uint32_t>, const NetworkConnector*> by_key;
        for (const auto& c : connectors) by_key[{c.object, c.index}] = &c;
        std::unordered_map<long long, std::vector<const NetworkConnector*>> free_cells;
        const auto cell_of = [](const glm::dvec3& p) {
            return (static_cast<long long>(std::floor(p.x)) << 32) ^ static_cast<long long>(static_cast<std::uint32_t>(std::floor(p.z)));
        };
        for (const auto& c : connectors) {
            if (!c.joint.joined()) {
                free_cells[cell_of(c.connector.position)].push_back(&c);
                continue;
            }
            const auto it = by_key.find({c.joint.object.id, c.joint.connector});
            if (it == by_key.end()) {
                add(TrackIssueKind::joint, "a joint to an object or connector that is not there", {}, c.connector.position, {c.object});
                continue;
            }
            const auto& other = *it->second;
            if (other.joint.object.id != c.object || other.joint.connector != c.index) {
                add(TrackIssueKind::joint, "a joint one way only: the other end is not joined back", {}, c.connector.position,
                    {c.object, other.object});
                continue;
            }
            if (std::make_pair(c.object, c.index) > std::make_pair(other.object, other.index)) continue; // each pair once
            const auto fit = joint_fit(c.connector, other.connector);
            const glm::dvec3 middle = 0.5 * (c.connector.position + other.connector.position);
            if (!fits(fit)) {
                const bool msts = converted_.contains(c.object) && converted_.contains(other.object) && fit.gap <= msts_joint_gap;
                add(msts ? TrackIssueKind::msts_joint : TrackIssueKind::joint,
                    msts ? "a joint %s mm apart, bent %s degrees: the MSTS sections' imprecision" : "a joint %s mm apart, bent %s degrees",
                    {number(fit.gap * 1000.0, 1), number(fit.kink * 180.0 / pi, 3)}, middle, {c.object, other.object});
            }
            const bool heel = switches_.contains(c.object) || switches_.contains(other.object);
            if (!heel && std::abs(fit.curvature) >= 1.0 / limits_.transition_radius - 1e-12)
                add(TrackIssueKind::curvature_jump, "the curvature jumps at a joint as from a straight onto a curve of %s m: no transition curve",
                    {number(1.0 / std::abs(fit.curvature), 0)}, middle, {c.object, other.object});
            if (std::abs(fit.cant) > cant_step)
                add(TrackIssueKind::cant_jump, "the cant jumps by %s mm at a joint", {number(std::abs(fit.cant), 0)}, middle, {c.object, other.object});
        }
        // Free ends; two of them near each other once, as a pair.
        std::set<const NetworkConnector*> paired;
        for (const auto& c : connectors) {
            if (c.joint.joined()) continue;
            const NetworkConnector* nearest = nullptr;
            double best = near_ends;
            const auto& p = c.connector.position;
            for (int dz = -1; dz <= 1; ++dz)
                for (int dx = -1; dx <= 1; ++dx) {
                    const auto it = free_cells.find(cell_of(p + glm::dvec3(dx, 0.0, dz)));
                    if (it == free_cells.end()) continue;
                    for (const auto* o : it->second) {
                        if (o == &c || o->object == c.object) continue;
                        const double d = glm::length(o->connector.position - p);
                        if (d < best) {
                            best = d;
                            nearest = o;
                        }
                    }
                }
            if (nearest) {
                if (paired.contains(&c)) continue;
                paired.insert(nearest);
                add(TrackIssueKind::free_end, "two free ends %s m apart are not joined", {number(best, 3)}, p, {c.object, nearest->object});
            } else {
                add(TrackIssueKind::free_end, "a free end", {}, p, {c.object});
            }
        }
    }

    [[nodiscard]] double min_radius(const TrackUse use) const {
        return use == TrackUse::station ? limits_.min_radius_station : limits_.min_radius_main;
    }
    [[nodiscard]] double max_grade(const TrackUse use) const {
        return use == TrackUse::station ? limits_.max_grade_station : limits_.max_grade_main;
    }

    void radius_issue(const double radius, const TrackUse use, const glm::dvec3& at, const scene::ObjectId object, const Where& which) {
        // Under it as shown (to 0.1 m): a library's 300 m held in floats is not under 300.
        if (!(radius < min_radius(use) - 0.05)) return;
        add(TrackIssueKind::limits,
            use == TrackUse::station ? "radius %s m, under the station tracks' %s m" : "radius %s m, under the main tracks' %s m",
            {number(radius, 1), number(min_radius(use), 0)}, at, {object}, which);
    }
    void grade_issue(const double grade, const TrackUse use, const glm::dvec3& at, const scene::ObjectId object, const Where& which) {
        const double per_mille = std::abs(grade) * 1000.0;
        if (!(per_mille > max_grade(use) + 1e-9)) return;
        add(TrackIssueKind::limits,
            use == TrackUse::station ? "grade %s per mille, over the station tracks' %s" : "grade %s per mille, over the main tracks' %s",
            {number(per_mille, 2), number(max_grade(use), 1)}, at, {object}, which);
    }

    // A curve's limits and the jumps inside it (`which`: the part of the object).
    void check_curve(const CurveSamples& c, const TrackUse use, const scene::ObjectId object, const Where& which) {
        if (c.poses.empty()) return;
        std::size_t sharp = 0, steep = 0, high = 0;
        for (std::size_t i = 0; i < c.poses.size(); ++i) {
            if (std::abs(c.poses[i].curvature) > std::abs(c.poses[sharp].curvature)) sharp = i;
            if (std::abs(c.poses[i].grade) > std::abs(c.poses[steep].grade)) steep = i;
            if (std::abs(c.poses[i].cant) > std::abs(c.poses[high].cant)) high = i;
        }
        // Inside its breaks: the jumps.
        for (std::size_t b = 0; b < c.breaks.size(); ++b) {
            const auto& [before, after] = c.breaks[b];
            const double jump = after.curvature - before.curvature;
            if (std::abs(jump) >= 1.0 / limits_.transition_radius - 1e-12)
                add(TrackIssueKind::curvature_jump, "the curvature jumps as from a straight onto a curve of %s m: no transition curve",
                    {number(1.0 / std::abs(jump), 0)}, after.position, {object}, which);
            if (std::abs(after.cant - before.cant) > cant_step)
                add(TrackIssueKind::cant_jump, "the cant jumps by %s mm", {number(std::abs(after.cant - before.cant), 0)}, after.position, {object}, which);
            const double k = std::max(std::abs(before.curvature), std::abs(after.curvature));
            if (k > std::abs(c.poses[sharp].curvature)) {
                // A sharper arc than the grid saw (a short one between breaks).
                radius_issue(1.0 / k, use, after.position, object, which);
                sharp = c.poses.size(); // told
                break;
            }
        }
        if (sharp < c.poses.size() && c.poses[sharp].curvature != 0.0)
            radius_issue(1.0 / std::abs(c.poses[sharp].curvature), use, c.poses[sharp].position, object, which);
        grade_issue(c.poses[steep].grade, use, c.poses[steep].position, object, which);
        if (std::abs(c.poses[high].cant) > limits_.max_cant + 1e-9)
            add(TrackIssueKind::limits, "cant %s mm, over %s mm", {number(std::abs(c.poses[high].cant), 0), number(limits_.max_cant, 0)},
                c.poses[high].position, {object}, which);
        // The ramp between the grid's samples, not across a jump of cant.
        double ramp = 0.0;
        std::size_t ramp_at = 0;
        for (std::size_t i = 1; i < c.poses.size(); ++i) {
            const double ds = c.at[i] - c.at[i - 1];
            if (!(ds > 1e-6)) continue;
            bool jumped = false;
            for (std::size_t b = 0; b < c.break_at.size() && !jumped; ++b)
                jumped = c.break_at[b] > c.at[i - 1] && c.break_at[b] < c.at[i]
                         && std::abs(c.breaks[b].second.cant - c.breaks[b].first.cant) > cant_step;
            if (jumped) continue;
            const double r = std::abs(c.poses[i].cant - c.poses[i - 1].cant) / ds;
            if (r > ramp) {
                ramp = r;
                ramp_at = i;
            }
        }
        if (ramp > limits_.max_cant_ramp + 1e-9)
            add(TrackIssueKind::limits, "the cant runs out at %s mm per metre, steeper than %s", {number(ramp, 2), number(limits_.max_cant_ramp, 1)},
                c.poses[ramp_at].position, {object}, which);
    }

    void centre_line(const scene::ObjectId object, std::vector<glm::dvec3> points) {
        if (points.size() >= 2) lines_.emplace_back(object, std::move(points));
    }

    // A piece's paths: the sharpest radius, its centre lines.
    void piece_paths(const TrackPieceDefinition& definition, const scene::Transform& transform, const glm::dvec3& position,
                     const glm::dquat& rotation, const scene::ObjectId object, const TrackUse use, const Where& which, const bool use_transform) {
        double sharpest = 0.0;
        for (const auto& path : definition.paths) {
            for (const auto& e : path.elements) {
                const auto element = e.element();
                sharpest = std::max({sharpest, std::abs(element.curvature_start), std::abs(element.curvature_end)});
            }
            const double length = path_length(path);
            const int count = std::max(1, static_cast<int>(std::ceil(length / crossing_step)));
            std::vector<glm::dvec3> points;
            for (int i = 0; i <= count; ++i) {
                const auto pose = path_pose(path, length * i / count);
                const glm::dvec3 local(pose.position.x, path.start.y, pose.position.y);
                points.push_back(use_transform ? piece_point(transform, local) : position + rotation * local);
            }
            centre_line(object, std::move(points));
        }
        const glm::dvec3 at = use_transform ? transform.position : position;
        // A turnout's, a crossover's, a diamond's curves are their design
        // (a turnout's number), not held to the line's radius.
        if (sharpest > 0.0 && definition.paths.size() == 1) radius_issue(1.0 / sharpest, use, at, object, which);
        const glm::dvec3 ahead = (use_transform ? glm::dquat(transform.rotation) : rotation) * glm::dvec3(0.0, 0.0, 1.0);
        const double plan = std::hypot(ahead.x, ahead.z);
        if (plan > 1e-9) grade_issue(ahead.y / plan, use, at, object, which);
    }

    void check_object(const scene::Object& object, const std::vector<NetworkConnector>&) {
        const auto id = object.id();
        if (const auto* note = object.get<TrackConversionNote>()) {
            const auto at = object.transform().position;
            switch (note->kind) {
            case ConversionNoteKind::off_object:
                add(TrackIssueKind::converted, "converted as an alignment: the TDB's sections (node %s) lie %s m off their track object's paths (UiD %s)",
                    {std::to_string(note->tdb_node), number(note->distance, 2), std::to_string(note->uid)}, at, {id});
                break;
            case ConversionNoteKind::unknown_shape:
                add(TrackIssueKind::converted, "converted as an alignment: track shape %s of the track object (UiD %s) is not in tsection.dat",
                    {std::to_string(note->shape), std::to_string(note->uid)}, at, {id});
                break;
            case ConversionNoteKind::missing_object:
                add(TrackIssueKind::converted, "converted as an alignment: the TDB (node %s) names a world object that is not there (UiD %s)",
                    {std::to_string(note->tdb_node), std::to_string(note->uid)}, at, {id});
                break;
            }
        }
        if (const auto* bundle = object.get<TrackBundle>(); bundle && (object.get<TrackAlignment>() || object.get<TrackFormula>())) {
            check_line(object, *bundle);
            return;
        }
        if (const auto* alignment = object.get<TrackAlignment>()) {
            const AlignmentShape shape(*alignment);
            for (const auto& issue : shape.plan.issues) {
                const auto& points = alignment->points;
                const glm::dvec2 p = issue.point < points.size() ? points[issue.point].position : glm::dvec2(0.0);
                const auto at = piece_point(object.transform(), {p.x, 0.0, p.y});
                const auto n = std::to_string(issue.point + 1);
                switch (issue.kind) {
                case AlignmentIssueKind::too_few_points: add(TrackIssueKind::shape, "an alignment of fewer than two points", {}, at, {id}); break;
                case AlignmentIssueKind::same_point: add(TrackIssueKind::shape, "alignment point %s is where the one before is", {n}, at, {id}); break;
                case AlignmentIssueKind::sharp_corner: add(TrackIssueKind::shape, "alignment point %s turns with no radius", {n}, at, {id}); break;
                case AlignmentIssueKind::turns_back: add(TrackIssueKind::shape, "alignment point %s turns back", {n}, at, {id}); break;
                case AlignmentIssueKind::transitions_too_long:
                    add(TrackIssueKind::shape, "the transition curves at alignment point %s turn more than it: shortened", {n}, at, {id});
                    break;
                case AlignmentIssueKind::curves_overlap:
                    add(TrackIssueKind::shape, "the curve at alignment point %s starts before the one before it ends", {n}, at, {id});
                    break;
                }
            }
            if (const auto axis = bundle_axis(object)) {
                const auto samples = sample_curve(axis->length, axis->pose, axis->breaks);
                check_curve(samples, alignment->use, id, Where{});
                line_of(id, samples);
            }
            return;
        }
        if (const auto* formula = object.get<TrackFormula>()) {
            const auto shape = formula_shape(*formula);
            if (!shape->ok()) {
                add(TrackIssueKind::shape, "the stretch's formulas have mistakes (the Track window shows them)", {}, object.transform().position, {id});
                return;
            }
            if (const auto axis = bundle_axis(object)) {
                const auto samples = sample_curve(axis->length, axis->pose, axis->breaks);
                check_curve(samples, formula->use, id, Where{});
                line_of(id, samples);
            }
            return;
        }
        if (const auto* piece = object.get<TrackPiece>()) {
            const auto definition = pieces_ ? pieces_(*piece) : nullptr;
            if (!definition) {
                add(TrackIssueKind::shape, "the piece's track shape %s is not in the library",
                    {piece->msts_shape ? std::to_string(*piece->msts_shape) : piece->piece.path}, object.transform().position, {id});
                return;
            }
            piece_paths(*definition, object.transform(), {}, {}, id, piece->use, Where{}, true);
        }
    }

    void line_of(const scene::ObjectId id, const CurveSamples& samples) {
        std::vector<glm::dvec3> points;
        const std::size_t every = std::max<std::size_t>(1, static_cast<std::size_t>(crossing_step / sample_step));
        for (std::size_t i = 0; i < samples.poses.size(); i += every) points.push_back(samples.poses[i].position);
        if (!samples.poses.empty() && points.back() != samples.poses.back().position) points.push_back(samples.poses.back().position);
        centre_line(id, std::move(points));
    }

    // A line of several tracks: its own issues, each run's and straight's
    // limits and jumps, its crossovers' pieces.
    void check_line(const scene::Object& object, const TrackBundle& bundle) {
        const auto id = object.id();
        const auto shape = bundle_shape(object, pieces_);
        if (!shape || !shape->ok()) {
            add(TrackIssueKind::shape, "the line has no tracks (its axis has mistakes, or its number of tracks is wrong)", {},
                object.transform().position, {id});
            return;
        }
        for (const auto& issue : shape->issues()) {
            const auto at = shape->sample(issue.track.value_or(0), issue.at).position;
            add(TrackIssueKind::shape, issue.message, issue.arguments, at, {id});
        }
        const auto axis = bundle_axis(object);
        // Its breaks once each (an element's end is the next one's start).
        std::vector<double> breaks = axis ? axis->breaks : std::vector<double>{};
        std::sort(breaks.begin(), breaks.end());
        breaks.erase(std::unique(breaks.begin(), breaks.end(), [](const double a, const double b) { return b - a < 1e-6; }), breaks.end());
        const auto use_of = [&](const std::uint32_t track) { return track < bundle.tracks.size() ? bundle.tracks[track].use : TrackUse::main; };
        const auto check_run = [&](const BundleRun& run, const Where& which, const TrackUse use) {
            if (run.samples.size() < 2) return;
            CurveSamples c;
            for (const auto& s : run.samples) {
                c.at.push_back(s.sigma);
                c.poses.push_back(s.pose());
            }
            // The axis's breaks inside the run: its jumps.
            if (run.track < shape->tracks() && &run >= shape->runs().data() && &run < shape->runs().data() + shape->runs().size())
                for (const double b : breaks) {
                    if (!(b > run.from + 1e-4 && b < run.to - 1e-4)) continue;
                    const auto before = shape->sample(run.track, b - 1e-5);
                    const auto after = shape->sample(run.track, b + 1e-5);
                    const auto near = std::lower_bound(run.samples.begin(), run.samples.end(), b,
                                                       [](const BundleSample& s, const double v) { return s.s < v; });
                    c.break_at.push_back(near == run.samples.end() ? run.samples.back().sigma : near->sigma);
                    c.breaks.emplace_back(before.pose(), after.pose());
                }
            check_curve(c, use, id, which);
            std::vector<glm::dvec3> points;
            for (std::size_t i = 0; i < run.samples.size(); i += 4) points.push_back(run.samples[i].position);
            if (points.back() != run.samples.back().position) points.push_back(run.samples.back().position);
            centre_line(id, std::move(points));
        };
        for (const auto& run : shape->runs()) check_run(run, Where{"track %s", {std::to_string(run.track + 1)}}, use_of(run.track));
        for (const auto& link : shape->links())
            check_run(link, Where{"crossover %s", {std::to_string(*link.from_crossover + 1)}}, use_of(link.track));
        for (const auto& x : shape->crossovers())
            for (const auto& p : x.pieces)
                piece_paths(*p.piece, object.transform(), p.position, p.rotation, id, use_of(x.left), Where{"crossover %s", {std::to_string(x.index + 1)}},
                            false);
    }

    // The objects on the track: a kilometre post generator's pickets with no
    // numbers (no model, or one whose plates are not known).
    void track_objects() {
        for (const auto* object : scene_.ordered()) {
            const auto* g = object->get<TrackChainage>();
            if (!g || !object->active_in_hierarchy() || g->picket_every <= 0.0 || !g->picket_plates.empty()) continue;
            if (g->picket_model.empty())
                add(TrackIssueKind::track_objects,
                    "%s: no pickets: no model for them (drag a speed post model with plates from the Assets window onto the pickets' model field)",
                    {object->name}, object->transform().position, {object->id()});
            else
                add(TrackIssueKind::track_objects,
                    "%s: its pickets carry no numbers: the plates of %s are not known (drag a speed post model with plates from the Assets "
                    "window onto the pickets' model field)",
                    {object->name, g->picket_model}, object->transform().position, {object->id()});
        }
    }

    // The contact lines on the rails as they are now.
    void contact_lines() {
        std::optional<TrackWays> ways; // made for the first of them
        for (const auto* object : scene_.ordered()) {
            if (!is_catenary_object(*object) || !object->active_in_hierarchy()) continue;
            if (!ways) ways.emplace(index_track_paths(scene_, pieces_));
            for (const auto& fault : catenary_faults(*object, pieces_, *ways)) {
                auto text = catenary_fault_text(fault);
                std::vector<scene::ObjectId> objects{object->id()};
                if (fault.track) objects.push_back(fault.track);
                add(TrackIssueKind::catenary, std::move(text.message), std::move(text.arguments), fault.position, std::move(objects),
                    Where{"Contact line \"%s\"", {object->name}});
            }
        }
    }

    // Two objects' centre lines crossing within a metre of height, not at
    // their ends (where joined tracks meet).
    void crossings(const std::vector<NetworkConnector>& connectors) {
        struct Segment {
            std::size_t line;
            glm::dvec3 a, b;
        };
        std::vector<Segment> segments;
        for (std::size_t l = 0; l < lines_.size(); ++l)
            for (std::size_t i = 0; i + 1 < lines_[l].second.size(); ++i) segments.push_back({l, lines_[l].second[i], lines_[l].second[i + 1]});
        constexpr double cell = 16.0;
        const auto key = [](const long long x, const long long z) { return (x << 32) ^ static_cast<long long>(static_cast<std::uint32_t>(z)); };
        std::unordered_map<long long, std::vector<std::size_t>> grid;
        for (std::size_t i = 0; i < segments.size(); ++i) {
            const auto& s = segments[i];
            const auto x0 = static_cast<long long>(std::floor(std::min(s.a.x, s.b.x) / cell)), x1 = static_cast<long long>(std::floor(std::max(s.a.x, s.b.x) / cell));
            const auto z0 = static_cast<long long>(std::floor(std::min(s.a.z, s.b.z) / cell)), z1 = static_cast<long long>(std::floor(std::max(s.a.z, s.b.z) / cell));
            for (auto x = x0; x <= x1; ++x)
                for (auto z = z0; z <= z1; ++z) grid[key(x, z)].push_back(i);
        }
        std::unordered_map<scene::ObjectId, std::vector<glm::dvec3>> ends;
        for (const auto& c : connectors) ends[c.object].push_back(c.connector.position);
        const auto near_an_end = [&](const scene::ObjectId object, const glm::dvec3& p) {
            const auto it = ends.find(object);
            if (it == ends.end()) return false;
            for (const auto& e : it->second)
                if (std::hypot(e.x - p.x, e.z - p.z) < crossing_room) return true;
            return false;
        };
        std::map<std::pair<scene::ObjectId, scene::ObjectId>, std::vector<glm::dvec3>> found;
        for (const auto& [k, list] : grid) {
            for (std::size_t i = 0; i < list.size(); ++i)
                for (std::size_t j = i + 1; j < list.size(); ++j) {
                    const auto& s = segments[list[i]];
                    const auto& t = segments[list[j]];
                    const auto oa = lines_[s.line].first, ob = lines_[t.line].first;
                    if (oa == ob) continue;
                    const glm::dvec2 p(s.a.x, s.a.z), r(s.b.x - s.a.x, s.b.z - s.a.z);
                    const glm::dvec2 q(t.a.x, t.a.z), u(t.b.x - t.a.x, t.b.z - t.a.z);
                    const double d = r.x * u.y - r.y * u.x;
                    if (std::abs(d) < 1e-12) continue;
                    const glm::dvec2 w = q - p;
                    const double ts = (w.x * u.y - w.y * u.x) / d, us = (w.x * r.y - w.y * r.x) / d;
                    if (ts < 0.0 || ts >= 1.0 || us < 0.0 || us >= 1.0) continue;
                    const glm::dvec3 x = s.a + ts * (s.b - s.a);
                    const glm::dvec3 y = t.a + us * (t.b - t.a);
                    // Its cell's own (a pair in several cells counted once).
                    const auto in_x = static_cast<long long>(std::floor(x.x / cell)), in_z = static_cast<long long>(std::floor(x.z / cell));
                    if (key(in_x, in_z) != k) continue;
                    if (std::abs(x.y - y.y) > crossing_height) continue;
                    if (near_an_end(oa, x) || near_an_end(ob, x)) continue;
                    auto& at = found[{std::min(oa, ob), std::max(oa, ob)}];
                    if (std::any_of(at.begin(), at.end(), [&](const glm::dvec3& o) { return glm::length(o - x) < 5.0; })) continue;
                    at.push_back(x);
                }
        }
        for (const auto& [pair, places] : found)
            for (const auto& at : places) add(TrackIssueKind::crossing, "two tracks cross with no diamond", {}, at, {pair.first, pair.second});
    }
};

} // namespace

const char* track_issue_kind_key(const TrackIssueKind kind) noexcept {
    switch (kind) {
    case TrackIssueKind::joint: return "joint";
    case TrackIssueKind::msts_joint: return "msts_joint";
    case TrackIssueKind::curvature_jump: return "curvature_jump";
    case TrackIssueKind::cant_jump: return "cant_jump";
    case TrackIssueKind::limits: return "limits";
    case TrackIssueKind::crossing: return "crossing";
    case TrackIssueKind::free_end: return "free_end";
    case TrackIssueKind::shape: return "shape";
    case TrackIssueKind::converted: return "converted";
    case TrackIssueKind::build: return "build";
    case TrackIssueKind::hole: return "hole";
    case TrackIssueKind::track_objects: return "track_objects";
    case TrackIssueKind::train_path: return "train_path";
    case TrackIssueKind::trains: return "trains";
    case TrackIssueKind::catenary: return "catenary";
    case TrackIssueKind::road: return "road";
    case TrackIssueKind::platform: return "platform";
    case TrackIssueKind::fence: return "fence";
    case TrackIssueKind::signal_values: return "signal_values";
    }
    return "joint";
}

const char* track_issue_kind_name(const TrackIssueKind kind) noexcept {
    switch (kind) {
    case TrackIssueKind::joint: return "Joints apart or bent";
    case TrackIssueKind::msts_joint: return "The MSTS sections' imprecision";
    case TrackIssueKind::curvature_jump: return "No transition curve";
    case TrackIssueKind::cant_jump: return "Jumps of cant";
    case TrackIssueKind::limits: return "Past the limits";
    case TrackIssueKind::crossing: return "Tracks crossing with no diamond";
    case TrackIssueKind::free_end: return "Free ends";
    case TrackIssueKind::shape: return "The objects' own";
    case TrackIssueKind::converted: return "The converter's notes";
    case TrackIssueKind::build: return "The build's notes";
    case TrackIssueKind::hole: return "Terrain holes no model covers";
    case TrackIssueKind::track_objects: return "The objects on the track's notes";
    case TrackIssueKind::train_path: return "Train paths";
    case TrackIssueKind::trains: return "Consists and cars";
    case TrackIssueKind::catenary: return "Contact lines";
    case TrackIssueKind::road: return "Roads";
    case TrackIssueKind::platform: return "Platforms";
    case TrackIssueKind::fence: return "Fences";
    case TrackIssueKind::signal_values: return "Signals' letters";
    }
    return "";
}

namespace {

std::string filled(const std::string& text, const std::vector<std::string>& arguments) {
    std::string out;
    std::size_t next = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 2, "%s") == 0) {
            out += next < arguments.size() ? arguments[next++] : std::string();
            ++i;
            continue;
        }
        out += text[i];
    }
    return out;
}

} // namespace

bool track_issue_warning(const TrackIssueKind kind) noexcept {
    return kind != TrackIssueKind::joint && kind != TrackIssueKind::crossing && kind != TrackIssueKind::shape && kind != TrackIssueKind::train_path;
}

std::string track_issue_message(const TrackIssue& issue) {
    const auto message = filled(issue.message, issue.arguments);
    return issue.where.empty() ? message : filled(issue.where, issue.where_arguments) + ": " + message;
}

TrackCheck check_track(const scene::Scene& scene, const PieceSource& pieces, const TrackLimits& limits) {
    return Checker(scene, pieces, limits).run();
}

} // namespace openrts::track
