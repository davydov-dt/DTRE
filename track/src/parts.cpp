// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/parts.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <tuple>
#include <utility>

#include <openrts/track/catenary.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/road.hpp>
#include <openrts/track/train_paths.hpp>

namespace openrts::track {

namespace {

constexpr double pi = std::numbers::pi;
constexpr double degrees = pi / 180.0;
// Two curvatures are one: an arc of several points.
constexpr double same_curvature = 1e-12;
// Turned past this by one intersection point: the next one takes over.
constexpr double most_turn = 120.0 * degrees;
// Two arcs' cants (mm) are one.
constexpr double same_cant = 0.01;

// (Whole: a float's rounding of its length would stretch the plan.)
[[nodiscard]] glm::dquat rotation_of(const scene::Transform& t) {
    return glm::normalize(glm::dquat{t.rotation.w, t.rotation.x, t.rotation.y, t.rotation.z});
}

[[nodiscard]] PlanPose end_of(const LaidLine::Piece& piece) { return advance(piece.start, piece.element, piece.element.length); }

// Where the line on from `a` crosses the one back from `b`.
[[nodiscard]] std::optional<glm::dvec2> corner_of(const PlanPose& a, const PlanPose& b) {
    const auto da = ahead(a.heading), db = ahead(b.heading);
    const double det = da.x * db.y - da.y * db.x;
    if (std::abs(det) < 1e-10) return std::nullopt;
    const auto d = b.position - a.position;
    return a.position + da * ((d.x * db.y - d.y * db.x) / det);
}

// A profile's points as a slice keeps them: at its start and end, at each
// change of grade (its vertical curve's part there).
[[nodiscard]] std::vector<ProfilePoint> sorted_profile(const std::span<const ProfilePoint> profile) {
    std::vector<ProfilePoint> points(profile.begin(), profile.end());
    std::stable_sort(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.chainage < b.chainage; });
    points.erase(std::unique(points.begin(), points.end(), [](const auto& a, const auto& b) { return std::abs(a.chainage - b.chainage) < 1e-6; }),
                 points.end());
    return points;
}

struct VerticalCurve {
    double at = 0.0, half = 0.0, change = 0.0; // its middle, half its length, the grades' difference
};
// The vertical curve at an inner point (alignment.cpp's rule: no longer
// than its neighbours leave room for).
[[nodiscard]] VerticalCurve vertical_curve(const std::vector<ProfilePoint>& points, const std::size_t j) {
    const auto& a = points[j - 1];
    const auto& p = points[j];
    const auto& b = points[j + 1];
    const double before = p.chainage - a.chainage, after = b.chainage - p.chainage;
    VerticalCurve curve{p.chainage, 0.0, (b.height - p.height) / after - (p.height - a.height) / before};
    if (p.radius > 0.0) curve.half = 0.5 * (std::min)({p.radius * std::abs(curve.change), 2.0 * before, 2.0 * after});
    return curve;
}

// The points a straight grade runs through left out, two vertical curves
// of one radius that touch (a cut of one) made one again.
void tidy(std::vector<ProfilePoint>& points) {
    bool again = true;
    while (again) {
        again = false;
        for (std::size_t j = 1; j + 1 < points.size(); ++j) {
            const auto curve = vertical_curve(points, j);
            if (std::abs(curve.change) < 1e-10) {
                points.erase(points.begin() + static_cast<std::ptrdiff_t>(j));
                again = true;
                break;
            }
            if (j + 2 >= points.size()) continue;
            const auto next = vertical_curve(points, j + 1);
            if (curve.half <= 0.0 || next.half <= 0.0 || curve.change * next.change <= 0.0) continue;
            const double r1 = 2.0 * curve.half / std::abs(curve.change), r2 = 2.0 * next.half / std::abs(next.change);
            if (std::abs(next.at - next.half - curve.at - curve.half) > 1e-6 || std::abs(r1 - r2) > 1e-4 * r1) continue;
            const double from = curve.at - curve.half, to = next.at + next.half;
            const double grade = (points[j].height - points[j - 1].height) / (points[j].chainage - points[j - 1].chainage);
            const double at = 0.5 * (from + to);
            points[j] = {at, points[j].height + grade * (at - points[j].chainage), r1};
            points.erase(points.begin() + static_cast<std::ptrdiff_t>(j) + 1);
            again = true;
            break;
        }
    }
}

[[nodiscard]] bool meets(const LaidLine& a, const LaidLine& b) {
    if (a.pieces.empty() || b.pieces.empty()) return false;
    const auto& last = a.pieces.back();
    const auto& first = b.pieces.front();
    const auto end = end_of(last);
    return glm::length(end.position - first.start.position) <= 1e-3 && std::abs(wrap_angle(end.heading - first.start.heading)) <= 0.01 * degrees
           && std::abs(a.heights.back().height - b.heights.front().height) <= 1e-3;
}

[[nodiscard]] bool is_curve(const LaidLine::Piece& piece) { return piece.element.kind != ElementKind::straight; }

[[nodiscard]] const TrackAlignment* plain_alignment(const scene::Object* object) {
    if (!object || object->parent() || object->get<TrackBundle>()) return nullptr;
    return object->get<TrackAlignment>();
}

} // namespace

