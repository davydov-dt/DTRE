// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The last minutes of a world (include/openrts/signalling/history.hpp): keeping them and playing them again. Its
// text is with the other canonical forms (canonical.cpp).

#include <openrts/signalling/history.hpp>

#include "model.hpp"

#include <openrts/signalling/canonical.hpp>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <map>

namespace openrts::signalling {

namespace {

// The metres a train covers of an edge, as far as the interlocking asks of them: on which side of each of the
// edge's level crossings its end lies, or right at it (road_crossings.cpp: it only compares the two). Any place that
// lies the same way from all of them does; between two of them it is the nearest one past the first.
std::int32_t placed(const std::vector<std::int32_t>& roads, const std::int32_t mm) {
    const auto it = std::lower_bound(roads.begin(), roads.end(), mm);
    if (it != roads.end() && *it == mm) return mm;
    return it == roads.begin() ? roads.front() - 1 : *std::prev(it) + 1;
}

// By edge, in order.
std::vector<std::vector<std::int32_t>> roads_by_edge(const Infrastructure& in) {
    std::vector<std::vector<std::int32_t>> roads(in.edges.size());
    for (const auto& road : in.road_crossings)
        for (const auto& place : road.places)
            if (place.edge < roads.size()) roads[place.edge].push_back(place.at_mm);
    for (auto& list : roads) {
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    }
    return roads;
}

HistoryField::Train* find(HistoryField& field, const TrainId train, const std::uint16_t part) {
    for (auto& t : field.trains)
        if (t.extent.train == train && t.part == part) return &t;
    return nullptr;
}

std::int32_t length(const Infrastructure& in, const std::uint32_t edge) {
    return edge < in.edges.size() ? in.edges[edge].length_mm : 0;
}

// What a train's move makes of the field.
void apply(const Infrastructure& in, HistoryField& field, const HistoryTrain& move) {
    auto* t = find(field, move.train, move.part);
    if (move.gone) {
        if (t) field.trains.erase(field.trains.begin() + (t - field.trains.data()));
        return;
    }
    if (!t) {
        t = &field.trains.emplace_back();
        t->part = move.part;
        t->extent.train = move.train;
    }
    auto& e = t->extent;
    const auto from = std::min<std::size_t>(move.cut_head, e.edges.size());
    const auto to = std::max(from, e.edges.size() - std::min<std::size_t>(move.cut_tail, e.edges.size()));
    std::vector<std::uint32_t> edges = move.head;
    edges.insert(edges.end(), e.edges.begin() + static_cast<std::ptrdiff_t>(from), e.edges.begin() + static_cast<std::ptrdiff_t>(to));
    edges.insert(edges.end(), move.tail.begin(), move.tail.end());
    e.edges = std::move(edges);
    e.number = move.number;
    e.kind = move.kind;
    e.dir = move.dir;
    e.standing = move.standing;
    e.certain = move.certain;
    e.covers.clear();
    if (!move.covers.empty()) {
        for (const auto edge : e.edges) e.covers.push_back({0, length(in, edge)});
        for (const auto& c : move.covers)
            if (c.at < e.covers.size()) e.covers[c.at] = {c.low_mm, c.high_mm};
    }
}

std::size_t bytes_of(const HistoryTrain& t) {
    return sizeof(HistoryInput) + (t.head.capacity() + t.tail.capacity()) * sizeof(std::uint32_t) + t.covers.capacity() * sizeof(HistoryTrain::Cover);
}
std::size_t bytes_of(const HistoryFaults& f) {
    return sizeof(HistoryInput) + (f.no_control.capacity() + f.run_through.capacity()) * sizeof(SwitchId) + f.lamps.capacity() * sizeof(f.lamps[0]) +
           f.seen.capacity() * sizeof(f.seen[0]);
}
std::size_t bytes_of(const Command& c) {
    std::size_t bytes = sizeof(HistoryInput) + c.reason.capacity() + c.actor.districts.capacity() * sizeof(c.actor.districts[0]);
    if (const auto* set = std::get_if<SetRoute>(&c.body)) bytes += set->source.capacity() + set->chain.capacity() * sizeof(RouteId);
    if (const auto* release = std::get_if<ArtificialRelease>(&c.body)) bytes += release->sections.capacity() * sizeof(SectionId);
    return bytes;
}
std::size_t bytes_of(const HistoryBase& b) {
    std::size_t bytes = sizeof(HistoryBase) + memory_of(*b.world) + b.lights.capacity() * sizeof(HistoryLights) + b.cases.capacity() * sizeof(HistoryCase);
    for (const auto& t : b.field.trains)
        bytes += sizeof(HistoryField::Train) + t.extent.edges.capacity() * sizeof(std::uint32_t) + t.extent.covers.capacity() * sizeof(t.extent.covers[0]);
    return bytes;
}

} // namespace

// --- Keeping it

History::History(const World& world, const std::int64_t start_s, const Options options)
    : world_(world), options_(options), roads_(roads_by_edge(world.infrastructure())), lights_(world.infrastructure().signals.size()),
      lit_(world.infrastructure().signals.size(), 0), start_s_(start_s) {
    begin();
}

void History::begin() {
    const auto began = std::chrono::steady_clock::now();
    auto part = std::make_shared<Part>();
    auto& base = part->base;
    base.world = world_.copy();
    base.field = field_;
    base.cases = cases_;
    base.start_s = start_s_;
    for (std::size_t i = 0; i < lights_.size(); ++i)
        if (lit_[i]) base.lights.push_back({static_cast<SignalId>(i), lights_[i]});
    part->base_bytes = bytes_of(base);
    part->bytes = part->base_bytes;
    bytes_ += part->bytes;
    parts_.push_back(std::move(part));
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    ++bases_;
    base_ms_ += ms;
    base_ms_max_ = std::max(base_ms_max_, ms);
}

void History::trim() {
    const auto now = world_.state().tick;
    while (parts_.size() > 1 && now - parts_[1]->base.tick() >= options_.keep) {
        bytes_ -= parts_.front()->bytes;
        parts_.erase(parts_.begin());
    }
    while (parts_.size() > 1 && bytes_ > options_.most_bytes) {
        bytes_ -= parts_.front()->bytes;
        parts_.erase(parts_.begin());
        cut_short_ = true;
    }
}

void History::put(HistoryInput input, const std::size_t bytes) {
    parts_.back()->inputs.push_back(std::move(input));
    parts_.back()->bytes += bytes;
    bytes_ += bytes;
}

void History::put(HistorySeen seen, const std::size_t bytes) {
    parts_.back()->seen.push_back(std::move(seen));
    parts_.back()->bytes += bytes;
    bytes_ += bytes;
}

void History::on_setting(const WorldSetting& setting) {
    put(HistoryInput{world_.state().tick, setting}, sizeof(HistoryInput));
}

void History::on_tick(const Field& field, const std::vector<Command>& commands) {
    const auto now = world_.state().tick;
    // One part alone with too much in it is cut too, so that its beginning can go.
    if (now - parts_.back()->base.tick() >= options_.base_every || (parts_.back()->bytes > options_.most_bytes / 4 && now != parts_.back()->base.tick())) {
        begin();
        trim();
    }
    const auto& in = world_.infrastructure();
    // The trains, by their number and which extent of it they are.
    std::vector<char> here(field_.trains.size(), 0);
    for (std::size_t n = 0; n < field.extents.size(); ++n) {
        const auto& e = field.extents[n];
        std::uint16_t part = 0;
        for (std::size_t k = 0; k < n; ++k)
            if (field.extents[k].train == e.train) ++part;
        auto* had = find(field_, e.train, part);
        if (had) here[static_cast<std::size_t>(had - field_.trains.data())] = 1;
        // Its covers of the edges that have a crossing, as they are kept.
        std::vector<HistoryTrain::Cover> covers;
        for (std::size_t i = 0; i < e.covers.size() && i < e.edges.size(); ++i) {
            if (e.edges[i] >= roads_.size() || roads_[e.edges[i]].empty()) continue;
            const auto& roads = roads_[e.edges[i]];
            covers.push_back({static_cast<std::uint16_t>(i), placed(roads, e.covers[i][0]), placed(roads, e.covers[i][1])});
        }
        const auto covered = [&] {
            // The edges with a crossing are the same (the edges are), so the kept ones stand in the same places.
            for (const auto& c : covers)
                if (c.at >= had->extent.covers.size() || had->extent.covers[c.at][0] != c.low_mm || had->extent.covers[c.at][1] != c.high_mm) return false;
            return !covers.empty() || had->extent.covers.empty();
        };
        if (had && had->extent.edges == e.edges && had->extent.standing == e.standing && had->extent.dir == e.dir && had->extent.kind == e.kind &&
            had->extent.certain == e.certain && had->extent.number == e.number && covered())
            continue;
        HistoryTrain move;
        move.train = e.train;
        move.part = part;
        move.number = e.number;
        move.kind = e.kind;
        move.dir = e.dir;
        move.standing = e.standing;
        move.certain = e.certain;
        move.covers = std::move(covers);
        // The run of edges that stays: from the head's old place in the new list, or from the new head's in the old one.
        static const std::vector<std::uint32_t> none;
        const auto& was = had ? had->extent.edges : none;
        std::size_t in_was = was.size(), in_new = 0, same = 0;
        if (!was.empty() && !e.edges.empty()) {
            if (const auto it = std::find(e.edges.begin(), e.edges.end(), was.front()); it != e.edges.end()) {
                in_was = 0;
                in_new = static_cast<std::size_t>(it - e.edges.begin());
            } else if (const auto at = std::find(was.begin(), was.end(), e.edges.front()); at != was.end()) {
                in_was = static_cast<std::size_t>(at - was.begin());
                in_new = 0;
            }
            while (in_was + same < was.size() && in_new + same < e.edges.size() && was[in_was + same] == e.edges[in_new + same]) ++same;
        }
        if (same == 0) in_was = was.size(), in_new = 0;
        move.cut_head = static_cast<std::uint16_t>(in_was);
        move.cut_tail = static_cast<std::uint16_t>(same == 0 ? 0 : was.size() - in_was - same);
        move.head.assign(e.edges.begin(), e.edges.begin() + static_cast<std::ptrdiff_t>(in_new));
        move.tail.assign(e.edges.begin() + static_cast<std::ptrdiff_t>(in_new + same), e.edges.end());
        apply(in, field_, move);
        if (!had) here.push_back(1);
        const auto bytes = bytes_of(move);
        put(HistoryInput{now, std::move(move)}, bytes);
    }
    for (std::size_t i = field_.trains.size(); i-- > 0;) {
        if (here[i]) continue;
        HistoryTrain gone;
        gone.train = field_.trains[i].extent.train;
        gone.part = field_.trains[i].part;
        gone.gone = true;
        apply(in, field_, gone);
        put(HistoryInput{now, std::move(gone)}, sizeof(HistoryInput));
    }
    if (field.no_control != field_.faults.no_control || field.run_through != field_.faults.run_through || field.lamp_faults != field_.faults.lamps ||
        field.seen != field_.faults.seen) {
        field_.faults = {field.no_control, field.run_through, field.lamp_faults, field.seen};
        put(HistoryInput{now, field_.faults}, bytes_of(field_.faults));
    }
    if (!field.thrown.empty()) put(HistoryInput{now, HistoryThrown{field.thrown}}, sizeof(HistoryInput) + field.thrown.size() * sizeof(field.thrown[0]));
    for (const auto& c : commands) put(HistoryInput{now, c}, bytes_of(c));
}

void History::lights(const SignalId signal, const GameSignal& game) {
    if (ix(signal) >= lights_.size() || (lit_[ix(signal)] && lights_[ix(signal)] == game)) return;
    lit_[ix(signal)] = 1;
    lights_[ix(signal)] = game;
    put(HistorySeen{world_.state().tick, HistoryLights{signal, game}}, sizeof(HistorySeen));
}

void History::seen(HistoryCase one) {
    std::erase_if(cases_, [&](const HistoryCase& c) { return c.number == one.number; });
    if (!one.over) cases_.push_back(one);
    const auto bytes = sizeof(HistorySeen) + one.cause.capacity();
    put(HistorySeen{world_.state().tick, std::move(one)}, bytes);
}

void History::clock(const std::int64_t start_s) {
    if (start_s == start_s_) return;
    start_s_ = start_s;
    put(HistorySeen{world_.state().tick, HistoryClock{start_s}}, sizeof(HistorySeen));
}

HistoryRecord History::record() const {
    HistoryRecord r;
    r.infra = world_.infrastructure_ptr();
    r.rules = rules_version;
    r.base = parts_.front()->base;
    std::size_t inputs = 0, seen = 0;
    for (const auto& part : parts_) {
        inputs += part->inputs.size();
        seen += part->seen.size();
    }
    r.inputs.reserve(inputs);
    r.seen.reserve(seen);
    for (const auto& part : parts_) {
        r.inputs.insert(r.inputs.end(), part->inputs.begin(), part->inputs.end());
        r.seen.insert(r.seen.end(), part->seen.begin(), part->seen.end());
    }
    r.end_world = world_.copy();
    r.end = world_.state().tick;
    r.cut_short = cut_short_ && r.end - r.base.tick() < options_.keep;
    return r;
}

History::Size History::size() const {
    Size s;
    s.from = parts_.front()->base.tick();
    s.to = world_.state().tick;
    s.bases = parts_.size();
    s.bytes = bytes_ + sizeof(History) + lights_.capacity() * sizeof(GameSignal) + roads_.capacity() * sizeof(roads_[0]);
    for (const auto& part : parts_) {
        s.inputs += part->inputs.size();
        s.seen += part->seen.size();
        s.base_bytes += part->base_bytes;
    }
    s.cut_short = cut_short_ && s.to - s.from < options_.keep;
    s.base_ms = bases_ ? base_ms_ / static_cast<double>(bases_) : 0.0;
    s.base_ms_max = base_ms_max_;
    return s;
}

// --- Playing it again

struct HistoryPlayer::Impl {
    HistoryRecord record;
    Tick places_every = 0;
    World world;
    HistoryField field;
    std::vector<GameSignal> lights;
    std::vector<char> lit;
    std::vector<HistoryCase> cases;
    std::int64_t start_s = 0;
    std::size_t next_input = 0, next_seen = 0;
    TickOutput out;
    Field given; // the field as the world takes it
    // A place to come back to.
    struct Place {
        HistoryBase at;
        std::size_t next_input = 0, next_seen = 0;
    };
    std::map<Tick, Place> places;

