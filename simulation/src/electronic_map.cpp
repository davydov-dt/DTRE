// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/electronic_map.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <set>
#include <cctype>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>
#include <queue>
#include <utility>

#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/station_routes.hpp>

namespace openrts::simulation {

namespace {

// A vector node reached in a search: its travel direction, where the way
// came onto it, how far that is from the start, the visit it came from,
// and the cost added on the way for the switches taken against how they
// lie (way(): nearest's against_cost).
struct Visit {
    std::uint32_t node{};
    bool forward = true;
    double entry{};
    double distance{};
    std::int32_t parent = -1;
    double penalty{};
};

struct Arrival {
    std::uint32_t node{};
    bool forward = true;
    int against = 0; // facing junctions passed on a branch they are not set for
};

// The vector nodes reached leaving `from` at its end in `forward`, through
// the junctions between: every branch of a facing junction (only its
// MainRoute with `main_only`), the trunk of a trailing one. Pins as
// track_traveller.cpp's follow() reads them: to a vector node, direction 1
// onto its start going forward; to a junction, 1 onto its trunk (facing).
void arrivals(const TrackNetwork& network, const std::uint32_t from, const bool forward, const bool main_only, std::vector<Arrival>& out,
              const bool as_set = false) {
    out.clear();
    const auto* node = network.node(from);
    if (!node || node->pins.size() < 2) return;
    struct Pending {
        formats::TrackPin pin;
        int depth{};
        int against{};
    };
    std::vector<Pending> stack{{node->pins[forward ? 1 : 0], 0, 0}};
    while (!stack.empty()) {
        const auto pending = stack.back();
        stack.pop_back();
        if (pending.depth > 32) continue;
        const auto* target = network.node(pending.pin.node);
        if (!target) continue;
        if (target->kind == formats::TrackNodeKind::vector) {
            out.push_back({target->index, pending.pin.direction == 1, pending.against});
            continue;
        }
        if (target->kind != formats::TrackNodeKind::junction || target->pins.size() < 2) continue;
        if (pending.pin.direction == 1) {
            const auto* state = network.junction(target->index);
            // `as_set`: the branch the junction is set for (the train's way).
            const std::uint32_t main = state ? (as_set ? state->selected : state->main_route) : 0;
            for (std::size_t b = 1; b < target->pins.size(); ++b) {
                if (main_only && b - 1 != main) continue;
                const bool against = state && b - 1 != state->selected;
                stack.push_back({target->pins[b], pending.depth + 1, pending.against + (against ? 1 : 0)});
            }
        } else {
            stack.push_back({target->pins[0], pending.depth + 1, pending.against});
        }
    }
}

[[nodiscard]] double node_length(const TrackNetwork& network, const std::uint32_t node) {
    const auto* n = network.node(node);
    return n ? n->length : 0.0;
}

// Dijkstra over the vector nodes from `start` within `horizon`: `goal`
// says whether the visit's node holds the goal and how far along the way
// it is. The nearest goal's visit, its distance in `best` (with the
// visit's penalty: `against_cost` metres for each facing junction passed
// on a branch it is not set for).
template <class Goal>
[[nodiscard]] std::optional<std::size_t> nearest(const TrackNetwork& network, std::vector<Visit>& visits, const std::vector<Visit>& starts,
                                                 const double horizon, Goal goal, double& best, const double against_cost = 0.0) {
    visits.clear();
    best = horizon;
    std::optional<std::size_t> found;
    using Entry = std::pair<double, std::size_t>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
    for (const auto& s : starts) {
        visits.push_back(s);
        queue.push({s.distance + s.penalty, visits.size() - 1});
    }
    std::set<std::pair<std::uint32_t, bool>> done;
    std::vector<Arrival> next;
    while (!queue.empty()) {
        const auto [distance, index] = queue.top();
        queue.pop();
        if (distance > best) break;
        const Visit visit = visits[index];
        if (!done.insert({visit.node, visit.forward}).second) continue;
        if (double at = 0.0; goal(visit, at) && at + visit.penalty <= best) {
            best = at + visit.penalty;
            found = index;
        }
        const double length = node_length(network, visit.node);
        const double leave = visit.distance + (visit.forward ? length - visit.entry : visit.entry);
        if (leave + visit.penalty > best) continue;
        arrivals(network, visit.node, visit.forward, false, next);
        for (const auto& a : next) {
            if (done.contains({a.node, a.forward})) continue;
            const double penalty = visit.penalty + a.against * against_cost;
            visits.push_back({.node = a.node,
                              .forward = a.forward,
                              .entry = a.forward ? 0.0 : node_length(network, a.node),
                              .distance = leave,
                              .parent = static_cast<std::int32_t>(index),
                              .penalty = penalty});
            queue.push({leave + penalty, visits.size() - 1});
        }
    }
    return found;
}

// The visits from the start to `last`.
[[nodiscard]] std::vector<Visit> way_to(const std::vector<Visit>& visits, std::size_t last) {
    std::vector<Visit> way;
    for (std::int32_t i = static_cast<std::int32_t>(last); i >= 0; i = visits[static_cast<std::size_t>(i)].parent) {
        way.push_back(visits[static_cast<std::size_t>(i)]);
        if (way.size() > visits.size()) break;
    }
    std::reverse(way.begin(), way.end());
    return way;
}

[[nodiscard]] TrackPoint point_of(const formats::RoutePosition& p) {
    return TrackPoint{.tile_x = p.tile_x, .tile_z = p.tile_z, .x = p.x, .y = p.y, .z = p.z};
}

// The vector node on from `from`'s end in `forward` along MainRoute: a
// facing junction's MainRoute branch, a trailing one's trunk when entered
// by its MainRoute branch; none where it is entered off it (a side track
// joining the track the way goes onto) or the track ends.
[[nodiscard]] std::optional<Arrival> main_onward(const TrackNetwork& network, const std::uint32_t from, const bool forward) {
    const auto* node = network.node(from);
    if (!node || node->pins.size() < 2) return std::nullopt;
    auto pin = node->pins[forward ? 1 : 0];
    std::uint32_t came = from; // the node the way comes onto the junction from
    for (int depth = 0; depth < 32; ++depth) {
        const auto* target = network.node(pin.node);
        if (!target) return std::nullopt;
        if (target->kind == formats::TrackNodeKind::vector) return Arrival{target->index, pin.direction == 1};
        if (target->kind != formats::TrackNodeKind::junction || target->pins.size() < 2) return std::nullopt;
        const auto* state = network.junction(target->index);
        const std::uint32_t main = state ? state->main_route : 0;
        formats::TrackPin next{};
        if (pin.direction == 1) {
            if (1 + main >= target->pins.size()) return std::nullopt;
            next = target->pins[1 + main];
        } else {
            std::optional<std::size_t> branch;
            for (std::size_t b = 1; b < target->pins.size() && !branch; ++b)
                if (target->pins[b].node == came) branch = b;
            if (!branch || *branch - 1 != main) return std::nullopt;
            next = target->pins[0];
        }
        came = target->index;
        pin = next;
    }
    return std::nullopt;
}

// World metres of a track point, and its 64 m cell.
[[nodiscard]] double world_x(const TrackPoint& p) { return p.tile_x * 2048.0 + p.x; }
[[nodiscard]] double world_z(const TrackPoint& p) { return p.tile_z * 2048.0 + p.z; }
constexpr double line_cell = 64.0;
[[nodiscard]] std::uint64_t cell_key(const std::int64_t cx, const std::int64_t cz) {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(cx)) << 32) | static_cast<std::uint32_t>(cz);
}

// The trains' direction a station route is for by its name's first letter,
// its first signal's literal (Краснодар-1's "ЧМ1 => 1АП путь", "НМ7 =>
// Н1", "ЧД => ЧМ2"): Ч (UTF-8 D0 A7) even 1, Н (D0 9D) odd -1, else 0.
[[nodiscard]] int name_parity(const std::string_view name) {
    if (name.size() < 2 || static_cast<unsigned char>(name[0]) != 0xD0) return 0;
    const auto c = static_cast<unsigned char>(name[1]);
    return c == 0xA7 ? 1 : c == 0x9D ? -1 : 0;
}

} // namespace

float switch_speed(const formats::TrackShapeDefinition* shape, const formats::TrackSectionLibrary& sections) noexcept {
    if (!shape) return switch_turn_speed;
    const auto main = shape->main_route.value_or(0);
    float radius = 0.0f;
    for (std::size_t p = 0; p < shape->paths.size(); ++p) {
        if (p == main) continue;
        for (const auto index : shape->paths[p].sections) {
            const auto* section = sections.section(index);
            if (section && section->radius > 0.0f && (radius == 0.0f || section->radius < radius)) radius = section->radius;
        }
    }
    if (radius >= 1100.0f) return 123.0f / 3.6f;
    if (radius >= 600.0f) return 83.0f / 3.6f;
    return switch_turn_speed;
}

namespace {
// The speed through a switch along one of its shape's paths: none (-1) on a
// straight path, else as switch_speed by the path's own sharpest curve. 2026-11-28: the way's turns were the
// branches off the shape's MainRoute, and shapes whose MainRoute is the
// curved branch gave 40 km/h at switches passed straight (testers).
[[nodiscard]] float path_speed(const formats::TrackShapeDefinition* shape, const std::size_t path, const formats::TrackSectionLibrary& sections) {
    if (!shape || path >= shape->paths.size()) return switch_turn_speed; // not known: as a turn
    float radius = 0.0f;
    for (const auto index : shape->paths[path].sections) {
        const auto* section = sections.section(index);
        if (section && section->radius > 0.0f && (radius == 0.0f || section->radius < radius)) radius = section->radius;
    }
    if (radius == 0.0f) return -1.0f; // straight
    if (radius >= 1100.0f) return 123.0f / 3.6f;
    if (radius >= 600.0f) return 83.0f / 3.6f;
    return switch_turn_speed;
}

// The lowest speed of the switches between `from`'s end in `forward` and
// vector node `to`, along the branch each is passed by (path_speed; branch
// k of a junction its shape's path k - 1); -1 when every one is passed on a
// straight path.
[[nodiscard]] float junctions_speed(const TrackNetwork& network, const std::uint32_t from, const bool forward, const std::uint32_t to) {
    const auto* node = network.node(from);
    if (!node || node->pins.size() < 2) return switch_turn_speed;
    struct Pending {
        formats::TrackPin pin;
        std::uint32_t came_from{};
        int depth{};
        float speed{};
    };
    bool reached = false;
    float speed = -1.0f;
    std::vector<Pending> stack{{node->pins[forward ? 1 : 0], from, 0, -1.0f}};
    const auto lower = [](const float a, const float b) { return a < 0.0f ? b : b < 0.0f ? a : (std::min)(a, b); };
    while (!stack.empty()) {
        const auto pending = stack.back();
        stack.pop_back();
        if (pending.depth > 32) continue;
        const auto* target = network.node(pending.pin.node);
        if (!target) continue;
        if (target->kind == formats::TrackNodeKind::vector) {
            if (target->index == to) {
                speed = reached ? lower(speed, pending.speed) : pending.speed;
                reached = true;
            }
            continue;
        }
        if (target->kind != formats::TrackNodeKind::junction || target->pins.size() < 2) continue;
        const auto& sections = network.sections();
        if (pending.pin.direction == 1) {
            // In by its trunk: out by each branch, along that branch's path.
            for (std::size_t b = 1; b < target->pins.size(); ++b)
                stack.push_back({target->pins[b], target->index, pending.depth + 1, lower(pending.speed, path_speed(target->shape, b - 1, sections))});
        } else {
            // In by a branch (trailing): the path of the branch come by.
            float own = switch_turn_speed;
            for (std::size_t b = 1; b < target->pins.size(); ++b)
                if (target->pins[b].node == pending.came_from) own = path_speed(target->shape, b - 1, sections);
            stack.push_back({target->pins[0], target->index, pending.depth + 1, lower(pending.speed, own)});
        }
    }
    return reached ? speed : switch_turn_speed;
}
} // namespace

bool shunting_signal_name(const std::string_view name) {
    // "М" (U+041C, UTF-8 D0 9C) or a Latin M, then a digit.
    std::size_t at = 0;
    if (name.size() >= 2 && static_cast<unsigned char>(name[0]) == 0xD0 && static_cast<unsigned char>(name[1]) == 0x9C) at = 2;
    else if (!name.empty() && name[0] == 'M') at = 1;
    else return false;
    return at < name.size() && name[at] >= '0' && name[at] <= '9';
}

std::uint32_t ElectronicMap::track_number(const std::string_view name) {
    std::uint32_t number = 0;
    std::size_t digits = 0;
    for (const char c : name) {
        if (c < '0' || c > '9') break;
        number = number * 10 + static_cast<std::uint32_t>(c - '0');
        if (++digits > 3) return 0;
    }
    return digits > 0 && number >= 1 && number <= 98 ? number : 0;
}

std::string ElectronicMap::track_park(const std::string_view name) {
    std::size_t i = 0;
    while (i < name.size() && name[i] >= '0' && name[i] <= '9') ++i;
    if (i == 0 || i >= name.size()) return {};
    const auto c = static_cast<unsigned char>(name[i]);
    if (c >= 'A' && c <= 'Z') return std::string(name.substr(i, 1));
    // UTF-8 А..Я (D0 90 .. D0 AF) and Ё (D0 81).
    if (c == 0xD0 && i + 1 < name.size()) {
        const auto d = static_cast<unsigned char>(name[i + 1]);
        if ((d >= 0x90 && d <= 0xAF) || d == 0x81) return std::string(name.substr(i, 2));
    }
    return {};
}

bool ElectronicMap::in_park(const std::string& station, const std::string& park, const std::uint32_t number) const {
    // The parks of the station's tracks the number leads along.
    std::set<std::string> parks;
    const auto n = line_of(number);
    if (const auto listed = corrected_.find({station, number}); listed != corrected_.end()) {
        for (const auto t : listed->second) parks.insert(tracks_[t].park);
    } else {
        for (auto it = park_numbers_.lower_bound({station, std::string(), 0}); it != park_numbers_.end() && std::get<0>(*it) == station; ++it)
            if (std::get<2>(*it) == n) parks.insert(std::get<1>(*it));
    }
    if (parks.contains(park)) return true;
    if (!parks.contains(std::string())) return false;
    if (n <= 2) return true;
    // The number only without a park's letter at the station (Околицы's 10
    // of its freight park, the trains on 1А, 2А: testers 2026-11-26): from
    // any park; with a lettered one of it too, that park's.
    return parks.size() == 1;
}

std::uint32_t ElectronicMap::line_of(const std::uint32_t entered) const {
    const auto it = codes_.find(entered);
    return it == codes_.end() ? entered : it->second;
}

bool ElectronicMap::answers(const std::size_t t, const std::uint32_t entered) const {
    const auto& track = tracks_[t];
    if (!corrected_.empty())
        if (const auto it = corrected_.find({track.station, entered}); it != corrected_.end()) return it->second.contains(t);
    return track.number == line_of(entered);
}

bool ElectronicMap::station_has(const std::string& station, const std::uint32_t entered) const {
    if (const auto it = corrected_.find({station, entered}); it != corrected_.end()) return !it->second.empty();
    return station_numbers_.contains({station, line_of(entered)});
}

bool ElectronicMap::takes(const std::uint32_t entered) const {
    return entered != 0 && (entered <= 98 || codes_.contains(entered)) && !empty();
}

void ElectronicMap::set_corrections(const EkCorrections& corrections, std::vector<std::string>* notes) {
    codes_.clear();
    corrected_.clear();
    for (const auto& [code, number] : corrections.codes)
        if (code > 98 && code <= 127 && number != 0 && number <= 98) codes_[code] = number;
        else if (notes) notes->push_back("code " + std::to_string(code) + " -> " + std::to_string(number) + ": not taken (a code 99..127 for 1..98)");
    for (const auto& [station, numbers] : corrections.stations) {
        bool known = false;
        for (const auto& track : tracks_) known = known || track.station == station;
        if (!known) {
            if (notes) notes->push_back("station '" + station + "': none of the map's");
            continue;
        }
        for (const auto& [number, names] : numbers) {
            auto& tracks = corrected_[{station, number}];
            for (const auto& name : names) {
                bool found = false;
                for (std::size_t t = 0; t < tracks_.size(); ++t)
                    if (tracks_[t].station == station && tracks_[t].name == name) {
                        tracks.insert(t);
                        found = true;
                    }
                if (!found && notes) notes->push_back("station '" + station + "' track '" + name + "': not on the map");
            }
        }
    }
    // The forks: a station of the map (its tracks or its routes: a block
    // post has none of the first), its neighbours by the stations its
    // lines lead to; a name none of its lines leads to noted.
    branches_.clear();
    std::set<std::string> stations;
    for (const auto& track : tracks_) stations.insert(track.station);
    for (const auto& route : routes_) stations.insert(route.station);
    for (const auto& [station, entry] : corrections.branches) {
        if (!stations.contains(station)) {
            if (notes) notes->push_back("branches: station '" + station + "': none of the map's");
            continue;
        }
        std::set<std::string> reached;
        for (const auto& route : routes_)
            if (route.station == station && route.to_line && !route.shunting) reached.insert(route.toward.begin(), route.toward.end());
        for (const auto* names : {&entry.main, &entry.others})
            for (const auto& name : *names)
                if (notes && !reached.contains(name))
                    notes->push_back("branches: station '" + station + "': none of its lines leads to '" + name + "'" +
                                     (stations.contains(name) ? std::string() : " (no such station on the map)"));
        branches_[station] = entry;
    }
    own_lines_.clear();
    line_places_.clear();
    for (const auto& line : corrections.lines) {
        take_line(line, notes);
        // The codes that mean its number (111 for 11) go along it as the
        // number does, at a station with a track of that number along the
        // track, as 101 along a station's own 1 (a tester, 2026-12-31).
        for (const auto& [code, number] : corrections.codes) {
            const bool own = std::any_of(corrections.lines.begin(), corrections.lines.end(), [&](const EkCorrections::Line& l) { return l.number == code; });
            if (number == line.number && !own && codes_.contains(code)) take_line({.number = code, .track = line.track, .stations = line.stations}, nullptr, line.number);
        }
    }
}

void ElectronicMap::take_line(const EkCorrections::Line& line, std::vector<std::string>* notes,
                              const std::uint32_t code_of) {
    const auto what = "line " + std::to_string(line.number) + ": ";
    const std::size_t index = own_lines_.size();
    OwnLine own{.number = line.number, .code = line_codes + static_cast<std::uint32_t>(index), .neighbours = {}};
    const auto place = [&](const std::uint32_t node, const double from, const double to, const bool forward, const bool back) {
        line_places_[node].push_back({.line = index, .from = from, .to = to, .forward = forward, .back = back});
    };
    // Its stretches, by either station's routes out onto them.
    for (std::size_t k = 0; k + 1 < line.stations.size(); ++k) {
        const auto& a = line.stations[k];
        const auto& b = line.stations[k + 1];
        bool known = false;
        for (const auto& pair : {std::pair(a, b), std::pair(b, a)})
            if (const auto it = stretches_.find(pair); it != stretches_.end()) {
                known = true;
                for (const auto& part : it->second) place(part.node, part.from, part.to, true, true);
            }
        if (!known) {
            if (notes) {
                std::string next;
                for (const auto& [pair, parts] : stretches_)
                    if (pair.first == a) next += (next.empty() ? "" : ", ") + pair.second;
                notes->push_back(what + "no stretch between '" + a + "' and '" + b + "'" + (next.empty() ? std::string() : " ('" + a + "' is next to " + next + ")"));
            }
            continue;
        }
        own.neighbours[a].push_back(b);
        own.neighbours[b].push_back(a);
    }
    if (own.neighbours.empty()) return;
    codes_[own.code] = line.track;
    for (const auto& [station, neighbours] : own.neighbours) {
        // The tracks the number leads along there: the station's list for
        // it, else its own tracks of that number (a code's: of the number it
        // means), else those of `track` (off the line's way too: the number
        // is a side track's there, as any other). Until 2026-12-31 a
        // station's own ones had to be listed (a tester: the line's number
        // is for the stretches).
        if (const auto listed = corrected_.find({station, line.number}); listed != corrected_.end()) {
            const auto tracks = listed->second;
            corrected_[{station, own.code}] = tracks;
        } else {
            const auto tracks_of = [&](const std::uint32_t number) {
                std::set<std::size_t> tracks;
                for (std::size_t t = 0; t < tracks_.size(); ++t)
                    if (tracks_[t].station == station && tracks_[t].number == number) tracks.insert(t);
                return tracks;
            };
            auto tracks = tracks_of(code_of != 0 ? code_of : line.number);
            const bool its_own = !tracks.empty();
            if (!its_own) tracks = code_of != 0 ? corrected_[{station, code_of}] : tracks_of(line.track);
            corrected_[{station, line.number}] = tracks;
            if (its_own || code_of != 0) corrected_[{station, own.code}] = std::move(tracks);
        }
        // Its routes that lead on to a neighbour, and those to where such a
        // one starts.
        std::vector<std::size_t> leading;
        std::set<std::size_t> seen;
        for (std::size_t r = 0; r < routes_.size(); ++r) {
            const auto& route = routes_[r];
            if (route.station != station || route.shunting || !route.to_line) continue;
            if (std::any_of(neighbours.begin(), neighbours.end(),
                            [&](const std::string& n) { return std::find(route.toward.begin(), route.toward.end(), n) != route.toward.end(); }) &&
                seen.insert(r).second)
                leading.push_back(r);
        }
        for (std::size_t k = 0; k < leading.size(); ++k) {
            const auto& on = routes_[leading[k]];
            for (std::size_t r = 0; r < routes_.size(); ++r) {
                const auto& route = routes_[r];
                if (route.station != station || route.shunting || route.to != on.from || std::cos(route.end_heading - on.start_heading) <= 0.0) continue;
                if (seen.insert(r).second) leading.push_back(r);
            }
        }
        for (const auto r : leading)
            for (const auto& span : routes_[r].leg.spans)
                place(span.node, (std::min)(span.from, span.to), (std::max)(span.from, span.to), span.forward, !span.forward);
        // On a track such a route starts from, short of the route's start;
        // a station with no routes: on its tracks either way.
        for (const auto r : leading)
            if (const auto& from = routes_[r].from_track)
                for (const auto& span : tracks_[*from].spans)
                    if (const auto start = routes_[r].leg.at(0.0); start && start->node == span.node) place(span.node, span.from, span.to, start->forward, !start->forward);
        if (!table_stations_.contains(station))
            for (const auto& track : tracks_)
                if (track.station == station)
                    for (const auto& span : track.spans) place(span.node, span.from, span.to, true, true);
    }
    own_lines_.push_back(std::move(own));
}

