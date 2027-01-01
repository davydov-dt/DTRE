// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "graph_watch.hpp"

#include <algorithm>
#include <limits>

namespace openrts::signalling::sim {

GraphWatch::GraphWatch(const Infrastructure& in, const Line& line) : in_(in), line_(line) {
    span_.resize(in.sections.size(), {0, 0});
    for (std::size_t i = 0; i < in.sections.size(); ++i) {
        std::int64_t lo = std::numeric_limits<std::int64_t>::max();
        std::int64_t hi = std::numeric_limits<std::int64_t>::min();
        for (const auto e : in.sections[i].edges)
            for (const auto node : {in.edges[e].a, in.edges[e].b}) {
                lo = std::min(lo, in.nodes[node].at_mm);
                hi = std::max(hi, in.nodes[node].at_mm);
            }
        if (lo <= hi) span_[i] = {lo, hi};
    }
    entries_.resize(in.sections.size());
    for (std::size_t i = 0; i < in.signals.size(); ++i) {
        const auto& signal = in.signals[i];
        if (signal.kind == SignalKind::entry && signal.behind != SectionId::none) entries_[ix(signal.behind)].push_back(static_cast<SignalId>(i));
    }
    for (std::size_t i = 0; i < in.stretches.size(); ++i) {
        const auto& stretch = in.stretches[i];
        if (stretch.a == StationId::none || stretch.b == StationId::none) continue;
        between_.emplace(std::minmax(stretch.a, stretch.b), static_cast<StretchId>(i));
    }
}

std::int64_t GraphWatch::end_of(const SectionId section, const std::int8_t dir, const bool far) const {
    const auto& [lo, hi] = span_[ix(section)];
    if (dir == 0) return (lo + hi) / 2;
    return (dir > 0) == far ? hi : lo;
}

GraphEvent GraphWatch::event(const GraphEvent::Kind kind, const TrainId id, const Seen& seen, const Tick tick, const StationId station,
                             const std::int64_t at, std::string track) const {
    GraphEvent e;
    e.kind = kind;
    e.tick = tick;
    e.train = id;
    e.number = seen.number;
    e.train_kind = seen.kind;
    e.dir = seen.dir;
    e.station = station;
    e.track = std::move(track);
    e.at_mm = at;
    return e;
}

void GraphWatch::derive(const State& state, const TrainMark& mark, Seen& s, std::vector<GraphEvent>& events) {
    const Tick now = state.tick;
    const SectionId head = mark.sections.front();
    const Section& section = in_.at(head);
    // The station the head is at (a stretch's section next to a station is the stretch's).
    const StationId here = section.stretch == StretchId::none ? section.station : StationId::none;
    const auto write = [&](GraphEvent e) {
        e.tick = std::max(e.tick, s.last_tick); // a train's events go in the order of their time
        s.last_tick = e.tick;
        events.push_back(std::move(e));
    };
    // Where a stop is: on a station's track at its station, else at a place of the line.
    const auto stop_station = section.kind == SectionKind::track && here != StationId::none ? here : StationId::none;
    const auto stop_at = [&] { return stop_station != StationId::none ? in_.at(stop_station).at_mm : end_of(head, s.dir, true); };

    if (!s.known) {
        s.known = true;
        s.head = head;
        s.in_station = here;
        s.entered = now;
        s.track = section.kind == SectionKind::track ? section.track : std::string();
        s.at_mm = end_of(head, s.dir, false);
        write(event(GraphEvent::Kind::appeared, mark.id, s, now, stop_station, stop_station != StationId::none ? in_.at(stop_station).at_mm : s.at_mm,
                    stop_station != StationId::none ? section.track : std::string()));
    } else if (head != s.head) {
        const Section& before = in_.at(s.head);
        // The way it runs, when the field does not say: by where its head went.
        if (mark.dir == 0) {
            const auto was = span_[ix(s.head)].first + span_[ix(s.head)].second;
            const auto is = span_[ix(head)].first + span_[ix(head)].second;
            if (is != was) s.dir = is > was ? std::int8_t{+1} : std::int8_t{-1};
        }
        if (here != s.in_station) {
            if (s.in_station != StationId::none && !s.stopped_here)
                write(event(GraphEvent::Kind::passed, mark.id, s, s.entered + (now - s.entered) / 2, s.in_station, in_.at(s.in_station).at_mm, s.track));
            s.in_station = here;
            s.entered = now;
            s.track.clear();
            s.stopped_here = false;
        }
        if (here != StationId::none && section.kind == SectionKind::track) s.track = section.track;
        if (!s.stop_written) s.at_mm = end_of(head, s.dir, false);
        if (section.kind == SectionKind::block && before.kind == SectionKind::block)
            write(event(GraphEvent::Kind::passed, mark.id, s, now, StationId::none, s.at_mm));
        s.head = head;
    }

    if (mark.standing) {
        if (!s.standing) {
            s.standing = true;
            s.stood_since = now;
        }
        if (!s.stop_written && now - s.stood_since >= stop_after) {
            s.stop_written = true;
            if (stop_station != StationId::none) s.stopped_here = true;
            s.at_mm = stop_at();
            s.stop_station = stop_station;
            s.stop_track = stop_station != StationId::none ? section.track : std::string();
            write(event(GraphEvent::Kind::arrived, mark.id, s, s.stood_since, s.stop_station, s.at_mm, s.stop_track));
        }
    } else {
        // It leaves from where it stood, wherever its head is by now.
        if (s.stop_written) write(event(GraphEvent::Kind::departed, mark.id, s, now, s.stop_station, s.at_mm, s.stop_track));
        s.standing = false;
        s.stop_written = false;
    }
}

void GraphWatch::note(const GraphEvent& e, const Tick now, std::vector<GraphMark>& marks, std::uint64_t& next_id) {
    using K = GraphEvent::Kind;
    if (e.kind == K::left) return;
    Seen& s = seen_[e.train];
    if (e.station == StationId::none) {
        if (e.kind == K::arrived) {
            s.stop_known = true;
            s.stop_tick = e.tick;
            s.stop_at = e.at_mm;
        }
        return;
    }
    if ((e.kind == K::arrived || e.kind == K::passed) && s.from != StationId::none && s.from != e.station) {
        const auto found = between_.find(std::minmax(s.from, e.station));
        if (found != between_.end() && e.tick > s.from_tick) {
            const auto& stretch = in_.at(found->second);
            const std::int8_t way = s.from == stretch.a ? std::int8_t{+1} : std::int8_t{-1};
            const auto took = static_cast<std::uint32_t>((e.tick - s.from_tick) / ticks_per_second);
            const auto norm = line_.run_norm(found->second, e.train_kind, way, s.from_stop, e.kind == K::arrived);
            if (norm != 0 && took >= norm + over_by_s) {
                GraphMark m;
                m.id = next_id++;
                m.kind = GraphMark::Kind::overtime;
                m.tick = e.tick;
                m.train = e.train;
                m.number = e.number;
                m.station = e.station;
                m.track = e.track;
                m.at_mm = e.at_mm;
                m.text = stretch.name;
                m.seconds = took;
                m.norm = norm;
                m.from.role = Role::server;
                m.written = now;
                marks.push_back(std::move(m));
            }
        }
    }
    // The next stretch's time runs from here: from the passing, or from the departure after a stop.
    s.from = e.station;
    s.from_tick = e.tick;
    s.from_stop = e.kind != K::passed;
}

void GraphWatch::release(Seen& s, const Tick now, std::vector<GraphMark>& marks) {
    if (s.held_open) {
        s.held_open = false;
        s.held.until = now;
        marks.push_back(s.held);
    }
    s.held_signal = SignalId::none;
}

void GraphWatch::hold(const State& state, const TrainMark& mark, Seen& s, std::vector<GraphMark>& marks, std::uint64_t& next_id) {
    const Tick now = state.tick;
    const SectionId head = mark.sections.front();
    // The closed entry signal the train's head is before.
    SignalId closed = SignalId::none;
    if (s.dir != 0)
        for (const auto candidate : entries_[ix(head)])
            if (in_.at(candidate).dir == s.dir && state.signals[ix(candidate)].shown == Aspect::red) closed = candidate;
    // A mark goes on while the signal is closed and the train is before it: it may pull up to
    // the signal and stand again, that is the same wait.
    if (s.held_open) {
        if (closed == s.held_at) return;
        release(s, now, marks);
    }
    const SignalId signal = mark.standing ? closed : SignalId::none;
    if (signal == SignalId::none) {
        s.held_signal = SignalId::none;
        return;
    }
    if (s.held_signal != signal) {
        s.held_signal = signal;
        s.held_since = now;
    }
    if (now - s.held_since < held_after) return;
    GraphMark& m = s.held;
    m = {};
    m.id = next_id++;
    m.kind = GraphMark::Kind::held;
    m.tick = s.held_since;
    m.train = mark.id;
    m.number = mark.number;
    // Where its thread has the stop, when the stop is this one; else at the signal.
    const bool same_stop = s.stop_known && s.stop_tick + held_after >= s.held_since && s.stop_tick <= now;
    m.at_mm = same_stop ? s.stop_at : end_of(head, s.dir, true);
    if (same_stop) m.tick = s.stop_tick;
    m.text = in_.at(signal).name;
    m.from.role = Role::server;
    m.written = now;
    s.held_at = signal;
    s.held_open = true;
    marks.push_back(m);
}

void GraphWatch::step(const State& state, const bool derive_events, std::vector<GraphEvent>& events, std::vector<GraphMark>& marks, std::uint64_t& next_id) {
    const Tick now = state.tick;
    for (auto& [id, s] : seen_) s.touched = false;
    for (const auto& mark : state.trains) {
        if (mark.id == TrainId::none || mark.sections.empty()) continue;
        Seen& s = seen_[mark.id];
        s.touched = true;
        s.number = mark.number;
        s.kind = mark.kind;
        if (mark.dir != 0) s.dir = mark.dir;
        if (derive_events) derive(state, mark, s, events);
    }
    for (std::size_t i = 0; i < events.size(); ++i) note(events[i], now, marks, next_id);
    for (const auto& mark : state.trains)
        if (mark.id != TrainId::none && !mark.sections.empty()) hold(state, mark, seen_[mark.id], marks, next_id);
    // A train that is no more on the line's track.
    for (auto it = seen_.begin(); it != seen_.end();) {
        Seen& s = it->second;
        if (s.touched) {
            ++it;
            continue;
        }
        release(s, now, marks);
        // It is gone where it was: at the station its head was at (the thread ends on the station's
        // line), else at its place of the stretch.
        if (derive_events && s.known)
            events.push_back(event(GraphEvent::Kind::left, it->first, s, std::max(now, s.last_tick), s.in_station,
                                   s.in_station != StationId::none ? in_.at(s.in_station).at_mm : s.at_mm, s.in_station != StationId::none ? s.track : std::string()));
        it = seen_.erase(it);
    }
}

} // namespace openrts::signalling::sim
