// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/bundle.hpp>

#include <openrts/track/drawing.hpp>
#include <openrts/track/formula.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <numbers>

namespace openrts::track {

namespace {

constexpr double pi = std::numbers::pi;
constexpr double grid_step = 0.5;        // m: the samples' longest step
constexpr double fit_tolerance = 0.0005; // m: a fitted arc from the samples
constexpr double fit_heading = 1e-4;     // radians: an arc's end off the sample's
constexpr double fit_max_turn = pi / 4.0;
// An arc whose end is this near its start's line is a straight, its end
// the sample's foot on the line (the chain stays tangent, the plan's sums
// of tangents exact).
constexpr double fit_straight = 1e-5; // m
// Past this an arc is no arc for the plan (its tangents' sums lose their
// millimetre to rounding): a shorter one, or a straight.
constexpr double fit_max_radius = 1e6; // m
constexpr double profile_tolerance = 0.001; // m
constexpr double end_room = 0.5;            // m: a crossover from the line's ends
constexpr double kink_limit = 0.01 * pi / 180.0; // the joints' limit (network.hpp)

std::string number(const double value, const int decimals) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    return buffer;
}

glm::dvec3 right3(const double heading) { return {std::cos(heading), 0.0, -std::sin(heading)}; }

double heading_of(const glm::dvec2& v) { return std::atan2(v.x, v.y); }

glm::dvec2 ahead2(const double heading) { return {std::sin(heading), std::cos(heading)}; }

glm::dvec2 right2(const double heading) { return {std::cos(heading), -std::sin(heading)}; }

// A transform held by the axis's pose functions (scene's Transform is not
// copied).
std::shared_ptr<scene::Transform> transform_copy(const scene::Transform& t) {
    auto copy = std::make_shared<scene::Transform>();
    copy->position = t.position;
    copy->rotation = t.rotation;
    copy->scale = t.scale;
    return copy;
}

template <typename T>
void put(std::string& key, const T& value) {
    key.append(reinterpret_cast<const char*>(&value), sizeof(T));
}

void put_text(std::string& key, const std::string& text) {
    put(key, text.size());
    key += text;
}

} // namespace

BundleFields bundle_fields(const TrackBundle& bundle) { return {bundle.axis, bundle.tracks, bundle.spacing, bundle.crossovers}; }

void set_bundle_fields(TrackBundle& bundle, const BundleFields& fields) {
    bundle.axis = fields.axis;
    bundle.tracks = fields.tracks;
    bundle.spacing = fields.spacing;
    bundle.crossovers = fields.crossovers;
}

std::optional<BundleAxisLine> bundle_axis(const scene::Object& object) {
    const auto transform = transform_copy(object.transform());
    if (const auto* alignment = object.get<TrackAlignment>()) {
        if (alignment->points.size() < 2) return std::nullopt;
        auto shape = std::make_shared<const AlignmentShape>(*alignment);
        if (!(shape->plan.length > 0.0)) return std::nullopt;
        BundleAxisLine line;
        line.length = shape->plan.length;
        for (const auto& e : shape->plan.elements) {
            line.breaks.push_back(e.chainage);
            line.breaks.push_back(e.chainage + e.element.length);
        }
        line.pose = [shape, transform](const double s) { return alignment_pose(*shape, *transform, s); };
        return line;
    }
    if (const auto* formula = object.get<TrackFormula>()) {
        auto shape = formula_shape(*formula);
        if (!shape->ok()) return std::nullopt;
        BundleAxisLine line;
        line.length = shape->length();
        line.breaks = shape->breaks();
        line.pose = [shape, transform](const double s) { return formula_pose(*shape, *transform, s); };
        return line;
    }
    return std::nullopt;
}

std::optional<CrossoverGeometry> crossover_geometry(const TrackPieceDefinition& piece) {
    // Its straight paths along its z, by their x.
    struct Line {
        double x = 0.0, from = 0.0, to = 0.0;
    };
    std::vector<Line> lines;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> others; // the other paths' connectors
    for (const auto& path : piece.paths) {
        bool straight = !path.elements.empty();
        double length = 0.0;
        for (const auto& e : path.elements) {
            straight = straight && e.kind == ElementKind::straight && std::abs(e.skew) < 1e-6f;
            length += e.length;
        }
        const double heading = std::remainder(static_cast<double>(path.heading), 360.0);
        const bool along = std::abs(heading) < 1e-3, back = std::abs(std::abs(heading) - 180.0) < 1e-3;
        if (!straight || !(along || back)) {
            others.emplace_back(path.from, path.to);
            continue;
        }
        const double z0 = path.start.z, z1 = along ? z0 + length : z0 - length;
        const double x = path.start.x;
        auto it = std::find_if(lines.begin(), lines.end(), [&](const Line& l) { return std::abs(l.x - x) < 0.01; });
        if (it == lines.end()) {
            lines.push_back({x, std::min(z0, z1), std::max(z0, z1)});
        } else {
            it->from = std::min(it->from, std::min(z0, z1));
            it->to = std::max(it->to, std::max(z0, z1));
        }
    }
    if (lines.size() != 2 || others.empty()) return std::nullopt;
    std::sort(lines.begin(), lines.end(), [](const Line& a, const Line& b) { return a.x < b.x; });
    if (std::abs(lines[0].from - lines[1].from) > 0.01 || std::abs(lines[0].to - lines[1].to) > 0.01) return std::nullopt;
    CrossoverGeometry g;
    g.left = lines[0].x;
    g.right = lines[1].x;
    g.start = lines[0].from;
    g.length = lines[0].to - lines[0].from;
    if (!(g.length > 0.1) || !(g.spacing() > 0.5)) return std::nullopt;
    const glm::dvec2 ends[4] = {{g.left, g.start}, {g.left, g.start + g.length}, {g.right, g.start}, {g.right, g.start + g.length}};
    for (int i = 0; i < 4; ++i) {
        bool found = false;
        for (std::uint32_t c = 0; c < piece.connectors.size(); ++c) {
            const auto& p = piece.connectors[c].position;
            if (glm::length(glm::dvec2(p.x, p.z) - ends[i]) < 0.01) {
                g.connectors[i] = c;
                found = true;
                break;
            }
        }
        if (!found) return std::nullopt;
    }
    // A path from the one line to the other.
    const auto line_of = [&](const std::uint32_t c) { return c == g.connectors[0] || c == g.connectors[1] ? 0 : c == g.connectors[2] || c == g.connectors[3] ? 1 : -1; };
    const bool across = std::any_of(others.begin(), others.end(), [&](const auto& p) {
        const int a = line_of(p.first), b = line_of(p.second);
        return a >= 0 && b >= 0 && a != b;
    });
    if (!across) return std::nullopt;
    return g;
}