std::optional<std::size_t> ElectronicMap::own_line_at(const std::uint32_t node, const double offset, const bool forward,
                                                      const std::uint32_t entered) const {
    const auto it = line_places_.find(node);
    if (it == line_places_.end()) return std::nullopt;
    for (const auto& place : it->second)
        if (own_lines_[place.line].number == entered && (forward ? place.forward : place.back) && offset >= place.from - 0.5 && offset <= place.to + 0.5)
            return place.line;
    return std::nullopt;
}

std::uint32_t ElectronicMap::entered_as(const EkState& state, const std::uint32_t entered) const {
    return state.line && *state.line < own_lines_.size() && own_lines_[*state.line].number == entered ? own_lines_[*state.line].code : entered;
}

std::string ek_corrections_path(const std::string_view route) {
    const auto slash = route.find_last_of("/\\");
    const auto name = slash == std::string_view::npos ? route : route.substr(slash + 1);
    return "GLOBAL/OPENRTS/EK/" + std::string(name) + ".json5";
}

std::vector<std::string> load_ek_corrections(ElectronicMap& map, const core::Vfs& vfs, const std::string_view route) {
    std::vector<std::string> out;
    const auto name = ek_corrections_path(route);
    const auto path = core::VirtualPath::parse(name);
    if (!path || !vfs.exists(*path)) return out;
    std::string error;
    const auto text = vfs.read(*path, &error);
    if (!text) {
        out.push_back(name + ": " + error);
        return out;
    }
    const auto corrections = parse_ek_corrections(*text, &error);
    if (!corrections) {
        out.push_back(name + ": " + error);
        return out;
    }
    std::vector<std::string> notes;
    map.set_corrections(*corrections, &notes);
    std::size_t numbers = 0;
    for (const auto& [station, entered] : corrections->stations) numbers += entered.size();
    out.push_back(name + ": " + std::to_string(corrections->stations.size()) + " stations, " + std::to_string(numbers) + " numbers, "
                  + std::to_string(corrections->codes.size()) + " codes, " + std::to_string(corrections->branches.size()) + " forks, "
                  + std::to_string(corrections->lines.size()) + " lines");
    for (auto& note : notes) out.push_back(name + ": " + note);
    return out;
}

std::optional<EkCorrections> parse_ek_corrections(const std::string_view text, std::string* error) {
    const auto fail = [&](const std::string& what) {
        if (error) *error = what;
        return std::optional<EkCorrections>();
    };
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) return fail(parsed.error);
    const auto& root = *parsed.value;
    if (!root.is_object()) return fail("not an object");
    // A number written as a key ("101") or a value (1).
    const auto number_of = [](const std::string& s) -> std::uint32_t {
        if (s.empty() || s.size() > 3) return 0;
        std::uint32_t n = 0;
        for (const char c : s) {
            if (c < '0' || c > '9') return 0;
            n = n * 10 + static_cast<std::uint32_t>(c - '0');
        }
        return n;
    };
    EkCorrections out;
    if (const auto* codes = root.find("codes")) {
        if (!codes->is_object()) return fail("codes: not an object (" + codes->where() + ")");
        for (const auto& [key, value] : codes->members) {
            const auto code = number_of(key);
            if (code == 0 || !value.is_number() || value.number < 1.0 || value.number > 98.0)
                return fail("codes: \"" + key + "\" (" + value.where() + "): a code and a number 1..98");
            out.codes[code] = static_cast<std::uint32_t>(value.number);
        }
    }
    if (const auto* stations = root.find("stations")) {
        if (!stations->is_object()) return fail("stations: not an object (" + stations->where() + ")");
        for (const auto& [station, numbers] : stations->members) {
            if (!numbers.is_object()) return fail("station \"" + station + "\" (" + numbers.where() + "): not an object");
            auto& to = out.stations[station];
            for (const auto& [key, tracks] : numbers.members) {
                const auto number = number_of(key);
                if (number == 0) return fail("station \"" + station + "\": \"" + key + "\" (" + tracks.where() + ") is not a number");
                auto& names = to[number];
                if (tracks.is_string()) {
                    names.push_back(tracks.string);
                } else if (tracks.is_array()) {
                    for (const auto& item : tracks.items) {
                        if (!item.is_string()) return fail("station \"" + station + "\" " + key + " (" + item.where() + "): a track's name");
                        names.push_back(item.string);
                    }
                } else {
                    return fail("station \"" + station + "\" " + key + " (" + tracks.where() + "): a track's name or a list of them");
                }
            }
        }
    }
    // lines: [ { number: <n>, track: 1 | 2, stations: ["<station>", ...] } ]
    if (const auto* lines = root.find("lines")) {
        if (!lines->is_array()) return fail("lines: not a list (" + lines->where() + ")");
        for (const auto& entry : lines->items) {
            const auto what = "lines (" + entry.where() + ")";
            if (!entry.is_object()) return fail(what + ": not an object");
            EkCorrections::Line line;
            const auto whole = [](const core::json5::Value& value) {
                return value.is_number() && value.number >= 1.0 && value.number <= 127.0 && value.number == std::floor(value.number)
                           ? static_cast<std::uint32_t>(value.number)
                           : 0u;
            };
            for (const auto& [key, value] : entry.members) {
                if (key == "number") {
                    line.number = whole(value);
                    if (line.number == 0 || line.number == 99) return fail(what + " number: 1..127 but 99");
                } else if (key == "track") {
                    line.track = whole(value);
                    if (line.track != 1 && line.track != 2) return fail(what + " track: the stretches' 1 or 2");
                } else if (key == "stations") {
                    if (!value.is_array()) return fail(what + " stations: a list of names");
                    for (const auto& item : value.items) {
                        if (!item.is_string() || item.string.empty()) return fail(what + " stations (" + item.where() + "): a station's name");
                        line.stations.push_back(item.string);
                    }
                } else {
                    return fail(what + ": \"" + key + "\" is not known (number, track, stations)");
                }
            }
            if (line.number == 0 || line.track == 0 || line.stations.size() < 2) return fail(what + ": number, track and two stations or more");
            out.lines.push_back(std::move(line));
        }
    }
    // branches: { "<station>": { main: "<neighbour>" | [...], others: "<neighbour>" | [...], reach: <m> } }
    if (const auto* branches = root.find("branches")) {
        if (!branches->is_object()) return fail("branches: not an object (" + branches->where() + ")");
        for (const auto& [station, entry] : branches->members) {
            const auto what = "branches: station \"" + station + "\"";
            if (!entry.is_object()) return fail(what + " (" + entry.where() + "): not an object");
            auto& to = out.branches[station];
            // A neighbour's name or a list of them.
            const auto names = [&](const core::json5::Value& value, std::vector<std::string>& list) {
                if (value.is_string() && !value.string.empty()) {
                    list.push_back(value.string);
                    return true;
                }
                if (!value.is_array()) return false;
                for (const auto& item : value.items) {
                    if (!item.is_string() || item.string.empty()) return false;
                    list.push_back(item.string);
                }
                return true;
            };
            for (const auto& [key, value] : entry.members) {
                if (key == "main" || key == "others") {
                    if (!names(value, key == "main" ? to.main : to.others))
                        return fail(what + " " + key + " (" + value.where() + "): a station's name or a list of them");
                } else if (key == "reach") {
                    if (!value.is_number() || !(value.number > 0.0) || value.number > 100000.0)
                        return fail(what + " reach (" + value.where() + "): metres past the exit, above 0");
                    to.reach = value.number;
                } else {
                    return fail(what + ": \"" + key + "\" (" + value.where() + ") is none of main, others, reach");
                }
            }
            if (to.main.empty()) return fail(what + " (" + entry.where() + "): no main");
        }
    }
    return out;
}

