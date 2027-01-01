// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The interlocking's infrastructure of a real route (include/openrts/signalling/route_infrastructure.hpp).

#include <openrts/signalling/route_infrastructure.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <deque>
#include <numeric>
#include <optional>
#include <queue>
#include <set>
#include <tuple>

namespace openrts::signalling {

namespace {

using ui::trf;

constexpr std::uint32_t none32 = 0xFFFFFFFFu;

std::int64_t milli(double metres) {
    return std::llround(metres * 1000.0);
}

// Union-find with parity: way[e] = parity * way[root].
struct ParityUnion {
    std::vector<std::uint32_t> parent;
    std::vector<int> parity;
    explicit ParityUnion(const std::size_t n) : parent(n), parity(n, 1) { std::iota(parent.begin(), parent.end(), 0u); }
    std::pair<std::uint32_t, int> find(std::uint32_t e) {
        int p = 1;
        std::uint32_t r = e;
        while (parent[r] != r) {
            p *= parity[r];
            r = parent[r];
        }
        std::uint32_t c = e;
        int pc = p;
        while (parent[c] != c) {
            const auto next = parent[c];
            const int pn = pc * parity[c];
            parent[c] = r;
            parity[c] = pc;
            c = next;
            pc = pn;
        }
        return {r, p};
    }
    // way[a] = k * way[b]; false: it contradicts what is known.
    bool unite(const std::uint32_t a, const std::uint32_t b, const int k) {
        const auto [ra, pa] = find(a);
        const auto [rb, pb] = find(b);
        if (ra == rb) return pa * pb == k;
        parent[ra] = rb;
        parity[ra] = pa * k * pb;
        return true;
    }
};

// A tie between two pieces at a junction (Builder::orient): way[a] = k * way[b].
struct Tie {
    std::uint32_t a = 0, b = 0;
    int k = 1;
};

// The ties the union kept make a forest, a tree for each class of pieces. A walk over one tree from a
// piece gives each piece of it its way against the start's and the tie it was reached by.
struct TreeWalk {
    const std::vector<Tie>& ties;
    const std::vector<std::vector<std::uint32_t>>& forest; // by piece: its kept ties
    std::vector<std::uint32_t> order;                        // the pieces as reached, the start first
    std::vector<std::uint32_t> mark;                         // by piece: the walk that reached it
    std::vector<std::uint32_t> up;                           // by piece: its tie toward the start
    std::vector<int> rel;                                    // by piece: +1 its way the start's, -1 against
    std::uint32_t walks = 0;

    TreeWalk(const std::vector<Tie>& t, const std::vector<std::vector<std::uint32_t>>& f)
        : ties(t), forest(f), mark(f.size(), 0), up(f.size(), none32), rel(f.size(), 0) {}
    [[nodiscard]] std::uint32_t across(const std::uint32_t tie, const std::uint32_t p) const { return ties[tie].a == p ? ties[tie].b : ties[tie].a; }
    [[nodiscard]] bool reached(const std::uint32_t p) const { return mark[p] == walks; }
    void run(const std::uint32_t start) {
        ++walks;
        order.assign(1, start);
        mark[start] = walks;
        up[start] = none32;
        rel[start] = 1;
        for (std::size_t i = 0; i < order.size(); ++i) {
            const auto u = order[i];
            for (const auto tie : forest[u]) {
                const auto v = across(tie, u);
                if (mark[v] == walks) continue;
                mark[v] = walks;
                up[v] = tie;
                rel[v] = ties[tie].k * rel[u];
                order.push_back(v);
            }
        }
    }
};

// The letter a signal's name starts with, past a track's Roman numeral («IН», «IIЧ»): +1 odd, -1 even.
int odd_even(const std::string_view name) {
    std::size_t i = 0;
    while (i < name.size() && (name[i] == 'I' || name[i] == 'V' || name[i] == 'X')) ++i;
    const auto rest = name.substr(i);
    if (rest.starts_with("Н") || rest.starts_with("H")) return +1;
    if (rest.starts_with("Ч")) return -1;
    return 0;
}

std::optional<SignalKind> kind_of(const SignalFunction f) {
    switch (f) {
    case SignalFunction::entry: return SignalKind::entry;
    case SignalFunction::exit: return SignalKind::exit;
    case SignalFunction::route: return SignalKind::route;
    case SignalFunction::shunt: return SignalKind::shunt;
    case SignalFunction::block: return SignalKind::block;
    case SignalFunction::other: break;
    }
    return std::nullopt;
}

// Which of two signals the same way at one joint stays.
int rank(const SignalKind kind) {
    switch (kind) {
    case SignalKind::entry: return 5;
    case SignalKind::route: return 4;
    case SignalKind::exit: return 3;
    case SignalKind::block: return 2;
    case SignalKind::shunt: return 1;
    }
    return 0;
}

struct Builder {
    const RouteTrack& t;
    const RouteStations& rs;
    const RouteNames& names;
    const RouteBuildOptions& opt;
    Infrastructure& in;
    RouteBinding& binding;
    RouteReport& report;

    // A piece's end at a node.
    struct Leg {
        std::uint32_t piece = no_piece;
        int end = 0; // 0: its a
        [[nodiscard]] bool ok() const { return piece != no_piece; }
    };
    std::vector<std::array<Leg, 3>> legs; // by track node: stem, plus, minus (an end: [0])
    std::vector<bool> is_switch;          // by track node: a junction with its three ways
    std::vector<int> way;                 // by piece: +1 the odd direction runs a → b
    std::vector<std::array<bool, 2>> twist; // by piece and end: its way is against its node's
    std::vector<double> potential;        // by track node: metres along the line
    std::vector<StationId> station_id;    // by the derivation's station
    std::vector<std::uint32_t> derived;   // by StationId: the derivation's station
    // By piece: the stations' areas on it, merged.
    struct Claim {
        StationId station;
        double lo, hi;
    };
    std::vector<std::vector<Claim>> claims;
    // By piece: the tracks' labels on it.
    struct Label {
        StationId station;
        std::uint32_t track; // of the derivation's station
        double lo, hi;
    };
    std::vector<std::vector<Label>> labels;

    // A section in the making.
    struct Proto {
        StationId station = StationId::none;
        std::string name;
        SectionKind kind = SectionKind::track;
        std::string track; // a station track's number
        bool plain = false; // a throat's part with no switch (Section::plain)
        std::string access; // Section::access
        std::uint32_t tdb = 0;
        double at = 0.0;
        double length = 0.0;
        std::vector<std::uint32_t> edges;
        std::uint32_t merged_into = none32;
    };
    std::vector<Proto> protos;
    std::vector<std::uint32_t> proto_of_switch; // by track node: its switch's section
    std::vector<std::uint32_t> edge_proto;      // by edge
    std::vector<std::uint32_t> node_of;         // by track node: its node, none32 not made
    std::set<std::uint32_t> stray_switches;     // nodes of the switches outside every area (named by the nearest station)
    std::vector<std::uint32_t> edge_piece;      // by edge: the track's piece
    std::vector<std::uint32_t> node_track;      // by node: its track node, none32 a joint

    // A joint on a piece: the signals standing there, a station's border or not.
    struct Joint {
        double at = 0.0;
        std::uint32_t node = none32;
        std::vector<std::uint32_t> signals; // the track's
        bool border = false;
    };
    struct WorksPart {
        double lo, hi;
        std::string title;
    };
    std::vector<std::vector<WorksPart>> works_on; // by piece: the works' tracks (RouteStations::works) on it
    std::vector<std::string> works_switch;        // by track node: whose switch it is, thrown on foot alone; empty: no works'
    std::vector<std::vector<Joint>> joints; // by piece: the joints inside it, along it
    std::vector<std::array<std::vector<std::uint32_t>, 2>> end_signals; // by piece and end: signals within a metre of it
    std::vector<std::array<std::uint32_t, 2>> first_last; // by piece: its first and last edge

    void note(std::string text) {
        if (report.notes.size() < 200) report.notes.push_back(std::move(text));
    }

    // ---------------------------------------------------------------- the track's ways

    void find_legs() {
        legs.assign(t.nodes.size(), {});
        is_switch.assign(t.nodes.size(), false);
        for (std::uint32_t v = 0; v < t.nodes.size(); ++v) {
            const auto& n = t.nodes[v];
            for (std::uint8_t k = 0; k < n.count && k < 3; ++k) {
                const auto p = n.pieces[k];
                if (p == no_piece || p >= t.pieces.size()) continue;
                const auto& piece = t.pieces[p];
                int end = piece.a == v ? 0 : 1;
                if (piece.a == v && piece.b == v) {
                    // Joined at both its ends here: its a the first time, its b the second.
                    bool before = false;
                    for (std::uint8_t j = 0; j < k; ++j) before = before || n.pieces[j] == p;
                    end = before ? 1 : 0;
                } else if (piece.a != v && piece.b != v) {
                    continue;
                }
                legs[v][k] = {p, end};
            }
            if (n.junction) {
                is_switch[v] = legs[v][0].ok() && legs[v][1].ok() && legs[v][2].ok();
                if (!is_switch[v]) ++report.bad_junctions;
                // A trap switch stands normally into its dead end: that way is its plus, whatever the track's shape says.
                if (n.trap == 2) std::swap(legs[v][1], legs[v][2]);
            }
        }
        works_on.assign(t.pieces.size(), {});
        works_switch.assign(t.nodes.size(), {});
        for (const auto& w : rs.works) {
            const auto title = works_title(w.name, w.station);
            for (const auto& sp : w.area)
                if (sp.piece < works_on.size()) works_on[sp.piece].push_back({std::min(sp.from, sp.to), std::max(sp.from, sp.to), title});
            for (const auto v : w.switches)
                if (v < works_switch.size()) works_switch[v] = title;
        }
    }

    std::string works_at(const std::uint32_t piece, const double at) const {
        for (const auto& w : works_on[piece])
            if (at >= w.lo && at <= w.hi) return w.title;
        return {};
    }

    // +1: leaving the node by this leg is the odd direction.
    int out_sign(const Leg& leg) const { return (leg.end == 0 ? +1 : -1) * way[leg.piece]; }

