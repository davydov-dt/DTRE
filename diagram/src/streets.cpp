// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The ladders of switches (builder_work.hpp, Street; testers 2026-12-28 on Краснодар-1's west throat:
// tracks 13-18 leave one slanting line, 7-12 each by a step of its own, «7–12, да, как у 13–18»).
//
// A switch stands on the row of its line, by its stem, its plus or its minus (rows.cpp, place_free_nodes).
// A piece of a ladder between two of its switches 140 m long or more is such a line itself, and so is the
// track past its last switch, in line with it: the switches along it all stood on its row, and the tracks
// they send off climbed from there, one row, two, five. Here a ladder is found as one: a chain of switches,
// each entered by its stem from the one before, each with a track (or a smaller fan) on the same side; every
// one of them then stands on that track's row, and the way between two is a diagonal.

#include "builder_work.hpp"

#include <algorithm>
#include <map>
#include <tuple>

namespace openrts::diagram::detail {
namespace {

constexpr double longest_link = 200.0; // metres between two of its switches (37-39-45: 91 and 152)

int port_at(const Node& n, const std::uint32_t e) {
    for (int k = 0; k < 3; ++k)
        if (n.ports[k] == e) return k;
    return -1;
}

class Finder {
public:
    explicit Finder(const Work& w) : w_(w), slip_(w.nodes.size(), 0) {
        for (const auto& sp : w.slips)
            for (const auto v : {sp.lw, sp.le, sp.dw, sp.de})
                if (v < slip_.size()) slip_[v] = 1;
    }

    [[nodiscard]] std::uint32_t run_at(const std::uint32_t v, const int port) const {
        const auto e = w_.nodes[v].ports[port];
        return e == none ? none : w_.edges[e].run;
    }
    // The switch a run from v leads to by its stem; none.
    [[nodiscard]] std::uint32_t switch_past(const std::uint32_t v, const std::uint32_t r) const {
        const auto& R = w_.runs[r];
        if (R.first == R.last) return none;
        const bool from_first = R.first == v;
        const auto far = from_first ? R.last : R.first;
        const auto& n = w_.nodes[far];
        if (n.kind != Node::Kind::switch_ || slip_[far]) return none;
        return port_at(n, from_first ? R.edges.back() : R.edges.front()) == 0 ? far : none;
    }
    // The run whose row the way by that port lies on: its own, else the one the switch past it stands on.
    [[nodiscard]] std::uint32_t way(const std::uint32_t v, const int port) const {
        const auto r = run_at(v, port);
        if (r == none || w_.runs[r].first == w_.runs[r].last) return none;
        if (w_.runs[r].unit >= 0) return r;
        const auto far = switch_past(v, r);
        if (far == none) return none;
        for (const int p : {main_port(w_, far), 1, 2})
            if (const auto on = p > 0 ? run_at(far, p) : none; on != none && w_.runs[on].unit >= 0) return on;
        return none;
    }
    // The ladder's next switch from v by that port.
    [[nodiscard]] std::uint32_t next(const std::uint32_t v, const int port) const {
        const auto r = run_at(v, port);
        if (r == none || w_.runs[r].length > longest_link || w_.runs[r].track >= 0) return none;
        return switch_past(v, r);
    }
    [[nodiscard]] int row(const std::uint32_t run) const { return w_.units[static_cast<std::size_t>(w_.runs[run].unit)].row; }

    // The longest ladder from v on by `port`, its rows going `dir`; no switches: none.
    const Street& from(const std::uint32_t v, const int port, const int dir) {
        const auto key = std::make_tuple(v, port, dir);
        if (const auto it = found_.find(key); it != found_.end()) return it->second;
        found_[key]; // round a loop: none
        Street best;
        const int side = 3 - port;
        const auto& n = w_.nodes[v];
        const int main = main_port(w_, v);
        const auto on = n.kind == Node::Kind::switch_ && !slip_[v] && n.ports[0] != none && (main == 0 || main == side) ? way(v, side) : none;
        if (on != none) {
            if (const auto to = next(v, port); to != none)
                for (const int p : {1, 2})
                    if (const Street& s = from(to, p, dir);
                        !s.switches.empty() && s.switches.size() + 1 > best.switches.size() && (row(s.switches.front().run) - row(on)) * dir > 0)
                        best = s;
            if (best.switches.empty()) best.last = way(v, port);
            if (best.last != none && (!best.switches.empty() || (row(best.last) - row(on)) * dir > 0)) {
                best.dir = dir;
                best.switches.insert(best.switches.begin(), {v, side, on});
            } else {
                best = {};
            }
        }
        return found_[key] = std::move(best);
    }

