// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A road's mesh (road.hpp). The surface is a height over the plan, asked at
// (along, aside): the laid heights with the crown, brought to the rails'
// plane near a crossing and to the other road's surface near a mouth. Its
// rows run across the road; near a crossing they lean till they lie along
// the rails, so the deck between them has straight edges at any angle.

#include <openrts/track/road.hpp>

#include "structure_builder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <utility>

#include <glm/geometric.hpp>

namespace openrts::track {

namespace {

constexpr double pi = std::numbers::pi;
constexpr double degree = pi / 180.0;
constexpr double infinity = std::numeric_limits<double>::infinity();

constexpr double piece_length = 100.0;                   // m
constexpr std::array<float, 3> level_far{300.0f, 900.0f, 5000.0f};
constexpr int levels = 3;
// By the level: how far a row's chord may be from the curve, and the rows'
// step at most; near a crossing or a mouth.
constexpr std::array<double, levels> chord{0.015, 0.08, 0.4}, longest_step{5.0, 10.0, 25.0}, bent_step{1.0, 2.5, 6.0};

constexpr double shoulder_fall = 0.04; // rise per metre
constexpr double slope_out = 1.5;      // m the slope under the shoulder runs out ...
constexpr double slope_down = 0.55;    // ... and down: past the ground, gently: no kerb shows
constexpr double lip_height = 0.012;   // m the carriageway stands over the shoulder
constexpr double blend_reach = 9.0;    // m from a deck or another road: how far their plane is felt
constexpr double flat_fade = 10.0;     // m beside a crossroads

// White lines (GOST R 51256's shares): the middle one 1:3, whole near a
// crossing and a mouth; the edges'; the stop line's.
constexpr double line_half = 0.06, dash = 2.0, dash_gap = 6.0, edge_line_in = 0.18, edge_line_width = 0.12;
constexpr double whole_before_rails = 40.0, whole_before_road = 20.0;
constexpr double stop_before_rails = 5.8, stop_width = 0.4;

// A deck: the rails' heads and the grooves inside them, m from the axis.
constexpr double deck_inner = 0.665, deck_outer = 0.86, deck_under = 0.008, deck_thick = 0.17;
constexpr double deck_least = 0.95; // a deck that reaches less than this from its axis is not made
constexpr double narrow_between = 1.2; // m between two decks: decked too

glm::dvec2 plan_of(const glm::dvec3& p) { return {p.x, p.z}; }
double smooth_step(const double t) {
    const double x = std::clamp(t, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}
template <typename F> double halve(const F& f, double a, double b) {
    const bool rising = f(b) > 0.0;
    for (int i = 0; i < 40; ++i) {
        const double m = (a + b) * 0.5;
        ((f(m) > 0.0) == rising ? b : a) = m;
    }
    return (a + b) * 0.5;
}

bool hard(const RoadSurface s) { return s == RoadSurface::asphalt || s == RoadSurface::slabs; }

StructureStuff stuff_of(const RoadSurface s) {
    switch (s) {
    case RoadSurface::asphalt: return StructureStuff::asphalt;
    case RoadSurface::slabs: return StructureStuff::slabs;
    case RoadSurface::gravel: return StructureStuff::gravel;
    case RoadSurface::dirt: return StructureStuff::dirt;
    }
    return StructureStuff::asphalt;
}

} // namespace

std::size_t road_piece_count(const double length) noexcept {
    return (std::max)(std::size_t{1}, static_cast<std::size_t>(std::lround(length / piece_length)));
}

struct RoadShape::Impl {
    // The road.
    RoadSurface surface{};
    RoadMarking marking{};
    double half = 3.0, shoulder = 1.0, crown = 0.02, lip = 0.0;
    std::string material;
    double material_size = 4.0;
    RoadLine line;
    RoadSetting setting;
    std::size_t count = 1;
    std::pair<double, double> extent; // road_extent

    // A track it has a deck at.
    struct Deck {
        std::size_t index = 0; // in the road's list
        glm::dvec3 place{0.0};
        double heading = 0.0, grade = 0.0, tilt = 0.0, curvature = 0.0;
        double way = 1.0; // the rails' aside grows along the road, or falls (-1)
        double at = 0.0, sine = 1.0;
        double reach = road_deck_reach;
        // A place from its axis, + right.
        [[nodiscard]] double aside(const glm::dvec2& p) const {
            const auto d = p - plan_of(place);
            const auto r = right(heading);
            if (std::abs(curvature) < 1e-9) return glm::dot(d, r);
            const double radius = 1.0 / curvature;
            const double from = glm::length(d - r * radius);
            return radius > 0.0 ? radius - from : from + radius;
        }
        [[nodiscard]] double height(const glm::dvec2& p) const { return place.y + grade * glm::dot(p - plan_of(place), ahead(heading)) + tilt * aside(p); }
    };
    std::vector<Deck> decks;

    // Another road's edge this one ends at.
    struct Mouth {
        std::size_t neighbour = 0;
        double way = 1.0;    // this road comes to it (+1) or leaves it (-1)
        double side = 1.0;   // of the other road it is on, + right
        double base = 0.0;   // along this road: where the widening begins
        double edge[2]{};    // along the other: this road's left and right corner on its edge
        std::vector<glm::dvec2> bound[2]; // from the base to the other's edge, left and right
        std::vector<glm::dvec2> out[2];   // the ways out of them
        bool ok = false;
    };
    std::vector<Mouth> mouths;

    // Where a stretch of the surface ends: across the road, or along rails.
    struct Edge {
        double at = 0.0;
        int deck = -1;
        double aside = 0.0; // of the rails' axis, along this road's way
    };
    struct Stretch {
        Edge from, to;
        bool between = false; // two decks close by
        bool cap_from = false, cap_to = false; // nothing goes on there
    };
    std::vector<Stretch> stretches;

    // ---- The surface ----

    [[nodiscard]] glm::dvec2 place(const double s, double q) const {
        const auto pose = line.plan(s);
        return pose.position + right(pose.heading) * q;
    }

    // The crown's share here: none where another road goes over this one.
    [[nodiscard]] double flatness(const double s) const {
        double share = 1.0;
        for (const auto& mouth : setting.mouths) {
            if (mouth.side != 0) continue;
            const double away = (std::max)({mouth.from - s, s - mouth.to, 0.0});
            share = (std::min)(share, smooth_step(away / flat_fade));
        }
        return share;
    }

