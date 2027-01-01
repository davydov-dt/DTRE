// The level crossings in the interlocking (include/openrts/signalling/infrastructure.hpp, RoadCrossing; rules 22;
// a dispatcher among the testers, 2026-12-28).
//
// A stretch's crossing closes by itself: a train comes onto the block before it, as far back as the notice asks
// (the game's own approach length). A station's one is half automatic: with a route set over it, it closes when a
// train is right before the route's signal or in the route; the signal of a route set for a train that stands there
// already waits till it is closed, a minute. So does a signal whose train has the crossing before it on the same
// track. The ДСП closes it before with ЗП, and then nothing waits; ОП opens it.
//
// An open signal is never closed by a crossing, and a stretch's crossing holds no signal: it has none on its console
// to say why.

#include "model.hpp"

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <tuple>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

namespace {

// A route is set from the signal and the train has not come by it yet.
bool set_from(const RouteInstance& inst) {
    return inst.phase == Phase::throwing || inst.phase == Phase::locked_full || inst.phase == Phase::open || inst.phase == Phase::cancelling;
}

} // namespace

void World::Impl::place_riders(const Field& f) {
    riders.clear();
    if (in.road_crossings.empty()) return;
    ridden.assign(in.edges.size(), 0);
    for (const auto& e : f.extents) {
        auto dir = e.dir;
        for (std::size_t i = 0; i < e.edges.size(); ++i) {
            const auto edge = e.edges[i];
            if (edge >= in.edges.size()) continue;
            // Behind a turn of the direction the train runs the other way (Node::turns).
            if (i > 0 && dir != 0 && e.edges[i - 1] < in.edges.size() && in.nodes[in.far_node(e.edges[i - 1], -dir)].turns) dir = static_cast<std::int8_t>(-dir);
            Rider r{edge, dir, e.standing, 0, in.edges[edge].length_mm};
            if (i < e.covers.size()) {
                r.low_mm = e.covers[i][0];
                r.high_mm = e.covers[i][1];
            }
            riders.push_back(r);
            ridden[edge] = 1;
        }
    }
}

bool World::Impl::road_covered(const RoadCrossing& road) const {
    for (const auto& p : road.places) {
        if (p.edge >= ridden.size() || !ridden[p.edge]) continue;
        for (const auto& r : riders)
            if (r.edge == p.edge && r.low_mm <= p.at_mm && p.at_mm <= r.high_mm) return true;
    }
    return false;
}

bool World::Impl::before_signal(const SignalId signal) const {
    const auto behind = in.at(signal).behind;
    return behind != SectionId::none && occupied(behind);
}

RouteInstanceId World::Impl::road_route(const RoadId road) const {
    for (const auto& inst : st.routes) {
        if (!set_from(inst) && inst.phase != Phase::closed_by_train) continue;
        for (const auto& pass : in.roads_of(inst.route)) {
            if (pass.road != road || inst.progress.empty()) continue;
            const auto& r = in.at(inst.route);
            const auto k = std::min<std::size_t>(pass.section, inst.progress.size() - 1);
            if (inst.progress[k] >= 2) continue; // the train has been over it
            if (set_from(inst) && before_signal(r.start)) return inst.id;
            for (std::size_t i = 0; i < k; ++i)
                if (inst.progress[i] == 1 && occupied(r.sections[i])) return inst.id;
        }
    }
    return RouteInstanceId::none;
}

