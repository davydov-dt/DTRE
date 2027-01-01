// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The hump's diagram (hump_layout.hpp). The graph is cut into chains between its switches, signals and ends; the rows
// go by the tree: each track one, a switch on the row of the branch that goes on level, so that every fan is a
// diagonal; the columns are the longest ways from the left to the tracks and from the right back to them.

#include <openrts/dispatch/hump_layout.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>

namespace openrts::dispatch {

namespace sg = signalling;
using diagram::Point;
using sg::ix;

namespace {

constexpr double approach_room = 6.0; // columns: an approach track,
constexpr double switch_room = 1.7;   // ... between two switches on one row,
constexpr double fan_room = 0.6;      // ... and on a diagonal past its rows,
constexpr double signal_room = 2.4;   // a signal's name and lamps,
constexpr double brake_room = 2.6;    // a retarder,
constexpr double yard_room = 8.0;     // what every track of the yard has in common,
constexpr double stub = 1.7;          // what is shown past the borders

struct Chain {
    std::uint32_t from = 0, to = 0;   // the way the cars roll
    std::vector<std::uint32_t> edges; // in that order
    int yard = -1;                    // of Work::yards: a piece of its track
    int brakes = 0;
    std::vector<Point> line;
};

struct Yard { // a track of the yard, or another one beside them the hump's console has
    sg::SectionId section = sg::SectionId::none;
    int track = -1; // of Hump::tracks
    std::uint32_t start = 0, end = 0;
    double row = 0.0;
};

struct Work {
    const sg::Infrastructure& in;
    const sg::Hump& hump;
    const diagram::Layout& station;
    std::set<std::uint32_t> region; // edges
    std::map<std::uint32_t, std::vector<std::uint32_t>> down, up; // by node: edges
    std::set<std::uint32_t> key;
    std::vector<Yard> yards;
    std::vector<Chain> chains;
    std::map<std::uint32_t, std::vector<std::size_t>> out, into; // by node: chains
    std::map<std::uint32_t, double> row, column;
    std::set<std::uint32_t> back; // the nodes from the tracks' far ends on

    [[nodiscard]] std::uint32_t from(const std::uint32_t e) const { return hump.dir > 0 ? in.edges[e].a : in.edges[e].b; }
    [[nodiscard]] std::uint32_t to(const std::uint32_t e) const { return hump.dir > 0 ? in.edges[e].b : in.edges[e].a; }
    [[nodiscard]] double height(const sg::SectionId section) const {
        const auto p = station.section_middle(in.at(section).name);
        return p ? p->y : 0.0;
    }
    [[nodiscard]] std::vector<std::uint32_t> run(const sg::SectionId section, std::uint32_t& start, std::uint32_t& end) const {
        // The section's edges one after another: from the one nothing of it leads into.
        std::vector<std::uint32_t> edges;
        std::uint32_t first = sg::no_edge;
        for (const auto e : in.at(section).edges) {
            if (!region.contains(e)) continue;
            const auto it = up.find(from(e));
            const bool inner = it != up.end() && std::any_of(it->second.begin(), it->second.end(), [&](const auto o) { return in.edges[o].section == section; });
            if (!inner) first = e;
        }
        for (auto e = first; e != sg::no_edge && edges.size() < 200;) {
            edges.push_back(e);
            const auto it = down.find(to(e));
            e = sg::no_edge;
            if (it != down.end())
                for (const auto o : it->second)
                    if (in.edges[o].section == section) e = o;
        }
        if (!edges.empty()) {
            start = from(edges.front());
            end = to(edges.back());
        }
        return edges;
    }

    [[nodiscard]] int yard_from(const std::uint32_t node) const {
        for (std::size_t i = 0; i < yards.size(); ++i)
            if (yards[i].start == node) return static_cast<int>(i);
        return -1;
    }
    [[nodiscard]] int yard_to(const std::uint32_t node) const {
        for (std::size_t i = 0; i < yards.size(); ++i)
            if (yards[i].end == node) return static_cast<int>(i);
        return -1;
    }