ElectronicMap::ElectronicMap(const TrackNetwork& network, const formats::RouteDatabase& database, std::vector<MapSignal> signals,
                             const StationRoutes* laid_table) {
    for (const auto& s : signals) {
        signals_[s.node].push_back({.object = s.object, .offset = s.offset, .forward = s.forward});
        signal_place_[s.object] = s;
    }
    for (auto& [node, list] : signals_) std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.offset < b.offset; });

    constexpr double reach = 10.0; // a route point off its track at most, m
    std::vector<Visit> visits;
    std::unordered_map<std::size_t, std::size_t> track_of_point; // database.points index -> tracks_
    for (const auto& point : database.points) {
        if (point.type != 2 || !point.point2) continue;
        const auto number = track_number(point.name);
        if (number == 0) continue;
        const auto a = network.locate(point_of(point.point1.position), reach, 5.0);
        const auto b = network.locate(point_of(point.point2->position), reach, 5.0);
        if (!a || !b) continue;
        MapTrack track{.station = point.station, .name = point.name, .number = number, .park = track_park(point.name)};
        if (a->node == b->node) {
            track.spans.push_back({a->node, (std::min)(a->offset, b->offset), (std::max)(a->offset, b->offset), a->offset <= b->offset});
        } else {
            // From one end to the other, either way off the first.
            double best = 0.0;
            const std::vector<Visit> starts{{.node = a->node, .forward = true, .entry = a->offset},
                                            {.node = a->node, .forward = false, .entry = a->offset}};
            const auto last = nearest(network, visits, starts, 6000.0,
                                      [&](const Visit& v, double& at) {
                                          if (v.node != b->node) return false;
                                          at = v.distance + std::abs(b->offset - v.entry);
                                          return true;
                                      },
                                      best);
            if (!last) continue;
            const auto way = way_to(visits, *last);
            for (std::size_t i = 0; i < way.size(); ++i) {
                const auto& v = way[i];
                const double length = node_length(network, v.node);
                const double end = i + 1 == way.size() ? b->offset : (v.forward ? length : 0.0);
                track.spans.push_back({v.node, (std::min)(v.entry, end), (std::max)(v.entry, end), v.forward});
            }
        }
        station_numbers_.insert({track.station, number});
        park_numbers_.insert({track.station, track.park, number});
        numbers_.insert(number);
        track_of_point[static_cast<std::size_t>(&point - database.points.data())] = tracks_.size();
        tracks_.push_back(std::move(track));
    }
    for (std::size_t t = 0; t < tracks_.size(); ++t)
        for (const auto& span : tracks_[t].spans) spans_[span.node].push_back({t, span.from, span.to});

    // A signal on a track or at its end (an exit or a route signal, within
    // 60 m past it): that track's.
    constexpr double end_reach = 60.0;
    for (const auto& [node, list] : signals_) {
        const auto spans = spans_.find(node);
        if (spans == spans_.end()) continue;
        for (const auto& s : list) {
            double nearest_gap = end_reach + 1.0;
            std::optional<std::size_t> track;
            for (const auto& span : spans->second) {
                const double gap = s.offset < span.from ? span.from - s.offset : s.offset > span.to ? s.offset - span.to : 0.0;
                if (gap <= end_reach && gap < nearest_gap) {
                    nearest_gap = gap;
                    track = span.track;
                }
            }
            if (track) signal_track_[s.object] = *track;
        }
    }
    // A station's entry signals: those within 40 m of its ends at the lines.
    constexpr double entry_reach = 40.0;
    std::unordered_map<std::uint32_t, std::vector<std::pair<double, std::string>>> line_ends; // node -> (offset, station)
    for (const auto& point : database.points) {
        if (point.type != 1 || !(point.flags & 2u)) continue;
        const auto at = network.locate(point_of(point.point1.position), reach, 5.0);
        if (!at) continue;
        line_ends[at->node].emplace_back(at->offset, point.station);
        const auto list = signals_.find(at->node);
        if (list == signals_.end()) continue;
        for (const auto& s : list->second) {
            if (std::abs(s.offset - at->offset) <= entry_reach && !signal_track_.contains(s.object)) signal_entry_[s.object] = point.station;
        }
    }
    // The station routes' table (MapRoute).
    std::optional<StationRoutes> own;
    if (!laid_table) own.emplace(StationRoutes::build(network, database));
    const auto& table = laid_table ? *laid_table : *own;
    // Another station's switches stop a number carried along MainRoute
    // (testers 2026-12-13): the links between two vector nodes on the way
    // of a station's route (from its entry to a track, from a track out:
    // the station itself, not the line beyond its ends), by the stations
    // whose routes they are. Uspensk's Пост 890 км (a block post: no tracks,
    // its routes all from the line to the line) joins the single line from
    // Песчаная Балка to the double one to Федосово: track II had both
    // Федосово's 2 and, through the post's switch, Песчаная Балка's 1, and
    // so none; now the single line keeps Песчаная Балка's, I and II
    // Федосово's. Kievskij_hod's Солнечная's 2 ran on through Внуково's
    // throat onto its track 1's node. Only stations of numbered tracks and
    // block posts: one with tracks of no number lets it through as before.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::set<std::string>> station_links;
    {
        std::set<std::string> with_tracks;
        for (const auto& track : tracks_) with_tracks.insert(track.station);
        std::map<std::string, bool> posts; // a station of no numbered tracks -> every route line to line
        for (const auto& route : table.routes()) {
            if (!route.start || !route.end || route.data->station.empty() || with_tracks.contains(route.data->station)) continue;
            if (route.data->flags & route_flag::shunting) continue;
            const bool line_to_line = (table.points()[*route.start].data->flags & point_flag::stretch) != 0 &&
                                      (table.points()[*route.end].data->flags & point_flag::stretch) != 0;
            const auto [it, added] = posts.insert({route.data->station, line_to_line});
            if (!added) it->second = it->second && line_to_line;
        }
        for (const auto& route : table.routes()) {
            if (!route.start || !route.end || (route.data->flags & route_flag::shunting) || route.data->station.empty()) continue;
            if (!with_tracks.contains(route.data->station)) {
                const auto post = posts.find(route.data->station);
                if (post == posts.end() || !post->second) continue;
            }
            for (const auto p : route.paths)
                for (const auto* laid : {&table.paths()[p].forward, &table.paths()[p].backward}) {
                    if (!*laid) continue;
                    const auto& spans = (*laid)->spans;
                    for (std::size_t k = 0; k + 1 < spans.size(); ++k) {
                        if (spans[k].node == spans[k + 1].node) continue;
                        station_links[{spans[k].node, spans[k + 1].node}].insert(route.data->station);
                        station_links[{spans[k + 1].node, spans[k].node}].insert(route.data->station);
                    }
                }
        }
    }

    // The lines' tracks: from each end of a station's main track (1, 2: a
    // side track's way out, numbered, made the throat a "line" of its
    // number and the main ones' ambiguous where they join) outwards along
    // MainRoute (not on where it joins another track by a side branch) up
    // to the next station's track, its number carried. A node a track holds
    // only a part of (a line's long node with a station track's end on it)
    // is the line's too when the line runs on it for line_part metres from
    // the side it is entered or left by: its track parts stay the station's
    // (track_at first everywhere). Before (testers 2026-12-09,
    // Novokuznetsk): б/п 343 км - Зеньково, one node each way with a
    // station's track at its end, had no line number, and with 1 entered
    // on line 2 the map led to Зеньково's Ч, not to ЧД.
    constexpr double line_part = 50.0;
    const auto free_from = [&](const std::uint32_t n, const bool from_start) {
        const double length = node_length(network, n);
        double free = length;
        if (const auto it = spans_.find(n); it != spans_.end())
            for (const auto& s : it->second) free = (std::min)(free, from_start ? s.from : length - s.to);
        return (std::max)(free, 0.0);
    };
    std::unordered_map<std::uint32_t, std::string> marked_by; // line node -> the station that numbered it
    const auto mark = [&](const std::uint32_t n, const std::uint32_t number, const std::string& station) {
        const auto [it, added] = line_numbers_.insert({n, number});
        if (added) {
            marked_by[n] = station;
        } else if (it->second != number) {
            if (it->second != 0) line_conflicts_.push_back({.node = n, .number = it->second, .other = number, .station = marked_by[n], .other_station = station});
            it->second = 0;
        }
    };
    // Each way out of a main track's end, its nodes in order and the way
    // it runs along each: numbered below, once it is known which are a
    // single line's.
    struct LineWalk {
        const MapTrack* track = nullptr;
        std::vector<std::uint32_t> nodes;
        std::vector<bool> ways; // true forward
        void add(const std::uint32_t node, const bool forward) {
            nodes.push_back(node);
            ways.push_back(forward);
        }
    };
    std::vector<LineWalk> walks;
    std::set<std::uint32_t> candidates; // every line node
    for (const auto& track : tracks_) {
        if (track.number > 2) continue;
        for (const bool last_end : {true, false}) {
            LineWalk walk{.track = &track};
            const auto& span = last_end ? track.spans.back() : track.spans.front();
            std::uint32_t node = span.node;
            bool forward = last_end ? span.forward : !span.forward;
            // The line on past the track's end on its own node.
            if (free_from(node, !forward) >= line_part) walk.add(node, forward);
            double carried = 0.0;
            std::set<std::uint32_t> seen;
            while (carried <= line_carry) {
                const auto on = main_onward(network, node, forward);
                if (!on || !seen.insert(on->node).second) break;
                if (const auto link = station_links.find({node, on->node});
                    link != station_links.end() && !link->second.contains(track.station))
                    break;
                if (spans_.contains(on->node)) {
                    if (free_from(on->node, on->forward) >= line_part) walk.add(on->node, on->forward);
                    break;
                }
                walk.add(on->node, on->forward);
                carried += node_length(network, on->node);
                node = on->node;
                forward = on->forward;
            }
            candidates.insert(walk.nodes.begin(), walk.nodes.end());
            if (!walk.nodes.empty()) walks.push_back(std::move(walk));
        }
    }
    // A block signal's number: its name digits alone ("7", "12"; not "5-1",
    // "7I", "НМ1"), else 0.
    const auto block_number = [&](const std::uint32_t object) -> std::uint32_t {
        const auto it = signal_place_.find(object);
        if (it == signal_place_.end() || it->second.name.empty() || it->second.name.size() > 4) return 0;
        std::uint32_t value = 0;
        for (const char c : it->second.name) {
            if (c < '0' || c > '9') return 0;
            value = value * 10 + static_cast<std::uint32_t>(c - '0');
        }
        return value;
    };
    // The block signals on nodes: (odd, even).
    const auto parities = [&](const std::vector<std::uint32_t>& nodes) {
        std::pair<std::size_t, std::size_t> count{};
        for (const auto n : nodes)
            if (const auto list = signals_.find(n); list != signals_.end())
                for (const auto& s : list->second)
                    if (const auto b = block_number(s.object); b != 0) (b % 2 ? count.first : count.second) += 1;
        return count;
    };
    // A line track no main track's way reaches along MainRoute (testers
    // 2026-12-23, Chernyshevsk's б/п 1453 км - Агрогородок: the odd track,
    // joined at both its ends by a switch's other branch, had no number and
    // the even one beside it was taken as a single line): a node of no
    // station track with two or more block signals, all one way and of one
    // parity.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> by_blocks; // node, number
    for (const auto& [node, list] : signals_) {
        if (candidates.contains(node) || spans_.contains(node)) continue;
        std::size_t up = 0, down = 0, odd = 0, even = 0;
        for (const auto& s : list) {
            const auto b = block_number(s.object);
            if (b == 0) continue;
            (s.forward ? up : down) += 1;
            (b % 2 ? odd : even) += 1;
        }
        if (up + down < 2 || (up != 0 && down != 0) || (odd != 0 && even != 0)) continue;
        by_blocks.push_back({node, odd != 0 ? 1u : 2u});
        candidates.insert(node);
    }
    // The tracks of a double stretch by the names of its entry signals
    // (testers 2026-12-31, Chernyshevsk's Бахметьево-2 - Бахметьево-1: two
    // tracks far apart, one off MainRoute with no number, the other taken
    // as a single line's 1, its entry signal being 2Ч): where a station's
    // entry signals 1Ч and 2Ч (1Н and 2Н, ...) stand on two ways from one
    // and the same station and one of the ways has no number by the rules
    // above, they are on the stretch's tracks 1 and 2. Two numbered ways stay
    // as they are: a station's track may run on into the other one's
    // (Pavlovsk's Ильичёвск-II, its 1В onto the track of 2Ч and 2Н).
    std::map<std::uint32_t, std::uint32_t> named; // line node -> its number
    {
        struct End {
            std::string station, name;
            double offset{};
        };
        std::map<std::uint32_t, std::vector<End>> ends; // node -> the stations' ends at the lines on it
        for (const auto& point : database.points) {
            if (point.type != 1 || !(point.flags & 2u)) continue;
            if (const auto at = network.locate(point_of(point.point1.position), reach, 5.0))
                ends[at->node].push_back({point.station, point.name, at->offset});
        }
        struct Way {
            std::string station; // empty: none reached
            std::vector<std::uint32_t> nodes;
        };
        // From a signal along the line, the nodes up to the next station's
        // end (not `but`'s) and that station.
        const auto to_station = [&](const MapSignal& from, const bool ahead, const double most, const std::string& but) {
            Way way;
            std::uint32_t node = from.node;
            bool forward = ahead == from.forward;
            // Two stations' signals may stand at one place, back to back.
            double entered = (forward ? from.offset : -from.offset) - entry_reach;
            double gone = 0.0;
            for (std::set<std::uint32_t> seen{node}; gone <= most;) {
                way.nodes.push_back(node);
                double best = std::numeric_limits<double>::infinity();
                if (const auto list = ends.find(node); list != ends.end())
                    for (const auto& e : list->second) {
                        const double along = forward ? e.offset : -e.offset;
                        if (e.station == but || along < entered || along >= best) continue;
                        best = along;
                        way.station = e.station;
                    }
                if (!way.station.empty()) return way;
                const double length = node_length(network, node);
                gone += forward ? length - (std::max)(entered, 0.0) : (std::min)(-entered, length);
                const auto on = main_onward(network, node, forward);
                if (!on || !seen.insert(on->node).second) break;
                node = on->node;
                forward = on->forward;
                entered = -std::numeric_limits<double>::infinity();
            }
            return Way{};
        };
        // The station a signal of this name lets into: its own end's, else the first ahead.
        const auto entered_at = [&](const MapSignal& s) {
            if (const auto list = ends.find(s.node); list != ends.end())
                for (const auto& e : list->second)
                    if (e.name == s.name && std::abs(e.offset - s.offset) <= entry_reach) return Way{e.station, {s.node}};
            constexpr double entry_to_end = 2500.0;
            return to_station(s, true, entry_to_end, {});
        };
        std::map<std::array<std::string, 3>, std::array<std::vector<std::vector<std::uint32_t>>, 2>> pairs; // (station, from, the name past its digit)
        for (const auto& [object, s] : signal_place_) {
            if (s.name.size() < 3 || (s.name[0] != '1' && s.name[0] != '2') || signal_track_.contains(object)) continue;
            const auto rest = s.name.substr(1);
            if (!rest.starts_with("Ч") && !rest.starts_with("Н")) continue;
            auto in = entered_at(s);
            if (in.station.empty()) continue;
            auto out = to_station(s, false, line_carry, in.station);
            if (out.station.empty()) continue;
            in.nodes.insert(in.nodes.end(), out.nodes.begin(), out.nodes.end());
            pairs[{in.station, out.station, rest}][static_cast<std::size_t>(s.name[0] - '1')].push_back(std::move(in.nodes));
        }
        const auto has_none = [&](const std::vector<std::uint32_t>& nodes) {
            return std::any_of(nodes.begin(), nodes.end(), [&](const auto n) { return !candidates.contains(n) && !spans_.contains(n); });
        };
        std::set<std::uint32_t> both;
        for (const auto& [key, ways] : pairs) {
            if (ways[0].size() != 1 || ways[1].size() != 1) continue;
            const auto& first = ways[0][0];
            const auto& second = ways[1][0];
            if (std::find_first_of(first.begin(), first.end(), second.begin(), second.end()) != first.end()) continue;
            if (!has_none(first) && !has_none(second)) continue;
            for (const std::uint32_t number : {1u, 2u})
                for (const auto n : number == 1 ? first : second)
                    if (const auto [it, added] = named.insert({n, number}); !added && it->second != number) both.insert(n);
        }
        for (const auto n : both) named.erase(n);
        for (const auto& [node, number] : named) candidates.insert(node);
    }
    for (const auto node : candidates) {
        const double length = node_length(network, node);
        for (double at = 0.0;; at += 10.0) {
            const double offset = (std::min)(at, length);
            // Not a station track's part of it (a line's node with a track's end).
            if (track_at(node, offset)) {
                if (offset >= length) break;
                continue;
            }
            if (const auto p = network.point(node, offset)) {
                const auto cx = static_cast<std::int64_t>(std::floor(world_x(*p) / line_cell));
                const auto cz = static_cast<std::int64_t>(std::floor(world_z(*p) / line_cell));
                line_cells_[cell_key(cx, cz)].push_back({node, offset});
            }
            if (offset >= length) break;
        }
    }

    // A single line (testers 2026-12-23, Chernyshevsk's Сырниково -
    // Озёрная: one track numbered 2 with even block signals alone, an odd
    // train was shown them with their backs to it): along most of the node
    // no other line track within single_reach (one by a station's throat at
    // its end does not make it double; its number not looked at: two
    // tracks of a double line may have the same). Trains run it both ways:
    // the signals facing the train alone, as off the lines; the way of its
    // signals (line_ways_) only on a double line.
    std::set<std::uint32_t> single;
    for (const auto node : candidates) {
        std::size_t samples = 0, double_there = 0;
        const double length = node_length(network, node);
        for (double at = 0.0;; at += 50.0) {
            bool beside = false;
            const double offset = (std::min)(at, length);
            const auto p = track_at(node, offset) ? std::nullopt : network.point(node, offset);
            if (p) {
                ++samples;
                const double fx = world_x(*p), fz = world_z(*p);
                const auto cx = static_cast<std::int64_t>(std::floor(fx / line_cell));
                const auto cz = static_cast<std::int64_t>(std::floor(fz / line_cell));
                for (std::int64_t ix = cx - 1; ix <= cx + 1 && !beside; ++ix) {
                    for (std::int64_t iz = cz - 1; iz <= cz + 1 && !beside; ++iz) {
                        const auto cell = line_cells_.find(cell_key(ix, iz));
                        if (cell == line_cells_.end()) continue;
                        for (const auto& lp : cell->second) {
                            if (lp.node == node) continue;
                            const auto q = network.point(lp.node, lp.offset);
                            if (!q) continue;
                            const double dx = world_x(*q) - fx, dz = world_z(*q) - fz;
                            if (dx * dx + dz * dz <= single_reach * single_reach) {
                                beside = true;
                                break;
                            }
                        }
                    }
                }
            }
            double_there += beside ? 1 : 0;
            if (offset >= length) break;
        }
        if (samples > 0 && double_there * 2 < samples && !named.contains(node)) single.insert(node);
    }
    // Of those, the stretches of one track trains run both ways on (testers
    // 2026-12-25: 2 entered there is a track the stretch has not): a way's
    // run of single nodes with train signals (not the stations' tracks')
    // facing it and with their backs to it, in like numbers. A track of a
    // double line whose other one is farther off than single_reach, or has
    // no number, has its own way's (Chernyshevsk's node 4144 out of Бёрш:
    // four and one). The heads of one place and way once.
    std::set<std::uint32_t> one_track;
    for (const auto& walk : walks) {
        for (std::size_t from = 0; from < walk.nodes.size();) {
            std::size_t to = from, facing = 0, backs = 0;
            for (; to < walk.nodes.size() && single.contains(walk.nodes[to]); ++to) {
                const auto list = signals_.find(walk.nodes[to]);
                if (list == signals_.end()) continue;
                std::optional<double> last_forward, last_back;
                for (const auto& s : list->second) {
                    if (signal_track_.contains(s.object)) continue;
                    auto& last = s.forward ? last_forward : last_back;
                    if (last && s.offset - *last < 1.0) continue;
                    last = s.offset;
                    (s.forward == walk.ways[to] ? facing : backs) += 1;
                }
            }
            if (facing > 0 && backs > 0 && facing <= backs * 3 && backs <= facing * 3)
                for (std::size_t k = from; k < to; ++k) one_track.insert(walk.nodes[k]);
            from = to + 1;
        }
    }

    // The numbers (testers 2026-12-23): each way's runs of single line 1
    // (the КЛУБ-У's line track on a single line, whatever its stations'
    // main tracks are named), and a run beside it with no block signal (a
    // station's approach); a double line's run by its block signals' parity
    // (odd 1, even 2: Chernyshevsk's Базарово - Промышленная, its odd track
    // led out of Базарово's track 2, had been 2), else its main track's.
    // Those by the line or its signals go before the main tracks' where two
    // ways reach a node (the next station's way in to its track with no
    // block signal on it).
    struct Proposal {
        std::uint32_t number{};
        bool strong = false;
        std::string station;
    };
    std::map<std::uint32_t, std::vector<Proposal>> proposals;
    for (const auto& walk : walks) {
        std::vector<std::pair<bool, std::vector<std::uint32_t>>> runs;
        for (const auto n : walk.nodes) {
            const bool s = single.contains(n);
            if (runs.empty() || runs.back().first != s) runs.push_back({s, {}});
            runs.back().second.push_back(n);
        }
        for (std::size_t r = 0; r < runs.size(); ++r) {
            std::uint32_t number = walk.track->number;
            bool strong = true;
            const auto [odd, even] = parities(runs[r].second);
            const bool by_single = (r > 0 && runs[r - 1].first) || (r + 1 < runs.size() && runs[r + 1].first);
            if (runs[r].first || (odd + even == 0 && by_single))
                number = 1;
            else if (odd + even >= 2 && odd * 5 >= (odd + even) * 4)
                number = 1;
            else if (odd + even >= 2 && even * 5 >= (odd + even) * 4)
                number = 2;
            else
                strong = false;
            for (const auto n : runs[r].second) proposals[n].push_back({number, strong, walk.track->station});
        }
    }
    for (const auto& [node, number] : by_blocks) proposals[node].push_back({single.contains(node) ? 1u : number, true, std::string()});
    for (const auto& [node, number] : named) mark(node, number, std::string());
    for (const auto& [node, list] : proposals) {
        if (named.contains(node)) continue;
        const bool any_strong = std::any_of(list.begin(), list.end(), [](const Proposal& p) { return p.strong; });
        for (const auto& p : list)
            if (p.strong || !any_strong) mark(node, p.number, p.station);
    }
    for (const auto& [node, number] : line_numbers_) {
        if (number == 0) continue;
        if (single.contains(node)) single_lines_[node] = true;
        if (one_track.contains(node)) one_track_lines_.insert(node);
        if (const auto list = signals_.find(node); list != signals_.end()) {
            int way = 0;
            for (const auto& s : list->second) way += s.forward ? 1 : -1;
            if (way != 0) line_ways_[node] = way > 0 ? 1 : -1;
        }
    }

    table_routes_ = table.routes().size();
    for (std::size_t r = 0; r < table.routes().size(); ++r) {
        const auto& route = table.routes()[r];
        if (!route.start || !route.end) continue;
        for (const bool reverse : {false, true}) {
            if (reverse && (route.data->flags & route_flag::one_way)) continue;
            const auto first = reverse ? *route.end : *route.start;
            const auto last = reverse ? *route.start : *route.end;
            std::size_t alternative = 0;
            for (const auto p : route.paths) {
                const auto& laid = reverse ? table.paths()[p].backward : table.paths()[p].forward;
                if (!laid) continue;
                MapRoute way{.route = r,
                             .reverse = reverse,
                             .alternative = alternative++,
                             .station = route.data->station,
                             .name = route.data->name,
                             .from = table.points()[first].data->name,
                             .to = table.points()[last].data->name,
                             .from_line = (table.points()[first].data->flags & point_flag::stretch) != 0,
                             .to_line = (table.points()[last].data->flags & point_flag::stretch) != 0,
                             .main_track = (route.data->flags & route_flag::main_track) != 0,
                             .shunting = (route.data->flags & route_flag::shunting) != 0,
                             .length = laid->length(),
                             .leg = *laid};
                if (const auto it = track_of_point.find(first); it != track_of_point.end()) way.from_track = it->second;
                if (const auto it = track_of_point.find(last); it != track_of_point.end()) way.to_track = it->second;
                // The train signals facing its way along each span (half a
                // metre either side of it: a signal at a node's end), and
                // up to end_reach past its end: a route to a track ends at
                // the track's point, a few metres short of its exit signal
                // (Kievskij_hod's Малоярославец: Н => 1 путь 1536 m, Н1 at
                // 1541), the ЭК's target on it.
                std::set<std::uint32_t> seen;
                for (std::size_t k = 0; k < laid->spans.size(); ++k) {
                    const auto& span = laid->spans[k];
                    const auto list = signals_.find(span.node);
                    if (list == signals_.end()) continue;
                    const double past = k + 1 == laid->spans.size() ? MapRoute::end_reach : 0.5;
                    const double low = (std::min)(span.from, span.to) - (span.forward ? 0.5 : past);
                    const double high = (std::max)(span.from, span.to) + (span.forward ? past : 0.5);
                    for (const auto& signal : list->second) {
                        if (signal.forward != span.forward || signal.offset < low || signal.offset > high) continue;
                        const double along = span.start + std::abs(signal.offset - span.from);
                        if (seen.insert(signal.object).second) way.signals.push_back({signal.object, along});
                    }
                }
                std::sort(way.signals.begin(), way.signals.end(), [](const auto& a, const auto& b) { return a.distance < b.distance; });
                for (const auto& junction : laid->junctions) {
                    const auto* node = network.node(junction.junction);
                    const float speed = path_speed(node ? node->shape : nullptr, junction.branch, network.sections());
                    if (speed >= 0.0f) way.turns.push_back({junction.distance, speed, junction.facing});
                }
                way.parity = name_parity(route.data->name) * (reverse ? -1 : 1);
                way.to_wrong_way = (table.points()[last].data->flags & point_flag::wrong_way) != 0;
                for (const bool end : {false, true}) {
                    const auto at = way.leg.at(end ? way.length : 0.0);
                    const auto place = at ? network.point(at->node, at->offset) : std::nullopt;
                    if (!place) continue;
                    const double heading = place->heading + (at->forward ? 0.0 : std::numbers::pi);
                    (end ? way.end_x : way.start_x) = world_x(*place);
                    (end ? way.end_z : way.start_z) = world_z(*place);
                    (end ? way.end_heading : way.start_heading) = heading;
                }
                routes_.push_back(std::move(way));
            }
        }
    }
    // The ЭК's routes: the first path of each but the shunting ones.
    for (std::size_t i = 0; i < routes_.size(); ++i) {
        const auto& route = routes_[i];
        if (route.shunting || route.alternative != 0 || route.leg.spans.empty()) continue;
        from_point_[{route.station, route.from}].push_back(i);
        start_nodes_[route.leg.spans.front().node].push_back(i);
        std::uint32_t last_node = ~0u;
        for (const auto& span : route.leg.spans) {
            if (span.node != last_node) route_nodes_[span.node].push_back(i);
            last_node = span.node;
        }
        table_stations_.insert(route.station);
    }
    for (auto& [node, list] : route_nodes_) list.erase(std::unique(list.begin(), list.end()), list.end());

    // Where each route out onto a line leads (MapRoute::toward; the К1's
    // neighbours, testers 2026-12-23): from its end on along every branch
    // (a facing switch's both, a trailing one's trunk), each way up to the
    // first other station met: its end at the line, its entry signal or
    // its track (the station's own tracks end that way, its own line ends
    // and entries passed); within line_carry. One look a line end.
    const auto stations_ahead = [&](const TrackLocation& from, const std::string& own) {
        std::map<std::string, double> found; // station -> m
        struct Step {
            std::uint32_t node{};
            bool forward = true;
            double entry{}, distance{};
        };
        std::vector<Step> steps{{from.node, from.forward, from.offset, 0.0}};
        using Entry = std::pair<double, std::size_t>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
        queue.push({0.0, 0});
        std::set<std::pair<std::uint32_t, bool>> done;
        std::vector<Arrival> next;
        // Which way each node was come onto, and where the others stations'
        // ends were met: the ways that lead there (stretches_).
        std::map<std::pair<std::uint32_t, bool>, std::vector<std::pair<std::uint32_t, bool>>> came;
        std::map<std::string, std::vector<std::pair<std::pair<std::uint32_t, bool>, double>>> ends; // (node, way), offset
        while (!queue.empty()) {
            const auto [distance, index] = queue.top();
            queue.pop();
            const Step step = steps[index];
            if (distance > line_carry || !done.insert({step.node, step.forward}).second) continue;
            const bool first = index == 0;
            // Offset `o` ahead on the node: its metres from the entry, else none.
            const auto ahead = [&](const double o) -> std::optional<double> {
                const double tolerance = first ? 0.5 : 0.0;
                if (step.forward ? o < step.entry - tolerance : o > step.entry + tolerance) return std::nullopt;
                return std::abs(o - step.entry);
            };
            std::optional<std::pair<double, std::string>> hit; // the nearest other station's
            std::optional<double> own_track;
            const auto consider = [&](const std::optional<double> at, const std::string& station) {
                if (at && station != own && (!hit || *at < hit->first)) hit = std::pair(*at, station);
            };
            if (const auto it = spans_.find(step.node); it != spans_.end()) {
                for (const auto& span : it->second) {
                    if (step.forward ? span.to < step.entry : span.from > step.entry) continue;
                    const double onto = step.forward ? (std::max)(span.from, step.entry) : (std::min)(span.to, step.entry);
                    const double at = std::abs(onto - step.entry);
                    if (tracks_[span.track].station == own) {
                        if (!own_track || at < *own_track) own_track = at;
                    } else {
                        consider(at, tracks_[span.track].station);
                    }
                }
            }
            if (const auto it = line_ends.find(step.node); it != line_ends.end())
                for (const auto& [o, station] : it->second) consider(ahead(o), station);
            if (const auto it = signals_.find(step.node); it != signals_.end())
                for (const auto& s : it->second)
                    if (const auto entry = signal_entry_.find(s.object); entry != signal_entry_.end()) consider(ahead(s.offset), entry->second);
            if (hit && (!own_track || hit->first <= *own_track)) {
                const double at = distance + hit->first;
                ends[hit->second].push_back({{step.node, step.forward}, step.forward ? step.entry + hit->first : step.entry - hit->first});
                if (const auto [it, added] = found.insert({hit->second, at}); !added) it->second = (std::min)(it->second, at);
                continue;
            }
            if (own_track) continue;
            const double length = node_length(network, step.node);
            const double leave = distance + (step.forward ? length - step.entry : step.entry);
            arrivals(network, step.node, step.forward, false, next);
            for (const auto& a : next) {
                came[{a.node, a.forward}].push_back({step.node, step.forward});
                if (done.contains({a.node, a.forward})) continue;
                steps.push_back({a.node, a.forward, a.forward ? 0.0 : node_length(network, a.node), leave});
                queue.push({leave, steps.size() - 1});
            }
        }
        for (const auto& [station, list] : ends) {
            auto& parts = stretches_[{own, station}];
            std::vector<std::pair<std::uint32_t, bool>> back;
            std::set<std::pair<std::uint32_t, bool>> seen;
            const auto add = [&](const std::pair<std::uint32_t, bool>& at, const std::optional<double> to) {
                if (!seen.insert(at).second) return;
                const double a = at == std::pair(from.node, from.forward) ? from.offset : at.second ? 0.0 : node_length(network, at.first);
                const double b = to ? *to : at.second ? node_length(network, at.first) : 0.0;
                parts.push_back({at.first, (std::min)(a, b), (std::max)(a, b)});
                back.push_back(at);
            };
            for (const auto& [at, to] : list) add(at, to);
            while (!back.empty()) {
                const auto at = back.back();
                back.pop_back();
                if (const auto it = came.find(at); it != came.end())
                    for (const auto& before : it->second) add(before, std::nullopt);
            }
        }
        std::vector<std::pair<double, std::string>> order;
        for (const auto& [station, m] : found) order.emplace_back(m, station);
        std::sort(order.begin(), order.end());
        std::vector<std::string> out;
        for (auto& [m, station] : order) out.push_back(std::move(station));
        return out;
    };
    std::map<std::tuple<std::string, std::uint32_t, bool, long long>, std::vector<std::string>> looked;
    for (auto& route : routes_) {
        if (!route.to_line || route.shunting) continue;
        const auto end = route.leg.at(route.length);
        if (!end) continue;
        const auto key = std::tuple(route.station, end->node, end->forward, std::llround(end->offset));
        auto it = looked.find(key);
        if (it == looked.end()) it = looked.emplace(key, stations_ahead(*end, route.station)).first;
        route.toward = it->second;
    }
}

std::vector<const MapRoute*> ElectronicMap::routes_into(const std::size_t track) const {
    std::vector<const MapRoute*> out;
    for (const auto& route : routes_)
        if (route.to_track == track) out.push_back(&route);
    std::stable_sort(out.begin(), out.end(), [](const MapRoute* a, const MapRoute* b) { return a->alternative < b->alternative; });
    return out;
}

std::vector<const MapRoute*> ElectronicMap::routes_out_of(const std::size_t track) const {
    std::vector<const MapRoute*> out;
    for (const auto& route : routes_)
        if (route.from_track == track) out.push_back(&route);
    std::stable_sort(out.begin(), out.end(), [](const MapRoute* a, const MapRoute* b) { return a->alternative < b->alternative; });
    return out;
}

