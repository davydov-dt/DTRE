// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A train's card: what the consoles show of one train (client.hpp).

#include <openrts/dispatch/client.hpp>

#include <openrts/signalling/graph_marks.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace openrts::dispatch {

namespace sg = signalling;
using ui::tr;
using ui::trf;

const TrainFacts* Client::facts_of(const std::string& number) const {
    const auto it = std::find_if(facts.begin(), facts.end(), [&](const TrainFacts& f) { return f.number == number; });
    return it == facts.end() ? nullptr : &*it;
}

void Client::tell(std::vector<TrainFacts> now) {
    // What was told of a train that is told of no more stays as its last: a thread of the graph
    // outlives its train.
    for (auto& old : facts) {
        if (old.number.empty()) continue;
        if (std::any_of(now.begin(), now.end(), [&](const TrainFacts& f) { return f.number == old.number; })) continue;
        old.present = false;
        now.push_back(std::move(old));
    }
    constexpr std::size_t limit = 2000;
    if (now.size() > limit) now.erase(now.begin() + static_cast<std::ptrdiff_t>(limit), now.end());
    facts = std::move(now);
}

void Client::want(const std::uint64_t train, const sg::TrainPapers::Part part, const double time) {
    constexpr double period_s = 3.0;
    if (!ask_papers || train == 0) return;
    auto& told = told_papers_[{train, part}];
    if (time - told.asked < period_s && time >= told.asked) return;
    told.asked = time;
    ask_papers({.train = train, .what = part == sg::TrainPapers::Part::cars ? sg::PapersAsk::What::cars : sg::PapersAsk::What::locos,
                 .seen = told.known ? told.consist.revision : 0});
}

void Client::take(sg::TrainPapers consist) {
    if (!consist.error.empty()) papers_refusal = consist.error;
    constexpr std::size_t limit = 200; // trains looked at in a session, both parts of each
    if (told_papers_.size() > limit) std::erase_if(told_papers_, [&](const auto& entry) { return entry.first.first != consist.train; });
    auto& told = told_papers_[{consist.train, consist.part}];
    if (consist.same && told.known) return;
    if (consist.same) {
        told.asked = -1.0e9; // of one that is not here any more: asked for again
        return;
    }
    told.known = true;
    told.consist = std::move(consist);
}

const sg::TrainPapers* Client::papers(const std::uint64_t train, const sg::TrainPapers::Part part) const {
    const auto it = told_papers_.find({train, part});
    return it == told_papers_.end() || !it->second.known ? nullptr : &it->second.consist;
}

std::array<const char*, 9> schedule_titles() {
    return {tr("Station (a schedule's column)"),
            tr("Track and park"),
            tr("Arrival time"),
            tr("Deviation from the schedule at the arrival"),
            tr("Departure time, or the passing without a stop"),
            tr("Deviation from the schedule at the departure or the passing"),
            tr("Normative graph: arrival"),
            tr("Normative graph: departure"),
            tr("Note (a schedule's column)")};
}

