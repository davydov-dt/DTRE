// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The marks a dispatcher puts on the train graph
// (include/openrts/signalling/graph_marks.hpp).

#include <openrts/signalling/graph_marks.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <optional>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

namespace {

using Kind = GraphMark::Kind;
using Event = GraphEvent::Kind;

constexpr std::int64_t km_mm = 1'000'000;
constexpr std::int64_t pk_mm = 100'000;

[[nodiscard]] bool above(const Actor& who) noexcept {
    return who.role == Role::admin || who.role == Role::server;
}

[[nodiscard]] const Stretch* stretch_of(const GraphMark& mark, const Infrastructure& in) {
    if (mark.where.kind != ObjectRef::stretch || mark.where.id >= in.stretches.size()) return nullptr;
    const auto& stretch = in.stretches[mark.where.id];
    return mark.where.track < stretch.tracks.size() ? &stretch : nullptr;
}

[[nodiscard]] bool known(const StationId station, const Infrastructure& in) {
    return station != StationId::none && ix(station) < in.stations.size();
}

// The station a mark is at or the nearest to it: whose ДНЦ may take it off.
[[nodiscard]] StationId home(const GraphMark& mark, const Infrastructure& in) {
    if (mark.station != StationId::none) return mark.station;
    StationId best = StationId::none;
    for (std::size_t i = 0; i < in.stations.size(); ++i)
        if (best == StationId::none || std::abs(in.stations[i].at_mm - mark.at_mm) < std::abs(in.at(best).at_mm - mark.at_mm)) best = static_cast<StationId>(i);
    return best;
}

// The length of the UTF-8 character that starts at `at`; 0: none does.
[[nodiscard]] std::size_t character_at(const std::string& text, const std::size_t at) {
    const auto byte = [&](const std::size_t i) { return i < text.size() ? static_cast<unsigned char>(text[i]) : 0u; };
    const auto first = byte(at);
    const std::size_t length = first < 0x80 ? 1 : first >= 0xC2 && first < 0xE0 ? 2 : first >= 0xE0 && first < 0xF0 ? 3 : first >= 0xF0 && first < 0xF5 ? 4 : 0;
    for (std::size_t i = 1; i < length; ++i)
        if ((byte(at + i) & 0xC0) != 0x80) return 0;
    return length;
}

// A dispatcher's words: one line, no control characters, no broken ones, cut at a whole character.
[[nodiscard]] std::string one_line(const std::string& words) {
    std::string text;
    for (std::size_t at = 0; at < words.size();) {
        const auto length = character_at(words, at);
        if (length == 1) text += static_cast<unsigned char>(words[at]) < 0x20 || words[at] == 0x7f ? ' ' : words[at];
        else text.append(words, at, length);
        at += (std::max)(length, std::size_t{1});
    }
    while (!text.empty() && text.back() == ' ') text.pop_back();
    text.erase(0, text.find_first_not_of(' ') == std::string::npos ? text.size() : text.find_first_not_of(' '));
    std::size_t characters = 0, cut = 0;
    while (cut < text.size() && characters < graph_mark_text_limit) {
        ++cut;
        while (cut < text.size() && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) ++cut;
        ++characters;
    }
    text.resize(cut);
    return text;
}

[[nodiscard]] std::string minute_text(const Tick tick, const std::int64_t start_s) {
    return clock_text(tick, start_s).substr(0, 5); // "12:42"
}

[[nodiscard]] std::string time_span(const GraphMark& mark, const std::int64_t start_s) {
    return mark.until == 0 ? trf("from %s until it is ended", minute_text(mark.tick, start_s).c_str())
                           : minute_text(mark.tick, start_s) + "\xE2\x80\x93" + minute_text(mark.until, start_s);
}

// A mark in the journal's words, after "possession put: ".
[[nodiscard]] std::string in_words(const GraphMark& mark, const Infrastructure& in, const std::int64_t start_s) {
    std::string text;
    switch (mark.kind) {
    case Kind::warning:
        text = trf("%s, %s, not over %d km/h, %s", mark_place(mark, in).c_str(), warning_span_text(mark).c_str(), static_cast<int>(mark.speed_kmh),
                   time_span(mark, start_s).c_str());
        break;
    case Kind::hand:
        return trf("%s of train %s, %s, %s", event_name(mark.event), mark.number.c_str(), mark_place(mark, in).c_str(), minute_text(mark.tick, start_s).c_str());
    default: text = mark_place(mark, in) + ", " + time_span(mark, start_s); break;
    }
    if (!mark.text.empty()) text += ": " + mark.text;
    return text;
}

struct Asked {
    const GraphBook& book;
    const Actor& from;
    const std::string& author;
    StationId seat = StationId::none;
    MarkAnswer answer;

