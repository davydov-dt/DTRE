// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Diamond crossings found on a route's track (include/openrts/simulation/diamonds.hpp).

#include <openrts/simulation/diamonds.hpp>

#include <openrts/simulation/track_network.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>

namespace openrts::simulation {
namespace {

constexpr double cell_m = 16.0;     // the search grid
constexpr double same_m = 10.0;     // two crossings of one pair of nodes nearer than this are one
constexpr double junction_m = 5.0;  // a crossing this near a junction both nodes leave is that junction

struct Sample {
    double x = 0.0, z = 0.0; // metres from the origin tile's corner
    double offset = 0.0;     // along the node
};

struct Line {
    std::uint32_t node = 0;
    std::vector<Sample> points;
};

struct Segment {
    std::uint32_t line = 0;
    std::uint32_t i = 0; // points[i] .. points[i + 1]
};

[[nodiscard]] std::int64_t cell_key(const std::int64_t cx, const std::int64_t cz) {
    return (cx << 32) ^ static_cast<std::int64_t>(static_cast<std::uint32_t>(cz));
}

[[nodiscard]] std::int64_t cell_of(const double v) { return static_cast<std::int64_t>(std::floor(v / cell_m)); }

struct Finder {
    const TrackNetwork& net;
    const DiamondOptions& opt;
    std::optional<std::array<std::int32_t, 2>> origin;
    std::vector<Line> lines;
    std::unordered_map<std::uint32_t, std::uint32_t> line_of; // vector node -> its line
    std::unordered_map<std::int64_t, std::vector<Segment>> grid;

    [[nodiscard]] std::array<double, 2> plan(const TrackPoint& p) {
        if (!origin) origin = std::array<std::int32_t, 2>{p.tile_x, p.tile_z};
        return {static_cast<double>(p.tile_x - (*origin)[0]) * tile_size + p.x, static_cast<double>(p.tile_z - (*origin)[1]) * tile_size + p.z};
    }

    void sample() {
        for (std::uint32_t i = 1; i < net.node_count(); ++i) {
            const auto* n = net.node(i);
            if (!n || n->kind != formats::TrackNodeKind::vector || n->sections.empty() || n->length <= 0.0) continue;
            std::vector<double> at;
            for (const auto& s : n->sections) at.push_back(s.start);
            for (double o = 0.0; o < n->length; o += opt.sample_m) at.push_back(o);
            at.push_back(n->length);
            std::sort(at.begin(), at.end());
            at.erase(std::unique(at.begin(), at.end(), [](const double a, const double b) { return std::abs(a - b) < 0.05; }), at.end());
            Line line;
            line.node = i;
            for (const double o : at)
                if (const auto p = net.point(i, o)) {
                    const auto xz = plan(*p);
                    line.points.push_back({xz[0], xz[1], o});
                }
            if (line.points.size() < 2) continue;
            line_of[i] = static_cast<std::uint32_t>(lines.size());
            lines.push_back(std::move(line));
        }
        for (std::uint32_t l = 0; l < lines.size(); ++l) {
            const auto& pts = lines[l].points;
            for (std::uint32_t i = 0; i + 1 < pts.size(); ++i) {
                const auto x0 = cell_of(std::min(pts[i].x, pts[i + 1].x)), x1 = cell_of(std::max(pts[i].x, pts[i + 1].x));
                const auto z0 = cell_of(std::min(pts[i].z, pts[i + 1].z)), z1 = cell_of(std::max(pts[i].z, pts[i + 1].z));
                for (auto cx = x0; cx <= x1; ++cx)
                    for (auto cz = z0; cz <= z1; ++cz) grid[cell_key(cx, cz)].push_back({l, i});
            }
        }
    }

    // The junction and end nodes a vector node runs between.
    [[nodiscard]] std::vector<std::uint32_t> ends(const std::uint32_t node) const {
        std::vector<std::uint32_t> out;
        if (const auto* n = net.node(node))
            for (const auto& pin : n->pins) out.push_back(pin.node);
        return out;
    }

    // A piece of track no junction joins (end nodes at both its ends): a turntable's or a transfer
    // table's track, a museum's. No route runs over it, so a crossing of it is no diamond.
    [[nodiscard]] bool island(const std::uint32_t node) const {
        const auto* n = net.node(node);
        if (!n) return true;
        for (const auto& pin : n->pins) {
            const auto* e = net.node(pin.node);
            if (e && e->kind != formats::TrackNodeKind::end) return false;
        }
        return true;
    }