namespace {

std::vector<ScheduleCells> schedule_cells(const Client& client, const std::vector<sg::ScheduleRow>& rows) {
    const auto& in = client.infra();
    const std::int64_t start = client.hello().start_s;
    const auto clock = [&](const std::int64_t seconds) -> std::string {
        if (seconds < 0) return {};
        const std::int64_t total = start + seconds;
        char text[16];
        std::snprintf(text, sizeof text, "%02d:%02d", static_cast<int>(total / 3600 % 24), static_cast<int>(total / 60 % 60));
        return text;
    };
    const auto late = [](const std::optional<int>& minutes) -> std::string {
        if (!minutes) return {};
        if (*minutes > 0) return trf("+%d min", *minutes);
        if (*minutes < 0) return trf("−%d min", -*minutes);
        return tr("0 min");
    };
    std::vector<ScheduleCells> cells;
    for (const auto& row : rows) {
        ScheduleCells c;
        c[0] = row.station != sg::StationId::none && ix(row.station) < in.stations.size() ? in.at(row.station).name : std::string();
        c[1] = row.track;
        c[2] = clock(row.arrival_s);
        c[3] = late(row.arrival_late_min);
        c[4] = row.passed ? trf("%s without a stop", clock(row.departure_s).c_str()) : clock(row.departure_s);
        c[5] = late(row.departure_late_min);
        c[6] = clock(row.plan_arrival_s);
        c[7] = clock(row.plan_departure_s);
        for (const auto index : row.marks) {
            const auto& mark = client.marks[index];
            std::string note;
            switch (mark.kind) {
            case sg::GraphMark::Kind::held:
                if (mark.until == 0) note = trf("stands before the closed %s since %s", mark.text.c_str(), clock(static_cast<std::int64_t>(mark.tick / sg::ticks_per_second)).c_str());
                else if (mark.until - mark.tick < 60 * sg::ticks_per_second)
                    note = trf("stood before the closed %s for %d s", mark.text.c_str(), static_cast<int>((mark.until - mark.tick) / sg::ticks_per_second));
                else note = trf("stood before the closed %s for %d min", mark.text.c_str(), static_cast<int>((mark.until - mark.tick) / (60 * sg::ticks_per_second)));
                break;
            case sg::GraphMark::Kind::overtime:
                note = trf("stretch %s: +%d min over the norm", mark.text.c_str(), std::max(1, (static_cast<int>(mark.seconds) - static_cast<int>(mark.norm)) / 60));
                break;
            case sg::GraphMark::Kind::text: note = mark.text; break;
            case sg::GraphMark::Kind::hand:
                note = trf("%s by hand: %s, at %s", sg::event_name(mark.event), sg::mark_author(mark, in).c_str(),
                           clock(static_cast<std::int64_t>(mark.written / sg::ticks_per_second)).c_str());
                break;
            default: break;
            }
            if (note.empty()) continue;
            if (!c[8].empty()) c[8] += "; ";
            c[8] += note;
        }
        cells.push_back(std::move(c));
    }
    return cells;
}

std::span<const sg::PlannedStop> plan_of(const Client& client, const std::string& number) {
    const TrainFacts* facts = client.facts_of(number);
    if (facts && !facts->plan.empty()) return std::span<const sg::PlannedStop>(facts->plan);
    // A train of the session's timetable that is not on the line yet, or no more.
    for (const auto& t : client.timetable)
        if (t.number == number) return std::span<const sg::PlannedStop>(t.plan);
    return {};
}

// The warnings on its way to its plan's last station: the place, the pickets, the speed, the time, the reason.
std::vector<std::array<std::string, 5>> warnings_of(const Client& client, const sg::TrainMark& train) {
    const auto plan = plan_of(client, train.number);
    const auto last = plan.empty() ? sg::StationId::none : plan.back().station;
    const auto clock = [&](const sg::Tick tick) { return sg::clock_text(tick, client.hello().start_s).substr(0, 5); };
    std::vector<std::array<std::string, 5>> out;
    if (train.kind == 3) return out;
    for (const auto i : sg::warnings_ahead(client.infra(), client.state(), train, client.marks, last)) {
        const auto& m = client.marks[i];
        out.push_back({sg::mark_place(m, client.infra()), sg::warning_span_text(m), std::to_string(m.speed_kmh),
                       m.until == 0 ? trf("from %s until it is ended", clock(m.tick).c_str()) : clock(m.tick) + "–" + clock(m.until), m.text});
    }
    return out;
}

} // namespace

std::vector<ScheduleCells> train_schedule(const Client& client, const std::span<const sg::GraphEvent* const> own, const sg::TrainId train,
                                          const std::string& number) {
    if (!client.mirror.infra) return {};
    return schedule_cells(client, sg::schedule_rows(client.infra(), own, client.marks, train, plan_of(client, number), client.hello().start_s));
}