std::vector<std::int32_t> signal_units_by_item(const TrackNetwork& network, const formats::RouteDatabase& database) {
    const auto& db = network.database();
    auto units = formats::rts_signal_units(db, database);
    std::vector<char> taken(database.signal_units.size(), 0);
    for (const auto u : units)
        if (u >= 0 && static_cast<std::size_t>(u) < taken.size()) taken[static_cast<std::size_t>(u)] = 1;
    const auto signal = [&](const std::uint32_t item) { return item < db.items.size() && db.items[item].kind == formats::TrackItemKind::signal; };
    const auto stands = [](const TrackPoint& p, const formats::RouteSignalUnit& unit) {
        return p.tile_x == unit.position.tile_x && p.tile_z == unit.position.tile_z && std::abs(p.x - unit.position.x) <= 0.2
               && std::abs(p.y - unit.position.y) <= 0.2 && std::abs(p.z - unit.position.z) <= 0.2;
    };
    // The items 0x402F80 moves, as SignalSystem's units have them: per
    // vector node in TrItemRefs order, the first item of a place and
    // direction; the first later one at that place facing the other way.
    for (const auto& node : db.nodes) {
        if (node.kind != formats::TrackNodeKind::vector) continue;
        const auto& refs = node.items;
        for (std::size_t k = 0; k < refs.size(); ++k) {
            if (!signal(refs[k])) continue;
            const auto& head = db.items[refs[k]];
            bool first = true;
            for (std::size_t j = 0; j < k && first; ++j)
                if (signal(refs[j]) && db.items[refs[j]].distance == head.distance && db.items[refs[j]].signal_direction == head.signal_direction)
                    first = false;
            if (!first) continue;
            for (std::size_t m = k + 1; m < refs.size(); ++m) {
                if (!signal(refs[m])) continue;
                const auto& item = db.items[refs[m]];
                if (item.distance != head.distance || item.signal_direction == head.signal_direction) continue;
                const auto place = rts_moved_place(network, node.index, item);
                if (!place) break;
                for (std::size_t u = 0; u < database.signal_units.size(); ++u) {
                    if (taken[u] || !stands(*place, database.signal_units[u])) continue;
                    // Every item of its place and direction (one object).
                    for (std::size_t n = m; n < refs.size(); ++n)
                        if (signal(refs[n]) && db.items[refs[n]].distance == item.distance && db.items[refs[n]].signal_direction == item.signal_direction)
                            units[refs[n]] = static_cast<std::int32_t>(u);
                    taken[u] = 1;
                    break;
                }
                break;
            }
        }
    }
    return units;
}

std::vector<MapSignal> map_signals(const SignalSystem& signals, const std::span<const std::int32_t> item_unit,
                                   const formats::RouteDatabase& database) {
    std::vector<MapSignal> out;
    std::set<std::uint32_t> taken;
    for (const auto& head : signals.heads()) {
        if (!head.placed || !head.type || head.type->function != formats::SignalFunction::normal) continue;
        // A shunting signal (М36) described as a train one: not the map's.
        if (head.track_item < item_unit.size()) {
            const auto u = item_unit[head.track_item];
            if (u >= 0 && static_cast<std::size_t>(u) < database.signal_units.size()
                && shunting_signal_name(database.signal_units[static_cast<std::size_t>(u)].name))
                continue;
        }
        if (!taken.insert(head.object).second) continue;
        std::string name;
        if (head.track_item < item_unit.size())
            if (const auto u = item_unit[head.track_item]; u >= 0 && static_cast<std::size_t>(u) < database.signal_units.size())
                name = database.signal_units[static_cast<std::size_t>(u)].name;
        out.push_back({.object = head.object, .node = head.node, .offset = head.offset, .forward = head.forward, .name = std::move(name)});
    }
    return out;
}

std::uint32_t ElectronicMap::line_number(const std::uint32_t node) const {
    const auto it = line_numbers_.find(node);
    return it == line_numbers_.end() ? 0 : it->second;
}

ElectronicMap::Found ElectronicMap::line_beside(const TrackNetwork& network, const std::uint32_t node, const double offset,
                                                const bool forward, const std::uint32_t number) const {
    Found found;
    const auto front = network.point(node, offset);
    if (!front) return found;
    const double fx = world_x(*front), fz = world_z(*front);
    // The nearest point of a line track of the number within line_reach.
    const auto reach_cells = static_cast<std::int64_t>(std::ceil(line_reach / line_cell));
    const auto cx = static_cast<std::int64_t>(std::floor(fx / line_cell));
    const auto cz = static_cast<std::int64_t>(std::floor(fz / line_cell));
    std::optional<LinePoint> best;
    double best_d2 = line_reach * line_reach;
    const auto take = [&](const std::uint32_t n, const double at) {
        const auto p = network.point(n, at);
        if (!p) return;
        const double dx = world_x(*p) - fx, dz = world_z(*p) - fz;
        if (const double d2 = dx * dx + dz * dz; d2 <= best_d2) {
            best_d2 = d2;
            best = LinePoint{n, at};
        }
    };
    for (std::int64_t ix = cx - reach_cells; ix <= cx + reach_cells; ++ix) {
        for (std::int64_t iz = cz - reach_cells; iz <= cz + reach_cells; ++iz) {
            const auto cell = line_cells_.find(cell_key(ix, iz));
            if (cell == line_cells_.end()) continue;
            for (const auto& lp : cell->second)
                if (lp.node != node && line_number(lp.node) == number) take(lp.node, lp.offset);
        }
    }
    if (!best) return found;
    {
        const LinePoint coarse = *best;
        const double length = node_length(network, coarse.node);
        for (double at = (std::max)(coarse.offset - 10.0, 0.0); at <= (std::min)(coarse.offset + 10.0, length); at += 1.0) take(coarse.node, at);
    }
    // The way the front runs, along that track.
    const auto p = network.point(best->node, best->offset);
    if (!p) return found;
    constexpr double pi = 3.14159265358979323846;
    const double heading = static_cast<double>(front->heading) + (forward ? 0.0 : pi);
    const bool up = std::cos(static_cast<double>(p->heading) - heading) >= 0.0;
    // Where that track begins ahead (the nearest point its first, past a
    // station's throat): the metres up to it, straight on, as in a station.
    const double lead = (std::max)((world_x(*p) - fx) * std::sin(heading) + (world_z(*p) - fz) * std::cos(heading), 0.0);
    found.found = true;
    found.distance = lead;
    found.at_node = best->node;
    found.at_offset = best->offset;
    found.at_forward = up;
    return found;
}

ElectronicMap::Found ElectronicMap::line_abreast(const TrackNetwork& network, const std::uint32_t node, const double offset,
                                                 const bool forward, const std::uint32_t number) const {
    const auto beside = line_beside(network, node, offset, forward, number);
    if (!beside.found) return beside;
    // Its next train signal on (as the switches' MainRoute lie), either facing.
    auto found = along_main(network, beside.at_node, beside.at_offset, beside.at_forward, beside.distance, true, true);
    found.found = found.has_target;
    return found;
}

bool ElectronicMap::stretch_lacks(const std::uint32_t node, const std::uint32_t number) const {
    if (!one_track_lines_.contains(node)) return false;
    const auto line = line_number(node);
    return line != 0 && line != number;
}

bool ElectronicMap::stretch_has(const TrackNetwork& network, const std::uint32_t node, const double offset, const bool forward,
                                const std::uint32_t number) const {
    const auto line = line_number(node);
    if (line == 0 || one_track_lines_.contains(node) || track_at(node, offset)) return false;
    return line == number || line_abreast(network, node, offset, forward, number).has_target;
}

bool ElectronicMap::out_onto_lacking(const TrackNetwork& network, const MapRoute& r, const std::uint32_t number) const {
    const auto end = r.leg.at(r.length);
    if (!r.to_line || !end) return false;
    std::uint32_t node = end->node;
    bool forward = end->forward;
    // To the far end of `node` from the route's: the first node reaching
    // on past stretch_lead the last looked at.
    double on = forward ? node_length(network, node) - end->offset : end->offset;
    for (int guard = 0; guard < 16; ++guard) {
        if (stretch_lacks(node, number)) return true;
        if (line_number(node) == number || on > stretch_lead) return false;
        const auto next = main_onward(network, node, forward);
        if (!next) return false;
        node = next->node;
        forward = next->forward;
        on += node_length(network, node);
    }
    return false;
}

const MapTrack* ElectronicMap::track_of(const std::uint32_t object) const {
    const auto it = signal_track_.find(object);
    return it == signal_track_.end() ? nullptr : &tracks_[it->second];
}

bool ElectronicMap::against_line(const std::uint32_t node, const bool forward) const {
    if (line_number(node) == 0 || single_lines_.contains(node)) return false;
    const auto way = line_ways_.find(node);
    return way != line_ways_.end() && (way->second > 0) != forward;
}

ElectronicMap::Found ElectronicMap::along_main(const TrackNetwork& network, std::uint32_t node, double offset, bool forward,
                                               double already, bool strictly_ahead, const bool line_way, const bool as_set,
                                               const bool against) const {
    Found found;
    std::set<std::pair<std::uint32_t, bool>> seen;
    std::vector<Arrival> next;
    double distance = already;
    while (distance <= horizon && seen.insert({node, forward}).second) {
        if (const auto list = signals_.find(node); list != signals_.end()) {
            const Signal* first = nullptr;
            for (const auto& s : list->second) {
                if (line_way || (against && against_line(node, forward))) {
                    // On the line's nodes its way's signals (and a station's
                    // entry facing the train: ЧД onto 1); past them (a
                    // station) those facing the train. Its back to the
                    // train, only a block signal: no station track's, no
                    // entry (testers 2026-12-09: an even train has no Н on
                    // its way, backs to it only block signals). A single
                    // line's: those facing the train (testers 2026-12-23).
                    if (line_number(node) == 0 || single_lines_.contains(node)) {
                        if (s.forward != forward) continue;
                    } else {
                        const bool entry = signal_entry_.contains(s.object);
                        if (const auto way = line_ways_.find(node);
                            way != line_ways_.end() && (way->second > 0) != s.forward && !(entry && s.forward == forward))
                            continue;
                        if (s.forward != forward && (signal_track_.contains(s.object) || entry)) continue;
                    }
                } else if (s.forward != forward) {
                    continue;
                }
                const bool ahead = forward ? (strictly_ahead ? s.offset > offset : s.offset >= offset)
                                           : (strictly_ahead ? s.offset < offset : s.offset <= offset);
                if (!ahead) continue;
                // Two heads at one place (back to back): the one facing the train.
                if (!first || (forward ? s.offset < first->offset : s.offset > first->offset)
                    || (s.offset == first->offset && s.forward == forward && first->forward != forward))
                    first = &s;
            }
            if (first) {
                found.has_target = true;
                found.object = first->object;
                found.distance = distance + std::abs(first->offset - offset);
                found.at_node = node;
                found.at_offset = first->offset;
                found.at_forward = forward;
                return found;
            }
        }
        const double length = node_length(network, node);
        distance += forward ? length - offset : offset;
        arrivals(network, node, forward, true, next, as_set);
        if (next.empty()) break;
        node = next.front().node;
        forward = next.front().forward;
        offset = forward ? 0.0 : node_length(network, node);
        strictly_ahead = false;
    }
    return found;
}

std::optional<std::size_t> ElectronicMap::track_at(const std::uint32_t node, const double offset) const {
    const auto spans = spans_.find(node);
    if (spans == spans_.end()) return std::nullopt;
    for (const auto& span : spans->second)
        if (offset >= span.from && offset <= span.to) return span.track;
    return std::nullopt;
}

ElectronicMap::Found ElectronicMap::abreast(const TrackNetwork& network, const std::uint32_t node, const double offset, const bool forward,
                                            const std::string& station, const std::uint32_t number, const std::string* park) const {
    Found found;
    const auto front = network.point(node, offset);
    if (!front) return found;
    const auto distance2 = [&](const TrackPoint& p) {
        const double dx = (p.tile_x - front->tile_x) * 2048.0 + (p.x - front->x);
        const double dz = (p.tile_z - front->tile_z) * 2048.0 + (p.z - front->z);
        return dx * dx + dz * dz;
    };
    // Along a track: metres from its first end (a point on span `k`, or
    // past its ends on that span's node).
    const auto along_track = [](const MapTrack& track, const std::size_t k, const double at) {
        double base = 0.0;
        for (std::size_t i = 0; i < k; ++i) base += track.spans[i].to - track.spans[i].from;
        const auto& span = track.spans[k];
        return base + (span.forward ? at - span.from : span.to - at);
    };
    constexpr double pi = 3.14159265358979323846;
    const double heading = static_cast<double>(front->heading) + (forward ? 0.0 : pi);
    // Of the station's tracks of the number ("2", "2А"), the nearest to
    // the front with a signal ahead.
    double best_d2 = -1.0;
    double nearest_d2 = -1.0;
    bool nearest_passed = false;
    for (std::size_t t = 0; t < tracks_.size(); ++t) {
        const auto& track = tracks_[t];
        if (track.station != station || track.spans.empty() || !answers(t, number)) continue;
        // Within the train's park (the testers, 2026-11-21: not the next
        // park's); the main ones also on the station's unlettered tracks.
        if (park && track.park != *park && !(line_of(number) <= 2 && track.park.empty())) continue;
        // Its point nearest the front: every 10 m, then to the metre.
        std::size_t near_span = 0;
        double near_at = 0.0, near_d2 = -1.0;
        const auto take = [&](const std::size_t k, const double at) {
            const auto p = network.point(track.spans[k].node, at);
            if (!p) return;
            const double d2 = distance2(*p);
            if (near_d2 < 0.0 || d2 < near_d2) {
                near_span = k;
                near_at = at;
                near_d2 = d2;
            }
        };
        for (std::size_t k = 0; k < track.spans.size(); ++k) {
            for (double at = track.spans[k].from; at < track.spans[k].to; at += 10.0) take(k, at);
            take(k, track.spans[k].to);
        }
        if (near_d2 < 0.0) continue;
        {
            const auto& span = track.spans[near_span];
            const double coarse = near_at;
            for (double at = (std::max)(coarse - 10.0, span.from); at <= (std::min)(coarse + 10.0, span.to); at += 1.0) take(near_span, at);
        }
        const double here = along_track(track, near_span, near_at);
        double length = 0.0;
        for (const auto& span : track.spans) length += span.to - span.from;
        // The way the front runs, along the track.
        const auto p = network.point(track.spans[near_span].node, near_at);
        if (!p) continue;
        const double track_heading = static_cast<double>(p->heading) + (track.spans[near_span].forward ? 0.0 : pi);
        const bool up = std::cos(track_heading - heading) >= 0.0;
        // Before its near end (the throat) the metres up to it, straight
        // on. Past its far end (its signal nearer than the train's own) the
        // metres the front is on past it, along the track's way: its
        // signals behind the front passed, the next one on that way (the
        // testers' 2026-11-21: to then the distance stood at the metres
        // from its end to its exit signal, 2, past 50 m off its end the
        // track was dropped). However far aside (a park of the station's,
        // the testers' 2026-11-21: to then no more than 500 m off).
        const bool far_end = up ? here >= length - 0.5 : here <= 0.5;
        const bool near_end = up ? here <= 0.5 : here >= length - 0.5;
        const double dx = (front->tile_x - p->tile_x) * 2048.0 + (front->x - p->x);
        const double dz = (front->tile_z - p->tile_z) * 2048.0 + (front->z - p->z);
        double lead = 0.0, past = 0.0;
        if (near_end && near_d2 > 1.0) {
            // TrackPoint headings: 0 along +z, growing towards +x.
            const double hx = std::sin(heading), hz = std::cos(heading);
            lead = -(dx * hx + dz * hz);
            if (lead < 0.0) continue;
        } else if (far_end && near_d2 > 1.0) {
            const double way = track_heading + (up ? 0.0 : pi);
            past = (std::max)(dx * std::sin(way) + dz * std::cos(way), 0.0);
        }
        // Its signals facing that way ahead of the point: the nearest.
        Found on_track;
        for (const auto& [object, index] : signal_track_) {
            if (index != t) continue;
            const auto place = signal_place_.find(object);
            if (place == signal_place_.end()) continue;
            const auto& s = place->second;
            std::optional<std::size_t> k;
            double gap = 0.0;
            for (std::size_t i = 0; i < track.spans.size(); ++i) {
                const auto& span = track.spans[i];
                if (span.node != s.node) continue;
                const double g = s.offset < span.from ? span.from - s.offset : s.offset > span.to ? s.offset - span.to : 0.0;
                if (!k || g < gap) {
                    k = i;
                    gap = g;
                }
            }
            if (!k) continue;
            const auto& span = track.spans[*k];
            const bool faces_up = s.forward == span.forward; // trains running up the track approach it
            if (faces_up != up) continue;
            const double at = along_track(track, *k, s.offset);
            const double ahead = (up ? at - here : here - at) - past;
            if (ahead < 0.0) continue;
            const double d = ahead + lead;
            if (!on_track.has_target || d < on_track.distance) {
                on_track.found = on_track.has_target = true;
                on_track.object = object;
                on_track.distance = d;
                on_track.track = t;
            }
        }
        // The nearest track of the number: behind the front, its signals
        // passed (the testers' 2026-11-21: then the first block signal, not
        // another park's track of the number further on).
        if (nearest_d2 < 0.0 || near_d2 < nearest_d2) {
            nearest_d2 = near_d2;
            nearest_passed = far_end && past > 1.0 && !on_track.has_target;
        }
        if (best_d2 >= 0.0 && near_d2 >= best_d2) continue;
        // None of its own ahead (its exit past 60 m from its end, on
        // another node): the first train signal on from the point along
        // the track's way ahead of the front, unless another track's.
        if (!on_track.has_target) {
            const bool node_forward = up == track.spans[near_span].forward;
            auto on = along_main(network, track.spans[near_span].node, near_at, node_forward, lead - past, false);
            for (int k = 0; k < 16 && on.has_target && on.distance < 0.0; ++k) {
                const auto place = signal_place_.find(on.object);
                if (place == signal_place_.end()) break;
                on = along_main(network, place->second.node, place->second.offset, place->second.forward, on.distance, true);
            }
            if (on.has_target && on.distance < 0.0) on = {};
            const auto owner = on.has_target ? signal_track_.find(on.object) : signal_track_.end();
            if (on.has_target && (owner == signal_track_.end() || owner->second == t)) {
                on_track = on;
                on_track.found = true;
                on_track.track = t;
            }
        }
        if (!on_track.has_target) continue;
        found = on_track;
        best_d2 = near_d2;
    }
    // A side track's (not the main tracks' 1, 2: the line's of theirs then).
    if (nearest_passed && line_of(number) > 2) return Found{.passed = true};
    return found;
}

ElectronicMap::Found ElectronicMap::first_block(const TrackNetwork& network, const std::uint32_t node, const double offset,
                                                const bool forward, const std::string& station) const {
    const auto station_signal = [&](const std::uint32_t object) {
        if (const auto t = signal_track_.find(object); t != signal_track_.end()) return tracks_[t->second].station == station;
        if (const auto e = signal_entry_.find(object); e != signal_entry_.end()) return e->second == station;
        return false;
    };
    // Along the junctions as they are set: the train's own way.
    auto on = along_main(network, node, offset, forward, 0.0, true, false, true);
    for (int k = 0; k < 32 && on.has_target && station_signal(on.object); ++k) {
        const auto place = signal_place_.find(on.object);
        if (place == signal_place_.end()) break;
        on = along_main(network, place->second.node, place->second.offset, place->second.forward, on.distance, true, false, true);
    }
    if (on.has_target && station_signal(on.object)) on = {};
    on.found = on.has_target;
    return on;
}