    // The planes near a place: how far each is felt, and what they give.
    [[nodiscard]] double top(const glm::dvec2& p, const double s, const double q) const {
        const double base = line.height(s) - crown * flatness(s) * std::abs(q);
        double sum = base, weight = 1.0;
        const auto feel = [&](const double away, const double height) -> bool {
            if (away >= blend_reach) return false;
            if (away < 1e-6) {
                sum = height;
                weight = 1.0;
                return true;
            }
            const double w = blend_reach / away - 1.0;
            sum += height * w;
            weight += w;
            return false;
        };
        for (const auto& deck : decks) {
            if (std::abs(s - deck.at) > 60.0) continue;
            if (feel((std::max)(std::abs(deck.aside(p)) - deck.reach, 0.0), deck.height(p))) return sum;
        }
        for (const auto& mouth : mouths) {
            const auto& n = setting.neighbours[mouth.neighbour];
            if (std::abs(s - n.join.at) > 60.0) continue;
            const auto foot = n.line.nearest(p);
            const double edge = n.width * 0.5;
            const double away = (std::max)(std::abs(foot.aside) - edge, 0.0);
            if (feel(away, n.line.height(foot.at) - n.crown * std::abs(foot.aside))) return sum;
        }
        return sum / weight;
    }
    // How near a deck: 1 at it, 0 some metres off (the shoulder comes up to it).
    [[nodiscard]] double by_deck(const glm::dvec2& p, const double s) const {
        double near = 0.0;
        for (const auto& deck : decks)
            if (std::abs(s - deck.at) < 60.0) near = (std::max)(near, 1.0 - smooth_step((std::abs(deck.aside(p)) - deck.reach) / 3.0));
        return near;
    }
    // The height of the road's body at any aside: the carriageway, the
    // shoulder (`under` the lip), the slope.
    [[nodiscard]] double height(const double s, const double q, const bool under) const {
        const double inside = std::clamp(q, -half, half);
        const auto p = place(s, q);
        double y = top(p, s, inside);
        const double past = std::abs(q) - half;
        if (past > 0.0 || under) {
            const double on = std::clamp(past, 0.0, shoulder);
            y -= (lip + shoulder_fall * on) * (1.0 - by_deck(p, s));
            if (past > shoulder) y -= (past - shoulder) * slope_down / slope_out;
        }
        return y;
    }
    [[nodiscard]] glm::dvec3 point(const double s, const double q, const bool under) const {
        const auto p = place(s, q);
        return {p.x, height(s, q, under), p.y};
    }
    // The normal of the strip between two asides.
    [[nodiscard]] glm::dvec3 normal(const double s, const double q, const double qa, const double qb, const bool under) const {
        const auto across = point(s, qb, under) - point(s, qa, under);
        const auto along = point(s + 0.5, q, under) - point(s - 0.5, q, under);
        const auto n = glm::cross(along, across);
        const double length = glm::length(n);
        return length > 1e-9 ? n / length : glm::dvec3{0.0, 1.0, 0.0};
    }

    // ---- Edges ----

    [[nodiscard]] double edge_at(const Edge& edge, const double q) const {
        if (edge.deck < 0) return edge.at;
        const auto& deck = decks[static_cast<std::size_t>(edge.deck)];
        const auto off = [&](const double s) { return deck.way * deck.aside(place(s, q)) - edge.aside; };
        // Newton's from the straight's answer.
        const auto pose = line.plan(deck.at);
        const double cosine = std::cos(pose.heading - deck.heading) * deck.way;
        double s = deck.at + (edge.aside - q * cosine) / deck.sine;
        for (int i = 0; i < 12; ++i) {
            const double f = off(s);
            if (std::abs(f) < 1e-7) break;
            const double slope = (off(s + 0.05) - off(s - 0.05)) / 0.1;
            if (std::abs(slope) < 0.1) break;
            s -= std::clamp(f / slope, -5.0, 5.0);
        }
        return s;
    }

    [[nodiscard]] double body() const { return half + shoulder; }