std::optional<TurnoutGeometry> turnout_geometry(const TrackPieceDefinition& piece) {
    if (piece.paths.size() != 2 || piece.connectors.size() != 3) return std::nullopt;
    const auto straight = [](const PiecePath& path) {
        if (path.elements.empty()) return false;
        for (const auto& e : path.elements)
            if (e.kind != ElementKind::straight || std::abs(e.skew) > 1e-6f) return false;
        return true;
    };
    const auto& a = piece.paths[0];
    const auto& b = piece.paths[1];
    // One toe: both paths start there along one heading.
    if (a.from != b.from || glm::length(a.start - b.start) > 0.01f || std::abs(wrap_angle((a.heading - b.heading) * pi / 180.0)) > 1e-4)
        return std::nullopt;
    std::size_t main = straight(a) ? 0 : 1;
    if (piece.main_route && *piece.main_route < 2 && straight(piece.paths[*piece.main_route])) main = *piece.main_route;
    const auto& m = piece.paths[main];
    const auto& d = piece.paths[1 - main];
    if (!straight(m) || m.to == d.to || m.to == m.from || d.to == d.from) return std::nullopt;
    TurnoutGeometry g;
    g.toe = m.from;
    g.straight = m.to;
    g.diverging = d.to;
    g.toe_at = {m.start.x, m.start.y, m.start.z};
    g.forward = m.heading * pi / 180.0;
    g.length = path_length(m);
    const auto end = path_pose(d, path_length(d));
    const glm::dvec2 from_toe = end.position - glm::dvec2(m.start.x, m.start.z);
    g.along = glm::dot(from_toe, ahead(g.forward));
    g.side = glm::dot(from_toe, right(g.forward));
    g.angle = wrap_angle(end.heading - g.forward);
    // Leaving to one side, turned that way, within 45 degrees.
    if (!(g.along > 0.0) || std::abs(g.side) < 0.01 || std::abs(g.angle) < 1e-4 || std::abs(g.angle) > pi / 4.0 || g.side * g.angle < 0.0)
        return std::nullopt;
    return g;
}

std::optional<double> turnout_crossover_length(const TurnoutGeometry& turnout, const double gap) {
    // The diverging ends aside |side| each; the straight between them
    // covers the rest of the gap at the turnout's angle.
    const double between = gap - 2.0 * std::abs(turnout.side);
    if (between < -1e-6) return std::nullopt;
    return 2.0 * turnout.along + std::max(between, 0.0) / std::tan(std::abs(turnout.angle));
}

std::string bundle_issue_message(const BundleIssue& issue) {
    std::string out;
    std::size_t next = 0;
    for (std::size_t i = 0; i < issue.message.size(); ++i) {
        if (issue.message.compare(i, 2, "%s") == 0) {
            out += next < issue.arguments.size() ? issue.arguments[next++] : std::string();
            ++i;
            continue;
        }
        out += issue.message[i];
    }
    return out;
}

Connector BundleRun::start() const {
    if (samples.empty()) return {};
    const auto& s = samples.front();
    return {s.position, wrap_angle(s.heading + pi), -s.grade, s.cant, -s.curvature};
}

Connector BundleRun::end() const {
    if (samples.empty()) return {};
    const auto& s = samples.back();
    return {s.position, s.heading, s.grade, s.cant, s.curvature};
}