std::vector<CurvePart> alignment_parts(const AlignmentPlan& plan) {
    std::vector<CurvePart> parts;
    for (std::size_t i = 0; i < plan.elements.size(); ++i) {
        const auto& e = plan.elements[i];
        CurvePart part;
        part.from = e.chainage;
        part.to = e.chainage + e.element.length;
        part.first = part.last = i;
        part.first_point = part.last_point = e.point;
        part.turn = e.element.turn(e.element.length) / degrees;
        part.cant = (std::max)(e.cant_start, e.cant_end);
        const double k0 = e.element.curvature(0.0), k1 = e.element.curvature(e.element.length);
        if (e.element.kind == ElementKind::straight) {
            // (Two legs on one line, or two with a corner of no radius: one after another.)
            if (!parts.empty() && parts.back().kind == CurvePartKind::straight
                && std::abs(wrap_angle(e.start.heading - plan.elements[parts.back().last].start.heading)) < 1e-9) {
                parts.back().to = part.to;
                parts.back().last = i;
                parts.back().last_point = part.last_point;
                continue;
            }
        } else if (e.element.kind == ElementKind::arc) {
            part.kind = CurvePartKind::arc;
            part.radius = std::abs(k0) > 0.0 ? 1.0 / std::abs(k0) : 0.0;
            part.side = k0 < 0.0 ? -1 : 1;
            if (!parts.empty() && parts.back().kind == CurvePartKind::arc) {
                const auto& before = plan.elements[parts.back().last];
                if (std::abs(before.element.curvature(0.0) - k0) < same_curvature && std::abs(before.cant_end - e.cant_start) < 1e-6) {
                    parts.back().to = part.to;
                    parts.back().turn += part.turn;
                    parts.back().last = i;
                    parts.back().last_point = part.last_point;
                    continue;
                }
            }
        } else {
            part.kind = CurvePartKind::transition;
            part.into = std::abs(k1) > std::abs(k0);
            const double k = part.into ? k1 : k0;
            part.radius = std::abs(k) > 0.0 ? 1.0 / std::abs(k) : 0.0;
            part.side = k < 0.0 ? -1 : 1;
        }
        parts.push_back(part);
    }
    // What a rounding left between two of them (a lone transition's arc of
    // a micrometre) is theirs.
    for (std::size_t i = 0; i < parts.size() && parts.size() > 1;) {
        if (parts[i].length() >= 1e-4) {
            ++i;
            continue;
        }
        if (i > 0) {
            parts[i - 1].to = parts[i].to;
            parts[i - 1].last = parts[i].last;
        } else {
            parts[1].from = parts[0].from;
            parts[1].first = parts[0].first;
        }
        parts.erase(parts.begin() + static_cast<std::ptrdiff_t>(i));
    }
    return parts;
}