    void make_decks(const std::vector<RoadCrossing>& crossings) {
        const double least = std::sin(road_crossing_angle * degree);
        for (std::size_t i = 0; i < crossings.size(); ++i) {
            const auto& c = crossings[i];
            if (c.at < 0.0 || c.at > line.length()) continue;
            Deck deck{.index = i, .place = c.place, .heading = c.heading * degree, .grade = c.grade, .tilt = c.tilt, .curvature = c.curvature, .at = c.at};
            const double turn = line.plan(c.at).heading - deck.heading;
            deck.sine = std::abs(std::sin(turn));
            // Going on, the road's way right of the rails': their aside grows.
            deck.way = std::sin(turn) >= 0.0 ? 1.0 : -1.0;
            if (deck.sine < least) continue;
            decks.push_back(deck);
        }
        std::stable_sort(decks.begin(), decks.end(), [](const Deck& a, const Deck& b) { return a.at < b.at; });
        // Two tracks near: each deck to the middle between them.
        for (std::size_t i = 1; i < decks.size();) {
            auto& a = decks[i - 1];
            auto& b = decks[i];
            double apart = infinity;
            for (const double q : {-body(), 0.0, body()}) {
                const double from = edge_at({.at = 0.0, .deck = static_cast<int>(i - 1), .aside = 0.0}, q);
                const double to = edge_at({.at = 0.0, .deck = static_cast<int>(i), .aside = 0.0}, q);
                apart = (std::min)(apart, (to - from) * (std::min)(a.sine, b.sine));
            }
            const double each = apart * 0.5 - 0.01;
            if (each < deck_least) {
                decks.erase(decks.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            a.reach = (std::min)(a.reach, each);
            b.reach = (std::min)(b.reach, each);
            ++i;
        }
    }

    // The arcs from this road's edges to the other's.
    [[nodiscard]] Mouth make_mouth(const std::size_t neighbour, const double way, const double given_radius, const double room) const {
        Mouth mouth{.neighbour = neighbour, .way = way};
        const auto& n = setting.neighbours[neighbour];
        const double edge = n.width * 0.5;
        const double at = n.join.at;
        const auto beyond = [&](const double t) { return at - way * t; }; // t m before the other road, seen as this one comes
        const auto aside = [&](const glm::dvec2& p) { return n.line.nearest(p).aside; };
        mouth.side = aside(place(beyond(edge + 4.0), 0.0)) >= 0.0 ? 1.0 : -1.0;
        const double sine = (std::max)(std::abs(std::sin(line.plan(at).heading - n.line.plan(n.join.road_at).heading)), 0.2);
        for (double radius = given_radius; radius > 0.3; radius *= 0.75) {
            double foot[2]{};
            glm::dvec2 centre[2]{};
            bool found = true;
            double furthest = 0.0;
            for (int k = 0; k < 2; ++k) {
                const double hand = k == 0 ? -1.0 : 1.0;
                const double q = hand * (half + radius);
                const auto past = [&](const double t) { return mouth.side * aside(place(beyond(t), q)) - (edge + radius); };
                const double low = -(half + radius) * 2.0 / sine;
                double before = low;
                bool is = false;
                for (double t = low + 0.5; t < room + 0.5; t += 0.5) {
                    if (past(t) > 0.0 && past(before) <= 0.0) {
                        foot[k] = halve(past, before, t);
                        is = true;
                        break;
                    }
                    before = t;
                }
                if (!is) {
                    found = false;
                    break;
                }
                centre[k] = place(beyond(foot[k]), q);
                furthest = (std::max)(furthest, foot[k]);
            }
            if (!found || furthest > room) continue;
            mouth.base = beyond(furthest);
            for (int k = 0; k < 2; ++k) {
                const double hand = k == 0 ? -1.0 : 1.0;
                auto& bound = mouth.bound[k];
                auto& out = mouth.out[k];
                // Along this road's own edge as far as the arc.
                const double straight = furthest - foot[k];
                const int steps = straight > 0.05 ? (std::max)(1, static_cast<int>(std::ceil(straight / 2.0))) : 0;
                for (int i = 0; i < steps; ++i) {
                    const double s = beyond(furthest - straight * i / steps);
                    bound.push_back(place(s, hand * half));
                    out.push_back(right(line.plan(s).heading) * hand);
                }
                const auto from = place(beyond(foot[k]), hand * half) - centre[k];
                const auto there = n.line.nearest(centre[k]);
                const auto pose = n.line.plan(there.at);
                const auto to = pose.position + right(pose.heading) * (mouth.side * edge) - centre[k];
                mouth.edge[k] = there.at;
                const double a0 = std::atan2(from.x, from.y), sweep = wrap_angle(std::atan2(to.x, to.y) - a0);
                const int parts = (std::max)(3, static_cast<int>(std::ceil(std::abs(sweep) / (9.0 * degree))));
                for (int i = 0; i <= parts; ++i) {
                    const double a = a0 + sweep * i / parts;
                    const glm::dvec2 d{std::sin(a), std::cos(a)};
                    bound.push_back(centre[k] + d * radius);
                    out.push_back(-d);
                }
            }
            mouth.ok = true;
            return mouth;
        }
        return mouth;
    }

    void lay_out(const double radius) {
        struct Stop {
            double at = 0.0;
            int deck = -1;
            int before = -1, after = -1; // mouths
        };
        std::vector<Stop> stops;
        for (std::size_t d = 0; d < decks.size(); ++d) stops.push_back({.at = decks[d].at, .deck = static_cast<int>(d)});
        Edge at_start{.at = 0.0}, at_end{.at = line.length()};
        bool cap_start = true, cap_end = true;
        const auto add_mouth = [&](Mouth mouth) {
            mouths.push_back(std::move(mouth));
            return static_cast<int>(mouths.size() - 1);
        };
        for (std::size_t i = 0; i < setting.neighbours.size(); ++i) {
            const auto& join = setting.neighbours[i].join;
            const double before = std::clamp(join.at - 0.5, 0.0, 60.0), after = std::clamp(line.length() - join.at - 0.5, 0.0, 60.0);
            if (join.kind == RoadJoinKind::end) {
                auto mouth = make_mouth(i, 1.0, radius, before);
                cap_end = false;
                at_end.at = mouth.ok ? mouth.base : (std::min)(line.length(), join.at - setting.neighbours[i].width * 0.5);
                if (mouth.ok) add_mouth(std::move(mouth));
            } else if (join.kind == RoadJoinKind::start) {
                auto mouth = make_mouth(i, -1.0, radius, after);
                cap_start = false;
                at_start.at = mouth.ok ? mouth.base : (std::max)(0.0, join.at + setting.neighbours[i].width * 0.5);
                if (mouth.ok) add_mouth(std::move(mouth));
            } else {
                auto in = make_mouth(i, 1.0, radius, before);
                auto out = make_mouth(i, -1.0, radius, after);
                if (!in.ok || !out.ok) continue;
                Stop stop{.at = join.at};
                stop.before = add_mouth(std::move(in));
                stop.after = add_mouth(std::move(out));
                stops.push_back(stop);
            }
        }
        std::stable_sort(stops.begin(), stops.end(), [](const Stop& a, const Stop& b) { return a.at < b.at; });
        const auto spread = [&](const Edge& edge) {
            double low = infinity, high = -infinity;
            for (const double q : {-body() - slope_out, -half, 0.0, half, body() + slope_out}) {
                const double s = edge_at(edge, q);
                low = (std::min)(low, s);
                high = (std::max)(high, s);
            }
            return std::pair{low, high};
        };
        // A stretch leans from an end along rails to straight across, where there is room.
        const auto lay = [&](const Edge& from, const Edge& to, const bool cap_from, const bool cap_to) {
            const auto [from_low, from_high] = spread(from);
            const auto [to_low, to_high] = spread(to);
            const bool both = from.deck >= 0 && to.deck >= 0;
            const double fall_from = from.deck >= 0 ? (from_high - from_low) * 2.0 + 1.0 : 0.0;
            const double fall_to = to.deck >= 0 ? (to_high - to_low) * 2.0 + 1.0 : 0.0;
            if (to_low <= from_low + 1e-6 && to_high <= from_high + 1e-6) return;
            std::vector<Edge> edges{from};
            if (to_low - from_high > fall_from + fall_to + 0.5) {
                if (from.deck >= 0) edges.push_back({.at = from_high + fall_from});
                if (to.deck >= 0) edges.push_back({.at = to_low - fall_to});
            }
            edges.push_back(to);
            const double gap = both ? edge_at(to, 0.0) - edge_at(from, 0.0) : infinity;
            for (std::size_t i = 0; i + 1 < edges.size(); ++i)
                stretches.push_back({.from = edges[i],
                                     .to = edges[i + 1],
                                     .between = gap < narrow_between,
                                     .cap_from = cap_from && i == 0,
                                     .cap_to = cap_to && i + 2 == edges.size()});
        };
        Edge from = at_start;
        bool cap = cap_start;
        for (const auto& stop : stops) {
            if (stop.deck >= 0) {
                const auto& deck = decks[static_cast<std::size_t>(stop.deck)];
                lay(from, {.at = deck.at, .deck = stop.deck, .aside = -deck.reach}, cap, false);
                from = {.at = deck.at, .deck = stop.deck, .aside = deck.reach};
            } else {
                lay(from, {.at = mouths[static_cast<std::size_t>(stop.before)].base}, cap, false);
                from = {.at = mouths[static_cast<std::size_t>(stop.after)].base};
            }
            cap = false;
        }
        lay(from, at_end, cap, cap_end);
    }

    // ---- The mesh ----

    [[nodiscard]] std::size_t piece_of(const double s) const {
        const double u = std::clamp(s / line.length(), 0.0, 1.0) * static_cast<double>(count);
        return (std::min)(static_cast<std::size_t>(u), count - 1);
    }
    [[nodiscard]] double piece_start(const std::size_t piece) const { return line.length() * static_cast<double>(piece) / static_cast<double>(count); }

    [[nodiscard]] bool whole_line(const double s) const {
        for (const auto& deck : decks)
            if (std::abs(s - deck.at) < whole_before_rails) return true;
        for (const auto& mouth : mouths)
            if (std::abs(s - mouth.base) < whole_before_road) return true;
        for (const auto& mouth : setting.mouths)
            if (mouth.side == 0 && s > mouth.from - whole_before_road && s < mouth.to + whole_before_road) return true;
        return false;
    }
    [[nodiscard]] bool dashed(const double s) const { return std::fmod(s, dash + dash_gap) < dash; }
    // The lines across: before the first rail each way.
    struct Stop {
        double from = 0.0, to = 0.0;
        double side = 1.0;
    };
    [[nodiscard]] std::vector<Stop> stop_lines() const {
        std::vector<Stop> out;
        if (marking == RoadMarking::none) return out;
        for (std::size_t i = 0; i < decks.size(); ++i) {
            const double away = stop_before_rails / decks[i].sine;
            if (i == 0 || decks[i].at - decks[i - 1].at > 25.0) {
                const double s = decks[i].at - away;
                if (s - stop_width > 1.0) out.push_back({s - stop_width, s, 1.0});
            }
            if (i + 1 == decks.size() || decks[i + 1].at - decks[i].at > 25.0) {
                const double s = decks[i].at + away;
                if (s + stop_width < line.length() - 1.0) out.push_back({s, s + stop_width, -1.0});
            }
        }
        return out;
    }

    [[nodiscard]] glm::dvec2 wear(const double s, const double q) const {
        // One lane is half of the picture's two.
        const double lane = half * 2.0 < 4.5 ? 0.5 : 1.0;
        return {std::clamp((q / half * 0.5 + 0.5) * lane, 0.0, lane), s / 64.0};
    }

    // Metres over the surface: whole slabs from the road's edge; along it from
    // a place where every picture begins, so the numbers stay small.
    [[nodiscard]] double picture_start(const double s) const {
        const double whole = material.empty() ? 12.0 : material_size;
        return std::floor(s / whole) * whole;
    }
    [[nodiscard]] double picture_across(const double q) const {
        if (surface != RoadSurface::slabs || !material.empty()) return q;
        constexpr double slab = 1.75;
        const double wide = half * 2.0;
        return (q + half) * (std::max)(1.0, std::round(wide / slab)) * slab / wide;
    }

    void add_rows(Builder& out, const Stretch& stretch, const std::size_t piece, const int level, const std::vector<Stop>& stops) const {
        const double a0 = edge_at(stretch.from, 0.0), b0 = edge_at(stretch.to, 0.0);
        if (!(b0 > a0 + 1e-6)) return;
        const double first = (std::max)(piece_start(piece), a0), last = (std::min)(piece + 1 == count ? infinity : piece_start(piece + 1), b0);
        if (!(last > first + 1e-9)) return;
        const auto l = static_cast<std::size_t>(level);
        const bool lined = level == 0 && marking != RoadMarking::none && !stretch.between;
        // The rows, by their places on the axis.
        std::vector<double> marks{first, last};
        const auto mark = [&](const double s) {
            if (s > first + 0.01 && s < last - 0.01) marks.push_back(s);
        };
        if (lined) {
            for (double s = std::floor(first / (dash + dash_gap)) * (dash + dash_gap); s < last; s += dash + dash_gap) {
                const bool whole = whole_line(s + dash * 0.5) && whole_line(s + dash + dash_gap);
                if (whole) continue;
                mark(s);
                mark(s + dash);
            }
            for (const auto& stop : stops) mark(stop.from), mark(stop.to);
            for (const auto& mouth : setting.mouths) mark(mouth.from), mark(mouth.to);
        }
        // Where the surface bends to a deck or a road.
        const double bent = blend_reach + body();
        const auto bends = [&](const double s) {
            for (const auto& deck : decks)
                if (std::abs(s - deck.at) < bent / deck.sine) return true;
            for (const auto& mouth : mouths)
                if (std::abs(s - setting.neighbours[mouth.neighbour].join.at) < bent + setting.neighbours[mouth.neighbour].width * 0.5) return true;
            for (const auto& mouth : setting.mouths)
                if (mouth.side == 0 && s > mouth.from - flat_fade && s < mouth.to + flat_fade) return true;
            return false;
        };
        std::sort(marks.begin(), marks.end());
        std::vector<double> rows;
        for (std::size_t i = 0; i + 1 < marks.size(); ++i) {
            if (marks[i + 1] - marks[i] < 1e-6) continue;
            double s = marks[i];
            rows.push_back(s);
            while (true) {
                const double k = std::abs(line.at(s + 0.01).curvature);
                double step = longest_step[l];
                if (k > 1e-9) step = (std::min)(step, std::sqrt(8.0 * chord[l] / k));
                if (bends(s)) step = (std::min)(step, bent_step[l]);
                // The parts of an arc that begins within the step.
                const double next = std::abs(line.at((std::min)(s + step, marks[i + 1])).curvature);
                if (next > 1e-9) step = (std::min)(step, std::sqrt(8.0 * chord[l] / next));
                s += step;
                if (s > marks[i + 1] - step * 0.35) break;
                rows.push_back(s);
            }
        }
        rows.push_back(marks.back());

        // The strips across: their edges, what they are of.
        enum class Strip { side, middle, edge, skirt, shoulder };
        struct Column {
            double q = 0.0;
            Strip strip = Strip::side; // from it to the next
        };
        std::vector<Column> columns;
        const double b = body();
        columns.push_back({-b - slope_out, Strip::skirt});
        if (shoulder > 0.01) columns.push_back({-b, Strip::shoulder});
        columns.push_back({-half, Strip::side});
        const bool edges = lined && marking == RoadMarking::full && half > 1.5;
        if (edges) {
            columns.push_back({-half + edge_line_in, Strip::edge});
            columns.push_back({-half + edge_line_in + edge_line_width, Strip::side});
        }
        if (lined) {
            columns.push_back({-line_half, Strip::middle});
            columns.push_back({line_half, Strip::side});
        } else {
            columns.push_back({0.0, Strip::side});
        }
        if (edges) {
            columns.push_back({half - edge_line_in - edge_line_width, Strip::edge});
            columns.push_back({half - edge_line_in, Strip::side});
        }
        columns.push_back({half, shoulder > 0.01 ? Strip::shoulder : Strip::skirt});
        if (shoulder > 0.01) columns.push_back({b, Strip::skirt});
        columns.push_back({b + slope_out, Strip::side});

        const auto own = stretch.between ? (hard(surface) ? StructureStuff::concrete : StructureStuff::planks) : stuff_of(surface);
        const int own_material = material.empty() || stretch.between ? 0 : 1;
        const auto beside = surface == RoadSurface::dirt ? StructureStuff::dirt : StructureStuff::shoulder;
        const double v0 = picture_start(piece_start(piece));
        for (std::size_t c = 0; c + 1 < columns.size(); ++c) {
            const double qa = columns[c].q, qb = columns[c + 1].q;
            const auto strip = columns[c].strip;
            const bool under = strip == Strip::skirt || strip == Strip::shoulder;
            const double from_a = edge_at(stretch.from, qa), to_a = edge_at(stretch.to, qa);
            const double from_b = edge_at(stretch.from, qb), to_b = edge_at(stretch.to, qb);
            std::vector<std::uint32_t> left(rows.size()), right_(rows.size());
            for (std::size_t r = 0; r < rows.size(); ++r) {
                const double t = std::clamp((rows[r] - a0) / (b0 - a0), 0.0, 1.0);
                for (const bool other : {false, true}) {
                    const double q = other ? qb : qa;
                    const double s = other ? from_b + (to_b - from_b) * t : from_a + (to_a - from_a) * t;
                    glm::dvec2 across = wear(s, q);
                    if (strip == Strip::shoulder) across.x = std::clamp((std::abs(q) - half) / (std::max)(shoulder, 0.1), 0.0, 1.0);
                    else if (strip == Strip::skirt) across.x = 0.0; // the soil, its grass
                    (other ? right_ : left)[r] = out.vertex(point(s, q, under), normal(s, q, qa, qb, under), {under ? q : picture_across(q), s - v0}, across);
                }
            }
            for (std::size_t r = 0; r + 1 < rows.size(); ++r) {
                const double s = (rows[r] + rows[r + 1]) * 0.5;
                auto stuff = own;
                int with = own_material;
                if (under) {
                    stuff = strip == Strip::skirt ? StructureStuff::dirt : stretch.between ? own : beside;
                    with = 0;
                } else if (lined) {
                    bool painted = false;
                    if (strip == Strip::middle) {
                        painted = whole_line(s) || dashed(s);
                        for (const auto& mouth : setting.mouths)
                            if (mouth.side == 0 && s > mouth.from && s < mouth.to) painted = false;
                    } else if (strip == Strip::edge) {
                        painted = true;
                        const double side = qa > 0.0 ? 1.0 : -1.0;
                        for (const auto& mouth : setting.mouths)
                            if ((mouth.side == 0 || mouth.side * side > 0.0) && s > mouth.from && s < mouth.to) painted = false;
                    }
                    if (!painted && strip != Strip::edge && (!edges || std::abs(qa + qb) * 0.5 < half - edge_line_in - edge_line_width))
                        for (const auto& stop : stops)
                            if (s > stop.from && s < stop.to && (qa + qb) * stop.side > 0.0) painted = true;
                    if (painted) {
                        stuff = StructureStuff::paint;
                        with = 0;
                    }
                }
                out.quad(stuff, with, left[r], left[r + 1], right_[r + 1], right_[r]);
            }
            // The step down to the shoulder.
            if (lip > 0.0 && (strip == Strip::shoulder || (strip == Strip::skirt && shoulder <= 0.01))) {
                const bool on_right = qa > 0.0;
                const double q = on_right ? half : -half, out_q = on_right ? half + 0.004 : -half - 0.004;
                std::uint32_t was[2]{};
                for (std::size_t r = 0; r < rows.size(); ++r) {
                    const double s = on_right ? from_a + (to_a - from_a) * std::clamp((rows[r] - a0) / (b0 - a0), 0.0, 1.0)
                                              : from_b + (to_b - from_b) * std::clamp((rows[r] - a0) / (b0 - a0), 0.0, 1.0);
                    const auto over = point(s, q, false), foot = point(s, out_q, true);
                    const auto away = right(line.plan(s).heading) * (on_right ? 1.0 : -1.0);
                    const auto n = glm::normalize(glm::dvec3{away.x, 0.5, away.y});
                    const auto worn = wear(s, q);
                    const std::uint32_t now[2]{out.vertex(over, n, {picture_across(q), s - v0}, worn), out.vertex(foot, n, {picture_across(q) + (on_right ? lip : -lip), s - v0}, worn)};
                    if (r > 0) {
                        if (on_right) out.quad(own, own_material, was[0], now[0], now[1], was[1]);
                        else out.quad(own, own_material, was[1], now[1], now[0], was[0]);
                    }
                    was[0] = now[0], was[1] = now[1];
                }
            }
            // An end where nothing goes on: down into the ground.
            for (const bool end : {false, true}) {
                if (end ? !(stretch.cap_to && last >= b0 - 1e-9) : !(stretch.cap_from && first <= a0 + 1e-9)) continue;
                const auto pose = line.plan(end ? b0 : a0);
                const auto way = ahead(pose.heading) * (end ? 1.0 : -1.0);
                const glm::dvec3 n = glm::normalize(glm::dvec3{way.x * slope_down, slope_out, way.y * slope_down});
                std::uint32_t at[4]{};
                for (int k = 0; k < 4; ++k) {
                    const double q = k == 0 || k == 3 ? qa : qb;
                    const double s = end ? b0 : a0;
                    auto p = point(s, q, under);
                    const double run = k >= 2 ? slope_out * 0.75 : 0.0;
                    p.x += way.x * run, p.z += way.y * run, p.y -= run * slope_down / slope_out;
                    at[k] = out.vertex(p, n, {q, s - v0 + (end ? run : -run)}, {0.0, s / 64.0});
                }
                out.quad(StructureStuff::dirt, 0, at[0], at[1], at[2], at[3]);
            }
        }
    }

    void add_deck(Builder& out, const std::size_t d, const int level) const {
        const auto& deck = decks[d];
        const auto stuff = hard(surface) ? StructureStuff::concrete : StructureStuff::planks;
        struct Slab {
            double from, to;
        };
        std::vector<Slab> slabs;
        if (level == levels - 1) slabs = {{-deck.reach, deck.reach}};
        else slabs = {{-deck.reach, -deck_outer}, {-deck_inner, deck_inner}, {deck_outer, deck.reach}};
        const double drop = level == levels - 1 ? 0.03 : deck_under;
        const double b = body();
        const int parts = level == 0 ? (std::max)(2, static_cast<int>(std::ceil(2.0 * b / 1.5))) : 2;
        const auto along = ahead(deck.heading);
        const glm::dvec3 up = glm::normalize(glm::cross(glm::dvec3{along.x, deck.grade, along.y},
                                                        glm::dvec3{right(deck.heading).x, deck.tilt, right(deck.heading).y}));
        for (const auto& slab : slabs) {
            // Columns across the road, two edges along the rails.
            std::vector<glm::dvec3> edge[2];
            std::vector<glm::dvec2> worn[2]; // as on the road
            for (int k = 0; k <= parts; ++k) {
                const double q = -b + 2.0 * b * k / parts;
                for (int e = 0; e < 2; ++e) {
                    const double s = edge_at({.at = deck.at, .deck = static_cast<int>(d), .aside = e == 0 ? slab.from : slab.to}, q);
                    const auto p = place(s, q);
                    edge[e].push_back({p.x, deck.height(p) - drop, p.y});
                    worn[e].push_back(wear(s, q));
                }
            }
            const auto uv = [&](const glm::dvec3& p) {
                const auto r = plan_of(p) - plan_of(deck.place);
                return glm::dvec2{glm::dot(r, along), deck.aside(plan_of(p))};
            };
            std::vector<std::uint32_t> top[2];
            for (int e = 0; e < 2; ++e)
                for (int k = 0; k <= parts; ++k)
                    top[e].push_back(out.vertex(edge[e][static_cast<std::size_t>(k)], up, uv(edge[e][static_cast<std::size_t>(k)]), worn[e][static_cast<std::size_t>(k)]));
            for (std::size_t k = 0; k + 1 < top[0].size(); ++k) out.quad(stuff, 0, top[0][k], top[1][k], top[1][k + 1], top[0][k + 1]);
            if (level != 0) continue;
            // Its sides: along the grooves and at the road's edges.
            const auto side = [&](const glm::dvec3& p, const glm::dvec3& q, const glm::dvec2& way) {
                const glm::dvec3 n{way.x, 0.0, way.y};
                const auto under = glm::dvec3{0.0, deck_thick, 0.0};
                const double length = glm::length(q - p);
                const auto a1 = out.vertex(p, n, {0.0, 0.0}, {0.0, 0.0}), b1 = out.vertex(q, n, {length, 0.0}, {0.0, 0.0});
                const auto b2 = out.vertex(q - under, n, {length, deck_thick}, {0.0, 0.0}), a2 = out.vertex(p - under, n, {0.0, deck_thick}, {0.0, 0.0});
                out.quad(stuff, 0, a1, b1, b2, a2);
            };
            const auto across = right(deck.heading) * deck.way;
            for (std::size_t k = 0; k + 1 < edge[0].size(); ++k) {
                side(edge[0][k], edge[0][k + 1], -across);
                side(edge[1][k], edge[1][k + 1], across);
            }
            const auto r = right(line.plan(deck.at).heading);
            side(edge[0].front(), edge[1].front(), -r);
            side(edge[0].back(), edge[1].back(), r);
        }
    }

    // Past the road's ends too: its line goes on straight.
    [[nodiscard]] std::pair<double, double> along_and_aside(const glm::dvec2& p) const {
        const auto foot = line.nearest(p);
        if (foot.at > 1e-6 && foot.at < line.length() - 1e-6) return {foot.at, foot.aside};
        const auto pose = line.plan(foot.at);
        return {foot.at + glm::dot(p - pose.position, ahead(pose.heading)), foot.aside};
    }

    void add_mouth(Builder& out, const Mouth& mouth, const int level) const {
        const auto& n = setting.neighbours[mouth.neighbour];
        const int rows = level == 0 ? 12 : level == 1 ? 6 : 3, columns = level == 0 ? 8 : level == 1 ? 4 : 2;
        // The bounds in as many parts, evenly along each.
        const auto even = [&](const std::vector<glm::dvec2>& from, const int parts, std::vector<glm::dvec2>* follow, const std::vector<glm::dvec2>* ways) {
            std::vector<double> run{0.0};
            for (std::size_t i = 0; i + 1 < from.size(); ++i) run.push_back(run.back() + glm::length(from[i + 1] - from[i]));
            std::vector<glm::dvec2> made;
            std::size_t i = 0;
            for (int k = 0; k <= parts; ++k) {
                const double want = run.back() * k / parts;
                while (i + 2 < run.size() && run[i + 1] < want) ++i;
                const double span = run[i + 1] - run[i];
                const double t = span > 1e-9 ? std::clamp((want - run[i]) / span, 0.0, 1.0) : 0.0;
                made.push_back(from[i] + (from[i + 1] - from[i]) * t);
                if (follow && ways) follow->push_back(glm::normalize((*ways)[i] + ((*ways)[i + 1] - (*ways)[i]) * t));
            }
            return made;
        };
        std::vector<glm::dvec2> bound[2], ways[2];
        for (int k = 0; k < 2; ++k) bound[k] = even(mouth.bound[k], rows, &ways[k], &mouth.out[k]);
        const double edge = n.width * 0.5;
        const auto end_at = [&](const double v) {
            const auto pose = n.line.plan(mouth.edge[0] + (mouth.edge[1] - mouth.edge[0]) * v);
            return pose.position + right(pose.heading) * (mouth.side * edge);
        };
        const auto start_at = [&](const double v) { return place(mouth.base, -half + 2.0 * half * v); };
        const auto patch = [&](const double u, const double v, const int row) {
            const auto l = bound[0][static_cast<std::size_t>(row)], r = bound[1][static_cast<std::size_t>(row)];
            return l * (1.0 - v) + r * v + start_at(v) * (1.0 - u) + end_at(v) * u
                 - ((start_at(0.0) * (1.0 - v) + start_at(1.0) * v) * (1.0 - u) + (end_at(0.0) * (1.0 - v) + end_at(1.0) * v) * u);
        };
        const auto high = [&](const glm::dvec2& p) {
            const auto [s, q] = along_and_aside(p);
            return top(p, s, std::clamp(q, -half, half));
        };
        const auto up_at = [&](const glm::dvec2& p) {
            constexpr double e = 0.4;
            const double dx = high({p.x + e, p.y}) - high({p.x - e, p.y}), dz = high({p.x, p.y + e}) - high({p.x, p.y - e});
            return glm::normalize(glm::dvec3{-dx / (2.0 * e), 1.0, -dz / (2.0 * e)});
        };
        const double v0 = picture_start(mouth.base);
        // (Its wear by the share of the width there: its edges alone are dusty.)
        const auto put = [&](const glm::dvec2& p, const double lower, const double v) {
            const auto [s, q] = along_and_aside(p);
            return out.vertex({p.x, high(p) - lower, p.y}, up_at(p), {picture_across(q), s - v0}, wear(s, -half + 2.0 * half * v));
        };
        const auto stuff = stuff_of(surface);
        const int with = material.empty() ? 0 : 1;
        std::vector<std::uint32_t> before;
        for (int row = 0; row <= rows + 1; ++row) {
            std::vector<std::uint32_t> now;
            for (int c = 0; c <= columns; ++c) {
                const double v = static_cast<double>(c) / columns;
                if (row <= rows) {
                    now.push_back(put(patch(static_cast<double>(row) / rows, v, row), row == rows ? 0.002 : 0.0, v));
                } else {
                    // Under the other road's edge, so nothing shows between them.
                    const auto pose = n.line.plan(mouth.edge[0] + (mouth.edge[1] - mouth.edge[0]) * v);
                    now.push_back(put(pose.position + right(pose.heading) * (mouth.side * (edge - 0.3)), 0.03, v));
                }
            }
            if (row > 0)
                for (int c = 0; c < columns; ++c) {
                    const auto k = static_cast<std::size_t>(c);
                    out.quad(stuff, with, before[k], now[k], now[k + 1], before[k + 1]);
                }
            before = std::move(now);
        }
        // The shoulder and its slope along each bound, sinking under the other road's.
        const auto beside = surface == RoadSurface::dirt ? StructureStuff::dirt : StructureStuff::shoulder;
        for (int k = 0; k < 2; ++k) {
            std::array<std::uint32_t, 3> was{};
            std::array<std::uint32_t, 2> was_slope{}, was_lip{};
            // Its picture runs along the arc, on from the road's.
            const double on = glm::dot(bound[k].back() - bound[k].front(), ahead(line.plan(mouth.base).heading)) < 0.0 ? -1.0 : 1.0;
            double run = 0.0;
            for (int row = 0; row <= rows; ++row) {
                const double u = static_cast<double>(row) / rows;
                const auto p = bound[k][static_cast<std::size_t>(row)], d = ways[k][static_cast<std::size_t>(row)];
                const double y = high(p) - lip - (row == rows ? 0.004 : 0.0);
                if (row > 0) run += glm::length(p - bound[k][static_cast<std::size_t>(row) - 1]);
                const double along = mouth.base - v0 + on * run;
                const auto edge_p = p + d * shoulder, foot = p + d * (shoulder + slope_out);
                const double edge_y = y - shoulder_fall * shoulder - 0.035 * u * u, foot_y = edge_y - slope_down;
                const glm::dvec3 n1 = glm::normalize(glm::dvec3{d.x * shoulder_fall, 1.0, d.y * shoulder_fall});
                const glm::dvec3 n2 = glm::normalize(glm::dvec3{d.x * slope_down, slope_out, d.y * slope_down});
                const std::array now{out.vertex({p.x, y, p.y}, n1, {half, along}, {0.0, along / 64.0}),
                                     out.vertex({edge_p.x, edge_y, edge_p.y}, n1, {half + shoulder, along}, {1.0, along / 64.0}), 0u};
                const std::array slope{out.vertex({edge_p.x, edge_y, edge_p.y}, n2, {half + shoulder, along}, {0.0, along / 64.0}),
                                       out.vertex({foot.x, foot_y, foot.y}, n2, {half + shoulder + slope_out, along}, {0.0, along / 64.0})};
                const auto lip_foot = p + d * 0.004;
                const glm::dvec3 n0 = glm::normalize(glm::dvec3{d.x, 0.5, d.y});
                const auto worn = wear(mouth.base, k == 0 ? -half : half);
                const std::array lip_now{out.vertex({p.x, high(p), p.y}, n0, {half, along}, worn), out.vertex({lip_foot.x, y, lip_foot.y}, n0, {half + lip, along}, worn)};
                if (row > 0) {
                    if (lip > 0.0) out.quad(stuff, with, was_lip[0], lip_now[0], lip_now[1], was_lip[1]);
                    if (shoulder > 0.01) out.quad(beside, 0, was[0], now[0], now[1], was[1]);
                    out.quad(StructureStuff::dirt, 0, was_slope[0], slope[0], slope[1], was_slope[1]);
                }
                was = now;
                was_slope = slope;
                was_lip = lip_now;
            }
        }
    }

    [[nodiscard]] StructureShape piece(const std::size_t index, const glm::dvec3& origin) const {
        StructureShape shape;
        if (!line.ok() || index >= count) return shape;
        Builder out(shape, origin);
        if (!material.empty()) shape.materials.push_back({material, static_cast<float>(material_size)});
        const auto stops = stop_lines();
        for (int level = 0; level < levels; ++level) {
            for (const auto& stretch : stretches) add_rows(out, stretch, index, level, stops);
            for (std::size_t d = 0; d < decks.size(); ++d)
                if (piece_of(decks[d].at) == index) add_deck(out, d, level);
            for (const auto& mouth : mouths)
                if (piece_of(mouth.base) == index) add_mouth(out, mouth, level);
            out.end_level(level);
        }
        shape.level_distances.assign(level_far.begin(), level_far.end());
        // What it covers, in boxes along it.
        const double from = (std::max)(piece_start(index), extent.first), to = (std::min)(piece_start(index + 1), extent.second);
        const double sharp = line.sharpest();
        const double step = sharp < 200.0 ? 5.0 : 12.0;
        const int parts = static_cast<int>(std::ceil((to - from) / step));
        for (int i = 0; i < parts; ++i) {
            const auto a = line.plan(from + (to - from) * i / parts).position, b = line.plan(from + (to - from) * (i + 1) / parts).position;
            const auto d = b - a;
            const double length = glm::length(d);
            if (length < 1e-6) continue;
            const auto middle = (a + b) * 0.5 - plan_of(origin);
            shape.footprint.push_back({{static_cast<float>(middle.x), static_cast<float>(middle.y)},
                                       {static_cast<float>(d.x / length), static_cast<float>(d.y / length)},
                                       static_cast<float>(length * 0.5 + 0.3),
                                       static_cast<float>(half + (std::max)(shoulder * 0.6, 0.1))});
        }
        shape.hash = shape_hash(shape);
        return shape;
    }
};

RoadShape::RoadShape(const RoadFields& road, RoadLine line, RoadSetting setting) : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.surface = road.surface;
    impl.marking = hard(road.surface) ? road.marking : RoadMarking::none;
    impl.half = std::clamp(road.width, road_width_least, road_width_most) * 0.5;
    impl.shoulder = std::clamp(road.shoulder, 0.0, road_shoulder_most);
    impl.crown = road_crown(road.surface);
    impl.lip = hard(road.surface) ? lip_height : 0.0;
    impl.material = road.material.path;
    impl.material_size = std::clamp(road.material_size, 0.1, 100.0);
    impl.line = std::move(line);
    impl.setting = std::move(setting);
    if (!impl.line.ok()) return;
    impl.count = road_piece_count(impl.line.length());
    impl.extent = road_extent(road, impl.line.length());
    impl.make_decks(road.crossings);
    impl.lay_out(std::clamp(road.join_radius, 1.0, 50.0));
}
RoadShape::~RoadShape() = default;
RoadShape::RoadShape(RoadShape&&) noexcept = default;
RoadShape& RoadShape::operator=(RoadShape&&) noexcept = default;

const RoadLine& RoadShape::line() const noexcept { return impl_->line; }
std::size_t RoadShape::pieces() const noexcept { return impl_->line.ok() ? impl_->count : 0; }
glm::dvec3 RoadShape::piece_origin(const std::size_t piece) const {
    return impl_->line.at((impl_->piece_start(piece) + impl_->piece_start(piece + 1)) * 0.5).position;
}
StructureShape RoadShape::piece(const std::size_t piece) const { return impl_->piece(piece, piece_origin(piece)); }

double RoadShape::surface(const double at, const double aside) const {
    const auto& impl = *impl_;
    const auto p = impl.place(at, aside);
    for (const auto& deck : impl.decks)
        if (std::abs(at - deck.at) < 60.0 && std::abs(deck.aside(p)) <= deck.reach) return deck.height(p) - deck_under;
    return impl.height(at, aside, std::abs(aside) > impl.half);
}

std::vector<std::size_t> RoadShape::decks() const {
    std::vector<std::size_t> out;
    for (const auto& deck : impl_->decks) out.push_back(deck.index);
    return out;
}

std::vector<RoadMouth> RoadShape::mouths_on_neighbours() const {
    std::vector<RoadMouth> out(impl_->setting.neighbours.size());
    for (const auto& mouth : impl_->mouths) {
        auto& there = out[mouth.neighbour];
        const auto [low, high] = std::minmax(mouth.edge[0], mouth.edge[1]);
        if (there.to > there.from) there = {(std::min)(there.from, low), (std::max)(there.to, high), 0};
        else there = {low, high, mouth.side > 0.0 ? 1 : -1};
    }
    return out;
}

// ---- The scene's roads ---------------------------------------------------------

struct RoadScene::Impl {
    struct Entry {
        const scene::Object* object = nullptr;
        const TrackRoad* road = nullptr;
        RoadLine line;
    };
    std::map<scene::ObjectId, Entry> roads;
    // The mouths on each road, by it.
    std::map<scene::ObjectId, std::vector<RoadMouth>> mouths;

