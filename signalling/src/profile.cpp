// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A line's speeds and grades by its graph's edges (include/openrts/signalling/profile.hpp).

#include <openrts/signalling/profile.hpp>

#include <openrts/signalling/canonical.hpp>

#include <algorithm>

namespace openrts::signalling {

using core::json5::Value;

LineProfile::Classes LineProfile::classes(const std::uint8_t train_kind) noexcept {
    if (train_kind == 0 || train_kind == 2) return {0, 0};
    if (train_kind == 1) return {1, 1};
    return {0, 1};
}

std::int32_t LineProfile::limit_over(const std::uint32_t edge, const std::int64_t from_mm, const std::int64_t to_mm, const int dir,
                                     const std::uint8_t train_kind) const noexcept {
    if (edge >= edges.size()) return 0;
    const auto cls = classes(train_kind);
    std::int32_t least = 0;
    for (std::uint8_t c = cls.first; c <= cls.last; ++c) {
        const auto& steps = edges[edge].limits[dir > 0 ? 0 : 1][c];
        for (std::size_t i = 0; i < steps.size(); ++i) {
            if (steps[i].at_mm > to_mm) break;
            if (i + 1 < steps.size() && steps[i + 1].at_mm <= from_mm) continue;
            if (steps[i].value > 0 && (least == 0 || steps[i].value < least)) least = steps[i].value;
        }
    }
    return least;
}

std::int64_t LineProfile::rise_over(const std::uint32_t edge, const std::int64_t from_mm, const std::int64_t to_mm) const noexcept {
    if (edge >= edges.size() || to_mm <= from_mm) return 0;
    const auto& steps = edges[edge].grades;
    std::int64_t rise = 0;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const std::int64_t lo = std::max<std::int64_t>(from_mm, i == 0 ? from_mm : steps[i].at_mm);
        const std::int64_t hi = i + 1 < steps.size() ? std::min<std::int64_t>(to_mm, steps[i + 1].at_mm) : to_mm;
        if (hi > lo) rise += (hi - lo) * steps[i].value;
    }
    return rise;
}

void LineProfile::finish() {
    const auto tidy = [](std::vector<Step>& steps) {
        std::stable_sort(steps.begin(), steps.end(), [](const Step& a, const Step& b) { return a.at_mm < b.at_mm; });
        std::vector<Step> out;
        for (const auto& s : steps) {
            if (!out.empty() && out.back().at_mm == s.at_mm) out.back().value = s.value;
            else if (out.empty() || out.back().value != s.value) out.push_back(s);
        }
        steps = std::move(out);
    };
    for (auto& e : edges) {
        for (auto& way : e.limits)
            for (auto& steps : way) tidy(steps);
        tidy(e.grades);
    }
    hash = edges.empty() ? std::string() : hash_text(canonical_text(profile_value(*this)));
}

Value profile_value(const LineProfile& profile) {
    const auto list = [](const std::vector<LineProfile::Step>& steps) {
        Value v = canon::array();
        for (const auto& s : steps) {
            v.items.push_back(canon::number(s.at_mm));
            v.items.push_back(canon::number(s.value));
        }
        return v;
    };
    Value edges = canon::array();
    for (const auto& e : profile.edges) {
        Value v = canon::object();
        static constexpr const char* names[2][2] = {{"odd_passenger", "odd_freight"}, {"even_passenger", "even_freight"}};
        for (std::size_t d = 0; d < 2; ++d)
            for (std::size_t c = 0; c < 2; ++c)
                if (!e.limits[d][c].empty()) canon::put(v, names[d][c], list(e.limits[d][c]));
        if (!e.grades.empty()) canon::put(v, "grades", list(e.grades));
        edges.items.push_back(std::move(v));
    }
    Value v = canon::object();
    canon::put(v, "edges", std::move(edges));
    return v;
}

} // namespace openrts::signalling