    // The tracks past a node (`ahead`), or those that lead to it.
    void leaves(const std::uint32_t node, const bool ahead, std::set<int>& found, std::set<std::uint32_t>& seen) const {
        if (!seen.insert(node).second) return;
        if (const int y = ahead ? yard_from(node) : yard_to(node); y >= 0) {
            found.insert(y);
            return;
        }
        const auto& list = ahead ? out : into;
        const auto it = list.find(node);
        if (it == list.end()) return;
        for (const auto c : it->second) leaves(ahead ? chains[c].to : chains[c].from, ahead, found, seen);
    }
    [[nodiscard]] std::set<int> leaves(const std::uint32_t node, const bool ahead) const {
        std::set<int> found;
        std::set<std::uint32_t> seen;
        leaves(node, ahead, found, seen);
        return found;
    }
    [[nodiscard]] std::vector<std::uint32_t> branches(const std::uint32_t node, const bool ahead) const {
        std::vector<std::uint32_t> list;
        const auto& of = ahead ? out : into;
        if (const auto it = of.find(node); it != of.end())
            for (const auto c : it->second) list.push_back(ahead ? chains[c].to : chains[c].from);
        return list;
    }
    // The order of the tracks behind a node, the upper ones first.
    void order(const std::uint32_t node, std::vector<int>& list) const {
        if (const int y = yard_from(node); y >= 0) {
            if (std::find(list.begin(), list.end(), y) == list.end()) list.push_back(y);
            return;
        }
        auto next = branches(node, true);
        const auto middle = [&](const std::uint32_t n) {
            double sum = 0.0;
            const auto of = leaves(n, true);
            for (const auto y : of) sum += height(yards[static_cast<std::size_t>(y)].section);
            return of.empty() ? -1e9 : sum / static_cast<double>(of.size());
        };
        std::stable_sort(next.begin(), next.end(), [&](const auto a, const auto b) { return middle(a) > middle(b); });
        if (list.size() > 400) return;
        for (const auto n : next) order(n, list);
    }

    // The row the first fan past (or before) a node opens at: of the two in the middle of it the nearer to the axis.
    [[nodiscard]] double opening(std::uint32_t node, const bool ahead) const {
        for (int guard = 0; guard < 100; ++guard) {
            if (const int y = ahead ? yard_from(node) : yard_to(node); y >= 0) return yards[static_cast<std::size_t>(y)].row;
            const auto next = branches(node, ahead);
            if (next.empty()) return 0.0;
            if (next.size() == 1) {
                node = next.front();
                continue;
            }
            std::vector<std::pair<double, double>> spans; // lowest, highest
            for (const auto n : next) {
                double low = 1e9, high = -1e9;
                for (const auto y : leaves(n, ahead)) {
                    low = std::min(low, yards[static_cast<std::size_t>(y)].row);
                    high = std::max(high, yards[static_cast<std::size_t>(y)].row);
                }
                if (low <= high) spans.emplace_back(low, high);
            }
            if (spans.empty()) return 0.0;
            std::sort(spans.begin(), spans.end());
            if (spans.size() == 1) return std::abs(spans[0].first) < std::abs(spans[0].second) ? spans[0].first : spans[0].second;
            const double a = spans[0].second, b = spans[1].first;
            return std::abs(a) <= std::abs(b) ? a : b;
        }
        return 0.0;
    }
    // A node's row in a fan: of its branches' the nearest to `target`; none past it: `target`.
    double place(const std::uint32_t node, const double target, const bool ahead, int depth = 0) {
        if (const auto it = row.find(node); it != row.end()) return it->second;
        if (depth > 200) return target;
        std::optional<double> best;
        for (const auto n : branches(node, ahead)) {
            const double r = place(n, target, ahead, depth + 1);
            if (!best || std::abs(r - target) < std::abs(*best - target)) best = r;
        }
        return row[node] = best.value_or(target);
    }

