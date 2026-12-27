// The tape read back (tape/, docs/tape.md): the brake journal beside it and
// its events on the tape's lines (an old journal and one with the columns of
// 0.74.3), the track's profile from the lines' positions, the automatic
// analysis and its rules file (rules on the journal's columns, thresholds by
// the kind of traffic), the train's kind, the table and its CSV. On a tape made here, then on the real tapes found (openRTS's
// RTS_TAPES in the user's folder, OPENRTS_TEST_ROOT's, OPENRTS_TAPE_DIR):
// the analysis agrees with the summary there and the profile is sane.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <tuple>
#include <vector>

#include <openrts/simulation/tape.hpp>
#include <openrts/tape/analysis.hpp>
#include <openrts/tape/journal.hpp>
#include <openrts/tape/profile.hpp>
#include <openrts/tape/table.hpp>
#include <openrts/ui/text.hpp>

namespace {

namespace fs = std::filesystem;
using namespace openrts;
using simulation::TapeRecord;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

std::size_t count_of(const std::vector<tape::Finding>& findings, const std::vector<tape::Rule>& rules, const std::string& id) {
    return static_cast<std::size_t>(std::count_if(findings.begin(), findings.end(), [&](const tape::Finding& f) { return rules[f.rule].id == id; }));
}

const tape::Finding* first_of(const std::vector<tape::Finding>& findings, const std::vector<tape::Rule>& rules, const std::string& id) {
    for (const auto& f : findings)
        if (rules[f.rule].id == id) return &f;
    return nullptr;
}

// The built-in rules with the overspeeds' margins at the summary's 0.5 km/h.
std::vector<tape::Rule> summary_rules() {
    auto load = tape::parse_rules("{ rules: [ { id: 'overspeed', margin_kmh: 0.5, device_margin_kmh: 0.5 } ] }");
    check(load.errors.empty(), "the summary's margins read");
    return load.rules;
}

// A run made up: standing 10 s; moving at 15 m/s under a 60 km/h limit;
// 5 s at 18 m/s (64.8 km/h); a signal at stop come to and passed at 10 m/s;
// the pipe vented to 0 and the train stopped; 20 s standing; moving off.
// The way: along x, crossing a tile's edge, rising at 5 per mille for
// 600 m, then falling at 3.
std::vector<TapeRecord> made_tape() {
    std::vector<TapeRecord> out;
    double way = 0.0;
    float signal_distance = 900.0f;
    for (int i = 0; i < 120; ++i) {
        TapeRecord r;
        float v = 0.0f;
        if (i >= 10 && i < 30) v = 15.0f;
        else if (i >= 30 && i < 35) v = 18.0f;
        else if (i >= 35 && i < 70) v = 10.0f;
        else if (i >= 70 && i < 80) v = 10.0f - static_cast<float>(i - 69);
        else if (i >= 100) v = 8.0f;
        if (v < 0.0f) v = 0.0f;
        r.velocity = v;
        way += v;
        r.game_time = 10 * 3600 + i;
        r.speed_limit = 60.0f / 3.6f;
        r.train_pipe = i >= 70 && i < 73 ? 5.0f - 2.0f * static_cast<float>(i - 69) : i >= 73 && i < 100 ? 0.0f : 5.0f;
        if (r.train_pipe < 0.0f) r.train_pipe = 0.0f;
        // The signal: at STOP (0) 100 m ahead from line 48, reached at 58, then the next one at 800 m clear (6).
        if (i < 48) {
            r.signal = 6;
            signal_distance = 900.0f;
        } else if (i <= 58) {
            r.signal = 0;
            signal_distance = 100.0f - 10.0f * static_cast<float>(i - 48);
        } else {
            r.signal = 6;
            if (i == 59) signal_distance = 800.0f;
            signal_distance -= v;
        }
        r.signal_distance = signal_distance;
        // Along x from 900 m in tile 3 (its edge at 1024).
        double x = 900.0 + way;
        int tile = 3;
        while (x > 1024.0) {
            x -= 2048.0;
            ++tile;
        }
        r.tile_x = tile;
        r.tile_z = 14000;
        r.x = static_cast<float>(x);
        r.z = 10.0f;
        r.y = static_cast<float>(way <= 600.0 ? 100.0 + way * 0.005 : 103.0 - (way - 600.0) * 0.003);
        r.ordinate = static_cast<float>(800.0 + way / 1000.0);
        r.mass = 1.0e6;
        r.cars = 10;
        out.push_back(r);
    }
    return out;
}

void made_tape_checks(const fs::path& scratch) {
    const auto records = made_tape();
    const auto distances = simulation::tape_distances(records);
    const auto summary = simulation::summarize_tape(records);
    // The overspeed with the summary's margin (0.5 km/h; the testers' are 5 and 1).
    const auto rules = summary_rules();
    const tape::TapeData data{records, distances};
    const auto findings = tape::analyse(data, rules);

    check(count_of(findings, rules, "overspeed") == 1 && count_of(findings, rules, "overspeed") == summary.overspeeds.size(),
          "one overspeed, as the summary counts it");
    if (const auto* f = first_of(findings, rules, "overspeed")) {
        check(f->line == 30 && f->last == 34, "the overspeed's lines 30..34");
        check(std::abs(f->value - (18.0 * 3.6 - 60.0)) < 0.01, "the overspeed's value: km/h above the limit");
    }
    check(count_of(findings, rules, "stop_signal") == 1, "the signal at stop passed once");
    if (const auto* f = first_of(findings, rules, "stop_signal")) check(f->line == 58 && std::abs(f->value - 36.0) < 0.01, "passed at line 58, 36 km/h");
    check(count_of(findings, rules, "emergency") == 1, "one emergency by the pipe (no journal)");
    if (const auto* f = first_of(findings, rules, "emergency")) {
        check(f->line >= 69 && f->line <= 70, "the emergency where the pipe began to fall");
        check(f->text.find("остановился через") != std::string::npos, "the emergency says where it stopped: " + f->text);
    }
    check(count_of(findings, rules, "stop") == summary.stops.size() && summary.stops.size() == 1, "one standing after moving (the first 10 s are not one)");
    if (const auto* f = first_of(findings, rules, "stop")) check(f->line == 79 && f->value == 21.0, "the standing: lines 79..99, 21 s");
    check(tape::place_text(records[58], distances[58]).find("км пк") != std::string::npos, "the place by the kilometre posts");

    // The profile: +5 then -3 per mille, across the tile's edge.
    const auto profile = tape::tape_profile(records);
    check(profile.status == tape::TapeProfile::Status::ok, "a profile from the positions");
    check(profile.elements.size() == 2, "two grades, not " + std::to_string(profile.elements.size()));
    if (profile.elements.size() == 2) {
        check(std::abs(profile.elements[0].grade - 5.0) < 0.3, "rising 5 per mille: " + std::to_string(profile.elements[0].grade));
        check(std::abs(profile.elements[1].grade + 3.0) < 0.3, "falling 3 per mille: " + std::to_string(profile.elements[1].grade));
        check(profile.elements.back().last == records.size() - 1, "the last grade to the tape's end");
    }
    {
        auto still = records;
        for (auto& r : still) r.tile_x = r.tile_z = 0, r.x = r.z = 0.0f;
        check(tape::tape_profile(still).status == tape::TapeProfile::Status::no_coordinates, "no positions: no profile, and why");
    }

    // The brake journal beside it: its rows on the tape's lines, its events.
    const fs::path tape_file = scratch / "2026.12.18_10_00_00_test_trainlog_rts.txt";
    check(tape::journal_path(tape_file).filename() == "2026.12.18_10_00_00_test_trainlog_openrts.csv", "the journal's name");
    check(tape::tape_of_journal(tape::journal_path(tape_file)) == tape_file, "the tape of a journal");
    {
        std::ofstream out(tape::journal_path(tape_file), std::ios::binary);
        out << "\xEF\xBB\xBF" << "время;с_начала;событие;скорость_кмч;км;сигнал;до_сигнала_м;воздух;поезда_с_DLL;кран\r\n"
            << "10:00:00;0.02;начало;0.00;;CLEAR_1;900;реалистичный;-;II\r\n"
            << "10:00:58;58.50;;36.00;;STOP;5;реалистичный;-;II\r\n"
            << "10:01:10;70.80;кран VI, экстренное;36.00;;CLEAR_1;700;реалистичный;-;VI\r\n"
            << "10:01:11;71.30;волна экстренного от вагона 7: его управление: кран машиниста в VI, ЭПК или разрядка его DLL, экстренное;"
               "34.00;;CLEAR_1;690;реалистичный;-;VI\r\n"
            << "время;с_начала;событие;скорость_кмч;км;сигнал;до_сигнала_м;воздух;поезда_с_DLL;кран;в1_ТМ\r\n"
            << "10:01:40;100.10;кран V, экстренное снято;0.00;;CLEAR_1;690;реалистичный;-;V;0\r\n"
            << "10:01:41;100.6";  // a row being written: waits
    }
    tape::JournalReader reader(tape::journal_path(tape_file));
    check(reader.refresh() && reader.rows().size() == 5, "the journal's whole rows, a header again inside");
    const auto& rows = reader.rows();
    check(rows.size() == 5 && rows[2].valve == "VI" && rows[1].signal == "STOP" && rows[4].valve == "V", "its columns by the header");
    check(tape::journal_line(70.8, records.size()) == 70 && tape::journal_line(0.02, records.size()) == 0 &&
              tape::journal_line(1e6, records.size()) == records.size() - 1,
          "a row on the tape's line written at that second");
    const auto events = tape::journal_events(rows, records.size());
    check(events.size() == 4, "four rows with events");
    if (events.size() == 4) {
        check(events[0].kind == tape::EventKind::start && events[1].kind == tape::EventKind::emergency &&
                  events[2].kind == tape::EventKind::emergency && events[3].kind == tape::EventKind::emergency_off,
              "the events' kinds (a front saying emergency too)");
        check(tape::short_event(events[2].text) == "волна экстренного от ваг\xE2\x80\xA6", "a short form for the paper: " + tape::short_event(events[2].text));
        check(tape::short_event("кран V, экстренное снято") == "кран V", "its first part");
    }
    {
        std::ofstream more(tape::journal_path(tape_file), std::ios::binary | std::ios::app);
        more << "0;;0.00;;CLEAR_1;690;реалистичный;-;V;0\r\n";
    }
    check(reader.refresh() && reader.rows().size() == 6, "the row finished later is read");
    check(tape::event_kind("кран VI, ЭПТ вкл") == tape::EventKind::valve && tape::event_kind("ЭПТ выкл") == tape::EventKind::ep &&
              tape::event_kind("контроллер 3") == tape::EventKind::throttle,
          "other events' kinds");
    const auto by_line = tape::journal_rows_by_line(reader.rows(), records.size());
    check(by_line[0] == 0 && by_line[58] == 1 && by_line[70] == 2, "the journal's row in force at a line");

    // With the journal: the emergency by its events, one braking; the signal by its aspect.
    const tape::TapeData with{records, distances, &reader.rows(), &events};
    const auto journal_findings = tape::analyse(with, rules);
    check(count_of(journal_findings, rules, "emergency") == 1, "one emergency braking by the journal (its front taken with it)");
    if (const auto* f = first_of(journal_findings, rules, "emergency"))
        check(f->line == 70 && f->text.find("кран VI") != std::string::npos, "the emergency at the valve's VI: " + f->text);
    check(count_of(journal_findings, rules, "stop_signal") == 1, "the journal's STOP confirms the signal");
    {
        // An emergency begun standing (a train set up venting): left out unless asked.
        auto standing = events;
        standing.insert(standing.begin() + 1, tape::JournalEvent{2, 0.05, tape::EventKind::emergency_front, "волна экстренного от вагона 1", ""});
        const tape::TapeData data_standing{records, distances, &reader.rows(), &standing};
        check(count_of(tape::analyse(data_standing, rules), rules, "emergency") == 1, "an emergency begun standing: not by default");
        const auto asked = tape::parse_rules("{ rules: [ { id: 'emergency', min_speed_kmh: 0 } ] }");
        check(asked.errors.empty() && count_of(tape::analyse(data_standing, asked.rules), asked.rules, "emergency") == 2,
              "an emergency begun standing when asked");
    }
    {
        auto none = reader.rows();
        none[1].signal.clear();
        const tape::TapeData without_signal{records, distances, &none, &events};
        check(count_of(tape::analyse(without_signal, rules), rules, "stop_signal") == 0, "the journal: no signal there, nothing passed");
    }

    // The rules file: a rule changed, one switched off, one added (the testers').
    const auto load = tape::parse_rules(R"({
        // comments as JSON5 has them
        rules: [
          { id: "overspeed", margin_kmh: 10 },
          { id: "stop", enabled: false },
          { id: "overspeed_3", check: "overspeed", title: "Превышение более 3 км/ч", source: "testers", margin_kmh: 3, min_seconds: 2 },
          { id: "air_check", check: "air_check" },
          { id: "emergency", wheels: 2 },
        ],
    })");
    check(load.errors.size() == 2, "an unknown check and an unknown key are errors: " + std::to_string(load.errors.size()));
    check(load.rules.size() == tape::default_rules().size() + 1, "the built-in rules and one added");
    check(count_of(tape::analyse(data, tape::default_rules()), tape::default_rules(), "overspeed") == 0,
          "the testers' margin: 4.8 km/h over is within the speedometer's 5");
    const auto changed = tape::analyse(data, load.rules);
    check(count_of(changed, load.rules, "overspeed") == 0, "the margin raised: no overspeed");
    check(count_of(changed, load.rules, "stop") == 0, "a rule switched off finds nothing");
    check(count_of(changed, load.rules, "overspeed_3") == 1, "the rule added finds the overspeed");
    if (const auto* f = first_of(changed, load.rules, "overspeed_3")) check(load.rules[f->rule].source == tape::RuleSource::testers, "and is the testers'");
    const auto again = tape::parse_rules(tape::write_rules(load.rules));
    check(again.errors.empty() && again.rules.size() == load.rules.size(), "the table written reads back");
    bool same = again.rules.size() == load.rules.size();
    for (std::size_t k = 0; same && k < again.rules.size(); ++k) {
        const auto& a = again.rules[k];
        const auto& b = load.rules[k];
        const auto equal = [](const double x, const double y) { return (std::isnan(x) && std::isnan(y)) || x == y; }; // NaN: none
        same = a.id == b.id && a.check == b.check && a.title == b.title && a.source == b.source && a.severity == b.severity &&
               a.enabled == b.enabled && equal(a.param("margin_kmh"), b.param("margin_kmh")) && equal(a.param("min_seconds"), b.param("min_seconds"));
    }
    check(same, "every rule the same after writing and reading");
    check(!tape::parse_rules("{ rules: [ ").errors.empty(), "a broken file: an error, the built-in rules");
    {
        // STOP_AND_PROCEED (КЖ) passed: only when the rule asks.
        auto kzh = records;
        for (std::size_t i = 48; i <= 58; ++i) kzh[i].signal = 1;
        const tape::TapeData kzh_data{kzh, distances};
        check(count_of(tape::analyse(kzh_data, rules), rules, "stop_signal") == 0, "КЖ passed: not by default");
        const auto asked = tape::parse_rules("{ rules: [ { id: 'stop_signal', stop_and_proceed: 1 } ] }");
        check(asked.errors.empty() && count_of(tape::analyse(kzh_data, asked.rules), asked.rules, "stop_signal") == 1, "КЖ passed when asked");
    }

