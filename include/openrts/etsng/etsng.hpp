// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The ЕТСНГ cargo classifier (docs/cargo.md, "The ЕТСНГ codes"): some five
// thousand cargoes with their codes of six figures, in forty groups. Its table
// is built into the program (etsng/data/etsng.tsv, a new edition of it by
// tools/etsng/make_etsng.py). What it does not say (a cargo's danger, its
// gauge, a tariff) is not to be read into it.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::etsng {

struct Cargo {
    std::string_view code;  // six figures, "011005"
    std::string_view name;  // as the classifier writes it, "ПШЕНИЦА"
    std::string_view group; // "ЗЕРНО"
};

class Classifier {
public:
    Classifier() = default;
    // Its cargoes look into its own text: it is moved, never copied.
    Classifier(Classifier&&) = default;
    Classifier& operator=(Classifier&&) = default;
    // Reads a table (etsng.tsv): "edition<tab><date>", "group<tab><name>", "<code><tab><name>", # a comment. The error; empty: read.
    [[nodiscard]] std::string read(std::string text);

    [[nodiscard]] const std::string& edition() const noexcept { return edition_; } // the table's date, "2022-08-17"
    [[nodiscard]] const std::vector<Cargo>& all() const noexcept { return all_; } // by the codes
    [[nodiscard]] const std::vector<std::string_view>& groups() const noexcept { return groups_; } // in the table's order
    [[nodiscard]] const Cargo* find(std::string_view code) const;
    // The cargo of a code as it is typed: spaces about it, or the zeros before it left out ("11005", as a spreadsheet writes
    // them). Null: not a code, or none of the classifier's.
    [[nodiscard]] const Cargo* typed(std::string_view text) const;
    // Those a dispatcher may mean, the best first: by the beginning of a code, or by words of the name, whole or not, in any
    // order, any case, ё or е. The one that is called just so comes first, then those that begin so, then those with all the
    // words whole, then with their beginnings; among equals a position of the classifier (its code ends in 00 and the last
    // figure) before what it is made of, then by the codes.
    [[nodiscard]] std::vector<const Cargo*> search(std::string_view text) const;
    // The group of what a car carries, by its cargoes' codes with ", " between them (signalling::PaperCar::code).
    // Empty: no code; none: cargoes of more groups than one, or a code that is not in this edition.
    [[nodiscard]] std::optional<std::string_view> group_of(std::string_view codes) const;

private:
    std::string text_, edition_;
    std::vector<Cargo> all_;
    std::vector<std::string> plain_; // the names folded for the search
    std::vector<std::string_view> groups_;
};

// The one built into the program, read when it is first asked for.
[[nodiscard]] const Classifier& classifier();

// Six figures of which the last is right by the first five.
[[nodiscard]] bool is_code(std::string_view text);

// The code of a cargo kind of the game by its id (formats::CargoKind::id, any case): RTS's coal, openRTS's own ASH.
// Empty: the kind has no single code (an ore of what?), or is no cargo of the classifier (luggage).
[[nodiscard]] std::string_view code_of_kind(std::string_view kind);
// The kinds of a code, RTS's first; empty: the game has none for it.
[[nodiscard]] std::vector<std::string_view> kinds_of_code(std::string_view code);

} // namespace openrts::etsng