    [[nodiscard]] double length(const Chain& c) const {
        const double dy = std::abs(row.at(c.from) - row.at(c.to));
        const auto two = [&](const auto& list, const std::uint32_t n) {
            const auto it = list.find(n);
            return it != list.end() && it->second.size() > 1;
        };
        const auto signal = [&](const std::uint32_t n) { return in.signal_at(n, +1) != sg::SignalId::none || in.signal_at(n, -1) != sg::SignalId::none; };
        double base = dy > 0.0 ? fan_room : switch_room;
        if (dy > 0.0 && two(out, c.from) && two(into, c.to)) base = 0.0; // a crossover: a plain diagonal
        if (signal(c.to) || signal(c.from)) base = std::max(base, dy > 0.0 ? 1.4 : signal_room);
        return dy + base + brake_room * c.brakes;
    }
};

double along(const Point a, const Point b) { return std::hypot(a.x - b.x, a.y - b.y); }

// The point of a line at that share of its length.
Point at_share(const std::vector<Point>& line, const double share) {
    double whole = 0.0;
    for (std::size_t i = 0; i + 1 < line.size(); ++i) whole += along(line[i], line[i + 1]);
    double left = whole * share;
    for (std::size_t i = 0; i + 1 < line.size(); ++i) {
        const double l = along(line[i], line[i + 1]);
        if (left <= l || i + 2 == line.size()) {
            const double t = l > 1e-9 ? std::clamp(left / l, 0.0, 1.0) : 0.0;
            return {line[i].x + (line[i + 1].x - line[i].x) * t, line[i].y + (line[i + 1].y - line[i].y) * t};
        }
        left -= l;
    }
    return line.empty() ? Point{} : line.back();
}

// Its part between two shares, with the corners between them.
std::vector<Point> part_of(const std::vector<Point>& line, const double from, const double to) {
    double whole = 0.0;
    for (std::size_t i = 0; i + 1 < line.size(); ++i) whole += along(line[i], line[i + 1]);
    std::vector<Point> out{at_share(line, from)};
    double at = 0.0;
    for (std::size_t i = 1; i + 1 < line.size(); ++i) {
        at += along(line[i - 1], line[i]);
        if (at > whole * from + 1e-6 && at < whole * to - 1e-6) out.push_back(line[i]);
    }
    out.push_back(at_share(line, to));
    return out;
}

} // namespace

std::optional<Point> HumpDiagram::place(const sg::SectionId section, const std::optional<std::size_t> track) const {
    const Part* found = nullptr;
    for (const auto& p : parts) {
        if (p.section != section) continue;
        if (!found) found = &p;
        if (track && *track < p.tracks.size() && p.tracks[*track]) return p.middle;
    }
    return found ? std::optional{found->middle} : std::nullopt;
}

HumpDiagram hump_diagram(const sg::Infrastructure& in, const sg::Hump& hump, const diagram::Layout& station) {
    HumpDiagram out;
    Work w{in, hump, station, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}};
    std::set<sg::SectionId> sections(hump.sections.begin(), hump.sections.end());
    for (const auto& a : hump.approaches)
        if (a.section != sg::SectionId::none) sections.insert(a.section);
    for (const auto& t : hump.tracks) sections.insert(t.section);
    for (const auto id : sections)
        for (const auto e : in.at(id).edges) w.region.insert(e);
    for (const auto e : w.region) {
        w.down[w.from(e)].push_back(e);
        w.up[w.to(e)].push_back(e);
    }

    // The tracks: the yard's, and the others the console has beside them.
    std::set<sg::SectionId> approaches;
    struct End {
        std::uint32_t start = 0, end = 0;
        bool known = false;
    };
    std::vector<End> ends;
    for (const auto& a : hump.approaches) {
        End e;
        if (a.section != sg::SectionId::none) {
            approaches.insert(a.section);
            e.known = !w.run(a.section, e.start, e.end).empty();
        }
        // It ends where the hump signal stands, whatever its section does past it.
        if (e.known) e.end = in.at(a.signal).node;
        ends.push_back(e);
    }
    const auto add_yard = [&](const sg::SectionId section, const int track) {
        Yard y;
        y.section = section;
        y.track = track;
        if (!w.run(section, y.start, y.end).empty() && y.start != y.end) w.yards.push_back(y);
    };
    for (std::size_t i = 0; i < hump.tracks.size(); ++i) add_yard(hump.tracks[i].section, static_cast<int>(i));
    for (const auto id : sections)
        if (in.at(id).kind == sg::SectionKind::track && !approaches.contains(id) &&
            std::none_of(hump.tracks.begin(), hump.tracks.end(), [&](const auto& t) { return t.section == id; }))
            add_yard(id, -1);