    // The table and its CSV.
    const auto profile_copy = profile;
    tape::TableData table{records, distances, profile_copy, &reader.rows(), &by_line, &events, &findings, {}, {}};
    tape::index_table(table);
    const auto columns = tape::table_columns();
    const auto column = [&](const std::string& id) {
        for (std::size_t c = 0; c < columns.size(); ++c)
            if (id == columns[c].id) return c;
        return columns.size();
    };
    check(tape::table_cell(table, column("speed"), 30) == "64.8", "the speed's cell");
    check(tape::table_cell(table, column("valve"), 71) == "VI", "the valve from the journal");
    check(tape::table_cell(table, column("events"), 70).find("экстренное") != std::string::npos, "the events at their line");
    check(tape::table_cell(table, column("findings"), 32) == "№1", "the finding spanning the line");
    check(tape::table_cell(table, column("grade"), 20) == "+5.0", "the grade at the line");
    const auto csv = tape::table_csv(table, {});
    check(csv.rfind("\xEF\xBB\xBF", 0) == 0, "the CSV with a BOM");
    check(static_cast<std::size_t>(std::count(csv.begin(), csv.end(), '\n')) == records.size() + 1, "a header and a row a line");
    check(csv.find("скорость, км/ч;") != std::string::npos, "the header in Russian, ';' between");
    std::vector<bool> shown(columns.size(), false);
    shown[column("line")] = shown[column("speed")] = true;
    const auto two = tape::table_csv(table, shown);
    check(two.find("\r\n31;64.8\r\n") != std::string::npos, "only the columns shown");
    check(tape::default_export_path(tape_file).filename().u8string() == u8"2026.12.18_10_00_00_test_trainlog_таблица.csv", "the export's name");

    // An old journal (no columns of 0.74.3): those not known, never guessed.
    check(rows.size() >= 5 && rows[0].train_number == 0 && rows[0].kind == tape::TrainKind::unknown && rows[0].map == -1 &&
              rows[0].k799 == -1 && rows[0].track_limit < 0.0f && rows[0].slipping == -1 && rows[0].epk_key == -1 &&
              rows[0].klub.empty() && rows[0].emergency_cause.empty(),
          "an old journal: the new columns not known");
    check(tape::journal_train(rows) == std::pair<std::uint32_t, tape::TrainKind>{0, tape::TrainKind::unknown}, "an old journal: no train");
    check(tape::table_cell(table, column("train_kind"), 10).empty() && tape::table_cell(table, column("map"), 10).empty(),
          "an old journal: empty cells for the new columns");
}

// The train's kind of traffic: by its makeup (a multiple unit), its number,
// its cars; not known otherwise.
void kind_checks() {
    using tape::TrainKind;
    using tape::KindBy;
    // {cars, traction, seated traction, seated engines, coaches, wagons, length}
    // ЭД4М, ЭД9М: every car an engine with seats (the trailers too).
    check(tape::train_kind({10, 10, 10, 10, 0, 0, 215.0}, 0).kind == TrainKind::multiple_unit, "engines with seats: a multiple unit");
    // Д1: motor cars with seats, trailers as coaches.
    const auto dmu = tape::train_kind({4, 2, 2, 2, 2, 0, 100.0}, 2001);
    check(dmu.kind == TrainKind::multiple_unit && dmu.by == KindBy::makeup, "motor cars with seats: a multiple unit, before its number");
    // Power cars without seats and motor cars with them, every car pulling.
    check(tape::train_kind({6, 6, 4, 4, 0, 0, 150.0}, 0).kind == TrainKind::multiple_unit, "power cars and motor cars: a multiple unit");
    // A railcar alone.
    check(tape::train_kind({1, 1, 1, 1, 0, 0, 24.0}, 0).kind == TrainKind::multiple_unit, "a railcar: a multiple unit");
    // Locomotives sent coupled: every car an engine, none with seats.
    check(tape::train_kind({8, 8, 0, 0, 0, 0, 180.0}, 0).kind == TrainKind::unknown, "locomotives coupled: not a multiple unit");
    // A locomotive with coaches made engines (0.1 hp, seats): not one either.
    check(tape::train_kind({12, 1, 0, 11, 0, 0, 280.0}, 0).kind == TrainKind::unknown, "coaches made engines behind a locomotive: not a multiple unit");
    // An engine alone (two sections), no number: not known.
    check(tape::train_kind({2, 2, 0, 0, 0, 0, 33.0}, 0).kind == TrainKind::unknown, "an engine alone: not known");
    check(tape::train_kind({2, 2, 0, 0, 0, 0, 33.0}, 2101).kind == TrainKind::freight, "an engine alone with a freight number");
    // A locomotive with coaches: passenger by its cars, by its number first.
    const auto coaches = tape::train_kind({11, 1, 0, 0, 10, 0, 260.0}, 0);
    check(coaches.kind == TrainKind::passenger && coaches.by == KindBy::cars, "coaches behind a locomotive: passenger by the cars");
    check(tape::train_kind({11, 1, 0, 0, 10, 0, 260.0}, 2001).kind == TrainKind::freight, "the number before the cars");
    check(tape::train_kind({11, 1, 0, 0, 10, 0, 260.0}, 6123).kind == TrainKind::passenger, "a suburban number behind a locomotive: passenger");
    // What has a passenger train's timetable: coaches behind a locomotive.
    check(tape::hauled_passenger({11, 1, 0, 0, 10, 0, 260.0}) && tape::hauled_passenger({12, 1, 0, 11, 0, 0, 280.0})
              && tape::hauled_passenger({12, 1, 0, 0, 10, 1, 280.0}),
          "coaches behind a locomotive, made engines or not, a baggage car among them");
    check(!tape::hauled_passenger({2, 2, 0, 0, 0, 0, 33.0}) && !tape::hauled_passenger({31, 1, 0, 0, 0, 30, 450.0})
              && !tape::hauled_passenger({31, 1, 0, 0, 3, 28, 450.0}) && !tape::hauled_passenger({4, 2, 2, 2, 2, 0, 100.0})
              && !tape::hauled_passenger({10, 0, 0, 0, 10, 0, 240.0}),
          "an engine alone, a freight train, a multiple unit, coaches with no engine: none");
    check(tape::train_kind({31, 1, 0, 0, 0, 30, 450.0}, 0).kind == TrainKind::freight, "wagons: freight by the cars");
    check(tape::train_kind({31, 1, 0, 0, 3, 28, 450.0}, 0).kind == TrainKind::unknown, "a mixed train, no number: not known");
    check(tape::train_kind({31, 1, 0, 0, 3, 28, 450.0}, 9001).kind == TrainKind::other, "a mixed train, a number of no range: other");
    check(tape::train_kind_of_number(2001) == TrainKind::freight && tape::train_kind_of_number(2998) == TrainKind::freight &&
              tape::train_kind_of_number(301) == TrainKind::passenger && tape::train_kind_of_number(698) == TrainKind::passenger &&
              tape::train_kind_of_number(6001) == TrainKind::passenger && tape::train_kind_of_number(700) == TrainKind::other &&
              tape::train_kind_of_number(0) == TrainKind::unknown,
          "the numbers' ranges");
    for (const auto kind : tape::train_kinds) {
        check(tape::train_kind_from_id(tape::train_kind_id(kind)) == kind, "a kind's id back");
        check(tape::train_kind_from_journal_name(tape::train_kind_journal_name(kind)) == kind, "a kind's journal name back");
    }
}

