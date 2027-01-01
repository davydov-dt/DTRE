// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/simulation/tape.hpp>
#include <openrts/tape/journal.hpp>
#include <openrts/tape/profile.hpp>
#include <openrts/tape/train_kind.hpp>

// The tape's automatic analysis (автоанализ нарушений, docs/tape.md): rules
// run over a tape's lines (and its brake journal when there is one), each
// finding with its line(s), its value and what it is.
//
// The rules live in one table: default_rules() here, changed and added to by
// tape-rules.json5 (the user's folder; openrts-tape --rules). A rule runs a
// check, one of checks(): a function and the parameters it takes. A new kind
// of check is a function and a line in that table (tape/src/analysis.cpp);
// a new rule of a known kind is a few lines in the file. Each rule says whose
// measure it is: openRTS's own, or one the testers gave (real drivers'
// decoding of tapes), and the program shows which.
namespace openrts::tape {

enum class RuleSource : std::uint8_t {
    openrts, // openRTS's own measure (its thresholds are not a decoding standard's)
    testers, // по данным тестеров: as testers who drive for real told
};
// violation: the gravest; warning: a lighter one (замечание: above the
// КЛУБ's curve within the limit in force); note: a fact.
enum class Severity : std::uint8_t { violation, note, warning };

struct Rule {
    std::string id;    // unique; the file's entries change the rule of their id
    std::string check; // checks()'s id
    // Its name: an English key of the interface's texts (tr), or the file's
    // own text, shown as it is.
    std::string title;
    RuleSource source = RuleSource::openrts;
    Severity severity = Severity::violation;
    bool enabled = true;
    // Its thresholds wait for the testers' data (ждёт данных тестеров):
    // openRTS's guess for now, or none yet (a threshold with no built-in
    // number: the rule finds nothing until the file gives one).
    bool pending = false;
    std::vector<std::pair<std::string, double>> params; // the check's, by name
    // The kinds of train it is for (empty: every train, the kind known or
    // not); and its thresholds for a kind, over `params` for that kind's
    // tapes (the file's freight: { ... }, passenger, suburban, other).
    std::vector<TrainKind> kinds;
    std::vector<std::pair<TrainKind, std::vector<std::pair<std::string, double>>>> by_kind;
    // The kinds whose thresholds may yet change (возможны уточнения: the
    // testers took them as another kind's for now; the file's
    // multiple_unit: { pending: true, ... }).
    std::vector<TrainKind> pending_kinds;
    [[nodiscard]] bool pending_for(TrainKind kind) const;
    // The parameter, else the check's default (0 when it has no such one).
    [[nodiscard]] double param(std::string_view name) const;
    // The rule as it runs for a tape of `kind` (its thresholds for it).
    [[nodiscard]] Rule for_kind(TrainKind kind) const;
    [[nodiscard]] bool applies_to(TrainKind kind) const;
    // Its check's thresholds with no built-in number are all unset for
    // `kind`: the rule finds nothing on that kind's tapes.
    [[nodiscard]] bool silent_for(TrainKind kind) const;
};

struct Finding {
    std::size_t rule{};          // into the rules analysed
    std::size_t line{}, last{};  // the tape's lines (last >= line)
    double value{};              // what the rule measures (its check says what)
    std::string text;            // what it is, in the interface's language
    // A fact, not a violation, whatever its rule's severity: no norm for the
    // tape's kind to judge it by, or within the norm (a brake release).
    bool fact = false;
};

// A finding's weight: its rule's severity, a note when the finding is a fact.
[[nodiscard]] Severity severity_of(const Finding& finding, const std::vector<Rule>& rules);
[[nodiscard]] bool is_violation(const Finding& finding, const std::vector<Rule>& rules);
// What the finding measures, with its unit ("+12.0 km/h"); empty: nothing to show.
[[nodiscard]] std::string finding_value_text(const Finding& finding, const std::vector<Rule>& rules);

// What the checks read: the lines, the path at each (tape_distances), and
// the brake journal when there is one; the train's kind (the journal's, or
// the one chosen for a tape without it).
struct TapeData {
    const std::vector<simulation::TapeRecord>& records;
    const std::vector<double>& distances;
    const std::vector<JournalRow>* journal = nullptr;
    const std::vector<JournalEvent>* events = nullptr;
    TrainKind kind = TrainKind::unknown;
    // journal_rows_by_line of the journal (analyse makes it when not given).
    const std::vector<std::size_t>* rows_by_line = nullptr;
    // tape_profile of the lines (analyse makes it when not given).
    const TapeProfile* profile = nullptr;
};

struct CheckParam {
    const char* name;  // in the file
    double value;      // the default; NaN none (given by the file, per kind of train)
    const char* label; // English key: what it is, with its unit
};

using CheckFunction = void (*)(const TapeData& data, const Rule& rule, std::vector<Finding>& out);

struct Check {
    const char* id;
    const char* description; // English key: what it finds and how
    const char* value;       // English key: what a finding's value is (its unit)
    std::vector<CheckParam> params;
    CheckFunction find;
    // It shows what it finds as facts while its norms are unset (never
    // silent for want of them).
    bool shows_facts = false;
};

[[nodiscard]] std::span<const Check> checks();
[[nodiscard]] const Check* find_check(std::string_view id);

// The built-in table: what is unambiguous from a tape's data.
[[nodiscard]] std::vector<Rule> default_rules();

struct RulesLoad {
    std::vector<Rule> rules;
    std::vector<std::string> errors; // each with its line and column
    bool file_found = false;
};
// The built-in table with a file's changes: { rules: [ { id: "...", ... } ] }.
// An entry of a known id changes that rule (enabled, title, source,
// severity, parameters); an entry of a new id with a known check adds one.
[[nodiscard]] RulesLoad parse_rules(std::string_view json5);
[[nodiscard]] RulesLoad load_rules(const std::filesystem::path& file);
// The whole table as a file (every rule with its parameters).
[[nodiscard]] std::string write_rules(const std::vector<Rule>& rules);
bool save_rules(const std::filesystem::path& file, const std::vector<Rule>& rules, std::string& error);

// The findings of the enabled rules, by their first line.
[[nodiscard]] std::vector<Finding> analyse(const TapeData& data, const std::vector<Rule>& rules);

// The kind's name in the interface's language ("freight" ... "not known").
[[nodiscard]] const char* train_kind_title(TrainKind kind);

// Where a line is: "812 км пк 3" by the kilometre posts (field 46: the
// kilometre passed, the picket the hundred metres from it, from 1), else
// the path from the tape's start.
[[nodiscard]] std::string place_text(const simulation::TapeRecord& record, double path);
// A duration: "m:ss", or "h:mm:ss" from an hour.
[[nodiscard]] std::string duration_text(std::size_t seconds);
// Seconds into the day as the clock shows them (a negative time wraps).
[[nodiscard]] std::string clock_text(std::int32_t seconds, bool with_seconds = true);
// The aspect as lenta.xls names it (З, Ж, Ж-Ж, КЖ, Б, К, К/—), in the
// interface's language.
[[nodiscard]] const char* aspect_name(std::uint32_t aspect);

} // namespace openrts::tape
