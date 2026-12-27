// The empty rows between near neighbours closed (builder_work.hpp,
// close_near_gaps; testers 2026-12-25 on Краснодар-1's right throat, 2 and 1
// two rows apart with no platform between: «зачем увеличил междупутье?»).
//
// After the rows and the platforms' gaps (rows.cpp). A line moves here by its
// pieces between switches (its body runs), so that it may step a row at a
// switch; the rows sought are the ones with the least of a sum, every term of
// it convex in the difference of two pieces' rows and in whole metre-rows:
//   - two near neighbours (2.5-8 m apart on the ground): the metres beside
//     each other times the empty rows between them;
//   - a platform's gap over what close_platform_gaps allows it: a gap only
//     found so may stay, none grows over it;
//   - any other neighbours: farther apart than they are now, by the metres
//     beside each other and how near they lie;
//   - a line stepping at a switch: step_cost a row.
// What is above what stays (as the rows found have it), so do a slip's rows,
// the lowest and the highest row. Such a sum has no local least but the least
// one, and it is reached a row at a time: each round the set of pieces whose
// move by one row, up or down, lowers it most, found as a least cut (Dinic);
// of equal ones the smallest. Whole numbers only: the same rows everywhere.

#include "builder_work.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <queue>
#include <tuple>
#include <unordered_map>

namespace openrts::diagram::detail {
namespace {

using Cost = long long;
constexpr Cost never = Cost{1} << 40;
// Metres: a line's stretch over both its neighbours, or under both, no shorter; a main track's.
constexpr double shortest_hump = 300.0, shortest_main_hump = 1000.0;
constexpr Cost most_cost = never << 8; // one arc's at most: over it all the same

constexpr double near_least = 2.5, near_side = 8.0; // metres across (spacing_gaps')

} // namespace

std::vector<NearRuns> near_runs(const Work& w) {
    constexpr double step = 10.0;
    struct Place {
        std::uint32_t run = 0;
        double x = 0.0, z = 0.0, tx = 0.0, tz = 0.0, s = 0.0, metres = 0.0;
    };
    std::vector<Place> places;
    constexpr double cell = 12.0;
    const auto cell_of = [](const double v) { return static_cast<long long>(std::floor(v / cell)); };
    const auto key = [](const long long i, const long long k) { return (i + (1LL << 30)) * (1LL << 31) + (k + (1LL << 30)); };
    std::unordered_map<long long, std::vector<std::uint32_t>> squares;
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto& E = w.edges[e];
        if (E.run == none || w.runs[E.run].unit < 0 || E.a == E.b || E.line.size() < 2) continue;
        double total = 0.0;
        for (std::size_t i = 1; i < E.line.size(); ++i) total += std::hypot(E.line[i][0] - E.line[i - 1][0], E.line[i][1] - E.line[i - 1][1]);
        if (total < 1e-6) continue;
        const double sa = w.nodes[E.a].s, sb = w.nodes[E.b].s;
        const double way = sb >= sa ? 1.0 : -1.0;
        const int samples = std::max(1, static_cast<int>(std::ceil(total / step)));
        std::size_t seg = 1;
        double at = 0.0;
        for (int k = 0; k < samples; ++k) {
            const double d = total * (k + 0.5) / samples;
            double len = std::hypot(E.line[seg][0] - E.line[seg - 1][0], E.line[seg][1] - E.line[seg - 1][1]);
            while (d > at + len && seg + 1 < E.line.size()) {
                at += len;
                ++seg;
                len = std::hypot(E.line[seg][0] - E.line[seg - 1][0], E.line[seg][1] - E.line[seg - 1][1]);
            }
            if (len < 1e-9) continue;
            const double f = (d - at) / len;
            Place p;
            p.run = E.run;
            p.tx = (E.line[seg][0] - E.line[seg - 1][0]) / len * way;
            p.tz = (E.line[seg][1] - E.line[seg - 1][1]) / len * way;
            p.x = E.line[seg - 1][0] + (E.line[seg][0] - E.line[seg - 1][0]) * f;
            p.z = E.line[seg - 1][1] + (E.line[seg][1] - E.line[seg - 1][1]) * f;
            p.s = sa + (sb - sa) * d / total;
            p.metres = total / samples;
            squares[key(cell_of(p.x), cell_of(p.z))].push_back(static_cast<std::uint32_t>(places.size()));
            places.push_back(p);
        }
    }
    std::map<std::pair<std::uint32_t, std::uint32_t>, NearRuns> found;
    std::map<std::uint32_t, std::pair<double, std::uint32_t>> beside; // by run: the nearest place along
    for (const auto& p : places) {
        beside.clear();
        const auto ci = cell_of(p.x), ck = cell_of(p.z);
        for (long long a = ci - 1; a <= ci + 1; ++a)
            for (long long b = ck - 1; b <= ck + 1; ++b) {
                const auto it = squares.find(key(a, b));
                if (it == squares.end()) continue;
                for (const auto q : it->second) {
                    const auto& Q = places[q];
                    if (Q.run == p.run || w.runs[Q.run].unit == w.runs[p.run].unit) continue;
                    const double dx = Q.x - p.x, dz = Q.z - p.z;
                    const double across = p.tx * dz - p.tz * dx, along = std::abs(dx * p.tx + dz * p.tz);
                    if (across < near_least || across > near_side || along > step / 2 + 0.6) continue; // each pair from its lower run
                    if (p.tx * Q.tx + p.tz * Q.tz < 0.94) continue;                                   // within 20° of its way
                    const auto [at, fresh] = beside.try_emplace(Q.run, along, q);
                    if (!fresh && along < at->second.first) at->second = {along, q};
                }
            }
        for (const auto& [run, at] : beside) {
            const auto& Q = places[at.second];
            auto [it, fresh] = found.try_emplace({p.run, run}, NearRuns{p.run, run, std::min(p.s, Q.s), std::max(p.s, Q.s), 0.0});
            it->second.s_lo = std::min({it->second.s_lo, p.s, Q.s});
            it->second.s_hi = std::max({it->second.s_hi, p.s, Q.s});
            it->second.metres += p.metres;
        }
    }
    std::vector<NearRuns> out;
    for (const auto& [pair, n] : found) out.push_back(n);
    return out;
}