    // The other track near a diamond: its node and the nodes joined to its ends, not `mine`.
    [[nodiscard]] std::vector<std::uint32_t> track_of(const std::uint32_t other, const std::uint32_t mine) const {
        std::vector<std::uint32_t> out{other};
        for (const auto e : ends(other))
            if (const auto* n = net.node(e))
                for (const auto& pin : n->pins)
                    if (pin.node != mine && std::find(out.begin(), out.end(), pin.node) == out.end()) {
                        const auto* v = net.node(pin.node);
                        if (v && v->kind == formats::TrackNodeKind::vector) out.push_back(pin.node);
                    }
        return out;
    }

    // From a point to the nearest of these nodes' centre lines, up to `reach` m (beyond: reach).
    [[nodiscard]] double distance(const std::array<double, 2>& p, const std::vector<std::uint32_t>& nodes, const double reach) const {
        double best = reach;
        const auto x0 = cell_of(p[0] - reach), x1 = cell_of(p[0] + reach);
        const auto z0 = cell_of(p[1] - reach), z1 = cell_of(p[1] + reach);
        for (auto cx = x0; cx <= x1; ++cx)
            for (auto cz = z0; cz <= z1; ++cz) {
                const auto it = grid.find(cell_key(cx, cz));
                if (it == grid.end()) continue;
                for (const auto& s : it->second) {
                    const auto& line = lines[s.line];
                    if (std::find(nodes.begin(), nodes.end(), line.node) == nodes.end()) continue;
                    const auto& a = line.points[s.i];
                    const auto& b = line.points[s.i + 1];
                    const double dx = b.x - a.x, dz = b.z - a.z;
                    const double l2 = dx * dx + dz * dz;
                    double t = l2 > 0.0 ? ((p[0] - a.x) * dx + (p[1] - a.z) * dz) / l2 : 0.0;
                    t = std::clamp(t, 0.0, 1.0);
                    best = std::min(best, std::hypot(p[0] - (a.x + t * dx), p[1] - (a.z + t * dz)));
                }
            }
        return best;
    }

    // The span of `node` around `at` that the other track fouls.
    void span(DiamondSide& side, const std::uint32_t other) {
        const auto* n = net.node(side.node);
        const double length = n ? n->length : 0.0;
        const auto track = track_of(other, side.node);
        const auto fouls = [&](const double s) {
            const auto p = net.point(side.node, s);
            return p && distance(plan(*p), track, opt.spacing_m) < opt.spacing_m;
        };
        constexpr double step = 0.5;
        for (const int dir : {-1, +1}) {
            double inside = side.at; // fouls
            double edge = side.at;
            while (true) {
                double next = inside + dir * step;
                const bool at_end = dir < 0 ? next <= 0.0 : next >= length;
                if (at_end) next = dir < 0 ? 0.0 : length;
                if (std::abs(next - side.at) >= opt.max_half_m) {
                    edge = side.at + dir * opt.max_half_m;
                    break;
                }
                if (!fouls(next)) {
                    double lo = inside, hi = next; // fouls at lo, not at hi
                    for (int k = 0; k < 6; ++k) {
                        const double mid = (lo + hi) / 2;
                        (fouls(mid) ? lo : hi) = mid;
                    }
                    edge = hi;
                    break;
                }
                if (at_end) {
                    edge = next; // it fouls up to the node's end: the junction there takes the rest
                    break;
                }
                inside = next;
            }
            (dir < 0 ? side.from : side.to) = std::clamp(edge, 0.0, length);
        }
        if (side.from > side.at) side.from = side.at;
        if (side.to < side.at) side.to = side.at;
    }

    [[nodiscard]] static double angle_of(const double ax, const double az, const double bx, const double bz) {
        const double la = std::hypot(ax, az), lb = std::hypot(bx, bz);
        if (la <= 0.0 || lb <= 0.0) return 0.0;
        const double c = std::clamp(std::abs(ax * bx + az * bz) / (la * lb), 0.0, 1.0);
        return std::acos(c) * 180.0 / std::numbers::pi;
    }

