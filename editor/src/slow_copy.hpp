// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A large vector copied a little at a time, for a frame that has no more time
// for it (editor/unsaved.hpp, Until).

#include <algorithm>
#include <cstddef>
#include <vector>

#include <openrts/editor/unsaved.hpp>

namespace openrts::editor {

// The next part of `from` added to `to`; true: all of it is there. `from`
// stays as it is till then (whoever copies it looks at its version).
template <typename T> [[nodiscard]] bool copy_more(std::vector<T>& to, const std::vector<T>& from, const Until until) {
    constexpr std::size_t piece = (std::max)(std::size_t{1}, (std::size_t{128} << 10) / sizeof(T));
    if (to.empty()) to.reserve(from.size());
    while (to.size() < from.size()) {
        const auto n = (std::min)(piece, from.size() - to.size());
        const auto first = from.begin() + static_cast<std::ptrdiff_t>(to.size());
        to.insert(to.end(), first, first + static_cast<std::ptrdiff_t>(n));
        if (std::chrono::steady_clock::now() >= until) break;
    }
    return to.size() == from.size();
}

} // namespace openrts::editor