namespace {

// A least cut (Dinic): node 0 the source's side's root, 1 the sink.
class Cut {
public:
    explicit Cut(const std::size_t nodes) : head_(nodes, -1), level_(nodes), next_(nodes) {}
    void edge(const int from, const int to, const Cost cap, const Cost back = 0) {
        arcs_.push_back({to, head_[static_cast<std::size_t>(from)], cap});
        head_[static_cast<std::size_t>(from)] = static_cast<int>(arcs_.size()) - 1;
        arcs_.push_back({from, head_[static_cast<std::size_t>(to)], back});
        head_[static_cast<std::size_t>(to)] = static_cast<int>(arcs_.size()) - 1;
    }
    Cost flow() {
        Cost sum = 0;
        while (levels()) {
            next_ = head_;
            while (const Cost f = push(0, most_cost)) sum += f;
        }
        return sum;
    }
    // After flow(): on the source's side (the smallest least cut).
    [[nodiscard]] bool source_side(const int v) const { return level_[static_cast<std::size_t>(v)] >= 0; }

private:
    struct Arc {
        int to, next;
        Cost cap;
    };
    std::vector<Arc> arcs_;
    std::vector<int> head_, level_, next_;
    bool levels() {
        std::fill(level_.begin(), level_.end(), -1);
        std::queue<int> q;
        q.push(0);
        level_[0] = 0;
        while (!q.empty()) {
            const int v = q.front();
            q.pop();
            for (int a = head_[static_cast<std::size_t>(v)]; a >= 0; a = arcs_[static_cast<std::size_t>(a)].next) {
                const auto& A = arcs_[static_cast<std::size_t>(a)];
                if (A.cap <= 0 || level_[static_cast<std::size_t>(A.to)] >= 0) continue;
                level_[static_cast<std::size_t>(A.to)] = level_[static_cast<std::size_t>(v)] + 1;
                q.push(A.to);
            }
        }
        return level_[1] >= 0;
    }
    Cost push(const int v, const Cost most) {
        if (v == 1) return most;
        for (int& a = next_[static_cast<std::size_t>(v)]; a >= 0; a = arcs_[static_cast<std::size_t>(a)].next) {
            const int to = arcs_[static_cast<std::size_t>(a)].to;
            if (arcs_[static_cast<std::size_t>(a)].cap <= 0 || level_[static_cast<std::size_t>(to)] != level_[static_cast<std::size_t>(v)] + 1) continue;
            const Cost f = push(to, std::min(most, arcs_[static_cast<std::size_t>(a)].cap));
            if (f > 0) {
                arcs_[static_cast<std::size_t>(a)].cap -= f;
                arcs_[static_cast<std::size_t>(a) ^ 1u].cap += f;
                return f;
            }
        }
        return 0;
    }
};

// The rows as a sum to make least (this file's head): the pieces, their pairs' terms.
struct Rows {
    struct Piece {
        int unit = 0;
        std::vector<std::uint32_t> runs;
        double s_lo = 0.0, s_hi = 0.0; // with the ways to the next pieces
        double own_lo = 0.0, own_hi = 0.0;
        int row = 0;
        double metres = 0.0;
        bool main = false; // a main track's
    };
    // A pair of pieces, `above` over `below`: at least `least` rows apart, at most `most`; over
    // the rows free of it each costs.
    struct Pair {
        int below = 0, above = 0;
        int least = 1, most = 1 << 20;
        std::vector<std::tuple<int, Cost>> over; // rows apart free of it, a row over them
        std::vector<std::tuple<int, Cost>> step; // |rows apart| free of it, a row over them (a line's own pieces)
        bool order = true;                       // `least` holds
        bool platform = false;                   // `most` a platform's, its gap among `over`
        bool held = false;                       // the rows apart kept: kept_apart
        int kept_apart = 0;
    };
    std::vector<Piece> pieces;
    std::vector<int> piece_of;               // by run
    std::vector<std::vector<int>> of_unit;   // the unit's, in order along the station
    std::vector<std::vector<char>> under;    // under[a][b]: a under b, the rows at least
    std::vector<int> platform_piece;         // by platform place
    std::vector<Pair> terms;
    int lowest = 1 << 30, highest = -(1 << 30);