std::vector<ProfilePoint> cut_profile(const std::span<const ProfilePoint> profile, const double from, const double to) {
    const Profile whole(profile);
    const auto points = sorted_profile(profile);
    std::vector<ProfilePoint> out{{0.0, whole.height(from), 0.0}};
    for (std::size_t j = 1; j + 1 < points.size(); ++j) {
        const auto curve = vertical_curve(points, j);
        if (std::abs(curve.change) < 1e-12) continue;
        if (!(curve.half > 0.0)) {
            if (curve.at > from + 1e-6 && curve.at < to - 1e-6) out.push_back({curve.at - from, points[j].height, 0.0});
            continue;
        }
        const double low = (std::max)(from, curve.at - curve.half), high = (std::min)(to, curve.at + curve.half);
        if (!(high - low > 1e-6)) continue;
        const double middle = 0.5 * (low + high);
        out.push_back({middle - from, whole.height(low) + whole.grade(low) * (middle - low), 2.0 * curve.half / std::abs(curve.change)});
    }
    out.push_back({to - from, whole.height(to), 0.0});
    // Vertical curves run into each other (drawn too close): the heights
    // themselves, a point every few metres.
    const Profile made(out);
    const int steps = (std::max)(1, static_cast<int>(std::ceil((to - from) / 5.0)));
    bool same = true;
    for (int i = 0; i <= steps && same; ++i) same = std::abs(made.height((to - from) * i / steps) - whole.height(from + (to - from) * i / steps)) < 1e-4;
    if (same) return out;
    out.clear();
    for (int i = 0; i <= steps; ++i) out.push_back({(to - from) * i / steps, whole.height(from + (to - from) * i / steps), 0.0});
    return out;
}

std::optional<LaidLine> laid_line(const TrackAlignment& alignment, const scene::Transform& transform) {
    const AlignmentShape shape(alignment);
    if (!shape.plan.issues.empty() || shape.plan.elements.empty()) return std::nullopt;
    const auto rotation = rotation_of(transform);
    // Turned about the vertical only: a plan stays one.
    if (glm::length(rotation * glm::dvec3{0.0, 1.0, 0.0} - glm::dvec3{0.0, 1.0, 0.0}) > 1e-6) return std::nullopt;
    LaidLine line;
    for (const auto& e : shape.plan.elements) {
        const auto at = transform.position + rotation * glm::dvec3{e.start.position.x, 0.0, e.start.position.y};
        const auto way = rotation * glm::dvec3{std::sin(e.start.heading), 0.0, std::cos(e.start.heading)};
        line.pieces.push_back({e.element, {{at.x, at.z}, std::atan2(way.x, way.z)}, e.chainage, e.cant_start, e.cant_end});
    }
    line.length = shape.plan.length;
    line.heights = cut_profile(alignment.profile, 0.0, line.length);
    for (auto& point : line.heights) point.height += transform.position.y;
    return line;
}

LaidLine turned_round(const LaidLine& line) {
    LaidLine out;
    out.length = line.length;
    for (auto it = line.pieces.rbegin(); it != line.pieces.rend(); ++it) {
        LaidLine::Piece piece;
        piece.element = it->element;
        piece.element.curvature_start = -it->element.curvature_end;
        piece.element.curvature_end = -it->element.curvature_start;
        const auto end = end_of(*it);
        piece.start = {end.position, wrap_angle(end.heading + pi)};
        piece.s = line.length - it->s - it->element.length;
        piece.cant_start = it->cant_end;
        piece.cant_end = it->cant_start;
        out.pieces.push_back(piece);
    }
    for (auto it = line.heights.rbegin(); it != line.heights.rend(); ++it) out.heights.push_back({line.length - it->chainage, it->height, it->radius});
    return out;
}

LaidLine cut_line(const LaidLine& line, const double from, const double to) {
    LaidLine out;
    out.length = to - from;
    for (const auto& piece : line.pieces) {
        const double end = piece.s + piece.element.length;
        const double low = (std::max)(from, piece.s), high = (std::min)(to, end);
        if (!(high - low > 1e-6)) continue;
        // (Whole but for a rounding: as it is.)
        if (low - piece.s < 1e-6 && end - high < 1e-6) {
            out.pieces.push_back(piece);
            out.pieces.back().s = piece.s - from;
            continue;
        }
        const double a = low - piece.s, b = high - piece.s;
        const auto cant = [&](const double s) { return piece.cant_start + (piece.cant_end - piece.cant_start) * s / piece.element.length; };
        LaidLine::Piece part;
        part.element = piece.element;
        part.element.length = high - low;
        part.element.curvature_start = piece.element.curvature(a);
        part.element.curvature_end = piece.element.curvature(b);
        part.start = advance(piece.start, piece.element, a);
        part.s = low - from;
        part.cant_start = cant(a);
        part.cant_end = cant(b);
        out.pieces.push_back(part);
    }
    out.heights = cut_profile(line.heights, from, to);
    return out;
}

