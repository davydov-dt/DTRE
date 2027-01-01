// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The flank protection of routes (include/openrts/signalling/flanks.hpp).

#include <openrts/signalling/flanks.hpp>

#include "way_over.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace openrts::signalling {

namespace {

// A track joining a way is walked out this many edges at most: the longest throat has not half as many.
constexpr std::size_t walk_limit = 256;

// Does a mast stand there that holds back trains running `dir`?
SignalId mast_at(const Infrastructure& in, const std::uint32_t node, const int dir) {
    const auto id = in.signal_at(node, dir);
    return id == SignalId::none || in.at(id).als_only || in.at(id).through ? SignalId::none : id;
}

bool has(const std::vector<SectionId>& list, const SectionId id) { return std::find(list.begin(), list.end(), id) != list.end(); }

} // namespace

std::vector<FlankEnd> flank_walk(const Infrastructure& in, const SwitchId at, const bool minus) {
    std::vector<FlankEnd> ends;
    const auto add = [&](const FlankEnd& e) {
        const auto same = [&](const FlankEnd& o) { return o.kind == e.kind && o.sw == e.sw && o.minus == e.minus && o.signal == e.signal; };
        if (std::none_of(ends.begin(), ends.end(), same)) ends.push_back(e);
    };
    const auto& from = in.at(at);
    const auto first = minus ? from.minus : from.plus;
    if (first == no_edge) return ends;
    std::vector<std::pair<std::uint32_t, int>> open{{first, in.edges[first].a == from.node ? +1 : -1}}; // an edge, the way outward over it
    std::set<std::uint32_t> seen;
    while (!open.empty()) {
        const auto [edge, way] = open.back();
        open.pop_back();
        if (!seen.insert(edge).second) continue;
        if (in.at(in.edges[edge].section).kind == SectionKind::block || seen.size() > walk_limit) {
            add({FlankKind::border});
            continue;
        }
        int dir = way;
        const auto node = in.far_node(edge, dir);
        if (const auto mast = mast_at(in, node, -dir); mast != SignalId::none) {
            add({FlankKind::signal, SwitchId::none, false, mast});
            continue;
        }
        if (const auto sw = in.nodes[node].sw; sw != SwitchId::none) {
            const auto& w = in.at(sw);
            if (sw == at) continue; // back to where it began
            if (edge == w.stem) {
                // Whatever way it lies, what comes over it comes on: it protects nothing, what is past it may.
                for (const auto on : {w.plus, w.minus})
                    if (on != no_edge) open.push_back({on, in.edges[on].a == node ? +1 : -1});
                continue;
            }
            const bool away = edge == w.plus; // to the minus, when the way joins by its plus
            const bool crossover = w.pair == at;
            add({crossover ? FlankKind::crossover : w.trap && !away ? FlankKind::trap : FlankKind::other, sw, away, SignalId::none});
            continue;
        }
        const auto on = in.ways(node, dir, edge);
        if (on[0] == no_edge && on[1] == no_edge) add({in.nodes[node].station == StationId::none ? FlankKind::border : FlankKind::dead_end});
        for (const auto next : on)
            if (next != no_edge) open.push_back({next, dir});
    }
    return ends;
}

TrapsAt traps_at(const Infrastructure& in) {
    TrapsAt traps;
    for (std::size_t i = 0; i < in.switches.size(); ++i)
        for (const bool minus : {false, true})
            for (const auto& end : flank_walk(in, static_cast<SwitchId>(i), minus))
                if (end.kind == FlankKind::trap) traps[{static_cast<SwitchId>(i), minus}].push_back(end.sw);
    return traps;
}