    Rows(const Work& from, const std::vector<NearRuns>& near, const HeldFaults& held);
    [[nodiscard]] static Cost value(const Pair& p, int apart);
    // The set whose move by `dir` lowers the sum most, and by how much.
    [[nodiscard]] Cost best_move(const std::vector<int>& row, int dir, std::vector<char>& moved) const;
    // The least sum's rows from `row`; the moves of a row it took. A line's short stretch over
    // both its neighbours, or under both (a hump a throat long), goes with one of them, and the
    // rows are found again.
    std::size_t solve(std::vector<int>& row);
    std::size_t descend(std::vector<int>& row) const;
    bool tie_humps(const std::vector<int>& row);
};

double overlap(const double a0, const double a1, const double b0, const double b1) { return std::min(a1, b1) - std::max(a0, b0); }

Rows::Rows(const Work& from, const std::vector<NearRuns>& near, const HeldFaults& held) {
    // The pieces: the units' runs, each unit's in order along the station; a piece holds its row over
    // the short ways to the unit's next pieces too.
    piece_of.assign(from.runs.size(), -1);
    of_unit.resize(from.units.size());
    for (std::size_t u = 0; u < from.units.size(); ++u) {
        const auto& U = from.units[u];
        std::vector<std::uint32_t> runs = U.runs;
        std::sort(runs.begin(), runs.end(), [&](const auto a, const auto b) { return std::tie(from.runs[a].s_lo, a) < std::tie(from.runs[b].s_lo, b); });
        for (const auto r : runs) {
            const auto& R = from.runs[r];
            piece_of[r] = static_cast<int>(pieces.size());
            of_unit[u].push_back(piece_of[r]);
            pieces.push_back({static_cast<int>(u), {r}, R.s_lo, R.s_hi, R.s_lo, R.s_hi, U.row, R.length, U.main});
        }
        for (std::size_t k = 1; k < of_unit[u].size(); ++k) {
            auto& a = pieces[static_cast<std::size_t>(of_unit[u][k - 1])];
            auto& b = pieces[static_cast<std::size_t>(of_unit[u][k])];
            const double hi = a.own_hi, lo = b.own_lo;
            a.s_hi = std::max(a.s_hi, lo);
            b.s_lo = std::min(b.s_lo, hi);
        }
    }
    const std::size_t N = pieces.size();
    for (const auto& p : pieces) {
        lowest = std::min(lowest, p.row);
        highest = std::max(highest, p.row);
    }
    std::map<std::pair<int, int>, Pair> pairs;
    const auto pair_of = [&](const int below, const int above) -> Pair& {
        auto& p = pairs[{below, above}];
        p.below = below;
        p.above = above;
        return p;
    };
    // The order: pieces beside each other over 15 m (rows.cpp, the relations) keep who is above whom; two rows by a slip.
    under.assign(N, std::vector<char>(N, 0));
    for (std::size_t i = 0; i < N; ++i)
        for (std::size_t j = 0; j < N; ++j) {
            const auto &a = pieces[i], &b = pieces[j];
            if (a.unit == b.unit || a.row >= b.row || overlap(a.s_lo, a.s_hi, b.s_lo, b.s_hi) < 15.0) continue;
            int least = 1;
            for (const auto& sp : from.slips)
                if ((sp.unit == a.unit || sp.unit == b.unit) && b.row - a.row >= 2 && overlap(a.s_lo, a.s_hi, sp.s_lo, sp.s_hi) > -1.0 &&
                    overlap(b.s_lo, b.s_hi, sp.s_lo, sp.s_hi) > -1.0)
                    least = 2;
            under[i][j] = static_cast<char>(least);
        }
    // And the units ordered though nowhere beside each other (a switch's two branches, a line past a cut).
    for (const auto& r : from.relations) {
        const auto &A = from.units[static_cast<std::size_t>(r.below)], &B = from.units[static_cast<std::size_t>(r.above)];
        if (A.row == B.row || overlap(A.s_lo, A.s_hi, B.s_lo, B.s_hi) >= 15.0) continue;
        double best = -1e300;
        std::pair<int, int> nearest{-1, -1};
        for (const int i : of_unit[static_cast<std::size_t>(r.below)])
            for (const int j : of_unit[static_cast<std::size_t>(r.above)]) {
                const auto &a = pieces[static_cast<std::size_t>(i)], &b = pieces[static_cast<std::size_t>(j)];
                if (const double o = overlap(a.own_lo, a.own_hi, b.own_lo, b.own_hi); o > best) {
                    best = o;
                    nearest = {i, j};
                }
            }
        if (nearest.first < 0) continue;
        if (A.row > B.row) std::swap(nearest.first, nearest.second);
        auto& o = under[static_cast<std::size_t>(nearest.first)][static_cast<std::size_t>(nearest.second)];
        o = std::max<char>(o, 1);
    }
    std::map<std::pair<int, int>, double> across; // units: metres apart on the ground
    for (const auto& r : from.relations) across.try_emplace({std::min(r.below, r.above), std::max(r.below, r.above)}, r.distance);
    for (std::size_t i = 0; i < N; ++i)
        for (std::size_t j = 0; j < N; ++j) {
            if (!under[i][j]) continue;
            // Two rows apart by way of a piece between them already: that says it.
            bool known = false;
            for (std::size_t k = 0; k < N && !known; ++k) known = under[i][k] && under[k][j] && under[i][k] + under[k][j] >= under[i][j];
            if (known) continue;
            const auto &a = pieces[i], &b = pieces[j];
            auto& p = pair_of(static_cast<int>(i), static_cast<int>(j));
            p.least = under[i][j];
            // No farther apart than now, by the metres beside each other and how near they lie.
            const auto it = across.find({std::min(a.unit, b.unit), std::max(a.unit, b.unit)});
            const double d = it == across.end() ? 30.0 : it->second;
            const double metres = std::max(15.0, overlap(a.s_lo, a.s_hi, b.s_lo, b.s_hi));
            const double weight = (1.0 + 5.0 / 6.0) / (1.0 + std::max(5.0, d) / 6.0);
            p.over.emplace_back(b.row - a.row, static_cast<Cost>(std::llround(metres * weight * weight)));
        }
    // The platforms: no gap wider than it may be, or than it is; a wider one closing.
    const auto facing = platform_facing(from);
    platform_piece.assign(from.platform_places.size(), -1);
    for (std::size_t i = 0; i < facing.size(); ++i) {
        const auto& pp = from.platform_places[i];
        if (!facing[i].valid) continue;
        // The pieces its stretch lies on keep one row.
        int first = -1;
        double longest = -1e300;
        for (const int k : of_unit[static_cast<std::size_t>(pp.unit)]) {
            const auto& a = pieces[static_cast<std::size_t>(k)];
            const double o = overlap(a.s_lo, a.s_hi, pp.s_lo, pp.s_hi);
            if (o > longest) {
                longest = o;
                platform_piece[i] = k;
            }
            if (o <= 0.0) continue;
            if (first >= 0) {
                auto& p = pair_of(first, k);
                p.order = false;
                p.step.emplace_back(0, never);
            }
            first = k;
        }
        if (facing[i].rows <= 0) continue;
        const int cap = island_at(from, facing, i) ? 1 : 2;
        const double need = std::min(10.0, (pp.s_hi - pp.s_lo) / 3.0);
        for (const int u : facing[i].faces)
            for (const int k : of_unit[static_cast<std::size_t>(u)]) {
                const auto& b = pieces[static_cast<std::size_t>(k)];
                if (overlap(b.s_lo, b.s_hi, pp.s_lo, pp.s_hi) < need) continue;
                const int own = platform_piece[i];
                auto& p = facing[i].side > 0 ? pair_of(own, k) : pair_of(k, own);
                p.platform = true;
                p.most = std::min(p.most, std::max(cap, facing[i].rows));
                p.over.emplace_back(cap, static_cast<Cost>(std::llround(pp.s_hi - pp.s_lo)) + platform_cost);
            }
    }
    // The near neighbours: no empty row between them, but for a platform's.
    for (const auto& n : near) {
        const int a = piece_of[n.below], b = piece_of[n.above];
        if (a < 0 || b < 0 || a == b) continue;
        if (pieces[static_cast<std::size_t>(b)].row <= pieces[static_cast<std::size_t>(a)].row) continue; // drawn the other way
        double metres = n.metres;
        for (std::size_t i = 0; i < facing.size(); ++i) {
            const auto& pp = from.platform_places[i];
            if (!facing[i].valid || (facing[i].side > 0 ? pp.unit != pieces[static_cast<std::size_t>(a)].unit : pp.unit != pieces[static_cast<std::size_t>(b)].unit)) continue;
            metres = std::min(metres, n.metres - std::max(0.0, overlap(n.s_lo, n.s_hi, pp.s_lo, pp.s_hi)));
        }
        if (metres < 1.0) continue;
        auto& p = pairs[{a, b}];
        if (p.below == p.above) {
            p.below = a;
            p.above = b;
        }
        p.over.emplace_back(1, static_cast<Cost>(std::llround(metres)));
    }
    // A line's pieces in a row, but for a step at a switch; none at a slip.
    for (std::size_t u = 0; u < of_unit.size(); ++u)
        for (std::size_t k = 1; k < of_unit[u].size(); ++k) {
            const int i = of_unit[u][k - 1], j = of_unit[u][k];
            const auto &a = pieces[static_cast<std::size_t>(i)], &b = pieces[static_cast<std::size_t>(j)];
            Cost cost = from.units[u].main ? 2 * step_cost : step_cost;
            for (const auto& sp : from.slips)
                if (sp.unit == static_cast<int>(u) && sp.s_hi >= a.own_hi - 1.0 && sp.s_lo <= b.own_lo + 1.0) cost = never;
            auto& p = pair_of(i, j);
            p.order = false;
            p.step.emplace_back(0, cost);
        }
    // A tail or a curve not joined (soft_joins): no farther from its line's row than now without its cost.
    for (std::size_t k = 0; k < from.soft_link_runs.size(); ++k) {
        const int i = piece_of[from.soft_link_runs[k].first], j = piece_of[from.soft_link_runs[k].second];
        if (i < 0 || j < 0 || i == j) continue;
        const int was = std::abs(pieces[static_cast<std::size_t>(i)].row - pieces[static_cast<std::size_t>(j)].row);
        const bool order = pairs.contains({i, j}), other = pairs.contains({j, i});
        auto& p = other && !order ? pairs[{j, i}] : pair_of(i, j);
        if (!order && !other) p.order = false;
        p.step.emplace_back(was, step_cost);
        p.step.emplace_back(0, step_cost / 8);
        p.step.emplace_back(std::max(was, 6), never);
    }

    // The lines at a fault an earlier try drew keep the rows between them.
    {
        const auto keep = [&](const std::vector<int>& at) {
            for (std::size_t k = 1; k < at.size(); ++k) {
                const int i = at[k - 1], j = at[k];
                const bool turned = !pairs.contains({i, j}) && pairs.contains({j, i});
                const bool fresh = !turned && !pairs.contains({i, j});
                auto& p = turned ? pairs[{j, i}] : pair_of(i, j);
                if (fresh) p.order = false;
                p.held = true;
                p.kept_apart = pieces[static_cast<std::size_t>(p.above)].row - pieces[static_cast<std::size_t>(p.below)].row;
            }
        };
        const auto hold = [&](const std::vector<std::uint32_t>& runs) {
            std::vector<int> at;
            for (const auto r : runs) {
                if (piece_of[r] >= 0) {
                    at.push_back(piece_of[r]);
                    continue;
                }
                // A short way between switches: the lines at its ends.
                for (const auto v : {from.runs[r].first, from.runs[r].last})
                    for (const auto e : from.adjacent[v])
                        if (const auto o = from.edges[e].run; o != none && piece_of[o] >= 0) at.push_back(piece_of[o]);
            }
            std::sort(at.begin(), at.end());
            at.erase(std::unique(at.begin(), at.end()), at.end());
            keep(at);
        };
        // Every line past the place: the ones from `s_lo` to `s_hi`, from the lowest row.
        const auto hold_all = [&](const double s_lo, const double s_hi) {
            std::vector<int> at;
            for (std::size_t i = 0; i < N; ++i)
                if (overlap(pieces[i].s_lo, pieces[i].s_hi, s_lo, s_hi) > 0.0) at.push_back(static_cast<int>(i));
            std::sort(at.begin(), at.end(), [&](const int a, const int b) { return std::tie(pieces[static_cast<std::size_t>(a)].row, a) < std::tie(pieces[static_cast<std::size_t>(b)].row, b); });
            keep(at);
        };
        constexpr double around = 30.0; // metres along the station either way
        for (const auto& [runs, times] : held.lines) {
            const auto &A = from.runs[runs.first], &B = from.runs[runs.second];
            hold({runs.first, runs.second});
            // Where they meet: beside each other, or between the one's end and the other's.
            const double lo = std::max(A.s_lo, B.s_lo), hi = std::min(A.s_hi, B.s_hi);
            const double mid = (lo + hi) / 2.0;
            if (times >= 2) hold_all(mid - around, mid + around);
        }
        for (const auto& [v, times] : held.switches) {
            if (times >= 2) hold_all(from.nodes[v].s - around, from.nodes[v].s + around);
            std::vector<std::uint32_t> runs;
            for (const auto e : from.adjacent[v])
                if (from.edges[e].run != none) runs.push_back(from.edges[e].run);
            hold(runs);
        }
    }

    for (auto& [key, p] : pairs) terms.push_back(std::move(p));
}

Cost Rows::value(const Pair& p, const int d) {
    Cost c = 0;
    if (p.order && d < p.least) c += never * (p.least - d);
    if (d > p.most) c += never * (d - p.most);
    if (p.held) c += never * std::abs(d - p.kept_apart);
    for (const auto& [free, cost] : p.over) c += cost * std::max(0, d - free);
    for (const auto& [free, cost] : p.step) c += cost * std::max(0, std::abs(d) - free);
    return c;
}

Cost Rows::best_move(const std::vector<int>& row, const int dir, std::vector<char>& moved) const {
    const std::size_t N = pieces.size();
    Cut cut(N + 2);
    std::vector<Cost> alone(N, 0); // the cost of piece i moving
    for (const auto& p : terms) {
        const int d = row[static_cast<std::size_t>(p.above)] - row[static_cast<std::size_t>(p.below)];
        const Cost now = value(p, d);
        Cost up = value(p, d + dir) - now;   // `above` moves alone
        Cost down = value(p, d - dir) - now; // `below` moves alone
        const auto ab = static_cast<std::size_t>(p.above), be = static_cast<std::size_t>(p.below);
        if (up < 0) {
            alone[ab] += up;
            alone[be] -= up;
            down += up;
            up = 0;
        } else if (down < 0) {
            alone[be] += down;
            alone[ab] -= down;
            up += down;
            down = 0;
        }
        if (up > 0 || down > 0) cut.edge(p.above + 2, p.below + 2, std::min(up, most_cost), std::min(down, most_cost));
    }
    Cost gain = 0;
    for (std::size_t i = 0; i < N; ++i) {
        const int r = row[i] + dir;
        if (r < lowest || r > highest) alone[i] += never;
        if (alone[i] < 0) {
            gain -= alone[i];
            cut.edge(0, static_cast<int>(i) + 2, -alone[i]);
        } else if (alone[i] > 0) {
            cut.edge(static_cast<int>(i) + 2, 1, std::min(alone[i], most_cost));
        }
    }
    if (gain == 0) return 0;
    gain -= cut.flow();
    moved.assign(N, 0);
    for (std::size_t i = 0; i < N; ++i) moved[i] = cut.source_side(static_cast<int>(i) + 2);
    return gain;
}

std::size_t Rows::solve(std::vector<int>& row) {
    const std::vector<int> start = row;
    for (;;) {
        row = start;
        const std::size_t moves = descend(row);
        if (!tie_humps(row)) return moves;
    }
}

bool Rows::tie_humps(const std::vector<int>& row) {
    const auto at = [&](const int k) { return row[static_cast<std::size_t>(k)]; };
    bool tied = false;
    for (const auto& line : of_unit) {
        // The line's stretches on one row: the first and the last of its pieces, the metres.
        struct Stretch {
            std::size_t first = 0, last = 0;
            double metres = 0.0;
        };
        std::vector<Stretch> parts;
        for (std::size_t k = 0; k < line.size(); ++k) {
            if (k == 0 || at(line[k]) != at(line[k - 1])) parts.push_back({k, k, 0.0});
            parts.back().last = k;
            parts.back().metres += pieces[static_cast<std::size_t>(line[k])].metres;
        }
        for (std::size_t g = 1; g + 1 < parts.size(); ++g) {
            const int here = at(line[parts[g].first]);
            const int before = here - at(line[parts[g - 1].last]), after = here - at(line[parts[g + 1].first]);
            const bool main = pieces[static_cast<std::size_t>(line[parts[g].first])].main;
            if (before * after < 0 || parts[g].metres >= (main ? shortest_main_hump : shortest_hump)) continue;
            // With the nearer of the two; of equal ones the one before it.
            const std::size_t k = std::abs(before) <= std::abs(after) ? parts[g].first : parts[g + 1].first;
            Pair p;
            p.below = line[k - 1];
            p.above = line[k];
            p.order = false;
            p.step.emplace_back(0, never);
            terms.push_back(std::move(p));
            tied = true;
        }
    }
    return tied;
}

std::size_t Rows::descend(std::vector<int>& row) const {
    std::size_t moves = 0;
    std::vector<char> up, down;
    for (int round = 0; round < 200; ++round) {
        const Cost gain_up = best_move(row, +1, up), gain_down = best_move(row, -1, down);
        if (gain_up <= 0 && gain_down <= 0) break;
        bool take_up = gain_up > gain_down;
        if (gain_up == gain_down) take_up = std::count(up.begin(), up.end(), 1) <= std::count(down.begin(), down.end(), 1);
        const auto& set = take_up ? up : down;
        for (std::size_t i = 0; i < row.size(); ++i)
            if (set[i]) row[i] += take_up ? 1 : -1;
        ++moves;
    }
    return moves;
}

} // namespace

