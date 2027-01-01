// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The trainer's line and a timetable (include/openrts/signalling/sim/timetable_line.hpp).

#include <openrts/signalling/sim/timetable_line.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cstdlib>
#include <set>

namespace openrts::signalling::sim {

using ui::tr;
using ui::trf;
namespace tt = openrts::timetables;

namespace {

constexpr std::int32_t steep_ppm = 25000;          // a grade past this is the data's, not the line's
constexpr std::int32_t short_track_mm = 100000;    // a station track shorter than this holds no train
constexpr std::int32_t before_departure_s = 300;   // a train that starts at a station stands there so long before
constexpr std::int32_t end_dwell_s = 120;          // a train that ends its run stands so long before it is taken off

// A main track by its number: Roman («I», «II», «IА»).
bool main_track(const std::string& number) {
    return !number.empty() && (number[0] == 'I' || number[0] == 'V' || number[0] == 'X');
}

// The stretch between two stations (none: they have none).
StretchId between(const Infrastructure& in, const StationId a, const StationId b) {
    for (std::size_t i = 0; i < in.stretches.size(); ++i) {
        const auto& s = in.stretches[i];
        if ((s.a == a && s.b == b) || (s.a == b && s.b == a)) return static_cast<StretchId>(i);
    }
    return StretchId::none;
}

// The stretch a line ends with on the side a train of `dir` comes from, and the station it leads to.
StretchId end_stretch(const Infrastructure& in, const int dir, StationId* first = nullptr) {
    for (std::size_t i = 0; i < in.stretches.size(); ++i) {
        const auto& s = in.stretches[i];
        if ((dir > 0 ? s.a : s.b) != StationId::none) continue;
        const auto to = dir > 0 ? s.b : s.a;
        if (to == StationId::none) continue;
        for (const auto& track : s.tracks)
            if (track.normal_dir == dir && !track.sections.empty()) {
                if (first) *first = to;
                return static_cast<StretchId>(i);
            }
    }
    return StretchId::none;
}

// The edge a walk takes on from a node: the only one, or at a facing switch its plus way (a trap switch's: past its dead end).
std::uint32_t straight_on(const Infrastructure& in, const std::uint32_t node, const int dir) {
    const auto* out = in.out(node, dir);
    if (out[1] == no_edge) return out[0];
    if (out[0] == no_edge) return out[1];
    const auto sw = in.nodes[node].sw;
    if (sw == SwitchId::none) return out[0];
    const auto way = in.at(sw).trap ? in.at(sw).minus : in.at(sw).plus;
    return way == out[1] ? out[1] : out[0];
}

std::int64_t section_length(const Infrastructure& in, const SectionId id) {
    std::int64_t mm = 0;
    for (const auto e : in.at(id).edges) mm += in.edges[e].length_mm;
    return mm;
}

// Names in a line: the first eight, then how many more.
std::string listed(const std::vector<std::string>& names) {
    std::string out;
    for (std::size_t i = 0; i < names.size() && i < 8; ++i) out += (i ? ", " : "") + names[i];
    if (names.size() > 8) out += trf(" and %d more", static_cast<int>(names.size() - 8));
    return out;
}

// A stretch's track for a direction: the one that runs that way, else any.
const StretchTrack* track_for(const Stretch& stretch, const int dir) {
    for (const auto& t : stretch.tracks)
        if (t.normal_dir == dir && !t.sections.empty()) return &t;
    for (const auto& t : stretch.tracks)
        if (!t.sections.empty()) return &t;
    return nullptr;
}

} // namespace

const char* area_word(const DataIssue::Area area) noexcept {
    switch (area) {
    case DataIssue::Area::speed: return tr("speeds");
    case DataIssue::Area::grade: return tr("grades");
    case DataIssue::Area::station: return tr("stations");
    case DataIssue::Area::timetable: return tr("timetable");
    }
    return "";
}

StretchPath stretch_path(const Line& line, const StretchId id, const int dir, const std::uint8_t kind) {
    StretchPath out;
    const auto& in = *line.infra;
    if (id == StretchId::none) return out;
    const auto& stretch = in.at(id);
    const auto* track = track_for(stretch, dir);
    if (!track) return out;
    // The track's edges from its even end to its odd one, then the way the train runs.
    std::vector<std::uint32_t> edges;
    for (const auto section : track->sections)
        for (const auto e : in.at(section).edges) edges.push_back(e);
    if (edges.empty()) return out;
    std::stable_sort(edges.begin(), edges.end(), [&](const std::uint32_t x, const std::uint32_t y) { return in.nodes[in.edges[x].a].at_mm < in.nodes[in.edges[y].a].at_mm; });
    if (dir < 0) std::reverse(edges.begin(), edges.end());
    const StationId from = dir > 0 ? stretch.a : stretch.b, to = dir > 0 ? stretch.b : stretch.a;
    // Into the station behind, back to its axis; into the one ahead, on to its axis.
    std::vector<std::uint32_t> behind, ahead;
    const auto passed = [&](const std::uint32_t node, const StationId station, const bool going) {
        const auto axis = in.at(station).at_mm, at = in.nodes[node].at_mm;
        return (dir > 0) == going ? at >= axis : at <= axis;
    };
    bool from_reached = from == StationId::none, to_reached = to == StationId::none;
    if (from != StationId::none) {
        std::uint32_t node = in.far_node(edges.front(), -dir);
        for (int steps = 0; steps < 300 && !passed(node, from, false); ++steps) {
            const auto e = straight_on(in, node, -dir);
            if (e == no_edge) break;
            behind.push_back(e);
            node = in.far_node(e, -dir);
        }
        from_reached = passed(node, from, false);
    }
    if (to != StationId::none) {
        std::uint32_t node = in.far_node(edges.back(), dir);
        for (int steps = 0; steps < 300 && !passed(node, to, true); ++steps) {
            const auto e = straight_on(in, node, dir);
            if (e == no_edge) break;
            ahead.push_back(e);
            node = in.far_node(e, dir);
        }
        to_reached = passed(node, to, true);
    }
    std::vector<std::uint32_t> way(behind.rbegin(), behind.rend());
    way.insert(way.end(), edges.begin(), edges.end());
    way.insert(way.end(), ahead.begin(), ahead.end());

    const LineProfile* profile = line.profile && !line.profile->empty() ? line.profile.get() : nullptr;
    // Where an axis lies on the edge it is in, from the edge's near end the way the train runs.
    const auto axis_on = [&](const std::uint32_t e, const StationId station) {
        const std::int64_t a = in.nodes[in.edges[e].a].at_mm, b = in.nodes[in.edges[e].b].at_mm, len = in.edges[e].length_mm;
        const std::int64_t axis = std::clamp(in.at(station).at_mm, std::min(a, b), std::max(a, b));
        const std::int64_t along = b != a ? (axis - a) * len / (b - a) : 0; // from the edge's a
        return dir > 0 ? along : len - along;
    };
    std::int64_t at = 0;
    out.from_mm = 0;
    for (std::size_t i = 0; i < way.size(); ++i) {
        const auto e = way[i];
        const std::int64_t len = in.edges[e].length_mm;
        if (i == 0 && from != StationId::none && from_reached) out.from_mm = axis_on(e, from);
        if (i + 1 == way.size()) out.to_mm = to != StationId::none && to_reached ? at + axis_on(e, to) : at + len;
        if (profile && e < profile->edges.size()) {
            profile->limits_ahead(e, dir > 0 ? 0 : len, static_cast<std::int32_t>(len), dir, kind,
                                  [&](const std::int64_t away, const std::int32_t limit) { out.path.limits.push_back({at + away, limit}); });
            const auto& grades = profile->edges[e].grades;
            if (dir > 0) {
                for (const auto& g : grades) out.path.grades.push_back({at + g.at_mm, g.value});
            } else {
                for (std::size_t k = grades.size(); k-- > 0;) {
                    const std::int64_t end = k + 1 < grades.size() ? grades[k + 1].at_mm : len;
                    out.path.grades.push_back({at + len - end, -grades[k].value});
                }
            }
        }
        at += len;
    }
    out.path.length_mm = at;
    // In order, no two neighbours alike.
    const auto tidy = [](auto& list, const auto value) {
        std::stable_sort(list.begin(), list.end(), [](const auto& x, const auto& y) { return x.at_mm < y.at_mm; });
        std::size_t kept = 0;
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (kept > 0 && value(list[kept - 1]) == value(list[i])) continue;
            list[kept++] = list[i];
        }
        list.resize(kept);
    };
    tidy(out.path.limits, [](const tt::PathProfile::Limit& l) { return l.mm_s; });
    tidy(out.path.grades, [](const tt::PathProfile::Grade& g) { return g.ppm; });
    if (out.to_mm <= out.from_mm) out.to_mm = out.path.length_mm;
    out.whole = from_reached && to_reached;
    return out;
}