void go_on(LaidLine& line, const LaidLine& next) {
    for (auto piece : next.pieces) {
        piece.s += line.length;
        line.pieces.push_back(piece);
    }
    // The joint's two heights are one point.
    for (std::size_t i = line.heights.empty() ? 0 : 1; i < next.heights.size(); ++i) {
        auto point = next.heights[i];
        point.chainage += line.length;
        line.heights.push_back(point);
    }
    line.length += next.length;
    tidy(line.heights);
}

std::optional<AlignmentData> as_alignment(const LaidLine& line, const std::size_t first, const std::size_t last) {
    if (first > last || last >= line.pieces.size()) return std::nullopt;
    AlignmentData out;
    const auto start = line.pieces[first].start;
    const double from = line.pieces[first].s, to = line.pieces[last].s + line.pieces[last].element.length;
    out.profile = cut_profile(line.heights, from, to);
    const double zero = out.profile.front().height;
    for (auto& point : out.profile) point.height -= zero;
    out.origin = {start.position.x, zero, start.position.y};
    const auto local = [&](const glm::dvec2& p) { return p - start.position; };
    out.points.push_back({});
    out.point_of.assign(last - first + 1, 0);
    // Each curve an intersection point: a transition into the arc, the
    // arc's pieces, a transition out of it.
    for (std::size_t i = first; i <= last;) {
        const auto& piece = line.pieces[i];
        if (!is_curve(piece)) {
            out.point_of[i - first] = out.points.size();
            ++i;
            continue;
        }
        std::size_t j = i;
        AlignmentPoint point;
        double turn = 0.0;
        const auto take = [&](const LaidLine::Piece& p) {
            turn += std::abs(p.element.turn(p.element.length));
            ++j;
        };
        const auto rises = [](const LaidLine::Piece& p) {
            return p.element.kind == ElementKind::clothoid && std::abs(p.element.curvature_start) < same_curvature;
        };
        const auto falls = [](const LaidLine::Piece& p) {
            return p.element.kind == ElementKind::clothoid && std::abs(p.element.curvature_end) < same_curvature;
        };
        double k = 0.0;
        if (rises(piece)) {
            point.transition_in = piece.element.length;
            k = piece.element.curvature_end;
            take(piece);
        } else if (piece.element.kind == ElementKind::arc) {
            k = piece.element.curvature_start;
        } else if (falls(piece)) {
            k = piece.element.curvature_start;
        } else {
            return std::nullopt; // a transition between two arcs
        }
        // (An arc of another cant is a curve of its own.)
        while (j <= last && line.pieces[j].element.kind == ElementKind::arc && std::abs(line.pieces[j].element.curvature_start - k) < same_curvature
               && (j == i || std::abs(line.pieces[j].cant_start - line.pieces[j - 1].cant_end) < same_cant)
               && (j == i || turn + std::abs(line.pieces[j].element.turn(line.pieces[j].element.length)) < most_turn))
            take(line.pieces[j]);
        if (j <= last && falls(line.pieces[j]) && std::abs(line.pieces[j].element.curvature_start - k) < same_curvature) {
            point.transition_out = line.pieces[j].element.length;
            take(line.pieces[j]);
        }
        if (!(std::abs(k) > 0.0) || j == i) return std::nullopt;
        point.radius = 1.0 / std::abs(k);
        const auto corner = corner_of(piece.start, end_of(line.pieces[j - 1]));
        if (!corner || turn > 175.0 * degrees) return std::nullopt;
        point.position = local(*corner);
        double cant = 0.0;
        for (std::size_t m = i; m < j; ++m) cant = (std::max)({cant, line.pieces[m].cant_start, line.pieces[m].cant_end});
        point.cant = static_cast<float>(cant);
        for (std::size_t m = i; m < j; ++m) out.point_of[m - first] = out.points.size();
        out.points.push_back(point);
        i = j;
    }
    const auto end = end_of(line.pieces[last]);
    out.points.push_back({local(end.position)});
    // It is that line.
    const auto plan = plan_alignment(out.points);
    if (!plan.issues.empty() || std::abs(plan.length - (to - from)) > 1e-4) return std::nullopt;
    for (std::size_t i = first; i <= last; ++i) {
        const auto& piece = line.pieces[i];
        for (const double part : {0.0, 0.5}) {
            const double s = piece.s + piece.element.length * part;
            if (glm::length(plan.at(s - from).position - local(advance(piece.start, piece.element, piece.element.length * part).position)) > 1e-4)
                return std::nullopt;
            // (Inside a piece: at its ends the cant may jump.)
            const double in = piece.element.length * (part + 0.25);
            if (std::abs(plan.cant(piece.s + in - from) - piece.cant_start - (piece.cant_end - piece.cant_start) * (part + 0.25)) > 0.05) return std::nullopt;
        }
    }
    if (glm::length(plan.end().position - out.points.back().position) > 1e-4) return std::nullopt;
    return out;
}

