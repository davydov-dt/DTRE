// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A timetable against a line (include/openrts/timetables/analysis.hpp): the threads, their
// conflicts, a late train's forecast, a timetable made from the running times.

#include <openrts/timetables/analysis.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <set>
#include <tuple>

namespace openrts::timetables {

using ui::tr;
using ui::trf;

namespace {

constexpr std::int32_t fast_slack_s = 30; // a thread this much under the running time is still no conflict

std::int32_t round_up(const std::int32_t seconds, const std::int32_t to) {
    if (to <= 1) return seconds;
    return (seconds + to - 1) / to * to;
}

// A train on a stretch between two neighbouring stations.
struct OnStretch {
    std::size_t train = 0;
    int stretch = 0; // the lower station's index
    int dir = +1;
    std::int32_t enters = 0, leaves = 0;
};

} // namespace

int LineModel::index(const std::string_view station) const noexcept {
    for (std::size_t i = 0; i < stations.size(); ++i)
        if (stations[i].name == station) return static_cast<int>(i);
    return -1;
}

std::int32_t LineModel::run_s(const int from, const int to, const Category category, const bool from_stop, const bool to_stop) const noexcept {
    if (from < 0 || to < 0 || from == to || from >= static_cast<int>(stations.size()) || to >= static_cast<int>(stations.size())) return 0;
    const int way = to > from ? 0 : 1;
    const auto c = static_cast<std::size_t>(category) < category_count ? static_cast<std::size_t>(category) : category_count - 1;
    std::int32_t total = 0;
    const int lo = std::min(from, to), hi = std::max(from, to);
    for (int i = lo; i < hi; ++i) {
        if (static_cast<std::size_t>(i) >= stretches.size()) return 0;
        const RunNorm& norm = stretches[static_cast<std::size_t>(i)].norms[c][static_cast<std::size_t>(way)];
        if (norm.run_s == 0) return 0;
        total += norm.run_s;
        // The stretch it starts on and the one it stops on.
        const bool first = way == 0 ? i == lo : i == hi - 1;
        const bool last = way == 0 ? i == hi - 1 : i == lo;
        if (first && from_stop) total += norm.start_s;
        if (last && to_stop) total += norm.stop_s;
    }
    return total;
}

std::vector<std::string> LineModel::station_names() const {
    std::vector<std::string> names;
    for (const auto& s : stations) names.push_back(s.name);
    return names;
}

std::vector<ThreadPoint> thread_of(const Train& train, const LineModel& line) {
    std::vector<ThreadPoint> named;
    for (const auto& call : train.calls) {
        const int at = line.index(call.station);
        if (at < 0 || call.first_s() < 0) continue;
        if (!named.empty() && named.back().station == at) continue;
        ThreadPoint p;
        p.station = at;
        p.stops = call.stops();
        p.arrival_s = call.stops() ? call.arrival_s : -1;
        p.departure_s = call.departure_s;
        // A stop with one time: it is there at that time.
        if (call.stops() && p.arrival_s < 0) p.arrival_s = call.departure_s;
        if (call.stops() && p.departure_s < 0) p.departure_s = call.arrival_s;
        p.named = true;
        p.track = call.track;
        named.push_back(std::move(p));
    }
    std::vector<ThreadPoint> out;
    for (std::size_t i = 0; i < named.size(); ++i) {
        if (i > 0) {
            const auto& a = named[i - 1];
            const auto& b = named[i];
            const int step = b.station > a.station ? +1 : -1;
            const std::int64_t whole = std::llabs(line.stations[static_cast<std::size_t>(b.station)].at_mm - line.stations[static_cast<std::size_t>(a.station)].at_mm);
            const std::int32_t left = a.departure_s, came = b.stops ? b.arrival_s : b.departure_s;
            for (int k = a.station + step; k != b.station; k += step) {
                const std::int64_t part = std::llabs(line.stations[static_cast<std::size_t>(k)].at_mm - line.stations[static_cast<std::size_t>(a.station)].at_mm);
                ThreadPoint p;
                p.station = k;
                p.departure_s = whole > 0 ? left + static_cast<std::int32_t>(static_cast<std::int64_t>(came - left) * part / whole) : left;
                out.push_back(std::move(p));
            }
        }
        out.push_back(named[i]);
    }
    return out;
}

const char* conflict_word(const Conflict::Kind kind) noexcept {
    switch (kind) {
    case Conflict::Kind::station_track: return tr("one track for two trains");
    case Conflict::Kind::headway: return tr("too close one after the other");
    case Conflict::Kind::overtaking: return tr("an overtaking on the stretch");
    case Conflict::Kind::opposing: return tr("two trains against each other");
    case Conflict::Kind::too_fast: return tr("quicker than the train can run");
    }
    return "";
}

std::vector<Conflict> conflicts(const Timetable& timetable, const LineModel& line) {
    std::vector<Conflict> out;
    std::vector<std::vector<ThreadPoint>> threads;
    threads.reserve(timetable.trains.size());
    for (const auto& train : timetable.trains) threads.push_back(thread_of(train, line));
    const auto name = [&](const int station) -> const std::string& { return line.stations[static_cast<std::size_t>(station)].name; };

    // A thread quicker than the running time, between the stations it names.
    for (std::size_t t = 0; t < threads.size(); ++t) {
        const auto& train = timetable.trains[t];
        const ThreadPoint* before = nullptr;
        for (const auto& p : threads[t]) {
            if (!p.named) continue;
            if (before) {
                const std::int32_t planned = (p.stops ? p.arrival_s : p.departure_s) - before->departure_s;
                const std::int32_t norm = line.run_s(before->station, p.station, train.kind(), before->stops, p.stops);
                if (norm > 0 && planned + fast_slack_s < norm) {
                    Conflict c;
                    c.kind = Conflict::Kind::too_fast;
                    c.a = train.number;
                    c.station = name(before->station);
                    c.to = name(p.station);
                    c.at_s = before->departure_s;
                    c.seconds = norm - planned;
                    c.text = trf("train %s: %s — %s in %d min %02d s, its running time is %d min %02d s", train.number.c_str(), c.station.c_str(), c.to.c_str(),
                                 planned / 60, std::abs(planned) % 60, norm / 60, norm % 60);
                    out.push_back(std::move(c));
                }
            }
            before = &p;
        }
    }

    // Two trains on one track of a station.
    struct Stand {
        std::size_t train;
        std::int32_t from, to;
    };
    std::map<std::pair<int, std::string>, std::vector<Stand>> stands;
    for (std::size_t t = 0; t < threads.size(); ++t)
        for (const auto& p : threads[t])
            if (p.named && p.stops && !p.track.empty()) stands[{p.station, p.track}].push_back({t, p.arrival_s, p.departure_s});
    for (const auto& [where, list] : stands)
        for (std::size_t i = 0; i < list.size(); ++i)
            for (std::size_t k = i + 1; k < list.size(); ++k) {
                const auto& x = list[i];
                const auto& y = list[k];
                if (x.train == y.train || x.from > y.to || y.from > x.to) continue;
                Conflict c;
                c.kind = Conflict::Kind::station_track;
                c.a = timetable.trains[x.train].number;
                c.b = timetable.trains[y.train].number;
                c.station = name(where.first);
                c.at_s = std::max(x.from, y.from);
                c.seconds = std::min(x.to, y.to) - c.at_s;
                c.text = trf("%s, track %s: trains %s and %s are both there at %s", c.station.c_str(), where.second.c_str(), c.a.c_str(), c.b.c_str(),
                             clock_text(c.at_s).c_str());
                out.push_back(std::move(c));
            }

    // Two trains on one stretch.
    std::map<int, std::vector<OnStretch>> on;
    for (std::size_t t = 0; t < threads.size(); ++t)
        for (std::size_t i = 1; i < threads[t].size(); ++i) {
            const auto& a = threads[t][i - 1];
            const auto& b = threads[t][i];
            if (std::abs(b.station - a.station) != 1) continue;
            OnStretch s;
            s.train = t;
            s.stretch = std::min(a.station, b.station);
            s.dir = b.station > a.station ? +1 : -1;
            s.enters = a.departure_s;
            s.leaves = b.stops ? b.arrival_s : b.departure_s;
            on[s.stretch].push_back(s);
        }
    for (const auto& [stretch, list] : on) {
        if (static_cast<std::size_t>(stretch) >= line.stretches.size()) continue;
        const auto& def = line.stretches[static_cast<std::size_t>(stretch)];
        for (std::size_t i = 0; i < list.size(); ++i)
            for (std::size_t k = i + 1; k < list.size(); ++k) {
                const auto& x = list[i];
                const auto& y = list[k];
                if (x.train == y.train) continue;
                Conflict c;
                c.a = timetable.trains[x.train].number;
                c.b = timetable.trains[y.train].number;
                const int from = x.dir > 0 ? stretch : stretch + 1;
                c.station = name(from);
                c.to = name(x.dir > 0 ? stretch + 1 : stretch);
                if (x.dir != y.dir) {
                    if (def.tracks != 1 || x.enters >= y.leaves || y.enters >= x.leaves) continue;
                    c.kind = Conflict::Kind::opposing;
                    c.at_s = std::max(x.enters, y.enters);
                    c.seconds = std::min(x.leaves, y.leaves) - c.at_s;
                    c.text = trf("%s — %s, one track: trains %s and %s run against each other at %s", c.station.c_str(), c.to.c_str(), c.a.c_str(), c.b.c_str(),
                                 clock_text(c.at_s).c_str());
                } else if ((x.enters < y.enters) != (x.leaves < y.leaves) && x.enters != y.enters && x.leaves != y.leaves) {
                    c.kind = Conflict::Kind::overtaking;
                    c.at_s = std::max(x.enters, y.enters);
                    c.text = trf("%s — %s: train %s overtakes train %s between the stations", c.station.c_str(), c.to.c_str(),
                                 (x.enters > y.enters ? c.a : c.b).c_str(), (x.enters > y.enters ? c.b : c.a).c_str());
                } else {
                    const std::int32_t gap = std::min(std::abs(x.enters - y.enters), std::abs(x.leaves - y.leaves));
                    if (gap >= def.headway_s) continue;
                    c.kind = Conflict::Kind::headway;
                    c.at_s = std::abs(x.enters - y.enters) <= std::abs(x.leaves - y.leaves) ? std::max(x.enters, y.enters) : std::max(x.leaves, y.leaves);
                    c.seconds = def.headway_s - gap;
                    c.text = trf("%s — %s: trains %s and %s are %d min %02d s apart, the headway is %d min", c.station.c_str(), c.to.c_str(), c.a.c_str(),
                                 c.b.c_str(), gap / 60, gap % 60, def.headway_s / 60);
                }
                out.push_back(std::move(c));
            }
    }
    std::stable_sort(out.begin(), out.end(), [](const Conflict& x, const Conflict& y) { return x.at_s < y.at_s; });
    return out;
}

int late_minutes(const std::int64_t actual_s, const std::int64_t planned_s) noexcept {
    const auto minute = [](const std::int64_t s) { return s >= 0 ? s / 60 : -((-s + 59) / 60); };
    return static_cast<int>(minute(actual_s) - minute(planned_s));
}

std::vector<Call> forecast(const Train& train, const std::size_t from, const std::int32_t actual_s, const LineModel& line) {
    std::vector<Call> out;
    if (from >= train.calls.size()) return out;
    std::int32_t t = actual_s;
    const Call* before = &train.calls[from];
    for (std::size_t i = from + 1; i < train.calls.size(); ++i) {
        Call call = train.calls[i];
        if (call.first_s() < 0 || before->last_s() < 0) {
            out.push_back(std::move(call));
            continue;
        }
        const std::int32_t planned = call.first_s() - before->last_s();
        const std::int32_t norm = line.run_s(line.index(before->station), line.index(call.station), train.kind(), before->stops(), call.stops());
        // It makes up no more than the plan has to spare over the running time.
        const std::int32_t run = norm > 0 ? std::min(planned, norm) : planned;
        const std::int32_t comes = std::max(call.first_s(), t + std::max(0, run));
        if (call.stops()) {
            const std::int32_t given = call.arrival_s >= 0 && call.departure_s >= 0 ? call.departure_s - call.arrival_s : 0;
            const std::int32_t least = call.min_dwell_s > 0 ? call.min_dwell_s : std::min(given, 60);
            if (call.arrival_s >= 0) call.arrival_s = comes;
            if (call.departure_s >= 0) call.departure_s = std::max(call.departure_s, comes + least);
            t = call.departure_s >= 0 ? call.departure_s : comes;
        } else {
            call.departure_s = comes;
            t = comes;
        }
        out.push_back(call);
        before = &train.calls[i];
    }
    return out;
}

Timetable generate(const LineModel& line, const GenerateOptions& o) {
    Timetable tt;
    tt.name = o.name;
    tt.route = o.route;
    tt.stations = line.station_names();
    tt.note = tr("Made by openRTS from the route's running times: edit it as you like, the program reads it again when the route is opened.");
    const int n = static_cast<int>(line.stations.size());
    if (n < 2) return tt;

    const bool platforms_known = std::any_of(line.stations.begin(), line.stations.end(), [](const LineStation& s) { return s.platform; });
    const auto ends = [&](const int i) { return i == 0 || i == n - 1; };
    // A freight train's technical stops: about every so far, at the station with room nearest to it.
    std::set<int> technical;
    const std::int64_t length = std::llabs(line.stations.back().at_mm - line.stations.front().at_mm);
    if (o.technical_every_mm > 0 && length > o.technical_every_mm && n > 2) {
        const int count = static_cast<int>(length / o.technical_every_mm);
        for (int k = 1; k <= count; ++k) {
            const std::int64_t target = line.stations.front().at_mm + (line.stations.back().at_mm - line.stations.front().at_mm) * k / (count + 1);
            int best = -1;
            std::int64_t away = 0;
            for (int i = 1; i + 1 < n; ++i) {
                const auto& s = line.stations[static_cast<std::size_t>(i)];
                if (!s.tracks.empty() && s.tracks.size() < 4) continue;
                const std::int64_t d = std::llabs(s.at_mm - target);
                if (best < 0 || d < away) {
                    best = i;
                    away = d;
                }
            }
            if (best >= 0) technical.insert(best);
        }
    }
    const auto stop_at = [&](const Category category, const int i) -> std::optional<CallKind> {
        const auto& s = line.stations[static_cast<std::size_t>(i)];
        switch (category) {
        case Category::suburban:
            if (ends(i) || !platforms_known || s.platform) return CallKind::passenger;
            return std::nullopt;
        case Category::passenger:
            if (ends(i) || (s.platform && static_cast<int>(s.tracks.size()) >= o.passenger_tracks)) return CallKind::passenger;
            return std::nullopt;
        case Category::freight:
            if (technical.contains(i)) return CallKind::technical;
            return std::nullopt;
        default: return std::nullopt;
        }
    };

    const auto make = [&](const Category category, const int dir, const std::int32_t start, const std::string& number) {
        Train train;
        train.number = number;
        train.category = category;
        train.direction = dir;
        train.source = "generated";
        const std::int32_t dwell = category == Category::suburban ? o.suburban_dwell_s : category == Category::passenger ? o.passenger_dwell_s : o.technical_dwell_s;
        std::int32_t t = start;
        int before = -1;
        bool before_stop = false;
        for (int k = 0; k < n; ++k) {
            const int i = dir > 0 ? k : n - 1 - k;
            const auto kind = stop_at(category, i);
            if (before >= 0) {
                std::int32_t run = line.run_s(before, i, category, before_stop, kind.has_value());
                if (run == 0) {
                    // No running time: three quarters of its greatest speed.
                    const std::int64_t mm = std::llabs(line.stations[static_cast<std::size_t>(i)].at_mm - line.stations[static_cast<std::size_t>(before)].at_mm);
                    run = static_cast<std::int32_t>(mm * 4 / (3 * std::max(1, dynamics_of(category).vmax_mm_s))) + (before_stop ? 60 : 0) + (kind ? 30 : 0);
                }
                t = round_up(t + run, o.round_s);
            }
            Call call;
            call.station = line.stations[static_cast<std::size_t>(i)].name;
            if (kind) {
                call.kind = *kind;
                call.arrival_s = t;
                t = round_up(t + dwell, o.round_s);
                call.departure_s = t;
                call.min_dwell_s = std::min(dwell, category == Category::freight ? dwell : 30);
            } else {
                call.kind = CallKind::pass;
                call.departure_s = t;
            }
            train.calls.push_back(std::move(call));
            before = i;
            before_stop = kind.has_value();
        }
        return train;
    };
    const auto shifted = [](Train train, const std::int32_t by) {
        for (auto& call : train.calls) {
            if (call.arrival_s >= 0) call.arrival_s += by;
            if (call.departure_s >= 0) call.departure_s += by;
        }
        return train;
    };

    // The quicker trains first: a slower one is moved until it runs clear of those laid before it.
    struct Flow {
        Category category;
        std::int32_t every;
        std::int32_t offset;
        int first; // its first odd number
    };
    const Flow flows[] = {{Category::passenger, o.passenger_every_s, 20 * 60, 301}, {Category::suburban, o.suburban_every_s, 0, 6001},
                          {Category::freight, o.freight_every_s, 10 * 60, 2001}};
    for (const auto& flow : flows) {
        if (flow.every <= 0) continue;
        for (const int dir : {+1, -1}) {
            int number = dir > 0 ? flow.first : flow.first + 1;
            for (std::int32_t start = o.from_s + flow.offset + (dir > 0 ? 0 : flow.every / 2); start <= o.to_s; start += flow.every, number += 2) {
                Train train = make(flow.category, dir, start, std::to_string(number));
                for (int tries = 0; tries < 120; ++tries) {
                    Timetable probe;
                    probe.trains = tt.trains;
                    probe.trains.push_back(train);
                    const auto found = conflicts(probe, line);
                    const bool clash = std::any_of(found.begin(), found.end(), [&](const Conflict& c) {
                        return c.kind != Conflict::Kind::too_fast && (c.a == train.number || c.b == train.number);
                    });
                    if (!clash) break;
                    train = shifted(std::move(train), std::max(60, o.round_s));
                }
                tt.trains.push_back(std::move(train));
            }
        }
    }
    std::stable_sort(tt.trains.begin(), tt.trains.end(), [](const Train& a, const Train& b) {
        return (a.calls.empty() ? 0 : a.calls.front().first_s()) < (b.calls.empty() ? 0 : b.calls.front().first_s());
    });
    return tt;
}

} // namespace openrts::timetables