// The journal with the columns of 0.74.3, written as the game writes it and
// read back; the rules on them, and those by the kind of traffic.
void journal_columns_checks(const fs::path& scratch) {
    auto records = made_tape();
    // The KLUB's curve below the speed (36 km/h at 30) on lines 40..44.
    for (std::size_t i = 40; i <= 44; ++i) {
        records[i].klub_permitted = 30.0f;
        records[i].klub_why = "к светофору";
    }
    const auto distances = simulation::tape_distances(records);
    const fs::path tape_file = scratch / "2026.12.18_11_00_00_new_trainlog_rts.txt";
    {
        const std::string header = std::string("время;с_начала;событие;скорость_кмч;сигнал;кран;АЛСН_вкл;тележек_в_юзе;в1_ТМ;в2_ТМ") +
                                   tape::journal_extra_header() + "\r\n";
        std::ofstream out(tape::journal_path(tape_file), std::ios::binary);
        out << "\xEF\xBB\xBF" << header;
        struct Row {
            double t;
            const char* event;
            int key, sliding;
            const char* cause;
            int map, k799, slipping;
            float limit;
        };
        const Row list[] = {
            {0.02, "начало", 1, 0, "", 1, 0, 0, 80.0f},
            {12.0, "", 0, 0, "", 1, 0, 0, 80.0f},   // the ЭПК key off on lines 11..15
            {17.0, "", 1, 0, "", 1, 0, 0, 80.0f},
            {21.0, "", 1, 0, "", 0, 0, 0, 80.0f},   // without the map on lines 20..34
            {36.0, "", 1, 0, "", 1, 1, 0, 80.0f},   // К799 on lines 35..44
            {46.0, "", 1, 0, "", 1, 0, 2, 80.0f},   // two axles slipping on lines 45..47
            {49.0, "", 1, 0, "", 1, 0, 0, 80.0f},
            {71.0, "кран VI, экстренное", 1, 0, "кран машиниста", 1, 0, 0, 80.0f},
            {72.0, "волна экстренного от вагона 7: экстренное", 1, 0, "ЭПК", 1, 0, 0, 80.0f},
            {75.0, "", 1, 2, "ЭПК", 1, 0, 0, 80.0f}, // two bogies sliding on lines 74..76
            {78.0, "", 1, 0, "", 1, 0, 0, 80.0f},
        };
        for (const auto& r : list) {
            tape::JournalExtra extra;
            extra.train_number = 2001;
            extra.kind = tape::train_kind({31, 1, 0, 0, 0, 30, 450.0}, extra.train_number);
            extra.emergency_cause = r.cause;
            extra.klub = "КЛУБ-У";
            extra.klub_mode = "поездной";
            extra.map = r.map;
            extra.k799 = r.k799;
            extra.track_limit_kmh = r.limit;
            extra.slipping_axles = r.slipping;
            extra.vk = r.t == 49.0 ? 1 : 0;
            char head[160];
            std::snprintf(head, sizeof head, "10:00:00;%.2f;%s;0;CLEAR_1;II;%d;%d;5.0;5.0", r.t, r.event, r.key, r.sliding);
            out << head << tape::journal_extra_cells(extra) << "\r\n";
        }
    }
    tape::JournalReader reader(tape::journal_path(tape_file));
    check(reader.refresh() && reader.rows().size() == 11, "the new journal's rows");
    const auto& rows = reader.rows();
    if (rows.size() != 11) return;
    check(rows[0].train_number == 2001 && rows[0].kind == tape::TrainKind::freight && rows[0].kind_by == "номер" && rows[0].klub == "КЛУБ-У" &&
              rows[0].klub_mode == "поездной" && rows[0].map == 1 && rows[0].k799 == 0 && std::abs(rows[0].track_limit - 80.0f) < 0.01f &&
              rows[0].slipping == 0 && rows[0].epk_key == 1 && rows[0].sliding == 0,
          "the new columns read back");
    check(rows[1].epk_key == 0 && rows[3].map == 0 && rows[4].k799 == 1 && rows[5].slipping == 2 && rows[9].sliding == 2 &&
              rows[7].emergency_cause == "кран машиниста" && rows[6].vk == 1 && rows[5].vk == 0,
          "the new columns row by row");
    check(tape::journal_train(rows) == std::pair<std::uint32_t, tape::TrainKind>{2001, tape::TrainKind::freight}, "the train: its number and kind");
    {
        // Each column by its header's name: a row of per-car columns more.
        tape::JournalColumns columns;
        tape::JournalRow row;
        check(!tape::read_journal_line(std::string("время;с_начала;кран;в1_ТМ;в2_ТМ;в3_ТМ") + tape::journal_extra_header(), columns, row) &&
                  columns.number == 6,
              "a header with more cars: the number's column after theirs");
        tape::JournalExtra extra;
        extra.train_number = 6123;
        extra.kind = tape::train_kind({6, 6, 6, 6, 0, 0, 130.0}, 6123);
        check(tape::read_journal_line("10:00:00;1.0;II;5;5;5" + tape::journal_extra_cells(extra), columns, row), "its row");
        check(row.train_number == 6123 && row.kind == tape::TrainKind::multiple_unit && row.kind_by == "состав" && row.map == -1 &&
                  row.track_limit < 0.0f && row.slipping == -1 && row.vk == -1,
              "a multiple unit by its makeup; those not known empty");
    }

    const auto events = tape::journal_events(rows, records.size());
    tape::TapeData data{records, distances, &rows, &events};
    data.kind = tape::journal_train(rows).second;
    const auto rules = tape::default_rules();
    const auto findings = tape::analyse(data, rules);
    check(count_of(findings, rules, "epk_off") == 1, "moving with the ЭПК key off once");
    if (const auto* f = first_of(findings, rules, "epk_off")) check(f->line == 11 && f->last == 15, "the ЭПК off on lines 11..15");
    check(count_of(findings, rules, "no_map") == 1, "moving without the map once");
    if (const auto* f = first_of(findings, rules, "no_map")) check(f->line == 20 && f->last == 34 && f->text.find("КЛУБ-У") != std::string::npos, "without the map on lines 20..34: " + f->text);
    check(count_of(findings, rules, "k799") == 1, "К799 entered once");
    if (const auto* f = first_of(findings, rules, "k799")) check(f->line == 35 && f->last == 44 && std::abs(f->value - 36.0) < 0.01, "К799 on lines 35..44 at 36 km/h");
    check(count_of(findings, rules, "klub_curve") == 1, "above the KLUB's curve once");
    if (const auto* f = first_of(findings, rules, "klub_curve"))
        check(f->line == 40 && f->last == 44 && std::abs(f->value - 6.0) < 0.01 && f->text.find("к светофору") != std::string::npos,
              "6 km/h above the KLUB's 30 on lines 40..44: " + f->text);
    check(count_of(findings, rules, "wheel_slip") == 1, "wheel slip once");
    if (const auto* f = first_of(findings, rules, "wheel_slip")) check(f->line == 45 && f->last == 47, "slipping on lines 45..47");
    check(count_of(findings, rules, "wheel_slide") == 1, "wheel slide once");
    if (const auto* f = first_of(findings, rules, "wheel_slide")) check(f->line == 74 && f->last == 76, "sliding on lines 74..76");
    check(count_of(findings, rules, "emergency") == 1, "one emergency braking");
    if (const auto* f = first_of(findings, rules, "emergency"))
        check(f->text.find("причина: кран машиниста, ЭПК") != std::string::npos, "the emergency with its causes: " + f->text);
    if (const auto* f = first_of(findings, rules, "overspeed"))
        check(f->text.find("при установленной скорости 80") != std::string::npos, "the overspeed under the track's set speed: " + f->text);
    // The rules by the kind of traffic: none built in, so silent.
    for (const char* id : {"moving_unbraked", "brake_steps", "brake_test"}) {
        check(count_of(findings, rules, id) == 0, std::string("no thresholds, no findings: ") + id);
        for (const auto& r : rules)
            if (r.id == id) check(r.pending && r.silent_for(tape::TrainKind::freight), std::string("pending and silent: ") + id);
    }
    for (const auto& r : rules)
        if (r.id == "epk_off" || r.id == "wheel_slip") check(r.pending && !r.silent_for(tape::TrainKind::freight), "openRTS's thresholds, pending: " + r.id);

    // Thresholds by the kind: the file's.
    const auto load = tape::parse_rules(R"({ rules: [
        { id: 'standing_unbraked', freight: { max_seconds: 15 } },
        { id: 'moving_unbraked', freight: { max_seconds: 40, drop_atm: 0.5 } },
        { id: 'brake_steps', freight: { first_min_atm: 0.6, first_max_atm: 0.9 }, passenger: { first_min_atm: 0.4, first_max_atm: 0.6 },
          multiple_unit: { bc_min_atm: 1.5 } },
        { id: 'brake_test', freight: { discharge_min_atm: 0.5, hold_min_s: 10 }, passenger: { discharge_min_atm: 0.5, hold_min_s: 5 } },
        { id: 'wheel_slip', kinds: ['passenger'] },
        { id: 'k799', freight: { wrong: 1 } },
    ] })");
    check(load.errors.size() == 1, "an unknown threshold of a kind is an error: " + std::to_string(load.errors.size()));
    const auto freight = tape::analyse(data, load.rules);
    check(count_of(findings, rules, "standing_unbraked") == 0, "freight: 21 s standing within the built-in 30 min");
    check(count_of(freight, load.rules, "standing_unbraked") == 1, "freight: standing 21 s without a brake test (15 s the threshold)");
    if (const auto* f = first_of(freight, load.rules, "standing_unbraked"))
        check(f->line == 79 && f->last == 100 && f->value == 21.0, "the standing from line 79, the departure at 100");
    check(count_of(freight, load.rules, "moving_unbraked") == 1, "freight: moving 60 s without braking (40 s the threshold)");
    if (const auto* f = first_of(freight, load.rules, "moving_unbraked")) check(f->line == 10 && f->last == 69, "moving on lines 10..69 unbraked");
    check(count_of(freight, load.rules, "wheel_slip") == 0, "a rule for passenger trains only: not on a freight one");
    tape::TapeData as_passenger = data;
    as_passenger.kind = tape::TrainKind::passenger;
    const auto passenger = tape::analyse(as_passenger, load.rules);
    check(count_of(passenger, load.rules, "standing_unbraked") == 0 && count_of(passenger, load.rules, "moving_unbraked") == 0,
          "passenger: no thresholds given, silent");
    check(count_of(passenger, load.rules, "wheel_slip") == 1, "passenger: the passenger-only rule finds");

    // Brake steps and the brake test on a tape of their own: standing 20 s
    // with a test (0.5 let down, held 8 s, released), then moving with a
    // service braking of 0.5 and the cylinders at 1.2.
    std::vector<TapeRecord> steps(70);
    for (std::size_t i = 0; i < steps.size(); ++i) {
        auto& r = steps[i];
        r.game_time = 11 * 3600 + static_cast<int>(i);
        r.speed_limit = 60.0f / 3.6f;
        r.velocity = i >= 20 ? 15.0f : 0.0f;
        r.train_pipe = (i >= 3 && i <= 10) ? 4.5f : i == 40 ? 4.7f : (i >= 41 && i <= 52) ? 4.5f : 5.0f;
        r.cylinder = (i >= 4 && i <= 10) ? 1.0f : (i >= 43 && i <= 52) ? 1.2f : 0.0f;
        r.tile_x = 1;
        r.tile_z = 1;
        r.x = static_cast<float>(i >= 20 ? (i - 19) * 15.0 : 0.0);
    }
    const auto step_distances = simulation::tape_distances(steps);
    tape::TapeData step_data{steps, step_distances};
    const auto steps_with = [&](const tape::TrainKind kind) {
        step_data.kind = kind;
        return tape::analyse(step_data, load.rules);
    };
    const auto steps_freight = steps_with(tape::TrainKind::freight);
    check(count_of(steps_freight, load.rules, "brake_steps") == 1, "freight: a first step of 0.5 out of 0.6..0.9");
    if (const auto* f = first_of(steps_freight, load.rules, "brake_steps"))
        check(f->line == 40 && std::abs(f->value - 0.5) < 0.01, "the step at line 40, 0.5 let down: " + f->text);
    check(count_of(steps_freight, load.rules, "brake_test") == 1, "freight: the test held 8 s of 10: a departure without it");
    if (const auto* f = first_of(steps_freight, load.rules, "brake_test")) check(f->line == 20, "the departure at line 20");
    const auto steps_passenger = steps_with(tape::TrainKind::passenger);
    check(count_of(steps_passenger, load.rules, "brake_steps") == 0, "passenger: 0.5 within 0.4..0.6");
    check(count_of(steps_passenger, load.rules, "brake_test") == 0, "passenger: the test held 8 s of 5");
    const auto steps_unit = steps_with(tape::TrainKind::multiple_unit);
    check(count_of(steps_unit, load.rules, "brake_steps") == 1, "multiple unit: the cylinders 1.2 under 1.5");
    check(count_of(steps_unit, load.rules, "brake_test") == 0, "multiple unit: no test thresholds, silent");
    check(count_of(steps_with(tape::TrainKind::unknown), load.rules, "brake_steps") == 0, "kind not known: silent");

    // The file written and read back: the kinds' thresholds, their places, pending.
    const auto text = tape::write_rules(load.rules);
    const auto again = tape::parse_rules(text);
    check(again.errors.empty(), "the rules with kinds written read back");
    std::string differs = again.rules.size() == load.rules.size() ? "" : "the count";
    for (std::size_t k = 0; differs.empty() && k < again.rules.size(); ++k) {
        const auto& a = again.rules[k];
        const auto& b = load.rules[k];
        if (a.pending != b.pending || a.kinds != b.kinds || a.pending_kinds != b.pending_kinds) differs = a.id;
        for (const auto kind : tape::train_kinds)
            for (const auto& c : tape::checks())
                if (c.id == a.check)
                    for (const auto& p : c.params) {
                        const double x = a.for_kind(kind).param(p.name), y = b.for_kind(kind).param(p.name);
                        if (!((std::isnan(x) && std::isnan(y)) || x == y)) differs = a.id + "." + std::string(tape::train_kind_id(kind)) + "." + p.name;
                    }
    }
    check(differs.empty(), "every rule's kinds and thresholds the same after writing and reading: " + differs);
    const auto built_in = tape::write_rules(tape::default_rules());
    check(built_in.find("multiple_unit: {}") != std::string::npos && built_in.find("pending: true") != std::string::npos &&
              built_in.find("nan") == std::string::npos,
          "the built-in file: the kinds' empty places, pending, no NaN");
    check(tape::parse_rules(built_in).errors.empty(), "the built-in file reads back");
    check(built_in.find("multiple_unit: { pending: true, after_standing_s: 1200") != std::string::npos,
          "the built-in file: a multiple unit's thresholds as a passenger train's, may yet change");
    {
        const auto back = tape::parse_rules(built_in);
        bool same = back.rules.size() == tape::default_rules().size();
        for (std::size_t k = 0; same && k < back.rules.size(); ++k) same = back.rules[k].pending_kinds == tape::default_rules()[k].pending_kinds;
        check(same, "the kinds that may yet change read back");
        const auto cleared = tape::parse_rules("{ rules: [ { id: 'ep_check', multiple_unit: { pending: false } } ] }");
        for (const auto& r : cleared.rules)
            if (r.id == "ep_check") check(!r.pending_for(tape::TrainKind::multiple_unit), "pending: false clears it");
    }
}