    // The mark as this seat's: who, his name, when.
    void sign(GraphMark& mark) const {
        mark.from = from;
        mark.from.districts.clear(); // of a ДСП: his station, for «ДСП Берёзово» beside the mark
        if (from.role == Role::dsp && seat != StationId::none) mark.from.districts.push_back(seat);
        mark.author = author;
        mark.written = book.state.tick;
    }
    [[nodiscard]] std::string who() const {
        GraphMark mark;
        sign(mark);
        return mark_author(mark, book.infra);
    }

    MarkAnswer refuse(std::string why) {
        answer = {};
        answer.refused = std::move(why);
        return std::move(answer);
    }
    void journal(const GraphMark& mark, std::string text) {
        JournalEntry e;
        e.kind = JournalKind::command;
        // A stretch's is the line's: both its stations see it in their journals.
        e.station = mark.where.kind == ObjectRef::stretch ? StationId::none : mark.station;
        e.role = from.role;
        e.user = from.user;
        e.text = std::move(text);
        answer.journal.push_back(std::move(e));
    }
};

[[nodiscard]] const char* put_words(const Kind kind) {
    return kind == Kind::possession ? tr("possession put, %s: %s") : kind == Kind::warning ? tr("warning put, %s: %s") : tr("mark by hand, %s: %s");
}
[[nodiscard]] const char* ended_words(const Kind kind) {
    return kind == Kind::possession ? tr("possession ended early at %s, %s: %s") : tr("warning ended at %s, %s: %s");
}
[[nodiscard]] const char* taken_words(const Kind kind) {
    return kind == Kind::possession ? tr("possession taken off, %s: %s") : kind == Kind::warning ? tr("warning taken off, %s: %s") : tr("mark by hand taken off, %s: %s");
}

// --- A train's visit to a station

// Two marks of one visit that say the same or contradict each other.
[[nodiscard]] bool same_thing(const Event a, const Event b) noexcept {
    return a == b || a == Event::passed || b == Event::passed;
}
[[nodiscard]] bool of_a_stop(const Event kind) noexcept {
    return kind == Event::arrived || kind == Event::departed || kind == Event::passed;
}

// What the train did at `station` around `tick` without having been at another one between: the visit.
[[nodiscard]] std::vector<GraphEvent> visit(const std::vector<GraphEvent>& train, const StationId station, const Tick tick) {
    Tick after = 0, before = std::numeric_limits<Tick>::max();
    for (const auto& e : train) {
        if (e.station == StationId::none || e.station == station) continue;
        if (e.tick <= tick) after = std::max(after, e.tick);
        else before = std::min(before, e.tick);
    }
    std::vector<GraphEvent> out;
    for (const auto& e : train)
        if (e.station == station && of_a_stop(e.kind) && e.tick >= after && e.tick <= before) out.push_back(e);
    return out;
}

[[nodiscard]] std::vector<GraphEvent> of_train(const GraphBook& book, const TrainId train) {
    std::vector<GraphEvent> events;
    for (const auto& e : book.events)
        if (e.train == train) events.push_back(e);
    std::vector<GraphMark> marks;
    for (const auto& m : book.marks)
        if (m.kind == Kind::hand && m.train == train) marks.push_back(m);
    return with_hand_marks(events, marks);
}

// --- The asks

MarkAnswer put_text(Asked& a, const GraphMark& ask) {
    const auto& in = a.book.infra;
    if (ask.station != StationId::none && !known(ask.station, in)) return a.refuse(tr("a mark on the graph: no such station"));
    GraphMark made;
    made.text = one_line(ask.text);
    if (made.text.empty()) return a.refuse(tr("a mark on the graph has no text"));
    made.kind = Kind::text;
    made.tick = ask.tick;
    made.train = ask.train;
    made.number = ask.number.substr(0, 16);
    made.station = ask.station;
    made.track = ask.station != StationId::none ? ask.track.substr(0, 16) : std::string();
    made.at_mm = ask.station != StationId::none ? in.at(ask.station).at_mm : ask.at_mm;
    a.answer.written.push_back(std::move(made));
    return std::move(a.answer);
}

MarkAnswer put_works(Asked& a, const GraphMark& ask) {
    const auto& in = a.book.infra;
    const bool warning = ask.kind == Kind::warning;
    GraphMark made;
    made.kind = ask.kind;
    if (ask.where.kind != ObjectRef::none) {
        const auto* stretch = stretch_of(ask, in);
        if (!stretch) return a.refuse(tr("a possession or a warning: no such track on the line"));
        if (stretch->a == StationId::none || stretch->b == StationId::none)
            return a.refuse(trf("«%s»: the graph has no place for a line's end", stretch->name.c_str()));
        made.where = ref(static_cast<StretchId>(ask.where.id), ask.where.track);
    } else {
        if (!known(ask.station, in)) return a.refuse(tr("a possession or a warning: no such station"));
        made.station = ask.station;
        for (const auto& track : in.at(ask.station).tracks)
            if (std::find(ask.tracks.begin(), ask.tracks.end(), track.number) != ask.tracks.end() &&
                std::find(made.tracks.begin(), made.tracks.end(), track.number) == made.tracks.end())
                made.tracks.push_back(track.number);
        for (const auto& name : ask.tracks)
            if (std::find(made.tracks.begin(), made.tracks.end(), name) == made.tracks.end())
                return a.refuse(trf("station %s has no track %s", in.at(ask.station).name.c_str(), name.substr(0, 32).c_str()));
    }
    if (!may_put(made, in, a.from, a.seat))
        return a.refuse(a.from.role == Role::dnc ? trf("%s is not of your sections", mark_place(made, in).c_str())
                                                 : std::string(tr("possessions and warnings are put by the DNC")));
    const Tick now = a.book.state.tick;
    made.tick = ask.tick;
    made.until = ask.until;
    if (made.until == 0 && !warning) return a.refuse(tr("a possession needs its end"));
    if (made.until != 0 && made.until <= made.tick) return a.refuse(tr("the end is not after the beginning"));
    if (made.until != 0 && made.until <= now) return a.refuse(tr("this time is over already"));
    if (warning) {
        const auto [least, most] = place_span(in, made.where, made.station);
        made.at_mm = std::min(ask.at_mm, ask.to_mm);
        made.to_mm = std::max(ask.at_mm, ask.to_mm);
        if (made.at_mm < least || made.to_mm > most)
            return a.refuse(trf("%s runs from %s to %s", mark_place(made, in).c_str(), km_pk_text(km_pk(least)).c_str(), km_pk_text(km_pk(most - 1)).c_str()));
        made.speed_kmh = ask.speed_kmh;
        if (made.speed_kmh < warning_speed_least || made.speed_kmh > warning_speed_most)
            return a.refuse(trf("a warning's speed is from %d to %d km/h", static_cast<int>(warning_speed_least), static_cast<int>(warning_speed_most)));
    } else {
        // Where the graph has it, for whoever asks whose part of the line it is.
        const auto* stretch = stretch_of(made, in);
        made.at_mm = stretch ? (in.at(stretch->a).at_mm + in.at(stretch->b).at_mm) / 2 : in.at(made.station).at_mm;
    }
    made.text = one_line(ask.text);
    a.journal(made, trf(put_words(made.kind), a.who().c_str(), in_words(made, in, a.book.start_s).c_str()));
    a.answer.written.push_back(std::move(made));
    return std::move(a.answer);
}

MarkAnswer put_hand(Asked& a, const GraphMark& ask) {
    const auto& in = a.book.infra;
    if (!known(ask.station, in)) return a.refuse(tr("a mark on the graph: no such station"));
    GraphMark made;
    made.kind = Kind::hand;
    made.station = ask.station;
    made.event = ask.event;
    if (!may_put(made, in, a.from, a.seat))
        return a.refuse(trf("a train's mark by hand at %s is put by its DSP or by the DNC", in.at(ask.station).name.c_str()));
    if (!of_a_stop(ask.event)) return a.refuse(tr("a mark by hand is an arrival, a departure or a passing"));
    if (ask.tick > a.book.state.tick) return a.refuse(tr("a mark by hand is of what has happened, not of what will"));
    const auto train = ask.train == TrainId::none ? std::vector<GraphEvent>{} : of_train(a.book, ask.train);
    const auto here = std::find_if(a.book.state.trains.begin(), a.book.state.trains.end(),
                                   [&](const TrainMark& m) { return m.id != TrainId::none && m.id == ask.train; });
    const bool on_line = here != a.book.state.trains.end();
    if (train.empty() && !on_line) return a.refuse(tr("a mark by hand: no such train on the line"));
    if ((on_line ? here->kind : train.back().train_kind) == 3) return a.refuse(tr("a shunting unit is not on the graph"));
    if (!ask.track.empty()) {
        const auto& tracks = in.at(ask.station).tracks;
        if (std::none_of(tracks.begin(), tracks.end(), [&](const Track& t) { return t.number == ask.track; }))
            return a.refuse(trf("station %s has no track %s", in.at(ask.station).name.c_str(), ask.track.substr(0, 32).c_str()));
    }
    const GraphMark* before = nullptr;
    for (const auto& e : visit(train, ask.station, ask.tick)) {
        if (e.hand != 0 && e.kind == ask.event) {
            for (const auto& m : a.book.marks)
                if (m.id == e.hand) before = &m;
            continue;
        }
        const auto when = minute_text(e.tick, a.book.start_s);
        if (same_thing(e.kind, ask.event))
            return a.refuse(e.hand == 0 ? trf("the automatic mark is there already: %s at %s", event_name(e.kind), when.c_str())
                                        : trf("a mark by hand is there already: %s at %s; take it off first", event_name(e.kind), when.c_str()));
        if ((ask.event == Event::arrived && e.tick < ask.tick) || (ask.event == Event::departed && e.tick > ask.tick))
            return a.refuse(trf("the train's %s there is at %s: an arrival is before the departure", event_name(e.kind), when.c_str()));
    }
    made.tick = ask.tick;
    made.train = ask.train;
    made.number = on_line ? here->number : train.back().number;
    made.track = ask.track;
    made.at_mm = in.at(ask.station).at_mm;
    made.text = one_line(ask.text);
    if (before) {
        made.id = before->id;
        a.journal(made, trf("mark by hand changed, %s: %s (it was %s)", a.who().c_str(), in_words(made, in, a.book.start_s).c_str(), minute_text(before->tick, a.book.start_s).c_str()));
    } else {
        a.journal(made, trf(put_words(Kind::hand), a.who().c_str(), in_words(made, in, a.book.start_s).c_str()));
    }
    a.answer.written.push_back(std::move(made));
    return std::move(a.answer);
}

} // namespace