    // Where a wye or a loop turns the direction, the union leaves against the rest the tie it tried
    // last round the loop: a diverging way, by the order alone. The «Н» and «Ч» signals may say the
    // direction turns elsewhere round it (dispatchers 2026-12-24: Павловск's Ильичёвск-I, a
    // triangle of the station's two throats and a park beyond, its long track 1Б back to the far
    // throat; the cut fell on the way from 1Б to that throat, Ч1Б took the odd way and had no
    // departure, the park and the lines beyond it every signal against its name). Of the ties round
    // the same loop, the one whose cutting leaves the most of them agreeing is cut instead, where
    // - it cuts no more ties than the first one did;
    // - it puts right at least an entry or exit signal's worth (a gain of 6: weight 3 from against to with);
    // - no station's signals come out less agreeing;
    // - it leaves no entry signal without a way onto a station's track and no exit signal without a
    //   way out of the stations that had one: a line is not cut off from its station.
    // How many it moved.
    std::size_t turn_by_names(const std::vector<Tie>& ties, std::vector<char>& kept, const std::vector<std::uint32_t>& against,
                              const std::vector<double>& named, std::vector<std::vector<std::uint32_t>>& forest) {
        if (against.empty()) return 0;
        constexpr double min_gain = 6.0;
        constexpr double off_area_m = 50.0;   // a piece with more of it outside every area: a stretch's track
        constexpr std::size_t tries = 8;       // the best ties of a loop tried against the last rule
        constexpr std::size_t walk_limit = 300; // a signal's walk: the places it reaches at most
        const auto n = t.pieces.size();
        const auto no_station = static_cast<std::uint32_t>(rs.stations.size());
        // The derivation's station each «Н» or «Ч» signal stands in; the pieces with a station's
        // track; the pieces with a stretch's track.
        struct Area {
            double lo, hi;
            std::uint32_t station;
        };
        std::vector<std::vector<Area>> areas(n); // by piece, the stations' areas on it
        std::vector<char> track_piece(n, 0), line_piece(n, 0);
        for (std::uint32_t i = 0; i < rs.stations.size(); ++i) {
            for (const auto& sp : rs.stations[i].area)
                if (sp.piece < n) areas[sp.piece].push_back({std::min(sp.from, sp.to), std::max(sp.from, sp.to), i});
            for (const auto& tr : rs.stations[i].tracks)
                for (const auto& sp : tr.spans)
                    if (sp.piece < n) track_piece[sp.piece] = 1;
        }
        for (std::uint32_t p = 0; p < n; ++p) {
            auto list = areas[p];
            std::sort(list.begin(), list.end(), [](const Area& x, const Area& y) { return x.lo < y.lo; });
            double sum = 0.0, reach = 0.0;
            for (const auto& a : list) {
                if (a.hi <= reach) continue;
                sum += a.hi - std::max(a.lo, reach);
                reach = a.hi;
            }
            line_piece[p] = t.pieces[p].length - sum > off_area_m ? 1 : 0;
        }
        std::vector<std::vector<std::uint32_t>> named_at(n);
        std::vector<std::uint32_t> station_of(t.signals.size(), no_station);
        std::vector<std::uint32_t> train_signals; // the named entry and exit signals
        for (std::uint32_t si = 0; si < t.signals.size(); ++si) {
            const auto& s = t.signals[si];
            if (s.piece >= n) continue;
            if (!s.name.empty() && (s.function == SignalFunction::entry || s.function == SignalFunction::exit)) train_signals.push_back(si);
            if (odd_even(s.name) == 0) continue;
            named_at[s.piece].push_back(si);
            for (const auto& a : areas[s.piece])
                if (s.offset >= a.lo - 0.5 && s.offset <= a.hi + 0.5 && a.station < station_of[si]) station_of[si] = a.station;
        }
        const auto agreement = [&](const std::uint32_t si) {
            const auto& s = t.signals[si];
            const double weight = s.function == SignalFunction::entry || s.function == SignalFunction::exit ? 3.0 : 1.0;
            return weight * odd_even(s.name) * s.dir;
        };

        TreeWalk walk(ties, forest);
        std::vector<std::uint32_t> depth(n, 0), on_loop(n, none32);
        std::vector<double> below(n, 0.0);
        std::vector<std::array<char, 2>> turned(n, {0, 0});
        std::vector<std::uint32_t> seen(2 * n, 0);
        std::uint32_t stamp = 0;
        // The entry and exit signals of the walked tree left with no way on, its pieces' ways `rel`
        // (the start's +1), those as deep as `flip` on the loop and deeper turned (0: none).
        const auto stranded = [&](const std::uint32_t flip) {
            const auto rel = [&](const std::uint32_t p) { return flip > 0 && depth[p] >= flip ? -walk.rel[p] : walk.rel[p]; };
            std::fill(turned.begin(), turned.end(), std::array<char, 2>{0, 0});
            for (std::uint32_t v = 0; v < t.nodes.size(); ++v) {
                if (!t.nodes[v].junction) continue;
                const auto& l = legs[v];
                const Leg& any = l[0].ok() ? l[0] : l[1];
                if (!any.ok() || !walk.reached(any.piece)) continue;
                const auto out = [&](const Leg& g) { return (g.end == 0 ? +1 : -1) * rel(g.piece); };
                const int stem_side = l[0].ok() ? out(l[0]) : -out(l[1]);
                for (const int k : {1, 2})
                    if (l[k].ok() && out(l[k]) != -stem_side) turned[l[k].piece][l[k].end] = 1;
            }
            std::vector<char> lost(train_signals.size(), 0);
            for (std::size_t i = 0; i < train_signals.size(); ++i) {
                const auto& s = t.signals[train_signals[i]];
                if (!walk.reached(s.piece)) continue;
                const bool entry = s.function == SignalFunction::entry;
                const auto good = [&](const std::uint32_t p) { return entry ? track_piece[p] != 0 : line_piece[p] != 0; };
                if (good(s.piece)) continue;
                ++stamp;
                std::deque<std::pair<std::uint32_t, int>> queue; // a piece and the end it runs to
                queue.emplace_back(s.piece, s.dir > 0 ? 1 : 0);
                seen[2 * s.piece + (s.dir > 0 ? 1 : 0)] = stamp;
                bool found = false;
                std::size_t states = 1;
                while (!queue.empty() && !found && states < walk_limit) {
                    const auto [p, h] = queue.front();
                    queue.pop_front();
                    if (turned[p][h]) continue; // the turned part by its junction: no way on
                    const auto v = h == 1 ? t.pieces[p].b : t.pieces[p].a;
                    const auto& l = legs[v];
                    std::array<Leg, 3> next{};
                    if (is_switch[v]) {
                        if (l[0].piece == p && l[0].end == h) next = {l[1], l[2], Leg{}};
                        else if ((l[1].piece == p && l[1].end == h) || (l[2].piece == p && l[2].end == h)) next = {l[0], Leg{}, Leg{}};
                    } else {
                        for (int k = 0, m = 0; k < 3; ++k)
                            if (l[k].ok() && !(l[k].piece == p && l[k].end == h)) next[m++] = l[k];
                    }
                    for (const auto& g : next) {
                        if (!g.ok() || turned[g.piece][g.end]) continue;
                        const int head = g.end == 0 ? 1 : 0;
                        if (seen[2 * g.piece + head] == stamp) continue;
                        seen[2 * g.piece + head] = stamp;
                        ++states;
                        if (good(g.piece)) {
                            found = true;
                            break;
                        }
                        queue.emplace_back(g.piece, head);
                    }
                }
                lost[i] = found ? 0 : 1;
            }
            return lost;
        };

        std::size_t moved = 0;
        for (const auto cut_id : against) {
            const auto& cut = ties[cut_id];
            walk.run(cut.a);
            // Agreeing by now (an earlier turn put it right), or off the tree: nothing to move.
            if (!walk.reached(cut.b) || walk.rel[cut.a] == cut.k * walk.rel[cut.b]) continue;
            // The loop: the tree's way from cut.a (0) to cut.b (its length); each piece's depth, the
            // last piece of the loop on its way from cut.a.
            std::vector<std::uint32_t> loop; // loop[j - 1]: the piece at j
            for (auto v = cut.b; v != cut.a; v = walk.across(walk.up[v], v)) loop.push_back(v);
            std::reverse(loop.begin(), loop.end());
            const auto length = static_cast<std::uint32_t>(loop.size());
            on_loop[cut.a] = 0;
            for (std::uint32_t j = 0; j < length; ++j) on_loop[loop[j]] = j + 1;
            for (const auto u : walk.order) {
                depth[u] = on_loop[u] != none32 ? on_loop[u] : depth[walk.across(walk.up[u], u)];
                below[u] = named[u] * walk.rel[u];
            }
            for (auto i = walk.order.size(); i-- > 1;) below[walk.across(walk.up[walk.order[i]], walk.order[i])] += below[walk.order[i]];
            on_loop[cut.a] = none32;
            for (const auto v : loop) on_loop[v] = none32;
            const double total = below[cut.a];
            double lean = 0.0;
            for (const auto u : walk.order)
                if (t.pieces[u].line.size() >= 2) lean += walk.rel[u] * (t.pieces[u].line.back()[0] - t.pieces[u].line.front()[0]);
            const int sign_now = total > 0.0 ? +1 : total < 0.0 ? -1 : (lean >= 0.0 ? +1 : -1);
            // Cutting the tie at j instead turns every piece as deep as j: the ties off the tree
            // between the two sides that agree now would be against, those against would agree.
            std::vector<int> change(length + 2, 0);
            for (std::uint32_t i = 0; i < ties.size(); ++i) {
                if (kept[i]) continue;
                const auto& o = ties[i];
                if (!walk.reached(o.a) || !walk.reached(o.b)) continue;
                const auto lo = std::min(depth[o.a], depth[o.b]), hi = std::max(depth[o.a], depth[o.b]);
                if (lo == hi) continue;
                const int d = walk.rel[o.a] == o.k * walk.rel[o.b] ? +1 : -1;
                change[lo + 1] += d;
                change[hi + 1] -= d;
            }
            std::vector<int> cuts_more(length + 1, 0); // by j: the ties against after, less those before
            int run = 0;
            for (std::uint32_t j = 1; j <= length; ++j) {
                run += change[j];
                cuts_more[j] = 1 + run;
            }
            // The stations' signals: as they agree now (this tree's), and the part as deep as j.
            std::map<std::uint32_t, double> now;
            std::vector<std::vector<std::pair<std::uint32_t, double>>> at_depth(length + 1);
            for (const auto u : walk.order)
                for (const auto si : named_at[u]) {
                    const double a = agreement(si) * walk.rel[u];
                    now[station_of[si]] += a;
                    at_depth[depth[u]].emplace_back(station_of[si], a);
                }
            struct Candidate {
                double gain;
                std::uint32_t tie, j;
            };
            std::vector<Candidate> candidates;
            std::map<std::uint32_t, double> deep;
            for (auto j = length; j >= 1; --j) {
                for (const auto& [st, a] : at_depth[j]) deep[st] += a;
                if (cuts_more[j] > 0) continue;
                const double after = total - 2.0 * below[loop[j - 1]];
                const double gain = std::abs(after) - std::abs(total);
                if (gain < min_gain) continue;
                const int sign_after = after > 0.0 ? +1 : -1;
                bool worse = false;
                for (const auto& [st, a] : now) {
                    const auto it = deep.find(st);
                    const double y = it == deep.end() ? 0.0 : it->second;
                    if (sign_after * (a - 2.0 * y) < sign_now * a - 1e-9) {
                        worse = true;
                        break;
                    }
                }
                if (!worse) candidates.push_back({gain, walk.up[loop[j - 1]], j});
            }
            if (candidates.empty()) continue;
            // The most agreeing first; of as many, the tie tried later (a diverging way before a straight one).
            std::sort(candidates.begin(), candidates.end(), [](const Candidate& x, const Candidate& y) { return std::tie(x.gain, x.tie) > std::tie(y.gain, y.tie); });
            const auto lost_now = stranded(0);
            const Candidate* chosen = nullptr;
            for (std::size_t c = 0; c < candidates.size() && c < tries && !chosen; ++c) {
                const auto lost = stranded(candidates[c].j);
                bool cuts_off = false;
                for (std::size_t i = 0; i < lost.size() && !cuts_off; ++i) cuts_off = lost[i] && !lost_now[i];
                if (!cuts_off) chosen = &candidates[c];
            }
            if (!chosen) continue;
            const auto e = chosen->tie;
            kept[e] = 0;
            kept[cut_id] = 1;
            for (const auto p : {ties[e].a, ties[e].b}) std::erase(forest[p], e);
            forest[cut.a].push_back(cut_id);
            forest[cut.b].push_back(cut_id);
            ++moved;
        }
        return moved;
    }

    void orient() {
        ParityUnion uf(t.pieces.size());
        const auto sigma = [](const Leg& l) { return l.end == 0 ? +1 : -1; };
        // The ties in the order tried. Those that joined two classes make a forest; one against what
        // is known already is where a wye or a loop turns the direction.
        std::vector<Tie> ties;
        std::vector<char> kept;
        std::vector<std::uint32_t> against;
        const auto relate = [&](const Leg& a, const Leg& b, const int k) {
            if (!a.ok() || !b.ok() || a.piece == b.piece) return;
            const Tie tie{a.piece, b.piece, k * sigma(a) * sigma(b)};
            const bool joins = uf.find(tie.a).first != uf.find(tie.b).first;
            if (!uf.unite(tie.a, tie.b, tie.k)) against.push_back(static_cast<std::uint32_t>(ties.size()));
            ties.push_back(tie);
            kept.push_back(joins ? 1 : 0);
        };
        // The straight ways first: a wye's cut falls on a diverging way, not on a main track.
        for (std::uint32_t v = 0; v < t.nodes.size(); ++v)
            if (t.nodes[v].junction) relate(legs[v][0], legs[v][1], -1);
        for (std::uint32_t v = 0; v < t.nodes.size(); ++v)
            if (t.nodes[v].junction) relate(legs[v][0], legs[v][2], -1);
        for (std::uint32_t v = 0; v < t.nodes.size(); ++v)
            if (t.nodes[v].junction) relate(legs[v][1], legs[v][2], +1);
        // The «Н» and «Ч» signals by piece: more than nought, they say the odd way runs a → b.
        std::vector<double> named(t.pieces.size(), 0.0);
        for (const auto& s : t.signals) {
            const int oe = odd_even(s.name);
            if (oe == 0 || s.piece >= t.pieces.size()) continue;
            const double weight = s.function == SignalFunction::entry || s.function == SignalFunction::exit ? 3.0 : 1.0;
            named[s.piece] += weight * oe * s.dir;
        }
        std::vector<std::vector<std::uint32_t>> forest(t.pieces.size()); // by piece: its kept ties
        for (std::uint32_t i = 0; i < ties.size(); ++i)
            if (kept[i]) {
                forest[ties[i].a].push_back(i);
                forest[ties[i].b].push_back(i);
            }
        report.twists_by_names = turn_by_names(ties, kept, against, named, forest);
        // Each piece's way against its class's root, along the class's tree.
        std::vector<int> parity(t.pieces.size(), 0);
        {
            TreeWalk walk(ties, forest);
            for (std::uint32_t p = 0; p < t.pieces.size(); ++p) {
                const auto root = uf.find(p).first;
                if (parity[root] != 0) continue;
                walk.run(root);
                for (const auto u : walk.order) parity[u] = walk.rel[u];
            }
        }
        // Each class the way its «Н» and «Ч» signals say; with none, odd to the east.
        std::map<std::uint32_t, double> vote, lean;
        for (std::uint32_t p = 0; p < t.pieces.size(); ++p) {
            const auto root = uf.find(p).first;
            if (named[p] != 0.0) vote[root] += named[p] * parity[p];
            const auto& line = t.pieces[p].line;
            if (line.size() >= 2) lean[root] += parity[p] * (line.back()[0] - line.front()[0]);
            else lean[root] += 0.0;
        }
        report.orientation_classes = lean.size();
        way.assign(t.pieces.size(), +1);
        for (std::uint32_t p = 0; p < t.pieces.size(); ++p) {
            const auto root = uf.find(p).first;
            const double v = vote[root];
            const int sign = v > 0.0 ? +1 : v < 0.0 ? -1 : (lean[root] >= 0.0 ? +1 : -1);
            way[p] = parity[p] * sign;
        }
        // The legs that do not keep their node's way.
        twist.assign(t.pieces.size(), {false, false});
        for (std::uint32_t v = 0; v < t.nodes.size(); ++v) {
            if (!t.nodes[v].junction) continue;
            const auto& l = legs[v];
            int stem_side = 0;
            if (l[0].ok()) stem_side = out_sign(l[0]);
            else if (l[1].ok()) stem_side = -out_sign(l[1]);
            else continue;
            for (const int k : {1, 2}) {
                if (!l[k].ok() || out_sign(l[k]) == -stem_side) continue;
                twist[l[k].piece][l[k].end] = true;
                ++report.twists;
            }
        }
    }

    void potentials() {
        potential.assign(t.nodes.size(), 0.0);
        std::vector<int> component(t.nodes.size(), -1);
        std::vector<std::vector<std::uint32_t>> at_node(t.nodes.size());
        for (std::uint32_t p = 0; p < t.pieces.size(); ++p) {
            at_node[t.pieces[p].a].push_back(p);
            if (t.pieces[p].b != t.pieces[p].a) at_node[t.pieces[p].b].push_back(p);
        }
        int components = 0;
        for (std::uint32_t v = 0; v < t.nodes.size(); ++v) {
            if (component[v] >= 0 || at_node[v].empty()) continue;
            std::deque<std::uint32_t> queue{v};
            component[v] = components;
            double lowest = 0.0;
            std::vector<std::uint32_t> members{v};
            while (!queue.empty()) {
                const auto u = queue.front();
                queue.pop_front();
                for (const auto p : at_node[u]) {
                    const auto& piece = t.pieces[p];
                    const auto o = piece.a == u ? piece.b : piece.a;
                    if (component[o] >= 0) continue;
                    component[o] = components;
                    potential[o] = potential[u] + (piece.a == u ? +1.0 : -1.0) * way[p] * piece.length;
                    lowest = std::min(lowest, potential[o]);
                    members.push_back(o);
                    queue.push_back(o);
                }
            }
            for (const auto m : members) potential[m] -= lowest;
            ++components;
        }
    }

    [[nodiscard]] double potential_at(const std::uint32_t piece, const double offset) const {
        return potential[t.pieces[piece].a] + way[piece] * offset;
    }

    // ---------------------------------------------------------------- the stations