ElectronicMap::Found ElectronicMap::search(const TrackNetwork& network, const std::uint32_t node, const double offset, const bool forward,
                                           const std::uint32_t number) const {
    Found found;
    std::vector<Visit> visits;
    double best = 0.0;
    const auto last = nearest(network, visits, {{.node = node, .forward = forward, .entry = offset}}, horizon,
                              [&](const Visit& v, double& at) {
                                  const auto spans = spans_.find(v.node);
                                  if (spans == spans_.end()) return false;
                                  bool any = false;
                                  for (const auto& span : spans->second) {
                                      if (!answers(span.track, number)) continue;
                                      // The span's part ahead on this node.
                                      double onto = 0.0;
                                      if (v.forward) {
                                          if (span.to < v.entry) continue;
                                          onto = (std::max)(span.from, v.entry);
                                      } else {
                                          if (span.from > v.entry) continue;
                                          onto = (std::min)(span.to, v.entry);
                                      }
                                      const double d = v.distance + std::abs(onto - v.entry);
                                      if (!any || d < at) {
                                          at = d;
                                          any = true;
                                      }
                                  }
                                  return any;
                              },
                              best);
    if (!last) return found;
    found.found = true;
    const double goal_distance = best;
    // Which track it is: the nearest of the number on that node.
    {
        const auto& v = visits[*last];
        double nearest_d = -1.0;
        for (const auto& span : spans_.at(v.node)) {
            if (!answers(span.track, number)) continue;
            const double onto = v.forward ? (std::max)(span.from, v.entry) : (std::min)(span.to, v.entry);
            const double d = std::abs(onto - v.entry);
            if (nearest_d < 0.0 || d < nearest_d) {
                nearest_d = d;
                found.track = span.track;
            }
        }
    }
    // The train signals along the way in order (every node of it to its
    // end: the way goes on from there), the first the target; those before
    // the track counted, and those before its first turn off MainRoute.
    const auto way = way_to(visits, *last);
    std::optional<double> turn;
    {
        std::vector<Arrival> main;
        for (std::size_t i = 0; i + 1 < way.size() && !turn; ++i) {
            arrivals(network, way[i].node, way[i].forward, true, main);
            const bool on_main = std::any_of(main.begin(), main.end(), [&](const Arrival& a) {
                return a.node == way[i + 1].node && a.forward == way[i + 1].forward;
            });
            if (!on_main) turn = way[i + 1].distance;
        }
    }
    for (std::size_t i = 0; i < way.size(); ++i) {
        const auto& v = way[i];
        const auto list = signals_.find(v.node);
        if (list == signals_.end()) continue;
        std::vector<const Signal*> ahead;
        for (const auto& s : list->second) {
            if (s.forward != v.forward) continue;
            const bool is_ahead = i == 0 ? (v.forward ? s.offset > v.entry : s.offset < v.entry)
                                         : (v.forward ? s.offset >= v.entry : s.offset <= v.entry);
            if (is_ahead) ahead.push_back(&s);
        }
        std::sort(ahead.begin(), ahead.end(),
                  [&](const Signal* a, const Signal* b) { return v.forward ? a->offset < b->offset : a->offset > b->offset; });
        for (const auto* s : ahead) {
            const double d = v.distance + std::abs(s->offset - v.entry);
            if (d < goal_distance) ++found.signals_before;
            if (turn && d < *turn) ++found.signals_before_turn;
            if (!found.has_target) {
                found.has_target = true;
                found.object = s->object;
                found.distance = d;
            }
        }
    }
    if (found.has_target) return found;
    // None up to the track's node's end: on along MainRoute from there.
    const auto& v = way.back();
    const double length = node_length(network, v.node);
    const double leave = v.distance + (v.forward ? length - v.entry : v.entry);
    std::vector<Arrival> next;
    arrivals(network, v.node, v.forward, true, next);
    if (next.empty()) return found;
    const auto on = along_main(network, next.front().node, next.front().forward ? 0.0 : node_length(network, next.front().node),
                               next.front().forward, leave, false);
    found.has_target = on.has_target;
    found.object = on.object;
    found.distance = on.distance;
    return found;
}

EkWay ElectronicMap::way(const TrackNetwork& network, const std::uint32_t node, const double offset, const bool forward,
                         const std::uint32_t number, const double beyond) const {
    EkWay out;
    if (!takes(number)) return out;
    std::vector<Visit> visits;
    double best = 0.0;
    // The switches as they lie, where the way can (testers 2026-11-29: past
    // Н1 at Краснодарская, Pavlovsk_RTS, the crossover onto the other main
    // track was a metre shorter to Данилово's 1 than straight on, and its
    // turnout gave a limit at once): a junction taken against its position
    // counts a kilometre more. A way only that way still finds the track.
    constexpr double against_cost = 1000.0;
    const auto last = nearest(network, visits, {{.node = node, .forward = forward, .entry = offset}}, horizon,
                              [&](const Visit& v, double& at) {
                                  const auto spans = spans_.find(v.node);
                                  if (spans == spans_.end()) return false;
                                  bool any = false;
                                  for (const auto& span : spans->second) {
                                      if (!answers(span.track, number)) continue;
                                      if (v.forward ? span.to < v.entry : span.from > v.entry) continue;
                                      const double onto = v.forward ? (std::max)(span.from, v.entry) : (std::min)(span.to, v.entry);
                                      const double d = v.distance + std::abs(onto - v.entry);
                                      if (!any || d < at) {
                                          at = d;
                                          any = true;
                                      }
                                  }
                                  return any;
                              },
                              best, against_cost);
    if (!last) return out;
    best -= visits[*last].penalty; // the metres to the track
    auto steps = way_to(visits, *last);
    // On through the track along MainRoute (a trailing junction's trunk
    // whichever branch it is entered by: the way off a side track).
    double reach = best + beyond;
    std::vector<Arrival> next;
    for (int guard = 0; guard < 256; ++guard) {
        const auto& v = steps.back();
        const double leave = v.distance + (v.forward ? node_length(network, v.node) - v.entry : v.entry);
        if (leave > reach) break;
        arrivals(network, v.node, v.forward, true, next);
        if (next.empty()) break;
        steps.push_back({.node = next.front().node,
                         .forward = next.front().forward,
                         .entry = next.front().forward ? 0.0 : node_length(network, next.front().node),
                         .distance = leave});
    }
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const auto& v = steps[i];
        out.parts.push_back({.node = v.node,
                             .forward = v.forward,
                             .entry = i == 0 ? offset : v.entry,
                             .exit = v.forward ? node_length(network, v.node) : 0.0,
                             .distance = v.distance});
        if (i + 1 < steps.size()) {
            // A limit where a switch between them is passed on a curved path.
            const float speed = junctions_speed(network, v.node, v.forward, steps[i + 1].node);
            if (speed > 0.0f) out.turns.push_back({.distance = steps[i + 1].distance, .speed = speed});
        }
    }
    return out;
}

namespace {

// Metres the front went between two steps, the way it faces (< 0 back), by
// the shortest way within 300 m, whatever the junctions are set for by now;
// none: put elsewhere, turned round.
std::optional<double> travelled(const TrackNetwork& network, const TrackLocation& from, const TrackLocation& to) {
    if (from.node == to.node) {
        if (from.forward != to.forward) return std::nullopt;
        return from.forward ? to.offset - from.offset : from.offset - to.offset;
    }
    constexpr double reach = 300.0;
    std::vector<Arrival> next;
    std::optional<double> best;
    for (const bool back : {false, true}) {
        struct End {
            std::uint32_t node{};
            bool forward = true;
            double done{}; // m to its end
        };
        const bool way = from.forward != back;
        std::vector<End> ends{{from.node, way, way ? node_length(network, from.node) - from.offset : from.offset}};
        for (std::size_t i = 0; i < ends.size() && ends.size() < 200; ++i) {
            const auto end = ends[i];
            if (end.done > (best ? std::abs(*best) : reach)) continue;
            arrivals(network, end.node, end.forward, false, next);
            for (const auto& a : next) {
                const double length = node_length(network, a.node);
                if (a.node == to.node && a.forward == (to.forward != back)) {
                    const double metres = end.done + (a.forward ? to.offset : length - to.offset);
                    if (metres <= reach && (!best || metres < std::abs(*best))) best = back ? -metres : metres;
                } else {
                    ends.push_back({a.node, a.forward, end.done + length});
                }
            }
        }
    }
    return best;
}

} // namespace

std::optional<TrackLocation> ElectronicMap::out_along(const TrackNetwork& network, const MapRoute& r, const double from, const double to,
                                                      std::vector<std::uint32_t>& met) const {
    for (const auto& s : r.signals)
        if (s.distance > from && s.distance <= to && s.distance <= r.length) met.push_back(s.object);
    if (to <= r.length) return r.leg.at((std::max)(to, 0.0));
    auto at = r.leg.at(r.length);
    if (!at) return std::nullopt;
    double done = r.length;
    for (auto signal = *at; ;) {
        const auto next = along_main(network, signal.node, signal.offset, signal.forward, 0.0, true, false, false);
        if (!next.has_target || done + next.distance > to) break;
        done += next.distance;
        if (done > from) met.push_back(next.object);
        signal = {next.at_node, next.at_offset, next.at_forward};
        at = signal;
    }
    std::vector<Arrival> next;
    for (int nodes = 0; nodes < 10000; ++nodes) {
        const double length = node_length(network, at->node);
        const double rest = at->forward ? length - at->offset : at->offset;
        if (done + rest >= to) {
            at->offset += at->forward ? to - done : done - to;
            return at;
        }
        done += rest;
        arrivals(network, at->node, at->forward, true, next);
        if (next.empty()) return std::nullopt;
        *at = {next.front().node, next.front().forward ? 0.0 : node_length(network, next.front().node), next.front().forward};
    }
    return std::nullopt;
}

void ElectronicMap::past_fork(EkState& state, const TrackNetwork& network, const TrackLocation& front, const std::uint32_t entered,
                              const std::span<const std::uint32_t> passed, double& moved) const {
    const auto went = state.front ? travelled(network, *state.front, front) : std::nullopt;
    state.front = front;
    moved = went.value_or(0.0);
    if (!state.branch_past) return;
    // At another station (its entry signal passed, a track of it), the train
    // put elsewhere or the number taken off: its own place, found as for a
    // number entered there.
    const auto& station = routes_[*state.branch_departure].station;
    const auto here = track_at(front.node, front.offset);
    const bool arrived = (here && tracks_[*here].station != station) || std::any_of(passed.begin(), passed.end(), [&](const std::uint32_t object) {
        if (signal_entry_.contains(object)) return true;
        const auto it = signal_track_.find(object);
        return it != signal_track_.end() && tracks_[it->second].station != station;
    });
    if (went && !arrived && takes(entered_as(state, entered))) {
        *state.branch_past += moved;
        return;
    }
    if (state.beside)
        state = EkState{.parity = state.parity, .branch_requests = state.branch_requests, .front = front, .line = state.line};
    state.branch_past.reset();
}

void ElectronicMap::keep_to_line(EkState& state, const TrackNetwork& network, TrackLocation& at, const std::uint32_t number, const double moved,
                                 const bool turned, std::vector<std::uint32_t>& met) const {
    // From the route's first signal (its track's) on: some have more of the
    // station's before the exit.
    const auto past_start = [&]() {
        const auto& r = routes_[*state.branch_departure];
        return exit_along(r) + *state.branch_past - (r.signals.empty() ? 0.0 : r.signals.front().distance);
    };
    if (!state.branch_past || !state.branch_departure || past_start() <= 0.0) {
        state.beside.reset();
        return;
    }
    if (turned) {
        const auto& was = routes_[*state.branch_departure];
        for (const auto r : plan(was.station, was.from, was.start_heading, number, state.parity, &state))
            if (routes_[r].station == was.station && routes_[r].to_line) {
                state.branch_departure = r;
                break;
            }
    }
    const auto& route = routes_[*state.branch_departure];
    const double along = exit_along(route) + *state.branch_past;
    std::vector<std::uint32_t> beside_met;
    const auto beside = out_along(network, route, along - (std::max)(moved, 0.0), along, beside_met);
    if (!beside) { // the track ends: its own place again
        state = EkState{.parity = state.parity, .front = state.front, .line = state.line};
        return;
    }
    if (beside->node == at.node && beside->forward == at.forward) { // the train is on it
        state.beside.reset();
        return;
    }
    state.beside = beside;
    at = *beside;
    met = std::move(beside_met);
}

// К1 (testers 2026-12-23, as the real КЛУБ-У's): at a station whose lines
// lead to more than one neighbour (EkCorrections::branches) the ЭК leaves
// by the line to its main one; К1, within the station's reach past the exit
// of the route out the ЭК planned, the next neighbour its lines lead to
// that way, round to the main one again; the table's way planned again at
// once. Elsewhere, "без ЭК", or further on: not taken.
// Past that exit the ЭК keeps to its line up to the next station the train
// comes to (testers 2026-12-31; EkState::branch_past).
EkTarget ElectronicMap::update(EkState& state, const TrackNetwork& network, const std::uint32_t front_node, const double front_offset,
                               const bool front_forward, const std::uint32_t entered, const std::span<const std::uint32_t> front_passed) const {
    TrackLocation at{front_node, front_offset, front_forward};
    double moved = 0.0;
    if (!branches_.empty()) past_fork(state, network, at, entered, front_passed, moved);
    // A line's own number (EkCorrections::lines): on the line its code, off
    // it the number itself past the first signal (as a side track's, "ЭК"
    // up to the first signal past its own).
    if (state.line || !own_lines_.empty()) {
        if (const auto on = own_line_at(front_node, front_offset, front_forward, entered))
            state.line = on;
        else if (entered_as(state, entered) == entered ||
                 std::any_of(front_passed.begin(), front_passed.end(), [&](const std::uint32_t object) { return signal_place_.contains(object); }))
            state.line.reset();
    }
    const auto number = entered_as(state, entered);
    EkTarget answer;
    bool replan = false;
    for (; state.branch_requests > 0; --state.branch_requests)
        replan = branch_command(state, network, front_node, front_offset, number, answer) || replan;
    std::vector<std::uint32_t> met(front_passed.begin(), front_passed.end());
    if (!branches_.empty()) keep_to_line(state, network, at, number, moved, replan, met);
    auto out = follow(state, network, at.node, at.offset, at.forward, number, met, replan);
    // "Без ЭК", though the number is a track of the station the train is at:
    // no route from its way leads there (its switches are passed: testers
    // 2026-12-31, Chernyshevsk's Совхозная, past ЧМ2 only 2 and 4 ahead, 1
    // and 3 "without the ЭК"). A real КЛУБ goes by where the train is along
    // the line and the track entered, not by how the train came there: the
    // track's routes then, from abreast of them. Beside `state`, that goes on
    // as if there were none, so what the ЭК finds by itself comes first.
    if (out.matched || line_of(number) <= 2 || !takes(number)) {
        state.abreast.clear();
        state.unled = false;
    } else {
        // Another number entered: looked for anew.
        if (!state.abreast.empty() && state.abreast.front().number != number) state.abreast.clear();
        // Not at once: short of an entry signal the ЭК finds it a moment later.
        const bool search = state.abreast.empty() && std::exchange(state.unled, true) && abreast_of_number(state, network, at.node, at.offset, at.forward, number);
        if (!state.abreast.empty()) {
            auto led = follow(state.abreast.front(), network, at.node, at.offset, at.forward, number, search ? std::span<const std::uint32_t>() : met, false);
            if (led.matched) {
                out = std::move(led);
            } else {
                state.abreast.clear();
                state.abreast_none = at;
            }
        }
    }
    // The route out of a fork station the table's way plans, the train on
    // the station's routes (К1 within its reach past it, on the line too,
    // the next station's routes planned ahead); on another station's
    // routes, the one before and К1's choice there forgotten.
    if (state.table && !state.chain.empty() && state.along >= 0.0 && !branches_.empty() && !state.beside) {
        const auto& station = routes_[state.chain.front()].station;
        state.branch_departure = departure_in_chain(state);
        state.branch_past = state.branch_departure ? std::optional<double>(past_exit(state, *state.branch_departure)) : std::nullopt;
        if (!state.branch_station.empty() && state.branch_station != station) {
            state.branch_station.clear();
            state.branch_to.clear();
        }
    }
    out.branch = answer.branch;
    out.branch_to = answer.branch_to;
    out.branch_past = answer.branch_past;
    out.branch_reach = answer.branch_reach;
    return out;
}

std::optional<std::size_t> ElectronicMap::departure_in_chain(const EkState& state) const {
    if (state.chain.empty()) return std::nullopt;
    const auto& station = routes_[state.chain.front()].station;
    if (!branches_.contains(station)) return std::nullopt;
    for (const auto r : state.chain)
        if (routes_[r].station == station && routes_[r].to_line) return r;
    return std::nullopt;
}

double ElectronicMap::past_exit(const EkState& state, const std::size_t departure) const {
    double start = -state.along; // m from the front to each route's start
    for (std::size_t k = 0; k < state.chain.size(); ++k) {
        if (k > 0) start += join(routes_[state.chain[k - 1]], routes_[state.chain[k]]);
        if (state.chain[k] == departure) break;
    }
    return -start - exit_along(routes_[departure]);
}

double ElectronicMap::exit_along(const MapRoute& r) const {
    std::optional<double> exit;
    for (const auto& s : r.signals) {
        if (s.distance > r.length + MapRoute::end_reach) break;
        if (const auto it = signal_track_.find(s.object); it != signal_track_.end() && tracks_[it->second].station == r.station) exit = s.distance;
    }
    if (exit) return *exit;
    return r.signals.empty() ? 0.0 : r.signals.front().distance;
}

std::vector<std::size_t> ElectronicMap::toward_chosen(const std::vector<std::size_t>& from, const EkState* state) const {
    if (branches_.empty() && own_lines_.empty()) return from;
    const MapRoute* line = nullptr;
    for (const auto c : from)
        if (routes_[c].to_line) {
            line = &routes_[c];
            break;
        }
    if (!line) return from;
    const auto entry = branches_.find(line->station);
    const std::vector<std::string>* own = nullptr; // the line's neighbours, its own number entered
    if (state && state->line && *state->line < own_lines_.size() && own_lines_[*state->line].code == state->number)
        if (const auto it = own_lines_[*state->line].neighbours.find(line->station); it != own_lines_[*state->line].neighbours.end()) own = &it->second;
    if (entry == branches_.end() && !own) return from;
    // Those onto a track, and out onto a line toward one of `names`; none
    // out onto a line: none.
    const auto only = [&](const std::vector<std::string>& names) {
        std::vector<std::size_t> kept;
        bool any = false;
        for (const auto c : from) {
            const auto& r = routes_[c];
            const bool leads = r.to_line && std::any_of(names.begin(), names.end(), [&](const std::string& name) {
                                   return std::find(r.toward.begin(), r.toward.end(), name) != r.toward.end();
                               });
            if (!r.to_line || leads) kept.push_back(c);
            any = any || leads;
        }
        if (!any) kept.clear();
        return kept;
    };
    if (state && state->branch_station == line->station && !state->branch_to.empty())
        if (auto chosen = only({state->branch_to}); !chosen.empty()) return chosen;
    if (own)
        if (auto along = only(*own); !along.empty()) return along;
    if (entry == branches_.end()) return from;
    if (auto main = only(entry->second.main); !main.empty()) return main;
    return from;
}

bool ElectronicMap::branch_command(EkState& state, const TrackNetwork& network, const std::uint32_t node, const double offset,
                                   const std::uint32_t number, EkTarget& out) const {
    out.branch_to.clear();
    if (!takes(number) || !state.started || !state.matched) {
        out.branch = EkBranch::ek_off;
        return false;
    }
    // The route out of a fork station: the table's way's, the train at the
    // station (on its routes, or on a track of it short of them; the front's
    // metres along it by the chain), else, out of the station's routes onto
    // the line, the last one it planned (on from its end as the crow flies).
    std::optional<std::size_t> departure;
    std::optional<double> past;
    const auto here = track_at(node, offset);
    if (state.branch_departure && state.branch_past && *state.branch_past > 0.0) {
        departure = state.branch_departure;
        past = state.branch_past;
    } else if (state.table && !state.chain.empty() &&
               (state.along >= 0.0 || (here && tracks_[*here].station == routes_[state.chain.front()].station))) {
        if (const auto found = departure_in_chain(state)) {
            departure = found;
            past = past_exit(state, *found);
        }
    } else if (state.branch_departure) {
        const auto& r = routes_[*state.branch_departure];
        if (const auto front = network.point(node, offset)) {
            departure = state.branch_departure;
            past = r.length - exit_along(r) + std::hypot(world_x(*front) - r.end_x, world_z(*front) - r.end_z);
        }
    }
    if (!departure) {
        out.branch = EkBranch::no_fork;
        return false;
    }
    const auto& d = routes_[*departure];
    const auto& entry = branches_.at(d.station);
    if (*past > entry.reach) {
        out.branch = EkBranch::too_far;
        out.branch_past = *past;
        out.branch_reach = entry.reach;
        return false;
    }
    // The neighbours the lines out of where the planned route starts lead to
    // (the routes from its start point its way): its main ones, then the
    // others, in the file's order.
    std::set<std::string> reached;
    for (const auto r : routes_from(d.station, d.from, d.start_heading))
        if (routes_[r].to_line) reached.insert(routes_[r].toward.begin(), routes_[r].toward.end());
    std::vector<std::string> ring;
    for (const auto* names : {&entry.main, &entry.others})
        for (const auto& name : *names)
            if (reached.contains(name) && std::find(ring.begin(), ring.end(), name) == ring.end()) ring.push_back(name);
    // The one it leads to now: the chosen one, else the line its planned
    // route leads to (the main one).
    std::string now = state.branch_station == d.station ? state.branch_to : std::string();
    if (std::find(ring.begin(), ring.end(), now) == ring.end()) {
        now.clear();
        for (const auto& name : ring)
            if (now.empty() && std::find(d.toward.begin(), d.toward.end(), name) != d.toward.end()) now = name;
    }
    if (ring.size() < 2) {
        out.branch = EkBranch::one_line;
        return false;
    }
    const auto at = std::find(ring.begin(), ring.end(), now);
    const auto next = at == ring.end() || at + 1 == ring.end() ? ring.begin() : at + 1;
    state.branch_station = d.station;
    state.branch_to = *next;
    if (state.left_exit) state.left_exit->chain.clear(); // planned onto the line before
    out.branch = EkBranch::taken;
    out.branch_to = *next;
    return true;
}