// --- Texts

KmPk km_pk(const std::int64_t at_mm) noexcept {
    std::int64_t pk = at_mm / pk_mm;
    if (at_mm % pk_mm < 0) --pk;
    std::int64_t km = pk / 10;
    if (pk % 10 < 0) --km;
    return {km + 1, static_cast<int>(pk - km * 10) + 1};
}

std::int64_t km_pk_begin(const KmPk place) noexcept {
    return (place.km - 1) * km_mm + (place.pk - 1) * pk_mm;
}

std::int64_t km_pk_end(const KmPk place) noexcept {
    return km_pk_begin(place) + pk_mm;
}

std::string km_pk_text(const KmPk place) {
    return trf("km %d pk %d", static_cast<int>(place.km), place.pk);
}

std::string warning_span_text(const GraphMark& mark) {
    const auto from = km_pk(mark.at_mm);
    const auto to = km_pk(std::max(mark.at_mm, mark.to_mm - 1));
    return from == to ? km_pk_text(from) : km_pk_text(from) + " \xE2\x80\x93 " + km_pk_text(to);
}

std::pair<std::int64_t, std::int64_t> place_span(const Infrastructure& in, const ObjectRef& where, const StationId station) {
    std::int64_t least = 0, most = 0;
    if (where.kind == ObjectRef::stretch && where.id < in.stretches.size()) {
        const auto& stretch = in.stretches[where.id];
        if (stretch.a != StationId::none && stretch.b != StationId::none) {
            least = std::min(in.at(stretch.a).at_mm, in.at(stretch.b).at_mm);
            most = std::max(in.at(stretch.a).at_mm, in.at(stretch.b).at_mm);
        }
    } else if (known(station, in)) {
        least = most = in.at(station).at_mm;
        for (const auto section : in.at(station).sections)
            for (const auto e : in.at(section).edges)
                for (const auto node : {in.edges[e].a, in.edges[e].b}) {
                    least = std::min(least, in.nodes[node].at_mm);
                    most = std::max(most, in.nodes[node].at_mm);
                }
    }
    // By whole pickets.
    return {km_pk_begin(km_pk(least)), km_pk_end(km_pk(most))};
}