    Impl(HistoryRecord r, const Tick every)
        : record(std::move(r)), places_every(every), world(record.infra, Settings{}, 1), lights(record.infra->signals.size()), lit(record.infra->signals.size(), 0) {
        restore({record.base, 0, 0});
        see(); // what was seen with the base's own state
        keep();
    }
    void restore(const Place& p) {
        world.assign(*p.at.world);
        field = p.at.field;
        cases = p.at.cases;
        start_s = p.at.start_s;
        std::fill(lit.begin(), lit.end(), char{0});
        for (const auto& l : p.at.lights) set(l);
        next_input = p.next_input;
        next_seen = p.next_seen;
        out = {};
    }
    void set(const HistoryLights& l) {
        if (ix(l.signal) >= lights.size()) return;
        lights[ix(l.signal)] = l.game;
        lit[ix(l.signal)] = 1;
    }
    void keep() {
        const auto now = world.state().tick;
        if (places.contains(now)) return;
        Place p;
        p.at.world = world.copy();
        p.at.field = field;
        p.at.cases = cases;
        p.at.start_s = start_s;
        for (std::size_t i = 0; i < lights.size(); ++i)
            if (lit[i]) p.at.lights.push_back({static_cast<SignalId>(i), lights[i]});
        p.next_input = next_input;
        p.next_seen = next_seen;
        places.emplace(now, std::move(p));
    }
    void see() {
        const auto now = world.state().tick;
        for (; next_seen < record.seen.size() && record.seen[next_seen].tick <= now; ++next_seen) {
            const auto& what = record.seen[next_seen].what;
            if (const auto* l = std::get_if<HistoryLights>(&what)) {
                set(*l);
            } else if (const auto* c = std::get_if<HistoryCase>(&what)) {
                std::erase_if(cases, [&](const HistoryCase& other) { return other.number == c->number; });
                if (!c->over) cases.push_back(*c);
            } else {
                start_s = std::get<HistoryClock>(what).start_s;
            }
        }
    }
    bool step() {
        const auto now = world.state().tick;
        if (now >= record.end) return false;
        given.thrown.clear();
        for (; next_input < record.inputs.size() && record.inputs[next_input].tick <= now; ++next_input) {
            const auto& what = record.inputs[next_input].what;
            if (const auto* c = std::get_if<Command>(&what)) world.submit(*c);
            else if (const auto* t = std::get_if<HistoryTrain>(&what)) apply(*record.infra, field, *t);
            else if (const auto* f = std::get_if<HistoryFaults>(&what)) field.faults = *f;
            else if (const auto* p = std::get_if<HistoryThrown>(&what)) given.thrown = p->points;
            else world.set(std::get<WorldSetting>(what));
        }
        given.extents.clear();
        for (const auto& t : field.trains) given.extents.push_back(t.extent);
        given.no_control = field.faults.no_control;
        given.run_through = field.faults.run_through;
        given.lamp_faults = field.faults.lamps;
        given.seen = field.faults.seen;
        world.tick(given, out);
        see();
        if (places_every != 0 && (world.state().tick - record.base.tick()) % places_every == 0) keep();
        return true;
    }
};

HistoryPlayer::HistoryPlayer(HistoryRecord record, const Tick places) : impl_(std::make_unique<Impl>(std::move(record), places)) {}
HistoryPlayer::~HistoryPlayer() = default;

const HistoryRecord& HistoryPlayer::record() const noexcept { return impl_->record; }
Tick HistoryPlayer::begin() const noexcept { return impl_->record.base.tick(); }
Tick HistoryPlayer::end() const noexcept { return impl_->record.end; }
Tick HistoryPlayer::tick() const noexcept { return impl_->world.state().tick; }
const World& HistoryPlayer::world() const noexcept { return impl_->world; }
const GameSignal* HistoryPlayer::game(const SignalId signal) const {
    return ix(signal) < impl_->lit.size() && impl_->lit[ix(signal)] ? &impl_->lights[ix(signal)] : nullptr;
}
const std::vector<HistoryCase>& HistoryPlayer::cases() const noexcept { return impl_->cases; }
std::int64_t HistoryPlayer::start_s() const noexcept { return impl_->start_s; }
const HistoryField& HistoryPlayer::field() const noexcept { return impl_->field; }
bool HistoryPlayer::step() { return impl_->step(); }
void HistoryPlayer::watch(WorldWatcher* const watcher) { impl_->world.set_watcher(watcher); }
const TickOutput& HistoryPlayer::last() const noexcept { return impl_->out; }

void HistoryPlayer::seek(Tick to) {
    to = std::clamp(to, begin(), std::max(begin(), end()));
    if (to == tick()) return;
    // From the nearest place kept before it, unless going on from here is nearer.
    auto place = std::prev(impl_->places.upper_bound(to));
    if (to < tick() || place->first > tick()) impl_->restore(place->second);
    while (tick() < to && impl_->step()) {
    }
}

bool HistoryPlayer::same_end() const {
    const auto& r = impl_->record;
    return !r.end_world || canonical_text(impl_->world.save()) == canonical_text(world_value(*r.end_world, *r.infra));
}

void change_sources(HistoryRecord& record, const std::function<std::string(const std::string&)>& change) {
    const auto in = [&](std::shared_ptr<const WorldCopy>& world) {
        if (!world) return;
        auto copy = std::make_shared<WorldCopy>(*world);
        for (auto& inst : copy->st.routes)
            if (!inst.source.empty()) inst.source = change(inst.source);
        world = std::move(copy);
    };
    in(record.base.world);
    in(record.end_world);
    for (auto& input : record.inputs)
        if (auto* command = std::get_if<Command>(&input.what))
            if (auto* set = std::get_if<SetRoute>(&command->body); set && !set->source.empty()) set->source = change(set->source);
}

std::vector<std::string> repeat_difference(const HistoryRecord& record, const std::size_t limit) {
    HistoryPlayer player(record, 0);
    while (player.step()) {
    }
    if (player.same_end()) return {};
    auto lines = text_difference(canonical_text(world_value(*record.end_world, *record.infra)), canonical_text(player.world().save()), limit);
    if (lines.empty()) lines.push_back("the same lines in another order");
    return lines;
}

} // namespace openrts::signalling