    [[nodiscard]] std::vector<RoadNeighbour> neighbours(const Entry& entry) const {
        std::vector<RoadNeighbour> out;
        for (const auto& join : entry.road->joins) {
            const auto it = roads.find(join.road.id);
            if (it == roads.end() || it->first == entry.object->id() || !it->second.line.ok()) continue;
            const auto& other = it->second;
            RoadNeighbour n;
            n.join = join;
            n.line = other.line.moved(other.object->transform(), entry.object->transform());
            n.width = std::clamp(other.road->width, road_width_least, road_width_most);
            n.shoulder = std::clamp(other.road->shoulder, 0.0, road_shoulder_most);
            n.crown = join.kind == RoadJoinKind::across ? 0.0 : road_crown(other.road->surface);
            out.push_back(std::move(n));
        }
        return out;
    }
};

RoadScene::RoadScene(const scene::Scene& scene) : impl_(std::make_unique<Impl>()) {
    for (const auto* object : scene.ordered()) {
        const auto* road = object->get<TrackRoad>();
        if (!road || object->parent() || !object->active_in_hierarchy()) continue;
        impl_->roads[object->id()] = {object, road, RoadLine(*road)};
    }
    for (const auto& [id, entry] : impl_->roads) {
        if (entry.road->joins.empty() || !entry.line.ok()) continue;
        RoadSetting setting{.neighbours = impl_->neighbours(entry), .mouths = {}};
        if (setting.neighbours.empty()) continue;
        std::vector<scene::ObjectId> to;
        for (const auto& n : setting.neighbours) to.push_back(n.join.road.id);
        const RoadShape shape(*entry.road, entry.line, std::move(setting));
        const auto mouths = shape.mouths_on_neighbours();
        for (std::size_t i = 0; i < mouths.size(); ++i)
            if (mouths[i].to > mouths[i].from) impl_->mouths[to[i]].push_back(mouths[i]);
    }
}
RoadScene::~RoadScene() = default;

const RoadLine* RoadScene::line(const scene::ObjectId road) const {
    const auto it = impl_->roads.find(road);
    return it == impl_->roads.end() ? nullptr : &it->second.line;
}

RoadSetting RoadScene::setting(const scene::Object& road) const {
    RoadSetting out;
    const auto it = impl_->roads.find(road.id());
    if (it == impl_->roads.end()) return out;
    out.neighbours = impl_->neighbours(it->second);
    if (const auto m = impl_->mouths.find(road.id()); m != impl_->mouths.end()) out.mouths = m->second;
    return out;
}

std::uint64_t RoadScene::key(const scene::Object& object) const {
    Hash hash;
    const auto it = impl_->roads.find(object.id());
    if (it == impl_->roads.end()) return hash.value;
    const auto add_road = [&](const TrackRoad& r) {
        for (const double v : {static_cast<double>(r.surface), r.width, static_cast<double>(r.marking), r.shoulder, r.join_radius, r.material_size}) hash.add(v);
        hash.add(r.material.path);
        hash.add(std::uint64_t{r.points.size()});
        for (const auto& p : r.points)
            for (const double v : {p.place.x, p.place.y, p.place.z, p.radius}) hash.add(v);
        hash.add(std::uint64_t{r.levels.size()});
        for (const double v : r.levels) hash.add(v);
        for (const auto& c : r.crossings)
            for (const double v : {c.at, c.place.x, c.place.y, c.place.z, c.heading, c.grade, c.tilt, c.curvature}) hash.add(v);
        for (const auto& j : r.joins) {
            hash.add(std::uint64_t{j.road.id});
            for (const double v : {static_cast<double>(j.kind), j.at, j.road_at}) hash.add(v);
        }
    };
    const auto add_transform = [&](const scene::Transform& t) {
        for (const double v : {t.position.x, t.position.y, t.position.z, static_cast<double>(t.rotation.x), static_cast<double>(t.rotation.y),
                               static_cast<double>(t.rotation.z), static_cast<double>(t.rotation.w), static_cast<double>(t.scale.x),
                               static_cast<double>(t.scale.y), static_cast<double>(t.scale.z)})
            hash.add(v);
    };
    add_road(*it->second.road);
    bool placed = false;
    for (const auto& join : it->second.road->joins) {
        const auto other = impl_->roads.find(join.road.id);
        if (other == impl_->roads.end()) continue;
        add_road(*other->second.road);
        add_transform(other->second.object->transform());
        placed = true;
    }
    // Its own place counts only beside another's.
    if (placed) add_transform(object.transform());
    if (const auto m = impl_->mouths.find(object.id()); m != impl_->mouths.end())
        for (const auto& mouth : m->second)
            for (const double v : {mouth.from, mouth.to, static_cast<double>(mouth.side)}) hash.add(v);
    return hash.value;
}

} // namespace openrts::track