std::string mark_place(const GraphMark& mark, const Infrastructure& in) {
    if (const auto* stretch = stretch_of(mark, in)) return trf("%s, track %s of the stretch", stretch->name.c_str(), stretch->tracks[mark.where.track].name.c_str());
    if (!known(mark.station, in)) return km_pk_text(km_pk(mark.at_mm));
    const auto& name = in.at(mark.station).name;
    if (mark.kind != Kind::possession && mark.kind != Kind::warning) return mark.track.empty() ? name : trf("%s, track %s (of a station)", name.c_str(), mark.track.c_str());
    if (mark.tracks.empty()) return name;
    std::string list;
    for (const auto& t : mark.tracks) list += (list.empty() ? "" : ", ") + t;
    return mark.tracks.size() == 1 ? trf("%s, track %s (of a station)", name.c_str(), list.c_str()) : trf("%s, tracks %s (of a station)", name.c_str(), list.c_str());
}

std::string mark_author(const GraphMark& mark, const Infrastructure& in) {
    std::string who;
    if (mark.from.role == Role::dnc) who = tr("DNC");
    else if (mark.from.role == Role::dsp)
        who = !mark.from.districts.empty() && known(mark.from.districts.front(), in) ? trf("DSP of %s", in.at(mark.from.districts.front()).name.c_str())
                                                                                     : std::string(tr("DSP"));
    else who = tr("the server");
    if (!mark.author.empty()) who += " (" + mark.author + ")";
    return who;
}