std::vector<RouteGuard> guards_over(const Infrastructure& in, const TrapsAt& traps, const WayOver& way) {
    std::vector<RouteGuard> list;
    const auto on_way = [&](const SwitchId sw) { return std::any_of(way.switches.begin(), way.switches.end(), [&](const SwitchSetting& w) { return w.sw == sw; }); };
    for (const auto& w : way.switches) {
        const auto it = w.flank ? traps.end() : traps.find({w.sw, !w.minus});
        if (it == traps.end()) continue;
        const auto place = std::find(way.sections.begin(), way.sections.end(), in.at(w.sw).section);
        if (place == way.sections.end()) continue;
        const auto k = static_cast<std::uint32_t>(place - way.sections.begin());
        // A trap switch of a crossover lies as its other one does.
        for (const auto trap : it->second)
            for (const auto sw : {trap, in.at(trap).pair}) {
                if (sw == SwitchId::none || on_way(sw)) continue;
                const auto same = std::find_if(list.begin(), list.end(), [&](const RouteGuard& g) { return g.sw == sw; });
                if (same == list.end()) list.push_back({sw, false, k});
                else same->section = std::max(same->section, k); // held till the last switch it protects is let go
            }
    }
    return list;
}

void Infrastructure::find_guards() {
    guards_of_.clear();
    guards_found_.clear();
    guard_.clear();
    // The author's own (AuthorRules::OfRoute) after those found.
    const bool said = std::any_of(author.routes.begin(), author.routes.end(), [](const auto& r) { return !r.add.empty() || !r.remove.empty(); });
    if (!said && std::none_of(switches.begin(), switches.end(), [](const Switch& w) { return w.trap; })) return;
    guards_of_.assign(routes.size(), {});
    guard_.assign(switches.size(), false);
    const auto traps = traps_at(*this);
    if (traps.empty() && !said) return;
    for (std::size_t i = 0; i < routes.size(); ++i) {
        const auto& r = routes[i];
        guards_of_[i] = guards_over(*this, traps, {{&r.path, &r.tail}, r.sections, r.switches, r.destination});
        for (const auto& g : guards_of_[i]) guard_[ix(g.sw)] = true;
    }
    if (!said) return;
    for (const auto& of : author.routes) {
        if (ix(of.route) >= routes.size() || (of.add.empty() && of.remove.empty())) continue;
        const auto& r = routes[ix(of.route)];
        auto& list = guards_of_[ix(of.route)];
        guards_found_[of.route] = list;
        const auto both = [&](const SwitchId sw, const auto& each) { // a crossover's two are thrown as one
            each(sw);
            if (switches[ix(sw)].pair != SwitchId::none) each(switches[ix(sw)].pair);
        };
        for (const auto one : of.remove) both(one, [&](const SwitchId sw) { std::erase_if(list, [&](const RouteGuard& g) { return g.sw == sw; }); });
        for (const auto& one : of.add)
            both(one.sw, [&](const SwitchId sw) {
                if (std::any_of(r.switches.begin(), r.switches.end(), [&](const SwitchSetting& w) { return w.sw == sw; })) return; // the route's own
                std::erase_if(list, [&](const RouteGuard& g) { return g.sw == sw; });
                // Held till the last switch of the way it keeps others from is let go; one that keeps nobody from any, to the route's end.
                std::uint32_t k = static_cast<std::uint32_t>(r.sections.empty() ? 0 : r.sections.size() - 1), found = 0;
                bool any = false;
                for (const auto& w : r.switches) {
                    const auto place = std::find(r.sections.begin(), r.sections.end(), switches[ix(w.sw)].section);
                    if (w.flank || place == r.sections.end()) continue;
                    for (const auto& end : flank_walk(*this, w.sw, !w.minus))
                        if (end.sw == sw) found = std::max(found, static_cast<std::uint32_t>(place - r.sections.begin())), any = true;
                }
                list.push_back({sw, one.minus, any ? found : k});
            });
    }
    for (std::size_t i = 0; i < guard_.size(); ++i) guard_[i] = false;
    for (const auto& list : guards_of_)
        for (const auto& g : list) guard_[ix(g.sw)] = true;
}