// ---- Taken apart, put together ----

namespace {

// An object's neighbour at its end on the line's way (`last`: past its
// last metre) and the end of it that is joined there.
struct Neighbour {
    scene::ObjectId object = 0;
    std::uint32_t connector = 0;
};
[[nodiscard]] std::optional<Neighbour> neighbour_of(const TrackAlignment& alignment, const std::uint32_t connector) {
    const auto& joint = connector == 0 ? alignment.start : alignment.end;
    if (!joint.joined() || joint.connector > 1) return std::nullopt;
    return Neighbour{joint.object.id, joint.connector};
}

[[nodiscard]] std::optional<LaidLine> line_of(const scene::Object& object, const bool against) {
    const auto* alignment = plain_alignment(&object);
    auto line = alignment ? laid_line(*alignment, object.transform()) : std::nullopt;
    if (line && against) return turned_round(*line);
    return line;
}

void add_object(ObjectLine& out, const scene::ObjectId id, const bool against, const LaidLine& line) {
    LineObject object;
    object.object = id;
    object.against = against;
    object.from = out.line.length;
    object.to = out.line.length + line.length;
    object.first = out.line.pieces.size();
    object.last = object.first + line.pieces.size() - 1;
    go_on(out.line, line);
    out.objects.push_back(object);
}

} // namespace

std::optional<ObjectLine> curve_objects(const scene::Scene& scene, const scene::ObjectId object) {
    const auto* self = scene.find(object);
    if (!plain_alignment(self)) return std::nullopt;
    const auto own = line_of(*self, false);
    if (!own) return std::nullopt;
    // Followed while the curve goes on over the joint: an end of the line
    // that is a curve's, into the next object, whose far side may go on so.
    struct Found {
        scene::ObjectId object;
        bool against;
        LaidLine line;
    };
    std::vector<scene::ObjectId> seen{object};
    const auto follow = [&](const bool ahead_way) {
        std::vector<Found> found;
        const scene::Object* at = self;
        bool against = !ahead_way;      // of the way followed
        LaidLine line = against ? turned_round(*own) : *own;
        while (is_curve(line.pieces.back())) {
            const auto next = neighbour_of(*plain_alignment(at), against ? 0u : 1u);
            if (!next || std::find(seen.begin(), seen.end(), next->object) != seen.end()) break;
            const auto* other = scene.find(next->object);
            if (!plain_alignment(other)) break;
            const bool turned = next->connector == 1;
            auto its = line_of(*other, turned);
            if (!its || !meets(line, *its)) break;
            seen.push_back(next->object);
            at = other;
            against = turned;
            line = *its;
            found.push_back({next->object, turned, std::move(*its)});
        }
        return found;
    };
    const auto ahead_ones = follow(true);
    const auto behind = follow(false);
    ObjectLine out;
    for (auto it = behind.rbegin(); it != behind.rend(); ++it) add_object(out, it->object, !it->against, turned_round(it->line));
    add_object(out, object, false, *own);
    for (const auto& next : ahead_ones) add_object(out, next.object, next.against, next.line);
    return out;
}