    // The chains between the places that matter.
    for (const auto e : w.region)
        for (const auto n : {w.from(e), w.to(e)}) {
            const auto downs = w.down.contains(n) ? w.down[n].size() : 0, ups = w.up.contains(n) ? w.up[n].size() : 0;
            if (downs != 1 || ups != 1 || in.nodes[n].sw != sg::SwitchId::none || in.signal_at(n, +1) != sg::SignalId::none || in.signal_at(n, -1) != sg::SignalId::none)
                w.key.insert(n);
        }
    for (const auto& y : w.yards) w.key.insert({y.start, y.end});
    for (const auto& e : ends)
        if (e.known) w.key.insert({e.start, e.end});
    for (const auto n : w.key) {
        if (!w.down.contains(n)) continue;
        for (const auto first : w.down[n]) {
            Chain c;
            c.from = n;
            auto e = first;
            for (int guard = 0; guard < 500; ++guard) {
                c.edges.push_back(e);
                c.to = w.to(e);
                if (w.key.contains(c.to) || !w.down.contains(c.to) || w.down[c.to].empty()) break;
                e = w.down[c.to].front();
            }
            for (std::size_t y = 0; y < w.yards.size(); ++y)
                if (std::all_of(c.edges.begin(), c.edges.end(), [&](const auto edge) { return in.edges[edge].section == w.yards[y].section; })) c.yard = static_cast<int>(y);
            w.out[c.from].push_back(w.chains.size());
            w.into[c.to].push_back(w.chains.size());
            w.chains.push_back(std::move(c));
        }
    }
    {
        std::vector<std::uint32_t> list;
        for (const auto& y : w.yards) list.push_back(y.end);
        while (!list.empty()) {
            const auto n = list.back();
            list.pop_back();
            if (!w.back.insert(n).second) continue;
            for (const auto c : w.out[n]) list.push_back(w.chains[c].to);
        }
    }

