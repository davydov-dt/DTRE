// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A condition on a graph's parameter, written as a line of text: "speed >
// 0.2", "seated", "!seated", "state == 3"; a trigger's by its name alone.
// Several in a list hold together.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <openrts/graph/document.hpp>

namespace openrts::graph {

enum class Comparison : std::uint8_t {
    is_set,  // a bool that is true, a trigger that was pulled: "seated"
    not_set, // "!seated"
    less, less_or_equal, greater, greater_or_equal, equal, not_equal,
};
[[nodiscard]] std::string_view sign_of(Comparison comparison) noexcept; // "", "!", "<" ...

struct Condition {
    std::string parameter;
    Comparison is = Comparison::is_set;
    double value = 0.0;
    bool operator==(const Condition&) const = default;
    [[nodiscard]] bool holds(double parameter_value) const noexcept;
};

// Nullopt with what is wrong with it.
[[nodiscard]] std::optional<Condition> read_condition(std::string_view text, std::string& error);
[[nodiscard]] std::string write_condition(const Condition& condition);

} // namespace openrts::graph
