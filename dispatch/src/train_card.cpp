// A train's card: what the consoles show of one train (client.hpp).

#include <openrts/dispatch/client.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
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
        for (auto e = client.graph.rbegin(); id == sg::TrainId::none && e != client.graph.rend(); ++e)
            if (e->number == number) id = e->train;
        if (id != sg::TrainId::none)
            card.schedule = schedule_cells(client, sg::schedule_rows(client.infra(), std::span<const sg::GraphEvent>(client.graph), client.marks, id,
                                                                    plan_of(client, number), client.hello().start_s));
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
        std::string now = mark->standing ? tr("stands") : tr("runs");
        if (facts && !mark->standing && facts->speed_kmh > 0) now += ", " + trf("%d km/h", facts->speed_kmh);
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
                where = in.at(section.stretch).name + ", " + in.at(section.stretch).tracks[section.stretch_track].name + ", " + section.name;
            } else {
                where = section.name;
            }
            row(tr("Where"), std::move(where));
        }
    } else {
        row(tr("Now"), tr("off the line's track"));
    }
    return card;
}

} // namespace openrts::dispatch