    void stations() {
        struct Order {
            double at;
            std::string name;
            std::uint32_t index;
        };
        std::vector<Order> order;
        for (std::uint32_t i = 0; i < rs.stations.size(); ++i) {
            const auto& st = rs.stations[i];
            double length = 0.0, sum = 0.0;
            const auto add = [&](const RouteTrack::Span& sp) {
                if (sp.piece >= t.pieces.size()) return;
                const double l = std::max(sp.to - sp.from, 1.0);
                length += l;
                sum += l * potential_at(sp.piece, (sp.from + sp.to) / 2);
            };
            for (const auto& tr : st.tracks)
                for (const auto& sp : tr.spans) add(sp);
            if (length == 0.0)
                for (const auto& sp : st.area) add(sp);
            if (length == 0.0 || st.area.empty()) {
                ++report.stations_empty;
                note(trf("station «%s»: no track in its area, it is left out", st.name.c_str()));
                continue;
            }
            order.push_back({sum / length, st.name, i});
        }
        std::sort(order.begin(), order.end(), [](const Order& a, const Order& b) { return std::tie(a.at, a.name, a.index) < std::tie(b.at, b.name, b.index); });
        station_id.assign(rs.stations.size(), StationId::none);
        std::set<std::string> used;
        for (const auto& o : order) {
            Station st;
            st.name = o.name;
            for (int n = 2; !used.insert(st.name).second; ++n) st.name = o.name + " (" + std::to_string(n) + ")";
            st.at_mm = milli(o.at);
            station_id[o.index] = static_cast<StationId>(in.stations.size());
            derived.push_back(o.index);
            in.stations.push_back(std::move(st));
        }
        binding.stations = station_id;
        // The areas and the labels by piece.
        claims.assign(t.pieces.size(), {});
        labels.assign(t.pieces.size(), {});
        for (std::uint32_t i = 0; i < rs.stations.size(); ++i) {
            const auto id = station_id[i];
            if (id == StationId::none) continue;
            std::map<std::uint32_t, std::vector<std::pair<double, double>>> area;
            for (const auto& sp : rs.stations[i].area)
                if (sp.piece < t.pieces.size()) area[sp.piece].emplace_back(std::min(sp.from, sp.to), std::max(sp.from, sp.to));
            for (auto& [piece, list] : area) {
                std::sort(list.begin(), list.end());
                std::vector<std::pair<double, double>> merged;
                for (const auto& iv : list) {
                    if (!merged.empty() && iv.first <= merged.back().second + 0.5) merged.back().second = std::max(merged.back().second, iv.second);
                    else merged.push_back(iv);
                }
                const double len = t.pieces[piece].length;
                for (auto& iv : merged) {
                    if (iv.first < 0.5) iv.first = 0.0;
                    if (iv.second > len - 0.5) iv.second = len;
                    if (iv.second - iv.first < 0.5 && !(iv.first == 0.0 && iv.second == len)) continue;
                    claims[piece].push_back({id, iv.first, iv.second});
                }
            }
            for (std::uint32_t ti = 0; ti < rs.stations[i].tracks.size(); ++ti)
                for (const auto& sp : rs.stations[i].tracks[ti].spans)
                    if (sp.piece < t.pieces.size() && std::abs(sp.to - sp.from) > 0.5)
                        labels[sp.piece].push_back({id, ti, std::min(sp.from, sp.to), std::max(sp.from, sp.to)});
        }
        // An area that reaches past its station's entry signal: the track before the signal is the
        // stretch's. Not where a track of the station lies there, nor where it leads to the station's
        // own switch (a signal inside the station, read as an entry one).
        for (const auto& s : t.signals) {
            if (s.function != SignalFunction::entry || s.name.empty() || s.piece >= t.pieces.size()) continue;
            const auto& piece = t.pieces[s.piece];
            const double x = std::clamp(s.offset, 0.0, piece.length);
            for (auto& c : claims[s.piece]) {
                if (x <= c.lo + opt.joint_m || x >= c.hi - opt.joint_m) continue; // at its border already
                const double from = s.dir > 0 ? c.lo : x, to = s.dir > 0 ? x : c.hi;
                bool inside = false;
                for (const auto& l : labels[s.piece]) inside = inside || (l.station == c.station && std::min(l.hi, to) - std::max(l.lo, from) > 1.0);
                const bool to_end = s.dir > 0 ? from <= 0.5 : to >= piece.length - 0.5;
                if (to_end && !inside) {
                    const auto node = s.dir > 0 ? piece.a : piece.b;
                    for (const auto& leg : legs[node]) {
                        if (!leg.ok() || leg.piece == s.piece) continue;
                        const double at = leg.end == 0 ? 0.0 : t.pieces[leg.piece].length;
                        for (const auto& o : claims[leg.piece]) inside = inside || (o.station == c.station && at >= o.lo - 0.5 && at <= o.hi + 0.5);
                    }
                }
                if (inside) continue;
                (s.dir > 0 ? c.lo : c.hi) = x;
                ++report.areas_trimmed;
            }
        }
        for (auto& list : claims)
            std::sort(list.begin(), list.end(), [](const Claim& a, const Claim& b) { return std::tie(a.lo, a.station) < std::tie(b.lo, b.station); });
    }

    [[nodiscard]] StationId station_at(const std::uint32_t piece, const double at) const {
        StationId found = StationId::none;
        for (const auto& c : claims[piece])
            if (at >= c.lo - 0.01 && at <= c.hi + 0.01 && (found == StationId::none || c.station < found)) found = c.station;
        return found;
    }

    // The station whose area a switch's leg begins in.
    [[nodiscard]] StationId leg_station(const Leg& leg) const {
        const auto& piece = t.pieces[leg.piece];
        return station_at(leg.piece, leg.end == 0 ? std::min(0.25, piece.length) : std::max(piece.length - 0.25, 0.0));
    }

    // A switch whose stem and one branch lie outside every area, its other branch in a station's: a
    // park's or a siding's junction out on the line (testers 2026-12-21; derive_stations ends the
    // park's area there). The line runs through it the straight way: a stretch's track.
    [[nodiscard]] bool line_junction(const std::uint32_t v) const {
        if (!is_switch[v] || !legs[v][0].ok() || !legs[v][1].ok() || !legs[v][2].ok()) return false;
        return leg_station(legs[v][0]) == StationId::none &&
               (leg_station(legs[v][1]) == StationId::none) != (leg_station(legs[v][2]) == StationId::none);
    }

    // ---------------------------------------------------------------- the joints

    // The track's signals the interlocking takes, by piece.
    // A repeater («ПНI» before НI, «ПЧМ2» before ЧМ2, Ведмидивка's «НЧ1»): it shows another signal's
    // aspect and ends no section. The files give it a block signal's function; it stands inside a
    // station. Known by its lights, whatever its name (a dispatcher among the testers, 2026-12-27: six
    // tracks in two sections each): with no red or blue lens it stops nobody; else by its name.
    [[nodiscard]] bool repeater(const RouteTrack::Signal& s) const {
        if (s.function != SignalFunction::block) return false;
        const auto has = [&](const std::string_view lens) { return s.lenses.find(lens) != std::string::npos; };
        const bool stops_nobody = !s.lenses.empty() && !has("К") && !has("С");
        if (!stops_nobody && (!s.name.starts_with("П") || odd_even(std::string_view(s.name).substr(std::string_view("П").size())) == 0)) return false;
        return station_at(s.piece, std::clamp(s.offset, 0.0, t.pieces[s.piece].length)) != StationId::none;
    }

    void find_joints() {
        joints.assign(t.pieces.size(), {});
        end_signals.assign(t.pieces.size(), {});
        std::vector<std::vector<std::uint32_t>> by_piece(t.pieces.size());
        for (std::uint32_t si = 0; si < t.signals.size(); ++si) {
            const auto& s = t.signals[si];
            if (s.piece >= t.pieces.size()) continue;
            if (s.name.empty()) {
                ++report.signals_unnamed;
                continue;
            }
            if (!kind_of(s.function)) {
                ++report.signals_other;
                continue;
            }
            if (repeater(s)) {
                ++report.signals_repeaters;
                continue;
            }
            ++report.signals_named;
            by_piece[s.piece].push_back(si);
        }
        for (std::uint32_t p = 0; p < t.pieces.size(); ++p) {
            const double len = t.pieces[p].length;
            struct Mark {
                double at;
                std::uint32_t signal; // none32: an area's border
            };
            std::vector<Mark> marks;
            for (const auto si : by_piece[p]) marks.push_back({std::clamp(t.signals[si].offset, 0.0, len), si});
            // Where two areas lie over one another, the end of one inside the other is no border: the track
            // on both its sides is one station's.
            const auto border = [&](const double at) {
                if (at > 0.5 && at < len - 0.5 && station_at(p, at - 0.25) != station_at(p, at + 0.25)) marks.push_back({at, none32});
            };
            for (const auto& c : claims[p]) {
                border(c.lo);
                border(c.hi);
            }
            std::sort(marks.begin(), marks.end(), [](const Mark& a, const Mark& b) { return std::tie(a.at, a.signal) < std::tie(b.at, b.signal); });
            struct Cluster {
                double first = 0.0;
                double border_at = -1.0;
                std::vector<std::uint32_t> signals;
            };
            std::vector<Cluster> clusters;
            for (const auto& m : marks) {
                if (clusters.empty() || m.at - clusters.back().first >= opt.joint_m) clusters.push_back({m.at, -1.0, {}});
                auto& c = clusters.back();
                if (m.signal != none32) c.signals.push_back(m.signal);
                else if (c.border_at < 0.0) c.border_at = m.at;
            }
            std::vector<Joint> found;
            for (auto& c : clusters) {
                Joint j;
                j.border = c.border_at >= 0.0;
                // Where it is: its signals' place; a border alone, the border.
                double sum = 0.0;
                for (const auto si : c.signals) sum += std::clamp(t.signals[si].offset, 0.0, len);
                j.at = c.signals.empty() ? c.border_at : sum / static_cast<double>(c.signals.size());
                j.signals = std::move(c.signals);
                found.push_back(std::move(j));
            }
            // One within a metre of the piece's end stands at that end; two closer than a metre are one.
            for (auto& j : found) {
                if (j.at <= 1.0 || len < 2.5) {
                    for (const auto si : j.signals) end_signals[p][0].push_back(si);
                    continue;
                }
                if (j.at >= len - 1.0) {
                    for (const auto si : j.signals) end_signals[p][1].push_back(si);
                    continue;
                }
                if (!joints[p].empty() && j.at - joints[p].back().at < 1.0) {
                    auto& last = joints[p].back();
                    last.signals.insert(last.signals.end(), j.signals.begin(), j.signals.end());
                    last.border = last.border || j.border;
                    continue;
                }
                joints[p].push_back(std::move(j));
            }
        }
    }

    // ---------------------------------------------------------------- nodes, edges, sections

    std::uint32_t make_node(const std::uint32_t track_node, const double potential_m) {
        Node n;
        n.at_mm = milli(potential_m);
        in.nodes.push_back(n);
        node_track.push_back(track_node);
        return static_cast<std::uint32_t>(in.nodes.size() - 1);
    }

    std::uint32_t node_for(const std::uint32_t track_node) {
        if (node_of[track_node] == none32) node_of[track_node] = make_node(track_node, potential[track_node]);
        return node_of[track_node];
    }

    std::uint32_t proto(Proto p) {
        protos.push_back(std::move(p));
        return static_cast<std::uint32_t>(protos.size() - 1);
    }

    std::uint32_t switch_proto(const std::uint32_t track_node) {
        if (proto_of_switch[track_node] == none32) {
            Proto p;
            p.kind = SectionKind::switch_area;
            p.tdb = t.nodes[track_node].tdb;
            proto_of_switch[track_node] = proto(std::move(p));
        }
        return proto_of_switch[track_node];
    }

    // The station's track a part of a piece is, by its label: the one over most of it.
    std::optional<std::uint32_t> label_on(const std::uint32_t piece, const StationId station, const double lo, const double hi) const {
        std::map<std::uint32_t, double> overlap;
        for (const auto& l : labels[piece])
            if (l.station == station) overlap[l.track] += std::max(0.0, std::min(l.hi, hi) - std::max(l.lo, lo));
        std::erase_if(overlap, [](const auto& kv) { return kv.second <= 0.0; });
        double best = 0.0;
        std::optional<std::uint32_t> track;
        for (const auto& [ti, len] : overlap)
            if (len > best && (len >= std::min(0.5 * (hi - lo), 50.0) || (overlap.size() == 1 && len >= 15.0))) {
                best = len;
                track = ti;
            }
        return track;
    }

    // The entry signal of a border's joint: the track behind it takes its name.
    std::string border_name(const std::vector<std::uint32_t>& signals, const std::uint32_t tdb) const {
        const RouteTrack::Signal* best = nullptr;
        for (const auto si : signals) {
            const auto& s = t.signals[si];
            if (s.function != SignalFunction::entry) continue;
            if (!best || (best->wrong_track && !s.wrong_track)) best = &s;
        }
        if (!best)
            for (const auto si : signals)
                if (!best) best = &t.signals[si];
        return best ? best->name + "П" : "К" + std::to_string(tdb);
    }

    // How far from a switch the joint on one of its ways stands (RouteBuildOptions::fouling_m, spacing_m,
    // post_m), `end` the piece's end at the switch; nothing: not within `within` metres. A branch is clear of
    // the other one, and of what that runs on to past its own end, where their axes are spacing_m apart.
    std::optional<double> clear_at(const std::uint32_t track_node, const std::uint32_t p, const int end, const double within) const {
        const auto& own = legs[track_node];
        int k = 0;
        while (k < 3 && (own[k].piece != p || own[k].end != end)) ++k;
        if (k == 3) return std::nullopt;
        if (k == 0) return opt.fouling_m; // before its points
        const Leg other = own[3 - k];
        if (other.piece == p) return std::nullopt; // a loop from one branch to the other
        const auto& piece = t.pieces[p];
        if (piece.line.size() < 2 || t.pieces[other.piece].line.size() < 2) return opt.fouling_m; // no shape to tell by
        const double reach = std::min(within, 250.0);
        std::vector<std::array<std::array<double, 2>, 2>> lines;
        std::vector<std::pair<Leg, double>> open{{other, 0.0}};
        std::set<std::pair<std::uint32_t, int>> seen;
        while (!open.empty()) {
            const auto [leg, from] = open.back();
            open.pop_back();
            if (leg.piece == p || !seen.insert({leg.piece, leg.end}).second) continue;
            const auto& way_on = t.pieces[leg.piece];
            for (std::size_t i = 1; i < way_on.line.size() && i < way_on.offsets.size(); ++i)
                if (from + (leg.end == 0 ? way_on.offsets[i - 1] : way_on.length - way_on.offsets[i]) <= reach + 20.0)
                    lines.push_back({way_on.line[i - 1], way_on.line[i]});
            const double done = from + way_on.length;
            const auto v = leg.end == 0 ? way_on.b : way_on.a;
            if (done > reach + 20.0 || !t.nodes[v].junction) continue;
            const auto& on = legs[v];
            if (on[0].piece == leg.piece && on[0].end != leg.end) {
                for (const int n : {1, 2})
                    if (on[n].ok()) open.push_back({on[n], done});
            } else if (on[0].ok()) {
                open.push_back({on[0], done});
            }
        }
        const auto fouls = [&](const std::array<double, 2>& q) {
            return std::any_of(lines.begin(), lines.end(), [&](const auto& l) {
                const double ux = l[1][0] - l[0][0], uz = l[1][1] - l[0][1], qx = q[0] - l[0][0], qz = q[1] - l[0][1];
                const double whole = ux * ux + uz * uz;
                const double s = whole > 0.0 ? std::clamp((qx * ux + qz * uz) / whole, 0.0, 1.0) : 0.0;
                return std::hypot(qx - s * ux, qz - s * uz) < opt.spacing_m;
            });
        };
        for (double d = std::max(0.0, opt.fouling_m - opt.post_m); d + opt.post_m <= reach; d += 0.5)
            if (!fouls(t.point(p, end == 0 ? d : piece.length - d))) return std::max(opt.fouling_m, d + opt.post_m);
        return std::nullopt;
    }