// The three overspeeds: above the set speed (the gravest), above the limit in
// force under the set speed, above the КЛУБ's curve within both (a remark;
// none without the map).
void overspeed_split_checks() {
    std::vector<TapeRecord> tape(60);
    for (std::size_t i = 0; i < tape.size(); ++i) {
        auto& r = tape[i];
        r.game_time = 13 * 3600 + static_cast<int>(i);
        r.velocity = 15.0f; // 54 km/h
        if ((i >= 10 && i < 15) || (i >= 25 && i < 30)) r.velocity = 70.0f / 3.6f;
        if (i >= 40 && i < 45) r.velocity = 45.0f / 3.6f;
        r.speed_limit = (i >= 25 && i < 30 ? 50.0f : 60.0f) / 3.6f;
        r.klub_permitted = i >= 40 && i < 45 ? 40.0f : -1.0f;
    }
    std::vector<tape::JournalRow> rows;
    const auto row = [&](const double since, const float set) {
        tape::JournalRow j;
        j.since_start = since;
        j.track_limit = set;
        j.map = 1;
        j.klub = "КЛУБ-У";
        rows.push_back(j);
    };
    row(0.02, 80.0f);
    row(10.0, 60.0f); // lines 9..14: set 60
    row(16.0, 80.0f);
    const auto distances = simulation::tape_distances(tape);
    const std::vector<tape::JournalEvent> no_events;
    const tape::TapeData data{tape, distances, &rows, &no_events};
    const auto rules = tape::default_rules();
    const auto found = tape::analyse(data, rules);
    check(count_of(found, rules, "set_overspeed") == 1, "above the set speed once");
    if (const auto* f = first_of(found, rules, "set_overspeed"))
        check(f->line == 10 && f->last == 14 && std::abs(f->value - 10.0) < 0.01 && tape::is_violation(*f, rules), "70 over the set 60 on lines 10..14, a violation");
    check(count_of(found, rules, "overspeed") == 1, "above the limit in force under the set speed once (not where above the set speed)");
    if (const auto* f = first_of(found, rules, "overspeed"))
        check(f->line == 25 && f->last == 29 && f->text.find("при установленной скорости 80") != std::string::npos && tape::is_violation(*f, rules),
              "70 over the 50 in force under the set 80, a violation: " + f->text);
    check(count_of(found, rules, "klub_curve") == 1, "above the КЛУБ's curve once");
    if (const auto* f = first_of(found, rules, "klub_curve"))
        check(f->line == 40 && tape::severity_of(*f, rules) == tape::Severity::warning && !tape::is_violation(*f, rules), "the curve: a remark, not a violation");
    for (auto& j : rows) j.map = 0;
    check(count_of(tape::analyse(data, rules), rules, "klub_curve") == 0, "without the map, no curve");
}

// The brake release: a braking released by I (5 s in I, the ER to 5.6 over
// its 5.0), and one released by II; facts without norms, a violation out of
// the norms given for the kind.
void brake_release_checks() {
    std::vector<TapeRecord> tape(110);
    for (std::size_t i = 0; i < tape.size(); ++i) {
        auto& r = tape[i];
        r.game_time = 12 * 3600 + static_cast<int>(i);
        r.velocity = 15.0f;
        r.speed_limit = 80.0f / 3.6f;
        r.train_pipe = r.equalising = 5.0f;
        if (i >= 30 && i < 45) r.train_pipe = r.equalising = 4.5f;                  // braked
        else if (i >= 45 && i < 50) r.train_pipe = 5.4f, r.equalising = 5.6f;        // I
        else if (i >= 50 && i < 56) r.train_pipe = 5.3f, r.equalising = 5.5f;        // II, the overcharge going
        else if (i >= 56 && i < 60) r.train_pipe = r.equalising = 5.2f;
        else if (i >= 70 && i < 85) r.train_pipe = r.equalising = 4.6f;             // braked again
        r.cylinder = (i >= 32 && i < 48) ? 1.5f : i == 48 ? 1.0f : i == 49 ? 0.5f : (i >= 72 && i < 86) ? 1.2f : i == 86 ? 0.8f
                     : (i >= 87 && i < 90) ? 0.4f : 0.0f;
    }
    std::vector<tape::JournalRow> rows;
    const auto row = [&](const double since, const char* valve) {
        tape::JournalRow j;
        j.since_start = since;
        j.valve = valve;
        rows.push_back(j);
    };
    row(0.02, "II");
    row(31.0, "V");
    row(34.0, "IV");
    row(46.0, "I");
    row(51.0, "II");
    row(71.0, "V");
    row(74.0, "IV");
    row(86.0, "II");
    const auto distances = simulation::tape_distances(tape);
    const std::vector<tape::JournalEvent> no_events;
    tape::TapeData data{tape, distances, &rows, &no_events};
    data.kind = tape::TrainKind::freight;
    const auto rules = tape::default_rules();
    const auto found = tape::analyse(data, rules);
    check(count_of(found, rules, "brake_release") == 2, "two releases: " + std::to_string(count_of(found, rules, "brake_release")));
    std::vector<const tape::Finding*> releases;
    for (const auto& f : found)
        if (rules[f.rule].id == "brake_release") releases.push_back(&f);
    if (releases.size() == 2) {
        const auto& first = *releases[0];
        const auto& second = *releases[1];
        check(first.line == 45 && first.last == 50, "the release by I from line 45, the cylinders down at 50");
        check(std::abs(first.value - 0.6) < 0.01, "the ER 0.6 above the charged 5.0: " + std::to_string(first.value));
        check(first.text.find("положением I, 5.0 с в I") != std::string::npos && first.text.find("ТЦ отпущен за 0:05") != std::string::npos,
              "by I, 5 s in I, released in 5 s: " + first.text);
        check(second.line == 85 && std::abs(second.value) < 0.01 && second.text.find("положением II") != std::string::npos,
              "the release by II, no overcharge: " + second.text);
        check(first.fact && second.fact && !tape::is_violation(first, rules) && !tape::is_violation(second, rules),
              "no norms: facts, not violations");
    }
    // The norms for freight trains: the overcharge at most 0.5, released by I.
    const auto normed = tape::parse_rules("{ rules: [ { id: 'brake_release', freight: { overcharge_max_atm: 0.5, position: 1 } } ] }");
    check(normed.errors.empty(), "the release's norms read");
    const auto judged = tape::analyse(data, normed.rules);
    std::vector<const tape::Finding*> judged_releases;
    for (const auto& f : judged)
        if (normed.rules[f.rule].id == "brake_release") judged_releases.push_back(&f);
    check(judged_releases.size() == 2, "two releases judged");
    if (judged_releases.size() == 2) {
        check(tape::is_violation(*judged_releases[0], normed.rules) && judged_releases[0]->text.find("завышение УР 0.60 (норма") != std::string::npos,
              "the overcharge 0.6 over 0.5: a violation: " + judged_releases[0]->text);
        check(tape::is_violation(*judged_releases[1], normed.rules) && judged_releases[1]->text.find("отпуск положением II, по норме I") != std::string::npos,
              "released by II where I is the norm: a violation: " + judged_releases[1]->text);
    }
    data.kind = tape::TrainKind::passenger;
    for (const auto& f : tape::analyse(data, normed.rules))
        if (normed.rules[f.rule].id == "brake_release") check(f.fact, "passenger: no norms given, a fact");
}