    // A crossing of nodes a and b at offsets oa and ob at an angle: whether it is by the junction both
    // leave, nearer than the tracks foul each other (4.1 m / sin of the angle): the legs of one switch,
    // its own section's business, lie almost on each other there and their lines may cross.
    // 0: no; 1: at the junction itself; 2: further, within the fouling distance.
    [[nodiscard]] int at_shared_end(const std::uint32_t a, const double oa, const std::uint32_t b, const double angle) const {
        const auto* na = net.node(a);
        if (!na) return 0;
        const auto eb = ends(b);
        for (std::size_t k = 0; k < na->pins.size() && k < 2; ++k) {
            if (std::find(eb.begin(), eb.end(), na->pins[k].node) == eb.end()) continue;
            const double from_end = k == 0 ? oa : na->length - oa;
            const double s = std::sin(angle * std::numbers::pi / 180.0);
            const double fouls = s > 0.0 ? std::min(opt.spacing_m / s, opt.max_half_m) : opt.max_half_m;
            if (from_end < junction_m) return 1;
            if (from_end < fouls) return 2;
        }
        return 0;
    }

    // The diamond at offsets oa on node a and ob on node b, its place and height; the spans later.
    [[nodiscard]] std::optional<Diamond> make(std::uint32_t a, double oa, std::uint32_t b, double ob, const double angle) const {
        if (a > b) {
            std::swap(a, b);
            std::swap(oa, ob);
        }
        const auto pa = net.point(a, oa);
        const auto pb = net.point(b, ob);
        if (!pa || !pb) return std::nullopt;
        Diamond d;
        d.side[0] = {a, oa, oa, oa};
        d.side[1] = {b, ob, ob, ob};
        d.angle_deg = angle;
        d.height_m = pb->y - pa->y;
        d.tile_x = pa->tile_x;
        d.tile_z = pa->tile_z;
        d.x = pa->x;
        d.y = pa->y;
        d.z = pa->z;
        return d;
    }