    // The section with no switch in a part of a throat with no label (Section::plain): its joints; nothing where
    // less than plain_m is left past the switches' ones. Not on a crossover: its two halves meet in its middle
    // (Finder::pairs). Nor on a way the direction turns on: its joint is the one behind the switch.
    std::optional<std::array<double, 2>> plain_part(const std::uint32_t p, const double from, const double to, const bool lo_sw, const bool hi_sw) const {
        const double l = to - from;
        if (opt.plain_m <= 0.0 || l < opt.plain_m + (lo_sw ? opt.fouling_m : 0.0) + (hi_sw ? opt.fouling_m : 0.0)) return std::nullopt;
        if (twist[p][0] || twist[p][1]) return std::nullopt;
        const auto& piece = t.pieces[p];
        const auto by_minus = [&](const std::uint32_t v, const int end) { return legs[v][2].piece == p && legs[v][2].end == end; };
        if (lo_sw && hi_sw && by_minus(piece.a, 0) && by_minus(piece.b, 1) &&
            (opt.search.max_crossover_mm <= 0 || milli(l) <= opt.search.max_crossover_mm))
            return std::nullopt;
        const auto lo = lo_sw ? clear_at(piece.a, p, 0, l) : std::optional<double>(0.0);
        const auto hi = hi_sw ? clear_at(piece.b, p, 1, l) : std::optional<double>(0.0);
        if (!lo || !hi || l - *lo - *hi < opt.plain_m) return std::nullopt;
        return std::array<double, 2>{from + *lo, to - *hi};
    }

    // By piece: the diamonds' spans on it (the diamond, from, to); by diamond: its edges on each track.
    std::vector<std::vector<std::tuple<std::uint32_t, double, double>>> diamond_spans;
    std::vector<std::array<std::vector<std::uint32_t>, 2>> diamond_edges;

    void build_pieces() {
        diamond_spans.assign(t.pieces.size(), {});
        diamond_edges.assign(t.diamonds.size(), {});
        if (opt.diamonds)
            for (std::uint32_t di = 0; di < t.diamonds.size(); ++di) {
                const auto& d = t.diamonds[di];
                if (d.piece[0] >= t.pieces.size() || d.piece[1] >= t.pieces.size() || d.piece[0] == d.piece[1]) continue;
                for (int k = 0; k < 2; ++k) {
                    const double len = t.pieces[d.piece[k]].length;
                    diamond_spans[d.piece[k]].emplace_back(di, std::clamp(d.from[k], 0.0, len), std::clamp(d.to[k], 0.0, len));
                }
            }
        node_of.assign(t.nodes.size(), none32);
        proto_of_switch.assign(t.nodes.size(), none32);
        first_last.assign(t.pieces.size(), {no_edge, no_edge});
        for (std::uint32_t p = 0; p < t.pieces.size(); ++p) {
            const auto& piece = t.pieces[p];
            const double len = piece.length;
            if (len <= 0.0) continue;
            report.total_km += len / 1000.0;
            // The hard points: the ends and the joints.
            struct Point {
                double at;
                std::uint32_t node;
                int kind; // 0 a switch, 1 an end, 2 a joint
                const Joint* joint;
            };
            std::vector<Point> hard;
            hard.push_back({0.0, node_for(piece.a), is_switch[piece.a] ? 0 : 1, nullptr});
            for (auto& j : joints[p]) {
                j.node = make_node(none32, potential_at(p, j.at));
                hard.push_back({j.at, j.node, 2, &j});
            }
            hard.push_back({len, node_for(piece.b), is_switch[piece.b] ? 0 : 1, nullptr});
            // The parts between them, each a section's.
            struct Part {
                double from, to;
                std::uint32_t proto;
                bool turned = false; // against the piece's way (a twist)
            };
            std::vector<Part> parts;
            for (std::size_t h = 0; h + 1 < hard.size(); ++h) {
                const auto& lo = hard[h];
                const auto& hi = hard[h + 1];
                const double l = hi.at - lo.at;
                const auto station = station_at(p, (lo.at + hi.at) / 2);
                const bool inside = station != StationId::none;
                const bool lo_sw = lo.kind == 0, hi_sw = hi.kind == 0;
                // A joint is the station's border when the track past it is not the station's.
                const auto is_border = [&](const std::size_t at_hard, const bool before) {
                    const auto& point = hard[at_hard];
                    if (point.kind != 2) return false;
                    if (before && at_hard == 0) return false;
                    if (!before && at_hard + 1 >= hard.size()) return false;
                    const auto& a = hard[before ? at_hard - 1 : at_hard];
                    const auto& b = hard[before ? at_hard : at_hard + 1];
                    return station_at(p, (a.at + b.at) / 2) != station;
                };
                const bool lo_border = inside && is_border(h, true);
                const bool hi_border = inside && is_border(h + 1, false);
                // Between a signal and a junction out on the line, a part shorter than a switch's
                // fouling length is the switch's, as it was inside the park's area (testers
                // 2026-12-21: Краснодар-2's shunting signal МС 7 m before its yard's switch 9 would
                // stand between a block of 3.7 m and the stretch, on no station, no route from it
                // into the yard).
                const bool junction_side = !inside && lo_sw != hi_sw && l < opt.fouling_m && (lo_sw ? hi : lo).kind == 2 &&
                                           line_junction(lo_sw ? piece.a : piece.b);
                // What its middle is.
                std::optional<Proto> middle;
                if (junction_side) {
                    // none: the whole part the switch's
                } else if (!inside) {
                    Proto m;
                    m.kind = SectionKind::block;
                    m.name = "К" + std::to_string(piece.tdb);
                    m.access = works_at(p, (lo.at + hi.at) / 2);
                    middle = std::move(m);
                } else if (const auto label = label_on(p, station, lo.at, hi.at)) {
                    Proto m;
                    m.station = station;
                    m.track = rs.stations[derived[ix(station)]].tracks[*label].number;
                    m.name = m.track + "П";
                    middle = std::move(m);
                } else if (lo_border || hi_border) {
                    Proto m;
                    m.station = station;
                    m.name = border_name((lo_border ? lo : hi).joint->signals, piece.tdb);
                    middle = std::move(m);
                } else if (!lo_sw && !hi_sw) {
                    Proto m;
                    m.station = station;
                    m.name = "К" + std::to_string(piece.tdb);
                    middle = std::move(m);
                }
                // The testers (2026-12-28): two cars on a depot's track of 250 m between two switches (Сухиничи-
                // Главные, 56 and 36), its label not a station track's, stood over the joint assumed in its middle:
                // both switches occupied, no shunting route over either.
                const auto plain = inside && !middle ? plain_part(p, lo.at, hi.at, lo_sw, hi_sw) : std::nullopt;
                const auto add_middle = [&](const double from, const double to) {
                    Proto m = *middle;
                    m.tdb = piece.tdb;
                    m.at = from;
                    m.length = to - from;
                    parts.push_back({from, to, proto(std::move(m))});
                };
                if (plain) {
                    const auto [from, to] = *plain;
                    Proto m;
                    m.station = station;
                    m.name = "К" + std::to_string(piece.tdb);
                    m.kind = SectionKind::switch_area;
                    m.plain = true;
                    middle = std::move(m);
                    if (lo_sw) parts.push_back({lo.at, from, switch_proto(piece.a)});
                    add_middle(from, to);
                    if (hi_sw) parts.push_back({to, hi.at, switch_proto(piece.b)});
                } else if (lo_sw && hi_sw) {
                    if (middle && l >= 8.0) {
                        const double f = std::min(opt.fouling_m, l / 4);
                        parts.push_back({lo.at, lo.at + f, switch_proto(piece.a)});
                        add_middle(lo.at + f, hi.at - f);
                        parts.push_back({hi.at - f, hi.at, switch_proto(piece.b)});
                    } else if (l >= 4.0) {
                        parts.push_back({lo.at, lo.at + l / 2, switch_proto(piece.a)});
                        parts.push_back({lo.at + l / 2, hi.at, switch_proto(piece.b)});
                    } else {
                        parts.push_back({lo.at, hi.at, switch_proto(piece.a)});
                    }
                } else if (lo_sw || hi_sw) {
                    const auto sw = switch_proto(lo_sw ? piece.a : piece.b);
                    if (middle && l >= 4.0) {
                        const double f = std::min(opt.fouling_m, l / 2);
                        if (lo_sw) {
                            parts.push_back({lo.at, lo.at + f, sw});
                            add_middle(lo.at + f, hi.at);
                        } else {
                            add_middle(lo.at, hi.at - f);
                            parts.push_back({hi.at - f, hi.at, sw});
                        }
                    } else {
                        parts.push_back({lo.at, hi.at, sw});
                    }
                } else {
                    add_middle(lo.at, hi.at);
                }
            }
            // A way against its node's: its first part is turned, the direction turns at the joint behind it
            // (Node::turns). A piece of one part is cut in two for it; so is one joined to one switch at both
            // its ends. That joint is never one of the track's own, with its signals or the station's border:
            // there the part is cut in two as well, and the direction turns inside the switch's section.
            const bool loop = piece.a == piece.b;
            if (parts.size() == 1 && (twist[p][0] || twist[p][1] || loop) && parts[0].to - parts[0].from >= 2.0) {
                const auto whole = parts[0];
                const double mid = (whole.from + whole.to) / 2;
                parts = {{whole.from, mid, whole.proto}, {mid, whole.to, whole.proto}};
            }
            if (parts.size() > 1) {
                const auto own_joint = [&](const double at) {
                    return std::any_of(hard.begin(), hard.end(), [&](const Point& h) { return h.kind == 2 && std::abs(h.at - at) < 1e-6; });
                };
                if (twist[p][0] && own_joint(parts.front().to)) {
                    auto rest = parts.front();
                    parts.front().to = rest.from = (rest.from + rest.to) / 2;
                    parts.insert(parts.begin() + 1, rest);
                }
                if (twist[p][1] && own_joint(parts.back().from)) {
                    auto rest = parts.back();
                    parts.back().to = rest.from = (rest.from + rest.to) / 2;
                    parts.push_back(rest);
                }
                parts.front().turned = twist[p][0];
                parts.back().turned = parts.back().turned || twist[p][1];
            }
            // A diamond's span (RouteTrack::diamonds): the part it ends in is cut there, its section
            // the same (diamonds() gives the span's edges to the interlocking's crossing).
            for (const auto& [di, from, to] : diamond_spans[p])
                for (const double cut : {from, to})
                    for (std::size_t i = 0; i < parts.size(); ++i) {
                        if (cut <= parts[i].from + 1.0 || cut >= parts[i].to - 1.0) continue;
                        auto rest = parts[i];
                        rest.from = cut;
                        parts[i].to = cut;
                        parts.insert(parts.begin() + static_cast<std::ptrdiff_t>(i) + 1, rest);
                        break;
                    }
            // The nodes along the piece and the edges between them.
            std::vector<std::uint32_t> along{hard.front().node};
            for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
                std::uint32_t node = none32;
                for (const auto& h : hard)
                    if (std::abs(h.at - parts[i].to) < 1e-6) node = h.node;
                if (node == none32) node = make_node(none32, potential_at(p, parts[i].to));
                along.push_back(node);
            }
            along.push_back(hard.back().node);
            auto& spans = binding.pieces[piece.tdb];
            for (std::size_t i = 0; i < parts.size(); ++i) {
                bool forward = way[p] > 0;
                if (parts[i].turned) forward = !forward;
                Edge e;
                e.a = forward ? along[i] : along[i + 1];
                e.b = forward ? along[i + 1] : along[i];
                e.length_mm = static_cast<std::int32_t>(std::max<std::int64_t>(milli(parts[i].to - parts[i].from), 1000));
                const auto id = static_cast<std::uint32_t>(in.edges.size());
                in.edges.push_back(e);
                edge_proto.push_back(parts[i].proto);
                edge_piece.push_back(p);
                protos[parts[i].proto].edges.push_back(id);
                const auto put = [&](std::uint32_t* slots) {
                    if (slots[0] == no_edge) slots[0] = id;
                    else if (slots[1] == no_edge) slots[1] = id;
                    else ++report.slot_errors;
                };
                put(in.nodes[e.a].odd);
                put(in.nodes[e.b].even);
                spans.push_back({id, parts[i].from, parts[i].to, forward});
                if (i == 0) first_last[p][0] = id;
                first_last[p][1] = id;
                const double mid = (parts[i].from + parts[i].to) / 2;
                for (const auto& [di, from, to] : diamond_spans[p])
                    if (mid >= from && mid <= to) diamond_edges[di][t.diamonds[di].piece[0] == p ? 0 : 1].push_back(id);
            }
        }
    }

    // ---------------------------------------------------------------- switches

    // The station whose track is nearest to a track node, along the pieces: to the nearest point
    // of its area, not to the first piece it has a part of (a stretch of one 15 km piece, the
    // station's area at its far end, is no reason to name a switch at its near end after it).
    StationId nearest_station(const std::uint32_t from) const {
        using At = std::pair<double, std::uint32_t>;
        std::priority_queue<At, std::vector<At>, std::greater<>> queue;
        std::map<std::uint32_t, double> best{{from, 0.0}};
        queue.push({0.0, from});
        StationId found = StationId::none;
        double found_at = 30000.0;
        while (!queue.empty()) {
            const auto [dist, node] = queue.top();
            queue.pop();
            if (dist >= found_at) break;
            if (dist > best[node]) continue;
            const auto& n = t.nodes[node];
            for (std::uint8_t k = 0; k < n.count && k < 3; ++k) {
                const auto p = n.pieces[k];
                if (p == no_piece || p >= t.pieces.size()) continue;
                const auto& piece = t.pieces[p];
                const bool from_a = piece.a == node;
                for (const auto& c : claims[p]) {
                    const double d = dist + std::max(0.0, from_a ? c.lo : piece.length - c.hi);
                    if (d < found_at || (d == found_at && c.station < found)) {
                        found = c.station;
                        found_at = d;
                    }
                }
                const auto other = from_a ? piece.b : piece.a;
                const double next = dist + piece.length;
                if (next >= found_at) continue;
                if (const auto it = best.find(other); it == best.end() || next < it->second) {
                    best[other] = next;
                    queue.push({next, other});
                }
            }
        }
        return found;
    }

