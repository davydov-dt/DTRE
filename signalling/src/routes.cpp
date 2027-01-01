// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The route table of a finished track graph (include/openrts/signalling/routes.hpp).

#include <openrts/signalling/routes.hpp>

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace openrts::signalling {

namespace {

constexpr std::uint32_t unreached = 0xFFFFFFFFu;

struct Finder {
    Infrastructure& in;
    const RouteSearch& limits;
    RouteSearchReport* report;
    std::string error;
    std::map<std::uint64_t, SignalId> signals_at; // a node and a way: the first signal there
    // The routes of the station in work: where each one ends (its group of variants).
    std::vector<std::uint32_t> end_nodes;
    // A search's scratch, by edge and way over it (run()): the fewest diverging switches to it, the walks over it.
    std::vector<std::uint32_t> best;
    std::vector<std::uint32_t> visits;
    std::vector<std::uint32_t> touched;
    std::size_t walks_dropped = 0;
    // By section: a station track with a signal for trains (entry, exit, route) at an end, either way.
    std::vector<char> for_trains;
    // The ways out past the entry signals, by their start and that signal (Route::beyond_entry).
    std::map<std::pair<SignalId, SignalId>, Route> beyond;

    void fail(std::string text) {
        if (error.empty()) error = std::move(text);
    }

    SignalId signal_at(std::uint32_t at, int dir) const {
        const auto it = signals_at.find(static_cast<std::uint64_t>(at) * 2 + (dir > 0 ? 1 : 0));
        return it == signals_at.end() ? SignalId::none : it->second;
    }

    static std::uint32_t run(std::uint32_t edge, int dir) { return edge * 2 + (dir > 0 ? 1u : 0u); }

    SectionId first_section(std::uint32_t at, int dir) const {
        const auto* out = in.out(at, dir);
        return out[0] == no_edge ? SectionId::none : in.edges[out[0]].section;
    }

    // A departure that runs along a station track with no signal for trains at either end (shunting
    // signals only: a park's) goes round the tracks for trains and their exit signals: no route
    // (testers 2026-12-22: Краснодар-2's НМIС to «ЧД» offered over the park's 14 or 12 and 12А, round
    // НI, 1н's exit signal).
    bool through_a_park(const std::vector<std::uint32_t>& path) const {
        for (const auto e : path) {
            const auto sec = in.edges[e].section;
            const auto& section = in.sections[ix(sec)];
            if (section.kind == SectionKind::track && !section.track.empty() && !for_trains[ix(sec)]) return true;
        }
        return false;
    }

    // The station's border for a walk from one of its signals: a stretch's block section, or
    // another station's track (two stations with no stretch between them).
    bool border(const Section& section, StationId station) const { return section.kind == SectionKind::block || section.station != station; }

    // The section between a throat and a stretch (behind the entry signal: НП, ЧДП): entered by the edge
    // going dir, it runs with no switch to the station's border.
    bool adjoins_stretch(std::uint32_t edge, int dir) const {
        const auto sec = in.edges[edge].section;
        for (int step = 0; step < 64; ++step) {
            const auto out = in.ways(in.far_node(edge, dir), dir, edge);
            if (out[0] == no_edge || out[1] != no_edge) return false;
            edge = out[0];
            const auto next = in.edges[edge].section;
            if (next != sec) return border(in.sections[ix(next)], in.sections[ix(sec)].station);
        }
        return false;
    }

    // Such a section, its border another station's track with no entry signal on either side, or a works'
    // (Section::access): a way to a works or a depot, not a stretch (StationCut::access).
    bool adjoins_access(std::uint32_t edge, int dir) const {
        const auto sec = in.edges[edge].section;
        for (int step = 0; step < 64; ++step) {
            const auto at = in.far_node(edge, dir);
            const auto out = in.ways(at, dir, edge);
            if (out[0] == no_edge || out[1] != no_edge) return false;
            edge = out[0];
            const auto& next = in.sections[ix(in.edges[edge].section)];
            if (in.edges[edge].section != sec) {
                const auto entry = [&](const int d) {
                    const auto id = signal_at(at, d);
                    return id != SignalId::none && in.signals[ix(id)].kind == SignalKind::entry;
                };
                const bool place = next.kind != SectionKind::block && next.station != StationId::none && next.station != in.sections[ix(sec)].station;
                return (place || !next.access.empty()) && !entry(dir) && !entry(-dir);
            }
        }
        return false;
    }

    // A signal a shunting route starts from stands at the node, for a move going dir.
    bool shunting_start_at(std::uint32_t at, int dir) const {
        const auto id = signal_at(at, dir);
        if (id == SignalId::none) return false;
        const auto kind = in.signals[ix(id)].kind;
        return kind == SignalKind::shunt || kind == SignalKind::exit || kind == SignalKind::route;
    }

    static bool green_and_red(const std::string& lenses) {
        const auto has = [&](const std::string_view lens) { return lenses.find(lens) != std::string::npos; };
        return has("З") && has("К") && !has("Ж") && !has("Б") && !has("С");
    }

    // Past the signal no way on for a train: no signal for trains its way and no border, by any switch.
    bool no_way_on(const Signal& s) const {
        struct At {
            std::uint32_t node;
            int dir;
            std::uint32_t came;
            auto operator<=>(const At&) const = default;
        };
        std::vector<At> open{{s.node, s.dir, no_edge}};
        std::set<At> seen{open.front()};
        while (!open.empty() && seen.size() <= 4 * static_cast<std::size_t>(limits.max_edges)) {
            auto [at, dir, came] = open.back();
            open.pop_back();
            for (const auto e : in.ways(at, dir, came)) {
                if (e == no_edge) continue;
                if (border(in.sections[ix(in.edges[e].section)], s.station)) return false;
                const auto far = in.far_node(e, dir);
                if (const auto id = signal_at(far, dir); id != SignalId::none && in.signals[ix(id)].kind != SignalKind::shunt) return false;
                // Which piece it came by tells where the way turns, and nowhere else.
                const At next{far, dir, in.nodes[far].turns ? e : no_edge};
                if (seen.insert(next).second) open.push_back(next);
            }
        }
        return open.empty() && seen.size() > 1;
    }

    // The station's track right before the switches the path ends over; none: another switch, or a piece of no track.
    SectionId track_before(const std::vector<std::uint32_t>& path) const {
        for (auto e = path.rbegin(); e != path.rend(); ++e) {
            const auto sec = in.edges[*e].section;
            const auto& section = in.sections[ix(sec)];
            if (section.kind == SectionKind::track) return section.track.empty() ? SectionId::none : sec;
        }
        return SectionId::none;
    }

    void signal_links() {
        for (auto& s : in.signals) {
            s.ahead = first_section(s.node, s.dir);
            s.behind = first_section(s.node, -s.dir);
            s.approach.clear();
            s.next = SignalId::none;
            // Before it: the track for an exit, two block sections for an entry. A throat's part with no switch
            // stands with the section it was cut off, and counts for none: the approach is no shorter for it.
            const std::size_t wanted = s.kind == SignalKind::entry || s.kind == SignalKind::block ? 2 : 1;
            std::size_t found = 0;
            auto at = s.node;
            auto came = no_edge;
            int dir = -s.dir;
            for (int step = 0; step < 8; ++step) {
                const auto out = in.ways(at, dir, came);
                if (out[0] == no_edge || out[1] != no_edge) break;
                const auto sec = in.edges[out[0]].section;
                if (s.approach.empty() || s.approach.back() != sec) {
                    const bool plain = in.sections[ix(sec)].plain();
                    if (found == wanted && !plain) break;
                    s.approach.push_back(sec);
                    if (!plain) ++found;
                }
                came = out[0];
                at = in.far_node(came, dir);
            }
            s.inward = s.kind == SignalKind::exit && green_and_red(s.lenses) && no_way_on(s);
            if (s.kind == SignalKind::shunt) continue;
            at = s.node;
            came = no_edge;
            dir = s.dir;
            for (int step = 0; step < 64; ++step) {
                const auto out = in.ways(at, dir, came);
                if (out[0] == no_edge || out[1] != no_edge) break;
                came = out[0];
                at = in.far_node(came, dir);
                const auto next = signal_at(at, dir);
                if (next != SignalId::none && in.signals[ix(next)].kind != SignalKind::shunt) {
                    s.next = next;
                    break;
                }
            }
        }
    }

    void pairs() {
        const auto far_of_minus = [&](const Switch& w) { return in.edges[w.minus].a == w.node ? in.edges[w.minus].b : in.edges[w.minus].a; };
        // By the minus way's far end: the switches whose minus ways meet there.
        std::map<std::uint32_t, std::vector<std::uint32_t>> meeting;
        for (std::size_t i = 0; i < in.switches.size(); ++i) {
            in.switches[i].pair = SwitchId::none;
            if (in.switches[i].minus != no_edge) meeting[far_of_minus(in.switches[i])].push_back(static_cast<std::uint32_t>(i));
        }
        // In the switches' order, each with the first later one it meets: as a search of every two finds them.
        for (std::size_t i = 0; i < in.switches.size(); ++i) {
            auto& a = in.switches[i];
            if (a.pair != SwitchId::none || a.minus == no_edge) continue;
            for (const auto j : meeting[far_of_minus(a)]) {
                if (j <= i) continue;
                auto& b = in.switches[j];
                if (a.station != b.station || b.pair != SwitchId::none) continue;
                if (limits.max_crossover_mm > 0 &&
                    static_cast<std::int64_t>(in.edges[a.minus].length_mm) + in.edges[b.minus].length_mm > limits.max_crossover_mm)
                    continue;
                a.pair = static_cast<SwitchId>(j);
                b.pair = static_cast<SwitchId>(i);
                if (report) ++report->pairs;
                break;
            }
        }
    }

    struct Walk {
        std::vector<std::uint32_t> path;
        std::vector<SwitchSetting> switches;
        std::uint32_t minus = 0; // of its switches
        std::uint32_t received = no_edge; // the last edge of the open-ended track it has come onto (open_ended)
        int dir = +1;        // the way it runs over its last edge
        bool turned = false; // it has come over a turn of the direction (Node::turns)
        bool met = false;    // it has passed a signal for trains that faces it: trains leave by it, from beyond
    };

    // A way that has turned can come back to where it has been: round a wye or a loop to a piece or a section
    // of its own, or to the train before its signal. No route.
    bool comes_back(const Signal& s, const Walk& walk, std::uint32_t e) const {
        const auto sec = in.edges[e].section;
        if (sec == s.behind) return true;
        bool left = false;
        for (auto it = walk.path.rbegin(); it != walk.path.rend(); ++it) {
            left = left || in.edges[*it].section != sec;
            if (*it == e || (left && in.edges[*it].section == sec)) return true;
        }
        return false;
    }

    // The track the walk comes onto by the edge e, from the node `at`: one trains leave the other way only.
    // A signal for trains stands at its near end, facing the walk, and none the walk's way at its far end, where
    // the train stops at a shunting signal's red light or a buffer, or the route's database says that it does.
    // One further on, over the switches behind such a signal the walk has `met`, only as the database says: from
    // which of the tracks there trains leave by that signal the track itself does not show (Pavlovsk's Боровицкая,
    // «ЧМ2 => 8 путь», with НМ8 three switches before track 8; a dispatcher among the testers, 2026-12-30).
    // Its edges to that far end; empty: not such a track.
    std::vector<std::uint32_t> open_ended(std::uint32_t at, std::uint32_t e, int d, bool met) const {
        const auto for_train = [&](SignalId id) {
            return id != SignalId::none && (in.signals[ix(id)].kind == SignalKind::exit || in.signals[ix(id)].kind == SignalKind::route);
        };
        const auto red_light = [&](std::uint32_t node) {
            const auto id = signal_at(node, d);
            return id != SignalId::none && in.signals[ix(id)].lenses.find("К") != std::string::npos;
        };
        const auto by_database = [&](std::uint32_t edge) {
            return std::any_of(in.open_tracks.begin(), in.open_tracks.end(), [&](const OpenTrack& t) { return t.track == in.edges[edge].section && t.dir == d; });
        };
        std::vector<std::uint32_t> run;
        std::size_t stop = 0; // the run's edges up to the first red light, or to the end of the database's track
        const bool own_signal = for_train(signal_at(at, -d));
        if (!own_signal && !met) return run;
        const auto station = in.sections[ix(in.edges[e].section)].station;
        for (std::size_t step = 0; step < limits.max_edges; ++step) {
            run.push_back(e);
            at = in.far_node(e, d);
            if (for_train(signal_at(at, d))) return {};
            const bool red = own_signal && stop == 0 && red_light(at), last = stop == 0 && by_database(e);
            const auto out = in.ways(at, d, e);
            const bool ends = out[0] == no_edge || in.edges[out[0]].section != in.edges[e].section;
            if (stop == 0 && (red || (ends && last))) stop = run.size();
            if (out[0] != no_edge && out[1] == no_edge) {
                const auto& next = in.sections[ix(in.edges[out[0]].section)];
                if (border(next, station)) return {}; // it leads straight out of the station
                if (next.kind == SectionKind::track) {
                    e = out[0];
                    continue;
                }
            }
            if (stop != 0) run.resize(stop);
            else if (!own_signal || out[0] != no_edge) return {}; // none of the two, nor a buffer
            // A piece with no number is no track of the station: the rails' end past an entry signal.
            if (in.sections[ix(in.edges[run.back()].section)].track.empty()) return {};
            return run;
        }
        return {};
    }

    void add_route(SignalId start, RouteKind kind, RouteClass cls, const Walk& walk, SectionId destination, SectionId beyond,
                   bool track_end, bool dead_end, bool behind_signal = false) {
        const auto& s = in.signals[ix(start)];
        Route r;
        r.kind = kind;
        r.cls = cls;
        r.station = s.station;
        r.start = start;
        r.dir = s.dir;
        r.path = walk.path;
        r.switches = walk.switches;
        r.track_end = track_end;
        r.destination = destination;
        r.beyond = beyond;
        r.dead_end = dead_end;
        r.behind_signal = behind_signal;
        for (const auto e : walk.path) {
            const auto sec = in.edges[e].section;
            if (r.sections.empty() || r.sections.back() != sec) r.sections.push_back(sec);
        }
        if (r.sections.empty()) return;
        r.turns = in.turns_along(r.path, r.dir);
        const auto end_node = in.far_node(r.path.back(), r.dir_at(r.path.size() - 1));
        int end_dir = r.end_dir();
        for (const auto& w : walk.switches) r.diverging = r.diverging || in.diverges(w.sw, w.minus);
        // The crossover's other switch, not on the path: kept the same way.
        const auto on_path = [&](SwitchId id) {
            return std::any_of(r.switches.begin(), r.switches.end(), [&](const SwitchSetting& w) { return w.sw == id; });
        };
        const auto own = r.switches;
        for (const auto& w : own) {
            const auto pair = in.switches[ix(w.sw)].pair;
            if (pair != SwitchId::none && !on_path(pair)) r.switches.push_back(SwitchSetting{pair, w.minus, true});
        }
        // Its end as clicked: the signal facing the train where the locked part ends.
        std::uint32_t click_node = end_node;
        int click_dir = end_dir;
        if (track_end)
            for (std::size_t i = 0; i < r.path.size(); ++i)
                if (in.edges[r.path[i]].section == (r.to_signal() && destination != SectionId::none ? destination : r.sections.back())) {
                    click_dir = r.dir_at(i);
                    click_node = in.far_node(r.path[i], -click_dir); // where the receiving track begins
                    break;
                }
        r.end_signal = signal_at(click_node, -click_dir);
        const auto same_way = signal_at(end_node, end_dir);
        // A shunting signal at an open-ended track's far end is none a train goes on by.
        if (same_way != SignalId::none && !(cls == RouteClass::reception && in.signals[ix(same_way)].kind == SignalKind::shunt)) r.next_signal = same_way;
        const auto& station = in.stations[ix(s.station)];
        std::string target;
        if (cls == RouteClass::departure) {
            const auto& block = in.sections[ix(beyond)];
            r.stretch = block.stretch;
            r.stretch_track = block.stretch_track;
            if (r.stretch != StretchId::none) {
                const auto& st = in.stretches[ix(r.stretch)];
                const auto other = st.a == s.station ? st.b : st.a;
                target = other == StationId::none ? std::string("перегон") : in.stations[ix(other)].name;
                r.wrong_track = st.tracks[r.stretch_track].normal_dir != end_dir;
                // The first block signal past the station.
                auto at = end_node;
                auto came = r.path.back();
                for (int step = 0; step < 4 && r.next_signal == SignalId::none; ++step) {
                    const auto out = in.ways(at, end_dir, came);
                    if (out[0] == no_edge) break;
                    came = out[0];
                    at = in.far_node(came, end_dir);
                    r.next_signal = signal_at(at, end_dir);
                }
            } else {
                // No stretch between the two stations: the neighbour's own track begins at the border.
                target = !block.access.empty()                                             ? block.access
                         : block.station != StationId::none && block.station != s.station ? in.stations[ix(block.station)].name
                                                                                           : block.name;
            }
        } else if (behind_signal && r.end_signal != SignalId::none) {
            target = "за " + in.signals[ix(r.end_signal)].name;
        } else if (destination != SectionId::none && !r.to_signal()) {
            target = in.sections[ix(destination)].name;
        } else if (same_way != SignalId::none) {
            target = in.signals[ix(same_way)].name;
        } else {
            target = in.sections[ix(r.sections.back())].name;
        }
        r.name = s.name + " → " + target;
        r.key = station.name + ":" + s.name + "-" + target + (kind == RouteKind::shunting ? " м" : "");
        in.routes.push_back(std::move(r));
        end_nodes.push_back(end_node);
    }

    // What the walk does with the edge e it runs over going `dir`, the first of its path or not.
    enum class Step : std::uint8_t { border, onto_track, signal_ahead, on };
    Step step_kind(const Signal& s, RouteKind kind, std::uint32_t e, int dir, bool path_empty) const {
        const auto& section = in.sections[ix(in.edges[e].section)];
        if (border(section, s.station)) return Step::border;
        if (kind == RouteKind::shunting && section.kind == SectionKind::track && !path_empty) return Step::onto_track;
        const auto there = signal_at(in.far_node(e, dir), dir);
        if (there != SignalId::none) {
            const auto there_kind = in.signals[ix(there)].kind;
            if (kind == RouteKind::train && (there_kind == SignalKind::exit || there_kind == SignalKind::route)) return Step::signal_ahead;
            if (kind == RouteKind::shunting && there_kind == SignalKind::shunt) return Step::signal_ahead;
        }
        return Step::on;
    }

    // Does the switch at `at` lie on the minus for a walk that came by `prev` and leaves by e?
    bool takes_minus(std::uint32_t at, int count, std::uint32_t prev, std::uint32_t e) const {
        const auto sw = in.nodes[at].sw;
        if (sw == SwitchId::none) return false;
        const auto& w = in.switches[ix(sw)];
        return count == 2 ? e == w.minus : (prev != no_edge && prev == w.minus);
    }

    // ... and does the train turn off there (Infrastructure::diverges)?
    bool turns_off(std::uint32_t at, int count, std::uint32_t prev, std::uint32_t e) const {
        const auto sw = in.nodes[at].sw;
        return sw != SwitchId::none && (count == 2 || prev != no_edge) && in.diverges(sw, takes_minus(at, count, prev, e));
    }
    // Into the dead end of a trap switch: no route's way.
    bool into_trap(std::uint32_t at, int count, std::uint32_t e) const {
        const auto sw = in.nodes[at].sw;
        return count == 2 && sw != SwitchId::none && in.switches[ix(sw)].trap && in.switches[ix(sw)].plus == e;
    }

    // The fewest diverging switches to each edge the walks from the signal can take: what the
    // walks are held against.
    void bounds(const Signal& s, RouteKind kind) {
        for (const auto k : touched) {
            best[k] = unreached;
            visits[k] = 0;
        }
        touched.clear();
        struct At {
            std::uint32_t node;
            int dir;
            std::uint32_t prev;
            std::uint32_t cost;
            std::uint32_t depth;
        };
        std::deque<At> queue;
        queue.push_back({s.node, s.dir, no_edge, 0, 0});
        while (!queue.empty()) {
            At a = queue.front();
            queue.pop_front();
            if (a.prev != no_edge && best[run(a.prev, a.dir)] < a.cost) continue; // a better way came later
            if (a.depth > limits.max_edges) continue;
            const auto out = in.ways(a.node, a.dir, a.prev);
            const int count = (out[0] != no_edge ? 1 : 0) + (out[1] != no_edge ? 1 : 0);
            for (int i = 0; i < count; ++i) {
                const auto e = out[i];
                if (into_trap(a.node, count, e)) continue;
                const auto cost = a.cost + (turns_off(a.node, count, a.prev, e) ? 1u : 0u);
                auto& least = best[run(e, a.dir)];
                if (least != unreached && least <= cost) continue;
                if (least == unreached) touched.push_back(run(e, a.dir));
                least = cost;
                if (step_kind(s, kind, e, a.dir, a.prev == no_edge) != Step::on) continue;
                const At next{in.far_node(e, a.dir), a.dir, e, cost, a.depth + 1};
                if (cost == a.cost) queue.push_front(next);
                else queue.push_back(next);
            }
        }
    }

    void search(SignalId start, RouteKind kind) {
        const auto s = in.signals[ix(start)];
        const bool departure = s.kind == SignalKind::exit || s.kind == SignalKind::route;
        bounds(s, kind);
        std::function<void(std::uint32_t, const Walk&)> go = [&](std::uint32_t at, const Walk& walk) {
            if (walk.path.size() > limits.max_edges) return;
            int d = walk.dir; // past `at`
            const auto out = in.ways(at, d, walk.path.empty() ? no_edge : walk.path.back());
            const bool turned = walk.turned || d != walk.dir;
            const int count = (out[0] != no_edge ? 1 : 0) + (out[1] != no_edge ? 1 : 0);
            if (count == 0) {
                // The track's end: a shunting move to the buffer.
                if (kind == RouteKind::shunting && !walk.path.empty())
                    add_route(start, kind, RouteClass::shunting, walk, in.edges[walk.path.back()].section, SectionId::none, false, true);
                return;
            }
            for (int i = 0; i < count; ++i) {
                const auto e = out[i];
                if ((turned && comes_back(s, walk, e)) || into_trap(at, count, e)) continue;
                Walk next = walk;
                next.dir = d;
                next.turned = turned;
                if (kind == RouteKind::train && !walk.path.empty() && !next.met) {
                    const auto facing = signal_at(at, -d);
                    next.met = facing != SignalId::none && (in.signals[ix(facing)].kind == SignalKind::exit || in.signals[ix(facing)].kind == SignalKind::route);
                }
                if (const auto sw = in.nodes[at].sw; sw != SwitchId::none) {
                    const bool minus = takes_minus(at, count, walk.path.empty() ? no_edge : walk.path.back(), e);
                    next.switches.push_back(SwitchSetting{sw, minus, false});
                    if (turns_off(at, count, walk.path.empty() ? no_edge : walk.path.back(), e)) ++next.minus;
                }
                // A way with too many diverging switches for where it has come, or one walked over and over.
                if (next.minus > best[run(e, d)] + limits.variant_slack || ++visits[run(e, d)] > limits.max_visits) {
                    ++walks_dropped;
                    continue;
                }
                const auto sec = in.edges[e].section;
                const auto& section = in.sections[ix(sec)];
                const auto step = step_kind(s, kind, e, d, walk.path.empty());
                if (step == Step::border) {
                    // The station's border.
                    if (walk.path.empty()) continue;
                    if (kind == RouteKind::train && departure && !through_a_park(walk.path))
                        add_route(start, kind, RouteClass::departure, walk, SectionId::none, sec, false, false);
                    continue;
                }
                if (step == Step::onto_track) {
                    // Onto a track: the throat is locked, the track is where it leads. Toward a stretch the move
                    // ends behind a shunting signal of the throat's boundary, the one that brings it back into
                    // the station; where none stands there is no route (the dispatchers among the testers,
                    // 2026-12-18: a shunting route to the entry signal is not set, a shunting signal is put).
                    const bool to_stretch = adjoins_stretch(e, d);
                    // The way to the entry signal is kept for «Выезд за входной», a shunting signal there or not:
                    // a move that goes on past the entry signal leaves the station either way.
                    if (to_stretch && kind == RouteKind::shunting) {
                        Walk upto = walk;
                        upto.switches = next.switches;
                        add_beyond(start, upto, e, d);
                    }
                    // A way to a works or a depot is no stretch: onto it a move goes with such a signal there or not
                    // (behind the signal and named by it where one stands).
                    const bool behind = to_stretch && shunting_start_at(at, -d);
                    if (to_stretch && !behind && !adjoins_access(e, d)) continue; // no route
                    Walk upto = walk;
                    upto.switches = next.switches;
                    add_route(start, kind, RouteClass::shunting, upto, sec, sec, false, false, behind);
                    continue;
                }
                if (limits.open_ends && kind == RouteKind::train && next.received == no_edge && section.kind == SectionKind::track)
                    if (const auto track = open_ended(at, e, d, next.met); !track.empty()) {
                        Walk upto = next;
                        upto.path.insert(upto.path.end(), track.begin(), track.end());
                        const auto last = in.edges[track.back()].section;
                        add_route(start, kind, RouteClass::reception, upto, last, SectionId::none, true, false);
                        next.received = track.back();
                    }
                next.path.push_back(e);
                if (e == next.received) next.received = no_edge; // past it
                const auto far = in.far_node(e, d);
                if (step == Step::signal_ahead) {
                    if (kind == RouteKind::train) {
                        // Right behind a switch: up to the signal all the same (testers 2026-12-28, Pavlovsk's Немцово:
                        // no way from НД onto track II, НМ2А 4 m behind switch 44 on it). Not where the signal stands
                        // inside the switch's section: the way on from it would run over the same one.
                        const auto& there = in.signals[ix(signal_at(far, d))];
                        if (section.kind == SectionKind::track)
                            add_route(start, kind, RouteClass::reception, next, sec, SectionId::none, true, false);
                        else if (!there.inward && there.ahead != SectionId::none && there.ahead != sec)
                            add_route(start, kind, RouteClass::reception, next, track_before(next.path), SectionId::none, true, false);
                    } else {
                        add_route(start, kind, RouteClass::shunting, next, SectionId::none, first_section(far, d), false, false);
                    }
                    continue;
                }
                go(far, next);
            }
        };
        Walk first;
        first.dir = s.dir;
        go(s.node, first);
    }

    // The way of a move out past the entry signal the track of edge e, run over going d, ends at
    // (Route::beyond_entry): the best one from each start to each entry signal.
    void add_beyond(SignalId start, const Walk& walk, std::uint32_t e, int d) {
        const auto& s = in.signals[ix(start)];
        const auto sec = in.edges[e].section;
        // The entry signal at the track's far end, facing the trains that come in.
        SignalId entry = SignalId::none;
        for (int step = 0; step < 64 && entry == SignalId::none; ++step) {
            const auto node = in.far_node(e, d);
            const auto there = signal_at(node, -d);
            if (there != SignalId::none && in.signals[ix(there)].kind == SignalKind::entry) entry = there;
            const auto out = in.ways(node, d, e);
            if (out[0] == no_edge || out[1] != no_edge || in.edges[out[0]].section != sec) break;
            e = out[0];
        }
        if (entry == SignalId::none) return;
        const auto before = in.routes.size();
        add_route(start, RouteKind::shunting, RouteClass::shunting, walk, sec, sec, false, false);
        if (in.routes.size() == before) return;
        Route r = std::move(in.routes.back());
        in.routes.pop_back();
        end_nodes.pop_back();
        r.beyond_entry = true;
        r.end_signal = entry;
        r.next_signal = SignalId::none;
        r.name = s.name + " → за " + in.signals[ix(entry)].name;
        r.key = in.stations[ix(s.station)].name + ":" + s.name + "-за " + in.signals[ix(entry)].name + " выезд";
        const auto key = std::pair{start, entry};
        const auto it = beyond.find(key);
        if (it == beyond.end() || std::tuple{minus_of(r), length_of(r)} < std::tuple{minus_of(it->second), length_of(it->second)}) beyond[key] = std::move(r);
    }

    std::uint32_t minus_of(const Route& r) const { return in.diverging_of(r); }

    std::int64_t length_of(const Route& r) const {
        std::int64_t mm = 0;
        for (const auto e : r.path) mm += in.edges[e].length_mm;
        return mm;
    }

    // Where the direction turns a signal can lead onto a track from both its ends, the farther one round a loop or
    // a wye (Чернышевск's Берёзка: 4.8 km round its loop back to the tracks right behind the entry signal). A
    // dispatcher means the nearer one: no route from the other.
    void round_the_loop(std::size_t first) {
        using Onto = std::tuple<SignalId, RouteKind, RouteClass, SectionId>;
        struct End {
            std::int64_t mm = 0;
            std::uint32_t node = 0;
            bool turns = false; // some way onto the track does
        };
        const auto onto = [](const Route& r) { return Onto{r.start, r.kind, r.cls, r.destination}; };
        std::map<Onto, End> nearest;
        bool any = false;
        for (std::size_t i = first; i < in.routes.size(); ++i) {
            const auto& r = in.routes[i];
            if (r.destination == SectionId::none) continue;
            const auto mm = length_of(r);
            auto& end = nearest.try_emplace(onto(r), End{mm, end_nodes[i - first]}).first->second;
            if (mm < end.mm) {
                end.mm = mm;
                end.node = end_nodes[i - first];
            }
            end.turns = end.turns || !r.turns.empty();
            any = any || !r.turns.empty();
        }
        if (!any) return;
        std::size_t kept = first;
        for (std::size_t i = first; i < in.routes.size(); ++i) {
            const auto& r = in.routes[i];
            const auto it = r.destination == SectionId::none ? nearest.end() : nearest.find(onto(r));
            if (it != nearest.end() && it->second.turns && it->second.node != end_nodes[i - first]) continue;
            if (kept != i) {
                end_nodes[kept - first] = end_nodes[i - first];
                in.routes[kept] = std::move(in.routes[i]);
            }
            ++kept;
        }
        in.routes.resize(kept);
        end_nodes.resize(kept - first);
    }

    // The ways between the same two ends: the main one first, the best few kept, in the place of the first found.
    void variants(std::size_t first, RouteSearchReport::Station& counts) {
        using Ends = std::tuple<SignalId, RouteKind, RouteClass, SectionId, SectionId, std::uint32_t, bool, bool, bool>;
        const auto ends_of = [&](const Route& r, std::uint32_t end_node) {
            return Ends{r.start, r.kind, r.cls, r.destination, r.beyond, end_node, r.track_end, r.dead_end, r.behind_signal};
        };
        std::map<Ends, std::vector<std::size_t>> groups; // by the place among the station's routes
        bool any = false;
        for (std::size_t i = first; i < in.routes.size(); ++i) {
            auto& group = groups[ends_of(in.routes[i], end_nodes[i - first])];
            group.push_back(i - first);
            any = any || group.size() > 1;
        }
        if (!any) return; // every pair of ends has its one way: the table stands as found
        std::vector<Route> found(std::make_move_iterator(in.routes.begin() + static_cast<std::ptrdiff_t>(first)),
                                 std::make_move_iterator(in.routes.end()));
        in.routes.resize(first);
        std::vector<std::uint32_t> ends;
        std::set<Ends> done;
        for (std::size_t k = 0; k < found.size(); ++k) {
            const auto key = ends_of(found[k], end_nodes[k]);
            if (!done.insert(key).second) continue;
            auto members = groups[key];
            std::stable_sort(members.begin(), members.end(), [&](std::size_t a, std::size_t b) {
                return std::tuple{minus_of(found[a]), length_of(found[a])} < std::tuple{minus_of(found[b]), length_of(found[b])};
            });
            if (members.size() > counts.most_ways) {
                counts.most_ways = members.size();
                counts.most_ways_route = found[members.front()].name;
            }
            const auto kept = std::min<std::size_t>(members.size(), std::max<std::uint32_t>(limits.max_variants, 1));
            counts.variants_dropped += members.size() - kept;
            counts.variants += kept - 1;
            for (std::size_t n = 0; n < kept; ++n) {
                auto route = std::move(found[members[n]]);
                if (n > 0) route.key += " в" + std::to_string(n + 1); // its name says its button (variants.hpp)
                in.routes.push_back(std::move(route));
                ends.push_back(end_nodes[members[n]]);
            }
        }
        end_nodes = std::move(ends);
    }

    void routes() {
        best.assign(in.edges.size() * 2, unreached);
        visits.assign(in.edges.size() * 2, 0);
        for_trains.assign(in.sections.size(), 0);
        for (const auto& g : in.signals) {
            if (g.kind != SignalKind::entry && g.kind != SignalKind::exit && g.kind != SignalKind::route) continue;
            for (const int d : {+1, -1}) {
                const auto* out = in.out(g.node, d);
                for (int i = 0; i < 2; ++i)
                    if (out[i] != no_edge) for_trains[ix(in.edges[out[i]].section)] = 1;
            }
        }
        if (report) report->stations.assign(in.stations.size(), {});
        for (std::size_t si = 0; si < in.stations.size(); ++si) {
            RouteSearchReport::Station counts;
            const auto first = in.routes.size();
            end_nodes.clear();
            walks_dropped = 0;
            in.stations[si].routes.clear();
            for (const auto id : in.stations[si].signals) {
                const auto kind = in.signals[ix(id)].kind;
                if (kind == SignalKind::entry || kind == SignalKind::exit || kind == SignalKind::route) search(id, RouteKind::train);
                if (kind == SignalKind::exit || kind == SignalKind::shunt || kind == SignalKind::route) search(id, RouteKind::shunting);
            }
            counts.walks_dropped = walks_dropped;
            round_the_loop(first);
            variants(first, counts);
            // Two departures from one signal onto one stretch: the one by the wrong track says so.
            for (std::size_t i = first; i < in.routes.size(); ++i) {
                auto& r = in.routes[i];
                if (r.cls != RouteClass::departure || !r.wrong_track) continue;
                const bool twin = std::any_of(in.routes.begin() + static_cast<std::ptrdiff_t>(first), in.routes.end(), [&](const Route& o) {
                    return &o != &r && o.cls == RouteClass::departure && o.start == r.start && o.stretch == r.stretch && !o.wrong_track;
                });
                if (!twin) continue;
                const auto& track = in.stretches[ix(r.stretch)].tracks[r.stretch_track].name;
                r.name += " по " + track + " пути";
                r.key += " по " + track;
            }
            // Departures from one signal to one neighbour by several tracks the same way (three tracks,
            // two stretches to one station): each says its track.
            std::map<std::string, std::size_t> named;
            for (std::size_t i = first; i < in.routes.size(); ++i) ++named[in.routes[i].key];
            for (std::size_t i = first; i < in.routes.size(); ++i) {
                auto& r = in.routes[i];
                if (r.cls != RouteClass::departure || (r.stretch == StretchId::none && in.sections[ix(r.beyond)].access.empty())) continue;
                if (const auto it = named.find(r.key); it == named.end() || it->second < 2) continue;
                if (r.stretch == StretchId::none) { // by two tracks to one works (Немцово's switches 8 and 4)
                    const auto& by = in.sections[ix(r.sections.back())].name;
                    r.name += " по " + by;
                    r.key += " по " + by;
                    continue;
                }
                const auto& track = in.stretches[ix(r.stretch)].tracks[r.stretch_track].name;
                r.name += " по " + track + " пути";
                r.key += " по " + track;
            }
            for (std::size_t i = first; i < in.routes.size(); ++i) {
                const auto& r = in.routes[i];
                if (r.cls == RouteClass::reception) ++counts.receptions;
                else if (r.cls == RouteClass::departure) ++counts.departures;
                else ++counts.shunting;
                in.stations[si].routes.push_back(static_cast<RouteId>(i));
            }
            if (report) report->stations[si] = std::move(counts);
        }
        // A signal some train route starts from or comes to is an exit signal all the same.
        for (const auto& route : in.routes) {
            if (route.kind != RouteKind::train) continue;
            in.signals[ix(route.start)].inward = false;
            if (route.next_signal != SignalId::none) in.signals[ix(route.next_signal)].inward = false;
        }
        // The ways out past the entry signals stand after the table (infrastructure.hpp, Route::beyond_entry).
        for (auto& [ends, route] : beyond) in.routes.push_back(std::move(route));
        beyond.clear();
        // Routes still named alike (two signals of one station with one name in the route's data):
        // the first keeps its name, the others are numbered in the order found, the same on every start.
        std::map<std::string, std::uint32_t> alike;
        for (const auto& r : in.routes) ++alike[r.key];
        std::map<std::string, std::uint32_t> numbered;
        for (auto& r : in.routes) {
            if (alike[r.key] < 2) continue;
            const auto n = ++numbered[r.key];
            if (n == 1) continue;
            r.name += " (" + std::to_string(n) + ")";
            r.key += " №" + std::to_string(n);
        }
        std::set<std::string> keys;
        for (const auto& r : in.routes)
            if (!keys.insert(r.key).second) fail("two routes are named " + r.key);
    }
};

} // namespace

std::string find_routes(Infrastructure& infra, const RouteSearch& search, RouteSearchReport* report) {
    if (report) *report = {};
    Finder f{infra, search, report, {}, {}, {}, {}, {}, {}, 0};
    for (std::size_t i = 0; i < infra.signals.size(); ++i)
        f.signals_at.emplace(static_cast<std::uint64_t>(infra.signals[i].node) * 2 + (infra.signals[i].dir > 0 ? 1 : 0), static_cast<SignalId>(i));
    infra.routes.clear();
    infra.find_turns();
    f.signal_links();
    f.pairs();
    f.routes();
    return f.error;
}

} // namespace openrts::signalling