const char* event_name(const GraphEvent::Kind kind) {
    switch (kind) {
    case Event::arrived: return tr("arrival (an operation)");
    case Event::departed: return tr("departure (an operation)");
    case Event::passed: return tr("passing (an operation)");
    case Event::appeared: return tr("appeared on the line (an operation)");
    case Event::left: return tr("left the line (an operation)");
    }
    return "";
}

// --- Who may

bool may_put(const GraphMark& mark, const Infrastructure& in, const Actor& who, const StationId station) {
    if (above(who)) return true;
    switch (mark.kind) {
    case Kind::possession:
    case Kind::warning: {
        if (who.role != Role::dnc) return false;
        if (const auto* stretch = stretch_of(mark, in))
            return (stretch->a != StationId::none && who.answers_for(stretch->a)) || (stretch->b != StationId::none && who.answers_for(stretch->b));
        return known(mark.station, in) && who.answers_for(mark.station);
    }
    case Kind::hand:
        if (!known(mark.station, in)) return false;
        return who.role == Role::dnc ? who.answers_for(mark.station) : who.role == Role::dsp && station == mark.station;
    default: return who.role == Role::dsp || who.role == Role::dnc;
    }
}

bool may_take(const GraphMark& mark, const Infrastructure& in, const Actor& who, const StationId station) {
    if (above(who)) return true;
    const bool own = mark.from.user == who.user && mark.from.role == who.role;
    switch (mark.kind) {
    case Kind::possession:
    case Kind::warning: return may_put(mark, in, who, station);
    case Kind::hand: return own || may_put(mark, in, who, station);
    default: return (mark.kind == Kind::text && own) || (who.role == Role::dnc && who.answers_for(home(mark, in)));
    }
}