// A tape made line by line along x (a tile's edge crossed as it comes):
// `each(i, r)` sets a line's speed and pressures, `grade(way)` the track's
// per mille where the train is (its height from it).
template <typename Each, typename Grade>
std::vector<TapeRecord> made_run(const std::size_t lines, Each each, Grade grade) {
    std::vector<TapeRecord> out(lines);
    double way = 0.0, height = 100.0;
    for (std::size_t i = 0; i < lines; ++i) {
        auto& r = out[i];
        r.game_time = 14 * 3600 + static_cast<int>(i);
        r.speed_limit = 100.0f / 3.6f;
        r.train_pipe = r.equalising = 5.0f;
        r.signal = 6;
        r.signal_distance = 2000.0f;
        each(i, r);
        const double v = std::abs(static_cast<double>(r.velocity));
        way += v;
        height += v * grade(way) / 1000.0;
        double x = way;
        int tile = 0;
        while (x > 1024.0) {
            x -= 2048.0;
            ++tile;
        }
        r.tile_x = tile;
        r.tile_z = 100;
        r.x = static_cast<float>(x);
        r.y = static_cast<float>(height);
        r.ordinate = static_cast<float>(100.0 + way / 1000.0);
        r.cars = 10;
        r.mass = 5.0e5;
    }
    return out;
}
const auto level = [](double) { return 0.0; };

tape::JournalRow valve_row(const double since, const char* valve) {
    tape::JournalRow row;
    row.since_start = since;
    row.valve = valve;
    return row;
}

std::vector<const tape::Finding*> all_of(const std::vector<tape::Finding>& findings, const std::vector<tape::Rule>& rules, const std::string& id) {
    std::vector<const tape::Finding*> out;
    for (const auto& f : findings)
        if (rules[f.rule].id == id) out.push_back(&f);
    return out;
}

// The testers' norms (2026-12-19): the overspeeds' margins by the device,
// the emergency by its cause, the cab's signal, the speed coming to a
// signal at stop.
void testers_signals_checks() {
    const auto rules = tape::default_rules();
    const std::vector<tape::JournalEvent> no_events;
    {
        // 63 and 66 km/h under a 60 limit: by the speedometer (5) only the 66;
        // with the КЛУБ (1) both.
        const auto make = [](const float fast, const float klub) {
            return made_run(30, [&](const std::size_t i, TapeRecord& r) {
                r.velocity = (i >= 10 && i < 15 ? fast : 50.0f) / 3.6f;
                r.speed_limit = 60.0f / 3.6f;
                r.klub_permitted = klub;
            }, level);
        };
        for (const float fast : {63.0f, 66.0f})
            for (const float klub : {-1.0f, 80.0f}) {
                const auto tape = make(fast, klub);
                const auto distances = simulation::tape_distances(tape);
                const tape::TapeData data{tape, distances};
                const auto found = tape::analyse(data, rules);
                const bool device = klub >= 0.0f;
                const std::size_t expected = device || fast > 65.0f ? 1 : 0;
                check(count_of(found, rules, "overspeed") == expected, "the overspeed's margin by the device: " + std::to_string(fast));
                if (const auto* f = first_of(found, rules, "overspeed"))
                    check(f->text.find(device ? "допуск 1 км/ч: КЛУБ" : "допуск 5 км/ч: скоростемер") != std::string::npos, "the margin said: " + f->text);
            }
    }
    {
        // The emergency by its cause: the driver's valve alone a fact; the ЭПК, the КОН, none known a violation.
        const auto tape = made_run(60, [](const std::size_t, TapeRecord& r) { r.velocity = 20.0f; }, level);
        const auto distances = simulation::tape_distances(tape);
        const auto judged = [&](const char* first, const char* second, const std::vector<tape::Rule>& with) {
            std::vector<tape::JournalRow> rows = {valve_row(0.02, "II"), valve_row(21.0, "VI"), valve_row(22.0, "VI")};
            rows[1].event = "кран VI, экстренное";
            rows[1].emergency_cause = first;
            rows[2].event = "волна экстренного от вагона 5: экстренное";
            rows[2].emergency_cause = second;
            const auto events = tape::journal_events(rows, tape.size());
            const tape::TapeData data{tape, distances, &rows, &events};
            const auto found = tape::analyse(data, with);
            const auto list = all_of(found, with, "emergency");
            check(list.size() == 1, "one emergency braking");
            return list.size() == 1 ? tape::severity_of(*list[0], with) : tape::Severity::note;
        };
        check(judged("кран машиниста", "кран машиниста, ускоритель экстренного", rules) == tape::Severity::note,
              "by the driver's valve (its accelerators after it): a fact");
        check(judged("кран машиниста", "ЭПК", rules) == tape::Severity::violation, "the ЭПК: a violation");
        check(judged("КОН", "", rules) == tape::Severity::violation, "the КОН: a violation");
        check(judged("", "", rules) == tape::Severity::violation, "the cause not known: a violation");
        const auto strict = tape::parse_rules("{ rules: [ { id: 'emergency', valve_fact: 0 } ] }");
        check(judged("кран машиниста", "", strict.rules) == tape::Severity::violation, "valve_fact 0: the valve's a violation too");
    }
    {
        // The cab's signal: КЖ at 70 (above 60), К on the move (no stop before
        // it), К with К799, КЖ with the ЭПК key off.
        const auto tape = made_run(80, [](const std::size_t, TapeRecord& r) { r.velocity = 70.0f / 3.6f; }, level);
        const auto distances = simulation::tape_distances(tape);
        std::vector<tape::JournalRow> rows;
        const auto row = [&](const double since, const int cab, const int key, const int k799) {
            auto j = valve_row(since, "II");
            j.cab_signal = cab;
            j.epk_key = key;
            j.k799 = k799;
            rows.push_back(j);
        };
        row(0.02, 7, 1, 0);
        row(11.0, 1, 1, 0); // КЖ on lines 10..19
        row(21.0, 7, 1, 0);
        row(31.0, 0, 1, 0); // К on lines 30..39
        row(41.0, 7, 1, 0);
        row(51.0, 0, 1, 1); // К with К799 on lines 50..59
        row(61.0, 1, 0, 0); // the key off: out
        const auto events = tape::journal_events(rows, tape.size());
        const tape::TapeData data{tape, distances, &rows, &events};
        const auto found = tape::analyse(data, rules);
        check(count_of(found, rules, "cab_kzh") == 1, "above 60 under КЖ once");
        if (const auto* f = first_of(found, rules, "cab_kzh")) check(f->line == 10 && f->last == 19 && std::abs(f->value - 70.0) < 0.1, "КЖ on lines 10..19: " + f->text);
        const auto passed = all_of(found, rules, "cab_red");
        check(passed.size() == 2, "К on the move twice (К799 no exception)");
        if (passed.size() == 2) {
            check(passed[0]->line == 30 && passed[0]->last == 39 && tape::is_violation(*passed[0], rules) &&
                      passed[0]->text.find("без остановки перед ним") != std::string::npos && passed[0]->text.find("до 70 км/ч под К") != std::string::npos &&
                      passed[0]->text.find("ВК в журнале нет") != std::string::npos,
                  "К on lines 30..39: no stop, 70 km/h: " + passed[0]->text);
            check(passed[1]->line == 50 && tape::is_violation(*passed[1], rules), "К with К799: a violation too");
        }
        check(count_of(found, rules, "k799") == 1 && tape::is_violation(*first_of(found, rules, "k799"), rules), "К799 entered: a violation");
        tape::JournalColumns columns;
        tape::JournalRow read;
        check(!tape::read_journal_line("время;с_начала;АЛСН_вкл;огонь_АЛСН;станция", columns, read) &&
                  tape::read_journal_line("10:00:00;1.0;1;1;Зеньково", columns, read) && read.cab_signal == 1 && read.epk_key == 1 &&
                  read.station == "Зеньково" && read.station_known,
              "the cab signal's and the station's columns read");
        check(tape::read_journal_line("время;с_начала;кран", columns, read) == false && tape::read_journal_line("10:00:00;1.0;II", columns, read) &&
                  read.cab_signal == -1 && !read.station_known,
              "without them: not known");
    }
    {
        // A signal at stop passed: Ж on lines 0..19, КЖ 20..29 (stopping on
        // 25..29 when `stop`), К 30..49 at `pass` km/h, З after. `vk`: -1 the
        // journal without the ВК (no КЛУБ), 0 the КЛУБ's not pressed, 1 the
        // ВК pressed standing on КЖ.
        const auto passing = [&](const bool stop, const int vk, const float pass) {
            const auto tape = made_run(80, [&](const std::size_t i, TapeRecord& r) {
                float v = 40.0f;
                if (stop && i >= 20 && i < 30) v = i < 25 ? 40.0f - 8.0f * static_cast<float>(i - 20) : 0.0f;
                if (i >= 30 && i < 50) v = pass;
                r.velocity = v / 3.6f;
            }, level);
            const auto distances = simulation::tape_distances(tape);
            std::vector<tape::JournalRow> rows;
            const auto row = [&](const double since, const int cab, const int pressed) {
                auto j = valve_row(since, "II");
                j.cab_signal = cab;
                j.epk_key = 1;
                if (vk >= 0) {
                    j.klub = "КЛУБ-У";
                    j.vk = pressed;
                }
                rows.push_back(j);
            };
            row(0.02, 4, 0);
            row(21.0, 1, 0);
            row(28.0, 1, vk > 0 ? 1 : 0); // line 27, standing
            row(31.0, 0, vk > 0 ? 1 : 0);
            row(51.0, 7, 0);
            const tape::TapeData data{tape, distances, &rows, &no_events};
            const auto found = tape::analyse(data, rules);
            const auto list = all_of(found, rules, "cab_red");
            check(list.size() == 1, "one К on the move");
            return list.size() == 1 ? *list[0] : tape::Finding{};
        };
        const auto by_rules = passing(true, 1, 15.0f);
        check(by_rules.fact && by_rules.line == 30 && by_rules.last == 49 && by_rules.text.find("по правилам: после остановки, с ВК, под К не выше 15") != std::string::npos,
              "stopped, the ВК, 15 km/h: by the rules, a fact: " + by_rules.text);
        const auto no_vk = passing(true, 0, 15.0f);
        check(!no_vk.fact && no_vk.text.find("без ВК КЛУБ") != std::string::npos, "the КЛУБ's ВК not pressed: a violation: " + no_vk.text);
        const auto fast = passing(true, 1, 25.0f);
        check(!fast.fact && fast.text.find("до 25 км/ч под К (норма — не выше 20)") != std::string::npos, "25 km/h under К: a violation: " + fast.text);
        const auto old = passing(true, -1, 15.0f);
        check(old.fact && old.text.find("ВК в журнале нет: проверены только остановка и скорость") != std::string::npos,
              "no ВК in the journal: the stop and the speed only: " + old.text);
        const auto unstopped = passing(false, 1, 15.0f);
        check(!unstopped.fact && unstopped.text.find("без остановки перед ним") != std::string::npos, "no stop before it: a violation: " + unstopped.text);

        // К lit standing (the frequency changed, the ЭК off), then Б by the ВК
        // with the РБ, moving at 30: no passing; the ЭК off standing nothing.
        const auto tape = made_run(60, [](const std::size_t i, TapeRecord& r) { r.velocity = (i < 20 ? 0.0f : 30.0f) / 3.6f; }, level);
        const auto distances = simulation::tape_distances(tape);
        std::vector<tape::JournalRow> rows;
        const auto row = [&](const double since, const int cab, const int vk, const int map) {
            auto j = valve_row(since, "II");
            j.cab_signal = cab;
            j.epk_key = 1;
            j.klub = "КЛУБ-У";
            j.klub_mode = "поездной";
            j.vk = vk;
            j.map = map;
            rows.push_back(j);
        };
        row(0.02, 1, 0, 1);
        row(6.0, 1, 0, 0);  // the ЭК off standing
        row(9.0, 0, 0, 0);  // К (the frequency changed)
        row(16.0, 0, 2, 1); // the ВК with the РБ: Б; the ЭК on again
        row(40.0, 0, 2, 1);
        const tape::TapeData data{tape, distances, &rows, &no_events};
        const auto found = tape::analyse(data, rules);
        check(count_of(found, rules, "cab_red") == 0, "К lit standing, then Б by the ВК with the РБ: no passing");
        check(count_of(found, rules, "no_map") == 0, "the ЭК off standing: no finding");
        check(count_of(found, rules, "k799") == 0, "no К799: none");
    }
    {
        // Coming to a signal at stop at 40 km/h from 600 m, slowing to 15 at line 40.
        const auto make = [](const std::uint32_t aspect) {
            float distance = 600.0f;
            return made_run(60, [&, aspect](const std::size_t i, TapeRecord& r) {
                r.velocity = (i < 40 ? 40.0f : 15.0f) / 3.6f;
                r.signal = aspect;
                r.signal_distance = distance;
                distance -= r.velocity;
            }, level);
        };
        const auto stop = make(0);
        const auto distances = simulation::tape_distances(stop);
        const tape::TapeData data{stop, distances};
        const auto found = tape::analyse(data, rules);
        check(count_of(found, rules, "red_approach") == 1, "too fast within 400 m of a signal at stop once");
        if (const auto* f = first_of(found, rules, "red_approach"))
            check(f->line >= 18 && f->line <= 19 && f->last == 39 && std::abs(f->value - 40.0) < 0.1 && stop[f->line].signal_distance <= 400.0f,
                  "from 400 m until slowed to 15 km/h: " + f->text);
        std::vector<tape::JournalRow> clear = {valve_row(0.02, "II")};
        clear[0].signal = "CLEAR_1";
        const tape::TapeData cleared{stop, distances, &clear, &no_events};
        check(count_of(tape::analyse(cleared, rules), rules, "red_approach") == 0, "the journal: no signal at stop there");
        const auto proceed = make(1);
        const tape::TapeData block{proceed, distances};
        check(count_of(tape::analyse(block, rules), rules, "red_approach") == 1, "STOP_AND_PROCEED too: every signal");
        const auto only_stop = tape::parse_rules("{ rules: [ { id: 'red_approach', stop_and_proceed: 0 } ] }");
        check(count_of(tape::analyse(block, only_stop.rules), only_stop.rules, "red_approach") == 0, "STOP_AND_PROCEED left out when asked");
        // With the cab's signal known: Б on it, no red; КЖ, one.
        std::vector<tape::JournalRow> cab = {valve_row(0.02, "II")};
        cab[0].signal = "STOP_AND_PROCEED";
        cab[0].epk_key = 1;
        cab[0].cab_signal = 2;
        const tape::TapeData with_cab{proceed, distances, &cab, &no_events};
        check(count_of(tape::analyse(with_cab, rules), rules, "red_approach") == 0, "STOP_AND_PROCEED with Б on the cab: no red");
        cab[0].cab_signal = 1;
        check(count_of(tape::analyse(with_cab, rules), rules, "red_approach") == 1, "STOP_AND_PROCEED with КЖ on the cab: one");
    }
}