    [[nodiscard]] std::uint32_t leg_edge(const Leg& leg) const { return leg.ok() ? first_last[leg.piece][leg.end] : no_edge; }

    void switches() {
        struct Made {
            std::uint32_t track_node;
            StationId station;
            double at;
        };
        std::vector<Made> made;
        for (std::uint32_t v = 0; v < t.nodes.size(); ++v) {
            if (!is_switch[v] || node_of[v] == none32) continue;
            if (!works_switch[v].empty()) {
                is_switch[v] = false; // no console's: a fork of plain track
                ++report.works_switches;
                continue;
            }
            const auto stem = leg_edge(legs[v][0]), plus = leg_edge(legs[v][1]), minus = leg_edge(legs[v][2]);
            if (stem == no_edge || plus == no_edge || minus == no_edge || stem == plus || stem == minus || plus == minus) {
                ++report.bad_junctions;
                is_switch[v] = false;
                continue;
            }
            // Its station: the one its stem lies in, else a branch's, else the nearest.
            StationId station = StationId::none;
            for (const auto& leg : legs[v]) {
                if (station != StationId::none) break;
                station = leg_station(leg);
            }
            // A junction out on the line (line_junction): the runs of blocks are joined through it
            // like through a switch outside every area (stretches()); it stays its park's station's.
            if (station != StationId::none && line_junction(v)) {
                ++report.switches_off_station;
                stray_switches.insert(node_of[v]);
            }
            if (station == StationId::none) {
                station = nearest_station(v);
                if (station != StationId::none) {
                    ++report.switches_off_station;
                    stray_switches.insert(node_of[v]);
                }
            }
            if (station == StationId::none) {
                // No station within reach: a point of the track with no switch to throw.
                ++report.bad_junctions;
                is_switch[v] = false;
                continue;
            }
            made.push_back({v, station, potential[v]});
        }
        // The numbers: the diagrams' where given; else by the CIS rule, odd from the even end
        // toward the station's axis, even from the other end.
        std::map<std::uint32_t, std::string> number;
        for (std::size_t si = 0; si < in.stations.size(); ++si) {
            const auto id = static_cast<StationId>(si);
            const auto it = names.stations.find(rs.stations[derived[si]].key);
            const RouteNames::Station* given = it == names.stations.end() || it->second.switches.empty() ? nullptr : &it->second;
            std::vector<const Made*> own;
            for (const auto& m : made)
                if (m.station == id) own.push_back(&m);
            if (own.empty()) continue;
            std::set<std::string> used;
            if (given) {
                for (const auto* m : own) {
                    const auto found = given->switches.find(t.nodes[m->track_node].tdb);
                    if (found != given->switches.end() && used.insert(found->second).second) number[m->track_node] = found->second;
                }
                for (const auto* m : own)
                    if (!number.contains(m->track_node)) {
                        number[m->track_node] = "с" + std::to_string(t.nodes[m->track_node].tdb);
                        ++report.switches_unnumbered;
                    }
                continue;
            }
            double lo = 1e300, hi = -1e300;
            for (const auto* m : own) {
                lo = std::min(lo, m->at);
                hi = std::max(hi, m->at);
            }
            const double axis = (lo + hi) / 2;
            std::vector<const Made*> left, right;
            for (const auto* m : own) (m->at < axis ? left : right).push_back(m);
            std::sort(left.begin(), left.end(), [](const Made* a, const Made* b) { return std::tie(a->at, a->track_node) < std::tie(b->at, b->track_node); });
            std::sort(right.begin(), right.end(), [](const Made* a, const Made* b) { return std::tie(b->at, a->track_node) < std::tie(a->at, b->track_node); });
            int odd = 1, even = 2;
            for (const auto* m : left) {
                number[m->track_node] = std::to_string(odd);
                odd += 2;
            }
            for (const auto* m : right) {
                number[m->track_node] = std::to_string(even);
                even += 2;
            }
        }
        for (const auto& m : made) {
            const auto v = m.track_node;
            Switch sw;
            sw.number = number[v];
            sw.key = in.stations[ix(m.station)].name + ":" + sw.number;
            sw.node = node_of[v];
            sw.stem = leg_edge(legs[v][0]);
            sw.plus = leg_edge(legs[v][1]);
            sw.minus = leg_edge(legs[v][2]);
            sw.station = m.station;
            sw.trap = t.nodes[v].trap != 0;
            sw.straight_minus = t.nodes[v].trap == 2;
            sw.gentle = t.nodes[v].gentle;
            if (sw.trap) ++report.traps;
            const auto id = static_cast<SwitchId>(in.switches.size());
            in.nodes[sw.node].sw = id;
            auto& p = protos[switch_proto(v)];
            p.station = m.station;
            p.name = sw.number + "СП";
            in.stations[ix(m.station)].switches.push_back(id);
            binding.switch_junction.push_back(t.nodes[v].tdb);
            binding.switch_ways.push_back({t.pieces[legs[v][1].piece].tdb, t.pieces[legs[v][2].piece].tdb});
            in.switches.push_back(std::move(sw));
        }
        // A junction that got no switch: its ways' parts are plain track.
        for (std::uint32_t v = 0; v < t.nodes.size(); ++v) {
            const auto pi = proto_of_switch[v];
            if (pi == none32 || is_switch[v]) continue;
            auto& p = protos[pi];
            p.kind = SectionKind::track;
            p.name = "К" + std::to_string(t.nodes[v].tdb);
            for (const auto& leg : legs[v])
                if (leg.ok() && p.station == StationId::none) p.station = station_at(leg.piece, leg.end == 0 ? 0.0 : t.pieces[leg.piece].length);
            if (p.station == StationId::none) p.kind = SectionKind::block;
            if (p.kind == SectionKind::block) p.access = works_switch[v];
        }
    }

    // ---------------------------------------------------------------- diamonds

    // Each diamond crossing: its spans' edges on both tracks (build_pieces cut the tracks at their
    // ends), for the interlocking to let one route at a time over it (Infrastructure::crossings). The
    // sections stay as they are: joining a diamond's switches' sections would join a scissors
    // crossover's four and a throat of slips into one, and take the parallel ways away.
    void diamonds() {
        if (!opt.diamonds) return;
        for (std::uint32_t di = 0; di < t.diamonds.size(); ++di) {
            const auto& sides = diamond_edges[di];
            if (sides[0].empty() || sides[1].empty()) {
                ++report.diamonds_left_out;
                continue;
            }
            Crossing c;
            c.sides = sides;
            in.crossings.push_back(std::move(c));
            ++report.diamonds;
        }
    }

    // ---------------------------------------------------------------- joints that do not clear

    // The joints that stand nearer to a switch than its two ways are clear of one another (Infrastructure::tight).
    // Only those with a signal: a train stops there. A joint of the builder's own is an assumption already of where
    // the ways clear (fouling_m), and in the middle of a short piece.
    void tight() {
        constexpr double reach = 150.0;
        using Point = std::array<double, 2>;
        std::map<std::uint32_t, std::string> masts; // by node
        for (const auto& g : in.signals)
            if (!g.als_only) masts[g.node] += (masts.contains(g.node) ? "/" : "") + g.name;
        // The ways on from a leg of a switch, from its far end.
        const auto onward = [&](const Leg& leg) {
            std::vector<Leg> on;
            const auto& piece = t.pieces[leg.piece];
            const auto v = leg.end == 0 ? piece.b : piece.a;
            if (!is_switch[v]) return on;
            const auto& own = legs[v];
            if (own[0].piece == leg.piece && own[0].end != leg.end) on = {own[1], own[2]};
            else on = {own[0]};
            return on;
        };
        struct Step {
            Leg leg;
            double from = 0.0;             // its beginning, from the switch
            std::vector<std::size_t> open; // the joints passed on the way to it, in the report
        };
        for (std::size_t w = 0; w < in.switches.size(); ++w) {
            const auto v = node_track[in.switches[w].node];
            if (v == none32 || legs[v][1].piece == legs[v][2].piece) continue;
            for (const int k : {1, 2}) {
                // The other way, and all it runs on to.
                std::vector<std::pair<Point, Point>> lines;
                std::vector<Step> steps{{legs[v][3 - k], 0.0, {}}};
                std::set<std::pair<std::uint32_t, int>> seen;
                while (!steps.empty()) {
                    const auto [leg, from, _] = steps.back();
                    steps.pop_back();
                    if (leg.piece == legs[v][k].piece || !seen.insert({leg.piece, leg.end}).second) continue;
                    const auto& piece = t.pieces[leg.piece];
                    for (std::size_t i = 1; i < piece.line.size() && i < piece.offsets.size(); ++i)
                        if (from + (leg.end == 0 ? piece.offsets[i - 1] : piece.length - piece.offsets[i]) <= reach) lines.emplace_back(piece.line[i - 1], piece.line[i]);
                    if (from + piece.length <= reach)
                        for (const auto& on : onward(leg)) steps.push_back({on, from + piece.length, {}});
                }
                const auto fouls = [&](const Point& q) {
                    return std::any_of(lines.begin(), lines.end(), [&](const auto& l) {
                        const double ux = l.second[0] - l.first[0], uz = l.second[1] - l.first[1], qx = q[0] - l.first[0], qz = q[1] - l.first[1];
                        const double whole = ux * ux + uz * uz;
                        const double s = whole > 0.0 ? std::clamp((qx * ux + qz * uz) / whole, 0.0, 1.0) : 0.0;
                        return std::hypot(qx - s * ux, qz - s * uz) < opt.spacing_m;
                    });
                };
                // This way, metre by metre, to where it clears.
                steps = {{legs[v][k], 0.0, {}}};
                seen.clear();
                while (!steps.empty()) {
                    auto [leg, from, open] = std::move(steps.back());
                    steps.pop_back();
                    if (!seen.insert({leg.piece, leg.end}).second) continue;
                    const auto& piece = t.pieces[leg.piece];
                    const auto spans = binding.pieces.find(piece.tdb);
                    if (piece.line.size() < 2 || spans == binding.pieces.end() || spans->second.empty()) continue;
                    bool clear = false;
                    const std::size_t n = spans->second.size();
                    for (std::size_t i = 0; i < n && !clear; ++i) {
                        const auto& span = spans->second[leg.end == 0 ? i : n - 1 - i];
                        const double begin = leg.end == 0 ? span.from : piece.length - span.to, end = leg.end == 0 ? span.to : piece.length - span.from;
                        const auto& e = in.edges[span.edge];
                        const int dir = (leg.end == 0) == span.forward ? +1 : -1;
                        const auto section = e.section;
                        const auto mast = masts.find(dir > 0 ? e.a : e.b);
                        bool past = false; // the joint before this edge is one of them, once something of the edge fouls
                        for (double d = begin; d < end && from + d < reach; d += 1.0) {
                            if (!fouls(t.point(leg.piece, leg.end == 0 ? d : piece.length - d))) {
                                clear = true;
                                for (const auto j : open) report.tight_joints[j].clear_m = from + d;
                                break;
                            }
                            if (past || d == begin || mast == masts.end() || section == in.switches[w].section) continue;
                            past = true;
                            RouteReport::TightJoint j;
                            j.sw = static_cast<SwitchId>(w);
                            j.minus = k == 2;
                            j.section = section;
                            j.joint_m = from + begin;
                            j.clear_m = reach;
                            j.signals = mast->second;
                            j.taken = opt.tight && (opt.tight_tracks || in.sections[ix(section)].kind == SectionKind::switch_area);
                            open.push_back(report.tight_joints.size());
                            if (j.taken) in.tight.push_back({j.sw, j.minus, section, span.edge, static_cast<std::int8_t>(dir)});
                            report.tight_joints.push_back(std::move(j));
                        }
                        clear = clear || from + end >= reach;
                    }
                    if (clear) continue;
                    for (const auto& on : onward(leg)) steps.push_back({on, from + piece.length, open});
                }
            }
        }
    }

    // ---------------------------------------------------------------- sections

    std::vector<SectionId> section_of_proto;

