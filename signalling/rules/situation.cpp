// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// What the aspect table is asked with (include/openrts/signalling/aspect_table.hpp): the facts of a signal on its
// line, by the infrastructure and the state alone. A fact is worked out when the table asks for it.

#include "aspect_round.hpp"
#include "block_signal.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

namespace openrts::signalling {

namespace {

std::uint8_t yes(const bool value) { return value ? 1 : 0; }

SignalPart part_of(const Signal& s) {
    if (s.kind == SignalKind::block) return SignalPart::block;
    if (s.inward) return SignalPart::depot;
    switch (s.kind) {
    case SignalKind::entry: return SignalPart::entry;
    case SignalKind::shunt: return SignalPart::shunt;
    case SignalKind::route: return SignalPart::route;
    default: return SignalPart::exit;
    }
}

std::uint8_t lens(const Signal& s, const std::string_view letter) {
    std::size_t n = 0;
    for (auto at = s.lenses.find(letter); at != std::string::npos; at = s.lenses.find(letter, at + letter.size())) ++n;
    return static_cast<std::uint8_t>(std::min<std::size_t>(n, 2));
}
// Lenses not written (a line that gives none) are none of any: no replacement of the mast is for them.
std::uint8_t mast_fact(const Signal& s, const Fact f) {
    switch (f) {
    case Fact::yellow: return lens(s, "Ж");
    case Fact::green: return yes(lens(s, "З") > 0);
    case Fact::blue: return yes(lens(s, "С") > 0);
    default: return yes(lens(s, "Б") > 0);
    }
}

// A station track that is not a main one: its number is not a Roman numeral ("3", "4А"; main: "I", "IIА").
bool side_track(const Section& sec) { return !sec.track.empty() && sec.track.find_first_of("IVX") != 0; }

std::uint8_t train_route_fact(const Infrastructure& in, const Route& r, const Fact f) {
    const bool departure = r.cls == RouteClass::departure;
    switch (f) {
    case Fact::way: return yes(departure);
    case Fact::part: return yes(r.three_yellows);
    case Fact::cab: return yes(leaves_by_cab_signal(in, r));
    case Fact::diverging: return yes(r.diverging);
    default: { // side_track
        const auto behind = r.start == SignalId::none ? SectionId::none : in.at(r.start).behind;
        return yes(behind != SectionId::none && side_track(in.at(behind)));
    }
    }
}

bool lets_past(const Infrastructure& in, const State& st, const SignalId id, const RouteInstance* const inst) {
    const auto& s = in.at(id);
    if (s.kind == SignalKind::block) return past_block_signal(in, st, id, [](const bool met, ReasonCode, const ObjectRef&, const ObjectRef&, bool) { return met; });
    if (st.signals[ix(id)].fault == LampFault::permissive && !s.als_only) return false;
    return inst && inst->signal_open && in.at(inst->route).kind == RouteKind::train;
}

// The next signal's by its lamps, where others light it (State::seen); open: they do not, or it says no less than ours.
Seen seen_of(const State& st, const SignalId id) {
    for (const auto& [signal, seen] : st.seen)
        if (signal == id) return seen;
    return Seen::open;
}

} // namespace

// A signal's facts now.
struct SignalNow {
    const AspectTable& table;
    const Infrastructure& in;
    const State& st;
    SignalId id;
    const AspectRound* round = nullptr; // it has the routes by their signals, the trees' beginnings
    const Signal& s = in.at(id);
    const RouteInstance* inst = set_from(id);

    [[nodiscard]] const RouteInstance* set_from(const SignalId signal) const {
        if (in.at(signal).kind == SignalKind::block) return nullptr;
        return round ? round->set_[ix(signal)] : st.from_signal(in, signal);
    }
    [[nodiscard]] bool next_reduced() const {
        const auto n = next();
        if (n == SignalId::none) return false;
        if (!st.seen.empty() && seen_of(st, n) == Seen::reduced) return true;
        if (!round) return table.reduces(SignalNow{table, in, st, n});
        const auto from = round->start_[ix(n)].reducing;
        // Most of the next signals are block ones, whose lights ask for no speed: nothing to look at.
        return ((from & AspectTable::Tree::leaf) != 0 ? from & ~AspectTable::Tree::leaf : table.reducing_.answer(SignalNow{table, in, st, n, round}, from)) == 2;
    }

    // Of a four-aspect block's masts alone, so by all the questions there are.
    [[nodiscard]] bool next_last() const {
        const auto n = next();
        return n != SignalId::none && table.last(SignalNow{table, in, st, n, round});
    }