EkTarget ElectronicMap::follow(EkState& state, const TrackNetwork& network, const std::uint32_t node, const double offset, const bool forward,
                               const std::uint32_t number, const std::span<const std::uint32_t> passed, const bool replan) const {
    EkTarget out;
    // The signal past the entered track's own passed: its ЭК is over.
    if (state.left_exit && std::find(passed.begin(), passed.end(), state.left_exit->object) != passed.end()) state.left_exit.reset();
    const bool fresh = !state.started || state.number != number;
    // The number of the track left entered again short of the signal past
    // its own: the ЭК up to that signal (EkState::left_exit).
    auto left = state.left_exit;
    const auto as_line = line_of(number); // a code (101) as its number (1)
    const bool main = as_line <= 2;
    bool resume = fresh && left && left->number == number;
    // On its routes still (abreast of them on another track too), or that
    // signal the next one ahead; else the train went another way, the
    // number looked for as any other.
    std::optional<double> left_along;
    if (resume) {
        left_along = along_chain(left->chain, network, node, offset, forward);
        const auto next_is_left = [&](const bool against) {
            const auto next = along_main(network, node, offset, forward, 0.0, true, false, true, against);
            return next.has_target && next.object == left->object;
        };
        if (!left_along && !next_is_left(false) && !next_is_left(true)) {
            resume = false;
            left.reset();
        }
    }
    // A number entered on the way: planned again from the start of the
    // route the train is on (the table's way), the trains' direction kept;
    // so too a К1 taken.
    std::optional<std::size_t> before = fresh && state.started && state.table && !resume ? state.route : std::nullopt;
    // On a station track the routes planned for the number before from
    // anywhere else are none of the train's: the number is looked for as the
    // first one entered there (testers 2026-12-25, Novokuznetsk's Прокопьевск:
    // on 3, 6 entered showed Ч6 abreast; then 3 and 7 gave "без ЭК", 1 and 2
    // Ч6 again, all planned from track 6).
    if (before)
        if (const auto own = track_at(node, offset); own && routes_[*before].from_track != own) before.reset();
    if (!before && !fresh && replan && state.table) before = state.route;
    if (fresh) {
        // К1's choice kept (EkState::branch_station).
        auto branch_station = std::move(state.branch_station);
        auto branch_to = std::move(state.branch_to);
        const auto branch_departure = state.branch_departure;
        const auto line = state.line;
        const auto branch_past = state.branch_past;
        const auto beside = state.beside, front = state.front;
        state = EkState{.number = number, .started = true, .parity = state.parity};
        state.branch_station = std::move(branch_station);
        state.branch_to = std::move(branch_to);
        state.branch_departure = branch_departure;
        state.branch_past = branch_past;
        state.beside = beside;
        state.front = front;
        state.line = line;
        state.left_exit = left;
        if (resume) {
            state.table = true;
            state.exit_until = left->object;
            if (left_along) {
                state.chain = left->chain;
                state.route = state.chain.front();
                state.along = *left_along;
            }
        }
    }
    // 0: the КЛУБ's own "без ЭК"; 99: the instructions' way into it.
    if (!takes(number)) {
        state.matched = false;
        return out;
    }
    // A main track's number on a stretch without that track (testers
    // 2026-12-25): entered there, "без ЭК" at once (short of the first
    // signal past its own track's: `resume`); come onto a line with the
    // track, the ЭК again.
    if (main && state.without_track && stretch_has(network, node, offset, forward, as_line)) {
        state.without_track = false;
        state.matched = true;
    } else if (main && fresh && !resume && !track_at(node, offset) && stretch_lacks(node, as_line)) {
        state.without_track = true;
    }
    // By the stations' routes where the table has them.
    const std::string table_at = state.table && state.route ? routes_[*state.route].station : std::string();
    if (auto table = table_update(state, network, node, offset, forward, number, passed, before)) return *table;
    if (state.table) {
        // Out of the table's stations: the search's way on, the main tracks
        // with the ЭК (but on a stretch without them), another one "без ЭК"
        // until a station with it.
        state.table = false;
        state.exit_until.reset();
        state.matched = main && !state.without_track;
        state.latched_off = !main;
        state.left_at = main ? std::string() : table_at;
        state.leaving.clear();
        state.leaving_own = false;
        state.done_at.clear();
        state.inside.clear();
    }
    // The signals passed (testers, 2026-11-21). A track other than the
    // main ones (1, 2: the line's track of theirs then, below) is the ЭК's
    // up to the first signal on past its own along its way: past its route
    // signal (НМ3) the exit after the crossover (Н1), past its exit (Н3)
    // the first block signal; "без ЭК" past that. The train on another
    // track: its station's signals passed on (its exits, several heads
    // too), "без ЭК" past the first block signal. The entry of a station
    // without the entered track: off its way.
    const auto leave = [&](const std::string& station) {
        state.matched = false;
        state.latched_off = true;
        state.left_at = station;
        state.leaving.clear();
        state.leaving_own = false;
        state.done_at.clear();
    };
    for (const auto object : passed) {
        if (const auto it = signal_track_.find(object); it != signal_track_.end()) {
            state.inside.clear(); // a track's signal: on its way out (or onto the entered one's)
            const auto& track = tracks_[it->second];
            if (main) continue;
            if (answers(it->second, number)) {
                // Its own (each of its heads): the next signal past it ends it.
                state.leaving = track.station;
                state.leaving_own = true;
            } else if (state.leaving_own) {
                leave(track.station);
            } else {
                state.leaving = track.station;
            }
        } else if (const auto entry = signal_entry_.find(object); entry != signal_entry_.end()) {
            state.leaving.clear();
            state.leaving_own = false;
            if (state.done_at != entry->second) state.done_at.clear();
            if (!station_has(entry->second, number)) {
                state.matched = false;
                state.latched_off = true;
                state.left_at = entry->second;
                state.inside.clear();
            } else {
                state.inside = entry->second;
            }
        } else if (!state.leaving.empty() || !state.done_at.empty()) {
            leave(state.leaving.empty() ? state.done_at : state.leaving);
        }
    }
    // In a station again: a main track's number as ever. Come onto a
    // stretch without its track by none of the table's routes (a station
    // without them, a switch on the line): the ЭК up to the next signal, as
    // past its own track's, then "без ЭК" (table_update: exit_until).
    if (main && state.without_track && (!state.inside.empty() || track_at(node, offset))) {
        state.without_track = false;
        state.matched = true;
    }
    if (main && !state.without_track && !state.latched_off && state.inside.empty() && !track_at(node, offset) && stretch_lacks(node, as_line)) {
        const auto block = along_main(network, node, offset, forward, 0.0, true, false, true);
        if (!block.has_target) {
            state.without_track = true;
            state.matched = false;
            return out;
        }
        if (!signal_track_.contains(block.object)) {
            state.table = true;
            state.route.reset();
            state.chain.clear();
            state.exit_until = block.object;
            state.left_exit = EkState::LeftExit{.object = block.object, .number = number, .chain = {}};
            state.matched = true;
            out.matched = true;
            out.has_target = true;
            out.object = block.object;
            out.distance = block.distance;
            return out;
        }
    }
    // Past another track's signal of a station with the entered track, that
    // track's signal still ahead abreast: the ЭК keeps it, by its coordinate
    // (testers 2026-11-26: Новокузнецк-Пасс., 6 entered, the train on 10:
    // past Ч10, Ч6 some 300 m on, the КЛУБ took the next signal as it lay).
    if (!main && !state.leaving.empty() && !state.leaving_own && state.inside.empty() && state.done_at != state.leaving
        && station_has(state.leaving, number)) {
        const auto beside = abreast(network, node, offset, forward, state.leaving, number);
        if (beside.has_target && !beside.passed) {
            state.inside = state.leaving;
            state.leaving.clear();
        }
    }
    // The entered track abreast behind: the first block signal along the
    // train's way.
    const auto to_first_block = [&]() {
        // Past its own signal: the next signal on, whatever it is (НМ3, then
        // the exit Н1 after the crossover); else the first block signal.
        const auto block = state.leaving_own ? along_main(network, node, offset, forward, 0.0, true, false, true)
                                             : first_block(network, node, offset, forward, state.done_at);
        out.matched = state.matched;
        out.has_target = state.matched && block.has_target;
        out.object = block.object;
        out.distance = block.distance;
        return out;
    };
    // On another track of a station with the entered one: that track's
    // signal (the real КЛУБ-У's map, by its coordinate), unless the train
    // left the entered track's way there.
    if (const auto here = track_at(node, offset)) {
        const auto& station = tracks_[*here].station;
        const auto& park = tracks_[*here].park;
        // The entered number nowhere in the train's park (the station's
        // tracks without a letter one park), or not at the station at all:
        // "без ЭК", back before a station with it (the testers, 2026-11-21:
        // to then the signal ahead, or the next park's track).
        if (!answers(*here, number) && !state.leaving_own && state.done_at != station && !in_park(station, park, number)
            && (!state.latched_off || state.left_at != station)) {
            leave(station);
            return out;
        }
        if (!answers(*here, number) && station_has(station, number)
            && (!state.latched_off || state.left_at != station)) {
            state.inside = station;
            if (state.leaving_own) return to_first_block(); // past its own: the next signal on
            if (state.done_at != station) {
                const auto beside = abreast(network, node, offset, forward, station, number, &park);
                if (beside.passed) {
                    state.done_at = station;
                } else if (beside.has_target) {
                    state.matched = true;
                    state.latched_off = false;
                    out.matched = true;
                    out.has_target = true;
                    out.object = beside.object;
                    out.distance = beside.distance;
                    return out;
                }
            }
            if (state.done_at == station) return to_first_block();
        }
    }
    // On a line's track of another number (not in a station with the
    // entered track, not left off its way): the entered one's abreast.
    if (main && !state.without_track && state.inside.empty() && !state.latched_off && !track_at(node, offset)) {
        if (const auto line = line_number(node); line != 0 && line != as_line) {
            const auto beside = line_abreast(network, node, offset, forward, as_line);
            if (beside.has_target) {
                state.matched = true;
                out.matched = true;
                out.has_target = true;
                out.object = beside.object;
                out.distance = beside.distance;
                return out;
            }
        }
    }
    const auto found = search(network, node, offset, forward, number);
    // In its throat past its entry signal: that track's signal from abreast
    // too, by its coordinate, whichever way the switches lead.
    if (!state.inside.empty() && (!state.latched_off || state.left_at != state.inside)) {
        if (state.leaving_own) return to_first_block();
        if (state.done_at != state.inside) {
            const auto beside = abreast(network, node, offset, forward, state.inside, number);
            if (beside.passed) {
                state.done_at = state.inside;
            } else if (beside.has_target) {
                state.matched = true;
                state.latched_off = false;
                out.matched = true;
                out.has_target = true;
                out.object = beside.object;
                out.distance = beside.distance;
                return out;
            }
        }
        if (state.done_at == state.inside) return to_first_block();
    }
    // Its station left behind (its signals passed) with the track abreast
    // behind: the first block signal still.
    if (!state.done_at.empty() && !state.latched_off) return to_first_block();
    if (found.found) {
        // Left off its way: back before the entry signal of another
        // station with the track (the target its entry, or no more than
        // one train signal before the track where the entries are not
        // known). Taken (not yet the ЭК's) only in front of the signal its
        // turn off MainRoute lies beyond.
        const auto& station = tracks_[found.track].station;
        const auto entry = found.has_target ? signal_entry_.find(found.object) : signal_entry_.end();
        const bool before_entry = (entry != signal_entry_.end() && entry->second == station) || found.signals_before <= 1;
        // The number entered on the line is the line's own track's: nothing to wait for, wherever that number lies at the
        // station ahead (testers 2026-12-28, Совхозная — Рзд. 17 км: 1 entered late on the single line was "без ЭК" up to
        // the last signal before the station, its 1 being a side track).
        const bool own_line = main && fresh && line_number(node) == as_line && !track_at(node, offset);
        const bool at_turn = found.signals_before_turn <= 1 || own_line;
        if (state.without_track) {
            state.matched = before_entry && at_turn;
        } else if (!state.latched_off) {
            if (at_turn) state.matched = true;
        } else if (before_entry && at_turn && station != state.left_at) {
            state.matched = true;
            state.latched_off = false;
        }
    } else if (state.without_track) {
        state.matched = false;
    } else if (fresh && !main && line_number(node) != 0 && !track_at(node, offset)) {
        // A side track's number entered on the line, no station with it near:
        // the stretch has no such track (testers 2026-12-25), "без ЭК" up to
        // the entry of one.
        state.matched = false;
        state.latched_off = true;
    } else if (fresh) {
        // Entered with no station track of it ahead (on a line): the ЭК
        // takes it while some station of the route has the number.
        state.matched = numbers_.contains(as_line);
        for (auto it = corrected_.begin(); !state.matched && it != corrected_.end(); ++it)
            state.matched = it->first.second == number && !it->second.empty();
    }
    if (!state.matched) return out;
    out.matched = true;
    // On a line track against its way: its block signals with their backs
    // to the train, then the next station's entry facing it (testers
    // 2026-12-13: an even train on the wrong track 1 out of Малохитовка
    // had ЧД of Федосово 3 km on all the way; the КЛУБ-У shows them).
    auto target = found.found ? found : along_main(network, node, offset, forward, 0.0, true);
    if (against_line(node, forward))
        if (const auto back = along_main(network, node, offset, forward, 0.0, true, false, false, true); back.has_target) target = back;
    out.has_target = target.has_target;
    out.object = target.object;
    out.distance = target.distance;
    return out;
}

// The table's way (testers 2026-12-04/05, docs/brakes-dll-replacement.md
// "openRTS's electronic map"): the ЭК takes its way by the stations' routes
// of the route database's table, park by park, whatever way the switches
// lie and the train runs.

std::vector<std::size_t> ElectronicMap::routes_from(const std::string& station, const std::string& name, const double heading) const {
    std::vector<std::size_t> out;
    const auto it = from_point_.find({station, name});
    if (it == from_point_.end()) return out;
    bool own = false; // one of them its table's way (not run from its end)
    for (const auto r : it->second) {
        if (std::cos(routes_[r].start_heading - heading) <= 0.0) continue;
        out.push_back(r);
        own = own || !routes_[r].reverse;
    }
    // A route run from its end only where none from here is the table's own
    // way (the exits' reverse from a line's end beside the entries).
    if (own) std::erase_if(out, [&](const std::size_t r) { return routes_[r].reverse; });
    return out;
}

int ElectronicMap::parity_of(const std::vector<std::size_t>& routes) const {
    int sum = 0;
    for (const auto r : routes) sum += routes_[r].parity;
    return sum > 0 ? 1 : sum < 0 ? -1 : 0;
}

std::uint32_t ElectronicMap::route_line(const MapRoute& r, const bool end) const {
    const auto at = r.leg.at(end ? r.length : 0.0);
    return at ? line_number(at->node) : 0;
}

std::optional<std::size_t> ElectronicMap::pick(const std::vector<std::size_t>& candidates, const std::uint32_t number, const int parity,
                                               const std::optional<std::size_t> track, const double heading, const EkState* state) const {
    // Onto a track of number `n`: its nearest park's (the shortest route's),
    // there one going on from its end, the shortest (Албаши's "Ч => 5 путь"
    // on to ЧМ5, not "Ч => 5 путь до М18" onto its near half).
    const auto onto = [&](const std::vector<std::size_t>& from, const std::uint32_t n) {
        std::optional<std::size_t> nearest;
        for (const auto c : from) {
            const auto& r = routes_[c];
            if (r.to_track && answers(*r.to_track, n) && (!nearest || r.length < routes_[*nearest].length)) nearest = c;
        }
        if (!nearest) return nearest;
        const auto& park = tracks_[*routes_[*nearest].to_track].park;
        std::optional<std::size_t> best;
        bool best_on = false;
        for (const auto c : from) {
            const auto& r = routes_[c];
            if (!r.to_track || !answers(*r.to_track, n) || tracks_[*r.to_track].park != park) continue;
            const bool on = !routes_from(r.station, r.to, r.end_heading).empty();
            if (!best || (on && !best_on) || (on == best_on && r.length < routes_[*best].length)) {
                best = c;
                best_on = on;
            }
        }
        return best;
    };
    // Out onto the line: at a fork of the corrections' branches only toward
    // the neighbour chosen (К1, else the main one: testers 2026-12-23, not
    // the line's number or the shortest), then with a main track's number
    // entered onto the line track of that number (testers 2026-12-08: an
    // even train with 1 entered out onto 1, not back over a crossover onto
    // 2), then the train's way's, «Главный путь», not onto a line's wrong
    // track, the shortest.
    const auto out = [&](const std::vector<std::size_t>& all) {
        std::optional<std::size_t> best;
        const auto key = [&](const MapRoute& r) {
            const int line = line_of(number) <= 2 && route_line(r, true) != line_of(number) ? 1 : 0;
            return std::tuple(line, r.parity == parity ? 0 : 1, r.main_track ? 0 : 1, r.to_wrong_way ? 1 : 0, r.length);
        };
        for (const auto c : toward_chosen(all, state))
            if (routes_[c].to_line && (!best || key(routes_[c]) < key(routes_[*best]))) best = c;
        return best;
    };
    if (const auto entered = onto(candidates, number)) return entered;
    // A block post's through routes (from the line on to the line, no
    // track at either end): those along its track of the entered number,
    // then as out onto the line (testers 2026-12-09, Novokuznetsk's б/п 343
    // км: an even train with 1 entered was led from ЧД along 2, the route
    // along 1 ending at a wrong track's signal).
    {
        const auto along = [&](const MapRoute& r) {
            for (std::size_t k = 0; k < tracks_.size(); ++k) {
                const auto& track = tracks_[k];
                if (track.station != r.station || !answers(k, number)) continue;
                for (const auto& span : r.leg.spans)
                    for (const auto& t : track.spans) {
                        if (span.node != t.node) continue;
                        const double low = (std::max)((std::min)(span.from, span.to), t.from);
                        const double high = (std::min)((std::max)(span.from, span.to), t.to);
                        if (high - low > 10.0) return true;
                    }
            }
            return false;
        };
        std::vector<std::size_t> through;
        for (const auto c : candidates) {
            const auto& r = routes_[c];
            if (r.from_line && r.to_line && !r.from_track && !r.to_track && along(r)) through.push_back(c);
        }
        if (const auto chosen = out(through)) return chosen;
    }
    // By default even trains onto 2, odd ones onto 1 (the ЭК "thinks the
    // train goes on without turning off"); none from this track: those from
    // its park's track of that number.
    const std::uint32_t usual = parity > 0 ? 2 : parity < 0 ? 1 : 0;
    std::vector<std::size_t> beside;
    if (usual != 0) {
        if (const auto own = onto(candidates, usual)) return own;
        // Out of the entered track its own «Главный путь» onto another one,
        // not the way of the track beside it (testers 2026-12-25,
        // Новокузнецк-Пассажирский: out of 5 only onto 3м, the signals of 2
        // beside taken for its own, "без ЭК" right past Ч5).
        std::optional<std::size_t> main_on;
        if (line_of(number) > 2 && track && answers(*track, number))
            for (const auto c : candidates) {
                const auto& r = routes_[c];
                if (r.main_track && r.to_track && r.parity == parity && (!main_on || r.length < routes_[*main_on].length)) main_on = c;
            }
        if (track && !answers(*track, usual)) {
            const auto& own = tracks_[*track];
            for (std::size_t t = 0; t < tracks_.size(); ++t) {
                const auto& other = tracks_[t];
                if (other.station != own.station || other.park != own.park || !answers(t, usual)) continue;
                const auto from = routes_from(other.station, other.name, heading);
                if (const auto entered = onto(from, number)) return entered;
                if (const auto by_default = onto(from, usual)) return main_on ? main_on : by_default;
                beside.insert(beside.end(), from.begin(), from.end());
            }
        }
    }
    if (const auto leaving = out(candidates)) return leaving;
    return out(beside);
}

std::vector<std::size_t> ElectronicMap::plan(const std::string& station, const std::string& name, double heading, const std::uint32_t number,
                                             int parity, const EkState* state) const {
    std::vector<std::size_t> chain;
    std::set<std::pair<std::string, std::string>> seen;
    std::string at = name;
    std::optional<std::size_t> track;
    bool first = true;
    for (int guard = 0; guard < 16 && seen.insert({station, at}).second; ++guard) {
        const auto candidates = routes_from(station, at, heading);
        if (candidates.empty()) break;
        if (parity == 0) parity = parity_of(candidates);
        if (first) track = routes_[candidates.front()].from_track;
        first = false;
        const auto chosen = pick(candidates, number, parity, track, heading, state);
        if (!chosen) break;
        chain.push_back(*chosen);
        const auto& r = routes_[*chosen];
        if (r.to_line) break;
        const bool onto = r.to_track && answers(*r.to_track, number);
        // Out of the entered track's last park: that route the last.
        if (line_of(number) > 2 && track && answers(*track, number) && !onto) break;
        at = r.to;
        heading = r.end_heading;
        track = r.to_track;
    }
    return chain;
}

double ElectronicMap::join(const MapRoute& a, const MapRoute& b) const {
    std::size_t span = 0;
    if (const auto start = b.leg.at(0.0)) {
        if (const auto d = a.leg.locate(start->node, start->offset, 0, &span); d && a.leg.spans[span].forward == start->forward) return *d;
    }
    if (const auto end = a.leg.at(a.length)) {
        if (const auto d = b.leg.locate(end->node, end->offset, 0, &span); d && b.leg.spans[span].forward == end->forward) return a.length - *d;
    }
    return a.length;
}

