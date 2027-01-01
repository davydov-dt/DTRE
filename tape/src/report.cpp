// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/tape/report.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/simulation/tape.hpp>
#include <openrts/tape/files.hpp>
#include <openrts/tape/journal.hpp>
#include <openrts/tape/profile.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <limits>

namespace openrts::tape {
namespace {

using core::json5::Kind;
using core::json5::Value;
using ui::tr;
using ui::trf;

Value number(const double n) {
    Value v;
    v.kind = Kind::number;
    v.number = n;
    return v;
}

Value text(std::string s) {
    Value v;
    v.kind = Kind::string;
    v.string = std::move(s);
    return v;
}

double number_of(const Value* v, const double least, const double most, const double none) {
    if (!v || !v->is_number() || !std::isfinite(v->number)) return none;
    return std::clamp(v->number, least, most);
}

std::uint32_t count_of(const Value* v) { return static_cast<std::uint32_t>(number_of(v, 0.0, (std::numeric_limits<std::uint32_t>::max)(), 0.0)); }

std::string text_of(const Value* v) { return v && v->is_string() ? v->string : std::string(); }

} // namespace

std::optional<TapeReport> decode_tape(const std::filesystem::path& tape, const std::vector<Rule>& rules, std::string& error) {
    simulation::TapeReader reader(tape);
    (void)reader.refresh();
    const auto& records = reader.records();
    if (!reader.readable() || records.empty()) {
        error = tr("the tape holds no line");
        return std::nullopt;
    }
    JournalReader journal(journal_path(tape));
    (void)journal.refresh();
    const auto& rows = journal.rows();
    const auto distances = simulation::tape_distances(records);
    const auto profile = tape_profile(records);
    const auto events = journal_events(rows, records.size());
    const auto by_line = journal_rows_by_line(rows, records.size());
    const auto [train_number, kind] = journal_train(rows);
    TapeData data{records, distances, rows.empty() ? nullptr : &rows, rows.empty() ? nullptr : &events};
    data.kind = kind;
    data.rows_by_line = rows.empty() ? nullptr : &by_line;
    data.profile = &profile;
    const auto findings = analyse(data, rules);
    const auto summary = simulation::summarize_tape(records);

    TapeReport report;
    report.tape = utf8(tape.filename());
    report.train_number = train_number;
    report.kind = kind;
    report.journal = !rows.empty();
    report.begun = records.front().game_time;
    report.ended = records.back().game_time;
    report.distance = summary.distance;
    report.seconds = static_cast<std::uint32_t>(summary.seconds);
    report.top_speed = summary.top_speed * 3.6;
    report.stops = static_cast<std::uint32_t>(summary.stops.size());
    std::size_t facts = 0;
    for (const auto& f : findings) {
        const auto weight = severity_of(f, rules);
        if (weight == Severity::violation) ++report.violations;
        else if (weight == Severity::warning) ++report.remarks;
        else ++facts;
    }
    const std::size_t grave = report.violations + report.remarks;
    std::size_t room_for_facts = grave < report_findings_most ? report_findings_most - grave : 0;
    for (const auto& f : findings) {
        const auto weight = severity_of(f, rules);
        const bool room = report.findings.size() < report_findings_most && (weight != Severity::note || room_for_facts > 0);
        if (f.line >= records.size() || !room) {
            ++report.left_out;
            continue;
        }
        if (weight == Severity::note) --room_for_facts;
        const auto& rule = rules[f.rule];
        report.findings.push_back({.weight = weight,
                                   .clock = records[f.line].game_time,
                                   .place = place_text(records[f.line], f.line < distances.size() ? distances[f.line] : 0.0),
                                   .rule = tr(rule.title.c_str()),
                                   .value = finding_value_text(f, rules),
                                   .text = f.text});
    }
    return report;
}

std::string report_text(const TapeReport& r) {
    Value v;
    v.kind = Kind::object;
    const auto put = [&](const char* name, Value value) { v.members.emplace_back(name, std::move(value)); };
    put("tape", text(r.tape));
    put("number", number(r.train_number));
    put("kind", text(std::string(train_kind_id(r.kind))));
    put("journal", number(r.journal ? 1 : 0));
    put("begun", number(r.begun));
    put("ended", number(r.ended));
    put("metres", number(std::round(r.distance)));
    put("seconds", number(r.seconds));
    put("top", number(std::round(r.top_speed * 10.0) / 10.0));
    put("stops", number(r.stops));
    put("violations", number(r.violations));
    put("remarks", number(r.remarks));
    put("left_out", number(r.left_out));
    Value rows;
    rows.kind = Kind::array;
    for (const auto& f : r.findings) {
        Value row;
        row.kind = Kind::array;
        row.items = {number(static_cast<double>(f.weight)), number(f.clock), text(f.place), text(f.rule), text(f.value), text(f.text)};
        rows.items.push_back(std::move(row));
    }
    put("findings", std::move(rows));
    return core::json5::write(v);
}

std::string report_from(const std::string_view source, TapeReport& out) {
    const auto parsed = core::json5::parse(source);
    if (!parsed.ok() || !parsed.value->is_object()) return parsed.ok() ? std::string("not an object") : parsed.error;
    const auto& v = *parsed.value;
    constexpr double day = 86400.0;
    TapeReport r;
    r.tape = text_of(v.find("tape"));
    r.train_number = count_of(v.find("number"));
    r.kind = train_kind_from_id(text_of(v.find("kind")));
    r.journal = count_of(v.find("journal")) != 0;
    r.begun = static_cast<std::int32_t>(number_of(v.find("begun"), -1.0, day, -1.0));
    r.ended = static_cast<std::int32_t>(number_of(v.find("ended"), -1.0, day, -1.0));
    r.distance = number_of(v.find("metres"), 0.0, 1.0e9, 0.0);
    r.seconds = count_of(v.find("seconds"));
    r.top_speed = number_of(v.find("top"), 0.0, 1.0e4, 0.0);
    r.stops = count_of(v.find("stops"));
    r.violations = count_of(v.find("violations"));
    r.remarks = count_of(v.find("remarks"));
    r.left_out = count_of(v.find("left_out"));
    if (const auto* rows = v.find("findings"); rows && rows->is_array())
        for (const auto& row : rows->items) {
            if (r.findings.size() >= report_findings_most) break;
            if (!row.is_array() || row.items.size() < 6) continue;
            const auto weight = static_cast<int>(number_of(&row.items[0], 0.0, 2.0, 1.0));
            r.findings.push_back({.weight = static_cast<Severity>(weight),
                                  .clock = static_cast<std::int32_t>(number_of(&row.items[1], -1.0, day, -1.0)),
                                  .place = text_of(&row.items[2]),
                                  .rule = text_of(&row.items[3]),
                                  .value = text_of(&row.items[4]),
                                  .text = text_of(&row.items[5])});
        }
    out = std::move(r);
    return {};
}

std::string report_figures(const TapeReport& r) {
    return trf("%.1f km, %s, %.0f km/h at most, stops: %u", r.distance / 1000.0, duration_text(r.seconds).c_str(), r.top_speed,
               static_cast<unsigned>(r.stops));
}

std::string report_verdict(const TapeReport& r) {
    if (r.violations == 0 && r.remarks == 0) return tr("no violations");
    std::string out = trf("violations: %u", static_cast<unsigned>(r.violations));
    if (r.remarks > 0) out += ", " + trf("remarks: %u", static_cast<unsigned>(r.remarks));
    return out;
}

std::string received_text(const std::int64_t received) {
    const auto at = static_cast<std::time_t>(received);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &at);
#else
    localtime_r(&at, &local);
#endif
    char text[32];
    std::strftime(text, sizeof text, "%d.%m %H:%M", &local);
    return text;
}

} // namespace openrts::tape