BundleShape::BundleShape(const BundleAxisLine& axis, const BundleFields& bundle, const PieceSource& pieces) : axis_(axis) {
    length_ = axis.length;
    axis_kind_ = bundle.axis;
    tracks_ = bundle.tracks.size();
    if (tracks_ < 2 || tracks_ > bundle_max_tracks) {
        issues_.push_back({"a line has from 2 to 4 tracks, this one %s", {std::to_string(tracks_)}});
        tracks_ = 0;
        return;
    }
    if (!(length_ > 0.0) || !axis_.pose) return;
    for (const auto& t : bundle.tracks) cants_.push_back(t.cant);
    if (axis_kind_ != BundleAxis::middle && static_cast<std::size_t>(axis_kind_) >= tracks_) {
        issues_.push_back({"the axis is track %s, the line has %s: its middle taken",
                           {std::to_string(static_cast<int>(axis_kind_) + 1), std::to_string(tracks_)}});
        axis_kind_ = BundleAxis::middle;
    }

    // The gaps: the points' in order of chainage, each reached over its
    // length before it.
    auto points = bundle.spacing;
    std::stable_sort(points.begin(), points.end(), [](const BundleSpacing& a, const BundleSpacing& b) { return a.chainage < b.chainage; });
    if (points.empty()) points.push_back({});
    const auto gap_of = [](const BundleSpacing& p, const std::uint32_t g) { return g == 0 ? p.gap_1 : g == 1 ? p.gap_2 : p.gap_3; };
    constexpr double far = std::numeric_limits<double>::infinity();
    for (std::size_t k = 1; k < points.size(); ++k) {
        const auto& p = points[k];
        bool changes = false;
        for (std::uint32_t g = 0; g + 1 < tracks_; ++g) changes = changes || std::abs(gap_of(p, g) - gap_of(points[k - 1], g)) > 1e-9;
        if (changes && p.length > 0.0 && p.chainage - p.length < points[k - 1].chainage - 1e-9)
            issues_.push_back({"the change of spacing to %s m is longer than the room before it: over %s m",
                               {number(p.chainage, 1), number(p.chainage - points[k - 1].chainage, 1)}, p.chainage});
    }
    for (std::uint32_t g = 0; g + 1 < tracks_; ++g) {
        auto& list = gaps_[g];
        double from = -far;
        double now = gap_of(points[0], g);
        for (std::size_t k = 1; k < points.size(); ++k) {
            const auto& p = points[k];
            const double next = gap_of(p, g);
            const double start = std::max(p.chainage - std::max(p.length, 0.0), points[k - 1].chainage);
            if (std::abs(next - now) > 1e-9) {
                if (p.chainage - start < 1e-9) {
                    issues_.push_back({"the gap between tracks %s jumps at %s m (no length to change over)",
                                       {std::to_string(g + 1) + "-" + std::to_string(g + 2), number(p.chainage, 1)}, p.chainage, g});
                    list.push_back({from, p.chainage, now, now});
                } else {
                    list.push_back({from, start, now, now});
                    list.push_back({start, p.chainage, now, next, true, p.change});
                }
            } else {
                list.push_back({from, p.chainage, now, now});
            }
            from = p.chainage;
            now = next;
        }
        list.push_back({from, far, now, now});
    }

    // The crossovers: their pieces, held gaps, places.
    for (std::size_t k = 0; k < bundle.crossovers.size(); ++k) {
        const auto& x = bundle.crossovers[k];
        BundleIssue issue{{}, {}, x.chainage, std::nullopt, k};
        if (x.between < 1 || x.between + 1 > tracks_) {
            issue.message = "crossover %s: between tracks %s and %s, the line has %s";
            issue.arguments = {std::to_string(k + 1), std::to_string(x.between), std::to_string(x.between + 1), std::to_string(tracks_)};
            issues_.push_back(issue);
            continue;
        }
        TrackPiece query;
        query.msts_shape = x.msts_shape;
        const auto piece = pieces ? pieces(query) : nullptr;
        if (!piece) {
            issue.message = "crossover %s: the track shape %s is not in the library";
            issue.arguments = {std::to_string(k + 1), std::to_string(x.msts_shape)};
            issues_.push_back(issue);
            continue;
        }
        const auto geometry = crossover_geometry(*piece);
        const auto turnout = geometry ? std::nullopt : turnout_geometry(*piece);
        if (!geometry && !turnout) {
            issue.message = "crossover %s: the track shape %s is not a crossover nor a turnout";
            issue.arguments = {std::to_string(k + 1), std::to_string(x.msts_shape)};
            issues_.push_back(issue);
            continue;
        }
        BundleCrossoverPlace place;
        place.index = k;
        place.left = x.between - 1;
        place.from = x.chainage;
        // Its pieces lie on the grade there: their lengths shorter in plan
        // (the axis's chainage) by its cosine.
        const double grade = x.chainage >= 0.0 && x.chainage <= length_ ? axis_.pose(x.chainage).grade : 0.0;
        const double plan = 1.0 / std::sqrt(1.0 + grade * grade);
        if (geometry) {
            place.to = x.chainage + geometry->length * plan;
            place.spacing = geometry->spacing();
            place.geometry = geometry;
            place.pieces = {{piece}};
            const auto& c = geometry->connectors;
            place.cuts = {BundleCut{place.left, place.from, place.to, 0, c[0], c[1]}, BundleCut{place.left + 1, place.from, place.to, 0, c[2], c[3]}};
        } else {
            // Two turnouts: the line's gap where it starts held in it.
            place.spacing = gap_value(place.left, place.from, false).value;
            auto length = turnout_crossover_length(*turnout, place.spacing);
            if (length) *length -= 2.0 * turnout->along * (1.0 - plan);
            if (!length) {
                issue.message = "crossover %s: the gap %s m is too narrow for two turnouts %s (%s m at least)";
                issue.arguments = {std::to_string(k + 1), number(place.spacing, 3), std::to_string(x.msts_shape),
                                   number(2.0 * std::abs(turnout->side), 3)};
                issues_.push_back(issue);
                continue;
            }
            place.to = place.from + *length;
            place.turnout = turnout;
            place.pieces = {{piece}, {piece}};
            // A right-hand turnout leaves the left track forward, a
            // left-hand one the right track; the second lies on the other,
            // turned round, its toe at `to`.
            const std::uint32_t leaves = turnout->side > 0.0 ? place.left : place.left + 1;
            const std::uint32_t joins = turnout->side > 0.0 ? place.left + 1 : place.left;
            place.cuts = {BundleCut{leaves, place.from, place.from + turnout->length * plan, 0, turnout->toe, turnout->straight},
                          BundleCut{joins, place.to - turnout->length * plan, place.to, 1, turnout->straight, turnout->toe}};
        }
        if (place.from < end_room || place.to > length_ - end_room) {
            issue.message = "crossover %s does not fit inside the line (from %s to %s m of %s)";
            issue.arguments = {std::to_string(k + 1), number(place.from, 1), number(place.to, 1), number(length_, 1)};
            issues_.push_back(issue);
            continue;
        }
        // Two on a track at least half a metre apart (a run between).
        const auto overlaps = std::find_if(crossovers_.begin(), crossovers_.end(), [&](const BundleCrossoverPlace& o) {
            const bool shared = o.left + 1 >= place.left && place.left + 1 >= o.left;
            return shared && o.from < place.to + end_room && place.from < o.to + end_room;
        });
        if (overlaps != crossovers_.end()) {
            issue.message = "crossover %s overlaps crossover %s on a track (or is less than half a metre from it)";
            issue.arguments = {std::to_string(k + 1), std::to_string(overlaps->index + 1)};
            issues_.push_back(issue);
            continue;
        }
        crossovers_.push_back(place);
    }
    // Their gaps held, and where the line's are not theirs.
    for (const auto& place : crossovers_) holds_.push_back({place.left, place.from, place.to, place.spacing});
    for (const auto& place : crossovers_) {
        const double own = place.spacing;
        for (const double at : {place.from, place.to}) {
            const double line = gap_value(place.left, at, false).value;
            if (std::abs(line - own) > 0.001)
                issues_.push_back({"crossover %s: the gap at %s m is %s m, its own %s m",
                                   {std::to_string(place.index + 1), number(at, 1), number(line, 3), number(own, 3)}, at, std::nullopt,
                                   place.index});
        }
    }

    // The samples: every half metre and at each break, of every track.
    std::vector<double> at;
    const int count = std::max(1, static_cast<int>(std::ceil(length_ / grid_step - 1e-9)));
    for (int i = 0; i <= count; ++i) at.push_back(length_ * i / count);
    for (const double b : axis_.breaks)
        if (b > 0.0 && b < length_) at.push_back(b);
    for (std::uint32_t g = 0; g + 1 < tracks_; ++g)
        for (const auto& seg : gaps_[g])
            for (const double b : {seg.from, seg.to})
                if (b > 0.0 && b < length_) at.push_back(b);
    for (const auto& place : crossovers_) {
        at.push_back(place.from);
        at.push_back(place.to);
        for (const auto& cut : place.cuts) {
            at.push_back(cut.from);
            at.push_back(cut.to);
        }
    }
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end(), [](const double a, const double b) { return b - a < 1e-6; }), at.end());

    // A spacing changing where the axis's curvature jumps (no transition
    // curve): the offset track kinks there.
    auto jumps = axis_.breaks;
    std::sort(jumps.begin(), jumps.end());
    jumps.erase(std::unique(jumps.begin(), jumps.end(), [](const double a, const double b) { return b - a < 1e-6; }), jumps.end());
    for (const double b : jumps) {
        if (!(b > 1e-6 && b < length_ - 1e-6)) continue;
        const double k0 = axis_.pose(b - 1e-6).curvature, k1 = axis_.pose(b + 1e-6).curvature;
        if (std::abs(k1 - k0) < 1e-12) continue;
        for (std::uint32_t track = 0; track < tracks_; ++track) {
            const auto o = offset_value(track, b);
            if (o.slope == 0.0) continue;
            const double kink = std::abs(std::atan2(o.slope, 1.0 - o.value * k1) - std::atan2(o.slope, 1.0 - o.value * k0));
            if (kink > kink_limit)
                issues_.push_back({"track %s kinks by %s degrees at %s m: its spacing changes where the axis's curvature jumps",
                                   {std::to_string(track + 1), number(kink * 180.0 / pi, 3), number(b, 1)}, b, track});
        }
    }
    // A crossover's ends and cuts exactly (the merge may have kept a neighbour).
    for (const auto& place : crossovers_)
        for (const double end : {place.from, place.to, place.cuts[0].from, place.cuts[0].to, place.cuts[1].from, place.cuts[1].to}) {
            auto it = std::min_element(at.begin(), at.end(), [&](const double a, const double b) { return std::abs(a - end) < std::abs(b - end); });
            *it = end;
        }

    std::vector<TrackPose> poses;
    poses.reserve(at.size());
    for (const double s : at) poses.push_back(axis_.pose(s));
    sharpest_.assign(tracks_, std::numeric_limits<double>::infinity());
    std::vector<bool> folded(tracks_, false);
    for (std::uint32_t track = 0; track < tracks_; ++track) {
        // The track's cuts by the crossovers.
        struct Cut {
            const BundleCut* cut = nullptr;
            std::size_t crossover = 0;
        };
        std::vector<Cut> cuts;
        for (std::size_t c = 0; c < crossovers_.size(); ++c)
            for (const auto& cut : crossovers_[c].cuts)
                if (cut.track == track) cuts.push_back({&cut, c});
        std::sort(cuts.begin(), cuts.end(), [](const Cut& a, const Cut& b) { return a.cut->from < b.cut->from; });
        BundleRun run;
        run.track = track;
        run.from = 0.0;
        std::size_t next_cut = 0;
        bool inside = false; // in a crossover
        double sigma = 0.0, last_speed = 0.0;
        for (std::size_t i = 0; i < at.size(); ++i) {
            const double s = at[i];
            auto sample = sample_at(track, s, poses[i]);
            const auto offset = offset_value(track, s);
            const double a = 1.0 - offset.value * poses[i].curvature;
            const double speed = std::sqrt(a * a + offset.slope * offset.slope);
            if (a <= 0.0 && !folded[track]) {
                folded[track] = true;
                issues_.push_back({"track %s lies past its curve's centre at %s m (its offset over the radius)",
                                   {std::to_string(track + 1), number(s, 1)}, s, track});
            }
            if (sample.curvature != 0.0) sharpest_[track] = std::min(sharpest_[track], 1.0 / std::abs(sample.curvature));
            if (inside) {
                if (next_cut < cuts.size() && std::abs(s - cuts[next_cut].cut->to) < 1e-9) {
                    // Out of the crossover: a run starts on it.
                    const auto& cut = cuts[next_cut];
                    run = {};
                    run.track = track;
                    run.from = s;
                    run.from_crossover = cut.crossover;
                    run.from_piece = cut.cut->piece;
                    run.from_connector = cut.cut->to_connector;
                    sigma = 0.0;
                    inside = false;
                    ++next_cut;
                    sample.sigma = 0.0;
                    run.samples.push_back(sample);
                    last_speed = speed;
                }
                continue;
            }
            if (!run.samples.empty()) sigma += 0.5 * (last_speed + speed) * (s - run.samples.back().s);
            sample.sigma = sigma;
            last_speed = speed;
            run.samples.push_back(sample);
            if (next_cut < cuts.size() && std::abs(s - cuts[next_cut].cut->from) < 1e-9) {
                const auto& cut = cuts[next_cut];
                run.to = s;
                run.to_crossover = cut.crossover;
                run.to_piece = cut.cut->piece;
                run.to_connector = cut.cut->from_connector;
                runs_.push_back(std::move(run));
                run = {};
                inside = true;
            }
        }
        run.to = length_;
        if (!run.samples.empty()) runs_.push_back(std::move(run));
    }

    // The crossovers' places. A crossover piece: the left track's point at
    // its start, along it there, tilted to its grade. Two turnouts: each
    // one's toe on its track's point (the second turned round), the
    // straight between their diverging ends.
    const glm::dvec3 up(0.0, 1.0, 0.0), x_axis(1.0, 0.0, 0.0);
    for (auto& place : crossovers_) {
        if (place.geometry) {
            const auto left = sample_at(place.left, place.from, axis_.pose(place.from));
            auto& p = place.pieces[0];
            p.rotation = glm::angleAxis(left.heading, up) * glm::angleAxis(-std::atan(left.grade), x_axis);
            p.position = left.position - p.rotation * glm::dvec3(place.geometry->left, 0.0, place.geometry->start);
        } else {
            const auto& t = *place.turnout;
            for (std::uint32_t i = 0; i < 2; ++i) {
                const auto& cut = place.cuts[i];
                const double at_toe = i == 0 ? cut.from : cut.to;
                const auto on = sample_at(cut.track, at_toe, axis_.pose(at_toe));
                const double heading = i == 0 ? on.heading : on.heading + pi;
                const double grade = i == 0 ? on.grade : -on.grade;
                auto& p = place.pieces[i];
                p.rotation = glm::angleAxis(heading, up) * glm::angleAxis(-std::atan(grade), x_axis) * glm::angleAxis(-t.forward, up);
                p.position = on.position - p.rotation * t.toe_at;
            }
            const auto a = piece_connectors(*place.pieces[0].piece, place.pieces[0].position, place.pieces[0].rotation)[t.diverging];
            const auto b = piece_connectors(*place.pieces[1].piece, place.pieces[1].position, place.pieces[1].rotation)[t.diverging];
            const glm::dvec2 plan(b.position.x - a.position.x, b.position.z - a.position.z);
            const double run = glm::length(plan);
            if (run > 0.001) {
                BundleRun link;
                link.track = place.left;
                link.from = place.from + t.along;
                link.to = place.to - t.along;
                link.from_crossover = link.to_crossover = static_cast<std::size_t>(&place - crossovers_.data());
                link.from_piece = 0;
                link.to_piece = 1;
                link.from_connector = link.to_connector = t.diverging;
                const int steps = std::max(1, static_cast<int>(std::ceil(run / grid_step)));
                const double heading = heading_of(plan), grade = (b.position.y - a.position.y) / run;
                for (int k = 0; k <= steps; ++k) {
                    const double f = static_cast<double>(k) / steps;
                    BundleSample sample;
                    sample.s = link.from + f * (link.to - link.from);
                    sample.sigma = f * run;
                    sample.position = a.position + f * (b.position - a.position);
                    sample.heading = heading;
                    sample.grade = grade;
                    link.samples.push_back(sample);
                }
                place.link = links_.size();
                links_.push_back(std::move(link));
            }
        }
        // The axis bending under it: its far end off the line's.
        double sharpest = 0.0;
        for (std::size_t i = 0; i < at.size(); ++i)
            if (at[i] >= place.from - 1e-9 && at[i] <= place.to + 1e-9) sharpest = std::max(sharpest, std::abs(poses[i].curvature));
        const double span = place.to - place.from;
        const double off = sharpest * span * span / 2.0;
        if (off > 0.001)
            issues_.push_back({"crossover %s lies on a curve (radius %s m): its far end %s mm off the tracks",
                               {std::to_string(place.index + 1), number(1.0 / sharpest, 0), number(off * 1000.0, 0)}, place.from,
                               std::nullopt, place.index});
    }
    std::stable_sort(runs_.begin(), runs_.end(), [](const BundleRun& a, const BundleRun& b) {
        return a.track != b.track ? a.track < b.track : a.from < b.from;
    });
}