std::optional<ElectronicMap::OnRoute> ElectronicMap::on_routes(const std::uint32_t node, const double offset, const bool forward) const {
    const auto it = route_nodes_.find(node);
    if (it == route_nodes_.end()) return std::nullopt;
    std::optional<OnRoute> entered, came;
    for (const auto r : it->second) {
        const auto& route = routes_[r];
        std::size_t span = 0;
        const auto d = route.leg.locate(node, offset, 0, &span);
        if (!d || route.leg.spans[span].forward != forward || *d >= route.length - 0.5) continue;
        const double first = route.signals.empty() ? 0.0 : route.signals.front().distance;
        auto& slot = *d > first ? entered : came;
        if (!slot || *d < slot->along) slot = OnRoute{r, *d};
    }
    return entered ? entered : came;
}

std::optional<double> ElectronicMap::along_route(const MapRoute& route, const TrackNetwork& network, const std::uint32_t node, const double offset,
                                                 const bool forward, const std::optional<double> hint, const double behind) const {
    std::size_t span = 0;
    if (const auto d = route.leg.locate(node, offset, 0, &span); d && route.leg.spans[span].forward == forward) return d;
    // Abreast of it (another track beside, the switches set another way):
    // its point nearest the front running its way, within 150 m.
    const auto front = network.point(node, offset);
    if (!front || route.leg.spans.empty()) return std::nullopt;
    const double fx = world_x(*front), fz = world_z(*front);
    const double heading = front->heading + (forward ? 0.0 : std::numbers::pi);
    constexpr double reach = 150.0, step = 5.0;
    const auto scan = [&](double from, double to) -> std::optional<double> {
        from = (std::max)(0.0, from);
        to = (std::min)(route.length, to);
        std::optional<double> best;
        double best_gap = reach * reach;
        for (double d = from; d <= to + 1e-6; d += step) {
            const auto at = route.leg.at(d);
            const auto p = at ? network.point(at->node, at->offset) : std::nullopt;
            if (!p) continue;
            const double h = p->heading + (at->forward ? 0.0 : std::numbers::pi);
            if (std::cos(h - heading) < 0.5) continue;
            const double dx = fx - world_x(*p), dz = fz - world_z(*p);
            const double gap = dx * dx + dz * dz;
            if (gap >= best_gap) continue;
            best_gap = gap;
            best = d + dx * std::sin(h) + dz * std::cos(h); // on along its way to abreast
        }
        // Not before its start (`behind`), a little past its end (the next route's).
        if (best && (*best < -behind || *best > route.length + MapRoute::end_reach)) return std::nullopt;
        return best;
    };
    if (hint) {
        if (const auto near = scan(*hint - 60.0, *hint + 300.0)) return near;
    }
    return scan(0.0, route.length);
}

std::optional<double> ElectronicMap::along_chain(const std::vector<std::size_t>& chain, const TrackNetwork& network, const std::uint32_t node,
                                                 const double offset, const bool forward) const {
    std::optional<double> found;
    double start = 0.0;
    for (std::size_t k = 0; k < chain.size(); ++k) {
        const auto& route = routes_[chain[k]];
        if (k > 0) start += join(routes_[chain[k - 1]], route);
        const auto a = along_route(route, network, node, offset, forward);
        if (!a) continue;
        if (found && *a < 0.0) break; // short of the next one's start
        found = (std::max)(start + *a, 0.0);
        if (*a < route.length - 0.5) break;
    }
    return found;
}

