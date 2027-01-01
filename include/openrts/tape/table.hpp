// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include <openrts/simulation/tape.hpp>
#include <openrts/tape/analysis.hpp>
#include <openrts/tape/journal.hpp>
#include <openrts/tape/profile.hpp>

// The tape as a table (docs/tape.md, "openrts-tape"): a row per line with
// every value it has, and what openRTS adds to it (the grade, the journal's
// valve and events, the findings). The same columns are shown in the
// table and written to CSV.
namespace openrts::tape {

// Everything a row is made of.
struct TableData {
    const std::vector<simulation::TapeRecord>& records;
    const std::vector<double>& distances;
    const TapeProfile& profile;
    const std::vector<JournalRow>* journal = nullptr;
    const std::vector<std::size_t>* journal_by_line = nullptr; // journal_rows_by_line
    const std::vector<JournalEvent>* events = nullptr;
    const std::vector<Finding>* findings = nullptr;
    // For each line, the events on it (indices into events) and the
    // findings that start or span it: built by index_table().
    std::vector<std::vector<std::size_t>> events_at;
    std::vector<std::vector<std::size_t>> findings_at;
};
void index_table(TableData& data);

struct Column {
    const char* id;    // stable (the hidden columns are kept by it)
    const char* title; // English key: the header, with its unit
    bool shown = true; // by default
    // Its alignment: numbers to the right.
    bool number = true;
};

[[nodiscard]] std::span<const Column> table_columns();
// A cell's text (a decimal point, as in the brake journal).
[[nodiscard]] std::string table_cell(const TableData& data, std::size_t column, std::size_t line);

// The table as CSV (UTF-8 with a BOM, ';' between the fields, as the brake
// journal): the columns `shown` (all when empty), the header in the
// interface's language.
[[nodiscard]] std::string table_csv(const TableData& data, const std::vector<bool>& shown);
bool export_csv(const std::filesystem::path& file, const TableData& data, const std::vector<bool>& shown, std::string& error);
// Where the export goes unless chosen: beside the tape, its name with
// _таблица.csv for _rts.txt.
[[nodiscard]] std::filesystem::path default_export_path(const std::filesystem::path& tape);

} // namespace openrts::tape