// --- The server's answers

MarkAnswer ask_mark(const GraphBook& book, const GraphMark& ask, const Actor& from, const std::string& author, const StationId station) {
    const auto& in = book.infra;
    Asked a{book, from, author, station, {}};
    const bool works = ask.kind == Kind::possession || ask.kind == Kind::warning;
    if (ask.removed || (works && ask.id != 0)) {
        const auto it = std::find_if(book.marks.begin(), book.marks.end(), [&](const GraphMark& m) { return m.id == ask.id; });
        if (it == book.marks.end()) return {}; // taken off already
        GraphMark now = *it;
        const bool journalled = now.kind == Kind::possession || now.kind == Kind::warning || now.kind == Kind::hand;
        if (!may_take(now, in, from, station)) {
            if (now.kind == Kind::hand) return a.refuse(tr("a mark by hand is taken off by the station's DSP or by the DNC"));
            return a.refuse(journalled ? from.role == Role::dnc ? trf("%s is not of your sections", mark_place(now, in).c_str())
                                                                : std::string(tr("possessions and warnings are ended and taken off by the DNC"))
                                       : std::string(tr("a mark on the graph is taken off by the one who wrote it or by the DNC")));
        }
        if (ask.removed) {
            now.removed = true;
            if (journalled) a.journal(now, trf(taken_words(now.kind), a.who().c_str(), in_words(now, in, book.start_s).c_str()));
        } else {
            if (now.kind != Kind::possession && now.kind != Kind::warning) return {};
            const Tick moment = book.state.tick;
            if (mark_over(now, moment)) return {}; // ended already
            if (now.tick > moment) return a.refuse(tr("it has not begun yet: take it off"));
            a.journal(now, trf(ended_words(now.kind), minute_text(moment, book.start_s).c_str(), a.who().c_str(), in_words(now, in, book.start_s).c_str()));
            now.planned = now.until;
            now.until = std::max(moment, now.tick + 1);
        }
        a.answer.written.push_back(std::move(now));
        return std::move(a.answer);
    }

    MarkAnswer answer = works ? put_works(a, ask) : ask.kind == Kind::hand ? put_hand(a, ask) : put_text(a, ask);
    if (answer.written.empty()) return answer;
    auto& made = answer.written.front();
    if (made.id == 0) {
        const auto standing = std::count_if(book.marks.begin(), book.marks.end(), [&](const GraphMark& m) { return m.kind == made.kind; });
        if (static_cast<std::size_t>(standing) >= graph_marks_limit)
            return a.refuse(made.kind == Kind::text ? trf("the graph has %d text marks already: take off those that are not needed", static_cast<int>(graph_marks_limit))
                                                    : trf("the graph has %d such marks already: take off those that are not needed", static_cast<int>(graph_marks_limit)));
    }
    a.sign(made);
    return answer;
}