BundleShape::Value BundleShape::gap_value(const std::uint32_t gap, const double s, const bool held) const {
    if (gap >= 3) return {};
    // Inside a crossover its own; at its ends the line's (the runs end where
    // the line puts them: a gap not the crossover's shows at its joints).
    if (held)
        for (const auto& h : holds_)
            if (h.gap == gap && s > h.from + 1e-9 && s < h.to - 1e-9) return {h.value, 0.0, 0.0};
    const auto& list = gaps_[gap];
    if (list.empty()) return {bundle_default_gap, 0.0, 0.0};
    auto it = std::find_if(list.begin(), list.end(), [&](const Segment& seg) { return s < seg.to; });
    if (it == list.end()) it = std::prev(list.end());
    const auto& seg = *it;
    if (!seg.change) return {seg.a, 0.0, 0.0};
    const double length = seg.to - seg.from;
    const double delta = seg.b - seg.a;
    const double u = std::clamp(s - seg.from, 0.0, length);
    if (seg.kind == SpacingChange::cosine) {
        const double x = u / length;
        return {seg.a + delta * (1.0 - std::cos(pi * x)) / 2.0, delta * pi * std::sin(pi * x) / (2.0 * length),
                delta * pi * pi * std::cos(pi * x) / (2.0 * length * length)};
    }
    // Two arcs, each over half the length and half the change.
    const double half = length / 2.0, d = std::abs(delta) / 2.0;
    const double sign = delta < 0.0 ? -1.0 : 1.0;
    const double radius = (half * half + d * d) / (2.0 * d);
    const auto arc = [&](const double v, double& y, double& slope, double& bend) {
        const double root = std::sqrt(std::max(radius * radius - v * v, 1e-18));
        y = radius - root;
        slope = v / root;
        bend = radius * radius / (root * root * root);
    };
    double y = 0.0, slope = 0.0, bend = 0.0;
    if (u <= half) {
        arc(u, y, slope, bend);
        return {seg.a + sign * y, sign * slope, sign * bend};
    }
    arc(length - u, y, slope, bend);
    return {seg.a + sign * (2.0 * d - y), sign * slope, -sign * bend};
}