    void sections() {
        // A name twice at a station: the longest keeps it (a track before a throat's part), the rest are numbered.
        std::map<std::pair<StationId, std::string>, std::vector<std::uint32_t>> by_name;
        for (std::uint32_t i = 0; i < protos.size(); ++i) {
            const auto& p = protos[i];
            if (p.edges.empty() || p.kind == SectionKind::block || p.station == StationId::none) continue;
            by_name[{p.station, p.name}].push_back(i);
        }
        for (auto& [key, list] : by_name) {
            if (list.size() < 2) continue;
            std::stable_sort(list.begin(), list.end(), [&](const std::uint32_t a, const std::uint32_t b) {
                return std::tie(protos[a].plain, protos[b].length, protos[a].tdb, protos[a].at) <
                       std::tie(protos[b].plain, protos[a].length, protos[b].tdb, protos[b].at);
            });
            for (std::size_t n = 1; n < list.size(); ++n) {
                auto& p = protos[list[n]];
                p.name += "(" + std::to_string(n + 1) + ")";
                p.track.clear(); // the track's own section is the longest
            }
        }
        // The author's names; several sections under one name become one.
        for (std::size_t si = 0; si < in.stations.size(); ++si) {
            const auto it = names.stations.find(rs.stations[derived[si]].key);
            if (it == names.stations.end()) continue;
            const auto id = static_cast<StationId>(si);
            for (const auto& [mine, theirs] : it->second.sections) {
                bool found = false;
                for (auto& p : protos)
                    if (p.station == id && p.kind != SectionKind::block && !p.edges.empty() && p.name == mine) {
                        p.name = theirs;
                        found = true;
                    }
                if (found) ++report.renames_applied;
                else {
                    ++report.renames_lost;
                    note(trf("station «%s»: the name of section «%s» is not applied: the station has no such section now",
                             in.stations[si].name.c_str(), mine.c_str()));
                }
            }
        }
        std::map<std::pair<StationId, std::string>, std::uint32_t> first_named;
        for (std::uint32_t i = 0; i < protos.size(); ++i) {
            auto& p = protos[i];
            if (p.edges.empty() || p.kind == SectionKind::block || p.station == StationId::none) continue;
            const auto [it, fresh] = first_named.emplace(std::pair{p.station, p.name}, i);
            if (fresh) continue;
            auto& into = protos[it->second];
            into.edges.insert(into.edges.end(), p.edges.begin(), p.edges.end());
            into.length += p.length;
            if (p.kind == SectionKind::switch_area) into.kind = SectionKind::switch_area;
            into.plain = into.plain && p.plain;
            p.merged_into = it->second;
            p.edges.clear();
        }
        for (auto& e : edge_proto)
            if (protos[e].merged_into != none32) e = protos[e].merged_into;
        // Two switches' sections made one so take the part with no switch between them along (the nodes do not
        // know their edges yet: finish()).
        std::vector<std::vector<std::uint32_t>> edges_at(in.nodes.size());
        for (std::uint32_t e = 0; e < in.edges.size(); ++e)
            for (const auto node : {in.edges[e].a, in.edges[e].b}) edges_at[node].push_back(e);
        for (std::uint32_t i = 0; i < protos.size(); ++i) {
            if (!protos[i].plain || protos[i].edges.empty()) continue;
            std::vector<std::uint32_t> sides;
            for (const auto e : protos[i].edges)
                for (const auto node : {in.edges[e].a, in.edges[e].b})
                    for (const auto other : edges_at[node])
                        if (edge_proto[other] != i) sides.push_back(edge_proto[other]);
            if (sides.size() != 2 || sides[0] != sides[1] || protos[sides[0]].kind != SectionKind::switch_area) continue;
            auto& into = protos[sides[0]];
            into.edges.insert(into.edges.end(), protos[i].edges.begin(), protos[i].edges.end());
            into.length += protos[i].length;
            for (const auto e : protos[i].edges) edge_proto[e] = sides[0];
            protos[i].merged_into = sides[0];
            protos[i].edges.clear();
        }
        // The sections, in the order of their first edges.
        section_of_proto.assign(protos.size(), SectionId::none);
        for (std::uint32_t e = 0; e < in.edges.size(); ++e) {
            const auto pi = edge_proto[e];
            if (section_of_proto[pi] == SectionId::none) {
                const auto& p = protos[pi];
                Section s;
                s.name = p.name;
                s.kind = p.kind;
                s.station = p.station;
                s.track = p.track;
                s.access = p.access;
                if (p.station != StationId::none && p.kind != SectionKind::block) s.key = in.stations[ix(p.station)].name + ":" + p.name;
                section_of_proto[pi] = static_cast<SectionId>(in.sections.size());
                in.sections.push_back(std::move(s));
            }
            const auto id = section_of_proto[pi];
            in.edges[e].section = id;
            in.sections[ix(id)].edges.push_back(e);
        }
        for (std::size_t i = 0; i < in.sections.size(); ++i) {
            const auto& s = in.sections[i];
            const auto id = static_cast<SectionId>(i);
            if (s.kind == SectionKind::block || s.station == StationId::none) continue;
            in.stations[ix(s.station)].sections.push_back(id);
            if (s.kind == SectionKind::track) ++report.track_sections;
            else if (s.kind == SectionKind::switch_area) ++report.switch_sections;
        }
        // A station's tracks, in the derivation's order: each its own section.
        for (std::size_t si = 0; si < in.stations.size(); ++si)
            for (const auto& tr : rs.stations[derived[si]].tracks)
                for (const auto id : in.stations[si].sections)
                    if (in.sections[ix(id)].track == tr.number) {
                        in.stations[si].tracks.push_back(Track{tr.number, id});
                        break;
                    }
        // The switches' sections: the stem's, and a branch's where the joint is at the point itself.
        for (std::size_t i = 0; i < in.switches.size(); ++i) {
            auto& sw = in.switches[i];
            const auto id = static_cast<SwitchId>(i);
            sw.section = in.edges[sw.stem].section;
            in.sections[ix(sw.section)].switches.push_back(id);
            for (const auto e : {sw.plus, sw.minus}) {
                const auto other = in.edges[e].section;
                auto& sec = in.sections[ix(other)];
                if (other != sw.section && std::find(sec.switches.begin(), sec.switches.end(), id) == sec.switches.end()) {
                    sec.switches.push_back(id);
                    if (sec.kind == SectionKind::track) sec.kind = SectionKind::switch_area;
                }
            }
        }
        for (const auto& s : in.sections)
            if (s.plain()) {
                ++report.plain_sections;
                --report.switch_sections;
            }
        for (auto& n : in.nodes) n.station = StationId::none;
        for (const auto& e : in.edges) {
            const auto station = in.sections[ix(e.section)].station;
            if (station == StationId::none) continue;
            for (const auto node : {e.a, e.b})
                if (in.nodes[node].station == StationId::none) in.nodes[node].station = station;
        }
    }

    // ---------------------------------------------------------------- signals

    struct Standing {
        std::uint32_t node;
        std::uint32_t piece;
        std::uint32_t signal; // the track's
    };

    std::map<std::uint64_t, SignalId> signal_by_place;
    std::set<SignalId> yellow_green; // the masts that light both (RouteTrack::Signal::yellow_green)

    void signals() {
        std::vector<Standing> standing;
        for (std::uint32_t p = 0; p < t.pieces.size(); ++p) {
            if (first_last[p][0] == no_edge) continue;
            for (const auto si : end_signals[p][0]) standing.push_back({node_of[t.pieces[p].a], p, si});
            for (const auto& j : joints[p])
                for (const auto si : j.signals) standing.push_back({j.node, p, si});
            for (const auto si : end_signals[p][1]) standing.push_back({node_of[t.pieces[p].b], p, si});
        }
        const auto dir_of = [&](const Standing& st) { return t.signals[st.signal].dir * way[st.piece] >= 0 ? +1 : -1; };
        const auto place_of = [&](const Standing& st) { return static_cast<std::uint64_t>(st.node) * 2 + (dir_of(st) > 0 ? 1 : 0); };
        // Two the same way at one joint: the weightier stays (the first of two alike).
        std::map<std::uint64_t, std::size_t> best;
        for (std::size_t i = 0; i < standing.size(); ++i) {
            const auto [it, fresh] = best.emplace(place_of(standing[i]), i);
            if (fresh) continue;
            ++report.signals_doubled;
            if (rank(*kind_of(t.signals[standing[i].signal].function)) > rank(*kind_of(t.signals[standing[it->second].signal].function))) it->second = i;
        }
        std::set<std::string> used;
        for (std::size_t i = 0; i < standing.size(); ++i) {
            const auto& st = standing[i];
            if (best[place_of(st)] != i) continue;
            const auto& src = t.signals[st.signal];
            Signal s;
            s.name = src.name;
            s.node = st.node;
            s.dir = static_cast<std::int8_t>(dir_of(st));
            s.kind = *kind_of(src.function);
            s.wrong_track = src.wrong_track;
            s.lenses = src.lenses;
            // Its station: an entry's is the one it leads into; another's, the one whose track it ends.
            const auto station_of = [&](const std::uint32_t e) {
                if (e == no_edge) return StationId::none;
                const auto& sec = in.sections[ix(in.edges[e].section)];
                return sec.kind == SectionKind::block ? StationId::none : sec.station;
            };
            const auto ahead = station_of(in.out(s.node, s.dir)[0]);
            const auto behind = station_of(in.out(s.node, -s.dir)[0]);
            s.station = s.kind == SignalKind::entry ? (ahead != StationId::none ? ahead : behind) : (behind != StationId::none ? behind : ahead);
            if (s.station != StationId::none) {
                const auto base = s.name;
                s.key = in.stations[ix(s.station)].name + ":" + s.name;
                bool renamed = false;
                for (int n = 2; !used.insert(s.key).second; ++n) {
                    s.name = base + "(" + std::to_string(n) + ")";
                    s.key = in.stations[ix(s.station)].name + ":" + s.name;
                    renamed = true;
                }
                if (renamed) ++report.renamed_signals;
            }
            signal_by_place.emplace(place_of(st), static_cast<SignalId>(in.signals.size()));
            if (src.yellow_green) yellow_green.insert(static_cast<SignalId>(in.signals.size()));
            in.signals.push_back(std::move(s));
            binding.signal_items.push_back(src.items);
        }
        for (std::size_t i = 0; i < in.signals.size(); ++i) {
            const auto& s = in.signals[i];
            if (s.station != StationId::none) in.stations[ix(s.station)].signals.push_back(static_cast<SignalId>(i));
            else if (s.kind != SignalKind::block && s.kind != SignalKind::entry) ++report.signals_off_station;
        }
    }

    // ---------------------------------------------------------------- stretches

    [[nodiscard]] bool is_block(const std::uint32_t e) const { return e != no_edge && in.sections[ix(in.edges[e].section)].kind == SectionKind::block; }

    // The one edge leaving a plain node a way; no_edge at a switch, an end, a turn of the direction.
    [[nodiscard]] std::uint32_t onward(const std::uint32_t node, const int dir) const {
        const auto& n = in.nodes[node];
        if (n.sw != SwitchId::none) return no_edge;
        const auto* out = in.out(node, dir);
        const auto* back = in.out(node, -dir);
        if (out[0] == no_edge || out[1] != no_edge || back[1] != no_edge) return no_edge;
        return out[0];
    }