    DiamondSearch run() {
        DiamondSearch out;
        sample();
        std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::size_t>> by_pair; // into `found`
        std::vector<Diamond> found;
        std::vector<bool> is_flyover;
        std::set<std::pair<std::uint32_t, std::uint32_t>> island_pairs, leg_pairs;
        for (const auto& [key, list] : grid) {
            for (std::size_t i = 0; i < list.size(); ++i)
                for (std::size_t j = i + 1; j < list.size(); ++j) {
                    const auto& s = list[i];
                    const auto& t = list[j];
                    const auto& ls = lines[s.line];
                    const auto& lt = lines[t.line];
                    if (ls.node == lt.node) continue;
                    const auto& a0 = ls.points[s.i];
                    const auto& a1 = ls.points[s.i + 1];
                    const auto& b0 = lt.points[t.i];
                    const auto& b1 = lt.points[t.i + 1];
                    const double rx = a1.x - a0.x, rz = a1.z - a0.z;
                    const double ux = b1.x - b0.x, uz = b1.z - b0.z;
                    const double den = rx * uz - rz * ux;
                    if (std::abs(den) < 1e-12) continue;
                    const double wx = b0.x - a0.x, wz = b0.z - a0.z;
                    const double ts = (wx * uz - wz * ux) / den, us = (wx * rz - wz * rx) / den;
                    if (ts < 0.0 || ts >= 1.0 || us < 0.0 || us >= 1.0) continue;
                    // The pair in several cells: counted in the cell of the crossing point.
                    const double cx = a0.x + ts * rx, cz = a0.z + ts * rz;
                    if (cell_key(cell_of(cx), cell_of(cz)) != key) continue;
                    const double oa = a0.offset + ts * (a1.offset - a0.offset);
                    const double ob = b0.offset + us * (b1.offset - b0.offset);
                    const double angle = angle_of(rx, rz, ux, uz);
                    if (const auto near = std::max(at_shared_end(ls.node, oa, lt.node, angle), at_shared_end(lt.node, ob, ls.node, angle)); near != 0) {
                        const auto pair = std::pair{std::min(ls.node, lt.node), std::max(ls.node, lt.node)};
                        if (near == 2 && leg_pairs.insert(pair).second) ++out.switch_legs;
                        continue;
                    }
                    if (island(ls.node) || island(lt.node)) {
                        const auto pair = std::pair{std::min(ls.node, lt.node), std::max(ls.node, lt.node)};
                        if (island_pairs.insert(pair).second) ++out.islands;
                        continue;
                    }
                    if (angle < opt.min_angle_deg) {
                        ++out.shallow;
                        continue;
                    }
                    auto d = make(ls.node, oa, lt.node, ob, angle);
                    if (!d) continue;
                    const auto pair = std::pair{d->side[0].node, d->side[1].node};
                    auto& seen = by_pair[pair];
                    if (std::any_of(seen.begin(), seen.end(), [&](const std::size_t k) { return std::abs(found[k].side[0].at - d->side[0].at) < same_m; }))
                        continue;
                    seen.push_back(found.size());
                    is_flyover.push_back(std::abs(d->height_m) > opt.height_m);
                    found.push_back(*d);
                }
        }
        // The database's own CrossoverItems: in pairs, one on each track at the crossing.
        const auto& db = net.database();
        std::unordered_map<std::uint32_t, std::pair<std::uint32_t, double>> placed; // item -> node, offset
        for (std::uint32_t i = 1; i < net.node_count(); ++i) {
            const auto* n = net.node(i);
            if (!n || n->kind != formats::TrackNodeKind::vector) continue;
            for (const auto& item : n->items)
                if (item.item < db.items.size() && db.items[item.item].kind == formats::TrackItemKind::crossover)
                    placed[item.item] = {i, std::clamp(item.offset, 0.0, n->length)};
        }
        std::vector<std::uint32_t> crossover_items;
        for (const auto& [item, _] : placed) crossover_items.push_back(item);
        std::sort(crossover_items.begin(), crossover_items.end());
        for (const auto item : crossover_items) {
            const auto other = db.items[item].crossover[0];
            const auto it = placed.find(other);
            if (it == placed.end()) continue;
            // A pair naming each other is taken once, from its lower item.
            if (other < item && db.items[other].crossover[0] == item) continue;
            const auto [na, oa] = placed[item];
            const auto [nb, ob] = it->second;
            if (na == nb) continue;
            ++out.item_pairs;
            const auto pair = std::pair{std::min(na, nb), std::max(na, nb)};
            const double first = na < nb ? oa : ob;
            auto& seen = by_pair[pair];
            bool matched = false;
            for (const auto k : seen)
                if (std::abs(found[k].side[0].at - first) < same_m) {
                    found[k].items = true;
                    is_flyover[k] = false; // the author says they cross: so they do
                    matched = true;
                }
            if (matched) continue;
            ++out.items_unmatched;
            const auto pa = net.point(na, oa), pb = net.point(nb, ob);
            if (!pa || !pb) continue;
            const double ha = pa->heading, hb = pb->heading;
            auto d = make(na, oa, nb, ob, angle_of(std::sin(ha), std::cos(ha), std::sin(hb), std::cos(hb)));
            if (!d) continue;
            d->items = true;
            d->crossing = false;
            seen.push_back(found.size());
            is_flyover.push_back(false);
            found.push_back(*d);
        }
        for (std::size_t k = 0; k < found.size(); ++k) {
            auto& d = found[k];
            if (is_flyover[k]) {
                out.flyovers.push_back(d);
                continue;
            }
            span(d.side[0], d.side[1].node);
            span(d.side[1], d.side[0].node);
            out.diamonds.push_back(d);
        }
        const auto order = [](const Diamond& a, const Diamond& b) {
            return std::tie(a.side[0].node, a.side[0].at, a.side[1].node) < std::tie(b.side[0].node, b.side[0].at, b.side[1].node);
        };
        std::sort(out.diamonds.begin(), out.diamonds.end(), order);
        std::sort(out.flyovers.begin(), out.flyovers.end(), order);
        return out;
    }
};

} // namespace

DiamondSearch find_diamonds(const TrackNetwork& network, const DiamondOptions& options) {
    Finder f{network, options, {}, {}, {}, {}};
    return f.run();
}

std::vector<DiamondHit> diamonds_on(const std::span<const Diamond> diamonds, const std::uint32_t node, const double lo, const double hi) {
    std::vector<DiamondHit> out;
    for (std::size_t i = 0; i < diamonds.size(); ++i)
        for (int k = 0; k < 2; ++k) {
            const auto& s = diamonds[i].side[k];
            if (s.node == node && s.from < hi && s.to > lo) out.push_back({i, k});
        }
    return out;
}

} // namespace openrts::simulation
