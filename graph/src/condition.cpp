// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/graph/condition.hpp>

#include <array>
#include <charconv>
#include <cmath>
#include <string>

#include <openrts/ui/text.hpp>

namespace openrts::graph {

using ui::trf;

namespace {

[[nodiscard]] std::string_view trimmed(std::string_view text) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    return text;
}

[[nodiscard]] bool name_letter(const char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

} // namespace

std::string_view sign_of(const Comparison comparison) noexcept {
    switch (comparison) {
    case Comparison::is_set: return "";
    case Comparison::not_set: return "!";
    case Comparison::less: return "<";
    case Comparison::less_or_equal: return "<=";
    case Comparison::greater: return ">";
    case Comparison::greater_or_equal: return ">=";
    case Comparison::equal: return "==";
    case Comparison::not_equal: return "!=";
    }
    return "";
}

bool Condition::holds(const double v) const noexcept {
    switch (is) {
    case Comparison::is_set: return v != 0.0;
    case Comparison::not_set: return v == 0.0;
    case Comparison::less: return v < value;
    case Comparison::less_or_equal: return v <= value;
    case Comparison::greater: return v > value;
    case Comparison::greater_or_equal: return v >= value;
    case Comparison::equal: return v == value;
    case Comparison::not_equal: return v != value;
    }
    return false;
}

std::optional<Condition> read_condition(const std::string_view written, std::string& error) {
    auto text = trimmed(written);
    Condition out;
    const auto broken = [&]() -> std::optional<Condition> {
        error = trf("\"%s\" is no condition (\"speed > 0.2\", \"seated\", \"!seated\")", std::string(written).c_str());
        return std::nullopt;
    };
    bool negated = false;
    if (!text.empty() && text.front() == '!') {
        negated = true;
        text = trimmed(text.substr(1));
    }
    std::size_t end = 0;
    while (end < text.size() && name_letter(text[end])) ++end;
    if (end == 0) return broken();
    out.parameter = std::string(text.substr(0, end));
    text = trimmed(text.substr(end));
    if (text.empty()) {
        out.is = negated ? Comparison::not_set : Comparison::is_set;
        return out;
    }
    if (negated) return broken();
    // The longer signs first.
    constexpr std::array signs{Comparison::less_or_equal, Comparison::greater_or_equal, Comparison::equal, Comparison::not_equal, Comparison::less, Comparison::greater};
    bool found = false;
    for (const auto sign : signs) {
        if (!text.starts_with(sign_of(sign))) continue;
        out.is = sign;
        text = trimmed(text.substr(sign_of(sign).size()));
        found = true;
        break;
    }
    if (!found || text.empty()) return broken();
    if (text == "true" || text == "false") {
        out.value = text == "true" ? 1.0 : 0.0;
        return out;
    }
    if (text.front() == '+') text.remove_prefix(1);
    const auto [at, code] = std::from_chars(text.data(), text.data() + text.size(), out.value);
    if (code != std::errc{} || at != text.data() + text.size() || !std::isfinite(out.value)) return broken();
    return out;
}

std::string write_condition(const Condition& condition) {
    if (condition.is == Comparison::is_set) return condition.parameter;
    if (condition.is == Comparison::not_set) return "!" + condition.parameter;
    return condition.parameter + " " + std::string(sign_of(condition.is)) + " " + core::json5::number(condition.value);
}

} // namespace openrts::graph
