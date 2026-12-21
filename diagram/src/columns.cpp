// The columns (builder.hpp; research G §5): difference constraints x[to] >=
// x[from] + gap — each piece as long as its diagonals and a level step,
// the things on a row in their order along the station, the labels' room
// in each band between two rows, the edits — solved by longest paths
// (SPFA); a contradiction (a positive cycle) drops its weakest constraint.
// Then a descent pulls everything tight: the connectors most, the bodies
// a little.

#include "builder_work.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <set>
#include <tuple>

namespace openrts::diagram::detail {
namespace {

struct Atom {
    std::uint32_t var_lo = 0;
    double c_lo = 0.0;
    std::uint32_t var_hi = 0;
    double c_hi = 0.0;
    double s_lo = 0.0, s_hi = 0.0;
    std::uint32_t touch[2] = {none, none};
};

bool shares(const Atom& a, const Atom& b) {
    for (const auto x : a.touch)
        for (const auto y : b.touch)
            if (x != none && x == y) return true;
    return false;
}

// Longest paths from x = 0; a positive cycle: its constraints.
std::vector<std::size_t> longest(const std::size_t vars, const std::vector<Constraint>& cs, const std::vector<bool>& on, std::vector<double>& x) {
    std::vector<std::vector<std::size_t>> out(vars);
    for (std::size_t i = 0; i < cs.size(); ++i)
        if (on[i]) out[cs[i].from].push_back(i);
    x.assign(vars, 0.0);
    std::vector<int> count(vars, 0);
    std::vector<std::size_t> parent(vars, static_cast<std::size_t>(-1));
    std::vector<bool> queued(vars, true);
    std::deque<std::uint32_t> q;
    for (std::uint32_t v = 0; v < vars; ++v) q.push_back(v);
    // A cycle among the parents is a positive cycle: looked for now and
    // then, much sooner than a path longer than all the variables.
    std::size_t relaxed = 0;
    std::vector<std::uint8_t> state(vars);
    const auto parent_cycle = [&]() -> std::vector<std::size_t> {
        std::fill(state.begin(), state.end(), std::uint8_t{0});
        for (std::uint32_t v0 = 0; v0 < vars; ++v0) {
            std::uint32_t v = v0;
            while (state[v] == 0 && parent[v] != static_cast<std::size_t>(-1)) {
                state[v] = 1;
                v = cs[parent[v]].from;
            }
            if (state[v] == 1) {
                // v is on a cycle reached in this walk.
                std::vector<std::size_t> cycle;
                std::uint32_t y = v;
                do {
                    cycle.push_back(parent[y]);
                    y = cs[parent[y]].from;
                } while (y != v);
                return cycle;
            }
            for (std::uint32_t y = v0; state[y] == 1; y = cs[parent[y]].from) state[y] = 2;
        }
        return {};
    };
    while (!q.empty()) {
        const auto u = q.front();
        q.pop_front();
        queued[u] = false;
        for (const auto ci : out[u]) {
            const auto& c = cs[ci];
            if (x[u] + c.gap > x[c.to] + 1e-7) {
                x[c.to] = x[u] + c.gap;
                parent[c.to] = ci;
                count[c.to] = count[u] + 1;
                if (++relaxed % vars == 0)
                    if (auto cycle = parent_cycle(); !cycle.empty()) return cycle;
                if (count[c.to] > static_cast<int>(vars)) {
                    // Back along the parents into the cycle, then round it.
                    std::uint32_t v = c.to;
                    for (std::size_t k = 0; k < vars && parent[v] != static_cast<std::size_t>(-1); ++k) v = cs[parent[v]].from;
                    std::vector<std::size_t> cycle;
                    std::vector<bool> seen(vars, false);
                    std::uint32_t y = v;
                    while (!seen[y] && parent[y] != static_cast<std::size_t>(-1)) {
                        seen[y] = true;
                        cycle.push_back(parent[y]);
                        y = cs[parent[y]].from;
                    }
                    if (cycle.empty()) cycle.push_back(ci);
                    return cycle;
                }
                if (!queued[c.to]) {
                    queued[c.to] = true;
                    q.push_back(c.to);
                }
            }
        }
    }
    return {};
}

} // namespace

void assign_columns(Work& w, const std::vector<double>* order) {
    const std::size_t N = w.nodes.size();
    const std::size_t B = w.bend_count;
    const std::size_t T = w.track_labels.size();
    const bool editing = !w.column_edits.empty();
    const std::uint32_t anchor = static_cast<std::uint32_t>(N + B + T);
    w.vars = N + B + T + (editing ? 1 : 0);
    auto& cs = w.constraints;
    cs.clear();
    const auto is_node = [&](const std::uint32_t v) { return v < N + B; };
    const auto add = [&](const std::uint32_t from, const std::uint32_t to, double gap, const int kind, const double weight = 1.0) {
        if (from == to) return;
        if (is_node(from) && is_node(to)) gap = std::ceil(gap - 1e-6);
        cs.push_back({from, to, gap, kind, weight});
    };

    // Each piece: its diagonals at 45°, a level step where a signal or an end stands.
    // A switch's branch that leaves it level keeps a column of it level, or
    // both its branches could leave it as one diagonal.
    const auto branch_at = [&](const std::uint32_t v, const std::uint32_t e) {
        const auto& n = w.nodes[v];
        return n.kind == Node::Kind::switch_ && (n.ports[1] == e || n.ports[2] == e);
    };
    std::vector<double> min_len(w.edges.size(), 0.0);
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto& E = w.edges[e];
        if (E.a == E.b) continue;
        const auto L = w.low(E), H = w.high(E);
        if (E.bend != none) {
            const int d = std::abs(w.nodes[H].row - w.nodes[L].row);
            const int lead_lo = std::max(E.lead_lo, branch_at(L, e) ? 1 : 0);
            const int lead_hi = std::max(E.lead_hi, branch_at(H, e) ? 1 : 0);
            min_len[e] = d + lead_lo + lead_hi;
            add(L, E.bend, lead_lo, 0);
            add(E.bend, H, d + lead_hi, 0);
            continue;
        }
        if (E.pure) {
            // One diagonal end to end.
            const int d = std::abs(w.nodes[H].row - w.nodes[L].row);
            min_len[e] = d;
            add(L, H, d, 0);
            add(H, L, -d, 1);
            continue;
        }
        const int c1 = std::abs(w.nodes[L].row - E.home), c2 = std::abs(w.nodes[H].row - E.home);
        const bool free_end = w.nodes[L].kind != Node::Kind::switch_ || w.nodes[H].kind != Node::Kind::switch_;
        double hmin = (c1 == 0 && c2 == 0) || free_end ? 1.0 : 0.0;
        if ((c1 == 0 && c2 > 0 && branch_at(L, e)) || (c2 == 0 && c1 > 0 && branch_at(H, e))) hmin = 1.0;
        // A body's middle (between two signals, or all of it): long enough to read as a track.
        const bool body = E.run != none && w.runs[E.run].unit >= 0;
        if (body && w.nodes[L].kind != Node::Kind::switch_ && w.nodes[H].kind != Node::Kind::switch_) hmin = E.track >= 0 ? 3.0 : 2.0;
        min_len[e] = c1 + c2 + hmin;
        add(L, H, min_len[e], 0);
    }
    // The rows: nodes, level parts, the diagonals' crossings, in order along the station.
    std::set<std::pair<std::uint32_t, std::uint32_t>> piece_ends; // a piece's low end and high end (through its bend)
    for (const auto& E : w.edges) {
        if (E.a == E.b) continue;
        if (E.bend != none) {
            piece_ends.emplace(w.low(E), E.bend);
            piece_ends.emplace(E.bend, w.high(E));
        } else
            piece_ends.emplace(w.low(E), w.high(E));
    }
    std::map<int, std::vector<Atom>> rows;
    for (std::uint32_t v = 0; v < N; ++v) {
        const auto& n = w.nodes[v];
        Atom a;
        a.var_lo = a.var_hi = v;
        a.c_lo = n.stub < 0 ? -stub_columns : 0.0;
        a.c_hi = n.stub > 0 ? stub_columns : 0.0;
        a.s_lo = a.s_hi = n.s;
        a.touch[0] = v;
        rows[n.row].push_back(a);
    }
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto& E = w.edges[e];
        if (E.a == E.b) continue;
        const auto L = w.low(E), H = w.high(E);
        const int rl = w.nodes[L].row, rh = w.nodes[H].row;
        if (E.bend != none) {
            const int d = std::abs(rh - rl);
            Atom first;
            first.var_lo = L;
            first.var_hi = E.bend;
            first.s_lo = w.nodes[L].s;
            first.s_hi = E.bend_s;
            first.touch[0] = L;
            first.touch[1] = E.bend;
            rows[rl].push_back(first);
            for (int j = 1; j < d; ++j) {
                Atom a;
                a.var_lo = a.var_hi = E.bend;
                a.c_lo = a.c_hi = j;
                a.s_lo = a.s_hi = E.bend_s;
                rows[rl + (rh > rl ? j : -j)].push_back(a);
            }
            Atom last;
            last.var_lo = E.bend;
            last.c_lo = d;
            last.var_hi = H;
            last.s_lo = E.bend_s;
            last.s_hi = w.nodes[H].s;
            last.touch[0] = H;
            rows[rh].push_back(last);
            continue;
        }
        const int c1 = std::abs(rl - E.home), c2 = std::abs(rh - E.home);
        Atom level;
        level.var_lo = L;
        level.c_lo = c1;
        level.var_hi = H;
        level.c_hi = -c2;
        level.s_lo = w.nodes[L].s;
        level.s_hi = w.nodes[H].s;
        if (c1 == 0) level.touch[0] = L;
        if (c2 == 0) level.touch[1] = H;
        rows[E.home].push_back(level);
        const int d1 = E.home > rl ? 1 : -1;
        for (int j = 1; j < c1; ++j) {
            Atom a;
            a.var_lo = a.var_hi = L;
            a.c_lo = a.c_hi = j;
            a.s_lo = a.s_hi = w.nodes[L].s + 0.001 * j;
            rows[rl + d1 * j].push_back(a);
        }
        const int d2 = rh > E.home ? 1 : -1;
        for (int j = 1; j < c2; ++j) {
            Atom a;
            a.var_lo = a.var_hi = H;
            a.c_lo = a.c_hi = -c2 + j;
            a.s_lo = a.s_hi = w.nodes[H].s - 0.001 * (c2 - j);
            rows[E.home + d2 * j].push_back(a);
        }
    }
    for (auto& [row, atoms] : rows) {
        // In order of their middles along the station (research G §5).
        std::stable_sort(atoms.begin(), atoms.end(), [](const Atom& a, const Atom& b) {
            return std::make_tuple(a.s_lo + a.s_hi, a.s_lo) < std::make_tuple(b.s_lo + b.s_hi, b.s_lo);
        });
        for (std::size_t i = 0; i + 1 < atoms.size(); ++i) {
            const auto& a = atoms[i];
            const auto& b = atoms[i + 1];
            const double gap = shares(a, b) ? 0.0 : 1.0;
            if (a.var_hi == b.var_lo) continue;
            // Two ways into one switch on its row (the level one and a
            // diagonal's end): the level piece does not begin after the
            // switch it ends at. Such an order contradicted the piece itself,
            // and the labels' room between its ends was dropped with it.
            if (piece_ends.contains({b.var_lo, a.var_hi})) continue;
            add(a.var_hi, b.var_lo, a.c_hi - b.c_lo + gap, 1);
        }
    }
    // The labels' room in each band. The whole station is an overview whose
    // labels hide by the zoom; a park's own view shows them all, so they get
    // room at its scale where a park's view takes them: its tracks and the
    // throats next to it (a station of no parks: everywhere).
    std::vector<char> parked(N + B + T, 0);
    bool any_park = false;
    const auto park_track = [&](const int track) {
        return track >= 0 && w.slice && static_cast<std::size_t>(track) < w.slice->tracks.size() && !w.slice->tracks[static_cast<std::size_t>(track)].park.empty();
    };
    for (const auto& E : w.edges)
        if (park_track(E.track)) {
            any_park = true;
            parked[E.a] = parked[E.b] = 1;
        }
    for (int hop = 0; hop < 2; ++hop) {
        auto next = parked;
        for (const auto& E : w.edges)
            if (E.track < 0 && (parked[E.a] || parked[E.b])) next[E.a] = next[E.b] = 1;
        parked = std::move(next);
    }
    for (std::size_t i = 0; i < T; ++i) parked[N + B + i] = park_track(w.track_labels[i].track) ? 1 : 0;
    const auto room = [&](const std::uint32_t v) {
        if (w.options.spaced()) return 1.0; // a console's own layout: every label, at its own unit (labels.cpp)
        return !any_park || (v < parked.size() && parked[v]) ? park_label_room : w.label_room;
    };
    std::map<int, std::vector<const BandItem*>> bands;
    for (const auto& it : w.band_items) bands[it.band].push_back(&it);
    for (auto& [band, items] : bands) {
        if (order) {
            // A label's place in that try: its owner's column (a track
            // number: the middle of its piece).
            const auto at = [&](const BandItem* it) {
                if (it->var < order->size()) return (*order)[it->var] + (it->lo + it->hi) / 2;
                const auto& tl = w.track_labels[it->var - N - B];
                return ((*order)[tl.left] + (*order)[tl.right]) / 2;
            };
            std::stable_sort(items.begin(), items.end(), [&](const BandItem* a, const BandItem* b) {
                return std::make_tuple(at(a), a->s) < std::make_tuple(at(b), b->s);
            });
        } else
            std::stable_sort(items.begin(), items.end(), [](const BandItem* a, const BandItem* b) { return a->s < b->s; });
        const auto chain = [&](const std::vector<const BandItem*>& list) {
            for (std::size_t i = 0; i + 1 < list.size(); ++i) {
                const auto* a = list[i];
                const auto* b = list[i + 1];
                if (a->var == b->var) continue;
                const double k = std::max(room(a->var), room(b->var));
                if (k > 0.0) add(a->var, b->var, (a->hi - b->lo + 0.25) * k, 2, 0.5);
            }
        };
        if (!w.options.spaced()) {
            chain(items);
            continue;
        }
        // A spaced layout: the labels by the band's lower row and those by
        // its upper row stand one above the other; each part in its order.
        for (const int part : {-1, +1}) {
            std::vector<const BandItem*> list;
            for (const auto* it : items)
                if (it->half == 0 || it->half == part) list.push_back(it);
            chain(list);
        }
    }
    for (const auto& tl : w.track_labels) {
        const auto& L = w.nodes[tl.left];
        const auto& H = w.nodes[tl.right];
        const double c1 = std::abs(L.row - tl.row), c2 = std::abs(H.row - tl.row);
        // A track's number inside its own level piece, at every zoom.
        const double half = tl.width / 2 + 0.4;
        add(tl.left, tl.var, c1 + half, 2, 2.0);
        add(tl.var, tl.right, c2 + half, 2, 2.0);
    }

    // One constraint per pair and kind: the largest gap.
    const auto merge = [&] {
        std::map<std::tuple<std::uint32_t, std::uint32_t, int>, std::size_t> seen;
        std::vector<Constraint> merged;
        for (const auto& c : cs) {
            const auto key = std::make_tuple(c.from, c.to, c.kind);
            if (const auto it = seen.find(key); it != seen.end()) {
                auto& m = merged[it->second];
                m.gap = std::max(m.gap, c.gap);
                m.weight = std::max(m.weight, c.weight);
                continue;
            }
            seen.emplace(key, merged.size());
            merged.push_back(c);
        }
        cs = std::move(merged);
    };
    merge();
    std::vector<bool> on(cs.size(), true);
    std::size_t dropped = 0;
    const auto solve = [&] {
        for (int round = 0; round < 2000; ++round) {
            on.resize(cs.size(), true);
            const auto cycle = longest(w.vars, cs, on, w.x);
            if (cycle.empty()) return;
            std::size_t worst = cycle.front();
            for (const auto ci : cycle) {
                const auto& c = cs[ci];
                const auto& d = cs[worst];
                if (std::tie(c.kind, d.weight, c.gap) > std::tie(d.kind, c.weight, d.gap)) worst = ci;
            }
            on[worst] = false;
            ++dropped;
        }
    };
    solve();

    // The descent: each variable within what its constraints allow, toward
    // its pieces' least lengths (connectors 3, bodies 0.2), a track's number
    // to its stretch's middle.
    const auto compact = [&] {
        std::vector<std::vector<std::size_t>> in(w.vars), out(w.vars);
        for (std::size_t i = 0; i < cs.size(); ++i)
            if (on[i]) {
                in[cs[i].to].push_back(i);
                out[cs[i].from].push_back(i);
            }
        std::vector<std::vector<std::pair<std::uint32_t, double>>> pulls(w.vars); // (edge, weight)
        for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
            const auto& E = w.edges[e];
            if (E.a == E.b) continue;
            const bool body = E.run != none && w.runs[E.run].unit >= 0;
            const double wt = body ? 0.2 : 3.0;
            pulls[E.a].emplace_back(e, wt);
            pulls[E.b].emplace_back(e, wt);
            if (E.bend != none) pulls[E.bend].emplace_back(e, wt);
        }
        std::vector<std::uint32_t> order(w.vars);
        for (std::uint32_t v = 0; v < w.vars; ++v) order[v] = v;
        for (int sweep = 0; sweep < 60; ++sweep) {
            std::stable_sort(order.begin(), order.end(), [&](const auto a, const auto b) { return w.x[a] < w.x[b]; });
            if (sweep % 2) std::reverse(order.begin(), order.end());
            bool changed = false;
            for (const auto v : order) {
                if (editing && v == anchor) continue;
                double lo = -1e300, hi = 1e300;
                for (const auto ci : in[v]) lo = std::max(lo, w.x[cs[ci].from] + cs[ci].gap);
                for (const auto ci : out[v]) hi = std::min(hi, w.x[cs[ci].to] - cs[ci].gap);
                double num = 0.0, den = 0.0;
                if (v < N + B) {
                    for (const auto& [e, wt] : pulls[v]) {
                        const auto& E = w.edges[e];
                        const auto L = w.low(E), H = w.high(E);
                        double want;
                        if (E.bend != none) {
                            // Its level parts and the diagonal: as short as they may be.
                            const double d = std::abs(w.nodes[H].row - w.nodes[L].row);
                            if (v == E.bend) want = (w.x[L] + E.lead_lo + w.x[H] - d - E.lead_hi) / 2;
                            else if (v == H) want = w.x[E.bend] + d + E.lead_hi;
                            else want = w.x[E.bend] - E.lead_lo;
                        } else
                            want = v == H ? w.x[L] + min_len[e] : w.x[H] - min_len[e];
                        num += wt * want;
                        den += wt;
                    }
                } else if (v < N + B + T) {
                    const auto& tl = w.track_labels[v - N - B];
                    const double c1 = std::abs(w.nodes[tl.left].row - tl.row), c2 = std::abs(w.nodes[tl.right].row - tl.row);
                    num = (w.x[tl.left] + c1 + w.x[tl.right] - c2) / 2;
                    den = 1.0;
                }
                if (den <= 0.0) continue;
                double target = num / den;
                if (lo <= hi) target = std::clamp(target, lo, hi);
                else continue;
                if (v < N + B) {
                    double r = std::round(target);
                    if (r < lo - 1e-6) r = std::ceil(lo - 1e-6);
                    if (r > hi + 1e-6) r = std::floor(hi + 1e-6);
                    if (r < lo - 1e-6 || r > hi + 1e-6) continue;
                    target = r;
                }
                if (std::abs(target - w.x[v]) > 1e-6) {
                    w.x[v] = target;
                    changed = true;
                }
            }
            if (!changed) break;
        }
    };
    compact();

    if (editing) {
        // An edit moves its switch by so many columns from where the
        // builder put it; the rest follows its constraints.
        const auto before = w.x;
        const auto pin = [&](const std::uint32_t node, const double at) {
            add(anchor, node, at, 3);
            cs.push_back({node, anchor, -at, 3, 1.0});
        };
        for (const auto& [node, amount] : w.column_edits) pin(node, before[node] + amount);
        // The frame: the westmost node not edited stays where it was, so
        // the rest does not drift after the edited switch.
        std::uint32_t frame = none;
        for (std::uint32_t v = 0; v < N; ++v) {
            const bool edited = std::any_of(w.column_edits.begin(), w.column_edits.end(), [&](const auto& c) { return c.first == v; });
            if (!edited && (frame == none || before[v] < before[frame])) frame = v;
        }
        if (frame != none) pin(frame, before[frame]);
        on.assign(cs.size(), true);
        solve();
        compact();
        const double base = w.x[anchor];
        for (auto& v : w.x) v -= base;
    }
    // From column 0.
    double lo = 1e300;
    for (std::uint32_t v = 0; v < N; ++v) lo = std::min(lo, w.x[v] - (w.nodes[v].stub < 0 ? stub_columns : 0.0));
    if (N == 0) lo = 0.0;
    for (auto& v : w.x) v -= lo;
    for (std::uint32_t v = 0; v < N; ++v) w.nodes[v].col = w.x[v];
    if (w.report) w.report->dropped_constraints = dropped;
}

} // namespace openrts::diagram::detail