// Does a train run to the crossing at this place of it, going `dir`? From there back along the way the switches lie:
// whole sections, a train is told of by its section, till the notice's length is behind. A closed signal of a station
// ends it: the train stops there. One that stands counts on a stretch, where its block is occupied, and where a route
// is set for it; one standing at a station with none would hold the road closed till it goes.
bool World::Impl::road_approached(const RoadCrossing& road, const RoadCrossing::Place& place, const int dir) const {
    int back = -dir; // turned with the track (Node::turns)
    const auto from = [&](const SignalId signal) {
        const auto* inst = st.from_signal(in, signal);
        return inst && set_from(*inst);
    };
    const auto lies_minus = [&](const std::uint32_t node, const std::uint32_t edge, const std::uint32_t other, const Switch*& found) {
        for (const auto e : {edge, other}) {
            if (e == no_edge) continue;
            for (const auto sw : in.at(in.edges[e].section).switches)
                if (in.at(sw).node == node) {
                    found = &in.at(sw);
                    return st.switches[ix(sw)].minus;
                }
        }
        return false;
    };
    auto edge = place.edge;
    const auto own = in.edges[edge].section;
    // The signal ahead of the crossing on its own track is open: the train before the crossing goes to it.
    bool going = false;
    for (auto [e, way, step] = std::tuple{edge, dir, 0}; step < 64; ++step) {
        const auto node = in.far_node(e, way);
        if (const auto signal = in.signal_at(node, way); signal != SignalId::none) {
            going = in.at(signal).kind != SignalKind::block && from(signal);
            break;
        }
        const auto next = in.ways(node, way, e);
        if (next[0] == no_edge || next[1] != no_edge || in.edges[next[0]].section != own) break;
        e = next[0];
    }
    const auto runs = [&](const Rider& r, const int way) {
        if (r.dir != 0 && r.dir != way) return false;
        if (!r.standing || going) return true;
        const auto sec = in.edges[r.edge].section;
        return in.at(sec).stretch != StretchId::none || st.sections[ix(sec)].locked_by != RouteInstanceId::none;
    };
    if (ridden[edge])
        for (const auto& r : riders)
            if (r.edge == edge && (dir > 0 ? r.low_mm < place.at_mm : r.high_mm > place.at_mm) && runs(r, dir)) return true;
    std::int64_t behind = dir > 0 ? place.at_mm : in.edges[edge].length_mm - place.at_mm;
    for (int step = 0; step < 512; ++step) {
        const auto node = in.far_node(edge, back);
        const auto facing = in.signal_at(node, -back); // of the trains that come
        const auto ways = in.ways(node, back, edge);
        if (ways[0] == no_edge) return false;
        const Switch* sw = nullptr;
        const bool minus = lies_minus(node, edge, ways[0], sw);
        auto next = ways[0];
        if (sw) {
            const auto leg = minus ? sw->minus : sw->plus;
            if (edge == sw->stem) next = leg;
            else if (edge != leg) return false; // it lies the other way: nobody comes by here
            else next = sw->stem;
        }
        if (next == no_edge) return false;
        const auto sec = in.edges[edge].section, before = in.edges[next].section;
        if (before != sec && behind >= road.notice_mm) return false;
        if (facing != SignalId::none && in.at(facing).kind != SignalKind::block && !in.at(facing).through) {
            const auto route = st.sections[ix(sec)].locked_by;
            if (from(facing)) going = true;
            else if (route == RouteInstanceId::none || st.sections[ix(before)].locked_by != route) return false;
        }
        edge = next;
        if (ridden[edge])
            for (const auto& r : riders)
                if (r.edge == edge && runs(r, -back)) return true;
        behind += in.edges[edge].length_mm;
    }
    return false;
}

bool World::Impl::road_wanted(const RoadId id) const {
    if (road_route(id) != RouteInstanceId::none) return true;
    if (riders.empty()) return false;
    const auto& road = in.at(id);
    return std::any_of(road.places.begin(), road.places.end(),
                       [&](const RoadCrossing::Place& p) { return road_approached(road, p, +1) || road_approached(road, p, -1); });
}

RoadId World::Impl::road_waits(const RouteInstance& inst) const {
    if (inst.signal_open || in.road_crossings.empty()) return RoadId::none;
    const auto& start = in.at(in.at(inst.route).start);
    if (start.behind == SectionId::none || !occupied(start.behind)) return RoadId::none;
    const auto holds = [&](const RoadId id) { return in.at(id).station != StationId::none && st.road_crossings[ix(id)].state != RoadState::closed; };
    for (const auto& pass : in.roads_of(inst.route))
        if (holds(pass.road)) return pass.road;
    // Between the train and the signal.
    for (std::size_t i = 0; i < in.road_crossings.size(); ++i)
        for (const auto& p : in.road_crossings[i].places)
            if (in.edges[p.edge].section == start.behind && holds(static_cast<RoadId>(i)) && road_approached(in.road_crossings[i], p, start.dir))
                return static_cast<RoadId>(i);
    return RoadId::none;
}

void World::Impl::roads() {
    for (std::size_t i = 0; i < in.road_crossings.size(); ++i) {
        const auto id = static_cast<RoadId>(i);
        const auto& road = in.road_crossings[i];
        if (road.places.empty()) continue;
        auto& s = st.road_crossings[i];
        const auto was = s;
        const bool covered = !riders.empty() && road_covered(road);
        if (covered || s.held || road_wanted(id)) {
            s.opens_at = 0;
            if (s.state == RoadState::open) {
                s.state = RoadState::closing;
                s.closed_at = st.tick + settings.crossing_notice;
            }
            if (s.state == RoadState::closing && (covered || st.tick >= s.closed_at)) {
                s.state = RoadState::closed;
                s.closed_at = 0;
                if (s.held) say(JournalKind::event, road.station, trf("Level crossing %s is closed", road.name.c_str()));
            }
        } else if (s.state != RoadState::open) {
            if (s.opens_at == 0) s.opens_at = st.tick + settings.crossing_release;
            if (st.tick >= s.opens_at) s = {.rev = s.rev};
        }
        if (!(s == was)) touch(id);
    }
}

} // namespace openrts::signalling
