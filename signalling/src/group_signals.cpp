// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The group signals of a line (include/openrts/signalling/group_signals.hpp).

#include <openrts/signalling/group_signals.hpp>

#include "way_over.hpp"

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <charconv>
#include <optional>
#include <tuple>

namespace openrts::signalling {

using ui::trf;

namespace {

constexpr std::size_t most_edges = 64;  // of a way back, as RouteSearch::max_edges
constexpr std::size_t most_walks = 4000; // back from one mast

// Routes of the kind start from it.
[[nodiscard]] bool starts(const SignalKind signal, const RouteKind kind) {
    const bool for_trains = signal == SignalKind::exit || signal == SignalKind::route;
    return kind == RouteKind::train ? for_trains : for_trains || signal == SignalKind::shunt;
}

// "4" before "28", "28А" after "28": by the number, then by the letters.
[[nodiscard]] std::pair<int, std::string> number_order(const std::string& number) {
    int n = 0;
    const auto r = std::from_chars(number.data(), number.data() + number.size(), n);
    return {r.ec == std::errc{} ? n : 1'000'000, number};
}

struct Finder {
    const Infrastructure& in;
    const Signal& mast;
    RouteKind kind;
    std::vector<GroupSignal::Way> found;
    std::vector<std::uint32_t> path; // from the mast back
    std::vector<SwitchSetting> switches;
    std::size_t walks = 0;

    [[nodiscard]] std::pair<std::uint32_t, std::int64_t> worth(const std::vector<SwitchSetting>& over, const std::vector<std::uint32_t>& edges) const {
        std::uint32_t turns = 0;
        for (const auto& w : over) turns += !w.flank && in.diverges(w.sw, w.minus) ? 1 : 0;
        std::int64_t mm = 0;
        for (const auto e : edges) mm += in.edges[e].length_mm;
        return {turns, mm};
    }

    void onto(const SectionId track, const int back) {
        const auto same = std::find_if(found.begin(), found.end(), [&](const GroupSignal::Way& w) { return w.track == track; });
        if (same != found.end() && worth(same->switches, same->path) <= worth(switches, path)) return;
        GroupSignal::Way way;
        way.track = track;
        way.dir = static_cast<std::int8_t>(-back);
        way.path.assign(path.rbegin(), path.rend());
        way.switches.assign(switches.rbegin(), switches.rend());
        for (const auto e : way.path)
            if (const auto sec = in.edges[e].section; way.sections.empty() || way.sections.back() != sec) way.sections.push_back(sec);
        const auto own = way.switches;
        for (const auto& w : own)
            if (const auto pair = in.at(w.sw).pair; pair != SwitchId::none && std::none_of(own.begin(), own.end(), [&](const SwitchSetting& o) { return o.sw == pair; }))
                way.switches.push_back({pair, w.minus, true});
        if (same == found.end()) found.push_back(std::move(way));
        else *same = std::move(way);
    }