tt::LineModel line_model(const Line& line, std::vector<DataIssue>* issues) {
    tt::LineModel model;
    model.name = line.name;
    const auto& in = *line.infra;
    const auto add = [&](const DataIssue::Area area, const bool serious, std::string where, std::string text) {
        if (issues) issues->push_back({area, serious, std::move(where), std::move(text)});
    };
    const bool profiled = line.profile && !line.profile->empty();
    if (!profiled)
        add(DataIssue::Area::speed, false, {},
            tr("the line has no speed limits and no grades of its own: the running times are counted from each train's greatest speed on the level"));
    const bool platforms_known = std::any_of(line.stations.begin(), line.stations.end(), [](const StationView& v) { return !v.platforms.empty(); });
    for (std::size_t i = 0; i < in.stations.size(); ++i) {
        const auto& station = in.stations[i];
        tt::LineStation s;
        s.name = station.name;
        s.at_mm = station.at_mm;
        std::vector<std::string> no_signal, shorts, dark;
        for (const auto& track : station.tracks) {
            s.tracks.push_back(track.number);
            if (main_track(track.number)) s.main_tracks.push_back(track.number);
            const auto& section = in.at(track.section);
            // Its useful length is from one exit signal to the other: a track with none at an end has none.
            bool odd_signal = false, even_signal = false;
            for (const auto e : section.edges) {
                odd_signal = odd_signal || in.signal_at(in.edges[e].b, +1) != SignalId::none;
                even_signal = even_signal || in.signal_at(in.edges[e].a, -1) != SignalId::none;
            }
            if (!odd_signal && !even_signal) no_signal.push_back(track.number);
            if (section_length(in, track.section) < short_track_mm) shorts.push_back(track.number);
        }
        s.platform = i < line.stations.size() && !line.stations[i].platforms.empty();
        for (const auto sig : station.signals)
            if (in.at(sig).kind == SignalKind::block && in.at(sig).stretch == StretchId::none) dark.push_back(in.at(sig).name);
        if (!dark.empty())
            add(DataIssue::Area::station, false, station.name,
                trf("station %s, signals %s: block signals inside the station's borders, of no stretch: they are never lit, the trains run past them",
                    station.name.c_str(), listed(dark).c_str()));
        // A block post: the trains pass it, none stops there.
        const bool post = station.block_post();
        if (station.tracks.empty() && !post)
            add(DataIssue::Area::station, true, station.name, trf("station %s has no track with a number: a train cannot be put there or stop there", station.name.c_str()));
        if (!no_signal.empty())
            add(DataIssue::Area::station, false, station.name,
                trf("station %s: %d of %d tracks have no exit signal at either end, their useful length is not known: %s", station.name.c_str(),
                    static_cast<int>(no_signal.size()), static_cast<int>(station.tracks.size()), listed(no_signal).c_str()));
        if (!shorts.empty())
            add(DataIssue::Area::station, false, station.name, trf("station %s, tracks %s: shorter than 100 m", station.name.c_str(), listed(shorts).c_str()));
        if (platforms_known && !s.platform && !post)
            add(DataIssue::Area::station, false, station.name,
                trf("station %s has no platform: a made timetable's passenger and suburban trains do not stop there", station.name.c_str()));
        model.stations.push_back(std::move(s));
    }
    for (const int dir : {+1, -1})
        if (end_stretch(in, dir) == StretchId::none)
            add(DataIssue::Area::station, false, {},
                dir > 0 ? tr("the line has no open end for the odd trains to come from: they start at their first station")
                        : tr("the line has no open end for the even trains to come from: they start at their first station"));

    for (std::size_t i = 0; i + 1 < in.stations.size(); ++i) {
        tt::LineStretch s;
        const auto id = between(in, static_cast<StationId>(i), static_cast<StationId>(i + 1));
        const std::string name = in.stations[i].name + " — " + in.stations[i + 1].name;
        if (id == StretchId::none) {
            add(DataIssue::Area::station, false, name, trf("%s: no stretch lies between the two stations (their areas touch), there are no running times", name.c_str()));
            model.stretches.push_back(s);
            continue;
        }
        const auto& stretch = in.at(id);
        s.tracks = stretch.tracks.size() >= 2 || (stretch.tracks.size() == 1 && stretch.tracks[0].one_way) ? 2 : 1;
        // The odd way is from the stretch's a to its b; the model's is from station i to station i + 1.
        const bool along = stretch.a == static_cast<StationId>(i);
        bool no_limit = false, no_grade = false, not_whole = false;
        std::int32_t steepest = 0;
        for (std::size_t c = 0; c < 3; ++c) {
            const auto category = static_cast<tt::Category>(c);
            for (const int way : {0, 1}) {
                const int dir = (way == 0) == along ? +1 : -1;
                tt::RunNorm& norm = s.norms[c][static_cast<std::size_t>(way)];
                // The line's own norm first.
                if (const auto own = line.run_norm(id, static_cast<std::uint8_t>(c), static_cast<std::int8_t>(dir), false, false); own != 0) {
                    norm.run_s = static_cast<std::int32_t>(own);
                    norm.start_s = static_cast<std::int32_t>(line.run_norm(id, static_cast<std::uint8_t>(c), static_cast<std::int8_t>(dir), true, false) - own);
                    norm.stop_s = static_cast<std::int32_t>(line.run_norm(id, static_cast<std::uint8_t>(c), static_cast<std::int8_t>(dir), false, true) - own);
                    continue;
                }
                const auto path = stretch_path(line, id, dir, static_cast<std::uint8_t>(c));
                if (path.path.length_mm <= 0) continue;
                norm = tt::run_norm(path.path, tt::dynamics_of(category), path.from_mm, path.to_mm, tt::usual_length_m(category) * 1000);
                // A running time is whole minutes, upwards, as a timetable's are: the rest is the train's reserve.
                if (norm.run_s > 0) norm.run_s = (norm.run_s + 59) / 60 * 60;
                const auto sum = path.path.summary(path.from_mm, path.to_mm);
                if (profiled) {
                    no_limit = no_limit || sum.most_mm_s == 0;
                    no_grade = no_grade || path.path.grades.empty();
                    not_whole = not_whole || !path.whole;
                    steepest = std::max({steepest, sum.rise_ppm, -sum.fall_ppm});
                    if (norm.run_s == 0)
                        add(DataIssue::Area::grade, true, name,
                            trf("%s: a %s train of the usual make does not get over the rise of %.1f per mille %s", name.c_str(),
                                c == 0 ? tr("passenger") : c == 1 ? tr("freight") : tr("suburban"), sum.rise_ppm / 1000.0,
                                way == 0 ? tr("the odd way") : tr("the even way")));
                }
            }
        }
        if (no_limit)
            add(DataIssue::Area::speed, false, name,
                trf("%s: no speed post and no speed limit of the route applies there, the trains run at their own greatest speed", name.c_str()));
        if (no_grade) add(DataIssue::Area::grade, false, name, trf("%s: the track has no heights there, it is counted as level", name.c_str()));
        if (steepest > steep_ppm)
            add(DataIssue::Area::grade, false, name, trf("%s: a grade of %.1f per mille: the track's heights there are worth a look", name.c_str(), steepest / 1000.0));
        if (not_whole)
            add(DataIssue::Area::station, false, name,
                trf("%s: the straight way through a station's switches does not reach its axis, the running time is of the stretch alone", name.c_str()));
        model.stretches.push_back(s);
    }
    return model;
}