std::optional<Work> close_near_gaps(const Work& from, const std::vector<NearRuns>& near, NearGapMoves& moves, const HeldFaults& held) {
    moves = {};
    const auto row_of = [&](const std::uint32_t r) { return from.units[static_cast<std::size_t>(from.runs[r].unit)].row; };
    // Only where near neighbours have a row to spare between them.
    {
        std::map<std::pair<int, int>, double> metres; // by units
        for (const auto& n : near)
            if (row_of(n.above) - row_of(n.below) >= 2) metres[{from.runs[n.below].unit, from.runs[n.above].unit}] += n.metres;
        if (std::none_of(metres.begin(), metres.end(), [](const auto& m) { return m.second >= shortest_gap; })) return std::nullopt;
    }
    Rows rows(from, near, held);
    const auto& [pieces, piece_of, of_unit, under, platform_piece, terms, lowest, highest] = rows;
    const std::size_t N = pieces.size();
    std::vector<int> row(N);
    for (std::size_t i = 0; i < N; ++i) row[i] = pieces[i].row;
    moves.moves = rows.solve(row);
    if (moves.moves == 0) return std::nullopt;
    // Not where the near neighbours stand no closer for it: no drawing of it.
    double before = 0.0, after = 0.0; // their metres by the empty rows between them
    for (const auto& n : near) {
        const auto a = static_cast<std::size_t>(piece_of[n.below]), b = static_cast<std::size_t>(piece_of[n.above]);
        before += n.metres * std::max(0, pieces[b].row - pieces[a].row - 1);
        after += n.metres * std::max(0, row[b] - row[a] - 1);
    }
    if (after >= before) return std::nullopt;

    // The rows on the units: a line that steps is a unit for each stretch of pieces on one row (the
    // longest keeps the unit's number), the new ones' relations as the pieces' above.
    Work w = from;
    std::vector<int> unit_of(N, -1);
    for (std::size_t u = 0; u < of_unit.size(); ++u) {
        std::vector<std::vector<int>> groups;
        for (const int k : of_unit[u]) {
            if (groups.empty() || row[static_cast<std::size_t>(groups.back().back())] != row[static_cast<std::size_t>(k)]) groups.emplace_back();
            groups.back().push_back(k);
        }
        if (groups.empty()) continue;
        std::size_t longest = 0;
        double most = -1.0;
        for (std::size_t g = 0; g < groups.size(); ++g) {
            double metres = 0.0;
            for (const int k : groups[g])
                for (const auto r : pieces[static_cast<std::size_t>(k)].runs) metres += w.runs[r].length;
            if (metres > most) {
                most = metres;
                longest = g;
            }
        }
        moves.steps += groups.size() - 1;
        for (std::size_t g = 0; g < groups.size(); ++g) {
            const std::size_t at = g == longest ? u : w.units.size();
            if (g != longest) w.units.emplace_back();
            Unit unit;
            unit.s_lo = 1e300;
            unit.s_hi = -1e300;
            unit.row = row[static_cast<std::size_t>(groups[g].front())];
            for (const int k : groups[g]) {
                unit_of[static_cast<std::size_t>(k)] = static_cast<int>(at);
                for (const auto r : pieces[static_cast<std::size_t>(k)].runs) {
                    auto& R = w.runs[r];
                    unit.runs.push_back(r);
                    unit.s_lo = std::min(unit.s_lo, R.s_lo);
                    unit.s_hi = std::max(unit.s_hi, R.s_hi);
                    unit.length += R.length;
                    R.unit = static_cast<int>(at);
                }
            }
            std::sort(unit.runs.begin(), unit.runs.end());
            name_unit(w, unit);
            w.units[at] = std::move(unit);
        }
    }
    if (moves.steps > 0) {
        std::vector<int> old_of; // a new unit's old one
        for (std::size_t u = 0; u < w.units.size(); ++u) old_of.push_back(static_cast<int>(u));
        for (std::size_t k = 0; k < N; ++k) old_of[static_cast<std::size_t>(unit_of[k])] = pieces[k].unit;
        w.dag.clear();
        std::map<std::pair<int, int>, int> links;
        for (std::size_t i = 0; i < N; ++i)
            for (std::size_t j = 0; j < N; ++j)
                if (under[i][j]) {
                    auto& gap = links[{unit_of[i], unit_of[j]}];
                    gap = std::max(gap, static_cast<int>(under[i][j]));
                }
        for (const auto& [pair, gap] : links) w.dag.push_back({pair.first, pair.second, gap});
        std::vector<std::vector<int>> now(from.units.size()); // an old unit's
        for (std::size_t u = 0; u < w.units.size(); ++u) now[static_cast<std::size_t>(old_of[u])].push_back(static_cast<int>(u));
        const auto old_relations = std::move(w.relations);
        w.relations.clear();
        for (const auto& r : old_relations) {
            bool any = false;
            for (const int a : now[static_cast<std::size_t>(r.below)])
                for (const int b : now[static_cast<std::size_t>(r.above)]) {
                    const auto &A = w.units[static_cast<std::size_t>(a)], &B = w.units[static_cast<std::size_t>(b)];
                    if (overlap(A.s_lo, A.s_hi, B.s_lo, B.s_hi) < 15.0) continue;
                    w.relations.push_back({a, b, r.distance, r.strength});
                    any = true;
                }
            if (!any) w.relations.push_back(r);
        }
        w.soft_links.clear();
        for (const auto& [f, l] : w.soft_link_runs) w.soft_links.emplace_back(w.runs[f].unit, w.runs[l].unit);
        for (std::size_t i = 0; i < w.platform_places.size(); ++i)
            if (platform_piece[i] >= 0) w.platform_places[i].unit = unit_of[static_cast<std::size_t>(platform_piece[i])];
        for (auto& sp : w.slips) {
            // Its pieces on both sides keep one row: the unit of the one that holds it.
            for (const int k : of_unit[static_cast<std::size_t>(sp.unit)]) {
                const auto& p = pieces[static_cast<std::size_t>(k)];
                if (overlap(p.s_lo, p.s_hi, sp.s_lo, sp.s_hi) > -1.0) {
                    sp.unit = unit_of[static_cast<std::size_t>(k)];
                    break;
                }
            }
        }
        for (auto& [cut, unit] : w.past_cut) {
            // Past the cut: the part nearest it.
            double nearest = 1e300;
            int best = unit;
            for (const int u : now[static_cast<std::size_t>(unit)]) {
                const auto& U = w.units[static_cast<std::size_t>(u)];
                const double d = std::max({0.0, U.s_lo - w.nodes[cut].s, w.nodes[cut].s - U.s_hi});
                if (d < nearest) {
                    nearest = d;
                    best = u;
                }
            }
            unit = best;
        }
    }
    return w;
}