    // --- The rows: the approach tracks round the axis, the upper one of the station's diagram first ...
    const auto head = in.at(hump.head).node;
    std::vector<std::size_t> upper(hump.approaches.size());
    for (std::size_t i = 0; i < upper.size(); ++i) upper[i] = i;
    std::stable_sort(upper.begin(), upper.end(), [&](const auto a, const auto b) {
        const auto of = [&](const std::size_t i) { return hump.approaches[i].section == sg::SectionId::none ? 0.0 : w.height(hump.approaches[i].section); };
        return of(a) > of(b);
    });
    std::vector<double> approach_row(hump.approaches.size(), 0.0);
    for (std::size_t i = 0; i < upper.size(); ++i) approach_row[upper[i]] = static_cast<double>(upper.size() - 1) - 2.0 * static_cast<double>(i);
    // ... the tracks by the tree, the head's upper branch over the axis ...
    std::vector<int> listed;
    auto bunches = w.branches(head, true);
    {
        const auto middle = [&](const std::uint32_t n) {
            double sum = 0.0;
            const auto of = w.leaves(n, true);
            for (const auto y : of) sum += w.height(w.yards[static_cast<std::size_t>(y)].section);
            return of.empty() ? -1e9 : sum / static_cast<double>(of.size());
        };
        std::stable_sort(bunches.begin(), bunches.end(), [&](const auto a, const auto b) { return middle(a) > middle(b); });
    }
    std::size_t over = 0;
    for (std::size_t i = 0; i < bunches.size(); ++i) {
        w.order(bunches[i], listed);
        if (i == 0) over = listed.size();
    }
    for (std::size_t i = 0; i < listed.size(); ++i)
        w.yards[static_cast<std::size_t>(listed[i])].row = i < over ? static_cast<double>(over - i) : -static_cast<double>(i - over + 1);
    // ... and those beside them past the outer ones, on the side they lie.
    {
        double sum = 0.0;
        for (const auto y : listed) sum += w.height(w.yards[static_cast<std::size_t>(y)].section);
        const double mean = listed.empty() ? 0.0 : sum / static_cast<double>(listed.size());
        std::vector<int> others;
        for (std::size_t i = 0; i < w.yards.size(); ++i)
            if (std::find(listed.begin(), listed.end(), static_cast<int>(i)) == listed.end()) others.push_back(static_cast<int>(i));
        const auto height = [&](const int y) { return w.height(w.yards[static_cast<std::size_t>(y)].section); };
        std::stable_sort(others.begin(), others.end(), [&](const int a, const int b) { return std::abs(height(a) - mean) < std::abs(height(b) - mean); });
        double top = static_cast<double>(over), bottom = -static_cast<double>(listed.size() - over);
        for (const auto y : others) w.yards[static_cast<std::size_t>(y)].row = height(y) > mean ? ++top : --bottom;
    }
    for (const auto& y : w.yards) {
        w.row[y.start] = y.row;
        w.row[y.end] = y.row;
    }
    // The ways from the hump signals: one goes on level to the head, the one over the last switch's plus.
    const auto way_nodes = [&](const std::size_t i) {
        std::vector<std::uint32_t> list;
        auto n = in.at(hump.approaches[i].signal).node;
        std::size_t step = 0;
        for (int guard = 0; guard < 200; ++guard) {
            list.push_back(n);
            if (n == head) break;
            const auto& next = w.out[n];
            if (next.empty()) break;
            std::size_t c = next.front();
            const auto sw = in.nodes[n].sw;
            if (sw != sg::SwitchId::none) {
                const auto& way = hump.approaches[i].way;
                while (step < way.size() && way[step].sw != sw) ++step;
                const auto& s = in.at(sw);
                if (step < way.size() && next.size() > 1)
                    for (const auto o : next)
                        if (w.chains[o].edges.front() == (way[step].minus ? s.minus : s.plus)) c = o;
            }
            n = w.chains[c].to;
        }
        return list;
    };
    std::size_t main = 0;
    for (std::size_t i = hump.approaches.size(); i-- > 0;)
        if (!hump.approaches[i].way.empty() && !hump.approaches[i].way.back().minus) main = i;
    const auto set_row = [&](const std::uint32_t n, const double r) { return w.row.emplace(n, r).second; };
    for (const auto n : way_nodes(main)) set_row(n, approach_row[main]);
    for (std::size_t i = 0; i < hump.approaches.size(); ++i) {
        if (i != main)
            for (const auto n : way_nodes(i))
                if (!set_row(n, approach_row[i])) break;
        if (ends[i].known) {
            w.row[ends[i].start] = approach_row[i];
            // The places between: the signals on the approach track.
            for (auto n = ends[i].start; n != ends[i].end;) {
                const auto& next = w.out[n];
                if (next.empty()) break;
                n = w.chains[next.front()].to;
                if (!set_row(n, approach_row[i])) break;
            }
        }
    }
    // The fans: ahead of the head, then before the far ends' signals.
    for (const auto n : bunches) (void)w.place(n, w.opening(n, true), true);
    std::vector<std::uint32_t> exits;
    for (const auto n : w.back)
        if (w.out[n].empty()) exits.push_back(n);
    std::stable_sort(exits.begin(), exits.end(), [&](const auto a, const auto b) { return w.leaves(a, false).size() > w.leaves(b, false).size(); });
    for (const auto n : exits) (void)w.place(n, w.opening(n, false), false);
    // What is left: beside the hump's ways, on the row it comes from where nothing goes on there.
    for (bool more = true; more;) {
        more = false;
        for (const auto n : w.key) {
            if (w.row.contains(n)) continue;
            std::optional<double> r, near;
            for (const auto c : w.into[n]) {
                const auto from = w.chains[c].from;
                if (!w.row.contains(from)) continue;
                const double at = w.row[from];
                near = at;
                const bool taken = std::any_of(w.out[from].begin(), w.out[from].end(), [&](const auto o) {
                    const auto to = w.chains[o].to;
                    return to != n && w.row.contains(to) && w.row[to] == at;
                });
                if (!taken) r = at;
            }
            if (!r && near) r = *near + (*near >= 0.0 ? 2.0 : -2.0);
            if (!r)
                for (const auto c : w.out[n])
                    if (w.row.contains(w.chains[c].to)) r = w.row[w.chains[c].to];
            if (!r) continue;
            w.row[n] = *r;
            more = true;
        }
    }
    for (const auto n : w.key) set_row(n, 0.0);

    // --- The retarders, each on the piece all its cuts and no others go over.
    std::vector<std::vector<bool>> reach(w.chains.size(), std::vector<bool>(hump.tracks.size(), false));
    for (std::size_t c = 0; c < w.chains.size(); ++c) {
        if (const int y = w.chains[c].yard; y >= 0) {
            if (const int t = w.yards[static_cast<std::size_t>(y)].track; t >= 0) reach[c][static_cast<std::size_t>(t)] = true;
            continue;
        }
        if (w.back.contains(w.chains[c].from)) continue;
        for (const auto y : w.leaves(w.chains[c].to, true))
            if (const int t = w.yards[static_cast<std::size_t>(y)].track; t >= 0) reach[c][static_cast<std::size_t>(t)] = true;
    }
    std::vector<int> brake_chain(hump.brakes.size(), -1);
    for (std::size_t b = 0; b < hump.brakes.size(); ++b) {
        std::vector<bool> tracks(hump.tracks.size(), false);
        for (const auto t : hump.brakes[b].tracks)
            if (t < tracks.size()) tracks[t] = true;
        for (std::size_t c = 0; c < w.chains.size(); ++c) {
            const auto& chain = w.chains[c];
            if (std::none_of(chain.edges.begin(), chain.edges.end(), [&](const auto e) { return in.edges[e].section == hump.brakes[b].section; })) continue;
            const bool same = reach[c] == tracks;
            // Of several (a hump's crossovers lead to every track) the last before the head.
            if (brake_chain[b] < 0 || same) brake_chain[b] = static_cast<int>(c);
            if (same && chain.to == head) break;
        }
        if (brake_chain[b] >= 0 && w.chains[static_cast<std::size_t>(brake_chain[b])].yard < 0) ++w.chains[static_cast<std::size_t>(brake_chain[b])].brakes;
    }

