// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openRTS's corrections of a route's stations (route_corrections.hpp).

#include <openrts/signalling/route_corrections.hpp>

#include <openrts/signalling/canonical.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <charconv>
#include <set>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

namespace {

// "tile x,tile z,uid"
std::optional<RouteCorrections::Place> place_from(const std::string_view text) {
    RouteCorrections::Place p;
    const auto a = text.find(','), b = a == std::string_view::npos ? a : text.find(',', a + 1);
    if (b == std::string_view::npos) return std::nullopt;
    const auto whole = [](const std::string_view s, auto& out) {
        const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
        return r.ec == std::errc{} && r.ptr == s.data() + s.size();
    };
    if (!whole(text.substr(0, a), p.tile_x) || !whole(text.substr(a + 1, b - a - 1), p.tile_z) || !whole(text.substr(b + 1), p.uid)) return std::nullopt;
    return p;
}

// What the map's labels call such a dead end.
constexpr const char* safety_words[] = {"предохр", "улавл", "сбрасыв"};
// A shorter one is what the map left of a track taken up, no dead end at all.
constexpr double shortest_trap = 5.0;

std::string text_of(const RouteCorrections::Place& p) {
    return std::to_string(p.tile_x) + "," + std::to_string(p.tile_z) + "," + std::to_string(p.uid);
}

std::uint32_t far_end(const RouteTrack& t, const std::uint32_t piece, const std::uint32_t node) {
    return t.pieces[piece].a == node ? t.pieces[piece].b : t.pieces[piece].a;
}

bool signalled(const RouteTrack& t, const std::uint32_t piece) {
    return std::any_of(t.signals.begin(), t.signals.end(), [&](const RouteTrack::Signal& s) { return s.piece == piece && !s.name.empty(); });
}

// A way of the switch that is nothing but a short dead end.
bool dead_end(const RouteTrack& t, const std::uint32_t v, const std::uint32_t p) {
    if (p == no_piece || p >= t.pieces.size()) return false;
    const auto far = far_end(t, p, v);
    return far != v && far < t.nodes.size() && !t.nodes[far].junction && t.nodes[far].count == 1 && t.pieces[p].length <= longest_trap && !signalled(t, p);
}

// Which of the switch's pieces is one, 1 or 2; 0: neither, or both.
std::uint8_t dead_way(const RouteTrack& t, const std::uint32_t v) {
    const bool one = dead_end(t, v, t.nodes[v].pieces[1]), other = dead_end(t, v, t.nodes[v].pieces[2]);
    return one == other ? std::uint8_t{0} : one ? std::uint8_t{1} : std::uint8_t{2};
}

// Do trains come to node `v` by piece `p` past a named signal, over `more` switches before it at most?
bool guarded(const RouteTrack& t, const std::uint32_t p, const std::uint32_t v, const int more) {
    if (p == no_piece || p >= t.pieces.size()) return false;
    const auto& piece = t.pieces[p];
    const int toward = piece.b == v ? +1 : -1;
    if (std::any_of(t.signals.begin(), t.signals.end(), [&](const RouteTrack::Signal& s) { return s.piece == p && s.dir == toward && !s.name.empty(); })) return true;
    const auto far = far_end(t, p, v);
    if (more == 0 || far == v || far >= t.nodes.size() || !t.nodes[far].junction) return false;
    const auto& n = t.nodes[far];
    return n.pieces[0] == p ? guarded(t, n.pieces[1], far, more - 1) || guarded(t, n.pieces[2], far, more - 1) : guarded(t, n.pieces[0], far, more - 1);
}

} // namespace

std::optional<RouteCorrections> parse_route_corrections(const std::string_view text, std::string* error) {
    const auto fail = [&](std::string what) {
        if (error) *error = std::move(what);
        return std::optional<RouteCorrections>();
    };
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) return fail(parsed.error);
    const auto& root = *parsed.value;
    if (!root.is_object()) return fail("not an object");
    RouteCorrections out;
    for (const auto& [key, value] : root.members) {
        auto* const stretches = key == "semi_automatic_block" ? &out.semi_automatic_block
                                : key == "automatic_block"    ? &out.automatic_block
                                : key == "four_aspect_block"  ? &out.four_aspect_block
                                : key == "three_aspect_block" ? &out.three_aspect_block
                                                              : nullptr;
        if (stretches) {
            if (!value.is_array() || value.items.empty()) return fail(key + " (" + value.where() + "): a list of \"<station> — <station>\"");
            auto& list = *stretches;
            for (const auto& item : value.items) {
                if (!item.is_string() || item.string.find(" — ") == std::string::npos) return fail(key + " (" + value.where() + "): a stretch's \"<station> — <station>\"");
                if (std::find(list.begin(), list.end(), item.string) == list.end()) list.push_back(item.string);
            }
            continue;
        }
        if (key == "humps") {
            std::string wrong;
            if (!parse_humps(value, out.humps, wrong)) return fail(std::move(wrong));
            continue;
        }
        if (key == "group_signals") {
            std::string wrong;
            if (!parse_group_signals(value, out.group_signals, wrong)) return fail(std::move(wrong));
            continue;
        }
        if (key != "trap_switches" && key != "ordinary_switches")
            return fail("\"" + key + "\" (" + value.where() + ") is not known (trap_switches, ordinary_switches, semi_automatic_block, automatic_block, four_aspect_block, three_aspect_block, humps, group_signals)");
        if (!value.is_object()) return fail(key + ": not an object (" + value.where() + ")");
        for (const auto& [station, places] : value.members) {
            const auto what = key + ": station \"" + station + "\" (" + places.where() + ")";
            if (!places.is_array() || places.items.empty()) return fail(what + ": a list of \"tile x,tile z,uid\"");
            auto& list = (key == "trap_switches" ? out.trap_switches : out.ordinary_switches)[station];
            for (const auto& item : places.items) {
                const auto place = item.is_string() ? place_from(item.string) : std::nullopt;
                if (!place) return fail(what + ": a junction's \"tile x,tile z,uid\"");
                if (std::find(list.begin(), list.end(), *place) == list.end()) list.push_back(*place);
            }
        }
    }
    return out;
}

