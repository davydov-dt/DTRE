// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string_view>

namespace openrts::platform {

[[nodiscard]] std::string_view module_name() noexcept;

// The window in front is one of this program's (not another program's, and
// it is not minimised). Elsewhere than Windows: always.
[[nodiscard]] bool app_in_front() noexcept;

// A key or mouse button held now, whichever window is in front: the voice
// chat's push-to-talk with the game in the background, as a voice chat
// program's. Elsewhere than Windows: never.
enum class HeldKey { mouse_forward, backspace, right_ctrl };
[[nodiscard]] bool held_anywhere(HeldKey key) noexcept;

} // namespace openrts::platform
