// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The dispatchers' consoles' texts: auto working, diagnostics and the server's profile (sheets 30-37, 48).

#include "text_dispatch_parts.hpp"

namespace openrts::ui {

std::span<const TextPair> dispatch_auto_texts() {
    // The first text makes this a table:
    //     static constexpr TextPair texts[] = {
    //         {"English key", "Русский текст"},
    //     };
    //     return texts;
    return {};
}

} // namespace openrts::ui