// The standing without a brake test: passenger 20 min, freight 30, from
// the last release on the standing.
void testers_standing_checks() {
    const auto rules = tape::default_rules();
    // Moving 60 km/h, braked at 80, standing 100..1700, released at 130; a
    // test (braked, released) at 1500 when asked; departing at 1701.
    const auto make = [](const bool test) {
        return made_run(1800, [test](const std::size_t i, TapeRecord& r) {
            r.velocity = i < 100 ? (i < 80 ? 60.0f : 60.0f - 3.0f * static_cast<float>(i - 80)) / 3.6f : i <= 1700 ? 0.0f : 20.0f / 3.6f;
            if (i >= 80 && i < 130) r.train_pipe = r.equalising = 4.5f;
            if (i > 80 && i < 135) r.cylinder = 1.5f;
            if (test && i >= 1500 && i < 1520) r.train_pipe = r.equalising = 4.5f, r.cylinder = 1.5f;
            if (test && i >= 1520 && i < 1525) r.cylinder = 1.0f;
        }, level);
    };
    const auto tape = make(false);
    const auto distances = simulation::tape_distances(tape);
    tape::TapeData data{tape, distances};
    data.kind = tape::TrainKind::passenger;
    const auto found = tape::analyse(data, rules);
    check(count_of(found, rules, "standing_unbraked") == 1, "passenger: 26 min from the release to the departure");
    if (const auto* f = first_of(found, rules, "standing_unbraked"))
        check(f->line == 130 && f->last == 1701 && f->value == 1571.0 && f->text.find("после последнего отпуска") != std::string::npos,
              "from the release at 130 to the departure at 1701: " + f->text);
    data.kind = tape::TrainKind::freight;
    check(count_of(tape::analyse(data, rules), rules, "standing_unbraked") == 0, "freight: within 30 min");
    data.kind = tape::TrainKind::multiple_unit;
    check(count_of(tape::analyse(data, rules), rules, "standing_unbraked") == 1, "a multiple unit: as a passenger train");
    data.kind = tape::TrainKind::unknown;
    check(count_of(tape::analyse(data, rules), rules, "standing_unbraked") == 0, "the kind not known: silent");
    const auto tested = make(true);
    tape::TapeData data_tested{tested, distances};
    data_tested.kind = tape::TrainKind::passenger;
    check(count_of(tape::analyse(data_tested, rules), rules, "standing_unbraked") == 0, "a braking and release on the standing: tested");
}

// The brakes checked in the way: a pneumatic check from 60 km/h at line
// 100 (the ER let down by `step`, the speed down by `drop`, released at
// 120 by `by`, the ER to 5.0 + `over`), the ЭПТ check at 200 when asked.
struct CheckRun {
    float step = 0.6f;
    float drop = 14.0f;
    const char* by = "I";
    float over = 0.0f;
    int ep_at = -1;       // the ЭПТ check's line (-1 none)
    float ep_bc = 1.2f;
    double ep_first = 1.5; // s in I after it
    const char* braking = "V"; // the valve for the pneumatic check
};
std::pair<std::vector<TapeRecord>, std::vector<tape::JournalRow>> check_run(const CheckRun& c, const std::size_t lines = 300,
                                                                            const std::function<double(double)>& grade = level) {
    const auto speed = [&](const std::size_t i) {
        if (i < 60) return 0.0f;
        float v = 60.0f;
        if (i >= 100) v -= c.drop * static_cast<float>((std::min)(i, std::size_t{119}) - 100) / 19.0f;
        if (c.ep_at >= 0 && i >= static_cast<std::size_t>(c.ep_at))
            v -= 12.0f * static_cast<float>((std::min)(i, static_cast<std::size_t>(c.ep_at) + 15) - static_cast<std::size_t>(c.ep_at)) / 15.0f;
        return v;
    };
    auto tape = made_run(lines, [&](const std::size_t i, TapeRecord& r) {
        r.velocity = speed(i) / 3.6f;
        r.ep = i >= 60;
        if (i >= 100 && i < 120) r.train_pipe = r.equalising = 5.0f - c.step;
        if (i >= 102 && i < 122) r.cylinder = 1.5f;
        if (i >= 120 && i < 124) r.equalising = 5.0f + c.over;
        if (c.ep_at >= 0) {
            const auto e = static_cast<std::size_t>(c.ep_at);
            if (i > e && i < e + 16) r.cylinder = c.ep_bc;
        }
    }, grade);
    std::vector<tape::JournalRow> rows = {valve_row(0.02, "II"), valve_row(101.0, c.braking), valve_row(102.0, "IV"), valve_row(121.0, c.by),
                                          valve_row(124.0, "II")};
    if (c.ep_at >= 0) {
        const double at = c.ep_at + 1.0;
        rows.push_back(valve_row(at, "VЭ"));
        rows.push_back(valve_row(at + 1.0, "IV"));
        rows.push_back(valve_row(at + 16.0, "I"));
        rows.push_back(valve_row(at + 16.0 + c.ep_first, "II"));
    }
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.since_start < b.since_start; });
    return {std::move(tape), std::move(rows)};
}