BundleShape::Value BundleShape::offset_value(const std::uint32_t track, const double s) const {
    // From track 1 (the leftmost) to the right, then from the axis.
    Value at[bundle_max_tracks];
    for (std::uint32_t i = 1; i < tracks_; ++i) {
        const auto g = gap_value(i - 1, s);
        at[i] = {at[i - 1].value + g.value, at[i - 1].slope + g.slope, at[i - 1].bend + g.bend};
    }
    Value axis;
    if (axis_kind_ == BundleAxis::middle) {
        axis = {(at[0].value + at[tracks_ - 1].value) / 2.0, (at[0].slope + at[tracks_ - 1].slope) / 2.0,
                (at[0].bend + at[tracks_ - 1].bend) / 2.0};
    } else {
        axis = at[static_cast<std::size_t>(axis_kind_)];
    }
    const auto& t = at[std::min<std::size_t>(track, tracks_ - 1)];
    return {t.value - axis.value, t.slope - axis.slope, t.bend - axis.bend};
}

double BundleShape::offset(const std::uint32_t track, const double s) const { return tracks_ ? offset_value(track, s).value : 0.0; }

double BundleShape::gap(const std::uint32_t left, const double s) const { return gap_value(left, s).value; }

BundleSample BundleShape::sample_at(const std::uint32_t track, const double s, const TrackPose& axis) const {
    const auto o = offset_value(track, s);
    const double k = axis.curvature;
    const double a = 1.0 - o.value * k, b = o.slope;
    BundleSample out;
    out.s = s;
    out.position = axis.position + o.value * right3(axis.heading);
    out.heading = wrap_angle(axis.heading + std::atan2(b, a));
    const double speed = std::sqrt(a * a + b * b);
    out.grade = speed > 1e-9 ? axis.grade / speed : axis.grade;
    const auto own = track < cants_.size() ? cants_[track] : std::nullopt;
    out.cant = own ? static_cast<double>(*own) : axis.cant;
    // The offset curve's curvature: p' = a T + b R, p'' = c T + d R. The
    // axis's curvature's slope from the side without a jump (a jump makes a
    // kink of the track, told apart, not a radius).
    double k_slope = 0.0;
    if (b != 0.0 && axis_.pose) {
        constexpr double h = 0.01;
        const double back = s > h ? (k - axis_.pose(s - h).curvature) / h : 0.0;
        const double ahead = s + h < length_ ? (axis_.pose(s + h).curvature - k) / h : 0.0;
        k_slope = s <= h ? ahead : s + h >= length_ ? back : std::abs(back) < std::abs(ahead) ? back : ahead;
    }
    const double c = -2.0 * b * k - o.value * k_slope;
    const double d = a * k + o.bend;
    out.curvature = speed > 1e-9 ? (a * d - b * c) / (speed * speed * speed) : 0.0;
    return out;
}