TrainCard train_card(const Client& client, const std::string& number, const int kind_hint, const bool with_schedule) {
    TrainCard card;
    card.title = trf("Train %s", number.c_str());
    const auto row = [&](const char* label, std::string value) { card.rows.emplace_back(label, std::move(value)); };
    const sg::TrainMark* mark = nullptr;
    if (client.mirror.valid)
        for (const auto& t : client.state().trains)
            if (t.number == number) mark = &t;
    const TrainFacts* facts = client.facts_of(number);
    const bool here = mark || (facts && facts->present);

    const int kind = mark ? mark->kind : kind_hint;
    if (kind >= 0) {
        const char* kinds[] = {tr("passenger"), tr("freight"), tr("suburban"), tr("shunting (a train)"), tr("other (a train)")};
        row(tr("Kind"), kinds[std::min(kind, 4)]);
    }
    if (mark && mark->dir != 0) row(tr("Direction"), mark->dir > 0 ? tr("odd (a direction)") : tr("even (a direction)"));
    if (with_schedule && kind != 3 && client.mirror.infra) {
        // The train's events: the mark's train, or the last one that had the number.
        auto id = mark ? mark->id : sg::TrainId::none;
        for (auto e = client.events().rbegin(); id == sg::TrainId::none && e != client.events().rend(); ++e)
            if (e->number == number) id = e->train;
        if (id != sg::TrainId::none) {
            const auto rows = sg::schedule_rows(client.infra(), std::span<const sg::GraphEvent>(client.events()), client.marks, id, plan_of(client, number),
                                                client.hello().start_s);
            card.schedule = schedule_cells(client, rows);
        }
    }
    if (facts) {
        // A conventional car is 14 m: what the tracks' lengths are counted in.
        if (facts->length_m > 0) row(tr("Length"), trf("%d m · %d conventional cars", facts->length_m, (facts->length_m + 13) / 14));
        if (facts->mass_t > 0) row(tr("Mass"), trf("%d t", facts->mass_t));
        if (facts->cars > 0)
            row(tr("Vehicles"), facts->engines > 0 && facts->engines < facts->cars ? trf("%d, of them with traction %d", facts->cars, facts->engines)
                                                                                    : std::to_string(facts->cars));
        if (facts->axles > 0) row(tr("Axles"), std::to_string(facts->axles));
        if (!facts->loco.empty()) row(tr("Locomotive"), facts->loco);
        if (here) switch (facts->who) {
            case TrainFacts::Who::server: row(tr("Who drives"), tr("the server")); break;
            case TrainFacts::Who::player: row(tr("Who drives"), facts->driver); break;
            case TrainFacts::Who::nobody: row(tr("Who drives"), tr("nobody (a train)")); break;
            case TrainFacts::Who::trainer: row(tr("Who drives"), tr("the trainer (drives a train)")); break;
            case TrainFacts::Who::unknown: break;
            }
    }
    if (!here) {
        row(tr("Now"), tr("no more on the line"));
        return card;
    }
    if (mark) {
        // Neither its speed nor the stretch's track: a dispatcher does not look for them here (a
        // dispatcher among the testers, 2026-12-25).
        std::string now = mark->standing ? tr("stands") : tr("runs");
        if (facts && !facts->note.empty()) now += " · " + facts->note;
        row(tr("Now"), std::move(now));
        if (!mark->sections.empty()) {
            const auto& in = client.infra();
            const auto& section = in.at(mark->sections.front());
            std::string where;
            if (section.station != sg::StationId::none) {
                where = in.at(section.station).name;
                if (!section.track.empty()) where += ", " + trf("track %s", section.track.c_str());
                else where += ", " + section.name;
            } else if (section.stretch != sg::StretchId::none) {
                where = in.at(section.stretch).name + ", " + section.name;
            } else {
                where = section.name;
            }
            row(tr("Where"), std::move(where));
        }
        if (client.mirror.infra)
            for (const auto& w : warnings_of(client, *mark)) row(tr("Warning (its card)"), w[0] + ", " + w[1] + ": " + trf("not over %s km/h", w[2].c_str()));
    } else {
        row(tr("Now"), tr("off the line's track"));
    }
    return card;
}

