// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string_view>

namespace openrts::renderer {

[[nodiscard]] std::string_view backend_name() noexcept;

[[nodiscard]] bool webgpu_available() noexcept;

} // namespace openrts::renderer
