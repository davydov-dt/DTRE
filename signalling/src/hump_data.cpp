// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The hump yards of a line (include/openrts/signalling/hump_data.hpp).

#include <openrts/signalling/hump_data.hpp>

#include <openrts/signalling/canonical.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <set>

namespace openrts::signalling {

namespace {

using core::json5::Value;
using ui::tr;
using ui::trf;

constexpr int most_switches = 24;           // of one way from a hump signal
constexpr std::size_t most_ways = 4000;     // of one hump signal
constexpr std::int64_t one_position = 60'000; // retarders nearer than this one after another are one position, mm

// "28" before "120", "28А" after "28": by the number, then by the letters.
[[nodiscard]] std::pair<int, std::string> number_order(const std::string& number) {
    int n = 0;
    const auto r = std::from_chars(number.data(), number.data() + number.size(), n);
    return {r.ec == std::errc{} ? n : 1'000'000, number};
}

[[nodiscard]] bool hump_name(const std::string_view name) {
    constexpr std::string_view letter = "Г";
    if (!name.starts_with(letter) || name.size() == letter.size()) return false;
    return std::all_of(name.begin() + static_cast<std::ptrdiff_t>(letter.size()), name.end(), [](const char c) { return c >= '0' && c <= '9'; });
}

[[nodiscard]] std::uint8_t lights_of(const std::string& lenses) {
    const auto has = [&](const std::string_view lens) { return lenses.find(lens) != std::string::npos; };
    std::uint8_t lights = 0;
    if (has("Ж")) lights |= Hump::slow;
    if (has("З")) lights |= Hump::fast;
    if (has("Ж") && has("З")) lights |= Hump::normal;
    if (has("Б")) lights |= Hump::back;
    return lights;
}

// One way of a rolling cut from a hump signal to a track.
struct Way {
    struct Step {
        std::uint32_t edge = no_edge;
        int dir = +1;
        SwitchSetting set; // the switch run over to come onto the edge; none: a joint
        bool facing = false;
    };
    std::vector<Step> steps;
    SectionId track = SectionId::none; // where it ends
};

struct Finder {
    const Infrastructure& in;
    StationId station;
    std::vector<Way> ways;
    std::vector<Way::Step> now;

    [[nodiscard]] bool yard_track(const SectionId id) const {
        return id != SectionId::none && in.at(id).kind == SectionKind::track && !in.at(id).track.empty() && in.at(id).station == station;
    }