std::vector<StretchNorms> running_of(const Line& line, const tt::LineModel& model) {
    const auto& in = *line.infra;
    std::vector<StretchNorms> out(in.stretches.size());
    for (std::size_t i = 0; i + 1 < in.stations.size() && i < model.stretches.size(); ++i) {
        const auto id = between(in, static_cast<StationId>(i), static_cast<StationId>(i + 1));
        if (id == StretchId::none) continue;
        const bool along = in.at(id).a == static_cast<StationId>(i);
        for (std::size_t c = 0; c < tt::category_count && c < out[ix(id)].size(); ++c) {
            const auto& odd = model.stretches[i].norms[c][along ? 0 : 1];
            const auto& even = model.stretches[i].norms[c][along ? 1 : 0];
            RunNorm& norm = out[ix(id)][c];
            norm.run_s = {static_cast<std::uint32_t>(std::max(0, odd.run_s)), static_cast<std::uint32_t>(std::max(0, even.run_s))};
            norm.start_s = static_cast<std::uint32_t>(std::max({0, odd.start_s, even.start_s}));
            norm.stop_s = static_cast<std::uint32_t>(std::max({0, odd.stop_s, even.stop_s}));
        }
    }
    return out;
}

PlanResult plan_of(const Line& line, const tt::LineModel& model, const tt::Train& train, const std::int64_t start_s) {
    PlanResult out;
    const auto& in = *line.infra;
    const char* n = train.number.c_str();
    // Its calls at the line's stations.
    std::vector<const tt::Call*> calls;
    for (const auto& call : train.calls)
        if (model.index(call.station) >= 0 && call.first_s() >= 0) calls.push_back(&call);
    if (calls.empty()) {
        out.why = trf("train %s is at no station of this line", n);
        return out;
    }
    int dir = train.direction;
    if (dir == 0)
        for (std::size_t i = 1; i < calls.size() && dir == 0; ++i) {
            const int a = model.index(calls[0]->station), b = model.index(calls[i]->station);
            if (a != b) dir = b > a ? +1 : -1;
        }
    if (dir == 0) dir = tt::parity_of_number(train.number);
    if (dir == 0) {
        out.why = trf("train %s: nothing tells which way it runs", n);
        return out;
    }
    const auto rel = [&](const std::int32_t clock) { return static_cast<std::int64_t>(clock) - start_s; };
    const tt::Call& first = *calls.front();
    if (rel(first.last_s()) < 0) {
        out.why = trf("train %s leaves %s at %s, before the session starts", n, first.station.c_str(), tt::clock_text(first.last_s()).c_str());
        return out;
    }
    const tt::Category category = train.kind();
    TrainPlan plan;
    plan.number = train.number;
    plan.kind = static_cast<std::uint8_t>(category);
    plan.dir = static_cast<std::int8_t>(dir);
    plan.length_m = std::clamp(tt::usual_length_m(category, train.composition), 10, 2000);
    plan.speed_kmh = std::clamp(tt::kmh_of_mm_s(tt::dynamics_of(category, train.composition).vmax_mm_s), 5, 200);
    plan.mass_t = train.composition.mass_t;
    plan.power_kw = train.composition.power_kw;
    if (train.composition.cars > 0 && category != tt::Category::suburban) plan.cars = std::min(train.composition.cars, 200);
    for (std::size_t i = 0; i < calls.size(); ++i) {
        const tt::Call& call = *calls[i];
        TrainPlan::Stop s;
        s.station = call.station;
        if (!call.stops()) {
            s.pass = true;
            s.dwell_s = 0;
            s.depart_s = static_cast<std::int32_t>(std::max<std::int64_t>(0, rel(call.departure_s)));
        } else {
            const std::int32_t given = call.arrival_s >= 0 && call.departure_s >= 0 ? call.departure_s - call.arrival_s : 0;
            s.dwell_s = static_cast<std::uint32_t>(std::max(0, call.min_dwell_s > 0 ? call.min_dwell_s : std::min(given, 60)));
            if (call.arrival_s >= 0) s.arrive_s = static_cast<std::int32_t>(std::max<std::int64_t>(0, rel(call.arrival_s)));
            if (call.departure_s >= 0) s.depart_s = static_cast<std::int32_t>(std::max<std::int64_t>(0, rel(call.departure_s)));
            s.technical = call.kind == tt::CallKind::technical;
            // The station its run ends at: it stands a while and is taken off the line.
            if (i + 1 == calls.size() && i > 0 && call.departure_s < 0) {
                s.end = true;
                s.dwell_s = static_cast<std::uint32_t>(std::max<std::int32_t>(end_dwell_s, call.min_dwell_s));
            }
        }
        plan.stops.push_back(std::move(s));
    }

    // Where it comes from.
    const int at = model.index(first.station);
    const bool starts_there = first.stops() && first.arrival_s < 0;
    StationId end_station = StationId::none;
    const auto end = end_stretch(in, dir, &end_station);
    const bool from_end = !starts_there && end != StretchId::none && end_station == static_cast<StationId>(at);
    if (from_end) {
        // From the line's end, in time to be at its first station by its timetable: the simulator puts it
        // on the end stretch at 40 km/h (simulator.cpp, place).
        const auto path = stretch_path(line, end, dir, plan.kind);
        const auto dynamics = tt::dynamics_of(category, train.composition);
        tt::Run run;
        run.from_mm = 0;
        run.to_mm = path.to_mm;
        run.length_mm = plan.length_m * 1000;
        run.to_stop = first.stops();
        run.entry_mm_s = std::min(dynamics.vmax_mm_s, tt::mm_s_of_kmh(40));
        const auto approach = tt::run(path.path, dynamics, run);
        const std::int64_t comes = rel(first.first_s()) - (approach.stalled ? 0 : approach.seconds());
        plan.at_s = static_cast<std::uint32_t>(std::max<std::int64_t>(0, comes));
    } else {
        // On a track of its first station, before it leaves.
        const auto& station = in.stations[static_cast<std::size_t>(at)];
        const auto& platforms = static_cast<std::size_t>(at) < line.stations.size() ? line.stations[static_cast<std::size_t>(at)].platforms : std::vector<std::string>{};
        const bool people = category == tt::Category::passenger || category == tt::Category::suburban;
        const Track* best = nullptr;
        int best_score = -1;
        for (const auto& track : station.tracks) {
            const auto& section = in.at(track.section);
            // A track trains of its way are received on (there it stands for its timetable) and leave by a signal.
            bool received = false, leaves = false;
            for (const auto id : station.routes) {
                const auto& r = in.at(id);
                if (r.kind != RouteKind::train || r.dir != dir || r.end_dir() != dir) continue;
                if (r.cls != RouteClass::departure && r.destination == track.section) received = true;
                if (r.cls == RouteClass::departure && in.at(r.start).behind == track.section) leaves = true;
            }
            if (!received || !leaves) continue;
            int score = 0;
            if (!first.track.empty()) score = track.number == first.track ? 100 : 0;
            if (section_length(in, track.section) >= static_cast<std::int64_t>(plan.length_m) * 1000 + 30000) score += 8;
            if (!main_track(track.number)) score += 4;
            if (people && std::find(platforms.begin(), platforms.end(), track.number) != platforms.end()) score += 2;
            if (score > best_score) {
                best = &track;
                best_score = score;
            }
        }
        if (!best) {
            out.why = trf("train %s: station %s has no track it could leave from", n, first.station.c_str());
            return out;
        }
        plan.where = in.at(best->section).key;
        const std::int64_t leaves = rel(first.last_s());
        plan.at_s = static_cast<std::uint32_t>(std::max<std::int64_t>(0, leaves - before_departure_s));
        // It stands there until its time, whatever its first call was.
        auto& s = plan.stops.front();
        s.pass = false;
        s.arrive_s = -1;
        s.depart_s = static_cast<std::int32_t>(leaves);
        s.dwell_s = 0;
        s.end = false;
    }
    out.plan = std::move(plan);
    return out;
}

std::vector<TrainPlan> plans_of(const Line& line, const tt::LineModel& model, const tt::Timetable& timetable, const std::int64_t start_s,
                                std::vector<std::string>* notes) {
    std::vector<TrainPlan> out;
    std::set<std::string> numbers;
    for (const auto& train : timetable.trains) {
        if (!numbers.insert(train.number).second) continue;
        auto made = plan_of(line, model, train, start_s);
        if (made.plan) out.push_back(std::move(*made.plan));
        else if (notes) notes->push_back(std::move(made.why));
    }
    std::stable_sort(out.begin(), out.end(), [](const TrainPlan& a, const TrainPlan& b) { return a.at_s < b.at_s; });
    return out;
}

} // namespace openrts::signalling::sim