void testers_efficiency_checks() {
    const auto rules = tape::default_rules();
    const std::vector<tape::JournalEvent> no_events;
    const auto run = [&](const CheckRun& c, const tape::TrainKind kind, const std::vector<tape::Rule>& with) {
        const auto [tape, rows] = check_run(c);
        const auto distances = simulation::tape_distances(tape);
        tape::TapeData data{tape, distances, &rows, &no_events};
        data.kind = kind;
        return tape::analyse(data, with);
    };
    {
        const auto found = run({}, tape::TrainKind::passenger, rules);
        check(count_of(found, rules, "brake_efficiency") == 1, "passenger: the check after the first departure");
        if (const auto* f = first_of(found, rules, "brake_efficiency"))
            check(f->fact && f->line == 100 && std::abs(f->value - 0.6) < 0.01 && f->text.find("снижение скорости на 14") != std::string::npos,
                  "a step of 0.6 by the ER, 14 km/h down, by I to the charged: within the norms: " + f->text);
        check(count_of(found, rules, "brake_efficiency_due") == 0, "no stations: the time not judged");
    }
    const auto violation = [&](const CheckRun& c, const tape::TrainKind kind, const std::string& what) {
        const auto found = run(c, kind, rules);
        const auto* f = first_of(found, rules, "brake_efficiency");
        check(f && tape::is_violation(*f, rules) && f->text.find(what) != std::string::npos, "out of the norm: " + what + ": " + (f ? f->text : ""));
    };
    violation({.step = 0.3f}, tape::TrainKind::passenger, "ступень 0.30 (норма 0.50–0.70 ±0.10)");
    violation({.drop = 6.0f}, tape::TrainKind::passenger, "снижение скорости на 6 км/ч (норма — не меньше 10)");
    violation({.by = "II"}, tape::TrainKind::passenger, "отпуск положением II, по норме I");
    violation({.over = 0.3f}, tape::TrainKind::passenger, "завышение УР 0.30 (норма 0.00 ±0.10)");
    violation({}, tape::TrainKind::freight, "завышение УР 0.00 (норма 0.50–0.60 ±0.10)");
    {
        const auto found = run({.over = 0.55f}, tape::TrainKind::freight, rules);
        const auto* f = first_of(found, rules, "brake_efficiency");
        check(f && f->fact, "freight: the ER 0.55 above the charged: within the norm");
        check(count_of(run({.over = 0.75f}, tape::TrainKind::freight, rules), rules, "brake_efficiency") == 1 &&
                  tape::is_violation(*first_of(run({.over = 0.75f}, tape::TrainKind::freight, rules), rules, "brake_efficiency"), rules),
              "freight: 0.75 above, past the tolerance");
        check(count_of(run({}, tape::TrainKind::unknown, rules), rules, "brake_efficiency") == 0, "the kind not known: not for it");
        check(count_of(run({.braking = "VЭ"}, tape::TrainKind::passenger, rules), rules, "brake_efficiency") == 0,
              "the pipe crept down under VЭ: no pneumatic check");
        // The handle passing II on its way to I: released by I.
        const auto [passing, passing_rows] = check_run({});
        auto through = passing_rows;
        through.push_back(valve_row(120.6, "II"));
        std::sort(through.begin(), through.end(), [](const auto& a, const auto& b) { return a.since_start < b.since_start; });
        const auto passing_distances = simulation::tape_distances(passing);
        tape::TapeData data_through{passing, passing_distances, &through, &no_events};
        data_through.kind = tape::TrainKind::passenger;
        const auto through_found = tape::analyse(data_through, rules);
        const auto* by_first = first_of(through_found, rules, "brake_efficiency");
        check(by_first && by_first->fact && by_first->text.find("положением I, 3.0 с в I") != std::string::npos, "II passed on the way to I: by I: " + (by_first ? by_first->text : ""));
    }
    {
        // The ЭПТ check: after the pneumatic one; before it; the cylinders too high; out of 1..2 s in I.
        const auto ep = [&](const CheckRun& c, const tape::TrainKind kind) {
            const auto found = run(c, kind, rules);
            return std::make_pair(count_of(found, rules, "ep_check"), found);
        };
        auto [count, found] = ep({.ep_at = 200}, tape::TrainKind::passenger);
        check(count == 1, "passenger: the ЭПТ check found");
        if (const auto* f = first_of(found, rules, "ep_check"))
            check(f->fact && f->line == 200 && std::abs(f->value - 1.2) < 0.01 && f->text.find("1.5 с в I") != std::string::npos,
                  "the cylinders 1.2, 12 km/h down, 1.5 s in I: within the norms: " + f->text);
        check(ep({.ep_at = 200}, tape::TrainKind::freight).first == 0, "freight: no ЭПТ check");
        check(ep({.ep_at = 200}, tape::TrainKind::multiple_unit).first == 1, "a multiple unit: as a passenger train");
        const auto bad = [&](const CheckRun& c, const std::string& what) {
            const auto [n, list] = ep(c, tape::TrainKind::passenger);
            const auto* f = first_of(list, rules, "ep_check");
            check(n == 1 && f && tape::is_violation(*f, rules) && f->text.find(what) != std::string::npos, "the ЭПТ check: " + what + ": " + (f ? f->text : ""));
        };
        bad({.ep_at = 200, .ep_bc = 2.0f}, "ТЦ 2.00 (норма 1.00–1.50 ±0.10)");
        bad({.ep_at = 200, .ep_first = 3.0}, "3.0 с в I (норма 1–2 с)");
        bad({.step = 0.0f, .drop = 0.0f, .ep_at = 200}, "выполнена раньше проверки пневматики");

        // After a standing of 25 min in the way: the pneumatic check alone
        // (the testers: no ЭПТ check after an intermediate standing), so a
        // second ЭПТ braking with no pneumatic one before it is no finding.
        const auto [first, first_rows] = check_run({.ep_at = 200});
        const auto [second, second_rows] = check_run({.step = 0.0f, .drop = 0.0f, .ep_at = 200});
        auto joined = first;
        std::vector<TapeRecord> stand(1500, first.back());
        for (auto& r : stand) r.velocity = 0.0f;
        joined.insert(joined.end(), stand.begin(), stand.end());
        joined.insert(joined.end(), second.begin() + 60, second.end());
        for (std::size_t i = 0; i < joined.size(); ++i) joined[i].game_time = 14 * 3600 + static_cast<int>(i);
        auto rows = first_rows;
        for (const auto& r : second_rows)
            if (r.since_start > 60.0) {
                auto copy = r;
                copy.since_start += 1740.0;
                rows.push_back(copy);
            }
        const auto distances = simulation::tape_distances(joined);
        tape::TapeData data{joined, distances, &rows, &no_events};
        data.kind = tape::TrainKind::passenger;
        const auto twice = tape::analyse(data, rules);
        const auto list = all_of(twice, rules, "ep_check");
        check(list.size() == 1 && list[0]->fact && list[0]->line == 200, "passenger: the ЭПТ check after the first departure only, not after 25 min standing");
        check(count_of(twice, rules, "brake_efficiency") == 1, "the pneumatic check after the first departure (none after the standing here)");
        // Its ЭПТ check after the departure from the first station, the
        // standing in the way left out.
        auto alone = joined;
        for (std::size_t i = 100; i < 300; ++i) alone[i].velocity = 60.0f / 3.6f, alone[i].train_pipe = alone[i].equalising = 5.0f, alone[i].cylinder = 0.0f;
        auto alone_rows = rows;
        std::erase_if(alone_rows, [](const tape::JournalRow& r) { return r.since_start > 60.0 && r.since_start < 300.0; });
        const auto alone_distances = simulation::tape_distances(alone);
        tape::TapeData no_first{alone, alone_distances, &alone_rows, &no_events};
        no_first.kind = tape::TrainKind::passenger;
        check(count_of(tape::analyse(no_first, rules), rules, "ep_check") == 0, "no ЭПТ check from the first station: none judged after the standing either");
        data.kind = tape::TrainKind::freight;
        check(count_of(tape::analyse(data, rules), rules, "ep_check") == 0, "freight: no ЭПТ check");
    }
    {
        // A standing of 25 min in the way: a test due, the check after it.
        const auto [tape, rows] = check_run({});
        auto longer = tape;
        std::vector<TapeRecord> stand(1500, tape[150]);
        for (auto& r : stand) r.velocity = 0.0f;
        longer.insert(longer.begin() + 150, stand.begin(), stand.end());
        for (std::size_t i = 0; i < longer.size(); ++i) longer[i].game_time = 14 * 3600 + static_cast<int>(i);
        // The check again after it: the lines of the first copied.
        for (std::size_t i = 100; i < 130; ++i) {
            const auto from = tape[i];
            auto& to = longer[1650 + i - 100];
            to.train_pipe = from.train_pipe;
            to.equalising = from.equalising;
            to.cylinder = from.cylinder;
            to.velocity = from.velocity;
        }
        auto more = rows;
        for (const auto& r : rows)
            if (r.since_start > 100.0) {
                auto copy = r;
                copy.since_start += 1550.0;
                more.push_back(copy);
            }
        std::sort(more.begin(), more.end(), [](const auto& a, const auto& b) { return a.since_start < b.since_start; });
        const auto distances = simulation::tape_distances(longer);
        tape::TapeData data{longer, distances, &more, &no_events};
        data.kind = tape::TrainKind::passenger;
        const auto found = tape::analyse(data, rules);
        check(count_of(found, rules, "brake_efficiency") == 2, "passenger: the check after the first departure and after 25 min standing");
        data.kind = tape::TrainKind::freight;
        check(count_of(tape::analyse(data, rules), rules, "brake_efficiency") == 1, "freight: 25 min is no test's standing (30)");
    }
}