    // On from node `node`, come to over `came`, running `dir`.
    void walk(const std::uint32_t node, int dir, const std::uint32_t came, const int switches) {
        if (ways.size() >= most_ways || switches > most_switches) return;
        const auto next = in.ways(node, dir, came);
        const auto sw = in.nodes[node].sw;
        for (const auto edge : next) {
            if (edge == no_edge) continue;
            if (std::any_of(now.begin(), now.end(), [&](const Way::Step& s) { return s.edge == edge; })) continue;
            Way::Step step{.edge = edge, .dir = dir, .set = {}, .facing = false};
            if (sw != SwitchId::none) {
                const auto& w = in.at(sw);
                step.facing = came == w.stem || edge != w.stem;
                step.set = {.sw = sw, .minus = (step.facing ? edge : came) == w.minus};
            }
            now.push_back(step);
            const auto sec = in.edges[edge].section;
            if (yard_track(sec)) ways.push_back({now, sec});
            else if (sec == SectionId::none || in.at(sec).station == station) walk(in.far_node(edge, dir), dir, edge, switches + (sw != SwitchId::none ? 1 : 0));
            now.pop_back();
        }
    }
};

template <class T> void add_once(std::vector<T>& list, const T& value) {
    if (std::find(list.begin(), list.end(), value) == list.end()) list.push_back(value);
}

} // namespace

bool parse_humps(const Value& value, std::map<std::string, HumpFile>& out, std::string& error) {
    const auto fail = [&](std::string what) {
        error = std::move(what);
        return false;
    };
    if (!value.is_object()) return fail("humps: not an object (" + value.where() + ")");
    for (const auto& [station, hump] : value.members) {
        const auto what = "humps: station \"" + station + "\"";
        if (!hump.is_object()) return fail(what + ": not an object (" + hump.where() + ")");
        HumpFile f;
        const auto texts = [&](const Value& v, std::vector<std::string>& list) {
            if (!v.is_array()) return false;
            for (const auto& item : v.items) {
                if (!item.is_string() || item.string.empty()) return false;
                add_once(list, item.string);
            }
            return true;
        };
        for (const auto& [key, v] : hump.members) {
            const auto bad = [&](const char* wanted) { return fail(what + ": " + key + " (" + v.where() + "): " + wanted); };
            if (key == "signals") {
                if (!texts(v, f.signals)) return bad("a list of signals' names");
            } else if (key == "tracks") {
                if (!texts(v, f.tracks)) return bad("a list of tracks' numbers");
            } else if (key == "head" || key == "gate") {
                if (!v.is_string() || v.string.empty()) return bad("a name");
                (key == "head" ? f.head : f.gate) = v.string;
            } else if (key == "pull_up") {
                if (!v.is_object()) return bad("a signal's name by a track's number");
                for (const auto& [track, signal] : v.members) {
                    if (!signal.is_string()) return bad("a signal's name by a track's number");
                    f.pull_up[track] = signal.string;
                }
            } else if (key == "force") {
                // One number for all, or by the position's number.
                const auto percent = [](const Value& n) { return n.is_number() && n.number >= 1.0 && n.number <= 100.0; };
                if (percent(v)) f.force = static_cast<std::int32_t>(std::lround(v.number));
                else if (v.is_object()) {
                    for (const auto& [position, n] : v.members) {
                        const auto [at, _] = number_order(position);
                        if (at < 1 || at > 9 || !percent(n)) return bad("1 to 100 % by the position's number");
                        f.force_at[at] = static_cast<std::int32_t>(std::lround(n.number));
                    }
                } else return bad("1 to 100 %");
            } else if (key == "held") {
                if (!v.is_boolean()) return bad("true or false");
                f.held = v.boolean;
            } else if (key == "exit") {
                if (!v.is_object()) return bad("km/h by the position's number");
                for (const auto& [position, n] : v.members) {
                    const auto [at, _] = number_order(position);
                    if (at < 1 || at > 9 || !n.is_number() || n.number < 1.0 || n.number > 60.0) return bad("1 to 60 km/h by the position's number");
                    f.exit[at] = static_cast<std::int32_t>(std::lround(n.number * 10.0));
                }
            } else if (key == "join") {
                if (!v.is_object()) return bad("an object");
                for (const auto& [name, n] : v.members) {
                    auto* const to = name == "most" ? &f.join.most : name == "limit" ? &f.join.limit : nullptr;
                    if (!to || !n.is_number() || n.number < 1.0 || n.number > 20.0) return bad("most, limit: 1 to 20 km/h");
                    *to = static_cast<std::int32_t>(std::lround(n.number * 10.0));
                }
                if (f.join.most > f.join.limit) return bad("most is no more than limit");
            } else if (key == "push") {
                if (!v.is_object()) return bad("an object");
                for (const auto& [name, n] : v.members) {
                    if (name == "even" && n.is_boolean()) {
                        f.push_even = n.boolean;
                        continue;
                    }
                    const std::size_t at = name == "slow" ? 0 : name == "normal" ? 1 : name == "fast" ? 2 : f.push.size();
                    if (at == f.push.size() || !n.is_number() || n.number < 1.0 || n.number > 25.0) return bad("slow, normal, fast: 1 to 25 km/h; even: true or false");
                    f.push[at] = static_cast<std::int32_t>(std::lround(n.number * 10.0));
                }
            } else if (key == "interval") {
                if (!v.is_number() || v.number < 1.0 || v.number > 30.0) return bad("1 to 30 seconds");
                f.interval = static_cast<std::int32_t>(std::lround(v.number * 10.0));
            } else if (key == "air") {
                if (!v.is_object()) return bad("an object");
                for (const auto& [name, n] : v.members) {
                    auto* const to = name == "starts" ? &f.air.starts : name == "full" ? &f.air.full : name == "closes" ? &f.air.closes
                                     : name == "lift" ? &f.air.lift : name == "refill" ? &f.air.refill : nullptr;
                    if (!to || !n.is_number() || n.number < 0.0 || n.number > 20.0) return bad("starts, full, closes, lift, refill in kg/cm²");
                    *to = static_cast<std::int32_t>(std::lround(n.number * 1000.0));
                }
                if (f.air.starts > f.air.full || f.air.closes > f.air.starts) return bad("closes, starts, full: each no more than the next");
            } else {
                return fail(what + ": \"" + key + "\" (" + v.where() + ") is not known (signals, head, gate, tracks, pull_up, force, held, exit, join, push, interval, air)");
            }
        }
        out[station] = std::move(f);
    }
    return true;
}

std::vector<Hump> derive_humps(const std::map<std::string, HumpFile>& files, const Infrastructure& in, const std::span<const RetarderPlace> retarders,
                               std::vector<std::string>* notes) {
    std::vector<Hump> out;
    const auto note = [&](std::string text) {
        if (notes) notes->push_back(std::move(text));
    };
    for (const auto& [name, file] : files) {
        const auto station = in.station(name);
        if (station == StationId::none) {
            note(trf("the hump of «%s»: there is no such station on this map", name.c_str()));
            continue;
        }
        // The hump signals.
        std::vector<SignalId> starts;
        if (file.signals.empty()) {
            for (std::size_t i = 0; i < in.signals.size(); ++i) {
                const auto& s = in.signals[i];
                if (s.station == station && s.kind == SignalKind::shunt && hump_name(s.name) && (lights_of(s.lenses) & Hump::normal) != 0)
                    starts.push_back(static_cast<SignalId>(i));
            }
        } else {
            for (const auto& signal : file.signals)
                if (const auto id = in.signal(name + ":" + signal); id != SignalId::none) starts.push_back(id);
                else note(trf("the hump of «%s»: there is no signal %s", name.c_str(), signal.c_str()));
        }
        if (starts.empty()) {
            note(trf("the hump of «%s»: no hump signal is found", name.c_str()));
            continue;
        }
        Hump hump;
        hump.station = station;
        hump.dir = in.at(starts.front()).dir;
        hump.air = file.air;
        hump.join = file.join;
        hump.push = file.push;
        hump.push_even = file.push_even;
        hump.interval = file.interval.value_or(hump.interval);
        std::erase_if(starts, [&](const SignalId id) { return in.at(id).dir != hump.dir; });

        // The ways on from each.
        std::vector<std::vector<Way>> ways;
        for (const auto id : starts) {
            Finder f{in, station, {}, {}};
            const auto& s = in.at(id);
            f.walk(s.node, s.dir, no_edge, 0);
            ways.push_back(std::move(f.ways));
        }
        // The head switch: how many tracks each facing switch has behind it, of those every signal leads to.
        const auto behind = [&](const SwitchId sw, const std::vector<Way>& list) {
            std::set<SectionId> tracks;
            for (const auto& w : list)
                if (std::any_of(w.steps.begin(), w.steps.end(), [&](const Way::Step& s) { return s.facing && s.set.sw == sw; })) tracks.insert(w.track);
            return tracks;
        };
        if (!file.head.empty()) {
            hump.head = in.sw(name + ":" + file.head);
            if (hump.head == SwitchId::none) note(trf("the hump of «%s»: there is no switch %s", name.c_str(), file.head.c_str()));
        }
        if (hump.head == SwitchId::none) {
            std::size_t most = 0, place = 0;
            for (const auto& w : ways.front())
                for (std::size_t k = 0; k < w.steps.size(); ++k) {
                    const auto& s = w.steps[k];
                    if (!s.facing || s.set.sw == SwitchId::none) continue;
                    std::size_t least = behind(s.set.sw, ways.front()).size();
                    for (const auto& list : ways) least = std::min(least, behind(s.set.sw, list).size());
                    if (least > most || (least == most && least > 0 && k < place)) {
                        most = least;
                        place = k;
                        hump.head = s.set.sw;
                    }
                }
            if (most < 2) hump.head = SwitchId::none;
        }
        if (hump.head == SwitchId::none) {
            note(trf("the hump of «%s»: no switch is found that parts the tracks behind the hump signals", name.c_str()));
            continue;
        }
        const auto head_at = [&](const Way& w) {
            return static_cast<std::size_t>(std::find_if(w.steps.begin(), w.steps.end(), [&](const Way::Step& s) { return s.facing && s.set.sw == hump.head; }) - w.steps.begin());
        };

        // The yard's tracks: the shortest way to each, from the head on.
        std::vector<const Way*> track_way;
        for (const auto& list : ways)
            for (const auto& w : list) {
                const auto at = head_at(w);
                if (at == w.steps.size()) continue;
                const auto& number = in.at(w.track).track;
                if (!file.tracks.empty() && std::find(file.tracks.begin(), file.tracks.end(), number) == file.tracks.end()) continue;
                const auto known = std::find_if(hump.tracks.begin(), hump.tracks.end(), [&](const Hump::Track& t) { return t.section == w.track; });
                Hump::Track t{.number = number, .section = w.track, .way = {}};
                for (std::size_t k = at; k < w.steps.size(); ++k)
                    if (w.steps[k].set.sw != SwitchId::none) t.way.push_back(w.steps[k].set);
                if (known == hump.tracks.end()) {
                    hump.tracks.push_back(std::move(t));
                    track_way.push_back(&w);
                } else if (t.way.size() < known->way.size()) {
                    track_way[static_cast<std::size_t>(known - hump.tracks.begin())] = &w;
                    *known = std::move(t);
                }
            }
        {
            std::vector<std::size_t> order(hump.tracks.size());
            for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
            std::sort(order.begin(), order.end(), [&](const auto a, const auto b) { return number_order(hump.tracks[a].number) < number_order(hump.tracks[b].number); });
            std::vector<Hump::Track> tracks;
            std::vector<const Way*> sorted;
            for (const auto i : order) {
                tracks.push_back(std::move(hump.tracks[i]));
                sorted.push_back(track_way[i]);
            }
            hump.tracks = std::move(tracks);
            track_way = std::move(sorted);
        }
        for (const auto& number : file.tracks)
            if (std::none_of(hump.tracks.begin(), hump.tracks.end(), [&](const Hump::Track& t) { return t.number == number; }))
                note(trf("the hump of «%s»: no way leads to track %s", name.c_str(), number.c_str()));

        // The approach tracks.
        const auto head_section = in.at(hump.head).section;
        for (std::size_t i = 0; i < starts.size(); ++i) {
            const Way* best = nullptr;
            for (const auto& w : ways[i])
                if (head_at(w) != w.steps.size() && (!best || head_at(w) < head_at(*best))) best = &w;
            if (!best) {
                note(trf("the hump of «%s»: signal %s does not lead to switch %s", name.c_str(), in.at(starts[i]).name.c_str(), in.at(hump.head).number.c_str()));
                continue;
            }
            const auto& s = in.at(starts[i]);
            Hump::Approach a;
            a.signal = starts[i];
            a.section = s.behind;
            a.lights = lights_of(s.lenses);
            if (a.section != SectionId::none) a.track = in.at(a.section).track;
            // A section that is no track of its own on the map («51П(2)», a piece of 51): the number it begins with.
            if (a.track.empty() && a.section != SectionId::none) {
                const auto& piece = in.at(a.section).name;
                a.track = piece.substr(0, piece.find_first_not_of("0123456789"));
            }
            if (a.track.empty()) a.track = s.name;
            for (std::size_t k = 0; k < head_at(*best); ++k) {
                const auto& step = best->steps[k];
                if (step.set.sw != SwitchId::none) a.way.push_back(step.set);
                if (const auto sec = in.edges[step.edge].section; sec != SectionId::none && sec != head_section) add_once(a.sections, sec);
            }
            // Back along the approach track, as far as no switch divides it: the signals on it.
            {
                auto node = s.node;
                int dir = -s.dir;
                std::uint32_t came = no_edge;
                for (int guard = 0; guard < 200; ++guard) {
                    const auto next = in.ways(node, dir, came);
                    if (next[0] == no_edge || next[1] != no_edge) break;
                    const auto edge = next[0];
                    const auto sec = in.edges[edge].section;
                    if (sec == SectionId::none || in.at(sec).kind != SectionKind::track || in.at(sec).station != station) break;
                    node = in.far_node(edge, dir);
                    came = edge;
                    for (const int way : {+1, -1})
                        if (const auto id = in.signal_at(node, way); id != SignalId::none) {
                            add_once(a.along, id);
                            // Running to the hump: the nearest one to it a train may stop at.
                            if (way * dir < 0 && a.pull_up == SignalId::none) a.pull_up = id;
                        }
                    if (in.nodes[node].sw != SwitchId::none) break;
                }
            }
            if (const auto it = file.pull_up.find(a.track); it != file.pull_up.end()) {
                a.pull_up = it->second.empty() ? SignalId::none : in.signal(name + ":" + it->second);
                if (a.pull_up == SignalId::none && !it->second.empty()) note(trf("the hump of «%s»: there is no signal %s", name.c_str(), it->second.c_str()));
            }
            hump.approaches.push_back(std::move(a));
        }
        if (hump.approaches.empty() || hump.tracks.empty()) continue;
        std::sort(hump.approaches.begin(), hump.approaches.end(), [](const Hump::Approach& a, const Hump::Approach& b) { return number_order(a.track) < number_order(b.track); });

        // The gate.
        if (!file.gate.empty()) {
            hump.gate = in.section(name + ":" + file.gate);
            if (hump.gate == SectionId::none) note(trf("the hump of «%s»: there is no section %s", name.c_str(), file.gate.c_str()));
        }
        if (hump.gate == SectionId::none) {
            // The last one before the head's that every approach runs over; with none, the head's own.
            hump.gate = head_section;
            const auto& first = hump.approaches.front().sections;
            for (auto it = first.rbegin(); it != first.rend(); ++it)
                if (std::all_of(hump.approaches.begin(), hump.approaches.end(),
                                [&](const Hump::Approach& a) { return std::find(a.sections.begin(), a.sections.end(), *it) != a.sections.end(); })) {
                    hump.gate = *it;
                    break;
                }
        }

        // What the ways run over is the hump console's; so is what lies past the tracks, to the first signals there.
        for (const auto& list : ways)
            for (const auto& w : list)
                for (const auto& s : w.steps) {
                    if (s.set.sw != SwitchId::none) {
                        add_once(hump.tree, s.set.sw);
                        add_once(hump.switches, s.set.sw);
                    }
                    if (const auto sec = in.edges[s.edge].section; sec != SectionId::none) add_once(hump.sections, sec);
                }
        {
            std::set<std::pair<std::uint32_t, int>> seen;
            const std::function<void(std::uint32_t, int, std::uint32_t, int)> on = [&](const std::uint32_t node, int dir, const std::uint32_t came, const int left) {
                if (left == 0 || !seen.insert({node, dir}).second) return;
                bool stop = false;
                for (const int way : {+1, -1})
                    if (const auto id = in.signal_at(node, way); id != SignalId::none && in.at(id).station == station) {
                        add_once(hump.signals, id);
                        stop = true;
                    }
                if (stop) return;
                if (const auto sw = in.nodes[node].sw; sw != SwitchId::none && in.at(sw).station == station) add_once(hump.switches, sw);
                for (const auto edge : in.ways(node, dir, came)) {
                    if (edge == no_edge) continue;
                    const auto sec = in.edges[edge].section;
                    if (sec == SectionId::none || in.at(sec).station != station) continue;
                    add_once(hump.sections, sec);
                    on(in.far_node(edge, dir), dir, edge, left - 1);
                }
            };
            std::set<SectionId> ends;
            for (const auto& list : ways)
                for (const auto& w : list) {
                    if (!ends.insert(w.track).second) continue;
                    const auto& last = w.steps.back();
                    // Along the whole of the track first: a joint in the middle of it is no end.
                    on(in.far_node(last.edge, last.dir), last.dir, last.edge, 64);
                }
        }
        for (const auto& a : hump.approaches) add_once(hump.signals, a.signal);
        // The signals among the switches.
        for (std::size_t i = 0; i < in.signals.size(); ++i) {
            const auto id = static_cast<SignalId>(i);
            const auto& s = in.signals[i];
            if (s.station != station) continue;
            const auto mine = [&](const SectionId sec) {
                return sec != SectionId::none && std::find(hump.sections.begin(), hump.sections.end(), sec) != hump.sections.end();
            };
            if (mine(s.ahead) && mine(s.behind)) add_once(hump.signals, id);
        }
        std::sort(hump.switches.begin(), hump.switches.end());
        std::sort(hump.tree.begin(), hump.tree.end());
        std::sort(hump.signals.begin(), hump.signals.end());
        std::sort(hump.sections.begin(), hump.sections.end());

        // The retarders' positions, down each way: from the first approach's signal to the head, then to the track.
        struct Found {
            std::set<std::uint32_t> ids;
            std::uint32_t edge = no_edge;
            std::uint8_t position = 1;
            bool rest = false;
            std::set<std::uint16_t> tracks;
        };
        std::vector<Found> found;
        for (std::size_t t = 0; t < hump.tracks.size(); ++t) {
            for (const auto& list : ways) {
                // The way from this signal to the track, over the same switches past the head.
                const Way* way = nullptr;
                for (const auto& w : list)
                    if (w.track == hump.tracks[t].section && head_at(w) != w.steps.size() && (!way || w.steps.size() < way->steps.size())) way = &w;
                if (!way) continue;
                // The whole of the track: a joint in the middle of it is no end.
                auto steps = way->steps;
                std::int64_t track_from = 0, track_length = in.edges[steps.back().edge].length_mm;
                for (std::size_t k = 0; k + 1 < steps.size(); ++k) track_from += in.edges[steps[k].edge].length_mm;
                for (int guard = 0; guard < 64; ++guard) {
                    const auto from = steps.back();
                    int dir = from.dir;
                    const auto next = in.ways(in.far_node(from.edge, dir), dir, from.edge);
                    if (next[0] == no_edge || next[1] != no_edge || in.edges[next[0]].section != way->track) break;
                    steps.push_back({.edge = next[0], .dir = dir, .set = {}, .facing = false});
                    track_length += in.edges[next[0]].length_mm;
                }
                std::int64_t along = 0, last = 0;
                std::uint8_t position = 0;
                bool divided = true; // a switch since the last retarder
                Found* group = nullptr;
                for (const auto& s : steps) {
                    if (s.set.sw != SwitchId::none) divided = true;
                    const auto length = in.edges[s.edge].length_mm;
                    struct Here {
                        std::int64_t at;
                        std::uint32_t id;
                        bool rest;
                    };
                    std::vector<Here> here;
                    for (std::size_t i = 0; i < retarders.size(); ++i) {
                        const auto& r = retarders[i];
                        if (r.edge != s.edge || (i > 0 && retarders[i - 1].id == r.id)) continue; // by its first point
                        const auto at = s.dir > 0 ? r.at_mm : length - r.at_mm;
                        here.push_back({along + at, r.id, (along + at - track_from) * 2 > track_length});
                    }
                    std::sort(here.begin(), here.end(), [](const Here& a, const Here& b) { return std::tie(a.at, a.id) < std::tie(b.at, b.id); });
                    for (const auto& [at, id, rest] : here) {
                        if (divided || at - last > one_position || (group && group->rest != rest)) {
                            ++position;
                            const auto it = std::find_if(found.begin(), found.end(), [&, id = id](const Found& f) { return f.ids.contains(id); });
                            if (it == found.end()) {
                                found.push_back({});
                                group = &found.back();
                            } else {
                                group = &*it;
                            }
                            group->position = std::max(group->position, position);
                            group->edge = s.edge;
                            group->rest = rest;
                        }
                        group->ids.insert(id);
                        group->tracks.insert(static_cast<std::uint16_t>(t));
                        divided = false;
                        last = at;
                    }
                    along += length;
                }
            }
        }
        for (const auto& f : found) {
            Hump::Brake b;
            b.position = f.position;
            b.retarders.assign(f.ids.begin(), f.ids.end());
            b.section = in.edges[f.edge].section;
            b.tracks.assign(f.tracks.begin(), f.tracks.end());
            b.force = file.force.value_or(100);
            if (const auto it = file.force_at.find(f.position); it != file.force_at.end()) b.force = it->second;
            b.held = file.held.value_or(true);
            b.rest = f.rest;
            if (const auto it = file.exit.find(f.position); it != file.exit.end()) b.exit = it->second;
            hump.brakes.push_back(std::move(b));
        }
        if (hump.air.lift == 0) {
            std::size_t count = 0;
            for (const auto& b : hump.brakes)
                if (!b.rest) count += b.retarders.size();
            if (count > 0) hump.air.lift = std::max(1, 1000 / static_cast<std::int32_t>(count));
        }
        std::sort(hump.brakes.begin(), hump.brakes.end(), [](const Hump::Brake& a, const Hump::Brake& b) { return std::tie(a.position, a.tracks) < std::tie(b.position, b.tracks); });
        out.push_back(std::move(hump));
    }
    return out;
}

} // namespace openrts::signalling