    // One switch by itself, entered from a line on the far side of both the ways it sends off (testers 2026-12-29,
    // Березовский's tracks 10 and 11 past М7: «сделай просто двумя параллельными линиями» — the nearer one ran on in
    // the line's row and went down to its own only at its end).
    [[nodiscard]] bool alone(const Street& s) const {
        if (s.switches.size() != 1) return false;
        const auto& at = s.switches.front();
        const auto lead = run_at(at.node, 0);
        return lead != none && w_.runs[lead].unit >= 0 && w_.runs[at.run].unit >= 0 && run_at(at.node, at.side) == at.run &&
               run_at(at.node, 3 - at.side) == s.last && (row(at.run) - row(lead)) * s.dir > 0;
    }

private:
    const Work& w_;
    std::vector<char> slip_;
    std::map<std::tuple<std::uint32_t, int, int>, Street> found_;
};

} // namespace

int street_row(const Work& w, const Street::Switch& s) { return w.units[static_cast<std::size_t>(w.runs[s.run].unit)].row; }

bool street_in_order(const Work& w, const Street& street) {
    for (std::size_t i = 0; i < street.switches.size(); ++i) {
        const int next = i + 1 < street.switches.size() ? street_row(w, street.switches[i + 1])
                                                        : w.units[static_cast<std::size_t>(w.runs[street.last].unit)].row;
        if ((next - street_row(w, street.switches[i])) * street.dir <= 0) return false;
    }
    return true;
}

std::vector<Street> find_streets(const Work& w, const std::size_t least) {
    Finder finder(w);
    std::vector<Street> all;
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v)
        for (const int port : {1, 2})
            for (const int dir : {-1, +1})
                if (const Street& s = finder.from(v, port, dir); s.switches.size() >= std::max(least, least_ladder) || (least < least_ladder && finder.alone(s)))
                    all.push_back(s);
    // The longest first; a switch in one only.
    std::stable_sort(all.begin(), all.end(), [&](const Street& a, const Street& b) {
        const auto key = [&](const Street& s) {
            return std::make_tuple(-static_cast<long long>(s.switches.size()), w.nodes[s.switches.front().node].s, s.switches.front().node, s.dir);
        };
        return key(a) < key(b);
    });
    std::vector<Street> out;
    std::map<std::uint32_t, std::uint32_t> on; // by switch: the run whose row it takes
    for (auto& s : all) {
        if (std::any_of(s.switches.begin(), s.switches.end(), [&](const auto& x) { return on.contains(x.node); })) continue;
        for (const auto& x : s.switches) on[x.node] = x.run;
        out.push_back(std::move(s));
    }
    // A way sent off to another ladder's switch goes by the row that one takes.
    for (std::size_t round = 0; round < out.size() + 1; ++round) {
        bool changed = false;
        for (auto& s : out) {
            const auto resolve = [&](const std::uint32_t v, const int port, std::uint32_t& run) {
                const auto r = finder.run_at(v, port);
                if (r == none || w.runs[r].unit >= 0) return;
                const auto it = on.find(finder.switch_past(v, r));
                if (it == on.end() || it->second == run) return;
                run = it->second;
                changed = true;
            };
            for (auto& x : s.switches) {
                resolve(x.node, x.side, x.run);
                on[x.node] = x.run;
            }
            resolve(s.switches.back().node, 3 - s.switches.back().side, s.last);
        }
        if (!changed) break;
    }
    std::erase_if(out, [&](const Street& s) { return !street_in_order(w, s); });
    return out;
}

} // namespace openrts::diagram::detail
