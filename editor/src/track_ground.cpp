// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/track_ground.hpp>

#include <openrts/assets/terrain_tile.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <unordered_map>

#include <glm/geometric.hpp>

namespace openrts::editor {

namespace {

constexpr double spacing = assets::terrain_spacing; // 2 m
// Under the ballast the bed's height holds whatever else is near.
constexpr double under_ballast = 2.6; // m from the axis
// Tracks this far one over the other cross by a bridge: the ground there is the lower one's.
constexpr double crossing_height = 3.0; // m
constexpr double beside_width = 3.0;    // m from its axis: the bed a track beside is known by
constexpr double section_step = 10.0;   // m between the preview's sections
constexpr double longest_piece = 4.0;   // m
constexpr double under_top = 0.2;       // m: the ground stays this far under a platform's top
constexpr double least_change = 0.01;   // m: a tile's heights are kept in steps of about that; brought twice nothing changes
constexpr double infinity = std::numeric_limits<double>::infinity();

[[nodiscard]] std::int64_t key_of(const std::int64_t column, const std::int64_t row) noexcept { return (column << 32) ^ (row & 0xFFFFFFFFll); }
[[nodiscard]] std::int64_t column_of(const std::int64_t key) noexcept { return key >> 32; }
[[nodiscard]] std::int64_t row_of(const std::int64_t key) noexcept { return static_cast<std::int32_t>(key & 0xFFFFFFFFll); }

[[nodiscard]] glm::dvec2 plan(const glm::dvec3& p) noexcept { return {p.x, p.z}; }

// A straight piece of a line: its ends on the bed; whether the ground goes
// round an end (nothing goes on there).
struct Piece {
    glm::dvec2 a{0.0}, b{0.0};
    double height_a = 0.0, height_b = 0.0;
    bool round_a = false, round_b = false;
    glm::dvec2 before{0.0}, after{0.0}; // the ways of the pieces next to it: round a bend only the wedge between them
    bool ends_a = false, ends_b = false; // the line ends here
    bool over = false;                   // of a track beside: near where it goes over a worked one, on a bridge
};

// The nearest place of a line to a point.
struct Foot {
    double distance = infinity;
    double height = 0.0;
    double past = 0.0; // m past the line's end
    bool over = false;
};
[[nodiscard]] Foot foot_on(const Piece& piece, const glm::dvec2& p) noexcept {
    const auto d = piece.b - piece.a;
    const double length = glm::length(d);
    if (length < 1e-9) return {};
    const double s = glm::dot(p - piece.a, d) / length;
    constexpr double beyond = 0.3; // m: what a rounding leaves between two pieces
    if (s < -beyond && (!piece.round_a || glm::dot(p - piece.a, piece.before) < -beyond)) return {};
    if (s > length + beyond && (!piece.round_b || glm::dot(p - piece.b, piece.after) > beyond)) return {};
    const double t = std::clamp(s / length, 0.0, 1.0);
    const double past = s < 0.0 && piece.ends_a ? -s : s > length && piece.ends_b ? s - length : 0.0;
    return {glm::length(p - (piece.a + d * t)), piece.height_a + (piece.height_b - piece.height_a) * t, past, piece.over};
}

struct Near {
    std::int64_t key = 0;
    std::uint32_t line = 0;
    float distance = 0.0f, past = 0.0f;
    double height = 0.0;
    bool over = false;
};

} // namespace

double box_distance(const TrackGroundBox& box, const glm::dvec2& point) noexcept {
    const auto d = point - box.centre;
    const double u = std::abs(glm::dot(d, box.along)) - box.half_length;
    const double v = std::abs(d.x * box.along.y - d.y * box.along.x) - box.half_width;
    return std::hypot((std::max)(u, 0.0), (std::max)(v, 0.0));
}

TrackGround ground_to_track(const std::span<const TrackGroundLine> lines, const std::span<const TrackGroundBox> boxes, const TrackGroundSettings& given,
                            const SampleReader& ground) {
    TrackGround out;
    TrackGroundSettings settings = given;
    settings.width = std::clamp(settings.width, 3.0, 60.0);
    settings.slope = std::clamp(settings.slope, 0.1, 10.0);
    settings.deepest = std::clamp(settings.deepest, 0.5, 60.0);
    const double half = settings.width * 0.5;
    const double reach = (std::max)(half, under_ballast) + settings.slope * settings.deepest;

    // The lines in pieces, on the bed; those with the ground too far left out.
    std::vector<std::vector<Piece>> pieces(lines.size());
    struct End {
        glm::dvec3 at{0.0};
        glm::dvec2 out{0.0}; // away from the line
    };
    std::vector<End> ends; // the worked lines', two each
    std::vector<std::size_t> of_line;
    for (std::size_t l = 0; l < lines.size(); ++l) {
        const auto& line = lines[l];
        if (line.points.size() < 2) continue;
        if (line.worked) {
            const auto& first = line.points.front();
            const auto& last = line.points.back();
            const auto away = [](const glm::dvec3& from, const glm::dvec3& to) {
                const auto d = plan(to) - plan(from);
                const double length = glm::length(d);
                return length > 1e-9 ? d / length : glm::dvec2{0.0};
            };
            ends.push_back({first, away(line.points[1], first)});
            ends.push_back({last, away(line.points[line.points.size() - 2], last)});
            of_line.push_back(l);
        }
    }
    const auto goes_on = [&](const std::size_t end) {
        for (std::size_t k = 0; k < ends.size(); ++k)
            if (k != end && glm::length(ends[k].at - ends[end].at) < 0.3 && glm::dot(ends[k].out, ends[end].out) < -0.5) return true;
        return false;
    };
    for (std::size_t w = 0, l = 0; l < lines.size(); ++l) {
        const auto& line = lines[l];
        if (line.points.size() < 2) continue;
        bool round_first = false, round_last = false;
        if (line.worked) {
            round_first = !goes_on(2 * w);
            round_last = !goes_on(2 * w + 1);
            ++w;
        }
        for (std::size_t i = 0; i + 1 < line.points.size(); ++i) {
            const auto& a = line.points[i];
            const auto& b = line.points[i + 1];
            const double length = glm::length(plan(b) - plan(a));
            const int parts = (std::max)(1, static_cast<int>(std::ceil(length / longest_piece)));
            for (int k = 0; k < parts; ++k) {
                const auto from = a + (b - a) * (static_cast<double>(k) / parts), to = a + (b - a) * (static_cast<double>(k + 1) / parts);
                Piece piece{plan(from), plan(to), from.y - settings.below, to.y - settings.below};
                const double part = length / parts;
                if (line.worked) {
                    // Its ends asked too: past a cutting's end the ground still
                    // stands, though its foot has come nearer.
                    const auto over_at = [&](const glm::dvec3& p) -> std::optional<double> {
                        const auto level = grid_height(ground, {p.x, p.z});
                        return level ? std::optional(p.y - settings.below - *level) : std::nullopt;
                    };
                    const auto level = over_at((from + to) * 0.5);
                    const double over = level.value_or(0.0);
                    const double furthest = (std::max)({std::abs(over), std::abs(over_at(from).value_or(0.0)), std::abs(over_at(to).value_or(0.0))});
                    if (!level || furthest > settings.deepest) {
                        (level ? out.left : out.no_ground) += part;
                        continue;
                    }
                    out.length += part;
                    out.highest = (std::max)(out.highest, over);
                    out.deepest = (std::max)(out.deepest, -over);
                }
                piece.round_a = piece.ends_a = i == 0 && k == 0 && round_first;
                piece.round_b = piece.ends_b = i + 2 == line.points.size() && k + 1 == parts && round_last;
                // Round a bend inside the line; past a bridge's or a tunnel's end the ground stops.
                if (!pieces[l].empty() && glm::length(pieces[l].back().b - piece.a) < 0.01) {
                    auto& last = pieces[l].back();
                    const auto way = [](const Piece& p) {
                        const double long_ = glm::length(p.b - p.a);
                        return long_ > 1e-9 ? (p.b - p.a) / long_ : glm::dvec2{0.0};
                    };
                    last.round_b = piece.round_a = true;
                    last.after = way(piece);
                    piece.before = way(last);
                }
                pieces[l].push_back(piece);
            }
        }
    }

    // Where a track beside goes over a worked one, by a bridge: its bed there, and as far as the lower one's slopes, is not kept.
    if (std::any_of(lines.begin(), lines.end(), [](const TrackGroundLine& line) { return !line.worked; })) {
        const TrackGroundReach worked(lines, half);
        for (std::size_t l = 0; l < lines.size(); ++l) {
            if (lines[l].worked) continue;
            auto& of = pieces[l];
            const auto spread = [&](auto first, const auto last) {
                double on = 0.0; // m still over it
                for (; first != last; ++first) {
                    const auto middle = (first->a + first->b) * 0.5;
                    const auto under = worked.nearest(middle);
                    const bool crosses = under.distance <= half && (first->height_a + first->height_b) * 0.5 > under.height - settings.below + crossing_height;
                    on = crosses ? reach : on - glm::length(first->b - first->a);
                    if (on > 0.0) first->over = true;
                }
            };
            spread(of.begin(), of.end());
            spread(of.rbegin(), of.rend());
        }
    }

    // The boxes each line's bed takes in: those standing by it.
    std::vector<std::vector<std::uint32_t>> boxes_of(lines.size());
    for (std::uint32_t b = 0; b < boxes.size(); ++b)
        for (std::size_t l = 0; l < lines.size(); ++l) {
            if (!lines[l].worked) continue;
            const bool by_it = std::any_of(pieces[l].begin(), pieces[l].end(), [&](const Piece& piece) {
                // (The piece's points nearest the box: a metre apart.)
                const double length = glm::length(piece.b - piece.a);
                const int steps = (std::max)(1, static_cast<int>(length));
                for (int k = 0; k <= steps; ++k)
                    if (box_distance(boxes[b], piece.a + (piece.b - piece.a) * (static_cast<double>(k) / steps)) < half) return true;
                return false;
            });
            if (by_it) boxes_of[l].push_back(b);
        }

    // Each sample near a line: its nearest place there.
    std::vector<Near> near;
    for (std::uint32_t l = 0; l < lines.size(); ++l) {
        if (pieces[l].empty()) continue;
        std::unordered_map<std::int64_t, Foot> found;
        double far = reach;
        for (const auto b : boxes_of[l]) far = (std::max)(far, reach + 2.0 * (std::max)(boxes[b].half_length, boxes[b].half_width));
        far = (std::min)(far, reach + 60.0);
        for (const auto& piece : pieces[l]) {
            const auto c0 = static_cast<std::int64_t>(std::ceil(((std::min)(piece.a.x, piece.b.x) - far) / spacing));
            const auto c1 = static_cast<std::int64_t>(std::floor(((std::max)(piece.a.x, piece.b.x) + far) / spacing));
            const auto r0 = static_cast<std::int64_t>(std::ceil(((std::min)(piece.a.y, piece.b.y) - far) / spacing));
            const auto r1 = static_cast<std::int64_t>(std::floor(((std::max)(piece.a.y, piece.b.y) + far) / spacing));
            for (auto r = r0; r <= r1; ++r)
                for (auto c = c0; c <= c1; ++c) {
                    const auto foot = foot_on(piece, {static_cast<double>(c) * spacing, static_cast<double>(r) * spacing});
                    if (foot.distance > far) continue;
                    auto& best = found[key_of(c, r)];
                    if (foot.distance < best.distance) best = foot;
                }
        }
        near.reserve(near.size() + found.size());
        for (const auto& [key, foot] : found) near.push_back({.key = key, .line = l, .distance = static_cast<float>(foot.distance), .past = static_cast<float>(foot.past), .height = foot.height, .over = foot.over});
    }
    std::sort(near.begin(), near.end(), [](const Near& a, const Near& b) { return a.key != b.key ? a.key < b.key : a.line < b.line; });

    // Each sample's new height.
    std::unordered_map<std::int64_t, double> made;
    struct Bed {
        double distance = 0.0; // from the axis
        double out = 0.0;      // from the bed's edge (0: on it)
        double height = 0.0;
        double top = infinity; // on a box: its top
    };
    std::vector<Bed> beds;
    std::vector<const Near*> beside;
    for (std::size_t i = 0; i < near.size();) {
        const auto key = near[i].key;
        beds.clear();
        beside.clear();
        const glm::dvec2 at{static_cast<double>(column_of(key)) * spacing, static_cast<double>(row_of(key)) * spacing};
        for (; i < near.size() && near[i].key == key; ++i) {
            const auto& n = near[i];
            if (!lines[n.line].worked) {
                beside.push_back(&n);
                continue;
            }
            Bed bed{.distance = n.distance, .out = (std::max)(n.distance - half, 0.0), .height = n.height};
            for (const auto b : boxes_of[n.line]) {
                const double d = (std::max)(box_distance(boxes[b], at), static_cast<double>(n.past)); // no further than the track goes
                if (d < bed.out || (d <= 0.0 && n.distance > under_ballast)) {
                    bed.out = (std::min)(bed.out, d);
                    if (d <= 0.0) bed.top = (std::min)(bed.top, boxes[b].top);
                }
            }
            if (bed.out <= reach - half) beds.push_back(bed);
        }
        if (beds.empty()) continue;
        const auto was = ground(column_of(key), row_of(key));
        if (!was) continue;
        // One track over another: the lower one's ground.
        double lowest = infinity;
        for (const auto& bed : beds)
            if (bed.out <= 0.0) lowest = (std::min)(lowest, bed.height);
        std::erase_if(beds, [&](const Bed& bed) { return bed.height > lowest + crossing_height; });
        const auto limits = [&](const Bed& bed) {
            const double off = bed.out / settings.slope;
            double high = bed.height + off;
            // Under a platform the ground may stay over the bed, but not through its top.
            if (bed.top < infinity && bed.distance > under_ballast) high = (std::max)(high, bed.top - under_top);
            return std::pair{bed.height - off, high};
        };
        double low = -infinity, high = infinity;
        for (const auto& bed : beds) {
            const auto [a, b] = limits(bed);
            low = (std::max)(low, a);
            high = (std::min)(high, b);
        }
        double height = 0.0;
        if (low <= high + 0.005) {
            height = std::clamp(*was, (std::min)(low, high), high);
        } else {
            // Beds at different heights side by side: from one to the other.
            double sum = 0.0, all = 0.0;
            for (const auto& bed : beds) {
                const auto [a, b] = limits(bed);
                const double off = (std::max)(bed.distance - under_ballast, 0.0) + 0.05;
                const double weight = 1.0 / (off * off);
                sum += std::clamp(*was, a, b) * weight;
                all += weight;
            }
            height = sum / all;
        }
        // The tracks beside: no higher over their bed than the ground is, no deeper under it.
        const auto nearest = std::min_element(beds.begin(), beds.end(), [](const Bed& a, const Bed& b) { return a.distance < b.distance; });
        for (const auto* n : beside) {
            if (n->over) continue;
            if (nearest->distance <= under_ballast && nearest->height <= n->height + crossing_height) continue;
            const double off = (std::max)(static_cast<double>(n->distance) - (std::max)(beside_width, lines[n->line].kept), 0.0) / settings.slope;
            height = std::clamp(height, (std::min)(*was, n->height - off), (std::max)(*was, n->height + off));
        }
        if (std::abs(height - *was) < least_change) continue;
        made.emplace(key, height);
        (height > *was ? out.fill : out.cut) += std::abs(height - *was) * spacing * spacing;
    }
    out.samples.reserve(made.size());
    for (const auto& [key, height] : made) out.samples.push_back({column_of(key), row_of(key), height});
    std::sort(out.samples.begin(), out.samples.end(), [](const GroundSample& a, const GroundSample& b) { return a.row != b.row ? a.row < b.row : a.column < b.column; });

    // The preview's sections, on the ground as it will be.
    const SampleReader now = [&](const std::int64_t column, const std::int64_t row) -> std::optional<double> {
        if (const auto it = made.find(key_of(column, row)); it != made.end()) return it->second;
        return ground(column, row);
    };
    for (std::uint32_t l = 0; l < lines.size(); ++l) {
        if (!lines[l].worked) continue;
        double next = 0.0, along = 0.0;
        for (std::size_t i = 0; i < pieces[l].size(); ++i) {
            const auto& piece = pieces[l][i];
            const double length = glm::length(piece.b - piece.a);
            if (length < 1e-9) continue;
            const auto ahead = (piece.b - piece.a) / length;
            const glm::dvec2 right{ahead.y, -ahead.x};
            const bool last = i + 1 == pieces[l].size() || glm::length(pieces[l][i + 1].a - piece.b) > 0.01;
            if (i > 0 && glm::length(pieces[l][i - 1].b - piece.a) > 0.01) next = along; // past a bridge
            while (next <= along + length + (last ? 1e-6 : -1e-6) || last) {
                const bool end = next > along + length - 1e-6;
                if (end && !last) break;
                const double s = end ? length : next - along;
                const auto axis = piece.a + ahead * s;
                const double level = piece.height_a + (piece.height_b - piece.height_a) * (s / length);
                TrackGroundSection section{.line = l, .axis = {axis.x, level, axis.y}};
                for (int side = 0; side < 2; ++side) {
                    const auto out_way = right * (side == 0 ? -1.0 : 1.0);
                    const auto point = [&](const double off) { return axis + out_way * off; };
                    const auto new_at = [&](const double off) { return grid_height(now, {point(off).x, point(off).y}); };
                    const auto old_at = [&](const double off) { return grid_height(ground, {point(off).x, point(off).y}); };
                    double edge = half;
                    for (const auto b : boxes_of[l])
                        while (edge < reach && box_distance(boxes[b], point(edge)) <= 0.0) edge += 0.5;
                    const auto old_edge = old_at(edge);
                    section.fill[side] = old_edge ? level - *old_edge : 0.0;
                    double foot = edge;
                    for (double off = edge; off <= edge + reach; off += 1.0) {
                        const auto a = new_at(off), b = old_at(off);
                        if (!a || !b) break;
                        foot = off;
                        if (std::abs(*a - *b) < 0.02) break;
                    }
                    section.edge[side] = {point(edge).x, level, point(edge).y};
                    section.foot[side] = {point(foot).x, new_at(foot).value_or(level), point(foot).y};
                }
                out.sections.push_back(section);
                if (end) break;
                next += section_step;
            }
            along += length;
        }
    }
    return out;
}

// ---- How far from the lines ---------------------------------------------

namespace {

constexpr double cell_size = 32.0;
[[nodiscard]] std::int64_t cell_at(const double metres) noexcept { return static_cast<std::int64_t>(std::floor(metres / cell_size)); }

} // namespace

TrackGroundReach::TrackGroundReach(const std::span<const TrackGroundLine> lines, const double reach) : reach_(reach) {
    for (const auto& line : lines) {
        if (!line.worked) continue;
        for (std::size_t i = 0; i + 1 < line.points.size(); ++i) {
            const auto a = plan(line.points[i]), b = plan(line.points[i + 1]);
            const auto low = glm::min(a, b) - reach, high = glm::max(a, b) + reach;
            if (area_.empty) area_ = {low, high, false};
            area_.low = glm::min(area_.low, low);
            area_.high = glm::max(area_.high, high);
            const auto number = static_cast<std::uint32_t>(pieces_.size());
            pieces_.push_back({a, b, line.points[i].y, line.points[i + 1].y});
            for (auto z = cell_at(low.y); z <= cell_at(high.y); ++z)
                for (auto x = cell_at(low.x); x <= cell_at(high.x); ++x) cells_.emplace_back(key_of(x, z), number);
        }
    }
    std::sort(cells_.begin(), cells_.end());
}

TrackGroundReach::Place TrackGroundReach::nearest(const glm::dvec2& point) const {
    Place best;
    const auto key = key_of(cell_at(point.x), cell_at(point.y));
    for (auto it = std::lower_bound(cells_.begin(), cells_.end(), std::pair{key, std::uint32_t{0}}); it != cells_.end() && it->first == key; ++it) {
        const auto& piece = pieces_[it->second];
        const auto d = piece.b - piece.a;
        const double squared = glm::dot(d, d);
        const double t = squared > 0.0 ? std::clamp(glm::dot(point - piece.a, d) / squared, 0.0, 1.0) : 0.0;
        const double distance = glm::length(point - (piece.a + d * t));
        if (distance < best.distance) best = {distance, piece.height_a + (piece.height_b - piece.height_a) * t};
    }
    if (best.distance > reach_) best.distance = infinity;
    return best;
}

} // namespace openrts::editor
