// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "track_aids.hpp"

#include "terrain_tools.hpp"
#include "track_object_common.hpp"
#include "track_parts.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/model.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <utility>

namespace openrts::editor {

namespace json5 = core::json5;
using objects_common::bool_of;
using objects_common::label_at;
using objects_common::number_of;
using objects_common::place_value;
using objects_common::route_metres;
using objects_common::string_of;
using ui::tr;
using ui::trf;

namespace {

constexpr double pi = std::numbers::pi;
constexpr double degrees = pi / 180.0;
// As the Track tool joins what it lays: ends this near, facing each other.
constexpr double join_gap = 0.01;
constexpr double join_kink = 0.5 * degrees;
// A point this near the track's axis in plan is on the track.
constexpr double on_axis = 0.05;
// A track beside: the samples of its offset this far apart at most, and
// where the track's curvature jumps.
constexpr double beside_step = 0.5;
// Its curves are kept curves when that stays this near the exact offset
// (a transition's millimetres; a kink of the laid track's joints is more).
constexpr double beside_join = 0.03;          // m: off the offset at most where the laid track has a kink
constexpr double beside_least_radius = 80.0;  // m: a break's turn sharper than this is refused
constexpr double beside_kept_within = 0.008;
// A straight is followed this far past the corner for its end.
constexpr double straight_past = 2000.0;
// A track beside a straight is looked for this far from it.
constexpr double beside_most = 15.0;
// A line in the picture has this many points at most.
constexpr std::size_t line_most = 1500;
// A form's row: the label, then its field.
bool double_row(const char* label, const char* id, double& value, const double step, const double fast, const char* format) {
    ui::look::form_row(label);
    return ImGui::InputDouble(id, &value, step, fast, format);
}
// The marks shown round the cursor: this near, this many.
constexpr double marks_within = 250.0;
constexpr std::size_t marks_most = 600;

constexpr ImU32 colour_new = IM_COL32(255, 230, 120, 240);
constexpr ImU32 colour_good = IM_COL32(90, 230, 110, 240);
constexpr ImU32 colour_bad = IM_COL32(255, 80, 70, 240);
constexpr ImU32 colour_mark = IM_COL32(120, 200, 255, 230);
constexpr ImU32 colour_ruler = IM_COL32(255, 255, 255, 240);

[[nodiscard]] glm::dvec2 plan_of(const glm::dvec3& p) { return {p.x, p.z}; }
[[nodiscard]] double plan_distance(const glm::dvec3& a, const glm::dvec3& b) { return std::hypot(a.x - b.x, a.z - b.z); }
[[nodiscard]] glm::dvec3 right3(const double heading) { return {std::cos(heading), 0.0, -std::sin(heading)}; }

// Where the line from `a` along heading `ha` crosses that from `b` along
// `hb`, in plan (none: they are parallel).
[[nodiscard]] std::optional<glm::dvec2> crossing(const glm::dvec2& a, const double ha, const glm::dvec2& b, const double hb) {
    const auto da = track::ahead(ha), db = track::ahead(hb);
    const double det = da.x * db.y - da.y * db.x;
    if (std::abs(det) < 1e-6) return std::nullopt;
    const auto d = b - a;
    return a + da * ((d.x * db.y - d.y * db.x) / det);
}

[[nodiscard]] track::TrackUse use_of(const scene::Object* object) {
    if (!object) return track::TrackUse::main;
    if (const auto* alignment = object->get<track::TrackAlignment>()) return alignment->use;
    if (const auto* piece = object->get<track::TrackPiece>()) return piece->use;
    return track::TrackUse::main;
}

// Something stands on the track object: an object attached to it, a speed
// post's or a level crossing's item.
[[nodiscard]] bool stands_on(const scene::Scene& scene, const scene::ObjectId track) {
    for (const auto* object : scene.ordered()) {
        if (const auto* a = object->get<track::TrackAttachment>(); a && a->track.id == track) return true;
        if (const auto* post = object->get<track::TrackSpeedPost>())
            for (const auto& item : post->items)
                if (item.track.id == track) return true;
        if (const auto* crossing_of = object->get<track::TrackLevelCrossing>())
            for (const auto& item : crossing_of->items)
                if (item.track.id == track) return true;
    }
    return false;
}

// Something of the track object's stands past `length` of it: an attachment,
// a platform's or siding's far end, a signal head's, a speed post's or a
// level crossing's item.
[[nodiscard]] bool stands_past(const scene::Scene& scene, const scene::ObjectId track, const double length) {
    const double most = length + 1e-3;
    for (const auto* object : scene.ordered()) {
        if (const auto* a = object->get<track::TrackAttachment>(); a && a->track.id == track) {
            double far = a->distance;
            const auto ahead = [&](const double metres) { far = (std::max)(far, a->reversed ? a->distance - metres : a->distance + metres); };
            if (const auto* platform = object->get<track::TrackPlatform>()) ahead(platform->length);
            if (const auto* siding = object->get<track::TrackSiding>()) ahead(siding->length);
            if (const auto* signal = object->get<track::TrackSignal>())
                for (const auto& head : signal->heads) far = (std::max)(far, a->distance + head.offset);
            if (far > most) return true;
        }
        if (const auto* post = object->get<track::TrackSpeedPost>())
            for (const auto& item : post->items)
                if (item.track.id == track && item.distance > most) return true;
        if (const auto* crossing_of = object->get<track::TrackLevelCrossing>())
            for (const auto& item : crossing_of->items)
                if (item.track.id == track && item.distance > most) return true;
    }
    return false;
}

// A new alignment's line for the picture.
[[nodiscard]] std::vector<glm::dvec3> line_of(const NewAlignment& made) {
    track::TrackAlignment alignment;
    alignment.points = made.points;
    alignment.profile = made.profile;
    const track::AlignmentShape shape(alignment);
    scene::Scene scratch;
    auto& object = scratch.create("preview");
    object.transform().position = made.origin;
    const double length = shape.plan.length;
    const int steps = std::clamp(static_cast<int>(std::ceil(length / 2.0)), 8, static_cast<int>(line_most));
    std::vector<glm::dvec3> line;
    line.reserve(static_cast<std::size_t>(steps) + 1);
    for (int i = 0; i <= steps; ++i) line.push_back(track::alignment_pose(shape, object.transform(), length * i / steps).position);
    return line;
}

// The heights between two ends as the drawing's: the ends' grades kept
// near them (`grade_end` the end's going back from it), straight between,
// vertical curves where the grade changes.
[[nodiscard]] std::vector<track::ProfilePoint> profile_between(const double grade_start, const double grade_end, const double rise, const double length,
                                                               const double vertical_radius) {
    std::vector<track::ProfilePoint> profile{{0.0, 0.0, 0.0}};
    if (length > 3.0) {
        const double near = (std::min)(length / 3.0, 100.0);
        profile.push_back({near, grade_start * near, 0.0});
        profile.push_back({length - near, rise + grade_end * near, 0.0});
    }
    profile.push_back({length, rise, 0.0});
    for (std::size_t k = 1; k + 1 < profile.size(); ++k) {
        const auto& a = profile[k - 1];
        auto& b = profile[k];
        const auto& c = profile[k + 1];
        const double left = b.chainage - a.chainage, right = c.chainage - b.chainage;
        if (left <= 1e-6 || right <= 1e-6) continue;
        const double change = std::abs((c.height - b.height) / right - (b.height - a.height) / left);
        if (change < 1e-6) continue;
        b.radius = (std::min)(vertical_radius, 0.9 * (std::min)(left, right) / change);
    }
    return profile;
}

// A track beside

using Lines = std::map<std::pair<scene::ObjectId, std::uint32_t>, track::TrackPathLine>;

[[nodiscard]] const track::TrackPathLine* path_line(const scene::Scene& scene, const track::PieceSource& pieces, Lines& lines, const track::TrackSpot& spot) {
    const std::pair key{spot.track, spot.path};
    auto it = lines.find(key);
    if (it == lines.end()) {
        const auto* object = scene.find(spot.track);
        auto line = object ? track::track_path(*object, spot.path, pieces) : std::nullopt;
        it = lines.emplace(key, line ? std::move(*line) : track::TrackPathLine{}).first;
    }
    return it->second.pose ? &it->second : nullptr;
}

// A place of a run with the track's pose there, the way the run's metres
// grow (`back`: against its path).
struct Station {
    double s = 0.0;
    track::TrackPose pose;
    track::TrackSpot spot;
    bool back = false;
    // The curvature between it and the next (at the middle of the way to it).
    double ahead = 0.0;
};

[[nodiscard]] Station station_on(const track::TrackPathLine& line, track::TrackSpot spot, const bool back, const double s) {
    spot.distance = std::clamp(spot.distance, 0.0, line.length);
    auto pose = line.pose(spot.distance);
    if (back) {
        pose.heading = track::wrap_angle(pose.heading + pi);
        pose.grade = -pose.grade;
        pose.curvature = -pose.curvature;
    }
    return {s, pose, spot, back};
}

// The run's places from `from` to `to` (its metres), the first to the
// last: every half metre, at each path's ends and where the curvature
// jumps (an arc straight after a straight); each one's `s` its metres from
// the first, its pose the way from the first to the last.
[[nodiscard]] std::vector<Station> stations_of(const scene::Scene& scene, const track::PieceSource& pieces, const TrackRun& run, const double from,
                                               const double to) {
    Lines lines;
    const double low = (std::min)(from, to), high = (std::max)(from, to);
    std::vector<Station> coarse;
    const auto at = [&](const double s) {
        const auto place = run.place(s);
        if (const auto* line = path_line(scene, pieces, lines, place.spot)) coarse.push_back(station_on(*line, place.spot, place.reversed, s));
    };
    at(low);
    for (const auto& sample : run.samples) {
        if (sample.s <= low + 1e-6 || sample.s >= high - 1e-6) continue;
        coarse.push_back({sample.s, {sample.position, sample.heading, sample.grade, sample.cant, sample.curvature}, sample.spot, sample.reversed});
    }
    at(high);

    std::vector<Station> out;
    // The places between two of one path (`a` not among them, nor `b`):
    // every half metre, and where the curvature jumps.
    const auto between = [&](const Station& a, const Station& b, const track::TrackPathLine& line) {
        if (!(b.s - a.s > 1e-6)) return;
        const int parts = (std::max)(1, static_cast<int>(std::ceil((b.s - a.s) / beside_step - 1e-9)));
        Station before = a;
        for (int k = 1; k <= parts; ++k) {
            const double t = static_cast<double>(k) / parts;
            const Station next = k == parts ? b
                                            : station_on(line, {b.spot.track, b.spot.path, a.spot.distance + (b.spot.distance - a.spot.distance) * t}, b.back,
                                                         a.s + (b.s - a.s) * t);
            const double change = std::abs(next.pose.curvature - before.pose.curvature);
            if (change > 1e-7) {
                // Halved to where it changes most: a jump keeps its size.
                double d0 = before.spot.distance, d1 = next.spot.distance;
                double k0 = line.pose(d0).curvature, k1 = line.pose(d1).curvature;
                for (int step = 0; step < 40 && std::abs(d1 - d0) > 1e-7; ++step) {
                    const double mid = 0.5 * (d0 + d1);
                    const double km = line.pose(mid).curvature;
                    if (std::abs(km - k0) >= std::abs(k1 - km)) {
                        d1 = mid;
                        k1 = km;
                    } else {
                        d0 = mid;
                        k0 = km;
                    }
                }
                if (std::abs(k1 - k0) > 0.25 * change) {
                    const double mid = 0.5 * (d0 + d1);
                    const double whole = next.spot.distance - before.spot.distance;
                    const double s = before.s + (next.s - before.s) * (std::abs(whole) > 1e-12 ? (mid - before.spot.distance) / whole : 0.0);
                    if (s - before.s > 1e-6 && next.s - s > 1e-6) out.push_back(station_on(line, {b.spot.track, b.spot.path, mid}, b.back, s));
                }
            }
            if (k < parts) out.push_back(next);
            before = next;
        }
    };
    for (std::size_t i = 0; i < coarse.size(); ++i) {
        const auto& b = coarse[i];
        if (i > 0) {
            const auto& a = coarse[i - 1];
            if (const auto* line = path_line(scene, pieces, lines, b.spot)) {
                if (a.spot.track == b.spot.track && a.spot.path == b.spot.path && a.back == b.back) {
                    between(a, b, *line);
                } else {
                    // Over a joint: from the next path's own start, where the last one ended.
                    const auto start = station_on(*line, {b.spot.track, b.spot.path, b.back ? line->length : 0.0}, b.back, a.s);
                    if (plan_distance(start.pose.position, a.pose.position) < 0.05) between(start, b, *line);
                }
            }
        }
        out.push_back(b);
    }
    // The curvature between each two.
    for (std::size_t i = 0; i + 1 < out.size(); ++i) {
        const auto& b = out[i + 1];
        const auto* line = path_line(scene, pieces, lines, b.spot);
        if (!line) continue;
        const bool one = out[i].spot.track == b.spot.track && out[i].spot.path == b.spot.path && out[i].back == b.back;
        const double start = one ? out[i].spot.distance : b.back ? line->length : 0.0;
        const double curvature = line->pose(0.5 * (start + b.spot.distance)).curvature;
        out[i].ahead = b.back ? -curvature : curvature;
    }
    // From the first place to the last, the metres from the first.
    if (to < from) {
        std::vector<double> ahead(out.size());
        for (std::size_t i = 0; i < out.size(); ++i) ahead[i] = out[i].ahead;
        std::reverse(out.begin(), out.end());
        for (std::size_t i = 0; i < out.size(); ++i) {
            auto& station = out[i];
            station.pose.heading = track::wrap_angle(station.pose.heading + pi);
            station.pose.grade = -station.pose.grade;
            station.pose.curvature = -station.pose.curvature;
            station.back = !station.back;
            station.ahead = i + 1 < out.size() ? -ahead[out.size() - 2 - i] : 0.0;
        }
    }
    for (auto& station : out) station.s = std::abs(station.s - from);
    return out;
}

// The offset with its curves kept curves, where the run is straights and
// plain curves between them (a transition in, an arc, a transition out,
// either transition may be none): each curve a corner of the offset's
// tangents, its radius less or more by the gap, its transitions shorter or
// longer by the square root of the radii's ratio. That keeps the arc about
// the laid one's centre and the straights the gap apart; along a
// transition the spacing is off by millimetres. A curve of more than 120
// degrees is several corners of one arc. The run may start or end where a
// curve does, or on its arc. None: the run is not such (it starts or ends
// within a transition, a compound curve, a transition that is no
// clothoid): it is fitted with arcs instead. `samples`: the offset's, one
// for each station.
[[nodiscard]] std::optional<std::vector<track::AlignmentPoint>> kept_curves(const std::vector<Station>& stations,
                                                                              const std::vector<track::BundleSample>& samples, const double side,
                                                                              const double gap) {
    const std::size_t n = stations.size();
    if (n < 2 || samples.size() != n) return std::nullopt;
    const auto bent = [&](const std::size_t i) { return std::abs(stations[i].ahead) >= 1e-7; };
    const auto origin = plan_of(samples.front().position);
    std::vector<track::AlignmentPoint> points(1);
    for (std::size_t i = 0; i + 1 < n;) {
        if (!bent(i)) {
            ++i;
            continue;
        }
        // A curve: from station i to station j.
        std::size_t j = i;
        double peak = 0.0;
        for (; j + 1 < n && bent(j); ++j)
            if (std::abs(stations[j].ahead) > std::abs(peak)) peak = stations[j].ahead;
        // Its arc: where the curvature is the greatest, in one piece.
        const double same = std::abs(peak) * 1e-6 + 1e-10;
        std::size_t arc_from = j, arc_to = i;
        for (std::size_t m = i; m < j; ++m) {
            if (stations[m].ahead * peak <= 0.0) return std::nullopt;
            if (std::abs(stations[m].ahead - peak) > same) continue;
            arc_from = (std::min)(arc_from, m);
            arc_to = (std::max)(arc_to, m + 1);
        }
        if (arc_from >= arc_to) return std::nullopt;
        for (std::size_t m = arc_from; m < arc_to; ++m)
            if (std::abs(stations[m].ahead - peak) > same) return std::nullopt;
        // Its transitions: the curvature growing in a straight line. Where
        // one starts and ends is no station (the curvature does not jump
        // there), so its length is the line's through the first and the
        // last of its stretches, not the stations'.
        const double off = std::abs(peak) * 2e-3 + 1e-9;
        const auto middle = [&](const std::size_t m) { return 0.5 * (stations[m].s + stations[m + 1].s); };
        const auto transition = [&](const std::size_t from, const std::size_t to, const double by_stations) -> std::optional<double> {
            if (to < from + 2) return by_stations; // none, or too short to tell
            const double slope = (stations[to - 1].ahead - stations[from].ahead) / (middle(to - 1) - middle(from));
            for (std::size_t m = from; m < to; ++m)
                if (std::abs(stations[m].ahead - (stations[from].ahead + slope * (middle(m) - middle(from)))) > off) return std::nullopt;
            const double length = std::abs(slope) > 0.0 ? std::abs(peak / slope) : -1.0;
            return std::abs(length - by_stations) <= 2.0 ? std::optional<double>(length) : std::nullopt;
        };
        const auto in = transition(i, arc_from, stations[arc_from].s - stations[i].s);
        const auto out = transition(arc_to, j, stations[j].s - stations[arc_to].s);
        if (!in || !out) return std::nullopt;
        const double in_length = *in, out_length = *out;
        const double ratio = 1.0 - side * gap * peak; // the offset's radius to the laid one's
        if (ratio < 0.05) return std::nullopt;
        const double radius = ratio / std::abs(peak), longer = std::sqrt(ratio);
        // The turn to each station of it; its corners no more than 120 degrees each.
        std::vector<double> turned(j - i + 1, 0.0);
        for (std::size_t m = i; m < j; ++m) turned[m - i + 1] = turned[m - i] + stations[m].ahead * (stations[m + 1].s - stations[m].s);
        const double turn = turned.back();
        const int parts = (std::max)(1, static_cast<int>(std::ceil(std::abs(turn) / (2.0 * pi / 3.0) - 1e-9)));
        std::vector<std::size_t> cuts{i};
        for (int part = 1; part < parts; ++part) {
            std::size_t best = arc_from;
            for (std::size_t m = arc_from; m <= arc_to; ++m)
                if (std::abs(turned[m - i] - turn * part / parts) < std::abs(turned[best - i] - turn * part / parts)) best = m;
            if (best <= cuts.back()) return std::nullopt;
            cuts.push_back(best);
        }
        if (j <= cuts.back()) return std::nullopt;
        cuts.push_back(j);
        const auto cant = static_cast<float>(std::abs(stations[(arc_from + arc_to) / 2].pose.cant));
        for (std::size_t c = 0; c + 1 < cuts.size(); ++c) {
            // The tangents: the straights' own (a station before the curve's
            // first and after its last, which may stand in a transition's
            // first centimetres), the arc's at a cut of it.
            const auto& a = samples[c == 0 && i > 0 ? i - 1 : cuts[c]];
            const auto& b = samples[c + 2 == cuts.size() && j + 1 < n ? j + 1 : cuts[c + 1]];
            if (std::abs(turned[cuts[c + 1] - i] - turned[cuts[c] - i]) > 170.0 * degrees) return std::nullopt;
            const auto corner = crossing(plan_of(a.position), a.heading, plan_of(b.position), b.heading);
            if (!corner) return std::nullopt;
            track::AlignmentPoint point;
            point.position = *corner - origin;
            point.radius = radius;
            point.transition_in = c == 0 ? in_length * longer : 0.0;
            point.transition_out = c + 2 == cuts.size() ? out_length * longer : 0.0;
            point.cant = cant;
            points.push_back(point);
        }
        i = j;
    }
    points.push_back({plan_of(samples.back().position) - origin});
    return points;
}

// How far the offset's samples are from an alignment's line at most (m,
// in plan; the alignment in the space of the first sample's place).
[[nodiscard]] double farthest_from(const std::vector<track::AlignmentPoint>& points, const std::vector<track::BundleSample>& samples) {
    const auto plan = track::plan_alignment(points);
    if (!plan.issues.empty() || !(plan.length > 0.0) || samples.empty()) return 1e9;
    const auto origin = plan_of(samples.front().position);
    const auto count = static_cast<std::size_t>(std::ceil(plan.length / 0.25)) + 1;
    std::vector<glm::dvec2> line(count);
    for (std::size_t i = 0; i < count; ++i) line[i] = plan.at(plan.length * static_cast<double>(i) / static_cast<double>(count - 1)).position;
    const auto to_leg = [&](const glm::dvec2& q, const std::size_t a) {
        if (a + 1 >= line.size()) return glm::length(q - line[a]);
        const auto leg = line[a + 1] - line[a];
        const double length2 = glm::dot(leg, leg);
        const double t = length2 > 0.0 ? std::clamp(glm::dot(q - line[a], leg) / length2, 0.0, 1.0) : 0.0;
        return glm::length(q - (line[a] + leg * t));
    };
    double worst = 0.0;
    std::size_t at = 0;
    for (const auto& sample : samples) {
        const auto q = plan_of(sample.position) - origin;
        // Both run the same way: the nearest point only moves on.
        while (at + 1 < line.size() && glm::length(q - line[at + 1]) <= glm::length(q - line[at])) ++at;
        worst = (std::max)(worst, (std::min)(to_leg(q, at), at > 0 ? to_leg(q, at - 1) : 1e9));
    }
    return worst;
}

// A curve between two straights

// A straight's end on the corner's side: the track followed from the
// place toward the corner while it runs straight, to its free end.
[[nodiscard]] std::optional<StraightEnd> straight_end(const scene::Scene& scene, const track::PieceSource& pieces, const track::TrackPlaceFound& place,
                                                      const glm::dvec2& corner, const int number, std::string& error) {
    if (std::abs(place.pose.curvature) > 1e-9) {
        error = trf("Straight %d: the place is on a curve. Click a straight stretch.", number);
        return std::nullopt;
    }
    const double toward = glm::dot(corner - plan_of(place.pose.position), track::ahead(place.pose.heading));
    if (std::abs(toward) < 1e-3) {
        error = trf("Straight %d: the place is at the corner itself. Click farther from it.", number);
        return std::nullopt;
    }
    const double reach = std::abs(toward) + straight_past;
    const auto run = track_run(scene, pieces, {place.track, place.path, place.distance}, reach);
    const bool forward = toward > 0.0;
    const TrackRun::Sample* last = nullptr;
    const auto follow = [&](const TrackRun::Sample& sample) {
        if (std::abs(sample.curvature) > 1e-7) return false;
        last = &sample;
        return true;
    };
    bool straight = true;
    if (forward) {
        for (auto it = run.samples.begin(); it != run.samples.end() && straight; ++it)
            if (it->s >= 0.0) straight = follow(*it);
    } else {
        for (auto it = run.samples.rbegin(); it != run.samples.rend() && straight; ++it)
            if (it->s <= 0.0) straight = follow(*it);
    }
    if (!straight) {
        error = trf("Straight %d: there is a curve between the click and its end on the corner's side.", number);
        return std::nullopt;
    }
    if (!last) {
        error = trf("Straight %d: the track could not be followed there.", number);
        return std::nullopt;
    }
    if (std::abs(last->s) > reach - 2.0) {
        error = trf("Straight %d: it goes on for more than 2 km past the corner.", number);
        return std::nullopt;
    }
    const auto* object = scene.find(last->spot.track);
    if (!object) {
        error = trf("Straight %d: the track could not be followed there.", number);
        return std::nullopt;
    }
    const double going = forward ? last->heading : last->heading + pi;
    StraightEnd end;
    bool found = false;
    for (const auto& c : track::object_connectors(*object, pieces)) {
        if (plan_distance(c.connector.position, last->position) > 0.02 || std::abs(track::wrap_angle(c.connector.heading - going)) > 0.2) continue;
        if (c.joint.joined()) {
            error = trf("Straight %d: its end on the corner's side is joined to other track.", number);
            return std::nullopt;
        }
        end.object = object->id();
        end.connector = c.index;
        end.end = c.connector;
        found = true;
        break;
    }
    if (!found) {
        error = trf("Straight %d: its free end on the corner's side was not found.", number);
        return std::nullopt;
    }
    end.use = use_of(object);
    const auto* alignment = object->get<track::TrackAlignment>();
    const auto* bundle = object->get<track::TrackBundle>();
    if (bundle) end.at_start = end.connector % 2 == 0;
    if (alignment && !bundle && end.connector < 2 && alignment->points.size() >= 2) {
        end.alignment = true;
        end.at_start = end.connector == 0;
        const track::AlignmentShape shape(*alignment);
        const auto& elements = shape.plan.elements;
        if (!elements.empty()) {
            const auto& element = end.at_start ? elements.front() : elements.back();
            if (element.element.kind == track::ElementKind::straight) {
                // A lone straight keeps a metre of itself; its end point
                // does not pass the point before it.
                const double own = elements.size() == 1 ? element.element.length - 1.0 : element.element.length;
                const auto& points = alignment->points;
                const std::size_t n = points.size();
                const double leg = end.at_start ? glm::length(points[1].position - points[0].position)
                                                : glm::length(points[n - 1].position - points[n - 2].position);
                end.room = (std::max)(0.0, (std::min)(own, leg - 0.01));
            }
        }
    }
    return end;
}

// The end of a line of several tracks as the whole line's: its axis's
// place, its gaps, how much of it can go (its last straight, to where its
// tracks spread or a crossover lies). `like`: the axis the first line has,
// as its tracks are numbered looking out of this end (none: this line's
// own). False: a track of it is joined there (`error`), or it is no line.
[[nodiscard]] bool line_end(const scene::Scene& scene, const track::PieceSource& pieces, StraightEnd& end, std::optional<track::BundleAxis>& like,
                            const int number, std::string& error) {
    const auto* object = scene.find(end.object);
    const auto* bundle = object ? object->get<track::TrackBundle>() : nullptr;
    const auto shape = bundle ? track::bundle_shape(*object, pieces) : nullptr;
    if (!shape || !shape->ok()) return false;
    const auto count = shape->tracks();
    std::vector<track::Connector> ends; // from the left, looking out
    for (const auto& c : track::object_connectors(*object, pieces)) {
        if ((c.index % 2 == 0) != end.at_start) continue;
        if (c.joint.joined()) {
            error = trf("Straight %d: its end on the corner's side is joined to other track.", number);
            return false;
        }
        ends.push_back(c.connector);
    }
    if (ends.size() != count || count < 2) return false;
    if (end.at_start) std::reverse(ends.begin(), ends.end());
    for (std::size_t i = 0; i + 1 < count; ++i) end.gaps.push_back(plan_distance(ends[i].position, ends[i + 1].position));
    const auto turned = [&](const track::BundleAxis axis) {
        const auto n = static_cast<std::size_t>(axis);
        return axis == track::BundleAxis::middle || n >= count ? track::BundleAxis::middle : static_cast<track::BundleAxis>(count - 1 - n);
    };
    if (!like) like = end.at_start ? turned(bundle->axis) : bundle->axis;
    const auto n = static_cast<std::size_t>(*like);
    if (*like != track::BundleAxis::middle && n < count) {
        end.end = ends[n];
    } else {
        end.end = ends.front();
        end.end.position = 0.5 * (ends.front().position + ends.back().position);
    }
    // What it can be shortened by.
    const auto* alignment = object->get<track::TrackAlignment>();
    end.alignment = false;
    end.room = 0.0;
    if (!alignment || alignment->points.size() < 2) return true;
    const track::AlignmentShape axis(*alignment);
    if (axis.plan.elements.empty()) return true;
    end.alignment = true;
    const auto& element = end.at_start ? axis.plan.elements.front() : axis.plan.elements.back();
    if (element.element.kind != track::ElementKind::straight) return true;
    const double length = axis.plan.length;
    double room = axis.plan.elements.size() == 1 ? length - 1.0 : element.element.length;
    const auto& points = alignment->points;
    const double leg = end.at_start ? glm::length(points[1].position - points[0].position)
                                    : glm::length(points[points.size() - 1].position - points[points.size() - 2].position);
    room = (std::min)(room, leg - 0.01);
    for (std::size_t i = 1; i < bundle->spacing.size(); ++i) {
        const auto& point = bundle->spacing[i];
        room = (std::min)(room, end.at_start ? point.chainage - point.length : length - point.chainage);
    }
    for (const auto& crossover : shape->crossovers()) room = (std::min)(room, (end.at_start ? crossover.from : length - crossover.to) - 0.5);
    end.room = (std::max)(0.0, room);
    return true;
}

// The straight's end `cut` metres back from where it is: its place and
// its grade going on toward the corner.
[[nodiscard]] std::optional<track::Connector> cut_end(const scene::Scene& scene, const track::PieceSource& pieces, const StraightEnd& end, const double cut) {
    const auto* object = scene.find(end.object);
    if (object && !end.gaps.empty()) {
        // A line's: its axis's heights, its own place.
        const auto axis = track::bundle_axis(*object);
        if (!axis || !axis->pose) return std::nullopt;
        const auto was = axis->pose(end.at_start ? 0.0 : axis->length), now = axis->pose(end.at_start ? cut : axis->length - cut);
        track::Connector out = end.end;
        const auto back = track::ahead(end.end.heading) * cut;
        out.position += glm::dvec3{-back.x, now.position.y - was.position.y, -back.y};
        out.grade = end.at_start ? -now.grade : now.grade;
        return out;
    }
    const auto line = object ? track::track_path(*object, 0, pieces) : std::nullopt;
    if (!line || !line->pose) return std::nullopt;
    const auto pose = line->pose(end.at_start ? cut : line->length - cut);
    track::Connector out = end.end;
    out.position = pose.position;
    out.grade = end.at_start ? -pose.grade : pose.grade;
    return out;
}

// An alignment's end moved `cut` metres back along its straight; its
// heights stay where they were (a start moved: the profile's chainages
// with it).
bool shorten(World& world, const StraightEnd& end, const double cut) {
    const ObjectKey key{SceneKey::track_scene(), end.object};
    auto* object = world.find(key);
    auto* alignment = object ? object->get<track::TrackAlignment>() : nullptr;
    if (!alignment || alignment->points.size() < 2) return false;
    auto& points = alignment->points;
    const std::size_t n = points.size();
    const auto leg = end.at_start ? points[1].position - points[0].position : points[n - 1].position - points[n - 2].position;
    const double length = glm::length(leg);
    if (!(length > cut)) return false;
    world.touch(key);
    if (end.at_start) {
        points[0].position += leg / length * cut;
        for (auto& point : alignment->profile) point.chainage -= cut;
        // The points before the new start but the two the start's heights follow from.
        while (alignment->profile.size() > 2 && alignment->profile[2].chainage <= 0.0) alignment->profile.erase(alignment->profile.begin());
        if (auto* bundle = object->get<track::TrackBundle>()) {
            for (std::size_t i = 1; i < bundle->spacing.size(); ++i) bundle->spacing[i].chainage -= cut;
            for (auto& crossover : bundle->crossovers) crossover.chainage -= cut;
        }
    } else {
        points[n - 1].position -= leg / length * cut;
    }
    world.changed(key.scene);
    return true;
}

[[nodiscard]] const char* snap_name(const RulerSnap snap) {
    switch (snap) {
    case RulerSnap::track: return "track";
    case RulerSnap::joint: return "joint";
    case RulerSnap::curve: return "curve";
    case RulerSnap::corner: return "corner";
    default: return "ground";
    }
}

// A run's places between two of its metres, for the picture.
[[nodiscard]] std::vector<glm::dvec3> run_line(const TrackRun& run, const double from, const double to) {
    std::vector<glm::dvec3> line;
    const double low = (std::min)(from, to), high = (std::max)(from, to);
    const double every = (std::max)(1.0, (high - low) / static_cast<double>(line_most));
    for (double s = low; s < high; s += every) line.push_back(run.at(s).position);
    line.push_back(run.at(high).position);
    return line;
}

} // namespace

// The ruler

RulerMeasure measure(const glm::dvec3& a, const glm::dvec3& b) {
    RulerMeasure m;
    m.plan = plan_distance(a, b);
    m.rise = b.y - a.y;
    m.slope = glm::length(b - a);
    if (m.plan > 1e-6) {
        m.grade = m.rise / m.plan * 1000.0;
        m.heading = std::atan2(b.x - a.x, b.z - a.z) / degrees;
        if (m.heading < 0.0) m.heading += 360.0;
    }
    return m;
}

TrackMarks track_marks(const scene::Scene& track_scene, const track::PieceSource& pieces) {
    TrackMarks out;
    for (const auto& c : track::track_connectors(track_scene, pieces)) {
        // A joint's two connectors are one place.
        if (c.joint.joined() && c.joint.object.id < c.object) continue;
        out.marks.push_back({c.connector.position, RulerSnap::joint});
    }
    for (const auto* object : track_scene.ordered()) {
        const auto* alignment = object->get<track::TrackAlignment>();
        if (!alignment || object->parent() || !object->active_in_hierarchy() || object->get<track::TrackBundle>()) continue;
        const track::AlignmentShape shape(*alignment);
        const auto& elements = shape.plan.elements;
        if (elements.empty()) continue;
        const auto& transform = object->transform();
        // Where its elements meet: a curve's start and end, a transition's.
        for (std::size_t i = 1; i < elements.size(); ++i)
            out.marks.push_back({track::alignment_pose(shape, transform, elements[i].chainage).position, RulerSnap::curve});
        // Its corners, each at the height of its curve's nearer end.
        for (std::size_t j = 1; j + 1 < alignment->points.size(); ++j) {
            const auto& corner = alignment->points[j].position;
            double nearest = 1e300, height = 0.0;
            for (const auto& element : elements)
                if (const double d = glm::length(element.start.position - corner); d < nearest) {
                    nearest = d;
                    height = shape.profile.height(element.chainage);
                }
            out.marks.push_back({track::piece_point(transform, {corner.x, height, corner.y}), RulerSnap::corner});
        }
    }
    return out;
}

RulerPoint ruler_point(const TrackMarks& marks, const track::TrackPathIndex& index, const glm::dvec3& at, const double reach) {
    if (reach > 0.0) {
        const TrackMarks::Mark* best = nullptr;
        double least = reach;
        for (const auto& mark : marks.marks) {
            if (std::abs(mark.at.x - at.x) > least || std::abs(mark.at.z - at.z) > least) continue;
            if (const double d = plan_distance(mark.at, at); d <= least) {
                least = d;
                best = &mark;
            }
        }
        if (best) return {best->at, best->snap};
        if (const auto place = track::nearest_track_place(index, at, reach)) return {place->pose.position, RulerSnap::track};
    }
    return {at, RulerSnap::ground};
}

std::optional<double> along_track(const scene::Scene& track_scene, const track::PieceSource& pieces, const track::TrackPathIndex& index, const glm::dvec3& a,
                                  const glm::dvec3& b) {
    const auto on_a = track::nearest_track_place(index, a, on_axis), on_b = track::nearest_track_place(index, b, on_axis);
    if (!on_a || !on_b) return std::nullopt;
    // A run is not followed farther than a long way round.
    const double reach = plan_distance(a, b) * 4.0 + 200.0;
    // From either: a switch is trailed from the one behind it.
    const std::pair<const track::TrackPlaceFound*, const glm::dvec3*> ways[] = {{&*on_a, &b}, {&*on_b, &a}};
    for (const auto& [from, to] : ways) {
        const auto run = track_run(track_scene, pieces, {from->track, from->path, from->distance}, reach);
        if (const auto near = run.nearest({to->x, to->z}); near && near->second <= on_axis) return std::abs(near->first);
    }
    return std::nullopt;
}

// A track beside

BesidePlan plan_beside(const scene::Scene& track_scene, const track::PieceSource& pieces, const TrackRun& run, const double from, const double to,
                       const BesideSettings& settings) {
    BesidePlan plan;
    if (run.empty()) {
        plan.error = tr("There is no track there.");
        return plan;
    }
    const double a = std::clamp(from, run.first(), run.last()), b = std::clamp(to, run.first(), run.last());
    if (std::abs(b - a) < 1.0) {
        plan.error = tr("The stretch is shorter than a metre: click its end farther along the track.");
        return plan;
    }
    const double gap = std::clamp(settings.gap, beside_least_gap, beside_most_gap);
    const double side = settings.left ? -1.0 : 1.0;
    const auto stations = stations_of(track_scene, pieces, run, a, b);
    if (stations.size() < 2) {
        plan.error = tr("The track could not be followed there.");
        return plan;
    }
    std::vector<track::BundleSample> samples;
    samples.reserve(stations.size());
    double sigma = 0.0, own = 0.0; // the offset's own sharpest curvature
    for (std::size_t i = 0; i < stations.size(); ++i) {
        const auto& pose = stations[i].pose;
        // The offset's metres to a metre of the track.
        const double stretch = 1.0 - side * gap * pose.curvature;
        if (stretch < 0.05) {
            plan.error = trf("A curve of %.0f m radius there is too sharp for a track %.1f m inside it.", 1.0 / std::abs(pose.curvature), gap);
            return plan;
        }
        track::BundleSample sample;
        sample.s = stations[i].s;
        sample.position = pose.position + right3(pose.heading) * (side * gap);
        sample.heading = pose.heading;
        sample.grade = pose.grade / stretch;
        sample.cant = pose.cant;
        sample.curvature = pose.curvature / stretch;
        if (i > 0) {
            // The chord, and what its arc adds to it.
            const double chord = plan_distance(sample.position, samples.back().position);
            const double bend = 0.5 * (std::abs(sample.curvature) + std::abs(samples.back().curvature)) * chord;
            sigma += chord * (1.0 + bend * bend / 24.0);
        }
        sample.sigma = sigma;
        own = (std::max)(own, std::abs(sample.curvature));
        samples.push_back(sample);
    }
    // Its heights, and its plan where its curves cannot be kept: fitted.
    auto fitted = track::fit_alignment(samples);
    if (fitted.breaks > 0) fitted = track::fit_alignment(samples, beside_join); // laid of pieces, turned at their joints
    if (fitted.points.size() < 2 || !track::plan_alignment(fitted.points).issues.empty()) {
        plan.error = tr("The track beside could not be made an alignment there.");
        return plan;
    }
    plan.made.origin = fitted.origin;
    plan.made.points = fitted.points;
    plan.made.profile = fitted.profile;
    plan.made.use = use_of(track_scene.find(stations.front().spot.track));
    plan.length = sigma;
    plan.deviation = fitted.deviation;
    plan.fitted = true;
    if (const auto kept = kept_curves(stations, samples, side, gap)) {
        if (const double off = farthest_from(*kept, samples); off <= beside_kept_within) {
            plan.made.points = *kept;
            plan.length = track::plan_alignment(*kept).length;
            plan.deviation = off;
            plan.fitted = false;
        }
    }
    // The made track's own curves told, not the laid one's.
    for (const auto& p : plan.made.points)
        if (p.radius > 0.0 && (plan.sharpest <= 0.0 || p.radius < plan.sharpest)) plan.sharpest = p.radius;
    // A break in the laid track (a jump aside at a joint) it cannot go round.
    if (plan.sharpest > 0.0 && plan.sharpest < beside_least_radius && plan.sharpest * own < 0.5) {
        const double radius = plan.sharpest;
        plan = {};
        plan.error = trf("The laid track has a break there: the track beside it would turn at %.0f m radius. End the stretch before it.", radius);
        return plan;
    }
    const std::size_t every = (std::max)(std::size_t{1}, samples.size() / line_most);
    for (std::size_t i = 0; i < samples.size(); i += every) plan.line.push_back(samples[i].position);
    plan.line.push_back(samples.back().position);
    return plan;
}

// A curve between two straights

namespace {

// The straights' ends toward the corner of the two places' lines.
[[nodiscard]] bool find_ends(const scene::Scene& track_scene, const track::PieceSource& pieces, const track::TrackPlaceFound& first,
                             const track::TrackPlaceFound& second, CurvePlan& plan) {
    const auto parallel = [] { return std::string(tr("The straights are parallel: there is no corner between them.")); };
    // The corner by the places' lines, then by the ends' own.
    const auto roughly = crossing(plan_of(first.pose.position), first.pose.heading, plan_of(second.pose.position), second.pose.heading);
    if (!roughly) {
        plan.error = std::abs(first.pose.curvature) > 1e-9 || std::abs(second.pose.curvature) > 1e-9
                         ? std::string(tr("Both places must be on straight track."))
                         : parallel();
        return false;
    }
    const auto end_first = straight_end(track_scene, pieces, first, *roughly, 1, plan.error);
    if (!end_first) return false;
    const auto end_second = straight_end(track_scene, pieces, second, *roughly, 2, plan.error);
    if (!end_second) return false;
    plan.first = *end_first;
    plan.second = *end_second;
    if (plan.first.object == plan.second.object && plan.first.connector == plan.second.connector) {
        plan.error = tr("Both places are on one straight: click the other one.");
        return false;
    }
    // Two lines of as many tracks, as far apart: a line between them.
    const auto* one = track_scene.find(plan.first.object);
    const auto* other = track_scene.find(plan.second.object);
    if (one && other && one != other && one->get<track::TrackBundle>() && other->get<track::TrackBundle>()) {
        auto from = plan.first, to = plan.second;
        std::optional<track::BundleAxis> axis;
        if (!line_end(track_scene, pieces, from, axis, 1, plan.error)) return plan.error.empty();
        // (The second looks the other way: its tracks are numbered back.)
        const auto count = from.gaps.size() + 1;
        const auto n = static_cast<std::size_t>(*axis);
        std::optional<track::BundleAxis> back = n < count ? static_cast<track::BundleAxis>(count - 1 - n) : track::BundleAxis::middle;
        if (!line_end(track_scene, pieces, to, back, 2, plan.error)) return plan.error.empty();
        bool same = from.gaps.size() == to.gaps.size();
        for (std::size_t i = 0; i < from.gaps.size() && same; ++i) same = std::abs(from.gaps[i] - to.gaps[to.gaps.size() - 1 - i]) < 2e-3;
        if (!same) {
            plan.error = tr("The lines have a different number of tracks or other gaps between them.");
            return false;
        }
        track::BundleFields fields;
        fields.axis = *axis;
        fields.tracks.resize(count);
        for (auto& t : fields.tracks) t.use = plan.first.use;
        track::BundleSpacing gaps;
        double* const own[] = {&gaps.gap_1, &gaps.gap_2, &gaps.gap_3};
        for (std::size_t i = 0; i < from.gaps.size() && i < std::size(own); ++i) *own[i] = std::round(from.gaps[i] * 1e4) / 1e4;
        fields.spacing.push_back(gaps);
        plan.first = std::move(from);
        plan.second = std::move(to);
        plan.made.tracks = std::move(fields);
    }
    return true;
}

// The curve between the ends found.
void fit_curve(const scene::Scene& track_scene, const track::PieceSource& pieces, CurvePlan& plan, const double radius, const double in_length,
               const double out_length, const CurveSettings& settings) {
    const auto e1 = plan_of(plan.first.end.position), e2 = plan_of(plan.second.end.position);
    const auto corner = crossing(e1, plan.first.end.heading, e2, plan.second.end.heading);
    if (!corner) {
        plan.error = tr("The straights are parallel: there is no corner between them.");
        return;
    }
    const auto u1 = track::ahead(plan.first.end.heading), u2 = track::ahead(plan.second.end.heading);
    // Each end's metres short of the corner (past it: negative).
    const double short_first = glm::dot(*corner - e1, u1), short_second = glm::dot(*corner - e2, u2);
    const double turn = track::wrap_angle(plan.second.end.heading + pi - plan.first.end.heading);
    if (std::abs(turn) < 1e-3) {
        plan.error = tr("The straights lie on one line: no curve is needed.");
        return;
    }
    if (std::abs(turn) > pi - 0.02) {
        plan.error = tr("The straights turn back on each other: no curve fits.");
        return;
    }
    // The curve at the corner between two long legs: its tangents.
    const double far = 2.0 * (radius * std::tan(std::abs(turn) * 0.5) + in_length + out_length) + 10.0;
    std::vector<track::AlignmentPoint> trial(3);
    trial[0].position = -u1 * far;
    trial[1].radius = radius;
    trial[1].transition_in = in_length;
    trial[1].transition_out = out_length;
    trial[2].position = -u2 * far;
    const auto shape = track::plan_alignment(trial);
    for (const auto& issue : shape.issues) {
        plan.error = issue.kind == track::AlignmentIssueKind::transitions_too_long
                         ? trf("The transitions are too long for a turn of %.2f degrees at this radius: %.0f m in all at most.", std::abs(turn) / degrees,
                               2.0 * radius * std::abs(turn))
                         : std::string(tr("No curve of this radius fits between the straights."));
        return;
    }
    std::optional<glm::dvec2> starts, ends;
    for (const auto& element : shape.elements) {
        if (element.element.kind == track::ElementKind::straight) continue;
        if (!starts) starts = element.start.position;
        ends = track::advance(element.start, element.element, element.element.length).position;
        plan.length += element.element.length;
        if (element.element.kind == track::ElementKind::arc) plan.arc += element.element.length;
    }
    if (!starts || !ends) {
        plan.error = tr("No curve of this radius fits between the straights.");
        return;
    }
    plan.tangent_in = glm::length(*starts);
    plan.tangent_out = glm::length(*ends);
    plan.turn = turn / degrees;
    plan.change_first = short_first - plan.tangent_in;
    plan.change_second = short_second - plan.tangent_out;
    if (std::abs(plan.change_first) < 1e-3) plan.change_first = 0.0;
    if (std::abs(plan.change_second) < 1e-3) plan.change_second = 0.0;

    // Each straight's end as the curve needs it: where it is, or cut back.
    track::Connector from = plan.first.end, to = plan.second.end;
    const std::pair<const StraightEnd*, double> changes[] = {{&plan.first, plan.change_first}, {&plan.second, plan.change_second}};
    for (int i = 0; i < 2; ++i) {
        const auto& [end, change] = changes[i];
        if (change >= 0.0) continue;
        const double cut = -change;
        if (!end->alignment) {
            plan.error = trf("Straight %d is %.2f m too long for this curve, and only a drawn straight (an alignment) can be shortened.", i + 1, cut);
            return;
        }
        if (cut > end->room) {
            plan.error = trf("Straight %d would be shortened by %.2f m, but only %.2f m of it can go.", i + 1, cut, end->room);
            return;
        }
        if (end->at_start && stands_on(track_scene, end->object)) {
            plan.error = trf("Straight %d would be shortened at its start, and objects stand on it: move them off it first.", i + 1);
            return;
        }
        if (!end->at_start) {
            const auto* object = track_scene.find(end->object);
            const auto line = object ? track::track_path(*object, 0, pieces) : std::nullopt;
            if (line && stands_past(track_scene, end->object, line->length - cut)) {
                plan.error = trf("Straight %d would be shortened by %.2f m, and objects stand on that part: move them off it first.", i + 1, cut);
                return;
            }
        }
        const auto moved = cut_end(track_scene, pieces, *end, cut);
        if (!moved) {
            plan.error = trf("Straight %d: the track could not be followed there.", i + 1);
            return;
        }
        (i == 0 ? from : to) = *moved;
    }
    const auto corner_from = *corner - plan_of(from.position);
    plan.made.origin = from.position;
    plan.made.points.resize(3);
    plan.made.points[1].position = corner_from;
    plan.made.points[1].radius = radius;
    plan.made.points[1].transition_in = in_length;
    plan.made.points[1].transition_out = out_length;
    plan.made.points[1].cant = static_cast<float>(settings.cant);
    plan.made.points[2].position = plan_of(to.position) - plan_of(from.position);
    plan.made.use = plan.first.use;
    const auto made = track::plan_alignment(plan.made.points);
    if (!made.issues.empty()) {
        plan.made.points.clear();
        plan.error = tr("No curve of this radius fits between the straights.");
        return;
    }
    plan.made.profile = profile_between(from.grade, to.grade, to.position.y - from.position.y, made.length, settings.vertical_radius);
    plan.corner = {corner->x, from.position.y + from.grade * glm::length(corner_from), corner->y};
    plan.line = line_of(plan.made);
    if (plan.made.tracks) {
        // Its tracks as they will lie.
        scene::Scene scratch;
        auto& object = scratch.create("preview");
        object.transform().position = plan.made.origin;
        auto& axis = object.add<track::TrackAlignment>();
        axis.points = plan.made.points;
        axis.profile = plan.made.profile;
        track::set_bundle_fields(object.add<track::TrackBundle>(), *plan.made.tracks);
        const auto shape = track::bundle_shape(object, pieces);
        if (!shape || !shape->ok() || !shape->issues().empty()) {
            plan.made.points.clear();
            plan.error = shape && !shape->issues().empty() ? track::bundle_issue_message(shape->issues().front())
                                                            : std::string(tr("No curve of this radius fits between the straights."));
            return;
        }
        for (const auto& run : shape->runs()) {
            std::vector<glm::dvec3> line;
            for (const auto& sample : run.samples) line.push_back(sample.position);
            plan.more_lines.push_back(std::move(line));
        }
    }
    const double shortest = in_length > 0.0 && out_length > 0.0 ? (std::min)(in_length, out_length) : 0.0;
    plan.run_out = settings.cant > 0.0 && shortest > 0.0 ? settings.cant / shortest : 0.0;
}

// How far an arc of `radius` moves in from the straights' tangent curve
// for a transition of `length` before it.
[[nodiscard]] double transition_shift(const double length, const double radius) {
    if (!(length > 0.0)) return 0.0;
    const auto end = track::advance({}, track::Element::clothoid(length, 0.0, 1.0 / radius), length);
    return end.position.x - radius * (1.0 - std::cos(length / (2.0 * radius)));
}
// The transition that moves it so; none: no such.
[[nodiscard]] std::optional<double> transition_for(const double shift, const double radius) {
    if (shift < -1e-6) return std::nullopt;
    if (shift <= 1e-6) return 0.0;
    double low = 0.0, high = (std::min)(curve_most_transition, radius * pi * 0.5);
    if (transition_shift(high, radius) < shift) return std::nullopt;
    for (int i = 0; i < 80; ++i) {
        const double middle = 0.5 * (low + high);
        (transition_shift(middle, radius) < shift ? low : high) = middle;
    }
    return 0.5 * (low + high);
}

// The nearest track beside a straight's place, on the left or the right of
// `heading`: straight there and parallel; its place and how far it is.
struct BesideStraight {
    track::TrackPlaceFound place;
    double gap = 0.0;
};
[[nodiscard]] std::optional<BesideStraight> beside_straight(const track::TrackPathIndex& index, const track::TrackPlaceFound& at, const double heading,
                                                            const bool right) {
    std::optional<BesideStraight> best;
    for (const auto& found : track::track_places_within(index, at.pose.position, beside_most)) {
        if (found.track == at.track && found.path == at.path) continue;
        if (std::abs(found.pose.curvature) > 1e-9 || std::abs(std::sin(found.pose.heading - heading)) > 2e-4) continue;
        const auto away = right3(heading);
        const double aside = (found.pose.position.x - at.pose.position.x) * away.x + (found.pose.position.z - at.pose.position.z) * away.z;
        if ((right ? aside : -aside) < beside_least_gap || (best && std::abs(aside) >= best->gap)) continue;
        best = BesideStraight{found, std::abs(aside)};
    }
    return best;
}

} // namespace

CurvePlan plan_curve(const scene::Scene& track_scene, const track::PieceSource& pieces, const track::TrackPlaceFound& first,
                     const track::TrackPlaceFound& second, const CurveSettings& settings, const track::TrackPathIndex* const index) {
    CurvePlan plan;
    const double radius = std::clamp(settings.radius, curve_least_radius, curve_most_radius);
    const double in_length = std::clamp(settings.transition, 0.0, curve_most_transition);
    const double out_length = std::clamp(settings.transition_out.value_or(in_length), 0.0, curve_most_transition);
    if (!find_ends(track_scene, pieces, first, second, plan)) return plan;
    fit_curve(track_scene, pieces, plan, radius, in_length, out_length, settings);
    plan.in_parts = settings.in_parts && !plan.made.tracks;
    if (plan.made.tracks || !index) return plan;
    // The tracks beside them, the way from the first to the second.
    const double going_in = plan.first.end.heading, going_out = plan.second.end.heading + pi;
    std::optional<std::pair<BesideStraight, BesideStraight>> found[2];
    for (const bool right : {false, true}) {
        const auto a = beside_straight(*index, first, going_in, right), b = beside_straight(*index, second, going_out, right);
        if (!a || !b) continue;
        found[right ? 1 : 0] = std::pair{*a, *b};
        (right ? plan.beside_right : plan.beside_left) = a->gap;
    }
    if (settings.second == SecondTrack::none || !plan.ok()) return plan;
    const auto refuse = [&](const std::string& why) {
        plan.error = why;
        return plan;
    };
    const bool right = settings.second == SecondTrack::right;
    const auto& pair = found[right ? 1 : 0];
    if (!pair) return refuse(right ? tr("There is no track beside both straights on the right.") : tr("There is no track beside both straights on the left."));
    // About one centre: nearer to it by the gap or farther, its transitions
    // such that it meets its own straights.
    const double gap = settings.second_gap > 0.0 ? settings.second_gap : pair->first.gap;
    const bool inner = right == (plan.turn > 0.0);
    const double its_radius = inner ? radius - gap : radius + gap;
    if (its_radius < curve_least_radius) return refuse(trf("The second track's radius would be %.0f m.", its_radius));
    const auto its_transition = [&](const double own, const double beside) {
        return transition_for(transition_shift(own, radius) + (inner ? gap - beside : beside - gap), its_radius);
    };
    const auto its_in = its_transition(in_length, pair->first.gap), its_out = its_transition(out_length, pair->second.gap);
    if (!its_in || !its_out)
        return refuse(inner ? trf("%.2f m between the tracks in the curve is too little beside these straights.", gap)
                            : trf("%.2f m between the tracks in the curve needs longer transitions.", gap));
    CurvePlan beside;
    if (find_ends(track_scene, pieces, pair->first.place, pair->second.place, beside)) {
        if (beside.made.tracks) beside.error = tr("The track beside is a line of several tracks.");
        else fit_curve(track_scene, pieces, beside, its_radius, *its_in, *its_out, settings);
    }
    if (!beside.ok()) return refuse(trf("The second track: %s", beside.error.c_str()));
    beside.in_parts = plan.in_parts;
    plan.more_lines.push_back(beside.line);
    plan.run_out = (std::max)(plan.run_out, beside.run_out);
    plan.beside.push_back(std::move(beside));
    return plan;
}

// The tool

TrackAids::TrackAids(TrackTools& tools) : tools_(tools) {
    tools_.more_ui = [this] {
        ui();
        return aid_ != TrackAid::none;
    };
    tools_.put_aid_down = [this] { arm(TrackAid::none); };
}

TrackAids::~TrackAids() {
    tools_.more_ui = nullptr;
    tools_.put_aid_down = nullptr;
}

std::string TrackAids::status() const {
    if (frame_.tool != Tool::track) return {};
    switch (aid_) {
    case TrackAid::ruler: return !ruler_a_ ? tr("Click the first point: it lands on the track's ends, curves and corners.") : tr("Click the second point.");
    case TrackAid::beside: return !beside_start_ ? tr("Click the start on the track.") : !beside_end_ ? tr("Click the end on the track.") : tr("Enter: place it, Esc: start over");
    case TrackAid::curve: return !curve_first_ ? tr("Click the first straight.") : !curve_second_ ? tr("Click the second straight.") : tr("Enter: place it, Esc: start over");
    default: return {};
    }
}

const scene::Scene* TrackAids::track_scene() const {
    return frame_.world && frame_.world->active() ? frame_.world->scene(SceneKey::track_scene()) : nullptr;
}

void TrackAids::update(const TrackAidsFrame& frame) {
    frame_ = frame;
    // Another tool or tab, or no live world: the aid is put down.
    const bool ready = frame_.tool == Tool::track && frame_.tab == Tab::edit && frame_.world && frame_.world->active();
    if (aid_ != TrackAid::none && !ready) arm(TrackAid::none);
    if (!wanted_beside_.empty() && ready) take_beside_of(std::exchange(wanted_beside_, {}));
}

void TrackAids::take_beside_of(const std::vector<ObjectKey>& tracks) {
    if (!track_scene()) return;
    std::optional<track::ObjectLine> along;
    if (tracks.size() == 1) {
        if (auto curve = curve_parts(*frame_.world, tracks.front())) along = std::move(curve->laid);
    } else {
        std::vector<scene::ObjectId> ids;
        for (const auto& key : tracks) ids.push_back(key.id);
        along = track::objects_line(*track_scene(), ids);
    }
    if (!along || along->objects.empty()) return;
    refresh();
    arm(TrackAid::beside);
    // Along it whole: another start or end is a click away.
    const auto& line = along->line;
    const auto& last = line.pieces.back();
    const auto end = track::advance(last.start, last.element, last.element.length).position;
    const auto& first = along->objects.front();
    beside_start_ = track::TrackSpot{first.object, 0, first.against ? first.to - first.from : 0.0};
    beside_run_ = track_run(*track_scene(), frame_.world->track_pieces(), *beside_start_, (std::max)(row_track_run, line.length + 100.0));
    if (const auto at_end = beside_run_.nearest({end.x, end.y}); at_end && at_end->second <= 0.05) beside_end_ = at_end->first;
}

void TrackAids::refresh() {
    const auto* scene = track_scene();
    if (!scene) {
        index_ = {};
        marks_ = {};
        seen_ = 0;
        return;
    }
    const auto revision = frame_.world->track_revision();
    if (revision == seen_) return;
    seen_ = revision;
    const auto pieces = frame_.world->track_pieces();
    index_ = track::index_track_paths(*scene, pieces);
    marks_ = track_marks(*scene, pieces);
    // What was begun on the track as it was is begun again.
    reset(TrackAid::beside);
    reset(TrackAid::curve);
}

void TrackAids::reset(const TrackAid aid) {
    if (aid == TrackAid::ruler || aid == TrackAid::none) {
        ruler_a_.reset();
        ruler_b_.reset();
        ruler_result_.reset();
    }
    if (aid == TrackAid::beside || aid == TrackAid::none) {
        beside_start_.reset();
        beside_end_.reset();
        beside_run_ = {};
        beside_shown_ = {};
        beside_key_.clear();
    }
    if (aid == TrackAid::curve || aid == TrackAid::none) {
        curve_first_.reset();
        curve_second_.reset();
        curve_shown_ = {};
        curve_key_.clear();
    }
}

void TrackAids::arm(const TrackAid aid) {
    // A drawing under way in the Track tool is dropped.
    if (aid != TrackAid::none) tools_.escape();
    aid_ = aid;
    seen_mode_ = tools_.mode;
    reset(TrackAid::none);
    last_result_.clear();
    // (MCP's own transition out of the arc is not the window's.)
    curve_settings.transition_out.reset();
}

void TrackAids::show(const TrackAid aid, const glm::dvec3& first, const glm::dvec3& second, const double reach) {
    if (frame_.tool != Tool::track || frame_.tab != Tab::edit || !track_scene()) return;
    const auto transition_out = curve_settings.transition_out;
    refresh();
    arm(aid);
    switch (aid) {
    case TrackAid::ruler:
        ruler_a_ = ruler_point(marks_, index_, first, reach);
        ruler_b_ = ruler_point(marks_, index_, second, reach);
        ruler_result_ = measured(*ruler_a_, *ruler_b_);
        break;
    case TrackAid::beside:
        if (const auto start = track::nearest_track_place(index_, first, row_track_reach)) {
            beside_start_ = track::TrackSpot{start->track, start->path, start->distance};
            beside_run_ = track_run(*track_scene(), frame_.world->track_pieces(), *beside_start_);
            if (const auto end = beside_run_.nearest({second.x, second.z}); end && end->second <= row_track_reach) beside_end_ = end->first;
        }
        break;
    case TrackAid::curve:
        curve_settings.transition_out = transition_out;
        curve_first_ = track::nearest_track_place(index_, first, row_track_reach);
        if (curve_first_) curve_second_ = track::nearest_track_place(index_, second, row_track_reach);
        break;
    default: break;
    }
}

bool TrackAids::begun() const noexcept {
    switch (aid_) {
    case TrackAid::ruler: return ruler_a_.has_value();
    case TrackAid::beside: return beside_start_.has_value();
    case TrackAid::curve: return curve_first_.has_value();
    default: return false;
    }
}

bool TrackAids::escape() {
    if (!armed()) return false;
    if (begun()) reset(aid_);
    else arm(TrackAid::none);
    return true;
}

void TrackAids::take_back() {
    switch (aid_) {
    case TrackAid::ruler:
        if (ruler_b_) ruler_b_.reset();
        else ruler_a_.reset();
        ruler_result_.reset();
        break;
    case TrackAid::beside:
        if (beside_end_) beside_end_.reset();
        else reset(TrackAid::beside);
        break;
    case TrackAid::curve:
        if (curve_second_) curve_second_.reset();
        else reset(TrackAid::curve);
        break;
    default: break;
    }
}

void TrackAids::shortcuts(const bool picture) {
    if (!armed() || !picture || ImGui::GetIO().WantTextInput) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) place_shown();
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) take_back();
}