    // --- The columns: from the left to the tracks, from the right back to them.
    std::map<sg::SectionId, int> pieces; // of an approach track, between its signals
    for (const auto& c : w.chains)
        if (const auto s = in.edges[c.edges.back()].section; approaches.contains(s)) ++pieces[s];
    std::map<std::uint32_t, double> left, right;
    const std::function<double(std::uint32_t, int)> from_left = [&](const std::uint32_t n, const int depth) -> double {
        if (const auto it = left.find(n); it != left.end()) return it->second;
        double u = 0.0;
        if (depth < 300)
            for (const auto c : w.into[n]) {
                const auto& chain = w.chains[c];
                if (chain.yard >= 0) continue;
                double l = w.length(chain);
                if (const auto it = pieces.find(in.edges[chain.edges.back()].section); it != pieces.end()) l = std::max(l, approach_room / it->second);
                u = std::max(u, from_left(chain.from, depth + 1) + l);
            }
        return left[n] = u;
    };
    const std::function<double(std::uint32_t, int)> from_right = [&](const std::uint32_t n, const int depth) -> double {
        if (const auto it = right.find(n); it != right.end()) return it->second;
        double u = 0.0;
        if (depth < 300)
            for (const auto c : w.out[n]) u = std::max(u, from_right(w.chains[c].to, depth + 1) + w.length(w.chains[c]));
        return right[n] = u;
    };
    double starts = 0.0, finishes = 0.0;
    for (const auto n : w.key)
        if (!w.back.contains(n)) w.column[n] = from_left(n, 0);
    for (const auto& y : w.yards) {
        starts = std::max(starts, w.column[y.start]);
        finishes = std::max(finishes, from_right(y.end, 0));
    }
    const double wide = starts + yard_room + finishes;
    for (const auto n : w.back) w.column[n] = wide - from_right(n, 0);
    // The approach signals under one another.
    {
        double at = 0.0;
        for (const auto& e : ends)
            if (e.known) at = std::max(at, w.column[e.end]);
        bool same = true;
        for (const auto& e : ends) same = same && e.known;
        if (same)
            for (const auto& e : ends) w.column[e.end] = at;
    }
    // Places inside a track of the yard (a signal in its middle): one after another along it.
    for (const auto& y : w.yards) {
        std::vector<std::uint32_t> inner;
        for (auto n = y.start; n != y.end && inner.size() < 50;) {
            const auto& next = w.out[n];
            const auto it = std::find_if(next.begin(), next.end(), [&](const auto c) { return w.chains[c].yard >= 0 && &w.yards[static_cast<std::size_t>(w.chains[c].yard)] == &y; });
            if (it == next.end()) break;
            n = w.chains[*it].to;
            if (n != y.end) inner.push_back(n);
        }
        for (std::size_t i = 0; i < inner.size(); ++i) {
            w.column[inner[i]] = w.column[y.start] + (w.column[y.end] - w.column[y.start]) * static_cast<double>(i + 1) / static_cast<double>(inner.size() + 1);
            w.row[inner[i]] = y.row;
        }
    }