BundleSample BundleShape::sample(const std::uint32_t track, const double s) const {
    if (!axis_.pose || tracks_ == 0) return {};
    const double at = std::clamp(s, 0.0, length_);
    return sample_at(track, at, axis_.pose(at));
}

std::vector<Connector> BundleShape::connectors() const {
    std::vector<Connector> out(tracks_ * 2);
    for (const auto& run : runs_) {
        if (!run.from_crossover) out[run.track * 2] = run.start();
        if (!run.to_crossover) out[run.track * 2 + 1] = run.end();
    }
    return out;
}

std::shared_ptr<const BundleShape> bundle_shape(const scene::Object& object, const PieceSource& pieces) {
    const auto* bundle = object.get<TrackBundle>();
    if (!bundle) return nullptr;
    const auto* alignment = object.get<TrackAlignment>();
    const auto* formula = alignment ? nullptr : object.get<TrackFormula>();
    if (!alignment && !formula) return nullptr;
    // Its key: everything its geometry comes of (not its joints).
    std::string key;
    const auto& t = object.transform();
    put(key, t.position);
    put(key, t.rotation);
    if (alignment) {
        key += 'A';
        put(key, alignment->points.size());
        for (const auto& p : alignment->points) {
            put(key, p.position);
            put(key, p.radius);
            put(key, p.transition_in);
            put(key, p.transition_out);
            put(key, p.cant);
        }
        put(key, alignment->profile.size());
        for (const auto& p : alignment->profile) {
            put(key, p.chainage);
            put(key, p.height);
            put(key, p.radius);
        }
    } else {
        key += 'F';
        put(key, formula->length);
        put(key, formula->by_radius);
        put_text(key, formula->curvature);
        put_text(key, formula->cant);
        put_text(key, formula->grade);
        put(key, formula->grade_start);
        put(key, formula->grade_end);
    }
    put(key, bundle->axis);
    put(key, bundle->tracks.size());
    for (const auto& track : bundle->tracks) {
        put(key, track.cant.has_value());
        put(key, track.cant.value_or(0.0f));
    }
    put(key, bundle->spacing.size());
    for (const auto& p : bundle->spacing) {
        put(key, p.chainage);
        put(key, p.gap_1);
        put(key, p.gap_2);
        put(key, p.gap_3);
        put(key, p.length);
        put(key, p.change);
    }
    put(key, bundle->crossovers.size());
    for (const auto& x : bundle->crossovers) {
        put(key, x.chainage);
        put(key, x.between);
        put(key, x.msts_shape);
        TrackPiece query;
        query.msts_shape = x.msts_shape;
        const auto piece = pieces ? pieces(query) : nullptr;
        put(key, piece.get());
    }

    static std::mutex mutex;
    static std::map<std::string, std::shared_ptr<const BundleShape>> cache;
    static std::deque<std::string> order;
    {
        const std::scoped_lock lock(mutex);
        if (const auto it = cache.find(key); it != cache.end()) return it->second;
    }
    const auto axis = bundle_axis(object);
    if (!axis) return nullptr;
    auto shape = std::make_shared<const BundleShape>(*axis, bundle_fields(*bundle), pieces);
    const std::scoped_lock lock(mutex);
    if (const auto it = cache.find(key); it != cache.end()) return it->second;
    cache.emplace(key, shape);
    order.push_back(key);
    while (order.size() > 64) {
        cache.erase(order.front());
        order.pop_front();
    }
    return shape;
}

