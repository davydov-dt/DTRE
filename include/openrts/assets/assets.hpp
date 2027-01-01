// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string_view>

#include <openrts/assets/content_resolver.hpp>

namespace openrts::assets {

[[nodiscard]] std::string_view module_name() noexcept;

} // namespace openrts::assets