    // --- The lines.
    const int side = [&] {
        for (const auto& a : hump.approaches)
            if (const auto* g = station.find_signal(in.at(a.signal).name)) return g->dir < 0 ? -1 : +1;
        return hump.dir < 0 ? -1 : +1;
    }();
    const double border_left = 0.0, border_right = wide;
    const auto grid = [&](const double u, const double r) { return Point{side > 0 ? u : border_right - u, r}; };
    const auto spot = [&](const std::uint32_t n) { return Point{w.column.at(n), w.row.at(n)}; };
    for (auto& c : w.chains) {
        const auto p = spot(c.from), q = spot(c.to);
        const double dy = std::abs(q.y - p.y);
        const bool parts = w.out[c.from].size() > 1, joins = w.into[c.to].size() > 1;
        if (dy < 1e-6) c.line = {p, q};
        else if (parts && joins) c.line = {p, q};
        else if (parts) c.line = q.x - p.x > dy + 1e-6 ? std::vector<Point>{p, {p.x + dy, q.y}, q} : std::vector<Point>{p, q};
        else if (joins) c.line = q.x - p.x > dy + 1e-6 ? std::vector<Point>{p, {q.x - dy, p.y}, q} : std::vector<Point>{p, q};
        else c.line = q.x - p.x > dy + fan_room - 1e-6 ? std::vector<Point>{p, {p.x + fan_room, p.y}, {p.x + fan_room + dy, q.y}, q} : std::vector<Point>{p, q};
    }
    auto& layout = out.layout;
    layout.station = station.station;
    layout.wire = diagram::WireCover::unknown;
    const auto piece = [&](const sg::SectionId section, const std::vector<Point>& line) {
        for (std::size_t i = 0; i + 1 < line.size(); ++i)
            if (along(line[i], line[i + 1]) > 1e-6)
                layout.tracks.push_back({in.at(section).name, grid(line[i].x, line[i].y), grid(line[i + 1].x, line[i + 1].y), 0});
    };
    for (std::size_t k = 0; k < w.chains.size(); ++k) {
        const auto& c = w.chains[k];
        // Its edges share it evenly; those of one section are one piece.
        const auto count = static_cast<double>(c.edges.size());
        for (std::size_t i = 0; i < c.edges.size(); ++i) {
            auto line = part_of(c.line, static_cast<double>(i) / count, static_cast<double>(i + 1) / count);
            for (auto& p : line) p = grid(p.x, p.y);
            if (hump.dir < 0) std::reverse(line.begin(), line.end());
            out.shapes[c.edges[i]] = std::move(line);
        }
        for (std::size_t i = 0; i < c.edges.size();) {
            const auto section = in.edges[c.edges[i]].section;
            auto j = i;
            while (j < c.edges.size() && in.edges[c.edges[j]].section == section) ++j;
            const auto line = part_of(c.line, static_cast<double>(i) / count, static_cast<double>(j) / count);
            piece(section, line);
            const auto middle = at_share(line, 0.5);
            out.parts.push_back({section, reach[k], grid(middle.x, middle.y)});
            i = j;
        }
    }
    // What lies past the borders: a stub of the next section, so that a train there is seen.
    const auto past = [&](const std::uint32_t n, const int way) {
        const auto* next = in.out(n, way * hump.dir);
        for (int i = 0; i < 2; ++i) {
            if (next[i] == sg::no_edge || w.region.contains(next[i])) continue;
            const auto section = in.edges[next[i]].section;
            if (section == sg::SectionId::none || in.at(section).station != hump.station) continue;
            const auto p = spot(n);
            const Point q{p.x + stub * way, p.y};
            piece(section, way > 0 ? std::vector<Point>{p, q} : std::vector<Point>{q, p});
            auto line = std::vector<Point>{grid(p.x, p.y), grid(q.x, q.y)};
            if (way * hump.dir < 0) std::reverse(line.begin(), line.end());
            out.shapes[next[i]] = std::move(line);
            break;
        }
    };
    for (const auto n : w.key) {
        if (w.out[n].empty()) past(n, +1);
        if (w.into[n].empty()) past(n, -1);
    }
    for (const auto id : hump.switches) {
        const auto& s = in.at(id);
        if (!w.key.contains(s.node)) continue;
        diagram::SwitchGlyph g;
        g.number = s.number;
        g.trap = s.trap;
        const auto at = spot(s.node);
        g.at = grid(at.x, at.y);
        const auto towards = [&](const std::uint32_t edge) {
            for (const auto c : w.out[s.node])
                if (w.chains[c].edges.front() == edge) {
                    const auto p = w.chains[c].line[1];
                    return grid(p.x, p.y);
                }
            for (const auto c : w.into[s.node])
                if (w.chains[c].edges.back() == edge) {
                    const auto p = w.chains[c].line[w.chains[c].line.size() - 2];
                    return grid(p.x, p.y);
                }
            return grid(at.x + 0.5, at.y);
        };
        g.stem = towards(s.stem);
        g.plus = towards(s.plus);
        g.minus = towards(s.minus);
        layout.switches.push_back(std::move(g));
    }
    for (const auto id : hump.signals) {
        const auto& s = in.at(id);
        if (!w.key.contains(s.node)) continue;
        diagram::SignalGlyph g;
        if (const auto* there = station.find_signal(s.name)) g = *there;
        else {
            g.name = s.name;
            g.kind = diagram::SignalKind::shunt;
            g.lenses = s.lenses;
            g.dir = s.dir == hump.dir ? side : -side;
        }
        g.name_ahead = false;
        g.other_side = false;
        const auto at = spot(s.node);
        g.at = grid(at.x, at.y);
        layout.signals.push_back(std::move(g));
    }

