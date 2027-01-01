// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The columns (builder.hpp; research G §5): difference constraints x[to] >=
// x[from] + gap — each piece as long as its diagonals and a level step,
// the things on a row in their order along the station, the labels' room
// in each band between two rows, the edits — solved by longest paths
// (SPFA); a contradiction (a positive cycle) drops its weakest constraint.
// Then a descent pulls everything tight: the connectors most, the bodies
// a little.

#include "builder_work.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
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
    double mid = 0.0; // its piece's middle along the station (a node: its own s)
    std::uint32_t touch[2] = {none, none};
    std::uint32_t run = none; // the line it is a piece of (none: a node)
};

bool shares(const Atom& a, const Atom& b) {
    for (const auto x : a.touch)
        for (const auto y : b.touch)
            if (x != none && x == y) return true;
    return false;
}

// The longest paths of a set of constraints and the cycles it has too many of: the same constraints but one at a time
// fewer are asked for again and again (assign_columns, solve), so they lie by their variables, one after another.
class Paths {
public:
    Paths(const std::size_t vars, const std::vector<Constraint>& cs, const std::vector<bool>& on) : vars_(vars) {
        // Each variable's constraints in their order: out_[first_[v]] .. out_[last_[v]].
        first_.assign(vars + 1, 0);
        for (std::size_t i = 0; i < cs.size(); ++i)
            if (on[i]) ++first_[cs[i].from + 1];
        for (std::size_t v = 0; v < vars; ++v) first_[v + 1] += first_[v];
        last_.assign(first_.begin(), first_.end() - 1);
        out_.resize(first_[vars]);
        for (std::size_t i = 0; i < cs.size(); ++i)
            if (on[i]) out_[last_[cs[i].from]++] = {cs[i].gap, cs[i].to, static_cast<std::uint32_t>(i)};
        reached_.resize(vars);
        queue_.resize(std::bit_ceil(vars + 1));
    }
    // Without this one from now on.
    void drop(const std::uint32_t from, const std::size_t constraint) {
        const auto begin = out_.begin() + first_[from], end = out_.begin() + last_[from];
        const auto at = std::find_if(begin, end, [&](const Out& o) { return o.constraint == constraint; });
        if (at == end) return;
        std::copy(at + 1, end, at);
        --last_[from];
    }
    // Longest paths from x = 0; a positive cycle: its constraints.
    std::vector<std::size_t> longest(std::vector<double>& x) {
        looked_at_ = 0;
        auto cycle = walk();
        effort().constraints += looked_at_;
        x.resize(vars_);
        for (std::size_t v = 0; v < vars_; ++v) x[v] = reached_[v].x;
        return cycle;
    }

private:
    std::vector<std::size_t> walk() {
        const auto vars = static_cast<std::uint32_t>(vars_);
        // All of them wait, none set by another yet. The queue: round and round, no variable in it twice.
        for (std::uint32_t v = 0; v < vars; ++v) {
            reached_[v] = {0.0, none, waits, 0};
            queue_[v] = v;
        }
        walk_ = 0;
        Reached* const reached = reached_.data();
        std::uint32_t* const queue = queue_.data();
        const std::size_t round = queue_.size() - 1;
        std::size_t head = 0, tail = vars;
        // A cycle among the parents is a positive cycle: looked for now and
        // then, much sooner than a path longer than all the variables.
        std::uint32_t until_look = vars;
        while (head != tail) {
            const auto u = queue[head++ & round];
            const double here = reached[u].x;
            const std::uint64_t path = (reached[u].path &= ~waits) + 1; // its constraints, for the ones after it
            const std::uint64_t by_u = std::uint64_t{u} << 32;
            const Out *o = out_.data() + first_[u], *const end = out_.data() + last_[u];
            looked_at_ += static_cast<std::size_t>(end - o);
            if (path > vars) {
                for (; o != end; ++o)
                    if (here + o->gap > reached[o->to].x + 1e-7) {
                        reached[o->to].by = by_u | o->constraint;
                        if (--until_look == 0)
                            if (auto cycle = parent_cycle(); !cycle.empty()) return cycle;
                        return cycle_to(o->to, o->constraint);
                    }
                continue;
            }
            for (;;) {
                // Two in five set the next one farther, in no order a processor could foresee: what is new and what was
                // both at hand, the one kept with no branch.
                for (; o != end && until_look != 0; ++o) {
                    Reached& r = reached[o->to];
                    const double there = here + o->gap;
                    const std::uint64_t farther = std::uint64_t{0} - static_cast<std::uint64_t>(there > r.x + 1e-7); // all ones or none
                    const auto was = std::bit_cast<std::uint64_t>(r.x), before = r.path;
                    r.x = std::bit_cast<double>(was ^ ((was ^ std::bit_cast<std::uint64_t>(there)) & farther));
                    r.by ^= (r.by ^ (by_u | o->constraint)) & farther;
                    r.path = before ^ ((before ^ (path | waits)) & farther);
                    queue[tail & round] = o->to;
                    tail += (~before >> 32) & farther & 1;
                    until_look += static_cast<std::uint32_t>(farther);
                }
                if (until_look != 0) break;
                until_look = vars;
                if (auto cycle = parent_cycle(); !cycle.empty()) return cycle;
            }
        }
        return {};
    }

    struct Out {
        double gap;
        std::uint32_t to, constraint;
    };
    struct Reached {
        double x;
        std::uint64_t by;   // the constraint that set it (none: none has), over it the variable that one is from
        std::uint64_t path; // the constraints on its path, over them whether it waits in the queue
        std::uint64_t seen; // the last walk along the parents that passed it (parent_cycle)
    };
    static constexpr std::uint64_t waits = std::uint64_t{1} << 32;
    [[nodiscard]] std::uint32_t set_by(const std::uint32_t v) const { return static_cast<std::uint32_t>(reached_[v].by); }
    [[nodiscard]] std::uint32_t set_from(const std::uint32_t v) const { return static_cast<std::uint32_t>(reached_[v].by >> 32); }

    std::vector<std::size_t> parent_cycle() {
        Reached* const reached = reached_.data();
        const std::uint64_t before = walk_; // the walks of the looks before this one
        std::uint64_t walk = before;
        const auto vars = static_cast<std::uint32_t>(vars_);
        for (std::uint32_t v0 = 0; v0 < vars; ++v0) {
            Reached* r = reached + v0;
            ++walk;
            while (r->seen <= before && static_cast<std::uint32_t>(r->by) != none) {
                r->seen = walk;
                r = reached + (r->by >> 32);
            }
            if (r->seen == walk) {
                // On a cycle reached in this walk.
                std::vector<std::size_t> cycle;
                const auto v = static_cast<std::uint32_t>(r - reached);
                std::uint32_t y = v;
                do {
                    cycle.push_back(set_by(y));
                    y = set_from(y);
                } while (y != v);
                return cycle;
            }
        }
        walk_ = walk;
        return {};
    }
    // Back along the parents into the cycle, then round it.
    std::vector<std::size_t> cycle_to(std::uint32_t v, const std::size_t constraint) const {
        for (std::size_t n = 0; n < vars_ && set_by(v) != none; ++n) v = set_from(v);
        std::vector<std::size_t> cycle;
        std::vector<char> seen(vars_, 0);
        std::uint32_t y = v;
        while (!seen[y] && set_by(y) != none) {
            seen[y] = 1;
            cycle.push_back(set_by(y));
            y = set_from(y);
        }
        if (cycle.empty()) cycle.push_back(constraint);
        return cycle;
    }

    std::size_t vars_;
    std::vector<std::uint32_t> first_, last_;
    std::vector<Out> out_;
    std::vector<Reached> reached_;
    std::vector<std::uint32_t> queue_;
    std::uint64_t walk_ = 0;
    std::size_t looked_at_ = 0;
};

} // namespace

bool ends_access(const Work& w, const std::uint32_t node) {
    const auto& n = w.nodes[node];
    if (!w.options.spaced() || n.stub == 0 || n.slice_node == none || !w.slice || !w.slice->nodes[n.slice_node].access) return false;
    return std::none_of(w.edges.begin(), w.edges.end(), [&](const auto& E) {
        if (E.a == node || E.b == node) return false;
        const auto &a = w.nodes[E.a], &b = w.nodes[E.b];
        const auto [lo, hi] = std::minmax({a.row, b.row, E.bend == none ? E.home : a.row});
        return lo <= n.row && n.row <= hi && (std::max(a.s * n.stub, b.s * n.stub) > n.s * n.stub);
    });
}

bool names_two(const Work& w, const std::uint32_t node) {
    const auto& n = w.nodes[node];
    if (!ends_access(w, node)) return false;
    const auto& mine = w.slice->nodes[n.slice_node];
    return mine.left_out != 0 && std::any_of(w.nodes.begin(), w.nodes.end(), [&](const Node& o) {
               return o.stub == n.stub && o.row == n.row - 1 && o.slice_node != none && w.slice->nodes[o.slice_node].left_out == mine.left_out;
           });
}

double past_the_cut(const Work& w, const std::uint32_t node) {
    return ends_access(w, node) ? access_columns : stub_columns;
}