CurveSettings TrackAids::curve_now() const {
    auto settings = curve_settings;
    // Where the grade changes: as the Track tool draws.
    settings.vertical_radius = tools_.drawing.vertical_radius;
    return settings;
}

RulerPoint TrackAids::ruler_at(const glm::dvec3& place, const double reach) {
    refresh();
    return ruler_point(marks_, index_, place, reach);
}

RulerMeasure TrackAids::measured(const RulerPoint& a, const RulerPoint& b) {
    refresh();
    auto result = measure(a.at, b.at);
    if (const auto* scene = track_scene(); scene && a.snap != RulerSnap::ground && b.snap != RulerSnap::ground && a.snap != RulerSnap::corner
                                           && b.snap != RulerSnap::corner)
        result.along = along_track(*scene, frame_.world->track_pieces(), index_, a.at, b.at);
    return result;
}

BesidePlan TrackAids::beside(const glm::dvec3& from, const glm::dvec3& to, const BesideSettings& settings) {
    BesidePlan plan;
    refresh();
    const auto* scene = track_scene();
    if (!scene) {
        plan.error = tr("The route has no track scene.");
        return plan;
    }
    const auto start = track::nearest_track_place(index_, from, row_track_reach);
    if (!start) {
        plan.error = tr("No track within 30 m of the first place.");
        return plan;
    }
    const auto pieces = frame_.world->track_pieces();
    const auto run = track_run(*scene, pieces, {start->track, start->path, start->distance});
    const auto end = run.nearest({to.x, to.z});
    if (!end || end->second > row_track_reach) {
        plan.error = tr("The second place is not on the track's run from the first (within 30 m of it; through switches the straighter way).");
        return plan;
    }
    return plan_beside(*scene, pieces, run, 0.0, end->first, settings);
}