std::optional<ObjectLine> objects_line(const scene::Scene& scene, const std::span<const scene::ObjectId> objects) {
    if (objects.empty()) return std::nullopt;
    const auto among = [&](const scene::ObjectId id) { return std::find(objects.begin(), objects.end(), id) != objects.end(); };
    for (const auto id : objects)
        if (!plain_alignment(scene.find(id))) return std::nullopt;
    // Its first: the one with an end no other of them is joined to.
    scene::ObjectId at = 0;
    bool against = false;
    for (const auto id : objects) {
        const auto* alignment = plain_alignment(scene.find(id));
        const auto before = neighbour_of(*alignment, 0), after = neighbour_of(*alignment, 1);
        const bool free_before = !before || !among(before->object), free_after = !after || !among(after->object);
        if (!free_before && !free_after) continue;
        at = id;
        against = !free_before;
        break;
    }
    if (!at) return std::nullopt; // a ring
    ObjectLine out;
    std::vector<scene::ObjectId> seen;
    while (true) {
        const auto* object = scene.find(at);
        const auto line = object ? line_of(*object, against) : std::nullopt;
        if (!line || (!out.objects.empty() && !meets(out.line, *line))) return std::nullopt;
        add_object(out, at, against, *line);
        seen.push_back(at);
        const auto next = neighbour_of(*plain_alignment(object), against ? 0u : 1u);
        if (!next || !among(next->object) || std::find(seen.begin(), seen.end(), next->object) != seen.end()) break;
        at = next->object;
        against = next->connector == 1;
    }
    if (seen.size() != objects.size()) return std::nullopt;
    return out;
}

// ---- Edited ----

namespace {

// The parts one curve is of: its transition in, its arc, its transition out.
[[nodiscard]] std::pair<std::size_t, std::size_t> curve_of(const std::vector<CurvePart>& parts, const std::size_t part) {
    const auto follows = [&](const std::size_t next) {
        const auto& a = parts[next - 1];
        const auto& b = parts[next];
        return a.kind != CurvePartKind::straight && b.kind != CurvePartKind::straight && a.side == b.side && std::abs(a.radius - b.radius) < 1e-6 * a.radius
               && !b.into && !(a.kind == CurvePartKind::transition && !a.into);
    };
    std::size_t first = part, last = part;
    while (first > 0 && follows(first)) --first;
    while (last + 1 < parts.size() && follows(last + 1)) ++last;
    return {first, last};
}

// The curve (parts `first` to `last`) laid from its start with a part's
// numbers changed, the parts before it as they are; none after it.
void relay(LaidLine& line, const std::vector<CurvePart>& parts, const std::size_t first, const std::size_t last, const std::size_t part, const PartEdit& edit) {
    const auto was = line;
    line.pieces.resize(parts[first].first);
    double s = parts[first].from;
    PlanPose at = was.pieces[parts[first].first].start;
    const double radius = edit.radius.value_or(parts[part].radius);
    for (std::size_t i = first; i <= last; ++i) {
        // (An arc of several elements is one: as_alignment gives it its points.)
        auto piece = was.pieces[parts[i].first];
        const double side = parts[i].turn < 0.0 ? -1.0 : 1.0;
        const double k = side / radius;
        if (parts[i].kind == CurvePartKind::arc) {
            const double turn = i == part && edit.length ? *edit.length / radius : std::abs(parts[i].turn) * degrees;
            const int count = (std::max)(1, static_cast<int>(std::ceil(turn / most_turn)));
            for (int c = 0; c < count; ++c) {
                piece.element = Element::arc(radius, side * turn / count);
                piece.start = at;
                piece.s = s;
                line.pieces.push_back(piece);
                at = advance(at, piece.element, piece.element.length);
                s += piece.element.length;
            }
            continue;
        }
        const double length = i == part && edit.length ? *edit.length : parts[i].length();
        piece.element = parts[i].into ? Element::clothoid(length, 0.0, k) : Element::clothoid(length, k, 0.0);
        piece.start = at;
        piece.s = s;
        line.pieces.push_back(piece);
        at = advance(at, piece.element, length);
        s += length;
    }
    line.length = s;
}

} // namespace

