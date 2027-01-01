// The World's tick (include/openrts/signalling/world.hpp): the field,
// progress, the signals. The commands are in commands.cpp.

#include "model.hpp"

#include <openrts/ui/text.hpp>

#include <algorithm>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

Settings game_settings() {
    return {};
}

Settings professional_settings() {
    Settings s;
    s.switch_throw = 30;
    return s;
}

// --- State

const RouteInstance* State::instance(RouteInstanceId id) const {
    for (const auto& r : routes)
        if (r.id == id) return &r;
    return nullptr;
}

RouteInstance* State::instance(RouteInstanceId id) {
    for (auto& r : routes)
        if (r.id == id) return &r;
    return nullptr;
}

std::vector<RouteInstanceId> State::chain(RouteInstanceId from) const {
    std::vector<RouteInstanceId> found;
    for (const auto* inst = instance(from); inst && std::find(found.begin(), found.end(), inst->id) == found.end(); inst = instance(inst->next))
        found.push_back(inst->id);
    return found;
}

std::vector<RouteInstanceId> State::cancelled_with(RouteInstanceId id) const {
    auto found = chain(id);
    std::erase_if(found, [&](const RouteInstanceId other) {
        const auto& inst = *instance(other);
        return other != id && (inst.phase == Phase::cancelling || inst.phase == Phase::closed_by_train || inst.entered());
    });
    return found;
}

const RouteInstance* State::before(RouteInstanceId id) const {
    for (const auto& r : routes)
        if (id != RouteInstanceId::none && r.next == id) return &r;
    return nullptr;
}

const RouteInstance* State::from_signal(const Infrastructure& infra, SignalId signal) const {
    const RouteInstance* used = nullptr;
    for (const auto& r : routes) {
        if (r.phase == Phase::waiting || r.phase == Phase::beyond || infra.at(r.route).start != signal) continue;
        if (r.phase != Phase::closed_by_train) return &r;
        if (!used) used = &r;
    }
    return used;
}

const TrainMark* State::train_in(SectionId section) const {
    for (const auto& t : trains)
        if (std::find(t.sections.begin(), t.sections.end(), section) != t.sections.end()) return &t;
    return nullptr;
}

std::uint32_t State::responsible_count(StationId station) const {
    std::uint32_t total = 0;
    for (const auto& [key, count] : responsible)
        if (key.first == static_cast<std::uint16_t>(station)) total += count;
    return total;
}

bool ChangeLog::empty() const {
    return sections.empty() && switches.empty() && signals.empty() && stretches.empty() && stations.empty() && routes.empty() && !trains &&
           !counters && !flags && road_crossings.empty();
}

void ChangeLog::clear() {
    *this = {};
}

void ChangeLog::sort() {
    const auto once = [](auto& v) {
        std::sort(v.begin(), v.end());
        v.erase(std::unique(v.begin(), v.end()), v.end());
    };
    once(sections);
    once(switches);
    once(signals);
    once(stretches);
    once(stations);
    once(routes);
    once(road_crossings);
}

State initial_state(const Infrastructure& infra) {
    State st;
    st.sections.resize(infra.sections.size());
    st.switches.resize(infra.switches.size());
    st.signals.resize(infra.signals.size());
    st.stations.resize(infra.stations.size());
    st.stretches.resize(infra.stretches.size());
    st.road_crossings.resize(infra.road_crossings.size());
    for (std::size_t i = 0; i < infra.stretches.size(); ++i) {
        st.stretches[i].resize(infra.stretches[i].tracks.size());
        for (std::size_t t = 0; t < infra.stretches[i].tracks.size(); ++t) st.stretches[i][t].dir = infra.stretches[i].tracks[t].normal_dir;
    }
    for (std::size_t i = 0; i < infra.signals.size(); ++i) {
        const auto& s = infra.signals[i];
        st.signals[i].shown = s.kind == SignalKind::shunt ? Aspect::blue : s.kind == SignalKind::block ? Aspect::off : Aspect::red;
    }
    return st;
}

// --- The world