CurvePlan TrackAids::curve(const glm::dvec3& first, const glm::dvec3& second, const CurveSettings& settings) {
    CurvePlan plan;
    refresh();
    const auto* scene = track_scene();
    if (!scene) {
        plan.error = tr("The route has no track scene.");
        return plan;
    }
    const auto a = track::nearest_track_place(index_, first, row_track_reach), b = track::nearest_track_place(index_, second, row_track_reach);
    if (!a || !b) {
        plan.error = trf("Straight %d: no track within 30 m of the place.", a ? 2 : 1);
        return plan;
    }
    return plan_curve(*scene, frame_.world->track_pieces(), *a, *b, settings, &index_);
}

TrackLaid TrackAids::lay(const NewAlignment& made, const std::string& name, const bool commit) {
    TrackLaid laid;
    auto* world = frame_.world;
    const auto track_key = SceneKey::track_scene();
    const auto key = world->make_object(track_key, {}); // (World::label names it by its length)
    if (!key) {
        laid.error = trf("the track scene did not read: %s", world->load_error(track_key).c_str());
        return laid;
    }
    auto* object = world->find(*key);
    object->transform().position = made.origin;
    auto& alignment = object->add<track::TrackAlignment>();
    alignment.points = made.points;
    alignment.profile = made.profile;
    alignment.use = made.use;
    if (made.tracks) track::set_bundle_fields(object->add<track::TrackBundle>(), *made.tracks);
    world->changed(track_key);
    // Joined to the free ends it meets.
    if (const auto* scene = world->scene(track_key)) {
        const auto pieces = world->track_pieces();
        const auto others = track::track_connectors(*scene, pieces);
        for (const auto& own : track::object_connectors(*object, pieces)) {
            for (const auto& other : others) {
                if (other.object == key->id || other.joint.joined()) continue;
                const auto fit = track::joint_fit(own.connector, other.connector);
                if (fit.gap > join_gap || fit.kink > join_kink) continue;
                const ObjectKey other_key{track_key, other.object};
                auto* neighbour = world->find(other_key);
                const auto* back = neighbour ? track::joint_of(static_cast<const scene::Object&>(*neighbour), other.index) : nullptr;
                if (!neighbour || (back && back->joined())) continue;
                world->touch(other_key);
                if (track::join(*object, own.index, *neighbour, other.index)) ++laid.joints;
                break;
            }
        }
    }
    laid.object = key;
    if (commit) {
        world->commit(name);
        world->choose(std::span(&*key, 1));
    }
    return laid;
}