std::span<const RouteGuard> Infrastructure::guards_found(const RouteId id) const {
    const auto it = guards_found_.find(id);
    return it != guards_found_.end() ? std::span<const RouteGuard>(it->second) : guards_of(id);
}

std::span<const RouteGuard> Infrastructure::guards_of(const RouteId id) const {
    return ix(id) < guards_of_.size() ? std::span<const RouteGuard>(guards_of_[ix(id)]) : std::span<const RouteGuard>();
}

const RouteInstance* flank_holder(const Infrastructure& in, const State& st, const SwitchId sw, const RouteInstanceId but) {
    if (!in.guard(sw)) return nullptr;
    for (const auto& inst : st.routes) {
        if (inst.id == but || inst.phase == Phase::waiting || inst.phase == Phase::beyond) continue;
        for (const auto& g : in.guards_of(inst.route))
            if (g.sw == sw && g.section < inst.progress.size() && inst.progress[g.section] < 2) return &inst;
        if (const auto* const lead = lead_of(in, inst))
            for (const auto& g : lead->guards)
                if (g.sw == sw && inst.lead[g.section] < 2) return &inst;
    }
    return nullptr;
}

bool stand_together(const Infrastructure& in, const RouteId a, const RouteId b) {
    const auto& r = in.at(a);
    const auto& o = in.at(b);
    for (const auto sec : r.sections)
        if (has(o.sections, sec)) return false;
    const auto against = [&](const SwitchId sw, const bool minus, const RouteId other) {
        for (const auto& w : in.at(other).switches)
            if (w.sw == sw && w.minus != minus) return true;
        for (const auto& g : in.guards_of(other))
            if (g.sw == sw && g.minus != minus) return true;
        return false;
    };
    for (const auto& w : r.switches)
        if (against(w.sw, w.minus, b)) return false;
    for (const auto& g : in.guards_of(a))
        if (against(g.sw, g.minus, b)) return false;
    for (const auto& p : in.crossings_of(a))
        for (const auto& q : in.crossings_of(b))
            if (p.crossing == q.crossing && p.side != q.side) return false;
    return true;
}

FlankReport flank_report(const Infrastructure& in) {
    FlankReport report;
    // The routes over each switch, by the way of it they take.
    std::vector<std::array<std::vector<RouteId>, 2>> over(in.switches.size());
    for (std::size_t i = 0; i < in.routes.size(); ++i) {
        const auto id = static_cast<RouteId>(i);
        if (in.routes[i].beyond_entry) continue;
        for (const auto& w : in.routes[i].switches)
            if (!w.flank) over[ix(w.sw)][w.minus ? 1 : 0].push_back(id);
        if (!in.guards_of(id).empty()) ++report.guarded_routes;
    }
    for (std::size_t i = 0; i < in.switches.size(); ++i)
        for (const bool minus : {false, true}) {
            const auto& routes = over[i][minus ? 0 : 1]; // the other track joins by the way they do not take
            if (routes.empty()) continue;
            ++report.places;
            std::set<FlankKind> kinds;
            for (const auto& end : flank_walk(in, static_cast<SwitchId>(i), minus)) {
                kinds.insert(end.kind);
                if (end.kind != FlankKind::other) continue;
                FlankDoubt d{.at = static_cast<SwitchId>(i), .at_minus = minus, .sw = end.sw, .minus = end.minus, .routes = routes.size()};
                for (const auto a : routes)
                    for (const auto b : over[ix(end.sw)][end.minus ? 0 : 1]) {
                        if (a == b || !stand_together(in, a, b)) continue;
                        if (d.lost++ == 0) d.route = a, d.other = b;
                    }
                report.doubts.push_back(d);
            }
            report.border += kinds.contains(FlankKind::border);
            report.signal += kinds.contains(FlankKind::signal);
            report.dead_end += kinds.contains(FlankKind::dead_end);
            report.crossover += kinds.contains(FlankKind::crossover);
            report.trap += kinds.contains(FlankKind::trap);
        }
    return report;
}

} // namespace openrts::signalling
