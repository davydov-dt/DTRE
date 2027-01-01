// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string_view>

#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/formats/shape_file.hpp>

namespace openrts::formats {

[[nodiscard]] std::string_view module_name() noexcept;

} // namespace openrts::formats