EditedAlignment edit_part(const std::span<const AlignmentPoint> points, const std::span<const ProfilePoint> profile, const std::size_t part,
                          const PartEdit& edit, const FreeEnds free) {
    EditedAlignment out;
    out.points.assign(points.begin(), points.end());
    const auto fail = [&](const PartEditProblem problem) {
        out.problem = problem;
        return out;
    };
    const auto before = plan_alignment(points);
    const auto parts = alignment_parts(before);
    if (part >= parts.size() || !before.issues.empty()) return fail(PartEditProblem::not_there);
    const auto& of = parts[part];
    const bool last_part = part + 1 == parts.size();
    bool shares = false; // laid from one side: its places by their shares
    if (edit.length && !(*edit.length >= 0.1)) return fail(PartEditProblem::too_short);
    if (of.kind == CurvePartKind::straight) {
        if (edit.length) {
            if (part > 0 && !last_part) return fail(PartEditProblem::inner_straight);
            const bool at_end = last_part && (free.end || part > 0);
            if (!(at_end ? free.end : free.start)) return fail(PartEditProblem::held);
            const double more = *edit.length - of.length();
            // (A lone straight grows at its end.)
            if (at_end) out.points.back().position += ahead(before.elements[of.last].start.heading) * more;
            else out.points.front().position -= ahead(before.elements[of.first].start.heading) * more;
        }
    } else {
        const auto [first, last] = curve_of(parts, part);
        std::size_t low = parts[first].first_point, high = parts[first].last_point;
        for (std::size_t i = first; i <= last; ++i) {
            low = (std::min)(low, parts[i].first_point);
            high = (std::max)(high, parts[i].last_point);
        }
        if (high >= out.points.size()) return fail(PartEditProblem::not_there);
        if (edit.cant)
            for (std::size_t p = low; p <= high; ++p) out.points[p].cant = static_cast<float>((std::max)(0.0, *edit.cant));
        if (edit.radius || edit.length) {
            const bool ahead_way = last + 1 < parts.size() && parts[last + 1].kind == CurvePartKind::straight;
            const bool back_way = first > 0 && parts[first - 1].kind == CurvePartKind::straight;
            const double radius = (std::max)(1.0, edit.radius.value_or(of.radius));
            if (ahead_way && back_way) {
                if (edit.radius) {
                    if (low != high) return fail(PartEditProblem::wide_arc);
                    out.points[low].radius = radius;
                }
                if (edit.length) {
                    if (of.kind != CurvePartKind::transition) return fail(PartEditProblem::not_there);
                    if (of.into) out.points[of.first_point].transition_in = *edit.length;
                    else out.points[of.last_point].transition_out = *edit.length;
                }
            } else {
                const bool from_start = !ahead_way && last + 1 == parts.size() && free.end;
                const bool from_end = !from_start && !back_way && first == 0 && free.start;
                if (!from_start && !from_end) return fail(PartEditProblem::no_straight);
                // (A curve as it lies now, its cant already the new one.)
                TrackAlignment held;
                held.points = out.points;
                held.profile = {{0.0, 0.0, 0.0}, {before.length, 0.0, 0.0}};
                scene::Scene scratch;
                auto line = laid_line(held, scratch.create("").transform());
                if (!line) return fail(PartEditProblem::not_there);
                auto numbers = edit;
                numbers.radius = radius;
                if (from_start) {
                    relay(*line, parts, first, last, part, numbers);
                } else {
                    *line = turned_round(*line);
                    const auto count = parts.size(), pieces = line->pieces.size();
                    std::vector<CurvePart> back(parts.rbegin(), parts.rend());
                    for (auto& p : back) {
                        std::tie(p.from, p.to) = std::pair{before.length - p.to, before.length - p.from};
                        std::tie(p.first, p.last) = std::pair{pieces - 1 - p.last, pieces - 1 - p.first};
                        p.turn = -p.turn;
                        p.into = p.kind == CurvePartKind::transition && !p.into;
                    }
                    relay(*line, back, count - 1 - last, count - 1 - first, count - 1 - part, numbers);
                    *line = turned_round(*line);
                }
                line->heights = {{0.0, 0.0, 0.0}, {line->length, 0.0, 0.0}};
                const auto made = as_alignment(*line, 0, line->pieces.size() - 1);
                if (!made) return fail(PartEditProblem::no_room);
                out.points = made->points;
                for (auto& p : out.points) p.position += glm::dvec2{made->origin.x, made->origin.z};
                shares = true;
            }
        }
    }
    const auto after = plan_alignment(out.points);
    for (const auto& issue : after.issues)
        return fail(issue.kind == AlignmentIssueKind::transitions_too_long ? PartEditProblem::transitions : PartEditProblem::no_room);
    const auto now = alignment_parts(after);
    if (now.size() != parts.size()) return fail(PartEditProblem::too_short);
    for (std::size_t i = 0; i < now.size(); ++i)
        if (now[i].kind != parts[i].kind) return fail(PartEditProblem::too_short);
    out.moved = [parts, now, before, after, shares](const double s) {
        std::size_t i = 0;
        while (i + 1 < parts.size() && s > parts[i].to) ++i;
        const auto& was = parts[i];
        const auto& is = now[i];
        if (was.kind == CurvePartKind::straight && !shares) {
            const auto start = after.elements[is.first].start;
            const double along = glm::dot(before.at(s).position - start.position, ahead(start.heading));
            return is.from + std::clamp(along, 0.0, is.length());
        }
        return is.from + (was.length() > 0.0 ? std::clamp((s - was.from) / was.length(), 0.0, 1.0) : 0.0) * is.length();
    };
    // The heights go with their places.
    out.profile.assign(profile.begin(), profile.end());
    for (auto& point : out.profile) {
        if (point.chainage > 0.0 && point.chainage < parts.back().to) point.chainage = out.moved(point.chainage);
        else if (point.chainage <= 0.0) point.chainage += out.moved(0.0);
        else point.chainage += out.moved(parts.back().to) - parts.back().to;
    }
    out.profile = sorted_profile(out.profile);
    return out;
}