std::vector<std::vector<std::uint32_t>> abreast_signals(const Work& w) {
    constexpr double spread = 75.0; // metres along the lines, a group's first signal to its last
    constexpr double apart = 60.0;  // metres across, from the group's nearest
    struct Post {
        std::uint32_t node = 0;
        std::size_t line = 0; // the way in it stands on
        SignalKind kind = SignalKind::shunt;
        double x = 0.0, z = 0.0, tx = 0.0, tz = 0.0;
    };
    std::vector<std::vector<std::uint32_t>> groups;
    if (!w.slice) return groups;
    for (const int side : {-1, +1}) {
        std::vector<Post> posts;
        std::size_t lines = 0;
        for (std::uint32_t c = 0; c < w.nodes.size(); ++c) {
            if (w.nodes[c].kind != Node::Kind::cut || w.nodes[c].stub != side || w.adjacent[c].empty()) continue;
            const std::size_t line = lines++;
            std::uint32_t v = c, e = w.adjacent[c].front();
            for (std::size_t guard = 0; guard <= w.nodes.size(); ++guard) {
                const auto& n = w.nodes[v];
                const auto& E = w.edges[e];
                for (const auto si : n.signals) {
                    const auto kind = w.slice->signals[si].kind;
                    if ((kind != SignalKind::entry && kind != SignalKind::shunt) || w.signal_dir[si] != -side || (si < w.signal_hidden.size() && w.signal_hidden[si])) continue;
                    if (E.line.size() < 2) continue;
                    // The line's way where the signal stands.
                    const std::size_t k = E.a == v ? 1 : E.line.size() - 1;
                    const double dx = E.line[k][0] - E.line[k - 1][0], dz = E.line[k][1] - E.line[k - 1][1], l = std::hypot(dx, dz);
                    if (l > 1e-6) posts.push_back({v, line, kind, n.x, n.z, dx / l, dz / l});
                }
                const auto next = w.other(E, v);
                if (next == v || w.nodes[next].kind != Node::Kind::joint || w.adjacent[next].size() != 2) break;
                e = w.adjacent[next][w.adjacent[next][0] == e ? 1 : 0];
                v = next;
            }
        }
        // Each with those not taken yet beside it, from the outermost in (in the order of the lines' ends).
        std::vector<char> taken(posts.size(), 0);
        for (std::size_t i = 0; i < posts.size(); ++i) {
            if (taken[i]) continue;
            const auto& P = posts[i];
            struct Near {
                std::size_t post = 0;
                double along = 0.0, across = 0.0;
            };
            std::vector<Near> near;
            for (std::size_t j = 0; j < posts.size(); ++j) {
                const auto& Q = posts[j];
                if (taken[j] || Q.kind != P.kind || (j != i && Q.line == P.line) || std::abs(P.tx * Q.tx + P.tz * Q.tz) < 0.9) continue;
                const double dx = Q.x - P.x, dz = Q.z - P.z;
                near.push_back({j, dx * P.tx + dz * P.tz, dz * P.tx - dx * P.tz});
            }
            // The fullest stretch of `spread` metres round it, its neighbours across no farther apart than `apart`.
            std::vector<std::size_t> best;
            std::sort(near.begin(), near.end(), [](const Near& a, const Near& b) { return std::tie(a.along, a.post) < std::tie(b.along, b.post); });
            for (std::size_t a = 0; a < near.size() && near[a].along <= 0.0; ++a) {
                std::vector<Near> in;
                for (std::size_t b = a; b < near.size() && near[b].along <= near[a].along + spread; ++b) {
                    const auto same = std::find_if(in.begin(), in.end(), [&](const Near& x) { return posts[x.post].line == posts[near[b].post].line; });
                    if (same == in.end()) in.push_back(near[b]);
                    else if (std::abs(near[b].along) < std::abs(same->along)) *same = near[b]; // of two on one line the nearer
                }
                std::sort(in.begin(), in.end(), [](const Near& x, const Near& y) { return x.across < y.across; });
                const auto me = std::find_if(in.begin(), in.end(), [&](const Near& x) { return x.post == i; });
                if (me == in.end()) continue;
                auto lo = me, hi = me;
                while (lo != in.begin() && lo->across - (lo - 1)->across <= apart) --lo;
                while (hi + 1 != in.end() && (hi + 1)->across - hi->across <= apart) ++hi;
                if (static_cast<std::size_t>(hi - lo) + 1 <= best.size()) continue;
                best.clear();
                for (auto it = lo; it <= hi; ++it) best.push_back(it->post);
            }
            if (best.size() < 2) continue;
            std::vector<std::uint32_t> group;
            for (const auto p : best) {
                taken[p] = 1;
                group.push_back(posts[p].node);
            }
            std::sort(group.begin(), group.end(), [&](const std::uint32_t a, const std::uint32_t b) { return std::tie(w.nodes[a].row, a) < std::tie(w.nodes[b].row, b); });
            const bool rows = std::adjacent_find(group.begin(), group.end(), [&](const std::uint32_t a, const std::uint32_t b) { return w.nodes[a].row == w.nodes[b].row; }) == group.end();
            if (rows) groups.push_back(std::move(group));
        }
    }
    return groups;
}

std::size_t abreast_in_column(const Work& w, const std::vector<std::vector<std::uint32_t>>& groups) {
    return static_cast<std::size_t>(std::count_if(groups.begin(), groups.end(), [&](const std::vector<std::uint32_t>& g) {
        return std::all_of(g.begin(), g.end(), [&](const std::uint32_t v) { return std::abs(w.x[v] - w.x[g.front()]) < 1e-6; });
    }));
}