    // --- The tracks' numbers in one column, the retarders at the tracks' beginnings, those of their far ends there.
    double low = 1e9, high = -1e9, soonest = 1e9;
    for (const auto n : w.key) {
        low = std::min(low, w.row[n]);
        high = std::max(high, w.row[n]);
    }
    for (const auto& y : w.yards) soonest = std::min(soonest, w.column[y.end]);
    const double names = (starts + brake_room + soonest) / 2.0 - 1.0;
    out.tracks.assign(hump.tracks.size(), {});
    for (const auto& y : w.yards) {
        const auto& s = in.at(y.section);
        layout.track_labels.push_back({s.track.empty() ? s.name : s.track, grid(names, y.row), s.name, false, false});
        if (y.track >= 0) out.tracks[static_cast<std::size_t>(y.track)] = grid(names, y.row);
    }
    for (std::size_t i = 0; i < hump.approaches.size(); ++i)
        if (ends[i].known) {
            const auto a = spot(ends[i].start), b = spot(ends[i].end);
            layout.track_labels.push_back({hump.approaches[i].track, grid(a.x + (b.x - a.x) * 0.2, a.y), in.at(hump.approaches[i].section).name, false, false});
        }
    for (std::size_t k = 0; k < w.chains.size(); ++k) {
        const auto& c = w.chains[k];
        out.chains.push_back({c.from, c.to, c.edges, c.yard, c.yard >= 0 ? w.yards[static_cast<std::size_t>(c.yard)].track : -1, reach[k], {}});
    }
    for (std::size_t b = 0; b < hump.brakes.size(); ++b)
        if (brake_chain[b] >= 0) out.chains[static_cast<std::size_t>(brake_chain[b])].brakes.push_back(b);
    for (const auto n : w.key) out.rows[n] = w.row[n];
    out.beyond = w.back;
    out.inside = w.region;
    out.leftwards = side < 0;
    std::map<int, int> laid; // by chain: how many are there
    for (std::size_t b = 0; b < hump.brakes.size(); ++b) {
        if (brake_chain[b] < 0) {
            out.brakes.push_back(grid(0.0, low - 1.0));
            continue;
        }
        const auto& c = w.chains[static_cast<std::size_t>(brake_chain[b])];
        const double nth = hump.brakes[b].rest ? 0 : laid[brake_chain[b]]++;
        if (c.yard >= 0 && hump.brakes[b].rest) {
            const auto p = c.line.back();
            out.brakes.push_back(grid(p.x - 1.6, p.y));
            continue;
        }
        if (c.yard >= 0) {
            const auto p = c.line.front();
            out.brakes.push_back(grid(p.x + 1.6 + 2.2 * nth, p.y));
            continue;
        }
        // On its level part, the longest; none: in the middle.
        Point from = c.line.front(), to = c.line.back();
        double best = 0.0;
        for (std::size_t i = 0; i + 1 < c.line.size(); ++i)
            if (std::abs(c.line[i].y - c.line[i + 1].y) < 1e-6 && c.line[i + 1].x - c.line[i].x > best) {
                best = c.line[i + 1].x - c.line[i].x;
                from = c.line[i];
                to = c.line[i + 1];
            }
        const double share = (nth + 0.5) / std::max(1, c.brakes);
        out.brakes.push_back(grid(from.x + (to.x - from.x) * share, from.y + (to.y - from.y) * share));
    }
    out.left = std::min(grid(border_left, 0).x, grid(border_right, 0).x);
    out.right = std::max(grid(border_left, 0).x, grid(border_right, 0).x);
    out.top = high;
    out.bottom = low;
    layout.view[0] = out.left - stub - 0.4;
    layout.view[1] = low - 1.1;
    layout.view[2] = out.right + stub + 0.4;
    layout.view[3] = high + 1.1;
    layout.finish();
    return out;
}

} // namespace openrts::dispatch