formats::TrackCurve bundle_curve(const BundleRun& run, const glm::dvec3& origin) {
    std::vector<double> at;
    at.reserve(run.samples.size());
    for (const auto& s : run.samples) at.push_back(s.sigma);
    return sampled_curve(at, [&](const double sigma) {
        const auto it = std::lower_bound(run.samples.begin(), run.samples.end(), sigma,
                                         [](const BundleSample& s, const double v) { return s.sigma < v; });
        return (it == run.samples.end() ? run.samples.back() : *it).pose();
    }, origin);
}

FittedAlignment fit_alignment(const std::span<const BundleSample> samples, const double join) {
    FittedAlignment out;
    if (samples.size() < 2) return out;
    out.origin = samples.front().position;
    const auto plan = [&](const std::size_t j) {
        return glm::dvec2(samples[j].position.x - out.origin.x, samples[j].position.z - out.origin.z);
    };
    struct Arc {
        glm::dvec2 start{0.0}, end{0.0};
        double heading = 0.0;
        double half = 0.0; // the chord's angle off the heading (half the turn; 0 a straight)
        double chord = 0.0;
        std::size_t from = 0, to = 0;
        double deviation = 0.0;
    };
    const std::size_t n = samples.size();
    glm::dvec2 at = plan(0);
    double heading = samples[0].heading;
    // Laid tracks turn a little at every joint (a route's pieces, by up to
    // a milliradian): with `join` an arc runs on over those.
    const double off_most = join > 0.0 ? (std::min)(join, 0.005) : fit_tolerance;
    const double off_heading = join > 0.0 ? 1e-3 : fit_heading;
    // The arc from `at` along `heading` through sample b; whether it keeps
    // the samples between within the tolerance and its end heading.
    const auto arc_to = [&](const std::size_t a, const std::size_t b, Arc& arc, const bool forced) {
        const glm::dvec2 chord = plan(b) - at;
        const double length = glm::length(chord);
        if (length < 1e-9) return false;
        const glm::dvec2 dir = ahead2(heading);
        const bool straight = std::abs(dir.x * chord.y - dir.y * chord.x) < fit_straight && glm::dot(chord, dir) > 0.0;
        const double half = straight ? 0.0 : wrap_angle(heading_of(chord) - heading);
        if (!forced && std::abs(half) > fit_max_turn / 2.0) return false;
        if (!forced && std::abs(wrap_angle(heading + 2.0 * half - samples[b].heading)) > off_heading) return false;
        if (!forced && !straight && length / (2.0 * std::sin(std::abs(half))) > fit_max_radius) return false;
        double worst = 0.0;
        const double radius = straight ? 0.0 : length / (2.0 * std::sin(std::abs(half)));
        const glm::dvec2 centre = straight ? glm::dvec2(0.0) : at + radius * (half > 0.0 ? right2(heading) : -right2(heading));
        for (std::size_t j = a + 1; j < b; ++j) {
            const glm::dvec2 q = plan(j);
            const double d = straight ? std::abs(dir.x * (q.y - at.y) - dir.y * (q.x - at.x)) : std::abs(glm::length(q - centre) - radius);
            worst = std::max(worst, d);
            if (!forced && worst > off_most) return false;
        }
        const glm::dvec2 end = straight ? at + glm::dot(chord, dir) * dir : plan(b);
        arc = {at, end, heading, half, straight ? glm::dot(chord, dir) : length, a, b, worst};
        return true;
    };
    // Where no arc follows the samples (they turn at a joint): two arcs from
    // `at` along `heading` to sample b at its own heading, their tangents
    // equal. One arc through the next sample would leave the heading off by
    // as much the other way, and so on to the end: a zigzag of half metres.
    struct Join {
        Arc first, second;
        double sharpest = 0.0; // the greater curvature of the two
        double deviation = 0.0;
    };
    const auto curvature_of = [](const Arc& arc) { return 2.0 * std::sin(arc.half) / arc.chord; };
    const auto off_arc = [&](const Arc& arc, const glm::dvec2& q) {
        const glm::dvec2 p = q - arc.start;
        const double k = curvature_of(arc), e = k * glm::dot(p, p) - 2.0 * glm::dot(p, right2(arc.heading));
        return std::abs(e) / (1.0 + std::sqrt((std::max)(0.0, 1.0 + k * e)));
    };
    const auto join_to = [&](const std::size_t a, const std::size_t b) -> std::optional<Join> {
        const double turn = wrap_angle(samples[b].heading - heading);
        const glm::dvec2 t1 = ahead2(heading), t2 = ahead2(samples[b].heading), end = plan(b), v = end - at;
        const double vv = glm::dot(v, v), along = glm::dot(v, t1 + t2), s = std::sin(turn / 2.0);
        if (vv < 1e-12 || along <= 0.0 || std::abs(turn) > fit_max_turn) return std::nullopt;
        const double tangent = vv / (along + std::sqrt(along * along + 4.0 * s * s * vv));
        const glm::dvec2 middle = 0.5 * (at + tangent * t1 + end - tangent * t2);
        const auto arc = [&](const glm::dvec2& from, const glm::dvec2& to, const double facing) {
            const glm::dvec2 chord = to - from;
            Arc out{from, to, facing, wrap_angle(heading_of(chord) - facing), glm::length(chord), a, b, 0.0};
            if (std::abs(out.half) * 2.0 * fit_max_radius < out.chord) out.half = 0.0;
            return out;
        };
        Join out;
        out.first = arc(at, middle, heading);
        out.second = arc(middle, end, wrap_angle(heading + 2.0 * out.first.half));
        if (out.first.chord < 1e-6 || out.second.chord < 1e-6) return std::nullopt;
        if (std::abs(out.first.half) > fit_max_turn / 2.0 || std::abs(out.second.half) > fit_max_turn / 2.0) return std::nullopt;
        out.sharpest = (std::max)(std::abs(curvature_of(out.first)), std::abs(curvature_of(out.second)));
        const glm::dvec2 across = ahead2(out.second.heading);
        for (std::size_t j = a + 1; j < b; ++j) {
            const auto q = plan(j);
            out.deviation = (std::max)(out.deviation, off_arc(glm::dot(q - middle, across) < 0.0 ? out.first : out.second, q));
        }
        return out;
    };
    // No sharper than the samples' own curves there by a quarter, or than 2 km.
    const auto gentle_curvature = [](const double own) { return (std::max)(own * 1.25, 1.0 / 2000.0); };
    // The nearest sample it reaches gently, else the gentlest within `join`.
    const auto join_from = [&](const std::size_t a) -> std::optional<Join> {
        std::optional<Join> best;
        double own = std::abs(samples[a].curvature);
        for (std::size_t b = a + 1, counted = a; b < n; b += (std::max)(std::size_t{1}, (b - a) / 6)) {
            while (counted < b) own = (std::max)(own, std::abs(samples[++counted].curvature));
            auto trial = join_to(a, b);
            if (!trial) continue;
            if (b > a + 1 && trial->deviation > join) break;
            const bool gentle = trial->sharpest <= gentle_curvature(own);
            if (!best || trial->sharpest < best->sharpest) best = std::move(trial);
            if (gentle) return best;
        }
        // The line's end too near for it: one arc to it, the end turned as
        // the samples were before the kink.
        Arc last;
        if (arc_to(a, n - 1, last, true) && last.deviation <= join && best && std::abs(curvature_of(last)) < best->sharpest)
            return Join{last, {}, std::abs(curvature_of(last)), last.deviation};
        return best;
    };
    std::vector<Arc> arcs;
    std::size_t a = 0;
    while (a + 1 < n) {
        Arc best, trial;
        std::size_t good = a + 1;
        const bool follows = arc_to(a, good, best, false);
        if (!follows) {
            arc_to(a, good, best, true);
            ++out.breaks;
        }
        std::size_t bad = n;
        // Doubling, then halving between the last that fits and the first not.
        while (good + 1 < n) {
            const std::size_t next = std::min(n - 1, a + 2 * (good - a));
            if (arc_to(a, next, trial, false)) {
                good = next;
                best = trial;
                if (next == n - 1) break;
            } else {
                bad = next;
                break;
            }
        }
        while (bad < n && bad - good > 1) {
            const std::size_t mid = (good + bad) / 2;
            if (arc_to(a, mid, trial, false)) {
                good = mid;
                best = trial;
            } else {
                bad = mid;
            }
        }
        if (join > 0.0) {
            double own = 0.0;
            for (std::size_t j = a; j <= good; ++j) own = (std::max)(own, std::abs(samples[j].curvature));
            if (!follows || std::abs(curvature_of(best)) > gentle_curvature(own))
                if (const auto joined = join_from(a)) {
                    out.deviation = (std::max)(out.deviation, joined->deviation);
                    arcs.push_back(joined->first);
                    a = joined->first.to;
                    at = joined->first.end;
                    heading = wrap_angle(heading + 2.0 * joined->first.half);
                    if (joined->second.chord > 0.0) {
                        arcs.push_back(joined->second);
                        at = plan(a);
                        heading = samples[a].heading;
                    }
                    continue;
                }
        }
        arcs.push_back(best);
        out.deviation = std::max(out.deviation, std::max(best.deviation, glm::length(best.end - plan(good))));
        at = best.end;
        heading = wrap_angle(heading + 2.0 * best.half);
        a = good;
    }
    out.kink = std::abs(wrap_angle(heading - samples.back().heading));

    // The arcs as intersection points (straights none).
    out.points.push_back({plan(0), 0.0, 0.0, 0.0, 0.0f});
    for (const auto& arc : arcs) {
        if (arc.half == 0.0) continue;
        const double radius = arc.chord / (2.0 * std::sin(std::abs(arc.half)));
        const double tangent = arc.chord / (2.0 * std::cos(arc.half));
        AlignmentPoint p;
        p.position = arc.start + tangent * ahead2(arc.heading);
        p.radius = radius;
        p.cant = static_cast<float>(std::abs(samples[(arc.from + arc.to) / 2].cant));
        out.points.push_back(p);
    }
    out.points.push_back({at, 0.0, 0.0, 0.0, 0.0f});

    // The profile: straight grades through the samples within a millimetre.
    const auto height = [&](const std::size_t j) { return samples[j].position.y - out.origin.y; };
    const auto line_fits = [&](const std::size_t from, const std::size_t to) {
        const double s0 = samples[from].sigma, s1 = samples[to].sigma;
        const double h0 = height(from), h1 = height(to);
        if (!(s1 > s0)) return true;
        for (std::size_t j = from + 1; j < to; ++j) {
            const double h = h0 + (h1 - h0) * (samples[j].sigma - s0) / (s1 - s0);
            if (std::abs(h - height(j)) > profile_tolerance) return false;
        }
        return true;
    };
    out.profile.push_back({samples[0].sigma, height(0), 0.0});
    a = 0;
    while (a + 1 < n) {
        std::size_t good = a + 1, bad = n;
        while (good + 1 < n) {
            const std::size_t next = std::min(n - 1, a + 2 * (good - a));
            if (line_fits(a, next)) {
                good = next;
                if (next == n - 1) break;
            } else {
                bad = next;
                break;
            }
        }
        while (bad < n && bad - good > 1) {
            const std::size_t mid = (good + bad) / 2;
            if (line_fits(a, mid))
                good = mid;
            else
                bad = mid;
        }
        out.profile.push_back({samples[good].sigma - samples[0].sigma, height(good), 0.0});
        a = good;
    }
    out.profile.front().chainage = 0.0;
    return out;
}

} // namespace openrts::track
