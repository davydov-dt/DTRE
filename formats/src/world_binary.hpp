// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace openrts::formats::detail {

// A SIMIS world file (packed or not, binary or text) as the text form the
// world parser reads; nullopt with no error for a plain text file.
[[nodiscard]] std::optional<std::string> world_text_from_binary(std::string_view bytes, std::string& error);

} // namespace openrts::formats::detail