MarkAnswer automatic_came(const GraphBook& book, const std::vector<GraphEvent>& came) {
    Actor server;
    server.role = Role::server;
    const std::string nobody;
    Asked a{book, server, nobody, StationId::none, {}};
    for (const auto& e : came) {
        if (e.station == StationId::none || !of_a_stop(e.kind)) continue;
        for (const auto& m : book.marks) {
            if (m.kind != Kind::hand || m.train != e.train || m.station != e.station || !same_thing(m.event, e.kind)) continue;
            if (std::any_of(a.answer.written.begin(), a.answer.written.end(), [&](const GraphMark& gone) { return gone.id == m.id; })) continue;
            const auto together = visit(of_train(book, e.train), e.station, m.tick);
            if (std::none_of(together.begin(), together.end(), [&](const GraphEvent& other) { return other.hand == 0 && other.kind == e.kind && other.tick == e.tick; }))
                continue;
            GraphMark gone = m;
            gone.removed = true;
            a.journal(gone, trf("the automatic mark has come (%s at %s), the mark by hand is taken off: %s", event_name(e.kind), minute_text(e.tick, book.start_s).c_str(),
                                in_words(gone, book.infra, book.start_s).c_str()));
            a.answer.written.push_back(std::move(gone));
        }
    }
    return std::move(a.answer);
}

std::vector<std::size_t> warnings_ahead(const Infrastructure& in, const State& state, const TrainMark& train, const std::vector<GraphMark>& marks,
                                        const StationId last) {
    std::vector<std::size_t> found;
    if (train.dir == 0 || train.sections.empty() || ix(train.sections.front()) >= in.sections.size()) return found;
    std::vector<std::size_t> live;
    for (std::size_t i = 0; i < marks.size(); ++i)
        if (marks[i].kind == Kind::warning && !marks[i].removed && !mark_over(marks[i], state.tick)) live.push_back(i);
    if (live.empty()) return found;
    // In the order the train comes to them.
    std::stable_sort(live.begin(), live.end(), [&](const std::size_t a, const std::size_t b) {
        return train.dir > 0 ? marks[a].at_mm < marks[b].at_mm : marks[a].to_mm > marks[b].to_mm;
    });
    const auto of_stretch = [&](const StretchId id, const auto& on_track, const auto& ahead) {
        for (const auto i : live)
            if (marks[i].where.kind == ObjectRef::stretch && marks[i].where.id == ix(id) && on_track(marks[i].where.track) && ahead(marks[i])) found.push_back(i);
    };
    const auto anywhere = [](const GraphMark&) { return true; };
    const Section& head = in.at(train.sections.front());
    StationId station = head.station;
    bool here = head.stretch == StretchId::none;
    if (head.stretch != StretchId::none) {
        // Its tail: the end of its last section behind it.
        const Section& tail = in.at(train.sections.back());
        std::int64_t behind = train.dir > 0 ? std::numeric_limits<std::int64_t>::max() : std::numeric_limits<std::int64_t>::min();
        for (const auto e : tail.edges)
            for (const auto node : {in.edges[e].a, in.edges[e].b})
                behind = train.dir > 0 ? std::min(behind, in.nodes[node].at_mm) : std::max(behind, in.nodes[node].at_mm);
        of_stretch(head.stretch, [&](const std::uint8_t track) { return track == head.stretch_track; },
                   [&](const GraphMark& m) { return train.dir > 0 ? m.to_mm > behind : m.at_mm < behind; });
        station = train.dir > 0 ? in.at(head.stretch).b : in.at(head.stretch).a;
    }
    for (std::size_t steps = 0; known(station, in) && steps <= in.stations.size(); ++steps, here = false) {
        for (const auto i : live) {
            const auto& m = marks[i];
            if (m.where.kind != ObjectRef::none || m.station != station) continue;
            const bool elsewhere = here && !m.tracks.empty() && !head.track.empty() && std::find(m.tracks.begin(), m.tracks.end(), head.track) == m.tracks.end();
            if (!elsewhere) found.push_back(i);
        }
        if (station == last) break;
        const auto next = train.dir > 0 ? in.at(station).right : in.at(station).left;
        if (next == StretchId::none) break;
        of_stretch(next, [&](const std::uint8_t track) { return track < state.stretches[ix(next)].size() && state.stretches[ix(next)][track].dir == train.dir; }, anywhere);
        station = train.dir > 0 ? in.at(next).b : in.at(next).a;
    }
    return found;
}