std::string route_corrections_path(const std::string_view route) {
    const auto slash = route.find_last_of("/\\");
    const auto name = slash == std::string_view::npos ? route : route.substr(slash + 1);
    return "GLOBAL/OPENRTS/SIGNALLING/" + std::string(name) + ".json5";
}

RouteCorrections load_route_corrections(const core::Vfs& vfs, const std::string_view route, std::vector<std::string>* notes) {
    const auto name = route_corrections_path(route);
    const auto path = core::VirtualPath::parse(name);
    if (!path || !vfs.exists(*path)) return {};
    std::string error;
    if (const auto text = vfs.read(*path, &error))
        if (auto read = parse_route_corrections(*text, &error)) {
            read->hash = hash_text(*text);
            return std::move(*read);
        }
    if (notes) notes->push_back(name + ": " + error);
    return {};
}

std::vector<std::string> mark_trap_switches(RouteTrack& t, const RouteCorrections& corrections) {
    std::vector<std::string> notes;
    for (const auto& [station, places] : corrections.trap_switches)
        for (const auto& place : places) {
            const auto found = std::find_if(t.nodes.begin(), t.nodes.end(), [&](const RouteTrack::Node& n) {
                return n.junction && n.tile_x == place.tile_x && n.tile_z == place.tile_z && n.uid == place.uid;
            });
            if (found == t.nodes.end()) {
                notes.push_back(trf("the trap switch of «%s» (%s) is not on this map", station.c_str(), text_of(place).c_str()));
                continue;
            }
            const auto v = static_cast<std::uint32_t>(found - t.nodes.begin());
            const auto way = dead_way(t, v);
            if (way == 0) {
                notes.push_back(trf("the trap switch of «%s» (%s) has no short dead end on one of its sides here: it stays an ordinary one",
                                    station.c_str(), text_of(place).c_str()));
                continue;
            }
            found->trap = way;
        }
    return notes;
}

std::vector<std::string> find_trap_switches(RouteTrack& t, const RouteStations& rs, const RouteCorrections& corrections) {
    std::vector<std::string> notes;
    std::set<std::uint32_t> ordinary;
    for (const auto& [station, places] : corrections.ordinary_switches)
        for (const auto& place : places) {
            const auto found = std::find_if(t.nodes.begin(), t.nodes.end(), [&](const RouteTrack::Node& n) {
                return n.junction && n.tile_x == place.tile_x && n.tile_z == place.tile_z && n.uid == place.uid;
            });
            if (found == t.nodes.end())
                notes.push_back(trf("the switch of «%s» (%s) that is no trap switch is not on this map", station.c_str(), text_of(place).c_str()));
            else
                ordinary.insert(static_cast<std::uint32_t>(found - t.nodes.begin()));
        }
    std::vector<char> on_station(t.pieces.size(), 0), named(t.pieces.size(), 0), safety(t.pieces.size(), 0);
    for (const auto& s : rs.stations) {
        for (const auto& span : s.area) on_station[span.piece] = 1;
        for (const auto& track : s.tracks)
            for (const auto& span : track.spans) named[span.piece] = 1;
        for (const auto& cut : s.cuts)
            if (cut.left_out != no_piece) ordinary.insert(cut.left_out);
    }
    for (const auto& w : rs.works) {
        for (const auto& span : w.area) on_station[span.piece] = 0;
        ordinary.insert(w.switches.begin(), w.switches.end());
    }
    for (const auto& mark : t.marks) {
        if (mark.text.starts_with('%')) continue; // САУТ's
        const auto text = station_key(mark.text);
        const bool says = std::any_of(std::begin(safety_words), std::end(safety_words), [&](const char* word) { return text.find(station_key(word)) != std::string::npos; });
        for (const auto& span : mark.spans) (says ? safety : named)[span.piece] = 1;
    }
    for (std::uint32_t v = 0; v < t.nodes.size(); ++v) {
        auto& n = t.nodes[v];
        if (!n.junction || n.by_hand || n.trap != 0 || n.count != 3 || ordinary.contains(v)) continue;
        const auto way = dead_way(t, v);
        if (way == 0) continue;
        const auto dead = n.pieces[way], on = n.pieces[3 - way];
        if (on == no_piece || !on_station[dead] || !guarded(t, n.pieces[0], v, 4)) continue;
        if (!safety[dead]) {
            const auto next = far_end(t, on, v);
            const double length = t.pieces[dead].length;
            if (named[dead] || length < shortest_trap || next == v || next >= t.nodes.size() || !t.nodes[next].junction) continue;
            const bool joins = t.nodes[next].pieces[0] != on && t.pieces[on].length <= 150.0 && !signalled(t, on);
            if (length > bare_trap && !joins) continue;
        }
        n.trap = way;
    }
    return notes;
}

} // namespace openrts::signalling