    [[nodiscard]] const Route* route() const { return inst && inst->signal_open ? &in.at(inst->route) : nullptr; }
    [[nodiscard]] SignalId next() const {
        if (s.kind == SignalKind::block) return s.block_next;
        const auto* r = route();
        return r ? r->block_signal : SignalId::none;
    }
    [[nodiscard]] std::uint8_t operator()(const Fact f) const {
        switch (f) {
        case Fact::signal: return static_cast<std::uint8_t>(part_of(s));
        case Fact::border: return s.stretch == StretchId::none ? 2 : yes(s.through);
        case Fact::direction: return direction_at(in, st, s);
        case Fact::block: return block_past(st, s);
        case Fact::invitation: return yes(inst && inst->lit);
        case Fact::route: {
            const auto* r = route();
            return !r ? 0 : r->kind == RouteKind::shunting ? 1 : 2;
        }
        case Fact::move:
            return yes((inst && inst->signal_open) || std::any_of(st.routes.begin(), st.routes.end(), [&](const RouteInstance& i) { return leads_onto(in, i, id); }));
        case Fact::way:
        case Fact::part:
        case Fact::cab:
        case Fact::diverging:
        case Fact::side_track: {
            const auto* r = route();
            return r ? train_route_fact(in, *r, f) : 0;
        }
        case Fact::lamp_out: {
            const auto fault = st.signals[ix(id)].fault;
            return fault == LampFault::none ? 0 : fault == LampFault::permissive ? 1 : 2;
        }
        case Fact::next: {
            const auto n = next();
            if (n == SignalId::none) return 0;
            return lets_past(in, st, n, set_from(n)) && (st.seen.empty() || seen_of(st, n) != Seen::closed) ? 2 : 1;
        }
        case Fact::next_reduced: return yes(next_reduced());
        case Fact::next_red_out: {
            const auto n = next();
            return yes(n != SignalId::none && in.at(n).kind == SignalKind::block && !in.at(n).als_only && st.signals[ix(n)].fault == LampFault::red);
        }
        case Fact::four_aspect: return yes(s.four_aspect);
        case Fact::next_last: return yes(next_last());
        default: return mast_fact(s, f);
        }
    }
};

namespace {

// ... of a route's signal, were the route set and open.
struct Planned {
    const Infrastructure& in;
    const Route& r;
    NextWord next;
    [[nodiscard]] std::uint8_t operator()(const Fact f) const {
        const auto& s = in.at(r.start);
        switch (f) {
        case Fact::signal: return static_cast<std::uint8_t>(part_of(s));
        case Fact::route: return r.kind == RouteKind::shunting ? 1 : 2;
        case Fact::move: return 1;
        case Fact::way:
        case Fact::part:
        case Fact::cab:
        case Fact::diverging:
        case Fact::side_track: return r.kind == RouteKind::train ? train_route_fact(in, r, f) : 0;
        case Fact::next: return next == NextWord::none ? 0 : next == NextWord::closed ? 1 : 2;
        case Fact::next_reduced: return yes(next == NextWord::reduced);
        case Fact::yellow:
        case Fact::green:
        case Fact::blue:
        case Fact::white: return mast_fact(s, f);
        default: return 0;
        }
    }
};

} // namespace

AspectRound::AspectRound(std::shared_ptr<const AspectTable> table, const Infrastructure& in) : table_(std::move(table)), in_(in), set_(in.signals.size(), nullptr) {
    const State nothing;
    for (std::size_t i = 0; i < in.signals.size(); ++i) {
        const SignalNow now{*table_, in, nothing, static_cast<SignalId>(i)};
        start_.push_back({.set = table_->tree_.start(now, {Fact::signal, Fact::border}),
                          .closed = table_->tree_.start(now, {Fact::signal, Fact::border, Fact::invitation, Fact::route}),
                          .reducing = table_->reducing_.start(now, {Fact::signal, Fact::border})});
    }
}

void AspectRound::begin(const State& state) {
    state_ = &state;
    for (const auto id : filled_) set_[ix(id)] = nullptr;
    filled_.clear();
    // As State::from_signal takes them: the first one no train has used, else the first one.
    for (const auto& r : state.routes) {
        if (r.phase == Phase::waiting || r.phase == Phase::beyond) continue;
        const auto start = in_.at(r.route).start;
        if (start == SignalId::none) continue;
        auto& set = set_[ix(start)];
        if (!set) filled_.push_back(start);
        if (!set || (set->phase == Phase::closed_by_train && r.phase != Phase::closed_by_train)) set = &r;
    }
}

Aspect AspectRound::aspect(const SignalId signal) const {
    const auto from = set_[ix(signal)] ? start_[ix(signal)].set : start_[ix(signal)].closed;
    if ((from & AspectTable::Tree::leaf) != 0) return table_->answers_[from & ~AspectTable::Tree::leaf].aspect;
    return table_->answers_[table_->tree_.answer(SignalNow{*table_, in_, *state_, signal, this}, from)].aspect;
}

bool open_for_train(const Infrastructure& in, const State& state, const SignalId signal) {
    if (signal == SignalId::none) return true;
    return lets_past(in, state, signal, in.at(signal).kind == SignalKind::block ? nullptr : state.from_signal(in, signal));
}

bool leaves_wrong_way(const Infrastructure& in, const Route& r) {
    return r.cls == RouteClass::departure && r.wrong_track && r.stretch != StretchId::none && in.at(r.stretch).tracks.size() >= 2;
}

// By the cab signal the exit signal says so with the lunar white (РУ-56-2018, 3.2.4, p. 7). With masts both ways (a
// two-way automatic block, p. 24) it shows its ordinary aspects.
bool leaves_by_cab_signal(const Infrastructure& in, const Route& r) {
    if (!leaves_wrong_way(in, r) || r.stretch_track >= in.at(r.stretch).tracks.size()) return false;
    for (const auto id : in.at(r.stretch).tracks[r.stretch_track].signals) {
        const auto& g = in.at(id);
        if (g.kind == SignalKind::block && g.dir == r.end_dir() && !g.als_only && !g.through) return false;
    }
    return true;
}

Indication indication(const AspectTable& table, const Infrastructure& in, const State& state, const SignalId signal) {
    return table.indicate(SignalNow{table, in, state, signal});
}

Indication indication(const AspectTable& table, const Infrastructure& in, const Route& route, const NextWord next) {
    return table.indicate(Planned{in, route, next});
}

Situation situation(const AspectTable& table, const Infrastructure& in, const State& state, const SignalId signal) {
    const SignalNow now{table, in, state, signal};
    Situation s;
    for (std::size_t f = 0; f < fact_count; ++f) {
        const auto possible = possible_words(s, static_cast<Fact>(f));
        if ((possible & (possible - 1)) != 0) s.of[f] = now(static_cast<Fact>(f));
        else
            while ((possible & (1u << s.of[f])) == 0) ++s.of[f];
    }
    return s;
}

} // namespace openrts::signalling