TrainSheet train_sheet(const Client& client, const std::string& number) {
    TrainSheet s;
    s.number = number;
    const sg::TrainMark* mark = nullptr;
    if (client.mirror.valid)
        for (const auto& t : client.state().trains)
            if (t.number == number) mark = &t;
    if (const TrainFacts* facts = client.facts_of(number)) {
        s.facts = *facts;
        s.told = true;
    }
    s.here = mark || (s.told && s.facts.present);
    s.kind = mark ? mark->kind : -1;
    for (const auto& t : client.timetable)
        if (s.kind < 0 && t.number == number) s.kind = t.kind;
    auto card = train_card(client, number, s.kind, true);
    s.schedule = std::move(card.schedule);
    if (!client.mirror.infra) return s;
    if (mark) s.warnings = warnings_of(client, *mark);
    const auto& in = client.infra();
    const std::int64_t start = client.hello().start_s;
    const auto clock = [&](const std::int64_t seconds) -> std::string {
        if (seconds < 0) return {};
        const std::int64_t total = start + seconds;
        char text[16];
        std::snprintf(text, sizeof text, "%02d:%02d", static_cast<int>(total / 3600 % 24), static_cast<int>(total / 60 % 60));
        return text;
    };
    const auto name = [&](const sg::StationId station) {
        return station != sg::StationId::none && ix(station) < in.stations.size() ? in.at(station).name : std::string();
    };
    // Its events: the mark's train, or the last one that had the number.
    auto id = mark ? mark->id : sg::TrainId::none;
    for (auto e = client.events().rbegin(); id == sg::TrainId::none && e != client.events().rend(); ++e)
        if (e->number == number) id = e->train;
    const sg::GraphEvent* first = nullptr;
    const sg::GraphEvent* last = nullptr;
    for (const auto& e : client.events()) {
        if (id != sg::TrainId::none ? e.train != id : e.number != number) continue;
        if (name(e.station).empty()) continue;
        if (!first) first = &e;
        last = &e;
    }
    const auto plan = plan_of(client, number);
    if (!plan.empty()) {
        s.formed = name(plan.front().station);
        s.bound = name(plan.back().station);
    }
    // What a dispatcher wrote, by whichever part came last.
    for (const auto part : {sg::TrainPapers::Part::locos, sg::TrainPapers::Part::cars})
        if (const auto* told = client.papers(s.facts.id, part)) {
            if (!told->from.empty()) s.formed = told->from;
            if (!told->to.empty()) s.bound = told->to;
        }
    if (last) {
        s.station = name(last->station);
        switch (last->kind) {
        case sg::GraphEvent::Kind::arrived: s.operation = tr("arr. (an operation, shortened)"); break;
        case sg::GraphEvent::Kind::departed: s.operation = tr("dep. (an operation, shortened)"); break;
        case sg::GraphEvent::Kind::passed: s.operation = tr("pass. (an operation, shortened)"); break;
        case sg::GraphEvent::Kind::appeared:
            s.operation = s.station == s.formed ? tr("formed (an operation, shortened)") : tr("appeared on the line (an operation)");
            break;
        case sg::GraphEvent::Kind::left:
            s.operation = s.station == s.bound ? tr("broken up (an operation, shortened)") : tr("left the line (an operation)");
            break;
        }
        const auto at = static_cast<std::int64_t>(last->tick / sg::ticks_per_second);
        s.time = clock(at);
        s.track = last->track;
        for (const auto& m : client.marks)
            if (last->hand != 0 && m.id == last->hand)
                s.by_hand = sg::mark_author(m, in) + ", " + clock(static_cast<std::int64_t>(m.written / sg::ticks_per_second));
        // The normative graph's time of the same operation there.
        for (const auto& stop : plan) {
            if (stop.station != last->station) continue;
            const bool arrived = last->kind == sg::GraphEvent::Kind::arrived;
            const std::int32_t norm = arrived ? (stop.arrival_s >= 0 ? stop.arrival_s : stop.departure_s) : (stop.departure_s >= 0 ? stop.departure_s : stop.arrival_s);
            if (norm >= 0) {
                s.plan_time = clock(norm);
                s.late_min = static_cast<int>(std::lround(static_cast<double>(at - norm) / 60.0));
            }
            break;
        }
    }
    s.from = !plan.empty() ? name(plan.front().station) : first ? name(first->station) : std::string();
    s.to = !plan.empty() ? name(plan.back().station) : std::string();
    if (mark && !mark->sections.empty() && ix(mark->sections.front()) < in.sections.size()) {
        const auto& section = in.at(mark->sections.front());
        if (section.station != sg::StationId::none) {
            s.now = name(section.station);
        } else if (section.stretch != sg::StretchId::none) {
            s.now = in.at(section.stretch).name;
        }
    } else if (last) {
        s.now = s.station;
    }
    return s;
}

} // namespace openrts::dispatch
