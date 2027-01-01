// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The catalogue of references (docs/pneumatics.md, "The catalogue of
// references"): what the norms, the textbook and the testers' practice say
// the brakes do, each as a run of the component pneumatics with the figure
// it must come to, its tolerance and its source. `openrts-pneumatics
// catalogue` prints it, the test openrts.pneumatics.catalogue holds it.
//
// What the model does not come to yet is on a list of known differences:
// each with the value it may stand at. The list only shrinks: a difference
// not on it, one grown past its value, or one that is gone and still
// listed fails the test. Nothing of the catalogue goes into the model: it
// compares, it does not limit.

#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace openrts::tool {

struct CatalogueRow {
    enum class Status {
        ok,       // within its tolerance
        known,    // outside it, on the list of known differences, no worse than listed
        open,     // no tolerance: a question to the testers, the figure only shown
        failed,   // outside it and not on the list
        worse,    // on the list and grown past what it says
        gone,     // on the list and within its tolerance now: take it off
        not_run,  // not of this run (the realistic air has no stand)
    };
    std::string id;     // "395.v"
    std::string group;  // Russian: the part of the catalogue
    std::string what;   // Russian: what is run and what is measured
    std::string unit;   // Russian: "с", "атм"
    std::string source; // Russian: the norm's item, the book's page, the testers
    int origin{};       // 1 a norm, 2 a textbook, 3 the testers, 4 the realistic air
    double low = -std::numeric_limits<double>::infinity();
    double high = std::numeric_limits<double>::infinity();
    double value = std::numeric_limits<double>::quiet_NaN(); // NaN: it never came
    Status status = Status::not_run;
    std::string note; // Russian: a known difference's reason, a question
    [[nodiscard]] bool good() const {
        return status == Status::ok || status == Status::known || status == Status::open || status == Status::not_run;
    }
};

struct CatalogueOptions {
    std::string filter;    // ids starting with one of these (comma separated); empty: all
    bool realistic = false; // the realistic air instead of the pneumatics of parts (the trains only)
    unsigned threads = 0;  // 0: half the machine's, at most 8
};

[[nodiscard]] std::vector<CatalogueRow> run_catalogue(const CatalogueOptions& options);

// The rows as text for a console, or as a Markdown table (`before`: the ids'
// values of an earlier run, shown beside; empty: none).
struct CatalogueValue {
    std::string id;
    double value{};
};
[[nodiscard]] std::string catalogue_text(const std::vector<CatalogueRow>& rows, const std::vector<CatalogueValue>& before = {});
[[nodiscard]] std::string catalogue_markdown(const std::vector<CatalogueRow>& rows, const std::vector<CatalogueValue>& before = {});
// id;value lines, and back.
[[nodiscard]] std::string catalogue_values(const std::vector<CatalogueRow>& rows);
[[nodiscard]] std::vector<CatalogueValue> read_catalogue_values(const std::string& text);
[[nodiscard]] const char* status_word(CatalogueRow::Status status);

} // namespace openrts::tool