    void stretches() {
        std::vector<bool> done(in.edges.size(), false);
        struct Chain {
            std::vector<std::uint32_t> edges; // the odd way
            StationId a = StationId::none, b = StationId::none;
            std::uint32_t node_a = 0, node_b = 0;
            bool open_a = false, open_b = false; // it ends at a station's track there (not at a switch or an end)
            bool stray_a = false, stray_b = false; // at a switch outside every area, or its section
        };
        // The sections round the switches outside every area.
        std::set<SectionId> stray_sections;
        for (const auto v : stray_switches)
            for (const auto* ways : {in.nodes[v].odd, in.nodes[v].even})
                for (int k = 0; k < 2; ++k)
                    if (ways[k] != no_edge) stray_sections.insert(in.edges[ways[k]].section);
        std::vector<Chain> chains;
        for (std::uint32_t e0 = 0; e0 < in.edges.size(); ++e0) {
            if (done[e0] || !is_block(e0) || !in.sections[ix(in.edges[e0].section)].access.empty()) continue;
            Chain c;
            c.edges.push_back(e0);
            done[e0] = true;
            for (const int dir : {+1, -1}) {
                auto at = in.far_node(dir > 0 ? c.edges.back() : c.edges.front(), dir);
                for (int guard = 0; guard < 100000; ++guard) {
                    const auto next = onward(at, dir);
                    if (next == no_edge) break;
                    if (!is_block(next)) {
                        const auto station = in.sections[ix(in.edges[next].section)].station;
                        (dir > 0 ? c.b : c.a) = station;
                        (dir > 0 ? c.open_b : c.open_a) = true;
                        (dir > 0 ? c.stray_b : c.stray_a) = stray_sections.contains(in.edges[next].section);
                        break;
                    }
                    if (done[next]) break;
                    done[next] = true;
                    if (dir > 0) c.edges.push_back(next);
                    else c.edges.insert(c.edges.begin(), next);
                    at = in.far_node(next, dir);
                }
                (dir > 0 ? c.node_b : c.node_a) = at;
                if (stray_switches.contains(at)) (dir > 0 ? c.stray_b : c.stray_a) = true;
                // A switch of a station where it ends: that station's side.
                auto& side = dir > 0 ? c.b : c.a;
                if (side == StationId::none && in.nodes[at].sw != SwitchId::none) side = in.switches[ix(in.nodes[at].sw)].station;
            }
            chains.push_back(std::move(c));
        }
        // The chains between the same two stations are one stretch's tracks. A chain with no train
        // signal of its own from a switch outside every area back to that switch's station, or to
        // another such switch, is a yard's track the route's data names no station for (testers
        // 2026-12-20 on a newer Uspensk: «Перегон Успенская — Успенская» of 33 tracks, a new yard
        // 6 km past the station's last track), no stretch. One on to another station or to the
        // line's end stays: a line with a junction out on it, a siding off it.
        const auto signalled = [&](const Chain& c) {
            const auto at = [&](const std::uint32_t node) {
                for (const int dir : {+1, -1})
                    if (const auto it = signal_by_place.find(static_cast<std::uint64_t>(node) * 2 + (dir > 0 ? 1 : 0)); it != signal_by_place.end())
                        if (in.signals[ix(it->second)].kind != SignalKind::shunt) return true;
                return false;
            };
            if (at(c.node_a) || at(c.node_b)) return true;
            for (const auto e : c.edges)
                if (at(in.edges[e].a) || at(in.edges[e].b)) return true;
            return false;
        };
        // A run of blocks into switches outside every area (a crossover out on the line, a junction
        // the route's data names no place for) goes on through them the straight way where the run
        // past them, or the one before, would lead back to the station they were given to: the line
        // past them is the same stretch («Ямполь — Ямполь» 3 blocks to a crossover 3.6 km out, then
        // «Неплюево — Ямполь» 4 more, is «Неплюево — Ямполь» of 7).
        {
            std::vector<std::uint32_t> chain_of(in.edges.size(), none32);
            for (std::size_t i = 0; i < chains.size(); ++i)
                for (const auto e : chains[i].edges) chain_of[e] = static_cast<std::uint32_t>(i);
            // The first block edge past such switches the straight way, odd-wise from a chain's end.
            const auto past = [&](std::uint32_t at, std::uint32_t came) -> std::uint32_t {
                for (int guard = 0; guard < 64; ++guard) {
                    std::uint32_t next = no_edge;
                    if (const auto sw = in.nodes[at].sw; sw != SwitchId::none) {
                        if (!stray_switches.contains(at)) return no_edge;
                        const auto& s = in.switches[ix(sw)];
                        next = came == s.stem ? s.plus : came == s.plus ? s.stem : no_edge;
                        const auto* out = in.out(at, +1);
                        if (next == no_edge || (out[0] != next && out[1] != next)) return no_edge;
                    } else {
                        next = onward(at, +1);
                    }
                    if (next == no_edge) return no_edge;
                    if (is_block(next)) return next;
                    if (!stray_sections.contains(in.edges[next].section)) return no_edge;
                    came = next;
                    at = in.far_node(next, +1);
                }
                return no_edge;
            };
            std::vector<bool> joined(chains.size(), false);
            for (std::size_t i = 0; i < chains.size(); ++i) {
                if (joined[i]) continue;
                for (int guard = 0; guard < 16; ++guard) {
                    auto& c = chains[i];
                    if (!c.stray_b) break;
                    const auto next = past(c.node_b, c.edges.back());
                    if (next == no_edge) break;
                    const auto j = chain_of[next];
                    if (j == none32 || j == i || joined[j] || chains[j].edges.front() != next) break;
                    auto& d = chains[j];
                    if ((c.a != c.b && d.a != d.b) || !signalled(c) || !signalled(d)) break;
                    c.edges.insert(c.edges.end(), d.edges.begin(), d.edges.end());
                    c.b = d.b;
                    c.node_b = d.node_b;
                    c.open_b = d.open_b;
                    c.stray_b = d.stray_b;
                    joined[j] = true;
                    ++report.chains_joined;
                }
            }
            for (std::size_t i = chains.size(); i-- > 0;)
                if (joined[i]) chains.erase(chains.begin() + static_cast<std::ptrdiff_t>(i));
        }
        std::map<std::pair<StationId, StationId>, std::vector<std::size_t>> groups;
        for (std::size_t i = 0; i < chains.size(); ++i) {
            const auto& c = chains[i];
            if (c.a == StationId::none && c.b == StationId::none) continue;
            if ((c.stray_a || c.stray_b) && (c.a == c.b || (c.stray_a && c.stray_b)) && !signalled(c)) {
                ++report.chains_stray;
                continue;
            }
            // No stretch runs from a place back to itself. A run that still does by switches outside
            // every area at one end leads off there to a point the route names no place for: the
            // line's end to the consoles. One so at both ends, or at neither, is a loop: no stretch.
            auto ends = std::pair{c.a, c.b};
            if (ends.first == ends.second) {
                if (c.stray_a == c.stray_b) {
                    ++report.chains_looped;
                    continue;
                }
                (c.stray_a ? ends.first : ends.second) = StationId::none;
            }
            groups[ends].push_back(i);
        }
        const auto station_name = [&](const StationId id) { return id == StationId::none ? std::string("конец линии") : in.stations[ix(id)].name; };
        std::set<std::string> block_keys;
        for (auto& [ends, members] : groups) {
            const auto stretch_id = static_cast<StretchId>(in.stretches.size());
            Stretch st;
            st.a = ends.first;
            st.b = ends.second;
            st.name = station_name(st.a) + " — " + station_name(st.b);
            // Each chain's way by default: its block signals' with a name, else the entries it leads
            // to (an end where every track's entry faces the same way, a block post's, says nothing
            // while the other end tells them apart), else the track's number in its signals' names
            // («IН», «IIЧ», «8-II»: an odd number runs the odd way).
            struct Way {
                std::size_t chain;
                int dir;
            };
            const auto entry = [&](const std::uint32_t node, const int dir) {
                const auto it = signal_by_place.find(static_cast<std::uint64_t>(node) * 2 + (dir > 0 ? 1 : 0));
                if (it == signal_by_place.end()) return 0;
                const auto& s = in.signals[ix(it->second)];
                return s.kind == SignalKind::entry ? (s.wrong_track ? -dir : dir) : 0;
            };
            bool same_a = members.size() > 1, same_b = members.size() > 1;
            for (const auto ci : members) {
                same_a = same_a && entry(chains[ci].node_a, -1) == entry(chains[members[0]].node_a, -1);
                same_b = same_b && entry(chains[ci].node_b, +1) == entry(chains[members[0]].node_b, +1);
            }
            if (same_a && same_b) same_a = same_b = false;
            // A track's number in a signal's name: +1 odd, -1 even, 0 none.
            const auto numeral = [](const std::string& name) {
                const auto roman = [](const std::string_view r) {
                    static const char* const numbers[] = {"I", "II", "III", "IV", "V", "VI"};
                    for (int i = 0; i < 6; ++i)
                        if (r == numbers[i]) return i + 1;
                    return 0;
                };
                std::size_t n = 0;
                while (n < name.size() && (name[n] == 'I' || name[n] == 'V')) ++n;
                if (n > 0 && (name.compare(n, std::string::npos, "Н") == 0 || name.compare(n, std::string::npos, "Ч") == 0))
                    if (const int v = roman(std::string_view(name).substr(0, n))) return v % 2 ? +1 : -1;
                if (const auto dash = name.rfind('-'); dash != std::string::npos)
                    if (const int v = roman(std::string_view(name).substr(dash + 1))) return v % 2 ? +1 : -1;
                return 0;
            };
            std::vector<Way> ways;
            for (const auto ci : members) {
                const auto& c = chains[ci];
                int votes = 0;
                for (std::size_t i = 0; i + 1 < c.edges.size(); ++i) {
                    const auto joint = in.edges[c.edges[i]].b;
                    for (const int dir : {+1, -1})
                        if (const auto it = signal_by_place.find(static_cast<std::uint64_t>(joint) * 2 + (dir > 0 ? 1 : 0)); it != signal_by_place.end())
                            if (in.signals[ix(it->second)].kind == SignalKind::block) votes += dir;
                }
                if (votes == 0) votes = (same_b ? 0 : entry(c.node_b, +1)) + (same_a ? 0 : entry(c.node_a, -1));
                if (votes == 0) {
                    const auto named = [&](const std::uint32_t node) {
                        int v = 0;
                        for (const int dir : {+1, -1})
                            if (const auto it = signal_by_place.find(static_cast<std::uint64_t>(node) * 2 + (dir > 0 ? 1 : 0)); it != signal_by_place.end())
                                v += numeral(in.signals[ix(it->second)].name);
                        return v;
                    };
                    votes = named(c.node_a) + named(c.node_b);
                    for (std::size_t i = 0; i + 1 < c.edges.size(); ++i) votes += named(in.edges[c.edges[i]].b);
                }
                ways.push_back({ci, votes < 0 ? -1 : +1});
            }
            std::stable_sort(ways.begin(), ways.end(), [](const Way& a, const Way& b) { return a.dir > b.dir; });
            // «I» the first odd one, «II» the first even one, then «III», «IV»…
            static const char* const roman[] = {"I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X", "XI", "XII"};
            std::vector<std::string> track_names(ways.size());
            {
                bool odd_named = false, even_named = false;
                int next = 2;
                for (std::size_t i = 0; i < ways.size(); ++i) {
                    if (ways[i].dir > 0 && !odd_named) {
                        track_names[i] = "I";
                        odd_named = true;
                    } else if (ways[i].dir < 0 && !even_named) {
                        track_names[i] = "II";
                        even_named = true;
                    } else {
                        track_names[i] = next < 12 ? roman[next] : std::to_string(next + 1);
                        ++next;
                    }
                }
            }
            for (std::size_t wi = 0; wi < ways.size(); ++wi) {
                const auto& c = chains[ways[wi].chain];
                const auto track_index = static_cast<std::uint8_t>(st.tracks.size());
                StretchTrack tr;
                tr.name = track_names[wi];
                tr.normal_dir = static_cast<std::int8_t>(ways[wi].dir);
                // Its blocks: the chain's sections in order.
                std::vector<SectionId> blocks;
                for (const auto e : c.edges)
                    if (blocks.empty() || blocks.back() != in.edges[e].section) blocks.push_back(in.edges[e].section);
                const auto n = blocks.size();
                // The name a station's diagram gives the stubs past its border: the entry signal's there.
                const auto base = [&](const std::uint32_t node, const std::uint32_t edge) {
                    std::string best;
                    for (const int dir : {+1, -1}) {
                        const auto it = signal_by_place.find(static_cast<std::uint64_t>(node) * 2 + (dir > 0 ? 1 : 0));
                        if (it == signal_by_place.end()) continue;
                        const auto& s = in.signals[ix(it->second)];
                        if (s.kind == SignalKind::entry && (best.empty() || !s.wrong_track)) best = s.name;
                    }
                    return best.empty() ? "К" + std::to_string(t.pieces[edge_piece[edge]].tdb) : best;
                };
                const std::string base_a = st.a != StationId::none ? base(c.node_a, c.edges.front()) : std::string();
                const std::string base_b = st.b != StationId::none ? base(c.node_b, c.edges.back()) : std::string();
                if (st.a != StationId::none && c.open_a && signal_by_place.find(static_cast<std::uint64_t>(c.node_a) * 2) == signal_by_place.end())
                    ++report.borders_unsignalled;
                if (st.b != StationId::none && c.open_b && signal_by_place.find(static_cast<std::uint64_t>(c.node_b) * 2 + 1) == signal_by_place.end())
                    ++report.borders_unsignalled;
                // Two next to each station are its diagram's stubs (the nearer station's where the
                // stretch is short); a block both diagrams draw answers to both names.
                const std::size_t own_a = st.a != StationId::none ? std::min<std::size_t>(2, st.b != StationId::none ? (n + 1) / 2 : n) : 0;
                const std::size_t own_b = st.b != StationId::none ? std::min<std::size_t>(2, n - own_a) : 0;
                for (std::size_t i = 0; i < n; ++i) {
                    auto& s = in.sections[ix(blocks[i])];
                    s.stretch = stretch_id;
                    s.stretch_track = track_index;
                    const std::size_t from_b = n - 1 - i;
                    const auto stub_name = [&](const std::string& stub_base, const std::size_t index) { return stub_base + "-" + std::to_string(index + 1); };
                    const auto stub_key = [&](const StationId station, const std::string& stub_base, const std::size_t index) {
                        return in.stations[ix(station)].name + ":" + stub_name(stub_base, index);
                    };
                    const bool a_owns = i < own_a, b_owns = !a_owns && from_b < own_b;
                    if (a_owns) {
                        s.station = st.a;
                        s.name = stub_name(base_a, i);
                        s.key = stub_key(st.a, base_a, i);
                    } else if (b_owns) {
                        s.station = st.b;
                        s.name = stub_name(base_b, from_b);
                        s.key = stub_key(st.b, base_b, from_b);
                    } else {
                        s.station = StationId::none;
                        s.name = tr.name + "/" + std::to_string(i + 1);
                        s.key = st.name + ":" + tr.name + ":" + std::to_string(i + 1);
                    }
                    {
                        const auto key = s.key, name = s.name;
                        for (int again = 2; !block_keys.insert(s.key).second; ++again) {
                            s.key = key + "(" + std::to_string(again) + ")";
                            s.name = name + "(" + std::to_string(again) + ")";
                        }
                    }
                    // A block the other station's diagram draws too answers to its name there.
                    if (st.a != StationId::none && i < 2 && !a_owns)
                        if (auto key = stub_key(st.a, base_a, i); block_keys.insert(key).second) s.also.push_back(std::move(key));
                    if (st.b != StationId::none && from_b < 2 && !b_owns)
                        if (auto key = stub_key(st.b, base_b, from_b); block_keys.insert(key).second) s.also.push_back(std::move(key));
                    if (s.station != StationId::none) in.stations[ix(s.station)].sections.push_back(blocks[i]);
                    ++report.block_sections;
                }
                // A signal each way at every joint between its blocks: the route's own, and the rest
                // made here (a block's border for trains running by the cab signal).
                for (std::size_t i = 0; i + 1 < n; ++i) {
                    std::uint32_t joint = none32;
                    for (const auto e : c.edges)
                        if (in.edges[e].section == blocks[i]) joint = in.edges[e].b;
                    for (const int dir : {+1, -1}) {
                        const auto place = static_cast<std::uint64_t>(joint) * 2 + (dir > 0 ? 1 : 0);
                        SignalId found = SignalId::none;
                        if (const auto it = signal_by_place.find(place); it != signal_by_place.end()) found = it->second;
                        if (found == SignalId::none) {
                            Signal s;
                            const auto number = std::to_string(dir > 0 ? 2 * i + 1 : 2 * (i + 1));
                            s.key = st.name + ":" + tr.name + ":" + (dir > 0 ? "н" : "ч") + number;
                            s.als_only = true;
                            s.node = joint;
                            s.dir = static_cast<std::int8_t>(dir);
                            s.kind = SignalKind::block;
                            s.lenses = "ЖЗК";
                            found = static_cast<SignalId>(in.signals.size());
                            in.signals.push_back(std::move(s));
                            binding.signal_items.emplace_back();
                            signal_by_place.emplace(place, found);
                            ++report.signals_made;
                        }
                        auto& s = in.signals[ix(found)];
                        s.stretch = stretch_id;
                        s.stretch_track = track_index;
                        tr.signals.push_back(found);
                    }
                }
                tr.sections = std::move(blocks);
                st.tracks.push_back(std::move(tr));
                ++report.stretch_tracks;
            }
            // The station's two stretches the consoles show, each way: one to another place before one
            // to the line's end; then the one with the most tracks.
            const auto side = [&](const StationId station, StretchId Station::* slot) {
                if (station == StationId::none) return;
                const auto rank = [&](const Stretch& x) { return x.a == StationId::none || x.b == StationId::none ? 0 : 1; };
                auto& current = in.stations[ix(station)].*slot;
                if (current == StretchId::none) {
                    current = stretch_id;
                    return;
                }
                const auto& now = in.stretches[ix(current)];
                if (std::pair{rank(now), now.tracks.size()} < std::pair{rank(st), st.tracks.size()}) current = stretch_id;
            };
            in.stretches.push_back(st);
            side(st.a, &Station::right);
            side(st.b, &Station::left);
        }
        // Two stations whose areas touch: no stretch between them.
        for (const auto& e : in.edges) {
            const auto& sec = in.sections[ix(e.section)];
            if (sec.kind == SectionKind::block || sec.station == StationId::none) continue;
            const auto next = onward(e.b, +1);
            if (next == no_edge) continue;
            const auto& other = in.sections[ix(in.edges[next].section)];
            if (other.kind != SectionKind::block && other.station != StationId::none && other.station != sec.station) ++report.borders_joined;
        }
    }

    // The keys nothing has given yet: blocks off every stretch, signals off every station.
    void loose_keys() {
        std::set<std::string> used;
        for (const auto& s : in.sections)
            if (!s.key.empty()) used.insert(s.key);
        for (std::size_t i = 0; i < in.sections.size(); ++i) {
            auto& s = in.sections[i];
            if (!s.key.empty()) continue;
            const auto e = s.edges.empty() ? no_edge : s.edges.front();
            const auto tdb = e == no_edge ? 0u : t.pieces[edge_piece[e]].tdb;
            if (s.name.empty()) s.name = "К" + std::to_string(tdb);
            const std::string base = "—:" + s.name;
            s.key = base;
            for (int n = 2; !used.insert(s.key).second; ++n) s.key = base + "(" + std::to_string(n) + ")";
        }
        used.clear();
        for (const auto& s : in.signals)
            if (!s.key.empty()) used.insert(s.key);
        for (auto& s : in.signals) {
            if (!s.key.empty()) continue;
            std::string base = "—:" + s.name;
            if (s.stretch != StretchId::none) base = in.stretches[ix(s.stretch)].name + ":" + in.stretches[ix(s.stretch)].tracks[s.stretch_track].name + ":" + s.name;
            s.key = base;
            for (int n = 2; !used.insert(s.key).second; ++n) s.key = base + "(" + std::to_string(n) + ")";
        }
    }

    // ---------------------------------------------------------------- open tracks