    // Back from `node`, come to over `came`; `back`: the way the walk runs, against the mast's trains.
    void walk(const std::uint32_t node, int back, const std::uint32_t came) {
        if (path.size() > most_edges || ++walks > most_walks) return;
        const auto next = in.ways(node, back, came);
        const auto sw = in.nodes[node].sw;
        for (const auto edge : next) {
            if (edge == no_edge || std::find(path.begin(), path.end(), edge) != path.end()) continue;
            const auto set = [&]() -> SwitchSetting {
                if (sw == SwitchId::none) return {};
                const auto& w = in.at(sw);
                return {sw, came == w.minus || edge == w.minus, false};
            }();
            if (sw != SwitchId::none && in.at(sw).trap && in.at(sw).plus == edge) continue; // its dead end
            const auto& section = in.at(in.edges[edge].section);
            if (section.station != mast.station || section.kind == SectionKind::block) continue;
            if (sw != SwitchId::none) switches.push_back(set);
            if (section.kind == SectionKind::track) {
                // A track of no number is a piece of rails before the border.
                if (!section.track.empty()) onto(in.edges[edge].section, back);
            } else {
                path.push_back(edge);
                const auto far = in.far_node(edge, back);
                const auto there = in.signal_at(far, -back);
                if (there == SignalId::none || !starts(in.at(there).kind, kind)) walk(far, back, edge);
                path.pop_back();
            }
            if (sw != SwitchId::none) switches.pop_back();
        }
    }
};

// The mast with its ways; none: it is no group signal.
[[nodiscard]] std::optional<GroupSignal> group_at(const Infrastructure& in, const SignalId id) {
    const auto& s = in.at(id);
    if (s.station == StationId::none || s.als_only || s.behind == SectionId::none || in.at(s.behind).kind != SectionKind::switch_area) return std::nullopt;
    GroupSignal g;
    g.signal = id;
    for (const auto kind : {RouteKind::train, RouteKind::shunting}) {
        if (!starts(s.kind, kind)) continue;
        Finder f{in, s, kind, {}, {}, {}};
        f.walk(s.node, -s.dir, no_edge);
        if (f.found.size() < 2) continue;
        for (auto& way : f.found) {
            auto same = std::find_if(g.ways.begin(), g.ways.end(), [&](const GroupSignal::Way& w) { return w.track == way.track; });
            if (same == g.ways.end()) same = g.ways.insert(g.ways.end(), std::move(way));
            (kind == RouteKind::train ? same->train : same->shunting) = true;
        }
    }
    if (g.ways.empty()) return std::nullopt;
    std::sort(g.ways.begin(), g.ways.end(), [&](const GroupSignal::Way& a, const GroupSignal::Way& b) {
        return std::tuple{number_order(in.at(a.track).track), ix(a.track)} < std::tuple{number_order(in.at(b.track).track), ix(b.track)};
    });
    return g;
}

} // namespace

bool parse_group_signals(const core::json5::Value& value, GroupFile& out, std::string& error) {
    const auto fail = [&](std::string what) {
        error = std::move(what);
        return false;
    };
    if (!value.is_object()) return fail("group_signals: not an object (" + value.where() + ")");
    for (const auto& [station, masts] : value.members) {
        const auto what = "group_signals: station \"" + station + "\" (" + masts.where() + ")";
        auto& list = out[station];
        if (masts.is_array() && !masts.items.empty()) {
            for (const auto& mast : masts.items) {
                if (!mast.is_string() || mast.string.empty()) return fail(what + ": a list of signals' names");
                list[mast.string];
            }
        } else if (masts.is_object() && !masts.members.empty()) {
            for (const auto& [name, tracks] : masts.members) {
                if (!tracks.is_array()) return fail(what + ": signal \"" + name + "\": a list of tracks' numbers");
                for (const auto& track : tracks.items) {
                    if (!track.is_string() || track.string.empty()) return fail(what + ": signal \"" + name + "\": a list of tracks' numbers");
                    list[name].push_back(track.string);
                }
                list[name];
            }
        } else return fail(what + ": a list of signals' names, or the tracks' numbers by a signal's name");
    }
    return true;
}

std::vector<GroupSignal> find_group_signals(const Infrastructure& in) {
    std::vector<GroupSignal> groups;
    for (std::size_t i = 0; i < in.signals.size(); ++i)
        if (auto g = group_at(in, static_cast<SignalId>(i))) groups.push_back(std::move(*g));
    return groups;
}

std::optional<GroupSignal> find_group_signal(const Infrastructure& in, const SignalId signal) {
    return signal != SignalId::none && ix(signal) < in.signals.size() ? group_at(in, signal) : std::nullopt;
}

bool edit_group(std::vector<GroupSignal>& groups, const Infrastructure& in, const SignalId signal, const bool on, const std::vector<std::string>& tracks) {
    std::erase_if(groups, [&](const GroupSignal& g) { return g.signal == signal; });
    if (!on) return true;
    auto g = find_group_signal(in, signal);
    if (g && !tracks.empty()) std::erase_if(g->ways, [&](const GroupSignal::Way& w) { return std::find(tracks.begin(), tracks.end(), in.at(w.track).track) == tracks.end(); });
    if (!g || g->ways.empty()) return false;
    groups.insert(std::upper_bound(groups.begin(), groups.end(), signal, [](const SignalId id, const GroupSignal& other) { return id < other.signal; }), std::move(*g));
    return true;
}

std::vector<GroupSignal> derive_group_signals(const GroupFile& file, const Infrastructure& in, std::vector<std::string>* const notes) {
    std::vector<GroupSignal> groups;
    const auto note = [&](std::string text) {
        if (notes) notes->push_back(std::move(text));
    };
    for (const auto& [station, masts] : file) {
        if (in.station(station) == StationId::none) {
            note(trf("the group signals of «%s»: there is no such station on this map", station.c_str()));
            continue;
        }
        for (const auto& [name, tracks] : masts) {
            const auto id = in.signal(station + ":" + name);
            if (id == SignalId::none) {
                note(trf("the group signals of «%s»: there is no signal %s", station.c_str(), name.c_str()));
                continue;
            }
            auto g = group_at(in, id);
            if (!g) {
                note(trf("the group signals of «%s»: no two tracks with no signal of their own lead to signal %s", station.c_str(), name.c_str()));
                continue;
            }
            for (const auto& track : tracks)
                if (std::none_of(g->ways.begin(), g->ways.end(), [&](const GroupSignal::Way& w) { return in.at(w.track).track == track; }))
                    note(trf("the group signals of «%s»: track %s with no signal of its own does not lead to signal %s", station.c_str(), track.c_str(), name.c_str()));
            if (!tracks.empty()) std::erase_if(g->ways, [&](const GroupSignal::Way& w) { return std::find(tracks.begin(), tracks.end(), in.at(w.track).track) == tracks.end(); });
            if (!g->ways.empty()) groups.push_back(std::move(*g));
        }
    }
    std::sort(groups.begin(), groups.end(), [](const GroupSignal& a, const GroupSignal& b) { return a.signal < b.signal; });
    return groups;
}

int dir_over(const Infrastructure& in, const GroupSignal::Way& way, const std::size_t place) {
    int dir = way.dir;
    for (std::size_t i = 0; i < place && i < way.path.size(); ++i)
        if (in.nodes[in.far_node(way.path[i], dir)].turns) dir = -dir;
    return dir;
}

const GroupSignal* Infrastructure::group_of(const SignalId signal) const {
    const auto it = std::lower_bound(groups.begin(), groups.end(), signal, [](const GroupSignal& g, const SignalId id) { return g.signal < id; });
    return it != groups.end() && it->signal == signal ? &*it : nullptr;
}

void Infrastructure::set_groups(std::vector<GroupSignal> given) {
    groups = std::move(given);
    std::sort(groups.begin(), groups.end(), [](const GroupSignal& a, const GroupSignal& b) { return a.signal < b.signal; });
    find_guards(); // guard_ anew
    find_leads();
}

void Infrastructure::find_leads() {
    if (groups.empty()) return;
    const auto crossed = crossings_at(*this);
    const auto roads = roads_at(*this);
    const auto traps = std::any_of(switches.begin(), switches.end(), [](const Switch& w) { return w.trap; }) ? traps_at(*this) : TrapsAt{};
    const auto beside = beside_at(*this);
    for (auto& g : groups)
        for (auto& w : g.ways) {
            const WayOver way{{&w.path, nullptr}, w.sections, w.switches, w.track};
            w.crossings = crossings_over(*this, crossed, way);
            w.roads = roads_over(*this, roads, way);
            w.guards = guards_over(*this, traps, way);
            w.beside = beside_over(*this, beside, way);
            if (!w.guards.empty() && guard_.empty()) guard_.assign(switches.size(), false);
            for (const auto& guard : w.guards) guard_[ix(guard.sw)] = true;
        }
}

const GroupSignal::Way* Infrastructure::lead_of(const RouteId route, const SectionId track) const {
    if (track == SectionId::none || ix(route) >= routes.size()) return nullptr;
    const auto& r = routes[ix(route)];
    const auto* const group = r.beyond_entry ? nullptr : group_of(r.start);
    const auto* const way = group ? group->from(track, r.kind) : nullptr;
    if (!way) return nullptr;
    for (const auto sec : way->sections)
        if (sec == r.destination || std::find(r.sections.begin(), r.sections.end(), sec) != r.sections.end()) return nullptr;
    const auto against = [&](const SwitchId sw, const bool minus) {
        return std::any_of(r.switches.begin(), r.switches.end(), [&](const SwitchSetting& w) { return w.sw == sw && w.minus != minus; }) ||
               [&] {
                   const auto guards = guards_of(route);
                   return std::any_of(guards.begin(), guards.end(), [&](const RouteGuard& g) { return g.sw == sw && g.minus != minus; });
               }();
    };
    if (std::any_of(way->switches.begin(), way->switches.end(), [&](const SwitchSetting& w) { return against(w.sw, w.minus); }) ||
        std::any_of(way->guards.begin(), way->guards.end(), [&](const RouteGuard& g) { return against(g.sw, g.minus); }))
        return nullptr;
    return way;
}

} // namespace openrts::signalling