void assign_columns(Work& w, const std::vector<double>* order) {
    if (w.options.cancel && w.options.cancel->load(std::memory_order_relaxed)) throw Cancelled();
    const std::size_t N = w.nodes.size();
    const std::size_t B = w.bend_count;
    const std::size_t T = w.track_labels.size();
    const bool editing = !w.column_edits.empty();
    // The roads of the level crossings (road_rule, below): a column each, of no whole number.
    const std::size_t roads = w.road_rule && w.slice ? w.slice->roads.size() : 0;
    std::vector<std::vector<std::pair<std::uint32_t, double>>> road_at(roads); // the pieces it meets, and where along each (0 its low end, 1 its high one)
    const std::uint32_t anchor = static_cast<std::uint32_t>(N + B + T + roads);
    w.vars = N + B + T + roads + (editing ? 1 : 0);
    auto& cs = w.constraints;
    cs.clear();
    const auto is_node = [&](const std::uint32_t v) { return v < N + B; };
    const auto add = [&](const std::uint32_t from, const std::uint32_t to, double gap, const int kind, const double weight = 1.0) {
        if (from == to) return;
        if (is_node(from) && is_node(to)) gap = std::ceil(gap - 1e-6);
        cs.push_back({from, to, gap, kind, weight});
    };

    // Access tracks (подъездные): tracks hanging off one switch of the
    // station, reached by no other way, with no cut and no signal for trains
    // among them (shunting signals only). Drawn by their switch, each track
    // as long as a dead end of its length (a column to about 90 m, up to
    // five), never tied to the stretch's cut (testers 2026-12-22, from the
    // ТРА's station plans: such tracks have nothing to do with the entry
    // signals; Краснодар-2's 17, 19, 21 and 27 off switch 22, drawn on to
    // «ЧД» because their far ends lie past it on the ground).
    std::vector<std::uint32_t> access(N, none); // the group's switch
    {
        bool has_cut = false;
        for (std::uint32_t v = 0; v < N; ++v) has_cut = has_cut || w.nodes[v].kind == Node::Kind::cut;
        const auto train_signal = [&](const std::uint32_t v) {
            for (const auto i : w.nodes[v].signals)
                if (w.slice && i < w.slice->signals.size() && w.slice->signals[i].kind != SignalKind::shunt) return true;
            return false;
        };
        std::vector<std::uint32_t> seen(N, 0), group, stack;
        std::uint32_t stamp = 0;
        for (std::uint32_t S = 0; has_cut && S < N; ++S) {
            if (w.nodes[S].kind != Node::Kind::switch_ || access[S] != none) continue;
            for (const auto e0 : w.adjacent[S]) {
                const auto first = w.other(w.edges[e0], S);
                if (first == S || access[first] != none) continue;
                ++stamp;
                seen[S] = seen[first] = stamp;
                group.clear();
                stack.assign(1, first);
                bool ok = true;
                while (ok && !stack.empty()) {
                    const auto v = stack.back();
                    stack.pop_back();
                    group.push_back(v);
                    if (w.nodes[v].kind == Node::Kind::cut || train_signal(v) || group.size() > 400) ok = false;
                    for (const auto e : w.adjacent[v]) {
                        const auto o = w.other(w.edges[e], v);
                        if (o == S) {
                            if (e != e0) ok = false; // a second way to the switch: no group of its own
                            continue;
                        }
                        if (seen[o] != stamp) {
                            seen[o] = stamp;
                            stack.push_back(o);
                        }
                    }
                }
                if (ok)
                    for (const auto v : group) access[v] = S;
            }
        }
    }

    // Each piece: its diagonals at 45°, a level step where a signal or an end stands.
    // A switch's branch that leaves it level keeps a column of it level, or
    // both its branches could leave it as one diagonal.
    const auto branch_at = [&](const std::uint32_t v, const std::uint32_t e) {
        const auto& n = w.nodes[v];
        return n.kind == Node::Kind::switch_ && (n.ports[1] == e || n.ports[2] == e);
    };
    // Each body's middle piece (the one over its middle in metres): its
    // slack goes there (the descent below); a dead end's is as long as the
    // siding is, a column to about 90 m up to five, so that a long siding
    // with no number reads as a track, not a stub hanging off its switch.
    std::vector<char> middle(w.edges.size(), 0);
    std::vector<double> dead_end(w.edges.size(), 0.0);
    // Out to a works' hand switch past the console's edge (Slice::Node::left_out): as long as it is. A dead end off
    // the same switch that a locomotive fits in has room for one to be seen in it, two columns (Немцово's switch 4, a
    // tester, 2026-12-29: «в него поместится целый тепловоз»).
    constexpr double locomotive = 40.0;
    const auto to_works = [&](const std::uint32_t v) { return ends_access(w, v) && w.slice->nodes[w.nodes[v].slice_node].left_out != 0; };
    const auto beside_works = [&](const std::uint32_t v) {
        return w.nodes[v].kind == Node::Kind::switch_ && std::any_of(w.runs.begin(), w.runs.end(), [&](const Run& R) {
                   return (R.first == v && to_works(R.last)) || (R.last == v && to_works(R.first));
               });
    };
    // From one switch of a ladder on to its next (streets.cpp): a piece of its slant, no dead end.
    const auto on_ladder = [&](const Run& R) {
        const auto by = [&](const std::uint32_t v) { return v < w.street_side.size() ? static_cast<std::size_t>(w.street_side[v]) : 0; };
        const auto on = [&](const std::uint32_t v, const std::uint32_t e) { return by(v) != 0 && w.nodes[v].ports[0] != e && w.nodes[v].ports[by(v)] != e; };
        return R.track < 0 && by(R.first) != 0 && by(R.last) != 0 && (on(R.first, R.edges.front()) || on(R.last, R.edges.back()));
    };
    for (const auto& R : w.runs) {
        if (R.unit < 0 || loop(w, R)) continue; // a loop is as short as what stands on it lets it be
        double acc = 0.0;
        for (std::size_t k = 0; k < R.edges.size(); ++k) {
            auto e = R.edges[k];
            const double l = w.edges[e].length;
            if (acc + l >= R.length / 2) {
                // A dead end's only signal stands by its switch, not by the stop: over its middle or not, the
                // piece from the switch to the signal takes none of the slack, the one on to the stop does (a
                // tester, 2026-12-29, Ильичёвская ГРЭС's М5, 69 m from switch 13 on a track of 130 m).
                if (R.edges.size() == 2 && w.nodes[k == 0 ? R.first : R.last].kind == Node::Kind::switch_ &&
                    w.nodes[k == 0 ? R.last : R.first].kind == Node::Kind::end)
                    e = R.edges[1 - k];
                middle[e] = 1;
                if (w.nodes[R.first].kind == Node::Kind::end || w.nodes[R.last].kind == Node::Kind::end || to_works(R.first) || to_works(R.last) ||
                    ((access[R.first] != none || access[R.last] != none) && !on_ladder(R)))
                    dead_end[e] = std::clamp(std::round(R.length / 90.0), R.length >= locomotive && (beside_works(R.first) || beside_works(R.last)) ? 2.0 : 1.0, 5.0);
                break;
            }
            acc += l;
        }
    }
    // The first switch of a fan a ladder sends off: its other side has the ladder's slant a column away.
    std::vector<char> by_slant(N, 0);
    for (std::uint32_t v = 0; v < N && v < w.street_side.size(); ++v) {
        if (w.street_side[v] == 0) continue;
        const auto r = w.edges[w.nodes[v].ports[static_cast<std::size_t>(w.street_side[v])]].run;
        if (r != none) by_slant[w.runs[r].first == v ? w.runs[r].last : w.runs[r].first] = 1;
    }
    // A piece's place of its slice edge, 0 at its low end, 1 at its high one, where a level crossing's road is on it.
    const auto road_on = [&](const std::uint32_t e, const Slice::Road::Place& place) -> std::optional<double> {
        const auto& E = w.edges[e];
        if (E.a == E.b || E.slice_edge >= w.slice->edges.size()) return std::nullopt;
        const auto& se = w.slice->edges[E.slice_edge];
        if (se.tdb != place.tdb || E.to - E.from < 1e-6) return std::nullopt;
        const double at = (se.to >= se.from ? place.metres - se.from : se.from - place.metres);
        if (at < E.from || at > E.to) return std::nullopt;
        const double along = (at - E.from) / (E.to - E.from);
        return w.low(E) == E.a ? along : 1.0 - along;
    };
    // A loop is drawn short, a road over it wants its columns beside the track's number (road_beside: before it, past it).
    constexpr double road_room = 0.9;
    std::vector<std::array<int, 2>> road_beside(w.edges.size(), {0, 0});
    for (std::uint32_t e = 0; w.options.spaced() && w.slice && !w.slice->roads.empty() && e < w.edges.size(); ++e)
        if (w.edges[e].run != none && loop(w, w.runs[w.edges[e].run]))
            for (const auto& road : w.slice->roads)
                for (const auto& place : road.places)
                    if (const auto along = road_on(e, place)) ++road_beside[e][*along < 0.5 ? 0 : 1];
    std::vector<double> min_len(w.edges.size(), 0.0);
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto& E = w.edges[e];
        if (E.a == E.b) continue;
        const auto L = w.low(E), H = w.high(E);
        if (E.bend != none) {
            const int d = std::abs(w.nodes[H].row - w.nodes[L].row);
            const auto arc_lo = turn_arc(w, L), arc_hi = turn_arc(w, H);
            const int lead_lo = std::max({E.lead_lo, branch_at(L, e) ? 1 : 0, arc_lo ? static_cast<int>(arc_lo->room) : 0});
            const int lead_hi = std::max({E.lead_hi, branch_at(H, e) ? 1 : 0, arc_hi ? static_cast<int>(arc_hi->room) : 0});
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
        const auto arc_lo = turn_arc(w, L), arc_hi = turn_arc(w, H);
        const int c1 = arc_lo ? static_cast<int>(arc_lo->room) : std::abs(w.nodes[L].row - E.home);
        const int c2 = arc_hi ? static_cast<int>(arc_hi->room) : std::abs(w.nodes[H].row - E.home);
        const bool free_end = w.nodes[L].kind != Node::Kind::switch_ || w.nodes[H].kind != Node::Kind::switch_;
        double hmin = (c1 == 0 && c2 == 0) || free_end ? 1.0 : 0.0;
        if ((c1 == 0 && c2 > 0 && branch_at(L, e)) || (c2 == 0 && c1 > 0 && branch_at(H, e))) hmin = 1.0;
        // A way over its row and back beside a ladder's slant: a column level, or its variant's button
        // (draw.cpp) has no place there (Брянск-Льговский's В8 at 149-88, on the slant of 139-151).
        if (c1 > 0 && c2 > 0 && (by_slant[L] || by_slant[H])) hmin = 1.0;
        // A body's middle (between two signals, or all of it): long enough to read as a track.
        const bool body = E.run != none && w.runs[E.run].unit >= 0;
        if (body && w.nodes[L].kind != Node::Kind::switch_ && w.nodes[H].kind != Node::Kind::switch_) hmin = E.track >= 0 ? 3.0 : 2.0;
        // Of a loop's pieces the labels on them say how long (label_items); by its turn the arc's room has a little of the level line.
        if (E.run != none && loop(w, w.runs[E.run])) {
            const auto far = arc_lo ? H : L;
            hmin = (arc_lo || arc_hi) && (w.nodes[far].kind == Node::Kind::joint || (arc_lo ? c2 : c1) > 0) ? 0.0 : 1.0;
            hmin += road_beside[e][0] + road_beside[e][1];
        }
        hmin = std::max({hmin, dead_end[e], static_cast<double>(E.lead_lo + E.lead_hi)});
        min_len[e] = c1 + c2 + hmin;
        add(L, H, min_len[e], 0);
    }
    // The station's tracks for trains (testers 2026-12-21: Титаровка's track
    // 4 drawn as a short hump over II, Староминская-Тимашевская's 9 and 10
    // short): a numbered track between two switches with an exit or route
    // signal at each end. Their switches and signals, for the pass after
    // the first solution (below).
    constexpr double inside = 30.0; // metres
    struct Span {
        std::uint32_t lo = 0, hi = 0;         // its switches, by s
        std::uint32_t sig_lo = 0, sig_hi = 0; // its outermost train signals' nodes, by s
        int row = 0;
    };
    std::vector<std::uint32_t> track_ends;
    std::vector<Span> spans;
    for (const auto& R : w.runs) {
        if (R.unit < 0 || R.track < 0 || R.first == R.last) continue;
        if (w.nodes[R.first].kind != Node::Kind::switch_ || w.nodes[R.last].kind != Node::Kind::switch_) continue;
        std::vector<std::uint32_t> signals;
        std::uint32_t v = R.first;
        for (std::size_t k = 0; k + 1 < R.edges.size(); ++k) {
            v = w.other(w.edges[R.edges[k]], v);
            for (const auto g : w.nodes[v].signals)
                if (w.slice && g < w.slice->signals.size() && (w.slice->signals[g].kind == SignalKind::exit || w.slice->signals[g].kind == SignalKind::route)) {
                    signals.push_back(v);
                    break;
                }
        }
        if (signals.size() < 2) continue;
        for (const auto e : {R.first, R.last})
            if (std::find(track_ends.begin(), track_ends.end(), e) == track_ends.end()) track_ends.push_back(e);
        const bool first_low = w.nodes[R.first].s <= w.nodes[R.last].s;
        spans.push_back({first_low ? R.first : R.last, first_low ? R.last : R.first, first_low ? signals.front() : signals.back(),
                         first_low ? signals.back() : signals.front(), w.units[static_cast<std::size_t>(R.unit)].row});
    }
    // A double slip is one symbol: its two ends each in one column, two
    // columns apart (its crossing line's X over two rows).
    for (const auto& sp : w.slips) {
        add(sp.lw, sp.dw, 0.0, 0, 4.0);
        add(sp.dw, sp.lw, 0.0, 0, 4.0);
        add(sp.le, sp.de, 0.0, 0, 4.0);
        add(sp.de, sp.le, 0.0, 0, 4.0);
        add(sp.lw, sp.le, 2.0, 0, 4.0);
        add(sp.le, sp.lw, -2.0, 0, 4.0);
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
    // Lines that cross on site have no order between them on a row they share, they meet somewhere there:
    // in the drawings tried so (build.cpp).
    std::set<std::pair<std::uint32_t, std::uint32_t>> crossing;
    if (w.free_crossings && w.real_edge_pairs)
        for (const auto& [a, b] : *w.real_edge_pairs)
            if (const auto ra = w.edges[a].run, rb = w.edges[b].run; ra != rb) crossing.insert({std::min(ra, rb), std::max(ra, rb)});
    const auto cross_on_site = [&](const Atom& a, const Atom& b) {
        return a.run != none && b.run != none && crossing.contains({std::min(a.run, b.run), std::max(a.run, b.run)});
    };
    std::map<int, std::vector<Atom>> rows;
    for (std::uint32_t v = 0; v < N; ++v) {
        const auto& n = w.nodes[v];
        Atom a;
        a.var_lo = a.var_hi = v;
        a.c_lo = n.stub < 0 ? -past_the_cut(w, v) : 0.0;
        a.c_hi = n.stub > 0 ? past_the_cut(w, v) : 0.0;
        a.s_lo = a.s_hi = a.mid = n.s;
        a.touch[0] = v;
        rows[n.row].push_back(a);
    }
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto& E = w.edges[e];
        if (E.a == E.b) continue;
        const auto L = w.low(E), H = w.high(E);
        const int rl = w.nodes[L].row, rh = w.nodes[H].row;
        const double mid = (w.nodes[L].s + w.nodes[H].s) / 2;
        if (E.bend != none) {
            const int d = std::abs(rh - rl);
            Atom first;
            first.run = E.run;
            first.var_lo = L;
            first.var_hi = E.bend;
            first.s_lo = w.nodes[L].s;
            first.s_hi = E.bend_s;
            first.mid = mid;
            first.touch[0] = L;
            first.touch[1] = E.bend;
            rows[rl].push_back(first);
            for (int j = 1; j < d; ++j) {
                Atom a;
                a.run = E.run;
                a.var_lo = a.var_hi = E.bend;
                a.c_lo = a.c_hi = j;
                a.s_lo = a.s_hi = E.bend_s;
                a.mid = mid;
                rows[rl + (rh > rl ? j : -j)].push_back(a);
            }
            Atom last;
            last.run = E.run;
            last.var_lo = E.bend;
            last.c_lo = d;
            last.var_hi = H;
            last.s_lo = E.bend_s;
            last.s_hi = w.nodes[H].s;
            last.mid = mid;
            last.touch[0] = H;
            rows[rh].push_back(last);
            continue;
        }
        // A double slip's crossing piece and its curves lie within its level
        // line on that row (they meet it at the slip's centre): no order there.
        if (E.slip_cross || E.slip_curve) continue;
        const int c1 = std::abs(rl - E.home), c2 = std::abs(rh - E.home);
        const auto arc_lo = turn_arc(w, L), arc_hi = turn_arc(w, H);
        Atom level;
        level.run = E.run;
        level.var_lo = L;
        level.c_lo = arc_lo ? arc_lo->reach : c1;
        level.var_hi = H;
        level.c_hi = -(arc_hi ? arc_hi->reach : c2);
        level.s_lo = w.nodes[L].s;
        level.s_hi = w.nodes[H].s;
        level.mid = mid;
        if (c1 == 0) level.touch[0] = L;
        if (c2 == 0) level.touch[1] = H;
        rows[E.home].push_back(level);
        const int d1 = E.home > rl ? 1 : -1;
        // A line's turn back over the rows between its two: its arc there, with the piece on the upper one.
        for (const auto& [arc, v] : {std::pair{arc_lo, L}, std::pair{arc_hi, H}}) {
            if (!arc || E.home != arc->above) continue;
            for (int r = arc->below + 1; r < arc->above; ++r) {
                Atom a;
                a.run = E.run;
                a.var_lo = a.var_hi = v;
                a.c_lo = a.c_hi = arc->side * arc->off(r);
                a.s_lo = a.s_hi = w.nodes[v].s;
                a.mid = mid;
                rows[r].push_back(a);
            }
        }
        for (int j = 1; j < c1 && !arc_lo; ++j) {
            Atom a;
            a.run = E.run;
            a.var_lo = a.var_hi = L;
            a.c_lo = a.c_hi = j;
            a.s_lo = a.s_hi = w.nodes[L].s + 0.001 * j;
            a.mid = mid;
            rows[rl + d1 * j].push_back(a);
        }
        const int d2 = rh > E.home ? 1 : -1;
        for (int j = 1; j < c2 && !arc_hi; ++j) {
            Atom a;
            a.run = E.run;
            a.var_lo = a.var_hi = H;
            a.c_lo = a.c_hi = -c2 + j;
            a.s_lo = a.s_hi = w.nodes[H].s - 0.001 * (c2 - j);
            a.mid = mid;
            rows[E.home + d2 * j].push_back(a);
        }
    }
    bool blocks_moved = false;
    for (auto& [row, atoms] : rows) {
        // In order of their middles along the station (research G §5).
        std::stable_sort(atoms.begin(), atoms.end(), [](const Atom& a, const Atom& b) {
            return std::make_tuple(a.s_lo + a.s_hi, a.s_lo) < std::make_tuple(b.s_lo + b.s_hi, b.s_lo);
        });
        // A node's block on its row: the level pieces into it and out of it
        // and the node, one line; nothing else lies inside it. An atom the
        // middles put there (a diagonal down to a node a few metres past
        // this one, not touching it) was ordered against neither side:
        // after the node and before the piece out of it, a contradiction,
        // one of them dropped (testers 2026-12-22: Краснодар-2's track 18,
        // its diagonal down to switch 26 drawn over track 24's level piece
        // into switch 28). It goes out of the block: before it when its own
        // piece lies mostly before the node along the station, else after.
        // A try of its own (build.cpp): kept where it draws better.
        for (std::size_t pass = 0; w.keep_blocks && pass < atoms.size(); ++pass) {
            bool moved = false;
            for (std::size_t i = 0; i < atoms.size() && !moved; ++i) {
                const Atom node = atoms[i];
                const auto v = node.var_lo;
                if (v >= N || node.var_hi != v || node.c_lo != 0.0 || node.c_hi != 0.0 || node.touch[0] != v) continue;
                std::size_t lo = i, hi = i;
                for (std::size_t j = 0; j < atoms.size(); ++j) {
                    const auto& a = atoms[j];
                    if (j < i && a.var_hi == v && a.c_hi == 0.0 && a.var_lo != v && shares(a, node)) lo = std::min(lo, j);
                    if (j > i && a.var_lo == v && a.c_lo == 0.0 && a.var_hi != v && shares(a, node)) hi = std::max(hi, j);
                }
                std::vector<Atom> before, block, after;
                for (std::size_t j = lo; j <= hi; ++j) {
                    const auto& a = atoms[j];
                    if (j == i || shares(a, node)) block.push_back(a);
                    else (a.mid < w.nodes[v].s ? before : after).push_back(a);
                }
                if (before.empty() && after.empty()) continue;
                std::vector<Atom> order_now(atoms.begin(), atoms.begin() + static_cast<std::ptrdiff_t>(lo));
                order_now.insert(order_now.end(), before.begin(), before.end());
                order_now.insert(order_now.end(), block.begin(), block.end());
                order_now.insert(order_now.end(), after.begin(), after.end());
                order_now.insert(order_now.end(), atoms.begin() + static_cast<std::ptrdiff_t>(hi) + 1, atoms.end());
                atoms = std::move(order_now);
                moved = blocks_moved = true;
            }
            if (!moved) break;
        }
        const auto in_order = [&](const Atom& a, const Atom& b) {
            const double gap = shares(a, b) ? 0.0 : 1.0;
            if (a.var_hi == b.var_lo) return;
            // Two ways into one switch on its row (the level one and a
            // diagonal's end): the level piece does not begin after the
            // switch it ends at. Such an order contradicted the piece itself,
            // and the labels' room between its ends was dropped with it.
            if (piece_ends.contains({b.var_lo, a.var_hi})) return;
            add(a.var_hi, b.var_lo, a.c_hi - b.c_lo + gap, 1);
        };
        // Each before the next one; past the ones it crosses on site, before the first it does not.
        for (std::size_t i = 0; i + 1 < atoms.size(); ++i) {
            std::size_t j = i + 1;
            while (j < atoms.size() && cross_on_site(atoms[i], atoms[j])) ++j;
            if (j < atoms.size()) in_order(atoms[i], atoms[j]);
            if (j == i + 1) continue;
            std::size_t k = i + 1; // and the next one after the last before it that it does not cross
            while (k > 0 && cross_on_site(atoms[k - 1], atoms[i + 1])) --k;
            if (k > 0) in_order(atoms[k - 1], atoms[i + 1]);
        }
        // A diagonal among others on its way over the row: before the next line or node there past those
        // diagonals too, and after the last one before them. The order of two diagonals side by side may
        // contradict another row's and be dropped, their room to what stands beyond them with it
        // (Околицы: the buffer of ТЧэ 59 on the way from 65 to 71).
        if (w.free_crossings) {
            const auto passing = [](const Atom& a) { return a.var_lo == a.var_hi && a.c_lo == a.c_hi && a.c_lo != 0.0; };
            for (std::size_t i = 0; i < atoms.size(); ++i) {
                if (!passing(atoms[i])) continue;
                std::size_t next = i + 1;
                while (next < atoms.size() && passing(atoms[next])) ++next;
                if (next > i + 1 && next < atoms.size() && !cross_on_site(atoms[i], atoms[next])) in_order(atoms[i], atoms[next]);
                std::size_t last = i;
                while (last > 0 && passing(atoms[last - 1])) --last;
                if (last < i && last > 0 && !cross_on_site(atoms[last - 1], atoms[i])) in_order(atoms[last - 1], atoms[i]);
            }
        }
    }
    w.blocks_moved = blocks_moved;
    if (w.if_blocks_move && !blocks_moved) return;
    // A unit moved off a cut's row past the cut (rows.cpp) is still past it:
    // its nodes further along the station than the cut are drawn no nearer
    // the middle than the cut (testers 2026-12-22: Зикеево's two parks, one
    // past the other's cut, drawn one over the other). Not access tracks'
    // (above): they are drawn by their switch. Of the weakest kind: a
    // contradiction drops it first.
    for (const auto& [c, u] : w.past_cut) {
        const auto& cut = w.nodes[c];
        if (cut.stub == 0 || u < 0) continue;
        for (const auto ri : w.units[static_cast<std::size_t>(u)].runs)
            for (const auto e : w.runs[ri].edges)
                for (const auto v : {w.edges[e].a, w.edges[e].b}) {
                    const auto& n = w.nodes[v];
                    if (v == c || n.row == cut.row || (n.s - cut.s) * cut.stub <= 1.0 || access[v] != none) continue;
                    if (cut.stub > 0) add(c, v, 0.0, 5, 0.25);
                    else add(v, c, 0.0, 5, 0.25);
                }
    }
    // On a console an access track ends no farther out than the station's entry signal on that side, the outermost
    // one (a dispatcher among the testers, 2026-12-29: «подъездные пути не должны выходить за входные по
    // расстоянию»; Немцово's way to the plywood works ran on eight columns past «Н»). Not one that ends farther out
    // on the ground too: it would only draw the entries' tracks longer. Of the weakest kind.
    for (const int side : {-1, +1}) {
        std::uint32_t entry = none;
        for (std::uint32_t v = 0; v < N; ++v) {
            const auto& n = w.nodes[v];
            if (n.stub != side || n.slice_node == none || !w.slice || ends_access(w, v) || w.slice->nodes[n.slice_node].signal < 0) continue;
            if (entry == none || (n.s - w.nodes[entry].s) * side > 0.0) entry = v;
        }
        for (std::uint32_t v = 0; entry != none && v < N; ++v) {
            if (w.nodes[v].stub != side || (w.nodes[v].s - w.nodes[entry].s) * side > 50.0 || !ends_access(w, v)) continue;
            if (side > 0) add(v, entry, access_columns, 5, 0.25);
            else add(entry, v, access_columns, 5, 0.25);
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
    // The labels' room from the tracks' diagonals (kind 4): laid after the rest are solved, so
    // a cycle they make drops one of them and never what the rest kept.
    std::vector<Constraint> late;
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
        // Each text after the one before it; a track's diagonal (owner -2,
        // labels.cpp) between the texts it stands between, never kept from
        // another track's.
        const auto chain = [&](const std::vector<const BandItem*>& list) {
            const auto link = [&](const BandItem* a, const BandItem* b) {
                if (a->var == b->var) return;
                const double k = std::max(room(a->var), room(b->var));
                if (k <= 0.0) return;
                const double gap = (a->hi - b->lo + 0.25) * k;
                if (a->owner != -2 && b->owner != -2) {
                    add(a->var, b->var, gap, 2, 0.5);
                    return;
                }
                const auto before = cs.size();
                add(a->var, b->var, gap, 4, 0.5);
                if (cs.size() > before) {
                    late.push_back(cs.back());
                    cs.pop_back();
                }
            };
            const BandItem* text = nullptr;
            std::vector<const BandItem*> tracks; // since that text
            for (const auto* it : list) {
                if (text) link(text, it);
                if (it->owner == -2) {
                    tracks.push_back(it);
                    continue;
                }
                for (const auto* t : tracks) link(t, it);
                tracks.clear();
                text = it;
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
        const auto arc_lo = turn_arc(w, tl.left), arc_hi = turn_arc(w, tl.right);
        const double c1 = arc_lo ? arc_lo->reach / 2 : std::abs(L.row - tl.row), c2 = arc_hi ? arc_hi->reach / 2 : std::abs(H.row - tl.row);
        // A track's number inside its own level piece, at every zoom (by a turn over the end of its arc too).
        const double half = tl.width / 2 + 0.4;
        std::array<int, 2> beside{0, 0};
        for (const auto e : w.adjacent[tl.left])
            if (w.low(w.edges[e]) == tl.left && w.high(w.edges[e]) == tl.right) beside = road_beside[e];
        add(tl.left, tl.var, c1 + half + beside[0] * road_room, 2, 2.0);
        add(tl.var, tl.right, c2 + half + beside[1] * road_room, 2, 2.0);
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
        on.resize(cs.size(), true);
        ++effort().solutions;
        Paths paths(w.vars, cs, on);
        for (int round = 0; round < 2000; ++round) {
            const auto cycle = paths.longest(w.x);
            if (cycle.empty()) return;
            std::size_t worst = cycle.front();
            for (const auto ci : cycle) {
                const auto& c = cs[ci];
                const auto& d = cs[worst];
                if (std::tie(c.kind, d.weight, c.gap) > std::tie(d.kind, c.weight, d.gap)) worst = ci;
            }
            on[worst] = false;
            paths.drop(cs[worst].from, worst);
            ++dropped;
        }
    };
    solve();
    if (!late.empty()) {
        cs.insert(cs.end(), late.begin(), late.end());
        solve();
    }

    // The descent: each variable within what its constraints allow, toward
    // its pieces' least lengths (connectors 3, bodies 0.2), a track's number
    // to its stretch's middle.
    const auto compact = [&] {
        // What each variable hangs on, one after another: its constraints from others and to others.
        struct Tie {
            double gap;
            std::uint32_t var;
        };
        struct Ties {
            std::vector<std::uint32_t> first;
            std::vector<Tie> at;
        };
        const auto vars = static_cast<std::uint32_t>(w.vars);
        const auto by_variable = [&](const auto& own, const auto& far) {
            Ties t;
            t.first.assign(vars + 1, 0);
            for (std::size_t i = 0; i < cs.size(); ++i)
                if (on[i]) ++t.first[own(cs[i]) + 1];
            for (std::uint32_t v = 0; v < vars; ++v) t.first[v + 1] += t.first[v];
            t.at.resize(t.first[vars]);
            auto next = t.first;
            for (std::size_t i = 0; i < cs.size(); ++i)
                if (on[i]) t.at[next[own(cs[i])]++] = {cs[i].gap, far(cs[i])};
            return t;
        };
        const auto from_of = [](const Constraint& c) { return c.from; };
        const auto to_of = [](const Constraint& c) { return c.to; };
        const Ties in = by_variable(to_of, from_of), out = by_variable(from_of, to_of);
        // A body's slack goes into its middle piece; its pieces toward its
        // ends are as short as they may be, as the connectors: a signal
        // stands by the throat it guards, next to its switch, not out toward
        // the middle of its track.
        struct Pull {
            enum class Way : std::uint8_t { bend, high_of_bend, low_of_bend, high, low } way;
            std::uint32_t one = 0, other = 0; // the variables it goes by
            double lead_lo = 0.0, lead_hi = 0.0, rows = 0.0, least = 0.0, weight = 0.0;
        };
        std::vector<std::vector<Pull>> pulls(N + B);
        for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
            const auto& E = w.edges[e];
            if (E.a == E.b) continue;
            const bool body = E.run != none && w.runs[E.run].unit >= 0;
            const double wt = body && middle[e] ? 0.2 : 3.0;
            const auto L = w.low(E), H = w.high(E);
            using Way = Pull::Way;
            if (E.bend != none) {
                // Its level parts and the diagonal: as short as they may be.
                const Pull p{Way::bend, L, H, static_cast<double>(E.lead_lo), static_cast<double>(E.lead_hi), static_cast<double>(std::abs(w.nodes[H].row - w.nodes[L].row)), 0.0, wt};
                for (const auto v : {E.a, E.b}) {
                    auto& q = pulls[v].emplace_back(p);
                    q.way = v == H ? Way::high_of_bend : Way::low_of_bend;
                    q.one = E.bend;
                }
                pulls[E.bend].push_back(p);
                continue;
            }
            for (const auto v : {E.a, E.b}) pulls[v].push_back({v == H ? Way::high : Way::low, v == H ? L : H, 0, 0.0, 0.0, 0.0, min_len[e], wt});
        }
        // A track's number amid its line's level part.
        struct Amid {
            double before = 0.0, after = 0.0;
        };
        std::vector<Amid> amid;
        for (const auto& tl : w.track_labels) {
            const auto arc_lo = turn_arc(w, tl.left), arc_hi = turn_arc(w, tl.right);
            amid.push_back({arc_lo ? arc_lo->reach : std::abs(w.nodes[tl.left].row - tl.row), arc_hi ? arc_hi->reach : std::abs(w.nodes[tl.right].row - tl.row)});
        }
        // Whose place each variable's is worked out from: once it has moved they are looked at again, the rest stand
        // as they are.
        Ties watch;
        {
            watch.first.assign(vars + 1, 0);
            const auto each = [&](const auto& tell) { // (whose, who watches it), but for the constraints'
                for (std::uint32_t v = 0; v < N + B; ++v)
                    for (const auto& p : pulls[v]) {
                        tell(p.one, v);
                        if (p.way == Pull::Way::bend) tell(p.other, v);
                    }
                for (std::size_t t = 0; t < T; ++t)
                    for (const auto node : {w.track_labels[t].left, w.track_labels[t].right}) tell(node, static_cast<std::uint32_t>(N + B + t));
                for (std::size_t r = 0; r < roads; ++r)
                    for (const auto& [e, along] : road_at[r])
                        for (const auto node : {w.edges[e].a, w.edges[e].b}) tell(node, static_cast<std::uint32_t>(N + B + T + r));
            };
            each([&](const std::uint32_t whose, std::uint32_t) { ++watch.first[whose + 1]; });
            for (std::uint32_t v = 0; v < vars; ++v) watch.first[v + 1] += watch.first[v];
            watch.at.resize(watch.first[vars]);
            auto next = watch.first;
            each([&](const std::uint32_t whose, const std::uint32_t who) { watch.at[next[whose]++] = {0.0, who}; });
        }
        std::vector<std::uint8_t> ask(vars, 1);
        struct Place {
            double x;
            std::uint32_t v;
        };
        std::vector<Place> order(vars); // from the lowest column on
        for (std::uint32_t v = 0; v < vars; ++v) order[v] = {0.0, v};
        bool down = false; // the last sweep went from the highest one
        std::size_t asked = 0; // the constraints looked at
        const auto lower = [](const Place& a, const Place& b) { return a.x < b.x; };
        const auto sweeps = [&] {
            for (int sweep = 0; sweep < 60; ++sweep) {
                // In the columns' order, up and down in turn; the ones in one column as the sweep before took them.
                std::size_t falls = 0;
                for (std::uint32_t k = 0; k < vars; ++k) {
                    order[k].x = w.x[order[k].v];
                    if (k > 0 && order[k].x < order[k - 1].x) ++falls;
                }
                if (falls * 8 > vars) std::stable_sort(order.begin(), order.end(), lower);
                else if (falls > 0) {
                    for (std::uint32_t k = 1; k < vars; ++k) {
                        const Place p = order[k];
                        std::uint32_t to = k;
                        for (; to > 0 && p.x < order[to - 1].x; --to) order[to] = order[to - 1];
                        order[to] = p;
                    }
                }
                if (down)
                    for (std::uint32_t k = 0; k < vars;) {
                        std::uint32_t end = k + 1;
                        while (end < vars && order[end].x == order[k].x) ++end;
                        std::reverse(order.begin() + k, order.begin() + end);
                        k = end;
                    }
                down = sweep % 2 != 0;
                bool changed = false;
                for (std::uint32_t k = 0; k < vars; ++k) {
                    const auto v = order[down ? vars - 1 - k : k].v;
                    if (!ask[v]) continue;
                    ask[v] = 0;
                    asked += in.first[v + 1] - in.first[v] + out.first[v + 1] - out.first[v];
                    if (editing && v == anchor) continue;
                    double lo = -1e300, hi = 1e300;
                    for (auto i = in.first[v]; i < in.first[v + 1]; ++i) lo = std::max(lo, w.x[in.at[i].var] + in.at[i].gap);
                    for (auto i = out.first[v]; i < out.first[v + 1]; ++i) hi = std::min(hi, w.x[out.at[i].var] - out.at[i].gap);
                    double num = 0.0, den = 0.0;
                    if (v < N + B) {
                        for (const auto& p : pulls[v]) {
                            double want = 0.0;
                            switch (p.way) {
                            case Pull::Way::bend: want = (w.x[p.one] + p.lead_lo + w.x[p.other] - p.rows - p.lead_hi) / 2; break;
                            case Pull::Way::high_of_bend: want = w.x[p.one] + p.rows + p.lead_hi; break;
                            case Pull::Way::low_of_bend: want = w.x[p.one] - p.lead_lo; break;
                            case Pull::Way::high: want = w.x[p.one] + p.least; break;
                            case Pull::Way::low: want = w.x[p.one] - p.least; break;
                            }
                            num += p.weight * want;
                            den += p.weight;
                        }
                    } else if (v < N + B + T) {
                        const auto& tl = w.track_labels[v - N - B];
                        const auto& a = amid[v - N - B];
                        num = (w.x[tl.left] + a.before + w.x[tl.right] - a.after) / 2;
                        den = 1.0;
                    } else if (v < N + B + T + roads) {
                        // A road: amid its places on the tracks as they are drawn.
                        for (const auto& [e, along] : road_at[v - N - B - T]) {
                            const auto& E = w.edges[e];
                            num += w.x[w.low(E)] + along * (w.x[w.high(E)] - w.x[w.low(E)]);
                            den += 1.0;
                        }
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
                        for (auto i = in.first[v]; i < in.first[v + 1]; ++i) ask[in.at[i].var] = 1;
                        for (auto i = out.first[v]; i < out.first[v + 1]; ++i) ask[out.at[i].var] = 1;
                        for (auto i = watch.first[v]; i < watch.first[v + 1]; ++i) ask[watch.at[i].var] = 1;
                    }
                }
                if (!changed) break;
            }
        };
        sweeps();
        // A loop's turn is held by its shorter side: the switch there and all that is tight to it stay where each is
        // best alone, and the other side keeps its slack. Together they go on, a column at a time, while the pieces
        // get shorter so and the drawing no wider.
        bool moved = false;
        for (std::uint32_t v = 0; v < N; ++v) {
            const auto arc = turn_arc(w, v);
            if (!arc) continue;
            const double step = arc->side;
            for (int guard = 0; guard < 60; ++guard) {
                std::vector<char> with(w.vars, 0);
                std::vector<std::uint32_t> stack{v};
                with[v] = 1;
                while (!stack.empty()) {
                    const auto u = stack.back();
                    stack.pop_back();
                    const auto& by = step > 0 ? out : in;
                    for (auto k = by.first[u]; k < by.first[u + 1]; ++k) {
                        const auto o = by.at[k].var;
                        const auto to = step > 0 ? o : u, from = step > 0 ? u : o;
                        if (with[o] || w.x[to] - w.x[from] - by.at[k].gap >= 1.0 - 1e-6) continue;
                        with[o] = 1;
                        stack.push_back(o);
                    }
                }
                double longer = 0.0;
                for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
                    const auto& E = w.edges[e];
                    if (E.a == E.b || with[E.a] == with[E.b]) continue;
                    const double wt = E.run != none && w.runs[E.run].unit >= 0 && middle[e] ? 0.2 : 3.0;
                    longer += (with[w.high(E)] ? step : -step) * wt;
                }
                const auto [lo, hi] = std::minmax_element(w.x.begin(), w.x.begin() + static_cast<std::ptrdiff_t>(N));
                bool inside = !(editing && with[anchor]);
                for (std::uint32_t u = 0; u < N && inside; ++u) inside = !with[u] || (w.x[u] + step >= *lo - 1e-6 && w.x[u] + step <= *hi + 1e-6);
                if (!inside || longer > -1e-6) break;
                for (std::uint32_t u = 0; u < w.vars; ++u)
                    if (with[u]) w.x[u] += step;
                moved = true;
            }
        }
        if (moved) {
            std::fill(ask.begin(), ask.end(), std::uint8_t{1});
            sweeps();
        }
        effort().constraints += asked;
    };
    compact();
    // The station's tracks as long as the tracks beside them, in the quick
    // try too: the labels' order comes from it, and a track drawn short there
    // kept a signal's name before names it stands far past on the ground
    // (testers 2026-12-22: Краснодар-1's НМ8, 82 m from switch 117 beside НМ7
    // and НМ9, held before switch 41's number, in the middle of track 8). First, two such tracks' ends
    // at one throat are kept near each other; where the drawing so found
    // puts a switch at another such track's end (on another row, well
    // inside a track's switches along the station) outside the track's
    // switches, that switch is kept between them; and the columns solved
    // again. Then a track drawn between its signals at under 0.75 of the
    // station's tracks' median columns per metre is drawn at 0.75 of it, and
    // the columns solved again. Both of the weakest kind (a contradiction
    // drops them first); the new drawing kept unless it scores worse than
    // the first (build.cpp's quick score: extra crossings 4, bad switches 3,
    // overlaps 1); taken back, they are gone, so no later solution (an
    // edit's, the length rule's below) brings them back.
    // A drawing's extra crossings, bad switches and overlaps.
    const auto faults = [&] {
        for (std::uint32_t v = 0; v < N; ++v) w.nodes[v].col = w.x[v]; // as drawn (set again below)
        return count_faults(w);
    };
    const auto score = [&] {
        const auto [extra, bad, overlaps] = faults();
        return extra * 4 + bad * 3 + overlaps;
    };
    if (!spans.empty()) {
        const auto first = w.x;
        const auto first_on = on;
        const std::size_t first_dropped = dropped;
        const std::size_t before = cs.size();
        // Two tracks' ends on one side at one throat on the ground (within
        // 60 m): within a ladder's columns of each other (one a row between
        // them, and one) on the drawing (testers 2026-12-22: Каневская's
        // tracks I and 3 ended at switch 20, 50 m from track 4's switch 18
        // and a dozen columns west of it; track 3 drawn short). One track's
        // west end by another's east end is a line of tracks, not a throat.
        constexpr double throat = 60.0;
        for (std::size_t i = 0; i < spans.size(); ++i)
            for (std::size_t j = i + 1; j < spans.size(); ++j) {
                if (spans[i].row == spans[j].row) continue;
                for (const auto& [u, v] : {std::pair{spans[i].lo, spans[j].lo}, std::pair{spans[i].hi, spans[j].hi}}) {
                    if (u == v || std::abs(w.nodes[u].s - w.nodes[v].s) > throat) continue;
                    const double k = std::abs(w.nodes[u].row - w.nodes[v].row) + 1.0;
                    if (std::abs(w.x[u] - w.x[v]) <= k + 1e-6) continue;
                    add(u, v, -k, 5, 0.25);
                    add(v, u, -k, 5, 0.25);
                }
            }
        for (const auto& sp : spans) {
            if (w.x[sp.hi] < w.x[sp.lo]) continue; // drawn against s: left as it is
            for (const auto v : track_ends) {
                if (v == sp.lo || v == sp.hi || w.nodes[v].row == sp.row) continue;
                if (w.nodes[v].s < w.nodes[sp.lo].s + inside || w.nodes[v].s > w.nodes[sp.hi].s - inside) continue;
                if (w.x[v] < w.x[sp.lo] - 1e-6) add(sp.lo, v, 0.0, 5, 0.25);
                if (w.x[v] > w.x[sp.hi] + 1e-6) add(v, sp.hi, 0.0, 5, 0.25);
            }
        }
        if (cs.size() > before) {
            solve(); // the constraints dropped before stay dropped
            compact();
        }
        const std::size_t ordered = cs.size();
        constexpr double share = 0.75;
        const auto metres = [&](const Span& sp) { return w.nodes[sp.sig_hi].s - w.nodes[sp.sig_lo].s; };
        std::vector<double> per_metre;
        for (const auto& sp : spans)
            if (metres(sp) > inside && w.x[sp.sig_hi] >= w.x[sp.sig_lo]) per_metre.push_back((w.x[sp.sig_hi] - w.x[sp.sig_lo]) / metres(sp));
        if (per_metre.size() >= 3) {
            const auto mid = per_metre.begin() + static_cast<std::ptrdiff_t>(per_metre.size() / 2);
            std::nth_element(per_metre.begin(), mid, per_metre.end());
            for (const auto& sp : spans) {
                if (metres(sp) <= inside || w.x[sp.sig_hi] < w.x[sp.sig_lo]) continue;
                const double want = std::floor(share * *mid * metres(sp));
                if (w.x[sp.sig_hi] - w.x[sp.sig_lo] < want - 1e-6) add(sp.sig_lo, sp.sig_hi, want, 5, 0.25);
            }
        }
        if (cs.size() > ordered) {
            solve();
            compact();
        }
        if (cs.size() > before) {
            const auto now = w.x;
            w.x = first;
            const std::size_t first_score = score();
            w.x = now;
            if (score() > first_score) {
                w.x = first;
                cs.resize(before);
                on = first_on;
                dropped = first_dropped;
            }
        }
    }
    // Every numbered track at the station's scale (dispatchers 2026-12-24:
    // Краснодар-1's sorting tracks 19-24, 330-710 m on the ground, were
    // drawn a column or two long beside the arrival park's 20 columns; «лучше
    // пусть станция не влезает, чем будет каша»). The rule above takes only
    // the tracks for trains, and against a median that the short tracks pull
    // down; a track with no train signal at its ends (a sorting park, a fan
    // of dead ends) kept its least length, a column or two, the dead ends up
    // to five. Now a numbered track's level part (its ends' columns apart,
    // less its diagonals there) is at least
    //     round(scale × metres),
    // metres its length on the ground (its pieces', not its ends' s apart:
    // a track at an angle to the station or curving away is longer than its
    // s says; measured on s, Успенская's quartile came out at 3.3 columns
    // per 100 m, its yard's tracks about 0.6-0.8 of their length in s, and
    // the station 368 columns wide, 247 before), scale the upper quartile of the
    // columns per metre of the station's tracks of 200 m and more as drawn
    // so far (the long ones drawn at their labels' length, not their
    // least: the station's typical scale), never under a column to 120 m
    // (0.75 of the dead ends' 90 m; the dispatchers on the first try, at 0.75
    // of the quartile: «можно чуть длиннее»). Not an
    // access track whose far end lies past a cut: those stay by their switch
    // (testers 2026-12-22, Краснодар-2's 17-27 past its «ЧД»), nor a piece
    // to a stretch's cut. Of the weakest kind; all of them kept unless the
    // drawing then has more extra crossings, more bad switches or more
    // overlaps than before, any one of them (dispatchers 2026-12-24: no
    // station worse than before the rule; a weighted score took Сухиничи-
    // Главные's crossing for five overlaps), or one of them contradicts
    // another constraint, else each half tried on its own, and so on, six
    // tries at most. On a console's layout (Work::label_pairs) a try is kept
    // only where its labels over one another in the window do not grow
    // either (all routes' consoles against v0.77.0, 2026-12-24: Краснодар-1's
    // 152 over Г1, Междуреченск's 190 over 174), and the halves go on to 24
    // tries, so that only the tracks by such a clash stay short, not the
    // whole station. Only in the finished drawing's last solution
    // (length_rule; build.cpp): the quick tries and the labels' pass, and
    // so the drawing before the rule, are as without it. The station gets
    // wider: it scrolls, the consoles pan it.
    if (w.length_rule) {
        constexpr double long_track = 200.0;         // metres
        constexpr double least_scale = 0.75 / 90.0;  // columns per metre: a column to 120 m
        struct Level {
            std::uint32_t lo = 0, hi = 0; // its ends, by s
            double off = 0.0;             // the columns of its diagonals at both ends
            double metres = 0.0;
        };
        std::vector<Level> levels;
        for (const auto& R : w.runs) {
            if (R.unit < 0 || R.track < 0 || R.first == R.last || R.edges.empty() || w.cut_short.contains(static_cast<std::uint32_t>(&R - w.runs.data()))) continue;
            if (loop(w, R)) continue; // no shorter than what stands on it, no longer
            if (w.nodes[R.first].kind == Node::Kind::cut || w.nodes[R.last].kind == Node::Kind::cut) continue;
            const bool first_low = w.nodes[R.first].s <= w.nodes[R.last].s;
            const std::uint32_t lo = first_low ? R.first : R.last, hi = first_low ? R.last : R.first;
            double metres = 0.0; // on the ground
            for (const auto e : R.edges) metres += w.edges[e].length;
            if (metres <= inside) continue;
            if (access[lo] != none || access[hi] != none) {
                bool past = false;
                for (std::uint32_t c = 0; c < N && !past; ++c) {
                    const auto& n = w.nodes[c];
                    if (n.kind != Node::Kind::cut || n.stub == 0) continue;
                    past = n.stub > 0 ? w.nodes[hi].s > n.s + 1.0 : w.nodes[lo].s < n.s - 1.0;
                }
                if (past) continue;
            }
            const int row = w.units[static_cast<std::size_t>(R.unit)].row;
            // The columns an end edge spends off the track's row (drawn_edges): its diagonal, and
            // a bend's level lead before it.
            const auto off_at = [&](const std::uint32_t v, const std::uint32_t e) {
                const auto& E = w.edges[e];
                double c = std::abs(w.nodes[v].row - row);
                if (E.bend != none) c += v == w.low(E) ? E.lead_lo : E.lead_hi;
                return c;
            };
            levels.push_back({lo, hi, off_at(R.first, R.edges.front()) + off_at(R.last, R.edges.back()), metres});
        }
        std::vector<double> per;
        for (const auto& l : levels)
            if (l.metres >= long_track && w.x[l.hi] >= w.x[l.lo]) per.push_back(std::max(0.0, w.x[l.hi] - w.x[l.lo] - l.off) / l.metres);
        double scale = least_scale;
        if (per.size() >= 3) {
            const auto q = per.begin() + static_cast<std::ptrdiff_t>((per.size() - 1) * 3 / 4);
            std::nth_element(per.begin(), q, per.end());
            scale = std::max(scale, *q);
        }
        if (w.scale_most > 0.0) scale = std::min(scale, w.scale_most);
        w.track_scale = scale;
        struct Want {
            std::uint32_t lo = 0, hi = 0;
            double gap = 0.0;
        };
        std::vector<Want> wants;
        for (const auto& l : levels) {
            if (w.x[l.hi] < w.x[l.lo]) continue; // drawn against s: left as it is
            const double want = std::round(scale * l.metres);
            if (want < 1.0) continue;
            if (w.x[l.hi] - w.x[l.lo] < want + l.off - 1e-6) wants.push_back({l.lo, l.hi, want + l.off});
        }
        // Along the station, so that a half is one part of it.
        std::sort(wants.begin(), wants.end(), [&](const Want& a, const Want& b) {
            return std::make_tuple(w.nodes[a.lo].s, a.lo, a.hi) < std::make_tuple(w.nodes[b.lo].s, b.lo, b.hi);
        });
        if (!wants.empty()) {
            auto best = faults();
            const auto no_worse = [](const auto& a, const auto& b) {
                return std::get<0>(a) <= std::get<0>(b) && std::get<1>(a) <= std::get<1>(b) && std::get<2>(a) <= std::get<2>(b);
            };
            // A console's labels over one another, the drawing as it stands (faults() set the nodes' columns).
            const bool labels = static_cast<bool>(w.label_pairs);
            std::size_t best_labels = labels ? w.label_pairs(w) : 0;
            const int most_tries = labels ? 24 : 6;
            std::vector<std::pair<std::size_t, std::size_t>> todo{{0, wants.size()}};
            for (int tries = 0; !todo.empty() && tries < most_tries; ++tries) {
                const auto range = todo.back();
                todo.pop_back();
                const auto x_was = w.x;
                const auto on_was = on;
                const std::size_t cs_was = cs.size(), dropped_was = dropped;
                for (std::size_t i = range.first; i < range.second; ++i) add(wants[i].lo, wants[i].hi, wants[i].gap, 5, 0.25);
                solve();
                compact();
                if (dropped == dropped_was) {
                    if (const auto now = faults(); no_worse(now, best)) {
                        if (const std::size_t pairs = labels ? w.label_pairs(w) : 0; pairs <= best_labels) {
                            best = now;
                            best_labels = pairs;
                            continue;
                        }
                    }
                }
                w.x = x_was;
                cs.resize(cs_was);
                on = on_was;
                dropped = dropped_was;
                if (range.second - range.first > 1) {
                    const std::size_t mid = range.first + (range.second - range.first) / 2;
                    todo.emplace_back(mid, range.second);
                    todo.emplace_back(range.first, mid);
                }
            }
        }
    }

    // The level crossings (a tester, 2026-12-28, Немцово's: «переезд должен быть в одну линию»): a road that
    // crosses several tracks at one place on the ground met them in columns far apart, each track being laid
    // out by its own things. Now what stands before the road on each of its tracks (a signal, a switch) is
    // drawn before one column and what stands past it after that column, and in the bands between them the
    // labels and the other lines are kept off it. Road by road, of the weakest kind: kept where nothing else
    // is dropped for it, the drawing has no more faults and, on a console, no more labels over one another;
    // else with no room from the labels; else for the tracks beside one another that take it, the most of
    // them; else its pieces stay where they are (signalling/route_crossings.cpp draws them).
    if (roads > 0) {
        constexpr double margin = 0.35;      // columns from a signal, a switch (route_crossings.cpp, end_margin)
        constexpr double half_road = 0.45;   // the road with its red bars, and a little
        w.roads_drawn.assign(roads, {});
        struct Meet {
            std::uint32_t edge = 0;
            double along = 0.0; // of its length from its low end
            double s = 0.0;
            int row = 0;
            double before = 0.0, after = 0.0; // the columns of its slants at its low end and its high end
            bool level = false;
        };
        const auto no_worse = [](const auto& a, const auto& b) {
            return std::get<0>(a) <= std::get<0>(b) && std::get<1>(a) <= std::get<1>(b) && std::get<2>(a) <= std::get<2>(b);
        };
        auto best = faults();
        std::size_t best_labels = w.label_pairs ? w.label_pairs(w) : 0;
        for (std::size_t r = 0; r < roads; ++r) {
            std::vector<Meet> meets;
            for (const auto& place : w.slice->roads[r].places)
                for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
                    const auto along = road_on(e, place);
                    if (!along) continue;
                    const auto& E = w.edges[e];
                    const auto L = w.low(E), H = w.high(E);
                    Meet m;
                    m.edge = e;
                    m.along = *along;
                    m.s = w.nodes[L].s + m.along * (w.nodes[H].s - w.nodes[L].s);
                    m.level = E.bend == none && !E.pure;
                    m.row = m.level ? E.home : w.nodes[m.along < 0.5 ? L : H].row;
                    if (m.level) {
                        const auto arc_lo = turn_arc(w, L), arc_hi = turn_arc(w, H);
                        m.before = arc_lo ? arc_lo->reach : std::abs(w.nodes[L].row - E.home);
                        m.after = arc_hi ? arc_hi->reach : std::abs(w.nodes[H].row - E.home);
                    }
                    meets.push_back(m);
                    break;
                }
            w.roads_drawn[r].tracks = meets.size();
            if (meets.size() < 2) continue;
            std::stable_sort(meets.begin(), meets.end(), [](const Meet& a, const Meet& b) { return a.row < b.row; });
            const auto column = static_cast<std::uint32_t>(N + B + T + r);
            const auto attempt = [&](const std::size_t from, const std::size_t count, const bool labels) {
                const std::vector<Meet> part(meets.begin() + static_cast<std::ptrdiff_t>(from), meets.begin() + static_cast<std::ptrdiff_t>(from + count));
                const auto x_was = w.x;
                const auto on_was = on;
                const auto at_was = road_at[r];
                const std::size_t cs_was = cs.size(), dropped_was = dropped;
                road_at[r].clear();
                for (const auto& m : part) {
                    const auto& E = w.edges[m.edge];
                    add(w.low(E), column, m.before + margin, 5, 0.25);
                    add(column, w.high(E), m.after + margin, 5, 0.25);
                    road_at[r].emplace_back(m.edge, m.along);
                }
                if (labels) {
                    const int bottom = part.front().row, top = part.back().row;
                    const auto s_on = [&](const int row) { // where the road is along the station by that row
                        const auto near = std::min_element(part.begin(), part.end(), [&](const Meet& a, const Meet& b) { return std::abs(a.row - row) < std::abs(b.row - row); });
                        return near->s;
                    };
                    const auto own = [&](const std::uint32_t var) { // a slant the road itself crosses
                        return std::any_of(part.begin(), part.end(), [&](const Meet& m) {
                            const auto& E = w.edges[m.edge];
                            return !m.level && (E.a == var || E.b == var || E.bend == var);
                        });
                    };
                    for (const auto& [band, items] : bands) {
                        if (band < bottom - 1 || band > top) continue;
                        for (const int part_of : {-1, +1}) {
                            if ((band == bottom - 1 && part_of < 0) || (band == top && part_of > 0)) continue; // past the road's ends
                            const double s = s_on(part_of < 0 ? band : band + 1);
                            const BandItem *before = nullptr, *after = nullptr;
                            for (const auto* it : items) {
                                if ((it->half != 0 && it->half != part_of) || (it->owner == -2 && own(it->var))) continue;
                                if (it->s < s) {
                                    if (!before || w.x[it->var] + it->hi > w.x[before->var] + before->hi) before = it;
                                } else if (!after || w.x[it->var] + it->lo < w.x[after->var] + after->lo)
                                    after = it;
                            }
                            if (before && after && w.x[before->var] + before->hi > w.x[after->var] + after->lo) continue; // no order between them here
                            if (before) add(before->var, column, before->hi + half_road, 5, 0.25);
                            if (after) add(column, after->var, half_road - after->lo, 5, 0.25);
                        }
                    }
                }
                solve();
                compact();
                if (dropped == dropped_was)
                    if (const auto now = faults(); no_worse(now, best))
                        if (const std::size_t pairs = w.label_pairs ? w.label_pairs(w) : 0; pairs <= best_labels) {
                            best = now;
                            best_labels = pairs;
                            w.roads_drawn[r].in_line = count;
                            return true;
                        }
                w.x = x_was;
                cs.resize(cs_was);
                on = on_was;
                road_at[r] = at_was;
                dropped = dropped_was;
                return false;
            };
            bool done = false;
            int tries = 0;
            for (std::size_t count = meets.size(); count >= 2 && !done; --count)
                for (std::size_t from = 0; from + count <= meets.size() && !done && tries < 12; ++from, tries += 2)
                    done = attempt(from, count, true) || attempt(from, count, false);
        }
    }

    // The signals abreast before a throat (a dispatcher among the testers, 2026-12-29, Немцово: «М1 поставь в один
    // ряд с М3, М5 и М7, входные Н и НД тоже»): each stood by its own line's things, М1 seven columns off the three
    // beside it on the ground. Group by group in one column, of the weakest kind, as the roads above: kept where
    // nothing else is dropped for it, the drawing has no more faults and, on a console, no more labels over one
    // another; else the most of them on rows next to one another that take it.
    if (w.abreast_rule) {
        const auto no_worse = [](const auto& a, const auto& b) {
            return std::get<0>(a) <= std::get<0>(b) && std::get<1>(a) <= std::get<1>(b) && std::get<2>(a) <= std::get<2>(b);
        };
        auto best = faults();
        std::size_t best_labels = w.label_pairs ? w.label_pairs(w) : 0;
        for (const auto& group : abreast_signals(w)) {
            const auto attempt = [&](const std::size_t from, const std::size_t count) {
                const auto x_was = w.x;
                const auto on_was = on;
                const std::size_t cs_was = cs.size(), dropped_was = dropped;
                for (std::size_t i = from + 1; i < from + count; ++i) {
                    add(group[i - 1], group[i], 0.0, 5, 0.25);
                    add(group[i], group[i - 1], 0.0, 5, 0.25);
                }
                solve();
                compact();
                if (dropped == dropped_was)
                    if (const auto now = faults(); no_worse(now, best))
                        if (const std::size_t pairs = w.label_pairs ? w.label_pairs(w) : 0; pairs <= best_labels) {
                            best = now;
                            best_labels = pairs;
                            return true;
                        }
                w.x = x_was;
                cs.resize(cs_was);
                on = on_was;
                dropped = dropped_was;
                return false;
            };
            bool done = false;
            int tries = 0;
            for (std::size_t count = group.size(); count >= 2 && !done; --count)
                for (std::size_t from = 0; from + count <= group.size() && !done && tries < 12; ++from, ++tries) done = attempt(from, count);
        }
    }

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
    for (std::uint32_t v = 0; v < N; ++v) lo = std::min(lo, w.x[v] - (w.nodes[v].stub < 0 ? past_the_cut(w, v) : 0.0));
    if (N == 0) lo = 0.0;
    for (auto& v : w.x) v -= lo;
    for (std::uint32_t v = 0; v < N; ++v) w.nodes[v].col = w.x[v];
    if (w.report) w.report->dropped_constraints = dropped;
}

} // namespace openrts::diagram::detail