TrackLaid TrackAids::lay_beside(const BesidePlan& plan, const std::string& name) {
    TrackLaid laid;
    auto* world = frame_.world;
    if (!world || !world->active()) laid.error = tr("the live world is off: open the project whose built route the game shows");
    else if (world->stepping()) laid.error = tr("a gesture is under way in the editor: try again");
    else if (!plan.ok()) laid.error = plan.error.empty() ? std::string(tr("There is no track there.")) : plan.error;
    if (!laid.error.empty()) return laid;
    return lay(plan.made, name, true);
}

TrackLaid TrackAids::lay_curve(const CurvePlan& plan, const std::string& name) {
    TrackLaid laid;
    auto* world = frame_.world;
    if (!world || !world->active()) laid.error = tr("the live world is off: open the project whose built route the game shows");
    else if (world->stepping()) laid.error = tr("a gesture is under way in the editor: try again");
    else if (!plan.ok()) laid.error = plan.error.empty() ? std::string(tr("No curve of this radius fits between the straights.")) : plan.error;
    if (!laid.error.empty()) return laid;
    std::vector<const CurvePlan*> curves{&plan};
    for (const auto& beside : plan.beside) curves.push_back(&beside);
    std::vector<std::pair<const StraightEnd*, double>> changes;
    for (const auto* curve : curves) {
        changes.emplace_back(&curve->first, curve->change_first);
        changes.emplace_back(&curve->second, curve->change_second);
    }
    // The straights as the plan found them: there, their ends free.
    for (const auto& [end, change] : changes) {
        const auto* object = world->find({SceneKey::track_scene(), end->object});
        const auto* joint = object ? track::joint_of(static_cast<const scene::Object&>(*object), end->connector) : nullptr;
        if (!object || (joint && joint->joined())) {
            laid.error = tr("the connector to join is not there or not free");
            return laid;
        }
    }
    for (const auto& [end, change] : changes) {
        if (change >= 0.0) continue;
        if (!shorten(*world, *end, -change)) {
            world->cancel();
            laid.error = tr("No curve of this radius fits between the straights.");
            return laid;
        }
    }
    std::size_t joints = 0;
    std::vector<ObjectKey> made;
    std::size_t own = 0; // the first curve's
    for (const auto* curve : curves) {
        laid = lay(curve->made, name, false);
        joints += laid.joints;
        if (!laid.error.empty() || !laid.object) {
            world->cancel();
            return laid;
        }
        const auto key = *laid.object;
        made.push_back(key);
        if (!curve->in_parts || track::alignment_parts(track::plan_alignment(curve->made.points)).size() < 2) continue;
        auto parts = take_apart(*world, key);
        if (!parts.error.empty()) {
            world->cancel();
            laid.error = parts.error;
            return laid;
        }
        made.insert(made.end(), parts.objects.begin() + 1, parts.objects.end());
        if (own == 0) own = made.size();
    }
    laid.object = made.front();
    laid.joints = joints;
    laid.more.assign(made.begin() + 1, made.end());
    world->commit(name);
    curve_laid_.assign(made.begin(), made.begin() + static_cast<std::ptrdiff_t>((std::max)(own, std::size_t{1})));
    world->choose(made);
    return laid;
}