// ---- What stands on the track ----

void carry_on_track(scene::Scene& scene, const CarryTrackSpot& moved, const std::function<void(scene::Object&)>& before) {
    for (auto* object : scene.ordered()) {
        bool told = false;
        const auto tell = [&] {
            if (!told && before) before(*object);
            told = true;
        };
        // A place in `track`, `path`, `distance`; answers whether the path runs the other way there.
        const auto place = [&](auto& at) -> std::optional<bool> {
            const auto now = moved({at.track.id, at.path, at.distance});
            if (!now) return std::nullopt;
            tell();
            at.track.id = now->spot.track;
            at.path = now->spot.path;
            at.distance = now->spot.distance;
            return now->turned;
        };
        if (auto* a = object->get<TrackAttachment>())
            if (const auto turned = place(*a); turned && *turned) {
                a->reversed = !a->reversed;
                if (auto* signal = object->get<TrackSignal>())
                    for (auto& head : signal->heads) head.offset = -head.offset;
            }
        if (auto* post = object->get<TrackSpeedPost>())
            for (auto& item : post->items) (void)place(item);
        if (auto* crossing = object->get<TrackLevelCrossing>())
            for (auto& item : crossing->items) (void)place(item);
        if (auto* path = object->get<TrackTrainPath>())
            for (auto& point : path->points) (void)place(point);
        if (auto* line = object->get<TrackCatenary>())
            for (auto& support : line->supports) (void)place(support);
        if (auto* road = object->get<TrackRoad>())
            for (auto& crossing : road->crossings)
                if (const auto turned = place(crossing); turned && *turned) {
                    crossing.heading = wrap_angle(crossing.heading * degrees + pi) / degrees;
                    crossing.grade = -crossing.grade;
                    crossing.tilt = -crossing.tilt;
                    crossing.curvature = -crossing.curvature;
                }
    }
}

} // namespace openrts::track