ElectronicMap::Walk ElectronicMap::walk(const TrackNetwork& network, std::uint32_t node, double offset, bool forward, const double already,
                                        const double limit, const TrackLocation* stop, const bool as_set) const {
    Walk out;
    std::set<std::pair<std::uint32_t, bool>> seen;
    std::vector<Arrival> next;
    double distance = already;
    bool first = true;
    while (distance <= limit && seen.insert({node, forward}).second) {
        const double length = node_length(network, node);
        double exit = forward ? length : 0.0;
        bool stopping = false;
        if (stop && stop->node == node && stop->forward == forward
            && (forward ? stop->offset >= offset - (first ? 0.5 : 0.0) : stop->offset <= offset + (first ? 0.5 : 0.0))) {
            exit = forward ? (std::max)(stop->offset, offset) : (std::min)(stop->offset, offset);
            stopping = true;
        }
        out.parts.push_back({.node = node, .forward = forward, .entry = offset, .exit = exit, .distance = distance});
        if (const auto list = signals_.find(node); list != signals_.end()) {
            for (const auto& s : list->second) {
                if (s.forward != forward) continue;
                const bool within = forward ? (first ? s.offset > offset : s.offset >= offset) && s.offset <= exit
                                            : (first ? s.offset < offset : s.offset <= offset) && s.offset >= exit;
                if (within) out.signals.emplace_back(s.object, distance + std::abs(s.offset - offset));
            }
        }
        const double leave = distance + std::abs(exit - offset);
        if (stopping) {
            out.stopped = leave;
            break;
        }
        arrivals(network, node, forward, true, next, as_set);
        if (next.empty()) break;
        const float speed = junctions_speed(network, node, forward, next.front().node);
        if (speed > 0.0f) out.turns.push_back({.distance = leave, .speed = speed});
        node = next.front().node;
        forward = next.front().forward;
        offset = forward ? 0.0 : node_length(network, node);
        distance = leave;
        first = false;
    }
    std::sort(out.signals.begin(), out.signals.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    return out;
}

ElectronicMap::Starts ElectronicMap::starts_ahead(const TrackNetwork& network, std::uint32_t node, double offset, bool forward) const {
    Starts out;
    std::set<std::pair<std::uint32_t, bool>> seen;
    std::vector<Arrival> next;
    double distance = 0.0;
    bool first = true;
    while (distance <= horizon && seen.insert({node, forward}).second) {
        const double tolerance = first ? 0.5 : 0.0;
        std::optional<std::size_t> best;
        double best_at = 0.0;
        if (const auto it = start_nodes_.find(node); it != start_nodes_.end()) {
            for (const auto r : it->second) {
                const auto& s = routes_[r].leg.spans.front();
                if (s.forward != forward || (forward ? s.from < offset - tolerance : s.from > offset + tolerance)) continue;
                const double at = std::abs(s.from - offset);
                if (!best || at < best_at) {
                    best = r;
                    best_at = at;
                }
            }
        }
        // A track of a station without the table met first (or the front on
        // one): not by the table.
        std::optional<double> other_at;
        if (const auto it = spans_.find(node); it != spans_.end()) {
            for (const auto& span : it->second) {
                if (table_stations_.contains(tracks_[span.track].station)) continue;
                if (forward ? span.to < offset : span.from > offset) continue;
                const double onto = forward ? (std::max)(span.from, offset) : (std::min)(span.to, offset);
                const double at = std::abs(onto - offset);
                if (!other_at || at < *other_at) other_at = at;
            }
        }
        if (best && (!other_at || best_at <= *other_at)) {
            const auto& route = routes_[*best];
            out.routes = routes_from(route.station, route.from, route.start_heading);
            out.distance = distance + best_at;
            return out;
        }
        if (other_at) {
            out.other = true;
            out.distance = distance + *other_at;
            return out;
        }
        distance += forward ? node_length(network, node) - offset : offset;
        arrivals(network, node, forward, true, next, true);
        if (next.empty()) break;
        node = next.front().node;
        forward = next.front().forward;
        offset = forward ? 0.0 : node_length(network, node);
        first = false;
    }
    return out;
}

bool ElectronicMap::abreast_of_number(EkState& state, const TrackNetwork& network, const std::uint32_t node, const double offset, const bool forward,
                                      const std::uint32_t number) const {
    // Looked for anew every few metres only.
    if (state.abreast_none && state.abreast_none->node == node && state.abreast_none->forward == forward && std::abs(state.abreast_none->offset - offset) < 20.0) return false;
    state.abreast_none = TrackLocation{node, offset, forward};
    std::string station;
    if (const auto own = track_at(node, offset)) station = tracks_[*own].station;
    else if (const auto on = on_routes(node, offset, forward)) station = routes_[on->route].station;
    const auto front = network.point(node, offset);
    if (!front || station.empty() || !station_has(station, number)) return false;
    struct Beside {
        std::size_t route{};
        double along{}, gap{}, left{};
    };
    std::optional<Beside> best;
    std::set<std::string> parks;
    for (std::size_t k = 0; k < routes_.size(); ++k) {
        const auto& r = routes_[k];
        if (r.station != station || r.shunting || r.reverse || r.alternative != 0) continue;
        const bool onto = r.to_track && answers(*r.to_track, number);
        const bool out_of = r.from_track && answers(*r.from_track, number);
        if (!onto && !out_of) continue;
        const auto a = along_route(r, network, node, offset, forward);
        if (!a || *a < 0.0 || *a >= r.length) continue;
        // Out of the track: its own signal still ahead.
        if (!onto && std::none_of(r.signals.begin(), r.signals.end(), [&](const MapRoute::Signal& s) {
                const auto it = signal_track_.find(s.object);
                return it != signal_track_.end() && it->second == *r.from_track && s.distance > *a;
            }))
            continue;
        const auto at = r.leg.at(*a);
        const auto p = at ? network.point(at->node, at->offset) : std::nullopt;
        if (!p) continue;
        parks.insert(tracks_[onto ? *r.to_track : *r.from_track].park);
        const Beside one{.route = k, .along = *a, .gap = std::round(std::hypot(world_x(*front) - world_x(*p), world_z(*front) - world_z(*p))), .left = r.length - *a};
        if (!best || std::tie(one.gap, one.left) < std::tie(best->gap, best->left)) best = one;
    }
    if (!best || parks.size() != 1) return false;
    const auto& r = routes_[best->route];
    EkState led{.number = number, .started = true, .table = true, .route = best->route, .chain = {best->route}, .along = best->along, .parity = state.parity};
    if (!r.to_line)
        for (const auto next : plan(r.station, r.to, r.end_heading, number, led.parity != 0 ? led.parity : r.parity, &led))
            if (std::find(led.chain.begin(), led.chain.end(), next) == led.chain.end()) led.chain.push_back(next);
    state.abreast.assign(1, std::move(led));
    state.abreast_none.reset();
    return true;
}

std::optional<EkTarget> ElectronicMap::table_update(EkState& state, const TrackNetwork& network, const std::uint32_t node, const double offset,
                                                    const bool forward, const std::uint32_t number,
                                                    const std::span<const std::uint32_t> passed,
                                                    const std::optional<std::size_t> before) const {
    if (table_stations_.empty() && !state.exit_until) return std::nullopt;
    const auto as_line = line_of(number); // a code (101) as its number (1)
    const bool main = as_line <= 2;
    std::vector<std::size_t> chain;
    std::optional<double> along;
    Walk prefix; // the front before the first route: the way up to it
    const auto start_of = [&](const std::size_t r) { return routes_[r].leg.at(0.0); };
    // The front before the chain's first route: the way to its start.
    const auto up_to_first = [&]() {
        const auto start = start_of(chain.front());
        if (!start) return false;
        prefix = walk(network, node, offset, forward, 0.0, horizon, &*start, true);
        if (!prefix.stopped) return false;
        along = -*prefix.stopped;
        return true;
    };
    // The front on a station track of another number than the entered one,
    // the routes to be planned from that track (route `r` starts on it), its
    // park having a track of the number: planned from that track instead,
    // the train taken to stand on it abreast of itself. The КЛУБ-У knows
    // the entered track, not the one the train is on (testers 2026-12-05,
    // Немцово: the train on 2 at ЧМ2, 4 entered "без ЭК", 1 entered ЧМ2;
    // the ЭК to ЧМ4 and ЧМ1 abreast). In the throat past the track's signal
    // throat_instead below, then the routes from the train's track (rule 14).
    const auto own_track = track_at(node, offset);
    const auto entered_instead = [&](const std::size_t r, const int parity) {
        const auto& from = routes_[r];
        if (!own_track || from.from_track != own_track) return false;
        const auto& own = tracks_[*own_track];
        if (answers(*own_track, number)) return false;
        for (std::size_t t = 0; t < tracks_.size(); ++t) {
            const auto& track = tracks_[t];
            if (track.station != own.station || track.park != own.park || !answers(t, number)) continue;
            auto planned = plan(track.station, track.name, from.start_heading, number, parity, &state);
            if (planned.empty()) continue;
            // Abreast of its route (a little before its start too: the
            // track's point not at its end).
            const auto a = along_route(routes_[planned.front()], network, node, offset, forward, std::nullopt, 150.0);
            if (!a) continue;
            chain = std::move(planned);
            along = a;
            return true;
        }
        return false;
    };
    // The front in the throat on route `r` out of a station track of
    // another number, past that track, its park having a track of the
    // entered number whose own signal that way is still ahead abreast:
    // planned from the entered track too, the train taken to run on it
    // abreast of itself, till that signal is behind (testers 2026-12-13,
    // Uspensk's Малохитовка: out of 4, 2 entered past Ч4, ЧII standing
    // beside some 75 m on; line 2's block signal was shown at once). That
    // signal behind, or the route leading onto a track of the number: the
    // routes from the train's own track (rule 14).
    bool in_throat = false;
    const auto throat_instead = [&](const std::size_t r, const int parity) {
        const auto& from = routes_[r];
        if (own_track || !from.from_track || answers(*from.from_track, number)) return false;
        if (from.to_track && answers(*from.to_track, number)) return false;
        std::size_t span = 0;
        if (const auto on = from.leg.locate(node, offset, 0, &span); !on || from.leg.spans[span].forward != forward) return false;
        const auto& own = tracks_[*from.from_track];
        for (std::size_t t = 0; t < tracks_.size(); ++t) {
            const auto& track = tracks_[t];
            if (track.station != own.station || track.park != own.park || !answers(t, number)) continue;
            auto planned = plan(track.station, track.name, from.start_heading, number, parity, &state);
            if (planned.empty()) continue;
            const auto& beside = routes_[planned.front()];
            const auto a = along_route(beside, network, node, offset, forward, std::nullopt, 150.0);
            if (!a) continue;
            const bool ahead = std::any_of(beside.signals.begin(), beside.signals.end(), [&](const MapRoute::Signal& s) {
                const auto it = signal_track_.find(s.object);
                return it != signal_track_.end() && it->second == t && s.distance > *a;
            });
            if (!ahead) continue;
            chain = std::move(planned);
            along = a;
            in_throat = true;
            return true;
        }
        return false;
    };
    // The front before route `r` starting on a station track of another
    // number, its park having a track of the number (the train on that
    // track short of the route's start, Chernyshevsk's Дачная: on 5 far from
    // Ч5, its route out from 5 m before it, 6 entered; or running onto the
    // track through a throat the table has no routes of): planned from the
    // entered track, the train taken to run on it abreast of the one it is
    // on; the signals up to there by the way it runs.
    const auto arrive_instead = [&](const std::size_t r, const int parity) {
        const auto& onto = routes_[r];
        if (!onto.from_track || answers(*onto.from_track, number)) return false;
        const auto& track = tracks_[*onto.from_track];
        const auto start = onto.leg.at(0.0);
        if (!start) return false;
        for (std::size_t t = 0; t < tracks_.size(); ++t) {
            const auto& other = tracks_[t];
            if (other.station != track.station || other.park != track.park || !answers(t, number)) continue;
            auto planned = plan(other.station, other.name, onto.start_heading, number, parity, &state);
            if (planned.empty()) continue;
            auto way = walk(network, node, offset, forward, 0.0, horizon, &*start, true);
            if (!way.stopped) return false;
            // Where the start of the track it runs onto lies along the entered one's route.
            const auto& entered = routes_[planned.front()];
            const auto beside = along_route(entered, network, start->node, start->offset, start->forward, std::nullopt, 150.0);
            // That route all behind, by the way here and by the way at its
            // end: the entered track is left already (Новокузнецк-
            // Пассажирский: out of 5 over 3м, 3ч ahead).
            const double dx = onto.start_x - entered.end_x, dz = onto.start_z - entered.end_z;
            if (!beside && dx * std::sin(onto.start_heading) + dz * std::cos(onto.start_heading) > 0.0 &&
                dx * std::sin(entered.end_heading) + dz * std::cos(entered.end_heading) > 0.0)
                continue;
            chain = std::move(planned);
            prefix = std::move(way);
            along = beside.value_or(0.0) - *prefix.stopped;
            return true;
        }
        return false;
    };
    // A main track's number entered, the train come in from the line on the
    // other line track (route `r` an entry from it): planned from the entry
    // of the line track of that number beside it, the train taken to run on
    // that one abreast of itself. The ЭК knows the entered track, not where
    // the train runs (testers 2026-12-08, Игнатово: an even train on 2
    // with 1 entered as on the wrong track 1, from ЧД along 1 straight on
    // and out onto 1; it took the real Ч over the crossover onto 1, then
    // out back onto 2).
    const auto line_instead = [&](const std::size_t r, const int parity) {
        const auto& entry = routes_[r];
        if (!main || !entry.from_line) return false;
        const auto line = route_line(entry, false);
        if (line == 0 || line == as_line) return false;
        std::optional<std::size_t> beside;
        double nearest = line_entry_reach * line_entry_reach;
        for (std::size_t k = 0; k < routes_.size(); ++k) {
            const auto& other = routes_[k];
            if (!other.from_line || other.shunting || other.station != entry.station) continue;
            if (std::cos(other.start_heading - entry.start_heading) < 0.7 || route_line(other, false) != as_line) continue;
            const double dx = other.start_x - entry.start_x, dz = other.start_z - entry.start_z;
            if (const double d2 = dx * dx + dz * dz; d2 < nearest) {
                nearest = d2;
                beside = k;
            }
        }
        if (!beside) return false;
        const auto& from = routes_[*beside];
        auto planned = plan(from.station, from.from, from.start_heading, number, parity, &state);
        if (planned.empty()) return false;
        const auto a = along_route(routes_[planned.front()], network, node, offset, forward, std::nullopt, 150.0);
        if (!a) return false;
        chain = std::move(planned);
        along = a;
        return true;
    };
    // A number entered afresh: planned again from the start of the route the
    // train is on (testers' rule 14: past ЧМ4Б 12 entered, from 4Б). The
    // chain was planned from another track of the station beside the train's
    // way (entered_instead, throat_instead) and the front is in the throat
    // on the route out of its own track: that route is the one it is on.
    auto on_route = before;
    if (on_route && !own_track && routes_[*on_route].from_track) {
        const auto& planned_from = routes_[*on_route];
        std::size_t span = 0;
        if (const auto d = planned_from.leg.locate(node, offset, 0, &span); !d || planned_from.leg.spans[span].forward != forward) {
            if (const auto on = on_routes(node, offset, forward)) {
                const auto& real = routes_[on->route];
                if (real.from_track && real.from_track != planned_from.from_track && real.station == planned_from.station) on_route = on->route;
            }
        }
    }
    if (on_route && !line_instead(*on_route, state.parity) && !entered_instead(*on_route, state.parity) &&
        !throat_instead(*on_route, state.parity) && !arrive_instead(*on_route, state.parity)) {
        const auto& from = routes_[*on_route];
        chain = plan(from.station, from.from, from.start_heading, number, state.parity, &state);
        if (!chain.empty()) {
            along = along_route(routes_[chain.front()], network, node, offset, forward);
            if (!along) along = along_route(from, network, node, offset, forward);
            if (!along && !up_to_first()) chain.clear();
        }
    }
    // On along the routes planned: the last one the front is on (the next
    // one's start may lie back on the one before), abreast of it too.
    if (chain.empty() && !state.chain.empty() && state.along >= 0.0) {
        std::vector<double> starts(state.chain.size(), 0.0);
        for (std::size_t k = 1; k < state.chain.size(); ++k) starts[k] = starts[k - 1] + join(routes_[state.chain[k - 1]], routes_[state.chain[k]]);
        std::optional<std::pair<std::size_t, double>> found;
        for (std::size_t k = 0; k < state.chain.size(); ++k) {
            const auto& route = routes_[state.chain[k]];
            const double expected = state.along - starts[k];
            if (expected < -300.0 || expected > route.length + 300.0) continue;
            const auto a = along_route(route, network, node, offset, forward, expected);
            if (!a || std::abs(*a - expected) > 300.0) continue;
            // Short of the next one's start (it begins a little on, the
            // front abreast of it on another track), the one before kept:
            // taken from before its start, the chain was lost the next
            // step and "без ЭК" came at the entered track's exit (testers
            // 2026-12-09, Chernyshevsk's Казарка: on 2 with 3 entered, at
            // Ч3 abreast; the game's steps of a few cm, not the tests' 5 m).
            if (found && *a < 0.0) break;
            found = {k, *a};
            if (*a < route.length - 0.5) break;
        }
        // Up to end_reach past the last one's end (its track's exit signal
        // there, Краснодар-1's ЧМ12 7 m on), along_route's reach.
        if (found) {
            chain.assign(state.chain.begin() + static_cast<std::ptrdiff_t>(found->first), state.chain.end());
            along = found->second;
        }
    }
    // Out of the routes onto the line past the entered track's own signal:
    // the ЭК up to the next signal (testers' rule 6: Н3 then 15; a main
    // track's number only out onto a stretch without its track).
    if (chain.empty() && state.exit_until) {
        // Ended by a train signal of the map's passed (a shunting one the
        // game passes too is none of its).
        const bool past = std::any_of(passed.begin(), passed.end(), [&](const std::uint32_t object) { return signal_place_.contains(object); });
        if (past) {
            state.exit_until.reset();
            if (main) {
                state.without_track = !stretch_has(network, node, offset, forward, as_line);
                state.left_exit.reset(); // (another line's signal, the train off the ЭК's way)
            }
        } else {
            const auto next = along_main(network, node, offset, forward, 0.0, true, false, true);
            state.route.reset();
            state.chain.clear();
            state.table = true;
            state.matched = true;
            EkTarget out;
            out.matched = true;
            out.has_target = next.has_target;
            out.object = next.object;
            out.distance = next.distance;
            return out;
        }
    }
    // Else from the route whose first signal the front passed last.
    if (chain.empty()) {
        if (const auto on = on_routes(node, offset, forward);
            on && !line_instead(on->route, state.parity != 0 ? state.parity : routes_[on->route].parity) &&
            !entered_instead(on->route, state.parity != 0 ? state.parity : routes_[on->route].parity) &&
            !throat_instead(on->route, state.parity != 0 ? state.parity : routes_[on->route].parity)) {
            const auto& from = routes_[on->route];
            chain = plan(from.station, from.from, from.start_heading, number, state.parity != 0 ? state.parity : from.parity, &state);
            if (!chain.empty()) {
                along = along_route(routes_[chain.front()], network, node, offset, forward);
                const auto& head = routes_[chain.front()];
                const double dx = head.start_x - from.start_x, dz = head.start_z - from.start_z;
                if (!along && dx * dx + dz * dz < 20.0 * 20.0) along = on->along; // the same start: its metres
                if (!along && !up_to_first()) chain.clear();
            }
        }
    }
    // Else the first route start ahead (the line before a station, a track
    // before its exit).
    if (chain.empty()) {
        const auto ahead = starts_ahead(network, node, offset, forward);
        if (!ahead.other && !ahead.routes.empty() && !entered_instead(ahead.routes.front(), state.parity)
            && !arrive_instead(ahead.routes.front(), state.parity)) {
            const auto& first = routes_[ahead.routes.front()];
            chain = plan(first.station, first.from, first.start_heading, number, state.parity, &state);
            if (!chain.empty() && !up_to_first()) along = -ahead.distance;
        }
    }
    // The main tracks' numbers on the line before a station: the line's way
    // (the other line track's signals too), below; on a stretch without the
    // track the signal before the station looked for here, as a side track's.
    if (chain.empty() || !along || (main && !state.without_track && *along < 0.0 && !in_throat && !track_at(node, offset))) {
        state.route.reset();
        state.chain.clear();
        return std::nullopt;
    }
    state.table = true;
    state.chain = chain;
    state.route = chain.front();
    state.along = *along;
    if (const int p = routes_[chain.front()].parity; p != 0) state.parity = p;
    else if (state.parity == 0) state.parity = parity_of(chain);

    // The train signals along the way planned: before its first route, its
    // routes' (one each, the first met), past its last route's end along
    // MainRoute (an exit's first block signal); metres from the front, < 0 passed.
    struct WaySignal {
        std::uint32_t object{};
        double distance{};
        int part{}; // the route in the chain, -1 before it, -2 past it
    };
    std::vector<WaySignal> list;
    std::set<std::uint32_t> listed;
    for (const auto& [object, d] : prefix.signals)
        if (listed.insert(object).second) list.push_back({object, d, -1});
    std::vector<double> starts(chain.size(), -*along);
    for (std::size_t k = 1; k < chain.size(); ++k) starts[k] = starts[k - 1] + join(routes_[chain[k - 1]], routes_[chain[k]]);
    for (std::size_t k = 0; k < chain.size(); ++k)
        for (const auto& s : routes_[chain[k]].signals)
            if (listed.insert(s.object).second) list.push_back({s.object, starts[k] + s.distance, static_cast<int>(k)});
    std::stable_sort(list.begin(), list.end(), [](const WaySignal& a, const WaySignal& b) { return a.distance < b.distance; });
    {
        const auto& last = routes_[chain.back()];
        if (const auto end = last.leg.at(last.length)) {
            std::uint32_t n = end->node;
            double o = end->offset;
            bool f = end->forward;
            double already = starts.back() + last.length;
            int added = 0; // two: the exit of a track the routes end on, and the next
            // On a line track against its way (a departure onto the wrong
            // track, or a number entered on the way out planned so), its
            // block signals with their backs to the train, then the next
            // station's entry facing it, as on the line (testers 2026-12-13,
            // Uspensk: out of Малохитовка's 4, 1 entered; ЧД 3 km on was shown
            // up to the route's end, «1» with its back 1.5 km on only then).
            for (int guard = 0; guard < 6 && added < 2; ++guard) {
                const auto beyond = along_main(network, n, o, f, already, true, false, false, true);
                if (!beyond.has_target) break;
                if (listed.insert(beyond.object).second) {
                    list.push_back({beyond.object, beyond.distance, -2});
                    ++added;
                }
                n = beyond.at_node;
                o = beyond.at_offset;
                f = beyond.at_forward;
                already = beyond.distance;
            }
        }
    }
    // One signal a place: the heads of one (a test's TDB heads) by the first.
    std::unordered_map<std::uint32_t, std::size_t> index;
    {
        std::vector<WaySignal> one;
        for (const auto& w : list) {
            if (!one.empty() && w.distance - one.back().distance < 1.0) {
                index[w.object] = one.size() - 1;
                continue;
            }
            index[w.object] = one.size();
            one.push_back(w);
        }
        list = std::move(one);
    }
    const auto index_of = [&](const std::uint32_t object) -> std::optional<std::size_t> {
        const auto it = index.find(object);
        return it == index.end() ? std::nullopt : std::optional<std::size_t>(it->second);
    };
    std::size_t next = list.size();
    for (std::size_t i = 0; i < list.size(); ++i)
        if (list[i].distance > 0.0) {
            next = i;
            break;
        }

    // The entered track: the ЭК from the signal before S (the one its route
    // leads onto the track from: an entry, or a route signal before the
    // track) up to the first signal past E (the track's own: the first of
    // the route out of it, its last park's); "без ЭК" else (rules 6, 12, 13).
    // The main tracks 1 and 2: the ЭК all the way (rule 7), but on a
    // stretch without the track (testers 2026-12-25).
    const auto onto_number = [&](const std::size_t k) {
        const auto& r = routes_[chain[k]];
        return r.to_track && answers(*r.to_track, number);
    };
    const auto& head = routes_[chain.front()];
    const bool on_number = head.from_track && answers(*head.from_track, number);
    std::optional<std::size_t> first_onto;
    for (std::size_t k = 0; k < chain.size() && !first_onto; ++k)
        if (onto_number(k)) first_onto = k;
    state.exit_until.reset();
    // E, on a way with the entered track.
    const auto own_exit = [&]() {
        std::ptrdiff_t last_onto = on_number ? -1 : static_cast<std::ptrdiff_t>(*first_onto);
        while (last_onto + 1 < static_cast<std::ptrdiff_t>(chain.size()) && onto_number(static_cast<std::size_t>(last_onto + 1))) ++last_onto;
        std::optional<std::size_t> e_at;
        const auto out_of = static_cast<std::size_t>(last_onto + 1);
        double end = last_onto >= 0 ? starts[static_cast<std::size_t>(last_onto)] + routes_[chain[static_cast<std::size_t>(last_onto)]].length
                                    : starts.front();
        // On the track already: its end along the route out of it (one laid
        // from the track's other end runs along all of it).
        if (last_onto < 0 && head.from_track) {
            double far = 0.0;
            for (const auto& span : tracks_[*head.from_track].spans)
                for (const double o : {span.from, span.to})
                    if (const auto at = head.leg.locate(span.node, o)) far = (std::max)(far, *at);
            end = starts.front() + far;
        }
        // The route out's first signal at the track's end or past it: one
        // laid from the track's other end has the track's route signal
        // first (testers 2026-12-23, Chernyshevsk's Рзд. Карабулак: «Н3 =>
        // Н Анисовая» from the start of 3, НМ3 in its middle taken as its
        // exit, "без ЭК" right past Н3, not past the block signal 5).
        if (out_of < chain.size())
            for (const auto& s : routes_[chain[out_of]].signals)
                if (const auto i = index_of(s.object); i && list[*i].distance >= end - MapRoute::end_reach) {
                    e_at = i;
                    break;
                }
        if (!e_at)
            for (std::size_t i = 0; i < list.size() && !e_at; ++i)
                if (list[i].distance >= end - MapRoute::end_reach) e_at = i;
        return e_at;
    };
    if (main) {
        state.matched = true;
        const auto& last = routes_[chain.back()];
        const bool lacking = out_onto_lacking(network, last, as_line);
        if (state.without_track) {
            // Before the next station: on once its entry is the next signal:
            // on the way up to its routes (the table has none from the line
            // there, Дачная's even ones), the first of its route from the
            // line, else the last before its track. Not at a block post
            // between two such stretches.
            std::optional<std::uint32_t> s;
            for (const auto& [object, distance] : prefix.signals)
                if (const auto entry = signal_entry_.find(object); !s && entry != signal_entry_.end() && entry->second == head.station) s = object;
            if (!s && head.from_line && !head.signals.empty()) s = head.signals.front().object;
            if (!s && !prefix.signals.empty()) s = prefix.signals.back().first;
            const auto s_at = s ? index_of(*s) : std::nullopt;
            const auto numbered = station_numbers_.lower_bound({head.station, 0u});
            const bool station = numbered != station_numbers_.end() && numbered->first == head.station;
            state.matched = (station || !lacking) && (!s_at || next >= *s_at);
            if (state.matched && *along >= 0.0) state.without_track = false;
        }
        if (state.matched && lacking) {
            // Out onto a stretch without the track: up to the first signal
            // past its own (E), in the station still all the way (its last
            // track's signal). With no track of the number there past the
            // station's last signal, at a post past its first.
            std::optional<std::size_t> station_last, post;
            for (std::size_t i = 0; i < list.size(); ++i) {
                if (list[i].part < 0) continue;
                if (signal_track_.contains(list[i].object)) station_last = i;
                if (!post) post = i;
            }
            const auto e_at = on_number || first_onto ? own_exit() : station_last ? station_last : post;
            std::optional<std::size_t> x_at;
            if (e_at) x_at = (std::max)(*e_at + 1, station_last.value_or(0));
            if (x_at && *x_at < list.size()) {
                const auto& x = list[*x_at];
                if (x.distance <= 0.0) {
                    state.matched = false;
                    state.without_track = true;
                } else if (next > *e_at) {
                    if (x.part == -2 && *along >= 0.0) state.exit_until = x.object;
                    state.left_exit = EkState::LeftExit{.object = x.object, .number = number, .chain = chain};
                }
            }
        }
    } else if (!on_number && !first_onto) {
        state.matched = false;
    } else {
        std::optional<std::size_t> s_at;
        if (!on_number) {
            const auto& into = routes_[chain[*first_onto]];
            double track_length = 0.0;
            for (const auto& span : tracks_[*into.to_track].spans) track_length += span.to - span.from;
            std::optional<std::uint32_t> s;
            for (const auto& signal : into.signals)
                if (signal.distance < into.length - track_length + 1.0) s = signal.object;
            if (!s && !into.signals.empty()) s = into.signals.front().object;
            if (s) s_at = index_of(*s);
        } else if (*along < 0.0 && !prefix.signals.empty()) {
            // Before the track, its routes the first: S the last signal on
            // the way up to it (the entry it runs onto the track past).
            s_at = index_of(prefix.signals.back().first);
        }
        const auto e_at = own_exit();
        const std::optional<std::size_t> x_at = e_at && *e_at + 1 < list.size() ? std::optional<std::size_t>(*e_at + 1) : std::nullopt;
        const bool from_s = !s_at || next >= *s_at;
        const bool before_x = !x_at || list[*x_at].distance > 0.0;
        state.matched = from_s && before_x;
        // Kept for the line past the chain once the train is on it (before
        // its start the chain is found again each frame).
        if (state.matched && x_at && list[*x_at].part == -2 && *along >= 0.0) state.exit_until = list[*x_at].object;
        // Past its own (E), short of the next (x): kept for the number entered again.
        if (state.matched && e_at && x_at && next > *e_at && list[*x_at].distance > 0.0)
            state.left_exit = EkState::LeftExit{.object = list[*x_at].object, .number = number, .chain = chain};
    }
    EkTarget out;
    out.matched = state.matched;
    if (state.matched && next < list.size()) {
        out.has_target = true;
        out.object = list[next].object;
        out.distance = list[next].distance;
    }
    return out;
}

std::vector<EkWayObject> way_objects(const EkWay& way, const TrackNetwork& network, const double reach) {
    std::vector<EkWayObject> out;
    const auto& items = network.database().items;
    for (std::size_t k = 0; k < way.parts.size(); ++k) {
        const auto& part = way.parts[k];
        const auto* node = network.node(part.node);
        if (part.distance > reach || !node) continue;
        // Its end the node's, the way going on past it: through a switch;
        // one going on along the same node takes up what lies at the join.
        const bool leaves = k + 1 == way.parts.size() || way.parts[k + 1].node != part.node;
        for (const auto& placed : node->items) {
            const double at = part.forward ? placed.offset - part.entry : part.entry - placed.offset;
            const double length = std::abs(part.exit - part.entry);
            if (at < 0.0 || at > length || (at == length && !leaves) || part.distance + at > reach) continue;
            if (placed.item >= items.size() || items[placed.item].kind == formats::TrackItemKind::signal) continue;
            out.push_back({.distance = part.distance + at, .item = static_cast<std::int32_t>(placed.item)});
        }
        if (!leaves || k + 1 == way.parts.size() || node->pins.size() < 2) continue;
        const bool at_end = part.forward ? part.exit >= node->length - 0.5 : part.exit <= 0.5;
        const auto* next = network.node(node->pins[part.forward ? 1 : 0].node);
        const double distance = part.distance + std::abs(part.exit - part.entry);
        if (at_end && next && next->kind == formats::TrackNodeKind::junction && distance <= reach) out.push_back({.distance = distance});
    }
    std::stable_sort(out.begin(), out.end(), [](const EkWayObject& a, const EkWayObject& b) { return a.distance < b.distance; });
    return out;
}

EkWay ElectronicMap::way(const EkState& state, const TrackNetwork& network, const std::uint32_t front_node, const double front_offset,
                         const bool front_forward, const std::uint32_t entered, const double beyond) const {
    if (!state.abreast.empty()) return way(state.abreast.front(), network, front_node, front_offset, front_forward, entered, beyond);
    const auto [node, offset, forward] = state.beside.value_or(TrackLocation{front_node, front_offset, front_forward});
    const auto number = entered_as(state, entered);
    // The main tracks 1 and 2 entered: no switch limits (testers
    // 2026-12-08: "При введённых 1 и 2 путях (для всех поездов)
    // ограничений ставиться не должно"; the ЭК takes the train to run
    // straight on along that main track).
    const bool limits = line_of(number) > 2;
    if (!state.table || state.number != number) {
        auto out = way(network, node, offset, forward, number, beyond);
        if (!limits) out.turns.clear();
        return out;
    }
    EkWay out;
    // Out of the routes up to the next signal: the train's way.
    if (state.chain.empty()) {
        const auto rest = walk(network, node, offset, forward, 0.0, beyond, nullptr, true);
        out.parts = rest.parts;
        if (limits) out.turns = rest.turns;
        return out;
    }
    double covered = 0.0; // m from the front the parts reach
    if (state.along < 0.0) {
        if (const auto start = routes_[state.chain.front()].leg.at(0.0)) {
            const auto prefix = walk(network, node, offset, forward, 0.0, horizon, &*start, true);
            out.parts = prefix.parts;
            out.turns = prefix.turns;
            covered = prefix.stopped.value_or(-state.along);
        }
    }
    double start = -state.along;
    for (std::size_t k = 0; k < state.chain.size(); ++k) {
        const auto& route = routes_[state.chain[k]];
        if (k > 0) start += join(routes_[state.chain[k - 1]], route);
        const double before = covered;
        for (const auto& span : route.leg.spans) {
            const double from = start + span.start;
            const double to = from + span.length();
            if (to <= covered) continue;
            const double skip = (std::max)(0.0, covered - from);
            out.parts.push_back({.node = span.node,
                                 .forward = span.forward,
                                 .entry = span.forward ? span.from + skip : span.from - skip,
                                 .exit = span.to,
                                 .distance = from + skip});
            covered = to;
        }
        // Its switches off the straight (each limit both ways: testers' rule 15).
        for (const auto& turn : route.turns) {
            const double d = start + turn.distance;
            if (d >= 0.0 && d >= before) out.turns.push_back({.distance = d, .speed = turn.speed});
        }
    }
    // On past its end along MainRoute.
    const auto& last = routes_[state.chain.back()];
    if (const auto end = last.leg.at(last.length)) {
        const auto rest = walk(network, end->node, end->offset, end->forward, covered, covered + beyond, nullptr, false);
        out.parts.insert(out.parts.end(), rest.parts.begin(), rest.parts.end());
        out.turns.insert(out.turns.end(), rest.turns.begin(), rest.turns.end());
    }
    if (!limits) out.turns.clear();
    std::sort(out.turns.begin(), out.turns.end(), [](const EkWay::Turn& a, const EkWay::Turn& b) { return a.distance < b.distance; });
    return out;
}

EkTarget ElectronicMap::other_way(const EkState& state, const TrackNetwork& network, const std::uint32_t front_node, const double front_offset,
                                  const bool front_forward, const std::uint32_t entered, EkTarget target) const {
    const auto [node, offset, forward] = state.beside.value_or(TrackLocation{front_node, front_offset, front_forward});
    const auto number = entered_as(state, entered);
    if (!target.matched) return target; // "без ЭК": no place on the map
    const auto as_line = line_of(number);
    // The station the front is in (none: on the line), whose track it is.
    std::string here;
    if (const auto on = track_at(node, offset)) here = tracks_[*on].station;
    else if (state.table && state.route && state.along >= 0.0) here = routes_[*state.route].station;
    else if (!state.table) here = !state.inside.empty() ? state.inside : !state.leaving.empty() ? state.leaving : state.done_at;
    if (!here.empty() && !station_has(here, number)) here.clear(); // none there (a block post): as on the line
    // The map's way: on the line the entered line track's, abreast of the
    // train on the other one (as follow()'s target).
    EkWay way;
    if (const auto line = line_number(node); here.empty() && !state.table && as_line <= 2 && line != 0 && line != as_line) {
        if (const auto beside = line_beside(network, node, offset, forward, as_line); beside.found)
            way.parts = walk(network, beside.at_node, beside.at_offset, beside.at_forward, beside.distance, horizon, nullptr, false).parts;
    }
    if (way.parts.empty()) way = this->way(state, network, node, offset, forward, number, horizon);
    if (way.parts.empty()) way.parts = walk(network, node, offset, forward, 0.0, horizon, nullptr, false).parts;
    // `offset` on `node` at track `t`'s start for a train running `along`
    // the node: before its middle, or short of the track.
    const auto at_start = [&](const std::size_t t, const std::uint32_t n, const double at, const bool along) {
        double length = 0.0;
        std::optional<double> from_first;
        bool up = true;
        for (const auto& span : tracks_[t].spans) {
            if (!from_first && span.node == n) {
                from_first = length + (span.forward ? at - span.from : span.to - at);
                up = span.forward == along;
            }
            length += span.to - span.from;
        }
        return from_first && (up ? *from_first : length - *from_first) <= length * 0.5;
    };
    // Along it: the signals either way and where a track of the number ends.
    struct Met {
        double distance{};
        const Signal* signal = nullptr; // none: the track's end
    };
    std::vector<Met> met;
    for (const auto& part : way.parts) {
        if (part.distance > horizon) break;
        met.clear();
        const double length = std::abs(part.exit - part.entry);
        const auto along = [&](const double at) { return part.forward ? at - part.entry : part.entry - at; };
        std::optional<std::size_t> own; // the track of the number on this node
        if (const auto spans = spans_.find(part.node); spans != spans_.end())
            for (const auto& span : spans->second) {
                if (!answers(span.track, number) || (!here.empty() && tracks_[span.track].station != here)) continue;
                own = span.track;
                if (const double end = along(part.forward ? span.to : span.from); end > 0.0 && end <= length) met.push_back({part.distance + end});
            }
        if (const auto list = signals_.find(part.node); list != signals_.end())
            for (const auto& s : list->second)
                if (const double at = along(s.offset); at >= 0.0 && at <= length && part.distance + at > 0.0) met.push_back({part.distance + at, &s});
        std::stable_sort(met.begin(), met.end(), [](const Met& a, const Met& b) { return a.distance < b.distance; });
        for (const auto& m : met) {
            if (!m.signal || m.distance > horizon) return target;
            const auto& s = *m.signal;
            const auto of = signal_track_.find(s.object);
            if (s.forward == part.forward) {
                // Past the entry of a station with the track: in it.
                if (const auto entry = signal_entry_.find(s.object); here.empty() && entry != signal_entry_.end() && station_has(entry->second, number))
                    here = entry->second;
                continue;
            }
            // Another track's is none of its; the entered one's own at its
            // start (farther off its end on its node too); on the line any.
            if (of != signal_track_.end()) {
                if (!answers(of->second, number) || (!here.empty() && tracks_[of->second].station != here)
                    || !at_start(of->second, part.node, s.offset, part.forward))
                    continue;
            } else if (!here.empty() && (!own || !at_start(*own, part.node, s.offset, part.forward))) {
                continue;
            }
            target.has_target = true;
            target.object = s.object;
            target.distance = m.distance;
            target.unit = -1;
            target.back = true;
            return target;
        }
    }
    return target;
}

} // namespace openrts::simulation