    // The tracks a station route of the database takes trains onto by a signal (StationTrack::received_from) and
    // that have no signal for trains at the far end, nor has another part of the same track («3» and «3ч»: the
    // route is the whole track's then, to the signal there).
    void open_tracks() {
        const auto whole = [](std::string number) {
            if (number.size() > 2 && (number.ends_with("н") || number.ends_with("ч"))) number.resize(number.size() - 2);
            return number;
        };
        std::map<std::pair<std::uint32_t, int>, bool> leaves; // a signal for trains at the node, that way
        for (const auto& s : in.signals)
            if (s.kind == SignalKind::exit || s.kind == SignalKind::route) leaves[{s.node, s.dir}] = true;
        std::set<std::pair<SectionId, int>> taken;
        for (std::size_t si = 0; si < in.stations.size(); ++si)
            for (const auto& own : in.stations[si].tracks) {
                std::set<std::string> from;
                for (const auto& tr : rs.stations[derived[si]].tracks)
                    if (tr.number == own.number) from.insert(tr.received_from.begin(), tr.received_from.end());
                if (from.empty() || own.section == SectionId::none) continue;
                for (const int dir : {+1, -1}) {
                    const bool named = std::any_of(in.signals.begin(), in.signals.end(), [&](const Signal& s) {
                        return ix(s.station) == si && s.dir == dir && s.kind != SignalKind::shunt && s.kind != SignalKind::block && from.contains(s.name);
                    });
                    if (!named) continue;
                    const bool signalled = std::any_of(in.sections.begin(), in.sections.end(), [&](const Section& x) {
                        return ix(x.station) == si && x.kind == SectionKind::track && !x.track.empty() && whole(x.track) == whole(own.number) &&
                               std::any_of(x.edges.begin(), x.edges.end(), [&](const auto e) { return leaves.contains({in.far_node(e, dir), dir}); });
                    });
                    if (!signalled && taken.insert({own.section, dir}).second) in.open_tracks.push_back({own.section, static_cast<std::int8_t>(dir)});
                }
            }
    }

    // ---------------------------------------------------------------- where the game's blocks end

    // The signals of the stretches at which no block ends (Infrastructure::through): where neither the signal
    // itself nor a head of the track without a name is the end of a block of the game's own (block_end). Such a
    // head ends the block at the joint it is nearest to: the heads against the traffic stand some metres off.
    void through_signals() {
        using BlockEnd = RouteTrack::Signal::BlockEnd;
        if (std::all_of(t.signals.begin(), t.signals.end(), [](const auto& g) { return g.block_end == BlockEnd::unknown; })) return;
        std::map<std::pair<std::uint32_t, int>, SignalId> places; // by node and way
        for (const auto& st : in.stretches)
            for (const auto& track : st.tracks)
                for (const auto id : track.signals)
                    if (const auto& s = in.signals[ix(id)]; s.kind == SignalKind::block) places.emplace(std::pair{s.node, static_cast<int>(s.dir)}, id);
        std::set<SignalId> ends;
        for (const auto& g : t.signals) {
            if (g.piece >= t.pieces.size() || g.block_end == BlockEnd::no || (g.block_end == BlockEnd::unknown && g.name.empty())) continue;
            const auto spans = binding.pieces.find(t.pieces[g.piece].tdb);
            if (spans == binding.pieces.end()) continue;
            double nearest = opt.block_end_m;
            auto found = SignalId::none;
            for (const auto& span : spans->second) {
                const int dir = (g.dir > 0) == span.forward ? +1 : -1;
                const auto& e = in.edges[span.edge];
                for (const auto& [node, at] : {std::pair{e.a, span.forward ? span.from : span.to}, std::pair{e.b, span.forward ? span.to : span.from}}) {
                    const auto it = places.find({node, dir});
                    if (it == places.end() || std::abs(g.offset - at) > nearest) continue;
                    nearest = std::abs(g.offset - at);
                    found = it->second;
                }
            }
            if (found != SignalId::none) ends.insert(found);
        }
        for (const auto& [_, id] : places)
            if (!ends.contains(id)) in.through.push_back(id);
        std::sort(in.through.begin(), in.through.end());
        report.signals_through = in.through.size();
    }

    // ---------------------------------------------------------------- the semi-automatic block

    // Between two stations with an automatic block stand block signals: masts with a red lens, or the borders trains
    // pass by the cab signal alone. With a semi-automatic one there are none of either: all that stands there is the
    // distant signals before the entry ones, a yellow and a green (Боровицкая — Новоданилово — Данилово on Pavlovsk;
    // testers 2026-12-30). A stretch with no mast at all says nothing of its block and stays as it was.
    [[nodiscard]] bool named_stretch(const std::vector<std::string>& list, const Stretch& s) const {
        const auto name = [&](const StationId a, const StationId b) { return in.stations[ix(a)].name + " — " + in.stations[ix(b)].name; };
        return std::find(list.begin(), list.end(), name(s.a, s.b)) != list.end() || std::find(list.begin(), list.end(), name(s.b, s.a)) != list.end();
    }

    // The passing signals of a stretch's track that light a yellow and a green together; `masts`: all of them.
    [[nodiscard]] std::vector<SignalId> yellow_green_masts(const StretchTrack& track, std::size_t& masts) const {
        std::vector<SignalId> both;
        for (const auto id : track.signals) {
            const auto& s = in.signals[ix(id)];
            if (s.kind != SignalKind::block || s.als_only || s.lenses.find("К") == std::string::npos || std::binary_search(in.through.begin(), in.through.end(), id)) continue;
            ++masts;
            if (yellow_green.contains(id)) both.push_back(id);
        }
        return both;
    }

    void semi_automatic() {
        const auto named = [&](const std::vector<std::string>& list, const Stretch& s) { return named_stretch(list, s); };
        std::set<std::string> found;
        report.stretch_natures.assign(in.stretches.size(), {});
        for (auto& st : in.stretches) {
            if (st.a == StationId::none || st.b == StationId::none) continue;
            const bool semi = named(opt.semi_automatic, st), automatic = named(opt.automatic, st);
            for (auto& track : st.tracks) {
                bool distant = false, stops = false;
                for (const auto id : track.signals) {
                    const auto& s = in.signals[ix(id)];
                    const bool red = s.lenses.find("К") != std::string::npos;
                    const bool lets = s.lenses.find("Ж") != std::string::npos || s.lenses.find("З") != std::string::npos;
                    distant = distant || (!s.als_only && lets && !red);
                    stops = stops || ((s.als_only || red || !lets) && !std::binary_search(in.through.begin(), in.through.end(), id));
                }
                track.semi_automatic = !automatic && (semi || (distant && !stops));
                if (track.semi_automatic) ++report.semi_automatic;
            }
            for (const auto* list : {&opt.semi_automatic, &opt.automatic, &opt.four_aspect, &opt.three_aspect})
                if (named(*list, st)) {
                    found.insert(in.stations[ix(st.a)].name + " — " + in.stations[ix(st.b)].name);
                    found.insert(in.stations[ix(st.b)].name + " — " + in.stations[ix(st.a)].name);
                }
            auto& nature = report.stretch_natures[static_cast<std::size_t>(&st - in.stretches.data())];
            nature.one_sided = st.tracks.size() > 1;
            for (const auto& track : st.tracks) {
                bool ours = false, against = false; // masts the way it runs by default, and the other way
                for (const auto id : track.signals) {
                    const auto& s = in.signals[ix(id)];
                    if (!s.als_only) (s.dir == track.normal_dir ? ours : against) = true;
                }
                nature.masts = nature.masts || ours || against;
                nature.one_sided = nature.one_sided && ours && !against;
                if (track.semi_automatic) nature.block = BlockType::pab;
                std::size_t masts = 0;
                const auto both = yellow_green_masts(track, masts);
                if (nature.block == BlockType::ab3 && !both.empty() && 2 * both.size() >= masts) nature.block = BlockType::ab4;
            }
            if (nature.block == BlockType::ab3 && named(opt.four_aspect, st)) nature.block = BlockType::ab4;
            if (nature.block == BlockType::ab4 && named(opt.three_aspect, st)) nature.block = BlockType::ab3;
            nature.block_known = nature.masts || semi || automatic;
        }
        for (const auto* list : {&opt.semi_automatic, &opt.automatic, &opt.four_aspect, &opt.three_aspect})
            for (const auto& name : *list)
                if (!found.contains(name)) report.unknown_stretches.push_back("the block of stretch \"" + name + "\": the route has no such stretch");
    }

    // ---------------------------------------------------------------- the four-aspect block

    // A four-aspect block: half the passing signals on a stretch's track or more (masts with a red lens that end a block)
    // light a yellow and a green together. On the Kiev line 47 tracks out of Moscow have them all; on five more the one
    // before the entry signal, or one other, is a mast without it (2026-12-31). Such a mast shows its green
    // there: the lights are the mast's own to give, on the consoles too.
    // The map's author has the last word (author_stretches comes before it).
    void four_aspects() {
        for (std::size_t i = 0; i < in.stretches.size(); ++i) {
            const auto& st = in.stretches[i];
            const bool known = st.a != StationId::none && st.b != StationId::none;
            const auto& nature = report.stretch_natures[i];
            const bool author = nature.block_edit && !nature.block_conflict;
            const bool four = known && (author ? nature.block_edit->set == BlockType::ab4 : named_stretch(opt.four_aspect, st));
            const bool three = known && (author ? nature.block_edit->set != BlockType::ab4 : named_stretch(opt.three_aspect, st));
            for (std::size_t k = 0; k < st.tracks.size(); ++k) {
                if (st.tracks[k].semi_automatic) continue;
                RouteReport::BlockMasts row{.stretch = static_cast<StretchId>(i), .track = static_cast<std::uint8_t>(k)};
                const auto both = yellow_green_masts(st.tracks[k], row.masts);
                row.yellow_green = both.size();
                row.four_aspect = !three && !both.empty() && (four || 2 * both.size() >= row.masts);
                if (row.four_aspect) ++report.four_aspect;
                if (row.masts != 0) report.block_masts.push_back(row);
                if (row.four_aspect && opt.four_aspects) in.four_aspect.insert(in.four_aspect.end(), both.begin(), both.end());
            }
        }
        std::sort(in.four_aspect.begin(), in.four_aspect.end());
    }

    // What the map's author says of the stretches, over what they are by themselves. Said over another value than is
    // found now, it is not taken: the map has changed under it, and he is asked (author.hpp).
    void author_stretches() {
        if (!opt.author_stretches) return;
        for (const auto& [name, edit] : *opt.author_stretches) {
            bool there = false;
            for (std::size_t i = 0; i < in.stretches.size(); ++i) {
                auto& st = in.stretches[i];
                if (st.a == StationId::none || st.b == StationId::none) continue;
                const auto& a = in.stations[ix(st.a)].name;
                const auto& b = in.stations[ix(st.b)].name;
                if (name != a + " — " + b && name != b + " — " + a) continue;
                there = true;
                auto& nature = report.stretch_natures[i];
                nature.author_name = name;
                nature.block_edit = edit.block;
                nature.one_way_edit = edit.one_way;
                nature.block_conflict = edit.block && edit.block->was && *edit.block->was != nature.block;
                nature.one_way_conflict = edit.one_way && edit.one_way->was && *edit.one_way->was;
                for (auto& track : st.tracks) {
                    if (edit.block && !nature.block_conflict) {
                        report.semi_automatic -= track.semi_automatic ? 1 : 0;
                        track.semi_automatic = edit.block->set == BlockType::pab;
                        report.semi_automatic += track.semi_automatic ? 1 : 0;
                    }
                    if (nature.one_way_now()) track.one_way = true;
                }
            }
            if (!there) report.author_stretches_gone.push_back(name);
        }
    }

    // ---------------------------------------------------------------- three yellows

    // The receptions with three yellows (Infrastructure::three_yellows), after the routes are found: the route's
    // database marks the way from the one track to the other (RouteStations::three_yellows), and the track says the
    // same, the signal at its end being a route signal that takes trains on onto another track of the station. A mark
    // on a way the track does not show so is left alone, and so is a divided track with no mark.
    void three_yellows() {
        if (rs.three_yellows.empty()) return;
        std::map<std::uint32_t, SectionId> section_of; // by the database's point
        for (std::size_t si = 0; si < in.stations.size(); ++si)
            for (const auto& own : in.stations[si].tracks)
                for (const auto& tr : rs.stations[derived[si]].tracks)
                    if (tr.number == own.number)
                        for (const auto point : tr.points) section_of.emplace(point, own.section);
        std::set<std::pair<SectionId, SectionId>> marked;
        for (const auto& mark : rs.three_yellows) {
            const auto from = section_of.find(mark.from), to = section_of.find(mark.to);
            if (from != section_of.end() && to != section_of.end()) marked.insert({from->second, to->second});
        }
        const auto reception = [](const Route& r) { return r.kind == RouteKind::train && r.cls == RouteClass::reception; };
        std::set<SignalId> dividing;
        for (const auto& r : in.routes)
            if (reception(r) && in.signals[ix(r.start)].kind == SignalKind::route) dividing.insert(r.start);
        std::set<std::pair<SignalId, SectionId>> taken;
        for (const auto& r : in.routes) {
            if (!reception(r) || !dividing.contains(r.next_signal)) continue;
            if (!marked.contains({in.signals[ix(r.start)].behind, r.destination}) || !taken.insert({r.start, r.destination}).second) continue;
            in.three_yellows.push_back({r.start, r.destination});
        }
    }
};

} // namespace

std::uint32_t RouteBinding::edge_at(const std::uint32_t tdb_node, const double offset) const {
    const auto it = pieces.find(tdb_node);
    if (it == pieces.end() || it->second.empty()) return no_edge;
    const auto& spans = it->second;
    for (const auto& s : spans)
        if (offset <= s.to) return s.edge;
    return spans.back().edge;
}

RouteBuildResult build_route(const RouteTrack& track, const RouteStations& stations, const RouteNames& names, const RouteBuildOptions& options) {
    RouteBuildResult result;
    auto infra = std::make_shared<Infrastructure>();
    Builder b{track, stations, names, options, *infra, result.binding, result.report};
    b.find_legs();
    b.orient();
    b.potentials();
    b.stations();
    if (infra->stations.empty()) {
        result.error = ui::tr("the route has no station with a track: nothing to interlock");
        return result;
    }
    b.find_joints();
    b.build_pieces();
    b.switches();
    b.diamonds();
    b.sections();
    b.signals();
    b.stretches();
    b.loose_keys();
    if (options.search.open_ends) b.open_tracks();
    if (auto error = find_routes(*infra, options.search, &result.report.search); !error.empty()) {
        result.error = std::move(error);
        return result;
    }
    b.three_yellows();
    b.through_signals();
    b.semi_automatic();
    b.author_stretches();
    b.four_aspects();
    b.tight();
    infra->finish();
    auto& r = result.report;
    r.nodes = infra->nodes.size();
    r.edges = infra->edges.size();
    r.sections = infra->sections.size();
    r.switches = infra->switches.size();
    r.signals = infra->signals.size();
    r.routes = infra->table_routes();
    r.stations = infra->stations.size();
    r.stretches = infra->stretches.size();
    result.infra = std::move(infra);
    return result;
}

} // namespace openrts::signalling