// The check's time by the stations (the brake journal's станция) and the
// profile (freight): a train at 72 km/h leaving station A at line 100, the
// next station `first_km` on, the one after it 10 km further.
void testers_due_checks() {
    const auto rules = tape::default_rules();
    const std::vector<tape::JournalEvent> no_events;
    struct Due {
        double first_km;
        int check_at = -1;                  // a check's line (-1 none)
        std::function<double(double)> grade = level;
        bool positions = true;
    };
    const auto run = [&](const Due& d, const tape::TrainKind kind) {
        const auto first = static_cast<std::size_t>(100 + d.first_km * 1000.0 / 20.0);
        const std::size_t second = first + 50 + 500;
        const std::size_t lines = second + 150;
        auto tape = made_run(lines, [&](const std::size_t i, TapeRecord& r) {
            r.velocity = i < 60 ? 0.0f : 20.0f;
            if (d.check_at >= 0 && i >= static_cast<std::size_t>(d.check_at) && i < static_cast<std::size_t>(d.check_at) + 20) {
                r.train_pipe = r.equalising = 4.4f;
                r.velocity = 20.0f - 0.25f * static_cast<float>(i - static_cast<std::size_t>(d.check_at));
            }
            if (d.check_at >= 0 && i >= static_cast<std::size_t>(d.check_at) + 20 && i < static_cast<std::size_t>(d.check_at) + 40) r.velocity = 15.0f;
            if (d.check_at >= 0 && i > static_cast<std::size_t>(d.check_at) && i < static_cast<std::size_t>(d.check_at) + 22) r.cylinder = 1.5f;
        }, d.grade);
        if (!d.positions)
            for (auto& r : tape) r.tile_x = r.tile_z = 0, r.x = r.y = r.z = 0.0f;
        std::vector<tape::JournalRow> rows;
        const auto station = [&](const double since, const char* name, const char* valve) {
            auto j = valve_row(since, valve);
            j.station = name;
            j.station_known = true;
            rows.push_back(j);
        };
        station(0.02, "А", "II");
        station(101.0, "", "II");
        if (d.check_at >= 0) {
            station(d.check_at + 1.0, "", "V");
            station(d.check_at + 2.0, "", "IV");
            station(d.check_at + 21.0, "", "I");
            station(d.check_at + 24.0, "", "II");
        }
        station(static_cast<double>(first) + 1.0, "Б", "II");
        station(static_cast<double>(first) + 51.0, "", "II");
        station(static_cast<double>(second) + 1.0, "В", "II");
        std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.since_start < b.since_start; });
        const auto distances = simulation::tape_distances(tape);
        tape::TapeData data{tape, distances, &rows, &no_events};
        data.kind = kind;
        return std::make_tuple(tape::analyse(data, rules), first, second);
    };
    {
        const auto [found, first, second] = run({10.0}, tape::TrainKind::passenger);
        check(count_of(found, rules, "brake_efficiency_due") == 1, "passenger: no check, the next station 10 km on: due by the second section's end");
        if (const auto* f = first_of(found, rules, "brake_efficiency_due"))
            check(f->line == second && f->text.find("второго перегона") != std::string::npos, "due at the third station: " + f->text);
    }
    {
        const auto [found, first, second] = run({25.0}, tape::TrainKind::passenger);
        if (const auto* f = first_of(found, rules, "brake_efficiency_due"))
            check(f->line == first && f->text.find("первого перегона") != std::string::npos, "the next station 25 km on: due at it: " + f->text);
        else check(false, "the next station 25 km on: due at it");
    }
    {
        const auto [found, first, second] = run({10.0, 300}, tape::TrainKind::passenger);
        check(count_of(found, rules, "brake_efficiency_due") == 0 && count_of(found, rules, "brake_efficiency") == 1, "the check made in time");
        const auto [late, first2, second2] = run({10.0, 700}, tape::TrainKind::passenger);
        check(count_of(late, rules, "brake_efficiency_due") == 0, "made on the second section: in time");
    }
    {
        // Freight: level, due as a passenger train's; rising 5 per mille all the
        // way, no good place: waits (past the tape); level from line 1200 on (after the
        // third station): due at its end.
        const auto [found, first, second] = run({10.0}, tape::TrainKind::freight);
        if (const auto* f = first_of(found, rules, "brake_efficiency_due")) check(f->line == second, "freight on the level: due at the third station");
        else check(false, "freight on the level: due at the third station");
        const auto [rising, a, b] = run({10.0, -1, [](double) { return 5.0; }}, tape::TrainKind::freight);
        check(count_of(rising, rules, "brake_efficiency_due") == 0, "freight rising all the way: waits for a good place");
        const double turn = (1200 - 60) * 20.0;
        const auto [later, c, e] = run({10.0, -1, [turn](const double way) { return way < turn ? 5.0 : 0.0; }}, tape::TrainKind::freight);
        const auto* f = first_of(later, rules, "brake_efficiency_due");
        check(f && f->line > e && f->text.find("срок продлён") != std::string::npos, "freight: due at the end of the first good place: " + (f ? f->text : ""));
        const auto [blind, g, h] = run({10.0, -1, level, false}, tape::TrainKind::freight);
        check(count_of(blind, rules, "brake_efficiency_due") == 0, "freight without the profile: silent");
        const auto [blind_passenger, k, m] = run({10.0, -1, level, false}, tape::TrainKind::passenger);
        check(count_of(blind_passenger, rules, "brake_efficiency_due") == 1, "passenger without the profile: by the stations");
    }
    {
        // Freight: the check on a rise; 700 m before a rise of 5 per mille, 2 km long; on the level.
        const auto [rise, a, b] = run({10.0, 300, [](double) { return 5.0; }}, tape::TrainKind::freight);
        const auto* f = first_of(rise, rules, "brake_efficiency_profile");
        check(f && std::abs(f->value - 5.0) < 0.5 && f->text.find("на подъёме") != std::string::npos, "the check on a rise: " + (f ? f->text : ""));
        const double at = (300 - 60) * 20.0;
        const auto [before, c, e] =
            run({10.0, 300, [at](const double way) { return way > at + 700.0 && way < at + 2700.0 ? 5.0 : 0.0; }}, tape::TrainKind::freight);
        const auto* g = first_of(before, rules, "brake_efficiency_profile");
        check(g && g->text.find("до подъёма") != std::string::npos && std::abs(g->value - 5.0) < 0.5, "the check before a rise: " + (g ? g->text : ""));
        const auto [flat, h, k] = run({10.0, 300}, tape::TrainKind::freight);
        check(count_of(flat, rules, "brake_efficiency_profile") == 0, "the check on the level: good");
        const auto [passenger, m, n] = run({10.0, 300, [](double) { return 5.0; }}, tape::TrainKind::passenger);
        check(count_of(passenger, rules, "brake_efficiency_profile") == 0, "the profile's rule: freight only");
    }
}

// Every name the interface shows from the tables has its Russian.
void texts_checks() {
    ui::set_ui_language(ui::UiLanguage::russian);
    const auto russian = [](const char* key) { return std::string(ui::tr(key)) != key; };
    for (const auto& r : tape::default_rules()) check(russian(r.title.c_str()), "no Russian for the rule " + r.title);
    for (const auto& c : tape::checks()) {
        check(russian(c.description), std::string("no Russian for the check ") + c.id);
        check(russian(c.value), std::string("no Russian for the value of ") + c.id);
        for (const auto& p : c.params) check(russian(p.label), std::string("no Russian for the parameter ") + p.label);
    }
    for (const auto& c : tape::table_columns())
        if (std::string(c.id) != "line") check(russian(c.title) || std::string(c.title) == "line", std::string("no Russian for the column ") + c.title);
}

std::string environment(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t length = 0;
    std::string out;
    if (_dupenv_s(&value, &length, name) == 0 && value) out = value;
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

// The real tapes found: the analysis agrees with the summary, the profile is sane.
void real_tapes_checks() {
    std::vector<fs::path> folders;
    if (const auto dir = environment("OPENRTS_TAPE_DIR"); !dir.empty()) folders.emplace_back(dir);
    if (const auto root = environment("OPENRTS_TEST_ROOT"); !root.empty()) folders.push_back(fs::path(root) / "RTS_TAPES");
    if (const auto local = environment("LOCALAPPDATA"); !local.empty()) folders.push_back(fs::path(local) / "openRTS" / "RTS_TAPES");
    std::vector<fs::path> tapes;
    for (const auto& folder : folders) {
        std::error_code error;
        for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
            const auto name = it->path().filename().string();
            if (name.size() > 17 && name.ends_with("_trainlog_rts.txt")) tapes.push_back(it->path());
        }
    }
    std::sort(tapes.begin(), tapes.end());
    if (tapes.size() > 24) tapes.erase(tapes.begin(), tapes.end() - 24); // the newest
    if (tapes.empty()) {
        std::cout << "real tapes: none found, skipped\n";
        return;
    }
    const auto rules = summary_rules();
    const auto testers = tape::default_rules();
    std::vector<std::size_t> totals(testers.size(), 0);
    for (const auto& path : tapes) {
        simulation::TapeReader reader(path);
        reader.refresh();
        const auto& records = reader.records();
        if (records.empty()) continue;
        tape::JournalReader journal(tape::journal_path(path));
        journal.refresh();
        const auto events = tape::journal_events(journal.rows(), records.size());
        const auto distances = simulation::tape_distances(records);
        const auto summary = simulation::summarize_tape(records);
        const bool has_journal = !journal.rows().empty();
        tape::TapeData data{records, distances, has_journal ? &journal.rows() : nullptr, has_journal ? &events : nullptr};
        data.kind = tape::journal_train(journal.rows()).second;
        const auto findings = tape::analyse(data, rules);
        // The built-in rules (the testers' norms): their violations, by rule.
        for (const auto& f : tape::analyse(data, testers)) {
            if (!tape::is_violation(f, testers) && tape::severity_of(f, testers) != tape::Severity::warning) continue;
            ++totals[f.rule];
        }
        const auto profile = tape::tape_profile(records);
        const std::string name = path.filename().string();
        // With the journal's set speed, the overspeeds above it are set_overspeed's.
        const bool set_speed = std::any_of(journal.rows().begin(), journal.rows().end(), [](const tape::JournalRow& row) { return row.track_limit >= 0.0f; });
        if (!set_speed) check(count_of(findings, rules, "overspeed") == summary.overspeeds.size(), name + ": the overspeeds as the summary's");
        check(count_of(findings, rules, "stop") == summary.stops.size(), name + ": the standings as the summary's");
        for (const auto& e : events) check(e.line < records.size(), name + ": an event past the tape");
        double steepest = 0.0;
        for (const auto& e : profile.elements) {
            check(e.first <= e.last && e.last < records.size(), name + ": an element's lines");
            if (e.length > 200.0) steepest = (std::max)(steepest, std::abs(e.grade));
        }
        if (summary.distance > 2000.0)
            check(profile.status == tape::TapeProfile::Status::ok || profile.status == tape::TapeProfile::Status::no_coordinates,
                  name + ": a tape that moved has a profile");
        check(steepest < 60.0, name + ": a grade over 60 per mille on 200 m: " + std::to_string(steepest));
        std::cout << name << ": " << records.size() << " lines, journal " << (has_journal ? "yes" : "no") << ", " << events.size()
                  << " events, profile " << profile.elements.size() << " elements (steepest " << steepest << "), overspeed "
                  << count_of(findings, rules, "overspeed") << ", signal at stop " << count_of(findings, rules, "stop_signal")
                  << ", emergency " << count_of(findings, rules, "emergency") << ", standings " << count_of(findings, rules, "stop") << '\n';
    }
    std::cout << "real tapes, the built-in rules' violations and remarks:";
    for (std::size_t k = 0; k < testers.size(); ++k)
        if (totals[k]) std::cout << ' ' << testers[k].id << ' ' << totals[k];
    std::cout << '\n';
}

} // namespace

int main() {
    ui::set_ui_language(ui::UiLanguage::russian);
    const fs::path scratch = fs::temp_directory_path() / "openrts_tape_analysis_test";
    std::error_code error;
    fs::remove_all(scratch, error);
    fs::create_directories(scratch);
    made_tape_checks(scratch);
    kind_checks();
    journal_columns_checks(scratch);
    brake_release_checks();
    overspeed_split_checks();
    testers_signals_checks();
    testers_standing_checks();
    testers_efficiency_checks();
    testers_due_checks();
    texts_checks();
    real_tapes_checks();
    fs::remove_all(scratch, error);
    if (failures == 0) std::cout << "tape analysis: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