void TrackAids::place_shown() {
    if (aid_ == TrackAid::beside) {
        if (!beside_start_ || !beside_end_) return;
        const auto plan = beside_plan(*beside_end_);
        const auto laid = lay_beside(plan, tr("Track beside"));
        last_result_ = !laid.error.empty() ? laid.error : trf("Laid %.1f m of track, joints made: %zu.", plan.length, laid.joints);
        if (laid.error.empty()) reset(TrackAid::beside);
    } else if (aid_ == TrackAid::curve) {
        if (!curve_first_ || !curve_second_) return;
        const auto plan = curve_plan(*curve_second_);
        const auto laid = lay_curve(plan, tr("Curve between straights"));
        last_result_ = !laid.error.empty() ? laid.error : trf("Laid a curve of %.1f m, joints made: %zu.", plan.length, laid.joints);
        if (laid.error.empty()) reset(TrackAid::curve);
    }
}

const BesidePlan& TrackAids::beside_plan(const double to) {
    char text[160];
    std::snprintf(text, sizeof text, "%lld %.3f %d %llu", static_cast<long long>(std::llround(to * 100.0)), beside_settings.gap, beside_settings.left ? 1 : 0,
                  static_cast<unsigned long long>(seen_));
    if (beside_key_ != text) {
        beside_key_ = text;
        const auto* scene = track_scene();
        beside_shown_ = scene ? plan_beside(*scene, frame_.world->track_pieces(), beside_run_, 0.0, to, beside_settings) : BesidePlan{};
    }
    return beside_shown_;
}