namespace {

std::uint64_t splitmix(std::uint64_t& state) {
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

template <class T> bool contains(const std::vector<T>& list, const T& value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

} // namespace

World::Impl::Impl(std::shared_ptr<const Infrastructure> infrastructure, const Settings& s, std::uint64_t seed)
    : infra(std::move(infrastructure)), in(*infra), settings(s), st(initial_state(in)), rng(seed) {
    st.epoch = random() | 1u;
}

std::uint64_t World::Impl::random() {
    return splitmix(rng);
}

void World::Impl::touch(SectionId id) {
    ++st.sections[ix(id)].rev;
    log.sections.push_back(id);
}
void World::Impl::touch(SwitchId id) {
    ++st.switches[ix(id)].rev;
    log.switches.push_back(id);
}
void World::Impl::touch(SignalId id) {
    ++st.signals[ix(id)].rev;
    log.signals.push_back(id);
}
void World::Impl::touch(StretchId id, std::uint8_t track) {
    ++st.stretches[ix(id)][track].rev;
    log.stretches.emplace_back(id, track);
}
void World::Impl::touch(StationId id) {
    ++st.stations[ix(id)].rev;
    log.stations.push_back(id);
}
void World::Impl::touch(RouteInstance& instance) {
    ++instance.rev;
    log.routes.push_back(instance.id);
}
void World::Impl::touch(RoadId id) {
    ++st.road_crossings[ix(id)].rev;
    log.road_crossings.push_back(id);
}

void World::Impl::say(JournalKind kind, StationId station, std::string text, const Actor* by) {
    if (!out) return;
    JournalEntry e;
    e.tick = st.tick;
    e.kind = kind;
    e.station = station;
    if (by) {
        e.role = by->role;
        e.user = by->user;
    }
    e.text = std::move(text);
    out->journal.push_back(std::move(e));
}

void World::Impl::field(const Field& f) {
    place_riders(f);
    std::vector<Occupancy> occupancy(in.sections.size(), Occupancy::free);
    std::vector<TrainMark> marks;
    for (const auto& e : f.extents) {
        TrainMark m;
        m.id = e.train;
        m.number = e.number;
        m.kind = e.kind;
        m.dir = e.dir;
        m.standing = e.standing;
        for (const auto edge : e.edges) {
            if (edge >= in.edges.size()) continue;
            const auto sec = in.edges[edge].section;
            if (!contains(m.sections, sec)) m.sections.push_back(sec);
            auto& o = occupancy[ix(sec)];
            if (!e.certain) o = Occupancy::unknown;
            else if (o == Occupancy::free) o = Occupancy::occupied;
        }
        if (e.train != TrainId::none) marks.push_back(std::move(m));
    }
    std::sort(marks.begin(), marks.end(), [](const TrainMark& a, const TrainMark& b) { return a.id < b.id; });
    // The diamond crossings' sides a train is on.
    crossing_busy.assign(in.crossings.size() * 2, SectionId::none);
    if (!in.crossings.empty()) {
        std::vector<bool> on(in.edges.size(), false);
        for (const auto& e : f.extents)
            for (const auto edge : e.edges)
                if (edge < on.size()) on[edge] = true;
        for (std::size_t c = 0; c < in.crossings.size(); ++c)
            for (std::size_t k = 0; k < 2; ++k)
                for (const auto edge : in.crossings[c].sides[k])
                    if (edge < on.size() && on[edge] && crossing_busy[c * 2 + k] == SectionId::none) crossing_busy[c * 2 + k] = in.edges[edge].section;
    }
    std::vector<SectionId> entered;
    for (std::size_t i = 0; i < in.sections.size(); ++i) {
        auto& s = st.sections[i];
        if (s.occupancy == occupancy[i]) continue;
        if (s.occupancy == Occupancy::free) entered.push_back(static_cast<SectionId>(i));
        s.occupancy = occupancy[i];
        touch(static_cast<SectionId>(i));
    }
    if (marks != st.trains) {
        st.trains = std::move(marks);
        log.trains = true;
    }
    // The approach bell: a train has come onto the far approach section of an entry signal.
    for (const auto sec : entered)
        for (const auto& s : in.signals) {
            if (s.kind != SignalKind::entry || s.approach.empty() || s.approach.back() != sec) continue;
            const auto* train = st.train_in(sec);
            if (train && train->dir == s.dir)
                say(JournalKind::bell, s.station, trf("Train %s has entered the approach to %s: the bell", train->number.c_str(), s.name.c_str()));
        }
    for (const auto& [id, minus] : f.thrown) {
        if (ix(id) >= st.switches.size()) continue;
        auto& s = st.switches[ix(id)];
        if (s.minus == minus && s.position != Position::moving) continue;
        s.minus = minus;
        s.moving_until = 0;
        if (s.position != Position::lost) s.position = minus ? Position::minus : Position::plus;
        touch(id);
    }
    for (std::size_t i = 0; i < in.switches.size(); ++i) {
        const auto id = static_cast<SwitchId>(i);
        auto& s = st.switches[i];
        const auto& w = in.switches[i];
        const bool trailed = contains(f.run_through, id);
        const bool lost = trailed || contains(f.no_control, id);
        if (s.run_through != trailed) {
            s.run_through = trailed;
            touch(id);
            if (trailed) say(JournalKind::alarm, w.station, trf("Switch %s has been run through (trailed against its position)", w.number.c_str()));
        }
        if (lost && s.position != Position::lost) {
            s.position = Position::lost;
            s.moving_until = 0;
            touch(id);
            if (!trailed) say(JournalKind::alarm, w.station, trf("Switch %s: no control of its position", w.number.c_str()));
        } else if (!lost && s.position == Position::lost) {
            s.position = s.minus ? Position::minus : Position::plus;
            touch(id);
            say(JournalKind::event, w.station, trf("Switch %s: the control is back, it stands in %s", w.number.c_str(), s.minus ? tr("minus") : tr("plus")));
        }
    }
    for (std::size_t i = 0; i < in.signals.size(); ++i) {
        const auto id = static_cast<SignalId>(i);
        LampFault fault = LampFault::none;
        for (const auto& [signal, kind] : f.lamp_faults)
            if (signal == id) fault = kind;
        auto& s = st.signals[i];
        if (s.fault == fault) continue;
        s.fault = fault;
        touch(id);
        const auto& g = in.signals[i];
        if (g.als_only) continue;
        if (fault == LampFault::none) say(JournalKind::event, g.station, trf("Signal %s: the lamp is replaced", g.name.c_str()));
        else
            say(JournalKind::alarm, g.station,
                trf("Signal %s: a lamp has burnt out (%s)", g.name.c_str(), fault == LampFault::red ? tr("the red light") : tr("a permissive light")));
    }
}

void World::Impl::start_throw(SwitchId id, bool minus) {
    auto& s = st.switches[ix(id)];
    if (s.position == Position::lost) return;
    if (s.minus == minus) return; // there, or going there
    Tick until = st.tick + settings.switch_throw;
    // A crossover's two go in turn.
    if (const auto pair = in.at(id).pair; pair != SwitchId::none) {
        const auto& p = st.switches[ix(pair)];
        if (p.position == Position::moving) until = std::max(until, p.moving_until + settings.switch_throw);
    }
    s.minus = minus;
    s.position = Position::moving;
    s.moving_until = until;
    touch(id);
}

// A trap switch stands into its dead end but for a move over it: thrown by a directive or by a route, it goes back
// a minute after the throw or the route's release (a dispatcher among the testers, 2026-12-29), a crossover's other
// switch with it. Not under a train, locked, blocked or given over to the local control: the minute is counted anew
// once nothing holds it.
void World::Impl::return_traps() {
    for (std::size_t i = 0; i < in.switches.size(); ++i) {
        const auto& def = in.switches[i];
        if (!def.trap) continue;
        const auto id = static_cast<SwitchId>(i);
        const auto held = [&](const SwitchId sw) {
            const auto& s = st.switches[ix(sw)];
            const auto& sec = st.sections[ix(in.at(sw).section)];
            return s.locked_by != RouteInstanceId::none || s.blocked || s.local || s.position == Position::moving || s.position == Position::lost ||
                   sec.locked_by != RouteInstanceId::none || sec.occupancy != Occupancy::free;
        };
        auto& s = st.switches[i];
        if (!s.minus || held(id) || (def.pair != SwitchId::none && held(def.pair))) {
            if (s.return_at == 0) continue;
            s.return_at = 0;
            touch(id);
            continue;
        }
        if (s.return_at == 0) {
            s.return_at = st.tick + settings.trap_return;
            touch(id);
            continue;
        }
        if (st.tick < s.return_at) continue;
        s.return_at = 0;
        start_throw(id, false);
        if (def.pair != SwitchId::none) start_throw(def.pair, false);
        const auto numbers = def.pair == SwitchId::none ? def.number : def.number + "/" + in.at(def.pair).number;
        say(JournalKind::event, def.station, trf("Trap switch %s goes back to its normal position by itself", numbers.c_str()));
    }
}

void World::Impl::release(RouteInstance& instance, std::size_t index) {
    const auto& r = in.at(instance.route);
    const auto sec = r.sections[index];
    auto& s = st.sections[ix(sec)];
    instance.progress[index] = 2;
    if (s.locked_by == instance.id || s.release_at != 0) {
        if (s.locked_by == instance.id) s.locked_by = RouteInstanceId::none;
        s.release_at = 0;
        touch(sec);
    }
    for (const auto sw : in.at(sec).switches) {
        auto& w = st.switches[ix(sw)];
        if (w.locked_by != instance.id) continue;
        w.locked_by = RouteInstanceId::none;
        touch(sw);
    }
    // A shunting route's last section, the track or the place behind the signal it leads to, goes with
    // the last of its own: when the move has left the throat for it or the route is cancelled
    // (Route::locks_destination).
    if (index + 1 == r.sections.size() && r.locks_destination()) {
        auto& t = st.sections[ix(r.destination)];
        if (t.locked_by == instance.id) {
            t.locked_by = RouteInstanceId::none;
            t.release_at = 0;
            touch(r.destination);
        }
    }
}

void World::Impl::unlock_all(RouteInstance& instance) {
    for (std::size_t i = 0; i < instance.progress.size(); ++i)
        if (instance.progress[i] < 2) release(instance, i);
}

// A shunting move that goes on past a signal facing it, stands and comes back by that signal
// ("угловой заезд"; testers 2026-12-26) never comes to the rest of its route. The interlocking lets the
// rest go once the move has gone: every section it came to is free again, and it left by a route set from
// a signal of those sections facing the other way, its tail past that signal. Gone any other way (by a
// hand signal), or with cars left standing there, the route waits as before. The signal may stand a throat's
// part with no switch behind the sections it still had (Section::plain): those next to such a one, released as
// its tail left them, are looked at too.
SignalId World::Impl::turned_back_by(const RouteInstance& inst) const {
    const auto& r = in.at(inst.route);
    if (r.kind != RouteKind::shunting || r.beyond_entry || inst.phase != Phase::closed_by_train) return SignalId::none;
    std::vector<SectionId> came;
    std::size_t first = r.sections.size();
    for (std::size_t i = 0; i < r.sections.size(); ++i) {
        if (inst.progress[i] != 1) continue;
        if (st.sections[ix(r.sections[i])].occupancy != Occupancy::free) return SignalId::none;
        came.push_back(r.sections[i]);
        first = std::min(first, i);
    }
    if (came.empty()) return SignalId::none;
    for (; first > 0 && inst.progress[first - 1] == 2; --first) {
        const auto sec = r.sections[first - 1];
        if (!in.at(sec).plain() && !in.at(r.sections[first]).plain()) break;
        if (st.sections[ix(sec)].occupancy != Occupancy::free) break;
        came.push_back(sec);
    }
    // The way the move came to the section before a signal, at the signal's joint where it runs over that.
    const auto came_by = [&](const Signal& signal) {
        int dir = r.dir;
        for (std::size_t i = 0; i < r.path.size(); ++i) {
            const auto& edge = in.edges[r.path[i]];
            if (edge.section != signal.behind) continue;
            dir = r.dir_at(i);
            if (edge.a == signal.node || edge.b == signal.node) break;
        }
        return dir;
    };
    for (const auto& other : st.routes) {
        if (other.phase != Phase::closed_by_train || other.invitation || other.id == inst.id) continue;
        const auto& back = in.at(other.route);
        const auto& signal = in.at(back.start);
        if (!contains(came, signal.behind) || signal.dir == came_by(signal) || other.progress.empty()) continue;
        if (other.progress.front() != 1 && other.progress.front() != 2) continue;
        return back.start;
    }
    return SignalId::none;
}

// 0: it lives; 1: used and to be set again (auto working); 2: over.
static int ended_how(const RouteInstance& instance) {
    return instance.auto_working ? 1 : 2;
}

bool World::Impl::step_instance(RouteInstance& inst) {
    if (inst.phase == Phase::waiting) return false;
    if (inst.phase == Phase::beyond) {
        // Let out by a word (the right track): it is over when the move is back, the track of the stretch and
        // the track before the entry signal free again. A key-staff waits for the ДСП to put it back.
        const auto& way = in.at(inst.route);
        if (beyond_kind(in, st, way.end_signal) != BeyondKind::verbal) return false;
        if (way.destination != SectionId::none && st.sections[ix(way.destination)].occupancy != Occupancy::free) return false;
        const auto sec = in.at(way.end_signal).behind;
        if (sec != SectionId::none && in.at(sec).stretch != StretchId::none)
            for (const auto other : in.at(in.at(sec).stretch).tracks[in.at(sec).stretch_track].sections)
                if (st.sections[ix(other)].occupancy != Occupancy::free) return false;
        say(JournalKind::event, way.station,
            trf("The move is back behind entry signal %s: the stretch's track is free for trains", in.at(way.end_signal).name.c_str()));
        return true;
    }
    const auto& r = in.at(inst.route);
    const auto n = r.sections.size();
    bool changed = false;
    if (inst.phase == Phase::throwing) {
        bool ready = true;
        for (const auto& w : r.switches)
            if (st.switches[ix(w.sw)].position != (w.minus ? Position::minus : Position::plus)) ready = false;
        if (ready) {
            inst.phase = Phase::locked_full;
            changed = true;
        }
    }
    // The train's way through it, in the sections' order.
    for (std::size_t i = 0; i < n; ++i) {
        if (inst.progress[i] != 0) continue;
        if ((i > 0 && inst.progress[i - 1] == 0) || !occupied(r.sections[i])) break;
        inst.progress[i] = 1;
        changed = true;
    }
    if (!inst.beyond_entered && r.beyond != SectionId::none && n > 0 && inst.progress[n - 1] != 0 && occupied(r.beyond)) {
        inst.beyond_entered = true;
        changed = true;
    }
    const bool entered = inst.entered();
    const bool was_used = inst.phase == Phase::closed_by_train;
    if (inst.phase == Phase::cancelling) {
        if (entered && !inst.invitation) {
            // The train has passed the signal: the cancel is off, the route is the train's.
            inst.phase = Phase::closed_by_train;
            inst.timer_until = 0;
            changed = true;
            say(JournalKind::alarm, r.station,
                trf("The cancel of route %s is interrupted: a train has passed signal %s", r.name.c_str(), in.at(r.start).name.c_str()));
        } else if (st.tick >= inst.timer_until) {
            unlock_all(inst);
            say(JournalKind::event, r.station, trf("Route %s is cancelled", r.name.c_str()));
            inst.auto_working = false;
            return true;
        }
    } else if (entered && !inst.invitation && inst.phase != Phase::closed_by_train) {
        // A train signal closes as the head passes it, a shunting one as the tail does.
        const auto& start = in.at(r.start);
        const bool tail_passed = start.behind == SectionId::none || !occupied(start.behind);
        if (r.kind == RouteKind::train || tail_passed) {
            inst.phase = Phase::closed_by_train;
            inst.signal_open = false;
            inst.needs_reopen = false;
            changed = true;
        }
    }
    // Sectional release, two-stage: a section frees once the train has
    // occupied it and the next one, and then left it; in the route's order.
    for (std::size_t i = 0; i < n; ++i) {
        if (inst.progress[i] >= 2) continue;
        if (inst.progress[i] == 0) break;
        const bool last = i + 1 == n;
        bool go = false;
        if (last && r.track_end && !r.to_signal()) {
            go = true; // the train is on the receiving track, the throat is free behind it
        } else {
            const bool next_entered = last ? (r.beyond == SectionId::none || inst.beyond_entered) : inst.progress[i + 1] != 0;
            go = next_entered && st.sections[ix(r.sections[i])].occupancy == Occupancy::free;
        }
        if (!go) break;
        release(inst, i);
        changed = true;
    }
    if (const auto back = turned_back_by(inst); back != SignalId::none) {
        unlock_all(inst);
        say(JournalKind::event, r.station,
            trf("Route %s: the move has gone back by signal %s, the rest of the route is released", r.name.c_str(), in.at(back).name.c_str()));
        inst.auto_working = false;
        return true;
    }
    if (n > 0 && r.beyond_entry && std::all_of(inst.progress.begin(), inst.progress.end(), [](std::uint8_t p) { return p >= 2; })) {
        // «Выезд за входной»: the move is out, its way is free behind it; the permission stands.
        inst.phase = Phase::beyond;
        inst.signal_open = false;
        inst.needs_reopen = false;
        inst.why = {};
        touch(inst);
        if (beyond_kind(in, st, r.end_signal) == BeyondKind::staff)
            say(JournalKind::event, r.station,
                trf("The move from %s has gone out toward entry signal %s; its way is released, the stretch stays locked until the key-staff is put back",
                    in.at(r.start).name.c_str(), in.at(r.end_signal).name.c_str()));
        else
            say(JournalKind::event, r.station,
                trf("The move from %s has gone out toward entry signal %s; its way is released, no train goes onto that track until the move is back",
                    in.at(r.start).name.c_str(), in.at(r.end_signal).name.c_str()));
        return false;
    }
    if (n > 0 && std::all_of(inst.progress.begin(), inst.progress.end(), [](std::uint8_t p) { return p >= 2; })) {
        if (was_used || inst.phase == Phase::closed_by_train) say(JournalKind::event, r.station, trf("Route %s is used and released", r.name.c_str()));
        else {
            say(JournalKind::event, r.station, trf("Route %s is released", r.name.c_str()));
            inst.auto_working = false;
        }
        return true;
    }
    if (changed) touch(inst);
    return false;
}

void World::Impl::progress() {
    const auto now = st.tick;
    for (std::size_t i = 0; i < st.switches.size(); ++i) {
        auto& s = st.switches[i];
        if (s.position != Position::moving || now < s.moving_until) continue;
        s.position = s.minus ? Position::minus : Position::plus;
        s.moving_until = 0;
        touch(static_cast<SwitchId>(i));
    }
    for (std::size_t i = 0; i < st.sections.size(); ++i) {
        auto& s = st.sections[i];
        // A timed release over an unknown section does not run out.
        if (s.release_at == 0 || now < s.release_at || s.occupancy == Occupancy::unknown) continue;
        const auto id = static_cast<SectionId>(i);
        const auto& sec = in.at(id);
        auto* owner = st.instance(s.locked_by);
        bool released = false;
        if (owner) {
            const auto& r = in.at(owner->route);
            for (std::size_t k = 0; k < r.sections.size(); ++k)
                if (r.sections[k] == id) {
                    const bool came = owner->progress[k] != 0;
                    release(*owner, k);
                    if (!came) owner->progress[k] = 3;
                    owner->auto_working = false;
                    touch(*owner);
                    released = true;
                }
        }
        if (!released) {
            s.locked_by = RouteInstanceId::none;
            s.release_at = 0;
            touch(id);
        }
        say(JournalKind::event, sec.station, trf("Section %s is released artificially", sec.name.c_str()));
    }
    for (std::size_t i = 0; i < st.stretches.size(); ++i)
        for (std::size_t t = 0; t < st.stretches[i].size(); ++t) {
            auto& track = st.stretches[i][t];
            if (track.changing_until == 0 || now < track.changing_until) continue;
            track.dir = track.asked;
            track.asked = 0;
            track.changing_until = 0;
            touch(static_cast<StretchId>(i), static_cast<std::uint8_t>(t));
            const auto& stretch = in.stretches[i];
            const auto to = track.dir > 0 ? stretch.b : stretch.a;
            say(JournalKind::event, StationId::none,
                trf("Stretch %s, track %s: the direction is changed, trains run to %s", stretch.name.c_str(), stretch.tracks[t].name.c_str(),
                    to == StationId::none ? tr("the line's end") : in.at(to).name.c_str()));
        }
    std::erase_if(confirmations, [&](const Confirmation& c) { return c.expires < now; });

    struct Again {
        RouteId route;
        Actor by;
        RouteInstanceId series;
    };
    std::vector<Again> again;
    std::vector<RouteInstanceId> ended;
    for (auto& inst : st.routes) {
        if (!step_instance(inst)) continue;
        ended.push_back(inst.id);
        if (ended_how(inst) == 1) again.push_back(Again{inst.route, inst.by, inst.series});
    }
    for (const auto id : ended) {
        unlink(id, st.instance(id)->next);
        std::erase_if(st.routes, [&](const RouteInstance& r) { return r.id == id; });
        log.routes.push_back(id);
    }
    // Auto working: the route is asked again at once, a new instance of its series.
    for (const auto& a : again) {
        const auto id = create(a.route, a.by, 0, a.series, Phase::waiting);
        st.instance(id)->auto_working = true;
    }
}

bool World::Impl::may_open(const RouteInstance& inst, Reason& why) const {
    const auto& r = in.at(inst.route);
    const auto& start = st.signals[ix(r.start)];
    if (start.blocked) {
        why = Reason{ReasonCode::signal_blocked, ref(r.start), {}, -1, false};
        return false;
    }
    if (start.fault == LampFault::permissive) {
        why = Reason{ReasonCode::signal_fault, ref(r.start), {}, -1, false};
        return false;
    }
    for (const auto& w : r.switches) {
        const auto& s = st.switches[ix(w.sw)];
        if (s.position == (w.minus ? Position::minus : Position::plus)) continue;
        why = Reason{ReasonCode::switch_no_control, ref(w.sw), {}, -1, false};
        return false;
    }
    // The whole way before the train is locked by this route: a section the artificial release has taken out
    // of it, or is taking out, closes the signal (rules 15). Behind a shunting move the sections go by themselves.
    bool passed = r.kind == RouteKind::shunting;
    for (std::size_t k = 0; k < r.sections.size() && k < inst.progress.size(); ++k) {
        const auto sec = r.sections[k];
        if (inst.progress[k] >= 2) {
            if (passed && inst.progress[k] == 2) continue;
            why = Reason{ReasonCode::not_locked, ref(sec), {}, -1, false};
            return false;
        }
        passed = false;
        if (st.sections[ix(sec)].release_at == 0) continue;
        why = Reason{ReasonCode::release_running, ref(sec), {}, -1, false};
        return false;
    }
    if (r.locks_destination())
        if (const auto& track = st.sections[ix(r.destination)]; track.locked_by == inst.id && track.release_at != 0) {
            why = Reason{ReasonCode::release_running, ref(r.destination), {}, -1, false};
            return false;
        }
    const bool in_use = !inst.progress.empty() && inst.progress[0] != 0;
    if (r.kind == RouteKind::train) {
        for (const auto sec : r.sections)
            if (occupied(sec)) {
                why = Reason{ReasonCode::section_occupied, ref(sec), {}, -1, true};
                return false;
            }
    } else if (!in_use) {
        for (std::size_t k = 0; k < first_sections(r); ++k)
            if (occupied(r.sections[k])) {
                why = Reason{ReasonCode::section_occupied, ref(r.sections[k]), {}, -1, true};
                return false;
            }
    }
    // A train come onto the other track of a diamond crossing on the way.
    if (r.kind == RouteKind::train || !in_use)
        if (const auto sec = crossing_train(r, inst.route); sec != SectionId::none) {
            why = Reason{ReasonCode::section_occupied, ref(sec), {}, -1, true};
            return false;
        }
    if (r.cls == RouteClass::departure && r.stretch != StretchId::none) {
        const auto& t = st.stretches[ix(r.stretch)][r.stretch_track];
        if (t.changing_until != 0) {
            why = Reason{ReasonCode::stretch_changing, ref(r.stretch, r.stretch_track), {}, -1, true};
            return false;
        }
        if (t.dir != r.end_dir()) {
            why = Reason{ReasonCode::stretch_direction, ref(r.stretch, r.stretch_track), {}, -1, true};
            return false;
        }
        for (const auto sec : r.block)
            if (occupied(sec)) {
                why = Reason{ReasonCode::block_occupied, ref(sec), {}, -1, true};
                return false;
            }
    }
    if (const auto road = road_waits(inst); road != RoadId::none) {
        why = Reason{ReasonCode::crossing_closing, ref(road), {}, -1, true};
        return false;
    }
    return true;
}

bool World::Impl::waits_for_next(const RouteInstance& inst) const {
    if (inst.next == RouteInstanceId::none) return false;
    for (const auto id : st.chain(inst.next)) {
        const auto& next = *st.instance(id);
        if (next.phase != Phase::throwing) continue;
        // Points that have lost their control are not waited for: the signal opens as the next one closed lets it.
        for (const auto& w : in.at(next.route).switches)
            if (st.switches[ix(w.sw)].position == Position::moving) return true;
    }
    return false;
}

void World::Impl::unlink(const RouteInstanceId id, const RouteInstanceId next) {
    for (auto& inst : st.routes)
        if (inst.next == id) {
            inst.next = next;
            touch(inst);
        }
}

// The block past a block signal, up to the next one a block ends at.
bool World::Impl::block_free(const Signal& s) const {
    return !s.block.empty() && std::none_of(s.block.begin(), s.block.end(), [&](const SectionId sec) { return occupied(sec); });
}

bool World::Impl::permits(SignalId id) const {
    if (id == SignalId::none) return true;
    const auto& s = in.at(id);
    const auto& ss = st.signals[ix(id)];
    if (ss.fault == LampFault::permissive && !s.als_only) return false;
    if (s.kind == SignalKind::block) {
        if (s.stretch == StretchId::none) return false;
        const auto& t = st.stretches[ix(s.stretch)][s.stretch_track];
        if (t.dir != s.dir || t.changing_until != 0) return false;
        return block_free(s);
    }
    const auto* inst = st.from_signal(in, id);
    return inst && inst->signal_open && in.at(inst->route).kind == RouteKind::train;
}

// May a train go on past the route's end? Not from a reception onto a track with no signal for trains at its
// far end (RouteSearch::open_ends): it stops at a shunting signal or a buffer there.
bool World::Impl::goes_on(const Route& r) const {
    return r.block_signal == SignalId::none ? r.cls != RouteClass::reception : permits(r.block_signal);
}

// A station track that is not a main one: its number is not a Roman numeral ("3", "4А"; main: "I", "IIА").
static bool side_track(const Section& sec) {
    return !sec.track.empty() && sec.track.find_first_of("IVX") != 0;
}

// The signal is open for a train with two yellows: it is passed at a reduced speed, and the signal
// before it says so with its yellow flashing (РУ-56-2018, p. 13).
bool World::Impl::reduced(SignalId id) const {
    if (id == SignalId::none) return false;
    const auto& s = in.at(id);
    if (s.kind == SignalKind::block || s.kind == SignalKind::shunt) return false;
    const auto* inst = st.from_signal(in, id);
    if (!inst || !inst->signal_open || inst->lit) return false;
    // An exit signal of a side track has no second yellow (two_yellows).
    const auto& r = in.at(inst->route);
    return two_yellows(in, r) || (r.three_yellows && !goes_on(r));
}

static std::size_t lens_count(const Signal& s, const std::string_view lens) {
    std::size_t n = 0;
    for (auto at = s.lenses.find(lens); at != std::string::npos; at = s.lenses.find(lens, at + lens.size())) ++n;
    return n;
}

// A departure onto the wrong track: of a stretch with two tracks or more (a single track has none).
static bool leaves_wrong_way(const Infrastructure& in, const Route& r) {
    return r.cls == RouteClass::departure && r.wrong_track && r.stretch != StretchId::none && in.at(r.stretch).tracks.size() >= 2;
}

// ... where no block signal stands for that way: the train runs there by its cab signal, and the
// exit signal says so with the lunar white (РУ-56-2018, 3.2.4, p. 7). With masts both ways (a
// two-way automatic block, p. 24) the exit signal shows its ordinary aspects.
static bool leaves_by_cab_signal(const Infrastructure& in, const Route& r) {
    if (!leaves_wrong_way(in, r) || r.stretch_track >= in.at(r.stretch).tracks.size()) return false;
    for (const auto id : in.at(r.stretch).tracks[r.stretch_track].signals) {
        const auto& g = in.at(id);
        if (g.kind == SignalKind::block && g.dir == r.end_dir() && !g.als_only && !g.through) return false;
    }
    return true;
}

bool two_yellows(const Infrastructure& in, const Route& r) {
    if (r.kind != RouteKind::train || r.start == SignalId::none) return false;
    const auto& s = in.at(r.start);
    // A mast with lenses for trains and no yellow one never does; one with two yellows and no green has
    // nothing else to open with (rules 19), but for the yellow and the white onto the wrong track.
    const auto yellows = lens_count(s, "Ж"), greens = lens_count(s, "З");
    if (yellows == 0 && greens > 0) return false;
    if (yellows >= 2 && greens == 0 && !leaves_by_cab_signal(in, r)) return true;
    if (!r.diverging) return false;
    return !(r.cls == RouteClass::departure && s.behind != SectionId::none && side_track(in.at(s.behind)));
}

// The aspect as the signal's own mast can light it (rules 19). The document's aspects are those of a mast
// with every lens it speaks of; the routes' authors stand masts with fewer: one of a green alone, one of a
// yellow with the blue that divides a track, one of a yellow and the white for the wrong track. Such a
// mast opens with what it has, as the game's own signal does, and never with a light it has not. The white
// beside the yellow is a departure's alone: a route signal's on such a mast (Немцово's НМ2А onto its track
// II) is one yellow, and its white is its invitation and the shunting.
static Aspect on_mast(const Signal& s, const Route& r, const Aspect a, const bool next_open) {
    const auto yellows = lens_count(s, "Ж"), greens = lens_count(s, "З");
    if (yellows > 0 && greens > 0) return a;
    const bool plain = a == Aspect::green || a == Aspect::yellow || a == Aspect::yellow_flashing;
    const bool white = a == Aspect::green_white || a == Aspect::yellow_white;
    if (!plain && !white) return a;
    if (greens > 0) return white ? Aspect::green_white : Aspect::green;
    if (yellows == 0) return a; // its lenses are not known
    if (white) return Aspect::yellow_white;
    if (r.cls == RouteClass::departure && lens_count(s, "С") == 0 && lens_count(s, "Б") > 0) return Aspect::yellow_white;
    return next_open ? Aspect::yellow_flashing : Aspect::yellow;
}

std::string lenses_shown(const Infrastructure& in, const SignalId signal) {
    const auto& s = in.at(signal);
    std::string lenses = s.lenses;
    const std::string yellow = "Ж", red = "К";
    std::size_t has = 0;
    for (auto at = lenses.find(yellow); at != std::string::npos; at = lenses.find(yellow, at + yellow.size())) ++has;
    if (lenses.empty() || has >= 3) return lenses;
    std::size_t needed = 1;
    for (const auto id : in.routes_from(signal)) {
        const auto& r = in.at(id);
        if (r.three_yellows) needed = 3;
        else if (needed < 2 && two_yellows(in, r)) needed = 2;
    }
    const auto at = lenses.find(red);
    for (auto n = std::max<std::size_t>(has, 1); n < needed; ++n) lenses.insert(at == std::string::npos ? lenses.size() : at + red.size(), yellow);
    return lenses;
}

bool invitation_light(const Signal& signal) { return signal.lenses.empty() || signal.lenses.find("Б") != std::string::npos; }

bool World::Impl::wrong_way(const Route& r) const { return leaves_wrong_way(in, r); }

bool World::Impl::by_cab_signal(const Route& r) const { return leaves_by_cab_signal(in, r); }

// An exit signal has an invitation only onto a double-track stretch with an automatic block, with
// masts or by the cab signal alone (АЛСО) (РУ-56-2018, 9.2, p. 11; the dispatchers among the
// testers: elsewhere, a single track or a semi-automatic block, a train that cannot leave by its
// exit signal leaves by a written permission, form ДУ-50). An automatic block: a block's border on
// that track of the stretch. A stretch that leads out of the line (no station at its other end)
// is taken by its tracks alone: what its block is the line does not say.
bool World::Impl::invitation_out(const Route& r) const {
    if (r.cls != RouteClass::departure || r.stretch == StretchId::none) return true;
    const auto& stretch = in.at(r.stretch);
    if (stretch.tracks.size() < 2 || r.stretch_track >= stretch.tracks.size()) return false;
    if (stretch.a == StationId::none || stretch.b == StationId::none) return true;
    for (const auto id : stretch.tracks[r.stretch_track].signals)
        if (in.at(id).kind == SignalKind::block && !in.at(id).through) return true;
    return false;
}

Aspect World::Impl::aspect(SignalId id) const {
    const auto& s = in.at(id);
    const auto& ss = st.signals[ix(id)];
    Aspect a = Aspect::red;
    if (s.kind == SignalKind::block) {
        if (s.stretch == StretchId::none || s.through) return Aspect::off;
        const auto& t = st.stretches[ix(s.stretch)][s.stretch_track];
        // Against the stretch's direction its signals are dark.
        if (t.dir != s.dir || t.changing_until != 0) return Aspect::off;
        if (!block_free(s) || ss.fault == LampFault::permissive) {
            a = Aspect::red;
        } else if (s.block_next != SignalId::none && !permits(s.block_next)) {
            a = Aspect::yellow;
            // The next one's red lamp has burnt out: the red moves back to this one.
            const auto& next = in.at(s.block_next);
            if (next.kind == SignalKind::block && !next.als_only && st.signals[ix(s.block_next)].fault == LampFault::red) a = Aspect::red;
        } else {
            // Before an entry signal open onto a side track: the yellow flashing (РУ-56-2018, p. 13).
            a = reduced(s.block_next) ? Aspect::yellow_flashing : Aspect::green;
        }
    } else {
        const auto* inst = st.from_signal(in, id);
        if (inst && inst->lit) return Aspect::invitation;
        // Onto a depot's track: green for the route that leads there, its own or one that comes past it, till the
        // move is on the track (rules 21).
        if (s.inward) {
            const bool open = (inst && inst->signal_open) || std::any_of(st.routes.begin(), st.routes.end(), [&](const RouteInstance& i) {
                const auto& r = in.at(i.route);
                return r.kind == RouteKind::shunting && !r.beyond_entry && r.next_signal == id && i.opened && !i.invitation &&
                       (i.phase == Phase::open ? i.signal_open : i.phase == Phase::closed_by_train);
            });
            a = open ? Aspect::green : Aspect::red;
            return a == Aspect::red && ss.fault == LampFault::red ? Aspect::off : a;
        }
        if (!inst || !inst->signal_open) {
            a = s.kind == SignalKind::shunt ? Aspect::blue : Aspect::red;
        } else {
            const auto& r = in.at(inst->route);
            if (r.kind == RouteKind::shunting) {
                a = Aspect::white;
            } else {
                // РУ-56-2018 (the pages are the document's). Over a switch's minus: two yellows, the
                // upper one flashing when the next signal is open (p. 13); but an exit signal of a side
                // track has one yellow and the green for that too (pp. 13, 21). Straight: the yellow,
                // the green, and the yellow flashing when the next signal is open with two yellows
                // (p. 13). A departure onto the wrong track, run there by the cab signal: the same
                // with the lunar white (3.2.4, p. 7; pp. 14, 21, 66). Onto a part of a track up to the
                // closed signal that divides it: three yellows (docs/native-signalling.md). A mast
                // without a green or a yellow lens: what it has (on_mast).
                const bool next_open = goes_on(r);
                if (r.three_yellows && !next_open) a = Aspect::three_yellow;
                else if (two_yellows(in, r)) a = next_open ? Aspect::two_yellow_flashing : Aspect::two_yellow;
                else if (!next_open) a = Aspect::yellow;
                else a = reduced(r.block_signal) ? Aspect::yellow_flashing : Aspect::green;
                if (by_cab_signal(r)) a = with_white(a);
                a = on_mast(s, r, a, next_open);
            }
        }
    }
    if (a == Aspect::red && ss.fault == LampFault::red) return Aspect::off;
    return a;
}

static const char* aspect_words(Aspect a) {
    switch (a) {
    case Aspect::yellow: return tr("one yellow");
    case Aspect::two_yellow: return tr("two yellows");
    case Aspect::three_yellow: return tr("three yellows");
    case Aspect::two_yellow_flashing: return tr("two yellows, the upper one flashing");
    case Aspect::green: return tr("green (a signal's light)");
    case Aspect::white: return tr("lunar white");
    case Aspect::yellow_flashing: return tr("one yellow flashing");
    case Aspect::yellow_white: return tr("one yellow and the lunar white");
    case Aspect::green_white: return tr("green and the lunar white");
    case Aspect::two_yellow_white: return tr("two yellows and the lunar white");
    case Aspect::two_yellow_flashing_white: return tr("two yellows, the upper one flashing, and the lunar white");
    default: return tr("closed (a signal)");
    }
}

void World::Impl::signals() {
    std::vector<RouteInstanceId> opened;
    for (auto& inst : st.routes) {
        const auto& r = in.at(inst.route);
        const bool standing = inst.phase == Phase::locked_full || inst.phase == Phase::open;
        if (inst.invitation) {
            const bool lit = standing && inst.beat_at != 0 && st.tick - inst.beat_at <= settings.invitation_beat;
            if (lit != inst.lit) {
                inst.lit = lit;
                touch(inst);
                if (lit) say(JournalKind::event, r.station, trf("The invitation at %s is lit", in.at(r.start).name.c_str()));
                else say(JournalKind::event, r.station, trf("The invitation at %s is out", in.at(r.start).name.c_str()));
            }
            continue;
        }
        if (!standing) {
            if (inst.signal_open && inst.phase != Phase::closed_by_train) {
                inst.signal_open = false;
                touch(inst);
            }
            continue;
        }
        Reason why;
        const bool can = may_open(inst, why);
        if (can && (!inst.needs_reopen || inst.auto_working)) {
            if (!inst.signal_open && !waits_for_next(inst)) {
                inst.signal_open = true;
                inst.opened = true;
                inst.needs_reopen = false;
                inst.phase = Phase::open;
                inst.why = {};
                touch(inst);
                opened.push_back(inst.id);
            }
        } else if (!can) {
            if (inst.signal_open) {
                inst.signal_open = false;
                inst.needs_reopen = true;
                inst.phase = Phase::locked_full;
                inst.why = why;
                touch(inst);
                say(JournalKind::alarm, r.station,
                    trf("Signal %s has closed: %s", in.at(r.start).name.c_str(), describe(why, in, &st).c_str()));
            } else if (!(inst.why == why)) {
                inst.why = why;
                touch(inst);
            }
        }
    }
    for (std::size_t i = 0; i < in.signals.size(); ++i) {
        const auto id = static_cast<SignalId>(i);
        const auto a = aspect(id);
        if (st.signals[i].shown == a) continue;
        st.signals[i].shown = a;
        touch(id);
    }
    for (const auto id : opened) {
        const auto* inst = st.instance(id);
        if (!inst) continue;
        const auto& r = in.at(inst->route);
        say(JournalKind::event, r.station,
            trf("Signal %s is open: %s", in.at(r.start).name.c_str(), aspect_words(st.signals[ix(r.start)].shown)));
    }
}

World::World(std::shared_ptr<const Infrastructure> infra, const Settings& settings, std::uint64_t seed)
    : impl_(std::make_unique<Impl>(std::move(infra), settings, seed)) {}

World::~World() = default;

const Infrastructure& World::infrastructure() const {
    return impl_->in;
}
std::shared_ptr<const Infrastructure> World::infrastructure_ptr() const {
    return impl_->infra;
}
const State& World::state() const {
    return impl_->st;
}
const Settings& World::settings() const {
    return impl_->settings;
}

void World::submit(Command command) {
    impl_->inbox.push_back(std::move(command));
}

void World::tick(const Field& field, TickOutput& out) {
    auto& m = *impl_;
    out = {};
    m.out = &out;
    ++m.st.tick;
    m.field(field);
    m.progress();
    m.retry_waiting();
    const auto inbox = std::move(m.inbox);
    m.inbox.clear();
    for (const auto& command : inbox) out.replies.push_back(m.handle(command));
    m.return_traps();
    m.roads();
    m.signals();
    m.log.sort();
    out.changes = std::move(m.log);
    m.log.clear();
    m.out = nullptr;
}

World::Preview World::preview(const SetRoute& request) const {
    Preview p;
    if (request.compound) {
        p.chain = impl_->find_chain(request, p.reasons);
        if (!p.chain.empty()) p.route = p.chain.front();
        return p;
    }
    const auto* route = impl_->find_route(request);
    if (!route) {
        // A request that names nothing (off a wire) gets a reason about no object.
        p.reasons.push_back(Reason{ReasonCode::no_path, request.start != SignalId::none ? ref(request.start) : ObjectRef{},
                                   request.end.signal != SignalId::none    ? ref(request.end.signal)
                                   : request.end.section != SectionId::none ? ref(request.end.section)
                                                                            : ObjectRef{},
                                   -1, false});
        return p;
    }
    p.route = static_cast<RouteId>(route - impl_->in.routes.data());
    impl_->check(*route, false, RouteInstanceId::none, p.reasons);
    return p;
}

std::vector<RouteId> World::routes_from(SignalId start, RouteKind kind) const {
    std::vector<RouteId> found;
    for (const auto id : impl_->in.routes_from(start))
        if (impl_->in.at(id).kind == kind) found.push_back(id);
    return found;
}

void World::set_rules(bool professional) {
    auto& m = *impl_;
    if (m.st.professional == professional) return;
    m.st.professional = professional;
    const auto throw_time = professional ? professional_settings().switch_throw : game_settings().switch_throw;
    m.settings.switch_throw = throw_time;
    m.log.flags = true;
}

void World::set_dnc_present(bool present) {
    for (std::size_t i = 0; i < impl_->st.stations.size(); ++i) set_dnc(static_cast<StationId>(i), present);
}

// Who answers for a station is no command's matter: the station's revision stays (a line-wide
// change leaves a state of before the dispatch sections with the revisions it had).
void World::set_dnc(StationId station, bool present) {
    auto& s = impl_->st.stations[ix(station)];
    if (s.dnc == present) return;
    s.dnc = present;
    impl_->log.stations.push_back(station);
}

void World::set_switch(const SwitchId sw, const bool minus) {
    if (ix(sw) >= impl_->st.switches.size()) return;
    auto& s = impl_->st.switches[ix(sw)];
    if (s.minus == minus && s.position != Position::moving) return;
    s.minus = minus;
    s.moving_until = 0;
    if (s.position != Position::lost) s.position = minus ? Position::minus : Position::plus;
    impl_->touch(sw);
}

void World::set_control(StationId station, Control control, std::uint32_t user) {
    auto& s = impl_->st.stations[ix(station)];
    if (s.control == control && s.user == user) return;
    s.control = control;
    s.user = user;
    impl_->touch(station);
}

void World::set_compound(const StationId station, const bool on) {
    auto& s = impl_->st.stations[ix(station)];
    if (s.compound == on) return;
    s.compound = on;
    impl_->touch(station);
}

} // namespace openrts::signalling