void near_gap_reasons(const Work& from, const std::vector<NearRuns>& near, const HeldFaults& held, const bool kept, std::vector<SpacingGap>& gaps) {
    if (gaps.empty()) return;
    using Why = SpacingGap::Why;
    Rows rows(from, near, held);
    const auto apart = [](const std::vector<int>& row, const Rows::Pair& p) { return row[static_cast<std::size_t>(p.above)] - row[static_cast<std::size_t>(p.below)]; };
    std::vector<int> now, least;
    for (const auto& p : rows.pieces) now.push_back(p.row);
    least = now;
    rows.solve(least);
    const auto& drawn = kept ? least : now;
    // The piece an edge of the slice lies on: the longest of its parts'.
    const auto piece_at = [&](const std::uint32_t slice_edge) {
        int best = -1;
        double metres = 0.0;
        for (const auto& e : from.edges)
            if (e.slice_edge == slice_edge && e.run != none && rows.piece_of[e.run] >= 0 && e.length > metres) {
                metres = e.length;
                best = rows.piece_of[e.run];
            }
        return best;
    };
    const auto name = [&](const int piece) {
        const auto& R = from.runs[rows.pieces[static_cast<std::size_t>(piece)].runs.front()];
        if (R.track >= 0 && from.slice && static_cast<std::size_t>(R.track) < from.slice->tracks.size()) return from.slice->tracks[static_cast<std::size_t>(R.track)].number;
        const auto end = [&](const std::uint32_t v) {
            const auto& n = from.nodes[v];
            return n.kind == Node::Kind::switch_ && !n.number.empty() ? n.number : std::string("end");
        };
        return end(R.first) + "-" + end(R.last);
    };
    for (auto& g : gaps) {
        const int a = piece_at(g.lower_edge), b = piece_at(g.upper_edge);
        if (a < 0 || b < 0 || a == b) continue;
        Rows::Pair closed;
        closed.below = a;
        closed.above = b;
        closed.order = false;
        closed.over.emplace_back(1, never << 4);
        if (apart(drawn, closed) < 2) {
            g.why = Why::apart;
            continue;
        }
        if (!kept && apart(least, closed) < 2) {
            g.why = Why::worse;
            continue;
        }
        Rows forced = rows;
        forced.terms.push_back(closed);
        auto row = least;
        forced.solve(row);
        // The term that rises most; of the ones that may not, the first.
        Cost most = 0;
        const Rows::Pair* paid = nullptr;
        for (const auto& p : rows.terms)
            if (const Cost c = Rows::value(p, apart(row, p)) - Rows::value(p, apart(least, p)); std::min(c, never) > most) {
                most = std::min(c, never);
                paid = &p;
            }
        if (apart(row, closed) >= 2 || !paid) {
            g.why = Why::height;
            continue;
        }
        const int d = apart(row, *paid);
        const auto other = [&] { return name(paid->below != a && paid->below != b ? paid->below : paid->above); };
        if (paid->held && d != paid->kept_apart) g.why = Why::fault;
        else if (paid->order && d < paid->least) {
            g.why = paid->least >= 2 ? Why::slip : Why::between;
            g.by = other();
        } else if (d > paid->most || (paid->platform && d > apart(least, *paid))) g.why = Why::platform;
        else if (!paid->step.empty() && std::abs(d) > std::abs(apart(least, *paid))) {
            g.why = most >= never ? Why::slip : Why::step;
            g.by = name(paid->below);
        } else {
            g.why = Why::farther;
            g.by = other();
        }
    }
}

} // namespace openrts::diagram::detail