const CurvePlan& TrackAids::curve_plan(const track::TrackPlaceFound& second) {
    const auto settings = curve_now();
    char text[256];
    std::snprintf(text, sizeof text, "%u %u %lld %u %u %lld %.3f %.3f %.3f %.1f %.2f %d %d %.4f %llu", static_cast<unsigned>(curve_first_ ? curve_first_->track : 0),
                  static_cast<unsigned>(curve_first_ ? curve_first_->path : 0),
                  static_cast<long long>(std::llround((curve_first_ ? curve_first_->distance : 0.0) * 100.0)), static_cast<unsigned>(second.track),
                  static_cast<unsigned>(second.path), static_cast<long long>(std::llround(second.distance * 100.0)), settings.radius, settings.transition,
                  settings.transition_out.value_or(-1.0), settings.vertical_radius, settings.cant, settings.in_parts ? 1 : 0, static_cast<int>(settings.second),
                  settings.second_gap, static_cast<unsigned long long>(seen_));
    if (curve_key_ != text) {
        curve_key_ = text;
        const auto* scene = track_scene();
        curve_shown_ = scene && curve_first_ ? plan_curve(*scene, frame_.world->track_pieces(), *curve_first_, second, settings, &index_) : CurvePlan{};
    }
    return curve_shown_;
}

// The Track window's part

void TrackAids::ui() {
    if (!frame_.world || !frame_.world->active()) return;
    // The Track tool's mode chosen: the aid put down.
    if (tools_.mode != seen_mode_) {
        seen_mode_ = tools_.mode;
        if (aid_ != TrackAid::none) arm(TrackAid::none);
    }
    const std::pair<const char*, TrackAid> aids[] = {{tr("Ruler"), TrackAid::ruler},
                                                     {tr("Track beside"), TrackAid::beside},
                                                     {tr("Curve between straights"), TrackAid::curve}};
    // They work in the picture: with the Track tool chosen.
    ImGui::BeginDisabled(frame_.tool != Tool::track);
    bool first = true;
    for (const auto& [label, which] : aids) {
        if (!first) ui::same_line_for(label);
        first = false;
        const bool on = aid_ == which;
        if (ui::look::button(ui::look::Icon::none, label, {.selected = on})) arm(on ? TrackAid::none : which);
    }
    ImGui::EndDisabled();
    if (aid_ == TrackAid::none) return;
    const auto buttons = [&](const bool ready) {
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button(tr("Place (Enter)"))) place_shown();
        ImGui::EndDisabled();
        ui::same_line_for(tr("Start over (Esc)"));
        if (ImGui::Button(tr("Start over (Esc)"))) reset(aid_);
    };
    if (aid_ == TrackAid::ruler) {
        if (!ruler_a_) ui::wrapped_hint(tr("Click the first point: it lands on the track's ends, curves and corners."));
        else if (!ruler_b_) ui::wrapped_hint(tr("Click the second point."));
        if (ruler_result_) {
            const auto& m = *ruler_result_;
            ui::wrapped_text(trf("In plan: %.2f m", m.plan).c_str());
            if (m.along) ui::wrapped_text(trf("Along the track: %.2f m", *m.along).c_str());
            ui::wrapped_text(trf("Rise: %+.2f m (%.1f per mille)", m.rise, m.grade).c_str());
        }
    } else if (aid_ == TrackAid::beside) {
        double_row(tr("Spacing, m"), "##beside_gap", beside_settings.gap, 0.1, 1.0, "%.2f");
        beside_settings.gap = std::clamp(beside_settings.gap, beside_least_gap, beside_most_gap);
        const char* sides[] = {tr("On the left"), tr("On the right")};
        for (int i = 0; i < 2; ++i) {
            if (i > 0) ui::same_line_for(sides[i]);
            const bool on = beside_settings.left == (i == 0);
            if (ui::look::button(ui::look::Icon::none, sides[i], {.selected = on})) beside_settings.left = i == 0;
        }
        if (!beside_start_) ui::wrapped_hint(tr("Click the start on the track."));
        else if (!beside_end_) ui::wrapped_hint(tr("Click the end on the track."));
        if (beside_start_ && beside_end_) {
            const auto& plan = beside_plan(*beside_end_);
            if (!plan.ok()) ui::wrapped_text(plan.error.c_str());
            else if (plan.sharpest > 0.0) ui::wrapped_text(trf("New track: %.1f m, radius from %.0f m", plan.length, plan.sharpest).c_str());
            else ui::wrapped_text(trf("New track: %.1f m, straight", plan.length).c_str());
            buttons(plan.ok());
        }
    } else {
        curve_ui();
        if (curve_first_ && curve_second_) buttons(curve_plan(*curve_second_).ok());
        else if (!curve_laid_.empty() && std::all_of(curve_laid_.begin(), curve_laid_.end(), [&](const ObjectKey& key) { return frame_.world->find(key); })) {
            if (ImGui::Button(tr("A track beside this curve"))) beside_of(curve_laid_);
        }
    }
    if (!last_result_.empty()) ui::wrapped_hint(last_result_.c_str());
}

void TrackAids::curve_ui() {
    auto& set = curve_settings;
    double_row(tr("Radius, m"), "##curve_radius", set.radius, 10.0, 100.0, "%.0f");
    if (double_row(tr("Transition curves, m"), "##curve_transition", set.transition, 5.0, 20.0, "%.0f")) set.transition_out.reset();
    double_row(tr("Cant, mm"), "##curve_cant", set.cant, 5.0, 20.0, "%.0f");
    set.radius = std::clamp(set.radius, curve_least_radius, curve_most_radius);
    set.transition = std::clamp(set.transition, 0.0, curve_most_transition);
    set.cant = std::clamp(set.cant, 0.0, curve_most_cant);
    // What the project's checks would say of the cant.
    if (set.cant > 0.0) {
        const auto* project = frame_.world->project();
        const project::TrackLimits limits = project ? project->track_limits : project::TrackLimits{};
        const double shortest = (std::min)(set.transition, set.transition_out.value_or(set.transition));
        const double run_out = shortest > 0.0 ? set.cant / shortest : 0.0;
        if (set.cant > limits.max_cant + 1e-9) ui::look::note(ui::look::Icon::warning, trf("Over the project's limit, %.0f mm", limits.max_cant).c_str());
        if (!(run_out > 0.0)) ui::look::note(ui::look::Icon::warning, tr("Without transitions the cant jumps"));
        else if (run_out > limits.max_cant_ramp + 1e-9)
            ui::look::note(ui::look::Icon::warning,
                           trf("Runs out at %.1f mm per metre: transitions from %.0f m are needed", run_out, std::ceil(set.cant / limits.max_cant_ramp)).c_str());
        else ui::look::hint(trf("Runs out at %.2f mm per metre", run_out).c_str());
    }
    ui::wrapped_checkbox(tr("Lay it in parts: straight, transition, arc"), &set.in_parts);
    if (!curve_first_) ui::wrapped_hint(tr("Click the first straight."));
    else if (!curve_second_) ui::wrapped_hint(tr("Click the second straight."));
    if (!curve_first_ || !curve_second_) return;
    const auto plan = curve_plan(*curve_second_);
    // The tracks beside both straights, when there are.
    if (plan.beside_left || plan.beside_right || (set.second != SecondTrack::none && !plan.made.tracks)) {
        ui::look::form_wide(tr("The second track"));
        const std::pair<const char*, SecondTrack> choices[] = {{tr("Not laid"), SecondTrack::none}, {tr("On the left"), SecondTrack::left}, {tr("On the right"), SecondTrack::right}};
        bool first = true;
        for (const auto& [label, which] : choices) {
            const auto& there = which == SecondTrack::left ? plan.beside_left : plan.beside_right;
            if (which != SecondTrack::none && !there && set.second != which) continue;
            if (!first) ui::same_line_for(label);
            first = false;
            if (ui::look::button(ui::look::Icon::none, label, {.selected = set.second == which})) set.second = which;
        }
        const auto& there = set.second == SecondTrack::left ? plan.beside_left : plan.beside_right;
        if (set.second != SecondTrack::none && there) {
            double gap = set.second_gap > 0.0 ? set.second_gap : *there;
            if (double_row(tr("Between the tracks in the curve, m"), "##curve_gap", gap, 0.1, 0.5, "%.2f"))
                set.second_gap = std::abs(gap - *there) < 5e-3 ? 0.0 : std::clamp(gap, beside_least_gap, beside_most_gap);
        }
    }
    if (!plan.ok()) {
        ui::look::note(ui::look::Icon::warning, plan.error.c_str());
        return;
    }
    if (plan.made.tracks) ui::wrapped_text(trf("A line of tracks: %zu", plan.made.tracks->tracks.size()).c_str());
    ui::wrapped_text(trf("Turn %.2f degrees, curve %.1f m", std::abs(plan.turn), plan.length).c_str());
    ui::wrapped_text(trf("Straight 1: %+.2f m, straight 2: %+.2f m", plan.change_first, plan.change_second).c_str());
    if (!plan.beside.empty()) {
        const auto& p = plan.beside.front().made.points[1];
        ui::wrapped_text(trf("The second track: radius %.1f m, transitions %.1f and %.1f m", p.radius, p.transition_in, p.transition_out).c_str());
    }
}

// The Edit picture's part

std::optional<ImVec2> TrackAids::on_screen(const glm::dvec3& route, const ImVec2 pos, const ImVec2 size) const {
    const auto& camera = frame_.frame->edit_camera;
    const auto origin = route_metres(camera.origin);
    const glm::vec3 p(route - origin);
    const glm::mat4 projection = glm::perspective(camera.fov, camera.aspect, 0.05f, 10000.0f);
    const glm::vec4 clip = projection * camera.view * glm::vec4(p, 1.0f);
    if (clip.w <= 0.05f) return std::nullopt;
    const float x = clip.x / clip.w, y = clip.y / clip.w;
    if (std::abs(x) > 4.0f || std::abs(y) > 4.0f) return std::nullopt;
    return ImVec2{pos.x + (x + 1.0f) * 0.5f * size.x, pos.y + (1.0f - y) * 0.5f * size.y};
}

