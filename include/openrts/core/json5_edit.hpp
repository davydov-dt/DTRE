// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A JSON5 text (json5.hpp) changed in one place, the rest of it as it was
// written: its comments, the members' order, the blanks, the line ends. For
// the files people write by hand and a program changes too (a material's).

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace openrts::core::json5 {

// The way to a value from the root: an object's member by its name, an
// array's item by its number. Empty: the root itself.
using Path = std::vector<std::variant<std::string, std::size_t>>;

// Each gives the text changed, or nothing when `text` is not JSON5, `path`
// leads nowhere, or to a value of another kind. A `value` is JSON5 as
// quote(), number() and write() make it.

// The object's member `name` set: its value put in the old one's place (the
// last of that name), or a member added after the last, as the others stand
// (a line of its own, or beside them).
[[nodiscard]] std::optional<std::string> set_member(std::string_view text, const Path& path, std::string_view name, std::string_view value);
// The object's members `name` taken out, a line of their own with its
// comment; the text as it was when there are none.
[[nodiscard]] std::optional<std::string> remove_member(std::string_view text, const Path& path, std::string_view name);
// An item added at the array's end.
[[nodiscard]] std::optional<std::string> add_item(std::string_view text, const Path& path, std::string_view value);
// The array's item `index` taken out.
[[nodiscard]] std::optional<std::string> remove_item(std::string_view text, const Path& path, std::size_t index);

} // namespace openrts::core::json5