std::vector<GraphEvent> with_hand_marks(const std::vector<GraphEvent>& events, const std::vector<GraphMark>& marks) {
    // Each mark goes after the last of its train's events that is not later; an arrival before a
    // departure of the same moment. (What the train did before the oldest event kept: before it.)
    // A train marked after it had "left the line" was only lost there: it goes on to the mark.
    struct Place {
        const GraphMark* mark = nullptr;
        std::size_t at = 0;
        const GraphEvent* near_by = nullptr;
    };
    std::vector<Place> places;
    for (const auto& m : marks)
        if (m.kind == Kind::hand && !m.removed) places.push_back({&m, events.size(), nullptr});
    if (places.empty()) return events;
    for (std::size_t i = 0; i < events.size(); ++i)
        for (auto& p : places) {
            const auto& e = events[i];
            if (e.train != p.mark->train) continue;
            const bool earlier = e.tick < p.mark->tick || (e.tick == p.mark->tick && !(p.mark->event == Event::arrived && e.kind == Event::departed));
            if (!p.near_by && !earlier) p.at = i;
            if (!p.near_by || earlier) p.near_by = &e;
            if (earlier) p.at = i + 1;
        }
    std::stable_sort(places.begin(), places.end(), [](const Place& a, const Place& b) {
        if (a.at != b.at) return a.at < b.at;
        if (a.mark->tick != b.mark->tick) return a.mark->tick < b.mark->tick;
        return a.mark->event == Event::arrived && b.mark->event != Event::arrived;
    });
    std::vector<const GraphEvent*> lost;
    for (const auto& p : places)
        if (p.near_by && p.near_by->kind == Event::left && p.near_by->tick <= p.mark->tick) lost.push_back(p.near_by);
    std::vector<GraphEvent> out;
    out.reserve(events.size() + places.size());
    std::size_t next = 0;
    for (std::size_t i = 0; i <= events.size(); ++i) {
        for (; next < places.size() && places[next].at == i; ++next) {
            const auto& m = *places[next].mark;
            GraphEvent e;
            e.kind = m.event;
            e.tick = m.tick;
            e.train = m.train;
            e.number = m.number;
            e.train_kind = places[next].near_by ? places[next].near_by->train_kind : std::uint8_t{4};
            e.dir = places[next].near_by ? places[next].near_by->dir : std::int8_t{0};
            e.station = m.station;
            e.track = m.track;
            e.at_mm = m.at_mm;
            e.hand = m.id;
            out.push_back(std::move(e));
        }
        if (i < events.size() && std::find(lost.begin(), lost.end(), &events[i]) == lost.end()) out.push_back(events[i]);
    }
    return out;
}

} // namespace openrts::signalling