void TrackAids::line_in_picture(const std::vector<glm::dvec3>& line, const ImVec2 pos, const ImVec2 size, const ImU32 colour, const float width) const {
    auto* list = ImGui::GetWindowDrawList();
    std::optional<ImVec2> last;
    for (const auto& point : line) {
        const auto p = on_screen(point, pos, size);
        if (p && last) list->AddLine(*last, *p, colour, width);
        last = p;
    }
}

void TrackAids::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    has_mouse_ = false;
    cursor_.reset();
    const bool on = armed() && frame_.world && frame_.world->active() && frame_.frame && frame_.frame->edit_camera.valid && size.x > 0.0f && size.y > 0.0f;
    if (!on) return;
    refresh();
    const auto& io = ImGui::GetIO();
    if (hovered && frame_.bridge && frame_.bridge->ground_under) {
        const float x = (io.MousePos.x - pos.x) / size.x, y = (io.MousePos.y - pos.y) / size.y;
        if (x >= 0.0f && y >= 0.0f && x <= 1.0f && y <= 1.0f)
            if (const auto hit = frame_.bridge->ground_under(x, y)) cursor_ = route_metres(hit->place);
    }
    double metres_per_pixel = 0.0;
    if (cursor_) {
        const auto& camera = frame_.frame->edit_camera;
        const auto eye = route_metres(camera.origin) + glm::dvec3(camera.eye);
        metres_per_pixel = glm::length(*cursor_ - eye) * 2.0 * std::tan(camera.fov * 0.5) / size.y;
    }
    // Alt is the view's.
    const bool clicked = hovered && !io.KeyAlt && cursor_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (aid_ == TrackAid::ruler) ruler_in_picture(pos, size, clicked, metres_per_pixel);
    else if (aid_ == TrackAid::beside) beside_in_picture(pos, size, clicked, metres_per_pixel);
    else curve_in_picture(pos, size, clicked, metres_per_pixel);
    has_mouse_ = hovered;
}

void TrackAids::ruler_in_picture(const ImVec2 pos, const ImVec2 size, const bool clicked, const double metres_per_pixel) {
    const auto& io = ImGui::GetIO();
    auto* list = ImGui::GetWindowDrawList();
    // Ctrl held: the place itself (as the magnet's).
    const double reach = io.KeyCtrl ? 0.0 : std::clamp(12.0 * metres_per_pixel, 0.3, 30.0);
    std::optional<RulerPoint> hover;
    if (cursor_) hover = ruler_point(marks_, index_, *cursor_, reach);
    // The track's points round the cursor.
    if (cursor_) {
        std::size_t shown = 0;
        for (const auto& mark : marks_.marks) {
            if (std::abs(mark.at.x - cursor_->x) > marks_within || std::abs(mark.at.z - cursor_->z) > marks_within) continue;
            const auto p = on_screen(mark.at, pos, size);
            if (!p) continue;
            if (mark.snap == RulerSnap::corner) list->AddRect({p->x - 4.0f, p->y - 4.0f}, {p->x + 4.0f, p->y + 4.0f}, colour_mark, 0.0f, 0, 1.5f);
            else if (mark.snap == RulerSnap::curve) list->AddNgon(*p, 5.0f, colour_mark, 4, 1.5f);
            else list->AddCircle(*p, 4.0f, colour_mark, 0, 1.5f);
            if (++shown >= marks_most) break;
        }
    }
    const auto dot = [&](const RulerPoint& point, const ImU32 colour) {
        const auto p = on_screen(point.at, pos, size);
        if (!p) return;
        list->AddCircleFilled(*p, 4.5f, colour);
        if (point.snap != RulerSnap::ground) list->AddCircle(*p, 9.0f, colour_good, 0, 2.0f);
    };
    const RulerPoint* second = ruler_b_ ? &*ruler_b_ : ruler_a_ && hover ? &*hover : nullptr;
    if (ruler_a_ && second) {
        const auto a = on_screen(ruler_a_->at, pos, size), b = on_screen(second->at, pos, size);
        if (a && b) {
            list->AddLine(*a, *b, IM_COL32(0, 0, 0, 160), 4.0f);
            list->AddLine(*a, *b, colour_ruler, 2.0f);
        }
        const auto m = ruler_result_ ? *ruler_result_ : measure(ruler_a_->at, second->at);
        std::string text = trf("%.2f m", m.plan);
        if (m.along) text += "\n" + trf("Along the track: %.2f m", *m.along);
        if (std::abs(m.rise) >= 0.005) text += "\n" + trf("Rise: %+.2f m (%.1f per mille)", m.rise, m.grade);
        if (ruler_b_ && a && b) label_at(list, {(a->x + b->x) * 0.5f - 16.0f, (a->y + b->y) * 0.5f - 16.0f}, text);
        else if (!ruler_b_) label_at(list, io.MousePos, text);
    }
    if (ruler_a_) dot(*ruler_a_, colour_ruler);
    if (ruler_b_) dot(*ruler_b_, colour_ruler);
    if (hover) dot(*hover, colour_new);
    if (!clicked || !hover) return;
    if (!ruler_a_ || ruler_b_) {
        ruler_a_ = hover;
        ruler_b_.reset();
        ruler_result_.reset();
    } else {
        ruler_b_ = hover;
        ruler_result_ = measured(*ruler_a_, *ruler_b_);
    }
}

void TrackAids::beside_in_picture(const ImVec2 pos, const ImVec2 size, const bool clicked, const double metres_per_pixel) {
    const auto& io = ImGui::GetIO();
    auto* list = ImGui::GetWindowDrawList();
    const auto* scene = track_scene();
    if (!scene) return;
    const double reach = std::clamp(12.0 * metres_per_pixel, 2.0, row_track_reach);
    if (!beside_start_) {
        const auto hover = cursor_ ? track::nearest_track_place(index_, *cursor_, reach) : std::nullopt;
        if (hover)
            if (const auto p = on_screen(hover->pose.position, pos, size)) list->AddCircle(*p, 8.0f, colour_good, 0, 2.5f);
        if (clicked && hover) {
            beside_start_ = track::TrackSpot{hover->track, hover->path, hover->distance};
            beside_run_ = track_run(*scene, frame_.world->track_pieces(), *beside_start_);
            beside_end_.reset();
            beside_key_.clear();
            last_result_.clear();
        }
        return;
    }
    // The run's place under the cursor.
    std::optional<double> under;
    if (cursor_)
        if (const auto near = beside_run_.nearest({cursor_->x, cursor_->z}); near && near->second <= reach) under = near->first;
    const auto end = beside_end_ ? beside_end_ : under;
    if (const auto p = on_screen(beside_run_.at(0.0).position, pos, size)) list->AddCircleFilled(*p, 5.0f, colour_good);
    if (end) {
        const auto& plan = beside_plan(*end);
        line_in_picture(run_line(beside_run_, 0.0, *end), pos, size, colour_mark, 2.0f);
        line_in_picture(plan.line, pos, size, plan.ok() ? colour_new : colour_bad, 3.0f);
        if (const auto p = on_screen(beside_run_.at(*end).position, pos, size)) list->AddCircleFilled(*p, 5.0f, colour_good);
        if (cursor_) label_at(list, io.MousePos, plan.ok() ? trf("%.1f m", plan.length) : std::string(tr("Cannot be made: see the Track window")));
    }
    if (under && beside_end_)
        if (const auto p = on_screen(beside_run_.at(*under).position, pos, size)) list->AddCircle(*p, 8.0f, colour_good, 0, 2.0f);
    if (clicked && under) {
        beside_end_ = under;
        last_result_.clear();
    }
}

void TrackAids::curve_in_picture(const ImVec2 pos, const ImVec2 size, const bool clicked, const double metres_per_pixel) {
    const auto& io = ImGui::GetIO();
    auto* list = ImGui::GetWindowDrawList();
    if (!track_scene()) return;
    const double reach = std::clamp(12.0 * metres_per_pixel, 2.0, row_track_reach);
    const auto hover = cursor_ ? track::nearest_track_place(index_, *cursor_, reach) : std::nullopt;
    const bool straight = hover && std::abs(hover->pose.curvature) < 1e-9;
    if (hover)
        if (const auto p = on_screen(hover->pose.position, pos, size)) list->AddCircle(*p, 8.0f, straight ? colour_good : colour_bad, 0, 2.5f);
    if (curve_first_)
        if (const auto p = on_screen(curve_first_->pose.position, pos, size)) list->AddCircleFilled(*p, 5.0f, colour_good);
    if (curve_second_)
        if (const auto p = on_screen(curve_second_->pose.position, pos, size)) list->AddCircleFilled(*p, 5.0f, colour_good);
    // The curve as it would be with the straight under the cursor the second.
    const bool another = curve_first_ && straight && (hover->track != curve_first_->track || hover->path != curve_first_->path);
    const auto second = curve_second_ ? curve_second_ : another ? hover : std::nullopt;
    std::string text;
    if (hover && !straight) text = tr("Not a straight");
    if (curve_first_ && second) {
        const auto& plan = curve_plan(*second);
        if (plan.ok()) {
            line_in_picture(plan.line, pos, size, colour_new, plan.made.tracks ? 1.0f : 3.0f);
            for (const auto& line : plan.more_lines) line_in_picture(line, pos, size, colour_new, 3.0f);
            // Its tangents to the corner.
            const auto corner = on_screen(plan.corner, pos, size);
            if (corner && !plan.line.empty()) {
                for (const auto& end : {plan.line.front(), plan.line.back()})
                    if (const auto p = on_screen(end, pos, size)) list->AddLine(*p, *corner, IM_COL32(255, 255, 255, 110), 1.0f);
                list->AddRect({corner->x - 4.0f, corner->y - 4.0f}, {corner->x + 4.0f, corner->y + 4.0f}, colour_ruler, 0.0f, 0, 1.5f);
            }
            if (text.empty()) text = trf("%.1f m", plan.length);
        } else if (text.empty()) {
            text = tr("Cannot be made: see the Track window");
        }
    }
    if (cursor_) label_at(list, io.MousePos, text);
    if (!clicked || !hover || !straight) return;
    if (!curve_first_ || curve_second_) {
        curve_first_ = hover;
        curve_second_.reset();
    } else {
        curve_second_ = hover;
    }
    curve_key_.clear();
    last_result_.clear();
}

// The settings and MCP

json5::Value TrackAids::settings_json() const {
    return mcp::object_value({{"gap", mcp::number_value(beside_settings.gap)},
                              {"left", mcp::boolean_value(beside_settings.left)},
                              {"radius", mcp::number_value(curve_settings.radius)},
                              {"transition", mcp::number_value(curve_settings.transition)},
                              {"cant", mcp::number_value(curve_settings.cant)},
                              {"in_parts", mcp::boolean_value(curve_settings.in_parts)}});
}

void TrackAids::load_settings(const json5::Value& value) {
    if (!value.is_object()) return;
    beside_settings.gap = std::clamp(number_of(value.find("gap"), beside_settings.gap), beside_least_gap, beside_most_gap);
    beside_settings.left = bool_of(value.find("left"), beside_settings.left);
    curve_settings.radius = std::clamp(number_of(value.find("radius"), curve_settings.radius), curve_least_radius, curve_most_radius);
    curve_settings.transition = std::clamp(number_of(value.find("transition"), curve_settings.transition), 0.0, curve_most_transition);
    curve_settings.cant = std::clamp(number_of(value.find("cant"), curve_settings.cant), 0.0, curve_most_cant);
    curve_settings.in_parts = bool_of(value.find("in_parts"), curve_settings.in_parts);
}

void TrackAids::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto off = [this](const bool changes) -> std::optional<mcp::ToolResult> {
        if (!frame_.world || !frame_.world->active()) return mcp::text_result("the live world is off: open the project whose built route the game shows", true);
        if (changes && frame_.world->stepping()) return mcp::text_result("a gesture is under way in the editor: try again", true);
        return std::nullopt;
    };
    // A route place; its height left out: the ground's there.
    const auto place_from = [this](const json5::Value* value) -> std::optional<glm::dvec3> {
        if (!value || !value->is_object()) return std::nullopt;
        for (const char* needed : {"tile_x", "tile_z", "x", "z"})
            if (const auto* v = value->find(needed); !v || !v->is_number()) return std::nullopt;
        formats::RoutePosition place{static_cast<std::int32_t>(number_of(value->find("tile_x"), 0)),
                                     static_cast<std::int32_t>(number_of(value->find("tile_z"), 0)), number_of(value->find("x"), 0), 0.0,
                                     number_of(value->find("z"), 0)};
        if (const auto* y = value->find("y"); y && y->is_number()) {
            place.y = y->number;
        } else if (frame_.terrain) {
            if (const auto height = frame_.terrain->tiles().height(route_point(place))) place.y = *height;
        } else if (frame_.bridge && frame_.bridge->ground_at) {
            if (const auto hit = frame_.bridge->ground_at(place)) place.y = hit->place.y;
        }
        return route_metres(place);
    };
    const auto key_value = [](const scene::ObjectId id) {
        return mcp::object_value({{"track", mcp::boolean_value(true)}, {"id", mcp::number_value(static_cast<double>(id))}});
    };
    const auto place_schema = typed_schema("object", "A route place {tile_x, tile_z, x, z, y}: x metres east and z north of the tile's centre; "
                                                     "y left out: the ground's height there.");

    endpoint.add_tool({
        .name = "track_measure",
        .title = "Measure between two points",
        .description = "The Track tool's ruler (docs/editor.md, \"Track tools\"): the distance between two route places in plan (m), the "
                       "rise of the second above the first (m), the distance through the air, the grade (per mille) and the heading "
                       "(degrees from north towards east). Each place lands on the track's nearest point within `snap` metres (2 "
                       "unless given, 0: the place itself): a track's end or a joint, a curve's start or end, an alignment's corner "
                       "(its intersection point), else the track's axis; the answer says what each landed on and where. along: the "
                       "metres along the track when both are on one run of it (across the joints, through switches the straighter "
                       "way). Nothing changes. show true: with the Track tool chosen the ruler is taken up and the two points and "
                       "the measure are shown in the Edit picture as after the clicks (a snapshot has them).",
        .input_schema = object_schema({{"from", place_schema},
                                       {"to", place_schema},
                                       {"snap", typed_schema("number", "Metres a place lands within (default 2; 0: none).")},
                                       {"show", typed_schema("boolean", "Shown in the Edit picture (the Track tool chosen).")}},
                                      {"from", "to"}),
        .call =
            [this, off, place_from](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off(false)) return reply(std::move(*refused));
                const auto from = place_from(args.find("from")), to = place_from(args.find("to"));
                if (!from || !to) return reply(mcp::text_result("from, to: each {tile_x, tile_z, x, z}", true));
                const double reach = std::clamp(number_of(args.find("snap"), 2.0), 0.0, 100.0);
                const auto a = ruler_at(*from, reach), b = ruler_at(*to, reach);
                const auto m = measured(a, b);
                const auto point = [](const RulerPoint& p) {
                    auto value = place_value(p.at);
                    mcp::set_member(value, "on", mcp::string_value(snap_name(p.snap)));
                    return value;
                };
                auto value = mcp::object_value({{"plan", mcp::number_value(m.plan)},
                                                {"rise", mcp::number_value(m.rise)},
                                                {"slope", mcp::number_value(m.slope)},
                                                {"grade", mcp::number_value(m.grade)},
                                                {"heading", mcp::number_value(m.heading)},
                                                {"from", point(a)},
                                                {"to", point(b)}});
                if (m.along) mcp::set_member(value, "along", mcp::number_value(*m.along));
                // Shown in the picture when asked, or with the ruler chosen.
                if (bool_of(args.find("show"), false)) {
                    show(TrackAid::ruler, *from, *to, reach);
                } else if (aid_ == TrackAid::ruler) {
                    ruler_a_ = a;
                    ruler_b_ = b;
                    ruler_result_ = m;
                }
                reply(mcp::text_result(json5::write(value, {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "track_beside",
        .title = "A track beside a laid one",
        .description = "Lays a track beside the laid one (docs/editor.md, \"Track tools\"), one step of the undo (\"MCP: ...\"): from the "
                       "place on the track nearest `from` along its run to the place nearest `to` (each within 30 m of the track; "
                       "across the joints, through switches the straighter way), `gap` metres between the axes (4.1 unless given), "
                       "on the left or the right of the way from the first place to the second. The new track is an alignment of "
                       "its own at the laid track's heights, its ends joined to the free ends they meet. Where the run is "
                       "straights and plain curves between them, each curve stays a curve: an arc about the laid one's centre, its "
                       "radius less or more by the gap, its transitions shorter or longer to match (along a transition the spacing "
                       "is off by millimetres); other track (the run starting on a curve, a compound curve, formulas' transitions) "
                       "is fitted with arcs within half a millimetre, 3 cm where the laid track turns at a point (fitted: true). preview true: nothing is laid, the answer "
                       "tells what would be; with the Track tool chosen it is shown in the Edit picture as after the clicks (Enter "
                       "there lays it; the gap and side given become the window's). Answers its object, length, sharpest radius "
                       "(0: straight), how far it is from the exact offset at most (deviation, m), its points and joints.",
        .input_schema = object_schema({{"from", place_schema},
                                       {"to", place_schema},
                                       {"gap", typed_schema("number", "Metres between the axes (default: the window's).")},
                                       {"side", mcp::enum_schema({"left", "right"}, "Of the way from the first place to the second (default: the window's).")},
                                       {"preview", typed_schema("boolean", "Only tell what would be laid.")}},
                                      {"from", "to"}),
        .changes = true,
        .call =
            [this, off, place_from, key_value](const json5::Value& args, const mcp::Reply& reply) {
                const bool preview = bool_of(args.find("preview"), false);
                if (auto refused = off(!preview)) return reply(std::move(*refused));
                const auto from = place_from(args.find("from")), to = place_from(args.find("to"));
                if (!from || !to) return reply(mcp::text_result("from, to: each {tile_x, tile_z, x, z}", true));
                auto settings = beside_settings;
                settings.gap = number_of(args.find("gap"), settings.gap);
                if (settings.gap < beside_least_gap || settings.gap > beside_most_gap) return reply(mcp::text_result("gap: 1 to 100 m", true));
                if (const auto side = string_of(args.find("side")); side == "left") settings.left = true;
                else if (side == "right") settings.left = false;
                else if (!side.empty()) return reply(mcp::text_result("side: left or right", true));
                const auto plan = beside(*from, *to, settings);
                if (!plan.ok()) return reply(mcp::text_result(plan.error, true));
                auto value = mcp::object_value({{"length", mcp::number_value(plan.length)},
                                                {"sharpest_radius", mcp::number_value(plan.sharpest)},
                                                {"deviation", mcp::number_value(plan.deviation)},
                                                {"fitted", mcp::boolean_value(plan.fitted)},
                                                {"points", mcp::number_value(static_cast<double>(plan.made.points.size()))}});
                if (preview) {
                    mcp::set_member(value, "preview", mcp::boolean_value(true));
                    beside_settings = settings;
                    show(TrackAid::beside, *from, *to);
                    return reply(mcp::text_result(json5::write(value, {.strict = true})));
                }
                frame_.world->set_step_prefix("MCP: ");
                const auto laid = lay_beside(plan, tr("Track beside"));
                frame_.world->set_step_prefix({});
                if (!laid.error.empty() || !laid.object) return reply(mcp::text_result(laid.error, true));
                mcp::set_member(value, "object", key_value(laid.object->id));
                mcp::set_member(value, "joints", mcp::number_value(static_cast<double>(laid.joints)));
                reply(mcp::text_result(json5::write(value, {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "track_curve_between",
        .title = "A curve between two straights",
        .description = "Lays a curve between two laid straights (docs/editor.md, \"Track tools\"), one step of the undo (\"MCP: ...\"): "
                       "`first` and `second` are places on the two straights (each within 30 m of its track); the curve turns at "
                       "the corner where their lines cross, an arc of `radius` m with transitions of `transition` m (`transition_out` "
                       "for the one out of the arc, when it differs). Each straight is followed from its place to its free end on "
                       "the corner's side: an end short of the curve is reached by the new track's own straight, a straight too "
                       "long is shortened to the curve's start (a drawn one, an alignment; a library piece or a formula cannot be). "
                       "The new track is one alignment, joined to both straights; its heights run from the one's end to the "
                       "other's. `cant`: the arc's outer rail, mm, run out along the transitions (run_out: mm a metre). in_parts true: "
                       "laid as a track for each part (objects; track_parts tells them). Two lines of as many tracks as far apart get "
                       "one line of tracks between them. beside_left, beside_right: how far the tracks beside both straights are, the "
                       "way from the first to the second; `beside` left or right: they are joined too in the same step, about the same "
                       "centre, `beside_gap` m apart in the curve (as beside the first straight unless given). preview true: nothing is laid; with the Track tool chosen the curve is shown in the Edit picture "
                       "as after the clicks (Enter there lays it; the radius and transitions given become the window's). Answers "
                       "the corner, the turn (degrees, to the right positive), the "
                       "tangents, the curve's and its arc's lengths, each straight's change (m: + lengthened, - shortened), the "
                       "object and its joints.",
        .input_schema = object_schema({{"first", place_schema},
                                       {"second", place_schema},
                                       {"radius", typed_schema("number", "The arc's radius, m (default: the window's).")},
                                       {"transition", typed_schema("number", "The transitions, m (default: the window's).")},
                                       {"transition_out", typed_schema("number", "The transition out of the arc, m (default: as into it).")},
                                       {"cant", typed_schema("number", "mm (default: the window's).")},
                                       {"in_parts", typed_schema("boolean", "A track for each part (default: the window's).")},
                                       {"beside", mcp::enum_schema({"none", "left", "right"}, "The tracks beside both straights joined too (default: none).")},
                                       {"beside_gap", typed_schema("number", "m between them in the curve.")},
                                       {"preview", typed_schema("boolean", "Only tell what would be laid.")}},
                                      {"first", "second"}),
        .changes = true,
        .call =
            [this, off, place_from, key_value](const json5::Value& args, const mcp::Reply& reply) {
                const bool preview = bool_of(args.find("preview"), false);
                if (auto refused = off(!preview)) return reply(std::move(*refused));
                const auto first = place_from(args.find("first")), second = place_from(args.find("second"));
                if (!first || !second) return reply(mcp::text_result("first, second: each {tile_x, tile_z, x, z}", true));
                auto settings = curve_now();
                settings.radius = number_of(args.find("radius"), settings.radius);
                settings.transition = number_of(args.find("transition"), settings.transition);
                if (const auto* out = args.find("transition_out"); out && out->is_number()) settings.transition_out = out->number;
                if (settings.radius < curve_least_radius || settings.radius > curve_most_radius) return reply(mcp::text_result("radius: 10 to 100000 m", true));
                if (settings.transition < 0.0 || settings.transition > curve_most_transition || settings.transition_out.value_or(0.0) < 0.0
                    || settings.transition_out.value_or(0.0) > curve_most_transition)
                    return reply(mcp::text_result("transition, transition_out: 0 to 1000 m", true));
                settings.cant = number_of(args.find("cant"), settings.cant);
                if (settings.cant < 0.0 || settings.cant > curve_most_cant) return reply(mcp::text_result("cant: 0 to 300 mm", true));
                settings.in_parts = bool_of(args.find("in_parts"), settings.in_parts);
                const auto side = string_of(args.find("beside"), "none");
                if (side != "none" && side != "left" && side != "right") return reply(mcp::text_result("beside: none, left or right", true));
                settings.second = side == "left" ? SecondTrack::left : side == "right" ? SecondTrack::right : SecondTrack::none;
                settings.second_gap = number_of(args.find("beside_gap"), 0.0);
                if (settings.second_gap != 0.0 && (settings.second_gap < beside_least_gap || settings.second_gap > beside_most_gap))
                    return reply(mcp::text_result("beside_gap: 1 to 100 m", true));
                const auto plan = curve(*first, *second, settings);
                if (!plan.ok()) return reply(mcp::text_result(plan.error, true));
                auto value = mcp::object_value({{"corner", place_value(plan.corner)},
                                                {"turn", mcp::number_value(plan.turn)},
                                                {"tangent_in", mcp::number_value(plan.tangent_in)},
                                                {"tangent_out", mcp::number_value(plan.tangent_out)},
                                                {"length", mcp::number_value(plan.length)},
                                                {"arc", mcp::number_value(plan.arc)},
                                                {"first_change", mcp::number_value(plan.change_first)},
                                                {"second_change", mcp::number_value(plan.change_second)},
                                                {"cant", mcp::number_value(settings.cant)},
                                                {"run_out", mcp::number_value(plan.run_out)}});
                if (plan.made.tracks) mcp::set_member(value, "tracks", mcp::number_value(static_cast<double>(plan.made.tracks->tracks.size())));
                if (plan.beside_left) mcp::set_member(value, "beside_left", mcp::number_value(*plan.beside_left));
                if (plan.beside_right) mcp::set_member(value, "beside_right", mcp::number_value(*plan.beside_right));
                for (const auto& beside : plan.beside)
                    mcp::set_member(value, "beside",
                                    mcp::object_value({{"radius", mcp::number_value(beside.made.points[1].radius)},
                                                       {"transition", mcp::number_value(beside.made.points[1].transition_in)},
                                                       {"transition_out", mcp::number_value(beside.made.points[1].transition_out)},
                                                       {"first_change", mcp::number_value(beside.change_first)},
                                                       {"second_change", mcp::number_value(beside.change_second)}}));
                if (preview) {
                    mcp::set_member(value, "preview", mcp::boolean_value(true));
                    curve_settings = settings;
                    show(TrackAid::curve, *first, *second);
                    return reply(mcp::text_result(json5::write(value, {.strict = true})));
                }
                frame_.world->set_step_prefix("MCP: ");
                const auto laid = lay_curve(plan, tr("Curve between straights"));
                frame_.world->set_step_prefix({});
                if (!laid.error.empty() || !laid.object) return reply(mcp::text_result(laid.error, true));
                mcp::set_member(value, "object", key_value(laid.object->id));
                if (!laid.more.empty()) {
                    std::vector<json5::Value> objects{key_value(laid.object->id)};
                    for (const auto& key : laid.more) objects.push_back(key_value(key.id));
                    mcp::set_member(value, "objects", mcp::array_value(std::move(objects)));
                }
                mcp::set_member(value, "joints", mcp::number_value(static_cast<double>(laid.joints)));
                reply(mcp::text_result(json5::write(value, {.strict = true})));
            },
    });
}

} // namespace openrts::editor
